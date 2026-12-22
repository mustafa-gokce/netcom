#include "../include/Definitions.h"

namespace netcom::Definitions {

std::string_view fromSocketType(const SocketType socketType)
{
    switch (socketType) {
    case SocketType::PAIR: {
        return {"PAIR"};
    }
    case SocketType::PUB: {
        return {"PUB"};
    }
    case SocketType::SUB: {
        return {"SUB"};
    }
    case SocketType::REQ: {
        return {"REQ"};
    }
    case SocketType::REP: {
        return {"REP"};
    }
    case SocketType::DEALER: {
        return {"DEALER"};
    }
    case SocketType::ROUTER: {
        return {"ROUTER"};
    }
    case SocketType::PULL: {
        return {"PULL"};
    }
    case SocketType::PUSH: {
        return {"PUSH"};
    }
    case SocketType::XPUB: {
        return {"XPUB"};
    }
    case SocketType::XSUB: {
        return {"XSUB"};
    }
    case SocketType::STREAM: {
        return {"STREAM"};
    }
    case SocketType::RADIO: {
        return {"RADIO"};
    }
    case SocketType::DISH: {
        return {"DISH"};
    }
    case SocketType::DGRAM: {
        return {"DGRAM"};
    }
    case SocketType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

SocketType toSocketType(const std::string_view socketType)
{
    if (socketType == std::string_view("PAIR")) {
        return SocketType::PAIR;
    }
    if (socketType == std::string_view("PUB")) {
        return SocketType::PUB;
    }
    if (socketType == std::string_view("SUB")) {
        return SocketType::SUB;
    }
    if (socketType == std::string_view("REQ")) {
        return SocketType::REQ;
    }
    if (socketType == std::string_view("REP")) {
        return SocketType::REP;
    }
    if (socketType == std::string_view("DEALER")) {
        return SocketType::DEALER;
    }
    if (socketType == std::string_view("ROUTER")) {
        return SocketType::ROUTER;
    }
    if (socketType == std::string_view("PULL")) {
        return SocketType::PULL;
    }
    if (socketType == std::string_view("PUSH")) {
        return SocketType::PUSH;
    }
    if (socketType == std::string_view("XPUB")) {
        return SocketType::XPUB;
    }
    if (socketType == std::string_view("XSUB")) {
        return SocketType::XSUB;
    }
    if (socketType == std::string_view("STREAM")) {
        return SocketType::STREAM;
    }
    if (socketType == std::string_view("RADIO")) {
        return SocketType::RADIO;
    }
    if (socketType == std::string_view("DISH")) {
        return SocketType::DISH;
    }
    if (socketType == std::string_view("DGRAM")) {
        return SocketType::DGRAM;
    }
    return SocketType::UNKNOWN;
}

std::string_view fromTransportType(const TransportType transportType)
{
    switch (transportType) {
    case TransportType::INPROC: {
        return {"INPROC"};
    }
    case TransportType::TCP: {
        return {"TCP"};
    }
    case TransportType::IPC: {
        return {"IPC"};
    }
    case TransportType::UDP: {
        return {"UDP"};
    }
    case TransportType::PGM: {
        return {"PGM"};
    }
    case TransportType::EPGM: {
        return {"EPGM"};
    }
    case TransportType::NORM: {
        return {"NORM"};
    }
    case TransportType::WS: {
        return {"WS"};
    }
    case TransportType::WSS: {
        return {"WSS"};
    }
    case TransportType::TIPC: {
        return {"TIPC"};
    }
    case TransportType::VMCI: {
        return {"VMCI"};
    }
    case TransportType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

TransportType toTransportType(const std::string_view transportType)
{
    if (transportType == std::string_view("INPROC")) {
        return TransportType::INPROC;
    }
    if (transportType == std::string_view("TCP")) {
        return TransportType::TCP;
    }
    if (transportType == std::string_view("IPC")) {
        return TransportType::IPC;
    }
    if (transportType == std::string_view("UDP")) {
        return TransportType::UDP;
    }
    if (transportType == std::string_view("PGM")) {
        return TransportType::PGM;
    }
    if (transportType == std::string_view("EPGM")) {
        return TransportType::EPGM;
    }
    if (transportType == std::string_view("NORM")) {
        return TransportType::NORM;
    }
    if (transportType == std::string_view("WS")) {
        return TransportType::WS;
    }
    if (transportType == std::string_view("WSS")) {
        return TransportType::WSS;
    }
    if (transportType == std::string_view("TIPC")) {
        return TransportType::TIPC;
    }
    if (transportType == std::string_view("VMCI")) {
        return TransportType::VMCI;
    }
    return TransportType::UNKNOWN;
}

std::string_view fromMechanismType(const MechanismType mechanismType)
{
    switch (mechanismType) {
    case MechanismType::NONE: {
        return {"NONE"};
    }
    case MechanismType::PLAIN: {
        return {"PLAIN"};
    }
    case MechanismType::CURVE: {
        return {"CURVE"};
    }
    case MechanismType::GSSAPI: {
        return {"GSSAPI"};
    }
    case MechanismType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

MechanismType toMechanismType(const std::string_view mechanismType)
{
    if (mechanismType == std::string_view("NONE")) {
        return MechanismType::NONE;
    }
    if (mechanismType == std::string_view("PLAIN")) {
        return MechanismType::PLAIN;
    }
    if (mechanismType == std::string_view("CURVE")) {
        return MechanismType::CURVE;
    }
    if (mechanismType == std::string_view("GSSAPI")) {
        return MechanismType::GSSAPI;
    }
    return MechanismType::UNKNOWN;
}

uint8_t fromThreadCommandType(const ThreadCommandType threadCommandType)
{
    return static_cast<uint8_t>(threadCommandType);
}

ThreadCommandType toThreadCommandType(const uint8_t threadCommandType)
{
    switch (static_cast<ThreadCommandType>(threadCommandType)) {
    case ThreadCommandType::STOP: {
        return ThreadCommandType::STOP;
    }
    case ThreadCommandType::STATUS: {
        return ThreadCommandType::STATUS;
    }
    case ThreadCommandType::UNKNOWN:
    default: {
        return ThreadCommandType::UNKNOWN;
    }
    }
}

std::string_view fromSocketStatusType(const SocketStatusType socketStatusType)
{
    switch (socketStatusType) {
    case SocketStatusType::OPENED: {
        return {"OPENED"};
    }
    case SocketStatusType::BOUND: {
        return {"BOUND"};
    }
    case SocketStatusType::CONNECTED: {
        return {"CONNECTED"};
    }
    case SocketStatusType::SENT: {
        return {"SENT"};
    }
    case SocketStatusType::RECEIVED: {
        return {"RECEIVED"};
    }
    case SocketStatusType::CLOSED: {
        return {"CLOSED"};
    }
    case SocketStatusType::NOT_OPENED: {
        return {"NOT_OPENED"};
    }
    case SocketStatusType::WRONG_THREAD: {
        return {"WRONG_THREAD"};
    }
    case SocketStatusType::OPTION_FAILED: {
        return {"OPTION_FAILED"};
    }
    case SocketStatusType::BIND_FAILED: {
        return {"BIND_FAILED"};
    }
    case SocketStatusType::CONNECT_FAILED: {
        return {"CONNECT_FAILED"};
    }
    case SocketStatusType::SEND_FAILED: {
        return {"SEND_FAILED"};
    }
    case SocketStatusType::WOULD_BLOCK: {
        return {"WOULD_BLOCK"};
    }
    case SocketStatusType::UNROUTABLE: {
        return {"UNROUTABLE"};
    }
    case SocketStatusType::WRONG_STATE: {
        return {"WRONG_STATE"};
    }
    case SocketStatusType::TOO_MANY_FRAMES: {
        return {"TOO_MANY_FRAMES"};
    }
    case SocketStatusType::RECEIVE_FAILED: {
        return {"RECEIVE_FAILED"};
    }
    case SocketStatusType::TERMINATED: {
        return {"TERMINATED"};
    }
    case SocketStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

SocketStatusType toSocketStatusType(const std::string_view socketStatusType)
{
    if (socketStatusType == std::string_view("OPENED")) {
        return SocketStatusType::OPENED;
    }
    if (socketStatusType == std::string_view("BOUND")) {
        return SocketStatusType::BOUND;
    }
    if (socketStatusType == std::string_view("CONNECTED")) {
        return SocketStatusType::CONNECTED;
    }
    if (socketStatusType == std::string_view("SENT")) {
        return SocketStatusType::SENT;
    }
    if (socketStatusType == std::string_view("RECEIVED")) {
        return SocketStatusType::RECEIVED;
    }
    if (socketStatusType == std::string_view("CLOSED")) {
        return SocketStatusType::CLOSED;
    }
    if (socketStatusType == std::string_view("NOT_OPENED")) {
        return SocketStatusType::NOT_OPENED;
    }
    if (socketStatusType == std::string_view("WRONG_THREAD")) {
        return SocketStatusType::WRONG_THREAD;
    }
    if (socketStatusType == std::string_view("OPTION_FAILED")) {
        return SocketStatusType::OPTION_FAILED;
    }
    if (socketStatusType == std::string_view("BIND_FAILED")) {
        return SocketStatusType::BIND_FAILED;
    }
    if (socketStatusType == std::string_view("CONNECT_FAILED")) {
        return SocketStatusType::CONNECT_FAILED;
    }
    if (socketStatusType == std::string_view("SEND_FAILED")) {
        return SocketStatusType::SEND_FAILED;
    }
    if (socketStatusType == std::string_view("WOULD_BLOCK")) {
        return SocketStatusType::WOULD_BLOCK;
    }
    if (socketStatusType == std::string_view("UNROUTABLE")) {
        return SocketStatusType::UNROUTABLE;
    }
    if (socketStatusType == std::string_view("WRONG_STATE")) {
        return SocketStatusType::WRONG_STATE;
    }
    if (socketStatusType == std::string_view("TOO_MANY_FRAMES")) {
        return SocketStatusType::TOO_MANY_FRAMES;
    }
    if (socketStatusType == std::string_view("RECEIVE_FAILED")) {
        return SocketStatusType::RECEIVE_FAILED;
    }
    if (socketStatusType == std::string_view("TERMINATED")) {
        return SocketStatusType::TERMINATED;
    }
    return SocketStatusType::UNKNOWN;
}

uint8_t fromMessageStatusType(const MessageStatusType messageStatusType)
{
    return static_cast<uint8_t>(messageStatusType);
}

MessageStatusType toMessageStatusType(const uint8_t messageStatusType)
{
    switch (static_cast<MessageStatusType>(messageStatusType)) {
    case MessageStatusType::DECODED: {
        return MessageStatusType::DECODED;
    }
    case MessageStatusType::TOO_LARGE: {
        return MessageStatusType::TOO_LARGE;
    }
    case MessageStatusType::TRUNCATED: {
        return MessageStatusType::TRUNCATED;
    }
    case MessageStatusType::MALFORMED_PAYLOAD: {
        return MessageStatusType::MALFORMED_PAYLOAD;
    }
    case MessageStatusType::LIMIT_EXCEEDED: {
        return MessageStatusType::LIMIT_EXCEEDED;
    }
    case MessageStatusType::TRAILING_BYTES: {
        return MessageStatusType::TRAILING_BYTES;
    }
    case MessageStatusType::OUT_OF_MEMORY: {
        return MessageStatusType::OUT_OF_MEMORY;
    }
    case MessageStatusType::UNSUPPORTED_VERSION: {
        return MessageStatusType::UNSUPPORTED_VERSION;
    }
    case MessageStatusType::UNSUPPORTED_MESSAGE_TYPE: {
        return MessageStatusType::UNSUPPORTED_MESSAGE_TYPE;
    }
    case MessageStatusType::BUSY: {
        return MessageStatusType::BUSY;
    }
    case MessageStatusType::UNKNOWN:
    default: {
        return MessageStatusType::UNKNOWN;
    }
    }
}

std::string_view fromRequestStatusType(const RequestStatusType requestStatusType)
{
    switch (requestStatusType) {
    case RequestStatusType::ANSWERED: {
        return {"ANSWERED"};
    }
    case RequestStatusType::TIMED_OUT: {
        return {"TIMED_OUT"};
    }
    case RequestStatusType::EXHAUSTED: {
        return {"EXHAUSTED"};
    }
    case RequestStatusType::REJECTED: {
        return {"REJECTED"};
    }
    case RequestStatusType::CANCELLED: {
        return {"CANCELLED"};
    }
    case RequestStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

RequestStatusType toRequestStatusType(const std::string_view requestStatusType)
{
    if (requestStatusType == std::string_view("ANSWERED")) {
        return RequestStatusType::ANSWERED;
    }
    if (requestStatusType == std::string_view("TIMED_OUT")) {
        return RequestStatusType::TIMED_OUT;
    }
    if (requestStatusType == std::string_view("EXHAUSTED")) {
        return RequestStatusType::EXHAUSTED;
    }
    if (requestStatusType == std::string_view("REJECTED")) {
        return RequestStatusType::REJECTED;
    }
    if (requestStatusType == std::string_view("CANCELLED")) {
        return RequestStatusType::CANCELLED;
    }
    return RequestStatusType::UNKNOWN;
}

uint16_t fromSocketEventType(const SocketEventType socketEventType)
{
    return static_cast<uint16_t>(socketEventType);
}

SocketEventType toSocketEventType(const uint16_t socketEventType)
{
    switch (static_cast<SocketEventType>(socketEventType)) {
    case SocketEventType::CONNECTED: {
        return SocketEventType::CONNECTED;
    }
    case SocketEventType::CONNECT_DELAYED: {
        return SocketEventType::CONNECT_DELAYED;
    }
    case SocketEventType::CONNECT_RETRIED: {
        return SocketEventType::CONNECT_RETRIED;
    }
    case SocketEventType::LISTENING: {
        return SocketEventType::LISTENING;
    }
    case SocketEventType::BIND_FAILED: {
        return SocketEventType::BIND_FAILED;
    }
    case SocketEventType::ACCEPTED: {
        return SocketEventType::ACCEPTED;
    }
    case SocketEventType::ACCEPT_FAILED: {
        return SocketEventType::ACCEPT_FAILED;
    }
    case SocketEventType::CLOSED: {
        return SocketEventType::CLOSED;
    }
    case SocketEventType::CLOSE_FAILED: {
        return SocketEventType::CLOSE_FAILED;
    }
    case SocketEventType::DISCONNECTED: {
        return SocketEventType::DISCONNECTED;
    }
    case SocketEventType::MONITOR_STOPPED: {
        return SocketEventType::MONITOR_STOPPED;
    }
    case SocketEventType::HANDSHAKE_FAILED_NO_DETAIL: {
        return SocketEventType::HANDSHAKE_FAILED_NO_DETAIL;
    }
    case SocketEventType::HANDSHAKE_SUCCEEDED: {
        return SocketEventType::HANDSHAKE_SUCCEEDED;
    }
    case SocketEventType::HANDSHAKE_FAILED_PROTOCOL: {
        return SocketEventType::HANDSHAKE_FAILED_PROTOCOL;
    }
    case SocketEventType::HANDSHAKE_FAILED_AUTH: {
        return SocketEventType::HANDSHAKE_FAILED_AUTH;
    }
    case SocketEventType::UNKNOWN:
    default: {
        return SocketEventType::UNKNOWN;
    }
    }
}

uint16_t fromMessageType(const MessageType messageType)
{
    return static_cast<uint16_t>(messageType);
}

MessageType toMessageType(const uint16_t messageType)
{
    switch (static_cast<MessageType>(messageType)) {
    case MessageType::HEARTBEAT: {
        return MessageType::HEARTBEAT;
    }
    case MessageType::ERROR_RESPONSE: {
        return MessageType::ERROR_RESPONSE;
    }
    case MessageType::CONTROL_REQUEST: {
        return MessageType::CONTROL_REQUEST;
    }
    case MessageType::CONTROL_RESPONSE: {
        return MessageType::CONTROL_RESPONSE;
    }
    case MessageType::UNKNOWN:
    default: {
        return MessageType::UNKNOWN;
    }
    }
}

std::string_view getMessageStatusTypeText(const MessageStatusType messageStatusType)
{
    switch (messageStatusType) {
    case MessageStatusType::DECODED: {
        return {"DECODED"};
    }
    case MessageStatusType::TOO_LARGE: {
        return {"TOO_LARGE"};
    }
    case MessageStatusType::TRUNCATED: {
        return {"TRUNCATED"};
    }
    case MessageStatusType::MALFORMED_PAYLOAD: {
        return {"MALFORMED_PAYLOAD"};
    }
    case MessageStatusType::LIMIT_EXCEEDED: {
        return {"LIMIT_EXCEEDED"};
    }
    case MessageStatusType::TRAILING_BYTES: {
        return {"TRAILING_BYTES"};
    }
    case MessageStatusType::OUT_OF_MEMORY: {
        return {"OUT_OF_MEMORY"};
    }
    case MessageStatusType::UNSUPPORTED_VERSION: {
        return {"UNSUPPORTED_VERSION"};
    }
    case MessageStatusType::UNSUPPORTED_MESSAGE_TYPE: {
        return {"UNSUPPORTED_MESSAGE_TYPE"};
    }
    case MessageStatusType::BUSY: {
        return {"BUSY"};
    }
    case MessageStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

std::string_view getSocketEventTypeText(const SocketEventType socketEventType)
{
    switch (socketEventType) {
    case SocketEventType::CONNECTED: {
        return {"CONNECTED"};
    }
    case SocketEventType::CONNECT_DELAYED: {
        return {"CONNECT_DELAYED"};
    }
    case SocketEventType::CONNECT_RETRIED: {
        return {"CONNECT_RETRIED"};
    }
    case SocketEventType::LISTENING: {
        return {"LISTENING"};
    }
    case SocketEventType::BIND_FAILED: {
        return {"BIND_FAILED"};
    }
    case SocketEventType::ACCEPTED: {
        return {"ACCEPTED"};
    }
    case SocketEventType::ACCEPT_FAILED: {
        return {"ACCEPT_FAILED"};
    }
    case SocketEventType::CLOSED: {
        return {"CLOSED"};
    }
    case SocketEventType::CLOSE_FAILED: {
        return {"CLOSE_FAILED"};
    }
    case SocketEventType::DISCONNECTED: {
        return {"DISCONNECTED"};
    }
    case SocketEventType::MONITOR_STOPPED: {
        return {"MONITOR_STOPPED"};
    }
    case SocketEventType::HANDSHAKE_FAILED_NO_DETAIL: {
        return {"HANDSHAKE_FAILED_NO_DETAIL"};
    }
    case SocketEventType::HANDSHAKE_SUCCEEDED: {
        return {"HANDSHAKE_SUCCEEDED"};
    }
    case SocketEventType::HANDSHAKE_FAILED_PROTOCOL: {
        return {"HANDSHAKE_FAILED_PROTOCOL"};
    }
    case SocketEventType::HANDSHAKE_FAILED_AUTH: {
        return {"HANDSHAKE_FAILED_AUTH"};
    }
    case SocketEventType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

std::string_view getMessageTypeText(const MessageType messageType)
{
    switch (messageType) {
    case MessageType::HEARTBEAT: {
        return {"HEARTBEAT"};
    }
    case MessageType::ERROR_RESPONSE: {
        return {"ERROR_RESPONSE"};
    }
    case MessageType::CONTROL_REQUEST: {
        return {"CONTROL_REQUEST"};
    }
    case MessageType::CONTROL_RESPONSE: {
        return {"CONTROL_RESPONSE"};
    }
    case MessageType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

} // namespace netcom::Definitions
