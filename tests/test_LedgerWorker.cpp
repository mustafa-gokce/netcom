#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/AccountBook.h"
#include "../apps/ledger/include/LedgerDatabase.h"
#include "../apps/ledger/include/LedgerMessages.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../apps/ledger/include/LedgerWorker.h"
#include "../core/include/Settings.h"
#include "../patterns/include/ShardMap.h"
#include "../security/include/Crypto.h"
#include "../tests/MockClock.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Answer of the worker to one request: the status that the pool sees and the envelope of the response.
 */
struct WorkerReply
{
    Definitions::MessageStatusType messageStatusType
        = Definitions::MessageStatusType::UNKNOWN; // status that the worker returned
    Envelope::Envelope envelope;                   // envelope of the response, empty without one
};

} // namespace

class TestLedgerWorker
{
public:
    /*
     * Ledger worker test fixture.
     */
    TestLedgerWorker()
        : mockClock(4000ms, 1000000ms)
        , databasePath("netcom_test_ledger_worker.db")
        , sessionKey()
        , ledgerWorker(nullptr)
        , aliceName("alice")
        , bobName("bob")
        , carolAccount("acarol")
        , daveAccount("bdave")
        , firstShardName("shard-0")
        , requestIdCounter(0)
        , requestKeyCounter(0)
    {
        // the tests need libsodium for the keys and the hashes
        REQUIRE(Crypto::initialize());
        this->sessionKey = Crypto::getRandomBytes(LedgerDefinitions::SESSION_KEY_SIZE);

        // start without files of an earlier run
        this->removeFiles();
    }
    ~TestLedgerWorker()
    {
        // close the worker before its files go
        this->ledgerWorker.reset(nullptr);
        this->removeFiles();
    }

    /*
     * Remove the files of the fixture, with the WAL and shared memory files of the databases.
     */
    void removeFiles() const
    {
        // a file that does not exist is not an error here
        const std::vector<std::string> paths(
            {this->databasePath, this->databasePath + "-wal", this->databasePath + "-shm"});
        std::for_each(paths.cbegin(), paths.cend(), [](const std::string &path) {
            [[maybe_unused]] const int result = std::remove(path.c_str());
        });
    }

    /*
     * Get the options of a worker with the roles of the tests.
     */
    [[nodiscard]] LedgerWorker::LedgerWorkerOptions getOptions(const bool secured,
                                                               const size_t connectionCount,
                                                               const uint64_t maximumPageCount,
                                                               const size_t shardCount) const
    {
        // alice and bob are clients, the others have the roles of the other programs
        LedgerWorker::LedgerWorkerOptions ledgerWorkerOptions;
        ledgerWorkerOptions.databasePath = this->databasePath;
        ledgerWorkerOptions.shardName = "shard-0";
        ledgerWorkerOptions.connectionCount = connectionCount;
        ledgerWorkerOptions.synchronousType = LedgerDefinitions::SynchronousType::NORMAL;
        ledgerWorkerOptions.maximumPageCount = maximumPageCount;
        ledgerWorkerOptions.secured = secured;
        ledgerWorkerOptions.sessionKey = this->sessionKey;
        ledgerWorkerOptions.roles["alice"] = LedgerDefinitions::LedgerRoleType::CLIENT;
        ledgerWorkerOptions.roles["bob"] = LedgerDefinitions::LedgerRoleType::CLIENT;
        ledgerWorkerOptions.roles["clearing"] = LedgerDefinitions::LedgerRoleType::CLEARING;
        ledgerWorkerOptions.roles["auditor"] = LedgerDefinitions::LedgerRoleType::AUDITOR;
        ledgerWorkerOptions.shardCount = shardCount;

        // expose the options
        return ledgerWorkerOptions;
    }

    /*
     * Create and open a worker.
     */
    void openWorker(const bool secured = false,
                    const size_t connectionCount = 1,
                    const uint64_t maximumPageCount = 0,
                    const size_t shardCount = 0)
    {
        // the worker before this one is closed first
        this->ledgerWorker.reset(nullptr);
        this->ledgerWorker.reset(new LedgerWorker::LedgerWorker(this->mockClock,
                                                                this->getOptions(secured,
                                                                                 connectionCount,
                                                                                 maximumPageCount,
                                                                                 shardCount)));
        REQUIRE(this->ledgerWorker->open());
    }

    /*
     * Store a user with the hash of a password through a connection of its own.
     */
    void addUser(const std::string &userName, const std::string &password) const
    {
        // hash first, the transaction is short
        std::string passwordHash;
        REQUIRE(Crypto::hashPassword(password, passwordHash));
        LedgerDatabase::LedgerDatabase ledgerDatabase(this->databasePath,
                                                      firstShardName,
                                                      LedgerDefinitions::SynchronousType::NORMAL,
                                                      0);
        REQUIRE(ledgerDatabase.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        REQUIRE(ledgerDatabase.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        REQUIRE(ledgerDatabase.storeUser(userName, passwordHash)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        REQUIRE(ledgerDatabase.commitTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        ledgerDatabase.close();
    }

    /*
     * Get a request key that no earlier call returned.
     */
    [[nodiscard]] std::vector<uint8_t> getRequestKey()
    {
        // the counter fills the first bytes, the rest stays zero
        ++this->requestKeyCounter;
        std::vector<uint8_t> requestKey(LedgerDefinitions::REQUEST_KEY_SIZE, 0);
        requestKey.at(0) = static_cast<uint8_t>(this->requestKeyCounter & 0xFF);
        requestKey.at(1) = static_cast<uint8_t>((this->requestKeyCounter >> 8) & 0xFF);
        requestKey.at(2) = static_cast<uint8_t>((this->requestKeyCounter >> 16) & 0xFF);

        // expose the key
        return requestKey;
    }

    /*
     * Get an amount of the euro in minor units.
     */
    [[nodiscard]] static Money::Money getEuro(const int64_t amount)
    {
        // expose the money
        return Money::Money(amount, "EUR");
    }

    /*
     * Send a request to the worker as a user of the ZAP and get its reply.
     */
    [[nodiscard]] WorkerReply send(const std::string &userId,
                                   const uint16_t messageType,
                                   const std::vector<uint8_t> &body,
                                   const std::chrono::milliseconds sentTime)
    {
        // every request has its own id
        ++this->requestIdCounter;
        ServerHandler::PeerRequest peerRequest;
        peerRequest.routingId = std::vector<uint8_t>({1, 2, 3});
        peerRequest.envelope = Envelope::Envelope(messageType,
                                                  this->requestIdCounter,
                                                  sentTime,
                                                  body);
        REQUIRE(peerRequest.envelope.getValid());
        peerRequest.userId = userId;

        // the answer carries the request id of the request
        WorkerReply workerReply;
        std::vector<uint8_t> response;
        workerReply.messageStatusType = this->ledgerWorker->onReceivedRequest(peerRequest, response);
        if (workerReply.messageStatusType == Definitions::MessageStatusType::DECODED) {
            REQUIRE_FALSE(response.empty());
            REQUIRE(Envelope::readEnvelope(response.data(), response.size(), workerReply.envelope)
                    == Definitions::MessageStatusType::DECODED);
            REQUIRE(workerReply.envelope.getRequestId() == this->requestIdCounter);
        } else {
            REQUIRE(response.empty());
        }

        // expose the reply
        return workerReply;
    }

    /*
     * Send a message of a type with the current wall time of the clock.
     */
    [[nodiscard]] WorkerReply ask(const std::string &userId,
                                  const LedgerDefinitions::LedgerMessageType ledgerMessageType,
                                  const ControlMessages::GenericMessage &message)
    {
        // the message must have been built
        REQUIRE(message.getValid());
        return this->send(userId,
                          LedgerDefinitions::fromLedgerMessageType(ledgerMessageType),
                          message.getBytes(),
                          this->mockClock.getWallTime());
    }

    /*
     * Get the entry response of a reply that must be one.
     */
    [[nodiscard]] static LedgerMessages::EntryResponse getEntry(const WorkerReply &workerReply)
    {
        // reply must be an entry response
        REQUIRE(workerReply.messageStatusType == Definitions::MessageStatusType::DECODED);
        REQUIRE(workerReply.envelope.getMessageType()
                == LedgerDefinitions::fromLedgerMessageType(
                    LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE));
        const LedgerMessages::EntryResponse entryResponse(workerReply.envelope.getBody().data(),
                                                          workerReply.envelope.getBody().size());
        REQUIRE(entryResponse.getValid());
        return entryResponse;
    }

    /*
     * Open an account and get the status.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType openAccount(const std::string &userId,
                                                                  const std::vector<uint8_t> &token,
                                                                  const std::string &accountName,
                                                                  const int64_t amount)
    {
        // send with a new key
        return getEntry(this->ask(userId,
                                  LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
                                  LedgerMessages::OpenAccountRequest(this->getRequestKey(),
                                                                     accountName,
                                                                     getEuro(amount),
                                                                     token)))
            .getLedgerStatusType();
    }

    /*
     * Deposit into an account and get the response.
     */
    [[nodiscard]] LedgerMessages::EntryResponse deposit(const std::string &userId,
                                                        const std::vector<uint8_t> &token,
                                                        const std::string &accountName,
                                                        const int64_t amount)
    {
        // send with a new key
        return getEntry(this->ask(userId,
                                  LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST,
                                  LedgerMessages::DepositRequest(this->getRequestKey(),
                                                                 accountName,
                                                                 getEuro(amount),
                                                                 token)));
    }

    /*
     * Transfer between accounts and get the response.
     */
    [[nodiscard]] LedgerMessages::EntryResponse transfer(const std::string &userId,
                                                         const std::vector<uint8_t> &token,
                                                         const std::string &fromAccountName,
                                                         const std::string &toAccountName,
                                                         const int64_t amount)
    {
        // send with a new key
        return getEntry(this->ask(userId,
                                  LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST,
                                  LedgerMessages::TransferRequest(this->getRequestKey(),
                                                                  fromAccountName,
                                                                  toAccountName,
                                                                  getEuro(amount),
                                                                  token)));
    }

    /*
     * Ask for the balance of an account and get the response.
     */
    [[nodiscard]] LedgerMessages::BalanceResponse getBalance(const std::string &userId,
                                                             const std::vector<uint8_t> &token,
                                                             const std::string &accountName)
    {
        // reply must be a balance response
        const WorkerReply workerReply
            = this->ask(userId,
                        LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST,
                        LedgerMessages::BalanceRequest(accountName, token));
        REQUIRE(workerReply.messageStatusType == Definitions::MessageStatusType::DECODED);
        REQUIRE(workerReply.envelope.getMessageType()
                == LedgerDefinitions::fromLedgerMessageType(
                    LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE));
        const LedgerMessages::BalanceResponse balanceResponse(workerReply.envelope.getBody().data(),
                                                              workerReply.envelope.getBody().size());
        REQUIRE(balanceResponse.getValid());
        return balanceResponse;
    }

    /*
     * Ask for a page of the statement of an account and get the response.
     */
    [[nodiscard]] LedgerMessages::StatementResponse getStatement(const std::string &userId,
                                                                 const std::vector<uint8_t> &token,
                                                                 const std::string &accountName,
                                                                 const uint64_t afterEntryId,
                                                                 const uint32_t lineCount)
    {
        // reply must be a statement response
        const WorkerReply workerReply = this->ask(
            userId,
            LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST,
            LedgerMessages::StatementRequest(accountName, afterEntryId, lineCount, token));
        REQUIRE(workerReply.messageStatusType == Definitions::MessageStatusType::DECODED);
        REQUIRE(workerReply.envelope.getMessageType()
                == LedgerDefinitions::fromLedgerMessageType(
                    LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE));
        const LedgerMessages::StatementResponse
            statementResponse(workerReply.envelope.getBody().data(),
                              workerReply.envelope.getBody().size());
        REQUIRE(statementResponse.getValid());
        return statementResponse;
    }

    /*
     * Ask for a range of audit records and get the response.
     */
    [[nodiscard]] LedgerMessages::AuditRangeResponse getAuditRange(const std::string &userId,
                                                                   const uint64_t firstSequence,
                                                                   const uint64_t lastSequence)
    {
        // reply must be an audit range response
        const WorkerReply workerReply
            = this->ask(userId,
                        LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST,
                        LedgerMessages::AuditRangeRequest(firstSequence, lastSequence));
        REQUIRE(workerReply.messageStatusType == Definitions::MessageStatusType::DECODED);
        REQUIRE(workerReply.envelope.getMessageType()
                == LedgerDefinitions::fromLedgerMessageType(
                    LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE));
        const LedgerMessages::AuditRangeResponse
            auditRangeResponse(workerReply.envelope.getBody().data(),
                               workerReply.envelope.getBody().size());
        REQUIRE(auditRangeResponse.getValid());
        return auditRangeResponse;
    }

    /*
     * Log a user in and get the response.
     */
    [[nodiscard]] LedgerMessages::LoginResponse login(const std::string &userId,
                                                      const std::string &userName,
                                                      const std::string &password)
    {
        // reply must be a login response
        const WorkerReply workerReply = this->ask(userId,
                                                  LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST,
                                                  LedgerMessages::LoginRequest(userName, password));
        REQUIRE(workerReply.messageStatusType == Definitions::MessageStatusType::DECODED);
        REQUIRE(workerReply.envelope.getMessageType()
                == LedgerDefinitions::fromLedgerMessageType(
                    LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE));
        const LedgerMessages::LoginResponse loginResponse(workerReply.envelope.getBody().data(),
                                                          workerReply.envelope.getBody().size());
        REQUIRE(loginResponse.getValid());
        return loginResponse;
    }

    /*
     * Read the totals of every currency and the repeated requests of the database through a connection of its own.
     */
    void checkInvariants(const uint64_t expectedPostedCount) const
    {
        // the money of the shard is conserved, and no request posted two entries
        LedgerDatabase::LedgerDatabase ledgerDatabase(this->databasePath,
                                                      firstShardName,
                                                      LedgerDefinitions::SynchronousType::NORMAL,
                                                      0);
        REQUIRE(ledgerDatabase.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        std::map<std::string, int64_t> currencyTotals;
        REQUIRE(ledgerDatabase.getCurrencyTotals(currencyTotals)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        std::for_each(currencyTotals.cbegin(),
                      currencyTotals.cend(),
                      [](const std::pair<const std::string, int64_t> &currencyTotal) {
                          CAPTURE(currencyTotal.first);
                          REQUIRE(currencyTotal.second == 0);
                      });
        uint64_t repeatedRequestCount = 1;
        REQUIRE(ledgerDatabase.getRepeatedRequestCount(repeatedRequestCount)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        REQUIRE(repeatedRequestCount == static_cast<uint64_t>(0));
        uint64_t headSequence = 0;
        std::vector<uint8_t> headHash;
        REQUIRE(ledgerDatabase.getAuditHead(headSequence, headHash)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        REQUIRE(headSequence == expectedPostedCount);
        ledgerDatabase.close();
    }

    // delete copy and move operators
    TestLedgerWorker(const TestLedgerWorker &other) = delete;
    TestLedgerWorker &operator=(const TestLedgerWorker &other) = delete;
    TestLedgerWorker(TestLedgerWorker &&other) noexcept = delete;
    TestLedgerWorker &operator=(TestLedgerWorker &&other) noexcept = delete;

protected:
    MockClock::MockClock mockClock;                           // clock of the worker
    const std::string databasePath;                           // database file of a test
    std::vector<uint8_t> sessionKey;                          // key of the session tokens
    std::unique_ptr<LedgerWorker::LedgerWorker> ledgerWorker; // worker under test
    const std::string aliceName;      // name of a user, an account and a ZAP user id
    const std::string bobName;        // name of another user and account
    const std::string carolAccount;   // account of the first user
    const std::string daveAccount;    // account of the second user
    const std::string firstShardName; // name of the shard of the tests
    uint64_t requestIdCounter;        // request id of the last request
    uint32_t requestKeyCounter;       // counter of the request keys
};

TEST_CASE_METHOD(TestLedgerWorker,
                 "Worker refuses a wrong open and a request while closed",
                 "[LedgerWorker][testOpen]")
{
    // a worker without a connection or without its session key does not open
    LedgerWorker::LedgerWorkerOptions noConnectionOptions = getOptions(false, 0, 0, 0);
    LedgerWorker::LedgerWorker noConnectionWorker(mockClock, noConnectionOptions);
    REQUIRE_FALSE(noConnectionWorker.open());
    LedgerWorker::LedgerWorkerOptions noKeyOptions = getOptions(true, 1, 0, 0);
    noKeyOptions.sessionKey.clear();
    LedgerWorker::LedgerWorker noKeyWorker(mockClock, noKeyOptions);
    REQUIRE_FALSE(noKeyWorker.open());

    // a database in a directory that does not exist does not open
    LedgerWorker::LedgerWorkerOptions noFileOptions = getOptions(false, 2, 0, 0);
    noFileOptions.databasePath = "netcom_test_no_such_directory/ledger.db";
    LedgerWorker::LedgerWorker noFileWorker(mockClock, noFileOptions);
    REQUIRE_FALSE(noFileWorker.open());

    // a worker that is not open says busy to the pool, which answers with an error response
    ledgerWorker.reset(new LedgerWorker::LedgerWorker(mockClock, getOptions(false, 1, 0, 0)));
    const WorkerReply closedReply
        = send("",
               LedgerDefinitions::fromLedgerMessageType(
                   LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST),
               LedgerMessages::BalanceRequest("alice", std::vector<uint8_t>()).getBytes(),
               mockClock.getWallTime());
    REQUIRE(closedReply.messageStatusType == Definitions::MessageStatusType::BUSY);

    // it opens, answers, closes and says busy again
    REQUIRE(ledgerWorker->open());
    REQUIRE(ledgerWorker->open());
    REQUIRE(ledgerWorker->getShardName() == "shard-0");
    REQUIRE(openAccount("", std::vector<uint8_t>(), "alice", 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    ledgerWorker->close();
    const WorkerReply afterCloseReply
        = send("",
               LedgerDefinitions::fromLedgerMessageType(
                   LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST),
               LedgerMessages::BalanceRequest("alice", std::vector<uint8_t>()).getBytes(),
               mockClock.getWallTime());
    REQUIRE(afterCloseReply.messageStatusType == Definitions::MessageStatusType::BUSY);
    ledgerWorker->maintain();
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Worker posts the operations of a client and answers with entries and balances",
                 "[LedgerWorker][testOperations]")
{
    // open two accounts, the first with money
    openWorker();
    REQUIRE(ledgerWorker->getRequestCount() == static_cast<uint64_t>(0));
    const LedgerMessages::EntryResponse openResponse = getEntry(
        ask("",
            LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
            LedgerMessages::OpenAccountRequest(getRequestKey(),
                                               aliceName,
                                               getEuro(10000),
                                               std::vector<uint8_t>())));
    REQUIRE(openResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(openResponse.getEntryId() == static_cast<uint64_t>(1));
    REQUIRE(openResponse.getBalance().getEqual(getEuro(10000)));
    REQUIRE(openAccount("", std::vector<uint8_t>(), "bob", 0)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);

    // deposit and withdraw
    const LedgerMessages::EntryResponse depositResponse = deposit("",
                                                                  std::vector<uint8_t>(),
                                                                  aliceName,
                                                                  500);
    REQUIRE(depositResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(depositResponse.getEntryId() == static_cast<uint64_t>(3));
    REQUIRE(depositResponse.getBalance().getEqual(getEuro(10500)));
    const LedgerMessages::EntryResponse withdrawResponse = getEntry(
        ask("",
            LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST,
            LedgerMessages::WithdrawRequest(getRequestKey(),
                                            aliceName,
                                            getEuro(1000),
                                            std::vector<uint8_t>())));
    REQUIRE(withdrawResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(withdrawResponse.getBalance().getEqual(getEuro(9500)));

    // transfer answers with the balance of the source
    const LedgerMessages::EntryResponse transferResponse = transfer("",
                                                                    std::vector<uint8_t>(),
                                                                    aliceName,
                                                                    bobName,
                                                                    2500);
    REQUIRE(transferResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(transferResponse.getEntryId() == static_cast<uint64_t>(5));
    REQUIRE(transferResponse.getBalance().getEqual(getEuro(7000)));

    // the balances are those of the database
    const LedgerMessages::BalanceResponse aliceBalance = getBalance("",
                                                                    std::vector<uint8_t>(),
                                                                    "alice");
    REQUIRE(aliceBalance.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(aliceBalance.getBalance().getEqual(getEuro(7000)));
    REQUIRE(aliceBalance.getHeldAmount().getEqual(getEuro(0)));
    REQUIRE(getBalance("", std::vector<uint8_t>(), "bob").getBalance().getEqual(getEuro(2500)));

    // the statement of the source lists its entries in order
    const LedgerMessages::StatementResponse statement = getStatement("",
                                                                     std::vector<uint8_t>(),
                                                                     aliceName,
                                                                     0,
                                                                     10);
    REQUIRE(statement.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE_FALSE(statement.getMore());
    REQUIRE(statement.getStatementLines().size() == static_cast<size_t>(4));
    REQUIRE(statement.getStatementLines().at(0).entryKindType
            == LedgerDefinitions::EntryKindType::OPEN);
    REQUIRE(statement.getStatementLines().at(3).entryKindType
            == LedgerDefinitions::EntryKindType::TRANSFER);
    REQUIRE(statement.getStatementLines().at(3).entryId == static_cast<uint64_t>(5));
    REQUIRE(statement.getStatementLines().at(3).amount.getEqual(getEuro(-2500)));
    REQUIRE(statement.getStatementLines().at(3).balanceAfter.getEqual(getEuro(7000)));

    // the counters tell what happened
    REQUIRE(ledgerWorker->getPostedCount() == static_cast<uint64_t>(5));
    REQUIRE(ledgerWorker->getRequestCount() == static_cast<uint64_t>(8));
    REQUIRE(ledgerWorker->getReplayedCount() == static_cast<uint64_t>(0));
    REQUIRE(ledgerWorker->getStaleCount() == static_cast<uint64_t>(0));
    REQUIRE(ledgerWorker->getUnauthorisedCount() == static_cast<uint64_t>(0));
    REQUIRE(ledgerWorker->getMalformedCount() == static_cast<uint64_t>(0));
    REQUIRE_FALSE(ledgerWorker->getStorageFull());
    checkInvariants(5);
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Worker answers the refusals of the book with their status and never posts them",
                 "[LedgerWorker][testRefusals]")
{
    // an account with some money
    openWorker();
    REQUIRE(openAccount("", std::vector<uint8_t>(), "alice", 1000)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(openAccount("", std::vector<uint8_t>(), "bob", 0)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);

    // every refusal has its own status, entry 0 and zero money
    const LedgerMessages::EntryResponse overdraft = transfer("",
                                                             std::vector<uint8_t>(),
                                                             aliceName,
                                                             bobName,
                                                             1001);
    REQUIRE(overdraft.getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);
    REQUIRE(overdraft.getEntryId() == static_cast<uint64_t>(0));
    REQUIRE(overdraft.getBalance().getEqual(getEuro(0)));
    REQUIRE(transfer("", std::vector<uint8_t>(), "alice", "nobody", 1).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(transfer("", std::vector<uint8_t>(), "alice", "alice", 1).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::SAME_ACCOUNT);
    REQUIRE(deposit("", std::vector<uint8_t>(), "alice", 0).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(deposit("", std::vector<uint8_t>(), "alice", -5).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(openAccount("", std::vector<uint8_t>(), "alice", 5)
            == LedgerDefinitions::LedgerStatusType::ACCOUNT_EXISTS);
    REQUIRE(openAccount("", std::vector<uint8_t>(), "Not Valid", 5)
            == LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME);
    REQUIRE(getEntry(ask("",
                         LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST,
                         LedgerMessages::DepositRequest(getRequestKey(),
                                                        aliceName,
                                                        Money::Money(5, "USD"),
                                                        std::vector<uint8_t>())))
                .getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH);
    REQUIRE(getBalance("", std::vector<uint8_t>(), "nobody").getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(getBalance("", std::vector<uint8_t>(), "Not Valid").getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME);
    REQUIRE(getStatement("", std::vector<uint8_t>(), "nobody", 0, 10).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);

    // none of them posted an entry
    REQUIRE(ledgerWorker->getPostedCount() == static_cast<uint64_t>(2));
    checkInvariants(2);
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Malformed body and unsupported types are refused and counted",
                 "[LedgerWorker][testMalformedRequests]")
{
    // an array of one number is no request of any type
    openWorker();
    const std::vector<uint8_t> badBody({0x91, 0x01});
    const std::vector<LedgerDefinitions::LedgerMessageType> requestTypes(
        {LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST,
         LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
         LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST,
         LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST,
         LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST,
         LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST,
         LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST,
         LedgerDefinitions::LedgerMessageType::HOLD_REQUEST,
         LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST,
         LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST,
         LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST,
         LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST});
    std::for_each(requestTypes.cbegin(),
                  requestTypes.cend(),
                  [this, &badBody](const LedgerDefinitions::LedgerMessageType ledgerMessageType) {
                      CAPTURE(LedgerDefinitions::getLedgerMessageTypeText(ledgerMessageType));
                      const WorkerReply workerReply = send("",
                                                           LedgerDefinitions::fromLedgerMessageType(
                                                               ledgerMessageType),
                                                           badBody,
                                                           mockClock.getWallTime());
                      REQUIRE(workerReply.messageStatusType
                              == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
                  });
    REQUIRE(ledgerWorker->getMalformedCount() == static_cast<uint64_t>(requestTypes.size()));

    // an empty body and a body with trailing bytes are malformed too
    const WorkerReply emptyReply = send("",
                                        LedgerDefinitions::fromLedgerMessageType(
                                            LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST),
                                        std::vector<uint8_t>(),
                                        mockClock.getWallTime());
    REQUIRE(emptyReply.messageStatusType == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    std::vector<uint8_t> trailingBody
        = LedgerMessages::BalanceRequest("alice", std::vector<uint8_t>()).getBytes();
    trailingBody.push_back(0xC0);
    const WorkerReply trailingReply = send("",
                                           LedgerDefinitions::fromLedgerMessageType(
                                               LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST),
                                           trailingBody,
                                           mockClock.getWallTime());
    REQUIRE(trailingReply.messageStatusType == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(ledgerWorker->getMalformedCount() == static_cast<uint64_t>(requestTypes.size() + 2));

    // reserved types, responses, publications and foreign ranges are not requests, and are not counted as malformed
    const std::vector<uint16_t> otherTypes({0x0100,
                                            0x0102,
                                            0x0104,
                                            0x0106,
                                            0x010A,
                                            0x010C,
                                            0x010E,
                                            0x0116,
                                            0x0118,
                                            0x0119,
                                            0x011A,
                                            0x011B,
                                            0x01FF,
                                            0x0200,
                                            0x0001,
                                            0xFFFF});
    std::for_each(otherTypes.cbegin(), otherTypes.cend(), [this](const uint16_t messageType) {
        CAPTURE(messageType);
        const WorkerReply workerReply = send("",
                                             messageType,
                                             std::vector<uint8_t>({0x90}),
                                             mockClock.getWallTime());
        REQUIRE(workerReply.messageStatusType
                == Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
    });
    REQUIRE(ledgerWorker->getMalformedCount() == static_cast<uint64_t>(requestTypes.size() + 2));

    // the worker still serves, nothing was posted
    REQUIRE(openAccount("", std::vector<uint8_t>(), "alice", 1)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(ledgerWorker->getPostedCount() == static_cast<uint64_t>(1));
    checkInvariants(1);
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Request outside the replay window is stale and never stored",
                 "[LedgerWorker][testReplayWindow]")
{
    // an account to deposit into
    openWorker();
    REQUIRE(openAccount("", std::vector<uint8_t>(), "alice", 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const std::vector<uint8_t> requestKey = getRequestKey();
    const std::vector<uint8_t> body = LedgerMessages::DepositRequest(requestKey,
                                                                     aliceName,
                                                                     getEuro(7),
                                                                     std::vector<uint8_t>())
                                          .getBytes();
    const uint16_t depositType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST);
    const std::chrono::milliseconds now = mockClock.getWallTime();

    // a request that is too old and one from the future are stale, in the response type of the request
    const LedgerMessages::EntryResponse oldResponse = getEntry(
        send("", depositType, body, now - LedgerSettings::REPLAY_WINDOW_MSEC - 1ms));
    REQUIRE(oldResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::STALE_REQUEST);
    REQUIRE(oldResponse.getEntryId() == static_cast<uint64_t>(0));
    REQUIRE(getEntry(send("", depositType, body, now + LedgerSettings::REPLAY_WINDOW_MSEC + 1ms))
                .getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::STALE_REQUEST);
    REQUIRE(ledgerWorker->getStaleCount() == static_cast<uint64_t>(2));
    const WorkerReply staleBalance
        = send("",
               LedgerDefinitions::fromLedgerMessageType(
                   LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST),
               LedgerMessages::BalanceRequest("alice", std::vector<uint8_t>()).getBytes(),
               now - 10 * LedgerSettings::REPLAY_WINDOW_MSEC);
    REQUIRE(staleBalance.envelope.getMessageType()
            == LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE));
    REQUIRE(LedgerMessages::BalanceResponse(staleBalance.envelope.getBody().data(),
                                            staleBalance.envelope.getBody().size())
                .getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::STALE_REQUEST);
    REQUIRE(ledgerWorker->getStaleCount() == static_cast<uint64_t>(3));
    REQUIRE(ledgerWorker->getPostedCount() == static_cast<uint64_t>(1));

    // the edges of the window are inside it, and the stale try did not store a response for the key
    const LedgerMessages::EntryResponse edgeResponse = getEntry(
        send("", depositType, body, now - LedgerSettings::REPLAY_WINDOW_MSEC));
    REQUIRE(edgeResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(edgeResponse.getBalance().getEqual(getEuro(107)));
    REQUIRE(ledgerWorker->getReplayedCount() == static_cast<uint64_t>(0));
    const WorkerReply futureEdgeReply = send("",
                                             depositType,
                                             body,
                                             now + LedgerSettings::REPLAY_WINDOW_MSEC);
    REQUIRE(getEntry(futureEdgeReply).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(ledgerWorker->getReplayedCount() == static_cast<uint64_t>(1));
    checkInvariants(2);

    // the extremes of a hostile sent time are stale too, without an overflow of the distance
    REQUIRE(
        getEntry(send("", depositType, body, std::chrono::milliseconds::min())).getLedgerStatusType()
        == LedgerDefinitions::LedgerStatusType::STALE_REQUEST);
    REQUIRE(
        getEntry(send("", depositType, body, std::chrono::milliseconds::max())).getLedgerStatusType()
        == LedgerDefinitions::LedgerStatusType::STALE_REQUEST);
    REQUIRE(getEntry(send("", depositType, body, 0ms)).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::STALE_REQUEST);
    REQUIRE(ledgerWorker->getStaleCount() == static_cast<uint64_t>(6));

    // the window follows the wall clock of the worker
    mockClock.advanceTime(LedgerSettings::REPLAY_WINDOW_MSEC + 1ms);
    REQUIRE(getEntry(send("", depositType, body, now)).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::STALE_REQUEST);
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Request key gives the stored response again and a changed request is a duplicate",
                 "[LedgerWorker][testIdempotency]")
{
    // an account to deposit into
    openWorker();
    REQUIRE(openAccount("", std::vector<uint8_t>(), "alice", 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const std::vector<uint8_t> requestKey = getRequestKey();
    const uint16_t depositType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST);
    const std::vector<uint8_t> body = LedgerMessages::DepositRequest(requestKey,
                                                                     aliceName,
                                                                     getEuro(50),
                                                                     std::vector<uint8_t>())
                                          .getBytes();

    // the same request twice posts one entry and answers the same body
    const WorkerReply firstReply = send("", depositType, body, mockClock.getWallTime());
    const WorkerReply secondReply = send("", depositType, body, mockClock.getWallTime());
    const LedgerMessages::EntryResponse firstResponse = getEntry(firstReply);
    const LedgerMessages::EntryResponse secondResponse = getEntry(secondReply);
    REQUIRE(firstResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(secondResponse.getEntryId() == firstResponse.getEntryId());
    REQUIRE(secondResponse.getBalance().getEqual(firstResponse.getBalance()));
    REQUIRE(secondReply.envelope.getBody() == firstReply.envelope.getBody());
    REQUIRE_FALSE(secondReply.envelope.getRequestId() == firstReply.envelope.getRequestId());
    REQUIRE(ledgerWorker->getPostedCount() == static_cast<uint64_t>(2));
    REQUIRE(ledgerWorker->getReplayedCount() == static_cast<uint64_t>(1));
    REQUIRE(getBalance("", std::vector<uint8_t>(), "alice").getBalance().getEqual(getEuro(150)));

    // another amount, another account and another operation under the same key are duplicates
    const LedgerMessages::EntryResponse otherAmount = getEntry(
        send("",
             depositType,
             LedgerMessages::DepositRequest(requestKey, "alice", getEuro(51), std::vector<uint8_t>())
                 .getBytes(),
             mockClock.getWallTime()));
    REQUIRE(otherAmount.getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST);
    REQUIRE(otherAmount.getEntryId() == static_cast<uint64_t>(0));
    REQUIRE(getEntry(send("",
                          depositType,
                          LedgerMessages::DepositRequest(requestKey,
                                                         bobName,
                                                         getEuro(50),
                                                         std::vector<uint8_t>())
                              .getBytes(),
                          mockClock.getWallTime()))
                .getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST);
    const uint16_t withdrawType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST);
    REQUIRE(getEntry(send("",
                          withdrawType,
                          LedgerMessages::WithdrawRequest(requestKey,
                                                          aliceName,
                                                          getEuro(50),
                                                          std::vector<uint8_t>())
                              .getBytes(),
                          mockClock.getWallTime()))
                .getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST);

    // the duplicate is not stored over the first answer
    REQUIRE(getEntry(send("", depositType, body, mockClock.getWallTime())).getEntryId()
            == firstResponse.getEntryId());
    REQUIRE(ledgerWorker->getPostedCount() == static_cast<uint64_t>(2));
    checkInvariants(2);
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Refusal of the book is a final answer that a retry gets again",
                 "[LedgerWorker][testRefusalStored]")
{
    // a withdrawal above the balance
    openWorker();
    REQUIRE(openAccount("", std::vector<uint8_t>(), "alice", 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const std::vector<uint8_t> requestKey = getRequestKey();
    const uint16_t withdrawType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST);
    const std::vector<uint8_t> body = LedgerMessages::WithdrawRequest(requestKey,
                                                                      aliceName,
                                                                      getEuro(500),
                                                                      std::vector<uint8_t>())
                                          .getBytes();
    REQUIRE(getEntry(send("", withdrawType, body, mockClock.getWallTime())).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);

    // money arrives, the retry still gets the stored refusal, a new key gets the money out
    REQUIRE(deposit("", std::vector<uint8_t>(), "alice", 1000).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getEntry(send("", withdrawType, body, mockClock.getWallTime())).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);
    REQUIRE(ledgerWorker->getReplayedCount() == static_cast<uint64_t>(1));
    REQUIRE(getBalance("", std::vector<uint8_t>(), "alice").getBalance().getEqual(getEuro(1100)));
    REQUIRE(ledgerWorker->getPostedCount() == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Maintenance prunes stored responses after the retention",
                 "[LedgerWorker][testMaintain]")
{
    // a deposit that is stored
    openWorker();
    REQUIRE(openAccount("", std::vector<uint8_t>(), "alice", 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const uint16_t depositType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST);
    const std::vector<uint8_t> body = LedgerMessages::DepositRequest(getRequestKey(),
                                                                     aliceName,
                                                                     getEuro(5),
                                                                     std::vector<uint8_t>())
                                          .getBytes();
    REQUIRE(getEntry(send("", depositType, body, mockClock.getWallTime())).getEntryId()
            == static_cast<uint64_t>(2));

    // maintenance before the period and before the retention keeps it
    mockClock.advanceTime(LedgerSettings::MAINTENANCE_PERIOD_MSEC);
    ledgerWorker->maintain();
    REQUIRE(getEntry(send("", depositType, body, mockClock.getWallTime())).getEntryId()
            == static_cast<uint64_t>(2));
    REQUIRE(ledgerWorker->getReplayedCount() == static_cast<uint64_t>(1));

    // after the retention the pruning forgets it, and the ledger still answers with its first entry
    mockClock.advanceTime(LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);
    ledgerWorker->maintain();
    REQUIRE(getEntry(send("", depositType, body, mockClock.getWallTime())).getEntryId()
            == static_cast<uint64_t>(2));
    REQUIRE(ledgerWorker->getReplayedCount() == static_cast<uint64_t>(2));
    REQUIRE(getBalance("", std::vector<uint8_t>(), aliceName).getBalance().getEqual(getEuro(105)));
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Worker answers an account of another shard with WRONG_SHARD",
                 "[LedgerWorker][testWrongShard]")
{
    // find names on both shards of a ring of two
    ShardMap::ShardMap shardMap(LedgerSettings::SHARD_MAP_SEED,
                                LedgerSettings::SHARD_VIRTUAL_NODE_COUNT);
    REQUIRE(shardMap.addShard("shard-0"));
    REQUIRE(shardMap.addShard("shard-1"));
    std::string ownName;
    std::string ownSecondName;
    std::string foreignName;
    for (size_t index = 0;
         index < 100 && (ownName.empty() || ownSecondName.empty() || foreignName.empty());
         ++index) {
        const std::string name = "account" + std::to_string(index);
        std::string shardName;
        REQUIRE(shardMap.getShard(name, shardName));
        if (shardName != "shard-0") {
            foreignName = name;
        } else if (ownName.empty()) {
            ownName = name;
        } else {
            ownSecondName = name;
        }
    }
    REQUIRE_FALSE(ownName.empty());
    REQUIRE_FALSE(ownSecondName.empty());
    REQUIRE_FALSE(foreignName.empty());

    // shard 0 of two takes its own names and refuses the other ones, whatever the request is
    openWorker(false, 1, 0, 2);
    REQUIRE(openAccount("", std::vector<uint8_t>(), ownName, 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(openAccount("", std::vector<uint8_t>(), ownSecondName, 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(openAccount("", std::vector<uint8_t>(), foreignName, 100)
            == LedgerDefinitions::LedgerStatusType::WRONG_SHARD);
    REQUIRE(deposit("", std::vector<uint8_t>(), foreignName, 100).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::WRONG_SHARD);
    REQUIRE(transfer("", std::vector<uint8_t>(), ownName, foreignName, 1).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::WRONG_SHARD);
    REQUIRE(transfer("", std::vector<uint8_t>(), foreignName, ownName, 1).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::WRONG_SHARD);
    REQUIRE(transfer("", std::vector<uint8_t>(), ownName, ownSecondName, 1).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getBalance("", std::vector<uint8_t>(), foreignName).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::WRONG_SHARD);
    REQUIRE(getStatement("", std::vector<uint8_t>(), foreignName, 0, 5).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::WRONG_SHARD);
    REQUIRE(ledgerWorker->getPostedCount() == static_cast<uint64_t>(3));

    // a worker of a ring of one takes every name, which is what a single server does
    openWorker(false, 1, 0, 0);
    REQUIRE(getBalance("", std::vector<uint8_t>(), foreignName).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(openAccount("", std::vector<uint8_t>(), foreignName, 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Statement pages are capped, ordered and fit the message size",
                 "[LedgerWorker][testStatementPages]")
{
    // an account with more entries than a page holds
    openWorker();
    static constexpr size_t entryCount = 150;
    REQUIRE(openAccount("", std::vector<uint8_t>(), "alice", 1)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    for (size_t index = 1; index < entryCount; ++index) {
        REQUIRE(deposit("", std::vector<uint8_t>(), "alice", 1).getLedgerStatusType()
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }

    // a page never holds more than the limits of the build allow, and says that more lines follow
    const size_t pageLimit = std::min(LedgerSettings::MAXIMUM_STATEMENT_LINE_COUNT,
                                      Settings::MaximumArraySize);
    const LedgerMessages::StatementResponse firstPage = getStatement("",
                                                                     std::vector<uint8_t>(),
                                                                     aliceName,
                                                                     0,
                                                                     1000);
    REQUIRE_FALSE(firstPage.getStatementLines().empty());
    REQUIRE(firstPage.getStatementLines().size() <= pageLimit);
    REQUIRE(firstPage.getMore());
    REQUIRE(getStatement("", std::vector<uint8_t>(), "alice", 0, 0).getStatementLines().size()
            == firstPage.getStatementLines().size());
    REQUIRE(getStatement("", std::vector<uint8_t>(), "alice", 0, 3).getStatementLines().size()
            == static_cast<size_t>(3));

    // a shorter page is cut at the same border, a page above the message size is never answered empty
    const size_t fittingCount = firstPage.getStatementLines().size();
    for (uint32_t lineCount = 1; lineCount <= pageLimit; ++lineCount) {
        REQUIRE(getStatement("", std::vector<uint8_t>(), aliceName, 0, lineCount)
                    .getStatementLines()
                    .size()
                == std::min(static_cast<size_t>(lineCount), fittingCount));
    }

    // the pages together are the whole statement without a gap
    std::vector<uint64_t> entryIds;
    uint64_t afterEntryId = 0;
    bool more = true;
    size_t pageCount = 0;
    while (more && pageCount < entryCount) {
        const LedgerMessages::StatementResponse page = getStatement("",
                                                                    std::vector<uint8_t>(),
                                                                    aliceName,
                                                                    afterEntryId,
                                                                    1000);
        REQUIRE(page.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        REQUIRE_FALSE(page.getStatementLines().empty());
        std::for_each(page.getStatementLines().cbegin(),
                      page.getStatementLines().cend(),
                      [&entryIds](const AccountBook::StatementLine &statementLine) {
                          entryIds.push_back(statementLine.entryId);
                      });
        afterEntryId = entryIds.back();
        more = page.getMore();
        ++pageCount;
    }
    REQUIRE_FALSE(more);
    REQUIRE(entryIds.size() == entryCount);
    for (size_t index = 0; index < entryIds.size(); ++index) {
        REQUIRE(entryIds.at(index) == static_cast<uint64_t>(index + 1));
    }
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Audit range is served from the outbox in sequence order within the limits",
                 "[LedgerWorker][testAuditRange]")
{
    // an empty chain answers an empty range
    openWorker();
    const LedgerMessages::AuditRangeResponse emptyRange = getAuditRange("", 1, 10);
    REQUIRE(emptyRange.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(emptyRange.getAuditRecords().empty());
    REQUIRE(emptyRange.getHeadSequence() == static_cast<uint64_t>(0));

    // five entries are five records
    REQUIRE(openAccount("", std::vector<uint8_t>(), "alice", 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    for (size_t index = 1; index < 5; ++index) {
        REQUIRE(deposit("", std::vector<uint8_t>(), "alice", 1).getLedgerStatusType()
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }
    const LedgerMessages::AuditRangeResponse range = getAuditRange("", 2, 4);
    REQUIRE(range.getHeadSequence() == static_cast<uint64_t>(5));
    REQUIRE(range.getAuditRecords().size() == static_cast<size_t>(3));
    for (size_t index = 0; index < range.getAuditRecords().size(); ++index) {
        const LedgerMessages::AuditEntry
            auditEntry(range.getAuditRecords().at(index).getEntryBytes().data(),
                       range.getAuditRecords().at(index).getEntryBytes().size());
        REQUIRE(auditEntry.getValid());
        REQUIRE(auditEntry.getSequence() == static_cast<uint64_t>(2 + index));
        REQUIRE(auditEntry.getShardName() == "shard-0");
        REQUIRE(range.getAuditRecords().at(index).getRecordHash().size()
                == LedgerDefinitions::HASH_SIZE);
    }

    // a range beyond the head is empty, a range over the head ends at it
    REQUIRE(getAuditRange("", 6, 9).getAuditRecords().empty());
    REQUIRE(getAuditRange("", 4, 100).getAuditRecords().size() == static_cast<size_t>(2));

    // an empty or backwards range is invalid
    REQUIRE(getAuditRange("", 0, 5).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INVALID_REQUEST);
    REQUIRE(getAuditRange("", 5, 4).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INVALID_REQUEST);
    REQUIRE(getAuditRange("", 5, 4).getAuditRecords().empty());
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Audit range answer is cut to the record limit and the message size",
                 "[LedgerWorker][testAuditRangeLimit]")
{
    // more records than one answer may hold
    openWorker();
    REQUIRE(openAccount("", std::vector<uint8_t>(), "alice", 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    static constexpr size_t recordCount = 100;
    for (size_t index = 1; index < recordCount; ++index) {
        REQUIRE(deposit("", std::vector<uint8_t>(), "alice", 1).getLedgerStatusType()
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }

    // the first answer holds a part of the range from its first record on, so the follower asks again
    const size_t answerLimit = std::min(LedgerSettings::MAXIMUM_AUDIT_RANGE_COUNT,
                                        Settings::MaximumArraySize);
    const LedgerMessages::AuditRangeResponse range = getAuditRange("", 1, 1000);
    REQUIRE_FALSE(range.getAuditRecords().empty());
    REQUIRE(range.getAuditRecords().size() <= answerLimit);
    REQUIRE(range.getHeadSequence() == static_cast<uint64_t>(recordCount));
    const LedgerMessages::AuditEntry
        firstEntry(range.getAuditRecords().front().getEntryBytes().data(),
                   range.getAuditRecords().front().getEntryBytes().size());
    REQUIRE(firstEntry.getSequence() == static_cast<uint64_t>(1));

    // a shorter range is cut at the same border, a page above the message size is never answered empty
    const size_t fittingCount = range.getAuditRecords().size();
    for (size_t lastSequence = 1; lastSequence <= recordCount; ++lastSequence) {
        REQUIRE(getAuditRange("", 1, lastSequence).getAuditRecords().size()
                == std::min(lastSequence, fittingCount));
    }
    const uint64_t nextSequence = range.getAuditRecords().size() + 1;
    const LedgerMessages::AuditRangeResponse next = getAuditRange("", nextSequence, 1000);
    REQUIRE_FALSE(next.getAuditRecords().empty());
    const LedgerMessages::AuditEntry nextEntry(next.getAuditRecords().front().getEntryBytes().data(),
                                               next.getAuditRecords().front().getEntryBytes().size());
    REQUIRE(nextEntry.getSequence() == nextSequence);
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Worker logs users in with a token bound to the ZAP user id and locks them out",
                 "[LedgerWorker][testLogin]")
{
    // a user with a password
    openWorker(true);
    addUser("carol", "correct horse");

    // the right password gives a token, and the lab mode needs none
    const LedgerMessages::LoginResponse accepted = login("alice", "carol", "correct horse");
    REQUIRE(accepted.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE_FALSE(accepted.getToken().empty());
    REQUIRE(accepted.getExpiryTime()
            == mockClock.getWallTime() + LedgerSettings::SESSION_LIFETIME_MSEC);

    // wrong password, unknown user and a name that is too long give the same answer
    const LedgerMessages::LoginResponse wrongPassword = login("alice", "carol", "wrong horse");
    REQUIRE(wrongPassword.getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    REQUIRE(wrongPassword.getToken().empty());
    REQUIRE(login("alice", "carol", "").getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    REQUIRE(login("alice", "nobody", "correct horse").getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    const uint16_t loginType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST);
    const std::string longName(LedgerSettings::MAXIMUM_USER_NAME_LENGTH + 1, 'x');
    const std::string longPassword(LedgerSettings::MAXIMUM_PASSWORD_LENGTH + 1, 'x');
    REQUIRE(send("alice",
                 loginType,
                 LedgerMessages::LoginRequest(longName, "correct horse").getBytes(),
                 mockClock.getWallTime())
                .messageStatusType
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(send("alice",
                 loginType,
                 LedgerMessages::LoginRequest("carol", longPassword).getBytes(),
                 mockClock.getWallTime())
                .messageStatusType
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(login("alice", "", "").getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);

    // a user is locked after the failures within the period, even with the right password
    for (uint32_t count = 3; count < LedgerSettings::MAXIMUM_LOGIN_FAILURE_COUNT; ++count) {
        REQUIRE(login("alice", "carol", "wrong horse").getLedgerStatusType()
                == LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS);
    }
    REQUIRE(login("alice", "carol", "wrong horse").getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED);
    const LedgerMessages::LoginResponse locked = login("alice", "carol", "correct horse");
    REQUIRE(locked.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED);
    REQUIRE(locked.getToken().empty());
    REQUIRE(login("bob", "carol", "correct horse").getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED);

    // the lockout ends on the steady clock
    mockClock.advanceTime(LedgerSettings::LOGIN_LOCKOUT_PERIOD_MSEC);
    REQUIRE(login("alice", "carol", "correct horse").getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Lab mode login answers without a token",
                 "[LedgerWorker][testInsecureLogin]")
{
    // no sessions, so the login is accepted for any user
    openWorker(false);
    const LedgerMessages::LoginResponse loginResponse = login("", "anybody", "anything");
    REQUIRE(loginResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(loginResponse.getToken().empty());
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Session token is needed, bound to its connection and checked for its owner",
                 "[LedgerWorker][testSession]")
{
    // two users with their tokens on their own connections
    openWorker(true);
    addUser("carol", "password one");
    addUser("dave", "password two");
    const std::vector<uint8_t> aliceToken = login("alice", "carol", "password one").getToken();
    const std::vector<uint8_t> bobToken = login("bob", "dave", "password two").getToken();
    REQUIRE_FALSE(aliceToken.empty());
    REQUIRE_FALSE(bobToken.empty());

    // without a token nothing works
    REQUIRE(openAccount("alice", std::vector<uint8_t>(), "acarol", 100)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    REQUIRE(getBalance("alice", std::vector<uint8_t>(), "acarol").getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    REQUIRE(getStatement("alice", std::vector<uint8_t>(), "acarol", 0, 5).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);

    // a token of another connection is a forged token
    REQUIRE(openAccount("bob", aliceToken, "acarol", 100)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    REQUIRE(openAccount("alice", bobToken, "acarol", 100)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    REQUIRE(ledgerWorker->getPostedCount() == static_cast<uint64_t>(0));

    // with the right token the user owns what it opens
    REQUIRE(openAccount("alice", aliceToken, "acarol", 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(openAccount("bob", bobToken, "bdave", 50)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getBalance("alice", aliceToken, "acarol").getBalance().getEqual(getEuro(100)));
    REQUIRE(getStatement("alice", aliceToken, "acarol", 0, 5).getStatementLines().size()
            == static_cast<size_t>(1));

    // an account of another user can be neither read nor changed, and the refusal is counted
    const uint64_t refusedBefore = ledgerWorker->getUnauthorisedCount();
    REQUIRE(getBalance("bob", bobToken, "acarol").getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED);
    REQUIRE(getStatement("bob", bobToken, "acarol", 0, 5).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED);
    REQUIRE(deposit("bob", bobToken, "acarol", 5).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED);
    REQUIRE(transfer("bob", bobToken, "acarol", "bdave", 5).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED);
    REQUIRE(ledgerWorker->getUnauthorisedCount() == refusedBefore + 4);
    REQUIRE(getBalance("alice", aliceToken, "acarol").getBalance().getEqual(getEuro(100)));

    // money may go to the account of another user
    const LedgerMessages::EntryResponse transferResponse = transfer("alice",
                                                                    aliceToken,
                                                                    carolAccount,
                                                                    daveAccount,
                                                                    30);
    REQUIRE(transferResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(transferResponse.getBalance().getEqual(getEuro(70)));
    REQUIRE(getBalance("bob", bobToken, "bdave").getBalance().getEqual(getEuro(80)));

    // an unknown ZAP user id has no role
    REQUIRE(openAccount("mallory", aliceToken, "amallory", 1)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED);
    REQUIRE(openAccount("", aliceToken, "amallory", 1)
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED);
    checkInvariants(3);
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Expired session is told apart and a stored answer still reaches a retry",
                 "[LedgerWorker][testSessionExpiry]")
{
    // a user with an account and a deposit that is stored
    openWorker(true);
    addUser("carol", "password one");
    const std::vector<uint8_t> token = login("alice", "carol", "password one").getToken();
    REQUIRE(openAccount("alice", token, "acarol", 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const std::vector<uint8_t> requestKey = getRequestKey();
    const uint16_t depositType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST);
    const std::vector<uint8_t> body
        = LedgerMessages::DepositRequest(requestKey, "acarol", getEuro(5), token).getBytes();
    REQUIRE(getEntry(send("alice", depositType, body, mockClock.getWallTime())).getEntryId()
            == static_cast<uint64_t>(2));

    // the token lives until its expiry time
    mockClock.advanceTime(LedgerSettings::SESSION_LIFETIME_MSEC);
    REQUIRE(getBalance("alice", token, "acarol").getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    mockClock.advanceTime(1ms);
    REQUIRE(getBalance("alice", token, "acarol").getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::SESSION_EXPIRED);
    REQUIRE(openAccount("alice", token, "other", 1)
            == LedgerDefinitions::LedgerStatusType::SESSION_EXPIRED);

    // the retry of a stored request gets its answer, a new request needs a new login
    REQUIRE(getEntry(send("alice", depositType, body, mockClock.getWallTime())).getEntryId()
            == static_cast<uint64_t>(2));
    REQUIRE(ledgerWorker->getReplayedCount() == static_cast<uint64_t>(1));
    const std::vector<uint8_t> newToken = login("alice", "carol", "password one").getToken();
    REQUIRE(openAccount("alice", newToken, "other", 1)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(ledgerWorker->getUnauthorisedCount() == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Two users keep their own request keys",
                 "[LedgerWorker][testScope]")
{
    // alice and bob use the same request key for different accounts
    openWorker(true);
    addUser("carol", "password one");
    addUser("dave", "password two");
    const std::vector<uint8_t> aliceToken = login("alice", "carol", "password one").getToken();
    const std::vector<uint8_t> bobToken = login("bob", "dave", "password two").getToken();
    const std::vector<uint8_t> requestKey = getRequestKey();
    const LedgerMessages::EntryResponse aliceResponse = getEntry(
        ask("alice",
            LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
            LedgerMessages::OpenAccountRequest(requestKey, "acarol", getEuro(10), aliceToken)));
    const LedgerMessages::EntryResponse bobResponse = getEntry(
        ask("bob",
            LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
            LedgerMessages::OpenAccountRequest(requestKey, "bdave", getEuro(20), bobToken)));
    REQUIRE(aliceResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(bobResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE_FALSE(aliceResponse.getEntryId() == bobResponse.getEntryId());
    REQUIRE(ledgerWorker->getReplayedCount() == static_cast<uint64_t>(0));

    // a new login does not change the request: the token is not part of its fingerprint
    const std::vector<uint8_t> newToken = login("alice", "carol", "password one").getToken();
    const LedgerMessages::EntryResponse retryResponse = getEntry(
        ask("alice",
            LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
            LedgerMessages::OpenAccountRequest(requestKey, "acarol", getEuro(10), newToken)));
    REQUIRE(retryResponse.getEntryId() == aliceResponse.getEntryId());
    REQUIRE(ledgerWorker->getReplayedCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Full database turns the worker read-only and maintenance leaves the mode",
                 "[LedgerWorker][testStorageFull]")
{
    // a small page limit that the deposits fill
    static constexpr uint64_t pageLimit = 160;
    openWorker(false, 1, pageLimit);
    REQUIRE(openAccount("", std::vector<uint8_t>(), "alice", 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    LedgerDefinitions::LedgerStatusType ledgerStatusType
        = LedgerDefinitions::LedgerStatusType::ACCEPTED;
    size_t depositCount = 0;
    while (ledgerStatusType == LedgerDefinitions::LedgerStatusType::ACCEPTED
           && depositCount < 5000) {
        ledgerStatusType = deposit("", std::vector<uint8_t>(), "alice", 1).getLedgerStatusType();
        ++depositCount;
    }
    REQUIRE(ledgerStatusType == LedgerDefinitions::LedgerStatusType::STORAGE_FULL);
    REQUIRE(ledgerWorker->getStorageFull());
    const uint64_t postedCount = ledgerWorker->getPostedCount();

    // every write is refused, the refusal is transient and a read still works
    REQUIRE(deposit("", std::vector<uint8_t>(), "alice", 1).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::STORAGE_FULL);
    REQUIRE(openAccount("", std::vector<uint8_t>(), "bob", 0)
            == LedgerDefinitions::LedgerStatusType::STORAGE_FULL);
    const LedgerMessages::BalanceResponse balanceResponse = getBalance("",
                                                                       std::vector<uint8_t>(),
                                                                       "alice");
    REQUIRE(balanceResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(balanceResponse.getBalance().getAmount() == static_cast<int64_t>(100 + postedCount - 1));
    REQUIRE(getStatement("", std::vector<uint8_t>(), "alice", 0, 5).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getAuditRange("", 1, 3).getAuditRecords().size() == static_cast<size_t>(3));
    REQUIRE(ledgerWorker->getPostedCount() == postedCount);

    // maintenance before the probe period changes nothing
    ledgerWorker->maintain();
    REQUIRE(ledgerWorker->getStorageFull());

    // the old stored responses are pruned after the retention, which frees pages, and the probe then succeeds
    mockClock.advanceTime(LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);
    bool recovered = false;
    for (size_t round = 0; round < 8 && !recovered; ++round) {
        mockClock.advanceTime(LedgerSettings::MAINTENANCE_PERIOD_MSEC);
        ledgerWorker->maintain();
        recovered = !ledgerWorker->getStorageFull();
    }
    REQUIRE(recovered);

    // writes work again, with the same keys as before since a refusal is never stored
    REQUIRE(deposit("", std::vector<uint8_t>(), "alice", 1).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    checkInvariants(ledgerWorker->getPostedCount());
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Concurrent transfers on several connections conserve the money",
                 "[LedgerWorker][testConcurrentTransfers]")
{
    // eight accounts with the same amount
    static constexpr size_t threadCount = 4;
    static constexpr size_t accountCount = 8;
    static constexpr size_t transferCount = 40;
    static constexpr int64_t openingAmount = 1000;
    openWorker(false, threadCount);
    for (size_t index = 0; index < accountCount; ++index) {
        REQUIRE(
            openAccount("", std::vector<uint8_t>(), "account" + std::to_string(index), openingAmount)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }

    // every thread moves money between the accounts, with a deterministic pattern of its own
    std::atomic<uint64_t> acceptedCount(0);
    std::atomic<uint64_t> refusedCount(0);
    std::atomic<uint64_t> otherCount(0);
    std::vector<std::thread> threads;
    for (size_t threadIndex = 0; threadIndex < threadCount; ++threadIndex) {
        threads.emplace_back([this, threadIndex, &acceptedCount, &refusedCount, &otherCount]() {
            for (size_t index = 0; index < transferCount; ++index) {
                // the request key is made of the thread and the number
                std::vector<uint8_t> requestKey(LedgerDefinitions::REQUEST_KEY_SIZE, 0);
                requestKey.at(0) = static_cast<uint8_t>(threadIndex + 1);
                requestKey.at(1) = static_cast<uint8_t>(index);
                requestKey.at(2) = 0xEE;
                const size_t fromIndex = (threadIndex * 3 + index) % accountCount;
                const size_t toIndex = (fromIndex + 1 + (index % (accountCount - 1)))
                                       % accountCount;
                const int64_t amount = static_cast<int64_t>(1 + (index * 37) % 400);
                const LedgerMessages::TransferRequest transferRequest(requestKey,
                                                                      "account"
                                                                          + std::to_string(
                                                                              fromIndex),
                                                                      "account"
                                                                          + std::to_string(toIndex),
                                                                      getEuro(amount),
                                                                      std::vector<uint8_t>());

                // the worker is called by the thread itself, as the pool threads call it
                ServerHandler::PeerRequest peerRequest;
                peerRequest.routingId = std::vector<uint8_t>({static_cast<uint8_t>(threadIndex)});
                peerRequest.envelope
                    = Envelope::Envelope(LedgerDefinitions::fromLedgerMessageType(
                                             LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST),
                                         1 + index,
                                         mockClock.getWallTime(),
                                         transferRequest.getBytes());
                std::vector<uint8_t> response;
                const Definitions::MessageStatusType messageStatusType
                    = ledgerWorker->onReceivedRequest(peerRequest, response);
                Envelope::Envelope envelope;
                if (messageStatusType != Definitions::MessageStatusType::DECODED
                    || Envelope::readEnvelope(response.data(), response.size(), envelope)
                           != Definitions::MessageStatusType::DECODED) {
                    ++otherCount;
                    continue;
                }
                const LedgerMessages::EntryResponse entryResponse(envelope.getBody().data(),
                                                                  envelope.getBody().size());
                if (entryResponse.getLedgerStatusType()
                    == LedgerDefinitions::LedgerStatusType::ACCEPTED) {
                    ++acceptedCount;
                } else if (entryResponse.getLedgerStatusType()
                           == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS) {
                    ++refusedCount;
                } else {
                    ++otherCount;
                }
            }
        });
    }
    std::for_each(threads.begin(), threads.end(), [](std::thread &thread) { thread.join(); });

    // every request ended with an entry or a refusal of the book
    REQUIRE(otherCount == static_cast<uint64_t>(0));
    REQUIRE(acceptedCount + refusedCount == static_cast<uint64_t>(threadCount * transferCount));
    REQUIRE(acceptedCount > static_cast<uint64_t>(0));
    REQUIRE(ledgerWorker->getPostedCount() == accountCount + acceptedCount);
    REQUIRE(ledgerWorker->getRequestCount() == accountCount + threadCount * transferCount);

    // the balances of the customers still add up to what was opened
    int64_t balanceSum = 0;
    for (size_t index = 0; index < accountCount; ++index) {
        const LedgerMessages::BalanceResponse balanceResponse
            = getBalance("", std::vector<uint8_t>(), "account" + std::to_string(index));
        REQUIRE(balanceResponse.getBalance().getAmount() >= 0);
        balanceSum += balanceResponse.getBalance().getAmount();
    }
    REQUIRE(balanceSum == static_cast<int64_t>(accountCount) * openingAmount);
    checkInvariants(ledgerWorker->getPostedCount());
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Clearing service holds, settles, credits and reverses the money of a transfer",
                 "[LedgerWorker][testClearingSteps]")
{
    // carol owns two accounts of the shard
    openWorker(true);
    addUser("carol", "password one");
    const std::vector<uint8_t> token = login("alice", "carol", "password one").getToken();
    REQUIRE(openAccount("alice", token, carolAccount, 1000)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(openAccount("alice", token, daveAccount, 0)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);

    // a hold keeps the balance and lowers what may leave the account
    const std::vector<uint8_t> holdKey(LedgerDefinitions::HOLD_KEY_SIZE, 0x31);
    REQUIRE(getEntry(ask("clearing",
                         LedgerDefinitions::LedgerMessageType::HOLD_REQUEST,
                         LedgerMessages::HoldRequest(
                             getRequestKey(), holdKey, carolAccount, getEuro(300), "carol")))
                .getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const LedgerMessages::BalanceResponse heldBalance = getBalance("alice", token, carolAccount);
    REQUIRE(heldBalance.getBalance().getEqual(getEuro(1000)));
    REQUIRE(heldBalance.getHeldAmount().getEqual(getEuro(300)));
    REQUIRE(
        getEntry(
            ask("alice",
                LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST,
                LedgerMessages::WithdrawRequest(getRequestKey(), carolAccount, getEuro(800), token)))
            .getLedgerStatusType()
        == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);

    // the settlement moves the held money to the clearing account and ends the hold
    REQUIRE(getEntry(ask("clearing",
                         LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST,
                         LedgerMessages::SettleRequest(getRequestKey(), holdKey)))
                .getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const LedgerMessages::BalanceResponse settledBalance = getBalance("alice", token, carolAccount);
    REQUIRE(settledBalance.getBalance().getEqual(getEuro(700)));
    REQUIRE(settledBalance.getHeldAmount().getEqual(getEuro(0)));
    REQUIRE(getEntry(ask("clearing",
                         LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST,
                         LedgerMessages::ReverseRequest(getRequestKey(), holdKey)))
                .getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND);

    // the credit of the receiving side pays out of the clearing account
    const std::vector<uint8_t> creditKey(LedgerDefinitions::HOLD_KEY_SIZE, 0x32);
    REQUIRE(
        getEntry(
            ask("clearing",
                LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST,
                LedgerMessages::CreditRequest(getRequestKey(), creditKey, daveAccount, getEuro(300))))
            .getLedgerStatusType()
        == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getBalance("alice", token, daveAccount).getBalance().getEqual(getEuro(300)));

    // a reversed hold makes the money available again
    const std::vector<uint8_t> reversedKey(LedgerDefinitions::HOLD_KEY_SIZE, 0x33);
    REQUIRE(getEntry(ask("clearing",
                         LedgerDefinitions::LedgerMessageType::HOLD_REQUEST,
                         LedgerMessages::HoldRequest(
                             getRequestKey(), reversedKey, carolAccount, getEuro(100), "carol")))
                .getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getEntry(ask("clearing",
                         LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST,
                         LedgerMessages::ReverseRequest(getRequestKey(), reversedKey)))
                .getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const LedgerMessages::BalanceResponse reversedBalance = getBalance("alice", token, carolAccount);
    REQUIRE(reversedBalance.getBalance().getEqual(getEuro(700)));
    REQUIRE(reversedBalance.getHeldAmount().getEqual(getEuro(0)));
    REQUIRE(ledgerWorker->getUnauthorisedCount() == static_cast<uint64_t>(0));
    checkInvariants(ledgerWorker->getPostedCount());
}

TEST_CASE_METHOD(TestLedgerWorker,
                 "Locked database answers BUSY, stores nothing and the retry goes through",
                 "[LedgerWorker][testBusy]")
{
    // an account and a second connection that holds the write lock
    openWorker();
    REQUIRE(openAccount("", std::vector<uint8_t>(), "alice", 100)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    LedgerDatabase::LedgerDatabase lockHolder(databasePath,
                                              firstShardName,
                                              LedgerDefinitions::SynchronousType::NORMAL,
                                              0);
    REQUIRE(lockHolder.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(lockHolder.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // the write waits for the busy timeout of the database, then answers BUSY without a stored response
    const uint16_t depositType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST);
    const std::vector<uint8_t> body = LedgerMessages::DepositRequest(getRequestKey(),
                                                                     aliceName,
                                                                     getEuro(5),
                                                                     std::vector<uint8_t>())
                                          .getBytes();
    const LedgerMessages::EntryResponse busyResponse = getEntry(
        send("", depositType, body, mockClock.getWallTime()));
    REQUIRE(busyResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::BUSY);
    REQUIRE(busyResponse.getEntryId() == static_cast<uint64_t>(0));

    // a read does not wait for the writer in the WAL mode
    REQUIRE(getBalance("", std::vector<uint8_t>(), "alice").getBalance().getEqual(getEuro(100)));

    // after the lock the same request is new, not a replay of the refusal
    lockHolder.rollbackTransaction();
    lockHolder.close();
    const LedgerMessages::EntryResponse retryResponse = getEntry(
        send("", depositType, body, mockClock.getWallTime()));
    REQUIRE(retryResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(retryResponse.getBalance().getEqual(getEuro(105)));
    REQUIRE(ledgerWorker->getReplayedCount() == static_cast<uint64_t>(0));
    REQUIRE_FALSE(ledgerWorker->getStorageFull());
    checkInvariants(2);
}
