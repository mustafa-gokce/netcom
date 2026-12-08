#include <chrono>
#include <cstddef>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestSettings
{
public:
    /*
     * Settings test fixture.
     */
    TestSettings() = default;
    ~TestSettings() = default;

    // delete copy and move operators
    TestSettings(const TestSettings &other) = delete;
    TestSettings &operator=(const TestSettings &other) = delete;
    TestSettings(TestSettings &&other) noexcept = delete;
    TestSettings &operator=(TestSettings &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestSettings,
                 "Message limits come from the build values",
                 "[Settings][testBuildValues]")
{
    // check every limit against its build value
    REQUIRE(Settings::MaximumMessageSize == static_cast<size_t>(MAXIMUM_MESSAGE_SIZE));
    REQUIRE(Settings::MaximumFrameCount == static_cast<size_t>(MAXIMUM_FRAME_COUNT));
}

TEST_CASE_METHOD(TestSettings,
                 "Periods and timeouts are finite and ordered",
                 "[Settings][testDurations]")
{
    // check the socket durations
    REQUIRE(Settings::POLL_PERIOD_MSEC > 0ms);
    REQUIRE(Settings::SOCKET_LINGER_TIMEOUT_MSEC >= 0ms);
    REQUIRE(Settings::REQUEST_TIMEOUT_MSEC > Settings::POLL_PERIOD_MSEC);

    // check the liveness durations
    REQUIRE(Settings::HEARTBEAT_TIMEOUT_MSEC > Settings::HEARTBEAT_PERIOD_MSEC);
    REQUIRE(Settings::RECONNECT_MAXIMUM_PERIOD_MSEC >= Settings::RECONNECT_PERIOD_MSEC);

    // check that a test waits longer than a request
    REQUIRE(Settings::TEST_WAIT_TIMEOUT_MSEC > Settings::REQUEST_TIMEOUT_MSEC);
}

TEST_CASE_METHOD(TestSettings,
                 "Socket values fit the options of libzmq",
                 "[Settings][testSocketValues]")
{
    // check the context values
    REQUIRE(Settings::IO_THREAD_COUNT >= 1);
    REQUIRE(Settings::MAXIMUM_SOCKET_COUNT >= 1);

    // check the queue limits, zero would mean no limit
    REQUIRE(Settings::SEND_HIGH_WATER_MARK > 0);
    REQUIRE(Settings::RECEIVE_HIGH_WATER_MARK > 0);

    // check the loopback address
    REQUIRE(Settings::LOOPBACK_ADDRESS == "127.0.0.1");
}
