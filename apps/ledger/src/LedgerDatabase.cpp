#include "../include/LedgerDatabase.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <limits>
#include <set>

#include "../../../core/include/Utils.h"
#include "../../../security/include/Crypto.h"
#include "../include/AuditChain.h"
#include "../include/LedgerSettings.h"
#include "../include/Money.h"

namespace netcom::LedgerDatabase {

namespace {

/*
 * Get the database status of a SQLite result code, the extended codes map by their primary code.
 */
[[nodiscard]] DatabaseStatusType getResultStatusType(const int resultCode)
{
    // keep the primary code of an extended code
    static constexpr int primaryCodeMask = 0xFF;
    switch (resultCode & primaryCodeMask) {
    case SQLITE_OK:
    case SQLITE_ROW:
    case SQLITE_DONE: {
        return DatabaseStatusType::SUCCEEDED;
    }
    case SQLITE_BUSY:
    case SQLITE_LOCKED: {
        return DatabaseStatusType::BUSY;
    }
    case SQLITE_FULL: {
        return DatabaseStatusType::FULL;
    }
    case SQLITE_CONSTRAINT: {
        return DatabaseStatusType::CONSTRAINT;
    }
    case SQLITE_CORRUPT:
    case SQLITE_NOTADB: {
        return DatabaseStatusType::CORRUPT;
    }
    default: {
        return DatabaseStatusType::FAILED;
    }
    }
}

/*
 * Bind an integer to a parameter of a statement, parameters count from 1.
 */
[[nodiscard]] bool bindInteger(sqlite3_stmt *statement, const int parameter, const int64_t value)
{
    // bind the 64-bit value
    return sqlite3_bind_int64(statement, parameter, static_cast<sqlite3_int64>(value)) == SQLITE_OK;
}

/*
 * Get an unsigned cursor as the signed integer of a column, a cursor beyond the column range stays at its end.
 */
[[nodiscard]] int64_t getStoredInteger(const uint64_t value)
{
    // clamp to the largest stored value instead of wrapping to a negative one
    return static_cast<int64_t>(
        std::min(value, static_cast<uint64_t>(std::numeric_limits<int64_t>::max())));
}

/*
 * Bind a text to a parameter of a statement, SQLite keeps its own copy.
 */
[[nodiscard]] bool bindText(sqlite3_stmt *statement, const int parameter, const std::string &text)
{
    // length must fit the int of the SQLite API
    if (text.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return false;
    }

    // bind the characters with their length
    return sqlite3_bind_text(statement,
                             parameter,
                             text.c_str(),
                             static_cast<int>(text.size()),
                             SQLITE_TRANSIENT)
           == SQLITE_OK;
}

/*
 * Bind bytes to a parameter of a statement, SQLite keeps its own copy, empty bytes are an empty blob and not NULL.
 */
[[nodiscard]] bool bindBlob(sqlite3_stmt *statement,
                            const int parameter,
                            const std::vector<uint8_t> &bytes)
{
    // empty bytes become a blob of size zero
    if (bytes.empty()) {
        return sqlite3_bind_zeroblob(statement, parameter, 0) == SQLITE_OK;
    }

    // size must fit the int of the SQLite API
    if (bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return false;
    }

    // bind the bytes with their size
    return sqlite3_bind_blob(statement,
                             parameter,
                             bytes.data(),
                             static_cast<int>(bytes.size()),
                             SQLITE_TRANSIENT)
           == SQLITE_OK;
}

/*
 * Get the integer of a column of the current row.
 */
[[nodiscard]] int64_t readInteger(sqlite3_stmt *statement, const int column)
{
    // expose the 64-bit value
    return static_cast<int64_t>(sqlite3_column_int64(statement, column));
}

/*
 * Get the text of a column of the current row.
 */
[[nodiscard]] std::string readText(sqlite3_stmt *statement, const int column)
{
    // read the characters before their length
    const char *text = reinterpret_cast<const char *>(sqlite3_column_text(statement, column));
    const int length = sqlite3_column_bytes(statement, column);
    if (text == nullptr || length <= 0) {
        return std::string();
    }

    // expose the text
    return std::string(text, static_cast<size_t>(length));
}

/*
 * Get the bytes of a column of the current row.
 */
[[nodiscard]] std::vector<uint8_t> readBlob(sqlite3_stmt *statement, const int column)
{
    // read the bytes before their size
    const void *bytes = sqlite3_column_blob(statement, column);
    const int size = sqlite3_column_bytes(statement, column);
    if (bytes == nullptr || size <= 0) {
        return std::vector<uint8_t>();
    }

    // expose the bytes
    const uint8_t *first = static_cast<const uint8_t *>(bytes);
    return std::vector<uint8_t>(first, first + static_cast<size_t>(size));
}

/*
 * Finalize a prepared statement of the cache and remove it from the cache.
 */
void releaseStatement(std::map<std::string, sqlite3_stmt *> &preparedStatements,
                      const std::string &sql)
{
    // statement must be in the cache
    const std::map<std::string, sqlite3_stmt *>::iterator iterator = preparedStatements.find(sql);
    if (iterator == preparedStatements.end()) {
        return;
    }

    // finalize the statement and forget it
    [[maybe_unused]] const int result = sqlite3_finalize(iterator->second);
    preparedStatements.erase(iterator);
}

/*
 * Run a statement of the cache: prepare it once, bind its parameters, read every row and reset it.
 * The statement is always reset and its bindings cleared, so it pins no read snapshot afterwards.
 * The row reader returns false to stop reading, the row count tells whether the statement gave rows.
 */
[[nodiscard]] DatabaseStatusType runStatement(
    sqlite3 *database,
    std::map<std::string, sqlite3_stmt *> &preparedStatements,
    const std::string &sql,
    const std::function<bool(sqlite3_stmt *)> &bindParameters,
    const std::function<bool(sqlite3_stmt *)> &readRow,
    size_t &rowCount)
{
    // connection must be open
    rowCount = 0;
    if (database == nullptr) {
        Utils::logWarning("LedgerDatabase has no connection for the statement " + sql);
        return DatabaseStatusType::FAILED;
    }

    // prepare the statement once
    sqlite3_stmt *statement = nullptr;
    const std::map<std::string, sqlite3_stmt *>::const_iterator iterator = preparedStatements.find(
        sql);
    if (iterator != preparedStatements.cend()) {
        statement = iterator->second;
    } else {
        const int prepareResult = sqlite3_prepare_v2(database,
                                                     sql.c_str(),
                                                     static_cast<int>(sql.size()),
                                                     &statement,
                                                     nullptr);
        if (prepareResult != SQLITE_OK) {
            const std::string warningMessage = "LedgerDatabase cannot prepare " + sql + ": "
                                               + sqlite3_errmsg(database);
            Utils::logWarning(warningMessage);
            return getResultStatusType(prepareResult);
        }
        preparedStatements[sql] = statement;
    }

    // bind the parameters
    if (bindParameters && !bindParameters(statement)) {
        const std::string warningMessage = "LedgerDatabase cannot bind the parameters of " + sql;
        Utils::logWarning(warningMessage);
        [[maybe_unused]] const int resetResult = sqlite3_reset(statement);
        [[maybe_unused]] const int clearResult = sqlite3_clear_bindings(statement);
        return DatabaseStatusType::FAILED;
    }

    // step through the rows
    int stepResult = sqlite3_step(statement);
    bool reading = true;
    while (stepResult == SQLITE_ROW && reading) {
        ++rowCount;
        if (readRow && !readRow(statement)) {
            reading = false;
        } else {
            stepResult = sqlite3_step(statement);
        }
    }

    // keep the message of a failure before the reset
    const bool failed = stepResult != SQLITE_ROW && stepResult != SQLITE_DONE;
    const std::string errorMessage = failed ? std::string(sqlite3_errmsg(database)) : std::string();

    // reset the statement and clear its bindings
    [[maybe_unused]] const int resetResult = sqlite3_reset(statement);
    [[maybe_unused]] const int clearResult = sqlite3_clear_bindings(statement);

    // notify the user about a failure, a refused row is not a surprise
    const DatabaseStatusType databaseStatusType = getResultStatusType(stepResult);
    if (failed && databaseStatusType != DatabaseStatusType::CONSTRAINT) {
        Utils::logWarning("LedgerDatabase statement failed: " + errorMessage + " in " + sql);
    }

    // expose the result
    return databaseStatusType;
}

/*
 * Run a statement that gives no rows.
 */
[[nodiscard]] DatabaseStatusType executeStatement(
    sqlite3 *database,
    std::map<std::string, sqlite3_stmt *> &preparedStatements,
    const std::string &sql,
    const std::function<bool(sqlite3_stmt *)> &bindParameters)
{
    // run without a row reader
    size_t rowCount = 0;
    return runStatement(database,
                        preparedStatements,
                        sql,
                        bindParameters,
                        std::function<bool(sqlite3_stmt *)>(),
                        rowCount);
}

/*
 * Run a script of statements without parameters and results, such as the schema.
 */
[[nodiscard]] DatabaseStatusType executeScript(sqlite3 *database, const std::string &script)
{
    // run every statement of the script
    const int result = sqlite3_exec(database, script.c_str(), nullptr, nullptr, nullptr);
    if (result != SQLITE_OK) {
        const std::string warningMessage = std::string("LedgerDatabase script failed: ")
                                           + sqlite3_errmsg(database);
        Utils::logWarning(warningMessage);
    }

    // expose the result
    return getResultStatusType(result);
}

/*
 * Get the audit head of the database: its sequence and its hash.
 */
[[nodiscard]] DatabaseStatusType readAuditHead(
    sqlite3 *database,
    std::map<std::string, sqlite3_stmt *> &preparedStatements,
    uint64_t &headSequence,
    std::vector<uint8_t> &headHash)
{
    // read the sequence of the head, a sequence below zero is a damaged file
    size_t rowCount = 0;
    int64_t sequence = 0;
    DatabaseStatusType databaseStatusType = runStatement(
        database,
        preparedStatements,
        "SELECT value FROM meta WHERE key = 'audit_head_sequence'",
        std::function<bool(sqlite3_stmt *)>(),
        [&sequence](sqlite3_stmt *statement) {
            sequence = readInteger(statement, 0);
            return true;
        },
        rowCount);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }
    if (rowCount == 0 || sequence < 0) {
        return DatabaseStatusType::CORRUPT;
    }

    // read the hash of the head
    std::vector<uint8_t> hash;
    databaseStatusType = runStatement(
        database,
        preparedStatements,
        "SELECT value FROM meta WHERE key = 'audit_head_hash'",
        std::function<bool(sqlite3_stmt *)>(),
        [&hash](sqlite3_stmt *statement) {
            hash = readBlob(statement, 0);
            return true;
        },
        rowCount);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }
    if (rowCount == 0 || hash.size() != LedgerDefinitions::HASH_SIZE) {
        return DatabaseStatusType::CORRUPT;
    }

    // expose the head
    headSequence = static_cast<uint64_t>(sequence);
    headHash = hash;
    return DatabaseStatusType::SUCCEEDED;
}

/*
 * Make sure that the account of a posting has a row: system accounts come into being at zero.
 */
[[nodiscard]] DatabaseStatusType ensureSystemAccount(
    sqlite3 *database,
    std::map<std::string, sqlite3_stmt *> &preparedStatements,
    const std::string &accountName,
    const std::string &currencyCode)
{
    // customer accounts exist or the posting is refused
    const LedgerDefinitions::AccountKindType accountKindType = AccountBook::getAccountKindType(
        accountName);
    if (accountKindType != LedgerDefinitions::AccountKindType::EXTERNAL
        && accountKindType != LedgerDefinitions::AccountKindType::CLEARING) {
        return DatabaseStatusType::SUCCEEDED;
    }

    // insert the row of the system account once
    return executeStatement(
        database,
        preparedStatements,
        "INSERT OR IGNORE INTO accounts (name, currency, kind, balance, held, owner) "
        "VALUES (?, ?, ?, 0, 0, '')",
        [&accountName, &currencyCode, accountKindType](sqlite3_stmt *statement) {
            return bindText(statement, 1, accountName) && bindText(statement, 2, currencyCode)
                   && bindInteger(statement,
                                  3,
                                  LedgerDefinitions::fromAccountKindType(accountKindType));
        });
}

/*
 * Write the entry, its postings, the balances and the hold of an entry inside the open transaction.
 * The balances change by the amounts of the postings, so the CHECK constraints guard every account.
 * An entry id of zero lets the table pick the next id.
 */
[[nodiscard]] DatabaseStatusType writeEntryRows(
    sqlite3 *database,
    std::map<std::string, sqlite3_stmt *> &preparedStatements,
    const AccountBook::BookEntry &bookEntry,
    const std::string &scope,
    const std::vector<uint8_t> &requestKey,
    const std::string &ownerName,
    const std::chrono::milliseconds wallTime,
    const uint64_t requestedEntryId,
    uint64_t &entryId)
{
    // postings must sum to zero in a currency of the table, so no stored entry makes or loses money
    Money::Money postingTotal(0, bookEntry.currencyCode);
    const bool summed = std::all_of(bookEntry.postings.cbegin(),
                                    bookEntry.postings.cend(),
                                    [&postingTotal,
                                     &bookEntry](const AccountBook::Posting &posting) {
                                        return postingTotal.add(Money::Money(posting.amount,
                                                                             bookEntry.currencyCode),
                                                                postingTotal)
                                               == Money::MoneyStatusType::VALID;
                                    });
    if (!summed || postingTotal.getAmount() != 0) {
        Utils::logWarning("LedgerDatabase refuses an entry whose postings do not sum to zero");
        return DatabaseStatusType::CONSTRAINT;
    }

    // insert the entry, the pair of scope and request key is unique
    DatabaseStatusType databaseStatusType = executeStatement(
        database,
        preparedStatements,
        "INSERT INTO entries (id, scope, request_key, kind, account, currency, amount, hold_key, "
        "owner, wall_time) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
        [&requestedEntryId, &scope, &requestKey, &bookEntry, &ownerName, wallTime](
            sqlite3_stmt *statement) {
            const bool idBound = requestedEntryId == 0
                                     ? sqlite3_bind_null(statement, 1) == SQLITE_OK
                                     : bindInteger(statement,
                                                   1,
                                                   static_cast<int64_t>(requestedEntryId));
            return idBound && bindText(statement, 2, scope) && bindBlob(statement, 3, requestKey)
                   && bindInteger(statement,
                                  4,
                                  LedgerDefinitions::fromEntryKindType(bookEntry.entryKindType))
                   && bindText(statement, 5, bookEntry.accountName)
                   && bindText(statement, 6, bookEntry.currencyCode)
                   && bindInteger(statement, 7, bookEntry.amount)
                   && bindBlob(statement, 8, bookEntry.holdKey) && bindText(statement, 9, ownerName)
                   && bindInteger(statement, 10, static_cast<int64_t>(wallTime.count()));
        });
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }
    entryId = static_cast<uint64_t>(sqlite3_last_insert_rowid(database));

    // an opening creates its customer account at zero
    if (bookEntry.entryKindType == LedgerDefinitions::EntryKindType::OPEN) {
        databaseStatusType = executeStatement(
            database,
            preparedStatements,
            "INSERT INTO accounts (name, currency, kind, balance, held, owner) "
            "VALUES (?, ?, ?, 0, 0, ?)",
            [&bookEntry, &ownerName](sqlite3_stmt *statement) {
                return bindText(statement, 1, bookEntry.accountName)
                       && bindText(statement, 2, bookEntry.currencyCode)
                       && bindInteger(statement,
                                      3,
                                      LedgerDefinitions::fromAccountKindType(
                                          LedgerDefinitions::AccountKindType::CUSTOMER))
                       && bindText(statement, 4, ownerName);
            });
        if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
            return databaseStatusType;
        }
    }

    // a hold takes its held amount, a settlement and a release give it back before the balance moves
    if (bookEntry.entryKindType == LedgerDefinitions::EntryKindType::HOLD) {
        databaseStatusType
            = executeStatement(database,
                               preparedStatements,
                               "INSERT INTO holds (hold_key, account, currency, amount, entry_id) "
                               "VALUES (?, ?, ?, ?, ?)",
                               [&bookEntry, entryId](sqlite3_stmt *statement) {
                                   return bindBlob(statement, 1, bookEntry.holdKey)
                                          && bindText(statement, 2, bookEntry.accountName)
                                          && bindText(statement, 3, bookEntry.currencyCode)
                                          && bindInteger(statement, 4, bookEntry.amount)
                                          && bindInteger(statement,
                                                         5,
                                                         static_cast<int64_t>(entryId));
                               });
        if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
            return databaseStatusType;
        }
    }
    const bool ending = bookEntry.entryKindType == LedgerDefinitions::EntryKindType::SETTLE
                        || bookEntry.entryKindType == LedgerDefinitions::EntryKindType::RELEASE;
    if (bookEntry.entryKindType == LedgerDefinitions::EntryKindType::HOLD || ending) {
        // the hold of an ending entry must be open with the same account and amount
        if (ending) {
            size_t rowCount = 0;
            databaseStatusType = runStatement(
                database,
                preparedStatements,
                "SELECT 1 FROM holds WHERE hold_key = ? AND account = ? AND amount = ?",
                [&bookEntry](sqlite3_stmt *statement) {
                    return bindBlob(statement, 1, bookEntry.holdKey)
                           && bindText(statement, 2, bookEntry.accountName)
                           && bindInteger(statement, 3, bookEntry.amount);
                },
                std::function<bool(sqlite3_stmt *)>(),
                rowCount);
            if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
                return databaseStatusType;
            }
            if (rowCount == 0) {
                Utils::logWarning("LedgerDatabase has no open hold for the entry");
                return DatabaseStatusType::CONSTRAINT;
            }
            databaseStatusType = executeStatement(database,
                                                  preparedStatements,
                                                  "DELETE FROM holds WHERE hold_key = ?",
                                                  [&bookEntry](sqlite3_stmt *statement) {
                                                      return bindBlob(statement,
                                                                      1,
                                                                      bookEntry.holdKey);
                                                  });
            if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
                return databaseStatusType;
            }
        }
        const int64_t heldChange = ending ? -bookEntry.amount : bookEntry.amount;
        databaseStatusType = executeStatement(database,
                                              preparedStatements,
                                              "UPDATE accounts SET held = held + ? WHERE name = ?",
                                              [&bookEntry, heldChange](sqlite3_stmt *statement) {
                                                  return bindInteger(statement, 1, heldChange)
                                                         && bindText(statement,
                                                                     2,
                                                                     bookEntry.accountName);
                                              });
        if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
            return databaseStatusType;
        }
        if (sqlite3_changes(database) != 1) {
            Utils::logWarning("LedgerDatabase has no account for the hold of the entry");
            return DatabaseStatusType::CONSTRAINT;
        }
    }

    // move the balance of every posting and write the posting with its balance after
    int64_t position = 0;
    const bool written = std::all_of(
        bookEntry.postings.cbegin(),
        bookEntry.postings.cend(),
        [database, &preparedStatements, &bookEntry, entryId, &position, &databaseStatusType](
            const AccountBook::Posting &posting) {
            // system accounts come into being at zero
            databaseStatusType = ensureSystemAccount(database,
                                                     preparedStatements,
                                                     posting.accountName,
                                                     bookEntry.currencyCode);
            if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
                return false;
            }

            // move the balance by the amount, a STRICT table refuses a sum that leaves the range
            size_t rowCount = 0;
            int64_t balanceAfter = 0;
            databaseStatusType = runStatement(
                database,
                preparedStatements,
                "UPDATE accounts SET balance = balance + ? WHERE name = ? AND currency = ?"
                " RETURNING balance",
                [&posting, &bookEntry](sqlite3_stmt *statement) {
                    return bindInteger(statement, 1, posting.amount)
                           && bindText(statement, 2, posting.accountName)
                           && bindText(statement, 3, bookEntry.currencyCode);
                },
                [&balanceAfter](sqlite3_stmt *statement) {
                    balanceAfter = readInteger(statement, 0);
                    return true;
                },
                rowCount);
            if (databaseStatusType == DatabaseStatusType::SUCCEEDED && rowCount != 1) {
                Utils::logWarning("LedgerDatabase has no account " + posting.accountName
                                  + " in the currency of the entry");
                databaseStatusType = DatabaseStatusType::CONSTRAINT;
            }
            if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
                return false;
            }

            // write the posting with the balance after it
            databaseStatusType = executeStatement(
                database,
                preparedStatements,
                "INSERT INTO postings (entry_id, position, account, amount, balance_after) "
                "VALUES (?, ?, ?, ?, ?)",
                [entryId, position, &posting, balanceAfter](sqlite3_stmt *statement) {
                    return bindInteger(statement, 1, static_cast<int64_t>(entryId))
                           && bindInteger(statement, 2, position)
                           && bindText(statement, 3, posting.accountName)
                           && bindInteger(statement, 4, posting.amount)
                           && bindInteger(statement, 5, balanceAfter);
                });
            ++position;
            return databaseStatusType == DatabaseStatusType::SUCCEEDED;
        });

    // expose the result
    return written ? DatabaseStatusType::SUCCEEDED : databaseStatusType;
}

/*
 * Write the audit record of an entry into the outbox and move the audit head, inside the open transaction.
 */
[[nodiscard]] DatabaseStatusType writeAuditRecord(
    sqlite3 *database,
    std::map<std::string, sqlite3_stmt *> &preparedStatements,
    const uint64_t sequence,
    const std::vector<uint8_t> &entryBytes,
    const std::vector<uint8_t> &recordHash)
{
    // insert the sealed record
    DatabaseStatusType databaseStatusType = executeStatement(
        database,
        preparedStatements,
        "INSERT INTO outbox (sequence, entry_bytes, record_hash) VALUES (?, ?, ?)",
        [sequence, &entryBytes, &recordHash](sqlite3_stmt *statement) {
            return bindInteger(statement, 1, static_cast<int64_t>(sequence))
                   && bindBlob(statement, 2, entryBytes) && bindBlob(statement, 3, recordHash);
        });
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // move the sequence of the head
    databaseStatusType
        = executeStatement(database,
                           preparedStatements,
                           "UPDATE meta SET value = ? WHERE key = 'audit_head_sequence'",
                           [sequence](sqlite3_stmt *statement) {
                               return bindInteger(statement, 1, static_cast<int64_t>(sequence));
                           });
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // move the hash of the head
    return executeStatement(database,
                            preparedStatements,
                            "UPDATE meta SET value = ? WHERE key = 'audit_head_hash'",
                            [&recordHash](sqlite3_stmt *statement) {
                                return bindBlob(statement, 1, recordHash);
                            });
}

/*
 * Roll back to the savepoint of an entry and release it, after a failure.
 */
void rollbackSavepoint(sqlite3 *database, std::map<std::string, sqlite3_stmt *> &preparedStatements)
{
    // SQLite ends the whole transaction itself after some failures, such as a full disk
    if (sqlite3_get_autocommit(database) != 0) {
        return;
    }

    // undo the writes of the entry, the transaction of the caller stays open
    [[maybe_unused]] const DatabaseStatusType rollbackStatusType
        = executeStatement(database,
                           preparedStatements,
                           "ROLLBACK TO SAVEPOINT store_entry",
                           std::function<bool(sqlite3_stmt *)>());
    [[maybe_unused]] const DatabaseStatusType releaseStatusType
        = executeStatement(database,
                           preparedStatements,
                           "RELEASE SAVEPOINT store_entry",
                           std::function<bool(sqlite3_stmt *)>());
}

/*
 * Get the state of an account row, NOT_FOUND for an unknown account.
 */
[[nodiscard]] DatabaseStatusType readAccountState(
    sqlite3 *database,
    std::map<std::string, sqlite3_stmt *> &preparedStatements,
    const std::string &accountName,
    AccountBook::AccountState &accountState)
{
    // read the row of the account
    size_t rowCount = 0;
    AccountBook::AccountState state;
    const DatabaseStatusType databaseStatusType = runStatement(
        database,
        preparedStatements,
        "SELECT name, currency, kind, balance, held, owner FROM accounts WHERE name = ?",
        [&accountName](sqlite3_stmt *statement) { return bindText(statement, 1, accountName); },
        [&state](sqlite3_stmt *statement) {
            state.accountName = readText(statement, 0);
            state.currencyCode = readText(statement, 1);
            state.accountKindType = LedgerDefinitions::toAccountKindType(
                static_cast<uint8_t>(readInteger(statement, 2)));
            state.balance = readInteger(statement, 3);
            state.heldAmount = readInteger(statement, 4);
            state.ownerName = readText(statement, 5);
            return true;
        },
        rowCount);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // account must exist
    if (rowCount == 0) {
        return DatabaseStatusType::NOT_FOUND;
    }

    // expose the state of the account
    accountState = state;
    return DatabaseStatusType::SUCCEEDED;
}

/*
 * Check that the customer accounts of the book hold the balances that the rows have after the entry.
 * A book that was loaded before the transaction would differ, and its decision must not be stored.
 */
[[nodiscard]] DatabaseStatusType checkBookAgainstRows(
    sqlite3 *database,
    std::map<std::string, sqlite3_stmt *> &preparedStatements,
    const AccountBook::BookEntry &bookEntry,
    const AccountBook::AccountBook &accountBook)
{
    // collect the accounts that the entry touches
    std::set<std::string> accountNames;
    accountNames.insert(bookEntry.accountName);
    std::for_each(bookEntry.postings.cbegin(),
                  bookEntry.postings.cend(),
                  [&accountNames](const AccountBook::Posting &posting) {
                      accountNames.insert(posting.accountName);
                  });

    // compare every customer account of the book with its row
    DatabaseStatusType databaseStatusType = DatabaseStatusType::SUCCEEDED;
    const bool agreed
        = std::all_of(accountNames.cbegin(),
                      accountNames.cend(),
                      [database, &preparedStatements, &accountBook, &databaseStatusType](
                          const std::string &accountName) {
                          // only a customer account of the book has a balance to compare
                          AccountBook::AccountState bookState;
                          if (!accountBook.getAccountState(accountName, bookState)
                              || bookState.accountKindType
                                     != LedgerDefinitions::AccountKindType::CUSTOMER) {
                              return true;
                          }

                          // row must hold the balance and the held amount of the book
                          AccountBook::AccountState rowState;
                          databaseStatusType = readAccountState(database,
                                                                preparedStatements,
                                                                accountName,
                                                                rowState);
                          if (databaseStatusType == DatabaseStatusType::SUCCEEDED
                              && (rowState.balance != bookState.balance
                                  || rowState.heldAmount != bookState.heldAmount)) {
                              Utils::logWarning("LedgerDatabase refuses an entry, the book of "
                                                + accountName
                                                + " was loaded before the transaction");
                              databaseStatusType = DatabaseStatusType::CONSTRAINT;
                          }
                          return databaseStatusType == DatabaseStatusType::SUCCEEDED;
                      });

    // expose the result
    return agreed ? DatabaseStatusType::SUCCEEDED : databaseStatusType;
}

/*
 * Create the tables of a new file with the schema version, the shard and the empty audit chain.
 * Every table is STRICT, so a money column never holds a REAL and a balance that would overflow is refused.
 */
[[nodiscard]] DatabaseStatusType createSchema(
    sqlite3 *database,
    std::map<std::string, sqlite3_stmt *> &preparedStatements,
    const std::string &shardName)
{
    // a held amount is never below zero, a customer balance never below zero nor below its held amount
    const std::string customerKind = std::to_string(
        LedgerDefinitions::fromAccountKindType(LedgerDefinitions::AccountKindType::CUSTOMER));
    const DatabaseStatusType databaseStatusType = executeScript(
        database,
        "CREATE TABLE meta (key TEXT PRIMARY KEY, value ANY) WITHOUT ROWID, STRICT;"
        "CREATE TABLE accounts (name TEXT PRIMARY KEY, currency TEXT NOT NULL, kind INTEGER NOT "
        "NULL,"
        " balance INTEGER NOT NULL, held INTEGER NOT NULL, owner TEXT NOT NULL, CHECK (held >= 0),"
        " CHECK (kind <> "
            + customerKind + " OR balance >= 0), CHECK (kind <> " + customerKind
            + " OR held <= balance)) STRICT;"
              "CREATE TABLE entries (id INTEGER PRIMARY KEY, scope TEXT NOT NULL, request_key BLOB "
              "NOT NULL,"
              " kind INTEGER NOT NULL, account TEXT NOT NULL, currency TEXT NOT NULL,"
              " amount INTEGER NOT NULL, hold_key BLOB NOT NULL, owner TEXT NOT NULL,"
              " wall_time INTEGER NOT NULL, UNIQUE (scope, request_key)) STRICT;"
              "CREATE TABLE postings (entry_id INTEGER NOT NULL REFERENCES entries (id),"
              " position INTEGER NOT NULL, account TEXT NOT NULL REFERENCES accounts (name),"
              " amount INTEGER NOT NULL, balance_after INTEGER NOT NULL,"
              " PRIMARY KEY (entry_id, position)) STRICT;"
              "CREATE INDEX postings_by_account ON postings (account, entry_id);"
              "CREATE TABLE holds (hold_key BLOB PRIMARY KEY, account TEXT NOT NULL REFERENCES "
              "accounts"
              " (name), currency TEXT NOT NULL, amount INTEGER NOT NULL CHECK (amount > 0),"
              " entry_id INTEGER NOT NULL REFERENCES entries (id)) STRICT;"
              "CREATE TABLE idempotency (scope TEXT NOT NULL, request_key BLOB NOT NULL,"
              " fingerprint BLOB NOT NULL, message_type INTEGER NOT NULL, response_body BLOB NOT "
              "NULL,"
              " wall_time INTEGER NOT NULL, PRIMARY KEY (scope, request_key)) STRICT;"
              "CREATE INDEX idempotency_by_time ON idempotency (wall_time);"
              "CREATE TABLE users (name TEXT PRIMARY KEY, password_hash TEXT NOT NULL) STRICT;"
              "CREATE TABLE outbox (sequence INTEGER PRIMARY KEY, entry_bytes BLOB NOT NULL,"
              " record_hash BLOB NOT NULL) STRICT;");
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // the meta table names the schema version, the shard and the head of the empty audit chain
    return executeStatement(
        database,
        preparedStatements,
        "INSERT INTO meta (key, value) VALUES ('schema_version', ?), ('shard', ?),"
        " ('audit_head_sequence', 0), ('audit_head_hash', ?)",
        [&shardName](sqlite3_stmt *statement) {
            return bindInteger(statement, 1, LedgerSettings::SCHEMA_VERSION)
                   && bindText(statement, 2, shardName)
                   && bindBlob(statement, 3, AuditChain::getGenesisHash());
        });
}

/*
 * Check that an old file with a meta table is a ledger database of this schema version and this shard.
 */
[[nodiscard]] DatabaseStatusType checkSchema(
    sqlite3 *database,
    std::map<std::string, sqlite3_stmt *> &preparedStatements,
    const std::string &path,
    const std::string &shardName)
{
    // read the schema version and the shard of the file
    size_t rowCount = 0;
    int64_t schemaVersion = 0;
    std::string fileShardName;
    const DatabaseStatusType databaseStatusType = runStatement(
        database,
        preparedStatements,
        "SELECT (SELECT value FROM meta WHERE key = 'schema_version'),"
        " (SELECT value FROM meta WHERE key = 'shard')",
        std::function<bool(sqlite3_stmt *)>(),
        [&schemaVersion, &fileShardName](sqlite3_stmt *statement) {
            schemaVersion = readInteger(statement, 0);
            fileShardName = readText(statement, 1);
            return true;
        },
        rowCount);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // file must be of this schema version and this shard
    if (schemaVersion != LedgerSettings::SCHEMA_VERSION || fileShardName != shardName) {
        const std::string warningMessage = "LedgerDatabase " + path
                                           + " has another schema version or shard: "
                                           + std::to_string(schemaVersion) + " of shard "
                                           + fileShardName;
        Utils::logWarning(warningMessage);
        return DatabaseStatusType::SCHEMA_MISMATCH;
    }

    // schema checked successfully
    return DatabaseStatusType::SUCCEEDED;
}

} // namespace

std::string_view fromDatabaseStatusType(const DatabaseStatusType databaseStatusType)
{
    switch (databaseStatusType) {
    case DatabaseStatusType::SUCCEEDED: {
        return {"SUCCEEDED"};
    }
    case DatabaseStatusType::NOT_FOUND: {
        return {"NOT_FOUND"};
    }
    case DatabaseStatusType::BUSY: {
        return {"BUSY"};
    }
    case DatabaseStatusType::FULL: {
        return {"FULL"};
    }
    case DatabaseStatusType::CONSTRAINT: {
        return {"CONSTRAINT"};
    }
    case DatabaseStatusType::CORRUPT: {
        return {"CORRUPT"};
    }
    case DatabaseStatusType::SCHEMA_MISMATCH: {
        return {"SCHEMA_MISMATCH"};
    }
    case DatabaseStatusType::FAILED: {
        return {"FAILED"};
    }
    case DatabaseStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

DatabaseStatusType toDatabaseStatusType(const std::string_view databaseStatusType)
{
    if (databaseStatusType == std::string_view("SUCCEEDED")) {
        return DatabaseStatusType::SUCCEEDED;
    }
    if (databaseStatusType == std::string_view("NOT_FOUND")) {
        return DatabaseStatusType::NOT_FOUND;
    }
    if (databaseStatusType == std::string_view("BUSY")) {
        return DatabaseStatusType::BUSY;
    }
    if (databaseStatusType == std::string_view("FULL")) {
        return DatabaseStatusType::FULL;
    }
    if (databaseStatusType == std::string_view("CONSTRAINT")) {
        return DatabaseStatusType::CONSTRAINT;
    }
    if (databaseStatusType == std::string_view("CORRUPT")) {
        return DatabaseStatusType::CORRUPT;
    }
    if (databaseStatusType == std::string_view("SCHEMA_MISMATCH")) {
        return DatabaseStatusType::SCHEMA_MISMATCH;
    }
    if (databaseStatusType == std::string_view("FAILED")) {
        return DatabaseStatusType::FAILED;
    }
    return DatabaseStatusType::UNKNOWN;
}

LedgerDefinitions::LedgerStatusType getLedgerStatusType(const DatabaseStatusType databaseStatusType)
{
    // a locked database and a full database have their own statuses
    if (databaseStatusType == DatabaseStatusType::BUSY) {
        return LedgerDefinitions::LedgerStatusType::BUSY;
    }
    if (databaseStatusType == DatabaseStatusType::FULL) {
        return LedgerDefinitions::LedgerStatusType::STORAGE_FULL;
    }

    // every other failure is a storage failure
    return LedgerDefinitions::LedgerStatusType::STORAGE_FAILED;
}

LedgerDatabase::LedgerDatabase(const std::string &path,
                               const std::string &shardName,
                               const LedgerDefinitions::SynchronousType synchronousType,
                               const uint64_t maximumPageCount)
    : path(path)
    , shardName(shardName)
    , synchronousType(synchronousType)
    , maximumPageCount(maximumPageCount)
    , database(nullptr)
    , preparedStatements()
{}

LedgerDatabase::~LedgerDatabase()
{
    // invoke clean up procedure
    this->close();
}

DatabaseStatusType LedgerDatabase::open()
{
    // connection must not be open yet
    if (this->database != nullptr) {
        return DatabaseStatusType::SUCCEEDED;
    }

    // open the file, a file that is not a database fails at the first statement
    const std::string startMessage = "Opening the LedgerDatabase " + this->path;
    Utils::logDebug(startMessage);
    sqlite3 *connection = nullptr;
    const int openResult = sqlite3_open_v2(this->path.c_str(),
                                           &connection,
                                           SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE
                                               | SQLITE_OPEN_FULLMUTEX,
                                           nullptr);
    if (openResult != SQLITE_OK) {
        const std::string warningMessage = "LedgerDatabase cannot open " + this->path + ": "
                                           + (connection != nullptr ? sqlite3_errmsg(connection)
                                                                    : "no memory");
        Utils::logWarning(warningMessage);
        [[maybe_unused]] const int closeResult = sqlite3_close(connection);
        return getResultStatusType(openResult);
    }
    this->database = connection;

    // wait for the write lock of other connections
    DatabaseStatusType databaseStatusType = getResultStatusType(
        sqlite3_busy_timeout(this->database,
                             static_cast<int>(LedgerSettings::DATABASE_BUSY_TIMEOUT_MSEC.count())));

    // switch the file to WAL, a file system without shared memory stays in another mode
    size_t rowCount = 0;
    std::string journalMode;
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        databaseStatusType = runStatement(
            this->database,
            this->preparedStatements,
            "PRAGMA journal_mode = WAL",
            std::function<bool(sqlite3_stmt *)>(),
            [&journalMode](sqlite3_stmt *statement) {
                journalMode = readText(statement, 0);
                return true;
            },
            rowCount);
        releaseStatement(this->preparedStatements, "PRAGMA journal_mode = WAL");
    }
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED && journalMode != "wal") {
        Utils::logWarning("LedgerDatabase cannot use WAL for " + this->path + ", it got "
                          + journalMode);
        databaseStatusType = DatabaseStatusType::FAILED;
    }

    // set the synchronous mode, the foreign keys and the page limit
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        const std::string synchronousPragma = this->synchronousType
                                                      == LedgerDefinitions::SynchronousType::NORMAL
                                                  ? "PRAGMA synchronous = NORMAL"
                                                  : "PRAGMA synchronous = FULL";
        databaseStatusType = executeScript(this->database,
                                           synchronousPragma + "; PRAGMA foreign_keys = ON;");
    }
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED && this->maximumPageCount > 0) {
        databaseStatusType = executeScript(this->database,
                                           "PRAGMA max_page_count = "
                                               + std::to_string(this->maximumPageCount) + ";");
    }

    // count the objects of the file inside one write transaction, so two servers can start together
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        databaseStatusType = this->beginTransaction();
    }
    size_t objectCount = 0;
    size_t metaCount = 0;
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        databaseStatusType = runStatement(
            this->database,
            this->preparedStatements,
            "SELECT count(*), coalesce(sum(name = 'meta'), 0) FROM sqlite_master",
            std::function<bool(sqlite3_stmt *)>(),
            [&objectCount, &metaCount](sqlite3_stmt *statement) {
                objectCount = static_cast<size_t>(readInteger(statement, 0));
                metaCount = static_cast<size_t>(readInteger(statement, 1));
                return true;
            },
            rowCount);
        releaseStatement(this->preparedStatements,
                         "SELECT count(*), coalesce(sum(name = 'meta'), 0) FROM sqlite_master");
    }

    // a new file gets the schema, an old one must be a ledger database of this version and shard
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED && objectCount == 0) {
        databaseStatusType = createSchema(this->database, this->preparedStatements, this->shardName);
    } else if (databaseStatusType == DatabaseStatusType::SUCCEEDED && metaCount == 0) {
        Utils::logWarning("LedgerDatabase " + this->path + " is not a ledger database");
        databaseStatusType = DatabaseStatusType::SCHEMA_MISMATCH;
    } else if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        databaseStatusType = checkSchema(this->database,
                                         this->preparedStatements,
                                         this->path,
                                         this->shardName);
    }
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        databaseStatusType = this->commitTransaction();
    }

    // close the connection after a failure, which rolls the transaction back
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        this->close();
        return databaseStatusType;
    }

    // database opened successfully
    const std::string endMessage = "Opened the LedgerDatabase " + this->path;
    Utils::logDebug(endMessage);
    return DatabaseStatusType::SUCCEEDED;
}

void LedgerDatabase::close()
{
    // connection must be open
    if (this->database == nullptr) {
        return;
    }

    // roll back a transaction that is still open
    this->rollbackTransaction();

    // finalize every prepared statement
    std::for_each(this->preparedStatements.cbegin(),
                  this->preparedStatements.cend(),
                  [](const std::pair<const std::string, sqlite3_stmt *> &preparedStatement) {
                      [[maybe_unused]] const int result = sqlite3_finalize(preparedStatement.second);
                  });
    this->preparedStatements.clear();

    // close the connection
    [[maybe_unused]] const int closeResult = sqlite3_close_v2(this->database);
    this->database = nullptr;
}

DatabaseStatusType LedgerDatabase::beginTransaction()
{
    // write lock is taken at once, a deferred transaction can be refused with SQLITE_BUSY when it upgrades
    return executeStatement(this->database,
                            this->preparedStatements,
                            "BEGIN IMMEDIATE",
                            std::function<bool(sqlite3_stmt *)>());
}

DatabaseStatusType LedgerDatabase::commitTransaction()
{
    // commit may fail with a full disk, the caller rolls back
    return executeStatement(this->database,
                            this->preparedStatements,
                            "COMMIT",
                            std::function<bool(sqlite3_stmt *)>());
}

void LedgerDatabase::rollbackTransaction()
{
    // connection must be open and inside a transaction
    if (this->database == nullptr || sqlite3_get_autocommit(this->database) != 0) {
        return;
    }

    // roll back, a failure leaves SQLite to roll back at the next statement
    [[maybe_unused]] const DatabaseStatusType databaseStatusType
        = executeStatement(this->database,
                           this->preparedStatements,
                           "ROLLBACK",
                           std::function<bool(sqlite3_stmt *)>());
}

DatabaseStatusType LedgerDatabase::loadAccounts(const std::vector<std::string> &accountNames,
                                                AccountBook::AccountBook &accountBook)
{
    // load every named account that exists and that the book does not hold yet
    DatabaseStatusType databaseStatusType = DatabaseStatusType::SUCCEEDED;
    const bool loaded
        = std::all_of(accountNames.cbegin(),
                      accountNames.cend(),
                      [this, &accountBook, &databaseStatusType](const std::string &accountName) {
                          AccountBook::AccountState accountState;
                          if (accountBook.getAccountState(accountName, accountState)) {
                              return true;
                          }
                          databaseStatusType = readAccountState(this->database,
                                                                this->preparedStatements,
                                                                accountName,
                                                                accountState);
                          if (databaseStatusType == DatabaseStatusType::NOT_FOUND) {
                              databaseStatusType = DatabaseStatusType::SUCCEEDED;
                              return true;
                          }
                          if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
                              return false;
                          }
                          if (!accountBook.addAccount(accountState)) {
                              Utils::logWarning(
                                  "LedgerDatabase holds an account that the book refuses: "
                                  + accountName);
                              databaseStatusType = DatabaseStatusType::CORRUPT;
                              return false;
                          }
                          return true;
                      });

    // expose the result
    return loaded ? DatabaseStatusType::SUCCEEDED : databaseStatusType;
}

DatabaseStatusType LedgerDatabase::loadHold(const std::vector<uint8_t> &holdKey,
                                            AccountBook::AccountBook &accountBook)
{
    // read the row of the hold
    size_t rowCount = 0;
    AccountBook::HoldState holdState;
    holdState.holdKey = holdKey;
    DatabaseStatusType databaseStatusType = runStatement(
        this->database,
        this->preparedStatements,
        "SELECT account, currency, amount FROM holds WHERE hold_key = ?",
        [&holdKey](sqlite3_stmt *statement) { return bindBlob(statement, 1, holdKey); },
        [&holdState](sqlite3_stmt *statement) {
            holdState.accountName = readText(statement, 0);
            holdState.currencyCode = readText(statement, 1);
            holdState.amount = readInteger(statement, 2);
            return true;
        },
        rowCount);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // hold must be open
    if (rowCount == 0) {
        return DatabaseStatusType::NOT_FOUND;
    }

    // load the account of the hold
    databaseStatusType = this->loadAccounts(std::vector<std::string>({holdState.accountName}),
                                            accountBook);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // keep track of the hold, a hold of the book is already there
    AccountBook::HoldState bookHoldState;
    if (!accountBook.getHoldState(holdKey, bookHoldState) && !accountBook.addHold(holdState)) {
        Utils::logWarning("LedgerDatabase holds a hold that the book refuses");
        return DatabaseStatusType::CORRUPT;
    }

    // hold loaded successfully
    return DatabaseStatusType::SUCCEEDED;
}

DatabaseStatusType LedgerDatabase::storeEntry(const AccountBook::BookEntry &bookEntry,
                                              const AccountBook::AccountBook &accountBook,
                                              const std::string &scope,
                                              const std::vector<uint8_t> &requestKey,
                                              const std::string &ownerName,
                                              const std::chrono::milliseconds wallTime,
                                              uint64_t &entryId)
{
    // entry must have a kind and the caller must hold the transaction
    if (this->database == nullptr || sqlite3_get_autocommit(this->database) != 0
        || bookEntry.entryKindType == LedgerDefinitions::EntryKindType::UNKNOWN) {
        Utils::logWarning("LedgerDatabase stores an entry only inside an open transaction");
        return DatabaseStatusType::FAILED;
    }

    // everything of the entry is written inside one savepoint, so a failure leaves no half entry
    DatabaseStatusType databaseStatusType = executeStatement(this->database,
                                                             this->preparedStatements,
                                                             "SAVEPOINT store_entry",
                                                             std::function<bool(sqlite3_stmt *)>());
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // read the head inside the transaction, never from a cache
    uint64_t headSequence = 0;
    std::vector<uint8_t> headHash;
    databaseStatusType = readAuditHead(this->database,
                                       this->preparedStatements,
                                       headSequence,
                                       headHash);

    // write the entry, the postings, the balances and the hold
    uint64_t newEntryId = 0;
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        databaseStatusType = writeEntryRows(this->database,
                                            this->preparedStatements,
                                            bookEntry,
                                            scope,
                                            requestKey,
                                            ownerName,
                                            wallTime,
                                            0,
                                            newEntryId);
    }

    // book must agree with the rows
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        databaseStatusType = checkBookAgainstRows(this->database,
                                                  this->preparedStatements,
                                                  bookEntry,
                                                  accountBook);
    }

    // seal the audit entry with the next sequence and the chained hash
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        const LedgerMessages::AuditEntry auditEntry(this->shardName,
                                                    headSequence + 1,
                                                    newEntryId,
                                                    bookEntry,
                                                    wallTime,
                                                    scope,
                                                    requestKey,
                                                    ownerName);
        std::vector<uint8_t> recordHash;
        if (!auditEntry.getValid()
            || !AuditChain::getNextHash(headHash, auditEntry.getBytes(), recordHash)) {
            Utils::logWarning("LedgerDatabase cannot seal the audit entry of an entry");
            databaseStatusType = DatabaseStatusType::FAILED;
        } else {
            databaseStatusType = writeAuditRecord(this->database,
                                                  this->preparedStatements,
                                                  headSequence + 1,
                                                  auditEntry.getBytes(),
                                                  recordHash);
        }
    }

    // release the savepoint after success and undo the entry after a failure
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        databaseStatusType = executeStatement(this->database,
                                              this->preparedStatements,
                                              "RELEASE SAVEPOINT store_entry",
                                              std::function<bool(sqlite3_stmt *)>());
    }
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        rollbackSavepoint(this->database, this->preparedStatements);
        return databaseStatusType;
    }

    // expose the id of the entry
    entryId = newEntryId;
    return DatabaseStatusType::SUCCEEDED;
}

DatabaseStatusType LedgerDatabase::storeAuditedEntry(const LedgerMessages::AuditEntry &auditEntry,
                                                     const LedgerMessages::AuditRecord &auditRecord,
                                                     const AccountBook::AccountBook &accountBook)
{
    // entry and record must be valid and the caller must hold the transaction
    if (this->database == nullptr || sqlite3_get_autocommit(this->database) != 0
        || !auditEntry.getValid() || !auditRecord.getValid()) {
        Utils::logWarning("LedgerDatabase restores a record only inside an open transaction");
        return DatabaseStatusType::FAILED;
    }

    // entry must belong to this shard
    if (auditEntry.getShardName() != this->shardName) {
        Utils::logWarning("LedgerDatabase refuses a record of the shard "
                          + auditEntry.getShardName());
        return DatabaseStatusType::CONSTRAINT;
    }

    // the record must carry the bytes of the entry
    if (auditRecord.getEntryBytes() != auditEntry.getBytes()) {
        Utils::logWarning("LedgerDatabase refuses a record that does not carry its entry");
        return DatabaseStatusType::CONSTRAINT;
    }

    // the savepoint keeps a refused record from leaving rows
    DatabaseStatusType databaseStatusType = executeStatement(this->database,
                                                             this->preparedStatements,
                                                             "SAVEPOINT store_entry",
                                                             std::function<bool(sqlite3_stmt *)>());
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // record must follow the head with its sequence and its hash
    uint64_t headSequence = 0;
    std::vector<uint8_t> headHash;
    databaseStatusType = readAuditHead(this->database,
                                       this->preparedStatements,
                                       headSequence,
                                       headHash);
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        std::vector<uint8_t> expectedHash;
        if (auditEntry.getSequence() != headSequence + 1
            || !AuditChain::getNextHash(headHash, auditRecord.getEntryBytes(), expectedHash)
            || !Crypto::getEqual(expectedHash, auditRecord.getRecordHash())) {
            const std::string warningMessage = "LedgerDatabase refuses the record "
                                               + std::to_string(auditEntry.getSequence())
                                               + " after the head " + std::to_string(headSequence);
            Utils::logWarning(warningMessage);
            databaseStatusType = DatabaseStatusType::CONSTRAINT;
        }
    }

    // write the rows of the entry with its own entry id and the record with its own hash
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        uint64_t entryId = 0;
        databaseStatusType = writeEntryRows(this->database,
                                            this->preparedStatements,
                                            auditEntry.getBookEntry(),
                                            auditEntry.getScope(),
                                            auditEntry.getRequestKey(),
                                            auditEntry.getOwnerName(),
                                            auditEntry.getWallTime(),
                                            auditEntry.getEntryId(),
                                            entryId);
    }

    // book that applied the entry must agree with the rows, then the record moves the head
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        databaseStatusType = checkBookAgainstRows(this->database,
                                                  this->preparedStatements,
                                                  auditEntry.getBookEntry(),
                                                  accountBook);
    }
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        databaseStatusType = writeAuditRecord(this->database,
                                              this->preparedStatements,
                                              auditEntry.getSequence(),
                                              auditRecord.getEntryBytes(),
                                              auditRecord.getRecordHash());
    }

    // release the savepoint after success and undo the entry after a failure
    if (databaseStatusType == DatabaseStatusType::SUCCEEDED) {
        databaseStatusType = executeStatement(this->database,
                                              this->preparedStatements,
                                              "RELEASE SAVEPOINT store_entry",
                                              std::function<bool(sqlite3_stmt *)>());
    }
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        rollbackSavepoint(this->database, this->preparedStatements);
    }

    // expose the result
    return databaseStatusType;
}

DatabaseStatusType LedgerDatabase::getEntryIdWithRequestKey(const std::string &scope,
                                                            const std::vector<uint8_t> &requestKey,
                                                            uint64_t &entryId)
{
    // read the id of the entry of the request
    size_t rowCount = 0;
    uint64_t foundEntryId = 0;
    const DatabaseStatusType databaseStatusType = runStatement(
        this->database,
        this->preparedStatements,
        "SELECT id FROM entries WHERE scope = ? AND request_key = ?",
        [&scope, &requestKey](sqlite3_stmt *statement) {
            return bindText(statement, 1, scope) && bindBlob(statement, 2, requestKey);
        },
        [&foundEntryId](sqlite3_stmt *statement) {
            foundEntryId = static_cast<uint64_t>(readInteger(statement, 0));
            return true;
        },
        rowCount);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // request must have posted an entry
    if (rowCount == 0) {
        return DatabaseStatusType::NOT_FOUND;
    }

    // expose the id
    entryId = foundEntryId;
    return DatabaseStatusType::SUCCEEDED;
}

DatabaseStatusType LedgerDatabase::getIdempotencyRecord(const std::string &scope,
                                                        const std::vector<uint8_t> &requestKey,
                                                        IdempotencyRecord &idempotencyRecord)
{
    // read the stored response of the request
    size_t rowCount = 0;
    IdempotencyRecord record;
    record.scope = scope;
    record.requestKey = requestKey;
    const DatabaseStatusType databaseStatusType = runStatement(
        this->database,
        this->preparedStatements,
        "SELECT fingerprint, message_type, response_body, wall_time FROM idempotency "
        "WHERE scope = ? AND request_key = ?",
        [&scope, &requestKey](sqlite3_stmt *statement) {
            return bindText(statement, 1, scope) && bindBlob(statement, 2, requestKey);
        },
        [&record](sqlite3_stmt *statement) {
            record.fingerprint = readBlob(statement, 0);
            record.messageType = static_cast<uint16_t>(readInteger(statement, 1));
            record.responseBody = readBlob(statement, 2);
            record.wallTime = std::chrono::milliseconds(readInteger(statement, 3));
            return true;
        },
        rowCount);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // request must be known
    if (rowCount == 0) {
        return DatabaseStatusType::NOT_FOUND;
    }

    // expose the record
    idempotencyRecord = record;
    return DatabaseStatusType::SUCCEEDED;
}

DatabaseStatusType LedgerDatabase::storeIdempotencyRecord(const IdempotencyRecord &idempotencyRecord)
{
    // insert the response, a known request is a constraint failure
    return executeStatement(
        this->database,
        this->preparedStatements,
        "INSERT INTO idempotency (scope, request_key, fingerprint, message_type, response_body, "
        "wall_time) VALUES (?, ?, ?, ?, ?, ?)",
        [&idempotencyRecord](sqlite3_stmt *statement) {
            return bindText(statement, 1, idempotencyRecord.scope)
                   && bindBlob(statement, 2, idempotencyRecord.requestKey)
                   && bindBlob(statement, 3, idempotencyRecord.fingerprint)
                   && bindInteger(statement, 4, idempotencyRecord.messageType)
                   && bindBlob(statement, 5, idempotencyRecord.responseBody)
                   && bindInteger(statement,
                                  6,
                                  static_cast<int64_t>(idempotencyRecord.wallTime.count()));
        });
}

DatabaseStatusType LedgerDatabase::deleteIdempotencyRecords(const std::chrono::milliseconds wallTime,
                                                            uint64_t &deletedCount)
{
    // delete the responses that are older than the wall time
    const DatabaseStatusType databaseStatusType
        = executeStatement(this->database,
                           this->preparedStatements,
                           "DELETE FROM idempotency WHERE wall_time < ?",
                           [wallTime](sqlite3_stmt *statement) {
                               return bindInteger(statement,
                                                  1,
                                                  static_cast<int64_t>(wallTime.count()));
                           });
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // expose the number of deleted responses
    deletedCount = static_cast<uint64_t>(sqlite3_changes(this->database));
    return DatabaseStatusType::SUCCEEDED;
}

DatabaseStatusType LedgerDatabase::storeUser(const std::string &userName,
                                             const std::string &passwordHash)
{
    // insert the user or replace the hash of a known user
    return executeStatement(
        this->database,
        this->preparedStatements,
        "INSERT INTO users (name, password_hash) VALUES (?, ?) "
        "ON CONFLICT (name) DO UPDATE SET password_hash = excluded.password_hash",
        [&userName, &passwordHash](sqlite3_stmt *statement) {
            return bindText(statement, 1, userName) && bindText(statement, 2, passwordHash);
        });
}

DatabaseStatusType LedgerDatabase::getPasswordHash(const std::string &userName,
                                                   std::string &passwordHash)
{
    // read the hash of the user
    size_t rowCount = 0;
    std::string hash;
    const DatabaseStatusType databaseStatusType = runStatement(
        this->database,
        this->preparedStatements,
        "SELECT password_hash FROM users WHERE name = ?",
        [&userName](sqlite3_stmt *statement) { return bindText(statement, 1, userName); },
        [&hash](sqlite3_stmt *statement) {
            hash = readText(statement, 0);
            return true;
        },
        rowCount);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // user must be known
    if (rowCount == 0) {
        return DatabaseStatusType::NOT_FOUND;
    }

    // expose the hash
    passwordHash = hash;
    return DatabaseStatusType::SUCCEEDED;
}

DatabaseStatusType LedgerDatabase::getAccountState(const std::string &accountName,
                                                   AccountBook::AccountState &accountState)
{
    // read the row of the account
    return readAccountState(this->database, this->preparedStatements, accountName, accountState);
}

DatabaseStatusType LedgerDatabase::getStatementLines(
    const std::string &accountName,
    const uint64_t afterEntryId,
    const size_t maximumLineCount,
    std::vector<AccountBook::StatementLine> &statementLines,
    bool &more)
{
    // read one line more than asked for, so the caller learns whether more lines exist
    static constexpr size_t largestLineCount = std::numeric_limits<int32_t>::max() - 1;
    const int64_t limit = static_cast<int64_t>(std::min(maximumLineCount, largestLineCount)) + 1;
    size_t rowCount = 0;
    std::vector<AccountBook::StatementLine> lines;
    const DatabaseStatusType databaseStatusType = runStatement(
        this->database,
        this->preparedStatements,
        "SELECT postings.entry_id, entries.kind, postings.amount, postings.balance_after, "
        "entries.currency, entries.wall_time FROM postings "
        "JOIN entries ON entries.id = postings.entry_id "
        "WHERE postings.account = ? AND postings.entry_id > ? "
        "ORDER BY postings.entry_id, postings.position LIMIT ?",
        [&accountName, afterEntryId, limit](sqlite3_stmt *statement) {
            return bindText(statement, 1, accountName)
                   && bindInteger(statement, 2, getStoredInteger(afterEntryId))
                   && bindInteger(statement, 3, limit);
        },
        [&lines](sqlite3_stmt *statement) {
            const std::string currencyCode = readText(statement, 4);
            AccountBook::StatementLine statementLine;
            statementLine.entryId = static_cast<uint64_t>(readInteger(statement, 0));
            statementLine.entryKindType = LedgerDefinitions::toEntryKindType(
                static_cast<uint8_t>(readInteger(statement, 1)));
            statementLine.amount = Money::Money(readInteger(statement, 2), currencyCode);
            statementLine.balanceAfter = Money::Money(readInteger(statement, 3), currencyCode);
            statementLine.wallTime = std::chrono::milliseconds(readInteger(statement, 5));
            lines.push_back(statementLine);
            return true;
        },
        rowCount);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // drop the line that only tells that more exist
    more = lines.size() > maximumLineCount;
    if (more) {
        lines.resize(maximumLineCount);
    }

    // expose the lines
    statementLines = lines;
    return DatabaseStatusType::SUCCEEDED;
}

DatabaseStatusType LedgerDatabase::getAuditRecords(
    const uint64_t firstSequence,
    const size_t maximumCount,
    std::vector<LedgerMessages::AuditRecord> &auditRecords)
{
    // read the sealed records from the first sequence on
    static constexpr size_t largestCount = std::numeric_limits<int32_t>::max();
    size_t rowCount = 0;
    std::vector<LedgerMessages::AuditRecord> records;
    const DatabaseStatusType databaseStatusType = runStatement(
        this->database,
        this->preparedStatements,
        "SELECT entry_bytes, record_hash FROM outbox WHERE sequence >= ? ORDER BY sequence LIMIT ?",
        [firstSequence, maximumCount](sqlite3_stmt *statement) {
            return bindInteger(statement, 1, getStoredInteger(firstSequence))
                   && bindInteger(statement,
                                  2,
                                  static_cast<int64_t>(std::min(maximumCount, largestCount)));
        },
        [&records](sqlite3_stmt *statement) {
            records.push_back(
                LedgerMessages::AuditRecord(readBlob(statement, 0), readBlob(statement, 1)));
            return true;
        },
        rowCount);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // expose the records
    auditRecords = records;
    return DatabaseStatusType::SUCCEEDED;
}

DatabaseStatusType LedgerDatabase::getAuditHead(uint64_t &headSequence,
                                                std::vector<uint8_t> &headHash)
{
    // read the head of the meta table
    return readAuditHead(this->database, this->preparedStatements, headSequence, headHash);
}

DatabaseStatusType LedgerDatabase::getCurrencyTotals(std::map<std::string, int64_t> &currencyTotals)
{
    // sum the balances of every currency
    size_t rowCount = 0;
    std::map<std::string, int64_t> totals;
    const DatabaseStatusType databaseStatusType = runStatement(
        this->database,
        this->preparedStatements,
        "SELECT currency, sum(balance) FROM accounts GROUP BY currency",
        std::function<bool(sqlite3_stmt *)>(),
        [&totals](sqlite3_stmt *statement) {
            totals[readText(statement, 0)] = readInteger(statement, 1);
            return true;
        },
        rowCount);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // expose the totals
    currencyTotals = totals;
    return DatabaseStatusType::SUCCEEDED;
}

DatabaseStatusType LedgerDatabase::getOpenHoldCount(uint64_t &openHoldCount)
{
    // count the rows of the holds
    size_t rowCount = 0;
    uint64_t count = 0;
    const DatabaseStatusType databaseStatusType = runStatement(
        this->database,
        this->preparedStatements,
        "SELECT count(*) FROM holds",
        std::function<bool(sqlite3_stmt *)>(),
        [&count](sqlite3_stmt *statement) {
            count = static_cast<uint64_t>(readInteger(statement, 0));
            return true;
        },
        rowCount);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // expose the number
    openHoldCount = count;
    return DatabaseStatusType::SUCCEEDED;
}

DatabaseStatusType LedgerDatabase::getRepeatedRequestCount(uint64_t &repeatedRequestCount)
{
    // count the requests that posted more than one entry
    size_t rowCount = 0;
    uint64_t count = 0;
    const DatabaseStatusType databaseStatusType = runStatement(
        this->database,
        this->preparedStatements,
        "SELECT count(*) FROM (SELECT 1 FROM entries GROUP BY scope, request_key HAVING count(*) > "
        "1)",
        std::function<bool(sqlite3_stmt *)>(),
        [&count](sqlite3_stmt *statement) {
            count = static_cast<uint64_t>(readInteger(statement, 0));
            return true;
        },
        rowCount);
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        return databaseStatusType;
    }

    // expose the number
    repeatedRequestCount = count;
    return DatabaseStatusType::SUCCEEDED;
}

DatabaseStatusType LedgerDatabase::backup(const std::string &targetPath)
{
    // connection must be open outside a transaction and the target must differ from the source
    if (this->database == nullptr || sqlite3_get_autocommit(this->database) == 0
        || targetPath.empty() || targetPath == this->path) {
        Utils::logWarning("LedgerDatabase cannot back up to " + targetPath);
        return DatabaseStatusType::FAILED;
    }

    // write a temporary file, so a failed backup never replaces a good one
    static constexpr int pageStepCount = 256;
    static constexpr int maximumBusyCount = 100;
    static constexpr int busyDelayMilliseconds = 50;
    static constexpr int maximumRestartCount = 8;
    const std::string temporaryPath = targetPath + ".tmp";
    [[maybe_unused]] const int removeResult = std::remove(temporaryPath.c_str());
    [[maybe_unused]] const int removeWalResult = std::remove((temporaryPath + "-wal").c_str());
    [[maybe_unused]] const int removeShmResult = std::remove((temporaryPath + "-shm").c_str());
    sqlite3 *target = nullptr;
    const int openResult = sqlite3_open_v2(temporaryPath.c_str(),
                                           &target,
                                           SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE
                                               | SQLITE_OPEN_FULLMUTEX,
                                           nullptr);
    if (openResult != SQLITE_OK) {
        Utils::logWarning("LedgerDatabase cannot open the backup file " + temporaryPath);
        [[maybe_unused]] const int closeResult = sqlite3_close(target);
        return getResultStatusType(openResult);
    }
    sqlite3_backup *backupHandle = sqlite3_backup_init(target, "main", this->database, "main");
    if (backupHandle == nullptr) {
        const std::string warningMessage = std::string("LedgerDatabase cannot start the backup: ")
                                           + sqlite3_errmsg(target);
        Utils::logWarning(warningMessage);
        const DatabaseStatusType initStatusType = getResultStatusType(sqlite3_errcode(target));
        [[maybe_unused]] const int closeResult = sqlite3_close(target);
        [[maybe_unused]] const int cleanResult = std::remove(temporaryPath.c_str());
        return initStatusType == DatabaseStatusType::SUCCEEDED ? DatabaseStatusType::FAILED
                                                               : initStatusType;
    }

    // copy in page steps, wait a bounded time while the source is locked
    int stepResult = SQLITE_OK;
    int busyCount = 0;
    int restartCount = 0;
    int previousRemaining = std::numeric_limits<int>::max();
    while (stepResult == SQLITE_OK || stepResult == SQLITE_BUSY || stepResult == SQLITE_LOCKED) {
        // after many restarts by writers copy the rest in one step, a read snapshot of the WAL
        const int pageCount = restartCount > maximumRestartCount ? -1 : pageStepCount;
        stepResult = sqlite3_backup_step(backupHandle, pageCount);
        if (stepResult == SQLITE_BUSY || stepResult == SQLITE_LOCKED) {
            ++busyCount;
            if (busyCount > maximumBusyCount) {
                break;
            }
            sqlite3_sleep(busyDelayMilliseconds);
        } else if (stepResult == SQLITE_OK) {
            // a writer of another connection restarts the copy, so a step without progress counts as a restart
            const int remaining = sqlite3_backup_remaining(backupHandle);
            if (remaining >= previousRemaining) {
                ++restartCount;
            }
            previousRemaining = remaining;
        }
    }
    const int finishResult = sqlite3_backup_finish(backupHandle);
    const int resultCode = stepResult == SQLITE_DONE ? finishResult : stepResult;
    const DatabaseStatusType databaseStatusType = getResultStatusType(resultCode);

    // close the file, a failed backup leaves nothing behind
    [[maybe_unused]] const int closeResult = sqlite3_close(target);
    if (resultCode != SQLITE_OK && resultCode != SQLITE_DONE) {
        const std::string warningMessage = "LedgerDatabase backup failed with the SQLite code "
                                           + std::to_string(resultCode);
        Utils::logWarning(warningMessage);
        [[maybe_unused]] const int cleanResult = std::remove(temporaryPath.c_str());
        [[maybe_unused]] const int cleanWalResult = std::remove((temporaryPath + "-wal").c_str());
        [[maybe_unused]] const int cleanShmResult = std::remove((temporaryPath + "-shm").c_str());
        return databaseStatusType == DatabaseStatusType::SUCCEEDED ? DatabaseStatusType::FAILED
                                                                   : databaseStatusType;
    }

    // replace the target by the finished file, a stale WAL of an old target must not stay
    [[maybe_unused]] const int removeTargetWalResult = std::remove((targetPath + "-wal").c_str());
    [[maybe_unused]] const int removeTargetShmResult = std::remove((targetPath + "-shm").c_str());
    if (std::rename(temporaryPath.c_str(), targetPath.c_str()) != 0) {
        [[maybe_unused]] const int removeTargetResult = std::remove(targetPath.c_str());
        if (std::rename(temporaryPath.c_str(), targetPath.c_str()) != 0) {
            Utils::logWarning("LedgerDatabase cannot move the backup to " + targetPath);
            [[maybe_unused]] const int cleanResult = std::remove(temporaryPath.c_str());
            return DatabaseStatusType::FAILED;
        }
    }

    // backup written successfully
    return DatabaseStatusType::SUCCEEDED;
}

DatabaseStatusType LedgerDatabase::probeWrite()
{
    // connection must be open and outside of a transaction
    if (this->database == nullptr || sqlite3_get_autocommit(this->database) == 0) {
        Utils::logWarning("LedgerDatabase probes a write only outside a transaction");
        return DatabaseStatusType::FAILED;
    }

    // take the write lock
    DatabaseStatusType databaseStatusType = this->beginTransaction();
    if (databaseStatusType != DatabaseStatusType::SUCCEEDED) {
        this->rollbackTransaction();
        return databaseStatusType;
    }

    /*
     * Allocate pages with a blob that spans several pages, so writes resume only with room for several entries.
     * NOTE: the page limit refuses the blob at once, a full disk only when a commit writes the WAL.
     * After a full disk the next real commit therefore reports FULL again until the space is back.
     */
    static constexpr int64_t probeSize = 64 * 1024;
    databaseStatusType
        = executeStatement(this->database,
                           this->preparedStatements,
                           "INSERT INTO meta (key, value) VALUES ('probe', zeroblob(?))",
                           [](sqlite3_stmt *statement) {
                               return bindInteger(statement, 1, probeSize);
                           });

    // nothing of the probe stays
    this->rollbackTransaction();

    // expose the result
    return databaseStatusType;
}

std::string LedgerDatabase::getPath() const
{
    // expose the path
    return this->path;
}

std::string LedgerDatabase::getShardName() const
{
    // expose the shard name
    return this->shardName;
}

bool LedgerDatabase::getOpened() const
{
    // expose whether the connection is open
    return this->database != nullptr;
}

} // namespace netcom::LedgerDatabase
