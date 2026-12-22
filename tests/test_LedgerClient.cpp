#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/LedgerClient.h"
#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/LedgerServer.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../apps/ledger/include/Money.h"
#include "../core/include/Clock.h"
#include "../core/include/HostClock.h"
#include "../patterns/include/ShardMap.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"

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

class TestLedgerClient
{
public:
    /*
     * Ledger client test fixture with two shards in the lab mode, each shard in a context of its own.
     */
    TestLedgerClient()
        : clock()
        , contexts()
        , servers()
        , databasePaths()
        , clientContext()
    {}
    ~TestLedgerClient()
    {
        // servers end before their contexts, then the database files go
        this->servers.clear();
        this->contexts.clear();
        std::for_each(this->databasePaths.cbegin(),
                      this->databasePaths.cend(),
                      [](const std::string &databasePath) {
                          [[maybe_unused]] const int mainResult = std::remove(databasePath.c_str());
                          [[maybe_unused]] const int walResult = std::remove(
                              (databasePath + "-wal").c_str());
                          [[maybe_unused]] const int sharedResult = std::remove(
                              (databasePath + "-shm").c_str());
                      });
    }

    /*
     * Start the shards 0 to count - 1 and require that they run.
     */
    void startShards(const size_t shardCount)
    {
        // every shard has its context, its database and its free port
        static size_t runNumber = 0;
        ++runNumber;
        for (size_t shardIndex = 0; shardIndex < shardCount; ++shardIndex) {
            this->contexts.emplace_back(new Context::Context());
            LedgerServer::LedgerServerOptions ledgerServerOptions;
            ledgerServerOptions.endpoint = TestSupport::getWildcardEndpoint();
            ledgerServerOptions.databasePath = "netcom-ledger-client-test-"
                                               + std::to_string(runNumber) + "-"
                                               + std::to_string(shardIndex) + ".db";
            ledgerServerOptions.shardIndex = shardIndex;
            ledgerServerOptions.shardCount = shardCount;
            ledgerServerOptions.secured = false;
            this->databasePaths.push_back(ledgerServerOptions.databasePath);
            this->servers.emplace_back(new LedgerServer::LedgerServer(*this->contexts.back(),
                                                                      this->clock,
                                                                      ledgerServerOptions));
            REQUIRE(this->servers.back()->open());
        }
    }

    /*
     * Get the options of a client of the started shards.
     */
    [[nodiscard]] LedgerClient::LedgerClientOptions getOptions() const
    {
        // one endpoint per shard
        LedgerClient::LedgerClientOptions ledgerClientOptions;
        ledgerClientOptions.secured = false;
        std::for_each(this->servers.cbegin(),
                      this->servers.cend(),
                      [&ledgerClientOptions](
                          const std::unique_ptr<LedgerServer::LedgerServer> &server) {
                          ledgerClientOptions.shardEndpoints.push_back(
                              std::vector<std::string>(1, server->getEndpoint()));
                      });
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

    // delete copy and move operators
    TestLedgerClient(const TestLedgerClient &other) = delete;
    TestLedgerClient &operator=(const TestLedgerClient &other) = delete;
    TestLedgerClient(TestLedgerClient &&other) noexcept = delete;
    TestLedgerClient &operator=(TestLedgerClient &&other) noexcept = delete;

protected:
    ScaledClock clock;                                       // clock of servers and clients
    std::vector<std::unique_ptr<Context::Context>> contexts; // context of every shard
    std::vector<std::unique_ptr<LedgerServer::LedgerServer>> servers; // running shards
    std::vector<std::string> databasePaths;                           // files to remove
    Context::Context clientContext;                                   // context of the clients
};

TEST_CASE_METHOD(TestLedgerClient,
                 "Shard names and default endpoints follow the port table",
                 "[LedgerClient][testNames]")
{
    // names and ports of the table
    REQUIRE(LedgerClient::getShardName(0) == "shard-0");
    REQUIRE(LedgerClient::getShardName(12) == "shard-12");
    static constexpr size_t shardCount = 3;
    const std::vector<std::vector<std::string>> endpoints = LedgerClient::getDefaultShardEndpoints(
        shardCount);
    REQUIRE(endpoints.size() == shardCount);
    REQUIRE(endpoints.at(0) == std::vector<std::string>{"tcp://127.0.0.1:5570"});
    REQUIRE(endpoints.at(2) == std::vector<std::string>{"tcp://127.0.0.1:5572"});
    REQUIRE(LedgerClient::getDefaultShardEndpoints(0).empty());

    // every shard has its own audit feed, not only the first one
    const std::vector<std::string> auditEndpoints = LedgerClient::getDefaultAuditEndpoints(2);
    REQUIRE(auditEndpoints.size() == size_t{2});
    REQUIRE(auditEndpoints.at(0) == "tcp://127.0.0.1:5572");
    REQUIRE(auditEndpoints.at(1) == "tcp://127.0.0.1:5573");
    REQUIRE(LedgerClient::getDefaultAuditEndpoints(0).empty());
}

TEST_CASE_METHOD(TestLedgerClient,
                 "Shard endpoints parse in both forms",
                 "[LedgerClient][testParseEndpoints]")
{
    static constexpr size_t singleCount = 1;
    static constexpr size_t pairCount = 2;

    // a plain list belongs to shard 0, in its order
    std::vector<std::vector<std::string>> shardEndpoints;
    std::string reason;
    REQUIRE(LedgerClient::parseShardEndpoints("tcp://127.0.0.1:6000,tcp://127.0.0.1:6001",
                                              1,
                                              shardEndpoints,
                                              reason));
    REQUIRE(shardEndpoints.size() == singleCount);
    REQUIRE(shardEndpoints.at(0)
            == std::vector<std::string>{"tcp://127.0.0.1:6000", "tcp://127.0.0.1:6001"});

    // numbered items choose the shard, several items of a shard are its failover list
    REQUIRE(LedgerClient::parseShardEndpoints(
        "0=tcp://127.0.0.1:6000,1=tcp://127.0.0.1:6100,1=tcp://127.0.0.1:6101",
        2,
        shardEndpoints,
        reason));
    REQUIRE(shardEndpoints.size() == pairCount);
    REQUIRE(shardEndpoints.at(0) == std::vector<std::string>{"tcp://127.0.0.1:6000"});
    REQUIRE(shardEndpoints.at(1)
            == std::vector<std::string>{"tcp://127.0.0.1:6100", "tcp://127.0.0.1:6101"});

    // other transports are endpoints too
    REQUIRE(LedgerClient::parseShardEndpoints("inproc://one", 1, shardEndpoints, reason));
    REQUIRE(shardEndpoints.at(0) == std::vector<std::string>{"inproc://one"});
}

TEST_CASE_METHOD(TestLedgerClient,
                 "Shard endpoints that are wrong are refused with a reason",
                 "[LedgerClient][testParseRefused]")
{
    // every text of the list breaks one rule
    static const std::vector<std::string> texts = {"",
                                                   ",",
                                                   std::string("tcp://127.0.0.1:6000,"),
                                                   "0=",
                                                   "=tcp://127.0.0.1:6000",
                                                   std::string("x=tcp://127.0.0.1:6000"),
                                                   "2=tcp://127.0.0.1:6000",
                                                   "-1=tcp://127.0.0.1:6000",
                                                   "0=tcp://127.0.0.1:6000,1",
                                                   std::string("http://127.0.0.1:6000"),
                                                   "127.0.0.1:6000",
                                                   "1=tcp://127.0.0.1:6001"};
    std::for_each(texts.cbegin(), texts.cend(), [](const std::string &text) {
        std::vector<std::vector<std::string>> shardEndpoints;
        std::string reason;
        CAPTURE(text);
        REQUIRE_FALSE(LedgerClient::parseShardEndpoints(text, 2, shardEndpoints, reason));
        REQUIRE_FALSE(reason.empty());
    });

    // a shard without an endpoint is named in the reason
    std::vector<std::vector<std::string>> shardEndpoints;
    std::string reason;
    REQUIRE_FALSE(
        LedgerClient::parseShardEndpoints("0=tcp://127.0.0.1:6000", 2, shardEndpoints, reason));
    REQUIRE(reason.find('1') < reason.size());

    // no shards at all can not be served
    REQUIRE_FALSE(
        LedgerClient::parseShardEndpoints("tcp://127.0.0.1:6000", 0, shardEndpoints, reason));
}

TEST_CASE_METHOD(TestLedgerClient,
                 "A client routes accounts like the shard map of the ledger",
                 "[LedgerClient][testRouting]")
{
    // two shards, the client needs no server for the routing
    LedgerClient::LedgerClientOptions ledgerClientOptions;
    ledgerClientOptions.secured = false;
    ledgerClientOptions.shardEndpoints = LedgerClient::getDefaultShardEndpoints(2);
    const LedgerClient::LedgerClient ledgerClient(clientContext, clock, ledgerClientOptions);
    REQUIRE(ledgerClient.getShardCount() == uint64_t{2});

    // the ring of the settings gives the same shard as the client
    ShardMap::ShardMap shardMap(LedgerSettings::SHARD_MAP_SEED,
                                LedgerSettings::SHARD_VIRTUAL_NODE_COUNT);
    REQUIRE(shardMap.addShard(LedgerClient::getShardName(0)));
    REQUIRE(shardMap.addShard(LedgerClient::getShardName(1)));
    static constexpr size_t accountCount = 200;
    std::vector<size_t> counts(2, 0);
    for (size_t number = 0; number < accountCount; ++number) {
        const std::string accountName = "customer-" + std::to_string(number);
        std::string shardName;
        REQUIRE(shardMap.getShard(accountName, shardName));
        const size_t shardIndex = ledgerClient.getShardIndex(accountName);
        REQUIRE(LedgerClient::getShardName(shardIndex) == shardName);
        REQUIRE(ledgerClient.getShardIndex(accountName) == shardIndex);
        ++counts.at(shardIndex);
    }

    // both shards get accounts
    REQUIRE(counts.at(0) > uint64_t{0});
    REQUIRE(counts.at(1) > uint64_t{0});
}

TEST_CASE_METHOD(TestLedgerClient,
                 "A client opens, deposits, withdraws and reads on its shard",
                 "[LedgerClient][testAccountFlow]")
{
    // one client over two shards
    startShards(2);
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getOptions());
    REQUIRE(ledgerClient.open());
    const std::string accountName = getAccountOfShard(ledgerClient, 1, 0);

    // opening deposit
    LedgerClient::LedgerResult openResult;
    REQUIRE(ledgerClient.sendOpenAccountRequest(accountName,
                                                getEuro(1000),
                                                std::vector<uint8_t>(),
                                                openResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(openResult.balance.getAmount() == 1000);
    REQUIRE(openResult.entryId > uint64_t{0});
    REQUIRE(openResult.shardName == "shard-1");
    REQUIRE(openResult.requestKey.size() == LedgerDefinitions::REQUEST_KEY_SIZE);

    // deposit and withdraw move the balance
    LedgerClient::LedgerResult depositResult;
    REQUIRE(ledgerClient.sendDepositRequest(accountName,
                                            getEuro(500),
                                            std::vector<uint8_t>(),
                                            depositResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(depositResult.balance.getAmount() == 1500);
    LedgerClient::LedgerResult withdrawResult;
    REQUIRE(ledgerClient.sendWithdrawRequest(accountName,
                                             getEuro(200),
                                             std::vector<uint8_t>(),
                                             withdrawResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(withdrawResult.balance.getAmount() == 1300);
    REQUIRE(withdrawResult.entryId > depositResult.entryId);

    static constexpr size_t lineCount = 3;
    static constexpr size_t singleCount = 1;

    // balance and statement agree
    LedgerClient::LedgerResult balanceResult;
    REQUIRE(ledgerClient.sendBalanceRequest(accountName, balanceResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(balanceResult.balance.getAmount() == 1300);
    REQUIRE(balanceResult.heldAmount.getAmount() == 0);
    LedgerClient::LedgerResult statementResult;
    REQUIRE(ledgerClient.sendStatementRequest(accountName, 0, 10, statementResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(statementResult.statementLines.size() == lineCount);
    REQUIRE(statementResult.statementLines.back().balanceAfter.getAmount() == 1300);
    REQUIRE_FALSE(statementResult.more);

    // a page of one line says that more exist
    LedgerClient::LedgerResult pageResult;
    REQUIRE(ledgerClient.sendStatementRequest(accountName, 0, 1, pageResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(pageResult.statementLines.size() == singleCount);
    REQUIRE(pageResult.more);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestLedgerClient,
                 "A server refusal arrives as its status",
                 "[LedgerClient][testRefusals]")
{
    // two shards and an account with little money
    startShards(2);
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getOptions());
    REQUIRE(ledgerClient.open());
    const std::string accountName = getAccountOfShard(ledgerClient, 0, 0);
    LedgerClient::LedgerResult result;
    REQUIRE(ledgerClient.sendOpenAccountRequest(accountName,
                                                getEuro(100),
                                                std::vector<uint8_t>(),
                                                result)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);

    // the same name twice
    REQUIRE(ledgerClient.sendOpenAccountRequest(accountName,
                                                getEuro(100),
                                                std::vector<uint8_t>(),
                                                result)
            == LedgerDefinitions::LedgerStatusType::ACCOUNT_EXISTS);
    REQUIRE(result.shardName == "shard-0");

    // more than the balance
    REQUIRE(
        ledgerClient.sendWithdrawRequest(accountName, getEuro(101), std::vector<uint8_t>(), result)
        == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);

    // an account that does not exist
    const std::string missingName = getAccountOfShard(ledgerClient, 0, 1);
    REQUIRE(ledgerClient.sendDepositRequest(missingName, getEuro(1), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
    REQUIRE(ledgerClient.sendBalanceRequest(missingName, result)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);

    // an amount that is not positive and a currency that does not exist
    REQUIRE(ledgerClient.sendDepositRequest(accountName, getEuro(0), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT);
    REQUIRE(ledgerClient.sendDepositRequest(accountName,
                                            Money::Money(5, "USD"),
                                            std::vector<uint8_t>(),
                                            result)
            == LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH);

    // an account name that breaks the naming rule
    REQUIRE(ledgerClient.sendOpenAccountRequest("no spaces allowed",
                                                getEuro(1),
                                                std::vector<uint8_t>(),
                                                result)
            == LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestLedgerClient,
                 "A request key makes a repeated request apply once",
                 "[LedgerClient][testRequestKey]")
{
    // one account and a deposit with a key of our own
    startShards(2);
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getOptions());
    REQUIRE(ledgerClient.open());
    const std::string accountName = getAccountOfShard(ledgerClient, 0, 0);
    LedgerClient::LedgerResult openResult;
    REQUIRE(ledgerClient.sendOpenAccountRequest(accountName,
                                                getEuro(100),
                                                std::vector<uint8_t>(),
                                                openResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const std::vector<uint8_t> requestKey(LedgerDefinitions::REQUEST_KEY_SIZE, 0x5A);
    LedgerClient::LedgerResult firstResult;
    REQUIRE(ledgerClient.sendDepositRequest(accountName, getEuro(50), requestKey, firstResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(firstResult.requestKey == requestKey);

    // the second run is answered with the stored response of the first
    LedgerClient::LedgerResult secondResult;
    REQUIRE(ledgerClient.sendDepositRequest(accountName, getEuro(50), requestKey, secondResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(secondResult.entryId == firstResult.entryId);
    REQUIRE(secondResult.balance.getAmount() == firstResult.balance.getAmount());
    LedgerClient::LedgerResult balanceResult;
    REQUIRE(ledgerClient.sendBalanceRequest(accountName, balanceResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(balanceResult.balance.getAmount() == 150);

    // the same key with another amount is a different request
    LedgerClient::LedgerResult otherResult;
    REQUIRE(ledgerClient.sendDepositRequest(accountName, getEuro(51), requestKey, otherResult)
            == LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST);

    // a key of the wrong size is refused before it leaves the client
    const std::vector<uint8_t> shortKey(LedgerDefinitions::REQUEST_KEY_SIZE - 1, 0x01);
    LedgerClient::LedgerResult shortResult;
    REQUIRE(ledgerClient.sendDepositRequest(accountName, getEuro(1), shortKey, shortResult)
            == LedgerDefinitions::LedgerStatusType::INVALID_REQUEST);

    // keys that the client makes differ from one request to the next
    LedgerClient::LedgerResult thirdResult;
    REQUIRE(
        ledgerClient.sendDepositRequest(accountName, getEuro(1), std::vector<uint8_t>(), thirdResult)
        == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    LedgerClient::LedgerResult fourthResult;
    REQUIRE(ledgerClient.sendDepositRequest(accountName,
                                            getEuro(1),
                                            std::vector<uint8_t>(),
                                            fourthResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(thirdResult.requestKey.size() == LedgerDefinitions::REQUEST_KEY_SIZE);
    REQUIRE_FALSE(TestSupport::getHexText(thirdResult.requestKey)
                  == TestSupport::getHexText(fourthResult.requestKey));
    ledgerClient.close();
}

TEST_CASE_METHOD(TestLedgerClient,
                 "A transfer on one shard stays on that shard",
                 "[LedgerClient][testLocalTransfer]")
{
    // two accounts of one shard
    startShards(2);
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getOptions());
    REQUIRE(ledgerClient.open());
    const std::string fromName = getAccountOfShard(ledgerClient, 1, 0);
    const std::string toName = getAccountOfShard(ledgerClient, 1, 1);
    LedgerClient::LedgerResult result;
    REQUIRE(
        ledgerClient.sendOpenAccountRequest(fromName, getEuro(1000), std::vector<uint8_t>(), result)
        == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(ledgerClient.sendOpenAccountRequest(toName, getEuro(0), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);

    // the shard answers, not a clearing service
    REQUIRE(ledgerClient
                .sendTransferRequest(fromName, toName, getEuro(300), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(result.shardName == "shard-1");
    REQUIRE(result.balance.getAmount() == 700);
    REQUIRE(ledgerClient
                .sendTransferRequest(fromName, fromName, getEuro(1), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::SAME_ACCOUNT);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestLedgerClient,
                 "A transfer across shards needs the clearing service",
                 "[LedgerClient][testCrossShardWithoutClearing]")
{
    // no clearing endpoint is configured
    startShards(2);
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getOptions());
    REQUIRE(ledgerClient.open());
    const std::string fromName = getAccountOfShard(ledgerClient, 0, 0);
    const std::string toName = getAccountOfShard(ledgerClient, 1, 0);
    LedgerClient::LedgerResult result;
    REQUIRE(
        ledgerClient.sendOpenAccountRequest(fromName, getEuro(1000), std::vector<uint8_t>(), result)
        == LedgerDefinitions::LedgerStatusType::ACCEPTED);

    // the shard of the source is not asked to do what it can not do
    REQUIRE(ledgerClient
                .sendTransferRequest(fromName, toName, getEuro(10), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::WRONG_SHARD);
    LedgerClient::LedgerResult balanceResult;
    REQUIRE(ledgerClient.sendBalanceRequest(fromName, balanceResult)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(balanceResult.balance.getAmount() == 1000);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestLedgerClient,
                 "A client fails over to the next endpoint of its shard",
                 "[LedgerClient][testFailover]")
{
    // the first endpoint of shard 0 is a port without a server
    startShards(2);
    LedgerClient::LedgerClientOptions ledgerClientOptions = getOptions();
    const std::string liveEndpoint = ledgerClientOptions.shardEndpoints.at(0).front();
    ledgerClientOptions.shardEndpoints.at(0) = {"tcp://127.0.0.1:1", liveEndpoint};
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, ledgerClientOptions);
    REQUIRE(ledgerClient.open());
    const std::string accountName = getAccountOfShard(ledgerClient, 0, 0);

    // the request gets its answer from the second endpoint and the report tells the way
    LedgerClient::LedgerResult result;
    REQUIRE(
        ledgerClient.sendOpenAccountRequest(accountName, getEuro(10), std::vector<uint8_t>(), result)
        == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(result.retryReport.attemptCount > uint64_t{1});
    REQUIRE(result.retryReport.endpoints.size() >= uint64_t{2});
    REQUIRE(result.balance.getAmount() == 10);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestLedgerClient,
                 "A request without an answer ends unknown with its report and its key",
                 "[LedgerClient][testOutcomeUnknown]")
{
    // no server listens on the port
    LedgerClient::LedgerClientOptions ledgerClientOptions;
    ledgerClientOptions.secured = false;
    ledgerClientOptions.shardEndpoints = {{"tcp://127.0.0.1:1"}};
    ledgerClientOptions.seed = 7;
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, ledgerClientOptions);
    REQUIRE(ledgerClient.open());
    LedgerClient::LedgerResult result;
    REQUIRE(ledgerClient.sendDepositRequest("account-1", getEuro(5), std::vector<uint8_t>(), result)
            == LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN);
    REQUIRE(result.ledgerStatusType == LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN);
    REQUIRE(result.requestKey.size() == LedgerDefinitions::REQUEST_KEY_SIZE);
    REQUIRE(result.retryReport.attemptCount > uint64_t{1});
    REQUIRE(result.retryReport.endpoints.size() >= uint64_t{1});
    REQUIRE(result.shardName == "shard-0");

    // a read has no key to report, and ends the same way
    LedgerClient::LedgerResult balanceResult;
    REQUIRE(ledgerClient.sendBalanceRequest("account-1", balanceResult)
            == LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestLedgerClient,
                 "Bytes of the hostile tests reach the shard and its answer comes back",
                 "[LedgerClient][testSendBytes]")
{
    // a body that is no message is refused by the shard
    startShards(1);
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, getOptions());
    REQUIRE(ledgerClient.open());
    uint16_t answerMessageType = 0;
    std::vector<uint8_t> answerBody;
    LedgerClient::LedgerResult result;
    const LedgerDefinitions::LedgerStatusType ledgerStatusType
        = ledgerClient.sendBytes(0,
                                 LedgerDefinitions::fromLedgerMessageType(
                                     LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST),
                                 std::vector<uint8_t>{0xFF, 0x00},
                                 answerMessageType,
                                 answerBody,
                                 result);
    REQUIRE_FALSE(ledgerStatusType == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE_FALSE(ledgerStatusType == LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN);

    // a shard that does not exist is no destination
    REQUIRE(ledgerClient
                .sendBytes(5, 0x0101, std::vector<uint8_t>(), answerMessageType, answerBody, result)
            != LedgerDefinitions::LedgerStatusType::ACCEPTED);
    ledgerClient.close();
}

TEST_CASE_METHOD(TestLedgerClient,
                 "A secured client without keys does not open",
                 "[LedgerClient][testSecuredWithoutKeys]")
{
    // the key directory has no key pair of that name
    LedgerClient::LedgerClientOptions ledgerClientOptions;
    ledgerClientOptions.secured = true;
    ledgerClientOptions.keyDirectory = ".";
    ledgerClientOptions.keyName = "netcom-ledger-client-test-missing-key";
    ledgerClientOptions.serverKeyName = "netcom-ledger-client-test-missing-server";
    ledgerClientOptions.shardEndpoints = LedgerClient::getDefaultShardEndpoints(1);
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, ledgerClientOptions);
    REQUIRE_FALSE(ledgerClient.open());
}

TEST_CASE_METHOD(TestLedgerClient,
                 "The token of a client is kept and replaced",
                 "[LedgerClient][testToken]")
{
    // a new client has none
    LedgerClient::LedgerClientOptions ledgerClientOptions;
    ledgerClientOptions.secured = false;
    ledgerClientOptions.shardEndpoints = LedgerClient::getDefaultShardEndpoints(1);
    LedgerClient::LedgerClient ledgerClient(clientContext, clock, ledgerClientOptions);
    REQUIRE(ledgerClient.getToken().empty());
    const std::vector<uint8_t> token(8, 0x11);
    ledgerClient.setToken(token);
    REQUIRE(ledgerClient.getToken() == token);
    ledgerClient.setToken(std::vector<uint8_t>());
    REQUIRE(ledgerClient.getToken().empty());
}
