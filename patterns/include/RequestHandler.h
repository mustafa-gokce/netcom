#ifndef NETCOM_REQUEST_HANDLER_H
#define NETCOM_REQUEST_HANDLER_H

#include <cstdint>
#include <vector>

#include "../../core/include/RetryReport.h"

namespace netcom::RequestHandler {

class RequestHandler
{
public:
    /*
     * Listener of a request client, called in the thread that owns the client.
     */
    RequestHandler() = default;
    virtual ~RequestHandler();

    // delete copy constructor and copy assignment operator
    RequestHandler(const RequestHandler &) = delete;
    RequestHandler &operator=(const RequestHandler &) = delete;

    // delete move constructor and move assignment operator
    RequestHandler(RequestHandler &&) = delete;
    RequestHandler &operator=(RequestHandler &&) = delete;

public:
    /*
     * Listen for the response to a request, the message type tells an error response from an answer.
     */
    virtual void onReceivedResponse(uint64_t requestId,
                                    uint16_t messageType,
                                    const std::vector<uint8_t> &body)
        = 0;

    /*
     * Listen for the report of a request that ended without a response.
     */
    virtual void onReceivedRetryReport(const RetryReport::RetryReport &retryReport) = 0;
};

} // namespace netcom::RequestHandler

#endif // NETCOM_REQUEST_HANDLER_H
