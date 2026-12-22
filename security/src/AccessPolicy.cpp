#include "../include/AccessPolicy.h"

#include "../include/Crypto.h"

namespace netcom::AccessPolicy {

uint16_t fromZapStatusType(const ZapStatusType zapStatusType)
{
    return static_cast<uint16_t>(zapStatusType);
}

ZapStatusType toZapStatusType(const uint16_t zapStatusType)
{
    switch (zapStatusType) {
    case static_cast<uint16_t>(ZapStatusType::SUCCESS): {
        return ZapStatusType::SUCCESS;
    }
    case static_cast<uint16_t>(ZapStatusType::TEMPORARY_ERROR): {
        return ZapStatusType::TEMPORARY_ERROR;
    }
    case static_cast<uint16_t>(ZapStatusType::FAILURE): {
        return ZapStatusType::FAILURE;
    }
    case static_cast<uint16_t>(ZapStatusType::INTERNAL_ERROR): {
        return ZapStatusType::INTERNAL_ERROR;
    }
    default: {
        return ZapStatusType::UNKNOWN;
    }
    }
}

std::string_view getZapStatusTypeText(const ZapStatusType zapStatusType)
{
    switch (zapStatusType) {
    case ZapStatusType::SUCCESS: {
        return {"SUCCESS"};
    }
    case ZapStatusType::TEMPORARY_ERROR: {
        return {"TEMPORARY_ERROR"};
    }
    case ZapStatusType::FAILURE: {
        return {"FAILURE"};
    }
    case ZapStatusType::INTERNAL_ERROR: {
        return {"INTERNAL_ERROR"};
    }
    case ZapStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

AccessPolicy::AccessPolicy()
    : domainPolicies()
{}

void AccessPolicy::addDomain(const std::string &domain)
{
    // add the domain without rules unless it exists
    this->domainPolicies.emplace(domain, DomainPolicy());
}

void AccessPolicy::allowCurveKey(const std::string &domain,
                                 const std::string &keyName,
                                 const std::string &publicKey)
{
    // allow the key under its name in a new or known domain
    this->domainPolicies[domain].curveKeyNames[publicKey] = keyName;
}

void AccessPolicy::removeCurveKey(const std::string &domain, const std::string &publicKey)
{
    // domain must exist
    const std::map<std::string, DomainPolicy>::iterator domainPolicy = this->domainPolicies.find(
        domain);
    if (domainPolicy == this->domainPolicies.end()) {
        return;
    }

    // remove the key so that its next connection is denied
    domainPolicy->second.curveKeyNames.erase(publicKey);
}

void AccessPolicy::allowPlainUser(const std::string &domain,
                                  const std::string &userName,
                                  const std::string &passwordHash)
{
    // allow the user with the hash of the password in a new or known domain
    this->domainPolicies[domain].passwordHashes[userName] = passwordHash;
}

void AccessPolicy::allowNull(const std::string &domain)
{
    // allow NULL connections in a new or known domain
    this->domainPolicies[domain].nullAllowed = true;
}

void AccessPolicy::allowAddress(const std::string &domain, const std::string &address)
{
    // add the address to the allow list of a new or known domain
    this->domainPolicies[domain].allowedAddresses.insert(address);
}

void AccessPolicy::denyAddress(const std::string &domain, const std::string &address)
{
    // add the address to the deny list of a new or known domain
    this->domainPolicies[domain].deniedAddresses.insert(address);
}

ZapStatusType AccessPolicy::decide(const ZapRequest &zapRequest, std::string &userId) const
{
    // clear the user id that only an allowed peer sets
    userId.clear();

    // domain must be known
    const std::map<std::string, DomainPolicy>::const_iterator domainPolicy
        = this->domainPolicies.find(zapRequest.domain);
    if (domainPolicy == this->domainPolicies.end()) {
        return ZapStatusType::FAILURE;
    }
    const DomainPolicy &policy = domainPolicy->second;

    // address must not be on the deny list that wins over every allow rule
    if (policy.deniedAddresses.count(zapRequest.address) > 0) {
        return ZapStatusType::FAILURE;
    }

    // address must be on the allow list when the list is not empty
    if (!policy.allowedAddresses.empty() && policy.allowedAddresses.count(zapRequest.address) == 0) {
        return ZapStatusType::FAILURE;
    }

    // decide by the mechanism
    switch (zapRequest.mechanismType) {
    case Definitions::MechanismType::NONE: {
        // NULL needs the allow flag and has no identity for the user id
        return policy.nullAllowed ? ZapStatusType::SUCCESS : ZapStatusType::FAILURE;
    }
    case Definitions::MechanismType::PLAIN: {
        // libsodium must be initialized to decide
        if (!Crypto::initialize()) {
            return ZapStatusType::INTERNAL_ERROR;
        }

        // user must be known
        const std::map<std::string, std::string>::const_iterator passwordHash
            = policy.passwordHashes.find(zapRequest.userName);
        if (passwordHash == policy.passwordHashes.end()) {
            return ZapStatusType::FAILURE;
        }

        // password must match the hash of the user
        if (!Crypto::getPasswordValid(passwordHash->second, zapRequest.password)) {
            return ZapStatusType::FAILURE;
        }

        // the user name becomes the user id
        userId = zapRequest.userName;
        return ZapStatusType::SUCCESS;
    }
    case Definitions::MechanismType::CURVE: {
        // key must be allowed
        const std::map<std::string, std::string>::const_iterator keyName = policy.curveKeyNames.find(
            zapRequest.clientPublicKey);
        if (keyName == policy.curveKeyNames.end()) {
            return ZapStatusType::FAILURE;
        }

        // the key name becomes the user id
        userId = keyName->second;
        return ZapStatusType::SUCCESS;
    }
    case Definitions::MechanismType::GSSAPI:
    case Definitions::MechanismType::UNKNOWN:
    default: {
        // netcom serves no other mechanism
        return ZapStatusType::FAILURE;
    }
    }
}

bool AccessPolicy::getDomainKnown(const std::string &domain) const
{
    // expose whether the domain exists
    return this->domainPolicies.count(domain) > 0;
}

size_t AccessPolicy::getCurveKeyCount(const std::string &domain) const
{
    // domain must exist
    const std::map<std::string, DomainPolicy>::const_iterator domainPolicy = this->domainPolicies
                                                                                 .find(domain);
    if (domainPolicy == this->domainPolicies.end()) {
        return 0;
    }

    // expose the number of keys
    return domainPolicy->second.curveKeyNames.size();
}

} // namespace netcom::AccessPolicy
