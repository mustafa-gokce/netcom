#ifndef NETCOM_ACCEPTED_CONNECTION_H
#define NETCOM_ACCEPTED_CONNECTION_H

#include <cstdint>

namespace netcom::AcceptedConnection {

/*
 * Shut down both directions of a connection that a listener accepted, named by the descriptor of its ACCEPTED event.
 * libzmq has no call that closes one connection of a socket, so the owner of the monitor ends it through the system.
 * libzmq then reads the end of the stream, closes the descriptor itself and reports DISCONNECTED.
 * The descriptor must still be a socket of the local port, so a number that a closed connection freed is left alone.
 * A newer connection of the same port may take the number and goes instead.
 * Get false when the descriptor is no socket of that port or the system refuses the shutdown.
 * Get false for every connection on Windows, where libzmq 4.3.5 aborts the process on a socket that was shut down.
 */
[[nodiscard]] bool shutDownAcceptedConnection(int64_t descriptor, uint16_t localPort);

} // namespace netcom::AcceptedConnection

#endif // NETCOM_ACCEPTED_CONNECTION_H
