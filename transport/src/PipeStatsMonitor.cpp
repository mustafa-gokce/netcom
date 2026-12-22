#include "../include/PipeStatsMonitor.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <string>

#include <zmq.h>

#include "../../core/include/Endpoint.h"
#include "../../core/include/Utils.h"
#include "../include/SocketOptions.h"

namespace netcom::PipeStatsMonitor {

namespace {

/*
 * Read a 64-bit value of a frame in the byte order of the host, as libzmq writes it.
 */
[[nodiscard]] bool readValue(const zmq::message_t &frame, uint64_t &value)
{
    // the frame holds exactly eight bytes
    if (frame.size() != sizeof(uint64_t)) {
        return false;
    }
    std::memcpy(&value, frame.data(), sizeof(uint64_t));
    return true;
}

} // namespace

bool readMonitorEvent(const std::vector<zmq::message_t> &frames, MonitorEvent &monitorEvent)
{
    // event and value count, the values and two endpoints
    static constexpr size_t fixedFrameCount = 4;
    uint64_t valueCount = 0;
    if (frames.size() < fixedFrameCount || !readValue(frames.at(0), monitorEvent.event)
        || !readValue(frames.at(1), valueCount) || frames.size() != fixedFrameCount + valueCount) {
        return false;
    }
    monitorEvent.values.assign(static_cast<size_t>(valueCount), 0);
    for (size_t index = 0; index < monitorEvent.values.size(); ++index) {
        if (!readValue(frames.at(2 + index), monitorEvent.values.at(index))) {
            return false;
        }
    }
    monitorEvent.localEndpoint = frames.at(frames.size() - 2).to_string();
    monitorEvent.remoteEndpoint = frames.back().to_string();
    return true;
}

PipeStatsMonitor::PipeStatsMonitor(Context::Context &context, const std::string_view name)
    : endpoint(Endpoint::getInprocEndpoint(std::string(name) + ".pipes"))
    , eventSocket(context, Definitions::SocketType::PAIR, name)
    , monitoredHandle(nullptr)
    , monitoredSocket(nullptr)
    , emptyRequestCount(0)
{}

PipeStatsMonitor::~PipeStatsMonitor()
{
    // stop the monitor while the socket still exists
    this->close();
}

bool PipeStatsMonitor::open(Socket::Socket &socket)
{
    // an open monitor starts again
    this->close();

    // calling thread must own the monitored socket
    void *handle = socket.getHandle();
    if (handle == nullptr) {
        return false;
    }

    /*
     * The PAIR only receives, so it closes without waiting.
     * It queues without a limit: a request takes the lock that libzmq holds while it sends an event.
     * An event that waits for room in the PAIR would therefore block the owner, the only reader, for good.
     */
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
    socketOptions.receiveHighWaterMark = 0;
    if (this->eventSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED) {
        return false;
    }

    // version 2 with the events of version 1 and the pipe statistics
    static constexpr uint64_t eventMask = ZMQ_EVENT_ALL_V1 | ZMQ_EVENT_PIPES_STATS;
    if (zmq_socket_monitor_versioned(handle,
                                     this->endpoint.c_str(),
                                     eventMask,
                                     MONITOR_EVENT_VERSION,
                                     ZMQ_PAIR)
        == -1) {
        // warn the user
        const std::string warningMessage = "PipeStatsMonitor " + this->eventSocket.getName()
                                           + " can not start ("
                                           + std::string(zmq_strerror(zmq_errno())) + ")";
        Utils::logWarning(warningMessage);

        // do not proceed further
        this->eventSocket.close();
        return false;
    }
    this->monitoredHandle = handle;
    this->monitoredSocket = &socket;

    // connect at once, libzmq sends each event with a blocking send that waits for the PAIR
    if (this->eventSocket.connect(this->endpoint) != Definitions::SocketStatusType::CONNECTED) {
        this->close();
        return false;
    }
    return true;
}

bool PipeStatsMonitor::requestPipeStats()
{
    // the monitor must run, a socket without a pipe answers EAGAIN
    if (this->monitoredHandle == nullptr) {
        return false;
    }
    if (zmq_socket_monitor_pipes_stats(this->monitoredHandle) == -1) {
        if (zmq_errno() == EAGAIN) {
            ++this->emptyRequestCount;
        }
        return false;
    }
    return true;
}

void PipeStatsMonitor::touchSocket()
{
    // reading ZMQ_EVENTS processes the commands of the socket
    if (this->monitoredHandle == nullptr) {
        return;
    }
    int events = 0;
    size_t size = sizeof(events);
    [[maybe_unused]] const int result = zmq_getsockopt(this->monitoredHandle,
                                                       ZMQ_EVENTS,
                                                       &events,
                                                       &size);
}

bool PipeStatsMonitor::readEvent(MonitorEvent &monitorEvent)
{
    // one event without waiting, a message of another layout is dropped
    if (!this->eventSocket.getOpened()) {
        return false;
    }
    std::vector<zmq::message_t> frames;
    while (this->eventSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
        if (readMonitorEvent(frames, monitorEvent)) {
            return true;
        }
    }
    return false;
}

void PipeStatsMonitor::close()
{
    // stop the monitor of a socket that is still open with the same handle
    if (this->monitoredSocket != nullptr && this->monitoredHandle != nullptr
        && this->monitoredSocket->getOpened()
        && this->monitoredSocket->getHandle() == this->monitoredHandle) {
        [[maybe_unused]] const int result = zmq_socket_monitor(this->monitoredHandle, nullptr, 0);
    }
    this->monitoredHandle = nullptr;
    this->monitoredSocket = nullptr;
    this->eventSocket.close();
}

bool PipeStatsMonitor::getOpened() const
{
    // expose the state
    return this->monitoredHandle != nullptr;
}

uint64_t PipeStatsMonitor::getEmptyRequestCount() const
{
    // expose the count
    return this->emptyRequestCount;
}

} // namespace netcom::PipeStatsMonitor
