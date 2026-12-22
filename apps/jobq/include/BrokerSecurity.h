#ifndef NETCOM_BROKER_SECURITY_H
#define NETCOM_BROKER_SECURITY_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "../../../core/include/RateLimiter.h"
#include "../../../security/include/AccessPolicy.h"
#include "../include/JobqDefinitions.h"

namespace netcom::BrokerSecurity {

/*
 * Role type of a key of the policy file.
 */
enum class RoleType : uint8_t {
    UNKNOWN = 0,  // unknown role
    CLIENT = 1,   // submits jobs to the services of its list
    WORKER = 2,   // serves the services of its list
    MONITOR = 3,  // reads the statistics feed
    OPERATOR = 4, // submits jobs and lists the dead letters of every service
};

/*
 * Role type to string.
 */
std::string_view fromRoleType(RoleType roleType);

/*
 * String to role type.
 */
RoleType toRoleType(std::string_view roleType);

/*
 * Permission of one key name of the policy file.
 */
struct KeyPermission
{
    std::string keyName;                   // name of the key, the ZAP user id of its connections
    RoleType roleType = RoleType::UNKNOWN; // role of the key
    std::set<std::string> services;        // services that the key may use, * for every service
    std::string publicKey;                 // Z85 public key of the key name
};

class BrokerSecurity final
{
public:
    /*
     * Access rules of the broker: the policy file of the key directory gives every key name a role and its services.
     * It builds the access policy of the four ZAP domains, checks a worker at READY and a client at SUBMIT.
     * It keeps the quota of every client: a rate limiter and the cap of its unfinished jobs.
     * Without a policy every peer is allowed and only the quotas and the size limits apply.
     */
    explicit BrokerSecurity(size_t clientBurstCount,
                            std::chrono::milliseconds clientRefillPeriod,
                            size_t maximumClientUnfinishedCount);
    ~BrokerSecurity() = default;

    // delete copy constructor and copy assignment operator
    BrokerSecurity(const BrokerSecurity &) = delete;
    BrokerSecurity &operator=(const BrokerSecurity &) = delete;

    // delete move constructor and move assignment operator
    BrokerSecurity(BrokerSecurity &&) = delete;
    BrokerSecurity &operator=(BrokerSecurity &&) = delete;

public:
    /*
     * Read the policy file of the key directory and the public key of every key name it lists.
     * Lines are "<key name> <role> [<service>,<service>...]", # starts a comment, a wrong line fails the whole file.
     * Get false with the reason in the error text, the policy before the call stays.
     */
    [[nodiscard]] bool loadPolicy(const std::string &keyDirectory, std::string &errorText);

    /*
     * Check whether a worker with the ZAP user id may register for a service.
     * Get DONE or NOT_AUTHORISED.
     */
    [[nodiscard]] JobqDefinitions::JobqStatusType checkWorker(const std::string &userId,
                                                              std::string_view service) const;

    /*
     * Check whether a client may submit a job now: its role and service, the payload size, its rate and its jobs.
     * Get DONE, NOT_AUTHORISED, PAYLOAD_TOO_LARGE or QUOTA_EXCEEDED with the limit that was reached.
     */
    [[nodiscard]] JobqDefinitions::JobqStatusType checkSubmission(
        const std::string &clientName,
        const std::string &userId,
        std::string_view service,
        size_t payloadSize,
        size_t clientUnfinishedCount,
        std::chrono::milliseconds currentTime,
        uint64_t &limit);

    /*
     * Check whether a key with the ZAP user id may list the dead letters of a service.
     */
    [[nodiscard]] bool checkOperator(const std::string &userId) const;

    /*
     * Forget the quotas of clients that did not submit for the retention period, so their number stays bounded.
     * Get the number of forgotten clients.
     */
    [[nodiscard]] size_t removeIdleClients(std::chrono::milliseconds currentTime);

public:
    /*
     * Get the access policy of the client, worker, monitor and peer domains for the ZAP handler.
     */
    [[nodiscard]] AccessPolicy::AccessPolicy getAccessPolicy() const;

    /*
     * Get whether a policy was loaded, so that roles and services are checked.
     */
    [[nodiscard]] bool getPolicyLoaded() const;

    /*
     * Get the permission of a key name, false when the policy does not list it.
     */
    [[nodiscard]] bool getKeyPermission(const std::string &keyName,
                                        KeyPermission &keyPermission) const;

    /*
     * Get the number of clients with a quota.
     */
    [[nodiscard]] size_t getClientCount() const;

    /*
     * Get the number of refused checks.
     */
    [[nodiscard]] uint64_t getRefusedCount() const;

private:
    /*
     * Parse one line of the policy file, false with the reason for a wrong line.
     */
    [[nodiscard]] static bool parsePolicyLine(const std::string &line,
                                              KeyPermission &keyPermission,
                                              std::string &errorText);

private:
    const size_t clientBurstCount;                       // submissions of a client in one burst
    const std::chrono::milliseconds clientRefillPeriod;  // time that allows one more submission
    const size_t maximumClientUnfinishedCount;           // unfinished jobs of one client
    bool policyLoaded;                                   // roles and services are checked
    std::map<std::string, KeyPermission> keyPermissions; // permission of every key name
    std::map<std::string, RateLimiter::RateLimiter>
        rateLimiters; // rate limiter of every client identity
    std::map<std::string, std::chrono::milliseconds>
        submissionTimes;         // last submission of every client identity
    uint64_t refusedCount;       // refused checks
    std::string brokerPublicKey; // Z85 public key of the brokers, empty before a policy loaded
};

} // namespace netcom::BrokerSecurity

#endif // NETCOM_BROKER_SECURITY_H
