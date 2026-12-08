#include <chrono>

#include <catch2/catch_all.hpp>

#include "../core/include/Clock.h"
#include "../tests/MockClock.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestClock
{
public:
    /*
     * Clock test fixture.
     */
    TestClock() = default;
    ~TestClock() = default;

    // delete copy and move operators
    TestClock(const TestClock &other) = delete;
    TestClock &operator=(const TestClock &other) = delete;
    TestClock(TestClock &&other) noexcept = delete;
    TestClock &operator=(TestClock &&other) noexcept = delete;

protected:
    MockClock::MockClock mockClock; // clock that the test moves
};

TEST_CASE_METHOD(TestClock, "Mock clock starts at the given times", "[Clock][testStartTime]")
{
    // check the default start
    REQUIRE(mockClock.getTime() == 0ms);
    REQUIRE(mockClock.getWallTime() == 0ms);

    // check a given start
    const MockClock::MockClock startedClock(5000ms, 1700000000000ms);
    REQUIRE(startedClock.getTime() == 5000ms);
    REQUIRE(startedClock.getWallTime() == 1700000000000ms);
}

TEST_CASE_METHOD(TestClock, "Mock clock moves both times together", "[Clock][testAdvanceTime]")
{
    // move the clock twice
    mockClock.setWallTime(1000ms);
    mockClock.advanceTime(250ms);
    mockClock.advanceTime(750ms);

    // check both times
    REQUIRE(mockClock.getTime() == 1000ms);
    REQUIRE(mockClock.getWallTime() == 2000ms);
}

TEST_CASE_METHOD(TestClock, "Mock clock sets each time alone", "[Clock][testSetTime]")
{
    // set the steady time
    mockClock.setTime(300ms);
    REQUIRE(mockClock.getTime() == 300ms);
    REQUIRE(mockClock.getWallTime() == 0ms);

    // set the wall time
    mockClock.setWallTime(900ms);
    REQUIRE(mockClock.getTime() == 300ms);
    REQUIRE(mockClock.getWallTime() == 900ms);
}

TEST_CASE_METHOD(TestClock,
                 "Mock clock serves through the clock interface",
                 "[Clock][testInterface]")
{
    // read the times through the interface
    mockClock.advanceTime(42ms);
    const Clock::Clock &clock = mockClock;

    // check both times
    REQUIRE(clock.getTime() == 42ms);
    REQUIRE(clock.getWallTime() == 42ms);
}
