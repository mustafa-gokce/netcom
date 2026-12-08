#ifndef NETCOM_SETTINGS_H
#define NETCOM_SETTINGS_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "../include/Definitions.h"

namespace netcom::Settings {

using namespace std::chrono_literals;

constexpr size_t MaximumMessageSize = MAXIMUM_MESSAGE_SIZE;         // bytes of one frame
constexpr size_t MaximumFrameCount = MAXIMUM_FRAME_COUNT;           // frames of one message
constexpr size_t MaximumArraySize = MAXIMUM_ARRAY_SIZE;             // elements of one array
constexpr size_t MaximumMapSize = MAXIMUM_MAP_SIZE;                 // pairs of one map
constexpr size_t MaximumStringSize = MAXIMUM_STRING_SIZE;           // bytes of one string
constexpr size_t MaximumBinarySize = MAXIMUM_BINARY_SIZE;           // bytes of one binary
constexpr size_t MaximumExtensionSize = MAXIMUM_EXTENSION_SIZE;     // bytes of one extension
constexpr size_t MaximumNestingDepth = MAXIMUM_NESTING_DEPTH;       // levels of nested objects
constexpr size_t MaximumPendingRequests = MAXIMUM_PENDING_REQUESTS; // requests in flight

constexpr std::string_view LOOPBACK_ADDRESS = "127.0.0.1"; // address of this computer

constexpr int IO_THREAD_COUNT = 1;            // I/O threads of a context
constexpr int MAXIMUM_SOCKET_COUNT = 1023;    // sockets of a context
constexpr int SEND_HIGH_WATER_MARK = 1000;    // queued outgoing messages of a peer
constexpr int RECEIVE_HIGH_WATER_MARK = 1000; // queued incoming messages of a peer

constexpr std::chrono::milliseconds POLL_PERIOD_MSEC = 100ms;            // longest wait of a poll
constexpr std::chrono::milliseconds SOCKET_LINGER_TIMEOUT_MSEC = 1000ms; // wait for unsent output
constexpr std::chrono::milliseconds REQUEST_TIMEOUT_MSEC = 2500ms;       // wait for a reply

constexpr uint32_t MAXIMUM_RETRY_COUNT = 4;                                // retries of a request
constexpr std::chrono::milliseconds RETRY_BASE_DELAY_MSEC = 250ms;         // first delay ceiling
constexpr std::chrono::milliseconds RETRY_MAXIMUM_DELAY_MSEC = 4 * 1000ms; // highest delay ceiling

constexpr std::chrono::milliseconds HEARTBEAT_PERIOD_MSEC = 1000ms; // heartbeat period
constexpr std::chrono::milliseconds HEARTBEAT_TIMEOUT_MSEC
    = 3 * 1000ms; // silence that drops a connection
constexpr std::chrono::milliseconds PEER_DEACTIVATION_PERIOD_MSEC
    = 5 * 1000ms; // silence that makes a peer gone

constexpr std::chrono::milliseconds RECONNECT_PERIOD_MSEC = 100ms; // first wait before a reconnect
constexpr std::chrono::milliseconds RECONNECT_MAXIMUM_PERIOD_MSEC
    = 5 * 1000ms; // longest wait before a reconnect

constexpr std::chrono::milliseconds HANDSHAKE_TIMEOUT_MSEC
    = 5 * 1000ms; // wait for the handshake of a new connection
constexpr std::chrono::milliseconds TCP_KEEPALIVE_IDLE_PERIOD_MSEC
    = 60 * 1000ms; // idle time before the first keepalive probe
constexpr std::chrono::milliseconds TCP_KEEPALIVE_INTERVAL_PERIOD_MSEC
    = 10 * 1000ms;                     // time between two keepalive probes
constexpr int TCP_KEEPALIVE_COUNT = 3; // unanswered keepalive probes that drop a connection

constexpr size_t MAXIMUM_PEER_BURST_COUNT = 100; // requests of a peer in one burst
constexpr uint32_t WORKER_CREDIT_COUNT = 1;      // requests that a pool worker takes at once
constexpr std::chrono::milliseconds PEER_REFILL_PERIOD_MSEC
    = 10ms; // time that allows one more request of a peer

constexpr std::chrono::milliseconds TEST_WAIT_TIMEOUT_MSEC
    = 10 * 1000ms; // wait of a test for a condition

} // namespace netcom::Settings

// check settings
static_assert(netcom::Settings::MaximumMessageSize >= 1024,
              "Maximum message size must be at least 1024 bytes");
static_assert(netcom::Settings::MaximumFrameCount >= 4,
              "Maximum frame count must be at least 4 frames");
static_assert(netcom::Settings::MaximumArraySize >= netcom::Definitions::ENVELOPE_FIELD_COUNT,
              "Maximum array size must be at least the envelope field count");
static_assert(netcom::Settings::MaximumMapSize >= 1, "Maximum map size must be at least 1 pair");
static_assert(netcom::Settings::MaximumBinarySize < netcom::Settings::MaximumMessageSize,
              "Maximum binary size must be below the maximum message size");
static_assert(netcom::Settings::MaximumStringSize < netcom::Settings::MaximumBinarySize,
              "Maximum string size must be below the maximum binary size");
static_assert(netcom::Settings::MaximumExtensionSize < netcom::Settings::MaximumBinarySize,
              "Maximum extension size must be below the maximum binary size");
static_assert(netcom::Settings::MaximumNestingDepth >= 2,
              "Maximum nesting depth must be at least 2 levels");
static_assert(netcom::Settings::MaximumPendingRequests >= 1,
              "Maximum pending requests must be at least 1 request");
static_assert(netcom::Settings::IO_THREAD_COUNT >= 1, "I/O thread count must be at least 1 thread");
static_assert(netcom::Settings::SOCKET_LINGER_TIMEOUT_MSEC >= std::chrono::milliseconds::zero(),
              "Socket linger timeout must be finite and not negative");
static_assert(netcom::Settings::RETRY_BASE_DELAY_MSEC > std::chrono::milliseconds::zero(),
              "Retry base delay must be positive");
static_assert(netcom::Settings::RETRY_MAXIMUM_DELAY_MSEC >= netcom::Settings::RETRY_BASE_DELAY_MSEC,
              "Retry maximum delay must be at least the retry base delay");
static_assert(netcom::Settings::HEARTBEAT_TIMEOUT_MSEC > netcom::Settings::HEARTBEAT_PERIOD_MSEC,
              "Heartbeat timeout must be above the heartbeat period");
static_assert(netcom::Settings::PEER_DEACTIVATION_PERIOD_MSEC
                  > netcom::Settings::HEARTBEAT_PERIOD_MSEC,
              "Peer deactivation period must be above the heartbeat period");
static_assert(netcom::Settings::RECONNECT_MAXIMUM_PERIOD_MSEC
                  >= netcom::Settings::RECONNECT_PERIOD_MSEC,
              "Reconnect maximum period must be at least the reconnect period");
static_assert(netcom::Settings::REQUEST_TIMEOUT_MSEC >= netcom::Settings::POLL_PERIOD_MSEC,
              "Request timeout must be at least the poll period");
static_assert(netcom::Settings::TEST_WAIT_TIMEOUT_MSEC > netcom::Settings::REQUEST_TIMEOUT_MSEC,
              "Test wait timeout must be above the request timeout");
static_assert(netcom::Settings::HANDSHAKE_TIMEOUT_MSEC > std::chrono::milliseconds::zero(),
              "Handshake timeout must be positive");
static_assert(netcom::Settings::TCP_KEEPALIVE_COUNT >= 1,
              "TCP keepalive count must be at least 1 probe");
static_assert(netcom::Settings::MAXIMUM_PEER_BURST_COUNT >= 1,
              "Maximum peer burst count must be at least 1 request");
static_assert(netcom::Settings::PEER_REFILL_PERIOD_MSEC > std::chrono::milliseconds::zero(),
              "Peer refill period must be positive");
static_assert(netcom::Settings::WORKER_CREDIT_COUNT >= 1,
              "Worker credit count must be at least 1 request");

#endif // NETCOM_SETTINGS_H
