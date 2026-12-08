#ifndef NETCOM_REQUEST_CLIENT_H
#define NETCOM_REQUEST_CLIENT_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../core/include/Clock.h"
#include "../../core/include/Definitions.h"
#include "../../core/include/RetryPolicy.h"
#include "../../transport/include/Context.h"
#include "../../transport/include/Socket.h"
#include "../../transport/include/SocketOptions.h"
#include "../include/RequestHandler.h"

namespace netcom::RequestClient {

/*
 * Request that waits for its response.
 */
struct PendingRequest
{
    std::vector<uint8_t> envelopeBytes; // envelope that is sent again with the same request id
    std::chrono::milliseconds deadline
        = std::chrono::milliseconds::zero(); // steady time of the timeout or of the next send
    std::chrono::milliseconds firstAttemptTime
        = std::chrono::milliseconds::zero(); // time of the first send
    std::chrono::milliseconds lastAttemptTime
        = std::chrono::milliseconds::zero(); // time of the last send
    uint32_t attemptCount = 0;               // sends of the request
    bool backingOff = false;                 // request timed out and waits for the next send
    std::vector<std::string> endpoints;      // endpoints that the request was sent to
};

class RequestClient final
{
public:
    /*
     * DEALER client that keeps up to the maximum pending requests of Settings in flight, each with a deadline.
     * A retry keeps the request id, so a server can recognise the repeat, the handler gets one response at most.
     * After a timeout the socket is closed and opened again on the next endpoint of the list.
     * A request whose retries are exhausted ends with a retry report, never in silence.
     * The owner adds the socket to its reactor and hands its messages and timers to the client.
     */
    explicit RequestClient(Context::Context &context,
                           const Clock::Clock &clock,
                           RequestHandler::RequestHandler &requestHandler,
                           std::string_view name,
                           const std::vector<std::string> &endpoints,
                           uint32_t seed);
    ~RequestClient();

    // delete copy constructor and copy assignment operator
    RequestClient(const RequestClient &) = delete;
    RequestClient &operator=(const RequestClient &) = delete;

    // delete move constructor and move assignment operator
    RequestClient(RequestClient &&) = delete;
    RequestClient &operator=(RequestClient &&) = delete;

public:
    /*
     * Open the socket in the calling thread and connect it to the first endpoint.
     * The linger of the options is set to zero, because what the old socket holds is of no use after a close.
     * Get CONNECTED, or the status of the step that failed.
     */
    [[nodiscard]] Definitions::SocketStatusType open(
        const SocketOptions::SocketOptions &socketOptions = SocketOptions::SocketOptions());

    /*
     * Send a request with a new request id and get it back in the request id.
     * Get UNKNOWN when the request is in flight, its outcome comes to the handler.
     * Get REJECTED when the client is closed, the pending requests are full or the socket refused the request.
     * A rejected request is forgotten and keeps no request id.
     */
    [[nodiscard]] Definitions::RequestStatusType sendRequest(uint16_t messageType,
                                                             const std::vector<uint8_t> &body,
                                                             uint64_t &requestId);

    /*
     * Forget a pending request without a report, a later response to it is dropped.
     */
    [[nodiscard]] bool cancelRequest(uint64_t requestId);

    /*
     * Decode a response of the socket and notify the handler, a response without a pending request is dropped.
     */
    [[nodiscard]] Definitions::MessageStatusType onReceivedMessage(
        std::vector<zmq::message_t> &frames);

    /*
     * Reopen the socket after a timeout, send the requests again and report the exhausted ones.
     * A timed out request waits for the delay of the retry policy, the others in flight go out at once.
     * A request whose last attempt was lost with the old socket is exhausted then and there.
     */
    void maintain(std::chrono::milliseconds currentTime);

    /*
     * Close the socket and report every pending request as CANCELLED.
     */
    void close();

public:
    /*
     * Get the socket that the reactor of the owner watches.
     */
    [[nodiscard]] Socket::Socket &getSocket();

    /*
     * Get the endpoint that the socket is connected to.
     */
    [[nodiscard]] std::string getEndpoint() const;

    /*
     * Get the number of requests in flight.
     */
    [[nodiscard]] size_t getPendingCount() const;

    /*
     * Get the number of times the socket was opened again after a timeout.
     */
    [[nodiscard]] uint64_t getReopenCount() const;

private:
    /*
     * Close the socket and open it again on the next endpoint of the list.
     */
    [[nodiscard]] Definitions::SocketStatusType reopen();

    /*
     * Open the socket in the calling thread and connect it to the endpoint of the current index.
     * A socket whose connect fails is closed again.
     */
    [[nodiscard]] Definitions::SocketStatusType connectSocket();

    /*
     * Send the envelope of a pending request to the current endpoint and start its deadline.
     * The attempt counts also when the send fails, so a request in flight whose sends keep failing ends in a report.
     */
    [[nodiscard]] bool sendPendingRequest(uint64_t requestId, PendingRequest &pendingRequest);

private:
    const Clock::Clock &clock;                          // reference for clock
    RequestHandler::RequestHandler &requestHandler;     // reference for request handler
    const std::vector<std::string> endpoints;           // server endpoints in failover order
    RetryPolicy::RetryPolicy retryPolicy;               // delays between the attempts
    Socket::Socket socket;                              // DEALER socket of the requests
    SocketOptions::SocketOptions socketOptions;         // options of every reopen
    std::map<uint64_t, PendingRequest> pendingRequests; // requests by request id
    size_t endpointIndex;                               // endpoint of the socket
    uint64_t nextRequestId;                             // request id of the next request
    uint64_t reopenCount;                               // reopens after a timeout
};

} // namespace netcom::RequestClient

#endif // NETCOM_REQUEST_CLIENT_H
