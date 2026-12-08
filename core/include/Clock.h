#ifndef NETCOM_CLOCK_H
#define NETCOM_CLOCK_H

#include <chrono>

namespace netcom::Clock {

class Clock
{
public:
    /*
     * Source of the current time, injected so that tests can control the time.
     */
    Clock() = default;
    virtual ~Clock();

    // delete copy constructor and copy assignment operator
    Clock(const Clock &) = delete;
    Clock &operator=(const Clock &) = delete;

    // delete move constructor and move assignment operator
    Clock(Clock &&) = delete;
    Clock &operator=(Clock &&) = delete;

public:
    /*
     * Get the steady time in milliseconds since an arbitrary start point, the time base of periods and timeouts.
     */
    [[nodiscard]] virtual std::chrono::milliseconds getTime() const = 0;

    /*
     * Get the wall time in milliseconds since 1970, the time base of timestamps on the wire.
     */
    [[nodiscard]] virtual std::chrono::milliseconds getWallTime() const = 0;
};

} // namespace netcom::Clock

#endif // NETCOM_CLOCK_H
