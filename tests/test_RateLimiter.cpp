#include <chrono>
#include <cstddef>

#include <catch2/catch_all.hpp>

#include "../core/include/RateLimiter.h"
#include "../tests/MockClock.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestRateLimiter
{
public:
    /*
     * Rate limiter test fixture.
     */
    TestRateLimiter()
        : rateLimiter(this->Capacity, this->RefillPeriod)
    {}
    ~TestRateLimiter() = default;

    /*
     * Take every token that the limiter allows at the time of the mock clock.
     * Get the number of allowed actions.
     */
    [[nodiscard]] size_t takeTokens()
    {
        // take tokens until one is refused, at most twice the capacity
        size_t allowedCount = 0;
        while (allowedCount < 2 * this->Capacity
               && this->rateLimiter.getAllowed(this->mockClock.getTime())) {
            ++allowedCount;
        }

        // expose the number of allowed actions
        return allowedCount;
    }

    // delete copy and move operators
    TestRateLimiter(const TestRateLimiter &other) = delete;
    TestRateLimiter &operator=(const TestRateLimiter &other) = delete;
    TestRateLimiter(TestRateLimiter &&other) noexcept = delete;
    TestRateLimiter &operator=(TestRateLimiter &&other) noexcept = delete;

protected:
    static constexpr size_t Capacity = 5;                            // tokens of a full bucket
    static constexpr std::chrono::milliseconds RefillPeriod = 100ms; // time that adds one token

protected:
    MockClock::MockClock mockClock;       // clock that the test moves
    RateLimiter::RateLimiter rateLimiter; // limiter under test
};

TEST_CASE_METHOD(TestRateLimiter,
                 "Full bucket allows a burst of its capacity",
                 "[RateLimiter][testBurst]")
{
    // check the values of the limiter
    REQUIRE(rateLimiter.getCapacity() == Capacity);
    REQUIRE(rateLimiter.getRefillPeriod() == RefillPeriod);
    REQUIRE(rateLimiter.getTokenCount() == Capacity);

    // take the burst at one time
    mockClock.setTime(1000ms);
    REQUIRE(takeTokens() == Capacity);
    REQUIRE(rateLimiter.getTokenCount() == static_cast<size_t>(0));
    REQUIRE_FALSE(rateLimiter.getAllowed(mockClock.getTime()));
}

TEST_CASE_METHOD(TestRateLimiter,
                 "Empty bucket gains one token per refill period",
                 "[RateLimiter][testRefill]")
{
    // empty the bucket
    REQUIRE(takeTokens() == Capacity);

    // check the time just before and at one refill period
    mockClock.advanceTime(RefillPeriod - 1ms);
    REQUIRE_FALSE(rateLimiter.getAllowed(mockClock.getTime()));
    mockClock.advanceTime(1ms);
    REQUIRE(rateLimiter.getAllowed(mockClock.getTime()));
    REQUIRE_FALSE(rateLimiter.getAllowed(mockClock.getTime()));

    // check three refill periods at once
    mockClock.advanceTime(3 * RefillPeriod);
    REQUIRE(takeTokens() == static_cast<size_t>(3));
}

TEST_CASE_METHOD(TestRateLimiter,
                 "Part of a refill period counts toward the next token",
                 "[RateLimiter][testRemainder]")
{
    // empty the bucket and wait one and a half refill periods
    REQUIRE(takeTokens() == Capacity);
    mockClock.advanceTime(RefillPeriod + RefillPeriod / 2);
    REQUIRE(takeTokens() == static_cast<size_t>(1));

    // check that the other half period completes the next token
    mockClock.advanceTime(RefillPeriod / 2);
    REQUIRE(takeTokens() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRateLimiter,
                 "Long silence fills the bucket only up to its capacity",
                 "[RateLimiter][testCapacityLimit]")
{
    // empty the bucket and stay silent for a long time
    REQUIRE(takeTokens() == Capacity);
    mockClock.advanceTime(3600 * 1000ms);

    // check that the burst is no larger than the capacity
    REQUIRE(takeTokens() == Capacity);
}

TEST_CASE_METHOD(TestRateLimiter,
                 "Time that goes back adds no tokens",
                 "[RateLimiter][testTimeGoesBack]")
{
    // empty the bucket at a later time
    mockClock.setTime(10 * 1000ms);
    REQUIRE(takeTokens() == Capacity);

    // check an earlier time
    mockClock.setTime(1000ms);
    REQUIRE(takeTokens() == static_cast<size_t>(0));

    // check that the refill restarts at the earlier time
    mockClock.advanceTime(RefillPeriod);
    REQUIRE(takeTokens() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRateLimiter,
                 "Limiter keeps a capacity and a refill period of at least one",
                 "[RateLimiter][testLimitedValues]")
{
    // check a limiter of zero capacity and zero refill period
    RateLimiter::RateLimiter zeroLimiter(0, 0ms);
    REQUIRE(zeroLimiter.getCapacity() == static_cast<size_t>(1));
    REQUIRE(zeroLimiter.getRefillPeriod() == 1ms);

    // check that it allows one action per millisecond
    REQUIRE(zeroLimiter.getAllowed(0ms));
    REQUIRE_FALSE(zeroLimiter.getAllowed(0ms));
    REQUIRE(zeroLimiter.getAllowed(1ms));
}
