#ifndef NETCOM_PIPE_STATS_MONITOR_H
#define NETCOM_PIPE_STATS_MONITOR_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../include/Context.h"
#include "../include/Socket.h"

namespace netcom::PipeStatsMonitor {

constexpr int MONITOR_EVENT_VERSION
    = 2; // version of the monitor events with 64-bit values and two endpoints
constexpr size_t PIPE_STATS_VALUE_COUNT
    = 2; // values of a PIPES_STATS event: queued out, then queued in

/*
 * Event of a version 2 monitor: the event, its values and the endpoints of its connection.
 */
struct MonitorEvent
{
    uint64_t event = 0;           // ZMQ_EVENT_* bit of the event
    std::vector<uint64_t> values; // values of the event, 64 bits each
    std::string localEndpoint; // endpoint of the monitored socket, empty before a connect succeeded
    std::string remoteEndpoint; // endpoint of the peer, empty for an event of a listener
};

/*
 * Pipe statistics of one connection: the messages written minus the reads that the reader last reported.
 * A reader reports every low water mark, so a count can be about half the high water mark above the waiting messages.
 */
struct PipeStats
{
    std::string remoteEndpoint; // endpoint of the peer of the pipe
    uint64_t queuedOut = 0;     // count of the messages from the socket to the connection
    uint64_t queuedIn = 0;      // count of the messages from the connection to the socket
};

/*
 * Read the frames of a version 2 monitor event: event, value count, values, local and remote endpoint.
 * Get false when the frames do not hold such an event.
 */
[[nodiscard]] bool readMonitorEvent(const std::vector<zmq::message_t> &frames,
                                    MonitorEvent &monitorEvent);

class PipeStatsMonitor final
{
public:
    /*
     * Versioned monitor of one socket that asks libzmq for the depth of every pipe (draft API, added in L128).
     * zmq_socket_monitor_versioned starts version 2 on inproc://<name>.pipes with a PAIR that the owner reads.
     * The mask is ZMQ_EVENT_ALL_V1 | ZMQ_EVENT_PIPES_STATS, written out, because ZMQ_EVENT_ALL_V2 lacks parentheses.
     * A request makes every pipe send its counts as a command to the socket, which handles commands only when used.
     * So the owner touches the socket (ZMQ_EVENTS) before it reads the events of a request.
     * The calling thread owns the socket and the monitor, the socket outlives the monitor.
     */
    explicit PipeStatsMonitor(Context::Context &context, std::string_view name);
    ~PipeStatsMonitor();

    // delete copy constructor and copy assignment operator
    PipeStatsMonitor(const PipeStatsMonitor &) = delete;
    PipeStatsMonitor &operator=(const PipeStatsMonitor &) = delete;

    // delete move constructor and move assignment operator
    PipeStatsMonitor(PipeStatsMonitor &&) = delete;
    PipeStatsMonitor &operator=(PipeStatsMonitor &&) = delete;

public:
    /*
     * Start the versioned monitor of an open socket and connect the PAIR, an open monitor stops first.
     * Get false when the socket is not open in this thread or libzmq refuses the monitor.
     */
    [[nodiscard]] bool open(Socket::Socket &socket);

    /*
     * Ask every pipe of the socket for its counts, the answers arrive as PIPES_STATS events.
     * Get false when the socket has no pipe yet (EAGAIN) or the monitor is not open.
     * NOTE: libzmq 4.3.5 asks a pipe that is ending too, although the other end of it may be freed already.
     * After a DISCONNECTED event the caller must not ask before the socket dropped the pipe of the connection.
     */
    [[nodiscard]] bool requestPipeStats();

    /*
     * Let the socket handle its pending commands, so the answers of a request reach the monitor.
     */
    void touchSocket();

    /*
     * Read the next event without waiting, get false when none waits.
     */
    [[nodiscard]] bool readEvent(MonitorEvent &monitorEvent);

    /*
     * Stop the monitor of the socket and close the PAIR.
     */
    void close();

public:
    /*
     * Get whether the monitor runs.
     */
    [[nodiscard]] bool getOpened() const;

    /*
     * Get the number of requests that found no pipe.
     */
    [[nodiscard]] uint64_t getEmptyRequestCount() const;

private:
    const std::string endpoint;      // inproc endpoint of the events
    Socket::Socket eventSocket;      // PAIR socket that receives the events
    void *monitoredHandle;           // handle of the monitored socket, null for none
    Socket::Socket *monitoredSocket; // monitored socket, which outlives the monitor
    uint64_t emptyRequestCount;      // requests that found no pipe
};

} // namespace netcom::PipeStatsMonitor

#endif // NETCOM_PIPE_STATS_MONITOR_H
