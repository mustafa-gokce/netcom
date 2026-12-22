#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../security/include/Crypto.h"
#include "../security/include/TokenAuthority.h"
#include "../tests/MockClock.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestTokenAuthority
{
public:
    /*
     * Token authority test fixture.
     */
    TestTokenAuthority()
        : mockClock(5000ms, 1700000000000ms)
        , authenticationKey(Crypto::getRandomBytes(Definitions::AUTHENTICATION_KEY_SIZE))
        , binding(getBytes("client-public-key-of-the-connection"))
        , tokenAuthority(this->mockClock, this->authenticationKey, this->lifetime)
    {
        // the tests need libsodium and a key of the right size
        REQUIRE(Crypto::initialize());
        REQUIRE(this->authenticationKey.size() == Definitions::AUTHENTICATION_KEY_SIZE);
    }
    ~TestTokenAuthority() = default;

    /*
     * Get the bytes of a text.
     */
    [[nodiscard]] static std::vector<uint8_t> getBytes(const std::string &text)
    {
        // expose the characters as bytes
        return std::vector<uint8_t>(text.begin(), text.end());
    }

    /*
     * Issue a token of the fixture authority and require that it worked.
     */
    [[nodiscard]] TokenAuthority::Token getIssuedToken()
    {
        // issue for alice at the ledger
        TokenAuthority::Token token;
        REQUIRE(this->tokenAuthority.issue("alice", "ledger", this->binding, token)
                == TokenAuthority::TokenStatusType::VALID);

        // expose the token
        return token;
    }

    // delete copy and move operators
    TestTokenAuthority(const TestTokenAuthority &other) = delete;
    TestTokenAuthority &operator=(const TestTokenAuthority &other) = delete;
    TestTokenAuthority(TestTokenAuthority &&other) noexcept = delete;
    TestTokenAuthority &operator=(TestTokenAuthority &&other) noexcept = delete;

protected:
    static constexpr std::chrono::milliseconds lifetime = 60000ms; // lifetime of the issued tokens

    MockClock::MockClock mockClock;                // clock that the test moves
    std::vector<uint8_t> authenticationKey;        // random key of the authority
    std::vector<uint8_t> binding;                  // binding of the connection that shows the token
    TokenAuthority::TokenAuthority tokenAuthority; // authority under test
};

TEST_CASE_METHOD(TestTokenAuthority,
                 "Token status type can be converted to string",
                 "[TokenAuthority][fromTokenStatusType]")
{
    // check every value by its name
    REQUIRE(TokenAuthority::fromTokenStatusType(TokenAuthority::TokenStatusType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(TokenAuthority::fromTokenStatusType(TokenAuthority::TokenStatusType::VALID) == "VALID");
    REQUIRE(TokenAuthority::fromTokenStatusType(TokenAuthority::TokenStatusType::MALFORMED)
            == "MALFORMED");
    REQUIRE(TokenAuthority::fromTokenStatusType(TokenAuthority::TokenStatusType::EXPIRED)
            == "EXPIRED");
    REQUIRE(TokenAuthority::fromTokenStatusType(TokenAuthority::TokenStatusType::WRONG_AUDIENCE)
            == "WRONG_AUDIENCE");
    REQUIRE(TokenAuthority::fromTokenStatusType(TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR)
            == "WRONG_AUTHENTICATOR");
    REQUIRE(TokenAuthority::fromTokenStatusType(TokenAuthority::TokenStatusType::FAILED)
            == "FAILED");

    // check a value outside the enum
    REQUIRE(TokenAuthority::fromTokenStatusType(static_cast<TokenAuthority::TokenStatusType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Token status type can be converted from string",
                 "[TokenAuthority][toTokenStatusType]")
{
    // check every name
    REQUIRE(TokenAuthority::toTokenStatusType("UNKNOWN")
            == TokenAuthority::TokenStatusType::UNKNOWN);
    REQUIRE(TokenAuthority::toTokenStatusType("VALID") == TokenAuthority::TokenStatusType::VALID);
    REQUIRE(TokenAuthority::toTokenStatusType("MALFORMED")
            == TokenAuthority::TokenStatusType::MALFORMED);
    REQUIRE(TokenAuthority::toTokenStatusType("EXPIRED")
            == TokenAuthority::TokenStatusType::EXPIRED);
    REQUIRE(TokenAuthority::toTokenStatusType("WRONG_AUDIENCE")
            == TokenAuthority::TokenStatusType::WRONG_AUDIENCE);
    REQUIRE(TokenAuthority::toTokenStatusType("WRONG_AUTHENTICATOR")
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);
    REQUIRE(TokenAuthority::toTokenStatusType("FAILED") == TokenAuthority::TokenStatusType::FAILED);

    // check texts that name no value
    REQUIRE(TokenAuthority::toTokenStatusType("") == TokenAuthority::TokenStatusType::UNKNOWN);
    REQUIRE(TokenAuthority::toTokenStatusType("expired")
            == TokenAuthority::TokenStatusType::UNKNOWN);
    REQUIRE(TokenAuthority::toTokenStatusType("EXPIRED ")
            == TokenAuthority::TokenStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Token bytes hold every field with a 32-bit length in front",
                 "[TokenAuthority][testTokenBytes]")
{
    // a token with small fields
    TokenAuthority::Token token;
    token.subject = "ab";
    token.audience = "c";
    token.expiryTime = std::chrono::milliseconds(0x0102030405060708);
    token.nonce = {0x09};
    token.authenticator = {0x0A, 0x0B};

    // the layout follows the order of the struct (lengths in network byte order)
    const std::vector<uint8_t> expectedBytes = {
        0x00, 0x00, 0x00, 0x02, 'a',  'b',                                      // subject
        0x00, 0x00, 0x00, 0x01, 'c',                                            // audience
        0x00, 0x00, 0x00, 0x08, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, // expiry time
        0x00, 0x00, 0x00, 0x01, 0x09,                                           // nonce
        0x00, 0x00, 0x00, 0x02, 0x0A, 0x0B,                                     // authenticator
    };
    REQUIRE(TokenAuthority::getTokenBytes(token) == expectedBytes);

    // an empty token has four empty fields and the eight bytes of the expiry time
    const std::vector<uint8_t> emptyBytes = TokenAuthority::getTokenBytes(TokenAuthority::Token());
    static constexpr size_t emptyTokenSize = 4 + 4 + 12 + 4 + 4;
    REQUIRE(emptyBytes.size() == emptyTokenSize);
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Token bytes read back to the token",
                 "[TokenAuthority][testReadToken]")
{
    // an issued token survives the bytes
    const TokenAuthority::Token token = getIssuedToken();
    const std::vector<uint8_t> bytes = TokenAuthority::getTokenBytes(token);
    TokenAuthority::Token readBack;
    REQUIRE(TokenAuthority::readToken(bytes.data(), bytes.size(), readBack));
    REQUIRE(readBack.subject == token.subject);
    REQUIRE(readBack.audience == token.audience);
    REQUIRE(readBack.expiryTime == token.expiryTime);
    REQUIRE((readBack.nonce == token.nonce));
    REQUIRE((readBack.authenticator == token.authenticator));

    // an empty token survives too
    const std::vector<uint8_t> emptyBytes = TokenAuthority::getTokenBytes(TokenAuthority::Token());
    TokenAuthority::Token emptyToken;
    emptyToken.subject = "stale";
    REQUIRE(TokenAuthority::readToken(emptyBytes.data(), emptyBytes.size(), emptyToken));
    REQUIRE(emptyToken.subject.empty());
    REQUIRE(emptyToken.expiryTime == 0ms);

    // texts with NUL bytes and bytes above 127 survive
    TokenAuthority::Token oddToken;
    oddToken.subject = std::string("a\0b\xE4", 4);
    oddToken.audience = std::string(1000, '\0');
    oddToken.expiryTime = 1700000000000ms;
    oddToken.nonce = std::vector<uint8_t>(300, 0xFF);
    const std::vector<uint8_t> oddBytes = TokenAuthority::getTokenBytes(oddToken);
    TokenAuthority::Token oddReadBack;
    REQUIRE(TokenAuthority::readToken(oddBytes.data(), oddBytes.size(), oddReadBack));
    REQUIRE((oddReadBack.subject == oddToken.subject));
    REQUIRE((oddReadBack.audience == oddToken.audience));
    REQUIRE(oddReadBack.expiryTime == oddToken.expiryTime);
    REQUIRE((oddReadBack.nonce == oddToken.nonce));
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Bytes without the token layout are refused",
                 "[TokenAuthority][testReadTokenRefusals]")
{
    const TokenAuthority::Token token = getIssuedToken();
    const std::vector<uint8_t> bytes = TokenAuthority::getTokenBytes(token);
    TokenAuthority::Token readBack;
    readBack.subject = "unchanged";

    // every cut of the bytes is refused
    for (size_t size = 0; size < bytes.size(); ++size) {
        REQUIRE_FALSE(TokenAuthority::readToken(bytes.data(), size, readBack));
    }

    // one byte too many is refused
    std::vector<uint8_t> longBytes = bytes;
    longBytes.push_back(0);
    REQUIRE_FALSE(TokenAuthority::readToken(longBytes.data(), longBytes.size(), readBack));

    // announced bytes without a pointer
    REQUIRE_FALSE(TokenAuthority::readToken(nullptr, 10, readBack));
    REQUIRE_FALSE(TokenAuthority::readToken(nullptr, 0, readBack));

    // a length that exceeds the bytes (as large as 32 bits allow)
    const std::vector<uint8_t> hugeBytes = {0xFF, 0xFF, 0xFF, 0xFF, 'a', 'b'};
    REQUIRE_FALSE(TokenAuthority::readToken(hugeBytes.data(), hugeBytes.size(), readBack));
    const std::vector<uint8_t> almostBytes = {0x00, 0x00, 0x00, 0x03, 'a', 'b'};
    REQUIRE_FALSE(TokenAuthority::readToken(almostBytes.data(), almostBytes.size(), readBack));

    // an expiry time field that has no eight bytes
    TokenAuthority::Token shortTimeToken;
    std::vector<uint8_t> shortTimeBytes = TokenAuthority::getTokenBytes(shortTimeToken);
    shortTimeBytes.at(4 + 4 + 3) = 0x07;
    shortTimeBytes.erase(shortTimeBytes.begin() + 4 + 4 + 4 + 7);
    REQUIRE_FALSE(TokenAuthority::readToken(shortTimeBytes.data(), shortTimeBytes.size(), readBack));

    // the token stayed as it was through all refusals
    REQUIRE(readBack.subject == "unchanged");
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Issued token carries the fields",
                 "[TokenAuthority][testIssue]")
{
    // issue a token at the wall time of the mock clock
    const TokenAuthority::Token token = getIssuedToken();
    REQUIRE(token.subject == "alice");
    REQUIRE(token.audience == "ledger");
    REQUIRE(token.expiryTime == 1700000000000ms + lifetime);
    REQUIRE(token.nonce.size() == Definitions::TOKEN_NONCE_SIZE);
    REQUIRE(token.authenticator.size() == Definitions::AUTHENTICATOR_SIZE);
    REQUIRE(tokenAuthority.getLifetime() == lifetime);

    // the expiry time follows the wall time and not the steady time
    mockClock.setTime(9000000ms);
    TokenAuthority::Token laterToken;
    REQUIRE(tokenAuthority.issue("alice", "ledger", binding, laterToken)
            == TokenAuthority::TokenStatusType::VALID);
    REQUIRE(laterToken.expiryTime == token.expiryTime);
    mockClock.setWallTime(1700000100000ms);
    REQUIRE(tokenAuthority.issue("alice", "ledger", binding, laterToken)
            == TokenAuthority::TokenStatusType::VALID);
    REQUIRE(laterToken.expiryTime == 1700000100000ms + lifetime);
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Tokens of one subject differ by their nonce",
                 "[TokenAuthority][testNonce]")
{
    // two tokens of the same subject and audience at the same instant
    const TokenAuthority::Token first = getIssuedToken();
    const TokenAuthority::Token second = getIssuedToken();
    REQUIRE_FALSE((first.nonce == second.nonce));
    REQUIRE_FALSE((first.authenticator == second.authenticator));

    // both are valid
    REQUIRE(tokenAuthority.verify(first, "ledger", binding)
            == TokenAuthority::TokenStatusType::VALID);
    REQUIRE(tokenAuthority.verify(second, "ledger", binding)
            == TokenAuthority::TokenStatusType::VALID);
}

TEST_CASE_METHOD(TestTokenAuthority, "Issued token verifies", "[TokenAuthority][testVerify]")
{
    // the token is valid for its audience and its binding
    const TokenAuthority::Token token = getIssuedToken();
    REQUIRE(tokenAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::VALID);

    // verifying changes nothing (a token can be shown again)
    REQUIRE(tokenAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::VALID);

    // an empty binding and empty names work too
    TokenAuthority::Token plainToken;
    REQUIRE(tokenAuthority.issue("", "", std::vector<uint8_t>(), plainToken)
            == TokenAuthority::TokenStatusType::VALID);
    REQUIRE(tokenAuthority.verify(plainToken, "", std::vector<uint8_t>())
            == TokenAuthority::TokenStatusType::VALID);
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Token expires on the wall clock",
                 "[TokenAuthority][testExpiry]")
{
    // the token is valid at the instant of issue
    const TokenAuthority::Token token = getIssuedToken();
    REQUIRE(tokenAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::VALID);

    // and until the last millisecond of its lifetime
    mockClock.advanceTime(lifetime - 1ms);
    REQUIRE(tokenAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::VALID);
    mockClock.advanceTime(1ms);
    REQUIRE(tokenAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::VALID);

    // one millisecond later it is expired and it stays expired
    mockClock.advanceTime(1ms);
    REQUIRE(tokenAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::EXPIRED);
    mockClock.advanceTime(lifetime);
    REQUIRE(tokenAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::EXPIRED);
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Only the wall time moves the expiry",
                 "[TokenAuthority][testExpiryWallTime]")
{
    // the steady time of the mock clock leaps far ahead and the wall time stays
    const TokenAuthority::Token token = getIssuedToken();
    mockClock.setTime(1000000000ms);
    REQUIRE(tokenAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::VALID);

    // the wall time leaps forward
    mockClock.setWallTime(1700000000000ms + lifetime + 1ms);
    REQUIRE(tokenAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::EXPIRED);

    // a wall clock that was set back makes the token valid again (the nature of a wall clock)
    mockClock.setWallTime(1699999999000ms);
    REQUIRE(tokenAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::VALID);
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Lifetime that is not positive issues no token",
                 "[TokenAuthority][testLifetimes]")
{
    // lifetimes of zero and below fail (the token stays as it was)
    const std::vector<std::chrono::milliseconds> badLifetimes = {0ms, -1ms, -1000ms};
    std::for_each(badLifetimes.cbegin(),
                  badLifetimes.cend(),
                  [this](const std::chrono::milliseconds badLifetime) {
                      CAPTURE(badLifetime.count());
                      const TokenAuthority::TokenAuthority badAuthority(mockClock,
                                                                        authenticationKey,
                                                                        badLifetime);
                      REQUIRE(badAuthority.getLifetime() == badLifetime);
                      TokenAuthority::Token token;
                      token.subject = "unchanged";
                      REQUIRE(badAuthority.issue("alice", "ledger", binding, token)
                              == TokenAuthority::TokenStatusType::FAILED);
                      REQUIRE(token.subject == "unchanged");
                  });

    // the shortest lifetime lasts one millisecond
    const TokenAuthority::TokenAuthority shortAuthority(mockClock, authenticationKey, 1ms);
    TokenAuthority::Token token;
    REQUIRE(shortAuthority.issue("alice", "ledger", binding, token)
            == TokenAuthority::TokenStatusType::VALID);
    mockClock.advanceTime(1ms);
    REQUIRE(shortAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::VALID);
    mockClock.advanceTime(1ms);
    REQUIRE(shortAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::EXPIRED);
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Expiry time beyond the range of the milliseconds issues no token",
                 "[TokenAuthority][testExpiryOverflow]")
{
    // the wall time is so late that the lifetime would overflow the expiry time
    mockClock.setWallTime(std::chrono::milliseconds::max() - lifetime + 1ms);
    TokenAuthority::Token token;
    token.subject = "unchanged";
    REQUIRE(tokenAuthority.issue("alice", "ledger", binding, token)
            == TokenAuthority::TokenStatusType::FAILED);
    REQUIRE(token.subject == "unchanged");

    // one millisecond earlier the expiry time is the largest one
    mockClock.setWallTime(std::chrono::milliseconds::max() - lifetime);
    REQUIRE(tokenAuthority.issue("alice", "ledger", binding, token)
            == TokenAuthority::TokenStatusType::VALID);
    REQUIRE(token.expiryTime == std::chrono::milliseconds::max());
    REQUIRE(tokenAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::VALID);

    // a wall time before 1970 works like any other
    mockClock.setWallTime(-1000ms);
    REQUIRE(tokenAuthority.issue("alice", "ledger", binding, token)
            == TokenAuthority::TokenStatusType::VALID);
    REQUIRE(token.expiryTime == lifetime - 1000ms);
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Token of another audience is refused",
                 "[TokenAuthority][testWrongAudience]")
{
    // the token was issued for the ledger
    const TokenAuthority::Token token = getIssuedToken();
    REQUIRE(tokenAuthority.verify(token, "arena", binding)
            == TokenAuthority::TokenStatusType::WRONG_AUDIENCE);
    REQUIRE(tokenAuthority.verify(token, "Ledger", binding)
            == TokenAuthority::TokenStatusType::WRONG_AUDIENCE);
    REQUIRE(tokenAuthority.verify(token, "ledger ", binding)
            == TokenAuthority::TokenStatusType::WRONG_AUDIENCE);
    REQUIRE(tokenAuthority.verify(token, "", binding)
            == TokenAuthority::TokenStatusType::WRONG_AUDIENCE);

    // the audience is checked before the expiry
    mockClock.advanceTime(lifetime + 1ms);
    REQUIRE(tokenAuthority.verify(token, "arena", binding)
            == TokenAuthority::TokenStatusType::WRONG_AUDIENCE);
    REQUIRE(tokenAuthority.verify(token, "ledger", binding)
            == TokenAuthority::TokenStatusType::EXPIRED);
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Token shown on another binding is refused",
                 "[TokenAuthority][testWrongBinding]")
{
    // a thief shows the token on a connection with another CURVE key
    const TokenAuthority::Token token = getIssuedToken();
    REQUIRE(tokenAuthority.verify(token, "ledger", getBytes("thief-public-key"))
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);

    // near misses of the binding
    std::vector<uint8_t> changedBinding = binding;
    changedBinding.back() ^= 0x01;
    REQUIRE(tokenAuthority.verify(token, "ledger", changedBinding)
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);
    changedBinding = binding;
    changedBinding.pop_back();
    REQUIRE(tokenAuthority.verify(token, "ledger", changedBinding)
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);
    changedBinding = binding;
    changedBinding.push_back(0);
    REQUIRE(tokenAuthority.verify(token, "ledger", changedBinding)
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);
    REQUIRE(tokenAuthority.verify(token, "ledger", std::vector<uint8_t>())
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);

    // the binding is not in the token bytes
    const std::vector<uint8_t> bytes = TokenAuthority::getTokenBytes(token);
    const std::string bytesText(bytes.begin(), bytes.end());
    REQUIRE(bytesText.find(std::string(binding.begin(), binding.end())) == std::string::npos);
}

TEST_CASE_METHOD(TestTokenAuthority, "Tampered token is refused", "[TokenAuthority][testTampering]")
{
    const TokenAuthority::Token token = getIssuedToken();

    // another subject (even when the thief shows the token for the right audience)
    TokenAuthority::Token changedToken = token;
    changedToken.subject = "mallory";
    REQUIRE(tokenAuthority.verify(changedToken, "ledger", binding)
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);

    // another audience verified for that audience (the authenticator is checked first)
    changedToken = token;
    changedToken.audience = "arena";
    REQUIRE(tokenAuthority.verify(changedToken, "arena", binding)
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);

    // a longer life
    changedToken = token;
    changedToken.expiryTime += 1ms;
    REQUIRE(tokenAuthority.verify(changedToken, "ledger", binding)
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);
    mockClock.advanceTime(lifetime + 1ms);
    changedToken = token;
    changedToken.expiryTime += 1000000ms;
    REQUIRE(tokenAuthority.verify(changedToken, "ledger", binding)
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);

    // a tampered token is no expired token: the authenticator is checked before the expiry
    changedToken = token;
    changedToken.subject = "mallory";
    REQUIRE(tokenAuthority.verify(changedToken, "arena", binding)
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Every changed bit of the token or the binding is refused",
                 "[TokenAuthority][testBitFlips]")
{
    const TokenAuthority::Token token = getIssuedToken();

    // a bit of every byte of the nonce and every bit of the authenticator
    for (size_t index = 0; index < token.nonce.size(); ++index) {
        CAPTURE(index);
        TokenAuthority::Token changedToken = token;
        changedToken.nonce.at(index) ^= 0x01;
        REQUIRE(tokenAuthority.verify(changedToken, "ledger", binding)
                == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);
    }
    for (size_t index = 0; index < token.authenticator.size(); ++index) {
        for (uint8_t bit = 1; bit != 0; bit = static_cast<uint8_t>(bit << 1)) {
            CAPTURE(index, bit);
            TokenAuthority::Token changedToken = token;
            changedToken.authenticator.at(index) ^= bit;
            REQUIRE(tokenAuthority.verify(changedToken, "ledger", binding)
                    == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);
        }
    }

    // a bit of every byte of the binding
    for (size_t index = 0; index < binding.size(); ++index) {
        CAPTURE(index);
        std::vector<uint8_t> changedBinding = binding;
        changedBinding.at(index) ^= 0x01;
        REQUIRE(tokenAuthority.verify(token, "ledger", changedBinding)
                == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);
    }

    // every bit of the token on the wire gives no token or no valid token
    const std::vector<uint8_t> bytes = TokenAuthority::getTokenBytes(token);
    for (size_t index = 0; index < bytes.size(); ++index) {
        for (uint8_t bit = 1; bit != 0; bit = static_cast<uint8_t>(bit << 1)) {
            CAPTURE(index, bit);
            std::vector<uint8_t> changedBytes = bytes;
            changedBytes.at(index) ^= bit;
            TokenAuthority::Token readBack;
            if (TokenAuthority::readToken(changedBytes.data(), changedBytes.size(), readBack)) {
                REQUIRE_FALSE(tokenAuthority.verify(readBack, "ledger", binding)
                              == TokenAuthority::TokenStatusType::VALID);
            }
        }
    }
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Field boundaries are part of what the authenticator covers",
                 "[TokenAuthority][testFieldBoundaries]")
{
    // issue for the subject "ab" and the audience "c"
    TokenAuthority::Token token;
    REQUIRE(tokenAuthority.issue("ab", "c", binding, token)
            == TokenAuthority::TokenStatusType::VALID);

    // the same characters moved over the boundary make another token
    TokenAuthority::Token movedToken = token;
    movedToken.subject = "a";
    movedToken.audience = "bc";
    REQUIRE(tokenAuthority.verify(movedToken, "bc", binding)
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Token without the layout of a token is malformed",
                 "[TokenAuthority][testMalformed]")
{
    const TokenAuthority::Token token = getIssuedToken();

    // nonce too short, too long and empty
    TokenAuthority::Token changedToken = token;
    changedToken.nonce.pop_back();
    REQUIRE(tokenAuthority.verify(changedToken, "ledger", binding)
            == TokenAuthority::TokenStatusType::MALFORMED);
    changedToken.nonce.push_back(0);
    changedToken.nonce.push_back(0);
    REQUIRE(tokenAuthority.verify(changedToken, "ledger", binding)
            == TokenAuthority::TokenStatusType::MALFORMED);
    changedToken.nonce.clear();
    REQUIRE(tokenAuthority.verify(changedToken, "ledger", binding)
            == TokenAuthority::TokenStatusType::MALFORMED);

    // authenticator too short, too long and empty
    changedToken = token;
    changedToken.authenticator.pop_back();
    REQUIRE(tokenAuthority.verify(changedToken, "ledger", binding)
            == TokenAuthority::TokenStatusType::MALFORMED);
    changedToken.authenticator.push_back(0);
    changedToken.authenticator.push_back(0);
    REQUIRE(tokenAuthority.verify(changedToken, "ledger", binding)
            == TokenAuthority::TokenStatusType::MALFORMED);
    changedToken.authenticator.clear();
    REQUIRE(tokenAuthority.verify(changedToken, "ledger", binding)
            == TokenAuthority::TokenStatusType::MALFORMED);

    // a default token
    REQUIRE(tokenAuthority.verify(TokenAuthority::Token(), "ledger", binding)
            == TokenAuthority::TokenStatusType::MALFORMED);
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "A key of the wrong size fails issue and verify",
                 "[TokenAuthority][testWrongKeySize]")
{
    // a good token from the fixture authority
    const TokenAuthority::Token goodToken = getIssuedToken();

    // keys of the wrong size fail both ways (the token stays as it was)
    const std::vector<size_t> keySizes = {0, 1, 31, 33, 64};
    std::for_each(keySizes.cbegin(), keySizes.cend(), [this, &goodToken](const size_t keySize) {
        CAPTURE(keySize);
        const TokenAuthority::TokenAuthority badAuthority(mockClock,
                                                          std::vector<uint8_t>(keySize, 0x42),
                                                          lifetime);
        TokenAuthority::Token token;
        token.subject = "unchanged";
        REQUIRE(badAuthority.issue("alice", "ledger", binding, token)
                == TokenAuthority::TokenStatusType::FAILED);
        REQUIRE(token.subject == "unchanged");
        REQUIRE(badAuthority.verify(goodToken, "ledger", binding)
                == TokenAuthority::TokenStatusType::FAILED);
    });
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Issuing server and verifying server share a key and nothing else",
                 "[TokenAuthority][testPeers]")
{
    // the login server issues and the ledger server verifies (two objects with the same key)
    const TokenAuthority::TokenAuthority loginServer(mockClock, authenticationKey, lifetime);
    const TokenAuthority::TokenAuthority ledgerServer(mockClock, authenticationKey, lifetime);
    TokenAuthority::Token token;
    REQUIRE(loginServer.issue("alice", "ledger", binding, token)
            == TokenAuthority::TokenStatusType::VALID);

    // the token travels as bytes
    const std::vector<uint8_t> bytes = TokenAuthority::getTokenBytes(token);
    TokenAuthority::Token received;
    REQUIRE(TokenAuthority::readToken(bytes.data(), bytes.size(), received));
    REQUIRE(ledgerServer.verify(received, "ledger", binding)
            == TokenAuthority::TokenStatusType::VALID);
    REQUIRE(received.subject == "alice");

    // a server with another key refuses the token
    const std::vector<uint8_t> anotherKey = Crypto::getRandomBytes(
        Definitions::AUTHENTICATION_KEY_SIZE);
    REQUIRE(anotherKey.size() == Definitions::AUTHENTICATION_KEY_SIZE);
    const TokenAuthority::TokenAuthority strangerServer(mockClock, anotherKey, lifetime);
    REQUIRE(strangerServer.verify(received, "ledger", binding)
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);

    // a server with another lifetime still honours the expiry time that the token carries
    const TokenAuthority::TokenAuthority longServer(mockClock, authenticationKey, lifetime * 10);
    mockClock.advanceTime(lifetime + 1ms);
    REQUIRE(longServer.verify(received, "ledger", binding)
            == TokenAuthority::TokenStatusType::EXPIRED);
}

TEST_CASE_METHOD(TestTokenAuthority,
                 "Threads issue and verify through one authority",
                 "[TokenAuthority][testThreads]")
{
    // four threads issue and verify tokens of their own at once
    static constexpr size_t threadCount = 4;
    static constexpr size_t tokenCount = 25;
    const TokenAuthority::TokenAuthority &sharedAuthority = tokenAuthority;
    const std::vector<uint8_t> &sharedBinding = binding;
    std::vector<size_t> successCounts(threadCount, 0);
    std::vector<std::thread> threads;
    for (size_t threadIndex = 0; threadIndex < threadCount; ++threadIndex) {
        threads.emplace_back([&sharedAuthority, &sharedBinding, &successCounts, threadIndex]() {
            for (size_t count = 0; count < tokenCount; ++count) {
                TokenAuthority::Token token;
                if (sharedAuthority.issue("alice", "ledger", sharedBinding, token)
                        == TokenAuthority::TokenStatusType::VALID
                    && sharedAuthority.verify(token, "ledger", sharedBinding)
                           == TokenAuthority::TokenStatusType::VALID) {
                    ++successCounts.at(threadIndex);
                }
            }
        });
    }
    std::for_each(threads.begin(), threads.end(), [](std::thread &thread) { thread.join(); });

    // every token worked
    REQUIRE(successCounts == std::vector<size_t>(threadCount, tokenCount));
}
