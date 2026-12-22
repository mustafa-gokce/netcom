#ifndef NETCOM_TOKEN_AUTHORITY_H
#define NETCOM_TOKEN_AUTHORITY_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../../core/include/Clock.h"

namespace netcom::TokenAuthority {

/*
 * Token status type.
 */
enum class TokenStatusType : uint8_t {
    UNKNOWN = 0,             // unknown token status
    VALID = 1,               // token is valid
    MALFORMED = 2,           // token bytes have no token layout
    EXPIRED = 3,             // expiry time of the token passed
    WRONG_AUDIENCE = 4,      // token was issued for another audience
    WRONG_AUTHENTICATOR = 5, // authenticator does not belong to the fields and the binding
    FAILED = 6,              // key or lifetime is unusable or libsodium failed
};

/*
 * Token status type to string.
 */
std::string_view fromTokenStatusType(TokenStatusType tokenStatusType);

/*
 * String to token status type.
 */
TokenStatusType toTokenStatusType(std::string_view tokenStatusType);

/*
 * Short-lived signed token: subject, audience, expiry time and nonce with their authenticator.
 */
struct Token
{
    std::string subject;  // name of the holder
    std::string audience; // service that accepts the token
    std::chrono::milliseconds expiryTime
        = std::chrono::milliseconds::zero(); // wall time after which the token is refused
    std::vector<uint8_t> nonce;              // random bytes that make the token unique
    std::vector<uint8_t> authenticator;      // HMAC-SHA-512-256 of the fields and the binding
};

/*
 * Get the bytes of a token: every field with a 32-bit length in front, in the order of the struct.
 * Get no bytes when a field is too long for its length.
 */
[[nodiscard]] std::vector<uint8_t> getTokenBytes(const Token &token);

/*
 * Read a token from its bytes, get false for bytes without the token layout.
 */
[[nodiscard]] bool readToken(const uint8_t *data, size_t size, Token &token);

class TokenAuthority final
{
public:
    /*
     * Issuer and verifier of tokens under one secret key, checked against the wall time of the clock (added in L065).
     * The binding, such as the CURVE public key of a session, enters the authenticator but not the token.
     * A token therefore holds only for the connection that it was bound to.
     */
    explicit TokenAuthority(const Clock::Clock &clock,
                            const std::vector<uint8_t> &authenticationKey,
                            std::chrono::milliseconds lifetime);
    ~TokenAuthority();

    // delete copy constructor and copy assignment operator
    TokenAuthority(const TokenAuthority &) = delete;
    TokenAuthority &operator=(const TokenAuthority &) = delete;

    // delete move constructor and move assignment operator
    TokenAuthority(TokenAuthority &&) = delete;
    TokenAuthority &operator=(TokenAuthority &&) = delete;

public:
    /*
     * Issue a token for a subject and an audience, bound to the binding bytes.
     * Get FAILED for a key of the wrong size or a lifetime that is not positive.
     * Get FAILED as well when the expiry time would leave the range of the milliseconds.
     */
    [[nodiscard]] TokenStatusType issue(std::string_view subject,
                                        std::string_view audience,
                                        const std::vector<uint8_t> &binding,
                                        Token &token) const;

    /*
     * Verify a token for an audience and the binding bytes of the connection that shows it.
     * The checks run in this order: layout, authenticator, audience, expiry time.
     * A token is expired when the wall time of the clock is later than its expiry time.
     */
    [[nodiscard]] TokenStatusType verify(const Token &token,
                                         std::string_view audience,
                                         const std::vector<uint8_t> &binding) const;

public:
    /*
     * Get the lifetime of an issued token.
     */
    [[nodiscard]] std::chrono::milliseconds getLifetime() const;

private:
    /*
     * Get the bytes that the authenticator covers: the fields without the authenticator and the binding.
     */
    [[nodiscard]] static std::vector<uint8_t> getAuthenticatedBytes(
        const Token &token, const std::vector<uint8_t> &binding);

private:
    const Clock::Clock &clock;                // reference for clock
    std::vector<uint8_t> authenticationKey;   // secret key, never logged, wiped at the end
    const std::chrono::milliseconds lifetime; // lifetime of an issued token
};

} // namespace netcom::TokenAuthority

#endif // NETCOM_TOKEN_AUTHORITY_H
