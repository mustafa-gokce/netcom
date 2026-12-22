#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/ledger/include/AccountBook.h"
#include "../apps/ledger/include/AuditChain.h"
#include "../apps/ledger/include/ClearingSaga.h"
#include "../apps/ledger/include/LedgerAccess.h"
#include "../apps/ledger/include/LedgerAdmin.h"
#include "../apps/ledger/include/LedgerDatabase.h"
#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/LedgerMessages.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../apps/ledger/include/Money.h"
#include "../message/include/MessageJournal.h"
#include "../security/include/Crypto.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/KeyStore.h"
#include "../tests/MockClock.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestLedgerAdmin
{
public:
    /*
     * Ledger admin test fixture.
     */
    TestLedgerAdmin()
        : mockClock(1000ms, 1700000000000ms)
        , databasePath("netcom_test_ledger_admin.db")
        , secondDatabasePath("netcom_test_ledger_admin_second.db")
        , backupPath("netcom_test_ledger_admin_backup.db")
        , restorePath("netcom_test_ledger_admin_restore.db")
        , journalPath("netcom_test_ledger_admin.journal")
        , sagaLogPath("netcom_test_ledger_admin_saga.journal")
        , passwordPath("netcom_test_ledger_admin.password")
        , keyDirectory(".")
        , serverKeyName("netcom_test_admin_server")
        , aliceKeyName("netcom_test_admin_alice")
        , aliceKeyPath("netcom_test_admin_alice_input.key")
    {
        // start without files of an earlier run
        this->removeFiles();
        REQUIRE(Crypto::initialize());
    }
    ~TestLedgerAdmin()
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
        std::vector<std::string> paths({this->journalPath,
                                        this->sagaLogPath,
                                        this->passwordPath,
                                        this->aliceKeyPath,
                                        LedgerAccess::getAccessListPath(this->keyDirectory),
                                        LedgerAccess::getSessionKeyPath(this->keyDirectory)});
        const std::vector<std::string> databases(
            {this->databasePath, this->secondDatabasePath, this->backupPath, this->restorePath});
        std::for_each(databases.cbegin(), databases.cend(), [&paths](const std::string &path) {
            paths.push_back(path);
            paths.push_back(path + "-wal");
            paths.push_back(path + "-shm");
        });
        const KeyStore::KeyStore keyStore(this->keyDirectory);
        paths.push_back(keyStore.getPublicKeyPath(this->serverKeyName));
        paths.push_back(keyStore.getSecretKeyPath(this->serverKeyName));
        paths.push_back(keyStore.getPublicKeyPath(this->aliceKeyName));
        paths.push_back(keyStore.getSecretKeyPath(this->aliceKeyName));
        paths.push_back(keyStore.getPublicKeyPath(TEXT_NETCOM_TEST_ADMIN_DAMAGED));
        std::for_each(paths.cbegin(), paths.cend(), [](const std::string &path) {
            [[maybe_unused]] const int result = std::remove(path.c_str());
        });
    }

    /*
     * Get whether a file exists.
     */
    [[nodiscard]] static bool getFileExisting(const std::string &path)
    {
        // expose whether the file opens
        const std::ifstream stream(path, std::ios::in | std::ios::binary);
        return stream.is_open();
    }

    /*
     * Remove a database file with its WAL and shared memory files, the database file must exist.
     */
    static void removeDatabase(const std::string &path)
    {
        // the side files may be gone already after a clean close
        REQUIRE(std::remove(path.c_str()) == 0);
        [[maybe_unused]] const int walResult = std::remove((path + "-wal").c_str());
        [[maybe_unused]] const int sharedResult = std::remove((path + "-shm").c_str());
    }

    /*
     * Write a text file of one line.
     */
    static void writeLine(const std::string &path, const std::string &line)
    {
        // write the line with its line feed
        std::ofstream stream(path, std::ios::out | std::ios::binary | std::ios::trunc);
        REQUIRE(stream.is_open());
        stream << line << '\n';
    }

    /*
     * Get the request key of a number, 16 bytes with the number big-endian at the end.
     */
    [[nodiscard]] static std::vector<uint8_t> getKey(const uint64_t number)
    {
        // expose the key
        std::vector<uint8_t> key(LedgerDefinitions::REQUEST_KEY_SIZE, 0);
        for (size_t index = 0; index < sizeof(number); ++index) {
            key.at(key.size() - 1 - index) = static_cast<uint8_t>(number >> (8 * index));
        }
        return key;
    }

    /*
     * Run one operation of the book in one transaction like a worker does and get the database status.
     */
    [[nodiscard]] static LedgerDatabase::DatabaseStatusType post(
        LedgerDatabase::LedgerDatabase &database,
        const std::vector<std::string> &accountNames,
        const std::function<LedgerDefinitions::LedgerStatusType(
            AccountBook::AccountBook &, AccountBook::BookEntry &)> &operation,
        const uint64_t keyNumber,
        const std::vector<uint8_t> &holdKey = std::vector<uint8_t>())
    {
        // take the write lock first, then read, so the book is current
        LedgerDatabase::DatabaseStatusType status = database.beginTransaction();
        if (status != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            database.rollbackTransaction();
            return status;
        }
        std::vector<std::string> names = accountNames;
        names.push_back(AccountBook::getExternalAccountName("EUR"));
        names.push_back(AccountBook::getClearingAccountName("EUR"));
        AccountBook::AccountBook accountBook;
        if (!holdKey.empty()) {
            status = database.loadHold(holdKey, accountBook);
        }
        if (status == LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            status = database.loadAccounts(names, accountBook);
        }
        AccountBook::BookEntry bookEntry;
        if (status == LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            if (operation(accountBook, bookEntry) != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
                database.rollbackTransaction();
                return LedgerDatabase::DatabaseStatusType::UNKNOWN;
            }
            uint64_t entryId = 0;
            status = database.storeEntry(bookEntry,
                                         accountBook,
                                         TEXT_SCOPE,
                                         getKey(keyNumber),
                                         TEXT_OWNER,
                                         std::chrono::milliseconds(
                                             1000 + static_cast<int64_t>(keyNumber)),
                                         entryId);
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
     * Open a shard database with two accounts and post transfers from alice to bob, the key numbers continue.
     */
    static void fillShard(const std::string &path,
                          const std::string &shardName,
                          const uint64_t firstKeyNumber,
                          const size_t transferCount)
    {
        // the file is created by the first call and extended by the next ones
        LedgerDatabase::LedgerDatabase database(path,
                                                shardName,
                                                LedgerDefinitions::SynchronousType::NORMAL,
                                                0);
        REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        uint64_t keyNumber = firstKeyNumber;
        if (firstKeyNumber == 1) {
            REQUIRE(
                post(
                    database,
                    std::vector<std::string>({"alice"}),
                    [](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                        return accountBook.openAccount("alice",
                                                       TEXT_OWNER,
                                                       Money::Money(100000, "EUR"),
                                                       bookEntry);
                    },
                    keyNumber)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
            ++keyNumber;
            REQUIRE(
                post(
                    database,
                    std::vector<std::string>({"bob"}),
                    [](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                        return accountBook.openAccount("bob",
                                                       TEXT_OWNER,
                                                       Money::Money(0, "EUR"),
                                                       bookEntry);
                    },
                    keyNumber)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
            ++keyNumber;
        }
        for (size_t index = 0; index < transferCount; ++index) {
            REQUIRE(
                post(
                    database,
                    std::vector<std::string>({"alice", "bob"}),
                    [](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                        return accountBook.transfer("alice",
                                                    TEXT_BOB,
                                                    Money::Money(10, "EUR"),
                                                    bookEntry);
                    },
                    keyNumber)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
            ++keyNumber;
        }
        database.close();
    }

    /*
     * Get the audit records of a database from a first sequence on.
     */
    [[nodiscard]] static std::vector<LedgerMessages::AuditRecord> getRecords(
        const std::string &path, const std::string &shardName, const uint64_t firstSequence)
    {
        // read the outbox through a connection of its own
        LedgerDatabase::LedgerDatabase database(path,
                                                shardName,
                                                LedgerDefinitions::SynchronousType::NORMAL,
                                                0);
        REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        std::vector<LedgerMessages::AuditRecord> auditRecords;
        REQUIRE(database.getAuditRecords(firstSequence, 100000, auditRecords)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        return auditRecords;
    }

    /*
     * Write audit records into an audit store, the way the audit follower stores them.
     */
    static void writeStore(const std::string &path,
                           const std::vector<LedgerMessages::AuditRecord> &auditRecords)
    {
        // append every record with the record type of the store
        MessageJournal::MessageJournal journal(path, true);
        REQUIRE(journal.open());
        std::for_each(auditRecords.cbegin(),
                      auditRecords.cend(),
                      [&journal](const LedgerMessages::AuditRecord &auditRecord) {
                          REQUIRE(
                              journal.append(LedgerDefinitions::fromLedgerRecordType(
                                                 LedgerDefinitions::LedgerRecordType::AUDIT_RECORD),
                                             1000ms,
                                             auditRecord.getBytes()));
                      });
        journal.close();
    }

    /*
     * Get the same record with one changed byte in its entry and the old hash.
     */
    [[nodiscard]] static LedgerMessages::AuditRecord getTamperedRecord(
        const LedgerMessages::AuditRecord &auditRecord)
    {
        // the hash still belongs to the old entry bytes
        std::vector<uint8_t> entryBytes = auditRecord.getEntryBytes();
        entryBytes.at(entryBytes.size() - 1) = static_cast<uint8_t>(entryBytes.back() ^ 0x01);
        return LedgerMessages::AuditRecord(entryBytes, auditRecord.getRecordHash());
    }

    /*
     * Get the sequence and the hash of the audit head of a database.
     */
    static void getHead(const std::string &path,
                        const std::string &shardName,
                        uint64_t &headSequence,
                        std::vector<uint8_t> &headHash)
    {
        // read the head
        LedgerDatabase::LedgerDatabase database(path,
                                                shardName,
                                                LedgerDefinitions::SynchronousType::NORMAL,
                                                0);
        REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        REQUIRE(database.getAuditHead(headSequence, headHash)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    }

    /*
     * Get the balance of an account of a database.
     */
    [[nodiscard]] static int64_t getBalance(const std::string &path,
                                            const std::string &shardName,
                                            const std::string &accountName)
    {
        // read the account
        LedgerDatabase::LedgerDatabase database(path,
                                                shardName,
                                                LedgerDefinitions::SynchronousType::NORMAL,
                                                0);
        REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        AccountBook::AccountState accountState;
        REQUIRE(database.getAccountState(accountName, accountState)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        return accountState.balance;
    }

    /*
     * Get whether one of the lines holds a text.
     */
    [[nodiscard]] static bool getLineHolding(const LedgerAdmin::LedgerAdmin &ledgerAdmin,
                                             const std::string &text)
    {
        // expose whether a printed line contains the text
        const std::vector<std::string> &lines = ledgerAdmin.getOutputLines();
        return std::any_of(lines.cbegin(), lines.cend(), [&text](const std::string &line) {
            return line.find(text) != std::string::npos;
        });
    }

    /*
     * Run a command of the program through its command line and get the exit code.
     */
    [[nodiscard]] int runCommand(LedgerAdmin::LedgerAdmin &ledgerAdmin,
                                 const std::vector<std::string> &arguments) const
    {
        // the program parses its command line first
        CommandLine::CommandLine commandLine("netcom_ledger_admin", "test");
        LedgerAdmin::addOptions(commandLine);
        std::string reason;
        REQUIRE(commandLine.parseArguments(arguments, reason)
                == CommandLine::ParseStatusType::PARSED);
        return ledgerAdmin.run(commandLine);
    }

    // delete copy and move operators
    TestLedgerAdmin(const TestLedgerAdmin &other) = delete;
    TestLedgerAdmin &operator=(const TestLedgerAdmin &other) = delete;
    TestLedgerAdmin(TestLedgerAdmin &&other) noexcept = delete;
    TestLedgerAdmin &operator=(TestLedgerAdmin &&other) noexcept = delete;

protected:
    static inline const std::string TEXT_BOB = "bob"; // text that the lines of the tests use
    static inline const std::string TEXT_NETCOM_TEST_ADMIN_DAMAGED
        = "netcom_test_admin_damaged"; // text that the lines of the tests use
    static inline const std::string TEXT_NETCOM_TEST_ADMIN_NO_SUCH_FILE_KEY
        = "netcom_test_admin_no_such_file.key"; // text that the lines of the tests use
    static inline const std::string TEXT_NETCOM_TEST_ADMIN_NO_SUCH_PASSWORD
        = "netcom_test_admin_no_such_password";           // text that the lines of the tests use
    static inline const std::string TEXT_OWNER = "owner"; // text that the lines of the tests use
    static inline const std::string TEXT_SCOPE = "scope"; // text that the lines of the tests use

    static inline const std::string TEXT_AUDITOR = "auditor"; // text that the lines of the tests use
    static inline const std::string TEXT_SHARD_0 = "shard-0"; // text that the lines of the tests use

    MockClock::MockClock mockClock;       // clock of the admin
    const std::string databasePath;       // database file of a test
    const std::string secondDatabasePath; // database file of the second shard
    const std::string backupPath;         // backup file of a test
    const std::string restorePath;        // restored database of a test
    const std::string journalPath;        // audit store of a test
    const std::string sagaLogPath;        // saga log of a test
    const std::string passwordPath;       // password file of a test
    const std::string keyDirectory;       // key directory of a test, the working directory
    const std::string serverKeyName;      // name of the key pair of the server
    const std::string aliceKeyName;       // name of the key pair of a client
    const std::string aliceKeyPath;       // file with the public key that add-client-key reads
};

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Keygen writes a key pair and the session key",
                 "[LedgerAdmin][testKeygen]")
{
    // keygen writes both files of the pair and the session key
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runKeygen(keyDirectory, serverKeyName) == 0);
    const KeyStore::KeyStore keyStore(keyDirectory);
    CurveKeyPair::CurveKeyPair curveKeyPair;
    REQUIRE(keyStore.loadKeyPair(serverKeyName, curveKeyPair) == CurveKeys::KeyStatusType::VALID);
    std::string publicKey;
    REQUIRE(keyStore.loadPublicKey(serverKeyName, publicKey) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(publicKey == curveKeyPair.publicKey);
    std::vector<uint8_t> sessionKey;
    REQUIRE(LedgerAccess::readSessionKey(LedgerAccess::getSessionKeyPath(keyDirectory), sessionKey));
    REQUIRE(sessionKey.size() == LedgerDefinitions::SESSION_KEY_SIZE);

    // the lines name the files and never a secret
    REQUIRE(getLineHolding(ledgerAdmin, "key pair written"));
    REQUIRE(getLineHolding(ledgerAdmin, "session key written"));
    REQUIRE_FALSE(getLineHolding(ledgerAdmin, curveKeyPair.secretKey));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Keygen never overwrites a key pair or the session key",
                 "[LedgerAdmin][testKeygenKeepsKeys]")
{
    // the first run writes the keys
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runKeygen(keyDirectory, serverKeyName) == 0);
    const KeyStore::KeyStore keyStore(keyDirectory);
    std::string firstPublicKey;
    REQUIRE(keyStore.loadPublicKey(serverKeyName, firstPublicKey)
            == CurveKeys::KeyStatusType::VALID);
    std::vector<uint8_t> firstSessionKey;
    REQUIRE(LedgerAccess::readSessionKey(LedgerAccess::getSessionKeyPath(keyDirectory),
                                         firstSessionKey));

    // the same name again is refused and changes nothing
    REQUIRE(ledgerAdmin.runKeygen(keyDirectory, serverKeyName) == 1);
    std::string secondPublicKey;
    REQUIRE(keyStore.loadPublicKey(serverKeyName, secondPublicKey)
            == CurveKeys::KeyStatusType::VALID);
    REQUIRE(secondPublicKey == firstPublicKey);
    REQUIRE(getLineHolding(ledgerAdmin, "keygen refused"));

    // another name gets its own pair and the session key stays
    REQUIRE(ledgerAdmin.runKeygen(keyDirectory, aliceKeyName) == 0);
    std::string alicePublicKey;
    REQUIRE(keyStore.loadPublicKey(aliceKeyName, alicePublicKey) == CurveKeys::KeyStatusType::VALID);
    REQUIRE_FALSE(alicePublicKey == firstPublicKey);
    std::vector<uint8_t> secondSessionKey;
    REQUIRE(LedgerAccess::readSessionKey(LedgerAccess::getSessionKeyPath(keyDirectory),
                                         secondSessionKey));
    const bool sameSessionKey = secondSessionKey == firstSessionKey; // raw bytes break the reporter
    REQUIRE(sameSessionKey);
    REQUIRE(getLineHolding(ledgerAdmin, "session key kept"));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Keygen refuses a bad name and a directory that does not exist",
                 "[LedgerAdmin][testKeygenRefusals]")
{
    // a name with a path separator is refused
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runKeygen(keyDirectory, "../escape") == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "keygen refused"));
    REQUIRE(ledgerAdmin.runKeygen(keyDirectory, "") == 1);

    // a directory that does not exist is named in the failure
    REQUIRE(ledgerAdmin.runKeygen("netcom_test_no_such_directory", serverKeyName) == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "must exist"));
    REQUIRE_FALSE(getFileExisting(LedgerAccess::getSessionKeyPath(keyDirectory)));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Add-client-key copies the public key and allows it with a role",
                 "[LedgerAdmin][testAddClientKey]")
{
    // a client key pair exists, only its public file is given to the admin
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runKeygen(keyDirectory, aliceKeyName) == 0);
    const KeyStore::KeyStore keyStore(keyDirectory);
    std::string alicePublicKey;
    REQUIRE(keyStore.loadPublicKey(aliceKeyName, alicePublicKey) == CurveKeys::KeyStatusType::VALID);
    writeLine(aliceKeyPath, alicePublicKey);
    REQUIRE(std::remove(keyStore.getPublicKeyPath(aliceKeyName).c_str()) == 0);

    // the key file of the name is written and the allow-list gets the line
    REQUIRE(ledgerAdmin.runAddClientKey(keyDirectory,
                                        aliceKeyName,
                                        aliceKeyPath,
                                        LedgerDefinitions::LedgerRoleType::CLIENT)
            == 0);
    std::string copiedKey;
    REQUIRE(keyStore.loadPublicKey(aliceKeyName, copiedKey) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(copiedKey == alicePublicKey);
    std::vector<LedgerAccess::AccessEntry> accessEntries;
    REQUIRE(
        LedgerAccess::readAccessList(LedgerAccess::getAccessListPath(keyDirectory), accessEntries));
    REQUIRE(accessEntries.size() == static_cast<size_t>(1));
    REQUIRE(accessEntries.at(0).keyName == aliceKeyName);
    REQUIRE(accessEntries.at(0).ledgerRoleType == LedgerDefinitions::LedgerRoleType::CLIENT);
    REQUIRE(getLineHolding(ledgerAdmin, "key allowed"));

    // the same key again with the same role changes nothing
    REQUIRE(ledgerAdmin.runAddClientKey(keyDirectory,
                                        aliceKeyName,
                                        aliceKeyPath,
                                        LedgerDefinitions::LedgerRoleType::CLIENT)
            == 0);
    REQUIRE(getLineHolding(ledgerAdmin, "key allowed already"));
    REQUIRE(
        LedgerAccess::readAccessList(LedgerAccess::getAccessListPath(keyDirectory), accessEntries));
    REQUIRE(accessEntries.size() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Add-client-key refuses a wrong key, a wrong role and a name taken by another key",
                 "[LedgerAdmin][testAddClientKeyRefusals]")
{
    // a file without a key is refused and nothing is written
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    writeLine(aliceKeyPath, "this is not a key");
    REQUIRE(ledgerAdmin.runAddClientKey(keyDirectory,
                                        aliceKeyName,
                                        aliceKeyPath,
                                        LedgerDefinitions::LedgerRoleType::CLIENT)
            == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "holds no valid public key"));
    REQUIRE_FALSE(getFileExisting(LedgerAccess::getAccessListPath(keyDirectory)));

    // a file that does not exist is refused
    REQUIRE(ledgerAdmin.runAddClientKey(keyDirectory,
                                        aliceKeyName,
                                        TEXT_NETCOM_TEST_ADMIN_NO_SUCH_FILE_KEY,
                                        LedgerDefinitions::LedgerRoleType::CLIENT)
            == 1);

    // an unknown role and a name that leaves the directory are refused
    REQUIRE(ledgerAdmin.runKeygen(keyDirectory, aliceKeyName) == 0);
    const KeyStore::KeyStore keyStore(keyDirectory);
    std::string alicePublicKey;
    REQUIRE(keyStore.loadPublicKey(aliceKeyName, alicePublicKey) == CurveKeys::KeyStatusType::VALID);
    writeLine(aliceKeyPath, alicePublicKey);
    REQUIRE(ledgerAdmin.runAddClientKey(keyDirectory,
                                        aliceKeyName,
                                        aliceKeyPath,
                                        LedgerDefinitions::LedgerRoleType::UNKNOWN)
            == 1);
    REQUIRE(ledgerAdmin.runAddClientKey(keyDirectory,
                                        "../escape",
                                        aliceKeyPath,
                                        LedgerDefinitions::LedgerRoleType::CLIENT)
            == 1);

    // a name that holds another key is refused, the key file stays
    REQUIRE(ledgerAdmin.runKeygen(keyDirectory, serverKeyName) == 0);
    std::string serverPublicKey;
    REQUIRE(keyStore.loadPublicKey(serverKeyName, serverPublicKey)
            == CurveKeys::KeyStatusType::VALID);
    writeLine(aliceKeyPath, serverPublicKey);
    REQUIRE(ledgerAdmin.runAddClientKey(keyDirectory,
                                        aliceKeyName,
                                        aliceKeyPath,
                                        LedgerDefinitions::LedgerRoleType::CLIENT)
            == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "holds another public key already"));
    std::string keptKey;
    REQUIRE(keyStore.loadPublicKey(aliceKeyName, keptKey) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(keptKey == alicePublicKey);

    // a key file of the name that holds no valid key is never written over
    const std::string damagedKeyName = TEXT_NETCOM_TEST_ADMIN_DAMAGED;
    writeLine(keyStore.getPublicKeyPath(damagedKeyName), "this is not a key");
    REQUIRE(ledgerAdmin.runAddClientKey(keyDirectory,
                                        damagedKeyName,
                                        aliceKeyPath,
                                        LedgerDefinitions::LedgerRoleType::CLIENT)
            == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "exists and holds no valid key"));
    std::string damagedKey;
    REQUIRE_FALSE(keyStore.loadPublicKey(damagedKeyName, damagedKey)
                  == CurveKeys::KeyStatusType::VALID);
    REQUIRE(std::remove(keyStore.getPublicKeyPath(damagedKeyName).c_str()) == 0);

    // a name that is allowed with a role is refused for another role
    writeLine(aliceKeyPath, alicePublicKey);
    REQUIRE(ledgerAdmin.runAddClientKey(keyDirectory,
                                        aliceKeyName,
                                        aliceKeyPath,
                                        LedgerDefinitions::LedgerRoleType::AUDITOR)
            == 0);
    REQUIRE(ledgerAdmin.runAddClientKey(keyDirectory,
                                        aliceKeyName,
                                        aliceKeyPath,
                                        LedgerDefinitions::LedgerRoleType::CLEARING)
            == 1);
    std::vector<LedgerAccess::AccessEntry> accessEntries;
    REQUIRE(
        LedgerAccess::readAccessList(LedgerAccess::getAccessListPath(keyDirectory), accessEntries));
    REQUIRE(accessEntries.size() == static_cast<size_t>(1));
    REQUIRE(accessEntries.at(0).ledgerRoleType == LedgerDefinitions::LedgerRoleType::AUDITOR);
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Revoke removes a name from the allow-list and keeps the others",
                 "[LedgerAdmin][testRevoke]")
{
    // two keys are allowed
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    const KeyStore::KeyStore keyStore(keyDirectory);
    REQUIRE(ledgerAdmin.runKeygen(keyDirectory, aliceKeyName) == 0);
    REQUIRE(ledgerAdmin.runKeygen(keyDirectory, serverKeyName) == 0);
    std::string alicePublicKey;
    REQUIRE(keyStore.loadPublicKey(aliceKeyName, alicePublicKey) == CurveKeys::KeyStatusType::VALID);
    writeLine(aliceKeyPath, alicePublicKey);
    REQUIRE(ledgerAdmin.runAddClientKey(keyDirectory,
                                        aliceKeyName,
                                        aliceKeyPath,
                                        LedgerDefinitions::LedgerRoleType::CLIENT)
            == 0);
    std::string serverPublicKey;
    REQUIRE(keyStore.loadPublicKey(serverKeyName, serverPublicKey)
            == CurveKeys::KeyStatusType::VALID);
    writeLine(aliceKeyPath, serverPublicKey);
    REQUIRE(ledgerAdmin.runAddClientKey(keyDirectory,
                                        serverKeyName,
                                        aliceKeyPath,
                                        LedgerDefinitions::LedgerRoleType::AUDITOR)
            == 0);

    // the revoked name is gone, the other one stays
    REQUIRE(ledgerAdmin.runRevoke(keyDirectory, aliceKeyName) == 0);
    std::vector<LedgerAccess::AccessEntry> accessEntries;
    REQUIRE(
        LedgerAccess::readAccessList(LedgerAccess::getAccessListPath(keyDirectory), accessEntries));
    REQUIRE(accessEntries.size() == static_cast<size_t>(1));
    REQUIRE(accessEntries.at(0).keyName == serverKeyName);
    REQUIRE(getLineHolding(ledgerAdmin, "from their next start"));

    // a name that is not on the list is refused
    REQUIRE(ledgerAdmin.runRevoke(keyDirectory, aliceKeyName) == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "revoke refused"));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Add-user stores the hash of the password and prints neither",
                 "[LedgerAdmin][testAddUser]")
{
    // the user is stored in a new database of the first shard
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    const std::string password = "correct horse battery";
    REQUIRE(ledgerAdmin.runAddUser(databasePath, "alice", password) == 0);
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            TEXT_SHARD_0,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    std::string passwordHash;
    REQUIRE(database.getPasswordHash("alice", passwordHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // the stored text is a hash that accepts the password and no other
    REQUIRE_FALSE(passwordHash == password);
    REQUIRE(Crypto::getPasswordValid(passwordHash, password));
    REQUIRE_FALSE(Crypto::getPasswordValid(passwordHash, "wrong horse battery"));

    // the lines hold neither the password nor its hash
    REQUIRE(getLineHolding(ledgerAdmin, "user stored: alice"));
    REQUIRE_FALSE(getLineHolding(ledgerAdmin, password));
    REQUIRE_FALSE(getLineHolding(ledgerAdmin, passwordHash));

    // a second password replaces the hash of the user
    REQUIRE(ledgerAdmin.runAddUser(databasePath, "alice", "another password") == 0);
    std::string newHash;
    REQUIRE(database.getPasswordHash("alice", newHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(Crypto::getPasswordValid(newHash, "another password"));
    REQUIRE_FALSE(Crypto::getPasswordValid(newHash, password));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Add-user refuses a short password, a long password and a bad user name",
                 "[LedgerAdmin][testAddUserRefusals]")
{
    // the limits of the settings decide
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    const std::string shortPassword(LedgerSettings::MINIMUM_PASSWORD_LENGTH - 1, 'a');
    const std::string minimumPassword(LedgerSettings::MINIMUM_PASSWORD_LENGTH, 'a');
    const std::string maximumPassword(LedgerSettings::MAXIMUM_PASSWORD_LENGTH, 'b');
    const std::string longPassword(LedgerSettings::MAXIMUM_PASSWORD_LENGTH + 1, 'c');
    REQUIRE(ledgerAdmin.runAddUser(databasePath, "alice", shortPassword) == 1);
    REQUIRE(ledgerAdmin.runAddUser(databasePath, "alice", longPassword) == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "add-user refused: the password needs"));
    REQUIRE(ledgerAdmin.runAddUser(databasePath, "alice", minimumPassword) == 0);
    REQUIRE(ledgerAdmin.runAddUser(databasePath, "bob", maximumPassword) == 0);

    // a user name that is empty, too long or holds a space is refused
    REQUIRE(ledgerAdmin.runAddUser(databasePath, "", minimumPassword) == 1);
    REQUIRE(ledgerAdmin.runAddUser(databasePath,
                                   std::string(LedgerSettings::MAXIMUM_USER_NAME_LENGTH + 1, 'u'),
                                   minimumPassword)
            == 1);
    REQUIRE(ledgerAdmin.runAddUser(databasePath, "al ice", minimumPassword) == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "add-user refused: the user name"));

    // a database in a directory that does not exist can not be opened
    REQUIRE(
        ledgerAdmin.runAddUser("netcom_test_no_such_directory/ledger.db", "carol", minimumPassword)
        == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "can not be opened"));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Verify-audit counts the records of a database and of its store",
                 "[LedgerAdmin][testVerifyAudit]")
{
    // a shard with 2 openings and 5 transfers has 7 records
    fillShard(databasePath, "shard-0", 1, 5);
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runVerifyAudit(databasePath, std::string()) == 0);
    REQUIRE(ledgerAdmin.getOutputLines().back() == "chain valid: 7 records");

    // the store of the auditor holds the same chain
    writeStore(journalPath, getRecords(databasePath, "shard-0", 1));
    REQUIRE(ledgerAdmin.runVerifyAudit(std::string(), journalPath) == 0);
    REQUIRE(ledgerAdmin.getOutputLines().back() == "chain valid: 7 records");

    // a shard with the two openings only has a valid chain of 2 records
    fillShard(secondDatabasePath, "shard-1", 1, 0);
    REQUIRE(ledgerAdmin.runVerifyAudit(secondDatabasePath, std::string()) == 0);
    REQUIRE(ledgerAdmin.getOutputLines().back() == "chain valid: 2 records");
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Verify-audit finds a changed record, a dropped record and a swapped order",
                 "[LedgerAdmin][testVerifyAuditBroken]")
{
    // the chain of the shard is the reference
    fillShard(databasePath, "shard-0", 1, 8);
    const std::vector<LedgerMessages::AuditRecord> auditRecords = getRecords(databasePath,
                                                                             TEXT_SHARD_0,
                                                                             1);
    REQUIRE(auditRecords.size() == static_cast<size_t>(10));
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);

    // one changed byte in record 4 breaks the chain at record 4
    std::vector<LedgerMessages::AuditRecord> changedRecords = auditRecords;
    changedRecords.at(3) = getTamperedRecord(auditRecords.at(3));
    writeStore(journalPath, changedRecords);
    REQUIRE(ledgerAdmin.runVerifyAudit(std::string(), journalPath) == 1);
    REQUIRE(ledgerAdmin.getOutputLines().back() == "chain broken at record 4");
    REQUIRE(std::remove(journalPath.c_str()) == 0);

    // a dropped record 5 leaves a gap that the chain finds at record 5
    std::vector<LedgerMessages::AuditRecord> droppedRecords = auditRecords;
    droppedRecords.erase(droppedRecords.begin() + 4);
    writeStore(journalPath, droppedRecords);
    REQUIRE(ledgerAdmin.runVerifyAudit(std::string(), journalPath) == 1);
    REQUIRE(ledgerAdmin.getOutputLines().back() == "chain broken at record 5");
    REQUIRE(std::remove(journalPath.c_str()) == 0);

    // two swapped records are found where the first of them stands
    std::vector<LedgerMessages::AuditRecord> swappedRecords = auditRecords;
    std::swap(swappedRecords.at(5), swappedRecords.at(6));
    writeStore(journalPath, swappedRecords);
    REQUIRE(ledgerAdmin.runVerifyAudit(std::string(), journalPath) == 1);
    REQUIRE(ledgerAdmin.getOutputLines().back() == "chain broken at record 6");
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Verify-audit fails for a database or a store that does not exist",
                 "[LedgerAdmin][testVerifyAuditMissing]")
{
    // nothing is created for a missing database
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runVerifyAudit(databasePath, std::string()) == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "can not be opened"));
    REQUIRE_FALSE(getFileExisting(databasePath));

    // a missing store fails, a file that is no database fails too
    REQUIRE(ledgerAdmin.runVerifyAudit(std::string(), journalPath) == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "can not be read"));
    writeLine(databasePath, "this is not a database");
    REQUIRE(ledgerAdmin.runVerifyAudit(databasePath, std::string()) == 1);
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Backup copies a database and verifies the copy",
                 "[LedgerAdmin][testBackup]")
{
    // the backup holds the records of the source
    fillShard(databasePath, "shard-0", 1, 5);
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runBackup(databasePath, backupPath) == 0);
    REQUIRE(getLineHolding(ledgerAdmin, "backup written"));
    REQUIRE(ledgerAdmin.getOutputLines().back() == "chain valid: 7 records");
    uint64_t headSequence = 0;
    std::vector<uint8_t> headHash;
    getHead(backupPath, "shard-0", headSequence, headHash);
    REQUIRE(headSequence == static_cast<uint64_t>(7));
    REQUIRE(getBalance(backupPath, "shard-0", "bob") == 50);

    // the backup file is never overwritten
    REQUIRE(ledgerAdmin.runBackup(databasePath, backupPath) == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "backup refused"));

    // a source that does not exist fails and leaves no file
    REQUIRE(ledgerAdmin.runBackup(secondDatabasePath, restorePath) == 1);
    REQUIRE_FALSE(getFileExisting(restorePath));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Backup takes the committed state while another connection keeps writing",
                 "[LedgerAdmin][testBackupWhileWriting]")
{
    // a writer connection stays open while the backup runs and writes after it
    fillShard(databasePath, "shard-0", 1, 3);
    LedgerDatabase::LedgerDatabase writer(databasePath,
                                          TEXT_SHARD_0,
                                          LedgerDefinitions::SynchronousType::NORMAL,
                                          0);
    REQUIRE(writer.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runBackup(databasePath, backupPath) == 0);
    REQUIRE(post(
                writer,
                std::vector<std::string>({"alice", "bob"}),
                [](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                    return accountBook.transfer("alice", "bob", Money::Money(10, "EUR"), bookEntry);
                },
                100)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // the backup has the records up to the moment of the copy, the writer one more
    uint64_t backupHead = 0;
    uint64_t sourceHead = 0;
    std::vector<uint8_t> headHash;
    getHead(backupPath, "shard-0", backupHead, headHash);
    getHead(databasePath, "shard-0", sourceHead, headHash);
    REQUIRE(backupHead == static_cast<uint64_t>(5));
    REQUIRE(sourceHead == static_cast<uint64_t>(6));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Restore replays only the records after the head of the backup",
                 "[LedgerAdmin][testRestoreReplay]")
{
    // the backup is taken after 4 records, the shard goes on to 12
    fillShard(databasePath, "shard-0", 1, 2);
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runBackup(databasePath, backupPath) == 0);
    fillShard(databasePath, "shard-0", 5, 8);

    // the store of the auditor has every record from the first one, also the ones at the head of the backup
    writeStore(journalPath, getRecords(databasePath, "shard-0", 1));
    REQUIRE(ledgerAdmin.runRestore(backupPath, restorePath, journalPath) == 0);
    REQUIRE(getLineHolding(ledgerAdmin, "records replayed: 8"));
    REQUIRE(getLineHolding(ledgerAdmin, "chain valid: 12 records"));
    REQUIRE(getLineHolding(ledgerAdmin, "money conserved: yes"));

    // the restored file equals the source in its head and its balances
    uint64_t sourceHead = 0;
    uint64_t restoredHead = 0;
    std::vector<uint8_t> sourceHash;
    std::vector<uint8_t> restoredHash;
    getHead(databasePath, "shard-0", sourceHead, sourceHash);
    getHead(restorePath, "shard-0", restoredHead, restoredHash);
    REQUIRE(restoredHead == sourceHead);
    const bool sameHash = restoredHash == sourceHash; // raw bytes break the reporter
    REQUIRE(sameHash);
    REQUIRE(getBalance(restorePath, "shard-0", "alice")
            == getBalance(databasePath, "shard-0", "alice"));
    REQUIRE(getBalance(restorePath, "shard-0", "bob") == 100);
    REQUIRE(getRecords(restorePath, "shard-0", 1).size() == static_cast<size_t>(12));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Restore without a store restores the backup as it is",
                 "[LedgerAdmin][testRestoreWithoutReplay]")
{
    // the backup is restored and checked
    fillShard(databasePath, "shard-0", 1, 3);
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runBackup(databasePath, backupPath) == 0);
    REQUIRE(ledgerAdmin.runRestore(backupPath, restorePath, std::string()) == 0);
    REQUIRE(getLineHolding(ledgerAdmin, "records replayed: 0"));
    REQUIRE(getLineHolding(ledgerAdmin, "chain valid: 5 records"));

    // a store that holds nothing after the head replays nothing
    removeDatabase(restorePath);
    writeStore(journalPath, getRecords(databasePath, "shard-0", 1));
    LedgerAdmin::LedgerAdmin replayAdmin(mockClock);
    REQUIRE(replayAdmin.runRestore(backupPath, restorePath, journalPath) == 0);
    REQUIRE(getLineHolding(replayAdmin, "records replayed: 0"));
    REQUIRE(getLineHolding(replayAdmin, "chain valid: 5 records"));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "A copy of the head in the store is skipped, an older copy breaks the chain",
                 "[LedgerAdmin][testStoreHeadCopy]")
{
    // the store of a follower holds record 5 twice after a failed write, the backup ends at 4
    fillShard(databasePath, "shard-0", 1, 2);
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runBackup(databasePath, backupPath) == 0);
    fillShard(databasePath, "shard-0", 5, 4);
    const std::vector<LedgerMessages::AuditRecord> auditRecords = getRecords(databasePath,
                                                                             TEXT_SHARD_0,
                                                                             1);
    REQUIRE(auditRecords.size() == static_cast<size_t>(8));
    std::vector<LedgerMessages::AuditRecord> copiedRecords = auditRecords;
    copiedRecords.insert(copiedRecords.begin() + 5, auditRecords.at(4));
    writeStore(journalPath, copiedRecords);

    // the verify counts every record once and the restore replays every record once
    LedgerAdmin::LedgerAdmin verifyAdmin(mockClock);
    REQUIRE(verifyAdmin.runVerifyAudit(std::string(), journalPath) == 0);
    REQUIRE(verifyAdmin.getOutputLines().back() == "chain valid: 8 records");
    LedgerAdmin::LedgerAdmin restoreAdmin(mockClock);
    REQUIRE(restoreAdmin.runRestore(backupPath, restorePath, journalPath) == 0);
    REQUIRE(getLineHolding(restoreAdmin, "records replayed: 4"));
    REQUIRE(getLineHolding(restoreAdmin, "chain valid: 8 records"));
    REQUIRE(getBalance(restorePath, "shard-0", "bob") == getBalance(databasePath, "shard-0", "bob"));
    REQUIRE(std::remove(journalPath.c_str()) == 0);

    // a record older than the head after it is no copy of a failed write, the chain breaks there
    std::vector<LedgerMessages::AuditRecord> olderRecords = auditRecords;
    olderRecords.push_back(auditRecords.at(2));
    writeStore(journalPath, olderRecords);
    LedgerAdmin::LedgerAdmin olderAdmin(mockClock);
    REQUIRE(olderAdmin.runVerifyAudit(std::string(), journalPath) == 1);
    REQUIRE(olderAdmin.getOutputLines().back() == "chain broken at record 3");
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Restore stops at a gap or a changed record and leaves no file",
                 "[LedgerAdmin][testRestoreBroken]")
{
    // the backup holds 4 records, the store goes up to 10
    fillShard(databasePath, "shard-0", 1, 2);
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runBackup(databasePath, backupPath) == 0);
    fillShard(databasePath, "shard-0", 5, 6);
    const std::vector<LedgerMessages::AuditRecord> auditRecords = getRecords(databasePath,
                                                                             TEXT_SHARD_0,
                                                                             1);

    // a store without record 7 replays 5 and 6 and breaks at 7
    std::vector<LedgerMessages::AuditRecord> droppedRecords = auditRecords;
    droppedRecords.erase(droppedRecords.begin() + 6);
    writeStore(journalPath, droppedRecords);
    REQUIRE(ledgerAdmin.runRestore(backupPath, restorePath, journalPath) == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "records replayed: 2"));
    REQUIRE(ledgerAdmin.getOutputLines().back() == "chain broken at record 7");
    REQUIRE_FALSE(getFileExisting(restorePath));
    REQUIRE(std::remove(journalPath.c_str()) == 0);

    // a changed record 6 is refused the same way
    std::vector<LedgerMessages::AuditRecord> changedRecords = auditRecords;
    changedRecords.at(5) = getTamperedRecord(auditRecords.at(5));
    writeStore(journalPath, changedRecords);
    REQUIRE(ledgerAdmin.runRestore(backupPath, restorePath, journalPath) == 1);
    REQUIRE(ledgerAdmin.getOutputLines().back() == "chain broken at record 6");
    REQUIRE_FALSE(getFileExisting(restorePath));
    REQUIRE(std::remove(journalPath.c_str()) == 0);

    // a store that disagrees with the backup at its head is refused
    std::vector<LedgerMessages::AuditRecord> otherRecords = auditRecords;
    std::vector<uint8_t> otherHash = auditRecords.at(3).getRecordHash();
    otherHash.at(0) = static_cast<uint8_t>(otherHash.at(0) ^ 0x01);
    otherRecords.at(3) = LedgerMessages::AuditRecord(auditRecords.at(3).getEntryBytes(), otherHash);
    writeStore(journalPath, otherRecords);
    REQUIRE(ledgerAdmin.runRestore(backupPath, restorePath, journalPath) == 1);
    REQUIRE(ledgerAdmin.getOutputLines().back() == "chain broken at record 4");
    REQUIRE_FALSE(getFileExisting(restorePath));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Restore refuses an existing target, a missing backup and a missing store",
                 "[LedgerAdmin][testRestoreRefusals]")
{
    // a backup exists
    fillShard(databasePath, "shard-0", 1, 1);
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runBackup(databasePath, backupPath) == 0);

    // the target is never an existing file
    REQUIRE(ledgerAdmin.runRestore(backupPath, databasePath, std::string()) == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "restore refused"));
    REQUIRE(getBalance(databasePath, "shard-0", "bob") == 10);

    // a backup that does not exist fails
    REQUIRE(ledgerAdmin.runRestore(restorePath, secondDatabasePath, std::string()) == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "does not exist"));

    // a store that does not exist fails and leaves no restored file
    REQUIRE(ledgerAdmin.runRestore(backupPath, restorePath, journalPath) == 1);
    REQUIRE_FALSE(getFileExisting(restorePath));

    // a file that is no database is refused and removed
    writeLine(aliceKeyPath, "this is not a database");
    REQUIRE(ledgerAdmin.runRestore(aliceKeyPath, restorePath, std::string()) == 1);
    REQUIRE_FALSE(getFileExisting(restorePath));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Restore replays holds, settlements and credits of the clearing saga",
                 "[LedgerAdmin][testRestoreSagaEntries]")
{
    // the shard has an account with a hold that the backup holds, the settlement follows in the store
    fillShard(databasePath, "shard-0", 1, 1);
    const std::vector<uint8_t> holdKey(LedgerDefinitions::HOLD_KEY_SIZE, 0x42);
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            TEXT_SHARD_0,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(
        post(
            database,
            std::vector<std::string>({"alice"}),
            [&holdKey](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                return accountBook.hold(holdKey, "alice", Money::Money(500, "EUR"), bookEntry);
            },
            50)
        == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runBackup(databasePath, backupPath) == 0);
    REQUIRE(
        post(
            database,
            std::vector<std::string>({"alice"}),
            [&holdKey](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                return accountBook.settle(holdKey, bookEntry);
            },
            51,
            holdKey)
        == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    const std::vector<uint8_t> creditKey(LedgerDefinitions::HOLD_KEY_SIZE, 0x43);
    REQUIRE(
        post(
            database,
            std::vector<std::string>({"bob"}),
            [&creditKey](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                return accountBook.credit(creditKey, "bob", Money::Money(70, "EUR"), bookEntry);
            },
            52)
        == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // the replay of the settlement ends the hold of the backup and the credit moves the clearing account
    writeStore(journalPath, getRecords(databasePath, "shard-0", 1));
    REQUIRE(ledgerAdmin.runRestore(backupPath, restorePath, journalPath) == 0);
    REQUIRE(getLineHolding(ledgerAdmin, "records replayed: 2"));
    REQUIRE(getBalance(restorePath, "shard-0", "alice")
            == getBalance(databasePath, "shard-0", "alice"));
    REQUIRE(getBalance(restorePath, "shard-0", "bob") == getBalance(databasePath, "shard-0", "bob"));
    REQUIRE(getBalance(restorePath, "shard-0", AccountBook::getClearingAccountName("EUR"))
            == getBalance(databasePath, "shard-0", AccountBook::getClearingAccountName("EUR")));
    LedgerDatabase::LedgerDatabase restored(restorePath,
                                            TEXT_SHARD_0,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(restored.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    uint64_t openHoldCount = 1;
    REQUIRE(restored.getOpenHoldCount(openHoldCount)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(openHoldCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Check prints the four invariant lines of conserved shards",
                 "[LedgerAdmin][testCheck]")
{
    // two shards with their own money
    fillShard(databasePath, "shard-0", 1, 4);
    fillShard(secondDatabasePath, "shard-1", 1, 2);
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runCheck(std::vector<std::string>({databasePath, secondDatabasePath}),
                                 std::string())
            == 0);

    // exactly four lines, in the order of the document
    const std::vector<std::string> &lines = ledgerAdmin.getOutputLines();
    REQUIRE(lines.size() == static_cast<size_t>(4));
    REQUIRE(lines.at(0).find("invariant,ledger,money conserved,ok,") == static_cast<size_t>(0));
    REQUIRE(lines.at(1).find("invariant,ledger,no transfer applied twice,ok,")
            == static_cast<size_t>(0));
    REQUIRE(lines.at(2).find("invariant,ledger,audit chain valid,ok,") == static_cast<size_t>(0));
    REQUIRE(lines.at(3).find("invariant,ledger,no saga left open,ok,") == static_cast<size_t>(0));
    REQUIRE_FALSE(lines.at(0).find("2 shards") == std::string::npos);
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Check reads the saga log and reports an open saga",
                 "[LedgerAdmin][testCheckSagaLog]")
{
    // a saga that started and went on, and one that ended
    fillShard(databasePath, "shard-0", 1, 1);
    ClearingSaga::SagaRecord sagaRecord;
    sagaRecord.sagaId = 1;
    sagaRecord.holdKey = std::vector<uint8_t>(LedgerDefinitions::HOLD_KEY_SIZE, 0x11);
    sagaRecord.requestKey = std::vector<uint8_t>(LedgerDefinitions::REQUEST_KEY_SIZE, 0x22);
    sagaRecord.fingerprint = std::vector<uint8_t>(LedgerDefinitions::HASH_SIZE, 0x33);
    sagaRecord.scope = "alice-key";
    sagaRecord.fromAccountName = "alice";
    sagaRecord.toAccountName = "bob";
    sagaRecord.toShardIndex = 1;
    sagaRecord.amount = Money::Money(100, "EUR");
    sagaRecord.balance = Money::Money(0, "EUR");
    MessageJournal::MessageJournal sagaLog(sagaLogPath, true);
    REQUIRE(sagaLog.open());
    const uint16_t sagaRecordType = LedgerDefinitions::fromLedgerRecordType(
        LedgerDefinitions::LedgerRecordType::SAGA_STATE);
    sagaRecord.sagaStateType = ClearingSaga::SagaStateType::STARTED;
    REQUIRE(sagaLog.append(sagaRecordType, 1000ms, ClearingSaga::getSagaRecordBytes(sagaRecord)));
    sagaRecord.sagaStateType = ClearingSaga::SagaStateType::HELD;
    REQUIRE(sagaLog.append(sagaRecordType, 1001ms, ClearingSaga::getSagaRecordBytes(sagaRecord)));
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);

    // the last state of the saga is not an end, so a saga is open
    REQUIRE(ledgerAdmin.runCheck(std::vector<std::string>({databasePath}), sagaLogPath) == 1);
    REQUIRE(ledgerAdmin.getOutputLines().at(3).find("invariant,ledger,no saga left open,FAILED,")
            == static_cast<size_t>(0));
    REQUIRE_FALSE(ledgerAdmin.getOutputLines().at(3).find("1 open sagas") == std::string::npos);

    // the saga ends and the check passes, every end state counts
    const std::vector<ClearingSaga::SagaStateType> endStates({ClearingSaga::SagaStateType::SETTLED,
                                                              ClearingSaga::SagaStateType::REVERSED,
                                                              ClearingSaga::SagaStateType::FAILED});
    std::for_each(endStates.cbegin(),
                  endStates.cend(),
                  [&sagaRecord, &sagaLog, sagaRecordType, this](
                      const ClearingSaga::SagaStateType sagaStateType) {
                      sagaRecord.sagaStateType = sagaStateType;
                      REQUIRE(sagaLog.append(sagaRecordType,
                                             1002ms,
                                             ClearingSaga::getSagaRecordBytes(sagaRecord)));
                      LedgerAdmin::LedgerAdmin endedAdmin(mockClock);
                      REQUIRE(
                          endedAdmin.runCheck(std::vector<std::string>({databasePath}), sagaLogPath)
                          == 0);
                      REQUIRE(endedAdmin.getOutputLines().at(3).find("0 open sagas")
                              != std::string::npos);

                      // a later state of the same saga would open it again
                      sagaRecord.sagaStateType = ClearingSaga::SagaStateType::REVERSING;
                      REQUIRE(sagaLog.append(sagaRecordType,
                                             1003ms,
                                             ClearingSaga::getSagaRecordBytes(sagaRecord)));
                      LedgerAdmin::LedgerAdmin reopenedAdmin(mockClock);
                      REQUIRE(reopenedAdmin.runCheck(std::vector<std::string>({databasePath}),
                                                     sagaLogPath)
                              == 1);
                  });
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Check reports an open hold as a saga left open",
                 "[LedgerAdmin][testCheckOpenHold]")
{
    // an account holds money for a transfer that never ended
    fillShard(databasePath, "shard-0", 1, 1);
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            TEXT_SHARD_0,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    const std::vector<uint8_t> holdKey(LedgerDefinitions::HOLD_KEY_SIZE, 0x42);
    REQUIRE(
        post(
            database,
            std::vector<std::string>({"alice"}),
            [&holdKey](AccountBook::AccountBook &accountBook, AccountBook::BookEntry &bookEntry) {
                return accountBook.hold(holdKey, "alice", Money::Money(500, "EUR"), bookEntry);
            },
            50)
        == LedgerDatabase::DatabaseStatusType::SUCCEEDED);

    // the hold alone fails the line, the other lines stay
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runCheck(std::vector<std::string>({databasePath}), std::string()) == 1);
    const std::vector<std::string> &lines = ledgerAdmin.getOutputLines();
    REQUIRE(lines.at(3).find("invariant,ledger,no saga left open,FAILED,")
            == static_cast<size_t>(0));
    REQUIRE_FALSE(lines.at(3).find("1 open holds") == std::string::npos);
    REQUIRE_FALSE(lines.at(2).find(",ok,") == std::string::npos);
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Check fails every line for a database that does not open or for no database",
                 "[LedgerAdmin][testCheckMissingDatabase]")
{
    // a missing file fails all four lines
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runCheck(std::vector<std::string>({databasePath}), std::string()) == 1);
    const std::vector<std::string> &lines = ledgerAdmin.getOutputLines();
    REQUIRE(lines.size() == static_cast<size_t>(4));
    std::for_each(lines.cbegin(), lines.cend(), [](const std::string &line) {
        REQUIRE_FALSE(line.find(",FAILED,") == std::string::npos);
    });
    REQUIRE_FALSE(getFileExisting(databasePath));

    // an empty list of databases fails too
    LedgerAdmin::LedgerAdmin emptyAdmin(mockClock);
    REQUIRE(emptyAdmin.runCheck(std::vector<std::string>(), std::string()) == 1);
    REQUIRE(emptyAdmin.getOutputLines().size() == static_cast<size_t>(4));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Check finds a saga log that can not be read",
                 "[LedgerAdmin][testCheckBadSagaLog]")
{
    // a file of text without one intact record is no saga log
    fillShard(databasePath, "shard-0", 1, 1);
    writeLine(sagaLogPath, "this is not a journal");
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runCheck(std::vector<std::string>({databasePath}), sagaLogPath) == 1);
    const std::vector<std::string> &lines = ledgerAdmin.getOutputLines();
    REQUIRE(lines.size() == static_cast<size_t>(4));
    REQUIRE(lines.at(3).find("invariant,ledger,no saga left open,FAILED,")
            == static_cast<size_t>(0));
    REQUIRE_FALSE(lines.at(3).find("can not be read") == std::string::npos);
    REQUIRE(std::remove(sagaLogPath.c_str()) == 0);

    // a log whose last record was torn by a kill still reads, its intact records count
    ClearingSaga::SagaRecord sagaRecord;
    sagaRecord.sagaId = 1;
    sagaRecord.holdKey = std::vector<uint8_t>(LedgerDefinitions::HOLD_KEY_SIZE, 0x11);
    sagaRecord.requestKey = std::vector<uint8_t>(LedgerDefinitions::REQUEST_KEY_SIZE, 0x22);
    sagaRecord.fingerprint = std::vector<uint8_t>(LedgerDefinitions::HASH_SIZE, 0x33);
    sagaRecord.scope = "alice-key";
    sagaRecord.fromAccountName = "alice";
    sagaRecord.toAccountName = "bob";
    sagaRecord.toShardIndex = 1;
    sagaRecord.amount = Money::Money(100, "EUR");
    sagaRecord.balance = Money::Money(0, "EUR");
    sagaRecord.sagaStateType = ClearingSaga::SagaStateType::SETTLED;
    {
        MessageJournal::MessageJournal sagaLog(sagaLogPath, true);
        REQUIRE(sagaLog.open());
        REQUIRE(sagaLog.append(LedgerDefinitions::fromLedgerRecordType(
                                   LedgerDefinitions::LedgerRecordType::SAGA_STATE),
                               1000ms,
                               ClearingSaga::getSagaRecordBytes(sagaRecord)));
        sagaLog.close();
    }
    {
        std::ofstream stream(sagaLogPath, std::ios::out | std::ios::binary | std::ios::app);
        REQUIRE(stream.is_open());
        stream << "torn";
    }
    LedgerAdmin::LedgerAdmin tornAdmin(mockClock);
    REQUIRE(tornAdmin.runCheck(std::vector<std::string>({databasePath}), sagaLogPath) == 0);
    REQUIRE_FALSE(tornAdmin.getOutputLines().at(3).find("0 open sagas") == std::string::npos);
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "Check refuses a shard that the list names twice",
                 "[LedgerAdmin][testCheckRepeatedShard]")
{
    // a copy of a shard would count its money twice and hide a missing shard
    fillShard(databasePath, "shard-0", 1, 2);
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(ledgerAdmin.runBackup(databasePath, backupPath) == 0);
    LedgerAdmin::LedgerAdmin checkAdmin(mockClock);
    REQUIRE(checkAdmin.runCheck(std::vector<std::string>({databasePath, backupPath}), std::string())
            == 1);

    // all four lines fail and name the repeated shard
    const std::vector<std::string> &lines = checkAdmin.getOutputLines();
    REQUIRE(lines.size() == static_cast<size_t>(4));
    std::for_each(lines.cbegin(), lines.cend(), [](const std::string &line) {
        REQUIRE_FALSE(line.find(",FAILED,") == std::string::npos);
        REQUIRE_FALSE(line.find("repeats shard-0") == std::string::npos);
    });

    // a second shard in the first position of the list still opens
    fillShard(secondDatabasePath, "shard-1", 1, 1);
    LedgerAdmin::LedgerAdmin swappedAdmin(mockClock);
    REQUIRE(swappedAdmin.runCheck(std::vector<std::string>({secondDatabasePath, databasePath}),
                                  std::string())
            == 0);
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "The program commands run through the command line",
                 "[LedgerAdmin][testRunCommands]")
{
    // keygen writes into the directory of the option
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(runCommand(ledgerAdmin,
                       std::vector<std::string>(
                           {"keygen", "--directory", keyDirectory, "--name", serverKeyName}))
            == 0);
    const KeyStore::KeyStore keyStore(keyDirectory);
    std::string publicKey;
    REQUIRE(keyStore.loadPublicKey(serverKeyName, publicKey) == CurveKeys::KeyStatusType::VALID);

    // add-client-key and revoke take their names as arguments
    writeLine(aliceKeyPath, publicKey);
    REQUIRE(runCommand(ledgerAdmin,
                       std::vector<std::string>({"add-client-key",
                                                 "--directory",
                                                 keyDirectory,
                                                 "--role",
                                                 TEXT_AUDITOR,
                                                 aliceKeyName,
                                                 aliceKeyPath}))
            == 0);
    std::vector<LedgerAccess::AccessEntry> accessEntries;
    REQUIRE(
        LedgerAccess::readAccessList(LedgerAccess::getAccessListPath(keyDirectory), accessEntries));
    REQUIRE(accessEntries.size() == static_cast<size_t>(1));
    REQUIRE(accessEntries.at(0).ledgerRoleType == LedgerDefinitions::LedgerRoleType::AUDITOR);
    REQUIRE(
        runCommand(ledgerAdmin,
                   std::vector<std::string>({"revoke", "--directory", keyDirectory, aliceKeyName}))
        == 0);

    // add-user reads the password from its file and verify-audit reads the database
    writeLine(passwordPath, "a password of the file");
    REQUIRE(runCommand(ledgerAdmin,
                       std::vector<std::string>({"add-user",
                                                 "--database",
                                                 databasePath,
                                                 "--password-file",
                                                 passwordPath,
                                                 "alice"}))
            == 0);
    REQUIRE(runCommand(ledgerAdmin,
                       std::vector<std::string>({"verify-audit", "--database", databasePath}))
            == 0);
    REQUIRE(ledgerAdmin.getOutputLines().back() == "chain valid: 0 records");
    LedgerDatabase::LedgerDatabase database(databasePath,
                                            TEXT_SHARD_0,
                                            LedgerDefinitions::SynchronousType::NORMAL,
                                            0);
    REQUIRE(database.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    std::string passwordHash;
    REQUIRE(database.getPasswordHash("alice", passwordHash)
            == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
    REQUIRE(Crypto::getPasswordValid(passwordHash, "a password of the file"));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "The backup, restore and check commands run through the command line",
                 "[LedgerAdmin][testRunDatabaseCommands]")
{
    // a shard is backed up, restored with its store and checked
    fillShard(databasePath, "shard-0", 1, 3);
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(runCommand(ledgerAdmin,
                       std::vector<std::string>(
                           {"backup", "--database", databasePath, "--to", backupPath}))
            == 0);
    fillShard(databasePath, "shard-0", 6, 2);
    writeStore(journalPath, getRecords(databasePath, "shard-0", 1));
    REQUIRE(runCommand(
                ledgerAdmin,
                std::vector<std::string>(
                    {"restore", "--from", backupPath, "--to", restorePath, "--replay", journalPath}))
            == 0);
    REQUIRE(getLineHolding(ledgerAdmin, "records replayed: 2"));
    fillShard(secondDatabasePath, "shard-1", 1, 1);
    REQUIRE(runCommand(ledgerAdmin,
                       std::vector<std::string>(
                           {"check", "--database", restorePath + "," + secondDatabasePath}))
            == 0);
    REQUIRE(runCommand(ledgerAdmin,
                       std::vector<std::string>({"verify-audit", "--journal", journalPath}))
            == 0);
    REQUIRE(ledgerAdmin.getOutputLines().back() == "chain valid: 7 records");
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "A wrong command line is refused with the exit code 64",
                 "[LedgerAdmin][testRunMisuse]")
{
    // an unknown command is refused
    LedgerAdmin::LedgerAdmin ledgerAdmin(mockClock);
    REQUIRE(runCommand(ledgerAdmin, std::vector<std::string>({"explode"})) == 64);

    // a command with too many or too few arguments is refused
    REQUIRE(runCommand(ledgerAdmin, std::vector<std::string>({"keygen", "extra"})) == 64);
    REQUIRE(runCommand(ledgerAdmin, std::vector<std::string>({"revoke"})) == 64);
    REQUIRE(runCommand(ledgerAdmin, std::vector<std::string>({"add-client-key", "alice"})) == 64);
    REQUIRE(runCommand(ledgerAdmin, std::vector<std::string>({"add-user"})) == 64);

    // backup and restore need their files
    REQUIRE(runCommand(ledgerAdmin, std::vector<std::string>({"backup"})) == 64);
    REQUIRE(runCommand(ledgerAdmin, std::vector<std::string>({"restore", "--to", restorePath}))
            == 64);
    REQUIRE(runCommand(ledgerAdmin, std::vector<std::string>({"restore", "--from", backupPath}))
            == 64);

    // add-user with a password file that does not exist fails without a prompt
    REQUIRE(runCommand(ledgerAdmin,
                       std::vector<std::string>({"add-user",
                                                 "--password-file",
                                                 TEXT_NETCOM_TEST_ADMIN_NO_SUCH_PASSWORD,
                                                 "alice"}))
            == 1);
    REQUIRE(getLineHolding(ledgerAdmin, "the password can not be read"));
}

TEST_CASE_METHOD(TestLedgerAdmin,
                 "The command types and the option types convert to their words and back",
                 "[LedgerAdmin][testConverters]")
{
    // every command has its word
    const std::vector<LedgerAdmin::AdminCommandType> commands(
        {LedgerAdmin::AdminCommandType::KEYGEN,
         LedgerAdmin::AdminCommandType::ADD_CLIENT_KEY,
         LedgerAdmin::AdminCommandType::REVOKE,
         LedgerAdmin::AdminCommandType::ADD_USER,
         LedgerAdmin::AdminCommandType::VERIFY_AUDIT,
         LedgerAdmin::AdminCommandType::BACKUP,
         LedgerAdmin::AdminCommandType::RESTORE,
         LedgerAdmin::AdminCommandType::CHECK});
    std::for_each(commands.cbegin(),
                  commands.cend(),
                  [](const LedgerAdmin::AdminCommandType adminCommandType) {
                      REQUIRE(LedgerAdmin::toAdminCommandType(
                                  LedgerAdmin::fromAdminCommandType(adminCommandType))
                              == adminCommandType);
                  });
    REQUIRE(LedgerAdmin::fromAdminCommandType(LedgerAdmin::AdminCommandType::UNKNOWN).empty());
    REQUIRE(LedgerAdmin::toAdminCommandType("explode") == LedgerAdmin::AdminCommandType::UNKNOWN);

    // every option has its word
    const std::vector<LedgerAdmin::AdminOptionType> options(
        {LedgerAdmin::AdminOptionType::DIRECTORY,
         LedgerAdmin::AdminOptionType::NAME,
         LedgerAdmin::AdminOptionType::ROLE,
         LedgerAdmin::AdminOptionType::DATABASE,
         LedgerAdmin::AdminOptionType::PASSWORD_FILE,
         LedgerAdmin::AdminOptionType::TO,
         LedgerAdmin::AdminOptionType::FROM,
         LedgerAdmin::AdminOptionType::REPLAY,
         LedgerAdmin::AdminOptionType::JOURNAL});
    std::for_each(options.cbegin(),
                  options.cend(),
                  [](const LedgerAdmin::AdminOptionType adminOptionType) {
                      REQUIRE(LedgerAdmin::toAdminOptionType(
                                  LedgerAdmin::fromAdminOptionType(adminOptionType))
                              == adminOptionType);
                  });
    REQUIRE(LedgerAdmin::fromAdminOptionType(LedgerAdmin::AdminOptionType::UNKNOWN).empty());
    REQUIRE(LedgerAdmin::toAdminOptionType("--nothing") == LedgerAdmin::AdminOptionType::UNKNOWN);
}
