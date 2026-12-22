#ifndef NETCOM_MOCK_CLOCK_H
#define NETCOM_MOCK_CLOCK_H

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>

#include "../core/include/Clock.h"
#include "../core/include/Settings.h"

namespace netcom::MockClock {

class MockClock final : public Clock::Clock
{
public:
    /*
     * Clock of the tests that stands still until a test moves it, the steady time and the wall time move together.
     * A worker thread may read it while the test thread moves it, both times are atomic.
     * The two times move one after the other, so a reader may see the new steady time with the old wall time.
     */
    explicit MockClock(const std::chrono::milliseconds time = std::chrono::milliseconds::zero(),
                       const std::chrono::milliseconds wallTime = std::chrono::milliseconds::zero())
        : Clock::Clock()
        , time(time.count())
        , wallTime(wallTime.count())
    {}
    ~MockClock() final = default;

    // delete copy constructor and copy assignment operator
    MockClock(const MockClock &) = delete;
    MockClock &operator=(const MockClock &) = delete;

    // delete move constructor and move assignment operator
    MockClock(MockClock &&) = delete;
    MockClock &operator=(MockClock &&) = delete;

public:
    /*
     * Get the steady time in milliseconds that the test set.
     */
    [[nodiscard]] std::chrono::milliseconds getTime() const final
    {
        // expose the steady time
        return std::chrono::milliseconds(this->time.load());
    }

    /*
     * Get the wall time in milliseconds since 1970 that the test set.
     */
    [[nodiscard]] std::chrono::milliseconds getWallTime() const final
    {
        // expose the wall time
        return std::chrono::milliseconds(this->wallTime.load());
    }

    /*
     * Set the steady time in milliseconds, the wall time stays.
     */
    void setTime(const std::chrono::milliseconds time)
    {
        // set the steady time
        this->time = time.count();
    }

    /*
     * Set the wall time in milliseconds since 1970, the steady time stays.
     */
    void setWallTime(const std::chrono::milliseconds wallTime)
    {
        // set the wall time
        this->wallTime = wallTime.count();
    }

    /*
     * Move the steady time and the wall time forward by a step in milliseconds.
     */
    void advanceTime(const std::chrono::milliseconds step)
    {
        // move both times
        this->time += step.count();
        this->wallTime += step.count();
    }

private:
    std::atomic<int64_t> time;     // steady time in milliseconds
    std::atomic<int64_t> wallTime; // wall time in milliseconds since 1970
};

class ClockGate final
{
public:
    /*
     * Gate of a GateClock that a test closes to hold the readers of the wall time and opens to let them go on.
     * A reader waits at most the test wait timeout of Settings, so a test that fails with the gate closed still ends.
     */
    ClockGate()
        : gateMutex()
        , gateCondition()
        , gateOpen(true)
        , heldCount(0)
    {}
    ~ClockGate() = default;

    // delete copy constructor and copy assignment operator
    ClockGate(const ClockGate &) = delete;
    ClockGate &operator=(const ClockGate &) = delete;

    // delete move constructor and move assignment operator
    ClockGate(ClockGate &&) = delete;
    ClockGate &operator=(ClockGate &&) = delete;

public:
    /*
     * Pass the gate, a closed gate holds the caller until it opens or the test wait timeout passes.
     */
    void pass()
    {
        // a closed gate counts the reader and holds it
        std::unique_lock<std::mutex> locker(this->gateMutex);
        if (!this->gateOpen) {
            ++this->heldCount;
            this->gateCondition.notify_all();
            [[maybe_unused]] const bool opened
                = this->gateCondition.wait_for(locker, Settings::TEST_WAIT_TIMEOUT_MSEC, [this]() {
                      return this->gateOpen;
                  });
            --this->heldCount;
        }
    }

    /*
     * Close the gate, the next readers of the wall time wait.
     */
    void close()
    {
        // close the gate
        const std::lock_guard<std::mutex> locker(this->gateMutex);
        this->gateOpen = false;
    }

    /*
     * Open the gate and let the waiting readers go on.
     */
    void open()
    {
        // open the gate
        {
            const std::lock_guard<std::mutex> locker(this->gateMutex);
            this->gateOpen = true;
        }

        // wake the readers
        this->gateCondition.notify_all();
    }

    /*
     * Wait until a reader waits at the closed gate, up to the test wait timeout of Settings.
     * Get false when nobody came to the gate in time.
     */
    [[nodiscard]] bool waitForHeldReader()
    {
        // wait for the first reader at the gate
        std::unique_lock<std::mutex> locker(this->gateMutex);
        return this->gateCondition.wait_for(locker, Settings::TEST_WAIT_TIMEOUT_MSEC, [this]() {
            return this->heldCount > 0;
        });
    }

private:
    std::mutex gateMutex;                  // lock of the gate and the count
    std::condition_variable gateCondition; // wakes the readers and the waiting test
    bool gateOpen;                         // readers pass the gate
    size_t heldCount;                      // readers that wait at the gate
};

class GateClock final : public Clock::Clock
{
public:
    /*
     * Clock of the tests that gives the times of another clock and lets every reader of the wall time pass a gate.
     * A test closes the gate to stop a worker thread at its next reading of the wall time and opens it to let it go on.
     */
    GateClock(const ::netcom::Clock::Clock &clock, ClockGate &clockGate)
        : Clock::Clock()
        , clock(clock)
        , clockGate(clockGate)
    {}
    ~GateClock() final = default;

    // delete copy constructor and copy assignment operator
    GateClock(const GateClock &) = delete;
    GateClock &operator=(const GateClock &) = delete;

    // delete move constructor and move assignment operator
    GateClock(GateClock &&) = delete;
    GateClock &operator=(GateClock &&) = delete;

public:
    /*
     * Get the steady time of the clock, the gate never holds it.
     */
    [[nodiscard]] std::chrono::milliseconds getTime() const final
    {
        // expose the steady time
        return this->clock.getTime();
    }

    /*
     * Get the wall time of the clock once the gate lets the reader pass.
     */
    [[nodiscard]] std::chrono::milliseconds getWallTime() const final
    {
        // pass the gate and expose the wall time
        this->clockGate.pass();
        return this->clock.getWallTime();
    }

private:
    const ::netcom::Clock::Clock &clock; // reference for clock
    ClockGate &clockGate;                // reference for clock gate
};

} // namespace netcom::MockClock

#endif // NETCOM_MOCK_CLOCK_H
