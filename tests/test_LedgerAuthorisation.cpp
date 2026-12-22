#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/AccountBook.h"
#include "../apps/ledger/include/LedgerDatabase.h"
#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/LedgerMessages.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../apps/ledger/include/LedgerWorker.h"
#include "../apps/ledger/include/Money.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/ServerHandler.h"
#include "../security/include/Crypto.h"
#include "../tests/MockClock.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * One row of the authorisation table: a connection, a session and the status expected for every request type.
 */
struct AuthorisationRow
{
    std::string name;             // what the row shows
    std::string userId;           // ZAP user id of the connection
    std::string userName;         // user of the login request
    std::vector<uint8_t> token;   // session token of the requests that carry one
    std::string expectedStatuses; // one letter of getExpectedStatusType per column of the table
};

/*
 * Get the status of a letter of the authorisation table: A accepted, R not authorised, N not authenticated, H no hold.
 */
[[nodiscard]] LedgerDefinitions::LedgerStatusType getExpectedStatusType(const char letter)
{
    // the letters of the table
    switch (letter) {
    case 'A': {
        return LedgerDefinitions::LedgerStatusType::ACCEPTED;
    }
    case 'R': {
        return LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED;
    }
    case 'N': {
        return LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED;
    }
    case 'H': {
        return LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND;
    }
    default: {
        return LedgerDefinitions::LedgerStatusType::UNKNOWN;
    }
    }
}

} // namespace

class TestLedgerAuthorisation
{
public:
    /*
     * Ledger authorisation test fixture.
     */
    TestLedgerAuthorisation()
        : mockClock(4000ms, 1000000ms)
        , databasePath("netcom_test_ledger_authorisation.db")
        , password("a password of the test")
        , carolAccount("acarol")
        , daveAccount("bdave")
        , shardName("shard-0")
        , sessionKey()
        , ledgerWorker(nullptr)
        , requestIdCounter(0)
        , requestKeyCounter(0)
    {
        // the tests need libsodium for the keys and the hashes
        REQUIRE(Crypto::initialize());
        this->sessionKey = Crypto::getRandomBytes(LedgerDefinitions::SESSION_KEY_SIZE);

        // start without files of an earlier run
        this->removeFiles();
    }
    ~TestLedgerAuthorisation()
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
     * Create and open a worker with the roles of the allow-list of the tests.
     */
    void openWorker(const bool secured)
    {
        // alice and bob are clients, the clearing service and the auditor have their own roles
        LedgerWorker::LedgerWorkerOptions ledgerWorkerOptions;
        ledgerWorkerOptions.databasePath = this->databasePath;
        ledgerWorkerOptions.shardName = this->shardName;
        ledgerWorkerOptions.connectionCount = 1;
        ledgerWorkerOptions.synchronousType = LedgerDefinitions::SynchronousType::NORMAL;
        ledgerWorkerOptions.secured = secured;
        ledgerWorkerOptions.sessionKey = this->sessionKey;
        ledgerWorkerOptions.roles["alice"] = LedgerDefinitions::LedgerRoleType::CLIENT;
        ledgerWorkerOptions.roles["bob"] = LedgerDefinitions::LedgerRoleType::CLIENT;
        ledgerWorkerOptions.roles["clearing"] = LedgerDefinitions::LedgerRoleType::CLEARING;
        ledgerWorkerOptions.roles["auditor"] = LedgerDefinitions::LedgerRoleType::AUDITOR;
        this->ledgerWorker.reset(nullptr);
        this->ledgerWorker.reset(
            new LedgerWorker::LedgerWorker(this->mockClock, ledgerWorkerOptions));
        REQUIRE(this->ledgerWorker->open());
    }

    /*
     * Store a user with the hash of the password of the tests through a connection of its own.
     */
    void addUser(const std::string &userName) const
    {
        // hash first, the transaction is short
        std::string passwordHash;
        REQUIRE(Crypto::hashPassword(this->password, passwordHash));
        LedgerDatabase::LedgerDatabase ledgerDatabase(this->databasePath,
                                                      this->shardName,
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
     * Get the state of an account through a connection of its own.
     */
    [[nodiscard]] AccountBook::AccountState getAccountState(const std::string &accountName) const
    {
        // the account must exist
        LedgerDatabase::LedgerDatabase ledgerDatabase(this->databasePath,
                                                      this->shardName,
                                                      LedgerDefinitions::SynchronousType::NORMAL,
                                                      0);
        REQUIRE(ledgerDatabase.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        AccountBook::AccountState accountState;
        REQUIRE(ledgerDatabase.getAccountState(accountName, accountState)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        ledgerDatabase.close();
        return accountState;
    }

    /*
     * Check that the money of the shard is conserved and that the audit chain holds one record per posted entry.
     */
    void checkInvariants() const
    {
        // every currency sums to zero
        LedgerDatabase::LedgerDatabase ledgerDatabase(this->databasePath,
                                                      this->shardName,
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

        // the chain has a record for every posted entry
        uint64_t headSequence = 0;
        std::vector<uint8_t> headHash;
        REQUIRE(ledgerDatabase.getAuditHead(headSequence, headHash)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        REQUIRE(headSequence == this->ledgerWorker->getPostedCount());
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

        // expose the key
        return requestKey;
    }

    /*
     * Get a hold key of a row, a second marker byte tells holds and credits apart.
     */
    [[nodiscard]] static std::vector<uint8_t> getHoldKey(const size_t rowIndex, const uint8_t marker)
    {
        // the row and the marker fill the first bytes
        std::vector<uint8_t> holdKey(LedgerDefinitions::HOLD_KEY_SIZE, 0);
        holdKey.at(0) = static_cast<uint8_t>(rowIndex + 1);
        holdKey.at(1) = marker;

        // expose the key
        return holdKey;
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
     * Get the request types of the columns of the authorisation table.
     */
    [[nodiscard]] static std::vector<LedgerDefinitions::LedgerMessageType> getColumnTypes()
    {
        // every request type of the catalogue in its order
        return std::vector<LedgerDefinitions::LedgerMessageType>(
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
    }

    /*
     * Get the body of a column of a row: the requests act on the account of carol, money goes to dave.
     * The settlement and the reversal name the hold of the row, the credit a hold key of its own.
     */
    [[nodiscard]] std::vector<uint8_t> getColumnBody(
        const LedgerDefinitions::LedgerMessageType ledgerMessageType,
        const size_t rowIndex,
        const AuthorisationRow &authorisationRow)
    {
        // every request type has its body
        static constexpr uint8_t holdMarker = 0xA1;
        static constexpr uint8_t creditMarker = 0xC1;
        const std::vector<uint8_t> &token = authorisationRow.token;
        switch (ledgerMessageType) {
        case LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST: {
            return LedgerMessages::LoginRequest(authorisationRow.userName, this->password).getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST: {
            return LedgerMessages::OpenAccountRequest(this->getRequestKey(),
                                                      "row" + std::to_string(rowIndex),
                                                      getEuro(10),
                                                      token)
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST: {
            return LedgerMessages::DepositRequest(this->getRequestKey(),
                                                  this->carolAccount,
                                                  getEuro(5),
                                                  token)
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST: {
            return LedgerMessages::WithdrawRequest(this->getRequestKey(),
                                                   this->carolAccount,
                                                   getEuro(1),
                                                   token)
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST: {
            return LedgerMessages::TransferRequest(this->getRequestKey(),
                                                   this->carolAccount,
                                                   this->daveAccount,
                                                   getEuro(1),
                                                   token)
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST: {
            return LedgerMessages::BalanceRequest(this->carolAccount, token).getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST: {
            return LedgerMessages::StatementRequest(this->carolAccount, 0, 10, token).getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::HOLD_REQUEST: {
            return LedgerMessages::HoldRequest(this->getRequestKey(),
                                               getHoldKey(rowIndex, holdMarker),
                                               this->carolAccount,
                                               getEuro(1),
                                               "carol")
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST: {
            return LedgerMessages::CreditRequest(this->getRequestKey(),
                                                 getHoldKey(rowIndex, creditMarker),
                                                 this->daveAccount,
                                                 getEuro(1))
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST: {
            return LedgerMessages::SettleRequest(this->getRequestKey(),
                                                 getHoldKey(rowIndex, holdMarker))
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST: {
            return LedgerMessages::ReverseRequest(this->getRequestKey(),
                                                  getHoldKey(rowIndex, holdMarker))
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST: {
            return LedgerMessages::AuditRangeRequest(1, 5).getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::UNKNOWN:
        default: {
            return {};
        }
        }
    }

    /*
     * Send a request as a ZAP user id and get the status of the answer, which must be one of its type.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType send(
        const std::string &userId,
        const LedgerDefinitions::LedgerMessageType ledgerMessageType,
        const std::vector<uint8_t> &body)
    {
        // every request has its own id and the wall time of the clock
        ++this->requestIdCounter;
        ServerHandler::PeerRequest peerRequest;
        peerRequest.routingId = std::vector<uint8_t>({1, 2, 3});
        peerRequest.envelope = Envelope::Envelope(LedgerDefinitions::fromLedgerMessageType(
                                                      ledgerMessageType),
                                                  this->requestIdCounter,
                                                  this->mockClock.getWallTime(),
                                                  body);
        REQUIRE(peerRequest.envelope.getValid());
        peerRequest.userId = userId;

        // the worker answers every authorisation decision with a response of the request type
        std::vector<uint8_t> response;
        REQUIRE(this->ledgerWorker->onReceivedRequest(peerRequest, response)
                == Definitions::MessageStatusType::DECODED);
        Envelope::Envelope envelope;
        REQUIRE(Envelope::readEnvelope(response.data(), response.size(), envelope)
                == Definitions::MessageStatusType::DECODED);
        REQUIRE(envelope.getRequestId() == this->requestIdCounter);
        return getStatusType(envelope);
    }

    /*
     * Get the ledger status of a response envelope of any response type.
     */
    [[nodiscard]] static LedgerDefinitions::LedgerStatusType getStatusType(
        const Envelope::Envelope &envelope)
    {
        // read the body with the class of its type
        const uint8_t *data = envelope.getBody().data();
        const size_t size = envelope.getBody().size();
        switch (LedgerDefinitions::toLedgerMessageType(envelope.getMessageType())) {
        case LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE: {
            const LedgerMessages::LoginResponse loginResponse(data, size);
            REQUIRE(loginResponse.getValid());
            return loginResponse.getLedgerStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE: {
            const LedgerMessages::EntryResponse entryResponse(data, size);
            REQUIRE(entryResponse.getValid());
            return entryResponse.getLedgerStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE: {
            const LedgerMessages::BalanceResponse balanceResponse(data, size);
            REQUIRE(balanceResponse.getValid());
            return balanceResponse.getLedgerStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE: {
            const LedgerMessages::StatementResponse statementResponse(data, size);
            REQUIRE(statementResponse.getValid());
            return statementResponse.getLedgerStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE: {
            const LedgerMessages::AuditRangeResponse auditRangeResponse(data, size);
            REQUIRE(auditRangeResponse.getValid());
            return auditRangeResponse.getLedgerStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::UNKNOWN:
        default: {
            return LedgerDefinitions::LedgerStatusType::UNKNOWN;
        }
        }
    }

    /*
     * Log a user in on a connection and get the token, which must be issued.
     */
    [[nodiscard]] std::vector<uint8_t> login(const std::string &userId, const std::string &userName)
    {
        // send the login and read the token
        ++this->requestIdCounter;
        ServerHandler::PeerRequest peerRequest;
        peerRequest.envelope
            = Envelope::Envelope(LedgerDefinitions::fromLedgerMessageType(
                                     LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST),
                                 this->requestIdCounter,
                                 this->mockClock.getWallTime(),
                                 LedgerMessages::LoginRequest(userName, this->password).getBytes());
        peerRequest.userId = userId;
        std::vector<uint8_t> response;
        REQUIRE(this->ledgerWorker->onReceivedRequest(peerRequest, response)
                == Definitions::MessageStatusType::DECODED);
        Envelope::Envelope envelope;
        REQUIRE(Envelope::readEnvelope(response.data(), response.size(), envelope)
                == Definitions::MessageStatusType::DECODED);
        const LedgerMessages::LoginResponse loginResponse(envelope.getBody().data(),
                                                          envelope.getBody().size());
        REQUIRE(loginResponse.getValid());
        REQUIRE(loginResponse.getLedgerStatusType()
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        REQUIRE_FALSE(loginResponse.getToken().empty());
        return loginResponse.getToken();
    }

    /*
     * Send every column of every row and check its status, then get the number of refusals of the table.
     */
    [[nodiscard]] uint64_t checkTable(const std::vector<AuthorisationRow> &authorisationRows)
    {
        // every row has a status for every column
        const std::vector<LedgerDefinitions::LedgerMessageType> columnTypes = getColumnTypes();
        uint64_t refusedCount = 0;
        for (size_t rowIndex = 0; rowIndex < authorisationRows.size(); ++rowIndex) {
            const AuthorisationRow &authorisationRow = authorisationRows.at(rowIndex);
            REQUIRE(authorisationRow.expectedStatuses.size() == columnTypes.size());
            for (size_t columnIndex = 0; columnIndex < columnTypes.size(); ++columnIndex) {
                // the request of the cell gets the status of the cell
                const LedgerDefinitions::LedgerMessageType columnType = columnTypes.at(columnIndex);
                const LedgerDefinitions::LedgerStatusType expectedStatusType = getExpectedStatusType(
                    authorisationRow.expectedStatuses.at(columnIndex));
                REQUIRE_FALSE(expectedStatusType == LedgerDefinitions::LedgerStatusType::UNKNOWN);
                CAPTURE(authorisationRow.name);
                CAPTURE(LedgerDefinitions::getLedgerMessageTypeText(columnType));
                CAPTURE(LedgerDefinitions::getLedgerStatusTypeText(expectedStatusType));
                const LedgerDefinitions::LedgerStatusType ledgerStatusType
                    = this->send(authorisationRow.userId,
                                 columnType,
                                 this->getColumnBody(columnType, rowIndex, authorisationRow));
                CAPTURE(LedgerDefinitions::getLedgerStatusTypeText(ledgerStatusType));
                REQUIRE(ledgerStatusType == expectedStatusType);

                // the refusals of the session and of the role are counted
                if (expectedStatusType == LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED
                    || expectedStatusType
                           == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED) {
                    ++refusedCount;
                }
            }
        }

        // expose the number of refusals
        return refusedCount;
    }

    // delete copy and move operators
    TestLedgerAuthorisation(const TestLedgerAuthorisation &other) = delete;
    TestLedgerAuthorisation &operator=(const TestLedgerAuthorisation &other) = delete;
    TestLedgerAuthorisation(TestLedgerAuthorisation &&other) noexcept = delete;
    TestLedgerAuthorisation &operator=(TestLedgerAuthorisation &&other) noexcept = delete;

protected:
    MockClock::MockClock mockClock;                           // clock of the worker
    const std::string databasePath;                           // database file of a test
    const std::string password;                               // password of every user of the tests
    const std::string carolAccount;                           // account of carol
    const std::string daveAccount;                            // account of dave
    const std::string shardName;                              // name of the shard of the tests
    std::vector<uint8_t> sessionKey;                          // key of the session tokens
    std::unique_ptr<LedgerWorker::LedgerWorker> ledgerWorker; // worker under test
    uint64_t requestIdCounter;                                // request id of the last request
    uint32_t requestKeyCounter;                               // counter of the request keys
};

TEST_CASE_METHOD(TestLedgerAuthorisation,
                 "Every role reaches only its own request types",
                 "[LedgerAuthorisation][testRoleTable]")
{
    // carol owns acarol and dave owns bdave, each logged in on the connection of its own key
    openWorker(true);
    addUser("carol");
    addUser("dave");
    const std::vector<uint8_t> carolToken = login("alice", "carol");
    const std::vector<uint8_t> daveToken = login("bob", "dave");
    REQUIRE(send("alice",
                 LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
                 LedgerMessages::OpenAccountRequest(getRequestKey(),
                                                    carolAccount,
                                                    getEuro(1000),
                                                    carolToken)
                     .getBytes())
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(
        send("bob",
             LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
             LedgerMessages::OpenAccountRequest(getRequestKey(), daveAccount, getEuro(0), daveToken)
                 .getBytes())
        == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const uint64_t postedBefore = ledgerWorker->getPostedCount();
    const uint64_t refusedBefore = ledgerWorker->getUnauthorisedCount();

    // the columns: login, open, deposit, withdraw, transfer, balance, statement, hold, credit, settle, reverse, audit
    const std::vector<AuthorisationRow> authorisationRows(
        {{"client with its own token", "alice", "carol", carolToken, "AAAAAAARRRRR"},
         {"client without a token", "alice", "carol", std::vector<uint8_t>(), "ANNNNNNRRRRR"},
         {"client with the token of another key", "alice", "carol", daveToken, "ANNNNNNRRRRR"},
         {"client on the account of another user", "bob", "dave", daveToken, "AARRRRRRRRRR"},
         {"auditor", "auditor", "carol", std::vector<uint8_t>(), "RRRRRRRRRRRA"},
         {"clearing service", "clearing", "carol", carolToken, "RRRRRRRAAAHR"},
         {"key outside the allow-list", "mallory", "carol", carolToken, "RRRRRRRRRRRR"},
         {"connection without a ZAP user id", "", "carol", carolToken, "RRRRRRRRRRRR"}});
    const uint64_t refusedCount = checkTable(authorisationRows);

    // every refusal is counted, and only the accepted writes posted entries
    REQUIRE(ledgerWorker->getUnauthorisedCount() == refusedBefore + refusedCount);
    REQUIRE(ledgerWorker->getPostedCount() == postedBefore + static_cast<uint64_t>(8));
    checkInvariants();
}

TEST_CASE_METHOD(TestLedgerAuthorisation,
                 "Lab mode lets every peer reach every request type and keeps no owner",
                 "[LedgerAuthorisation][testInsecureTable]")
{
    // the accounts of the lab have no owner
    openWorker(false);
    REQUIRE(send("",
                 LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
                 LedgerMessages::OpenAccountRequest(getRequestKey(),
                                                    carolAccount,
                                                    getEuro(1000),
                                                    std::vector<uint8_t>())
                     .getBytes())
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(send("",
                 LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
                 LedgerMessages::OpenAccountRequest(getRequestKey(),
                                                    daveAccount,
                                                    getEuro(0),
                                                    std::vector<uint8_t>())
                     .getBytes())
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getAccountState(carolAccount).ownerName.empty());
    const std::vector<uint8_t> forgedToken({1, 2, 3});

    // the user id of the connection does not matter, nothing is refused for a role or a session
    const std::vector<AuthorisationRow> authorisationRows(
        {{"peer without a user id", "", "carol", std::vector<uint8_t>(), "AAAAAAAAAAHA"},
         {"unknown key with a forged token", "mallory", "nobody", forgedToken, "AAAAAAAAAAHA"}});
    REQUIRE(checkTable(authorisationRows) == static_cast<uint64_t>(0));
    REQUIRE(ledgerWorker->getUnauthorisedCount() == static_cast<uint64_t>(0));
    checkInvariants();
}

TEST_CASE_METHOD(TestLedgerAuthorisation,
                 "Token works only on the key that logged in",
                 "[LedgerAuthorisation][testForeignToken]")
{
    // carol logs in on the key of alice and opens her account
    openWorker(true);
    addUser("carol");
    const std::vector<uint8_t> token = login("alice", "carol");
    REQUIRE(
        send("alice",
             LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
             LedgerMessages::OpenAccountRequest(getRequestKey(), carolAccount, getEuro(100), token)
                 .getBytes())
        == LedgerDefinitions::LedgerStatusType::ACCEPTED);

    // the same token from the key of bob is not authenticated for any request that carries a token
    const uint64_t refusedBefore = ledgerWorker->getUnauthorisedCount();
    REQUIRE(send("bob",
                 LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST,
                 LedgerMessages::BalanceRequest(carolAccount, token).getBytes())
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    REQUIRE(send("bob",
                 LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST,
                 LedgerMessages::StatementRequest(carolAccount, 0, 10, token).getBytes())
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    REQUIRE(send("bob",
                 LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST,
                 LedgerMessages::WithdrawRequest(getRequestKey(), carolAccount, getEuro(50), token)
                     .getBytes())
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    REQUIRE(send("bob",
                 LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST,
                 LedgerMessages::TransferRequest(getRequestKey(),
                                                 carolAccount,
                                                 daveAccount,
                                                 getEuro(50),
                                                 token)
                     .getBytes())
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    REQUIRE(ledgerWorker->getUnauthorisedCount() == refusedBefore + 4);

    // a changed byte of the token is not authenticated on its own key either
    std::vector<uint8_t> forgedToken = token;
    forgedToken.back() = static_cast<uint8_t>(forgedToken.back() ^ 0x01);
    REQUIRE(send("alice",
                 LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST,
                 LedgerMessages::BalanceRequest(carolAccount, forgedToken).getBytes())
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);

    // after its expiry the token is expired on its own key and still not authenticated on another
    mockClock.advanceTime(LedgerSettings::SESSION_LIFETIME_MSEC + 1ms);
    REQUIRE(send("alice",
                 LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST,
                 LedgerMessages::BalanceRequest(carolAccount, token).getBytes())
            == LedgerDefinitions::LedgerStatusType::SESSION_EXPIRED);
    REQUIRE(send("bob",
                 LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST,
                 LedgerMessages::BalanceRequest(carolAccount, token).getBytes())
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);

    // nothing left the account
    REQUIRE(getAccountState(carolAccount).balance == static_cast<int64_t>(100));
    checkInvariants();
}

TEST_CASE_METHOD(TestLedgerAuthorisation,
                 "Owner comes from the session and a hold must name the owner of the account",
                 "[LedgerAuthorisation][testOwnerIdentity]")
{
    // the owner of an opened account is the user of the session, not the key of the connection
    openWorker(true);
    addUser("carol");
    const std::vector<uint8_t> token = login("alice", "carol");
    REQUIRE(
        send("alice",
             LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
             LedgerMessages::OpenAccountRequest(getRequestKey(), carolAccount, getEuro(100), token)
                 .getBytes())
        == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getAccountState(carolAccount).ownerName == "carol");

    // the clearing service must name the owner that it authenticated, another name is refused
    const std::vector<uint8_t> holdKey(LedgerDefinitions::HOLD_KEY_SIZE, 0x5A);
    REQUIRE(
        send("clearing",
             LedgerDefinitions::LedgerMessageType::HOLD_REQUEST,
             LedgerMessages::HoldRequest(getRequestKey(), holdKey, carolAccount, getEuro(10), "dave")
                 .getBytes())
        == LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED);
    REQUIRE(send("clearing",
                 LedgerDefinitions::LedgerMessageType::HOLD_REQUEST,
                 LedgerMessages::HoldRequest(getRequestKey(), holdKey, carolAccount, getEuro(10), "")
                     .getBytes())
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED);
    REQUIRE(getAccountState(carolAccount).heldAmount == static_cast<int64_t>(0));

    // the owner itself may not send a hold, only the clearing service does
    REQUIRE(
        send("alice",
             LedgerDefinitions::LedgerMessageType::HOLD_REQUEST,
             LedgerMessages::HoldRequest(getRequestKey(), holdKey, carolAccount, getEuro(10), "carol")
                 .getBytes())
        == LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED);

    // with the owner named the hold is taken and the reversal releases it
    REQUIRE(
        send("clearing",
             LedgerDefinitions::LedgerMessageType::HOLD_REQUEST,
             LedgerMessages::HoldRequest(getRequestKey(), holdKey, carolAccount, getEuro(10), "carol")
                 .getBytes())
        == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getAccountState(carolAccount).heldAmount == static_cast<int64_t>(10));
    REQUIRE(send("clearing",
                 LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST,
                 LedgerMessages::ReverseRequest(getRequestKey(), holdKey).getBytes())
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getAccountState(carolAccount).heldAmount == static_cast<int64_t>(0));
    REQUIRE(getAccountState(carolAccount).balance == static_cast<int64_t>(100));
    checkInvariants();
}
