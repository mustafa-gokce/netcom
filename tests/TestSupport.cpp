#include "../tests/TestSupport.h"

#include <atomic>
#include <cstdint>
#include <thread>

#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"

namespace netcom::TestSupport {

namespace {

/*
 * Counter that makes the in-process endpoints of the tests unique.
 */
std::atomic<uint64_t> endpointCounter(0);

} // namespace

bool waitFor(const std::function<bool()> &condition)
{
    // check the condition until the deadline
    static constexpr std::chrono::milliseconds checkPeriod = std::chrono::milliseconds(1);
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                           + Settings::TEST_WAIT_TIMEOUT_MSEC;
    while (!condition()) {
        // do not wait beyond the deadline
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }

        // wait for the next check
        std::this_thread::sleep_for(checkPeriod);
    }

    // condition held successfully
    return true;
}

std::string getUniqueInprocEndpoint(const std::string_view feature)
{
    // expose the endpoint of the feature with the next counter value
    const uint64_t endpointNumber = ++endpointCounter;
    return Endpoint::getInprocEndpoint(std::string(feature) + "-" + std::to_string(endpointNumber));
}

std::string getWildcardEndpoint()
{
    // expose the wildcard endpoint of the loopback address
    return Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS);
}

} // namespace netcom::TestSupport
