#ifndef NETCOM_SERVER_HANDLER_H
#define NETCOM_SERVER_HANDLER_H

#include <cstdint>
#include <string>
#include <vector>

#include "../../core/include/Definitions.h"
#include "../../message/include/Envelope.h"

namespace netcom::ServerHandler {

/*
 * Request of a peer of a ROUTER socket.
 */
struct PeerRequest
{
    std::vector<uint8_t> routingId; // routing id of the peer that the response goes back to
    Envelope::Envelope envelope;    // envelope of the request
    std::string userId;             // user id that ZAP gave the peer, no proof without ZAP
};

class ServerHandler
{
public:
    /*
     * Listener of a router server, called in the thread that runs the server or in a worker of a worker pool.
     */
    ServerHandler() = default;
    virtual ~ServerHandler();

    // delete copy constructor and copy assignment operator
    ServerHandler(const ServerHandler &) = delete;
    ServerHandler &operator=(const ServerHandler &) = delete;

    // delete move constructor and move assignment operator
    ServerHandler(ServerHandler &&) = delete;
    ServerHandler &operator=(ServerHandler &&) = delete;

public:
    /*
     * Listen for a request and fill the response with the bytes of the response envelope.
     * DECODED sends the response, an empty response with DECODED means that the handler answers later.
     * Another status sends an error response with it, BUSY tells the client to try again later.
     */
    [[nodiscard]] virtual Definitions::MessageStatusType onReceivedRequest(
        const PeerRequest &peerRequest, std::vector<uint8_t> &response)
        = 0;
};

} // namespace netcom::ServerHandler

#endif // NETCOM_SERVER_HANDLER_H
