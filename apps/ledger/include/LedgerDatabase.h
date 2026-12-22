#ifndef NETCOM_LEDGER_DATABASE_H
#define NETCOM_LEDGER_DATABASE_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <sqlite3.h>

#include "../include/AccountBook.h"
#include "../include/LedgerDefinitions.h"
#include "../include/LedgerMessages.h"

namespace netcom::LedgerDatabase {

/*
 * Database status type.
 */
enum class DatabaseStatusType : uint8_t {
    UNKNOWN = 0,         // unknown database status
    SUCCEEDED = 1,       // statement or transaction succeeded
    NOT_FOUND = 2,       // row does not exist
    BUSY = 3,            // write lock stayed taken beyond the busy timeout
    FULL = 4,            // disk or page limit is full, SQLITE_FULL
    CONSTRAINT = 5,      // a unique, check or foreign key constraint refused the row
    CORRUPT = 6,         // file is not a database or is damaged
    SCHEMA_MISMATCH = 7, // schema version of the file is not the one of this build
    FAILED = 8,          // any other SQLite error, logged with its message
};

/*
 * Database status type to string.
 */
std::string_view fromDatabaseStatusType(DatabaseStatusType databaseStatusType);

/*
 * String to database status type.
 */
DatabaseStatusType toDatabaseStatusType(std::string_view databaseStatusType);

/*
 * Get the ledger status of a failed database call: BUSY, STORAGE_FULL or STORAGE_FAILED.
 */
[[nodiscard]] LedgerDefinitions::LedgerStatusType getLedgerStatusType(
    DatabaseStatusType databaseStatusType);

/*
 * Stored response of a request, the row of the idempotency table.
 */
struct IdempotencyRecord
{
    std::string scope;                 // ZAP user id of the client, or the insecure scope
    std::vector<uint8_t> requestKey;   // idempotency key of the request
    std::vector<uint8_t> fingerprint;  // BLAKE2b-256 of the message type and the request content
    uint16_t messageType = 0;          // message type of the stored response
    std::vector<uint8_t> responseBody; // MessagePack body of the stored response
    std::chrono::milliseconds wallTime
        = std::chrono::milliseconds::zero(); // wall time at which the response was stored
};

class LedgerDatabase final
{
public:
    /*
     * One SQLite connection to the database of a ledger shard (added in L060).
     * Its source is the only file that calls the sqlite3 API.
     * The file runs in WAL mode with foreign keys, the busy timeout of the settings and the synchronous mode given.
     * Tables: meta (schema version, shard, audit head), accounts, entries, postings, holds, idempotency, users, outbox.
     * Every statement is prepared once and every result code is checked and mapped to a DatabaseStatusType.
     * Writes run inside a transaction that the caller opens with BEGIN IMMEDIATE and commits or rolls back.
     * One object is used by one thread at a time; LedgerWorker keeps one per worker thread.
     * A maximum page count above zero limits the file through PRAGMA max_page_count, which the full-disk test uses.
     */
    explicit LedgerDatabase(const std::string &path,
                            const std::string &shardName,
                            LedgerDefinitions::SynchronousType synchronousType,
                            uint64_t maximumPageCount);
    ~LedgerDatabase();

    // delete copy constructor and copy assignment operator
    LedgerDatabase(const LedgerDatabase &) = delete;
    LedgerDatabase &operator=(const LedgerDatabase &) = delete;

    // delete move constructor and move assignment operator
    LedgerDatabase(LedgerDatabase &&) = delete;
    LedgerDatabase &operator=(LedgerDatabase &&) = delete;

public:
    /*
     * Open the file, create the schema of a new file and check the schema version and the shard of an old one.
     * A file of another shard or another schema version is refused with SCHEMA_MISMATCH.
     */
    [[nodiscard]] DatabaseStatusType open();

    /*
     * Finalize the prepared statements and close the connection, a transaction that is still open is rolled back.
     */
    void close();

    /*
     * Begin a write transaction with BEGIN IMMEDIATE, so the write lock is taken at once or BUSY comes back.
     */
    [[nodiscard]] DatabaseStatusType beginTransaction();

    /*
     * Commit the open transaction.
     */
    [[nodiscard]] DatabaseStatusType commitTransaction();

    /*
     * Roll the open transaction back, nothing of it stays.
     */
    void rollbackTransaction();

    /*
     * Load the named accounts that exist into the book, the missing ones are left out.
     */
    [[nodiscard]] DatabaseStatusType loadAccounts(const std::vector<std::string> &accountNames,
                                                  AccountBook::AccountBook &accountBook);

    /*
     * Load an open hold and its account into the book, NOT_FOUND for an unknown or ended hold.
     */
    [[nodiscard]] DatabaseStatusType loadHold(const std::vector<uint8_t> &holdKey,
                                              AccountBook::AccountBook &accountBook);

    /*
     * Store an entry that an operation of the book produced, inside the open transaction.
     * The touched accounts get their new balances, the postings their balance after, a hold starts or ends.
     * The sealed audit record of the entry goes into the outbox with the next sequence and the chained hash.
     * The pair of scope and request key is unique among the entries, a second entry of a request is CONSTRAINT.
     * The book must agree with the balances of the rows after the entry, else CONSTRAINT and nothing is stored.
     */
    [[nodiscard]] DatabaseStatusType storeEntry(const AccountBook::BookEntry &bookEntry,
                                                const AccountBook::AccountBook &accountBook,
                                                const std::string &scope,
                                                const std::vector<uint8_t> &requestKey,
                                                const std::string &ownerName,
                                                std::chrono::milliseconds wallTime,
                                                uint64_t &entryId);

    /*
     * Store an entry of a replayed audit record with its own entry id, sequence and record hash, for a restore.
     * The record must follow the audit head of the database, else CONSTRAINT.
     * The book that applied the entry must agree with the balances of the rows, else CONSTRAINT and nothing is stored.
     */
    [[nodiscard]] DatabaseStatusType storeAuditedEntry(const LedgerMessages::AuditEntry &auditEntry,
                                                       const LedgerMessages::AuditRecord &auditRecord,
                                                       const AccountBook::AccountBook &accountBook);

    /*
     * Get the id of the entry of a request, NOT_FOUND when the request posted no entry.
     * A restored database has the entries of replayed records without their stored responses.
     */
    [[nodiscard]] DatabaseStatusType getEntryIdWithRequestKey(const std::string &scope,
                                                              const std::vector<uint8_t> &requestKey,
                                                              uint64_t &entryId);

    /*
     * Get the stored response of a request, NOT_FOUND for an unknown request.
     */
    [[nodiscard]] DatabaseStatusType getIdempotencyRecord(const std::string &scope,
                                                          const std::vector<uint8_t> &requestKey,
                                                          IdempotencyRecord &idempotencyRecord);

    /*
     * Store the response of a request inside the open transaction, CONSTRAINT for a known request.
     */
    [[nodiscard]] DatabaseStatusType storeIdempotencyRecord(
        const IdempotencyRecord &idempotencyRecord);

    /*
     * Delete the stored responses older than a wall time and get their number.
     */
    [[nodiscard]] DatabaseStatusType deleteIdempotencyRecords(std::chrono::milliseconds wallTime,
                                                              uint64_t &deletedCount);

    /*
     * Store a user with the libsodium hash of the password, the hash of a known user is replaced.
     */
    [[nodiscard]] DatabaseStatusType storeUser(const std::string &userName,
                                               const std::string &passwordHash);

    /*
     * Get the password hash of a user, NOT_FOUND for an unknown user.
     */
    [[nodiscard]] DatabaseStatusType getPasswordHash(const std::string &userName,
                                                     std::string &passwordHash);

    /*
     * Get the state of an account, NOT_FOUND for an unknown account.
     */
    [[nodiscard]] DatabaseStatusType getAccountState(const std::string &accountName,
                                                     AccountBook::AccountState &accountState);

    /*
     * Get the statement lines of an account after an entry id in id order and whether later lines exist.
     */
    [[nodiscard]] DatabaseStatusType getStatementLines(
        const std::string &accountName,
        uint64_t afterEntryId,
        size_t maximumLineCount,
        std::vector<AccountBook::StatementLine> &statementLines,
        bool &more);

    /*
     * Get the sealed audit records of the outbox from a first sequence on, at most the maximum count.
     */
    [[nodiscard]] DatabaseStatusType getAuditRecords(
        uint64_t firstSequence,
        size_t maximumCount,
        std::vector<LedgerMessages::AuditRecord> &auditRecords);

    /*
     * Get the sequence and the hash of the newest audit record, 0 and 32 zero bytes for an empty chain.
     */
    [[nodiscard]] DatabaseStatusType getAuditHead(uint64_t &headSequence,
                                                  std::vector<uint8_t> &headHash);

    /*
     * Get the sum of the balances of every currency, zero for a conserved shard.
     */
    [[nodiscard]] DatabaseStatusType getCurrencyTotals(
        std::map<std::string, int64_t> &currencyTotals);

    /*
     * Get the number of open holds.
     */
    [[nodiscard]] DatabaseStatusType getOpenHoldCount(uint64_t &openHoldCount);

    /*
     * Get the number of requests that posted more than one entry, zero for a correct shard.
     */
    [[nodiscard]] DatabaseStatusType getRepeatedRequestCount(uint64_t &repeatedRequestCount);

    /*
     * Copy the database to a file through the SQLite online backup API while other connections write.
     */
    [[nodiscard]] DatabaseStatusType backup(const std::string &targetPath);

    /*
     * Try a small write that is rolled back, so a full database learns when it takes writes again.
     */
    [[nodiscard]] DatabaseStatusType probeWrite();

public:
    /*
     * Get the path of the database file.
     */
    [[nodiscard]] std::string getPath() const;

    /*
     * Get the name of the shard of the database.
     */
    [[nodiscard]] std::string getShardName() const;

    /*
     * Get whether the connection is open.
     */
    [[nodiscard]] bool getOpened() const;

private:
    const std::string path;                                   // path of the database file
    const std::string shardName;                              // shard that the file belongs to
    const LedgerDefinitions::SynchronousType synchronousType; // synchronous mode of the WAL
    const uint64_t maximumPageCount;                          // page limit of the file, 0 for none
    sqlite3 *database;                                        // connection, null when closed
    std::map<std::string, sqlite3_stmt *> preparedStatements; // prepared statements by SQL text
};

} // namespace netcom::LedgerDatabase

#endif // NETCOM_LEDGER_DATABASE_H
