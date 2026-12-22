#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>
#include <zmq.hpp>

#include "../apps/jobq/include/JobqSettings.h"
#include "../apps/jobq/include/QueueProbeHandler.h"
#include "../apps/jobq/include/WorkerQueueProbe.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestWorkerQueueProbe
{
public:
    /*
     * Worker queue probe test fixture: a worker ROUTER like the one of the broker and a probe on it.
     * The ROUTER queues two messages per peer and refuses an unknown routing id, as the broker does.
     */
    TestWorkerQueueProbe()
        : context()
        , router(context, Definitions::SocketType::ROUTER, "queue-probe-router")
        , workerQueueProbe(context,
                           TestSupport::getUniqueInprocEndpoint("queue-probe")
                               .substr(std::string_view("inproc://").size()))
        , routingId({'W', '1'})
    {
        // a small high water mark makes a full pipe after a few messages
        SocketOptions::SocketOptions socketOptions;
        socketOptions.sendHighWaterMark = 2;
        socketOptions.routerMandatory = true;
        REQUIRE(this->router.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    }

    ~TestWorkerQueueProbe() = default;

    /*
     * Connect a DEALER with a routing id that announces itself once and then reads nothing.
     */
    [[nodiscard]] zmq::socket_t connectWorker(const std::string &workerRoutingId = "W1")
    {
        // the DEALER queues one message
        zmq::socket_t dealer(this->context.getContext(), zmq::socket_type::dealer);
        dealer.set(zmq::sockopt::linger, 0);
        dealer.set(zmq::sockopt::rcvhwm, 1);
        dealer.set(zmq::sockopt::routing_id, workerRoutingId);
        dealer.connect(this->router.getLastEndpoint());
        REQUIRE(dealer.send(zmq::str_buffer("ready"), zmq::send_flags::none).has_value());
        std::vector<zmq::message_t> frames;
        REQUIRE(TestSupport::waitFor([this, &frames]() {
            return this->router.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        }));
        return dealer;
    }

    /*
     * Send one job to W1 without waiting, true when the ROUTER took it.
     */
    [[nodiscard]] bool sendJob()
    {
        // routing id and body
        std::vector<zmq::message_t> frames;
        frames.emplace_back(this->routingId.data(), this->routingId.size());
        frames.emplace_back(std::string("job"));
        return this->router.send(frames, true) == Definitions::SocketStatusType::SENT;
    }

    /*
     * Get the value of a statistic row, -1 when the row is missing.
     */
    [[nodiscard]] static int64_t getRow(
        const std::vector<ControlMessages::ControlStatistic> &controlStatistics,
        const std::string &name)
    {
        // the first row of the name
        const std::vector<ControlMessages::ControlStatistic>::const_iterator row
            = std::find_if(controlStatistics.cbegin(),
                           controlStatistics.cend(),
                           [&name](const ControlMessages::ControlStatistic &controlStatistic) {
                               return controlStatistic.name == name;
                           });
        if (row == controlStatistics.cend()) {
            return -1;
        }
        return static_cast<int64_t>(row->value);
    }

protected:
    Context::Context context;                            // context of the sockets
    Socket::Socket router;                               // worker ROUTER of the broker
    WorkerQueueProbe::WorkerQueueProbe workerQueueProbe; // probe under test
    const std::vector<uint8_t> routingId;                // routing id of the worker
};

TEST_CASE_METHOD(TestWorkerQueueProbe,
                 "Queue probe exists in the draft API build",
                 "[WorkerQueueProbe][createQueueProbe]")
{
    // the factory of the build gives a probe
    REQUIRE(QueueProbeHandler::getQueueProbeAvailable());
    REQUIRE_FALSE(QueueProbeHandler::createQueueProbe(context, "queue-probe-factory") == nullptr);
}

TEST_CASE_METHOD(TestWorkerQueueProbe,
                 "Peer state skips a worker whose pipe is full",
                 "[WorkerQueueProbe][getWorkerWritable]")
{
    // a worker with room takes jobs until its pipe and its queue are full
    REQUIRE(router.bind(TestSupport::getUniqueInprocEndpoint("queue-probe-peer"))
            == Definitions::SocketStatusType::BOUND);
    REQUIRE(workerQueueProbe.onWorkerSocketOpened(router));
    zmq::socket_t dealer = connectWorker();
    size_t sentCount = 0;
    while (workerQueueProbe.getWorkerWritable("w1", routingId) && sentCount < 10) {
        REQUIRE(sendJob());
        ++sentCount;
    }
    REQUIRE(sentCount == static_cast<size_t>(3));
    REQUIRE(workerQueueProbe.getWorkerQueues().at("w1").skippedCount == static_cast<uint64_t>(1));

    // an unknown routing id is left to the send
    REQUIRE(workerQueueProbe.getWorkerWritable("w2", std::vector<uint8_t>({'W', '2'})));

    // the rows name the worker that the broker reported, the others are left out
    workerQueueProbe.onQueueDepth("w1", 3);
    const std::vector<ControlMessages::ControlStatistic> controlStatistics
        = workerQueueProbe.takeQueueStatistics();
    REQUIRE(getRow(controlStatistics, "queue.w1.inflight") == 3);
    REQUIRE(getRow(controlStatistics, "queue.w1.writable") == 0);
    REQUIRE(getRow(controlStatistics, "queue.w1.skipped") == 1);
    REQUIRE(getRow(controlStatistics, "queue.w2.inflight") == -1);
    REQUIRE(workerQueueProbe.takeQueueStatistics().empty());
}

TEST_CASE_METHOD(TestWorkerQueueProbe,
                 "Pipe rows give the depth of every connection",
                 "[WorkerQueueProbe][maintain]")
{
    // a worker over TCP that reads nothing
    REQUIRE(router.bind(TestSupport::getWildcardEndpoint()) == Definitions::SocketStatusType::BOUND);
    REQUIRE(workerQueueProbe.onWorkerSocketOpened(router));
    zmq::socket_t dealer = connectWorker();
    REQUIRE(sendJob());

    // the probe asks at its period and reads the answers
    std::chrono::milliseconds currentTime = 1000ms;
    REQUIRE(TestSupport::waitFor([this, &currentTime]() {
        currentTime += 1000ms;
        workerQueueProbe.maintain(currentTime);
        return !workerQueueProbe.getPipeStats().empty();
    }));
    const std::string remoteEndpoint = workerQueueProbe.getPipeStats().cbegin()->first;
    REQUIRE(remoteEndpoint.rfind("tcp://127.0.0.1:", 0) == static_cast<size_t>(0));
    const std::vector<ControlMessages::ControlStatistic> controlStatistics
        = workerQueueProbe.takeQueueStatistics();
    const std::string pipeName = "pipe." + remoteEndpoint.substr(std::string_view("tcp://").size());
    REQUIRE(getRow(controlStatistics, pipeName + ".out") >= 0);
    REQUIRE(getRow(controlStatistics, pipeName + ".in") >= 0);

    // a worker that left keeps no row, also when its last answer came behind the end of its connection
    dealer.close();
    REQUIRE(TestSupport::waitFor([this, &currentTime]() {
        currentTime += 1ms;
        workerQueueProbe.maintain(currentTime);
        return workerQueueProbe.getPipeStats().empty();
    }));

    // the end of the socket forgets the pipes
    workerQueueProbe.onWorkerSocketClosed();
    REQUIRE(workerQueueProbe.getPipeStats().empty());
    REQUIRE(workerQueueProbe.getWorkerWritable("w1", routingId));
}

TEST_CASE_METHOD(TestWorkerQueueProbe,
                 "Probe outlives workers that connect and leave between its requests",
                 "[WorkerQueueProbe][testLeavingWorkers]")
{
    // the clock of the host, the waits are for the I/O thread
    const HostClock::HostClock hostClock;
    REQUIRE(router.bind(TestSupport::getWildcardEndpoint()) == Definitions::SocketStatusType::BOUND);
    REQUIRE(workerQueueProbe.onWorkerSocketOpened(router));

    /*
     * A worker leaves while the probe rests, then the broker reads its socket, which acknowledges the end of the pipe.
     * The I/O thread frees its side of the pipe then, and the next maintain must not ask that pipe.
     * NOTE: A request here uses the freed side, which the sanitizers report.
     */
    static constexpr size_t workerCount = 10;
    for (size_t index = 0; index < workerCount; ++index) {
        zmq::socket_t dealer = connectWorker("W" + std::to_string(index));
        workerQueueProbe.maintain(hostClock.getTime());
        dealer.close();
        std::this_thread::sleep_for(JobqSettings::QUEUE_PROBE_PERIOD_MSEC);
        std::vector<zmq::message_t> frames;
        REQUIRE(router.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
        std::this_thread::sleep_for(10ms);
        workerQueueProbe.maintain(hostClock.getTime());
    }

    // the probe goes on with the next worker, the rows of the others are gone
    zmq::socket_t dealer = connectWorker("last");
    REQUIRE(TestSupport::waitFor([this, &hostClock]() {
        workerQueueProbe.maintain(hostClock.getTime());
        return workerQueueProbe.getPipeStats().size() == static_cast<size_t>(1);
    }));
}
