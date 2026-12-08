#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <numeric>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/RetryPolicy.h"
#include "../core/include/Settings.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestRetryPolicy
{
public:
    /*
     * Retry policy test fixture.
     */
    TestRetryPolicy() = default;
    ~TestRetryPolicy() = default;

    /*
     * Get the delays of the attempts from the first to the last one of a policy.
     */
    [[nodiscard]] static std::vector<std::chrono::milliseconds> getDelays(
        RetryPolicy::RetryPolicy &retryPolicy, const uint32_t attemptCount)
    {
        // draw the delay after every attempt
        std::vector<std::chrono::milliseconds> delays;
        for (uint32_t attempt = 0; attempt < attemptCount; ++attempt) {
            delays.push_back(retryPolicy.getDelay(attempt));
        }

        // expose the delays
        return delays;
    }

    // delete copy and move operators
    TestRetryPolicy(const TestRetryPolicy &other) = delete;
    TestRetryPolicy &operator=(const TestRetryPolicy &other) = delete;
    TestRetryPolicy(TestRetryPolicy &&other) noexcept = delete;
    TestRetryPolicy &operator=(TestRetryPolicy &&other) noexcept = delete;

protected:
    static constexpr uint32_t Seed = 20261207; // seed of the jitter of the tests
};

TEST_CASE_METHOD(TestRetryPolicy,
                 "Default policy takes its values from Settings",
                 "[RetryPolicy][testDefaults]")
{
    // check the values of the default policy
    const RetryPolicy::RetryPolicy retryPolicy(Seed);
    REQUIRE(retryPolicy.getBaseDelay() == Settings::RETRY_BASE_DELAY_MSEC);
    REQUIRE(retryPolicy.getMaximumDelay() == Settings::RETRY_MAXIMUM_DELAY_MSEC);
    REQUIRE(retryPolicy.getMaximumRetryCount() == Settings::MAXIMUM_RETRY_COUNT);
}

TEST_CASE_METHOD(TestRetryPolicy,
                 "Delay ceiling doubles per attempt up to the maximum delay",
                 "[RetryPolicy][getMaximumDelay]")
{
    // check the doubled ceilings
    const RetryPolicy::RetryPolicy retryPolicy(Seed, 250ms, 4000ms, 4);
    REQUIRE(retryPolicy.getMaximumDelay(0) == 250ms);
    REQUIRE(retryPolicy.getMaximumDelay(1) == 500ms);
    REQUIRE(retryPolicy.getMaximumDelay(2) == 1000ms);
    REQUIRE(retryPolicy.getMaximumDelay(3) == 2000ms);
    REQUIRE(retryPolicy.getMaximumDelay(4) == 4000ms);

    // check the ceilings that the maximum delay cuts
    REQUIRE(retryPolicy.getMaximumDelay(5) == 4000ms);
    REQUIRE(retryPolicy.getMaximumDelay(64) == 4000ms);
    REQUIRE(retryPolicy.getMaximumDelay(std::numeric_limits<uint32_t>::max()) == 4000ms);
}

TEST_CASE_METHOD(TestRetryPolicy,
                 "Maximum delay between two doublings cuts the ceiling",
                 "[RetryPolicy][testUnevenMaximumDelay]")
{
    // check a maximum delay that is no doubling of the base delay
    const RetryPolicy::RetryPolicy retryPolicy(Seed, 300ms, 1000ms, 4);
    REQUIRE(retryPolicy.getMaximumDelay(1) == 600ms);
    REQUIRE(retryPolicy.getMaximumDelay(2) == 1000ms);
    REQUIRE(retryPolicy.getMaximumDelay(3) == 1000ms);
}

TEST_CASE_METHOD(TestRetryPolicy,
                 "Delays stay between zero and the ceiling of their attempt",
                 "[RetryPolicy][getDelay]")
{
    // iterate over the attempts many times
    RetryPolicy::RetryPolicy retryPolicy(Seed);
    static constexpr int roundCount = 1000;
    for (int round = 0; round < roundCount; ++round) {
        for (uint32_t attempt = 0; attempt <= Settings::MAXIMUM_RETRY_COUNT; ++attempt) {
            const std::chrono::milliseconds delay = retryPolicy.getDelay(attempt);
            REQUIRE(delay >= 0ms);
            REQUIRE(delay <= retryPolicy.getMaximumDelay(attempt));
        }
    }
}

TEST_CASE_METHOD(TestRetryPolicy,
                 "Full jitter spreads the delays over the whole range",
                 "[RetryPolicy][testFullJitter]")
{
    // draw many delays of one attempt
    RetryPolicy::RetryPolicy retryPolicy(Seed, 1000ms, 1000ms, 4);
    static constexpr int drawCount = 10000;
    std::vector<std::chrono::milliseconds> delays;
    for (int draw = 0; draw < drawCount; ++draw) {
        delays.push_back(retryPolicy.getDelay(0));
    }

    // check the mean near the half of the ceiling
    const int64_t delaySum = std::accumulate(delays.cbegin(),
                                             delays.cend(),
                                             static_cast<int64_t>(0),
                                             [](const int64_t sum,
                                                const std::chrono::milliseconds delay) {
                                                 return sum + delay.count();
                                             });
    const double meanDelay = static_cast<double>(delaySum) / drawCount;
    REQUIRE(meanDelay == Catch::Approx(500.0).epsilon(0.05));

    // check that both ends of the range are reached
    REQUIRE(*std::min_element(delays.cbegin(), delays.cend()) < 10ms);
    REQUIRE(*std::max_element(delays.cbegin(), delays.cend()) > 990ms);
}

TEST_CASE_METHOD(TestRetryPolicy,
                 "Same seed gives the same delays and another seed other delays",
                 "[RetryPolicy][testSeed]")
{
    // draw the delays of two policies of one seed and one of another seed
    static constexpr uint32_t attemptCount = 32;
    RetryPolicy::RetryPolicy firstPolicy(Seed, 250ms, 60 * 1000ms, attemptCount);
    RetryPolicy::RetryPolicy secondPolicy(Seed, 250ms, 60 * 1000ms, attemptCount);
    RetryPolicy::RetryPolicy otherPolicy(Seed + 1, 250ms, 60 * 1000ms, attemptCount);
    const std::vector<std::chrono::milliseconds> firstDelays = getDelays(firstPolicy, attemptCount);

    // check the delays
    REQUIRE(firstDelays == getDelays(secondPolicy, attemptCount));
    REQUIRE_FALSE(firstDelays == getDelays(otherPolicy, attemptCount));
}

TEST_CASE_METHOD(TestRetryPolicy,
                 "Delays of a seed are the same on every platform",
                 "[RetryPolicy][testPlatformDelays]")
{
    // draw the first delays of the default policy with the seed 1
    RetryPolicy::RetryPolicy retryPolicy(1);
    const std::vector<std::chrono::milliseconds> delays = getDelays(retryPolicy, 5);

    // check the delays that an independent generator in Python gives
    static const std::vector<std::chrono::milliseconds> expectedDelays = {104ms,
                                                                          499ms,
                                                                          721ms,
                                                                          1866ms,
                                                                          0ms};
    REQUIRE(delays == expectedDelays);
}

TEST_CASE_METHOD(TestRetryPolicy,
                 "Retries are exhausted after the maximum retry count",
                 "[RetryPolicy][getExhausted]")
{
    // check the attempts of the default policy
    const RetryPolicy::RetryPolicy retryPolicy(Seed);
    for (uint32_t attempt = 0; attempt < Settings::MAXIMUM_RETRY_COUNT; ++attempt) {
        CAPTURE(attempt);
        REQUIRE_FALSE(retryPolicy.getExhausted(attempt));
    }
    REQUIRE(retryPolicy.getExhausted(Settings::MAXIMUM_RETRY_COUNT));
    REQUIRE(retryPolicy.getExhausted(Settings::MAXIMUM_RETRY_COUNT + 1));

    // check a policy without retries
    const RetryPolicy::RetryPolicy singleAttemptPolicy(Seed, 250ms, 4000ms, 0);
    REQUIRE(singleAttemptPolicy.getExhausted(0));
}

TEST_CASE_METHOD(TestRetryPolicy,
                 "Delays outside the drawable range are limited",
                 "[RetryPolicy][testLimitedDelays]")
{
    // check a negative base delay and a maximum delay below the base delay
    const RetryPolicy::RetryPolicy negativePolicy(Seed, -5ms, -1ms, 4);
    REQUIRE(negativePolicy.getBaseDelay() == 0ms);
    REQUIRE(negativePolicy.getMaximumDelay() == 0ms);
    const RetryPolicy::RetryPolicy invertedPolicy(Seed, 500ms, 100ms, 4);
    REQUIRE(invertedPolicy.getBaseDelay() == 500ms);
    REQUIRE(invertedPolicy.getMaximumDelay() == 500ms);

    // check that a zero ceiling gives zero delays
    RetryPolicy::RetryPolicy zeroPolicy(Seed, 0ms, 0ms, 4);
    REQUIRE(zeroPolicy.getDelay(0) == 0ms);
    REQUIRE(zeroPolicy.getDelay(3) == 0ms);
}
