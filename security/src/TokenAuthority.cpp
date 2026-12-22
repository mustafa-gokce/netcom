#include "../include/TokenAuthority.h"

#include <limits>
#include <numeric>

#include <sodium.h>

#include "../../core/include/Definitions.h"
#include "../include/Crypto.h"

namespace netcom::TokenAuthority {

namespace {

/*
 * Get whether a field of the size fits behind its 32-bit length.
 */
[[nodiscard]] bool getFieldSizeValid(const size_t size)
{
    // expose whether the size fits into 32 bits
    return static_cast<uint64_t>(size) <= std::numeric_limits<uint32_t>::max();
}

/*
 * Append the lowest bytes of a number to bytes in network byte order.
 */
void appendNumber(std::vector<uint8_t> &bytes, const uint64_t number, const size_t byteCount)
{
    // write the bytes from the most significant one
    static constexpr size_t byteBits = 8;
    static constexpr uint64_t byteMask = 0xFF;
    for (size_t index = 0; index < byteCount; ++index) {
        const size_t shift = (byteCount - 1 - index) * byteBits;
        bytes.push_back(static_cast<uint8_t>((number >> shift) & byteMask));
    }
}

/*
 * Append a field to bytes: its 32-bit length and then its content.
 */
void appendField(std::vector<uint8_t> &bytes, const uint8_t *data, const size_t size)
{
    // write the length and the content
    static constexpr size_t lengthSize = 4;
    appendNumber(bytes, size, lengthSize);
    bytes.insert(bytes.end(), data, data + size);
}

/*
 * Append a text field to bytes.
 */
void appendText(std::vector<uint8_t> &bytes, const std::string_view text)
{
    // write the characters as bytes
    appendField(bytes, reinterpret_cast<const uint8_t *>(text.data()), text.size());
}

/*
 * Append a time field to bytes: its length and the milliseconds in 8 bytes of network byte order.
 */
void appendTime(std::vector<uint8_t> &bytes, const std::chrono::milliseconds time)
{
    // write the length and the two's complement of the milliseconds
    static constexpr size_t lengthSize = 4;
    static constexpr size_t timeSize = 8;
    appendNumber(bytes, timeSize, lengthSize);
    appendNumber(bytes, static_cast<uint64_t>(time.count()), timeSize);
}

/*
 * Get the number that bytes hold in network byte order.
 */
[[nodiscard]] uint64_t getNumber(const uint8_t *data, const size_t size)
{
    // join the bytes from the most significant one
    static constexpr size_t byteBits = 8;
    return std::accumulate(data,
                           data + size,
                           static_cast<uint64_t>(0),
                           [](const uint64_t number, const uint8_t byte) {
                               return (number << byteBits) | byte;
                           });
}

/*
 * Read the next field of bytes into a field and move the offset behind it.
 * Get false when the bytes end inside the length or inside the content of the field.
 */
[[nodiscard]] bool readField(const uint8_t *data,
                             const size_t size,
                             size_t &offset,
                             std::vector<uint8_t> &field)
{
    // length must fit into the rest of the bytes
    static constexpr size_t lengthSize = 4;
    if (size - offset < lengthSize) {
        return false;
    }

    // content must fit into the rest of the bytes
    const uint64_t length = getNumber(data + offset, lengthSize);
    if (size - offset - lengthSize < length) {
        return false;
    }

    // set the field and move behind it
    const size_t contentOffset = offset + lengthSize;
    const size_t contentSize = static_cast<size_t>(length);
    field.assign(data + contentOffset, data + contentOffset + contentSize);
    offset = contentOffset + contentSize;

    // field read successfully
    return true;
}

/*
 * Read the next field of bytes into a text and move the offset behind it.
 */
[[nodiscard]] bool readText(const uint8_t *data,
                            const size_t size,
                            size_t &offset,
                            std::string &text)
{
    // field must be complete
    std::vector<uint8_t> field;
    if (!readField(data, size, offset, field)) {
        return false;
    }

    // set the text
    text.assign(field.cbegin(), field.cend());

    // text read successfully
    return true;
}

/*
 * Read the next field of bytes into a time and move the offset behind it.
 */
[[nodiscard]] bool readTime(const uint8_t *data,
                            const size_t size,
                            size_t &offset,
                            std::chrono::milliseconds &time)
{
    // field must be complete
    std::vector<uint8_t> field;
    if (!readField(data, size, offset, field)) {
        return false;
    }

    // field must hold the 8 bytes of the milliseconds
    static constexpr size_t timeSize = 8;
    if (field.size() != timeSize) {
        return false;
    }

    // set the time from the two's complement of the milliseconds
    time = std::chrono::milliseconds(static_cast<int64_t>(getNumber(field.data(), field.size())));

    // time read successfully
    return true;
}

} // namespace

std::string_view fromTokenStatusType(const TokenStatusType tokenStatusType)
{
    switch (tokenStatusType) {
    case TokenStatusType::VALID: {
        return {"VALID"};
    }
    case TokenStatusType::MALFORMED: {
        return {"MALFORMED"};
    }
    case TokenStatusType::EXPIRED: {
        return {"EXPIRED"};
    }
    case TokenStatusType::WRONG_AUDIENCE: {
        return {"WRONG_AUDIENCE"};
    }
    case TokenStatusType::WRONG_AUTHENTICATOR: {
        return {"WRONG_AUTHENTICATOR"};
    }
    case TokenStatusType::FAILED: {
        return {"FAILED"};
    }
    case TokenStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

TokenStatusType toTokenStatusType(const std::string_view tokenStatusType)
{
    if (tokenStatusType == std::string_view("VALID")) {
        return TokenStatusType::VALID;
    }
    if (tokenStatusType == std::string_view("MALFORMED")) {
        return TokenStatusType::MALFORMED;
    }
    if (tokenStatusType == std::string_view("EXPIRED")) {
        return TokenStatusType::EXPIRED;
    }
    if (tokenStatusType == std::string_view("WRONG_AUDIENCE")) {
        return TokenStatusType::WRONG_AUDIENCE;
    }
    if (tokenStatusType == std::string_view("WRONG_AUTHENTICATOR")) {
        return TokenStatusType::WRONG_AUTHENTICATOR;
    }
    if (tokenStatusType == std::string_view("FAILED")) {
        return TokenStatusType::FAILED;
    }
    return TokenStatusType::UNKNOWN;
}

std::vector<uint8_t> getTokenBytes(const Token &token)
{
    // every field must fit behind its 32-bit length
    if (!getFieldSizeValid(token.subject.size()) || !getFieldSizeValid(token.audience.size())
        || !getFieldSizeValid(token.nonce.size())
        || !getFieldSizeValid(token.authenticator.size())) {
        return {};
    }

    // write the fields in the order of the struct
    std::vector<uint8_t> bytes;
    appendText(bytes, token.subject);
    appendText(bytes, token.audience);
    appendTime(bytes, token.expiryTime);
    appendField(bytes, token.nonce.data(), token.nonce.size());
    appendField(bytes, token.authenticator.data(), token.authenticator.size());

    // expose the bytes
    return bytes;
}

bool readToken(const uint8_t *data, const size_t size, Token &token)
{
    // bytes must exist, no bytes hold no field
    if (data == nullptr) {
        return false;
    }

    // every field must be complete in the order of the struct
    Token newToken;
    size_t offset = 0;
    const bool fieldsRead = readText(data, size, offset, newToken.subject)
                            && readText(data, size, offset, newToken.audience)
                            && readTime(data, size, offset, newToken.expiryTime)
                            && readField(data, size, offset, newToken.nonce)
                            && readField(data, size, offset, newToken.authenticator);
    if (!fieldsRead) {
        return false;
    }

    // nothing may follow the last field
    if (offset != size) {
        return false;
    }

    // set the token
    token = newToken;

    // token read successfully
    return true;
}

TokenAuthority::TokenAuthority(const Clock::Clock &clock,
                               const std::vector<uint8_t> &authenticationKey,
                               const std::chrono::milliseconds lifetime)
    : clock(clock)
    , authenticationKey(authenticationKey)
    , lifetime(lifetime)
{}

TokenAuthority::~TokenAuthority()
{
    // wipe the secret key when there is one
    if (!this->authenticationKey.empty()) {
        sodium_memzero(this->authenticationKey.data(), this->authenticationKey.size());
    }
}

TokenStatusType TokenAuthority::issue(const std::string_view subject,
                                      const std::string_view audience,
                                      const std::vector<uint8_t> &binding,
                                      Token &token) const
{
    // key must have the size of an authentication key
    if (this->authenticationKey.size() != Definitions::AUTHENTICATION_KEY_SIZE) {
        return TokenStatusType::FAILED;
    }

    // lifetime must be positive
    if (this->lifetime <= std::chrono::milliseconds::zero()) {
        return TokenStatusType::FAILED;
    }

    // expiry time must not overflow the milliseconds
    const std::chrono::milliseconds currentWallTime = this->clock.getWallTime();
    if (currentWallTime > std::chrono::milliseconds::max() - this->lifetime) {
        return TokenStatusType::FAILED;
    }

    // every field must fit behind its 32-bit length
    if (!getFieldSizeValid(subject.size()) || !getFieldSizeValid(audience.size())
        || !getFieldSizeValid(binding.size())) {
        return TokenStatusType::FAILED;
    }

    // fill the fields of a token that lives for the lifetime from now
    Token newToken;
    newToken.subject = std::string(subject);
    newToken.audience = std::string(audience);
    newToken.expiryTime = currentWallTime + this->lifetime;

    // nonce must come from the system generator
    newToken.nonce = Crypto::getRandomBytes(Definitions::TOKEN_NONCE_SIZE);
    if (newToken.nonce.size() != Definitions::TOKEN_NONCE_SIZE) {
        return TokenStatusType::FAILED;
    }

    // authenticate the fields and the binding
    const std::vector<uint8_t> authenticatedBytes = TokenAuthority::getAuthenticatedBytes(newToken,
                                                                                          binding);
    if (!Crypto::getAuthenticator(authenticatedBytes.data(),
                                  authenticatedBytes.size(),
                                  this->authenticationKey,
                                  newToken.authenticator)) {
        return TokenStatusType::FAILED;
    }

    // set the token
    token = newToken;

    // token issued successfully
    return TokenStatusType::VALID;
}

TokenStatusType TokenAuthority::verify(const Token &token,
                                       const std::string_view audience,
                                       const std::vector<uint8_t> &binding) const
{
    // key must have the size of an authentication key
    if (this->authenticationKey.size() != Definitions::AUTHENTICATION_KEY_SIZE) {
        return TokenStatusType::FAILED;
    }

    // token and binding must fit the layout of a token
    if (token.nonce.size() != Definitions::TOKEN_NONCE_SIZE
        || token.authenticator.size() != Definitions::AUTHENTICATOR_SIZE
        || !getFieldSizeValid(token.subject.size()) || !getFieldSizeValid(token.audience.size())
        || !getFieldSizeValid(binding.size())) {
        return TokenStatusType::MALFORMED;
    }

    // authenticator must belong to the fields and the binding before any field is trusted
    const std::vector<uint8_t> authenticatedBytes = TokenAuthority::getAuthenticatedBytes(token,
                                                                                          binding);
    if (!Crypto::getAuthenticatorValid(authenticatedBytes.data(),
                                       authenticatedBytes.size(),
                                       this->authenticationKey,
                                       token.authenticator)) {
        return TokenStatusType::WRONG_AUTHENTICATOR;
    }

    // audience must be the one of the verifier
    if (token.audience != audience) {
        return TokenStatusType::WRONG_AUDIENCE;
    }

    // wall time must not be later than the expiry time
    if (this->clock.getWallTime() > token.expiryTime) {
        return TokenStatusType::EXPIRED;
    }

    // token verified successfully
    return TokenStatusType::VALID;
}

std::chrono::milliseconds TokenAuthority::getLifetime() const
{
    // expose the lifetime
    return this->lifetime;
}

std::vector<uint8_t> TokenAuthority::getAuthenticatedBytes(const Token &token,
                                                           const std::vector<uint8_t> &binding)
{
    // write the fields without the authenticator and then the binding that the token does not carry
    std::vector<uint8_t> bytes;
    appendText(bytes, token.subject);
    appendText(bytes, token.audience);
    appendTime(bytes, token.expiryTime);
    appendField(bytes, token.nonce.data(), token.nonce.size());
    appendField(bytes, binding.data(), binding.size());

    // expose the bytes
    return bytes;
}

} // namespace netcom::TokenAuthority
