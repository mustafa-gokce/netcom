#ifndef NETCOM_DEFINITIONS_H
#define NETCOM_DEFINITIONS_H

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace netcom::Definitions {

constexpr int8_t TIMESTAMP_EXTENSION_TYPE = -1; // MessagePack extension type of a timestamp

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
 * Mechanism type.
 */
enum class MechanismType : uint8_t {
    UNKNOWN = 0, // unknown security mechanism
    NONE = 1,    // NULL mechanism of ZMTP, no security
    PLAIN = 2,   // user name and password in clear text
    CURVE = 3,   // CurveZMQ encryption and authentication
    GSSAPI = 4,  // authentication by Kerberos through GSSAPI
};

/*
 * Mechanism type to string.
 */
std::string_view fromMechanismType(MechanismType mechanismType);

/*
 * String to mechanism type.
 */
MechanismType toMechanismType(std::string_view mechanismType);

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

/*
 * Message status type.
 */
enum class MessageStatusType : uint8_t {
    UNKNOWN = 0,                  // reason not given or not understood
    DECODED = 1,                  // message is decoded
    TOO_LARGE = 2,                // message is above a size limit
    TRUNCATED = 3,                // message ends inside an object
    MALFORMED_PAYLOAD = 4,        // bytes do not form the expected message
    LIMIT_EXCEEDED = 5,           // object is above a MessagePack limit
    TRAILING_BYTES = 6,           // bytes follow the message
    OUT_OF_MEMORY = 7,            // memory for the message is not available
    UNSUPPORTED_VERSION = 8,      // envelope version is not the protocol version
    UNSUPPORTED_MESSAGE_TYPE = 9, // receiver does not implement the message type
    BUSY = 10,                    // receiver can not handle the message now
};

/*
 * Message status type to integer.
 */
uint8_t fromMessageStatusType(MessageStatusType messageStatusType);

/*
 * Integer to message status type.
 */
MessageStatusType toMessageStatusType(uint8_t messageStatusType);

/*
 * Socket event type.
 */
enum class SocketEventType : uint16_t {
    UNKNOWN = 0x0000,         // unknown socket event
    CONNECTED = 0x0001,       // connection to a peer is established
    CONNECT_DELAYED = 0x0002, // connection attempt is pending
    CONNECT_RETRIED = 0x0004, // connection attempt is repeated after the reconnect period
    LISTENING = 0x0008,       // socket listens on an endpoint
    BIND_FAILED = 0x0010,     // endpoint can not be bound
    ACCEPTED = 0x0020,        // connection of a peer is accepted
    ACCEPT_FAILED = 0x0040,   // connection of a peer can not be accepted
    CLOSED = 0x0080,          // descriptor is closed
    CLOSE_FAILED = 0x0100,    // listener could not remove its ipc socket file or directory
    DISCONNECTED = 0x0200,    // connection broke
    MONITOR_STOPPED = 0x0400, // monitor of the socket stopped
    HANDSHAKE_FAILED_NO_DETAIL = 0x0800, // handshake failed for an unknown reason
    HANDSHAKE_SUCCEEDED = 0x1000,        // handshake with the peer succeeded
    HANDSHAKE_FAILED_PROTOCOL = 0x2000,  // handshake failed with a protocol error
    HANDSHAKE_FAILED_AUTH = 0x4000,      // authentication failed (ZAP status)
};

/*
 * Socket event type to integer.
 */
uint16_t fromSocketEventType(SocketEventType socketEventType);

/*
 * Integer to socket event type.
 */
SocketEventType toSocketEventType(uint16_t socketEventType);

/*
 * Get message status type as text.
 */
[[nodiscard]] std::string_view getMessageStatusTypeText(MessageStatusType messageStatusType);

/*
 * Get socket event type as text.
 */
[[nodiscard]] std::string_view getSocketEventTypeText(SocketEventType socketEventType);

} // namespace netcom::Definitions

#endif // NETCOM_DEFINITIONS_H
