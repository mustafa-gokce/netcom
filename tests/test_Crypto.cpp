#include <algorithm>
#include <cstdint>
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
    {
        // the tests need libsodium
        REQUIRE(Crypto::initialize());
    }
    ~TestCrypto() = default;

    // delete copy and move operators
    TestCrypto(const TestCrypto &other) = delete;
    TestCrypto &operator=(const TestCrypto &other) = delete;
    TestCrypto(TestCrypto &&other) noexcept = delete;
    TestCrypto &operator=(TestCrypto &&other) noexcept = delete;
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
