#include "../../include/AcceptedConnection.h"

#include <netinet/in.h>
#include <sys/socket.h>

namespace netcom::AcceptedConnection {

namespace {

/*
 * Get the port of an IPv4 or IPv6 socket address, 0 for another family.
 */
[[nodiscard]] uint16_t getAddressPort(const struct sockaddr_storage &socketAddress)
{
    // the port sits at its own place in each family
    if (socketAddress.ss_family == AF_INET) {
        return ntohs(reinterpret_cast<const struct sockaddr_in *>(&socketAddress)->sin_port);
    }
    if (socketAddress.ss_family == AF_INET6) {
        return ntohs(reinterpret_cast<const struct sockaddr_in6 *>(&socketAddress)->sin6_port);
    }
    return 0;
}

} // namespace

bool shutDownAcceptedConnection(const int64_t descriptor, const uint16_t localPort)
{
    // descriptor must still be a socket of the local port
    struct sockaddr_storage socketAddress = {};
    socklen_t addressSize = sizeof(socketAddress);
    if (descriptor < 0
        || getsockname(static_cast<int>(descriptor),
                       reinterpret_cast<struct sockaddr *>(&socketAddress),
                       &addressSize)
               != 0
        || getAddressPort(socketAddress) != localPort) {
        return false;
    }

    // shut the connection down, libzmq closes the descriptor when it reads the end
    return shutdown(static_cast<int>(descriptor), SHUT_RDWR) == 0;
}

} // namespace netcom::AcceptedConnection
