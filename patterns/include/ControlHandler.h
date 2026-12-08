#ifndef NETCOM_CONTROL_HANDLER_H
#define NETCOM_CONTROL_HANDLER_H

#include "../../message/include/ControlMessages.h"

namespace netcom::ControlHandler {

class ControlHandler
{
public:
    /*
     * Listener of a control server, called in the thread that owns the server.
     */
    ControlHandler() = default;
    virtual ~ControlHandler();

    // delete copy constructor and copy assignment operator
    ControlHandler(const ControlHandler &) = delete;
    ControlHandler &operator=(const ControlHandler &) = delete;

    // delete move constructor and move assignment operator
    ControlHandler(ControlHandler &&) = delete;
    ControlHandler &operator=(ControlHandler &&) = delete;

public:
    /*
     * Listen for a control request and fill the response, a STOP request stops the program after the response.
     */
    virtual void onReceivedControlRequest(const ControlMessages::ControlRequest &controlRequest,
                                          ControlMessages::ControlResponse &controlResponse)
        = 0;
};

} // namespace netcom::ControlHandler

#endif // NETCOM_CONTROL_HANDLER_H
