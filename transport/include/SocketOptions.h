#ifndef NETCOM_SOCKET_OPTIONS_H
#define NETCOM_SOCKET_OPTIONS_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "../../core/include/Settings.h"

namespace netcom::SocketOptions {

/*
 * Every stable option that netcom sets on a socket, named after its zmq::sockopt option.
 * The defaults come from Settings.
 * Socket applies them in open() before the socket binds or connects.
 */
struct SocketOptions
{
    std::chrono::milliseconds lingerTimeout
        = Settings::SOCKET_LINGER_TIMEOUT_MSEC; // wait for unsent messages on close, never infinite
    size_t maximumMessageSize = Settings::MaximumMessageSize; // largest incoming frame

    std::vector<uint8_t> routingId; // routing id of the socket, empty for a generated one
    bool routerMandatory = false;   // unknown id: UNROUTABLE, full peer: WOULD_BLOCK or a wait

    std::chrono::milliseconds reconnectPeriod
        = Settings::RECONNECT_PERIOD_MSEC; // first wait before a reconnect
    std::chrono::milliseconds reconnectMaximumPeriod
        = Settings::RECONNECT_MAXIMUM_PERIOD_MSEC; // longest wait before a reconnect

    bool ipv6 = false; // let TCP endpoints use IPv6 addresses
};

} // namespace netcom::SocketOptions

#endif // NETCOM_SOCKET_OPTIONS_H
