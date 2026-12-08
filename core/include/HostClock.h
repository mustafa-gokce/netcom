#ifndef NETCOM_HOST_CLOCK_H
#define NETCOM_HOST_CLOCK_H

#include <chrono>

#include "../include/Clock.h"

namespace netcom::HostClock {

class HostClock final : public Clock::Clock
{
public:
    /*
     * Clock of the host on the steady clock and the system clock of the standard library.
     */
    HostClock() = default;
    ~HostClock() final;

    // delete copy constructor and copy assignment operator
    HostClock(const HostClock &) = delete;
    HostClock &operator=(const HostClock &) = delete;

    // delete move constructor and move assignment operator
    HostClock(HostClock &&) = delete;
    HostClock &operator=(HostClock &&) = delete;

public:
    /*
     * Get the steady time in milliseconds since the start point of the steady clock.
     */
    [[nodiscard]] std::chrono::milliseconds getTime() const final;

    /*
     * Get the wall time in milliseconds since 1970 from the system clock.
     */
    [[nodiscard]] std::chrono::milliseconds getWallTime() const final;
};

} // namespace netcom::HostClock

#endif // NETCOM_HOST_CLOCK_H
