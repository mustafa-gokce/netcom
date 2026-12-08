#ifndef NETCOM_DEFINITIONS_H
#define NETCOM_DEFINITIONS_H

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace netcom::Definitions {

constexpr std::string_view TCP_ENDPOINT_PREFIX = "tcp://";       // scheme of a TCP endpoint
constexpr std::string_view INPROC_ENDPOINT_PREFIX = "inproc://"; // scheme of an in-process endpoint
constexpr std::string_view IPC_ENDPOINT_PREFIX = "ipc://"; // scheme of an inter-process endpoint
constexpr std::string_view WILDCARD_PORT = "*";            // port that the system picks on bind

constexpr size_t CURVE_KEY_TEXT_SIZE = 40; // Z85 text of a CURVE key in characters

/*
 * Socket type.
 */
enum class SocketType : uint8_t {
    UNKNOWN = 0, // unknown socket type
    PAIR = 1,    // exclusive pair of two sockets
    PUB = 2,     // publisher of a publish-subscribe pattern
    SUB = 3,     // subscriber of a publish-subscribe pattern
    REQ = 4,     // client of a lock-step request-reply pattern
    REP = 5,     // server of a lock-step request-reply pattern
    DEALER = 6,  // asynchronous client that spreads messages over its peers
    ROUTER = 7,  // asynchronous server that routes messages by routing id
    PULL = 8,    // receiver of a pipeline
    PUSH = 9,    // sender of a pipeline
    XPUB = 10,   // publisher that receives the subscriptions
    XSUB = 11,   // subscriber that sends its subscriptions as messages
    STREAM = 12, // raw TCP peer without ZMTP
};

/*
 * Socket type to string.
 */
std::string_view fromSocketType(SocketType socketType);

/*
 * String to socket type.
 */
SocketType toSocketType(std::string_view socketType);

/*
 * Transport type.
 */
enum class TransportType : uint8_t {
    UNKNOWN = 0, // unknown transport
    INPROC = 1,  // messages between threads of one process
    TCP = 2,     // messages over TCP, on one host or between hosts
    IPC = 3,     // messages between processes of one host
};

/*
 * Transport type to string.
 */
std::string_view fromTransportType(TransportType transportType);

/*
 * String to transport type.
 */
TransportType toTransportType(std::string_view transportType);

/*
 * Thread command type.
 */
enum class ThreadCommandType : uint8_t {
    UNKNOWN = 0, // unknown thread command
    STOP = 1,    // thread must stop its loop
    STATUS = 2,  // thread must report its status
};

/*
 * Thread command type to integer.
 */
uint8_t fromThreadCommandType(ThreadCommandType threadCommandType);

/*
 * Integer to thread command type.
 */
ThreadCommandType toThreadCommandType(uint8_t threadCommandType);

/*
 * Socket status type.
 */
enum class SocketStatusType : uint8_t {
    UNKNOWN = 0,          // unknown socket status
    OPENED = 1,           // socket is created with its options
    BOUND = 2,            // socket is bound to an endpoint
    CONNECTED = 3,        // socket is connecting to an endpoint
    SENT = 4,             // message is queued for sending
    RECEIVED = 5,         // message is received
    CLOSED = 6,           // socket is closed
    NOT_OPENED = 7,       // socket is not open
    WRONG_THREAD = 8,     // socket belongs to another thread
    OPTION_FAILED = 9,    // option can not be set
    BIND_FAILED = 10,     // endpoint can not be bound
    CONNECT_FAILED = 11,  // endpoint can not be connected
    SEND_FAILED = 12,     // message can not be sent
    WOULD_BLOCK = 13,     // operation would block
    UNROUTABLE = 14,      // routing id names no connected peer
    WRONG_STATE = 15,     // operation does not fit the state of the socket
    TOO_MANY_FRAMES = 16, // message has more frames than the limit of this build
    RECEIVE_FAILED = 17,  // message can not be received
    TERMINATED = 18,      // context of the socket is shut down
};

/*
 * Socket status type to string.
 */
std::string_view fromSocketStatusType(SocketStatusType socketStatusType);

/*
 * String to socket status type.
 */
SocketStatusType toSocketStatusType(std::string_view socketStatusType);

} // namespace netcom::Definitions

#endif // NETCOM_DEFINITIONS_H
