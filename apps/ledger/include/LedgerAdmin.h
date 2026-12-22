#ifndef NETCOM_LEDGER_ADMIN_H
#define NETCOM_LEDGER_ADMIN_H

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../../../core/include/Clock.h"
#include "../../common/include/CommandLine.h"
#include "../include/LedgerDefinitions.h"

namespace netcom::LedgerAdmin {

/*
 * Admin command type.
 */
enum class AdminCommandType : uint8_t {
    UNKNOWN = 0,        // unknown admin command
    KEYGEN = 1,         // write a CURVE key pair and the session key when it is missing
    ADD_CLIENT_KEY = 2, // allow the public key of a peer with a role
    REVOKE = 3,         // remove a peer from the allow-list
    ADD_USER = 4,       // store a user with the libsodium hash of the password
    VERIFY_AUDIT = 5,   // verify the audit chain of a database or of an audit store
    BACKUP = 6,         // copy a database online through the backup API
    RESTORE = 7,        // restore a backup and replay the audit store after it
    CHECK = 8,          // print the invariant lines of the shards and the saga log
};

/*
 * Admin command type to string.
 */
std::string_view fromAdminCommandType(AdminCommandType adminCommandType);

/*
 * String to admin command type.
 */
AdminCommandType toAdminCommandType(std::string_view adminCommandType);

/*
 * Admin option type.
 */
enum class AdminOptionType : uint8_t {
    UNKNOWN = 0,       // unknown admin option
    DIRECTORY = 1,     // key directory
    NAME = 2,          // name of the key pair of keygen
    ROLE = 3,          // role of add-client-key
    DATABASE = 4,      // database file, a comma list for check
    PASSWORD_FILE = 5, // file with the password of add-user, the standard input without it
    TO = 6,            // target file of backup and restore
    FROM = 7,          // backup file of restore
    REPLAY = 8,        // audit store that restore replays
    JOURNAL = 9,       // audit store of verify-audit or saga log of check
};

/*
 * Admin option type to string.
 */
std::string_view fromAdminOptionType(AdminOptionType adminOptionType);

/*
 * String to admin option type.
 */
AdminOptionType toAdminOptionType(std::string_view adminOptionType);

/*
 * Add the options and the commands of netcom_ledger_admin to the option table.
 */
void addOptions(CommandLine::CommandLine &commandLine);

class LedgerAdmin final
{
public:
    /*
     * The commands of netcom_ledger_admin (added in L064, L065, L066 and L070), each printing result lines.
     * The lines are kept for the caller, the exit code is 0 for success, 1 for a failed check or run, 64 for misuse.
     * Passwords come from a file or the standard input, never from the command line, and are never printed.
     * The check command prints the invariant lines of the scripts, "invariant,ledger,<name>,ok|FAILED,<detail>".
     * The names are "money conserved", "no transfer applied twice", "audit chain valid" and "no saga left open".
     */
    explicit LedgerAdmin(const Clock::Clock &clock);
    ~LedgerAdmin();

    // delete copy constructor and copy assignment operator
    LedgerAdmin(const LedgerAdmin &) = delete;
    LedgerAdmin &operator=(const LedgerAdmin &) = delete;

    // delete move constructor and move assignment operator
    LedgerAdmin(LedgerAdmin &&) = delete;
    LedgerAdmin &operator=(LedgerAdmin &&) = delete;

public:
    /*
     * Run the command of a parsed command line and get the exit code.
     */
    [[nodiscard]] int run(const CommandLine::CommandLine &commandLine);

    /*
     * Write a CURVE key pair into the key directory, and the session key when the directory has none.
     * An existing key pair is never overwritten.
     */
    [[nodiscard]] int runKeygen(const std::string &keyDirectory, const std::string &keyName);

    /*
     * Allow the public key of a file under a name with a role.
     * The key is checked and copied into the key directory as NAME.key, and the allow-list gets the line "role name".
     */
    [[nodiscard]] int runAddClientKey(const std::string &keyDirectory,
                                      const std::string &keyName,
                                      const std::string &publicKeyPath,
                                      LedgerDefinitions::LedgerRoleType ledgerRoleType);

    /*
     * Remove a name from the allow-list, the servers refuse it from their next start on.
     */
    [[nodiscard]] int runRevoke(const std::string &keyDirectory, const std::string &keyName);

    /*
     * Store a user with the libsodium hash of the password in a database.
     */
    [[nodiscard]] int runAddUser(const std::string &databasePath,
                                 const std::string &userName,
                                 const std::string &password);

    /*
     * Verify the audit chain of a database outbox or of an audit store.
     * It prints "chain valid: N records" or "chain broken at record N".
     */
    [[nodiscard]] int runVerifyAudit(const std::string &databasePath,
                                     const std::string &journalPath);

    /*
     * Copy a database online to a target file, while servers keep writing to it.
     */
    [[nodiscard]] int runBackup(const std::string &databasePath, const std::string &targetPath);

    /*
     * Restore a backup to a target file and replay the records of an audit store that follow its audit head.
     * It prints "records replayed: N", whether the chain is valid and whether the money is conserved.
     */
    [[nodiscard]] int runRestore(const std::string &backupPath,
                                 const std::string &targetPath,
                                 const std::string &replayPath);

    /*
     * Print the invariant lines of the shard databases and, when given, of the saga log.
     */
    [[nodiscard]] int runCheck(const std::vector<std::string> &databasePaths,
                               const std::string &journalPath);

public:
    /*
     * Get the lines that the commands printed, in their order.
     */
    [[nodiscard]] const std::vector<std::string> &getOutputLines() const;

private:
    /*
     * Print a line and keep it for the caller.
     */
    void printLine(const std::string &line);

private:
    const Clock::Clock &clock;            // reference for clock
    std::vector<std::string> outputLines; // printed lines in their order
};

} // namespace netcom::LedgerAdmin

#endif // NETCOM_LEDGER_ADMIN_H
