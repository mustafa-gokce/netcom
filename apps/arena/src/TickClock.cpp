#include "../include/TickClock.h"

#include <algorithm>

namespace netcom::TickClock {

TickClock::TickClock(const std::chrono::milliseconds tickPeriod, const uint32_t maximumCatchUpTicks)
    : tickPeriod(tickPeriod)
    , maximumCatchUpTicks(std::max(maximumCatchUpTicks, static_cast<uint32_t>(1)))
    , started(false)
    , nextTickTime(std::chrono::milliseconds::zero())
    , tick(0)
    , droppedPeriodCount(0)
{}

TickClock::~TickClock() {}

void TickClock::start(const std::chrono::milliseconds currentTime)
{
    // count from the start time, the first tick is due one period later
    this->started = true;
    this->nextTickTime = currentTime + this->tickPeriod;
    this->tick = 0;
    this->droppedPeriodCount = 0;
}

uint32_t TickClock::getDueTicks(const std::chrono::milliseconds currentTime)
{
    // clock must be started and the period must be positive, a time that went back has no tick due
    if (!this->started || this->tickPeriod <= std::chrono::milliseconds::zero()
        || currentTime < this->nextTickTime) {
        return 0;
    }

    // the tick of the next time and every later period that has passed are due
    const uint64_t dueTicks = static_cast<uint64_t>((currentTime - this->nextTickTime).count()
                                                    / this->tickPeriod.count())
                              + 1;

    // a few late periods run one after the other and keep the grid of the start time
    if (dueTicks <= this->maximumCatchUpTicks) {
        this->tick += dueTicks;
        this->nextTickTime += this->tickPeriod * static_cast<int64_t>(dueTicks);
        return static_cast<uint32_t>(dueTicks);
    }

    // a long stall runs the limit, the other periods are dropped and the grid restarts at the wake-up
    this->tick += this->maximumCatchUpTicks;
    this->droppedPeriodCount += dueTicks - this->maximumCatchUpTicks;
    this->nextTickTime = currentTime + this->tickPeriod;
    return this->maximumCatchUpTicks;
}

std::chrono::milliseconds TickClock::getTimeUntilNextTick(
    const std::chrono::milliseconds currentTime) const
{
    // a clock that is not started waits a whole period
    if (!this->started) {
        return this->tickPeriod;
    }

    // a due tick does not wait
    if (currentTime >= this->nextTickTime) {
        return std::chrono::milliseconds::zero();
    }

    // time left to the next tick
    return this->nextTickTime - currentTime;
}

uint64_t TickClock::getTick() const
{
    // expose the ticks handed out
    return this->tick;
}

uint64_t TickClock::getDroppedPeriodCount() const
{
    // expose the dropped periods
    return this->droppedPeriodCount;
}

std::chrono::milliseconds TickClock::getTickPeriod() const
{
    // expose the tick period
    return this->tickPeriod;
}

bool TickClock::getStarted() const
{
    // expose the start flag
    return this->started;
}

} // namespace netcom::TickClock
