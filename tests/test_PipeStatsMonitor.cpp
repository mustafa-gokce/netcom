#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>
#include <zmq.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/PipeStatsMonitor.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestPipeStatsMonitor
{
public:
    /*
     * Pipe statistics monitor test fixture: a ROUTER of the test thread and a DEALER that does not read.
     */
    TestPipeStatsMonitor()
        : context()
        , router(context, Definitions::SocketType::ROUTER, "pipe-stats-router")
        , pipeStatsMonitor(context,
                           TestSupport::getUniqueInprocEndpoint("pipe-stats")
                               .substr(std::string_view("inproc://").size()))
    {
        // the ROUTER binds a free port of the loopback
        REQUIRE(this->router.open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->router.bind(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);
    }

    ~TestPipeStatsMonitor() = default;

    /*
     * Get a frame of a 64-bit value in the byte order of the host.
     */
    [[nodiscard]] static zmq::message_t getValueFrame(const uint64_t value)
    {
        // eight bytes as libzmq writes them
        zmq::message_t frame(sizeof(uint64_t));
        std::memcpy(frame.data(), &value, sizeof(uint64_t));
        return frame;
    }

protected:
    Context::Context context;                            // context of the sockets
    Socket::Socket router;                               // monitored ROUTER
    PipeStatsMonitor::PipeStatsMonitor pipeStatsMonitor; // monitor under test
};

TEST_CASE_METHOD(TestPipeStatsMonitor,
                 "Monitor event frames of version 2 are read",
                 "[PipeStatsMonitor][readMonitorEvent]")
{
    // event, two values, local and remote endpoint
    std::vector<zmq::message_t> frames;
    frames.push_back(getValueFrame(ZMQ_EVENT_PIPES_STATS));
    frames.push_back(getValueFrame(2));
    frames.push_back(getValueFrame(7));
    frames.push_back(getValueFrame(3));
    frames.emplace_back(std::string("tcp://127.0.0.1:1"));
    frames.emplace_back(std::string("tcp://127.0.0.1:2"));
    PipeStatsMonitor::MonitorEvent monitorEvent;
    REQUIRE(PipeStatsMonitor::readMonitorEvent(frames, monitorEvent));
    REQUIRE(monitorEvent.event == static_cast<uint64_t>(ZMQ_EVENT_PIPES_STATS));
    REQUIRE(monitorEvent.values == std::vector<uint64_t>({7, 3}));
    REQUIRE(monitorEvent.localEndpoint == "tcp://127.0.0.1:1");
    REQUIRE(monitorEvent.remoteEndpoint == "tcp://127.0.0.1:2");

    // a value count that does not match the frames and a short value are refused
    frames.at(1) = getValueFrame(3);
    REQUIRE_FALSE(PipeStatsMonitor::readMonitorEvent(frames, monitorEvent));
    frames.at(1) = getValueFrame(2);
    frames.at(2) = zmq::message_t(4);
    REQUIRE_FALSE(PipeStatsMonitor::readMonitorEvent(frames, monitorEvent));
    REQUIRE_FALSE(PipeStatsMonitor::readMonitorEvent(std::vector<zmq::message_t>(), monitorEvent));
}

TEST_CASE_METHOD(TestPipeStatsMonitor,
                 "Pipe statistics give the depth of the pipe of a peer that does not read",
                 "[PipeStatsMonitor][requestPipeStats]")
{
    // a socket without a pipe answers no request
    REQUIRE(pipeStatsMonitor.open(router));
    REQUIRE(pipeStatsMonitor.getOpened());
    REQUIRE_FALSE(pipeStatsMonitor.requestPipeStats());
    REQUIRE(pipeStatsMonitor.getEmptyRequestCount() == static_cast<uint64_t>(1));

    // a DEALER announces itself and then reads nothing
    zmq::socket_t dealer(context.getContext(), zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::linger, 0);
    dealer.set(zmq::sockopt::routing_id, "W1");
    dealer.connect(router.getLastEndpoint());
    REQUIRE(dealer.send(zmq::str_buffer("ready"), zmq::send_flags::none).has_value());
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([this, &frames]() {
        return router.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));

    // the answer of the pipe names the peer and holds the queued counts out and in
    PipeStatsMonitor::MonitorEvent monitorEvent;
    REQUIRE(TestSupport::waitFor([this, &monitorEvent]() {
        [[maybe_unused]] const bool requested = pipeStatsMonitor.requestPipeStats();
        pipeStatsMonitor.touchSocket();
        while (pipeStatsMonitor.readEvent(monitorEvent)) {
            if (monitorEvent.event == ZMQ_EVENT_PIPES_STATS) {
                return true;
            }
        }
        return false;
    }));
    REQUIRE(monitorEvent.values.size() == PipeStatsMonitor::PIPE_STATS_VALUE_COUNT);
    REQUIRE(monitorEvent.remoteEndpoint.rfind("tcp://127.0.0.1:", 0) == static_cast<size_t>(0));
    REQUIRE(monitorEvent.localEndpoint == router.getLastEndpoint());

    // a closed monitor answers nothing
    pipeStatsMonitor.close();
    REQUIRE_FALSE(pipeStatsMonitor.getOpened());
    REQUIRE_FALSE(pipeStatsMonitor.requestPipeStats());
    REQUIRE_FALSE(pipeStatsMonitor.readEvent(monitorEvent));
}

TEST_CASE_METHOD(TestPipeStatsMonitor,
                 "Events that nobody reads block neither the connections nor a request",
                 "[PipeStatsMonitor][testUnreadEvents]")
{
    // connections come and go while the owner reads no event, more events than two default high water marks hold
    static constexpr size_t connectionCount = 1000;
    REQUIRE(pipeStatsMonitor.open(router));
    bool served = true;
    for (size_t index = 0; index < connectionCount && served; ++index) {
        zmq::socket_t dealer(context.getContext(), zmq::socket_type::dealer);
        dealer.set(zmq::sockopt::linger, 0);
        dealer.connect(router.getLastEndpoint());
        REQUIRE(dealer.send(zmq::str_buffer("ready"), zmq::send_flags::none).has_value());
        std::vector<zmq::message_t> frames;
        served = TestSupport::waitFor([this, &frames]() {
            return router.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        });
    }

    // read the events before the check, a blocked I/O thread would hold up the end of the test too
    size_t eventCount = 0;
    PipeStatsMonitor::MonitorEvent monitorEvent;
    while (pipeStatsMonitor.readEvent(monitorEvent)) {
        ++eventCount;
    }
    REQUIRE(served);
    REQUIRE(eventCount > static_cast<size_t>(2 * Settings::RECEIVE_HIGH_WATER_MARK));
}

TEST_CASE_METHOD(TestPipeStatsMonitor,
                 "Pipe statistics monitor needs an open socket",
                 "[PipeStatsMonitor][open]")
{
    // a closed socket has no handle to watch
    router.close();
    REQUIRE_FALSE(pipeStatsMonitor.open(router));
    REQUIRE_FALSE(pipeStatsMonitor.getOpened());
}
