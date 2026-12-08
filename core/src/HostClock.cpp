#include "../include/HostClock.h"

namespace netcom::HostClock {

HostClock::~HostClock() {}

std::chrono::milliseconds HostClock::getTime() const
{
    // expose the steady time in milliseconds
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch());
}

std::chrono::milliseconds HostClock::getWallTime() const
{
    // expose the wall time in milliseconds
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch());
}

} // namespace netcom::HostClock
