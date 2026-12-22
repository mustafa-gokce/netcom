#include "../../include/ListeningSocket.h"

#include <cerrno>
#include <string>
#include <system_error>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../../../../core/include/Definitions.h"
#include "../../../../core/include/Utils.h"

namespace netcom::ListeningSocket {

namespace {

/*
 * Log a warning with the text and the description of the error number.
 */
void warnAboutError(const std::string &text, const int errorNumber)
{
    // warn the user
    Utils::logWarning("Listening socket can not " + text + ": "
                      + std::generic_category().message(errorNumber));
}

} // namespace

ListeningSocket::ListeningSocket()
    : descriptor(Definitions::NO_FILE_DESCRIPTOR)
    , port(0)
    , owned(false)
{}

ListeningSocket::~ListeningSocket()
{
    // close an owned descriptor
    this->close();
}

bool ListeningSocket::open(const std::string_view address,
                           const uint16_t requestedPort,
                           const int backlog)
{
    // parse the address before the socket exists
    struct sockaddr_in socketAddress = {};
    socketAddress.sin_family = AF_INET;
    socketAddress.sin_port = htons(requestedPort);
    if (inet_pton(AF_INET, std::string(address).c_str(), &socketAddress.sin_addr) != 1) {
        Utils::logWarning("Listening socket can not parse the IPv4 address " + std::string(address));
        return false;
    }

    // open the socket, a restarted server binds the port again at once
    const int newDescriptor = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (newDescriptor < 0) {
        warnAboutError("open", errno);
        return false;
    }
    const int reuseAddress = 1;
    if (setsockopt(newDescriptor, SOL_SOCKET, SO_REUSEADDR, &reuseAddress, sizeof(reuseAddress)) != 0
        || bind(newDescriptor,
                reinterpret_cast<const struct sockaddr *>(&socketAddress),
                sizeof(socketAddress))
               != 0
        || listen(newDescriptor, backlog) != 0) {
        warnAboutError("listen on " + std::string(address) + ":" + std::to_string(requestedPort),
                       errno);
        ::close(newDescriptor);
        return false;
    }

    // read the port that the system picked
    socklen_t addressSize = sizeof(socketAddress);
    if (getsockname(newDescriptor, reinterpret_cast<struct sockaddr *>(&socketAddress), &addressSize)
        != 0) {
        warnAboutError("read its port", errno);
        ::close(newDescriptor);
        return false;
    }

    // keep the descriptor
    this->close();
    this->descriptor = newDescriptor;
    this->port = ntohs(socketAddress.sin_port);
    this->owned = true;

    // socket opened successfully
    return true;
}

void ListeningSocket::release()
{
    // the new owner closes the descriptor
    this->owned = false;
}

void ListeningSocket::close()
{
    // close only an owned descriptor
    if (this->owned && this->descriptor != Definitions::NO_FILE_DESCRIPTOR) {
        ::close(static_cast<int>(this->descriptor));
    }
    this->descriptor = Definitions::NO_FILE_DESCRIPTOR;
    this->port = 0;
    this->owned = false;
}

int ListeningSocket::getDescriptor() const
{
    // expose the descriptor
    return static_cast<int>(this->descriptor);
}

uint16_t ListeningSocket::getPort() const
{
    // expose the port
    return this->port;
}

} // namespace netcom::ListeningSocket
