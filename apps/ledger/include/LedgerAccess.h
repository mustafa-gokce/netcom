#ifndef NETCOM_LEDGER_ACCESS_H
#define NETCOM_LEDGER_ACCESS_H

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "../../../security/include/AccessPolicy.h"
#include "../../../security/include/KeyStore.h"
#include "../include/LedgerDefinitions.h"

namespace netcom::LedgerAccess {

/*
 * One line of the allow-list: the role and the key name of a peer.
 */
struct AccessEntry
{
    LedgerDefinitions::LedgerRoleType ledgerRoleType
        = LedgerDefinitions::LedgerRoleType::UNKNOWN; // what the peer may do
    std::string keyName; // name of the public key file in the key directory
};

/*
 * Get the path of the allow-list of a key directory.
 */
[[nodiscard]] std::string getAccessListPath(const std::string &keyDirectory);

/*
 * Get the path of the session key file of a key directory.
 */
[[nodiscard]] std::string getSessionKeyPath(const std::string &keyDirectory);

/*
 * Read the allow-list, one "role name" line per peer, such as "client alice" (added in L064).
 * A missing file is an empty list, so nobody is allowed; a malformed line or a duplicate name fails the whole file.
 */
[[nodiscard]] bool readAccessList(const std::string &path, std::vector<AccessEntry> &accessEntries);

/*
 * Write the allow-list through a temporary file that replaces the old one, so a crash never leaves half a file.
 */
[[nodiscard]] bool writeAccessList(const std::string &path,
                                   const std::vector<AccessEntry> &accessEntries);

/*
 * Build the access policy of a server from the allow-list and the public keys of the key directory.
 * Every entry is allowed in the ledger domain, auditors also in the audit domain; the ZAP user id is the key name.
 * A key file that is missing or malformed fails the whole policy, so the server does not start half open.
 */
[[nodiscard]] bool getAccessPolicy(const KeyStore::KeyStore &keyStore,
                                   const std::vector<AccessEntry> &accessEntries,
                                   AccessPolicy::AccessPolicy &accessPolicy,
                                   std::map<std::string, LedgerDefinitions::LedgerRoleType> &roles);

/*
 * Read the 32-byte session key that signs the session tokens from its Z85 file.
 */
[[nodiscard]] bool readSessionKey(const std::string &path, std::vector<uint8_t> &sessionKey);

/*
 * Write a session key as Z85 text like the secret key files of KeyStore, false when the file exists already.
 */
[[nodiscard]] bool writeSessionKey(const std::string &path, const std::vector<uint8_t> &sessionKey);

} // namespace netcom::LedgerAccess

#endif // NETCOM_LEDGER_ACCESS_H
