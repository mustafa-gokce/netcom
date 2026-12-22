#include <chrono>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string_view>
#include <vector>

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
    REQUIRE(Settings::MaximumArraySize == static_cast<size_t>(MAXIMUM_ARRAY_SIZE));
    REQUIRE(Settings::MaximumMapSize == static_cast<size_t>(MAXIMUM_MAP_SIZE));
    REQUIRE(Settings::MaximumStringSize == static_cast<size_t>(MAXIMUM_STRING_SIZE));
    REQUIRE(Settings::MaximumBinarySize == static_cast<size_t>(MAXIMUM_BINARY_SIZE));
    REQUIRE(Settings::MaximumExtensionSize == static_cast<size_t>(MAXIMUM_EXTENSION_SIZE));
    REQUIRE(Settings::MaximumNestingDepth == static_cast<size_t>(MAXIMUM_NESTING_DEPTH));
    REQUIRE(Settings::MaximumPendingRequests == static_cast<size_t>(MAXIMUM_PENDING_REQUESTS));
}

TEST_CASE_METHOD(TestSettings,
                 "Message limits leave room for the envelope",
                 "[Settings][testEnvelopeRoom]")
{
    // check that an envelope array and its largest field fit into one frame
    REQUIRE(Settings::MaximumArraySize >= Definitions::ENVELOPE_FIELD_COUNT);
    REQUIRE(Settings::MaximumBinarySize < Settings::MaximumMessageSize);
    REQUIRE(Settings::MaximumStringSize < Settings::MaximumBinarySize);
    REQUIRE(Settings::MaximumExtensionSize < Settings::MaximumBinarySize);

    // check that a message holds the routing frames of a router and the envelope
    REQUIRE(Settings::MaximumFrameCount >= static_cast<size_t>(4));
}

TEST_CASE_METHOD(TestSettings,
                 "Message limits are the normal or the small set",
                 "[Settings][testLimitSet]")
{
    // check the size of one frame against the two sets of the builds
    const bool normalLimits = Settings::MaximumMessageSize == static_cast<size_t>(65536);
    const bool smallLimits = Settings::MaximumMessageSize == static_cast<size_t>(1024);
    REQUIRE_FALSE(normalLimits == smallLimits);

    // check the small set as one consistent set
    if (smallLimits) {
        REQUIRE(Settings::MaximumFrameCount == static_cast<size_t>(4));
        REQUIRE(Settings::MaximumArraySize == static_cast<size_t>(16));
        REQUIRE(Settings::MaximumMapSize == static_cast<size_t>(8));
        REQUIRE(Settings::MaximumStringSize == static_cast<size_t>(128));
        REQUIRE(Settings::MaximumBinarySize == static_cast<size_t>(768));
        REQUIRE(Settings::MaximumExtensionSize == static_cast<size_t>(16));
        REQUIRE(Settings::MaximumNestingDepth == static_cast<size_t>(4));
        REQUIRE(Settings::MaximumPendingRequests == static_cast<size_t>(4));
    }

    // check the normal set as one consistent set
    if (normalLimits) {
        REQUIRE(Settings::MaximumFrameCount == static_cast<size_t>(8));
        REQUIRE(Settings::MaximumArraySize == static_cast<size_t>(4096));
        REQUIRE(Settings::MaximumMapSize == static_cast<size_t>(64));
        REQUIRE(Settings::MaximumStringSize == static_cast<size_t>(4096));
        REQUIRE(Settings::MaximumBinarySize == static_cast<size_t>(61440));
        REQUIRE(Settings::MaximumExtensionSize == static_cast<size_t>(16));
        REQUIRE(Settings::MaximumNestingDepth == static_cast<size_t>(8));
        REQUIRE(Settings::MaximumPendingRequests == static_cast<size_t>(64));
    }
}

TEST_CASE_METHOD(TestSettings,
                 "Periods and timeouts are finite and ordered",
                 "[Settings][testDurations]")
{
    // check the socket durations
    REQUIRE(Settings::POLL_PERIOD_MSEC > 0ms);
    REQUIRE(Settings::SOCKET_LINGER_TIMEOUT_MSEC >= 0ms);
    REQUIRE(Settings::REQUEST_TIMEOUT_MSEC > Settings::POLL_PERIOD_MSEC);

    // check the retry durations
    REQUIRE(Settings::RETRY_BASE_DELAY_MSEC > 0ms);
    REQUIRE(Settings::RETRY_MAXIMUM_DELAY_MSEC >= Settings::RETRY_BASE_DELAY_MSEC);

    // check the liveness durations
    REQUIRE(Settings::HEARTBEAT_TIMEOUT_MSEC > Settings::HEARTBEAT_PERIOD_MSEC);
    REQUIRE(Settings::PEER_DEACTIVATION_PERIOD_MSEC > Settings::HEARTBEAT_TIMEOUT_MSEC);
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

TEST_CASE_METHOD(TestSettings,
                 "Ports and groups of the transport lectures are unique and in their ranges",
                 "[Settings][testTransportAddresses]")
{
    // collect the data ports and the control ports
    const std::vector<uint16_t> dataPorts = {Settings::RADIO_DISH_PORT,
                                             Settings::DATAGRAM_GATEWAY_PORT,
                                             Settings::LAN_FEED_FIRST_PORT,
                                             static_cast<uint16_t>(Settings::LAN_FEED_FIRST_PORT
                                                                   + 1),
                                             static_cast<uint16_t>(Settings::LAN_FEED_FIRST_PORT
                                                                   + 2),
                                             Settings::LAN_FEED_LAST_PORT,
                                             Settings::PGM_FEED_PORT,
                                             Settings::NORM_FEED_PORT,
                                             Settings::FLOOR_FEED_PORT,
                                             Settings::WEBSOCKET_PORT,
                                             Settings::FLEET_WEB_PORT,
                                             Settings::SECURE_WEBSOCKET_PORT,
                                             Settings::VM_TRANSPORT_PORT,
                                             Settings::MULTI_HOMED_PORT,
                                             Settings::SOCKS_PROXY_PORT,
                                             Settings::MANUAL_LAST_VALUE_PORT};
    const std::vector<uint16_t> controlPorts = {Settings::LAN_FEED_CONTROL_PORT,
                                                Settings::FLOOR_CONTROL_PORT,
                                                Settings::FLEET_WEB_CONTROL_PORT,
                                                Settings::LAST_VALUE_CACHE_CONTROL_PORT,
                                                Settings::FORWARDER_CONTROL_PORT,
                                                Settings::EDITOR_RPC_PORT};

    // check the ranges that netcom kept free for them and that no port is used twice
    std::set<uint16_t> ports;
    for (size_t index = 0; index < dataPorts.size(); ++index) {
        REQUIRE(dataPorts[index] >= 5540);
        REQUIRE(dataPorts[index] <= 5555);
        REQUIRE(ports.insert(dataPorts[index]).second);
    }
    for (size_t index = 0; index < controlPorts.size(); ++index) {
        REQUIRE(controlPorts[index] >= 5650);
        REQUIRE(controlPorts[index] <= 5656);
        REQUIRE(ports.insert(controlPorts[index]).second);
    }
    REQUIRE(Settings::FLUENTD_FORWARD_PORT == 24224);

    // check that every group is a different organisation-local group of the prefix
    const std::vector<std::string_view> groups = {Settings::RADIO_DISH_GROUP,
                                                  Settings::LAN_FEED_GROUP,
                                                  Settings::PGM_FEED_GROUP,
                                                  Settings::NORM_FEED_GROUP,
                                                  Settings::FLOOR_FEED_GROUP};
    std::set<std::string_view> uniqueGroups;
    for (size_t index = 0; index < groups.size(); ++index) {
        REQUIRE(groups[index].substr(0, Settings::MULTICAST_GROUP_PREFIX.size())
                == Settings::MULTICAST_GROUP_PREFIX);
        REQUIRE(groups[index].size() > Settings::MULTICAST_GROUP_PREFIX.size());
        REQUIRE(uniqueGroups.insert(groups[index]).second);
    }
    REQUIRE(Settings::MULTICAST_GROUP_PREFIX == "239.192.20.");

    // check the paths of the WebSocket endpoints
    REQUIRE(Settings::WEBSOCKET_PATH == "/netcom");
    REQUIRE(Settings::FLEET_WEB_PATH == "/fleet");
}
