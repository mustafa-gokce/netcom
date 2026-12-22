#ifndef NETCOM_DEFINITIONS_H
#define NETCOM_DEFINITIONS_H

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace netcom::Definitions {

constexpr uint8_t PROTOCOL_VERSION = 1; // version of the netcom envelope

constexpr size_t ENVELOPE_FIELD_COUNT = 5;          // fields of the envelope array
constexpr size_t JOURNAL_RECORD_FIELD_COUNT = 5;    // fields of a journal record array
constexpr size_t HEARTBEAT_FIELD_COUNT = 2;         // fields of a heartbeat message array
constexpr size_t ERROR_RESPONSE_FIELD_COUNT = 2;    // fields of an error response array
constexpr size_t CONTROL_REQUEST_FIELD_COUNT = 1;   // fields of a control request array
constexpr size_t CONTROL_RESPONSE_FIELD_COUNT = 3;  // fields of a control response array
constexpr size_t CONTROL_STATISTIC_FIELD_COUNT = 2; // fields of one statistic of a control response
constexpr size_t RPC_REQUEST_FIELD_COUNT = 4;       // fields of a msgpack-rpc request array
constexpr size_t RPC_RESPONSE_FIELD_COUNT = 4;      // fields of a msgpack-rpc response array
constexpr size_t RPC_NOTIFICATION_FIELD_COUNT = 3;  // fields of a msgpack-rpc notification array
constexpr size_t RPC_ERROR_FIELD_COUNT = 2; // fields of the status error of a msgpack-rpc response

constexpr uint8_t PUBLICATION_TOPIC_SEPARATOR = 0x00; // byte between topic and envelope

constexpr int8_t TIMESTAMP_EXTENSION_TYPE = -1; // MessagePack extension type of a timestamp
constexpr int8_t MONEY_EXTENSION_TYPE = 1;      // MessagePack extension type of an amount of money

constexpr uint16_t MAXIMUM_GENERIC_MESSAGE_TYPE = 0x00FF; // highest message type of the library range

constexpr std::string_view TCP_ENDPOINT_PREFIX = "tcp://";       // scheme of a TCP endpoint
constexpr std::string_view INPROC_ENDPOINT_PREFIX = "inproc://"; // scheme of an in-process endpoint
constexpr std::string_view IPC_ENDPOINT_PREFIX = "ipc://";   // scheme of an inter-process endpoint
constexpr std::string_view WILDCARD_PORT = "*";              // port that the system picks on bind
constexpr std::string_view UDP_ENDPOINT_PREFIX = "udp://";   // scheme of a UDP endpoint
constexpr std::string_view PGM_ENDPOINT_PREFIX = "pgm://";   // scheme of a PGM endpoint over raw IP
constexpr std::string_view EPGM_ENDPOINT_PREFIX = "epgm://"; // scheme of a PGM endpoint inside UDP
constexpr std::string_view NORM_ENDPOINT_PREFIX = "norm://"; // scheme of a NORM endpoint
constexpr std::string_view WS_ENDPOINT_PREFIX = "ws://";     // scheme of a WebSocket endpoint
constexpr std::string_view WSS_ENDPOINT_PREFIX = "wss://"; // scheme of a WebSocket endpoint with TLS
constexpr std::string_view TIPC_ENDPOINT_PREFIX = "tipc://"; // scheme of a TIPC endpoint
constexpr std::string_view VMCI_ENDPOINT_PREFIX = "vmci://"; // scheme of a VMCI endpoint
constexpr std::string_view INTERFACE_SEPARATOR = ";"; // ends the interface of a multicast endpoint
constexpr std::string_view NODE_ID_SEPARATOR = ",";   // ends the node id of a NORM endpoint
constexpr char PATH_SEPARATOR = '/';                  // starts the path of a WebSocket endpoint
constexpr uint32_t VMCI_ANY_CONTEXT_ID = 0xFFFFFFFF;  // VMCI context of a bind on any context
constexpr uint32_t VMCI_LOCAL_CONTEXT_ID = 1; // VMCI context of the local host, AF_VSOCK on Linux
constexpr uint32_t TIPC_RESERVED_TYPE_COUNT = 64; // TIPC service types below this one are the system's
constexpr std::string_view TIPC_ANY_DOMAIN = "@0.0.0"; // TIPC lookup domain of a connect, any node
constexpr size_t DEVICE_NAME_SIZE = 16; // network device name with its zero byte, IFNAMSIZ of Linux
constexpr int NO_FILE_DESCRIPTOR = -1;  // ZMQ_USE_FD of a socket that opens its own listener
constexpr int INHERITED_FILE_DESCRIPTOR
    = 3; // first descriptor that a supervisor passes, SD_LISTEN_FDS_START
constexpr std::string_view ABSTRACT_IPC_PREFIX
    = "ipc://@"; // ipc name in the abstract namespace of Linux

constexpr size_t CURVE_KEY_TEXT_SIZE = 40; // Z85 text of a CURVE key in characters
constexpr size_t CURVE_KEY_SIZE = 32;      // CURVE key in bytes

constexpr std::string_view ZAP_ENDPOINT_NAME = "zeromq.zap.01"; // inproc name of the ZAP handler
constexpr std::string_view ZAP_VERSION = "1.0";                 // version of the ZAP protocol
constexpr std::string_view USER_ID_PROPERTY = "User-Id"; // message property of the ZAP user id
constexpr std::string_view PEER_ADDRESS_PROPERTY
    = "Peer-Address"; // message property of the peer address

constexpr size_t HASH_SIZE = 32;               // BLAKE2b hash in bytes
constexpr size_t AUTHENTICATOR_SIZE = 32;      // HMAC-SHA-512-256 authenticator in bytes
constexpr size_t AUTHENTICATION_KEY_SIZE = 32; // secret key of an authenticator in bytes
constexpr size_t TOKEN_NONCE_SIZE = 16;        // random bytes that make a token unique

constexpr uint32_t CRC32_POLYNOMIAL = 0xEDB88320;      // reflected polynomial of CRC-32/ISO-HDLC
constexpr uint32_t CRC32_INITIAL_VALUE = 0xFFFFFFFF;   // CRC32 register before the first byte
constexpr uint32_t CRC32_FINAL_XOR_VALUE = 0xFFFFFFFF; // value XORed into the CRC32 register
constexpr size_t CRC32_TABLE_SIZE = 256;               // entries of the CRC32 table, one per byte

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
    RADIO = 13,  // sender of datagrams to groups over udp, draft API
    DISH = 14,   // receiver of the datagrams of the groups that it joined, draft API
    DGRAM = 15,  // plain UDP datagrams with an address frame, draft API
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
    UDP = 4,     // datagrams of RADIO, DISH and DGRAM, unicast or multicast, nothing repaired
    PGM = 5,     // reliable multicast of PGM over raw IP, needs the right of raw sockets
    EPGM = 6,    // reliable multicast of PGM inside UDP
    NORM = 7,    // reliable multicast of NORM with NACKs and forward error correction
    WS = 8,      // messages over WebSocket for browsers
    WSS = 9,     // messages over WebSocket with TLS
    TIPC = 10,   // messages over TIPC between the nodes of a cluster
    VMCI = 11,   // messages between a virtual machine and its host over VMCI or vsock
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
 * Request status type.
 */
enum class RequestStatusType : uint8_t {
    UNKNOWN = 0,   // unknown request status
    ANSWERED = 1,  // server answered the request
    TIMED_OUT = 2, // attempt stayed unanswered until its deadline
    EXHAUSTED = 3, // every attempt stayed unanswered
    REJECTED = 4,  // server answered with an error or client refused the request
    CANCELLED = 5, // client gave the request up
};

/*
 * Request status type to string.
 */
std::string_view fromRequestStatusType(RequestStatusType requestStatusType);

/*
 * String to request status type.
 */
RequestStatusType toRequestStatusType(std::string_view requestStatusType);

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
 * Message type.
 */
enum class MessageType : uint16_t {
    UNKNOWN = 0x0000,          // unknown message type
    HEARTBEAT = 0x0001,        // liveness message of a peer
    ERROR_RESPONSE = 0x0002,   // answer to a request that failed
    CONTROL_REQUEST = 0x0003,  // request to the control endpoint of a program
    CONTROL_RESPONSE = 0x0004, // answer of the control endpoint of a program
};

/*
 * Message type to integer.
 */
uint16_t fromMessageType(MessageType messageType);

/*
 * Integer to message type.
 */
MessageType toMessageType(uint16_t messageType);

/*
 * Get message status type as text.
 */
[[nodiscard]] std::string_view getMessageStatusTypeText(MessageStatusType messageStatusType);

/*
 * Get socket event type as text.
 */
[[nodiscard]] std::string_view getSocketEventTypeText(SocketEventType socketEventType);

/*
 * Get message type as text.
 */
[[nodiscard]] std::string_view getMessageTypeText(MessageType messageType);

} // namespace netcom::Definitions

// check definitions
static_assert(netcom::Definitions::ENVELOPE_FIELD_COUNT == 5,
              "Envelope field count must be 5 fields");
static_assert(netcom::Definitions::JOURNAL_RECORD_FIELD_COUNT == 5,
              "Journal record field count must be 5 fields");
static_assert(netcom::Definitions::CRC32_TABLE_SIZE == 256, "CRC32 table size must be 256 entries");

#endif // NETCOM_DEFINITIONS_H
