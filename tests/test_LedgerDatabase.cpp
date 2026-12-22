#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/AuditChain.h"
#include "../apps/ledger/include/LedgerDatabase.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

class TestLedgerDatabase
{
public:
    /*
     * Ledger database test fixture.
     */
    TestLedgerDatabase()
        : databasePath("netcom_test_ledger_database.db")
        , backupPath("netcom_test_ledger_database_backup.db")
    {
        // start without files of an earlier run
        this->removeFiles();
    }
    ~TestLedgerDatabase()
    {
        // remove the files of the test
        this->removeFiles();
    }

    /*
     * Remove the files of the fixture, with the WAL and shared memory files of the databases.
     */
    void removeFiles() const
    {
        // a file that does not exist is not an error here
        const std::vector<std::string> paths({this->databasePath,
                                              this->databasePath + "-wal",
                                              this->databasePath + "-shm",
                                              this->backupPath,
                                              this->backupPath + "-wal",
                                              this->backupPath + "-shm"});
        std::for_each(paths.cbegin(), paths.cend(), [](const std::string &path) {
            [[maybe_unused]] const int result = std::remove(path.c_str());
        });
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
     * Run one operation of the book in one transaction like a worker does and get the database status.
     * The book is built fresh from the database, a refusal of the book rolls back and gives UNKNOWN.
     * It never asserts, because writer threads call it and Catch2 assertions are not thread-safe.
     */
    [[nodiscard]] static LedgerDatabase::DatabaseStatusType run(
        LedgerDatabase::LedgerDatabase &database,
        const std::vector<std::string> &accountNames,
        const std::function<LedgerDefinitions::LedgerStatusType(
            AccountBook::AccountBook &, AccountBook::BookEntry &)> &operation,
        const std::string &scope,
        const uint64_t keyNumber,
        LedgerDefinitions::LedgerStatusType &bookStatus,
        uint64_t &entryId)
    {
        // take the write lock first, then read, so the book is current
        LedgerDatabase::DatabaseStatusType status = database.beginTransaction();
        std::vector<std::string> names = accountNames;
        names.push_back("@external:EUR");
        names.push_back("@clearing:EUR");
        AccountBook::AccountBook accountBook;
        if (status == LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            status = database.loadAccounts(names, accountBook);
        }

        // a refusal of the book stores nothing, an accepted entry is stored and committed
        AccountBook::BookEntry bookEntry;
        if (status == LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            bookStatus = operation(accountBook, bookEntry);
            status = bookStatus == LedgerDefinitions::LedgerStatusType::ACCEPTED
                         ? database.storeEntry(bookEntry,
                                               accountBook,
                                               scope,
                                               getKey(keyNumber),
                                               ownerName,
                                               std::chrono::milliseconds(
                                                   1000 + static_cast<int64_t>(keyNumber)),
                                               entryId)
                         : LedgerDatabase::DatabaseStatusType::UNKNOWN;
        }
        if (status == LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            status = database.commitTransaction();
        }
        if (status != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            database.rollbackTransaction();
        }
        return status;
    }

    /*
     * Open an account with an amount of euros in one transaction.
     */
    [[nodiscard]] static LedgerDatabase::DatabaseStatusType openAccount(
        LedgerDatabase::LedgerDatabase &database,
        const std::string &name,
        const int64_t amount,
        const uint64_t keyNumber)
    {
        // open through the book
        LedgerDefinitions::LedgerStatusType bookStatus = LedgerDefinitions::LedgerStatusType::UNKNOWN;
        uint64_t entryId = 0;
        return run(
            database,
            std::vector<std::string>({name}),
            [&name, amount](AccountBook::AccountBook &accountBook,
                            AccountBook::BookEntry &bookEntry) {
                return accountBook.openAccount(name,
                                               ownerName,
                                               Money::Money(amount, "EUR"),
                                               bookEntry);
            },
            scopeName,
            keyNumber,
            bookStatus,
            entryId);
    }

    /*
     * Transfer euros between two accounts in one transaction.
     */
    [[nodiscard]] static LedgerDatabase::DatabaseStatusType transfer(
        LedgerDatabase::LedgerDatabase &database,
        const std::string &from,
        const std::string &to,
        const int64_t amount,
        const uint64_t keyNumber)
    {
        // transfer through the book
        LedgerDefinitions::LedgerStatusType bookStatus = LedgerDefinitions::LedgerStatusType::UNKNOWN;
        uint64_t entryId = 0;
        return run(
            database,
            std::vector<std::string>({from, to}),
            [&from, &to, amount](AccountBook::AccountBook &accountBook,
                                 AccountBook::BookEntry &bookEntry) {
                return accountBook.transfer(from, to, Money::Money(amount, "EUR"), bookEntry);
            },
            scopeName,
            keyNumber,
            bookStatus,
            entryId);
    }

    /*
     * Deposit euros into an account in one transaction.
     */
    [[nodiscard]] static LedgerDatabase::DatabaseStatusType deposit(
        LedgerDatabase::LedgerDatabase &database,
        const std::string &name,
        const int64_t amount,
        const uint64_t keyNumber)
    {
        // deposit through the book
        LedgerDefinitions::LedgerStatusType bookStatus = LedgerDefinitions::LedgerStatusType::UNKNOWN;
        uint64_t entryId = 0;
        return run(
            database,
            std::vector<std::string>({name}),
            [&name, amount](AccountBook::AccountBook &accountBook,
                            AccountBook::BookEntry &bookEntry) {
                return accountBook.deposit(name, Money::Money(amount, "EUR"), bookEntry);
            },
            scopeName,
            keyNumber,
            bookStatus,
            entryId);
    }

    /*
     * Replay an audit record into a database like the restore of the admin tool: the book applies it first.
     */
    [[nodiscard]] static LedgerDatabase::DatabaseStatusType replayRecord(
        LedgerDatabase::LedgerDatabase &database, const LedgerMessages::AuditRecord &auditRecord)
    {
        // load the accounts of the entry and the hold that it ends, then apply the entry to the book
        const LedgerMessages::AuditEntry auditEntry(auditRecord.getEntryBytes().data(),
                                                    auditRecord.getEntryBytes().size());
        const AccountBook::BookEntry &bookEntry = auditEntry.getBookEntry();
        std::vector<std::string> names({bookEntry.accountName});
        std::transform(bookEntry.postings.cbegin(),
                       bookEntry.postings.cend(),
                       std::back_inserter(names),
                       [](const AccountBook::Posting &posting) { return posting.accountName; });
        AccountBook::AccountBook accountBook;
        if (database.loadHold(bookEntry.holdKey, accountBook)
                == LedgerDatabase::DatabaseStatusType::FAILED
            || database.loadAccounts(names, accountBook)
                   != LedgerDatabase::DatabaseStatusType::SUCCEEDED
            || accountBook.applyEntry(bookEntry) != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
            return LedgerDatabase::DatabaseStatusType::UNKNOWN;
        }

        // store the entry with its record in one transaction
        LedgerDatabase::DatabaseStatusType status = database.beginTransaction();
        if (status == LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            status = database.storeAuditedEntry(auditEntry, auditRecord, accountBook);
        }
        if (status == LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            status = database.commitTransaction();
        }
        if (status != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            database.rollbackTransaction();
        }
        return status;
    }

    /*
     * Get the balance of an account from the database, the test fails for an unknown account.
     */
    [[nodiscard]] static int64_t getBalance(LedgerDatabase::LedgerDatabase &database,
                                            const std::string &name)
    {
        // account must exist
        AccountBook::AccountState accountState;
        REQUIRE(database.getAccountState(name, accountState)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        return accountState.balance;
    }

    /*
     * Verify every audit record of a database against a fresh chain and get the number of valid records.
     */
    [[nodiscard]] static size_t getValidRecordCount(LedgerDatabase::LedgerDatabase &database)
    {
        // read every record and count the ones that extend the chain
        std::vector<LedgerMessages::AuditRecord> records;
        REQUIRE(database.getAuditRecords(1, 100000, records)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        AuditChain::AuditChain chain(shardName);
        return static_cast<size_t>(
            std::count_if(records.cbegin(),
                          records.cend(),
                          [&chain](const LedgerMessages::AuditRecord &auditRecord) {
                              return chain.verify(auditRecord)
                                     == AuditChain::ChainStatusType::VALID;
                          }));
    }

    /*
     * Write text into a file, so a test can make a file that is not a database.
     */
    static void writeFile(const std::string &path, const std::string &content)
    {
        // the old content goes
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << content;
        file.close();
    }

    // delete copy and move operators
    TestLedgerDatabase(const TestLedgerDatabase &other) = delete;
    TestLedgerDatabase &operator=(const TestLedgerDatabase &other) = delete;
    TestLedgerDatabase(TestLedgerDatabase &&other) noexcept = delete;
    TestLedgerDatabase &operator=(TestLedgerDatabase &&other) noexcept = delete;

protected:
    const std::string databasePath;                              // database file of a test
    const std::string backupPath;                                // backup file of a test
    static constexpr const char *shardName = "shard-0";          // shard of the database
    static constexpr const char *otherShardName = "shard-1";     // another shard
    static constexpr const char *ownerName = "owner";            // owner of an account
    static constexpr const char *scopeName = "scope";            // scope of a request key
    static constexpr const char *otherScopeName = "other-scope"; // another scope
    static constexpr const char *clearingName = "clearing";      // name of a clearing client
};

TEST_CASE_METHOD(TestLedgerDatabase,
                 "Database status type can be converted to string",
                 "[LedgerDatabase][fromDatabaseStatusType]")
{
    // check every value by its name
    REQUIRE(LedgerDatabase::fromDatabaseStatusType(LedgerDatabase::DatabaseStatusType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(LedgerDatabase::fromDatabaseStatusType(LedgerDatabase::DatabaseStatusType::SUCCEEDED)
            == "SUCCEEDED");
    REQUIRE(LedgerDatabase::fromDatabaseStatusType(LedgerDatabase::DatabaseStatusType::NOT_FOUND)
            == "NOT_FOUND");
    REQUIRE(LedgerDatabase::fromDatabaseStatusType(LedgerDatabase::DatabaseStatusType::BUSY)
            == "BUSY");
    REQUIRE(LedgerDatabase::fromDatabaseStatusType(LedgerDatabase::DatabaseStatusType::FULL)
            == "FULL");
    REQUIRE(LedgerDatabase::fromDatabaseStatusType(LedgerDatabase::DatabaseStatusType::CONSTRAINT)
            == "CONSTRAINT");
    REQUIRE(LedgerDatabase::fromDatabaseStatusType(LedgerDatabase::DatabaseStatusType::CORRUPT)
            == "CORRUPT");
    REQUIRE(
        LedgerDatabase::fromDatabaseStatusType(LedgerDatabase::DatabaseStatusType::SCHEMA_MISMATCH)
        == "SCHEMA_MISMATCH");
    REQUIRE(LedgerDatabase::fromDatabaseStatusType(LedgerDatabase::DatabaseStatusType::FAILED)
            == "FAILED");

    // check a value outside the enum
    REQUIRE(LedgerDatabase::fromDatabaseStatusType(
                static_cast<LedgerDatabase::DatabaseStatusType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "Database status type can be converted from string",
                 "[LedgerDatabase][toDatabaseStatusType]")
{
    // check every name
    REQUIRE(LedgerDatabase::toDatabaseStatusType("UNKNOWN")
            == LedgerDatabase::DatabaseStatusType::UNKNOWN);
    REQUIRE(LedgerDatabase::toDatabaseStatusType("SUCCEEDED")
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(LedgerDatabase::toDatabaseStatusType("NOT_FOUND")
            == LedgerDatabase::DatabaseStatusType::NOT_FOUND);
    REQUIRE(LedgerDatabase::toDatabaseStatusType("BUSY")
            == LedgerDatabase::DatabaseStatusType::BUSY);
    REQUIRE(LedgerDatabase::toDatabaseStatusType("FULL")
            == LedgerDatabase::DatabaseStatusType::FULL);
    REQUIRE(LedgerDatabase::toDatabaseStatusType("CONSTRAINT")
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);
    REQUIRE(LedgerDatabase::toDatabaseStatusType("CORRUPT")
            == LedgerDatabase::DatabaseStatusType::CORRUPT);
    REQUIRE(LedgerDatabase::toDatabaseStatusType("SCHEMA_MISMATCH")
            == LedgerDatabase::DatabaseStatusType::SCHEMA_MISMATCH);
    REQUIRE(LedgerDatabase::toDatabaseStatusType("FAILED")
            == LedgerDatabase::DatabaseStatusType::FAILED);

    // check texts that name no value
    REQUIRE(LedgerDatabase::toDatabaseStatusType("LOREM_IPSUM")
            == LedgerDatabase::DatabaseStatusType::UNKNOWN);
    REQUIRE(LedgerDatabase::toDatabaseStatusType("full")
            == LedgerDatabase::DatabaseStatusType::UNKNOWN);
    REQUIRE(LedgerDatabase::toDatabaseStatusType("FULL ")
            == LedgerDatabase::DatabaseStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A failed database call maps to a status of the ledger",
                 "[LedgerDatabase][getLedgerStatusType]")
{
    // a full disk and a busy lock are transient, the others fail the storage
    REQUIRE(LedgerDatabase::getLedgerStatusType(LedgerDatabase::DatabaseStatusType::BUSY)
            == LedgerDefinitions::LedgerStatusType::BUSY);
    REQUIRE(LedgerDatabase::getLedgerStatusType(LedgerDatabase::DatabaseStatusType::FULL)
            == LedgerDefinitions::LedgerStatusType::STORAGE_FULL);
    REQUIRE(LedgerDatabase::getLedgerStatusType(LedgerDatabase::DatabaseStatusType::CORRUPT)
            == LedgerDefinitions::LedgerStatusType::STORAGE_FAILED);
    REQUIRE(LedgerDatabase::getLedgerStatusType(LedgerDatabase::DatabaseStatusType::FAILED)
            == LedgerDefinitions::LedgerStatusType::STORAGE_FAILED);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A database creates its schema in WAL mode and opens again",
                 "[LedgerDatabase][testOpen]")
{
    // new file is created with an empty audit chain
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::FULL,
                                            0);
    REQUIRE_FALSE(database.getOpened());
    REQUIRE(database.getPath() == databasePath);
    REQUIRE(database.getShardName() == "shard-0");
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.getOpened());
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    uint64_t headSequence = 99;
    std::vector<uint8_t> headHash;
    REQUIRE(database.getAuditHead(headSequence, headHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(headSequence == static_cast<uint64_t>(0));
    REQUIRE(headHash == AuditChain::getGenesisHash());
    uint64_t count = 99;
    REQUIRE(database.getOpenHoldCount(count) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(count == static_cast<uint64_t>(0));
    REQUIRE(database.getRepeatedRequestCount(count)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(count == static_cast<uint64_t>(0));

    // WAL mode keeps its log next to the file
    REQUIRE(openAccount(database, "alice", 100, 1) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    std::ifstream walFile(databasePath + "-wal", std::ios::binary);
    REQUIRE(walFile.good());
    walFile.close();

    // the data survives a close and a second connection sees it
    database.close();
    REQUIRE_FALSE(database.getOpened());
    database.close();
    LedgerDatabase::LedgerDatabase reopened(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(reopened.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(getBalance(reopened, "alice") == 100);
    REQUIRE(reopened.getAuditHead(headSequence, headHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(headSequence == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A database of another shard or a file that is no database is refused",
                 "[LedgerDatabase][testOpenRefused]")
{
    // file of another shard
    {
        LedgerDatabase::LedgerDatabase database(databasePath,
                                                shardName,
                                                LedgerDefinitions::SynchronousType::NORMAL,
                                                0);
        REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    }
    LedgerDatabase::LedgerDatabase other(databasePath,
                                         otherShardName,
                                         LedgerDefinitions::SynchronousType::NORMAL,
                                         0);
    REQUIRE(other.open() == LedgerDatabase::DatabaseStatusType::SCHEMA_MISMATCH);
    REQUIRE_FALSE(other.getOpened());

    // text file is no database
    writeFile(backupPath,
              "this is not a database, it is just text that is long enough to be a header.");
    LedgerDatabase::LedgerDatabase text(backupPath,
                                        shardName,
                                        LedgerDefinitions::SynchronousType::NORMAL,
                                        0);
    REQUIRE(text.open() == LedgerDatabase::DatabaseStatusType::CORRUPT);
    REQUIRE_FALSE(text.getOpened());

    // path of a directory and a path below a missing directory cannot be opened
    LedgerDatabase::LedgerDatabase directory(".",
                                             shardName,
                                             LedgerDefinitions::SynchronousType::NORMAL,
                                             0);
    REQUIRE(directory.open() == LedgerDatabase::DatabaseStatusType::FAILED);
    LedgerDatabase::LedgerDatabase missing("no-such-directory/ledger.db",
                                           shardName,
                                           LedgerDefinitions::SynchronousType::NORMAL,
                                           0);
    REQUIRE(missing.open() == LedgerDatabase::DatabaseStatusType::FAILED);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A closed database answers every call with a failure and never crashes",
                 "[LedgerDatabase][testClosed]")
{
    // nothing is open
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    AccountBook::AccountBook accountBook;
    AccountBook::AccountState accountState;
    uint64_t number = 0;
    std::vector<uint8_t> hash;
    REQUIRE(database.beginTransaction() == LedgerDatabase::DatabaseStatusType::FAILED);
    REQUIRE(database.commitTransaction() == LedgerDatabase::DatabaseStatusType::FAILED);
    database.rollbackTransaction();
    REQUIRE(database.loadAccounts(std::vector<std::string>({"alice"}), accountBook)
            == LedgerDatabase::DatabaseStatusType::FAILED);
    REQUIRE(database.getAccountState("alice", accountState)
            == LedgerDatabase::DatabaseStatusType::FAILED);
    REQUIRE(database.getAuditHead(number, hash) == LedgerDatabase::DatabaseStatusType::FAILED);
    REQUIRE(database.getOpenHoldCount(number) == LedgerDatabase::DatabaseStatusType::FAILED);
    REQUIRE(database.probeWrite() == LedgerDatabase::DatabaseStatusType::FAILED);
    REQUIRE(database.backup(backupPath) == LedgerDatabase::DatabaseStatusType::FAILED);
    REQUIRE(database.storeEntry(AccountBook::BookEntry(),
                                accountBook,
                                scopeName,
                                getKey(1),
                                ownerName,
                                std::chrono::milliseconds(1),
                                number)
            == LedgerDatabase::DatabaseStatusType::FAILED);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A transaction commits all its rows or none",
                 "[LedgerDatabase][testTransaction]")
{
    // open two accounts and move money
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "alice", 10000, 1)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "bob", 0, 2) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // a rolled back transfer leaves the balances, the entries and the audit head alone
    LedgerDefinitions::LedgerStatusType bookStatus = LedgerDefinitions::LedgerStatusType::UNKNOWN;
    uint64_t entryId = 0;
    REQUIRE(database.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    AccountBook::AccountBook accountBook;
    REQUIRE(database.loadAccounts(std::vector<std::string>({"alice", "bob"}), accountBook)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    AccountBook::BookEntry bookEntry;
    bookStatus = accountBook.transfer("alice", "bob", Money::Money(2500, "EUR"), bookEntry);
    REQUIRE(bookStatus == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(database.storeEntry(bookEntry,
                                accountBook,
                                scopeName,
                                getKey(3),
                                ownerName,
                                std::chrono::milliseconds(5),
                                entryId)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(entryId == static_cast<uint64_t>(3));
    database.rollbackTransaction();
    REQUIRE(getBalance(database, "alice") == 10000);
    REQUIRE(getBalance(database, "bob") == 0);
    uint64_t headSequence = 0;
    std::vector<uint8_t> headHash;
    REQUIRE(database.getAuditHead(headSequence, headHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(headSequence == static_cast<uint64_t>(2));
    uint64_t foundEntryId = 0;
    REQUIRE(database.getEntryIdWithRequestKey("scope", getKey(3), foundEntryId)
            == LedgerDatabase::DatabaseStatusType::NOT_FOUND);

    // the same transfer commits and moves both balances
    REQUIRE(transfer(database, "alice", "bob", 2500, 3)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(getBalance(database, "alice") == 7500);
    REQUIRE(getBalance(database, "bob") == 2500);
    REQUIRE(database.getEntryIdWithRequestKey("scope", getKey(3), foundEntryId)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(foundEntryId == static_cast<uint64_t>(3));

    // a second connection sees the commit and no connection holds a read snapshot back
    LedgerDatabase::LedgerDatabase second(databasePath,
                                          shardName,
                                          LedgerDefinitions::SynchronousType::NORMAL,
                                          0);
    REQUIRE(second.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(getBalance(second, "bob") == 2500);
    REQUIRE(transfer(database, "bob", "alice", 500, 4)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(getBalance(second, "bob") == 2000);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A refused row inside a transaction leaves no half entry",
                 "[LedgerDatabase][testRefusedRow]")
{
    // alice holds 100 euros
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "alice", 100, 1) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "bob", 0, 2) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // an entry that takes the debit and then fails at the credit to an account that does not exist
    AccountBook::BookEntry bookEntry;
    bookEntry.entryKindType = LedgerDefinitions::EntryKindType::TRANSFER;
    bookEntry.accountName = "alice";
    bookEntry.currencyCode = "EUR";
    bookEntry.amount = 40;
    AccountBook::Posting debit;
    debit.accountName = "alice";
    debit.amount = -40;
    AccountBook::Posting credit;
    credit.accountName = "nobody";
    credit.amount = 40;
    bookEntry.postings = {debit, credit};
    AccountBook::AccountBook accountBook;
    uint64_t entryId = 0;
    REQUIRE(database.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.storeEntry(bookEntry,
                                accountBook,
                                scopeName,
                                getKey(3),
                                ownerName,
                                std::chrono::milliseconds(5),
                                entryId)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);

    // the savepoint took the debit back, even before the caller rolls back
    REQUIRE(getBalance(database, "alice") == 100);
    database.rollbackTransaction();
    REQUIRE(getBalance(database, "alice") == 100);
    uint64_t foundEntryId = 0;
    REQUIRE(database.getEntryIdWithRequestKey("scope", getKey(3), foundEntryId)
            == LedgerDatabase::DatabaseStatusType::NOT_FOUND);

    // an overdraft is refused by the CHECK constraint of the accounts table, not by the book
    debit.amount = -101;
    credit.accountName = "bob";
    credit.amount = 101;
    bookEntry.postings = {debit, credit};
    REQUIRE(database.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.storeEntry(bookEntry,
                                accountBook,
                                scopeName,
                                getKey(4),
                                ownerName,
                                std::chrono::milliseconds(5),
                                entryId)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);
    database.rollbackTransaction();
    REQUIRE(getBalance(database, "alice") == 100);
    REQUIRE(getBalance(database, "bob") == 0);

    // postings that do not sum to zero are refused before any row is written
    credit.amount = 100;
    bookEntry.postings = {debit, credit};
    REQUIRE(database.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.storeEntry(bookEntry,
                                accountBook,
                                scopeName,
                                getKey(4),
                                ownerName,
                                std::chrono::milliseconds(5),
                                entryId)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);
    database.rollbackTransaction();

    // a balance that would leave the 64-bit range is refused by the STRICT table and never becomes a REAL
    debit.accountName = "@external:EUR";
    debit.amount = -std::numeric_limits<int64_t>::max();
    credit.accountName = "alice";
    credit.amount = std::numeric_limits<int64_t>::max();
    bookEntry.entryKindType = LedgerDefinitions::EntryKindType::DEPOSIT;
    bookEntry.postings = {credit, debit};
    REQUIRE(database.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.storeEntry(bookEntry,
                                accountBook,
                                scopeName,
                                getKey(4),
                                ownerName,
                                std::chrono::milliseconds(5),
                                entryId)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);
    database.rollbackTransaction();
    REQUIRE(getBalance(database, "alice") == 100);

    // an entry outside of a transaction is refused
    REQUIRE(database.storeEntry(bookEntry,
                                accountBook,
                                scopeName,
                                getKey(5),
                                ownerName,
                                std::chrono::milliseconds(5),
                                entryId)
            == LedgerDatabase::DatabaseStatusType::FAILED);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A request posts at most one entry and another scope is another request",
                 "[LedgerDatabase][testRequestKey]")
{
    // first request of a scope
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "alice", 100, 1) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // the same scope and key again is refused by the UNIQUE constraint and leaves the account alone
    REQUIRE(deposit(database, "alice", 10, 2) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(deposit(database, "alice", 10, 2) == LedgerDatabase::DatabaseStatusType::CONSTRAINT);
    REQUIRE(getBalance(database, "alice") == 110);

    // the same key under another scope is another request
    LedgerDefinitions::LedgerStatusType bookStatus = LedgerDefinitions::LedgerStatusType::UNKNOWN;
    uint64_t entryId = 0;
    REQUIRE(run(
                database,
                std::vector<std::string>({"alice"}),
                [](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                    return accountBook.deposit("alice", Money::Money(10, "EUR"), bookEntry);
                },
                otherScopeName,
                2,
                bookStatus,
                entryId)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(getBalance(database, "alice") == 120);
    uint64_t repeatedCount = 99;
    REQUIRE(database.getRepeatedRequestCount(repeatedCount)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(repeatedCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A stale book is refused instead of storing its decision",
                 "[LedgerDatabase][testStaleBook]")
{
    // first connection builds a book outside of a transaction
    LedgerDatabase::LedgerDatabase first(databasePath,
                                         shardName,
                                         LedgerDefinitions::SynchronousType::NORMAL,
                                         0);
    LedgerDatabase::LedgerDatabase second(databasePath,
                                          shardName,
                                          LedgerDefinitions::SynchronousType::NORMAL,
                                          0);
    REQUIRE(first.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(second.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(first, "alice", 100, 1) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    AccountBook::AccountBook staleBook;
    REQUIRE(first.loadAccounts(std::vector<std::string>({"alice", "@external:EUR"}), staleBook)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // second connection withdraws everything in between
    REQUIRE(transfer(second, "alice", "alice", 1, 9) == LedgerDatabase::DatabaseStatusType::UNKNOWN);
    LedgerDefinitions::LedgerStatusType bookStatus = LedgerDefinitions::LedgerStatusType::UNKNOWN;
    uint64_t entryId = 0;
    REQUIRE(run(
                second,
                std::vector<std::string>({"alice"}),
                [](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                    return accountBook.withdraw("alice", Money::Money(100, "EUR"), bookEntry);
                },
                scopeName,
                2,
                bookStatus,
                entryId)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // the stale book still says 100, its deposit would store a balance that the rows do not have
    AccountBook::BookEntry bookEntry;
    REQUIRE(staleBook.deposit("alice", Money::Money(5, "EUR"), bookEntry)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(first.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(first.storeEntry(bookEntry,
                             staleBook,
                             scopeName,
                             getKey(3),
                             ownerName,
                             std::chrono::milliseconds(5),
                             entryId)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);
    first.rollbackTransaction();
    REQUIRE(getBalance(first, "alice") == 0);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "Statement pages tell whether more lines exist",
                 "[LedgerDatabase][testStatementPages]")
{
    // alice has the opening and six deposits, bob receives two transfers
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "alice", 1000, 1)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "bob", 0, 2) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    for (uint64_t index = 0; index < 6; ++index) {
        REQUIRE(deposit(database, "alice", 10, 10 + index)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    }
    REQUIRE(transfer(database, "alice", "bob", 100, 20)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(transfer(database, "alice", "bob", 50, 21)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // first page of three lines of alice has more
    std::vector<AccountBook::StatementLine> lines;
    bool more = false;
    REQUIRE(database.getStatementLines("alice", 0, 3, lines, more)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(lines.size() == static_cast<size_t>(3));
    REQUIRE(more);
    REQUIRE(lines.at(0).entryId == static_cast<uint64_t>(1));
    REQUIRE(lines.at(0).entryKindType == LedgerDefinitions::EntryKindType::OPEN);
    REQUIRE(lines.at(0).amount.getAmount() == 1000);
    REQUIRE(lines.at(0).amount.getCurrencyCode() == "EUR");
    REQUIRE(lines.at(0).balanceAfter.getAmount() == 1000);
    REQUIRE(lines.at(0).wallTime == std::chrono::milliseconds(1001));
    REQUIRE(lines.at(1).entryKindType == LedgerDefinitions::EntryKindType::DEPOSIT);
    REQUIRE(lines.at(1).balanceAfter.getAmount() == 1010);
    REQUIRE(lines.at(2).balanceAfter.getAmount() == 1020);

    // next pages follow the last entry id, the last page has no more
    REQUIRE(database.getStatementLines("alice", lines.at(2).entryId, 5, lines, more)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(lines.size() == static_cast<size_t>(5));
    REQUIRE(more);
    REQUIRE(lines.at(4).entryKindType == LedgerDefinitions::EntryKindType::TRANSFER);
    REQUIRE(lines.at(4).amount.getAmount() == -100);
    REQUIRE(lines.at(4).balanceAfter.getAmount() == 1060 - 100);
    REQUIRE(database.getStatementLines("alice", lines.at(4).entryId, 5, lines, more)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(lines.size() == static_cast<size_t>(1));
    REQUIRE_FALSE(more);

    // exactly a full page is not more, bob has two lines of money in, an unknown account none
    REQUIRE(database.getStatementLines("bob", 0, 3, lines, more)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(lines.size() == static_cast<size_t>(3));
    REQUIRE_FALSE(more);
    REQUIRE(lines.at(2).amount.getAmount() == 50);
    REQUIRE(lines.at(2).balanceAfter.getAmount() == 150);
    REQUIRE(database.getStatementLines("nobody", 0, 3, lines, more)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(lines.empty());
    REQUIRE_FALSE(more);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "Holds are stored, loaded and ended with their accounts",
                 "[LedgerDatabase][testHolds]")
{
    // alice holds money for a cross-shard transfer
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "alice", 1000, 1)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    const std::vector<uint8_t> holdKey(LedgerDefinitions::HOLD_KEY_SIZE, 0x5A);
    LedgerDefinitions::LedgerStatusType bookStatus = LedgerDefinitions::LedgerStatusType::UNKNOWN;
    uint64_t entryId = 0;
    REQUIRE(
        run(
            database,
            std::vector<std::string>({"alice"}),
            [&holdKey](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                return accountBook.hold(holdKey, "alice", Money::Money(400, "EUR"), bookEntry);
            },
            scopeName,
            2,
            bookStatus,
            entryId)
        == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    uint64_t openHoldCount = 0;
    REQUIRE(database.getOpenHoldCount(openHoldCount)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openHoldCount == static_cast<uint64_t>(1));
    AccountBook::AccountState accountState;
    REQUIRE(database.getAccountState("alice", accountState)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(accountState.balance == 1000);
    REQUIRE(accountState.heldAmount == 400);

    // a book loads the hold with its account
    AccountBook::AccountBook accountBook;
    REQUIRE(database.loadHold(holdKey, accountBook)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    AccountBook::HoldState holdState;
    REQUIRE(accountBook.getHoldState(holdKey, holdState));
    REQUIRE(holdState.accountName == "alice");
    REQUIRE(holdState.amount == 400);
    REQUIRE(accountBook.getAccountState("alice", accountState));
    REQUIRE(accountState.heldAmount == 400);
    REQUIRE(database.loadHold(holdKey, accountBook)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.loadHold(std::vector<uint8_t>(16, 0x01), accountBook)
            == LedgerDatabase::DatabaseStatusType::NOT_FOUND);

    // settlement moves the money to the clearing account and ends the hold
    REQUIRE(run(
                database,
                std::vector<std::string>({"alice"}),
                [&holdKey](AccountBook::AccountBook &book, AccountBook::BookEntry &bookEntry) {
                    return book.settle(holdKey, bookEntry);
                },
                scopeName,
                3,
                bookStatus,
                entryId)
            == LedgerDatabase::DatabaseStatusType::UNKNOWN);
    REQUIRE(bookStatus == LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND);

    // the hold must be loaded into the book first, like the worker does
    REQUIRE(database.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    AccountBook::AccountBook settleBook;
    REQUIRE(database.loadHold(holdKey, settleBook) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.loadAccounts(std::vector<std::string>({"@clearing:EUR"}), settleBook)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    AccountBook::BookEntry bookEntry;
    REQUIRE(settleBook.settle(holdKey, bookEntry) == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(database.storeEntry(bookEntry,
                                settleBook,
                                scopeName,
                                getKey(3),
                                clearingName,
                                std::chrono::milliseconds(7),
                                entryId)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.commitTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.getOpenHoldCount(openHoldCount)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openHoldCount == static_cast<uint64_t>(0));
    REQUIRE(database.loadHold(holdKey, accountBook)
            == LedgerDatabase::DatabaseStatusType::NOT_FOUND);
    REQUIRE(getBalance(database, "alice") == 600);
    REQUIRE(getBalance(database, "@clearing:EUR") == 400);
    REQUIRE(getBalance(database, "@external:EUR") == -1000);
    std::map<std::string, int64_t> totals;
    REQUIRE(database.getCurrencyTotals(totals) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(totals.size() == static_cast<size_t>(1));
    REQUIRE(totals.at("EUR") == 0);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A release or a settlement of a hold that is not open is refused by the rows",
                 "[LedgerDatabase][testHoldNotOpen]")
{
    // an entry that ends a hold which does not exist
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "alice", 1000, 1)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    AccountBook::BookEntry bookEntry;
    bookEntry.entryKindType = LedgerDefinitions::EntryKindType::RELEASE;
    bookEntry.accountName = "alice";
    bookEntry.currencyCode = "EUR";
    bookEntry.amount = 10;
    bookEntry.holdKey = std::vector<uint8_t>(16, 0x77);
    AccountBook::AccountBook accountBook;
    uint64_t entryId = 0;
    REQUIRE(database.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.storeEntry(bookEntry,
                                accountBook,
                                scopeName,
                                getKey(2),
                                ownerName,
                                std::chrono::milliseconds(1),
                                entryId)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);
    database.rollbackTransaction();
    uint64_t headSequence = 0;
    std::vector<uint8_t> headHash;
    REQUIRE(database.getAuditHead(headSequence, headHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(headSequence == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "Every stored entry extends one verifiable audit chain",
                 "[LedgerDatabase][testAuditChain]")
{
    // twenty entries
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "alice", 100000, 1)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "bob", 0, 2) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    for (uint64_t index = 0; index < 18; ++index) {
        REQUIRE(transfer(database, "alice", "bob", 10 + static_cast<int64_t>(index), 10 + index)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    }

    // head is the last record and the records verify from the genesis hash
    uint64_t headSequence = 0;
    std::vector<uint8_t> headHash;
    REQUIRE(database.getAuditHead(headSequence, headHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(headSequence == static_cast<uint64_t>(20));
    REQUIRE(getValidRecordCount(database) == static_cast<size_t>(20));
    std::vector<LedgerMessages::AuditRecord> records;
    REQUIRE(database.getAuditRecords(1, 100, records)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(records.size() == static_cast<size_t>(20));
    REQUIRE(records.back().getRecordHash() == headHash);

    // range reads honour the first sequence and the maximum count
    REQUIRE(database.getAuditRecords(5, 3, records)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(records.size() == static_cast<size_t>(3));
    const LedgerMessages::AuditEntry firstEntry(records.at(0).getEntryBytes().data(),
                                                records.at(0).getEntryBytes().size());
    REQUIRE(firstEntry.getValid());
    REQUIRE(firstEntry.getSequence() == static_cast<uint64_t>(5));
    REQUIRE(firstEntry.getShardName() == "shard-0");
    REQUIRE(firstEntry.getEntryId() == static_cast<uint64_t>(5));
    REQUIRE(firstEntry.getBookEntry().entryKindType == LedgerDefinitions::EntryKindType::TRANSFER);
    REQUIRE(firstEntry.getScope() == "scope");
    REQUIRE(firstEntry.getOwnerName() == "owner");
    REQUIRE(database.getAuditRecords(21, 3, records)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(records.empty());

    // a refused request writes no record
    REQUIRE(transfer(database, "alice", "bob", 10, 10)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);
    REQUIRE(database.getAuditHead(headSequence, headHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(headSequence == static_cast<uint64_t>(20));
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A restore replays audited records onto the head of an empty database",
                 "[LedgerDatabase][testRestore]")
{
    // source database with a hold, a settlement and transfers
    LedgerDatabase::LedgerDatabase source(databasePath,
                                          shardName,
                                          LedgerDefinitions::SynchronousType::NORMAL,
                                          0);
    REQUIRE(source.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(source, "alice", 1000, 1) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(source, "bob", 5, 2) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(transfer(source, "alice", "bob", 100, 3)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    const std::vector<uint8_t> holdKey(LedgerDefinitions::HOLD_KEY_SIZE, 0x33);
    LedgerDefinitions::LedgerStatusType bookStatus = LedgerDefinitions::LedgerStatusType::UNKNOWN;
    uint64_t entryId = 0;
    REQUIRE(
        run(
            source,
            std::vector<std::string>({"alice"}),
            [&holdKey](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                return accountBook.hold(holdKey, "alice", Money::Money(300, "EUR"), bookEntry);
            },
            scopeName,
            4,
            bookStatus,
            entryId)
        == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    std::vector<LedgerMessages::AuditRecord> records;
    REQUIRE(source.getAuditRecords(1, 100, records)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(records.size() == static_cast<size_t>(4));

    // replay into a database of the same shard
    LedgerDatabase::LedgerDatabase target(backupPath,
                                          shardName,
                                          LedgerDefinitions::SynchronousType::NORMAL,
                                          0);
    REQUIRE(target.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    for (size_t index = 0; index < records.size(); ++index) {
        CAPTURE(index);
        REQUIRE(replayRecord(target, records.at(index))
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    }

    // balances, holds, entry ids and the head agree
    REQUIRE(getBalance(target, "alice") == 900);
    REQUIRE(getBalance(target, "bob") == 105);
    AccountBook::AccountState alice;
    REQUIRE(target.getAccountState("alice", alice) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(alice.heldAmount == 300);
    REQUIRE(alice.ownerName == "owner");
    uint64_t sourceSequence = 0;
    uint64_t targetSequence = 0;
    std::vector<uint8_t> sourceHash;
    std::vector<uint8_t> targetHash;
    REQUIRE(source.getAuditHead(sourceSequence, sourceHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(target.getAuditHead(targetSequence, targetHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(sourceSequence == targetSequence);
    REQUIRE(sourceHash == targetHash);
    uint64_t foundEntryId = 0;
    REQUIRE(target.getEntryIdWithRequestKey("scope", getKey(3), foundEntryId)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(foundEntryId == static_cast<uint64_t>(3));
    uint64_t openHoldCount = 0;
    REQUIRE(target.getOpenHoldCount(openHoldCount) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openHoldCount == static_cast<uint64_t>(1));
    REQUIRE(getValidRecordCount(target) == static_cast<size_t>(4));
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A restore refuses a gap, a repeat, a broken hash and another shard",
                 "[LedgerDatabase][testRestoreRefused]")
{
    // source with three records
    LedgerDatabase::LedgerDatabase source(databasePath,
                                          shardName,
                                          LedgerDefinitions::SynchronousType::NORMAL,
                                          0);
    REQUIRE(source.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(source, "alice", 1000, 1) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(deposit(source, "alice", 5, 2) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(deposit(source, "alice", 6, 3) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    std::vector<LedgerMessages::AuditRecord> records;
    REQUIRE(source.getAuditRecords(1, 100, records)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    std::vector<LedgerMessages::AuditEntry> entries;
    for (size_t index = 0; index < records.size(); ++index) {
        entries.push_back(LedgerMessages::AuditEntry(records.at(index).getEntryBytes().data(),
                                                     records.at(index).getEntryBytes().size()));
    }

    // target takes the first record only
    LedgerDatabase::LedgerDatabase target(backupPath,
                                          shardName,
                                          LedgerDefinitions::SynchronousType::NORMAL,
                                          0);
    REQUIRE(target.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(replayRecord(target, records.at(0)) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    const AccountBook::AccountBook emptyBook;

    // record three leaves a gap, record one again is a repeat
    REQUIRE(target.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(target.storeAuditedEntry(entries.at(2), records.at(2), emptyBook)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);
    REQUIRE(target.storeAuditedEntry(entries.at(0), records.at(0), emptyBook)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);

    // record two with the hash of record three is broken
    const LedgerMessages::AuditRecord broken(records.at(1).getEntryBytes(),
                                             records.at(2).getRecordHash());
    REQUIRE(target.storeAuditedEntry(entries.at(1), broken, emptyBook)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);

    // record two with the entry bytes of another entry does not carry its entry
    REQUIRE(target.storeAuditedEntry(entries.at(1), records.at(2), emptyBook)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);
    target.rollbackTransaction();
    REQUIRE(getBalance(target, "alice") == 1000);

    // a database of another shard refuses a record of this shard
    LedgerDatabase::LedgerDatabase otherShard(backupPath + "-other",
                                              otherShardName,
                                              LedgerDefinitions::SynchronousType::NORMAL,
                                              0);
    REQUIRE(otherShard.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(otherShard.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(otherShard.storeAuditedEntry(entries.at(0), records.at(0), emptyBook)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);
    otherShard.rollbackTransaction();
    otherShard.close();
    [[maybe_unused]] const int removeResult = std::remove((backupPath + "-other").c_str());
    [[maybe_unused]] const int removeWalResult = std::remove((backupPath + "-other-wal").c_str());
    [[maybe_unused]] const int removeShmResult = std::remove((backupPath + "-other-shm").c_str());

    // a book that disagrees with the rows after the entry is refused
    AccountBook::AccountBook wrongBook;
    AccountBook::AccountState alice;
    REQUIRE(target.getAccountState("alice", alice) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    alice.balance = 999;
    REQUIRE(wrongBook.addAccount(alice));
    REQUIRE(wrongBook.applyEntry(entries.at(1).getBookEntry())
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(target.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(target.storeAuditedEntry(entries.at(1), records.at(1), wrongBook)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);
    target.rollbackTransaction();

    // the record two itself is still accepted afterwards
    REQUIRE(replayRecord(target, records.at(1)) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(getBalance(target, "alice") == 1005);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "Idempotency records are stored by scope and key and deleted by age",
                 "[LedgerDatabase][testIdempotencyRecords]")
{
    // store a response
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    LedgerDatabase::IdempotencyRecord record;
    record.scope = "client-a";
    record.requestKey = getKey(1);
    record.fingerprint = std::vector<uint8_t>(32, 0xAB);
    record.messageType = 0x010A;
    record.responseBody = {1, 2, 3, 4};
    record.wallTime = std::chrono::milliseconds(1000);
    REQUIRE(database.storeIdempotencyRecord(record)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.storeIdempotencyRecord(record)
            == LedgerDatabase::DatabaseStatusType::CONSTRAINT);

    // the record comes back under its scope and key only
    LedgerDatabase::IdempotencyRecord found;
    REQUIRE(database.getIdempotencyRecord("client-a", getKey(1), found)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(found.fingerprint == record.fingerprint);
    REQUIRE(found.messageType == 0x010A);
    REQUIRE(found.responseBody == record.responseBody);
    REQUIRE(found.wallTime == std::chrono::milliseconds(1000));
    REQUIRE(database.getIdempotencyRecord("client-b", getKey(1), found)
            == LedgerDatabase::DatabaseStatusType::NOT_FOUND);
    REQUIRE(database.getIdempotencyRecord("client-a", getKey(2), found)
            == LedgerDatabase::DatabaseStatusType::NOT_FOUND);

    // an empty body is kept as an empty body
    record.requestKey = getKey(2);
    record.responseBody.clear();
    record.wallTime = std::chrono::milliseconds(5000);
    REQUIRE(database.storeIdempotencyRecord(record)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.getIdempotencyRecord("client-a", getKey(2), found)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(found.responseBody.empty());

    // older records go and the count is reported
    uint64_t deletedCount = 99;
    REQUIRE(database.deleteIdempotencyRecords(std::chrono::milliseconds(1000), deletedCount)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(deletedCount == static_cast<uint64_t>(0));
    REQUIRE(database.deleteIdempotencyRecords(std::chrono::milliseconds(1001), deletedCount)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(deletedCount == static_cast<uint64_t>(1));
    REQUIRE(database.getIdempotencyRecord("client-a", getKey(1), found)
            == LedgerDatabase::DatabaseStatusType::NOT_FOUND);
    REQUIRE(database.getIdempotencyRecord("client-a", getKey(2), found)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "Users keep their password hash and a known user gets a new one",
                 "[LedgerDatabase][testUsers]")
{
    // store and read
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    std::string passwordHash;
    REQUIRE(database.getPasswordHash("alice", passwordHash)
            == LedgerDatabase::DatabaseStatusType::NOT_FOUND);
    REQUIRE(database.storeUser("alice", "$argon2id$first")
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.getPasswordHash("alice", passwordHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(passwordHash == "$argon2id$first");

    // new hash replaces the old one
    REQUIRE(database.storeUser("alice", "$argon2id$second")
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.getPasswordHash("alice", passwordHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(passwordHash == "$argon2id$second");
    REQUIRE(database.getPasswordHash("bob", passwordHash)
            == LedgerDatabase::DatabaseStatusType::NOT_FOUND);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "Loading accounts takes the named accounts that exist",
                 "[LedgerDatabase][testLoadAccounts]")
{
    // two accounts and the external account exist
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "alice", 1000, 1)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "bob", 0, 2) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // missing names are left out and a repeated name is loaded once
    AccountBook::AccountBook accountBook;
    REQUIRE(
        database.loadAccounts(std::vector<std::string>(
                                  {"alice", "nobody", "alice", "@external:EUR", "@clearing:EUR"}),
                              accountBook)
        == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(accountBook.getAccountStates().size() == static_cast<size_t>(2));
    AccountBook::AccountState accountState;
    REQUIRE(accountBook.getAccountState("alice", accountState));
    REQUIRE(accountState.balance == 1000);
    REQUIRE(accountState.ownerName == "owner");
    REQUIRE(accountState.accountKindType == LedgerDefinitions::AccountKindType::CUSTOMER);
    REQUIRE(accountBook.getAccountState("@external:EUR", accountState));
    REQUIRE(accountState.balance == -1000);
    REQUIRE(accountState.accountKindType == LedgerDefinitions::AccountKindType::EXTERNAL);
    REQUIRE_FALSE(accountBook.getAccountState("nobody", accountState));
    REQUIRE(database.getAccountState("nobody", accountState)
            == LedgerDatabase::DatabaseStatusType::NOT_FOUND);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A full database refuses writes, still reads and writes again when space returns",
                 "[LedgerDatabase][testFullDisk]")
{
    // the page limit leaves room for the schema, the responses of earlier requests and a few hundred deposits
    static constexpr uint64_t pageLimit = 80;
    static constexpr uint64_t responseCount = 24;
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            pageLimit);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "alice", 1000, 1)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    for (uint64_t index = 0; index < responseCount; ++index) {
        LedgerDatabase::IdempotencyRecord record;
        record.scope = scopeName;
        record.requestKey = getKey(5000 + index);
        record.fingerprint = std::vector<uint8_t>(LedgerDefinitions::HASH_SIZE, 0xAB);
        record.messageType = 0x010A;
        record.responseBody = std::vector<uint8_t>(4000, 0xCD);
        record.wallTime = std::chrono::milliseconds(1);
        REQUIRE(database.storeIdempotencyRecord(record)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    }
    REQUIRE(database.commitTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.probeWrite() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // deposits go on until the file reaches its page limit
    uint64_t depositCount = 0;
    LedgerDatabase::DatabaseStatusType status = LedgerDatabase::DatabaseStatusType::SUCCEEDED;
    while (status == LedgerDatabase::DatabaseStatusType::SUCCEEDED && depositCount < 5000) {
        status = deposit(database, "alice", 1, 100 + depositCount);
        depositCount += status == LedgerDatabase::DatabaseStatusType::SUCCEEDED ? 1 : 0;
    }
    REQUIRE(status == LedgerDatabase::DatabaseStatusType::FULL);
    REQUIRE(LedgerDatabase::getLedgerStatusType(status)
            == LedgerDefinitions::LedgerStatusType::STORAGE_FULL);
    REQUIRE(depositCount > static_cast<uint64_t>(0));

    // refused write left the shard as it was: balance, head and chain agree with the committed deposits
    REQUIRE(getBalance(database, "alice") == 1000 + static_cast<int64_t>(depositCount));
    uint64_t headSequence = 0;
    std::vector<uint8_t> headHash;
    REQUIRE(database.getAuditHead(headSequence, headHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(headSequence == depositCount + 1);
    REQUIRE(getValidRecordCount(database) == static_cast<size_t>(depositCount + 1));
    std::map<std::string, int64_t> totals;
    REQUIRE(database.getCurrencyTotals(totals) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(totals.at("EUR") == 0);

    // reads work, the probe reports FULL again and again, and the next requests still fail clean
    std::vector<AccountBook::StatementLine> lines;
    bool more = false;
    REQUIRE(database.getStatementLines("alice", 0, 5, lines, more)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(lines.size() == static_cast<size_t>(5));
    REQUIRE(database.probeWrite() == LedgerDatabase::DatabaseStatusType::FULL);
    REQUIRE(database.probeWrite() == LedgerDatabase::DatabaseStatusType::FULL);
    REQUIRE(deposit(database, "alice", 1, 9000) == LedgerDatabase::DatabaseStatusType::FULL);
    REQUIRE(database.getAuditHead(headSequence, headHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(headSequence == depositCount + 1);

    // pruning the old responses frees pages, so the probe and the next deposit pass on the same connection
    uint64_t deletedCount = 0;
    REQUIRE(database.deleteIdempotencyRecords(std::chrono::milliseconds(2), deletedCount)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(deletedCount == responseCount);
    REQUIRE(database.probeWrite() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(deposit(database, "alice", 1, 9001) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(getBalance(database, "alice") == 1001 + static_cast<int64_t>(depositCount));
    REQUIRE(getValidRecordCount(database) == static_cast<size_t>(depositCount + 2));
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A write probe refuses to run inside a transaction and leaves no row",
                 "[LedgerDatabase][testProbe]")
{
    // probe on a healthy database
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.probeWrite() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.probeWrite() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // probe of a transaction of the caller would end that transaction
    REQUIRE(database.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.probeWrite() == LedgerDatabase::DatabaseStatusType::FAILED);
    database.rollbackTransaction();

    // the chain and the schema are untouched
    uint64_t headSequence = 9;
    std::vector<uint8_t> headHash;
    REQUIRE(database.getAuditHead(headSequence, headHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(headSequence == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A second writer gets BUSY after the busy timeout while the first holds the lock",
                 "[LedgerDatabase][testBusy]")
{
    // first connection holds the write lock
    LedgerDatabase::LedgerDatabase first(databasePath,
                                         shardName,
                                         LedgerDefinitions::SynchronousType::NORMAL,
                                         0);
    LedgerDatabase::LedgerDatabase second(databasePath,
                                          shardName,
                                          LedgerDefinitions::SynchronousType::NORMAL,
                                          0);
    REQUIRE(first.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(second.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(first.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // second connection waits for the busy timeout and then reports BUSY, reads are not blocked
    REQUIRE(second.beginTransaction() == LedgerDatabase::DatabaseStatusType::BUSY);
    REQUIRE(LedgerDatabase::getLedgerStatusType(LedgerDatabase::DatabaseStatusType::BUSY)
            == LedgerDefinitions::LedgerStatusType::BUSY);
    std::map<std::string, int64_t> totals;
    REQUIRE(second.getCurrencyTotals(totals) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // after the first commit the second connection writes
    REQUIRE(first.commitTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(second.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(second.commitTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "Several connections write at the same time without losing or repeating an entry",
                 "[LedgerDatabase][testConcurrentWriters]")
{
    // eight accounts hold 100000 euros each
    static constexpr size_t accountCount = 8;
    static constexpr size_t threadCount = 4;
    static constexpr uint64_t transferCount = 40;
    LedgerDatabase::LedgerDatabase check(databasePath,
                                         shardName,
                                         LedgerDefinitions::SynchronousType::NORMAL,
                                         0);
    REQUIRE(check.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    for (size_t index = 0; index < accountCount; ++index) {
        REQUIRE(openAccount(check, "acc" + std::to_string(index), 100000, index + 1)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    }

    // every thread has its own connection and transfers between the accounts, the checks wait for the join
    std::atomic<uint64_t> succeededCount(0);
    std::atomic<uint64_t> failedCount(0);
    std::vector<std::thread> threads;
    for (size_t threadIndex = 0; threadIndex < threadCount; ++threadIndex) {
        threads.push_back(std::thread([this, threadIndex, &succeededCount, &failedCount]() {
            // a failed open counts every transfer of the thread as failed
            LedgerDatabase::LedgerDatabase connection(databasePath,
                                                      shardName,
                                                      LedgerDefinitions::SynchronousType::NORMAL,
                                                      0);
            if (connection.open() != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
                failedCount += transferCount;
                return;
            }

            // transfer to the next account, every request with its own key
            for (uint64_t index = 0; index < transferCount; ++index) {
                const std::string from = "acc"
                                         + std::to_string((threadIndex + index) % accountCount);
                const std::string to = "acc"
                                       + std::to_string((threadIndex + index + 1) % accountCount);
                const uint64_t keyNumber = 1000 + threadIndex * 1000 + index;
                const bool succeeded = transfer(connection, from, to, 7, keyNumber)
                                       == LedgerDatabase::DatabaseStatusType::SUCCEEDED;
                ++(succeeded ? succeededCount : failedCount);
            }
        }));
    }
    std::for_each(threads.begin(), threads.end(), [](std::thread &thread) { thread.join(); });
    REQUIRE(failedCount == static_cast<uint64_t>(0));
    REQUIRE(succeededCount == threadCount * transferCount);

    // every transfer was applied once, the chain has one record per entry and money is conserved
    uint64_t headSequence = 0;
    std::vector<uint8_t> headHash;
    REQUIRE(check.getAuditHead(headSequence, headHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(headSequence == accountCount + threadCount * transferCount);
    REQUIRE(getValidRecordCount(check) == static_cast<size_t>(headSequence));
    uint64_t repeatedCount = 99;
    REQUIRE(check.getRepeatedRequestCount(repeatedCount)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(repeatedCount == static_cast<uint64_t>(0));
    std::map<std::string, int64_t> totals;
    REQUIRE(check.getCurrencyTotals(totals) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(totals.at("EUR") == 0);
    REQUIRE(getBalance(check, "@external:EUR") == -static_cast<int64_t>(accountCount) * 100000);
}

TEST_CASE_METHOD(TestLedgerDatabase,
                 "A backup taken while another connection writes is a consistent database",
                 "[LedgerDatabase][testBackup]")
{
    // two accounts and enough users that the copy takes several steps of 256 pages
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            shardName,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "alice", 1000000, 1)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openAccount(database, "bob", 0, 2) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    for (size_t index = 0; index < 2500; ++index) {
        REQUIRE(database.storeUser("user" + std::to_string(index), std::string(500, 'h'))
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    }
    REQUIRE(database.commitTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // a writer thread keeps transferring, it never asserts
    std::atomic<uint64_t> writtenCount(0);
    std::atomic<bool> stopWriter(false);
    std::atomic<uint64_t> writerFailureCount(0);
    std::thread writer([this, &writtenCount, &stopWriter, &writerFailureCount]() {
        // a failed open counts as a failure of the writer
        LedgerDatabase::LedgerDatabase connection(databasePath,
                                                  shardName,
                                                  LedgerDefinitions::SynchronousType::NORMAL,
                                                  0);
        if (connection.open() != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            ++writerFailureCount;
            return;
        }

        // transfer three cents at a time until the test stops the writer
        uint64_t keyNumber = 100;
        while (!stopWriter) {
            const bool succeeded = transfer(connection, "alice", "bob", 3, keyNumber)
                                   == LedgerDatabase::DatabaseStatusType::SUCCEEDED;
            ++(succeeded ? writtenCount : writerFailureCount);
            ++keyNumber;
        }
    });

    // the backup runs through the writes, the writer stops and joins before any check can fail
    const bool writerStarted = TestSupport::waitFor(
        [&writtenCount]() noexcept { return writtenCount >= 20; });
    const LedgerDatabase::DatabaseStatusType backupStatus = database.backup(backupPath);
    const uint64_t writtenAtBackup = writtenCount;
    const bool writerContinued = TestSupport::waitFor([&writtenCount, writtenAtBackup]() noexcept {
        return writtenCount >= writtenAtBackup + 10;
    });
    stopWriter = true;
    writer.join();
    REQUIRE(writerStarted);
    REQUIRE(backupStatus == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(writerContinued);
    REQUIRE(writerFailureCount == static_cast<uint64_t>(0));
    std::ifstream temporaryFile(backupPath + ".tmp", std::ios::binary);
    REQUIRE_FALSE(temporaryFile.good());

    // backup holds a whole number of transfers: conserved, a valid chain, fewer entries than the live file
    LedgerDatabase::LedgerDatabase copy(backupPath,
                                        shardName,
                                        LedgerDefinitions::SynchronousType::NORMAL,
                                        0);
    REQUIRE(copy.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    std::map<std::string, int64_t> totals;
    REQUIRE(copy.getCurrencyTotals(totals) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(totals.at("EUR") == 0);
    uint64_t copySequence = 0;
    uint64_t liveSequence = 0;
    std::vector<uint8_t> hash;
    REQUIRE(copy.getAuditHead(copySequence, hash) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.getAuditHead(liveSequence, hash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(copySequence >= static_cast<uint64_t>(22));
    REQUIRE(copySequence < liveSequence);
    REQUIRE(getValidRecordCount(copy) == static_cast<size_t>(copySequence));
    const int64_t transferred = static_cast<int64_t>(copySequence - 2) * 3;
    REQUIRE(getBalance(copy, "bob") == transferred);
    REQUIRE(getBalance(copy, "alice") == 1000000 - transferred);
    std::string passwordHash;
    REQUIRE(copy.getPasswordHash("user2499", passwordHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    copy.close();

    // a second backup replaces the first one, a bad target and an open transaction are refused
    REQUIRE(database.backup(backupPath) == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.backup(databasePath) == LedgerDatabase::DatabaseStatusType::FAILED);
    REQUIRE(database.backup("") == LedgerDatabase::DatabaseStatusType::FAILED);
    REQUIRE(database.backup("no-such-directory/backup.db")
            == LedgerDatabase::DatabaseStatusType::FAILED);
    REQUIRE(database.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(database.backup(backupPath) == LedgerDatabase::DatabaseStatusType::FAILED);
    database.rollbackTransaction();
}
