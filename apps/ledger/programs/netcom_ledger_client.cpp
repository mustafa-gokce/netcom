#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "../../../core/include/Endpoint.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/RetryReport.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../include/LedgerClient.h"
#include "../include/LedgerDefinitions.h"
#include "../include/LedgerSettings.h"
#include "../include/Money.h"

/*
 * Option type.
 */
enum class OptionType : uint8_t {
    UNKNOWN = 0,       // unknown option
    SERVER = 1,        // endpoints of the shards as ENDPOINT
    SHARDS = 2,        // number of shards of the ledger
    CLEARING = 3,      // endpoint of the clearing service of cross-shard transfers
    KEYS = 4,          // directory of the key files
    NAME = 5,          // name of the key pair of the client
    SERVER_KEY = 6,    // name of the public key of the servers
    INSECURE = 7,      // lab mode without CURVE
    SESSION = 8,       // file of the session token
    PASSWORD_FILE = 9, // file with the password of login
    CURRENCY = 10,     // currency of the amounts
    REQUEST_KEY = 11,  // 32 hexadecimal digits of the request key of a retry by hand
    SEED = 12,         // seed of the retry jitter
};

/*
 * Option type to string.
 */
std::string_view fromOptionType(OptionType optionType);

/*
 * String to option type.
 */
OptionType toOptionType(std::string_view optionType);

/*
 * Add the options of netcom_ledger_client to the option table.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the command of a parsed command line, or the line mode of the shell command, and get the exit code.
 */
int run(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Parse a decimal amount in minor units, a minus sign is accepted so that the server can refuse it.
 */
[[nodiscard]] bool parseAmount(std::string_view text, int64_t &amount);

/*
 * Parse an even number of hexadecimal digits to bytes, an empty text gives no bytes.
 */
[[nodiscard]] bool parseHexBytes(std::string_view text, std::vector<uint8_t> &bytes);

/*
 * Get the bytes as lower case hexadecimal digits without separators.
 */
[[nodiscard]] std::string getHexDigits(const std::vector<uint8_t> &bytes);

/*
 * Check the command and its arguments, the reason of a misuse is kept for the caller.
 */
[[nodiscard]] bool checkCommand(const std::vector<std::string> &words,
                                const std::string &currencyCode,
                                std::string &reason);

/*
 * Read the session token and its expiry from the session file, false when there is none.
 */
[[nodiscard]] bool readSessionFile(const std::string &sessionPath,
                                   std::vector<uint8_t> &token,
                                   std::chrono::milliseconds &expiryTime);

/*
 * Write the session token and its expiry to the session file, the token is never printed.
 */
[[nodiscard]] bool writeSessionFile(const std::string &sessionPath,
                                    const std::vector<uint8_t> &token,
                                    std::chrono::milliseconds expiryTime);

/*
 * Read the password of a login from the file, or from the first line of the standard input without a file.
 */
[[nodiscard]] bool readPassword(const std::string &passwordFile, std::string &password);

/*
 * Print the lines of a result, status first, in the order that the scripts parse.
 */
void printResult(const netcom::LedgerClient::LedgerResult &ledgerResult, bool mutating);

/*
 * Get the exit code of a status, 0 for ACCEPTED and 1 for any refusal and for OUTCOME_UNKNOWN.
 */
[[nodiscard]] int getExitCode(netcom::LedgerDefinitions::LedgerStatusType ledgerStatusType);

/*
 * Run one checked command with the client and get its exit code.
 */
[[nodiscard]] int runCommand(netcom::LedgerClient::LedgerClient &ledgerClient,
                             const std::vector<std::string> &words,
                             const std::string &currencyCode,
                             const std::vector<uint8_t> &requestKey,
                             const std::string &sessionPath,
                             const std::string &passwordFile);

/*
 * Read the commands line by line from the standard input, run each and get the worst exit code.
 */
[[nodiscard]] int runShell(netcom::LedgerClient::LedgerClient &ledgerClient,
                           const std::string &currencyCode,
                           const std::string &sessionPath,
                           const std::string &passwordFile);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_ledger_client", versionText);
    addOptions(commandLine);
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // run the program
    return run(commandLine);
}

std::string_view fromOptionType(const OptionType optionType)
{
    switch (optionType) {
    case OptionType::SERVER: {
        return {"--server"};
    }
    case OptionType::SHARDS: {
        return {"--shards"};
    }
    case OptionType::CLEARING: {
        return {"--clearing"};
    }
    case OptionType::KEYS: {
        return {"--keys"};
    }
    case OptionType::NAME: {
        return {"--name"};
    }
    case OptionType::SERVER_KEY: {
        return {"--server-key"};
    }
    case OptionType::INSECURE: {
        return {"--insecure"};
    }
    case OptionType::SESSION: {
        return {"--session"};
    }
    case OptionType::PASSWORD_FILE: {
        return {"--password-file"};
    }
    case OptionType::CURRENCY: {
        return {"--currency"};
    }
    case OptionType::REQUEST_KEY: {
        return {"--request-key"};
    }
    case OptionType::SEED: {
        return {"--seed"};
    }
    case OptionType::UNKNOWN:
    default: {
        return {};
    }
    }
}

OptionType toOptionType(const std::string_view optionType)
{
    if (optionType == std::string_view("--server")) {
        return OptionType::SERVER;
    }
    if (optionType == std::string_view("--shards")) {
        return OptionType::SHARDS;
    }
    if (optionType == std::string_view("--clearing")) {
        return OptionType::CLEARING;
    }
    if (optionType == std::string_view("--keys")) {
        return OptionType::KEYS;
    }
    if (optionType == std::string_view("--name")) {
        return OptionType::NAME;
    }
    if (optionType == std::string_view("--server-key")) {
        return OptionType::SERVER_KEY;
    }
    if (optionType == std::string_view("--insecure")) {
        return OptionType::INSECURE;
    }
    if (optionType == std::string_view("--session")) {
        return OptionType::SESSION;
    }
    if (optionType == std::string_view("--password-file")) {
        return OptionType::PASSWORD_FILE;
    }
    if (optionType == std::string_view("--currency")) {
        return OptionType::CURRENCY;
    }
    if (optionType == std::string_view("--request-key")) {
        return OptionType::REQUEST_KEY;
    }
    if (optionType == std::string_view("--seed")) {
        return OptionType::SEED;
    }
    return OptionType::UNKNOWN;
}

void addOptions(netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the command comes first, its arguments follow
    static constexpr size_t minimumArgumentCount = 1;
    static constexpr size_t maximumArgumentCount = 4;
    commandLine.setArguments("COMMAND [ARGUMENT...]", minimumArgumentCount, maximumArgumentCount);

    // options of the program
    static constexpr uint64_t defaultShards = 1;
    static constexpr uint64_t minimumShards = 1;
    static constexpr uint64_t maximumShards = LedgerSettings::MAXIMUM_SHARD_COUNT;
    static constexpr uint64_t defaultSeed = 1;
    static constexpr uint64_t minimumSeed = 0;
    static constexpr uint64_t maximumSeed = std::numeric_limits<uint32_t>::max();
    commandLine.addTextOption(
        fromOptionType(OptionType::SERVER),
        "LIST",
        "endpoints of the shards as ENDPOINT,... or N=ENDPOINT,..., the port table without it",
        std::string());
    commandLine.addNumberOption(fromOptionType(OptionType::SHARDS),
                                "N",
                                "number of shards of the ledger",
                                defaultShards,
                                minimumShards,
                                maximumShards);
    commandLine.addTextOption(fromOptionType(OptionType::CLEARING),
                              "ENDPOINT",
                              "endpoint of the clearing service of cross-shard transfers",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                       LedgerSettings::CLEARING_PORT));
    commandLine.addTextOption(fromOptionType(OptionType::KEYS),
                              "DIR",
                              "directory of the key files, the allow-list and the session key",
                              LedgerSettings::DEFAULT_KEY_DIRECTORY);
    commandLine.addTextOption(fromOptionType(OptionType::NAME),
                              "NAME",
                              "name of the key pair of the client",
                              "client");
    commandLine
        .addTextOption(fromOptionType(OptionType::SERVER_KEY),
                       "NAME",
                       "name of the public key of the servers, server-next during a rotation",
                       LedgerSettings::SERVER_KEY_NAME);
    commandLine.addFlag(fromOptionType(OptionType::INSECURE),
                        "lab mode without CURVE, ZAP and sessions, never for real money");
    commandLine.addTextOption(fromOptionType(OptionType::SESSION),
                              "FILE",
                              "file of the session token, KEYS/NAME.session without it",
                              std::string());
    commandLine.addTextOption(fromOptionType(OptionType::PASSWORD_FILE),
                              "FILE",
                              "file with the password of login, the standard input without it",
                              std::string());
    commandLine.addTextOption(fromOptionType(OptionType::CURRENCY),
                              "CODE",
                              "currency of the amounts, which are whole minor units such as cents",
                              LedgerSettings::DEFAULT_CURRENCY_CODE);
    commandLine.addTextOption(
        fromOptionType(OptionType::REQUEST_KEY),
        "HEX",
        "32 hexadecimal digits of the request key of a retry by hand, random without it",
        std::string());
    commandLine.addNumberOption(fromOptionType(OptionType::SEED),
                                "N",
                                "seed of the retry jitter",
                                defaultSeed,
                                minimumSeed,
                                maximumSeed);

    // notes of the usage text
    commandLine.addNote("commands:");
    commandLine.addNote(
        "  login USER                    log in and keep the session token in the session file");
    commandLine.addNote(
        "  open NAME [AMOUNT]            open an account with an opening deposit, 0 by default");
    commandLine.addNote("  deposit NAME AMOUNT           pay money into an account");
    commandLine.addNote("  withdraw NAME AMOUNT          pay money out of an account");
    commandLine.addNote(
        "  transfer FROM TO AMOUNT       move money, through the clearing service between shards");
    commandLine.addNote("  balance NAME                  print the balance and the held amount");
    commandLine.addNote(
        "  statement NAME [AFTER]        print the entries after an entry id, 0 by default");
    commandLine.addNote("  send-bytes SHARD TYPE HEX     send a body of any message type as it is, "
                        "for the hostile tests");
    commandLine.addNote(
        "  shell                         read commands line by line from the standard input");
    commandLine.addNote("A request without an answer prints OUTCOME_UNKNOWN with its retry report "
                        "and its request key.");
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // command and request key must be well formed before anything connects
    const std::vector<std::string> &words = commandLine.getArguments();
    const std::string currencyCode = commandLine.getText(fromOptionType(OptionType::CURRENCY));
    std::vector<uint8_t> requestKey;
    const std::string requestKeyText = commandLine.getText(fromOptionType(OptionType::REQUEST_KEY));
    if (!requestKeyText.empty()
        && (!parseHexBytes(requestKeyText, requestKey)
            || requestKey.size() != LedgerDefinitions::REQUEST_KEY_SIZE)) {
        return commandLine.refuse(std::string(fromOptionType(OptionType::REQUEST_KEY))
                                  + " must hold 32 hexadecimal digits");
    }
    std::string reason;
    if (!checkCommand(words, currencyCode, reason)) {
        return commandLine.refuse(reason);
    }

    // endpoints of the shards, the port table without a list
    const size_t shardCount = static_cast<size_t>(
        commandLine.getNumber(fromOptionType(OptionType::SHARDS)));
    LedgerClient::LedgerClientOptions ledgerClientOptions;
    ledgerClientOptions.shardEndpoints = LedgerClient::getDefaultShardEndpoints(shardCount);
    const std::string serverList = commandLine.getText(fromOptionType(OptionType::SERVER));
    if (!serverList.empty()
        && !LedgerClient::parseShardEndpoints(serverList,
                                              shardCount,
                                              ledgerClientOptions.shardEndpoints,
                                              reason)) {
        return commandLine.refuse(std::string(fromOptionType(OptionType::SERVER)) + ": " + reason);
    }

    // cross-shard transfers need the clearing service, a ledger of one shard has none
    const std::string clearingEndpoint = commandLine.getText(fromOptionType(OptionType::CLEARING));
    if (shardCount > 1 && !clearingEndpoint.empty()) {
        ledgerClientOptions.clearingEndpoints.push_back(clearingEndpoint);
    }
    ledgerClientOptions.secured = !commandLine.getFlag(fromOptionType(OptionType::INSECURE));
    ledgerClientOptions.keyDirectory = commandLine.getText(fromOptionType(OptionType::KEYS));
    ledgerClientOptions.keyName = commandLine.getText(fromOptionType(OptionType::NAME));
    ledgerClientOptions.serverKeyName = commandLine.getText(fromOptionType(OptionType::SERVER_KEY));
    ledgerClientOptions.seed = static_cast<uint32_t>(
        commandLine.getNumber(fromOptionType(OptionType::SEED)));

    // the session file belongs to the key name unless the option names another one
    std::string sessionPath = commandLine.getText(fromOptionType(OptionType::SESSION));
    if (sessionPath.empty()) {
        sessionPath = ledgerClientOptions.keyDirectory + "/" + ledgerClientOptions.keyName
                      + std::string(LedgerSettings::SESSION_FILE_SUFFIX);
    }

    // the client opens its sockets in this thread
    HostClock::HostClock clock;
    Context::Context context;
    LedgerClient::LedgerClient ledgerClient(context, clock, ledgerClientOptions);
    if (!ledgerClient.open()) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // a secured client sends the token of its last login
    if (ledgerClientOptions.secured && words.front() != "login") {
        std::vector<uint8_t> token;
        std::chrono::milliseconds expiryTime = std::chrono::milliseconds::zero();
        if (readSessionFile(sessionPath, token, expiryTime)) {
            ledgerClient.setToken(token);
        }
    }

    // run the command or the line mode
    const std::string passwordFile = commandLine.getText(fromOptionType(OptionType::PASSWORD_FILE));
    int exitCode = CommonSettings::FAILED_EXIT_CODE;
    if (words.front() == "shell") {
        exitCode = runShell(ledgerClient, currencyCode, sessionPath, passwordFile);
    } else {
        exitCode
            = runCommand(ledgerClient, words, currencyCode, requestKey, sessionPath, passwordFile);
    }

    // close the request clients before the context ends
    ledgerClient.close();
    return exitCode;
}

bool parseAmount(const std::string_view text, int64_t &amount)
{
    // a minus sign is the only character that is no digit
    const bool negative = !text.empty() && text.front() == '-';
    const std::string_view digits = negative ? text.substr(1) : text;
    if (digits.empty() || digits.find_first_not_of("0123456789") != std::string_view::npos) {
        return false;
    }

    // digits must fit the 64-bit range
    uint64_t value = 0;
    if (!netcom::Utils::parseUint64(digits, value)
        || value > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        return false;
    }
    amount = negative ? -static_cast<int64_t>(value) : static_cast<int64_t>(value);
    return true;
}

bool parseHexBytes(const std::string_view text, std::vector<uint8_t> &bytes)
{
    // digits come in pairs
    static constexpr size_t digitsPerByte = 2;
    static constexpr uint8_t digitsPerNibble = 16;
    if (text.size() % digitsPerByte != 0
        || text.find_first_not_of("0123456789abcdefABCDEF") != std::string_view::npos) {
        return false;
    }

    // every pair is one byte
    std::vector<uint8_t> parsedBytes;
    size_t position = 0;
    while (position < text.size()) {
        uint64_t highDigit = 0;
        uint64_t lowDigit = 0;
        const std::string highText(1, text.at(position));
        const std::string lowText(1, text.at(position + 1));
        if (!netcom::Utils::parseUint64("0x" + highText, highDigit)
            || !netcom::Utils::parseUint64("0x" + lowText, lowDigit)) {
            return false;
        }
        parsedBytes.push_back(static_cast<uint8_t>(highDigit * digitsPerNibble + lowDigit));
        position += digitsPerByte;
    }

    // bytes parsed successfully
    bytes = parsedBytes;
    return true;
}

std::string getHexDigits(const std::vector<uint8_t> &bytes)
{
    // two lower case digits per byte
    static const std::string digits = "0123456789abcdef";
    static constexpr uint8_t nibbleShift = 4;
    static constexpr uint8_t nibbleMask = 0x0F;
    std::string text;
    std::for_each(bytes.cbegin(), bytes.cend(), [&text](const uint8_t byte) {
        text.push_back(digits.at(static_cast<size_t>(byte >> nibbleShift)));
        text.push_back(digits.at(static_cast<size_t>(byte & nibbleMask)));
    });
    return text;
}

bool checkCommand(const std::vector<std::string> &words,
                  const std::string &currencyCode,
                  std::string &reason)
{
    // command must be there
    if (words.empty()) {
        reason = "no command";
        return false;
    }

    // every command has its number of words, the command itself included
    const std::string &command = words.front();
    const size_t wordCount = words.size();
    if (((command == "login" || command == "balance") && wordCount == 2)
        || (command == "shell" && wordCount == 1)) {
        return true;
    }
    if (command == "statement" && (wordCount == 2 || wordCount == 3)) {
        uint64_t afterEntryId = 0;
        if (wordCount == 3 && !netcom::Utils::parseUint64(words.at(2), afterEntryId)) {
            reason = "the entry id " + words.at(2) + " is not a number";
            return false;
        }
        return true;
    }
    if (command == "send-bytes" && wordCount == 4) {
        uint64_t shardIndex = 0;
        uint16_t messageType = 0;
        std::vector<uint8_t> body;
        if (!netcom::Utils::parseUint64(words.at(1), shardIndex)
            || !netcom::Utils::parseUint16(words.at(2), messageType)
            || !parseHexBytes(words.at(3), body)) {
            reason = "send-bytes takes a shard number, a message type and hexadecimal digits";
            return false;
        }
        return true;
    }

    // the commands with an amount need a whole number of minor units
    int64_t amount = 0;
    if (command == "open" && (wordCount == 2 || wordCount == 3)) {
        if (wordCount == 3 && !parseAmount(words.at(2), amount)) {
            reason = "the amount " + words.at(2) + " is not a whole number of minor units";
            return false;
        }
    } else if ((command == "deposit" || command == "withdraw") && wordCount == 3) {
        if (!parseAmount(words.at(2), amount)) {
            reason = "the amount " + words.at(2) + " is not a whole number of minor units";
            return false;
        }
    } else if (command == "transfer" && wordCount == 4) {
        if (!parseAmount(words.at(3), amount)) {
            reason = "the amount " + words.at(3) + " is not a whole number of minor units";
            return false;
        }
    } else {
        reason = "unknown command or wrong number of arguments: " + command;
        return false;
    }

    // amounts need a currency of the table
    if (!netcom::Money::Money(amount, currencyCode).getValid()) {
        reason = "the currency " + currencyCode + " is not in the currency table";
        return false;
    }

    // command is well formed
    return true;
}

bool readSessionFile(const std::string &sessionPath,
                     std::vector<uint8_t> &token,
                     std::chrono::milliseconds &expiryTime)
{
    // file holds the line "token HEX" and the line "expires MILLISECONDS"
    std::ifstream stream(sessionPath, std::ios::in | std::ios::binary);
    if (!stream.is_open()) {
        return false;
    }
    std::string tokenLabel;
    std::string tokenText;
    std::string expiryLabel;
    uint64_t expiryValue = 0;
    stream >> tokenLabel >> tokenText >> expiryLabel >> expiryValue;
    std::vector<uint8_t> readToken;
    if (stream.fail() || tokenLabel != "token" || expiryLabel != "expires"
        || !parseHexBytes(tokenText, readToken) || readToken.empty()) {
        // warn the user
        const std::string warningMessage = "The session file " + sessionPath
                                           + " is not a session file, log in again";
        netcom::Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // keep the token and its expiry
    token = readToken;
    expiryTime = std::chrono::milliseconds(expiryValue);
    return true;
}

bool writeSessionFile(const std::string &sessionPath,
                      const std::vector<uint8_t> &token,
                      const std::chrono::milliseconds expiryTime)
{
    // the file replaces the session of the last login, like the key files it takes the permissions of the umask
    std::ofstream stream(sessionPath, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!stream.is_open()) {
        return false;
    }
    stream << "token " << getHexDigits(token) << '\n';
    stream << "expires " << expiryTime.count() << '\n';
    stream.flush();
    return !stream.fail();
}

bool readPassword(const std::string &passwordFile, std::string &password)
{
    // the password comes from a file or the standard input, never from the command line
    std::string line;
    if (!passwordFile.empty()) {
        std::ifstream stream(passwordFile, std::ios::in | std::ios::binary);
        if (!stream.is_open() || !std::getline(stream, line)) {
            return false;
        }
    } else if (!std::getline(std::cin, line)) {
        return false;
    }

    // a line end of Windows is no part of the password
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
        line.pop_back();
    }
    if (line.empty()) {
        return false;
    }

    // password read successfully
    password = line;
    return true;
}

void printResult(const netcom::LedgerClient::LedgerResult &ledgerResult, const bool mutating)
{
    using namespace netcom;

    // status and the service that answered
    Utils::printLine(
        "status: "
        + std::string(LedgerDefinitions::getLedgerStatusTypeText(ledgerResult.ledgerStatusType)));
    if (!ledgerResult.shardName.empty()) {
        Utils::printLine("shard: " + ledgerResult.shardName);
    }

    // what an accepted request answers with
    if (ledgerResult.ledgerStatusType == LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        if (ledgerResult.entryId != 0) {
            Utils::printLine("entry id: " + std::to_string(ledgerResult.entryId));
        }
        if (ledgerResult.balance.getValid()) {
            Utils::printLine("balance: " + ledgerResult.balance.getText());
        }
        if (ledgerResult.heldAmount.getValid()) {
            Utils::printLine("held: " + ledgerResult.heldAmount.getText());
        }
    }

    // the key of a mutating request, so that a retry by hand is safe
    if (mutating && !ledgerResult.requestKey.empty()) {
        Utils::printLine("request key: " + getHexDigits(ledgerResult.requestKey));
    }

    // a request that needed retries or got no answer shows its report
    const bool unknown = ledgerResult.ledgerStatusType
                         == LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN;
    if (unknown || ledgerResult.retryReport.attemptCount > 1) {
        Utils::printLine("report: " + RetryReport::getRetryReportText(ledgerResult.retryReport));
    }
    if (unknown && !ledgerResult.requestKey.empty()) {
        // the request may have been applied, only a retry with the same key tells
        Utils::printErrorLine("no answer: the request may have been applied, repeat it with "
                              + std::string(fromOptionType(OptionType::REQUEST_KEY)) + " "
                              + getHexDigits(ledgerResult.requestKey));
    }

    // a read without an answer changed nothing and is simply sent again
    else if (unknown) {
        Utils::printErrorLine("no answer: the read changed nothing, repeat it");
    }
}

int getExitCode(const netcom::LedgerDefinitions::LedgerStatusType ledgerStatusType)
{
    // only an accepted request is a success
    if (ledgerStatusType == netcom::LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return netcom::CommonSettings::SUCCEEDED_EXIT_CODE;
    }
    return netcom::CommonSettings::FAILED_EXIT_CODE;
}

int runCommand(netcom::LedgerClient::LedgerClient &ledgerClient,
               const std::vector<std::string> &words,
               const std::string &currencyCode,
               const std::vector<uint8_t> &requestKey,
               const std::string &sessionPath,
               const std::string &passwordFile)
{
    using namespace netcom;

    // the arguments were checked, so they parse
    const std::string &command = words.front();
    LedgerClient::LedgerResult ledgerResult;
    int64_t amount = 0;
    if (command == "login") {
        // a login needs the password of its user, the session file keeps the token
        std::string password;
        if (!readPassword(passwordFile, password)) {
            Utils::printErrorLine("netcom_ledger_client: no password, give a --password-file or a "
                                  "line on the standard input");
            return CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE;
        }
        const LedgerDefinitions::LedgerStatusType ledgerStatusType
            = ledgerClient.sendLoginRequest(words.at(1), password, ledgerResult);
        printResult(ledgerResult, false);
        if (ledgerStatusType != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
            return getExitCode(ledgerStatusType);
        }
        if (!writeSessionFile(sessionPath, ledgerResult.token, ledgerResult.expiryTime)) {
            Utils::logWarning("The session file " + sessionPath + " can not be written");
            return CommonSettings::FAILED_EXIT_CODE;
        }
        Utils::printLine("session: " + sessionPath);
        Utils::printLine("expires: " + std::to_string(ledgerResult.expiryTime.count()));
        return CommonSettings::SUCCEEDED_EXIT_CODE;
    }
    if (command == "open") {
        if (words.size() == 3 && !parseAmount(words.at(2), amount)) {
            return CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE;
        }
        const LedgerDefinitions::LedgerStatusType ledgerStatusType
            = ledgerClient.sendOpenAccountRequest(words.at(1),
                                                  Money::Money(amount, currencyCode),
                                                  requestKey,
                                                  ledgerResult);
        printResult(ledgerResult, true);
        return getExitCode(ledgerStatusType);
    }
    if (command == "deposit" || command == "withdraw") {
        if (!parseAmount(words.at(2), amount)) {
            return CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE;
        }
        const Money::Money money(amount, currencyCode);
        const LedgerDefinitions::LedgerStatusType ledgerStatusType
            = command == "deposit"
                  ? ledgerClient.sendDepositRequest(words.at(1), money, requestKey, ledgerResult)
                  : ledgerClient.sendWithdrawRequest(words.at(1), money, requestKey, ledgerResult);
        printResult(ledgerResult, true);
        return getExitCode(ledgerStatusType);
    }
    if (command == "transfer") {
        if (!parseAmount(words.at(3), amount)) {
            return CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE;
        }
        const LedgerDefinitions::LedgerStatusType ledgerStatusType
            = ledgerClient.sendTransferRequest(words.at(1),
                                               words.at(2),
                                               Money::Money(amount, currencyCode),
                                               requestKey,
                                               ledgerResult);
        printResult(ledgerResult, true);
        return getExitCode(ledgerStatusType);
    }
    if (command == "balance") {
        const LedgerDefinitions::LedgerStatusType ledgerStatusType
            = ledgerClient.sendBalanceRequest(words.at(1), ledgerResult);
        printResult(ledgerResult, false);
        return getExitCode(ledgerStatusType);
    }
    if (command == "statement") {
        // a page of the entries after an entry id
        uint64_t afterEntryId = 0;
        if (words.size() == 3 && !Utils::parseUint64(words.at(2), afterEntryId)) {
            return CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE;
        }
        const LedgerDefinitions::LedgerStatusType ledgerStatusType
            = ledgerClient.sendStatementRequest(words.at(1),
                                                afterEntryId,
                                                static_cast<uint32_t>(
                                                    LedgerSettings::MAXIMUM_STATEMENT_LINE_COUNT),
                                                ledgerResult);
        printResult(ledgerResult, false);
        if (ledgerStatusType == LedgerDefinitions::LedgerStatusType::ACCEPTED) {
            std::for_each(ledgerResult.statementLines.cbegin(),
                          ledgerResult.statementLines.cend(),
                          [](const AccountBook::StatementLine &statementLine) {
                              Utils::printLine(
                                  "line: " + std::to_string(statementLine.entryId) + " "
                                  + std::string(LedgerDefinitions::getEntryKindTypeText(
                                      statementLine.entryKindType))
                                  + " " + statementLine.amount.getText() + " balance "
                                  + statementLine.balanceAfter.getText() + " time "
                                  + std::to_string(statementLine.wallTime.count()));
                          });
            Utils::printLine(std::string("more: ") + (ledgerResult.more ? "yes" : "no"));
        }
        return getExitCode(ledgerStatusType);
    }

    // send-bytes is the last command of the table, the shell was handled by the caller
    uint64_t shardIndex = 0;
    uint16_t messageType = 0;
    std::vector<uint8_t> body;
    if (!Utils::parseUint64(words.at(1), shardIndex)
        || !Utils::parseUint16(words.at(2), messageType) || !parseHexBytes(words.at(3), body)) {
        return CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE;
    }
    uint16_t answerMessageType = 0;
    std::vector<uint8_t> answerBody;
    const LedgerDefinitions::LedgerStatusType ledgerStatusType
        = ledgerClient.sendBytes(static_cast<size_t>(shardIndex),
                                 messageType,
                                 body,
                                 answerMessageType,
                                 answerBody,
                                 ledgerResult);
    printResult(ledgerResult, false);
    Utils::printLine("answer type: " + Utils::getHexText(answerMessageType, 4));
    Utils::printLine("answer body: " + getHexDigits(answerBody));
    return getExitCode(ledgerStatusType);
}

int runShell(netcom::LedgerClient::LedgerClient &ledgerClient,
             const std::string &currencyCode,
             const std::string &sessionPath,
             const std::string &passwordFile)
{
    using namespace netcom;

    // every line is one command, the worst exit code of the lines is the one of the run
    int exitCode = CommonSettings::SUCCEEDED_EXIT_CODE;
    std::string line;
    while (Utils::getRunning() && std::getline(std::cin, line)) {
        // words of the line, blank lines and comments are skipped
        std::istringstream lineStream(line);
        std::vector<std::string> words;
        std::string word;
        while (lineStream >> word) {
            words.push_back(word);
        }
        if (words.empty() || words.front().front() == '#') {
            continue;
        }
        if (words.front() == "exit" || words.front() == "quit") {
            break;
        }

        // a line that is no command is misuse and the next line goes on
        std::string reason;
        if (words.front() == "shell" || !checkCommand(words, currencyCode, reason)) {
            Utils::printErrorLine(
                "netcom_ledger_client: "
                + (words.front() == "shell" ? std::string("shell inside the shell") : reason));
            exitCode = CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE;
            continue;
        }

        // a request key by hand belongs to the one-shot commands
        const int commandExitCode = runCommand(ledgerClient,
                                               words,
                                               currencyCode,
                                               std::vector<uint8_t>(),
                                               sessionPath,
                                               passwordFile);
        if (exitCode != CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE
            && commandExitCode != CommonSettings::SUCCEEDED_EXIT_CODE) {
            exitCode = commandExitCode;
        }
    }

    // expose the worst exit code
    return exitCode;
}
