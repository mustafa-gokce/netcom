#ifndef NETCOM_QUEUE_PROBE_HANDLER_H
#define NETCOM_QUEUE_PROBE_HANDLER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "../../../message/include/ControlMessages.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Socket.h"

namespace netcom::QueueProbeHandler {

constexpr std::string_view QUEUE_STATISTIC_PREFIX
    = "queue."; // start of the statistic of a worker of the probe
constexpr std::string_view PIPE_STATISTIC_PREFIX
    = "pipe."; // start of the statistic of a pipe of the probe

class QueueProbeHandler
{
public:
    /*
     * Hook of a broker that watches the queues of its workers (added in L128), no hook changes nothing.
     * The broker calls it in its own thread and asks it before every job that it sends to a worker.
     * The broker tells it the jobs in flight of every worker and adds its rows to the statistics.
     */
    QueueProbeHandler() = default;
    virtual ~QueueProbeHandler();

    // delete copy constructor and copy assignment operator
    QueueProbeHandler(const QueueProbeHandler &) = delete;
    QueueProbeHandler &operator=(const QueueProbeHandler &) = delete;

    // delete move constructor and move assignment operator
    QueueProbeHandler(QueueProbeHandler &&) = delete;
    QueueProbeHandler &operator=(QueueProbeHandler &&) = delete;

public:
    /*
     * Listen for the opened worker socket of the broker, false when the probe can not watch it.
     */
    [[nodiscard]] virtual bool onWorkerSocketOpened(Socket::Socket &workerSocket) = 0;

    /*
     * Listen for the end of the worker socket, before it closes.
     */
    virtual void onWorkerSocketClosed() = 0;

    /*
     * Listen for the jobs that a worker holds, the queue depth that the broker knows.
     */
    virtual void onQueueDepth(const std::string &workerName, size_t queued) = 0;

    /*
     * Get whether a worker takes one more message now, the broker passes it over otherwise.
     */
    [[nodiscard]] virtual bool getWorkerWritable(const std::string &workerName,
                                                 const std::vector<uint8_t> &routingId)
        = 0;

    /*
     * Maintain the probe: ask for the depth of the pipes and read the answers.
     */
    virtual void maintain(std::chrono::milliseconds currentTime) = 0;

    /*
     * Take the rows of the statistics, the workers that were not reported since the last call are left out.
     */
    [[nodiscard]] virtual std::vector<ControlMessages::ControlStatistic> takeQueueStatistics() = 0;
};

/*
 * Get whether this build has a probe, a draft API build has one, a stable build has none.
 */
[[nodiscard]] bool getQueueProbeAvailable();

/*
 * Create the probe of a broker, null in a stable build.
 */
[[nodiscard]] std::unique_ptr<QueueProbeHandler> createQueueProbe(Context::Context &context,
                                                                  std::string_view name);

} // namespace netcom::QueueProbeHandler

#endif // NETCOM_QUEUE_PROBE_HANDLER_H
