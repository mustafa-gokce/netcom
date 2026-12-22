#ifndef NETCOM_ACCESS_POLICY_H
#define NETCOM_ACCESS_POLICY_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>

#include "../../core/include/Definitions.h"

namespace netcom::AccessPolicy {

/*
 * ZAP status type, the status codes of a ZAP reply.
 */
enum class ZapStatusType : uint16_t {
    UNKNOWN = 0,           // unknown ZAP status
    SUCCESS = 200,         // peer is allowed
    TEMPORARY_ERROR = 300, // peer may try again later
    FAILURE = 400,         // peer is denied
    INTERNAL_ERROR = 500,  // handler could not decide
};

/*
 * ZAP status type to integer.
 */
uint16_t fromZapStatusType(ZapStatusType zapStatusType);

/*
 * Integer to ZAP status type.
 */
ZapStatusType toZapStatusType(uint16_t zapStatusType);

/*
 * Get ZAP status type as text.
 */
[[nodiscard]] std::string_view getZapStatusTypeText(ZapStatusType zapStatusType);

/*
 * Fields of a ZAP request that a decision needs.
 */
struct ZapRequest
{
    std::string domain;  // ZAP domain of the server socket
    std::string address; // IP address of the peer
    Definitions::MechanismType mechanismType
        = Definitions::MechanismType::UNKNOWN; // mechanism of the connection
    std::string clientPublicKey;               // Z85 public key of a CURVE client
    std::string userName;                      // user name of a PLAIN client
    std::string password;                      // password of a PLAIN client, never logged
};

/*
 * Rules of one ZAP domain.
 */
struct DomainPolicy
{
    std::map<std::string, std::string> curveKeyNames;  // name of every allowed Z85 public key
    std::map<std::string, std::string> passwordHashes; // password hash of every allowed PLAIN user
    std::set<std::string> allowedAddresses;            // addresses that may connect, empty for all
    std::set<std::string> deniedAddresses;             // addresses that may never connect
    bool nullAllowed = false;                          // NULL passes on the address lists alone
};

class AccessPolicy final
{
public:
    /*
     * Pure decision table of a ZAP handler: per ZAP domain the allowed CURVE keys, PLAIN users and address lists.
     * It checks the domain itself: libzmq passes the domain to the handler and never checks its value.
     * A request of an unknown domain is denied.
     */
    AccessPolicy();
    ~AccessPolicy() = default;

    // default copy constructor and copy assignment operator
    AccessPolicy(const AccessPolicy &) = default;
    AccessPolicy &operator=(const AccessPolicy &) = default;

    // default move constructor and move assignment operator
    AccessPolicy(AccessPolicy &&) = default;
    AccessPolicy &operator=(AccessPolicy &&) = default;

public:
    /*
     * Add a domain without rules, so that its requests are denied until a rule allows them.
     */
    void addDomain(const std::string &domain);

    /*
     * Allow a CURVE public key in a domain under a name, the name becomes the user id of its messages.
     */
    void allowCurveKey(const std::string &domain,
                       const std::string &keyName,
                       const std::string &publicKey);

    /*
     * Remove a CURVE public key from a domain, so that its next connection is denied (added in L092).
     */
    void removeCurveKey(const std::string &domain, const std::string &publicKey);

    /*
     * Allow a PLAIN user in a domain with the password hash of Crypto.
     */
    void allowPlainUser(const std::string &domain,
                        const std::string &userName,
                        const std::string &passwordHash);

    /*
     * Allow NULL connections in a domain, the address lists still apply.
     */
    void allowNull(const std::string &domain);

    /*
     * Add an address to the allow list of a domain.
     */
    void allowAddress(const std::string &domain, const std::string &address);

    /*
     * Add an address to the deny list of a domain, it wins over every allow rule.
     */
    void denyAddress(const std::string &domain, const std::string &address);

    /*
     * Decide a request and get the user id of an allowed peer, the key name or the user name.
     */
    [[nodiscard]] ZapStatusType decide(const ZapRequest &zapRequest, std::string &userId) const;

public:
    /*
     * Get whether the policy knows a domain.
     */
    [[nodiscard]] bool getDomainKnown(const std::string &domain) const;

    /*
     * Get the number of allowed CURVE keys of a domain.
     */
    [[nodiscard]] size_t getCurveKeyCount(const std::string &domain) const;

private:
    std::map<std::string, DomainPolicy> domainPolicies; // rules of every domain
};

} // namespace netcom::AccessPolicy

#endif // NETCOM_ACCESS_POLICY_H
