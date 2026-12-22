#include <algorithm>
#include <cstdint>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Utils.h"
#include "../security/include/Crypto.h"

using namespace netcom;

class TestCrypto
{
public:
    /*
     * Crypto test fixture.
     */
    TestCrypto()
        : message({'H', 'i', ' ', 'T', 'h', 'e', 'r', 'e'})
        , sequenceKey(Definitions::AUTHENTICATION_KEY_SIZE, 0)
    {
        // the tests need libsodium
        REQUIRE(Crypto::initialize());

        // key of the bytes 0 to 31
        std::iota(this->sequenceKey.begin(), this->sequenceKey.end(), static_cast<uint8_t>(0));
    }
    ~TestCrypto() = default;

    /*
     * Get the bytes of a text.
     */
    [[nodiscard]] static std::vector<uint8_t> getBytes(const std::string &text)
    {
        // expose the characters as bytes
        return std::vector<uint8_t>(text.begin(), text.end());
    }

    /*
     * Get the upper case hex text of bytes without separators.
     */
    [[nodiscard]] static std::string getHex(const std::vector<uint8_t> &bytes)
    {
        // every byte gives two digits
        std::string bytesAsHexText;
        std::for_each(bytes.cbegin(), bytes.cend(), [&bytesAsHexText](const uint8_t byte) {
            bytesAsHexText += Utils::getHexText(byte, 2);
        });

        // expose the text
        return bytesAsHexText;
    }

    /*
     * Get the hash of a password, computed once because hashing is slow on purpose.
     */
    [[nodiscard]] static const std::string &getCorrectHash()
    {
        // hash the password of the tests the first time
        static const std::string correctHash = []() {
            std::string passwordHash;
            REQUIRE(Crypto::hashPassword("correct horse battery staple", passwordHash));
            return passwordHash;
        }();

        // expose the hash
        return correctHash;
    }

    // delete copy and move operators
    TestCrypto(const TestCrypto &other) = delete;
    TestCrypto &operator=(const TestCrypto &other) = delete;
    TestCrypto(TestCrypto &&other) noexcept = delete;
    TestCrypto &operator=(TestCrypto &&other) noexcept = delete;

protected:
    static constexpr size_t hashBufferSize = 128; // size of the buffer of a password hash text

    std::vector<uint8_t> message;     // data of RFC 4231 test case 1
    std::vector<uint8_t> sequenceKey; // key whose bytes count from 0
};

TEST_CASE_METHOD(TestCrypto, "Initialize succeeds again and again", "[Crypto][testInitialize]")
{
    // every call reports success
    REQUIRE(Crypto::initialize());
    REQUIRE(Crypto::initialize());
    REQUIRE(Crypto::initialize());
}

TEST_CASE_METHOD(TestCrypto,
                 "Initialize is safe from several threads",
                 "[Crypto][testInitializeThreads]")
{
    // eight threads call it at once and draw random bytes
    static constexpr size_t threadCount = 8;
    static constexpr size_t randomSize = 16;
    std::vector<size_t> successCounts(threadCount, 0);
    std::vector<std::thread> threads;
    for (size_t threadIndex = 0; threadIndex < threadCount; ++threadIndex) {
        threads.emplace_back([&successCounts, threadIndex]() {
            if (Crypto::initialize() && Crypto::getRandomBytes(randomSize).size() == randomSize) {
                ++successCounts.at(threadIndex);
            }
        });
    }
    std::for_each(threads.begin(), threads.end(), [](std::thread &thread) { thread.join(); });

    // every thread succeeded once
    REQUIRE(successCounts == std::vector<size_t>(threadCount, 1));
}

TEST_CASE_METHOD(TestCrypto, "Random bytes have the asked size", "[Crypto][testRandomBytes]")
{
    // no bytes give an empty vector
    REQUIRE(Crypto::getRandomBytes(0).empty());

    // sizes from one byte to many
    const std::vector<size_t> sizes = {1, 2, 15, 16, 17, 32, 1000, 65536};
    std::for_each(sizes.cbegin(), sizes.cend(), [](const size_t size) {
        CAPTURE(size);
        REQUIRE(Crypto::getRandomBytes(size).size() == size);
    });
}

TEST_CASE_METHOD(TestCrypto, "Random bytes differ between calls", "[Crypto][testRandomDiffers]")
{
    // two draws of 32 bytes differ (equal with a probability of 2^-256)
    const std::vector<uint8_t> first = Crypto::getRandomBytes(32);
    const std::vector<uint8_t> second = Crypto::getRandomBytes(32);
    REQUIRE_FALSE((first == second));

    // a draw is no run of zeros
    const std::vector<uint8_t> zeros(32, 0);
    REQUIRE_FALSE((first == zeros));
}

TEST_CASE_METHOD(TestCrypto,
                 "Password hash holds its own salt and verifies",
                 "[Crypto][testPasswordHash]")
{
    // the hash is an Argon2id text that fits its buffer
    const std::string &passwordHash = getCorrectHash();
    REQUIRE(passwordHash.compare(0, 10, "$argon2id$") == 0);
    REQUIRE(passwordHash.size() < hashBufferSize);

    // the right password matches
    REQUIRE(Crypto::getPasswordValid(passwordHash, "correct horse battery staple"));

    // the same password hashes to another text (the salt is part of the text)
    std::string otherHash;
    REQUIRE(Crypto::hashPassword("correct horse battery staple", otherHash));
    REQUIRE_FALSE(otherHash == passwordHash);
    REQUIRE(Crypto::getPasswordValid(otherHash, "correct horse battery staple"));
}

TEST_CASE_METHOD(TestCrypto, "Wrong passwords do not match", "[Crypto][testWrongPassword]")
{
    // near misses and unrelated texts
    const std::string &passwordHash = getCorrectHash();
    REQUIRE_FALSE(Crypto::getPasswordValid(passwordHash, ""));
    REQUIRE_FALSE(Crypto::getPasswordValid(passwordHash, "Correct horse battery staple"));
    REQUIRE_FALSE(Crypto::getPasswordValid(passwordHash, "correct horse battery stapl"));
    REQUIRE_FALSE(Crypto::getPasswordValid(passwordHash, "correct horse battery staple "));
    REQUIRE_FALSE(Crypto::getPasswordValid(passwordHash, "correct horse battery staple\n"));
    REQUIRE_FALSE(Crypto::getPasswordValid(passwordHash, "password"));

    // a password that ends at a NUL byte is not its prefix
    const std::string nulPassword("correct horse battery staple\0x", 30);
    REQUIRE_FALSE(Crypto::getPasswordValid(passwordHash, nulPassword));
}

TEST_CASE_METHOD(TestCrypto,
                 "Passwords of unusual shape are hashed and verified",
                 "[Crypto][testPasswordShapes]")
{
    // the empty password
    std::string emptyHash;
    REQUIRE(Crypto::hashPassword("", emptyHash));
    REQUIRE(Crypto::getPasswordValid(emptyHash, ""));
    REQUIRE_FALSE(Crypto::getPasswordValid(emptyHash, "x"));

    // a long password with a NUL byte and bytes above 127
    std::string longPassword(2000, 'p');
    longPassword.at(100) = '\0';
    longPassword.at(200) = '\xE4';
    std::string longHash;
    REQUIRE(Crypto::hashPassword(longPassword, longHash));
    REQUIRE(Crypto::getPasswordValid(longHash, longPassword));
    std::string changedPassword = longPassword;
    changedPassword.at(1999) = 'q';
    REQUIRE_FALSE(Crypto::getPasswordValid(longHash, changedPassword));

    // the hash of the empty password is no hash of another password
    REQUIRE_FALSE(Crypto::getPasswordValid(getCorrectHash(), ""));
}

TEST_CASE_METHOD(TestCrypto, "Damaged hash texts never match", "[Crypto][testDamagedHash]")
{
    // no hash and texts too short or too long for a hash
    REQUIRE_FALSE(Crypto::getPasswordValid("", "correct horse battery staple"));
    REQUIRE_FALSE(Crypto::getPasswordValid("x", "correct horse battery staple"));
    REQUIRE_FALSE(Crypto::getPasswordValid(std::string(500, '$'), "correct horse battery staple"));
    REQUIRE_FALSE(Crypto::getPasswordValid("$argon2id$", "correct horse battery staple"));

    // a hash with a changed character at its end
    std::string changedHash = getCorrectHash();
    changedHash.back() = changedHash.back() == 'A' ? 'B' : 'A';
    REQUIRE_FALSE(Crypto::getPasswordValid(changedHash, "correct horse battery staple"));

    // a hash with a cut end
    const std::string cutHash = getCorrectHash().substr(0, getCorrectHash().size() - 4);
    REQUIRE_FALSE(Crypto::getPasswordValid(cutHash, "correct horse battery staple"));
}

TEST_CASE_METHOD(TestCrypto, "Equal compares whole sequences", "[Crypto][testEqual]")
{
    // equal sequences
    const std::vector<uint8_t> bytes = sequenceKey;
    REQUIRE(Crypto::getEqual(bytes, bytes));
    REQUIRE(Crypto::getEqual(bytes, std::vector<uint8_t>(bytes)));
    REQUIRE(Crypto::getEqual(std::vector<uint8_t>(), std::vector<uint8_t>()));

    // different sizes are never equal (a prefix included)
    REQUIRE_FALSE(Crypto::getEqual(bytes, std::vector<uint8_t>(bytes.begin(), bytes.end() - 1)));
    REQUIRE_FALSE(Crypto::getEqual(std::vector<uint8_t>(bytes.begin(), bytes.end() - 1), bytes));
    REQUIRE_FALSE(Crypto::getEqual(bytes, std::vector<uint8_t>()));
    REQUIRE_FALSE(Crypto::getEqual(std::vector<uint8_t>(), bytes));
    REQUIRE_FALSE(Crypto::getEqual(std::vector<uint8_t>(1, 0), std::vector<uint8_t>(2, 0)));

    // a changed lowest and highest bit of every byte is found
    for (size_t index = 0; index < bytes.size(); ++index) {
        CAPTURE(index);
        std::vector<uint8_t> changedBytes = bytes;
        changedBytes.at(index) ^= 0x01;
        REQUIRE_FALSE(Crypto::getEqual(bytes, changedBytes));
        changedBytes.at(index) ^= 0x80;
        REQUIRE_FALSE(Crypto::getEqual(bytes, changedBytes));
    }
}

TEST_CASE_METHOD(TestCrypto, "Hash matches the BLAKE2b vectors", "[Crypto][testHashVectors]")
{
    // hash of no bytes with and without a data pointer
    std::vector<uint8_t> hash;
    REQUIRE(Crypto::getHash(nullptr, 0, hash));
    REQUIRE(getHex(hash) == "0E5751C026E543B2E8AB2EB06099DAA1D1E5DF47778F7787FAAB45CDF12FE3A8");
    const std::vector<uint8_t> empty;
    REQUIRE(Crypto::getHash(empty.data(), empty.size(), hash));
    REQUIRE(getHex(hash) == "0E5751C026E543B2E8AB2EB06099DAA1D1E5DF47778F7787FAAB45CDF12FE3A8");

    // hash of "abc"
    const std::vector<uint8_t> abc = getBytes("abc");
    REQUIRE(Crypto::getHash(abc.data(), abc.size(), hash));
    REQUIRE(hash.size() == Definitions::HASH_SIZE);
    REQUIRE(getHex(hash) == "BDDD813C634239723171EF3FEE98579B94964E3BB1CB3E427262C8C068D52319");
}

TEST_CASE_METHOD(TestCrypto, "Hash changes with every bit", "[Crypto][testHashBitFlips]")
{
    // hash 64 bytes that count from 0
    std::vector<uint8_t> bytes(64);
    std::iota(bytes.begin(), bytes.end(), static_cast<uint8_t>(0));
    std::vector<uint8_t> hash;
    REQUIRE(Crypto::getHash(bytes.data(), bytes.size(), hash));

    // hashing again gives the same hash
    std::vector<uint8_t> secondHash;
    REQUIRE(Crypto::getHash(bytes.data(), bytes.size(), secondHash));
    REQUIRE((secondHash == hash));

    // a flipped bit in every byte gives another hash
    for (size_t index = 0; index < bytes.size(); ++index) {
        CAPTURE(index);
        std::vector<uint8_t> changedBytes = bytes;
        changedBytes.at(index) ^= 0x10;
        std::vector<uint8_t> changedHash;
        REQUIRE(Crypto::getHash(changedBytes.data(), changedBytes.size(), changedHash));
        REQUIRE_FALSE((changedHash == hash));
    }

    // one byte less and one byte more give other hashes
    std::vector<uint8_t> shortHash;
    REQUIRE(Crypto::getHash(bytes.data(), bytes.size() - 1, shortHash));
    REQUIRE_FALSE((shortHash == hash));
    std::vector<uint8_t> moreBytes = bytes;
    moreBytes.push_back(0);
    std::vector<uint8_t> longHash;
    REQUIRE(Crypto::getHash(moreBytes.data(), moreBytes.size(), longHash));
    REQUIRE_FALSE((longHash == hash));
}

TEST_CASE_METHOD(TestCrypto, "Hash handles large input", "[Crypto][testHashLarge]")
{
    // one mebibyte hashed at once equals the hash of the same bytes again
    const std::vector<uint8_t> bytes(1024 * 1024, 0xA5);
    std::vector<uint8_t> first;
    std::vector<uint8_t> second;
    REQUIRE(Crypto::getHash(bytes.data(), bytes.size(), first));
    REQUIRE(Crypto::getHash(bytes.data(), bytes.size(), second));
    REQUIRE((first == second));
    REQUIRE(first.size() == Definitions::HASH_SIZE);
}

TEST_CASE_METHOD(TestCrypto, "Hash refuses missing bytes", "[Crypto][testHashRefusals]")
{
    // announced bytes without a pointer
    std::vector<uint8_t> hash = {1, 2, 3};
    REQUIRE_FALSE(Crypto::getHash(nullptr, 10, hash));

    // the output stays as it was
    REQUIRE(hash == std::vector<uint8_t>({1, 2, 3}));
}

TEST_CASE_METHOD(TestCrypto,
                 "Authenticator matches the HMAC-SHA-512-256 vectors",
                 "[Crypto][testAuthenticatorVectors]")
{
    // RFC 4231 test case 1 (HMAC pads its key of 20 bytes of 0x0B with zeros like this key)
    static constexpr size_t testKeySize = 20;
    std::vector<uint8_t> key(testKeySize, 0x0B);
    key.resize(Definitions::AUTHENTICATION_KEY_SIZE, 0);
    std::vector<uint8_t> authenticator;
    REQUIRE(Crypto::getAuthenticator(message.data(), message.size(), key, authenticator));
    REQUIRE(authenticator.size() == Definitions::AUTHENTICATOR_SIZE);
    REQUIRE(getHex(authenticator)
            == "87AA7CDEA5EF619D4FF0B4241A1D6CB02379F4E2CE4EC2787AD0B30545E17CDE");

    // authenticator of no bytes under the key 0 to 31
    REQUIRE(Crypto::getAuthenticator(nullptr, 0, sequenceKey, authenticator));
    REQUIRE(getHex(authenticator)
            == "B04A70F45E9529968060F0026344D5F4DA59F1C3CE228245F6BB088D7B8AA9FC");
}

TEST_CASE_METHOD(TestCrypto,
                 "Authenticator verifies and refuses every changed bit",
                 "[Crypto][testAuthenticatorBitFlips]")
{
    // authenticate the message
    std::vector<uint8_t> authenticator;
    REQUIRE(Crypto::getAuthenticator(message.data(), message.size(), sequenceKey, authenticator));
    REQUIRE(
        Crypto::getAuthenticatorValid(message.data(), message.size(), sequenceKey, authenticator));

    // every bit of the authenticator matters
    for (size_t index = 0; index < authenticator.size(); ++index) {
        for (uint8_t bit = 1; bit != 0; bit = static_cast<uint8_t>(bit << 1)) {
            CAPTURE(index, bit);
            std::vector<uint8_t> changedAuthenticator = authenticator;
            changedAuthenticator.at(index) ^= bit;
            REQUIRE_FALSE(Crypto::getAuthenticatorValid(message.data(),
                                                        message.size(),
                                                        sequenceKey,
                                                        changedAuthenticator));
        }
    }

    // a bit of every byte of the data matters
    for (size_t index = 0; index < message.size(); ++index) {
        CAPTURE(index);
        std::vector<uint8_t> changedMessage = message;
        changedMessage.at(index) ^= 0x01;
        REQUIRE_FALSE(Crypto::getAuthenticatorValid(changedMessage.data(),
                                                    changedMessage.size(),
                                                    sequenceKey,
                                                    authenticator));
    }

    // a bit of every byte of the key matters
    for (size_t index = 0; index < sequenceKey.size(); ++index) {
        CAPTURE(index);
        std::vector<uint8_t> changedKey = sequenceKey;
        changedKey.at(index) ^= 0x01;
        REQUIRE_FALSE(Crypto::getAuthenticatorValid(message.data(),
                                                    message.size(),
                                                    changedKey,
                                                    authenticator));
    }

    // a shorter and a longer data
    REQUIRE_FALSE(Crypto::getAuthenticatorValid(message.data(),
                                                message.size() - 1,
                                                sequenceKey,
                                                authenticator));
    std::vector<uint8_t> longMessage = message;
    longMessage.push_back(0);
    REQUIRE_FALSE(Crypto::getAuthenticatorValid(longMessage.data(),
                                                longMessage.size(),
                                                sequenceKey,
                                                authenticator));
}

TEST_CASE_METHOD(TestCrypto,
                 "Authenticator refuses keys and sizes",
                 "[Crypto][testAuthenticatorRefusals]")
{
    // keys of the wrong size make no authenticator (the output stays as it was)
    std::vector<uint8_t> authenticator = {4, 5, 6};
    const std::vector<size_t> keySizes = {0, 1, 31, 33, 64};
    std::for_each(keySizes.cbegin(), keySizes.cend(), [this, &authenticator](const size_t keySize) {
        CAPTURE(keySize);
        const std::vector<uint8_t> key(keySize, 0x42);
        REQUIRE_FALSE(Crypto::getAuthenticator(message.data(), message.size(), key, authenticator));
    });
    REQUIRE(authenticator == std::vector<uint8_t>({4, 5, 6}));

    // announced bytes without a pointer
    REQUIRE_FALSE(Crypto::getAuthenticator(nullptr, 5, sequenceKey, authenticator));

    // verification refuses keys and authenticators of the wrong size
    std::vector<uint8_t> goodAuthenticator;
    REQUIRE(
        Crypto::getAuthenticator(message.data(), message.size(), sequenceKey, goodAuthenticator));
    std::for_each(keySizes.cbegin(),
                  keySizes.cend(),
                  [this, &goodAuthenticator](const size_t keySize) {
                      CAPTURE(keySize);
                      const std::vector<uint8_t> key(keySize, 0x42);
                      REQUIRE_FALSE(Crypto::getAuthenticatorValid(message.data(),
                                                                  message.size(),
                                                                  key,
                                                                  goodAuthenticator));
                  });
    REQUIRE_FALSE(Crypto::getAuthenticatorValid(message.data(),
                                                message.size(),
                                                sequenceKey,
                                                std::vector<uint8_t>()));
    REQUIRE_FALSE(Crypto::getAuthenticatorValid(message.data(),
                                                message.size(),
                                                sequenceKey,
                                                std::vector<uint8_t>(goodAuthenticator.begin(),
                                                                     goodAuthenticator.end() - 1)));
    std::vector<uint8_t> longAuthenticator = goodAuthenticator;
    longAuthenticator.push_back(0);
    REQUIRE_FALSE(Crypto::getAuthenticatorValid(message.data(),
                                                message.size(),
                                                sequenceKey,
                                                longAuthenticator));
    REQUIRE_FALSE(Crypto::getAuthenticatorValid(nullptr, 5, sequenceKey, goodAuthenticator));
}

TEST_CASE_METHOD(TestCrypto,
                 "Sender and receiver agree on an authenticator under a shared key",
                 "[Crypto][testSharedKey]")
{
    // both sides hold the same random key
    const std::vector<uint8_t> sharedKey = Crypto::getRandomBytes(
        Definitions::AUTHENTICATION_KEY_SIZE);
    const std::vector<uint8_t> anotherKey = Crypto::getRandomBytes(
        Definitions::AUTHENTICATION_KEY_SIZE);
    REQUIRE(sharedKey.size() == Definitions::AUTHENTICATION_KEY_SIZE);
    REQUIRE(anotherKey.size() == Definitions::AUTHENTICATION_KEY_SIZE);

    // the sender authenticates a record
    const std::vector<uint8_t> record = getBytes("transfer 100 to account 7");
    std::vector<uint8_t> authenticator;
    REQUIRE(Crypto::getAuthenticator(record.data(), record.size(), sharedKey, authenticator));

    // the receiver accepts it under the shared key and refuses it under another key
    REQUIRE(Crypto::getAuthenticatorValid(record.data(), record.size(), sharedKey, authenticator));
    REQUIRE_FALSE(
        Crypto::getAuthenticatorValid(record.data(), record.size(), anotherKey, authenticator));

    // the receiver refuses an altered record
    const std::vector<uint8_t> altered = getBytes("transfer 900 to account 7");
    REQUIRE_FALSE(
        Crypto::getAuthenticatorValid(altered.data(), altered.size(), sharedKey, authenticator));
}
