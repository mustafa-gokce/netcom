#ifndef NETCOM_MONITOR_HANDLER_H
#define NETCOM_MONITOR_HANDLER_H

#include <cstdint>
#include <string>

#include "../../core/include/Definitions.h"

namespace netcom::MonitorHandler {

/*
 * Event of a monitored socket, decoded from the two frames of zmq_socket_monitor.
 */
struct SocketEvent
{
    Definitions::SocketEventType socketEventType
        = Definitions::SocketEventType::UNKNOWN; // type of the event
    uint32_t value = 0;                          // value of the event, such as an error number
    std::string endpoint;                        // endpoint that the event belongs to
};

class MonitorHandler
{
public:
    /*
     * Listener of a monitor, called in the thread that reads the monitor.
     */
    MonitorHandler() = default;
    virtual ~MonitorHandler();

    // delete copy constructor and copy assignment operator
    MonitorHandler(const MonitorHandler &) = delete;
    MonitorHandler &operator=(const MonitorHandler &) = delete;

    // delete move constructor and move assignment operator
    MonitorHandler(MonitorHandler &&) = delete;
    MonitorHandler &operator=(MonitorHandler &&) = delete;

public:
    /*
     * Listen for an event of the monitored socket.
     */
    virtual void onReceivedSocketEvent(const SocketEvent &socketEvent) = 0;
};

} // namespace netcom::MonitorHandler

#endif // NETCOM_MONITOR_HANDLER_H
