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
    int sendHighWaterMark = Settings::SEND_HIGH_WATER_MARK;       // queued messages to a peer
    int receiveHighWaterMark = Settings::RECEIVE_HIGH_WATER_MARK; // queued messages from a peer
    size_t maximumMessageSize = Settings::MaximumMessageSize;     // largest incoming frame

    std::vector<uint8_t> routingId; // routing id of the socket, empty for a generated one
    bool immediate = false;         // queue messages only on completed connections
    bool routerMandatory = false;   // unknown id: UNROUTABLE, full peer: WOULD_BLOCK or a wait
    bool routerHandover = false;    // let a new connection take over the routing id of an old one
    bool probeRouter = false;       // send an empty message on connect for the routing id

    bool xpubVerbose = false;                // pass every subscription upstream, repeated ones too
    bool xpubManual = false;                 // let the publisher apply the subscriptions itself
    bool xpubNodrop = false;                 // wait or WOULD_BLOCK at the high water mark, no drop
    std::vector<uint8_t> xpubWelcomeMessage; // message sent to every new connection, empty for none
    bool conflate = false;                   // keep only the newest one-frame message of a peer
    bool invertMatching = false;             // deliver the messages that match no subscription

    std::chrono::milliseconds reconnectPeriod
        = Settings::RECONNECT_PERIOD_MSEC; // first wait before a reconnect
    std::chrono::milliseconds reconnectMaximumPeriod
        = Settings::RECONNECT_MAXIMUM_PERIOD_MSEC; // longest wait before a reconnect

    bool ipv6 = false; // let TCP endpoints use IPv6 addresses
};

} // namespace netcom::SocketOptions

#endif // NETCOM_SOCKET_OPTIONS_H
