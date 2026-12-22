#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/RoomServer.h"
#include "../apps/arena/include/SpectatorProxy.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"

using namespace netcom;
using namespace std::chrono_literals;

namespace {

/*
 * Get the frame of a text.
 */
[[nodiscard]] zmq::message_t getTextFrame(const std::string &text)
{
    // copy the text into a frame
    return zmq::message_t(text.data(), text.size());
}

/*
 * Get the bytes of a frame as text.
 */
[[nodiscard]] std::string getFrameText(const zmq::message_t &frame)
{
    // expose a copy of the bytes
    return std::string(static_cast<const char *>(frame.data()), frame.size());
}

/*
 * Get the subscription message of a prefix, the byte 1 and the prefix.
 */
[[nodiscard]] std::string getSubscriptionText(const bool subscribe, const std::string &prefix)
{
    // the flag byte leads
    return std::string(1, subscribe ? '\x01' : '\x00') + prefix;
}

} // namespace

class TestSpectators
{
public:
    /*
     * Spectator proxy and spectator feeds test fixture.
     */
    TestSpectators()
        : hostClock()
        , context(nullptr)
        , commandEndpoint(TestSupport::getUniqueInprocEndpoint("spectator-commands"))
        , commandSocket(nullptr)
        , spectatorProxy(nullptr)
        , heartbeatTime(std::chrono::milliseconds::zero())
        , heartbeatCounter(0)
    {
        // initialize context
        this->context.reset(new Context::Context());
    }
    ~TestSpectators()
    {
        // stop the proxy before the sockets that it talks to, then the context
        this->spectatorProxy.reset(nullptr);
        this->commandSocket.reset(nullptr);
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestSpectators(const TestSpectators &other) = delete;
    TestSpectators &operator=(const TestSpectators &other) = delete;
    TestSpectators(TestSpectators &&other) noexcept = delete;
    TestSpectators &operator=(TestSpectators &&other) noexcept = delete;

    /*
     * Start the proxy on a wildcard endpoint with the command PAIR of the test bound.
     */
    void startProxy()
    {
        // the test owns the PAIR end of the lobby
        this->commandSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PAIR, "commands"));
        REQUIRE(this->commandSocket->open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->commandSocket->bind(this->commandEndpoint)
                == Definitions::SocketStatusType::BOUND);

        // start the proxy
        this->spectatorProxy.reset(
            new SpectatorProxy::SpectatorProxy(*this->context,
                                               this->hostClock,
                                               "Proxy",
                                               TestSupport::getWildcardEndpoint(),
                                               this->commandEndpoint));
        REQUIRE(this->spectatorProxy->start());
        REQUIRE_FALSE(this->spectatorProxy->getSpectatorEndpoint().empty());
    }

    /*
     * Tell the proxy to connect to a node feed or to drop it.
     */
    void sendCommand(const uint8_t command, const std::string &endpoint)
    {
        // two frames, the flag byte and the endpoint
        std::vector<zmq::message_t> frames;
        frames.emplace_back(&command, 1);
        frames.push_back(getTextFrame(endpoint));
        REQUIRE(this->commandSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Open the XPUB of a room node, with every subscription visible.
     */
    [[nodiscard]] std::unique_ptr<Socket::Socket> openNode(std::string &endpoint) const
    {
        // the node publishes only for subscriptions that it sees
        std::unique_ptr<Socket::Socket> node(
            new Socket::Socket(*this->context, Definitions::SocketType::XPUB, "node"));
        SocketOptions::SocketOptions socketOptions;
        socketOptions.xpubVerbose = true;
        REQUIRE(node->open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(node->bind(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);
        endpoint = node->getLastEndpoint();
        return node;
    }

    /*
     * Open a spectator SUB on the proxy, the test subscribes its topics.
     */
    [[nodiscard]] std::unique_ptr<Socket::Socket> openSpectator() const
    {
        // connect to the endpoint of the proxy
        std::unique_ptr<Socket::Socket> spectator(
            new Socket::Socket(*this->context, Definitions::SocketType::SUB, "spectator"));
        REQUIRE(spectator->open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(spectator->connect(this->spectatorProxy->getSpectatorEndpoint())
                == Definitions::SocketStatusType::CONNECTED);
        return spectator;
    }

    /*
     * Open a conflated spectator SUB on the proxy that watches one topic, as a viewer does.
     */
    [[nodiscard]] std::unique_ptr<Socket::Socket> openConflatedSpectator(
        const std::string &topic) const
    {
        /*
         * NOTE: The conflated pipe of libzmq 4.3.5 holds one message in each direction, a subscription as well.
         * A subscription written while the I/O thread reads that pipe stays behind and never goes out.
         * So the topic is subscribed before the connect, which writes it into the new pipe before the I/O thread runs.
         */
        std::unique_ptr<Socket::Socket> spectator(
            new Socket::Socket(*this->context, Definitions::SocketType::SUB, "spectator"));
        SocketOptions::SocketOptions socketOptions;
        socketOptions.conflate = true;
        REQUIRE(spectator->open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(spectator->subscribe(topic) == Definitions::SocketStatusType::OPENED);
        REQUIRE(spectator->connect(this->spectatorProxy->getSpectatorEndpoint())
                == Definitions::SocketStatusType::CONNECTED);
        return spectator;
    }

    /*
     * Wait until a node XPUB reports a subscription message, get its text.
     */
    [[nodiscard]] static bool receiveSubscription(Socket::Socket &node, std::string &text)
    {
        // a subscription is one frame
        std::vector<zmq::message_t> frames;
        const bool received = TestSupport::waitFor([&node, &frames]() {
            return node.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        });
        if (!received || frames.size() != 1) {
            return false;
        }
        text = getFrameText(frames.at(0));
        return true;
    }

    /*
     * Wait until a socket receives a message, get its frames as text.
     */
    [[nodiscard]] static bool receiveText(Socket::Socket &socket, std::vector<std::string> &texts)
    {
        // wait for a message
        std::vector<zmq::message_t> frames;
        const bool received = TestSupport::waitFor([&socket, &frames]() {
            return socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        });
        texts.clear();
        std::for_each(frames.begin(), frames.end(), [&texts](const zmq::message_t &frame) {
            texts.push_back(getFrameText(frame));
        });
        return received;
    }

    /*
     * Publish a single-frame message on a node.
     */
    static void publish(Socket::Socket &node, const std::string &topic, const std::string &payload)
    {
        // the form of the arena: topic, the byte 0 and the payload in one frame
        std::vector<zmq::message_t> frames;
        frames.push_back(getTextFrame(topic + std::string(1, '\0') + payload));
        REQUIRE(node.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Publish until the spectator receives a message, a subscription needs a moment to reach the node.
     * Get the payload of the message.
     */
    [[nodiscard]] static bool publishUntilReceived(Socket::Socket &node,
                                                   Socket::Socket &spectator,
                                                   const std::string &topic,
                                                   const std::string &payload,
                                                   std::string &received)
    {
        // every round publishes once and looks once
        return TestSupport::waitFor([&node, &topic, &payload, &spectator, &received]() {
            publish(node, topic, payload);
            std::vector<zmq::message_t> frames;
            if (spectator.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
                || frames.size() != 1) {
                return false;
            }
            received = getFrameText(frames.at(0));
            return true;
        });
    }

    /*
     * Keep the session of a player alive with a heartbeat each heartbeat period and read what it received.
     * Get the newest tick of its player keyframes, which follows the tick of its room.
     */
    void readSession(Socket::Socket &session, uint64_t &newestTick)
    {
        // a session that falls silent is lost and gets no keyframes any more
        const std::chrono::milliseconds currentTime = this->hostClock.getTime();
        if (currentTime - this->heartbeatTime >= ArenaSettings::SESSION_HEARTBEAT_PERIOD_MSEC) {
            ++this->heartbeatCounter;
            const ControlMessages::HeartbeatMessage heartbeatMessage("Ada", this->heartbeatCounter);
            const Envelope::Envelope envelope(Definitions::fromMessageType(
                                                  Definitions::MessageType::HEARTBEAT),
                                              this->heartbeatCounter + 1,
                                              this->hostClock.getWallTime(),
                                              heartbeatMessage.getBytes());
            std::vector<zmq::message_t> heartbeatFrames;
            heartbeatFrames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
            REQUIRE(session.send(heartbeatFrames, true) == Definitions::SocketStatusType::SENT);
            this->heartbeatTime = currentTime;
        }

        // the newest player keyframe tells the tick of the room
        std::vector<zmq::message_t> frames;
        while (session.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            Envelope::Envelope envelope;
            if (frames.size() != 1
                || Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(0).data()),
                                          frames.at(0).size(),
                                          envelope)
                       != Definitions::MessageStatusType::DECODED
                || envelope.getMessageType()
                       != ArenaDefinitions::fromArenaMessageType(
                           ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME)) {
                continue;
            }
            const ArenaMessages::KeyframeMessage playerKeyframe(envelope.getBody().data(),
                                                                envelope.getBody().size());
            if (playerKeyframe.getValid()) {
                newestTick = std::max(newestTick, playerKeyframe.getTick());
            }
        }
    }

    /*
     * Wait until the proxy counts a number of nodes.
     */
    [[nodiscard]] bool waitForNodes(const uint64_t nodeCount) const
    {
        // wait for the count
        return TestSupport::waitFor([this, nodeCount]() {
            return this->spectatorProxy->getSpectatorStatistics().nodeCount == nodeCount;
        });
    }

protected:
    HostClock::HostClock hostClock;                                 // clock of the proxy
    std::unique_ptr<Context::Context> context;                      // context of the sockets
    std::string commandEndpoint;                                    // endpoint of the command PAIR
    std::unique_ptr<Socket::Socket> commandSocket;                  // PAIR end of the test
    std::unique_ptr<SpectatorProxy::SpectatorProxy> spectatorProxy; // proxy under test
    std::chrono::milliseconds heartbeatTime; // time of the latest heartbeat of the session
    uint64_t heartbeatCounter;               // heartbeats that the session sent
};

TEST_CASE_METHOD(TestSpectators,
                 "Proxy binds its spectator endpoint and refuses an endpoint that is in use",
                 "[Spectators][testStart]")
{
    // the proxy reports its bound endpoint
    startProxy();
    REQUIRE(spectatorProxy->getRunning());
    REQUIRE(spectatorProxy->getSpectatorEndpoint().rfind("tcp://127.0.0.1:", 0)
            == static_cast<size_t>(0));
    const SpectatorProxy::SpectatorStatistics spectatorStatistics = spectatorProxy
                                                                        ->getSpectatorStatistics();
    REQUIRE(spectatorStatistics.nodeCount == static_cast<size_t>(0));
    REQUIRE(spectatorStatistics.forwardedCount == static_cast<size_t>(0));
    REQUIRE(spectatorStatistics.refusedMultipartCount == static_cast<size_t>(0));

    // a second proxy on the same endpoint can not start
    SpectatorProxy::SpectatorProxy otherProxy(*context,
                                              hostClock,
                                              "Other proxy",
                                              spectatorProxy->getSpectatorEndpoint(),
                                              TestSupport::getUniqueInprocEndpoint(
                                                  "other-commands"));
    REQUIRE_FALSE(otherProxy.start());
    REQUIRE(spectatorProxy->getRunning());
}

TEST_CASE_METHOD(TestSpectators,
                 "Node sees a subscription only while a spectator is subscribed",
                 "[Spectators][testSubscriptions]")
{
    // the proxy connects to a node that nobody watches
    startProxy();
    std::string nodeEndpoint;
    std::unique_ptr<Socket::Socket> node = openNode(nodeEndpoint);
    sendCommand(SpectatorProxy::CONNECT_COMMAND, nodeEndpoint);
    REQUIRE(waitForNodes(1));
    std::vector<zmq::message_t> frames;
    REQUIRE(node->receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);

    // a spectator that subscribes starts the feed, the node sees the prefix
    std::unique_ptr<Socket::Socket> spectator = openSpectator();
    const std::string topic = ArenaMessages::getSpectatorTopic(7);
    REQUIRE(spectator->subscribe(topic) == Definitions::SocketStatusType::OPENED);
    std::string subscription;
    REQUIRE(receiveSubscription(*node, subscription));
    REQUIRE(subscription == getSubscriptionText(true, topic));

    // the same spectator that unsubscribes stops it
    REQUIRE(spectator->unsubscribe(topic) == Definitions::SocketStatusType::OPENED);
    REQUIRE(receiveSubscription(*node, subscription));
    REQUIRE(subscription == getSubscriptionText(false, topic));
    REQUIRE(TestSupport::waitFor([this]() {
        const SpectatorProxy::SpectatorStatistics spectatorStatistics
            = spectatorProxy->getSpectatorStatistics();
        return spectatorStatistics.subscriptionCount == 1
               && spectatorStatistics.unsubscriptionCount == 1;
    }));
}

TEST_CASE_METHOD(TestSpectators,
                 "Node sees a topic once and its unsubscription when its last spectator leaves",
                 "[Spectators][testSharedTopic]")
{
    // the proxy connects to a node that nobody watches
    startProxy();
    std::string nodeEndpoint;
    std::unique_ptr<Socket::Socket> node = openNode(nodeEndpoint);
    sendCommand(SpectatorProxy::CONNECT_COMMAND, nodeEndpoint);
    REQUIRE(waitForNodes(1));

    // the first spectator of a room starts its feed
    std::unique_ptr<Socket::Socket> first = openSpectator();
    std::unique_ptr<Socket::Socket> second = openSpectator();
    const std::string topic = ArenaMessages::getSpectatorTopic(4);
    REQUIRE(first->subscribe(topic) == Definitions::SocketStatusType::OPENED);
    std::string subscription;
    REQUIRE(receiveSubscription(*node, subscription));
    REQUIRE(subscription == getSubscriptionText(true, topic));

    // the second spectator of the room adds nothing upstream, its sentinel topic is the next thing that the node sees
    const std::string secondSentinel = ArenaMessages::getSpectatorTopic(40);
    REQUIRE(second->subscribe(topic) == Definitions::SocketStatusType::OPENED);
    REQUIRE(second->subscribe(secondSentinel) == Definitions::SocketStatusType::OPENED);
    REQUIRE(receiveSubscription(*node, subscription));
    REQUIRE(subscription == getSubscriptionText(true, secondSentinel));

    // the first spectator leaves, the second one still watches and the feed goes on
    const std::string firstSentinel = ArenaMessages::getSpectatorTopic(41);
    REQUIRE(first->unsubscribe(topic) == Definitions::SocketStatusType::OPENED);
    REQUIRE(first->subscribe(firstSentinel) == Definitions::SocketStatusType::OPENED);
    REQUIRE(receiveSubscription(*node, subscription));
    REQUIRE(subscription == getSubscriptionText(true, firstSentinel));

    // the last spectator leaves and the node stops the feed
    REQUIRE(second->unsubscribe(topic) == Definitions::SocketStatusType::OPENED);
    REQUIRE(receiveSubscription(*node, subscription));
    REQUIRE(subscription == getSubscriptionText(false, topic));

    // a spectator that disappears without an unsubscription stops the feeds that only it watched
    second.reset(nullptr);
    REQUIRE(receiveSubscription(*node, subscription));
    REQUIRE(subscription == getSubscriptionText(false, secondSentinel));
    const SpectatorProxy::SpectatorStatistics spectatorStatistics = spectatorProxy
                                                                        ->getSpectatorStatistics();
    REQUIRE(spectatorStatistics.subscriptionCount == static_cast<size_t>(3));
    REQUIRE(spectatorStatistics.unsubscriptionCount == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestSpectators,
                 "Proxy subscribes 1024 topics upstream at most and counts the refused ones",
                 "[Spectators][testTopicLimit]")
{
    // a peer of the spectator endpoint subscribes one topic more than the limit
    startProxy();
    std::string nodeEndpoint;
    std::unique_ptr<Socket::Socket> node = openNode(nodeEndpoint);
    sendCommand(SpectatorProxy::CONNECT_COMMAND, nodeEndpoint);
    REQUIRE(waitForNodes(1));
    Socket::Socket flood(*context, Definitions::SocketType::XSUB, "flood");
    REQUIRE(flood.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(flood.connect(spectatorProxy->getSpectatorEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    static constexpr uint32_t topicLimit = 1024;
    static constexpr uint32_t batchCount = 64;
    uint32_t roomId = 1;
    while (roomId <= topicLimit + 1) {
        std::vector<zmq::message_t> frames;
        frames.push_back(
            getTextFrame(getSubscriptionText(true, ArenaMessages::getSpectatorTopic(roomId))));
        REQUIRE(flood.send(frames, false) == Definitions::SocketStatusType::SENT);

        // an XSUB drops what its full pipe does not take, so the flood waits for the proxy after every batch
        if (roomId % batchCount == 0 || roomId == topicLimit + 1) {
            const uint64_t sentCount = roomId;
            REQUIRE(TestSupport::waitFor([this, sentCount]() {
                const SpectatorProxy::SpectatorStatistics spectatorStatistics
                    = spectatorProxy->getSpectatorStatistics();
                return spectatorStatistics.subscriptionCount
                           + spectatorStatistics.refusedSubscriptionCount
                       == sentCount;
            }));
        }
        ++roomId;
    }

    // the proxy keeps the limit and refuses the last one
    const SpectatorProxy::SpectatorStatistics floodStatistics = spectatorProxy
                                                                    ->getSpectatorStatistics();
    REQUIRE(floodStatistics.subscriptionCount == static_cast<size_t>(topicLimit));
    REQUIRE(floodStatistics.refusedSubscriptionCount == static_cast<size_t>(1));

    // an unsubscription frees a place for a new topic
    std::vector<zmq::message_t> leaveFrames;
    leaveFrames.push_back(
        getTextFrame(getSubscriptionText(false, ArenaMessages::getSpectatorTopic(1))));
    REQUIRE(flood.send(leaveFrames, false) == Definitions::SocketStatusType::SENT);
    std::vector<zmq::message_t> joinFrames;
    joinFrames.push_back(
        getTextFrame(getSubscriptionText(true, ArenaMessages::getSpectatorTopic(roomId))));
    REQUIRE(flood.send(joinFrames, false) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor([this]() {
        const SpectatorProxy::SpectatorStatistics spectatorStatistics
            = spectatorProxy->getSpectatorStatistics();
        return spectatorStatistics.unsubscriptionCount == 1
               && spectatorStatistics.subscriptionCount == topicLimit + 1
               && spectatorStatistics.refusedSubscriptionCount == 1;
    }));
}

TEST_CASE_METHOD(TestSpectators,
                 "Proxy forwards a single-frame keyframe to a subscriber of its room only",
                 "[Spectators][testForward]")
{
    // two spectators of two rooms, room 1 is a prefix of room 10 without the terminator
    startProxy();
    std::string nodeEndpoint;
    std::unique_ptr<Socket::Socket> node = openNode(nodeEndpoint);
    sendCommand(SpectatorProxy::CONNECT_COMMAND, nodeEndpoint);
    REQUIRE(waitForNodes(1));
    std::unique_ptr<Socket::Socket> watcherOne = openSpectator();
    std::unique_ptr<Socket::Socket> watcherTen = openSpectator();
    REQUIRE(watcherOne->subscribe(ArenaMessages::getSpectatorTopic(1))
            == Definitions::SocketStatusType::OPENED);
    REQUIRE(watcherTen->subscribe(ArenaMessages::getSpectatorTopic(10))
            == Definitions::SocketStatusType::OPENED);
    std::string subscription;
    REQUIRE(receiveSubscription(*node, subscription));
    REQUIRE(receiveSubscription(*node, subscription));

    // a keyframe of room 10 reaches the watcher of room 10 whole
    std::string received;
    REQUIRE(publishUntilReceived(*node,
                                 *watcherTen,
                                 ArenaMessages::getSpectatorTopic(10),
                                 "Tick 10",
                                 received));
    REQUIRE(received == ArenaMessages::getSpectatorTopic(10) + std::string(1, '\0') + "Tick 10");

    // the watcher of room 1 has nothing: a sentinel of its own room is the first thing that it gets
    REQUIRE(publishUntilReceived(*node,
                                 *watcherOne,
                                 ArenaMessages::getSpectatorTopic(1),
                                 "Tick 1",
                                 received));
    REQUIRE(received == ArenaMessages::getSpectatorTopic(1) + std::string(1, '\0') + "Tick 1");
    REQUIRE(spectatorProxy->getSpectatorStatistics().forwardedCount >= static_cast<size_t>(2));
    REQUIRE(spectatorProxy->getSpectatorStatistics().refusedMultipartCount
            == static_cast<size_t>(0));
}

TEST_CASE_METHOD(
    TestSpectators,
    "Conflated spectator keeps the newest keyframe and a spectator that never reads stalls nobody",
    "[Spectators][testConflate]")
{
    // a conflated spectator, one that never reads and a witness that reads everything, on the same room
    startProxy();
    std::string nodeEndpoint;
    std::unique_ptr<Socket::Socket> node = openNode(nodeEndpoint);
    sendCommand(SpectatorProxy::CONNECT_COMMAND, nodeEndpoint);
    REQUIRE(waitForNodes(1));
    const std::string topic = ArenaMessages::getSpectatorTopic(3);
    std::unique_ptr<Socket::Socket> conflated = openConflatedSpectator(topic);
    std::unique_ptr<Socket::Socket> sleeper = openSpectator();
    REQUIRE(sleeper->subscribe(topic) == Definitions::SocketStatusType::OPENED);
    std::unique_ptr<Socket::Socket> witness = openSpectator();
    REQUIRE(witness->subscribe(topic) == Definitions::SocketStatusType::OPENED);
    std::string subscription;
    REQUIRE(receiveSubscription(*node, subscription));

    // the first keyframe proves that the feed runs to the conflated spectator and to the witness
    std::string received;
    REQUIRE(publishUntilReceived(*node, *conflated, topic, "keyframe 0", received));
    REQUIRE(publishUntilReceived(*node, *witness, topic, "keyframe 0", received));

    // three hundred keyframes with the payload of a room go out without a tick that waits for anybody
    const std::string payload(512, 'x');
    const uint64_t forwardedBefore = spectatorProxy->getSpectatorStatistics().forwardedCount;
    for (uint32_t index = 1; index <= 300; ++index) {
        publish(*node, topic, std::to_string(index) + ":" + payload);
    }
    REQUIRE(TestSupport::waitFor([this, forwardedBefore]() {
        return spectatorProxy->getSpectatorStatistics().forwardedCount >= forwardedBefore + 300;
    }));

    /*
     * NOTE: The conflated pipe of libzmq 4.3.5 loses a message to a leak when its writer meets its reader in the lock.
     * So the conflated spectator is read after the witness got the last keyframe, when the burst has arrived.
     */
    REQUIRE(TestSupport::waitFor([&witness]() {
        std::vector<zmq::message_t> frames;
        while (witness->receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            if (getFrameText(frames.at(0)).find("300:") != std::string::npos) {
                return true;
            }
        }
        return false;
    }));

    // the conflated spectator gets the newest one and then nothing is left
    std::string newest;
    REQUIRE(TestSupport::waitFor([&conflated, &newest]() {
        std::vector<zmq::message_t> frames;
        while (conflated->receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            newest = getFrameText(frames.at(0));
        }
        return newest.find("300:") != std::string::npos;
    }));
    std::vector<zmq::message_t> frames;
    REQUIRE(conflated->receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
}

TEST_CASE_METHOD(TestSpectators,
                 "Multipart message of a node is dropped and counted, the next single frame passes",
                 "[Spectators][testMultipart]")
{
    // a spectator on a room
    startProxy();
    std::string nodeEndpoint;
    std::unique_ptr<Socket::Socket> node = openNode(nodeEndpoint);
    sendCommand(SpectatorProxy::CONNECT_COMMAND, nodeEndpoint);
    REQUIRE(waitForNodes(1));
    std::unique_ptr<Socket::Socket> spectator = openSpectator();
    const std::string topic = ArenaMessages::getSpectatorTopic(5);
    REQUIRE(spectator->subscribe(topic) == Definitions::SocketStatusType::OPENED);
    std::string received;
    REQUIRE(publishUntilReceived(*node, *spectator, topic, "first", received));

    // a message of two frames, the form of the room topic, is refused
    std::vector<zmq::message_t> frames;
    frames.push_back(getTextFrame(topic));
    frames.push_back(getTextFrame("body"));
    REQUIRE(node->send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor(
        [this]() { return spectatorProxy->getSpectatorStatistics().refusedMultipartCount == 1; }));

    // the spectator got none of its frames, the single frame after it arrives alone and whole
    publish(*node, topic, "second");
    bool secondReceived = false;
    REQUIRE(TestSupport::waitFor([&spectator, &secondReceived, &topic]() {
        std::vector<zmq::message_t> received;
        while (spectator->receive(received, true) == Definitions::SocketStatusType::RECEIVED) {
            REQUIRE(received.size() == static_cast<size_t>(1));
            const std::string text = getFrameText(received.at(0));
            REQUIRE(text.find("body") == std::string::npos);
            if (text == topic + std::string(1, '\0') + "second") {
                secondReceived = true;
            }
        }
        return secondReceived;
    }));
    REQUIRE(spectatorProxy->getSpectatorStatistics().refusedMultipartCount
            == static_cast<size_t>(1));
}

TEST_CASE_METHOD(
    TestSpectators,
    "New node is connected with the subscriptions that exist and a dead node is dropped",
    "[Spectators][testNodesComeAndGo]")
{
    // a spectator subscribed before the second node exists
    startProxy();
    std::string firstEndpoint;
    std::unique_ptr<Socket::Socket> firstNode = openNode(firstEndpoint);
    sendCommand(SpectatorProxy::CONNECT_COMMAND, firstEndpoint);
    REQUIRE(waitForNodes(1));
    std::unique_ptr<Socket::Socket> spectator = openSpectator();
    const std::string topic = ArenaMessages::getSpectatorTopic(2);
    REQUIRE(spectator->subscribe(topic) == Definitions::SocketStatusType::OPENED);
    std::string subscription;
    REQUIRE(receiveSubscription(*firstNode, subscription));

    // the second node learns the subscription when the proxy connects to it
    std::string secondEndpoint;
    std::unique_ptr<Socket::Socket> secondNode = openNode(secondEndpoint);
    sendCommand(SpectatorProxy::CONNECT_COMMAND, secondEndpoint);
    REQUIRE(waitForNodes(2));
    REQUIRE(receiveSubscription(*secondNode, subscription));
    REQUIRE(subscription == getSubscriptionText(true, topic));
    std::string received;
    REQUIRE(publishUntilReceived(*secondNode, *spectator, topic, "from two", received));
    REQUIRE_FALSE(received.find("from two") == std::string::npos);

    // a repeated connect adds no second connection
    sendCommand(SpectatorProxy::CONNECT_COMMAND, secondEndpoint);
    sendCommand(SpectatorProxy::CONNECT_COMMAND, firstEndpoint);

    // the first node is dead, its feed is dropped and its publications stay out
    sendCommand(SpectatorProxy::DISCONNECT_COMMAND, firstEndpoint);
    REQUIRE(waitForNodes(1));
    REQUIRE(TestSupport::waitFor([&firstNode, &secondNode, &topic, &spectator]() {
        // the XPUB of the first node saw the proxy leave when it has no subscriber left
        publish(*firstNode, topic, "from one after its death");
        publish(*secondNode, topic, "sentinel");
        std::vector<zmq::message_t> frames;
        while (spectator->receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            const std::string text = getFrameText(frames.at(0));
            REQUIRE(text.find("after its death") == std::string::npos);
            if (text.find("sentinel") != std::string::npos) {
                return true;
            }
        }
        return false;
    }));
    REQUIRE(spectatorProxy->getSpectatorStatistics().nodeCount == static_cast<size_t>(1));

    // a node that was never connected can be dropped without harm and the proxy goes on
    sendCommand(SpectatorProxy::DISCONNECT_COMMAND, "tcp://127.0.0.1:1");
    REQUIRE(waitForNodes(1));
}

TEST_CASE_METHOD(TestSpectators,
                 "Proxy ignores malformed commands and unknown flags",
                 "[Spectators][testMalformedCommands]")
{
    // a command with one frame, with a flag byte of two bytes and with an unknown flag
    startProxy();
    std::vector<zmq::message_t> oneFrame;
    oneFrame.push_back(getTextFrame("tcp://127.0.0.1:1"));
    REQUIRE(commandSocket->send(oneFrame, true) == Definitions::SocketStatusType::SENT);
    std::vector<zmq::message_t> longFlag;
    longFlag.push_back(getTextFrame("ab"));
    longFlag.push_back(getTextFrame("tcp://127.0.0.1:1"));
    REQUIRE(commandSocket->send(longFlag, true) == Definitions::SocketStatusType::SENT);
    sendCommand(9, "tcp://127.0.0.1:1");

    // a valid command after them still works, so the proxy is alive
    std::string nodeEndpoint;
    std::unique_ptr<Socket::Socket> node = openNode(nodeEndpoint);
    sendCommand(SpectatorProxy::CONNECT_COMMAND, nodeEndpoint);
    REQUIRE(waitForNodes(1));
}

TEST_CASE_METHOD(TestSpectators,
                 "Proxy drops what a spectator sends that is no subscription",
                 "[Spectators][testNoise]")
{
    // a raw DEALER-like peer is not possible on a XPUB, a PUB-side peer sends its message as a subscription
    startProxy();
    std::string nodeEndpoint;
    std::unique_ptr<Socket::Socket> node = openNode(nodeEndpoint);
    sendCommand(SpectatorProxy::CONNECT_COMMAND, nodeEndpoint);
    REQUIRE(waitForNodes(1));

    // an XSUB peer whose message starts with a byte above 1 is not forwarded upstream
    Socket::Socket noise(*context, Definitions::SocketType::XSUB, "noise");
    REQUIRE(noise.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(noise.connect(spectatorProxy->getSpectatorEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    std::vector<zmq::message_t> frames;
    frames.push_back(getTextFrame("\x07 not a subscription"));
    REQUIRE(noise.send(frames, true) == Definitions::SocketStatusType::SENT);

    // a real subscription after it still arrives, and it is the first message of the node
    std::vector<zmq::message_t> subscriptionFrames;
    subscriptionFrames.push_back(getTextFrame(getSubscriptionText(true, "spectate.9.")));
    REQUIRE(noise.send(subscriptionFrames, true) == Definitions::SocketStatusType::SENT);
    std::string subscription;
    REQUIRE(receiveSubscription(*node, subscription));
    REQUIRE(subscription == getSubscriptionText(true, "spectate.9."));
}

TEST_CASE_METHOD(TestSpectators,
                 "Room node feeds spectators only while somebody subscribed and with the delay",
                 "[Spectators][testRoomNodeFeed]")
{
    // an open room node without a lobby, its spectator XPUB behind the proxy
    RoomSimulation::RoomNodeConfiguration roomNodeConfiguration;
    roomNodeConfiguration.nodeId = 1;
    roomNodeConfiguration.commandEndpoint = TestSupport::getWildcardEndpoint();
    roomNodeConfiguration.snapshotEndpoint = TestSupport::getWildcardEndpoint();
    roomNodeConfiguration.spectatorEndpoint = TestSupport::getWildcardEndpoint();
    roomNodeConfiguration.advertisedAddress = "127.0.0.1";
    roomNodeConfiguration.roomCapacity = 4;
    RoomServer::RoomServer roomServer(*context, hostClock, "room node", roomNodeConfiguration);
    REQUIRE(roomServer.start());
    startProxy();
    sendCommand(SpectatorProxy::CONNECT_COMMAND, roomServer.getSpectatorEndpoint());
    REQUIRE(waitForNodes(1));

    // a player joins and keeps its session open, the time of the request bounds the tick of the room
    Socket::Socket session(*context, Definitions::SocketType::DEALER, "session");
    REQUIRE(session.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(session.connect(roomServer.getCommandEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    const ArenaMessages::JoinRequest joinRequest(ArenaDefinitions::ARENA_PROTOCOL_VERSION,
                                                 0,
                                                 "Ada",
                                                 {},
                                                 std::vector<uint8_t>(ArenaSettings::SESSION_ID_SIZE,
                                                                      0x42));
    const Envelope::Envelope joinEnvelope(ArenaDefinitions::fromArenaMessageType(
                                              ArenaDefinitions::ArenaMessageType::JOIN_REQUEST),
                                          1,
                                          hostClock.getWallTime(),
                                          joinRequest.getBytes());
    std::vector<zmq::message_t> joinFrames;
    joinFrames.emplace_back(joinEnvelope.getBytes().data(), joinEnvelope.getBytes().size());
    const std::chrono::milliseconds joinTime = hostClock.getTime();
    REQUIRE(session.send(joinFrames, true) == Definitions::SocketStatusType::SENT);
    heartbeatTime = joinTime;
    ArenaMessages::JoinResult joinResult;
    REQUIRE(TestSupport::waitFor([&session, &joinResult]() {
        std::vector<zmq::message_t> frames;
        while (session.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            Envelope::Envelope envelope;
            if (frames.size() == 1
                && Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(0).data()),
                                          frames.at(0).size(),
                                          envelope)
                       == Definitions::MessageStatusType::DECODED
                && envelope.getMessageType()
                       == ArenaDefinitions::fromArenaMessageType(
                           ArenaDefinitions::ArenaMessageType::JOIN_RESPONSE)) {
                const ArenaMessages::JoinResponse joinResponse(envelope.getBody().data(),
                                                               envelope.getBody().size());
                joinResult = joinResponse.getJoinResult();
                return true;
            }
        }
        return false;
    }));
    REQUIRE(joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);

    // nobody watches while the room runs past the delay and a spectator interval: the node publishes nothing
    static constexpr uint64_t unwatchedTickCount = ArenaSettings::SPECTATOR_DELAY_TICKS
                                                   + ArenaSettings::SPECTATOR_INTERVAL_TICKS;
    uint64_t newestTick = 0;
    REQUIRE(TestSupport::waitFor([this, &session, &newestTick]() {
        readSession(session, newestTick);
        return newestTick > unwatchedTickCount;
    }));
    REQUIRE(roomServer.getRoomServerStatistics().simulationStatistics.spectatorFrameCount
            == static_cast<size_t>(0));
    REQUIRE(roomServer.getRoomServerStatistics().simulationStatistics.watchedRoomCount
            == static_cast<size_t>(0));

    // a spectator subscribes, the room is watched and a delayed keyframe arrives
    const uint64_t subscribedTick = newestTick;
    const std::string topic = ArenaMessages::getSpectatorTopic(joinResult.roomId);
    std::unique_ptr<Socket::Socket> spectator = openConflatedSpectator(topic);
    std::vector<std::string> texts;
    REQUIRE(receiveText(*spectator, texts));
    const std::chrono::milliseconds receiveTime = hostClock.getTime();
    REQUIRE(texts.size() == static_cast<size_t>(1));
    REQUIRE(texts.at(0).rfind(topic + std::string(1, '\0'), 0) == static_cast<size_t>(0));
    REQUIRE(roomServer.getRoomServerStatistics().simulationStatistics.watchedRoomCount
            == static_cast<size_t>(1));
    const std::string envelopeText = texts.at(0).substr(topic.size() + 1);
    Envelope::Envelope spectatorEnvelope;
    REQUIRE(Envelope::readEnvelope(reinterpret_cast<const uint8_t *>(envelopeText.data()),
                                   envelopeText.size(),
                                   spectatorEnvelope)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(spectatorEnvelope.getMessageType()
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::SPECTATOR_KEYFRAME));
    const ArenaMessages::KeyframeMessage keyframe(spectatorEnvelope.getBody().data(),
                                                  spectatorEnvelope.getBody().size());
    REQUIRE(keyframe.getValid());
    REQUIRE(keyframe.getAcknowledgedSequence() == static_cast<size_t>(0));

    /*
     * The keyframe was built at a room tick that is not below the tick that the session saw before the subscription.
     * Nor is it above the tick that the room can have reached at the receive, one tick for each period since the join.
     * The bound adds one tick that was due at the join and the catch-up ticks of a late wake-up.
     * The state of the keyframe is SPECTATOR_DELAY_TICKS older than the tick that built it.
     * An undelayed state would break the upper bound, a stale one the lower bound.
     */
    const uint64_t elapsedTickCount = static_cast<uint64_t>((receiveTime - joinTime)
                                                            / ArenaSettings::TICK_PERIOD_MSEC);
    REQUIRE(keyframe.getTick() + ArenaSettings::SPECTATOR_DELAY_TICKS >= subscribedTick);
    REQUIRE(keyframe.getTick() + ArenaSettings::SPECTATOR_DELAY_TICKS
            <= joinResult.tick + elapsedTickCount + 1 + ArenaSettings::MAXIMUM_CATCH_UP_TICKS);

    // the spectator leaves and the room is not watched any more
    REQUIRE(spectator->unsubscribe(topic) == Definitions::SocketStatusType::OPENED);
    REQUIRE(TestSupport::waitFor([this, &roomServer, &session, &newestTick]() {
        readSession(session, newestTick);
        return roomServer.getRoomServerStatistics().simulationStatistics.watchedRoomCount
               == static_cast<size_t>(0);
    }));

    // the feed stays off for two spectator intervals
    const uint64_t spectatorFrameCount = roomServer.getRoomServerStatistics()
                                             .simulationStatistics.spectatorFrameCount;
    const uint64_t unsubscribedTick = newestTick;
    REQUIRE(TestSupport::waitFor([this, &session, &newestTick, unsubscribedTick]() {
        readSession(session, newestTick);
        return newestTick > unsubscribedTick + 2 * ArenaSettings::SPECTATOR_INTERVAL_TICKS;
    }));
    REQUIRE(roomServer.getRoomServerStatistics().simulationStatistics.spectatorFrameCount
            == spectatorFrameCount);
    roomServer.stop();
}
