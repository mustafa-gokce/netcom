#ifndef NETCOM_TICK_CLOCK_H
#define NETCOM_TICK_CLOCK_H

#include <chrono>
#include <cstdint>

namespace netcom::TickClock {

class TickClock final
{
public:
    /*
     * Fixed-timestep accumulator on the times of an injected clock (added in L097).
     * Tick n is due at the start time plus n tick periods, so a late wake-up never shifts the later ticks.
     * A wake-up that finds more ticks due than the catch-up limit runs the limit and drops the rest of the periods.
     * Dropped periods are counted and the next tick is due one period after the wake-up, the tick numbers stay consecutive.
     * A time that goes back gives no tick, the clock never runs a tick twice.
     * A catch-up limit of zero counts as one, so a late clock still runs a tick.
     */
    explicit TickClock(std::chrono::milliseconds tickPeriod, uint32_t maximumCatchUpTicks);
    ~TickClock();

    // delete copy constructor and copy assignment operator
    TickClock(const TickClock &) = delete;
    TickClock &operator=(const TickClock &) = delete;

    // delete move constructor and move assignment operator
    TickClock(TickClock &&) = delete;
    TickClock &operator=(TickClock &&) = delete;

public:
    /*
     * Start counting at the time, the first tick is due one period later.
     */
    void start(std::chrono::milliseconds currentTime);

    /*
     * Get the number of ticks to run now, at most the catch-up limit, and count them as run.
     * Get zero before the start.
     */
    [[nodiscard]] uint32_t getDueTicks(std::chrono::milliseconds currentTime);

    /*
     * Get the time until the next tick is due, zero when it is due, the tick period before the start.
     */
    [[nodiscard]] std::chrono::milliseconds getTimeUntilNextTick(
        std::chrono::milliseconds currentTime) const;

public:
    /*
     * Get the number of ticks handed out.
     */
    [[nodiscard]] uint64_t getTick() const;

    /*
     * Get the number of tick periods dropped after late wake-ups.
     */
    [[nodiscard]] uint64_t getDroppedPeriodCount() const;

    /*
     * Get the tick period.
     */
    [[nodiscard]] std::chrono::milliseconds getTickPeriod() const;

    /*
     * Get whether the clock is started.
     */
    [[nodiscard]] bool getStarted() const;

private:
    const std::chrono::milliseconds tickPeriod; // simulated time of one tick
    const uint32_t maximumCatchUpTicks;         // ticks handed out at once at most
    bool started;                               // clock is started
    std::chrono::milliseconds nextTickTime;     // time at which the next tick is due
    uint64_t tick;                              // ticks handed out
    uint64_t droppedPeriodCount;                // tick periods dropped
};

} // namespace netcom::TickClock

#endif // NETCOM_TICK_CLOCK_H
