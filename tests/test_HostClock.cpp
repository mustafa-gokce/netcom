#include <chrono>
#include <thread>

#include <catch2/catch_all.hpp>

#include "../core/include/HostClock.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestHostClock
{
public:
    /*
     * Host clock test fixture.
     */
    TestHostClock() = default;
    ~TestHostClock() = default;

    // delete copy and move operators
    TestHostClock(const TestHostClock &other) = delete;
    TestHostClock &operator=(const TestHostClock &other) = delete;
    TestHostClock(TestHostClock &&other) noexcept = delete;
    TestHostClock &operator=(TestHostClock &&other) noexcept = delete;

protected:
    HostClock::HostClock hostClock; // clock of the host
};

TEST_CASE_METHOD(TestHostClock, "Steady time moves on across a sleep", "[HostClock][testSteadyTime]")
{
    // read the steady time around a short sleep
    const std::chrono::milliseconds firstTime = hostClock.getTime();
    std::this_thread::sleep_for(20ms);
    const std::chrono::milliseconds secondTime = hostClock.getTime();

    // check that the time moved forward, a sleep of MinGW on Windows may end up to one timer tick of 15.6 ms early
    REQUIRE(secondTime > firstTime);
}

TEST_CASE_METHOD(TestHostClock, "Wall time is not before 2026", "[HostClock][testWallTime]")
{
    // check the wall time against the first second of 2026
    static constexpr std::chrono::milliseconds startOf2026 = 1767225600000ms;
    REQUIRE(hostClock.getWallTime() >= startOf2026);
}

TEST_CASE_METHOD(TestHostClock,
                 "Wall time agrees with the system clock",
                 "[HostClock][testSystemClock]")
{
    // read the system clock around the wall time
    const std::chrono::milliseconds beforeTime
        = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch());
    const std::chrono::milliseconds wallTime = hostClock.getWallTime();
    const std::chrono::milliseconds afterTime = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch());

    // check that the wall time lies between both readings
    REQUIRE(wallTime >= beforeTime);
    REQUIRE(wallTime <= afterTime);
}
