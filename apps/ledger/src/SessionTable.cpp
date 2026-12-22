#include "../include/SessionTable.h"

#include <algorithm>
#include <iterator>

#include "../../../core/include/Utils.h"
#include "../include/LedgerSettings.h"

namespace netcom::SessionTable {

namespace {

/*
 * Get whether the lockout of a state is running at a steady time.
 */
[[nodiscard]] bool getLocked(const LoginFailureState &loginFailureState,
                             const std::chrono::milliseconds currentTime)
{
    // a lockout is running until its end time
    return loginFailureState.lockedUntilTime > std::chrono::milliseconds::zero()
           && currentTime < loginFailureState.lockedUntilTime;
}

/*
 * Get whether a state holds nothing that still counts at a steady time.
 */
[[nodiscard]] bool getExpired(const LoginFailureState &loginFailureState,
                              const std::chrono::milliseconds currentTime)
{
    // a lockout that ended or a failure period that passed leaves nothing to remember
    if (loginFailureState.lockedUntilTime > std::chrono::milliseconds::zero()) {
        return currentTime >= loginFailureState.lockedUntilTime;
    }
    return currentTime - loginFailureState.firstFailureTime
           >= LedgerSettings::LOGIN_FAILURE_PERIOD_MSEC;
}

} // namespace

SessionTable::SessionTable(const Clock::Clock &clock,
                           const std::vector<uint8_t> &sessionKey,
                           const std::chrono::milliseconds lifetime)
    : sessionMutex()
    , clock(clock)
    , tokenAuthority(clock, sessionKey, lifetime)
    , loginFailureStates()
    , issuedCount(0)
    , failureCount(0)
{}

SessionTable::~SessionTable() {}

LedgerDefinitions::LedgerStatusType SessionTable::checkLogin(const std::string &userName)
{
    // lock the table
    const std::lock_guard<std::mutex> locker(this->sessionMutex);

    // a user without failures may try
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    const std::map<std::string, LoginFailureState>::const_iterator iterator
        = this->loginFailureStates.find(userName);
    if (iterator == this->loginFailureStates.cend()) {
        return LedgerDefinitions::LedgerStatusType::ACCEPTED;
    }

    // a running lockout refuses the user before any hash is computed
    if (getLocked(iterator->second, currentTime)) {
        return LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED;
    }

    // user may try
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

LedgerDefinitions::LedgerStatusType SessionTable::completeLogin(const std::string &userName,
                                                                const bool passwordValid,
                                                                const std::vector<uint8_t> &binding,
                                                                std::vector<uint8_t> &token,
                                                                std::chrono::milliseconds &expiryTime)
{
    // lock the table
    const std::lock_guard<std::mutex> locker(this->sessionMutex);
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    const std::map<std::string, LoginFailureState>::iterator iterator = this->loginFailureStates
                                                                            .find(userName);

    // a lockout that started while the hash ran refuses the login even with the right password
    if (iterator != this->loginFailureStates.end() && getLocked(iterator->second, currentTime)) {
        return LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED;
    }

    // a failure is counted
    if (!passwordValid) {
        ++this->failureCount;

        // a state that ended is forgotten
        if (iterator != this->loginFailureStates.end()
            && getExpired(iterator->second, currentTime)) {
            this->loginFailureStates.erase(iterator);
        }

        // the table stays bounded, the oldest user that is not locked goes first
        if (this->loginFailureStates.find(userName) == this->loginFailureStates.end()
            && this->loginFailureStates.size() >= LedgerSettings::MAXIMUM_LOGIN_FAILURE_USER_COUNT) {
            const std::map<std::string, LoginFailureState>::iterator oldestIterator
                = std::min_element(
                    this->loginFailureStates.begin(),
                    this->loginFailureStates.end(),
                    [currentTime](const std::pair<const std::string, LoginFailureState> &first,
                                  const std::pair<const std::string, LoginFailureState> &second) {
                        const bool firstLocked = getLocked(first.second, currentTime);
                        const bool secondLocked = getLocked(second.second, currentTime);
                        if (firstLocked != secondLocked) {
                            return secondLocked;
                        }
                        return first.second.firstFailureTime < second.second.firstFailureTime;
                    });
            this->loginFailureStates.erase(oldestIterator);
        }

        // count the failure within its period
        LoginFailureState &loginFailureState = this->loginFailureStates[userName];
        if (loginFailureState.failureCount == 0) {
            loginFailureState.firstFailureTime = currentTime;
        }
        ++loginFailureState.failureCount;

        // enough failures start the lockout
        if (loginFailureState.failureCount >= LedgerSettings::MAXIMUM_LOGIN_FAILURE_COUNT) {
            loginFailureState.lockedUntilTime = currentTime
                                                + LedgerSettings::LOGIN_LOCKOUT_PERIOD_MSEC;
            return LedgerDefinitions::LedgerStatusType::ACCOUNT_LOCKED;
        }
        return LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS;
    }

    // a right password forgets the failures of the user
    if (iterator != this->loginFailureStates.end()) {
        this->loginFailureStates.erase(iterator);
    }

    // token is bound to the connection
    TokenAuthority::Token issuedToken;
    const TokenAuthority::TokenStatusType tokenStatusType
        = this->tokenAuthority.issue(userName, LedgerSettings::TOKEN_AUDIENCE, binding, issuedToken);
    if (tokenStatusType != TokenAuthority::TokenStatusType::VALID) {
        // warn the user
        const std::string warningMessage = "SessionTable can not issue a token: "
                                           + std::string(TokenAuthority::fromTokenStatusType(
                                               tokenStatusType));
        Utils::logWarning(warningMessage);
        return LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
    }
    const std::vector<uint8_t> tokenBytes = TokenAuthority::getTokenBytes(issuedToken);
    if (tokenBytes.empty()) {
        return LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
    }

    // set the results
    token = tokenBytes;
    expiryTime = issuedToken.expiryTime;
    ++this->issuedCount;

    // login completed successfully
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

LedgerDefinitions::LedgerStatusType SessionTable::verify(const std::vector<uint8_t> &token,
                                                         const std::vector<uint8_t> &binding,
                                                         std::string &userName) const
{
    // token must be present and have the layout of a token
    TokenAuthority::Token readTokenResult;
    if (token.empty() || !TokenAuthority::readToken(token.data(), token.size(), readTokenResult)) {
        return LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED;
    }

    // token must be signed for the audience and the binding
    const TokenAuthority::TokenStatusType tokenStatusType
        = this->tokenAuthority.verify(readTokenResult, LedgerSettings::TOKEN_AUDIENCE, binding);
    if (tokenStatusType == TokenAuthority::TokenStatusType::EXPIRED) {
        return LedgerDefinitions::LedgerStatusType::SESSION_EXPIRED;
    }
    if (tokenStatusType != TokenAuthority::TokenStatusType::VALID) {
        return LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED;
    }

    // set the user
    userName = readTokenResult.subject;

    // token verified successfully
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

void SessionTable::prune()
{
    // lock the table
    const std::lock_guard<std::mutex> locker(this->sessionMutex);

    // forget the states that hold nothing that counts
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    std::map<std::string, LoginFailureState>::iterator iterator = this->loginFailureStates.begin();
    while (iterator != this->loginFailureStates.end()) {
        if (getExpired(iterator->second, currentTime)) {
            iterator = this->loginFailureStates.erase(iterator);
        } else {
            ++iterator;
        }
    }
}

size_t SessionTable::getLockedUserCount() const
{
    // lock the table
    const std::lock_guard<std::mutex> locker(this->sessionMutex);

    // count the running lockouts
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    return static_cast<size_t>(
        std::count_if(this->loginFailureStates.cbegin(),
                      this->loginFailureStates.cend(),
                      [currentTime](const std::pair<const std::string, LoginFailureState> &entry) {
                          return getLocked(entry.second, currentTime);
                      }));
}

uint64_t SessionTable::getIssuedCount() const
{
    // read the counter under the lock of the table
    const std::lock_guard<std::mutex> locker(this->sessionMutex);
    return this->issuedCount;
}

uint64_t SessionTable::getFailureCount() const
{
    // read the counter under the lock of the table
    const std::lock_guard<std::mutex> locker(this->sessionMutex);
    return this->failureCount;
}

} // namespace netcom::SessionTable
