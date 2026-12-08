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
    return TransportType::UNKNOWN;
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

} // namespace netcom::Definitions
