#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/IdempotencyTable.h"
#include "../apps/ledger/include/LedgerMessages.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../security/include/Crypto.h"

using namespace netcom;

class TestIdempotencyTable
{
public:
    /*
     * Idempotency table test fixture.
     */
    TestIdempotencyTable()
        : databasePath("netcom_test_idempotency_table.db")
        , shardName("shard-0")
        , clientName("client-a")
        , otherClientName("client-b")
        , setupName("setup")
        , ownerName("owner")
        , database()
        , table()
    {
        // start without files of an earlier run
        this->removeFiles();
    }
    ~TestIdempotencyTable()
    {
        // close the database before its files go
        this->table.reset(nullptr);
        this->database.reset(nullptr);
        this->removeFiles();
    }

    /*
     * Remove the files of the fixture, with the WAL and shared memory files of the database.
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
     * Open the database of the fixture with the account of alice and a table with a retention.
     */
    void openDatabase(const int64_t openingAmount, const std::chrono::milliseconds retention)
    {
        // open the database and the table
        this->database.reset(
            new LedgerDatabase::LedgerDatabase(this->databasePath,
                                               this->shardName,
                                               LedgerDefinitions::SynchronousType::NORMAL,
                                               0));
        REQUIRE(this->database->open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        this->table.reset(new IdempotencyTable::IdempotencyTable(*this->database, retention));

        // a setup client opens alice under its own key
        AccountBook::AccountBook accountBook;
        AccountBook::BookEntry bookEntry;
        uint64_t entryId = 0;
        REQUIRE(accountBook.openAccount("alice",
                                        this->ownerName,
                                        Money::Money(openingAmount, "EUR"),
                                        bookEntry)
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        REQUIRE(this->database->beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        REQUIRE(this->database->storeEntry(bookEntry,
                                           accountBook,
                                           this->setupName,
                                           getKey(1),
                                           this->ownerName,
                                           std::chrono::milliseconds(1),
                                           entryId)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        REQUIRE(this->database->commitTransaction()
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    }

    /*
     * Check a deposit request inside a write transaction that rolls back, as a worker looks a request up.
     */
    [[nodiscard]] IdempotencyTable::IdempotencyStatusType checkDeposit(
        const std::string &scope,
        const uint64_t keyNumber,
        const int64_t amount,
        uint16_t &messageType,
        std::vector<uint8_t> &responseBody,
        uint64_t &entryId)
    {
        // look the request up under the write lock
        if (this->database->beginTransaction() != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            return IdempotencyTable::IdempotencyStatusType::FAILED;
        }
        const IdempotencyTable::IdempotencyStatusType result = this->table->check(scope,
                                                                                  getKey(keyNumber),
                                                                                  getFingerprint(
                                                                                      amount),
                                                                                  messageType,
                                                                                  responseBody,
                                                                                  entryId);
        this->database->rollbackTransaction();
        return result;
    }

    /*
     * Remember an entry response with a status for a deposit request of one cent, committed when asked to.
     */
    [[nodiscard]] bool rememberDeposit(const uint64_t keyNumber,
                                       const LedgerDefinitions::LedgerStatusType statusType,
                                       const std::chrono::milliseconds wallTime,
                                       const bool committed)
    {
        // remember inside a transaction of its own
        if (this->database->beginTransaction() != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            return false;
        }
        const bool remembered = this->table->remember(clientName,
                                                      getKey(keyNumber),
                                                      getFingerprint(1),
                                                      getResponseType(),
                                                      getResponseBody(statusType, 0),
                                                      wallTime);
        if (!committed || !remembered) {
            this->database->rollbackTransaction();
            return remembered;
        }
        return this->database->commitTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED;
    }

    /*
     * Get the balance of alice, or minus one when it cannot be read.
     */
    [[nodiscard]] int64_t getAliceBalance() const
    {
        // read the row of alice
        AccountBook::AccountState accountState;
        if (this->database->getAccountState("alice", accountState)
            != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            return -1;
        }
        return accountState.balance;
    }

    /*
     * Get the request key of a number, 16 bytes with the number big-endian at the end.
     */
    [[nodiscard]] static std::vector<uint8_t> getKey(const uint64_t number)
    {
        // write the eight bytes of the number from the end
        std::vector<uint8_t> key(LedgerDefinitions::REQUEST_KEY_SIZE, 0);
        for (size_t index = 0; index < sizeof(number); ++index) {
            key[key.size() - 1 - index] = static_cast<uint8_t>(number >> (8 * index));
        }
        return key;
    }

    /*
     * Get the fingerprint of a deposit request with the amount as its content, empty when hashing fails.
     * It never asserts, because worker threads call it and Catch2 assertions are not thread-safe.
     */
    [[nodiscard]] static std::vector<uint8_t> getFingerprint(const int64_t amount)
    {
        // hash the type and the amount, an empty fingerprint fails the check of the table
        std::vector<uint8_t> fingerprint;
        const bool hashed = IdempotencyTable::getRequestFingerprint(
            LedgerDefinitions::fromLedgerMessageType(
                LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST),
            Money::Money(amount, "EUR").getBytes(),
            fingerprint);
        return hashed ? fingerprint : std::vector<uint8_t>();
    }

    /*
     * Get the message type of an entry response.
     */
    [[nodiscard]] static uint16_t getResponseType()
    {
        // expose the wire value
        return LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE);
    }

    /*
     * Get the body of an entry response with a status.
     */
    [[nodiscard]] static std::vector<uint8_t> getResponseBody(
        const LedgerDefinitions::LedgerStatusType statusType, const uint64_t entryId)
    {
        // encode the response with a zero balance
        return LedgerMessages::EntryResponse(statusType, entryId, Money::Money(0, "EUR")).getBytes();
    }

    /*
     * Handle a deposit request of alice like a worker does, in one transaction, and get the idempotency status.
     * A new request posts its entry and remembers its response, a replayed one changes nothing.
     * It never asserts, because worker threads call it and Catch2 assertions are not thread-safe.
     */
    [[nodiscard]] static IdempotencyTable::IdempotencyStatusType handleDeposit(
        LedgerDatabase::LedgerDatabase &ledgerDatabase,
        IdempotencyTable::IdempotencyTable &idempotencyTable,
        const std::string &scope,
        const uint64_t keyNumber,
        const int64_t amount,
        const std::chrono::milliseconds wallTime,
        uint64_t &entryId)
    {
        // take the write lock before the check, so two servers never both see a new request
        if (ledgerDatabase.beginTransaction() != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            return IdempotencyTable::IdempotencyStatusType::FAILED;
        }
        uint16_t messageType = 0;
        std::vector<uint8_t> responseBody;
        const std::vector<uint8_t> fingerprint = getFingerprint(amount);
        const IdempotencyTable::IdempotencyStatusType result = idempotencyTable.check(
            scope, getKey(keyNumber), fingerprint, messageType, responseBody, entryId);

        // a new request posts the deposit of the owner and remembers its answer in the same transaction
        const std::string ownerOfAlice = "owner";
        AccountBook::AccountBook accountBook;
        AccountBook::BookEntry bookEntry;
        const bool handled
            = result != IdempotencyTable::IdempotencyStatusType::NEW
              || (ledgerDatabase.loadAccounts(std::vector<std::string>({"alice", "@external:EUR"}),
                                              accountBook)
                      == LedgerDatabase::DatabaseStatusType::SUCCEEDED
                  && accountBook.deposit("alice", Money::Money(amount, "EUR"), bookEntry)
                         == LedgerDefinitions::LedgerStatusType::ACCEPTED
                  && ledgerDatabase.storeEntry(bookEntry,
                                               accountBook,
                                               scope,
                                               getKey(keyNumber),
                                               ownerOfAlice,
                                               wallTime,
                                               entryId)
                         == LedgerDatabase::DatabaseStatusType::SUCCEEDED
                  && idempotencyTable
                         .remember(scope,
                                   getKey(keyNumber),
                                   fingerprint,
                                   getResponseType(),
                                   getResponseBody(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                                   entryId),
                                   wallTime));
        if (!handled
            || ledgerDatabase.commitTransaction() != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            ledgerDatabase.rollbackTransaction();
            return IdempotencyTable::IdempotencyStatusType::FAILED;
        }
        return result;
    }

    // delete copy and move operators
    TestIdempotencyTable(const TestIdempotencyTable &other) = delete;
    TestIdempotencyTable &operator=(const TestIdempotencyTable &other) = delete;
    TestIdempotencyTable(TestIdempotencyTable &&other) noexcept = delete;
    TestIdempotencyTable &operator=(TestIdempotencyTable &&other) noexcept = delete;

protected:
    const std::string databasePath;    // database file of a test
    const std::string shardName;       // shard of the database
    const std::string clientName;      // scope of the client of a request
    const std::string otherClientName; // scope of another client
    const std::string setupName;       // scope of the client that opened alice
    const std::string ownerName;       // owner of the account of alice
    std::unique_ptr<LedgerDatabase::LedgerDatabase> database;  // database with alice
    std::unique_ptr<IdempotencyTable::IdempotencyTable> table; // table on the database
};

TEST_CASE_METHOD(TestIdempotencyTable,
                 "Idempotency status type can be converted to string",
                 "[IdempotencyTable][fromIdempotencyStatusType]")
{
    // check every value by its name
    REQUIRE(IdempotencyTable::fromIdempotencyStatusType(
                IdempotencyTable::IdempotencyStatusType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(IdempotencyTable::fromIdempotencyStatusType(IdempotencyTable::IdempotencyStatusType::NEW)
            == "NEW");
    REQUIRE(IdempotencyTable::fromIdempotencyStatusType(
                IdempotencyTable::IdempotencyStatusType::REPLAYED)
            == "REPLAYED");
    REQUIRE(IdempotencyTable::fromIdempotencyStatusType(
                IdempotencyTable::IdempotencyStatusType::CONFLICT)
            == "CONFLICT");
    REQUIRE(IdempotencyTable::fromIdempotencyStatusType(
                IdempotencyTable::IdempotencyStatusType::APPLIED)
            == "APPLIED");
    REQUIRE(
        IdempotencyTable::fromIdempotencyStatusType(IdempotencyTable::IdempotencyStatusType::FAILED)
        == "FAILED");

    // check a value outside the enum
    REQUIRE(IdempotencyTable::fromIdempotencyStatusType(
                static_cast<IdempotencyTable::IdempotencyStatusType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestIdempotencyTable,
                 "Idempotency status type can be converted from string",
                 "[IdempotencyTable][toIdempotencyStatusType]")
{
    // check every name
    REQUIRE(IdempotencyTable::toIdempotencyStatusType("UNKNOWN")
            == IdempotencyTable::IdempotencyStatusType::UNKNOWN);
    REQUIRE(IdempotencyTable::toIdempotencyStatusType("NEW")
            == IdempotencyTable::IdempotencyStatusType::NEW);
    REQUIRE(IdempotencyTable::toIdempotencyStatusType("REPLAYED")
            == IdempotencyTable::IdempotencyStatusType::REPLAYED);
    REQUIRE(IdempotencyTable::toIdempotencyStatusType("CONFLICT")
            == IdempotencyTable::IdempotencyStatusType::CONFLICT);
    REQUIRE(IdempotencyTable::toIdempotencyStatusType("APPLIED")
            == IdempotencyTable::IdempotencyStatusType::APPLIED);
    REQUIRE(IdempotencyTable::toIdempotencyStatusType("FAILED")
            == IdempotencyTable::IdempotencyStatusType::FAILED);

    // check texts that name no value
    REQUIRE(IdempotencyTable::toIdempotencyStatusType("LOREM_IPSUM")
            == IdempotencyTable::IdempotencyStatusType::UNKNOWN);
    REQUIRE(IdempotencyTable::toIdempotencyStatusType("new")
            == IdempotencyTable::IdempotencyStatusType::UNKNOWN);
    REQUIRE(IdempotencyTable::toIdempotencyStatusType("NEW ")
            == IdempotencyTable::IdempotencyStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestIdempotencyTable,
                 "The fingerprint hashes the message type and the content",
                 "[IdempotencyTable][testFingerprint]")
{
    // fingerprint is BLAKE2b-256 of the two type bytes big-endian and the content
    const std::vector<uint8_t> content = {1, 2, 3, 4, 5};
    std::vector<uint8_t> fingerprint;
    REQUIRE(IdempotencyTable::getRequestFingerprint(0x0109, content, fingerprint));
    REQUIRE(fingerprint.size() == LedgerDefinitions::HASH_SIZE);
    std::vector<uint8_t> expected;
    const std::vector<uint8_t> input = {0x01, 0x09, 1, 2, 3, 4, 5};
    REQUIRE(Crypto::getHash(input.data(), input.size(), expected));
    REQUIRE(fingerprint == expected);

    // another type or another content gives another fingerprint
    std::vector<uint8_t> other;
    REQUIRE(IdempotencyTable::getRequestFingerprint(0x0105, content, other));
    REQUIRE_FALSE(other == fingerprint);
    REQUIRE(IdempotencyTable::getRequestFingerprint(0x0109,
                                                    std::vector<uint8_t>({1, 2, 3, 4, 6}),
                                                    other));
    REQUIRE_FALSE(other == fingerprint);

    // empty content is a valid request body
    REQUIRE(IdempotencyTable::getRequestFingerprint(0x0109, std::vector<uint8_t>(), other));
    REQUIRE(other.size() == LedgerDefinitions::HASH_SIZE);
}

TEST_CASE_METHOD(TestIdempotencyTable,
                 "A new request runs and a retry gets the stored response",
                 "[IdempotencyTable][testReplay]")
{
    // first run applies the deposit
    openDatabase(100, LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);
    REQUIRE(table->getRetention() == LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);
    uint64_t entryId = 0;
    REQUIRE(
        handleDeposit(*database, *table, clientName, 7, 25, std::chrono::milliseconds(1000), entryId)
        == IdempotencyTable::IdempotencyStatusType::NEW);
    REQUIRE(getAliceBalance() == 125);
    const uint64_t firstEntryId = entryId;

    // retry with the same key and content answers from the stored response and posts nothing
    REQUIRE(
        handleDeposit(*database, *table, clientName, 7, 25, std::chrono::milliseconds(2000), entryId)
        == IdempotencyTable::IdempotencyStatusType::REPLAYED);
    REQUIRE(entryId == firstEntryId);
    uint16_t messageType = 0;
    std::vector<uint8_t> responseBody;
    uint64_t replayedEntryId = 0;
    REQUIRE(checkDeposit(clientName, 7, 25, messageType, responseBody, replayedEntryId)
            == IdempotencyTable::IdempotencyStatusType::REPLAYED);
    REQUIRE(messageType == getResponseType());
    const LedgerMessages::EntryResponse stored(responseBody.data(), responseBody.size());
    REQUIRE(stored.getValid());
    REQUIRE(stored.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(stored.getEntryId() == firstEntryId);
    REQUIRE(replayedEntryId == firstEntryId);
    REQUIRE(getAliceBalance() == 125);
    REQUIRE(table->getReplayedCount() == static_cast<uint64_t>(2));
    REQUIRE(table->getConflictCount() == static_cast<uint64_t>(0));

    // another request key is another request
    REQUIRE(
        handleDeposit(*database, *table, clientName, 8, 25, std::chrono::milliseconds(3000), entryId)
        == IdempotencyTable::IdempotencyStatusType::NEW);
    REQUIRE(getAliceBalance() == 150);
}

TEST_CASE_METHOD(TestIdempotencyTable,
                 "A key that comes back with other content is a conflict",
                 "[IdempotencyTable][testConflict]")
{
    // a deposit of 25 was applied under the key
    openDatabase(0, LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);
    uint64_t entryId = 0;
    REQUIRE(
        handleDeposit(*database, *table, clientName, 7, 25, std::chrono::milliseconds(1000), entryId)
        == IdempotencyTable::IdempotencyStatusType::NEW);

    // the same key with an amount of 26 is refused and posts nothing
    REQUIRE(
        handleDeposit(*database, *table, clientName, 7, 26, std::chrono::milliseconds(2000), entryId)
        == IdempotencyTable::IdempotencyStatusType::CONFLICT);
    REQUIRE(table->getConflictCount() == static_cast<uint64_t>(1));
    REQUIRE(table->getReplayedCount() == static_cast<uint64_t>(0));
    REQUIRE(getAliceBalance() == 25);

    // the original content still gets its response
    REQUIRE(
        handleDeposit(*database, *table, clientName, 7, 25, std::chrono::milliseconds(3000), entryId)
        == IdempotencyTable::IdempotencyStatusType::REPLAYED);
}

TEST_CASE_METHOD(TestIdempotencyTable,
                 "A request with another client's key is rejected",
                 "[IdempotencyTable][testOtherClientKey]")
{
    // client a applied a deposit under a key
    openDatabase(0, LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);
    uint64_t entryId = 0;
    REQUIRE(
        handleDeposit(*database, *table, clientName, 7, 25, std::chrono::milliseconds(1000), entryId)
        == IdempotencyTable::IdempotencyStatusType::NEW);
    const uint64_t clientEntryId = entryId;

    // client b sends the same key with the same content and gets nothing of the record of client a
    uint16_t messageType = 0;
    std::vector<uint8_t> responseBody;
    uint64_t foundEntryId = 0;
    REQUIRE(checkDeposit(otherClientName, 7, 25, messageType, responseBody, foundEntryId)
            == IdempotencyTable::IdempotencyStatusType::NEW);
    REQUIRE(messageType == 0);
    REQUIRE(responseBody.empty());
    REQUIRE(foundEntryId == static_cast<uint64_t>(0));
    REQUIRE(table->getReplayedCount() == static_cast<uint64_t>(0));

    // the request of client b runs on its own, its entry and its conflicts are its own
    REQUIRE(handleDeposit(
                *database, *table, otherClientName, 7, 25, std::chrono::milliseconds(2000), entryId)
            == IdempotencyTable::IdempotencyStatusType::NEW);
    REQUIRE_FALSE(entryId == clientEntryId);
    REQUIRE(handleDeposit(
                *database, *table, otherClientName, 7, 30, std::chrono::milliseconds(2500), entryId)
            == IdempotencyTable::IdempotencyStatusType::CONFLICT);

    // client a still gets its own response, not the one of client b
    REQUIRE(
        handleDeposit(*database, *table, clientName, 7, 25, std::chrono::milliseconds(3000), entryId)
        == IdempotencyTable::IdempotencyStatusType::REPLAYED);
    REQUIRE(entryId == clientEntryId);
    REQUIRE(getAliceBalance() == 50);

    // the insecure scope is a scope like any other, an empty scope is refused
    REQUIRE(handleDeposit(*database,
                          *table,
                          std::string(LedgerDefinitions::INSECURE_SCOPE),
                          7,
                          25,
                          std::chrono::milliseconds(4000),
                          entryId)
            == IdempotencyTable::IdempotencyStatusType::NEW);
    REQUIRE(checkDeposit("", 7, 25, messageType, responseBody, foundEntryId)
            == IdempotencyTable::IdempotencyStatusType::FAILED);
}

TEST_CASE_METHOD(TestIdempotencyTable,
                 "An entry without its stored response is applied",
                 "[IdempotencyTable][testApplied]")
{
    // a restore brought back the opening of alice under a key of the setup client, without its response
    openDatabase(40, LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);
    uint16_t messageType = 77;
    std::vector<uint8_t> responseBody = {9};
    uint64_t foundEntryId = 0;
    REQUIRE(checkDeposit(setupName, 1, 40, messageType, responseBody, foundEntryId)
            == IdempotencyTable::IdempotencyStatusType::APPLIED);
    REQUIRE(foundEntryId == static_cast<uint64_t>(1));
    REQUIRE(messageType == 0);
    REQUIRE(responseBody.empty());

    // under another scope the same key was never applied
    REQUIRE(checkDeposit(clientName, 1, 40, messageType, responseBody, foundEntryId)
            == IdempotencyTable::IdempotencyStatusType::NEW);
}

TEST_CASE_METHOD(TestIdempotencyTable,
                 "A response is stored and replayed only with the commit of its request",
                 "[IdempotencyTable][testCommit]")
{
    // a response remembered in a transaction that rolls back is gone
    openDatabase(0, LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);
    REQUIRE(rememberDeposit(3,
                            LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS,
                            std::chrono::milliseconds(10),
                            false));
    uint16_t messageType = 0;
    std::vector<uint8_t> responseBody;
    uint64_t entryId = 0;
    REQUIRE(checkDeposit(clientName, 3, 1, messageType, responseBody, entryId)
            == IdempotencyTable::IdempotencyStatusType::NEW);

    // the same call that commits makes the business refusal final
    REQUIRE(rememberDeposit(3,
                            LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS,
                            std::chrono::milliseconds(10),
                            true));
    REQUIRE(checkDeposit(clientName, 3, 1, messageType, responseBody, entryId)
            == IdempotencyTable::IdempotencyStatusType::REPLAYED);
    const LedgerMessages::EntryResponse stored(responseBody.data(), responseBody.size());
    REQUIRE(stored.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);
    REQUIRE(entryId == static_cast<uint64_t>(0));

    // a second response for a known request is refused
    REQUIRE_FALSE(rememberDeposit(3,
                                  LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                  std::chrono::milliseconds(20),
                                  true));
}

TEST_CASE_METHOD(TestIdempotencyTable,
                 "A transient answer is never remembered",
                 "[IdempotencyTable][testTransient]")
{
    // every transient status leaves no record, so the retry runs again
    openDatabase(0, LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);
    const std::vector<LedgerDefinitions::LedgerStatusType> transientStatuses
        = {LedgerDefinitions::LedgerStatusType::BUSY,
           LedgerDefinitions::LedgerStatusType::STORAGE_FULL,
           LedgerDefinitions::LedgerStatusType::STORAGE_FAILED,
           LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN};
    for (size_t index = 0; index < transientStatuses.size(); ++index) {
        CAPTURE(index);
        REQUIRE(rememberDeposit(index + 10,
                                transientStatuses.at(index),
                                std::chrono::milliseconds(10),
                                true));
        uint16_t messageType = 0;
        std::vector<uint8_t> responseBody;
        uint64_t entryId = 0;
        REQUIRE(checkDeposit(clientName, index + 10, 1, messageType, responseBody, entryId)
                == IdempotencyTable::IdempotencyStatusType::NEW);
    }

    // an entry response that does not decode is refused, so no retry ever gets it
    REQUIRE(database->beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE_FALSE(table->remember(clientName,
                                  getKey(20),
                                  getFingerprint(1),
                                  getResponseType(),
                                  std::vector<uint8_t>({0x01}),
                                  std::chrono::milliseconds(10)));
    database->rollbackTransaction();
}

TEST_CASE_METHOD(TestIdempotencyTable,
                 "Pruning drops the responses older than the retention",
                 "[IdempotencyTable][testPrune]")
{
    // three responses one hour apart, with a retention of two hours
    static constexpr std::chrono::milliseconds hour = std::chrono::milliseconds(3600 * 1000);
    openDatabase(0, 2 * hour);
    for (uint64_t index = 0; index < 3; ++index) {
        REQUIRE(rememberDeposit(index,
                                LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS,
                                static_cast<int64_t>(index) * hour,
                                true));
    }

    // at hour 2 nothing is older than the retention, at hour 3 only the response of hour 0 is
    uint64_t prunedCount = 99;
    REQUIRE(table->prune(2 * hour, prunedCount));
    REQUIRE(prunedCount == static_cast<uint64_t>(0));
    REQUIRE(table->prune(3 * hour, prunedCount));
    REQUIRE(prunedCount == static_cast<uint64_t>(1));
    uint16_t messageType = 0;
    std::vector<uint8_t> responseBody;
    uint64_t entryId = 0;
    REQUIRE(checkDeposit(clientName, 0, 1, messageType, responseBody, entryId)
            == IdempotencyTable::IdempotencyStatusType::NEW);
    REQUIRE(checkDeposit(clientName, 1, 1, messageType, responseBody, entryId)
            == IdempotencyTable::IdempotencyStatusType::REPLAYED);

    // a clock before the retention prunes nothing and does not wrap
    REQUIRE(table->prune(std::chrono::milliseconds(0), prunedCount));
    REQUIRE(prunedCount == static_cast<uint64_t>(0));
    REQUIRE(table->prune(10 * hour, prunedCount));
    REQUIRE(prunedCount == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestIdempotencyTable,
                 "A pruned response of a posted entry is answered as applied",
                 "[IdempotencyTable][testPrunedApplied]")
{
    // a deposit was applied and its response is pruned later
    openDatabase(0, std::chrono::milliseconds(1000));
    uint64_t entryId = 0;
    REQUIRE(
        handleDeposit(*database, *table, clientName, 7, 25, std::chrono::milliseconds(100), entryId)
        == IdempotencyTable::IdempotencyStatusType::NEW);
    const uint64_t postedEntryId = entryId;
    uint64_t prunedCount = 0;
    REQUIRE(table->prune(std::chrono::milliseconds(5000), prunedCount));
    REQUIRE(prunedCount == static_cast<uint64_t>(1));

    // retry is not applied again, it learns the entry id
    REQUIRE(
        handleDeposit(*database, *table, clientName, 7, 25, std::chrono::milliseconds(6000), entryId)
        == IdempotencyTable::IdempotencyStatusType::APPLIED);
    REQUIRE(entryId == postedEntryId);
    REQUIRE(getAliceBalance() == 25);
}

TEST_CASE_METHOD(TestIdempotencyTable,
                 "The table refuses keys and fingerprints of a wrong size and a closed database",
                 "[IdempotencyTable][testRefusals]")
{
    // wrong sizes are not looked up and not stored
    openDatabase(0, LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);
    uint16_t messageType = 0;
    std::vector<uint8_t> responseBody;
    uint64_t entryId = 0;
    const std::vector<std::vector<uint8_t>> wrongKeys = {std::vector<uint8_t>(),
                                                         std::vector<uint8_t>(15, 1),
                                                         std::vector<uint8_t>(17, 1)};
    for (size_t index = 0; index < wrongKeys.size(); ++index) {
        CAPTURE(index);
        REQUIRE(table->check(clientName,
                             wrongKeys.at(index),
                             getFingerprint(1),
                             messageType,
                             responseBody,
                             entryId)
                == IdempotencyTable::IdempotencyStatusType::FAILED);
        REQUIRE(table->check(clientName,
                             getKey(1),
                             wrongKeys.at(index),
                             messageType,
                             responseBody,
                             entryId)
                == IdempotencyTable::IdempotencyStatusType::FAILED);
        REQUIRE_FALSE(table->remember(clientName,
                                      wrongKeys.at(index),
                                      getFingerprint(1),
                                      0x010A,
                                      std::vector<uint8_t>(),
                                      std::chrono::milliseconds(1)));
    }

    // closed database fails every call, the answer of the worker is a transient status
    database->close();
    REQUIRE(
        table->check(clientName, getKey(1), getFingerprint(1), messageType, responseBody, entryId)
        == IdempotencyTable::IdempotencyStatusType::FAILED);
    REQUIRE_FALSE(table->remember(clientName,
                                  getKey(1),
                                  getFingerprint(1),
                                  0x010A,
                                  std::vector<uint8_t>(),
                                  std::chrono::milliseconds(1)));
    uint64_t prunedCount = 0;
    REQUIRE_FALSE(table->prune(std::chrono::milliseconds(1), prunedCount));
}

TEST_CASE_METHOD(
    TestIdempotencyTable,
    "A retry that reaches a second server on the same database is answered from the first response",
    "[IdempotencyTable][testSecondServer]")
{
    // the fixture connection stands for the first server, a second connection for the second
    openDatabase(0, LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);
    LedgerDatabase::LedgerDatabase second(databasePath,
                                          shardName,
                                          LedgerDefinitions::SynchronousType::NORMAL,
                                          0);
    REQUIRE(second.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    IdempotencyTable::IdempotencyTable secondTable(second,
                                                   LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);

    // the first server applies, its reply is lost, the retry goes to the second server
    uint64_t entryId = 0;
    REQUIRE(
        handleDeposit(*database, *table, clientName, 7, 25, std::chrono::milliseconds(1000), entryId)
        == IdempotencyTable::IdempotencyStatusType::NEW);
    const uint64_t firstEntryId = entryId;
    REQUIRE(
        handleDeposit(second, secondTable, clientName, 7, 25, std::chrono::milliseconds(1100), entryId)
        == IdempotencyTable::IdempotencyStatusType::REPLAYED);
    REQUIRE(entryId == firstEntryId);
    REQUIRE(secondTable.getReplayedCount() == static_cast<uint64_t>(1));
    uint64_t repeatedCount = 99;
    REQUIRE(second.getRepeatedRequestCount(repeatedCount)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(repeatedCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestIdempotencyTable,
                 "Many connections that send one request at once apply it exactly once",
                 "[IdempotencyTable][testConcurrentRetries]")
{
    // alice exists before the threads start
    static constexpr size_t threadCount = 6;
    static constexpr size_t attemptCount = 5;
    openDatabase(0, LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);

    // every thread has a connection and sends the same request five times, the checks wait for the join
    std::vector<std::vector<IdempotencyTable::IdempotencyStatusType>> results(threadCount);
    std::vector<std::thread> threads;
    for (size_t threadIndex = 0; threadIndex < threadCount; ++threadIndex) {
        std::vector<IdempotencyTable::IdempotencyStatusType> &threadResults = results.at(
            threadIndex);
        threads.push_back(std::thread([this, &threadResults]() {
            // a failed open shows up as missing results
            LedgerDatabase::LedgerDatabase connection(databasePath,
                                                      shardName,
                                                      LedgerDefinitions::SynchronousType::NORMAL,
                                                      0);
            if (connection.open() != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
                return;
            }

            // send the request again and again
            IdempotencyTable::IdempotencyTable
                connectionTable(connection, LedgerSettings::IDEMPOTENCY_RETENTION_MSEC);
            for (size_t attempt = 0; attempt < attemptCount; ++attempt) {
                uint64_t entryId = 0;
                threadResults.push_back(handleDeposit(connection,
                                                      connectionTable,
                                                      clientName,
                                                      7,
                                                      25,
                                                      std::chrono::milliseconds(1000),
                                                      entryId));
            }
        }));
    }
    std::for_each(threads.begin(), threads.end(), [](std::thread &thread) { thread.join(); });

    // one new, the others replayed, and alice has the money once
    size_t newCount = 0;
    size_t replayedCount = 0;
    std::for_each(results.cbegin(),
                  results.cend(),
                  [&newCount, &replayedCount](
                      const std::vector<IdempotencyTable::IdempotencyStatusType> &threadResults) {
                      newCount += static_cast<size_t>(
                          std::count(threadResults.cbegin(),
                                     threadResults.cend(),
                                     IdempotencyTable::IdempotencyStatusType::NEW));
                      replayedCount += static_cast<size_t>(
                          std::count(threadResults.cbegin(),
                                     threadResults.cend(),
                                     IdempotencyTable::IdempotencyStatusType::REPLAYED));
                  });
    REQUIRE(newCount == static_cast<size_t>(1));
    REQUIRE(replayedCount == threadCount * attemptCount - 1);
    REQUIRE(getAliceBalance() == 25);
    uint64_t repeatedCount = 99;
    REQUIRE(database->getRepeatedRequestCount(repeatedCount)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(repeatedCount == static_cast<uint64_t>(0));
}
