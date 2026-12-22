#include "../include/SpectatorProxy.h"

#include <string>

#include "../../../core/include/Utils.h"

namespace netcom::SpectatorProxy {

SpectatorProxy::SpectatorProxy(Context::Context &context,
                               const Clock::Clock &clock,
                               const std::string_view name,
                               const std::string &spectatorEndpoint,
                               const std::string &commandEndpoint)
    : GenericWorker::GenericWorker(context, clock, name)
    , spectatorEndpoint(spectatorEndpoint)
    , commandEndpoint(commandEndpoint)
    , upstreamSocket(context, Definitions::SocketType::XSUB, name)
    , downstreamSocket(context, Definitions::SocketType::XPUB, name)
    , commandSocket(context, Definitions::SocketType::PAIR, name)
    , nodeEndpoints()
    , subscribedTopics()
    , upstreamIndex(0)
    , downstreamIndex(0)
    , commandIndex(0)
    , statisticsMutex()
    , boundSpectatorEndpoint()
    , spectatorStatistics()
{}

SpectatorProxy::~SpectatorProxy()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

std::string SpectatorProxy::getSpectatorEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundSpectatorEndpoint;
}

SpectatorStatistics SpectatorProxy::getSpectatorStatistics() const
{
    // expose a copy under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->spectatorStatistics;
}

bool SpectatorProxy::openSockets(Reactor::Reactor &reactor)
{
    // notify the user
    const std::string startingDebugMessage = "Starting the SpectatorProxy on "
                                             + this->spectatorEndpoint;
    Utils::logDebug(startingDebugMessage);

    // upstream must open, the XSUB sends its subscriptions to each node that it connects to
    if (this->upstreamSocket.open() != Definitions::SocketStatusType::OPENED) {
        return false;
    }

    // downstream must show every subscription, so a watched room publishes
    SocketOptions::SocketOptions downstreamOptions;
    downstreamOptions.xpubVerbose = true;
    if (this->downstreamSocket.open(downstreamOptions) != Definitions::SocketStatusType::OPENED
        || this->downstreamSocket.bind(this->spectatorEndpoint)
               != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "SpectatorProxy " + this->getName()
                                           + " can not bind its XPUB to " + this->spectatorEndpoint;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // command PAIR must reach the lobby
    if (this->commandSocket.open() != Definitions::SocketStatusType::OPENED
        || this->commandSocket.connect(this->commandEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // expose the bound endpoint under the lock
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundSpectatorEndpoint = this->downstreamSocket.getLastEndpoint();
    }

    // watch the three sockets
    this->upstreamIndex = reactor.addSocket(this->upstreamSocket);
    this->downstreamIndex = reactor.addSocket(this->downstreamSocket);
    this->commandIndex = reactor.addSocket(this->commandSocket);

    // notify the user
    const std::string startedDebugMessage = "Started the SpectatorProxy on "
                                            + this->downstreamSocket.getLastEndpoint();
    Utils::logDebug(startedDebugMessage);

    // sockets opened successfully
    return true;
}

void SpectatorProxy::closeSockets()
{
    // notify the user
    Utils::logDebug("Closing the SpectatorProxy");

    // close the sockets in the thread that owns them
    this->commandSocket.close();
    this->downstreamSocket.close();
    this->upstreamSocket.close();
    this->nodeEndpoints.clear();
    this->subscribedTopics.clear();

    // forget the endpoint and the nodes, the counters stay for a last read
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundSpectatorEndpoint.clear();
        this->spectatorStatistics.nodeCount = 0;
    }

    // notify the user
    Utils::logDebug("Closed the SpectatorProxy");
}

void SpectatorProxy::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // the lobby adds and drops node feeds
    if (socketIndex == this->commandIndex) {
        this->handleCommand(frames);
        return;
    }

    // a spectator subscribes or unsubscribes
    if (socketIndex == this->downstreamIndex) {
        this->handleSubscription(frames);
        return;
    }

    // a node publishes a keyframe
    if (socketIndex == this->upstreamIndex) {
        this->handleKeyframe(frames);
    }
}

void SpectatorProxy::maintain([[maybe_unused]] const std::chrono::milliseconds currentTime)
{
    // the proxy has no timers
}

void SpectatorProxy::handleCommand(const std::vector<zmq::message_t> &frames)
{
    // command must be a flag byte and the endpoint of a node
    if (frames.size() != 2 || frames.at(0).size() != 1) {
        // warn the user
        const std::string warningMessage = "SpectatorProxy " + this->getName()
                                           + " dropped a malformed command";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }
    const uint8_t command = *static_cast<const uint8_t *>(frames.at(0).data());
    const std::string endpoint = frames.at(1).to_string();

    // a new node is connected once, a repeated connect would add a second connection
    if (command == CONNECT_COMMAND) {
        if (this->nodeEndpoints.find(endpoint) != this->nodeEndpoints.end()) {
            return;
        }
        if (this->upstreamSocket.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
            // warn the user
            const std::string warningMessage = "SpectatorProxy " + this->getName()
                                               + " can not connect to the node feed " + endpoint;
            Utils::logWarning(warningMessage);

            // do not proceed further
            return;
        }
        this->nodeEndpoints.insert(endpoint);
    } else if (command == DISCONNECT_COMMAND) {
        // a node that is not connected is ignored
        if (this->nodeEndpoints.erase(endpoint) == 0) {
            return;
        }
        [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
            = this->upstreamSocket.disconnect(endpoint);
    } else {
        // warn the user
        const std::string warningMessage = "SpectatorProxy " + this->getName()
                                           + " dropped the unknown command "
                                           + std::to_string(command);
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // keep track of the nodes
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->spectatorStatistics.nodeCount = this->nodeEndpoints.size();
}

void SpectatorProxy::handleSubscription(std::vector<zmq::message_t> &frames)
{
    // subscription must be one frame with its flag byte, a byte above 1 is no subscription
    static constexpr uint8_t unsubscribeFlag = 0;
    static constexpr uint8_t subscribeFlag = 1;
    if (frames.size() != 1 || frames.at(0).empty()) {
        return;
    }
    const uint8_t flag = *static_cast<const uint8_t *>(frames.at(0).data());
    if (flag != subscribeFlag && flag != unsubscribeFlag) {
        return;
    }
    const std::string topic(static_cast<const char *>(frames.at(0).data()) + 1,
                            frames.at(0).size() - 1);

    /*
     * NOTE: The verbose XPUB passes every subscription, but an unsubscription only when the last spectator leaves.
     * The XSUB counts every subscription that it forwards and forwards an unsubscription only at the count zero.
     * So each topic goes upstream once, or the nodes would feed a room that nobody watches any more.
     */
    if (flag == subscribeFlag) {
        // a topic that is subscribed already needs nothing more upstream
        if (this->subscribedTopics.find(topic) != this->subscribedTopics.end()) {
            return;
        }

        // the table of topics is bounded, a hostile spectator can not grow it
        static constexpr size_t topicLimit = 1024;
        if (this->subscribedTopics.size() >= topicLimit) {
            const std::lock_guard<std::mutex> locker(this->statisticsMutex);
            ++this->spectatorStatistics.refusedSubscriptionCount;
            return;
        }
    } else if (this->subscribedTopics.find(topic) == this->subscribedTopics.end()) {
        // a topic that never went upstream has nothing to undo
        return;
    }

    // send without waiting, a subscription that does not go out is tried again by the next spectator
    if (this->upstreamSocket.send(frames, true) != Definitions::SocketStatusType::SENT) {
        return;
    }

    // keep track of the topics and the messages
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    if (flag == subscribeFlag) {
        this->subscribedTopics.insert(topic);
        ++this->spectatorStatistics.subscriptionCount;
    } else {
        this->subscribedTopics.erase(topic);
        ++this->spectatorStatistics.unsubscriptionCount;
    }
}

void SpectatorProxy::handleKeyframe(std::vector<zmq::message_t> &frames)
{
    // keyframe must be the only frame of its message, conflate would keep a torn part of more frames
    if (frames.size() != 1) {
        // keep track of messages
        uint64_t refusedCount = 0;
        {
            const std::lock_guard<std::mutex> locker(this->statisticsMutex);
            ++this->spectatorStatistics.refusedMultipartCount;
            refusedCount = this->spectatorStatistics.refusedMultipartCount;
        }

        // warn the user once, a node that publishes the wrong form does it on every tick
        if (refusedCount == 1) {
            const std::string warningMessage
                = "SpectatorProxy " + this->getName()
                  + " drops and counts messages of more than one frame, "
                    "the first one had "
                  + std::to_string(frames.size()) + " frames";
            Utils::logWarning(warningMessage);
        }
        return;
    }

    // send without waiting, the XPUB drops for a slow spectator and blocks nobody
    if (this->downstreamSocket.send(frames, true) == Definitions::SocketStatusType::SENT) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->spectatorStatistics.forwardedCount;
    }
}

} // namespace netcom::SpectatorProxy
