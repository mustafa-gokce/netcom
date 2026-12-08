#ifndef NETCOM_SOCKET_OPTIONS_H
#define NETCOM_SOCKET_OPTIONS_H

#include <chrono>
#include <cstddef>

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
};

} // namespace netcom::SocketOptions

#endif // NETCOM_SOCKET_OPTIONS_H
