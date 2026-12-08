#include "../include/Monitor.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <string>

#include <zmq.h>

#include "../../core/include/Endpoint.h"
#include "../../core/include/Utils.h"

namespace netcom::Monitor {

bool readSocketEvent(const std::vector<zmq::message_t> &frames,
                     MonitorHandler::SocketEvent &socketEvent)
{
    // an event has the header frame and the endpoint frame
    static constexpr size_t eventFrameCount = 2;
    if (frames.size() != eventFrameCount) {
        return false;
    }

    // header frame must hold exactly the 16-bit id and the 32-bit value
    static constexpr size_t eventHeaderSize = sizeof(uint16_t) + sizeof(uint32_t);
    const zmq::message_t &headerFrame = frames.at(0);
    if (headerFrame.size() != eventHeaderSize) {
        return false;
    }

    // libzmq writes both numbers in the byte order of the host
    uint16_t eventId = 0;
    uint32_t eventValue = 0;
    const uint8_t *headerData = static_cast<const uint8_t *>(headerFrame.data());
    std::memcpy(&eventId, headerData, sizeof(eventId));
    std::memcpy(&eventValue, headerData + sizeof(eventId), sizeof(eventValue));

    // event id must be one of the stable events
    const Definitions::SocketEventType socketEventType = Definitions::toSocketEventType(eventId);
    if (socketEventType == Definitions::SocketEventType::UNKNOWN) {
        return false;
    }

    // expose the event, the endpoint frame may be empty
    socketEvent.socketEventType = socketEventType;
    socketEvent.value = eventValue;
    socketEvent.endpoint = frames.at(1).to_string();

    // event read successfully
    return true;
}

Monitor::Monitor(Context::Context &context,
                 MonitorHandler::MonitorHandler &monitorHandler,
                 const std::string_view name)
    : monitorHandler(monitorHandler)
    , endpoint(Endpoint::getInprocEndpoint(std::string(name) + ".monitor"))
    , eventSocket(context, Definitions::SocketType::PAIR, name)
    , monitoredHandle(nullptr)
    , monitoredSocket(nullptr)
    , socketEventCounter(0)
{}

Monitor::~Monitor()
{
    // stop the monitor and close the PAIR
    this->close();
}

bool Monitor::open(Socket::Socket &socket, const uint16_t eventMask)
{
    // an open monitor starts again
    this->close();

    // calling thread must own the monitored socket
    void *handle = socket.getHandle();
    if (handle == nullptr) {
        // warn the user
        const std::string warningMessage = "Monitor " + this->eventSocket.getName()
                                           + " needs an open socket of the calling thread";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // the PAIR only receives, so it closes without waiting, and the calling thread owns it
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
    if (this->eventSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED) {
        return false;
    }

    // libzmq binds the endpoint with its own PAIR and sends the events of the mask to it
    if (zmq_socket_monitor(handle, this->endpoint.c_str(), static_cast<int>(eventMask)) == -1) {
        // warn the user
        const std::string warningMessage = "Monitor " + this->eventSocket.getName()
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
        // stop the monitor again
        this->close();

        // do not proceed further
        return false;
    }

    // monitor started successfully
    return true;
}

bool Monitor::onReceivedMessage(const std::vector<zmq::message_t> &frames)
{
    // frames must hold an event
    MonitorHandler::SocketEvent socketEvent;
    if (!readSocketEvent(frames, socketEvent)) {
        // warn the user
        const std::string warningMessage = "Monitor " + this->eventSocket.getName()
                                           + " dropped a message that holds no event";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // keep track of events
    ++this->socketEventCounter;

    // notify listeners about the event
    this->monitorHandler.onReceivedSocketEvent(socketEvent);

    // event handled successfully
    return true;
}

void Monitor::close()
{
    // stop the monitor of a socket that is still open with the same handle, a closed socket ended it itself
    if (this->monitoredSocket != nullptr && this->monitoredHandle != nullptr
        && this->monitoredSocket->getOpened()
        && this->monitoredSocket->getHandle() == this->monitoredHandle) {
        // a shut down context ended the monitor already, any other failure is worth a warning
        if (zmq_socket_monitor(this->monitoredHandle, nullptr, 0) == -1 && zmq_errno() != ETERM) {
            // warn the user
            const std::string warningMessage = "Monitor " + this->eventSocket.getName()
                                               + " can not stop ("
                                               + std::string(zmq_strerror(zmq_errno())) + ")";
            Utils::logWarning(warningMessage);
        }
    }
    this->monitoredHandle = nullptr;
    this->monitoredSocket = nullptr;

    // close the PAIR
    this->eventSocket.close();
}

Socket::Socket &Monitor::getSocket()
{
    // expose the PAIR socket
    return this->eventSocket;
}

std::string Monitor::getEndpoint() const
{
    // expose the endpoint
    return this->endpoint;
}

uint64_t Monitor::getSocketEventCounter() const
{
    // expose the number of events
    return this->socketEventCounter;
}

} // namespace netcom::Monitor
