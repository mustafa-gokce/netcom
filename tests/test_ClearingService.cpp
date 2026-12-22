#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>
#include <zmq.hpp>

#include "../apps/ledger/include/AccountBook.h"
#include "../apps/ledger/include/ClearingService.h"
#include "../apps/ledger/include/LedgerAccess.h"
#include "../apps/ledger/include/LedgerClient.h"
#include "../apps/ledger/include/LedgerDatabase.h"
#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/LedgerMessages.h"
#include "../apps/ledger/include/LedgerServer.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../apps/ledger/include/Money.h"
#include "../apps/ledger/include/SessionTable.h"
#include "../core/include/Clock.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"
#include "../security/include/Crypto.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/KeyStore.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

class ScaledClock final : public Clock::Clock
{
public:
    /*
     * Clock that runs 20 times faster than the host, so the timeouts and the backoff of the retries end quickly.
     * It reads the host clock only, so servers and clients in several threads share it without a lock.
     */
    ScaledClock()
        : Clock::Clock()
        , hostClock()
        , startTime(hostClock.getTime())
        , startWallTime(hostClock.getWallTime())
    {}
    ~ScaledClock() final = default;

    // delete copy constructor and copy assignment operator
    ScaledClock(const ScaledClock &) = delete;
    ScaledClock &operator=(const ScaledClock &) = delete;

    // delete move constructor and move assignment operator
    ScaledClock(ScaledClock &&) = delete;
    ScaledClock &operator=(ScaledClock &&) = delete;

public:
    /*
     * Get the scaled steady time.
     */
    [[nodiscard]] std::chrono::milliseconds getTime() const final
    {
        // the elapsed time counts 20 times
        static constexpr int64_t scale = 20;
        return startTime + (hostClock.getTime() - startTime) * scale;
    }

    /*
     * Get the scaled wall time.
     */
    [[nodiscard]] std::chrono::milliseconds getWallTime() const final
    {
        // the elapsed time counts 20 times
        static constexpr int64_t scale = 20;
        return startWallTime + (hostClock.getTime() - startTime) * scale;
    }

private:
    HostClock::HostClock hostClock;          // host time source
    std::chrono::milliseconds startTime;     // steady time at the start
    std::chrono::milliseconds startWallTime; // wall time at the start
};

} // namespace

class TestClearingService
{
public:
    /*
     * Clearing service test fixture with two shards and a clearing service, in the lab mode unless a test secures them.
     * Every shard and the clearing service have a context of their own, the client has one too.
     */
    TestClearingService()
        : clock()
        , shardContexts(2)
        , shardServers(2)
        , clearingContext()
        , clearingService()
        , clientContext()
        , shardEndpoints(2)
        , clearingEndpoint()
        , clearingShardCount(2)
        , databasePaths()
        , journalPath()
        , keyStore(".")
        , keyNames()
        , serverKeyName("netcom-clearing-test-server")
        , sessionKey()
        , secured(false)
    {
        // the keys and the tokens need libsodium
        REQUIRE(Crypto::initialize());

        // names of the files of this test, files of an earlier run go first
        static size_t runNumber = 0;
        ++runNumber;
        const std::string prefix = "netcom-clearing-test-" + std::to_string(runNumber);
        this->databasePaths = {prefix + "-0.db", prefix + "-1.db"};
        this->journalPath = prefix + ".journal";
        this->removeFiles();
    }
    ~TestClearingService()
    {
        // services end before their contexts, then the files go
        this->stopClearing();
        this->stopShard(0);
        this->stopShard(1);
        this->removeFiles();
    }

    /*
     * Remove the databases with their WAL and shared memory files, the saga log and the key files of the test.
     */
    void removeFiles() const
    {
        // a file that does not exist is not an error here
        std::vector<std::string> paths = {this->journalPath};
        std::for_each(this->databasePaths.cbegin(),
                      this->databasePaths.cend(),
                      [&paths](const std::string &databasePath) {
                          paths.push_back(databasePath);
                          paths.push_back(databasePath + "-wal");
                          paths.push_back(databasePath + "-shm");
                      });
        std::for_each(this->keyNames.cbegin(),
                      this->keyNames.cend(),
                      [this, &paths](const std::string &keyName) {
                          paths.push_back(this->keyStore.getPublicKeyPath(keyName));
                          paths.push_back(this->keyStore.getSecretKeyPath(keyName));
                      });
        if (this->secured) {
            paths.push_back(LedgerAccess::getAccessListPath(this->keyStore.getDirectory()));
            paths.push_back(LedgerAccess::getSessionKeyPath(this->keyStore.getDirectory()));
        }
        std::for_each(paths.cbegin(), paths.cend(), [](const std::string &path) {
            [[maybe_unused]] const int result = std::remove(path.c_str());
        });
    }

    /*
     * Generate a key pair and store it in the working directory under the name, the files go at the end of the test.
     */
    void addKey(const std::string &keyName)
    {
        // a file of an earlier run is replaced
        CurveKeyPair::CurveKeyPair curveKeyPair;
        REQUIRE(CurveKeys::generate(curveKeyPair) == CurveKeys::KeyStatusType::VALID);
        REQUIRE(this->keyStore.saveKeyPair(keyName, curveKeyPair)
                == CurveKeys::KeyStatusType::VALID);
        this->keyNames.push_back(keyName);
    }

    /*
     * Secure the shards and the clearing service: key pairs, the allow-list of the clients and the session key.
     * The clearing service has the key name that the clients load, the clients are allowed by their key names.
     * A build whose maximum frame count cannot carry a ZAP request skips the test.
     */
    void writeKeyDirectory(const std::vector<std::string> &clientKeyNames)
    {
        // a CURVE request has seven frames, the ZAP handler gets none of them in a build with fewer frames
        static constexpr size_t zapRequestFrameCount = 7;
        if (Settings::MaximumFrameCount < zapRequestFrameCount) {
            SKIP("The maximum frame count of this build is below the frames of a ZAP request");
        }

        // the servers of the shards and the clearing service have key pairs
        this->secured = true;
        this->removeFiles();
        this->addKey(this->serverKeyName);
        this->addKey(std::string(LedgerSettings::CLEARING_KEY_NAME));

        // every client of the allow-list has a key pair, the clearing service is allowed with its own role
        std::vector<LedgerAccess::AccessEntry> accessEntries(1);
        accessEntries.front().ledgerRoleType = LedgerDefinitions::LedgerRoleType::CLEARING;
        accessEntries.front().keyName = std::string(LedgerSettings::CLEARING_KEY_NAME);
        std::for_each(clientKeyNames.cbegin(),
                      clientKeyNames.cend(),
                      [this, &accessEntries](const std::string &clientKeyName) {
                          this->addKey(clientKeyName);
                          LedgerAccess::AccessEntry accessEntry;
                          accessEntry.ledgerRoleType = LedgerDefinitions::LedgerRoleType::CLIENT;
                          accessEntry.keyName = clientKeyName;
                          accessEntries.push_back(accessEntry);
                      });
        REQUIRE(LedgerAccess::writeAccessList(LedgerAccess::getAccessListPath(
                                                  this->keyStore.getDirectory()),
                                              accessEntries));

        // the shards and the clearing service share the key of the sessions
        this->sessionKey = Crypto::getRandomBytes(LedgerDefinitions::SESSION_KEY_SIZE);
        REQUIRE(LedgerAccess::writeSessionKey(LedgerAccess::getSessionKeyPath(
                                                  this->keyStore.getDirectory()),
                                              this->sessionKey));
    }

    /*
     * Get the token that a login of the user would give to the connection of the key name.
     */
    [[nodiscard]] std::vector<uint8_t> getToken(const std::string &userName,
                                                const std::string &keyName) const
    {
        // a session table with the shared key issues it without the password hash
        SessionTable::SessionTable sessionTable(this->clock,
                                                this->sessionKey,
                                                LedgerSettings::SESSION_LIFETIME_MSEC);
        const std::vector<uint8_t> binding(keyName.cbegin(), keyName.cend());
        std::vector<uint8_t> token;
        std::chrono::milliseconds expiryTime = std::chrono::milliseconds::zero();
        REQUIRE(sessionTable.completeLogin(userName, true, binding, token, expiryTime)
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        return token;
    }

    /*
     * Start a shard, on the endpoint of its earlier run when it has one.
     */
    void startShard(const size_t shardIndex)
    {
        // a restarted shard keeps its endpoint and its database
        this->shardContexts.at(shardIndex).reset(new Context::Context());
        LedgerServer::LedgerServerOptions ledgerServerOptions;
        ledgerServerOptions.endpoint = this->shardEndpoints.at(shardIndex).empty()
                                           ? TestSupport::getWildcardEndpoint()
                                           : this->shardEndpoints.at(shardIndex);
        ledgerServerOptions.databasePath = this->databasePaths.at(shardIndex);
        ledgerServerOptions.shardIndex = shardIndex;
        ledgerServerOptions.shardCount = 2;
        ledgerServerOptions.secured = this->secured;
        ledgerServerOptions.keyDirectory = this->keyStore.getDirectory();
        ledgerServerOptions.keyName = this->serverKeyName;
        this->shardServers.at(shardIndex)
            .reset(new LedgerServer::LedgerServer(*this->shardContexts.at(shardIndex),
                                                  this->clock,
                                                  ledgerServerOptions));
        REQUIRE(this->shardServers.at(shardIndex)->open());
        this->shardEndpoints.at(shardIndex) = this->shardServers.at(shardIndex)->getEndpoint();
    }

    /*
     * Stop a shard, its database stays.
     */
    void stopShard(const size_t shardIndex)
    {
        // the server ends before its context
        this->shardServers.at(shardIndex).reset(nullptr);
        this->shardContexts.at(shardIndex).reset(nullptr);
    }

    /*
     * Start the clearing service on its earlier endpoint, with the saga log of the test and the first shards.
     */
    void startClearing()
    {
        // a restarted service keeps its endpoint and its saga log
        this->clearingContext.reset(new Context::Context());
        ClearingService::ClearingServiceOptions clearingServiceOptions;
        clearingServiceOptions.endpoint = this->clearingEndpoint.empty()
                                              ? TestSupport::getWildcardEndpoint()
                                              : this->clearingEndpoint;
        for (size_t shardIndex = 0; shardIndex < this->clearingShardCount; ++shardIndex) {
            clearingServiceOptions.shardEndpoints.push_back(
                std::vector<std::string>(1, this->shardEndpoints.at(shardIndex)));
        }
        clearingServiceOptions.journalPath = this->journalPath;
        clearingServiceOptions.secured = this->secured;
        clearingServiceOptions.keyDirectory = this->keyStore.getDirectory();
        clearingServiceOptions.keyName = std::string(LedgerSettings::CLEARING_KEY_NAME);
        clearingServiceOptions.serverKeyName = this->serverKeyName;
        this->clearingService.reset(new ClearingService::ClearingService(*this->clearingContext,
                                                                         this->clock,
                                                                         clearingServiceOptions));
        REQUIRE(this->clearingService->start());
        this->clearingEndpoint = this->clearingService->getEndpoint();
        REQUIRE_FALSE(this->clearingEndpoint.empty());
    }

    /*
     * Stop the clearing service, its saga log stays.
     */
    void stopClearing()
    {
        // the service ends before its context
        if (this->clearingService != nullptr) {
            this->clearingService->stop();
        }
        this->clearingService.reset(nullptr);
        this->clearingContext.reset(nullptr);
    }

    /*
     * Get the options of a client of the shards and the clearing service, the key name matters when the test is secured.
     */
    [[nodiscard]] LedgerClient::LedgerClientOptions getClientOptions(
        const std::string &keyName = std::string()) const
    {
        // one endpoint per shard and one for the clearing service
        LedgerClient::LedgerClientOptions ledgerClientOptions;
        ledgerClientOptions.secured = this->secured;
        ledgerClientOptions.keyDirectory = this->keyStore.getDirectory();
        ledgerClientOptions.keyName = keyName;
        ledgerClientOptions.serverKeyName = this->serverKeyName;
        ledgerClientOptions.shardEndpoints = {{this->shardEndpoints.at(0)},
                                              {this->shardEndpoints.at(1)}};
        ledgerClientOptions.clearingEndpoints = {this->clearingEndpoint};
        return ledgerClientOptions;
    }

    /*
     * Get a name of an account that the client routes to a shard, the number tells the names apart.
     */
    [[nodiscard]] static std::string getAccountOfShard(
        const LedgerClient::LedgerClient &ledgerClient, const size_t shardIndex, const size_t number)
    {
        // search the names of the test until the shard fits
        static constexpr size_t maximumCandidateCount = 10000;
        size_t found = 0;
        for (size_t candidate = 0; candidate < maximumCandidateCount; ++candidate) {
            const std::string accountName = "account-" + std::to_string(candidate);
            if (ledgerClient.getShardIndex(accountName) == shardIndex) {
                if (found == number) {
                    return accountName;
                }
                ++found;
            }
        }

        // two shards share the ring, so a name always exists
        FAIL("no account name for the shard");
        return {};
    }

    /*
     * Get an amount of the default currency.
     */
    [[nodiscard]] static Money::Money getEuro(const int64_t amount)
    {
        // expose the money
        return Money::Money(amount, LedgerSettings::DEFAULT_CURRENCY_CODE);
    }

    /*
     * Open an account with an amount through the client and require that it worked.
     */
    static void openAccount(LedgerClient::LedgerClient &ledgerClient,
                            const std::string &accountName,
                            const int64_t amount)
    {
        // the opening deposit is the money of the test
        LedgerClient::LedgerResult result;
        REQUIRE(ledgerClient.sendOpenAccountRequest(accountName,
                                                    getEuro(amount),
                                                    std::vector<uint8_t>(),
                                                    result)
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }

    /*
     * Get the balance and the held amount of an account through the client.
     */
    [[nodiscard]] static std::pair<int64_t, int64_t> getBalances(
        LedgerClient::LedgerClient &ledgerClient, const std::string &accountName)
    {
        // the balance request names both
        LedgerClient::LedgerResult result;
        REQUIRE(ledgerClient.sendBalanceRequest(accountName, result)
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        return {result.balance.getAmount(), result.heldAmount.getAmount()};
    }

    /*
     * Read the balance of the clearing account of a shard from its database file, a second connection of WAL.
     */
    [[nodiscard]] int64_t getClearingBalance(const size_t shardIndex) const
    {
        // the clearing account exists once the shard took part in a cross-shard transfer
        LedgerDatabase::LedgerDatabase ledgerDatabase(this->databasePaths.at(shardIndex),
                                                      LedgerClient::getShardName(shardIndex),
                                                      LedgerDefinitions::SynchronousType::FULL,
                                                      0);
        REQUIRE(ledgerDatabase.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        AccountBook::AccountState accountState;
        const LedgerDatabase::DatabaseStatusType databaseStatusType
            = ledgerDatabase.getAccountState(AccountBook::getClearingAccountName(
                                                 LedgerSettings::DEFAULT_CURRENCY_CODE),
                                             accountState);
        ledgerDatabase.close();
        if (databaseStatusType == LedgerDatabase::DatabaseStatusType::NOT_FOUND) {
            return 0;
        }
        REQUIRE(databaseStatusType == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        return accountState.balance;
    }

    /*
     * Get the number of holds that are open on a shard, read from its database file.
     */
    [[nodiscard]] uint64_t getOpenHoldCount(const size_t shardIndex) const
    {
        // a second connection reads the committed state
        LedgerDatabase::LedgerDatabase ledgerDatabase(this->databasePaths.at(shardIndex),
                                                      LedgerClient::getShardName(shardIndex),
                                                      LedgerDefinitions::SynchronousType::FULL,
                                                      0);
        REQUIRE(ledgerDatabase.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        uint64_t openHoldCount = 0;
        REQUIRE(ledgerDatabase.getOpenHoldCount(openHoldCount)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        ledgerDatabase.close();
        return openHoldCount;
    }

    /*
     * Send a transfer request as the only frame of a raw client, with the wall time of the clock of the test.
     */
    void sendTransferBytes(Socket::Socket &client,
                           const uint64_t requestId,
                           const LedgerMessages::TransferRequest &transferRequest) const
    {
        // one envelope in one frame
        const Envelope::Envelope envelope(LedgerDefinitions::fromLedgerMessageType(
                                              LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST),
                                          requestId,
                                          this->clock.getWallTime(),
                                          transferRequest.getBytes());
        REQUIRE(envelope.getValid());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(client.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Wait until a raw client receives an answer, get its request id and its entry response.
     */
    static void receiveEntryResponse(Socket::Socket &client,
                                     uint64_t &requestId,
                                     LedgerDefinitions::LedgerStatusType &ledgerStatusType,
                                     uint64_t &entryId)
    {
        // the answer is one envelope in one frame
        std::vector<zmq::message_t> frames;
        REQUIRE(TestSupport::waitFor([&client, &frames]() {
            return client.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        }));
        REQUIRE(frames.size() == size_t{1});
        Envelope::Envelope envelope;
        REQUIRE(Envelope::readEnvelope(static_cast<const uint8_t *>(frames.front().data()),
                                       frames.front().size(),
                                       envelope)
                == Definitions::MessageStatusType::DECODED);
        REQUIRE(envelope.getMessageType()
                == LedgerDefinitions::fromLedgerMessageType(
                    LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE));

        // expose the fields of the answer
        const LedgerMessages::EntryResponse entryResponse(envelope.getBody().data(),
                                                          envelope.getBody().size());
        requestId = envelope.getRequestId();
        ledgerStatusType = entryResponse.getLedgerStatusType();
        entryId = entryResponse.getEntryId();
    }

    // delete copy and move operators
    TestClearingService(const TestClearingService &other) = delete;
    TestClearingService &operator=(const TestClearingService &other) = delete;
    TestClearingService(TestClearingService &&other) noexcept = delete;
    TestClearingService &operator=(TestClearingService &&other) noexcept = delete;

protected:
    ScaledClock clock;                                                     // clock of every service
    std::vector<std::unique_ptr<Context::Context>> shardContexts;          // context of every shard
    std::vector<std::unique_ptr<LedgerServer::LedgerServer>> shardServers; // running shards
    std::unique_ptr<Context::Context> clearingContext; // context of the clearing service
    std::unique_ptr<ClearingService::ClearingService> clearingService; // running clearing service
    Context::Context clientContext;                                    // context of the clients
    std::vector<std::string> shardEndpoints; // bound endpoint of every shard
    std::string clearingEndpoint;            // bound endpoint of the clearing service
    size_t clearingShardCount; // shards that the clearing service knows, the first ones
    std::vector<std::string> databasePaths; // database file of every shard
    std::string journalPath;                // saga log
    KeyStore::KeyStore keyStore;            // key files in the working directory
    std::vector<std::string> keyNames;      // key pairs that the test stored
    std::string serverKeyName;              // key pair of the shard servers
    std::vector<uint8_t> sessionKey;        // key of the session tokens of every service
    bool secured;                           // CURVE, ZAP and sessions instead of the lab mode
};

TEST_CASE_METHOD(TestClearingService,
                 "A transfer across shards settles and the clearing accounts sum to zero",
                 "[ClearingService][testSettle]")
{
    // two shards, the service and a client
    startShard(0);
    startShard(1);
    startClearing();
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getClientOptions());
    REQUIRE(ledgerClient.open());
    const std::string fromName = getAccountOfShard(ledgerClient, 0, 0);
    const std::string toName = getAccountOfShard(ledgerClient, 1, 0);
    openAccount(ledgerClient, fromName, 1000);
    openAccount(ledgerClient, toName, 50);

    // the client is answered when the saga ends
    LedgerClient::LedgerResult result;
    REQUIRE(ledgerClient
                .sendTransferRequest(fromName, toName, getEuro(300), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(result.shardName == "clearing");
    REQUIRE(result.requestKey.size() == LedgerDefinitions::REQUEST_KEY_SIZE);
    REQUIRE(clearingService->getSettledCount() == uint64_t{1});
    REQUIRE(clearingService->getFailedCount() == uint64_t{0});
    REQUIRE(TestSupport::waitFor([this]() { return clearingService->getOpenSagaCount() == 0; }));

    // the money moved, nothing stays held
    const std::pair<int64_t, int64_t> fromBalances = getBalances(ledgerClient, fromName);
    const std::pair<int64_t, int64_t> toBalances = getBalances(ledgerClient, toName);
    REQUIRE(fromBalances.first == 700);
    REQUIRE(fromBalances.second == 0);
    REQUIRE(toBalances.first == 350);
    REQUIRE(toBalances.second == 0);
    REQUIRE(getOpenHoldCount(0) == uint64_t{0});

    // the clearing accounts of the shards cancel each other
    REQUIRE(getClearingBalance(0) == 300);
    REQUIRE(getClearingBalance(1) == -300);
    REQUIRE(getClearingBalance(0) + getClearingBalance(1) == 0);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestClearingService,
                 "A transfer to an unknown target is reversed and the hold goes back",
                 "[ClearingService][testReverseUnknownTarget]")
{
    // the target account was never opened
    startShard(0);
    startShard(1);
    startClearing();
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getClientOptions());
    REQUIRE(ledgerClient.open());
    const std::string fromName = getAccountOfShard(ledgerClient, 0, 0);
    const std::string toName = getAccountOfShard(ledgerClient, 1, 0);
    openAccount(ledgerClient, fromName, 1000);

    // the client hears the refusal of the credit, with no entry and no money
    LedgerClient::LedgerResult result;
    REQUIRE(ledgerClient
                .sendTransferRequest(fromName, toName, getEuro(300), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(result.entryId == uint64_t{0});
    REQUIRE(clearingService->getFailedCount() == uint64_t{1});
    REQUIRE(clearingService->getSettledCount() == uint64_t{0});

    // the source has all its money back, no hold stays open, no clearing money moved
    const std::pair<int64_t, int64_t> fromBalances = getBalances(ledgerClient, fromName);
    REQUIRE(fromBalances.first == 1000);
    REQUIRE(fromBalances.second == 0);
    REQUIRE(getOpenHoldCount(0) == uint64_t{0});
    REQUIRE(getClearingBalance(0) == 0);
    REQUIRE(getClearingBalance(1) == 0);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestClearingService,
                 "A transfer without funds fails at the hold",
                 "[ClearingService][testInsufficientFunds]")
{
    // the source holds less than the amount
    startShard(0);
    startShard(1);
    startClearing();
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getClientOptions());
    REQUIRE(ledgerClient.open());
    const std::string fromName = getAccountOfShard(ledgerClient, 0, 0);
    const std::string toName = getAccountOfShard(ledgerClient, 1, 0);
    openAccount(ledgerClient, fromName, 100);
    openAccount(ledgerClient, toName, 0);
    LedgerClient::LedgerResult result;
    REQUIRE(ledgerClient
                .sendTransferRequest(fromName, toName, getEuro(101), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);
    REQUIRE(clearingService->getFailedCount() == uint64_t{1});
    REQUIRE(getBalances(ledgerClient, fromName).first == 100);
    REQUIRE(getBalances(ledgerClient, toName).first == 0);
    REQUIRE(getClearingBalance(0) == 0);
    REQUIRE(getClearingBalance(1) == 0);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestClearingService,
                 "A transfer with an unknown source fails at the hold",
                 "[ClearingService][testUnknownSource]")
{
    // the source account was never opened
    startShard(0);
    startShard(1);
    startClearing();
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getClientOptions());
    REQUIRE(ledgerClient.open());
    const std::string fromName = getAccountOfShard(ledgerClient, 0, 0);
    const std::string toName = getAccountOfShard(ledgerClient, 1, 0);
    openAccount(ledgerClient, toName, 10);
    LedgerClient::LedgerResult result;
    REQUIRE(ledgerClient
                .sendTransferRequest(fromName, toName, getEuro(5), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(getBalances(ledgerClient, toName).first == 10);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestClearingService,
                 "A client retry with the same request key is answered once",
                 "[ClearingService][testDuplicateRetry]")
{
    // a first transfer with a key of our own
    startShard(0);
    startShard(1);
    startClearing();
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getClientOptions());
    REQUIRE(ledgerClient.open());
    const std::string fromName = getAccountOfShard(ledgerClient, 0, 0);
    const std::string toName = getAccountOfShard(ledgerClient, 1, 0);
    openAccount(ledgerClient, fromName, 1000);
    openAccount(ledgerClient, toName, 0);
    const std::vector<uint8_t> requestKey(LedgerDefinitions::REQUEST_KEY_SIZE, 0x33);
    LedgerClient::LedgerResult firstResult;
    REQUIRE(ledgerClient.sendTransferRequest(fromName, toName, getEuro(200), requestKey, firstResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);

    // the retry gets the logged outcome and starts no new saga
    LedgerClient::LedgerResult secondResult;
    REQUIRE(
        ledgerClient.sendTransferRequest(fromName, toName, getEuro(200), requestKey, secondResult)
        == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(secondResult.entryId == firstResult.entryId);
    REQUIRE(secondResult.balance.getAmount() == firstResult.balance.getAmount());
    REQUIRE(clearingService->getSettledCount() == uint64_t{1});
    REQUIRE(getBalances(ledgerClient, fromName).first == 800);
    REQUIRE(getBalances(ledgerClient, toName).first == 200);

    // another amount under the same key is a different request
    LedgerClient::LedgerResult otherResult;
    REQUIRE(ledgerClient.sendTransferRequest(fromName, toName, getEuro(201), requestKey, otherResult)
            == LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST);
    REQUIRE(getBalances(ledgerClient, fromName).first == 800);

    // a fresh key makes a second transfer
    LedgerClient::LedgerResult thirdResult;
    REQUIRE(ledgerClient.sendTransferRequest(fromName,
                                             toName,
                                             getEuro(200),
                                             std::vector<uint8_t>(),
                                             thirdResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(clearingService->getSettledCount() == uint64_t{2});
    REQUIRE(getBalances(ledgerClient, toName).first == 400);
    REQUIRE(getClearingBalance(0) + getClearingBalance(1) == 0);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestClearingService,
                 "A transfer that is refused for its content never starts a saga",
                 "[ClearingService][testInvalidTransfer]")
{
    // an amount that is not positive
    startShard(0);
    startShard(1);
    startClearing();
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getClientOptions());
    REQUIRE(ledgerClient.open());
    const std::string fromName = getAccountOfShard(ledgerClient, 0, 0);
    const std::string toName = getAccountOfShard(ledgerClient, 1, 0);
    openAccount(ledgerClient, fromName, 100);
    openAccount(ledgerClient, toName, 0);
    LedgerClient::LedgerResult result;
    REQUIRE(ledgerClient
                .sendTransferRequest(fromName, toName, getEuro(0), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(ledgerClient
                .sendTransferRequest(fromName, toName, getEuro(-5), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(clearingService->getOpenSagaCount() == uint64_t{0});
    REQUIRE(clearingService->getSettledCount() == uint64_t{0});
    REQUIRE(clearingService->getFailedCount() == uint64_t{0});
    REQUIRE(getBalances(ledgerClient, fromName).first == 100);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestClearingService,
                 "A clearing service that restarts mid-saga resumes it and the outcome comes once",
                 "[ClearingService][testRestartMidSaga]")
{
    // the shard of the target is down, so the saga holds the money and waits for the credit
    startShard(0);
    startShard(1);
    startClearing();
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getClientOptions());
    REQUIRE(ledgerClient.open());
    const std::string fromName = getAccountOfShard(ledgerClient, 0, 0);
    const std::string toName = getAccountOfShard(ledgerClient, 1, 0);
    openAccount(ledgerClient, fromName, 1000);
    openAccount(ledgerClient, toName, 20);
    stopShard(1);
    const std::vector<uint8_t> requestKey(LedgerDefinitions::REQUEST_KEY_SIZE, 0x77);
    LedgerClient::LedgerResult firstResult;
    REQUIRE(ledgerClient.sendTransferRequest(fromName, toName, getEuro(400), requestKey, firstResult)
            == LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN);
    REQUIRE(firstResult.requestKey == requestKey);
    REQUIRE(clearingService->getOpenSagaCount() == uint64_t{1});
    REQUIRE(getOpenHoldCount(0) == uint64_t{1});

    // the service dies with the saga open and the saga log keeps it
    stopClearing();
    startShard(1);
    startClearing();
    REQUIRE(clearingService->getResumedCount() == uint64_t{1});

    // the saga ends by itself, with the credit once
    REQUIRE(TestSupport::waitFor([this]() { return clearingService->getSettledCount() == 1; }));
    LedgerClient::LedgerClient otherClient(clientContext, clock, getClientOptions());
    REQUIRE(otherClient.open());
    LedgerClient::LedgerResult secondResult;
    REQUIRE(otherClient.sendTransferRequest(fromName, toName, getEuro(400), requestKey, secondResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(clearingService->getSettledCount() == uint64_t{1});
    REQUIRE(getBalances(otherClient, fromName).first == 600);
    REQUIRE(getBalances(otherClient, fromName).second == 0);
    REQUIRE(getBalances(otherClient, toName).first == 420);
    REQUIRE(getOpenHoldCount(0) == uint64_t{0});
    REQUIRE(getClearingBalance(0) + getClearingBalance(1) == 0);
    otherClient.close();
    ledgerClient.close();
}

TEST_CASE_METHOD(TestClearingService,
                 "A restart after the end resumes nothing and still answers the retry",
                 "[ClearingService][testRestartAfterEnd]")
{
    // one settled transfer and one reversed one
    startShard(0);
    startShard(1);
    startClearing();
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getClientOptions());
    REQUIRE(ledgerClient.open());
    const std::string fromName = getAccountOfShard(ledgerClient, 0, 0);
    const std::string toName = getAccountOfShard(ledgerClient, 1, 0);
    const std::string missingName = getAccountOfShard(ledgerClient, 1, 1);
    openAccount(ledgerClient, fromName, 1000);
    openAccount(ledgerClient, toName, 0);
    const std::vector<uint8_t> settledKey(LedgerDefinitions::REQUEST_KEY_SIZE, 0x01);
    const std::vector<uint8_t> reversedKey(LedgerDefinitions::REQUEST_KEY_SIZE, 0x02);
    LedgerClient::LedgerResult settledResult;
    REQUIRE(
        ledgerClient.sendTransferRequest(fromName, toName, getEuro(100), settledKey, settledResult)
        == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    LedgerClient::LedgerResult reversedResult;
    REQUIRE(ledgerClient.sendTransferRequest(fromName,
                                             missingName,
                                             getEuro(100),
                                             reversedKey,
                                             reversedResult)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);

    // the new service has no open saga but remembers both outcomes
    stopClearing();
    startClearing();
    REQUIRE(clearingService->getResumedCount() == uint64_t{0});
    REQUIRE(clearingService->getOpenSagaCount() == uint64_t{0});
    LedgerClient::LedgerClient otherClient(clientContext, clock, getClientOptions());
    REQUIRE(otherClient.open());
    LedgerClient::LedgerResult retryResult;
    REQUIRE(otherClient.sendTransferRequest(fromName, toName, getEuro(100), settledKey, retryResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(retryResult.entryId == settledResult.entryId);
    REQUIRE(otherClient
                .sendTransferRequest(fromName, missingName, getEuro(100), reversedKey, retryResult)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(getBalances(otherClient, fromName).first == 900);
    REQUIRE(getBalances(otherClient, toName).first == 100);
    otherClient.close();
    ledgerClient.close();
}

TEST_CASE_METHOD(TestClearingService,
                 "Many transfers in a row keep the money conserved",
                 "[ClearingService][testManyTransfers]")
{
    // transfers in both directions between the shards
    startShard(0);
    startShard(1);
    startClearing();
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getClientOptions());
    REQUIRE(ledgerClient.open());
    const std::string firstName = getAccountOfShard(ledgerClient, 0, 0);
    const std::string secondName = getAccountOfShard(ledgerClient, 1, 0);
    openAccount(ledgerClient, firstName, 1000);
    openAccount(ledgerClient, secondName, 1000);
    static constexpr size_t roundCount = 10;
    static constexpr int64_t firstAmount = 10;
    for (size_t round = 0; round < roundCount; ++round) {
        LedgerClient::LedgerResult result;
        const bool forward = round % 2 == 0;
        REQUIRE(ledgerClient.sendTransferRequest(forward ? firstName : secondName,
                                                 forward ? secondName : firstName,
                                                 getEuro(firstAmount + static_cast<int64_t>(round)),
                                                 std::vector<uint8_t>(),
                                                 result)
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }
    REQUIRE(clearingService->getSettledCount() == roundCount);
    const int64_t total = getBalances(ledgerClient, firstName).first
                          + getBalances(ledgerClient, secondName).first;
    REQUIRE(total == 2000);
    REQUIRE(getClearingBalance(0) + getClearingBalance(1) == 0);
    REQUIRE(getOpenHoldCount(0) == uint64_t{0});
    REQUIRE(getOpenHoldCount(1) == uint64_t{0});
    ledgerClient.close();
}

TEST_CASE_METHOD(TestClearingService,
                 "A retry during an open saga waits for its end and every request is answered once",
                 "[ClearingService][testJoinOpenSaga]")
{
    // the shard of the target is down, so the saga holds the money and waits for the credit
    startShard(0);
    startShard(1);
    startClearing();
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getClientOptions());
    REQUIRE(ledgerClient.open());
    const std::string fromName = getAccountOfShard(ledgerClient, 0, 0);
    const std::string toName = getAccountOfShard(ledgerClient, 1, 0);
    openAccount(ledgerClient, fromName, 1000);
    openAccount(ledgerClient, toName, 0);
    stopShard(1);

    // a raw client sends the transfer, then its retry under another request id while the saga is open
    Socket::Socket client(clientContext, Definitions::SocketType::DEALER, "client");
    REQUIRE(client.open(SocketOptions::SocketOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(client.connect(clearingEndpoint) == Definitions::SocketStatusType::CONNECTED);
    const std::vector<uint8_t> requestKey(LedgerDefinitions::REQUEST_KEY_SIZE, 0x55);
    const LedgerMessages::TransferRequest transferRequest(requestKey,
                                                          fromName,
                                                          toName,
                                                          getEuro(250),
                                                          std::vector<uint8_t>());
    sendTransferBytes(client, 1, transferRequest);
    REQUIRE(TestSupport::waitFor([this]() { return clearingService->getOpenSagaCount() == 1; }));
    sendTransferBytes(client, 2, transferRequest);

    // a refused request behind the retry is answered at once, so the retry is waiting by then
    const LedgerMessages::TransferRequest
        invalidRequest(std::vector<uint8_t>(LedgerDefinitions::REQUEST_KEY_SIZE, 0x56),
                       fromName,
                       toName,
                       getEuro(0),
                       std::vector<uint8_t>());
    sendTransferBytes(client, 3, invalidRequest);
    uint64_t requestId = 0;
    LedgerDefinitions::LedgerStatusType ledgerStatusType
        = LedgerDefinitions::LedgerStatusType::UNKNOWN;
    uint64_t entryId = 0;
    receiveEntryResponse(client, requestId, ledgerStatusType, entryId);
    REQUIRE(requestId == uint64_t{3});
    REQUIRE(ledgerStatusType == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(clearingService->getOpenSagaCount() == uint64_t{1});

    // the shard comes back, the saga settles once and both waiting requests get the same answer
    startShard(1);
    uint64_t firstRequestId = 0;
    uint64_t firstEntryId = 0;
    receiveEntryResponse(client, firstRequestId, ledgerStatusType, firstEntryId);
    REQUIRE(ledgerStatusType == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    uint64_t secondRequestId = 0;
    uint64_t secondEntryId = 0;
    receiveEntryResponse(client, secondRequestId, ledgerStatusType, secondEntryId);
    REQUIRE(ledgerStatusType == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(firstRequestId + secondRequestId == uint64_t{3});
    REQUIRE(firstEntryId == secondEntryId);
    REQUIRE(firstEntryId > uint64_t{0});
    REQUIRE(clearingService->getSettledCount() == uint64_t{1});
    REQUIRE(getBalances(ledgerClient, fromName).first == 750);
    REQUIRE(getBalances(ledgerClient, toName).first == 250);
    REQUIRE(getClearingBalance(0) + getClearingBalance(1) == 0);
    client.close();
    ledgerClient.close();
}

TEST_CASE_METHOD(TestClearingService,
                 "A saga whose shard is missing is reported stuck once, kept open and ends later",
                 "[ClearingService][testStuckSaga]")
{
    // the saga holds the money and waits for the credit on the stopped shard of the target
    startShard(0);
    startShard(1);
    startClearing();
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getClientOptions());
    REQUIRE(ledgerClient.open());
    const std::string fromName = getAccountOfShard(ledgerClient, 0, 0);
    const std::string toName = getAccountOfShard(ledgerClient, 1, 0);
    openAccount(ledgerClient, fromName, 1000);
    openAccount(ledgerClient, toName, 0);
    stopShard(1);
    const std::vector<uint8_t> requestKey(LedgerDefinitions::REQUEST_KEY_SIZE, 0x66);
    LedgerClient::LedgerResult result;
    REQUIRE(ledgerClient.sendTransferRequest(fromName, toName, getEuro(500), requestKey, result)
            == LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN);
    REQUIRE(getOpenHoldCount(0) == uint64_t{1});

    // a service without the shard of the target resumes the saga and reports it stuck, once
    stopClearing();
    clearingShardCount = 1;
    startClearing();
    REQUIRE(clearingService->getResumedCount() == uint64_t{1});
    REQUIRE(TestSupport::waitFor([this]() { return clearingService->getStuckCount() == 1; }));
    REQUIRE(clearingService->getOpenSagaCount() == uint64_t{1});
    REQUIRE(clearingService->getSettledCount() == uint64_t{0});
    REQUIRE(clearingService->getFailedCount() == uint64_t{0});
    REQUIRE(getOpenHoldCount(0) == uint64_t{1});

    // the operator fixes the shard list and the saga settles with the credit once
    stopClearing();
    clearingShardCount = 2;
    startShard(1);
    startClearing();
    REQUIRE(TestSupport::waitFor([this]() { return clearingService->getSettledCount() == 1; }));
    REQUIRE(clearingService->getStuckCount() == uint64_t{0});
    REQUIRE(getBalances(ledgerClient, fromName).first == 500);
    REQUIRE(getBalances(ledgerClient, fromName).second == 0);
    REQUIRE(getBalances(ledgerClient, toName).first == 500);
    REQUIRE(getOpenHoldCount(0) == uint64_t{0});
    REQUIRE(getClearingBalance(0) + getClearingBalance(1) == 0);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestClearingService,
                 "A secured clearing service checks the session and the owner of the source",
                 "[ClearingService][testSecured]")
{
    // keys, the allow-list and the session key of two clients, the services run secured
    const std::string aliceKeyName = "netcom-clearing-test-alice";
    const std::string malloryKeyName = "netcom-clearing-test-mallory";
    writeKeyDirectory({aliceKeyName, malloryKeyName});
    startShard(0);
    startShard(1);
    startClearing();

    // alice opens two accounts with her session and moves money between the shards
    LedgerClient::LedgerClient aliceClient(clientContext, clock, getClientOptions(aliceKeyName));
    REQUIRE(aliceClient.open());
    const std::vector<uint8_t> aliceToken = getToken("alice", aliceKeyName);
    aliceClient.setToken(aliceToken);
    const std::string fromName = getAccountOfShard(aliceClient, 0, 0);
    const std::string toName = getAccountOfShard(aliceClient, 1, 0);
    openAccount(aliceClient, fromName, 1000);
    openAccount(aliceClient, toName, 0);
    LedgerClient::LedgerResult result;
    REQUIRE(aliceClient
                .sendTransferRequest(fromName, toName, getEuro(100), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(clearingService->getSettledCount() == uint64_t{1});

    // mallory has a session of her own but the source is not hers, the shard refuses the hold
    LedgerClient::LedgerClient malloryClient(clientContext, clock, getClientOptions(malloryKeyName));
    REQUIRE(malloryClient.open());
    malloryClient.setToken(getToken("mallory", malloryKeyName));
    REQUIRE(malloryClient
                .sendTransferRequest(fromName, toName, getEuro(100), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED);
    REQUIRE(clearingService->getFailedCount() == uint64_t{1});

    // without a token, and with the token of alice on her own key, mallory starts no saga
    malloryClient.setToken(std::vector<uint8_t>());
    REQUIRE(malloryClient
                .sendTransferRequest(fromName, toName, getEuro(100), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    malloryClient.setToken(aliceToken);
    REQUIRE(malloryClient
                .sendTransferRequest(fromName, toName, getEuro(100), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    REQUIRE(clearingService->getFailedCount() == uint64_t{1});
    REQUIRE(clearingService->getOpenSagaCount() == uint64_t{0});

    // only the transfer of alice moved money
    REQUIRE(getBalances(aliceClient, fromName).first == 900);
    REQUIRE(getBalances(aliceClient, fromName).second == 0);
    REQUIRE(getBalances(aliceClient, toName).first == 100);
    REQUIRE(getOpenHoldCount(0) == uint64_t{0});
    REQUIRE(getClearingBalance(0) + getClearingBalance(1) == 0);
    malloryClient.close();
    aliceClient.close();
}
