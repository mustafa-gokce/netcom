#ifndef NETCOM_MONITOR_H
#define NETCOM_MONITOR_H

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../include/Context.h"
#include "../include/MonitorHandler.h"
#include "../include/Socket.h"

namespace netcom::Monitor {

/*
 * Read the two frames of a monitor event: a 16-bit event id and a 32-bit value in the first, the endpoint in the second.
 * Get false when the frames do not hold an event.
 */
[[nodiscard]] bool readSocketEvent(const std::vector<zmq::message_t> &frames,
                                   MonitorHandler::SocketEvent &socketEvent);

class Monitor final
{
public:
    /*
     * Monitor of one socket that receives its events on an inproc PAIR in the thread of the socket.
     * Add the socket of the monitor to the reactor of that thread and hand its messages to onReceivedMessage.
     * The endpoint is inproc://<name>.monitor, so the name of a monitor is unique in its context.
     * libzmq sends each event with a blocking send, so the owner keeps reading the PAIR or a full queue stalls the sender.
     */
    explicit Monitor(Context::Context &context,
                     MonitorHandler::MonitorHandler &monitorHandler,
                     std::string_view name);
    ~Monitor();

    // delete copy constructor and copy assignment operator
    Monitor(const Monitor &) = delete;
    Monitor &operator=(const Monitor &) = delete;

    // delete move constructor and move assignment operator
    Monitor(Monitor &&) = delete;
    Monitor &operator=(Monitor &&) = delete;

public:
    /*
     * Start the monitor of an open socket for the events of the mask and connect the PAIR that receives them.
     * The mask holds the bits of SocketEventType, every event by default.
     * The calling thread must own the socket and the monitor.
     * The socket must outlive the monitor, because close asks it whether it is still open with the same handle.
     * Opening an open monitor stops the old one first.
     * libzmq keeps one monitor per socket, a second takes it over, the first gets MONITOR_STOPPED if its mask holds it.
     * Closing the first Monitor afterwards stops the second one too, so a socket has one Monitor at a time.
     * Get false when the socket is not open in this thread, the PAIR can not open or libzmq refuses the monitor.
     * Opening again at once may be refused until libzmq freed the old endpoint, so the caller retries.
     */
    [[nodiscard]] bool open(Socket::Socket &socket, uint16_t eventMask = ZMQ_EVENT_ALL);

    /*
     * Decode a message of the monitor socket and notify the handler about its event.
     * Get false when the message holds no event.
     */
    [[nodiscard]] bool onReceivedMessage(const std::vector<zmq::message_t> &frames);

    /*
     * Stop the monitor of the socket and close the PAIR in the thread that opened them.
     * A monitor that is not open does nothing.
     * A monitored socket that is closed already ended its monitor itself, so the call only closes the PAIR.
     * A socket that noticed a shut down context ended its monitor already, the ordered stop and no warning.
     */
    void close();

public:
    /*
     * Get the PAIR socket that receives the events.
     */
    [[nodiscard]] Socket::Socket &getSocket();

    /*
     * Get the inproc endpoint of the events.
     */
    [[nodiscard]] std::string getEndpoint() const;

    /*
     * Get the number of events that the monitor received.
     */
    [[nodiscard]] uint64_t getSocketEventCounter() const;

private:
    MonitorHandler::MonitorHandler &monitorHandler; // reference for monitor handler
    const std::string endpoint;                     // inproc endpoint of the events
    Socket::Socket eventSocket;                     // PAIR socket that receives the events
    void *monitoredHandle;                          // handle of the monitored socket, null for none
    Socket::Socket *monitoredSocket;                // monitored socket, which outlives the monitor
    uint64_t socketEventCounter;                    // received events
};

} // namespace netcom::Monitor

#endif // NETCOM_MONITOR_H
