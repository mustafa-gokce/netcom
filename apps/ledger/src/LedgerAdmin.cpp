#include "../include/LedgerAdmin.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string_view>
#include <utility>

#include "../../../core/include/Utils.h"
#include "../../../message/include/MessageJournal.h"
#include "../../../security/include/Crypto.h"
#include "../../../security/include/CurveKeyPair.h"
#include "../../../security/include/CurveKeys.h"
#include "../../../security/include/KeyStore.h"
#include "../../common/include/CommonSettings.h"
#include "../include/AccountBook.h"
#include "../include/AuditChain.h"
#include "../include/ClearingSaga.h"
#include "../include/LedgerAccess.h"
#include "../include/LedgerDatabase.h"
#include "../include/LedgerMessages.h"
#include "../include/LedgerSettings.h"

namespace netcom::LedgerAdmin {

namespace {

/*
 * Get whether a file exists and can be read.
 */
[[nodiscard]] bool getFileExisting(const std::string &path)
{
    // file exists when it opens for reading
    const std::ifstream stream(path, std::ios::in | std::ios::binary);
    return stream.is_open();
}

/*
 * Read the first line of a text file or of the standard input when the path is empty, without its line end.
 */
[[nodiscard]] bool readFirstLine(const std::string &path, std::string &line)
{
    // read from the standard input without a path
    line.clear();
    if (path.empty()) {
        if (!std::getline(std::cin, line)) {
            return false;
        }
    }

    // read from the file with a path
    else {
        std::ifstream stream(path, std::ios::in | std::ios::binary);
        if (!stream.is_open() || !std::getline(stream, line)) {
            return false;
        }
    }

    // drop the carriage return of a Windows line end
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }

    // line read successfully
    return true;
}

/*
 * Write a text file of one line, the old content is replaced.
 */
[[nodiscard]] bool writeFirstLine(const std::string &path, const std::string &line)
{
    // write the line with its line feed
    std::ofstream stream(path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!stream.is_open()) {
        return false;
    }
    stream << line << '\n';
    stream.close();

    // every byte must reach the file
    return !stream.fail();
}

/*
 * Copy a file byte by byte, the target must not exist.
 */
[[nodiscard]] bool copyFile(const std::string &sourcePath, const std::string &targetPath)
{
    // source must open and target must be new
    std::ifstream source(sourcePath, std::ios::in | std::ios::binary);
    if (!source.is_open() || getFileExisting(targetPath)) {
        return false;
    }

    // target must open
    std::ofstream target(targetPath, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!target.is_open()) {
        return false;
    }

    // copy the bytes
    target << source.rdbuf();
    target.close();
    if (source.bad() || target.fail()) {
        [[maybe_unused]] const int removeResult = std::remove(targetPath.c_str());
        return false;
    }

    // file copied successfully
    return true;
}

/*
 * Remove a database file with its WAL and shared memory files.
 */
void removeDatabaseFiles(const std::string &path)
{
    // a file that does not exist is not an error here
    static constexpr std::string_view suffixes[] = {"", "-wal", "-shm"};
    std::for_each(std::begin(suffixes), std::end(suffixes), [&path](const std::string_view suffix) {
        [[maybe_unused]] const int removeResult = std::remove((path + std::string(suffix)).c_str());
    });
}

/*
 * Split a text at the commas, empty parts are dropped.
 */
[[nodiscard]] std::vector<std::string> getListParts(const std::string &text)
{
    // cut the text at every comma
    std::vector<std::string> parts;
    std::istringstream stream(text);
    std::string part;
    while (std::getline(stream, part, ',')) {
        if (!part.empty()) {
            parts.push_back(part);
        }
    }

    // expose the parts
    return parts;
}

/*
 * Open the database file of any shard, the connection of the shard whose name the file holds is kept.
 * The expected shard is tried first, the open of another shard warns that the file is not of that shard.
 * A file that does not exist is created for shard 0 when the creation is allowed.
 */
[[nodiscard]] bool openDatabase(const std::string &path,
                                const bool creating,
                                const size_t expectedShardIndex,
                                std::unique_ptr<LedgerDatabase::LedgerDatabase> &ledgerDatabase)
{
    // a file that does not exist is created for the first shard or refused
    const bool existing = getFileExisting(path);
    if (!existing && !creating) {
        // warn the user
        const std::string warningMessage = "Database " + path + " does not exist";
        Utils::logWarning(warningMessage);
        return false;
    }

    // try the shard names from the expected one on, the open refuses a file of another shard
    const size_t shardCount = existing ? LedgerSettings::MAXIMUM_SHARD_COUNT : 1;
    const size_t firstShardIndex = existing ? expectedShardIndex % shardCount : 0;
    size_t attemptIndex = 0;
    while (attemptIndex < shardCount) {
        const std::string shardName = std::string(LedgerSettings::SHARD_NAME_PREFIX)
                                      + std::to_string((firstShardIndex + attemptIndex)
                                                       % shardCount);
        ledgerDatabase.reset(
            new LedgerDatabase::LedgerDatabase(path,
                                               shardName,
                                               LedgerDefinitions::SynchronousType::FULL,
                                               0));
        const LedgerDatabase::DatabaseStatusType openStatusType = ledgerDatabase->open();
        if (openStatusType == LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            return true;
        }
        ledgerDatabase.reset(nullptr);
        if (openStatusType != LedgerDatabase::DatabaseStatusType::SCHEMA_MISMATCH) {
            return false;
        }
        ++attemptIndex;
    }

    // no shard name fits the file
    return false;
}

/*
 * Get the audit sequence of a record, 0 for a record that does not decode.
 */
[[nodiscard]] uint64_t getRecordSequence(const LedgerMessages::AuditRecord &auditRecord)
{
    // record must be valid and its entry must decode
    if (!auditRecord.getValid()) {
        return 0;
    }
    const std::vector<uint8_t> &entryBytes = auditRecord.getEntryBytes();
    const LedgerMessages::AuditEntry auditEntry(entryBytes.data(), entryBytes.size());
    if (!auditEntry.getValid()) {
        return 0;
    }

    // expose the sequence
    return auditEntry.getSequence();
}

/*
 * Verify the records in their order against a chain and get the sequence of the first record that breaks it.
 * A copy of the head changes nothing, the store of a follower holds one after a failed write; an older one breaks.
 */
[[nodiscard]] bool verifyRecords(const std::vector<LedgerMessages::AuditRecord> &auditRecords,
                                 AuditChain::AuditChain &auditChain,
                                 uint64_t &brokenSequence)
{
    // every record must be the next one of the chain or a copy of the head
    size_t recordIndex = 0;
    while (recordIndex < auditRecords.size()) {
        const LedgerMessages::AuditRecord &auditRecord = auditRecords.at(recordIndex);
        const uint64_t expectedSequence = auditChain.getHeadSequence() + 1;
        const AuditChain::ChainStatusType chainStatusType = auditChain.verify(auditRecord);
        const bool headCopy = chainStatusType == AuditChain::ChainStatusType::DUPLICATE
                              && getRecordSequence(auditRecord) == auditChain.getHeadSequence();
        if (chainStatusType != AuditChain::ChainStatusType::VALID && !headCopy) {
            // a record that does not decode or is missing breaks the chain where the next one belongs
            const uint64_t recordSequence = getRecordSequence(auditRecord);
            brokenSequence = (recordSequence == 0 || recordSequence > expectedSequence)
                                 ? expectedSequence
                                 : recordSequence;
            return false;
        }
        ++recordIndex;
    }

    // chain verified successfully
    return true;
}

/*
 * Verify the whole outbox of a database from the first record and count its records.
 */
[[nodiscard]] bool verifyOutbox(LedgerDatabase::LedgerDatabase &ledgerDatabase,
                                uint64_t &recordCount,
                                uint64_t &brokenSequence)
{
    // the chain starts at the genesis hash and reads the outbox in pages
    AuditChain::AuditChain auditChain(ledgerDatabase.getShardName());
    recordCount = 0;
    static constexpr size_t pageSize = 256;
    while (true) {
        std::vector<LedgerMessages::AuditRecord> auditRecords;
        if (ledgerDatabase.getAuditRecords(auditChain.getHeadSequence() + 1, pageSize, auditRecords)
            != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            brokenSequence = auditChain.getHeadSequence() + 1;
            return false;
        }
        if (auditRecords.empty()) {
            break;
        }
        if (!verifyRecords(auditRecords, auditChain, brokenSequence)) {
            return false;
        }
        recordCount = auditChain.getHeadSequence();
    }

    // outbox verified successfully
    return true;
}

/*
 * Read the audit records of a store in their order, grouped by shard name.
 * A record of another type is skipped, a record that does not decode is kept under an empty shard name.
 */
[[nodiscard]] bool readAuditStore(
    const std::string &path,
    std::map<std::string, std::vector<LedgerMessages::AuditRecord>> &shardRecords)
{
    // journal must read
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    shardRecords.clear();
    if (!getFileExisting(path)
        || !MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount)) {
        return false;
    }

    // group the audit records by the shard of their entry
    std::for_each(journalRecords.cbegin(),
                  journalRecords.cend(),
                  [&shardRecords](const MessageJournal::JournalRecord &journalRecord) {
                      if (LedgerDefinitions::toLedgerRecordType(journalRecord.recordType)
                          != LedgerDefinitions::LedgerRecordType::AUDIT_RECORD) {
                          return;
                      }
                      const LedgerMessages::AuditRecord auditRecord(journalRecord.payload.data(),
                                                                    journalRecord.payload.size());
                      std::string shardName;
                      if (auditRecord.getValid()) {
                          const std::vector<uint8_t> &entryBytes = auditRecord.getEntryBytes();
                          const LedgerMessages::AuditEntry auditEntry(entryBytes.data(),
                                                                      entryBytes.size());
                          if (auditEntry.getValid()) {
                              shardName = auditEntry.getShardName();
                          }
                      }
                      shardRecords[shardName].push_back(auditRecord);
                  });

    // bytes that the journal skipped are damaged records, which the chain finds as a gap
    return true;
}

/*
 * Count the sagas of a saga log whose last state is not an end, and get false when the log can not be read.
 */
[[nodiscard]] bool getOpenSagaCount(const std::string &path, uint64_t &openSagaCount)
{
    // the log must read, an absent log is an empty one
    openSagaCount = 0;
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    if (!getFileExisting(path)) {
        return true;
    }
    if (!MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount)) {
        return false;
    }

    // bytes without one intact record are no journal, whereas a torn record is normal after a kill
    if (journalRecords.empty() && skippedByteCount != 0) {
        return false;
    }

    // the last state of every saga counts
    std::map<uint64_t, ClearingSaga::SagaStateType> lastStates;
    std::for_each(journalRecords.cbegin(),
                  journalRecords.cend(),
                  [&lastStates](const MessageJournal::JournalRecord &journalRecord) {
                      if (LedgerDefinitions::toLedgerRecordType(journalRecord.recordType)
                          != LedgerDefinitions::LedgerRecordType::SAGA_STATE) {
                          return;
                      }
                      ClearingSaga::SagaRecord sagaRecord;
                      if (ClearingSaga::readSagaRecord(journalRecord.payload.data(),
                                                       journalRecord.payload.size(),
                                                       sagaRecord)) {
                          lastStates[sagaRecord.sagaId] = sagaRecord.sagaStateType;
                      }
                  });
    openSagaCount = static_cast<uint64_t>(
        std::count_if(lastStates.cbegin(),
                      lastStates.cend(),
                      [](const std::pair<const uint64_t, ClearingSaga::SagaStateType> &lastState) {
                          return lastState.second != ClearingSaga::SagaStateType::SETTLED
                                 && lastState.second != ClearingSaga::SagaStateType::REVERSED
                                 && lastState.second != ClearingSaga::SagaStateType::FAILED;
                      }));

    // saga log read successfully
    return true;
}

/*
 * Replay a sealed record of an audit store into a database in one transaction.
 */
[[nodiscard]] bool replayRecord(LedgerDatabase::LedgerDatabase &ledgerDatabase,
                                const LedgerMessages::AuditRecord &auditRecord)
{
    // entry must decode
    const std::vector<uint8_t> &entryBytes = auditRecord.getEntryBytes();
    const LedgerMessages::AuditEntry auditEntry(entryBytes.data(), entryBytes.size());
    if (!auditEntry.getValid()) {
        return false;
    }

    // the book needs the accounts that the entry touches, and the hold that a settlement or a release ends
    const AccountBook::BookEntry &bookEntry = auditEntry.getBookEntry();
    const bool endingHold = bookEntry.entryKindType == LedgerDefinitions::EntryKindType::SETTLE
                            || bookEntry.entryKindType == LedgerDefinitions::EntryKindType::RELEASE;
    std::set<std::string> accountNames;
    std::for_each(bookEntry.postings.cbegin(),
                  bookEntry.postings.cend(),
                  [&accountNames](const AccountBook::Posting &posting) {
                      accountNames.insert(posting.accountName);
                  });
    if (!bookEntry.accountName.empty()) {
        accountNames.insert(bookEntry.accountName);
    }
    AccountBook::AccountBook accountBook;
    if (endingHold) {
        if (ledgerDatabase.loadHold(bookEntry.holdKey, accountBook)
            != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            return false;
        }
        accountNames.erase(bookEntry.accountName);
    }
    const std::vector<std::string> accountNameList(accountNames.cbegin(), accountNames.cend());
    if (ledgerDatabase.loadAccounts(accountNameList, accountBook)
        != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        return false;
    }

    // the entry must apply to the book, as it did when it was posted
    if (accountBook.applyEntry(bookEntry) != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return false;
    }

    // the entry and its record go into the database in one transaction
    if (ledgerDatabase.beginTransaction() != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        return false;
    }
    const bool stored = ledgerDatabase.storeAuditedEntry(auditEntry, auditRecord, accountBook)
                            == LedgerDatabase::DatabaseStatusType::SUCCEEDED
                        && ledgerDatabase.commitTransaction()
                               == LedgerDatabase::DatabaseStatusType::SUCCEEDED;
    if (!stored) {
        ledgerDatabase.rollbackTransaction();
    }

    // expose the result
    return stored;
}

/*
 * Get the line of an invariant for the report of the load and the end-to-end scripts.
 */
[[nodiscard]] std::string getInvariantLine(const std::string &name,
                                           const bool passed,
                                           const std::string &detail)
{
    // expose the line
    return "invariant,ledger," + name + "," + (passed ? "ok" : "FAILED") + "," + detail;
}

/*
 * Get the Z85 text of the public key in a file, false when the file holds no valid key.
 */
[[nodiscard]] bool readPublicKeyFile(const std::string &path, std::string &publicKey)
{
    // the first line must be a key of the right size and alphabet
    return readFirstLine(path, publicKey)
           && CurveKeys::getKeyStatusType(publicKey) == CurveKeys::KeyStatusType::VALID;
}

} // namespace

std::string_view fromAdminCommandType(const AdminCommandType adminCommandType)
{
    switch (adminCommandType) {
    case AdminCommandType::KEYGEN: {
        return {"keygen"};
    }
    case AdminCommandType::ADD_CLIENT_KEY: {
        return {"add-client-key"};
    }
    case AdminCommandType::REVOKE: {
        return {"revoke"};
    }
    case AdminCommandType::ADD_USER: {
        return {"add-user"};
    }
    case AdminCommandType::VERIFY_AUDIT: {
        return {"verify-audit"};
    }
    case AdminCommandType::BACKUP: {
        return {"backup"};
    }
    case AdminCommandType::RESTORE: {
        return {"restore"};
    }
    case AdminCommandType::CHECK: {
        return {"check"};
    }
    case AdminCommandType::UNKNOWN:
    default: {
        return {};
    }
    }
}

AdminCommandType toAdminCommandType(const std::string_view adminCommandType)
{
    if (adminCommandType == std::string_view("keygen")) {
        return AdminCommandType::KEYGEN;
    }
    if (adminCommandType == std::string_view("add-client-key")) {
        return AdminCommandType::ADD_CLIENT_KEY;
    }
    if (adminCommandType == std::string_view("revoke")) {
        return AdminCommandType::REVOKE;
    }
    if (adminCommandType == std::string_view("add-user")) {
        return AdminCommandType::ADD_USER;
    }
    if (adminCommandType == std::string_view("verify-audit")) {
        return AdminCommandType::VERIFY_AUDIT;
    }
    if (adminCommandType == std::string_view("backup")) {
        return AdminCommandType::BACKUP;
    }
    if (adminCommandType == std::string_view("restore")) {
        return AdminCommandType::RESTORE;
    }
    if (adminCommandType == std::string_view("check")) {
        return AdminCommandType::CHECK;
    }
    return AdminCommandType::UNKNOWN;
}

std::string_view fromAdminOptionType(const AdminOptionType adminOptionType)
{
    switch (adminOptionType) {
    case AdminOptionType::DIRECTORY: {
        return {"--directory"};
    }
    case AdminOptionType::NAME: {
        return {"--name"};
    }
    case AdminOptionType::ROLE: {
        return {"--role"};
    }
    case AdminOptionType::DATABASE: {
        return {"--database"};
    }
    case AdminOptionType::PASSWORD_FILE: {
        return {"--password-file"};
    }
    case AdminOptionType::TO: {
        return {"--to"};
    }
    case AdminOptionType::FROM: {
        return {"--from"};
    }
    case AdminOptionType::REPLAY: {
        return {"--replay"};
    }
    case AdminOptionType::JOURNAL: {
        return {"--journal"};
    }
    case AdminOptionType::UNKNOWN:
    default: {
        return {};
    }
    }
}

AdminOptionType toAdminOptionType(const std::string_view adminOptionType)
{
    if (adminOptionType == std::string_view("--directory")) {
        return AdminOptionType::DIRECTORY;
    }
    if (adminOptionType == std::string_view("--name")) {
        return AdminOptionType::NAME;
    }
    if (adminOptionType == std::string_view("--role")) {
        return AdminOptionType::ROLE;
    }
    if (adminOptionType == std::string_view("--database")) {
        return AdminOptionType::DATABASE;
    }
    if (adminOptionType == std::string_view("--password-file")) {
        return AdminOptionType::PASSWORD_FILE;
    }
    if (adminOptionType == std::string_view("--to")) {
        return AdminOptionType::TO;
    }
    if (adminOptionType == std::string_view("--from")) {
        return AdminOptionType::FROM;
    }
    if (adminOptionType == std::string_view("--replay")) {
        return AdminOptionType::REPLAY;
    }
    if (adminOptionType == std::string_view("--journal")) {
        return AdminOptionType::JOURNAL;
    }
    return AdminOptionType::UNKNOWN;
}

void addOptions(CommandLine::CommandLine &commandLine)
{
    // the command comes first, its arguments follow
    static constexpr size_t minimumArgumentCount = 1;
    static constexpr size_t maximumArgumentCount = 3;
    commandLine.setArguments("COMMAND [ARGUMENT...]", minimumArgumentCount, maximumArgumentCount);

    // options of the key commands
    commandLine.addTextOption(fromAdminOptionType(AdminOptionType::DIRECTORY),
                              "DIR",
                              "key directory of keygen, add-client-key and revoke",
                              LedgerSettings::DEFAULT_KEY_DIRECTORY);
    commandLine
        .addTextOption(fromAdminOptionType(AdminOptionType::NAME),
                       "NAME",
                       "name of the key pair that keygen writes, NAME.key and NAME.key_secret",
                       LedgerSettings::SERVER_KEY_NAME);
    commandLine.addTextOption(fromAdminOptionType(AdminOptionType::ROLE),
                              "ROLE",
                              "role that add-client-key gives the key",
                              "client",
                              std::vector<std::string>({"client", "auditor", "clearing"}));

    // options of the database commands
    commandLine.addTextOption(fromAdminOptionType(AdminOptionType::DATABASE),
                              "FILE",
                              "database file, a comma list of the shard databases for check",
                              LedgerSettings::DEFAULT_DATABASE_PATH);
    commandLine.addTextOption(fromAdminOptionType(AdminOptionType::PASSWORD_FILE),
                              "FILE",
                              "file with the password of add-user, the standard input without it",
                              std::string());
    commandLine.addTextOption(fromAdminOptionType(AdminOptionType::TO),
                              "FILE",
                              "target file of backup and restore",
                              std::string());
    commandLine.addTextOption(fromAdminOptionType(AdminOptionType::FROM),
                              "FILE",
                              "backup file that restore copies",
                              std::string());
    commandLine.addTextOption(fromAdminOptionType(AdminOptionType::REPLAY),
                              "FILE",
                              "audit store whose records restore replays after the backup",
                              std::string());
    commandLine.addTextOption(fromAdminOptionType(AdminOptionType::JOURNAL),
                              "FILE",
                              "audit store of verify-audit, or the saga log of check",
                              std::string());

    // commands of the usage text
    commandLine.addNote("commands:");
    commandLine.addNote(
        "  keygen                        write a key pair, and the session key when it is missing");
    commandLine.addNote(
        "  add-client-key NAME FILE      allow the public key of FILE as NAME with --role");
    commandLine.addNote("  revoke NAME                   remove NAME from the allow-list");
    commandLine.addNote(
        "  add-user NAME                 store a user with the hash of its password");
    commandLine.addNote(
        "  verify-audit                  verify the audit chain of --database or --journal");
    commandLine.addNote(
        "  backup                        copy --database to --to while servers write");
    commandLine.addNote(
        "  restore                       copy --from to --to and replay --replay after it");
    commandLine.addNote(
        "  check                         print the invariant lines of --database and --journal");
}

LedgerAdmin::LedgerAdmin(const Clock::Clock &clock)
    : clock(clock)
    , outputLines()
{}

LedgerAdmin::~LedgerAdmin() {}

int LedgerAdmin::run(const CommandLine::CommandLine &commandLine)
{
    // libsodium must be ready for the keys and the hashes
    if (!Crypto::initialize()) {
        // warn the user
        Utils::logWarning("Ledger admin can not initialize libsodium");

        // do not proceed further
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // command must be known
    const std::vector<std::string> &arguments = commandLine.getArguments();
    if (arguments.empty()) {
        return commandLine.refuse("a command is needed");
    }
    const AdminCommandType adminCommandType = toAdminCommandType(arguments.at(0));
    if (adminCommandType == AdminCommandType::UNKNOWN) {
        return commandLine.refuse("unknown command: " + arguments.at(0));
    }

    // the command takes its own number of arguments
    size_t argumentCount = 1;
    if (adminCommandType == AdminCommandType::ADD_CLIENT_KEY) {
        argumentCount = 3;
    } else if (adminCommandType == AdminCommandType::REVOKE
               || adminCommandType == AdminCommandType::ADD_USER) {
        argumentCount = 2;
    }
    if (arguments.size() != argumentCount) {
        return commandLine.refuse("the command " + arguments.at(0) + " takes "
                                  + std::to_string(argumentCount - 1) + " arguments");
    }

    // notify the user
    const std::string debugMessage = "Ledger admin runs " + arguments.at(0) + " at wall time "
                                     + std::to_string(this->clock.getWallTime().count());
    Utils::logDebug(debugMessage);

    // run the command
    const std::string keyDirectory = commandLine.getText(
        fromAdminOptionType(AdminOptionType::DIRECTORY));
    const std::string databasePath = commandLine.getText(
        fromAdminOptionType(AdminOptionType::DATABASE));
    const std::string targetPath = commandLine.getText(fromAdminOptionType(AdminOptionType::TO));
    const std::string sourcePath = commandLine.getText(fromAdminOptionType(AdminOptionType::FROM));
    const std::string journalPath = commandLine.getText(
        fromAdminOptionType(AdminOptionType::JOURNAL));
    switch (adminCommandType) {
    case AdminCommandType::KEYGEN: {
        return this->runKeygen(keyDirectory,
                               commandLine.getText(fromAdminOptionType(AdminOptionType::NAME)));
    }
    case AdminCommandType::ADD_CLIENT_KEY: {
        const LedgerDefinitions::LedgerRoleType ledgerRoleType = LedgerDefinitions::toLedgerRoleType(
            commandLine.getText(fromAdminOptionType(AdminOptionType::ROLE)));
        return this->runAddClientKey(keyDirectory, arguments.at(1), arguments.at(2), ledgerRoleType);
    }
    case AdminCommandType::REVOKE: {
        return this->runRevoke(keyDirectory, arguments.at(1));
    }
    case AdminCommandType::ADD_USER: {
        // the password comes from a file or the standard input, never from the command line
        std::string password;
        if (!readFirstLine(commandLine.getText(fromAdminOptionType(AdminOptionType::PASSWORD_FILE)),
                           password)) {
            this->printLine("add-user failed: the password can not be read");
            return CommonSettings::FAILED_EXIT_CODE;
        }
        const int exitCode = this->runAddUser(databasePath, arguments.at(1), password);
        std::fill(password.begin(), password.end(), '\0');
        return exitCode;
    }
    case AdminCommandType::VERIFY_AUDIT: {
        const bool storeGiven = commandLine.getGiven(fromAdminOptionType(AdminOptionType::JOURNAL));
        return this->runVerifyAudit(storeGiven ? std::string() : databasePath,
                                    storeGiven ? journalPath : std::string());
    }
    case AdminCommandType::BACKUP: {
        if (targetPath.empty()) {
            return commandLine.refuse("backup needs --to");
        }
        return this->runBackup(databasePath, targetPath);
    }
    case AdminCommandType::RESTORE: {
        if (targetPath.empty() || sourcePath.empty()) {
            return commandLine.refuse("restore needs --from and --to");
        }
        return this->runRestore(sourcePath,
                                targetPath,
                                commandLine.getText(fromAdminOptionType(AdminOptionType::REPLAY)));
    }
    case AdminCommandType::CHECK: {
        return this->runCheck(getListParts(databasePath), journalPath);
    }
    case AdminCommandType::UNKNOWN:
    default: {
        return commandLine.refuse("unknown command: " + arguments.at(0));
    }
    }
}

int LedgerAdmin::runKeygen(const std::string &keyDirectory, const std::string &keyName)
{
    // a key pair is never overwritten
    const KeyStore::KeyStore keyStore(keyDirectory);
    std::string existingKey;
    const CurveKeys::KeyStatusType existingStatusType = keyStore.loadPublicKey(keyName, existingKey);
    if (existingStatusType == CurveKeys::KeyStatusType::WRONG_NAME) {
        this->printLine("keygen refused: the name " + keyName
                        + " may hold letters, digits, minus and underscore only");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    if (existingStatusType != CurveKeys::KeyStatusType::NOT_FOUND
        || getFileExisting(keyStore.getSecretKeyPath(keyName))) {
        this->printLine("keygen refused: the key pair " + keyName + " exists already in "
                        + keyDirectory);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // generate and store the key pair
    CurveKeyPair::CurveKeyPair curveKeyPair;
    CurveKeys::KeyStatusType keyStatusType = CurveKeys::generate(curveKeyPair);
    if (keyStatusType == CurveKeys::KeyStatusType::VALID) {
        keyStatusType = keyStore.saveKeyPair(keyName, curveKeyPair);
    }
    std::fill(curveKeyPair.secretKey.begin(), curveKeyPair.secretKey.end(), '\0');
    if (keyStatusType != CurveKeys::KeyStatusType::VALID) {
        this->printLine("keygen failed: the key pair " + keyName + " is not written ("
                        + std::string(CurveKeys::fromKeyStatusType(keyStatusType))
                        + "), the directory " + keyDirectory + " must exist");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    this->printLine("key pair written: " + keyStore.getPublicKeyPath(keyName) + " and "
                    + keyStore.getSecretKeyPath(keyName));

    // the session key belongs to the directory and is written once
    const std::string sessionKeyPath = LedgerAccess::getSessionKeyPath(keyDirectory);
    if (getFileExisting(sessionKeyPath)) {
        this->printLine("session key kept: " + sessionKeyPath);
        return CommonSettings::SUCCEEDED_EXIT_CODE;
    }
    std::vector<uint8_t> sessionKey = Crypto::getRandomBytes(LedgerDefinitions::SESSION_KEY_SIZE);
    const bool written = LedgerAccess::writeSessionKey(sessionKeyPath, sessionKey);
    std::fill(sessionKey.begin(), sessionKey.end(), static_cast<uint8_t>(0));
    if (!written) {
        this->printLine("keygen failed: the session key " + sessionKeyPath + " is not written");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    this->printLine("session key written: " + sessionKeyPath);

    // keys generated successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int LedgerAdmin::runAddClientKey(const std::string &keyDirectory,
                                 const std::string &keyName,
                                 const std::string &publicKeyPath,
                                 const LedgerDefinitions::LedgerRoleType ledgerRoleType)
{
    // role must be known
    if (ledgerRoleType == LedgerDefinitions::LedgerRoleType::UNKNOWN) {
        this->printLine("add-client-key refused: the role is unknown");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // name must be valid and the file must hold a valid public key
    const KeyStore::KeyStore keyStore(keyDirectory);
    std::string existingKey;
    const CurveKeys::KeyStatusType existingStatusType = keyStore.loadPublicKey(keyName, existingKey);
    if (existingStatusType == CurveKeys::KeyStatusType::WRONG_NAME) {
        this->printLine("add-client-key refused: the name " + keyName
                        + " may hold letters, digits, minus and underscore only");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    std::string publicKey;
    if (!readPublicKeyFile(publicKeyPath, publicKey)) {
        this->printLine("add-client-key refused: " + publicKeyPath + " holds no valid public key");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // a key file of the name is never replaced, neither by another key nor over a damaged file
    if (existingStatusType == CurveKeys::KeyStatusType::VALID && existingKey != publicKey) {
        this->printLine("add-client-key refused: the name " + keyName
                        + " holds another public key already");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    if (existingStatusType != CurveKeys::KeyStatusType::VALID
        && existingStatusType != CurveKeys::KeyStatusType::NOT_FOUND) {
        this->printLine("add-client-key refused: the key file " + keyStore.getPublicKeyPath(keyName)
                        + " exists and holds no valid key ("
                        + std::string(CurveKeys::fromKeyStatusType(existingStatusType)) + ")");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    if (existingStatusType == CurveKeys::KeyStatusType::NOT_FOUND
        && !writeFirstLine(keyStore.getPublicKeyPath(keyName), publicKey)) {
        this->printLine("add-client-key failed: " + keyStore.getPublicKeyPath(keyName)
                        + " is not written");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the allow-list gets the line of the role and the name
    const std::string accessListPath = LedgerAccess::getAccessListPath(keyDirectory);
    std::vector<LedgerAccess::AccessEntry> accessEntries;
    if (!LedgerAccess::readAccessList(accessListPath, accessEntries)) {
        this->printLine("add-client-key failed: the allow-list " + accessListPath
                        + " can not be read");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    const std::vector<LedgerAccess::AccessEntry>::const_iterator iterator
        = std::find_if(accessEntries.cbegin(),
                       accessEntries.cend(),
                       [&keyName](const LedgerAccess::AccessEntry &accessEntry) {
                           return accessEntry.keyName == keyName;
                       });
    if (iterator != accessEntries.cend()) {
        const bool sameRole = iterator->ledgerRoleType == ledgerRoleType;
        this->printLine(sameRole ? "key allowed already: " + keyName
                                 : "add-client-key refused: " + keyName + " is allowed as "
                                       + std::string(LedgerDefinitions::fromLedgerRoleType(
                                           iterator->ledgerRoleType)));
        return sameRole ? CommonSettings::SUCCEEDED_EXIT_CODE : CommonSettings::FAILED_EXIT_CODE;
    }
    LedgerAccess::AccessEntry accessEntry;
    accessEntry.ledgerRoleType = ledgerRoleType;
    accessEntry.keyName = keyName;
    accessEntries.push_back(accessEntry);
    if (!LedgerAccess::writeAccessList(accessListPath, accessEntries)) {
        this->printLine("add-client-key failed: the allow-list " + accessListPath
                        + " is not written");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    this->printLine("key allowed: " + keyName + " as "
                    + std::string(LedgerDefinitions::fromLedgerRoleType(ledgerRoleType)));

    // key added successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int LedgerAdmin::runRevoke(const std::string &keyDirectory, const std::string &keyName)
{
    // the name must be on the allow-list
    const std::string accessListPath = LedgerAccess::getAccessListPath(keyDirectory);
    std::vector<LedgerAccess::AccessEntry> accessEntries;
    if (!LedgerAccess::readAccessList(accessListPath, accessEntries)) {
        this->printLine("revoke failed: the allow-list " + accessListPath + " can not be read");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    const size_t knownCount = accessEntries.size();
    accessEntries.erase(std::remove_if(accessEntries.begin(),
                                       accessEntries.end(),
                                       [&keyName](const LedgerAccess::AccessEntry &accessEntry) {
                                           return accessEntry.keyName == keyName;
                                       }),
                        accessEntries.end());
    if (accessEntries.size() == knownCount) {
        this->printLine("revoke refused: " + keyName + " is not on the allow-list");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // write the shorter list
    if (!LedgerAccess::writeAccessList(accessListPath, accessEntries)) {
        this->printLine("revoke failed: the allow-list " + accessListPath + " is not written");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    this->printLine("key revoked: " + keyName + ", the servers refuse it from their next start");

    // key revoked successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int LedgerAdmin::runAddUser(const std::string &databasePath,
                            const std::string &userName,
                            const std::string &password)
{
    // user name must be a short word
    static constexpr std::string_view allowedCharacters
        = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.";
    const bool nameValid = !userName.empty()
                           && userName.size() <= LedgerSettings::MAXIMUM_USER_NAME_LENGTH
                           && std::all_of(userName.cbegin(),
                                          userName.cend(),
                                          [](const char character) {
                                              return allowedCharacters.find(character)
                                                     != std::string_view::npos;
                                          });
    if (!nameValid) {
        this->printLine("add-user refused: the user name is empty, too long or holds a "
                        "character outside letters, digits, minus, underscore and dot");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // password must have an allowed length, it is never printed
    if (password.size() < LedgerSettings::MINIMUM_PASSWORD_LENGTH
        || password.size() > LedgerSettings::MAXIMUM_PASSWORD_LENGTH) {
        this->printLine("add-user refused: the password needs "
                        + std::to_string(LedgerSettings::MINIMUM_PASSWORD_LENGTH) + " to "
                        + std::to_string(LedgerSettings::MAXIMUM_PASSWORD_LENGTH) + " bytes");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the hash is the only thing that is stored
    std::string passwordHash;
    if (!Crypto::hashPassword(password, passwordHash)) {
        this->printLine("add-user failed: the password can not be hashed");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the users live in the database of the first shard, a new file is created for it
    std::unique_ptr<LedgerDatabase::LedgerDatabase> ledgerDatabase;
    if (!openDatabase(databasePath, true, 0, ledgerDatabase)) {
        this->printLine("add-user failed: the database " + databasePath + " can not be opened");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    bool stored = ledgerDatabase->beginTransaction()
                  == LedgerDatabase::DatabaseStatusType::SUCCEEDED;
    if (stored) {
        stored = ledgerDatabase->storeUser(userName, passwordHash)
                     == LedgerDatabase::DatabaseStatusType::SUCCEEDED
                 && ledgerDatabase->commitTransaction()
                        == LedgerDatabase::DatabaseStatusType::SUCCEEDED;
        if (!stored) {
            ledgerDatabase->rollbackTransaction();
        }
    }
    ledgerDatabase->close();
    if (!stored) {
        this->printLine("add-user failed: the user " + userName + " is not stored");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    this->printLine("user stored: " + userName);

    // user stored successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int LedgerAdmin::runVerifyAudit(const std::string &databasePath, const std::string &journalPath)
{
    // verify the outbox of a database
    if (journalPath.empty()) {
        std::unique_ptr<LedgerDatabase::LedgerDatabase> ledgerDatabase;
        if (!openDatabase(databasePath, false, 0, ledgerDatabase)) {
            this->printLine("verify-audit failed: the database " + databasePath
                            + " can not be opened");
            return CommonSettings::FAILED_EXIT_CODE;
        }
        uint64_t recordCount = 0;
        uint64_t brokenSequence = 0;
        const bool valid = verifyOutbox(*ledgerDatabase, recordCount, brokenSequence);
        ledgerDatabase->close();
        this->printLine(valid ? "chain valid: " + std::to_string(recordCount) + " records"
                              : "chain broken at record " + std::to_string(brokenSequence));
        return valid ? CommonSettings::SUCCEEDED_EXIT_CODE : CommonSettings::FAILED_EXIT_CODE;
    }

    // verify the store of an auditor, the chain of every shard in it
    std::map<std::string, std::vector<LedgerMessages::AuditRecord>> shardRecords;
    if (!readAuditStore(journalPath, shardRecords)) {
        this->printLine("verify-audit failed: the audit store " + journalPath + " can not be read");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    uint64_t recordCount = 0;
    uint64_t brokenSequence = 0;
    bool valid = true;
    std::map<std::string, std::vector<LedgerMessages::AuditRecord>>::const_iterator iterator
        = shardRecords.cbegin();
    while (valid && iterator != shardRecords.cend()) {
        // a record that does not decode has no shard and breaks the chain at record 0
        AuditChain::AuditChain auditChain(iterator->first);
        valid = !iterator->first.empty()
                && verifyRecords(iterator->second, auditChain, brokenSequence);
        recordCount += auditChain.getHeadSequence();
        ++iterator;
    }
    this->printLine(valid ? "chain valid: " + std::to_string(recordCount) + " records"
                          : "chain broken at record " + std::to_string(brokenSequence));

    // store verified
    return valid ? CommonSettings::SUCCEEDED_EXIT_CODE : CommonSettings::FAILED_EXIT_CODE;
}

int LedgerAdmin::runBackup(const std::string &databasePath, const std::string &targetPath)
{
    // a backup file is never overwritten
    if (getFileExisting(targetPath)) {
        this->printLine("backup refused: " + targetPath + " exists already");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // copy the database through the online backup API while the servers write
    std::unique_ptr<LedgerDatabase::LedgerDatabase> ledgerDatabase;
    if (!openDatabase(databasePath, false, 0, ledgerDatabase)) {
        this->printLine("backup failed: the database " + databasePath + " can not be opened");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    const LedgerDatabase::DatabaseStatusType backupStatusType = ledgerDatabase->backup(targetPath);
    ledgerDatabase->close();
    if (backupStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        this->printLine("backup failed: "
                        + std::string(LedgerDatabase::fromDatabaseStatusType(backupStatusType)));
        removeDatabaseFiles(targetPath);
        return CommonSettings::FAILED_EXIT_CODE;
    }
    this->printLine("backup written: " + targetPath);

    // the copy must hold a valid chain
    std::unique_ptr<LedgerDatabase::LedgerDatabase> backupDatabase;
    if (!openDatabase(targetPath, false, 0, backupDatabase)) {
        this->printLine("backup failed: the copy " + targetPath + " can not be opened");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    uint64_t recordCount = 0;
    uint64_t brokenSequence = 0;
    const bool valid = verifyOutbox(*backupDatabase, recordCount, brokenSequence);
    backupDatabase->close();
    this->printLine(valid ? "chain valid: " + std::to_string(recordCount) + " records"
                          : "chain broken at record " + std::to_string(brokenSequence));

    // backup taken
    return valid ? CommonSettings::SUCCEEDED_EXIT_CODE : CommonSettings::FAILED_EXIT_CODE;
}

int LedgerAdmin::runRestore(const std::string &backupPath,
                            const std::string &targetPath,
                            const std::string &replayPath)
{
    // the backup is copied to a new file, which is never an existing database
    if (!getFileExisting(backupPath)) {
        this->printLine("restore failed: the backup " + backupPath + " does not exist");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    if (getFileExisting(targetPath) || !copyFile(backupPath, targetPath)) {
        this->printLine("restore refused: " + targetPath + " exists or can not be written");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    std::unique_ptr<LedgerDatabase::LedgerDatabase> ledgerDatabase;
    if (!openDatabase(targetPath, false, 0, ledgerDatabase)) {
        this->printLine("restore failed: the copy " + targetPath + " is no ledger database");
        removeDatabaseFiles(targetPath);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the chain of the restored file resumes at the head of the backup
    uint64_t headSequence = 0;
    std::vector<uint8_t> headHash;
    if (ledgerDatabase->getAuditHead(headSequence, headHash)
        != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        this->printLine("restore failed: the audit head of the backup can not be read");
        ledgerDatabase->close();
        removeDatabaseFiles(targetPath);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the records of the store after the head are replayed, the ones at or below it never
    uint64_t replayedCount = 0;
    uint64_t brokenSequence = 0;
    bool replayed = true;
    if (!replayPath.empty()) {
        std::map<std::string, std::vector<LedgerMessages::AuditRecord>> shardRecords;
        if (!readAuditStore(replayPath, shardRecords)) {
            this->printLine("restore failed: the audit store " + replayPath + " can not be read");
            ledgerDatabase->close();
            removeDatabaseFiles(targetPath);
            return CommonSettings::FAILED_EXIT_CODE;
        }
        const std::vector<LedgerMessages::AuditRecord> &auditRecords
            = shardRecords[ledgerDatabase->getShardName()];
        AuditChain::AuditChain auditChain(ledgerDatabase->getShardName());
        auditChain.reset(headSequence, headHash);
        size_t recordIndex = 0;
        while (replayed && recordIndex < auditRecords.size()) {
            const LedgerMessages::AuditRecord &auditRecord = auditRecords.at(recordIndex);
            const uint64_t recordSequence = getRecordSequence(auditRecord);
            if (recordSequence > headSequence) {
                // a copy of the replayed head is skipped, a record that does not chain or apply breaks the chain
                const uint64_t expectedSequence = auditChain.getHeadSequence() + 1;
                const AuditChain::ChainStatusType chainStatusType = auditChain.verify(auditRecord);
                const bool headCopy = chainStatusType == AuditChain::ChainStatusType::DUPLICATE
                                      && recordSequence == auditChain.getHeadSequence();
                if (chainStatusType == AuditChain::ChainStatusType::VALID
                    && replayRecord(*ledgerDatabase, auditRecord)) {
                    ++replayedCount;
                } else if (!headCopy) {
                    replayed = false;
                    brokenSequence = expectedSequence;
                }
            }

            // the record at the head must be the one of the backup
            else if (recordSequence == headSequence
                     && !Crypto::getEqual(auditRecord.getRecordHash(), headHash)) {
                replayed = false;
                brokenSequence = recordSequence;
            }
            ++recordIndex;
        }
    }
    this->printLine("records replayed: " + std::to_string(replayedCount));
    if (!replayed) {
        this->printLine("chain broken at record " + std::to_string(brokenSequence));
        ledgerDatabase->close();
        removeDatabaseFiles(targetPath);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the chain and the money of the restored file must hold
    uint64_t recordCount = 0;
    const bool valid = verifyOutbox(*ledgerDatabase, recordCount, brokenSequence);
    this->printLine(valid ? "chain valid: " + std::to_string(recordCount) + " records"
                          : "chain broken at record " + std::to_string(brokenSequence));
    std::map<std::string, int64_t> currencyTotals;
    const bool conserved = ledgerDatabase->getCurrencyTotals(currencyTotals)
                               == LedgerDatabase::DatabaseStatusType::SUCCEEDED
                           && std::all_of(currencyTotals.cbegin(),
                                          currencyTotals.cend(),
                                          [](const std::pair<const std::string, int64_t> &total) {
                                              return total.second == 0;
                                          });
    this->printLine(conserved ? "money conserved: yes" : "money conserved: NO");
    ledgerDatabase->close();

    // restore finished
    return valid && conserved ? CommonSettings::SUCCEEDED_EXIT_CODE
                              : CommonSettings::FAILED_EXIT_CODE;
}

int LedgerAdmin::runCheck(const std::vector<std::string> &databasePaths,
                          const std::string &journalPath)
{
    // open every database of the shards, the list position is the expected shard and a shard counts once
    std::vector<std::unique_ptr<LedgerDatabase::LedgerDatabase>> ledgerDatabases;
    std::set<std::string> shardNames;
    std::string openFailure;
    std::for_each(databasePaths.cbegin(),
                  databasePaths.cend(),
                  [&ledgerDatabases, &shardNames, &openFailure](const std::string &databasePath) {
                      std::unique_ptr<LedgerDatabase::LedgerDatabase> ledgerDatabase;
                      if (!openDatabase(databasePath,
                                        false,
                                        ledgerDatabases.size(),
                                        ledgerDatabase)) {
                          openFailure = "database " + databasePath + " can not be opened";
                          return;
                      }
                      if (!shardNames.insert(ledgerDatabase->getShardName()).second) {
                          openFailure = "database " + databasePath + " repeats "
                                        + ledgerDatabase->getShardName();
                          ledgerDatabase->close();
                          return;
                      }
                      ledgerDatabases.emplace_back(ledgerDatabase.release());
                  });
    if (!openFailure.empty() || ledgerDatabases.empty()) {
        const std::string detail = openFailure.empty() ? "no database is given" : openFailure;
        this->printLine(getInvariantLine("money conserved", false, detail));
        this->printLine(getInvariantLine("no transfer applied twice", false, detail));
        this->printLine(getInvariantLine("audit chain valid", false, detail));
        this->printLine(getInvariantLine("no saga left open", false, detail));
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the sagas of the log and the holds of the shards tell whether money is in flight
    uint64_t openSagaCount = 0;
    const bool sagaLogRead = getOpenSagaCount(journalPath, openSagaCount);
    uint64_t openHoldCount = 0;
    std::string holdFailure;
    std::for_each(ledgerDatabases.cbegin(),
                  ledgerDatabases.cend(),
                  [&openHoldCount,
                   &holdFailure](const std::unique_ptr<LedgerDatabase::LedgerDatabase> &database) {
                      uint64_t shardHoldCount = 0;
                      if (database->getOpenHoldCount(shardHoldCount)
                          != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
                          holdFailure += " " + database->getShardName() + " holds unreadable;";
                          return;
                      }
                      openHoldCount += shardHoldCount;
                  });
    const bool holdsRead = holdFailure.empty();
    const bool moneyInFlight = !holdsRead || openSagaCount != 0 || openHoldCount != 0;

    // the balances of every currency sum to zero in every shard, holds that can not be read fail the line
    std::string moneyDetail = holdFailure;
    bool moneyConserved = holdsRead;
    std::set<std::string> currencyCodes;
    std::for_each(ledgerDatabases.cbegin(),
                  ledgerDatabases.cend(),
                  [&moneyConserved, &moneyDetail, &currencyCodes](
                      const std::unique_ptr<LedgerDatabase::LedgerDatabase> &database) {
                      std::map<std::string, int64_t> currencyTotals;
                      if (database->getCurrencyTotals(currencyTotals)
                          != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
                          moneyConserved = false;
                          moneyDetail += " " + database->getShardName() + " totals unreadable;";
                          return;
                      }
                      std::for_each(currencyTotals.cbegin(),
                                    currencyTotals.cend(),
                                    [&moneyConserved, &moneyDetail, &currencyCodes, &database](
                                        const std::pair<const std::string, int64_t> &total) {
                                        currencyCodes.insert(total.first);
                                        if (total.second != 0) {
                                            moneyConserved = false;
                                            moneyDetail += " " + database->getShardName() + " "
                                                           + total.first + " sums to "
                                                           + std::to_string(total.second) + ";";
                                        }
                                    });
                  });

    // the clearing accounts of all shards sum to zero when no money is in flight
    if (!moneyInFlight) {
        std::for_each(
            currencyCodes.cbegin(),
            currencyCodes.cend(),
            [&ledgerDatabases, &moneyConserved, &moneyDetail](const std::string &currencyCode) {
                int64_t clearingTotal = 0;
                std::for_each(ledgerDatabases.cbegin(),
                              ledgerDatabases.cend(),
                              [&clearingTotal, &currencyCode](
                                  const std::unique_ptr<LedgerDatabase::LedgerDatabase> &database) {
                                  AccountBook::AccountState accountState;
                                  if (database->getAccountState(AccountBook::getClearingAccountName(
                                                                    currencyCode),
                                                                accountState)
                                      == LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
                                      clearingTotal += accountState.balance;
                                  }
                              });
                if (clearingTotal != 0) {
                    moneyConserved = false;
                    moneyDetail += " clearing " + currencyCode + " sums to "
                                   + std::to_string(clearingTotal) + ";";
                }
            });
    }
    const std::string shardsText = std::to_string(ledgerDatabases.size()) + " shards";
    this->printLine(
        getInvariantLine("money conserved",
                         moneyConserved,
                         moneyConserved
                             ? (moneyInFlight
                                    ? shardsText
                                          + ", every currency sums to zero, clearing accounts "
                                            "not compared while money is in flight"
                                    : shardsText
                                          + ", every currency sums to zero, clearing accounts "
                                            "sum to zero")
                             : shardsText + "," + moneyDetail));

    // no request posted two entries
    uint64_t repeatedCount = 0;
    bool repeatedRead = true;
    std::for_each(ledgerDatabases.cbegin(),
                  ledgerDatabases.cend(),
                  [&repeatedCount,
                   &repeatedRead](const std::unique_ptr<LedgerDatabase::LedgerDatabase> &database) {
                      uint64_t shardRepeatedCount = 0;
                      if (database->getRepeatedRequestCount(shardRepeatedCount)
                          == LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
                          repeatedCount += shardRepeatedCount;
                      } else {
                          repeatedRead = false;
                      }
                  });
    this->printLine(getInvariantLine("no transfer applied twice",
                                     repeatedRead && repeatedCount == 0,
                                     repeatedRead ? std::to_string(repeatedCount)
                                                        + " requests posted more than one entry"
                                                  : "the entries can not be read"));

    // the chain of every outbox verifies from the first record
    std::string chainDetail = shardsText + ", every outbox chains from the first record";
    bool chainValid = true;
    std::for_each(ledgerDatabases.cbegin(),
                  ledgerDatabases.cend(),
                  [&chainValid,
                   &chainDetail](const std::unique_ptr<LedgerDatabase::LedgerDatabase> &database) {
                      uint64_t recordCount = 0;
                      uint64_t brokenSequence = 0;
                      if (chainValid && !verifyOutbox(*database, recordCount, brokenSequence)) {
                          chainValid = false;
                          chainDetail = database->getShardName() + " chain broken at record "
                                        + std::to_string(brokenSequence);
                      }
                  });
    this->printLine(getInvariantLine("audit chain valid", chainValid, chainDetail));

    // every saga ended and no hold is left
    const bool sagasEnded = sagaLogRead && holdsRead && openSagaCount == 0 && openHoldCount == 0;
    std::string sagaDetail = std::to_string(openSagaCount) + " open sagas, "
                             + std::to_string(openHoldCount) + " open holds";
    if (!sagaLogRead) {
        sagaDetail = "the saga log " + journalPath + " can not be read";
    } else if (!holdsRead) {
        sagaDetail = "the holds can not be read:" + holdFailure;
    }
    this->printLine(getInvariantLine("no saga left open", sagasEnded, sagaDetail));
    ledgerDatabases.clear();

    // the exit code follows the four lines
    const std::vector<std::string> &lines = this->outputLines;
    const bool allPassed = std::none_of(lines.cend() - 4, lines.cend(), [](const std::string &line) {
        return line.find(",FAILED,") != std::string::npos;
    });
    return allPassed ? CommonSettings::SUCCEEDED_EXIT_CODE : CommonSettings::FAILED_EXIT_CODE;
}

const std::vector<std::string> &LedgerAdmin::getOutputLines() const
{
    // expose the printed lines
    return this->outputLines;
}

void LedgerAdmin::printLine(const std::string &line)
{
    // keep the line for the caller and print it
    this->outputLines.push_back(line);
    Utils::printLine(line);
}

} // namespace netcom::LedgerAdmin
