#ifndef NETCOM_REACTOR_HANDLER_H
#define NETCOM_REACTOR_HANDLER_H

#include <chrono>
#include <cstddef>
#include <vector>

#include <zmq.hpp>

namespace netcom::ReactorHandler {

class ReactorHandler
{
public:
    /*
     * Listener of a reactor, called in the thread that runs the reactor.
     */
    ReactorHandler() = default;
    virtual ~ReactorHandler();

    // delete copy constructor and copy assignment operator
    ReactorHandler(const ReactorHandler &) = delete;
    ReactorHandler &operator=(const ReactorHandler &) = delete;

    // delete move constructor and move assignment operator
    ReactorHandler(ReactorHandler &&) = delete;
    ReactorHandler &operator=(ReactorHandler &&) = delete;

public:
    /*
     * Listen for a message that a socket of the reactor received, the frames may be taken over.
     * The socket index is the one that addSocket returned.
     * A REP socket that dropped a request above the maximum frame count hands it over without frames.
     * Its owner then sends the reply that the REP needs before its next receive.
     */
    virtual void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) = 0;

    /*
     * Check the timers against the current time, called after every poll of the reactor that did not terminate.
     */
    virtual void maintain(std::chrono::milliseconds currentTime) = 0;
};

} // namespace netcom::ReactorHandler

#endif // NETCOM_REACTOR_HANDLER_H
