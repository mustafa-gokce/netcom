#ifndef NETCOM_SETTINGS_H
#define NETCOM_SETTINGS_H

#include <chrono>
#include <cstddef>
#include <string_view>

namespace netcom::Settings {

using namespace std::chrono_literals;

constexpr size_t MaximumMessageSize = MAXIMUM_MESSAGE_SIZE; // bytes of one frame
constexpr size_t MaximumFrameCount = MAXIMUM_FRAME_COUNT;   // frames of one message

constexpr std::string_view LOOPBACK_ADDRESS = "127.0.0.1"; // address of this computer

constexpr int IO_THREAD_COUNT = 1;            // I/O threads of a context
constexpr int MAXIMUM_SOCKET_COUNT = 1023;    // sockets of a context
constexpr int SEND_HIGH_WATER_MARK = 1000;    // queued outgoing messages of a peer
constexpr int RECEIVE_HIGH_WATER_MARK = 1000; // queued incoming messages of a peer

constexpr std::chrono::milliseconds POLL_PERIOD_MSEC = 100ms;            // longest wait of a poll
constexpr std::chrono::milliseconds SOCKET_LINGER_TIMEOUT_MSEC = 1000ms; // wait for unsent output
constexpr std::chrono::milliseconds REQUEST_TIMEOUT_MSEC = 2500ms;       // wait for a reply

constexpr std::chrono::milliseconds RECONNECT_PERIOD_MSEC = 100ms; // first wait before a reconnect
constexpr std::chrono::milliseconds RECONNECT_MAXIMUM_PERIOD_MSEC
    = 5 * 1000ms; // longest wait before a reconnect

constexpr std::chrono::milliseconds TEST_WAIT_TIMEOUT_MSEC
    = 10 * 1000ms; // wait of a test for a condition

} // namespace netcom::Settings

// check settings
static_assert(netcom::Settings::MaximumMessageSize >= 1024,
              "Maximum message size must be at least 1024 bytes");
static_assert(netcom::Settings::MaximumFrameCount >= 4,
              "Maximum frame count must be at least 4 frames");
static_assert(netcom::Settings::IO_THREAD_COUNT >= 1, "I/O thread count must be at least 1 thread");
static_assert(netcom::Settings::SOCKET_LINGER_TIMEOUT_MSEC >= std::chrono::milliseconds::zero(),
              "Socket linger timeout must be finite and not negative");
static_assert(netcom::Settings::RECONNECT_MAXIMUM_PERIOD_MSEC
                  >= netcom::Settings::RECONNECT_PERIOD_MSEC,
              "Reconnect maximum period must be at least the reconnect period");
static_assert(netcom::Settings::REQUEST_TIMEOUT_MSEC >= netcom::Settings::POLL_PERIOD_MSEC,
              "Request timeout must be at least the poll period");
static_assert(netcom::Settings::TEST_WAIT_TIMEOUT_MSEC > netcom::Settings::REQUEST_TIMEOUT_MSEC,
              "Test wait timeout must be above the request timeout");

#endif // NETCOM_SETTINGS_H
