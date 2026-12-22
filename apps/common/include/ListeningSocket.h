#ifndef NETCOM_LISTENING_SOCKET_H
#define NETCOM_LISTENING_SOCKET_H

#include <cstdint>
#include <string_view>

namespace netcom::ListeningSocket {

class ListeningSocket final
{
public:
    /*
     * TCP socket that listens on an IPv4 address, opened by the system calls of its platform.
     * A supervisor opens it before the server starts, and the server adopts its descriptor with ZMQ_USE_FD.
     * libzmq closes an adopted descriptor with its socket, so the owner releases it after the bind.
     */
    ListeningSocket();
    ~ListeningSocket();

    // delete copy constructor and copy assignment operator
    ListeningSocket(const ListeningSocket &) = delete;
    ListeningSocket &operator=(const ListeningSocket &) = delete;

    // delete move constructor and move assignment operator
    ListeningSocket(ListeningSocket &&) = delete;
    ListeningSocket &operator=(ListeningSocket &&) = delete;

public:
    /*
     * Bind the IPv4 address and the port, 0 for a port of the system, and listen with the backlog.
     * Get false with a warning when the socket can not be opened, bound or put into the listening state.
     */
    [[nodiscard]] bool open(std::string_view address, uint16_t requestedPort, int backlog);

    /*
     * Give up the ownership of the descriptor, its new owner closes it.
     */
    void release();

    /*
     * Close the descriptor unless it was released.
     */
    void close();

public:
    /*
     * Get the descriptor as the int of ZMQ_USE_FD, -1 when the socket is not open.
     */
    [[nodiscard]] int getDescriptor() const;

    /*
     * Get the port that the socket listens on, 0 when the socket is not open.
     */
    [[nodiscard]] uint16_t getPort() const;

private:
    int64_t descriptor; // descriptor of the platform, -1 when not open
    uint16_t port;      // port that the socket listens on
    bool owned;         // descriptor is closed by this object
};

} // namespace netcom::ListeningSocket

#endif // NETCOM_LISTENING_SOCKET_H
