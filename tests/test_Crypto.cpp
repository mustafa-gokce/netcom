#include <algorithm>
#include <cstdint>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../security/include/Crypto.h"

using namespace netcom;

class TestCrypto
{
public:
    /*
     * Crypto test fixture.
     */
    TestCrypto()
        : sequenceKey(sequenceKeySize, 0)
    {
        // the tests need libsodium
        REQUIRE(Crypto::initialize());

        // key of the bytes 0 to 31
        std::iota(this->sequenceKey.begin(), this->sequenceKey.end(), static_cast<uint8_t>(0));
    }
    ~TestCrypto() = default;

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
    static constexpr size_t sequenceKeySize = 32; // size of the key whose bytes count from 0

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
