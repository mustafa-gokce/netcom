#ifndef NETCOM_SESSION_TABLE_H
#define NETCOM_SESSION_TABLE_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "../../../core/include/Clock.h"
#include "../../../security/include/TokenAuthority.h"
#include "../include/LedgerDefinitions.h"

namespace netcom::SessionTable {

/*
 * Failed logins of one user within the failure period.
 */
struct LoginFailureState
{
    uint32_t failureCount = 0; // failed logins within the failure period
    std::chrono::milliseconds firstFailureTime
        = std::chrono::milliseconds::zero(); // steady time of the first counted failure
    std::chrono::milliseconds lockedUntilTime
        = std::chrono::milliseconds::zero(); // steady time at which the lockout ends, zero for none
};

class SessionTable final
{
public:
    /*
     * Sessions of the ledger: signed tokens and the lockout after failed logins (added in L065).
     * A token is issued by TokenAuthority for the audience "ledger" and bound to the ZAP user id of the connection.
     * A token copied to another CURVE key is therefore refused.
     * The server keeps no session state besides the lockout table.
     * After the maximum number of failures within the failure period a user is locked out for the lockout period.
     * The lockout table is bounded; the oldest entries go first when it is full.
     * Every method is safe to call from the worker threads at the same time.
     */
    explicit SessionTable(const Clock::Clock &clock,
                          const std::vector<uint8_t> &sessionKey,
                          std::chrono::milliseconds lifetime);
    ~SessionTable();

    // delete copy constructor and copy assignment operator
    SessionTable(const SessionTable &) = delete;
    SessionTable &operator=(const SessionTable &) = delete;

    // delete move constructor and move assignment operator
    SessionTable(SessionTable &&) = delete;
    SessionTable &operator=(SessionTable &&) = delete;

public:
    /*
     * Check before the password hash is computed whether a user may try to log in, ACCOUNT_LOCKED during a lockout.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType checkLogin(const std::string &userName);

    /*
     * Finish a login whose password was checked: count a failure, or issue a token bound to the binding.
     * A failure gives INVALID_CREDENTIALS, or ACCOUNT_LOCKED when it starts the lockout.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType completeLogin(
        const std::string &userName,
        bool passwordValid,
        const std::vector<uint8_t> &binding,
        std::vector<uint8_t> &token,
        std::chrono::milliseconds &expiryTime);

    /*
     * Verify the token of a request against the binding of its connection and get the user it names.
     * An empty or forged token gives NOT_AUTHENTICATED, an expired one SESSION_EXPIRED.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType verify(const std::vector<uint8_t> &token,
                                                             const std::vector<uint8_t> &binding,
                                                             std::string &userName) const;

    /*
     * Forget the failures that are older than the failure period and the lockouts that ended.
     */
    void prune();

public:
    /*
     * Get the number of users that are locked out now.
     */
    [[nodiscard]] size_t getLockedUserCount() const;

    /*
     * Get the number of issued tokens.
     */
    [[nodiscard]] uint64_t getIssuedCount() const;

    /*
     * Get the number of failed logins.
     */
    [[nodiscard]] uint64_t getFailureCount() const;

private:
    mutable std::mutex sessionMutex; // lock of the lockout table and the counters
    const Clock::Clock &clock;       // reference for clock
    const TokenAuthority::TokenAuthority tokenAuthority; // issuer and verifier of the tokens
    std::map<std::string, LoginFailureState> loginFailureStates; // failed logins by user name
    uint64_t issuedCount;                                        // issued tokens
    uint64_t failureCount;                                       // failed logins
};

} // namespace netcom::SessionTable

#endif // NETCOM_SESSION_TABLE_H
