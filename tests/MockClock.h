#ifndef NETCOM_MOCK_CLOCK_H
#define NETCOM_MOCK_CLOCK_H

#include <atomic>
#include <chrono>
#include <cstdint>

#include "../core/include/Clock.h"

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

} // namespace netcom::MockClock

#endif // NETCOM_MOCK_CLOCK_H
