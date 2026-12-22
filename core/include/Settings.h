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

constexpr int TYPE_OF_SERVICE = 0; // IP type of service byte of a socket, the default of libzmq
constexpr int EXPEDITED_FORWARDING_TOS = 0xB8; // type of service byte of DSCP 46 and ECN 0
constexpr int SOCKET_PRIORITY = 0; // SO_PRIORITY of the connections of a socket, libzmq default
constexpr int MAXIMUM_UNPRIVILEGED_PRIORITY = 6; // highest SO_PRIORITY without CAP_NET_ADMIN
constexpr std::string_view SOURCE_ADDRESS = "127.0.0.2"; // source of a multi-homed client
constexpr int LISTEN_BACKLOG = 100; // connections that wait for an accept, ZMQ_BACKLOG of libzmq
constexpr int ENGINE_BATCH_SIZE = 8192; // bytes of one read or write of a ZMTP engine, libzmq default
constexpr int BUSY_POLL_TIME = 50;      // microseconds of SO_BUSY_POLL that ZMQ_BUSY_POLL asks for
constexpr size_t MAXIMUM_THREAD_NAME_PREFIX_SIZE = 16; // bytes of a text prefix of thread names
constexpr int TUNED_THREAD_PRIORITY = 10; // ZMQ_THREAD_PRIORITY that needs CAP_SYS_NICE

constexpr int MULTICAST_HOPS = 1; // TTL of a multicast datagram, 1 stays on its link, libzmq default
constexpr bool MULTICAST_LOOP
    = true; // multicast datagrams reach the sending host, the default of libzmq
constexpr std::string_view MULTICAST_LAB_ADDRESS
    = "10.9.0.1"; // address of the dummy NIC d0 of tools/multicast_lab.sh
constexpr int MULTICAST_RATE
    = 100; // kilobits per second of a pgm, epgm or fixed NORM sender, libzmq default
constexpr int MULTICAST_RECOVERY_INTERVAL_MSEC
    = 10000; // window of a PGM sender that repairs a NAK, the default of libzmq
constexpr int MULTICAST_MAXIMUM_TPDU
    = 1500; // largest PGM packet with its headers, the default of libzmq
constexpr size_t MAXIMUM_DATAGRAM_PAYLOAD_SIZE
    = 1472; // cap of a RADIO or DGRAM body, a RADIO datagram adds the group and its length byte
constexpr size_t UDP_ENGINE_BUFFER_SIZE
    = 8192; // UDP buffer of libzmq 4.3.5, a larger send is copied past it, a larger receive is cut

constexpr size_t MAXIMUM_PEER_BURST_COUNT = 100; // requests of a peer in one burst
constexpr uint32_t WORKER_CREDIT_COUNT = 1;      // requests that a pool worker takes at once
constexpr std::chrono::milliseconds PEER_REFILL_PERIOD_MSEC
    = 10ms; // time that allows one more request of a peer

constexpr std::chrono::milliseconds TEST_WAIT_TIMEOUT_MSEC
    = 10 * 1000ms; // wait of a test for a condition

constexpr uint16_t RADIO_DISH_PORT = 5540;                    // port of the RADIO and DISH example
constexpr std::string_view RADIO_DISH_GROUP = "239.192.20.1"; // group of the RADIO and DISH example
constexpr uint16_t DATAGRAM_GATEWAY_PORT = 5541;              // port of the DGRAM gateway example
constexpr uint16_t LAN_FEED_FIRST_PORT = 5542; // datagram port of the LAN feed of room node 1
constexpr uint16_t LAN_FEED_LAST_PORT = 5545;  // datagram port of the LAN feed of room node 4
constexpr std::string_view LAN_FEED_GROUP = "239.192.20.2";   // group of the LAN feed of the arena
constexpr uint16_t PGM_FEED_PORT = 5546;                      // port of the epgm feed example
constexpr std::string_view PGM_FEED_GROUP = "239.192.20.3";   // group of the epgm feed example
constexpr uint16_t NORM_FEED_PORT = 5547;                     // port of the NORM feed example
constexpr std::string_view NORM_FEED_GROUP = "239.192.20.4";  // group of the NORM feed example
constexpr uint16_t FLOOR_FEED_PORT = 5548;                    // epgm port of the fleet floor relay
constexpr std::string_view FLOOR_FEED_GROUP = "239.192.20.5"; // group of the fleet floor relay
constexpr uint16_t WEBSOCKET_PORT = 5549;                     // port of the WebSocket example
constexpr std::string_view WEBSOCKET_PATH = "/netcom";        // path of the WebSocket example
constexpr uint16_t FLEET_WEB_PORT = 5550;             // WebSocket port of the fleet web relay
constexpr std::string_view FLEET_WEB_PATH = "/fleet"; // WebSocket path of the fleet web relay
constexpr uint16_t SECURE_WEBSOCKET_PORT = 5551;      // port of the secure WebSocket example
constexpr uint16_t VM_TRANSPORT_PORT = 5552; // vmci port and TIPC service type of the VM example
constexpr uint16_t MULTI_HOMED_PORT = 5553;  // port of the multi-homed REP example
constexpr uint16_t SOCKS_PROXY_PORT = 5554;  // port of the SOCKS5 proxy of the tools
constexpr uint16_t MANUAL_LAST_VALUE_PORT = 5555; // XPUB of the manual last value cache
constexpr uint16_t LAN_FEED_CONTROL_PORT = 5650;  // control port of the LAN feed of the arena
constexpr uint16_t FLOOR_CONTROL_PORT = 5651;     // control port of the fleet floor relay
constexpr uint16_t FLEET_WEB_CONTROL_PORT = 5652; // control port of the fleet web relay
constexpr uint16_t LAST_VALUE_CACHE_CONTROL_PORT = 5653; // control port of the manual last value cache
constexpr uint16_t FORWARDER_CONTROL_PORT = 5654;        // control port of the ledger forwarder
constexpr uint16_t EDITOR_RPC_PORT = 5655; // listen port of the editor of the RPC example
constexpr uint16_t FLUENTD_FORWARD_PORT
    = 24224; // port of the Forward protocol of Fluentd, its default
constexpr std::string_view MULTICAST_GROUP_PREFIX
    = "239.192.20."; // organisation-local groups, they stay on the host and in the lab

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
static_assert(netcom::Settings::MULTICAST_HOPS >= 1 && netcom::Settings::MULTICAST_HOPS <= 255,
              "Multicast hops must be a TTL of 1 to 255");
static_assert(netcom::Settings::MULTICAST_RATE > 0
                  && netcom::Settings::MULTICAST_RECOVERY_INTERVAL_MSEC > 0,
              "Multicast rate and recovery interval must be positive, libzmq refuses a rate of 0");
static_assert(netcom::Settings::MAXIMUM_DATAGRAM_PAYLOAD_SIZE
                  < netcom::Settings::UDP_ENGINE_BUFFER_SIZE,
              "Maximum datagram payload size must be below the UDP engine buffer size");
static_assert(netcom::Settings::MAXIMUM_PEER_BURST_COUNT >= 1,
              "Maximum peer burst count must be at least 1 request");
static_assert(netcom::Settings::PEER_REFILL_PERIOD_MSEC > std::chrono::milliseconds::zero(),
              "Peer refill period must be positive");
static_assert(netcom::Settings::WORKER_CREDIT_COUNT >= 1,
              "Worker credit count must be at least 1 request");
static_assert(netcom::Settings::RADIO_DISH_PORT >= 5540
                  && netcom::Settings::MANUAL_LAST_VALUE_PORT <= 5555,
              "Data ports of the transport lectures must stay in 5540..5555");
static_assert(netcom::Settings::LAN_FEED_LAST_PORT - netcom::Settings::LAN_FEED_FIRST_PORT == 3,
              "LAN feed must have one datagram port per room node of the arena");
static_assert(netcom::Settings::LAN_FEED_CONTROL_PORT >= 5650
                  && netcom::Settings::EDITOR_RPC_PORT <= 5656,
              "Control ports of the transport lectures must stay in 5650..5656");

#endif // NETCOM_SETTINGS_H
