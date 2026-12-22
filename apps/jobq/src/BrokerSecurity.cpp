#include "../include/BrokerSecurity.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <sstream>
#include <tuple>
#include <utility>

#include "../../../core/include/Utils.h"
#include "../../../security/include/CurveKeys.h"
#include "../../../security/include/KeyStore.h"
#include "../include/JobqSettings.h"

namespace netcom::BrokerSecurity {

namespace {

/*
 * Get whether a character is white space of a policy file.
 */
[[nodiscard]] bool getWhiteSpace(const char character)
{
    // the characters that separate the fields
    return character == ' ' || character == '\t' || character == '\r' || character == '\n'
           || character == '\v' || character == '\f';
}

/*
 * Get whether a character is printable ASCII without the space.
 */
[[nodiscard]] bool getPrintable(const char character)
{
    // the visible ASCII characters
    static constexpr char firstPrintable = '!';
    static constexpr char lastPrintable = '~';
    return character >= firstPrintable && character <= lastPrintable;
}

/*
 * Get the text without the white space at its ends.
 */
[[nodiscard]] std::string getTrimmedText(const std::string &text)
{
    // find the first and the last character that is no white space
    const std::string::const_iterator first = std::find_if(text.cbegin(),
                                                           text.cend(),
                                                           [](const char character) {
                                                               return !getWhiteSpace(character);
                                                           });
    const std::string::const_reverse_iterator last = std::find_if(text.crbegin(),
                                                                  text.crend(),
                                                                  [](const char character) {
                                                                      return !getWhiteSpace(
                                                                          character);
                                                                  });
    if (first == text.cend()) {
        return std::string();
    }

    // expose the text between them
    return std::string(first, last.base());
}

/*
 * Split a text at a separator, an empty part stays in the result.
 */
[[nodiscard]] std::vector<std::string> getSplitText(const std::string &text, const char separator)
{
    // cut the text at every separator
    std::vector<std::string> parts;
    std::string::size_type start = 0;
    while (true) {
        const std::string::size_type position = text.find(separator, start);
        if (position == std::string::npos) {
            parts.push_back(text.substr(start));
            break;
        }
        parts.push_back(text.substr(start, position - start));
        start = position + 1;
    }

    // expose the parts
    return parts;
}

/*
 * Get whether a service name of the policy is valid: the star or a name that the broker may serve.
 */
[[nodiscard]] bool getServiceNameValid(const std::string &service)
{
    // name must not be empty and not longer than the protocol allows
    if (service.empty() || service.size() > JobqSettings::MAXIMUM_SERVICE_NAME_SIZE) {
        return false;
    }

    // the mmi namespace belongs to the broker
    if (JobqDefinitions::isInternalService(service)) {
        return false;
    }

    // name must hold printable characters only
    return std::all_of(service.cbegin(), service.cend(), [](const char character) {
        return getPrintable(character);
    });
}

/*
 * Get whether a role needs a list of services in the policy file.
 */
[[nodiscard]] bool getRoleHoldsServices(const RoleType roleType)
{
    // every role that submits or serves jobs names its services
    return roleType == RoleType::CLIENT || roleType == RoleType::WORKER
           || roleType == RoleType::OPERATOR;
}

} // namespace

std::string_view fromRoleType(const RoleType roleType)
{
    switch (roleType) {
    case RoleType::CLIENT: {
        return {"client"};
    }
    case RoleType::WORKER: {
        return {"worker"};
    }
    case RoleType::MONITOR: {
        return {"monitor"};
    }
    case RoleType::OPERATOR: {
        return {"operator"};
    }
    case RoleType::UNKNOWN:
    default: {
        return {"unknown"};
    }
    }
}

RoleType toRoleType(const std::string_view roleType)
{
    if (roleType == std::string_view("client")) {
        return RoleType::CLIENT;
    }
    if (roleType == std::string_view("worker")) {
        return RoleType::WORKER;
    }
    if (roleType == std::string_view("monitor")) {
        return RoleType::MONITOR;
    }
    if (roleType == std::string_view("operator")) {
        return RoleType::OPERATOR;
    }
    return RoleType::UNKNOWN;
}

BrokerSecurity::BrokerSecurity(const size_t clientBurstCount,
                               const std::chrono::milliseconds clientRefillPeriod,
                               const size_t maximumClientUnfinishedCount)
    : clientBurstCount(clientBurstCount)
    , clientRefillPeriod(clientRefillPeriod)
    , maximumClientUnfinishedCount(maximumClientUnfinishedCount)
    , policyLoaded(false)
    , keyPermissions()
    , rateLimiters()
    , submissionTimes()
    , refusedCount(0)
    , brokerPublicKey()
{}

bool BrokerSecurity::loadPolicy(const std::string &keyDirectory, std::string &errorText)
{
    // open the policy file of the key directory
    const std::string policyPath = keyDirectory + "/" + std::string(JobqSettings::POLICY_FILE_NAME);
    std::ifstream policyFile(policyPath);
    if (!policyFile.is_open()) {
        errorText = "the policy file " + policyPath + " can not be read";
        return false;
    }

    // read the lines, a wrong line fails the whole file
    std::map<std::string, KeyPermission> loadedPermissions;
    std::string line;
    size_t lineNumber = 0;
    while (std::getline(policyFile, line)) {
        ++lineNumber;

        // a comment starts at its mark and a blank line holds nothing
        const std::string::size_type commentStart = line.find('#');
        const std::string policyLine = getTrimmedText(
            commentStart == std::string::npos ? line : line.substr(0, commentStart));
        if (policyLine.empty()) {
            continue;
        }

        // line must parse into a permission
        KeyPermission keyPermission;
        std::string lineError;
        if (!BrokerSecurity::parsePolicyLine(policyLine, keyPermission, lineError)) {
            errorText = "line " + std::to_string(lineNumber);
            errorText += " of " + policyPath;
            errorText += ": " + lineError;
            return false;
        }

        // key name must be new
        if (loadedPermissions.count(keyPermission.keyName) > 0) {
            errorText = "line " + std::to_string(lineNumber) + " of " + policyPath
                        + ": the key name " + keyPermission.keyName + " appears twice";
            return false;
        }
        loadedPermissions.emplace(keyPermission.keyName, keyPermission);
    }

    // file must hold at least one key
    if (loadedPermissions.empty()) {
        errorText = "the policy file " + policyPath + " lists no key";
        return false;
    }

    // every key name needs its public key file
    const KeyStore::KeyStore keyStore(keyDirectory);
    std::set<std::string> publicKeys;
    std::map<std::string, KeyPermission>::iterator iterator = loadedPermissions.begin();
    while (iterator != loadedPermissions.end()) {
        const CurveKeys::KeyStatusType keyStatusType
            = keyStore.loadPublicKey(iterator->first, iterator->second.publicKey);
        if (keyStatusType != CurveKeys::KeyStatusType::VALID) {
            errorText = "the public key of " + iterator->first + " in "
                        + keyStore.getPublicKeyPath(iterator->first) + " is "
                        + std::string(CurveKeys::fromKeyStatusType(keyStatusType));
            return false;
        }

        // two names must not share a key, the user id would be ambiguous
        if (!publicKeys.insert(iterator->second.publicKey).second) {
            errorText = "the key name " + iterator->first
                        + " shares its public key with another key name";
            return false;
        }
        ++iterator;
    }

    // the public key of the broker admits the peer broker of a pair
    std::string loadedBrokerPublicKey;
    const CurveKeys::KeyStatusType brokerStatusType
        = keyStore.loadPublicKey(std::string(JobqSettings::BROKER_KEY_NAME), loadedBrokerPublicKey);
    if (brokerStatusType != CurveKeys::KeyStatusType::VALID) {
        errorText = "the public key of the broker in "
                    + keyStore.getPublicKeyPath(std::string(JobqSettings::BROKER_KEY_NAME)) + " is "
                    + std::string(CurveKeys::fromKeyStatusType(brokerStatusType));
        return false;
    }

    // policy loaded successfully
    this->keyPermissions = loadedPermissions;
    this->brokerPublicKey = loadedBrokerPublicKey;
    this->policyLoaded = true;
    errorText.clear();
    return true;
}

JobqDefinitions::JobqStatusType BrokerSecurity::checkWorker(const std::string &userId,
                                                            const std::string_view service) const
{
    // without a policy every worker is allowed
    if (!this->policyLoaded) {
        return JobqDefinitions::JobqStatusType::DONE;
    }

    // key must be a known worker key
    const std::map<std::string, KeyPermission>::const_iterator iterator = this->keyPermissions.find(
        userId);
    if (iterator == this->keyPermissions.cend() || iterator->second.roleType != RoleType::WORKER) {
        return JobqDefinitions::JobqStatusType::NOT_AUTHORISED;
    }

    // key must serve the service
    const std::set<std::string> &services = iterator->second.services;
    const bool allowed = services.count(std::string("*")) > 0
                         || services.count(std::string(service)) > 0;
    if (!allowed) {
        return JobqDefinitions::JobqStatusType::NOT_AUTHORISED;
    }

    // worker allowed
    return JobqDefinitions::JobqStatusType::DONE;
}

JobqDefinitions::JobqStatusType BrokerSecurity::checkSubmission(
    const std::string &clientName,
    const std::string &userId,
    const std::string_view service,
    const size_t payloadSize,
    const size_t clientUnfinishedCount,
    const std::chrono::milliseconds currentTime,
    uint64_t &limit)
{
    // no limit is reached yet
    limit = 0;

    // with a policy the key must be a client or an operator key that may use the service
    if (this->policyLoaded) {
        const std::map<std::string, KeyPermission>::const_iterator iterator = this->keyPermissions
                                                                                  .find(userId);
        const bool known = iterator != this->keyPermissions.cend()
                           && (iterator->second.roleType == RoleType::CLIENT
                               || iterator->second.roleType == RoleType::OPERATOR);
        const bool allowed = known
                             && (iterator->second.services.count(std::string("*")) > 0
                                 || iterator->second.services.count(std::string(service)) > 0);
        if (!allowed) {
            ++this->refusedCount;
            return JobqDefinitions::JobqStatusType::NOT_AUTHORISED;
        }
    }

    // payload must fit the limit
    if (payloadSize > JobqSettings::MaximumPayloadSize) {
        ++this->refusedCount;
        limit = JobqSettings::MaximumPayloadSize;
        return JobqDefinitions::JobqStatusType::PAYLOAD_TOO_LARGE;
    }

    // the quota belongs to the key, or to the client identity without a key
    static constexpr size_t maximumQuotaCount = 65536;
    const std::string quotaName = userId.empty() ? clientName : userId;
    std::map<std::string, RateLimiter::RateLimiter>::iterator limiterIterator
        = this->rateLimiters.find(quotaName);
    if (limiterIterator == this->rateLimiters.end()) {
        // a table that is full takes no new client
        if (this->rateLimiters.size() >= maximumQuotaCount) {
            ++this->refusedCount;
            limit = maximumQuotaCount;
            return JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED;
        }

        // a new client starts with a full bucket
        limiterIterator = this->rateLimiters
                              .emplace(std::piecewise_construct,
                                       std::forward_as_tuple(quotaName),
                                       std::forward_as_tuple(this->clientBurstCount,
                                                             this->clientRefillPeriod))
                              .first;
    }

    // submission must not come faster than the bucket refills
    this->submissionTimes[quotaName] = currentTime;
    if (!limiterIterator->second.getAllowed(currentTime)) {
        ++this->refusedCount;
        limit = this->clientBurstCount;
        return JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED;
    }

    // client must not hold more unfinished jobs than the cap
    if (clientUnfinishedCount >= this->maximumClientUnfinishedCount) {
        ++this->refusedCount;
        limit = this->maximumClientUnfinishedCount;
        return JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED;
    }

    // submission allowed
    return JobqDefinitions::JobqStatusType::DONE;
}

bool BrokerSecurity::checkOperator(const std::string &userId) const
{
    // without a policy every peer is allowed
    if (!this->policyLoaded) {
        return true;
    }

    // key must be an operator key
    const std::map<std::string, KeyPermission>::const_iterator iterator = this->keyPermissions.find(
        userId);
    return iterator != this->keyPermissions.cend()
           && iterator->second.roleType == RoleType::OPERATOR;
}

size_t BrokerSecurity::removeIdleClients(const std::chrono::milliseconds currentTime)
{
    // find the clients that did not submit for the retention period
    std::vector<std::string> idleNames;
    std::for_each(this->submissionTimes.cbegin(),
                  this->submissionTimes.cend(),
                  [currentTime, &idleNames](
                      const std::pair<const std::string, std::chrono::milliseconds> &submissionTime) {
                      // client must be idle for the retention period
                      if (currentTime - submissionTime.second
                          < JobqSettings::RESULT_RETENTION_PERIOD_MSEC) {
                          return;
                      }

                      // keep track of idle clients
                      idleNames.push_back(submissionTime.first);
                  });

    // forget their quotas
    std::for_each(idleNames.cbegin(), idleNames.cend(), [this](const std::string &idleName) {
        this->rateLimiters.erase(idleName);
        this->submissionTimes.erase(idleName);
    });

    // expose the number of forgotten clients
    return idleNames.size();
}

AccessPolicy::AccessPolicy BrokerSecurity::getAccessPolicy() const
{
    // the four domains exist even when no key is allowed in one of them
    AccessPolicy::AccessPolicy accessPolicy;
    const std::string clientDomain(JobqSettings::CLIENT_ZAP_DOMAIN);
    const std::string workerDomain(JobqSettings::WORKER_ZAP_DOMAIN);
    const std::string monitorDomain(JobqSettings::MONITOR_ZAP_DOMAIN);
    const std::string peerDomain(JobqSettings::PEER_ZAP_DOMAIN);
    accessPolicy.addDomain(clientDomain);
    accessPolicy.addDomain(workerDomain);
    accessPolicy.addDomain(monitorDomain);
    accessPolicy.addDomain(peerDomain);

    // every key gets the domains of its role
    std::for_each(this->keyPermissions.cbegin(),
                  this->keyPermissions.cend(),
                  [&accessPolicy, &clientDomain, &workerDomain, &monitorDomain](
                      const std::pair<const std::string, KeyPermission> &keyPermission) {
                      // the role decides the domains
                      const KeyPermission &permission = keyPermission.second;
                      if (permission.roleType == RoleType::CLIENT
                          || permission.roleType == RoleType::OPERATOR) {
                          accessPolicy.allowCurveKey(clientDomain,
                                                     permission.keyName,
                                                     permission.publicKey);
                      }
                      if (permission.roleType == RoleType::WORKER) {
                          accessPolicy.allowCurveKey(workerDomain,
                                                     permission.keyName,
                                                     permission.publicKey);
                      }
                      if (permission.roleType == RoleType::MONITOR
                          || permission.roleType == RoleType::OPERATOR) {
                          accessPolicy.allowCurveKey(monitorDomain,
                                                     permission.keyName,
                                                     permission.publicKey);
                      }
                  });

    // the peer broker uses the key of the broker
    if (!this->brokerPublicKey.empty()) {
        accessPolicy.allowCurveKey(peerDomain,
                                   std::string(JobqSettings::BROKER_KEY_NAME),
                                   this->brokerPublicKey);
    }

    // expose the policy
    return accessPolicy;
}

bool BrokerSecurity::getPolicyLoaded() const
{
    // expose whether a policy was loaded
    return this->policyLoaded;
}

bool BrokerSecurity::getKeyPermission(const std::string &keyName, KeyPermission &keyPermission) const
{
    // key name must be listed
    const std::map<std::string, KeyPermission>::const_iterator iterator = this->keyPermissions.find(
        keyName);
    if (iterator == this->keyPermissions.cend()) {
        return false;
    }

    // expose the permission
    keyPermission = iterator->second;
    return true;
}

size_t BrokerSecurity::getClientCount() const
{
    // expose the number of clients with a quota
    return this->rateLimiters.size();
}

uint64_t BrokerSecurity::getRefusedCount() const
{
    // expose the number of refused checks
    return this->refusedCount;
}

bool BrokerSecurity::parsePolicyLine(const std::string &line,
                                     KeyPermission &keyPermission,
                                     std::string &errorText)
{
    // split the line at its white space
    std::istringstream lineStream(line);
    std::vector<std::string> fields;
    std::string field;
    while (lineStream >> field) {
        fields.push_back(field);
    }

    // line holds a key name, a role and at most a list of services
    static constexpr size_t minimumFieldCount = 2;
    static constexpr size_t maximumFieldCount = 3;
    if (fields.size() < minimumFieldCount || fields.size() > maximumFieldCount) {
        errorText = "a line holds a key name, a role and the services, not "
                    + std::to_string(fields.size()) + " fields";
        return false;
    }

    // role must be a known one
    const RoleType roleType = toRoleType(fields.at(1));
    if (roleType == RoleType::UNKNOWN) {
        errorText = "the role " + fields.at(1) + " is unknown";
        return false;
    }

    // services stand with the roles that use them and with no other role
    const bool servicesGiven = fields.size() == maximumFieldCount;
    if (getRoleHoldsServices(roleType) && !servicesGiven) {
        errorText = "the role " + fields.at(1) + " of " + fields.at(0) + " needs its services";
        return false;
    }
    if (!getRoleHoldsServices(roleType) && servicesGiven) {
        errorText = "the role " + fields.at(1) + " of " + fields.at(0) + " takes no services";
        return false;
    }

    // every service must be the star or a valid name
    std::set<std::string> services;
    if (servicesGiven) {
        const std::vector<std::string> serviceNames = getSplitText(fields.at(2), ',');
        const bool valid = std::all_of(serviceNames.cbegin(),
                                       serviceNames.cend(),
                                       [](const std::string &serviceName) {
                                           return serviceName == std::string("*")
                                                  || getServiceNameValid(serviceName);
                                       });
        if (!valid) {
            errorText = "the services " + fields.at(2) + " of " + fields.at(0) + " are not valid";
            return false;
        }
        services.insert(serviceNames.cbegin(), serviceNames.cend());
    }

    // line parsed successfully
    keyPermission.keyName = fields.at(0);
    keyPermission.roleType = roleType;
    keyPermission.services = services;
    keyPermission.publicKey.clear();
    return true;
}

} // namespace netcom::BrokerSecurity
