#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/TickClock.h"
#include "../tests/MockClock.h"

using namespace netcom;
using namespace std::chrono_literals;

class TestTickClock
{
public:
    /*
     * Tick clock test fixture.
     */
    TestTickClock()
        : mockClock()
        , tickClock(nullptr)
    {
        // initialize tick clock on the period and the catch-up limit of the arena
        this->tickClock.reset(new TickClock::TickClock(ArenaSettings::TICK_PERIOD_MSEC,
                                                       ArenaSettings::MAXIMUM_CATCH_UP_TICKS));
    }
    ~TestTickClock()
    {
        // close tick clock
        this->tickClock.reset(nullptr);
    }

    /*
     * Move the mock clock to a time and get the ticks that are due.
     */
    [[nodiscard]] uint32_t getTicksAt(const std::chrono::milliseconds currentTime)
    {
        // the clock reads the time of the test
        this->mockClock.setTime(currentTime);
        return this->tickClock->getDueTicks(this->mockClock.getTime());
    }

    // delete copy and move operators
    TestTickClock(const TestTickClock &other) = delete;
    TestTickClock &operator=(const TestTickClock &other) = delete;
    TestTickClock(TestTickClock &&other) noexcept = delete;
    TestTickClock &operator=(TestTickClock &&other) noexcept = delete;

protected:
    MockClock::MockClock mockClock;                  // clock of the test
    std::unique_ptr<TickClock::TickClock> tickClock; // tick clock under test
};

TEST_CASE_METHOD(TestTickClock,
                 "Tick clock is not started and hands out nothing at first",
                 "[TickClock][testInitialState]")
{
    // check the state before the start
    REQUIRE_FALSE(tickClock->getStarted());
    REQUIRE(tickClock->getTick() == static_cast<uint64_t>(0));
    REQUIRE(tickClock->getDroppedPeriodCount() == static_cast<uint64_t>(0));
    REQUIRE(tickClock->getTickPeriod() == ArenaSettings::TICK_PERIOD_MSEC);

    // no tick is due however late it is, and the wait is one period
    REQUIRE(getTicksAt(10000ms) == static_cast<uint32_t>(0));
    REQUIRE(tickClock->getTimeUntilNextTick(10000ms) == ArenaSettings::TICK_PERIOD_MSEC);
    REQUIRE(tickClock->getTick() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestTickClock,
                 "Tick clock runs the first tick one period after the start",
                 "[TickClock][testFirstTick]")
{
    // start at a time that is not zero
    tickClock->start(1000ms);
    REQUIRE(tickClock->getStarted());

    // nothing is due before the period passed
    REQUIRE(getTicksAt(1000ms) == static_cast<uint32_t>(0));
    REQUIRE(getTicksAt(1049ms) == static_cast<uint32_t>(0));
    REQUIRE(tickClock->getTimeUntilNextTick(1020ms) == 30ms);

    // one tick is due at the period
    REQUIRE(getTicksAt(1050ms) == static_cast<uint32_t>(1));
    REQUIRE(tickClock->getTick() == static_cast<uint64_t>(1));

    // the same time gives no second tick
    REQUIRE(getTicksAt(1050ms) == static_cast<uint32_t>(0));
    REQUIRE(tickClock->getTimeUntilNextTick(1050ms) == 50ms);
}

TEST_CASE_METHOD(TestTickClock,
                 "Tick clock keeps the grid of the start time after a late wake-up",
                 "[TickClock][testGrid]")
{
    // tick 1 is due at 50 and tick 2 at 100, a wake-up at 130 finds both due
    tickClock->start(0ms);
    REQUIRE(getTicksAt(130ms) == static_cast<uint32_t>(2));

    // tick 3 is still due at 150, the late wake-up did not shift it
    REQUIRE(tickClock->getTimeUntilNextTick(130ms) == 20ms);
    REQUIRE(getTicksAt(149ms) == static_cast<uint32_t>(0));
    REQUIRE(getTicksAt(150ms) == static_cast<uint32_t>(1));
    REQUIRE(tickClock->getTick() == static_cast<uint64_t>(3));
    REQUIRE(tickClock->getDroppedPeriodCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestTickClock,
                 "Tick clock tells zero for a tick that is due",
                 "[TickClock][testTimeUntilNextTick]")
{
    // started clock waits for the first tick
    tickClock->start(0ms);
    REQUIRE(tickClock->getTimeUntilNextTick(0ms) == 50ms);
    REQUIRE(tickClock->getTimeUntilNextTick(49ms) == 1ms);

    // a tick that is due or overdue waits no time
    REQUIRE(tickClock->getTimeUntilNextTick(50ms) == 0ms);
    REQUIRE(tickClock->getTimeUntilNextTick(5000ms) == 0ms);

    // asking does not hand out ticks
    REQUIRE(tickClock->getTick() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestTickClock,
                 "Tick clock runs the limit after a stall and drops the other periods",
                 "[TickClock][testCatchUpLimit]")
{
    // tick 1 ran on time, then the process stalled for one second
    tickClock->start(0ms);
    REQUIRE(getTicksAt(50ms) == static_cast<uint32_t>(1));
    const uint32_t stalledTicks = getTicksAt(1050ms);

    // 20 periods are due, the limit runs and the other 15 are dropped and counted
    REQUIRE(stalledTicks == ArenaSettings::MAXIMUM_CATCH_UP_TICKS);
    REQUIRE(tickClock->getTick() == static_cast<uint64_t>(6));
    REQUIRE(tickClock->getDroppedPeriodCount() == static_cast<uint64_t>(15));

    // the next tick is due one period after the wake-up, the tick numbers stay consecutive
    REQUIRE(tickClock->getTimeUntilNextTick(1050ms) == 50ms);
    REQUIRE(getTicksAt(1099ms) == static_cast<uint32_t>(0));
    REQUIRE(getTicksAt(1100ms) == static_cast<uint32_t>(1));
    REQUIRE(tickClock->getTick() == static_cast<uint64_t>(7));
}

TEST_CASE_METHOD(TestTickClock,
                 "Tick clock drops nothing at the limit and one period above it",
                 "[TickClock][testCatchUpBoundary]")
{
    // five periods are due at 250, the limit takes all of them
    tickClock->start(0ms);
    REQUIRE(getTicksAt(250ms) == ArenaSettings::MAXIMUM_CATCH_UP_TICKS);
    REQUIRE(tickClock->getDroppedPeriodCount() == static_cast<uint64_t>(0));

    // six periods are due 300 ms later, one is dropped
    REQUIRE(getTicksAt(550ms) == ArenaSettings::MAXIMUM_CATCH_UP_TICKS);
    REQUIRE(tickClock->getDroppedPeriodCount() == static_cast<uint64_t>(1));
    REQUIRE(tickClock->getTick() == static_cast<uint64_t>(10));
}

TEST_CASE_METHOD(TestTickClock,
                 "Tick clock gives no tick for a time that goes back",
                 "[TickClock][testTimeGoesBack]")
{
    // three ticks ran
    tickClock->start(1000ms);
    REQUIRE(getTicksAt(1150ms) == static_cast<uint32_t>(3));

    // a time before the last wake-up and before the start gives no tick and moves nothing
    REQUIRE(getTicksAt(1100ms) == static_cast<uint32_t>(0));
    REQUIRE(getTicksAt(500ms) == static_cast<uint32_t>(0));
    REQUIRE(tickClock->getTick() == static_cast<uint64_t>(3));
    REQUIRE(tickClock->getDroppedPeriodCount() == static_cast<uint64_t>(0));
    REQUIRE(tickClock->getTimeUntilNextTick(500ms) == 700ms);

    // the clock goes on from where it was, no tick runs twice
    REQUIRE(getTicksAt(1199ms) == static_cast<uint32_t>(0));
    REQUIRE(getTicksAt(1200ms) == static_cast<uint32_t>(1));
    REQUIRE(tickClock->getTick() == static_cast<uint64_t>(4));
}

TEST_CASE_METHOD(TestTickClock,
                 "Tick clock starts again with fresh counters",
                 "[TickClock][testRestart]")
{
    // run and stall
    tickClock->start(0ms);
    REQUIRE(getTicksAt(2000ms) == ArenaSettings::MAXIMUM_CATCH_UP_TICKS);
    REQUIRE(tickClock->getDroppedPeriodCount() > static_cast<uint64_t>(0));

    // the start counts from zero again
    tickClock->start(5000ms);
    REQUIRE(tickClock->getTick() == static_cast<uint64_t>(0));
    REQUIRE(tickClock->getDroppedPeriodCount() == static_cast<uint64_t>(0));
    REQUIRE(getTicksAt(5049ms) == static_cast<uint32_t>(0));
    REQUIRE(getTicksAt(5050ms) == static_cast<uint32_t>(1));
}

TEST_CASE_METHOD(TestTickClock,
                 "Tick clock with a limit of one runs one tick per wake-up",
                 "[TickClock][testLimitOfOne]")
{
    // limit of one
    TickClock::TickClock limitedClock(50ms, 1);
    limitedClock.start(0ms);

    // three periods are due, one runs and two are dropped
    REQUIRE(limitedClock.getDueTicks(150ms) == static_cast<uint32_t>(1));
    REQUIRE(limitedClock.getDroppedPeriodCount() == static_cast<uint64_t>(2));
    REQUIRE(limitedClock.getTimeUntilNextTick(150ms) == 50ms);
}

TEST_CASE_METHOD(TestTickClock,
                 "Tick clock with a limit of zero runs one tick per wake-up like a limit of one",
                 "[TickClock][testLimitOfZero]")
{
    // limit of zero
    TickClock::TickClock zeroLimitClock(50ms, 0);
    zeroLimitClock.start(0ms);

    // a late clock still runs a tick, the other due periods are dropped
    REQUIRE(zeroLimitClock.getDueTicks(150ms) == static_cast<uint32_t>(1));
    REQUIRE(zeroLimitClock.getTick() == static_cast<uint64_t>(1));
    REQUIRE(zeroLimitClock.getDroppedPeriodCount() == static_cast<uint64_t>(2));

    // a clock on time runs its tick
    REQUIRE(zeroLimitClock.getDueTicks(200ms) == static_cast<uint32_t>(1));
    REQUIRE(zeroLimitClock.getTick() == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestTickClock,
                 "Tick clock with a period of zero hands out nothing",
                 "[TickClock][testZeroPeriod]")
{
    // no division by zero
    TickClock::TickClock zeroClock(0ms, ArenaSettings::MAXIMUM_CATCH_UP_TICKS);
    zeroClock.start(0ms);
    REQUIRE(zeroClock.getDueTicks(1000ms) == static_cast<uint32_t>(0));
    REQUIRE(zeroClock.getTick() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestTickClock,
                 "Tick clock ticks follow the start time exactly for any wake-up pattern",
                 "[TickClock][testProperty]")
{
    // seeded wake-ups of one to four periods never exceed the limit
    tickClock->start(0ms);
    std::mt19937 random(12345);
    std::chrono::milliseconds currentTime = 0ms;
    uint64_t totalTicks = 0;
    for (uint32_t step = 0; step < 5000; ++step) {
        // wake up later by 1 to 199 ms
        CAPTURE(step);
        currentTime += std::chrono::milliseconds(1 + random() % 199);
        totalTicks += getTicksAt(currentTime);

        // the ticks run equal the periods that passed since the start
        REQUIRE(totalTicks == static_cast<uint64_t>(currentTime.count() / 50));
        REQUIRE(tickClock->getTick() == totalTicks);
        REQUIRE(tickClock->getDroppedPeriodCount() == static_cast<uint64_t>(0));

        // a tick is due only when no time is left
        REQUIRE(tickClock->getTimeUntilNextTick(currentTime) > 0ms);
    }
}

TEST_CASE_METHOD(TestTickClock,
                 "Tick clock shows wall time against simulated time over a stall",
                 "[TickClock][testWallAgainstSimulated]")
{
    // wake-ups every 20 ms with a stall of one second after 500 ms
    tickClock->start(0ms);
    std::chrono::milliseconds currentTime = 0ms;
    uint64_t maximumGap = 0;
    for (uint32_t step = 0; step < 100; ++step) {
        currentTime += (step == 25) ? 1000ms : 20ms;
        const uint32_t dueTicks = getTicksAt(currentTime);
        const uint64_t simulatedTime = tickClock->getTick() * 50;

        // one line per step for the chart of the lecture
        WARN("step " << step << " wall " << currentTime.count() << " simulated " << simulatedTime
                     << " ticks " << dueTicks << " dropped " << tickClock->getDroppedPeriodCount());
        const uint64_t gap = static_cast<uint64_t>(currentTime.count()) - simulatedTime;
        maximumGap = std::max(maximumGap, gap);
    }

    // the simulation fell behind by the dropped periods and never ran ahead of the wall time
    REQUIRE(tickClock->getDroppedPeriodCount() == static_cast<uint64_t>(15));
    REQUIRE(tickClock->getTick() * 50 + tickClock->getDroppedPeriodCount() * 50
            <= static_cast<uint64_t>(currentTime.count()));
    REQUIRE(maximumGap >= static_cast<uint64_t>(750));
}
