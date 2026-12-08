#ifndef NETCOM_CONTROL_CLIENT_H
#define NETCOM_CONTROL_CLIENT_H

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

#include "../../core/include/Clock.h"
#include "../../core/include/Definitions.h"
#include "../../core/include/Settings.h"
#include "../../message/include/ControlMessages.h"
#include "../../transport/include/Context.h"
#include "../../transport/include/Socket.h"

namespace netcom::ControlClient {

class ControlClient final
{
public:
    /*
     * DEALER client of a control server, used by netcom_cli control and the end-to-end scripts.
     * It sends the empty delimiter frame that a REP expects before the envelope.
     * It belongs to the thread that opened it, like its socket, and another thread gets UNKNOWN.
     */
    explicit ControlClient(Context::Context &context,
                           const Clock::Clock &clock,
                           std::string_view name);
    ~ControlClient();

    // delete copy constructor and copy assignment operator
    ControlClient(const ControlClient &) = delete;
    ControlClient &operator=(const ControlClient &) = delete;

    // delete move constructor and move assignment operator
    ControlClient(ControlClient &&) = delete;
    ControlClient &operator=(ControlClient &&) = delete;

public:
    /*
     * Open the socket in the calling thread and connect it to the control endpoint.
     */
    [[nodiscard]] Definitions::SocketStatusType open(const std::string &endpoint);

    /*
     * Send a control request and wait up to the timeout for its response.
     * Get ANSWERED with the response, TIMED_OUT without one, REJECTED for an error or a bad body, UNKNOWN if unsent.
     */
    [[nodiscard]] Definitions::RequestStatusType sendControlRequest(
        ControlMessages::ControlCommandType controlCommandType,
        ControlMessages::ControlResponse &controlResponse,
        std::chrono::milliseconds timeout = Settings::REQUEST_TIMEOUT_MSEC);

    /*
     * Close the socket.
     */
    void close();

public:
    /*
     * Get the endpoint that the socket is connected to.
     */
    [[nodiscard]] std::string getEndpoint() const;

private:
    /*
     * Wait up to the deadline for the response of a request, stale responses of earlier requests are dropped.
     * Get ANSWERED with the response, TIMED_OUT without one or REJECTED for an error response or an unreadable body.
     */
    [[nodiscard]] Definitions::RequestStatusType receiveControlResponse(
        uint64_t requestId,
        std::chrono::milliseconds deadline,
        ControlMessages::ControlResponse &controlResponse);

private:
    const Clock::Clock &clock; // reference for clock
    Socket::Socket socket;     // DEALER socket to the control server
    std::string endpoint;      // connected control endpoint
    uint64_t nextRequestId;    // request id of the next request
};

} // namespace netcom::ControlClient

#endif // NETCOM_CONTROL_CLIENT_H
