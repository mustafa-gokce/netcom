#include "../include/WorkerQueueProbe.h"

#include <algorithm>
#include <iterator>
#include <utility>

#include <zmq.h>

#include "../include/JobqSettings.h"

namespace netcom::WorkerQueueProbe {

namespace {

/*
 * Get the statistic name of a pipe: its prefix and the endpoint of the peer without the transport.
 */
[[nodiscard]] std::string getPipeName(const std::string &remoteEndpoint)
{
    // tcp://127.0.0.1:41234 becomes 127.0.0.1:41234
    static constexpr std::string_view separator = "://";
    const size_t start = remoteEndpoint.find(separator);
    return std::string(QueueProbeHandler::PIPE_STATISTIC_PREFIX)
           + (start == std::string::npos ? remoteEndpoint
                                         : remoteEndpoint.substr(start + separator.size()));
}

} // namespace

WorkerQueueProbe::WorkerQueueProbe(Context::Context &context, const std::string_view name)
    : pipeStatsMonitor(context, name)
    , workerHandle(nullptr)
    , lastRequestTime(std::chrono::milliseconds::zero())
{}

WorkerQueueProbe::~WorkerQueueProbe()
{
    // stop the monitor while the socket still exists
    this->onWorkerSocketClosed();
}

bool WorkerQueueProbe::onWorkerSocketOpened(Socket::Socket &workerSocket)
{
    // the peer state needs the handle, the depth needs the monitor
    this->workerHandle = workerSocket.getHandle();
    return this->workerHandle != nullptr && this->pipeStatsMonitor.open(workerSocket);
}

void WorkerQueueProbe::onWorkerSocketClosed()
{
    // forget the socket and its pipes
    this->pipeStatsMonitor.close();
    this->workerHandle = nullptr;
    this->pipeStats.clear();
    this->answeredPipes.clear();
}

void WorkerQueueProbe::onQueueDepth(const std::string &workerName, const size_t queued)
{
    // the worker is current until the next rows
    this->workerQueues[workerName].inFlightCount = queued;
    this->reportedWorkers.insert(workerName);
}

bool WorkerQueueProbe::getWorkerWritable(const std::string &workerName,
                                         const std::vector<uint8_t> &routingId)
{
    // a socket that is closed takes nothing anyway, the send reports it
    if (this->workerHandle == nullptr) {
        return true;
    }

    // ZMQ_POLLOUT while the pipe of the routing id takes one more message, -1 for an unknown one
    const int peerState = zmq_socket_get_peer_state(this->workerHandle,
                                                    routingId.data(),
                                                    routingId.size());
    if (peerState == -1) {
        return true;
    }
    WorkerQueue &workerQueue = this->workerQueues[workerName];
    workerQueue.writable = (peerState & ZMQ_POLLOUT) != 0;
    if (!workerQueue.writable) {
        ++workerQueue.skippedCount;
    }
    return workerQueue.writable;
}

void WorkerQueueProbe::maintain(const std::chrono::milliseconds currentTime)
{
    // the monitor must run
    if (!this->pipeStatsMonitor.getOpened()) {
        return;
    }

    // the answers of the last request reach the monitor once the socket handled its commands
    this->pipeStatsMonitor.touchSocket();
    PipeStatsMonitor::MonitorEvent monitorEvent;
    while (this->pipeStatsMonitor.readEvent(monitorEvent)) {
        if (monitorEvent.event == ZMQ_EVENT_PIPES_STATS
            && monitorEvent.values.size() == PipeStatsMonitor::PIPE_STATS_VALUE_COUNT) {
            PipeStatsMonitor::PipeStats &pipe = this->pipeStats[monitorEvent.remoteEndpoint];
            pipe.remoteEndpoint = monitorEvent.remoteEndpoint;
            pipe.queuedOut = monitorEvent.values.at(0);
            pipe.queuedIn = monitorEvent.values.at(1);
            this->answeredPipes.insert(monitorEvent.remoteEndpoint);
        } else if (monitorEvent.event == ZMQ_EVENT_DISCONNECTED) {
            this->pipeStats.erase(monitorEvent.remoteEndpoint);
            this->lastRequestTime = currentTime;
        }
    }

    /*
     * A request in libzmq 4.3.5 also writes to a pipe that is ending, whose other end may be freed already.
     * DISCONNECTED comes before the end of the pipe, so the next request waits one period after the last one.
     * NOTE: The socket is not used between the read of the events and the request, so no pipe can start to end between.
     */
    if (currentTime - this->lastRequestTime < JobqSettings::QUEUE_PROBE_PERIOD_MSEC) {
        return;
    }
    this->lastRequestTime = currentTime;

    // a pipe that did not answer the last request is gone, an answer can come behind the end of its connection
    for (std::map<std::string, PipeStatsMonitor::PipeStats>::iterator iterator = this->pipeStats
                                                                                     .begin();
         iterator != this->pipeStats.end();) {
        iterator = this->answeredPipes.count(iterator->first) == 0 ? this->pipeStats.erase(iterator)
                                                                   : std::next(iterator);
    }
    this->answeredPipes.clear();

    // ask every pipe, a socket without pipes answers nothing
    [[maybe_unused]] const bool requested = this->pipeStatsMonitor.requestPipeStats();
}

std::vector<ControlMessages::ControlStatistic> WorkerQueueProbe::takeQueueStatistics()
{
    // workers that were not reported left the broker
    for (std::map<std::string, WorkerQueue>::iterator iterator = this->workerQueues.begin();
         iterator != this->workerQueues.end();) {
        iterator = this->reportedWorkers.count(iterator->first) == 0
                       ? this->workerQueues.erase(iterator)
                       : std::next(iterator);
    }
    this->reportedWorkers.clear();

    // three rows per worker, two per pipe
    std::vector<ControlMessages::ControlStatistic> controlStatistics;
    std::for_each(
        this->workerQueues.cbegin(),
        this->workerQueues.cend(),
        [&controlStatistics](const std::pair<const std::string, WorkerQueue> &workerQueue) {
            const std::string name = std::string(netcom::QueueProbeHandler::QUEUE_STATISTIC_PREFIX)
                                     + workerQueue.first;
            controlStatistics.push_back({name + ".inflight", workerQueue.second.inFlightCount});
            controlStatistics.push_back(
                {name + ".writable", static_cast<uint64_t>(workerQueue.second.writable)});
            controlStatistics.push_back({name + ".skipped", workerQueue.second.skippedCount});
        });
    std::for_each(this->pipeStats.cbegin(),
                  this->pipeStats.cend(),
                  [&controlStatistics](
                      const std::pair<const std::string, PipeStatsMonitor::PipeStats> &pipe) {
                      const std::string name = getPipeName(pipe.first);
                      controlStatistics.push_back({name + ".out", pipe.second.queuedOut});
                      controlStatistics.push_back({name + ".in", pipe.second.queuedIn});
                  });
    return controlStatistics;
}

const std::map<std::string, PipeStatsMonitor::PipeStats> &WorkerQueueProbe::getPipeStats() const
{
    // expose the pipes
    return this->pipeStats;
}

const std::map<std::string, WorkerQueue> &WorkerQueueProbe::getWorkerQueues() const
{
    // expose the workers
    return this->workerQueues;
}

} // namespace netcom::WorkerQueueProbe

namespace netcom::QueueProbeHandler {

bool getQueueProbeAvailable()
{
    // the draft API build has the probe
    return true;
}

std::unique_ptr<QueueProbeHandler> createQueueProbe(Context::Context &context,
                                                    const std::string_view name)
{
    // the probe of the draft API
    return std::unique_ptr<QueueProbeHandler>(new WorkerQueueProbe::WorkerQueueProbe(context, name));
}

} // namespace netcom::QueueProbeHandler
