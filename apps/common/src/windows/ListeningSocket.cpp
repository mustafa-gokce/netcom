#include "../../include/ListeningSocket.h"

#include <string>

#include <winsock2.h>

#include "../../../../core/include/Definitions.h"
#include "../../../../core/include/Utils.h"

namespace netcom::ListeningSocket {

namespace {

/*
 * Log a warning with the text and the last error of Winsock.
 */
void warnAboutError(const std::string &text)
{
    // warn the user
    Utils::logWarning("Listening socket can not " + text + ": Winsock error "
                      + std::to_string(WSAGetLastError()));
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
    // every Winsock user starts Winsock once more, the count ends with the matching WSACleanup
    static constexpr WORD winsockVersion = 0x0202;
    WSADATA windowsSocketData = {};
    if (WSAStartup(winsockVersion, &windowsSocketData) != 0) {
        warnAboutError("start Winsock");
        return false;
    }

    // parse the address before the socket exists, inet_addr of Winsock 2.0 reads the dotted form of IPv4
    struct sockaddr_in socketAddress = {};
    socketAddress.sin_family = AF_INET;
    socketAddress.sin_port = htons(requestedPort);
    socketAddress.sin_addr.s_addr = inet_addr(std::string(address).c_str());
    if (socketAddress.sin_addr.s_addr == INADDR_NONE) {
        Utils::logWarning("Listening socket can not parse the IPv4 address " + std::string(address));
        WSACleanup();
        return false;
    }

    // open the socket, Windows refuses a second bind of a port in use by default
    const SOCKET newDescriptor = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (newDescriptor == INVALID_SOCKET) {
        warnAboutError("open");
        WSACleanup();
        return false;
    }
    if (bind(newDescriptor,
             reinterpret_cast<const struct sockaddr *>(&socketAddress),
             sizeof(socketAddress))
            != 0
        || listen(newDescriptor, backlog) != 0) {
        warnAboutError("listen on " + std::string(address) + ":" + std::to_string(requestedPort));
        closesocket(newDescriptor);
        WSACleanup();
        return false;
    }

    // read the port that the system picked
    int addressSize = sizeof(socketAddress);
    if (getsockname(newDescriptor, reinterpret_cast<struct sockaddr *>(&socketAddress), &addressSize)
        != 0) {
        warnAboutError("read its port");
        closesocket(newDescriptor);
        WSACleanup();
        return false;
    }

    // keep the descriptor
    this->close();
    this->descriptor = static_cast<int64_t>(newDescriptor);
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
    // close only an owned descriptor, every open ends its Winsock start
    if (this->descriptor != Definitions::NO_FILE_DESCRIPTOR) {
        if (this->owned) {
            closesocket(static_cast<SOCKET>(this->descriptor));
        }
        WSACleanup();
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
