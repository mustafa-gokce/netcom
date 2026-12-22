#ifndef NETCOM_WORKER_QUEUE_PROBE_H
#define NETCOM_WORKER_QUEUE_PROBE_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "../../../transport/include/Context.h"
#include "../../../transport/include/PipeStatsMonitor.h"
#include "../../../transport/include/Socket.h"
#include "../include/QueueProbeHandler.h"

namespace netcom::WorkerQueueProbe {

/*
 * Queue state of one worker as the probe sees it.
 */
struct WorkerQueue
{
    uint64_t inFlightCount = 0; // jobs that the worker holds, from the broker
    bool writable = true;       // the last peer state had ZMQ_POLLOUT
    uint64_t skippedCount = 0;  // times the worker was passed over because its pipe was full
};

class WorkerQueueProbe final : public QueueProbeHandler::QueueProbeHandler
{
public:
    /*
     * Probe of the worker queues of a broker on the draft API of libzmq (added in L128).
     * zmq_socket_get_peer_state tells per routing id whether the pipe of a worker takes one more message.
     * A PipeStatsMonitor asks every pipe for its depth; a pipe is named by the endpoint of its peer.
     * libzmq names a peer of a ROUTER by its routing id or by its endpoint, never by both, so the rows differ.
     * A request of libzmq 4.3.5 for the depths uses freed memory when a pipe is just ending, see maintain.
     * The probe avoids it for TCP workers that end with all their messages read, the case of a broker that keeps up.
     * A peer on inproc reports no end, and a pipe with unread messages ends later than its connection.
     * So the probe is a tool for trusted workers, not an option of a broker that strangers can reach.
     */
    explicit WorkerQueueProbe(Context::Context &context, std::string_view name);
    ~WorkerQueueProbe() final;

    // delete copy constructor and copy assignment operator
    WorkerQueueProbe(const WorkerQueueProbe &) = delete;
    WorkerQueueProbe &operator=(const WorkerQueueProbe &) = delete;

    // delete move constructor and move assignment operator
    WorkerQueueProbe(WorkerQueueProbe &&) = delete;
    WorkerQueueProbe &operator=(WorkerQueueProbe &&) = delete;

public:
    /*
     * Open the versioned monitor on the worker socket.
     */
    [[nodiscard]] bool onWorkerSocketOpened(Socket::Socket &workerSocket) final;

    /*
     * Close the monitor and forget the pipes.
     */
    void onWorkerSocketClosed() final;

    /*
     * Keep the jobs in flight of a worker.
     */
    void onQueueDepth(const std::string &workerName, size_t queued) final;

    /*
     * Read the peer state of a worker, a worker without POLLOUT is counted as passed over.
     * An unknown routing id counts as writable, the send itself reports it then.
     */
    [[nodiscard]] bool getWorkerWritable(const std::string &workerName,
                                         const std::vector<uint8_t> &routingId) final;

    /*
     * Read the events of the monitor, then ask for the pipe depths at the probe period.
     * A request waits one period after a disconnect, by then the pipe of the connection is gone.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

    /*
     * Take the rows: in flight, writable and skipped of every reported worker, queued out and in of every pipe.
     */
    [[nodiscard]] std::vector<ControlMessages::ControlStatistic> takeQueueStatistics() final;

public:
    /*
     * Get the pipes by the endpoint of their peer.
     */
    [[nodiscard]] const std::map<std::string, PipeStatsMonitor::PipeStats> &getPipeStats() const;

    /*
     * Get the queue state of the workers by name.
     */
    [[nodiscard]] const std::map<std::string, WorkerQueue> &getWorkerQueues() const;

private:
    PipeStatsMonitor::PipeStatsMonitor pipeStatsMonitor; // versioned monitor of the worker socket
    void *workerHandle; // handle of the worker socket, null when closed
    std::map<std::string, PipeStatsMonitor::PipeStats> pipeStats; // pipes by the endpoint of their peer
    std::set<std::string> answeredPipes;             // pipes that answered since the last request
    std::map<std::string, WorkerQueue> workerQueues; // queue state of the workers by name
    std::set<std::string> reportedWorkers;           // workers reported since the last rows
    std::chrono::milliseconds lastRequestTime;       // steady time of the last request
};

} // namespace netcom::WorkerQueueProbe

#endif // NETCOM_WORKER_QUEUE_PROBE_H
