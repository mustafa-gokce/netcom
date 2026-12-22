#include "../include/LedgerAccess.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <string_view>

#include "../../../core/include/Utils.h"
#include "../../../security/include/CurveKeys.h"
#include "../include/LedgerSettings.h"

namespace netcom::LedgerAccess {

namespace {

/*
 * Get the path of a file in a key directory with one separator between the directory and the file.
 */
[[nodiscard]] std::string getKeyDirectoryPath(const std::string &keyDirectory,
                                              const std::string_view fileName)
{
    // an empty directory is the working directory
    if (keyDirectory.empty()) {
        return std::string(fileName);
    }

    // expose the path with one separator
    const char lastCharacter = keyDirectory.back();
    const bool separated = lastCharacter == '/' || lastCharacter == '\\';
    return keyDirectory + (separated ? "" : "/") + std::string(fileName);
}

/*
 * Get whether a key name holds only letters, digits, minus and underscore.
 */
[[nodiscard]] bool getKeyNameValid(const std::string &keyName)
{
    // name must not be empty
    if (keyName.empty()) {
        return false;
    }

    // every character must be allowed so that the name stays in the key directory
    static constexpr std::string_view allowedCharacters
        = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    return std::all_of(keyName.cbegin(), keyName.cend(), [](const char character) {
        return allowedCharacters.find(character) != std::string_view::npos;
    });
}

/*
 * Log the reason why a line of the allow-list is refused, with its line number.
 */
void warnLine(const std::string &path, const size_t lineNumber, const std::string &reason)
{
    // warn the user
    const std::string warningMessage = "Access list " + path + " line " + std::to_string(lineNumber)
                                       + ": " + reason;
    Utils::logWarning(warningMessage);
}

} // namespace

std::string getAccessListPath(const std::string &keyDirectory)
{
    // expose the path of the allow-list
    return getKeyDirectoryPath(keyDirectory, LedgerSettings::ACCESS_LIST_FILE_NAME);
}

std::string getSessionKeyPath(const std::string &keyDirectory)
{
    // expose the path of the session key
    return getKeyDirectoryPath(keyDirectory, LedgerSettings::SESSION_KEY_FILE_NAME);
}

bool readAccessList(const std::string &path, std::vector<AccessEntry> &accessEntries)
{
    // a missing file is an empty list, so nobody is allowed
    errno = 0;
    std::ifstream stream(path, std::ios::in | std::ios::binary);
    if (!stream.is_open() && errno == ENOENT) {
        accessEntries.clear();
        return true;
    }

    // file must be readable
    if (!stream.is_open()) {
        // warn the user
        const std::string warningMessage = "Access list " + path + " can not be read";
        Utils::logWarning(warningMessage);
        return false;
    }

    // read the lines, the first malformed line or duplicate name fails the whole file
    std::vector<AccessEntry> readEntries;
    std::set<std::string> keyNames;
    std::string line;
    size_t lineNumber = 0;
    while (std::getline(stream, line)) {
        ++lineNumber;

        // drop the carriage return of a Windows line end
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        // comments and blank lines are allowed
        std::istringstream lineStream(line);
        std::string roleText;
        if (!(lineStream >> roleText) || roleText.front() == '#') {
            continue;
        }

        // line must hold a role and a name and nothing more
        std::string keyName;
        std::string rest;
        if (!(lineStream >> keyName) || (lineStream >> rest)) {
            warnLine(path, lineNumber, "a line holds a role and a name");
            return false;
        }

        // role must be known
        const LedgerDefinitions::LedgerRoleType ledgerRoleType = LedgerDefinitions::toLedgerRoleType(
            roleText);
        if (ledgerRoleType == LedgerDefinitions::LedgerRoleType::UNKNOWN) {
            warnLine(path, lineNumber, "unknown role " + roleText);
            return false;
        }

        // name must be a key name
        if (!getKeyNameValid(keyName)) {
            warnLine(path, lineNumber, "wrong key name " + keyName);
            return false;
        }

        // name must not repeat because the ZAP user id is the key name
        if (!keyNames.insert(keyName).second) {
            warnLine(path, lineNumber, "duplicate name " + keyName);
            return false;
        }

        // keep the entry
        AccessEntry accessEntry;
        accessEntry.ledgerRoleType = ledgerRoleType;
        accessEntry.keyName = keyName;
        readEntries.push_back(accessEntry);
    }

    // a read error is no end of the file
    if (stream.bad()) {
        // warn the user
        const std::string warningMessage = "Access list " + path + " can not be read";
        Utils::logWarning(warningMessage);
        return false;
    }

    // set the entries
    accessEntries = readEntries;

    // list read successfully
    return true;
}

bool writeAccessList(const std::string &path, const std::vector<AccessEntry> &accessEntries)
{
    // entries must be valid so that the file reads back
    std::set<std::string> keyNames;
    const bool entriesValid = std::all_of(accessEntries.cbegin(),
                                          accessEntries.cend(),
                                          [&keyNames](const AccessEntry &accessEntry) {
                                              return accessEntry.ledgerRoleType
                                                         != LedgerDefinitions::LedgerRoleType::UNKNOWN
                                                     && getKeyNameValid(accessEntry.keyName)
                                                     && keyNames.insert(accessEntry.keyName).second;
                                          });
    if (!entriesValid) {
        // warn the user
        Utils::logWarning("Access list entries have an unknown role, a wrong name or a duplicate");
        return false;
    }

    // write the entries to a temporary file next to the list
    const std::string temporaryPath = path + ".tmp";
    {
        std::ofstream stream(temporaryPath, std::ios::out | std::ios::binary | std::ios::trunc);
        if (!stream.is_open()) {
            // warn the user
            const std::string warningMessage = "Access list " + temporaryPath
                                               + " can not be written";
            Utils::logWarning(warningMessage);
            return false;
        }
        std::for_each(accessEntries.cbegin(),
                      accessEntries.cend(),
                      [&stream](const AccessEntry &accessEntry) {
                          stream << LedgerDefinitions::fromLedgerRoleType(accessEntry.ledgerRoleType)
                                 << ' ' << accessEntry.keyName << '\n';
                      });

        // every buffered byte must reach the file
        stream.close();
        if (stream.fail()) {
            // warn the user
            const std::string warningMessage = "Access list " + temporaryPath
                                               + " can not be written";
            Utils::logWarning(warningMessage);
            [[maybe_unused]] const int removeResult = std::remove(temporaryPath.c_str());
            return false;
        }
    }

    // the temporary file replaces the old one, so a crash never leaves half a file
    if (std::rename(temporaryPath.c_str(), path.c_str()) != 0) {
        // the target of a rename must not exist on Windows
        [[maybe_unused]] const int removeTargetResult = std::remove(path.c_str());
        if (std::rename(temporaryPath.c_str(), path.c_str()) != 0) {
            // warn the user
            const std::string warningMessage = "Access list " + path + " can not be replaced";
            Utils::logWarning(warningMessage);
            [[maybe_unused]] const int removeResult = std::remove(temporaryPath.c_str());
            return false;
        }
    }

    // list written successfully
    return true;
}

bool getAccessPolicy(const KeyStore::KeyStore &keyStore,
                     const std::vector<AccessEntry> &accessEntries,
                     AccessPolicy::AccessPolicy &accessPolicy,
                     std::map<std::string, LedgerDefinitions::LedgerRoleType> &roles)
{
    // both domains exist even without an entry, so that their requests are denied
    AccessPolicy::AccessPolicy builtPolicy;
    std::map<std::string, LedgerDefinitions::LedgerRoleType> builtRoles;
    builtPolicy.addDomain(std::string(LedgerSettings::LEDGER_ZAP_DOMAIN));
    builtPolicy.addDomain(std::string(LedgerSettings::AUDIT_ZAP_DOMAIN));

    // every entry needs its public key, the first missing one fails the whole policy
    const bool allLoaded = std::all_of(
        accessEntries.cbegin(),
        accessEntries.cend(),
        [&keyStore, &builtPolicy, &builtRoles](const AccessEntry &accessEntry) {
            // key must load
            std::string publicKey;
            const CurveKeys::KeyStatusType keyStatusType
                = keyStore.loadPublicKey(accessEntry.keyName, publicKey);
            if (keyStatusType != CurveKeys::KeyStatusType::VALID) {
                // warn the user
                const std::string warningMessage = "Public key " + accessEntry.keyName
                                                   + " can not be loaded: "
                                                   + std::string(
                                                       CurveKeys::fromKeyStatusType(keyStatusType));
                Utils::logWarning(warningMessage);
                return false;
            }

            // every role may use the request sockets
            builtPolicy.allowCurveKey(std::string(LedgerSettings::LEDGER_ZAP_DOMAIN),
                                      accessEntry.keyName,
                                      publicKey);

            // only an auditor may use the audit feed
            if (accessEntry.ledgerRoleType == LedgerDefinitions::LedgerRoleType::AUDITOR) {
                builtPolicy.allowCurveKey(std::string(LedgerSettings::AUDIT_ZAP_DOMAIN),
                                          accessEntry.keyName,
                                          publicKey);
            }
            builtRoles[accessEntry.keyName] = accessEntry.ledgerRoleType;
            return true;
        });
    if (!allLoaded) {
        return false;
    }

    // set the policy and the roles
    accessPolicy = builtPolicy;
    roles = builtRoles;

    // policy built successfully
    return true;
}

bool readSessionKey(const std::string &path, std::vector<uint8_t> &sessionKey)
{
    // file must be readable
    std::ifstream stream(path, std::ios::in | std::ios::binary);
    if (!stream.is_open()) {
        // warn the user
        const std::string warningMessage = "Session key file " + path + " can not be read";
        Utils::logWarning(warningMessage);
        return false;
    }

    // file must hold one line
    std::string line;
    const bool lineRead = static_cast<bool>(std::getline(stream, line));
    if (lineRead && !line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    std::vector<uint8_t> keyBytes;
    const bool keyValid = lineRead
                          && CurveKeys::getZ85Bytes(line, keyBytes)
                                 == CurveKeys::KeyStatusType::VALID
                          && keyBytes.size() == LedgerDefinitions::SESSION_KEY_SIZE;

    // wipe the read copy of the key
    std::fill(line.begin(), line.end(), '\0');
    if (!keyValid) {
        // warn the user
        const std::string warningMessage = "Session key file " + path + " holds no session key";
        Utils::logWarning(warningMessage);
        std::fill(keyBytes.begin(), keyBytes.end(), static_cast<uint8_t>(0));
        return false;
    }

    // set the key
    sessionKey = keyBytes;
    std::fill(keyBytes.begin(), keyBytes.end(), static_cast<uint8_t>(0));

    // key read successfully
    return true;
}

bool writeSessionKey(const std::string &path, const std::vector<uint8_t> &sessionKey)
{
    // key must have the size of a session key
    if (sessionKey.size() != LedgerDefinitions::SESSION_KEY_SIZE) {
        // warn the user
        Utils::logWarning("Session key must have 32 bytes");
        return false;
    }

    // a session key is never overwritten, the tokens of every shard depend on it
    {
        std::ifstream existing(path, std::ios::in | std::ios::binary);
        if (existing.is_open()) {
            // warn the user
            const std::string warningMessage = "Session key file " + path + " exists already";
            Utils::logWarning(warningMessage);
            return false;
        }
    }

    // encode the key like a secret key file
    std::string text;
    if (CurveKeys::getZ85Text(sessionKey, text) != CurveKeys::KeyStatusType::VALID) {
        return false;
    }

    // write the file
    std::ofstream stream(path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!stream.is_open()) {
        // warn the user
        const std::string warningMessage = "Session key file " + path + " can not be written";
        Utils::logWarning(warningMessage);
        std::fill(text.begin(), text.end(), '\0');
        return false;
    }
    stream << text << '\n';
    stream.close();
    std::fill(text.begin(), text.end(), '\0');
    if (stream.fail()) {
        // warn the user
        const std::string warningMessage = "Session key file " + path + " can not be written";
        Utils::logWarning(warningMessage);
        return false;
    }

    // key written successfully
    return true;
}

} // namespace netcom::LedgerAccess
