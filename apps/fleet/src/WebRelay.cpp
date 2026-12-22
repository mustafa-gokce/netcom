#include "../include/WebRelay.h"

#include <algorithm>
#include <numeric>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Utils.h"
#include "../../common/include/AcceptedConnection.h"
#include "../include/FleetSettings.h"

namespace netcom::WebRelay {

WebRelay::WebRelay(Context::Context &context,
                   const Clock::Clock &clock,
                   const std::string_view name,
                   const WebRelayConfiguration &webRelayConfiguration)
    : GenericWorker::GenericWorker(context, clock, name)
    , MonitorHandler::MonitorHandler()
    , webRelayConfiguration(webRelayConfiguration)
    , upstreamSocket()
    , webSocket()
    , webMonitor()
    , upstreamIndex(0)
    , webIndex(0)
    , monitorIndex(0)
    , webPort(0)
    , statisticsMutex()
    , webRelayStatistics()
    , webEndpoint()
{}

WebRelay::~WebRelay()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

WebRelayStatistics WebRelay::getWebRelayStatistics() const
{
    // expose a copy of the counters
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->webRelayStatistics;
}

std::string WebRelay::getWebEndpoint() const
{
    // expose the endpoint
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->webEndpoint;
}

void WebRelay::onReceivedSocketEvent(const netcom::MonitorHandler::SocketEvent &socketEvent)
{
    // a connection that ends leaves its place to the next browser
    if (socketEvent.socketEventType == Definitions::SocketEventType::DISCONNECTED) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        if (this->webRelayStatistics.connectionCount > 0) {
            --this->webRelayStatistics.connectionCount;
        }
        return;
    }

    // event must be a new connection
    if (socketEvent.socketEventType != Definitions::SocketEventType::ACCEPTED) {
        return;
    }

    // count the connection, it holds a place until its DISCONNECTED arrives
    bool aboveLimit = false;
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->webRelayStatistics.acceptedCount;
        ++this->webRelayStatistics.connectionCount;
        aboveLimit = this->webRelayStatistics.connectionCount
                     > this->webRelayConfiguration.maximumConnectionCount;
    }
    if (!aboveLimit) {
        return;
    }

    // a connection above the limit is shut down, the value of ACCEPTED is its descriptor
    if (!AcceptedConnection::shutDownAcceptedConnection(static_cast<int64_t>(socketEvent.value),
                                                        this->webPort)) {
        // warn the user
        const std::string warningMessage = "The web relay can not shut down the connection "
                                           + std::to_string(socketEvent.value) + " above "
                                           + std::to_string(
                                               this->webRelayConfiguration.maximumConnectionCount)
                                           + " browsers";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    ++this->webRelayStatistics.refusedCount;
}

bool WebRelay::openSockets(Reactor::Reactor &reactor)
{
    // configuration must name a public prefix, a frame size and a connection
    if (this->webRelayConfiguration.publicPrefixes.empty()
        || this->webRelayConfiguration.maximumFrameSize == 0
        || this->webRelayConfiguration.maximumConnectionCount == 0) {
        // warn the user
        Utils::logWarning("The web relay needs a public prefix, a frame size and a connection");

        // do not proceed further
        return false;
    }

    // notify the user
    const std::string startingDebugMessage = "Starting the WebRelay on "
                                             + this->webRelayConfiguration.webEndpoint;
    Utils::logDebug(startingDebugMessage);

    // the subscriber takes the public prefixes of the proxy only, with the queue of a dashboard
    SocketOptions::SocketOptions upstreamSocketOptions = this->webRelayConfiguration
                                                             .upstreamSocketOptions;
    upstreamSocketOptions.receiveHighWaterMark = FleetSettings::DASHBOARD_RECEIVE_HIGH_WATER_MARK;
    this->upstreamSocket.reset(new Socket::Socket(this->getContext(),
                                                  Definitions::SocketType::SUB,
                                                  this->getName() + ".upstream"));
    if (this->upstreamSocket->open(upstreamSocketOptions) != Definitions::SocketStatusType::OPENED
        || this->upstreamSocket->connect(this->webRelayConfiguration.upstreamEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }
    const bool subscribed = std::all_of(this->webRelayConfiguration.publicPrefixes.cbegin(),
                                        this->webRelayConfiguration.publicPrefixes.cend(),
                                        [this](const std::string &prefix) {
                                            return this->upstreamSocket->subscribe(prefix)
                                                   == Definitions::SocketStatusType::OPENED;
                                        });
    if (!subscribed) {
        return false;
    }

    // a browser may send small messages only and gets no heartbeats, a bare ZWS2.0 peer has no mechanism for them
    SocketOptions::SocketOptions webSocketOptions;
    webSocketOptions.heartbeatPeriod = std::chrono::milliseconds::zero();
    webSocketOptions.maximumMessageSize = FleetSettings::WEB_MAXIMUM_SUBSCRIPTION_SIZE;
    webSocketOptions.sendHighWaterMark = FleetSettings::WEB_SEND_HIGH_WATER_MARK;
    this->webSocket.reset(new Socket::Socket(this->getContext(),
                                             Definitions::SocketType::XPUB,
                                             this->getName() + ".web"));
    if (this->webSocket->open(webSocketOptions) != Definitions::SocketStatusType::OPENED) {
        return false;
    }

    // the monitor counts the browsers from their first connection on
    const uint16_t connectionEventMask = static_cast<uint16_t>(
        Definitions::fromSocketEventType(Definitions::SocketEventType::ACCEPTED)
        | Definitions::fromSocketEventType(Definitions::SocketEventType::DISCONNECTED));
    this->webMonitor.reset(
        new Monitor::Monitor(this->getContext(), *this, this->getName() + ".web"));
    if (!this->webMonitor->open(*this->webSocket, connectionEventMask)
        || this->webSocket->bind(this->webRelayConfiguration.webEndpoint)
               != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // keep the bound endpoint with the port that the system picked
    const std::string boundEndpoint = this->webSocket->getLastEndpoint();
    this->webPort = getEndpointPort(boundEndpoint);
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->webEndpoint = boundEndpoint;
    }

    // watch the three sockets
    this->upstreamIndex = reactor.addSocket(*this->upstreamSocket);
    this->webIndex = reactor.addSocket(*this->webSocket);
    this->monitorIndex = reactor.addSocket(this->webMonitor->getSocket());

    // notify the user
    const std::string startedDebugMessage = "Started the WebRelay on " + boundEndpoint;
    Utils::logDebug(startedDebugMessage);

    // sockets opened successfully
    return true;
}

void WebRelay::closeSockets()
{
    // close the monitor before the socket that it watches, then the others in the thread that owns them
    if (this->webMonitor != nullptr) {
        this->webMonitor->close();
        this->webMonitor.reset(nullptr);
    }
    if (this->webSocket != nullptr) {
        this->webSocket->close();
        this->webSocket.reset(nullptr);
    }
    if (this->upstreamSocket != nullptr) {
        this->upstreamSocket->close();
        this->upstreamSocket.reset(nullptr);
    }

    // notify the user
    const std::string closedDebugMessage = "Closed the WebRelay on "
                                           + this->webRelayConfiguration.webEndpoint;
    Utils::logDebug(closedDebugMessage);
}

void WebRelay::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // a publication of the proxy
    if (this->upstreamSocket != nullptr && socketIndex == this->upstreamIndex) {
        this->relayPublication(frames);
        return;
    }

    // a subscribe or cancel of a browser, which libzmq applied already, or another message, which is dropped
    if (this->webSocket != nullptr && socketIndex == this->webIndex) {
        static constexpr uint8_t cancelFlag = 0;
        static constexpr uint8_t subscribeFlag = 1;
        if (frames.size() != 1 || frames.at(0).empty()) {
            return;
        }
        const uint8_t flag = *frames.at(0).data<uint8_t>();
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        if (flag == subscribeFlag) {
            ++this->webRelayStatistics.subscriptionCount;
        } else if (flag == cancelFlag) {
            ++this->webRelayStatistics.unsubscriptionCount;
        }
        return;
    }

    // an event of the connections, the monitor calls onReceivedSocketEvent
    if (this->webMonitor != nullptr && socketIndex == this->monitorIndex) {
        [[maybe_unused]] const bool decoded = this->webMonitor->onReceivedMessage(frames);
    }
}

void WebRelay::maintain([[maybe_unused]] const std::chrono::milliseconds currentTime) {}

void WebRelay::relayPublication(std::vector<zmq::message_t> &frames)
{
    // count the publication, the SUB dropped every topic outside the public prefixes itself
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->webRelayStatistics.receivedCount;
    }

    // publication must fit the cap of the browsers
    const size_t frameSize = std::accumulate(frames.cbegin(),
                                             frames.cend(),
                                             static_cast<size_t>(0),
                                             [](const size_t sum, const zmq::message_t &frame) {
                                                 return sum + frame.size();
                                             });
    if (frameSize > this->webRelayConfiguration.maximumFrameSize) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->webRelayStatistics.oversizeCount;
        return;
    }

    // relay the publication as it came, an XPUB drops it for a browser at its high-water mark
    const bool sent = this->webSocket->send(frames, true) == Definitions::SocketStatusType::SENT;
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    if (sent) {
        ++this->webRelayStatistics.relayedCount;
    } else {
        ++this->webRelayStatistics.droppedCount;
    }
}

uint16_t WebRelay::getEndpointPort(const std::string &endpoint)
{
    // the port stands between the last colon and the path
    const size_t colonIndex = endpoint.rfind(':');
    if (colonIndex == std::string::npos) {
        return 0;
    }
    const size_t pathIndex = endpoint.find(Definitions::PATH_SEPARATOR, colonIndex);
    const std::string portText = endpoint.substr(colonIndex + 1,
                                                 pathIndex == std::string::npos
                                                     ? std::string::npos
                                                     : pathIndex - colonIndex - 1);
    uint16_t port = 0;
    return Utils::parseUint16(portText, port) ? port : 0;
}

} // namespace netcom::WebRelay
