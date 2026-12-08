#ifndef NETCOM_CONTROL_SERVER_H
#define NETCOM_CONTROL_SERVER_H

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../core/include/Clock.h"
#include "../../core/include/Definitions.h"
#include "../../message/include/Envelope.h"
#include "../../transport/include/Context.h"
#include "../../transport/include/Socket.h"
#include "../include/ControlHandler.h"

namespace netcom::ControlServer {

class ControlServer final
{
public:
    /*
     * REP on the control endpoint of a program that answers STATUS, STATISTICS and STOP.
     * Scripts stop programs through it, because on Windows no other process can send SIGTERM.
     * A request that is no control request gets an error response, so the REP never waits for a reply of its own.
     * The owner adds the socket to its reactor and hands its messages to the server.
     */
    explicit ControlServer(Context::Context &context,
                           const Clock::Clock &clock,
                           ControlHandler::ControlHandler &controlHandler,
                           std::string_view name);
    ~ControlServer();

    // delete copy constructor and copy assignment operator
    ControlServer(const ControlServer &) = delete;
    ControlServer &operator=(const ControlServer &) = delete;

    // delete move constructor and move assignment operator
    ControlServer(ControlServer &&) = delete;
    ControlServer &operator=(ControlServer &&) = delete;

public:
    /*
     * Open the socket in the calling thread and bind it to the control endpoint.
     */
    [[nodiscard]] Definitions::SocketStatusType open(const std::string &endpoint);

    /*
     * Decode a control request, ask the handler and send the response.
     */
    [[nodiscard]] Definitions::MessageStatusType onReceivedMessage(
        std::vector<zmq::message_t> &frames);

    /*
     * Close the socket.
     */
    void close();

public:
    /*
     * Get the socket that the reactor of the owner watches.
     */
    [[nodiscard]] Socket::Socket &getSocket();

    /*
     * Get the bound endpoint with the port of the system.
     */
    [[nodiscard]] std::string getEndpoint() const;

    /*
     * Get the number of answered control requests.
     */
    [[nodiscard]] uint64_t getRequestCount() const;

private:
    /*
     * Send an envelope as the one reply of the request.
     * Get the result of the send, a failure is a warning because the peer is gone or the context ends.
     */
    [[nodiscard]] Definitions::SocketStatusType sendReply(const Envelope::Envelope &envelope);

    /*
     * Send an error response for a refused request and get the reason of the refusal.
     */
    [[nodiscard]] Definitions::MessageStatusType sendErrorResponse(
        Definitions::MessageStatusType refusedMessageStatusType, uint64_t requestId);

private:
    const Clock::Clock &clock;                      // reference for clock
    ControlHandler::ControlHandler &controlHandler; // reference for control handler
    Socket::Socket socket;                          // REP socket of the control endpoint
    uint64_t requestCount;                          // answered control requests
};

} // namespace netcom::ControlServer

#endif // NETCOM_CONTROL_SERVER_H
