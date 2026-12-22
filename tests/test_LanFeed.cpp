#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zmq.hpp>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/LanFeed.h"
#include "../apps/arena/include/LanViewer.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"
#include "../security/include/Crypto.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestLanFeed
{
public:
    /*
     * LAN feed test fixture: an XPUB that plays the snapshot PUB of a room node, a feed on a group of the loopback.
     * The room id is random, so a datagram of another run on the same group and port belongs to another room.
     */
    TestLanFeed()
        : hostClock()
        , context(nullptr)
        , upstreamEndpoint(TestSupport::getUniqueInprocEndpoint("lan-upstream"))
        , feedEndpoint(Endpoint::getMulticastEndpoint(Definitions::TransportType::UDP,
                                                      Settings::LOOPBACK_ADDRESS,
                                                      testGroup,
                                                      testPort))
        , roomId(getRandomRoomId())
        , topic(ArenaMessages::getRoomTopic(roomId))
        , upstreamSocket(nullptr)
        , lanFeed(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize the XPUB that plays the room node, it reports the subscription of the feed
        this->upstreamSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::XPUB, "test-room-node"));
        REQUIRE(this->upstreamSocket->open(SocketOptions::SocketOptions())
                == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->upstreamSocket->bind(this->upstreamEndpoint)
                == Definitions::SocketStatusType::BOUND);

        // initialize the feed with a recovery ROUTER on a wildcard port
        LanFeed::LanFeedConfiguration lanFeedConfiguration;
        lanFeedConfiguration.upstreamEndpoint = this->upstreamEndpoint;
        lanFeedConfiguration.feedEndpoint = this->feedEndpoint;
        lanFeedConfiguration.recoveryEndpoint = TestSupport::getWildcardEndpoint();
        this->lanFeed.reset(
            new LanFeed::LanFeed(*this->context, this->hostClock, "lanfeed", lanFeedConfiguration));
        REQUIRE(this->lanFeed->start());

        // the feed subscribes to the room topics before the test publishes
        REQUIRE(TestSupport::waitFor([this]() {
            std::vector<zmq::message_t> frames;
            return this->upstreamSocket->receive(frames, true)
                       == Definitions::SocketStatusType::RECEIVED
                   && frames.at(0).to_string()
                          == "\x01" + std::string(ArenaDefinitions::ROOM_TOPIC_PREFIX);
        }));
    }
    ~TestLanFeed()
    {
        // stop the feed and close the sockets before the context
        this->lanFeed.reset(nullptr);
        this->upstreamSocket.reset(nullptr);

        // close context after every socket of the test
        this->context.reset(nullptr);
    }

    /*
     * Get a random room id above zero.
     */
    [[nodiscard]] static uint32_t getRandomRoomId()
    {
        // four random bytes, the high bit cleared and one added
        const std::vector<uint8_t> randomBytes = Crypto::getRandomBytes(sizeof(uint32_t));
        REQUIRE(randomBytes.size() == sizeof(uint32_t));
        const uint32_t randomValue = static_cast<uint32_t>(randomBytes.at(0))
                                     | static_cast<uint32_t>(randomBytes.at(1)) << 8
                                     | static_cast<uint32_t>(randomBytes.at(2)) << 16
                                     | static_cast<uint32_t>(randomBytes.at(3) & 0x7F) << 24;
        return randomValue + 1;
    }

    /*
     * Create a viewer of the room of the test that asks a recovery ROUTER.
     */
    [[nodiscard]] std::unique_ptr<LanViewer::LanViewer> createLanViewer(
        const std::string_view name, const std::string &recoveryEndpoint)
    {
        // configuration of the test
        LanViewer::LanViewerConfiguration lanViewerConfiguration;
        lanViewerConfiguration.feedEndpoint = this->feedEndpoint;
        lanViewerConfiguration.recoveryEndpoint = recoveryEndpoint;
        lanViewerConfiguration.roomId = this->roomId;

        // expose the object under test to its owner
        return std::unique_ptr<LanViewer::LanViewer>(
            new LanViewer::LanViewer(*this->context, this->hostClock, name, lanViewerConfiguration));
    }

    /*
     * Publish an envelope of the room topic upstream.
     */
    void publish(const ArenaDefinitions::ArenaMessageType arenaMessageType,
                 const uint64_t sequence,
                 const std::vector<uint8_t> &body,
                 const std::chrono::milliseconds sentTime = StartWallTime)
    {
        // topic frame and envelope frame, as the simulation of a room node sends them
        const Envelope::Envelope envelope(ArenaDefinitions::fromArenaMessageType(arenaMessageType),
                                          sequence,
                                          sentTime,
                                          body);
        REQUIRE(envelope.getValid());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(this->topic.data(), this->topic.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(this->upstreamSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Publish a room keyframe of a tick with the number of pickups.
     */
    void publishKeyframe(const uint64_t sequence,
                         const uint64_t tick,
                         const size_t pickupCount,
                         const std::chrono::milliseconds sentTime = StartWallTime)
    {
        // pickups that can be taken, in rising id order
        std::vector<ArenaMessages::EntityState> entityStates(pickupCount);
        for (size_t index = 0; index < pickupCount; ++index) {
            entityStates.at(index).entityId = static_cast<uint16_t>(index + 1);
            entityStates.at(index).entityKindType = ArenaDefinitions::EntityKindType::PICKUP;
            entityStates.at(index).directionType = ArenaDefinitions::DirectionType::NORTH;
            entityStates.at(index).entityFlags = ArenaDefinitions::ENTITY_ALIVE;
        }
        const ArenaMessages::KeyframeMessage keyframeMessage(tick, 0, entityStates);
        REQUIRE(keyframeMessage.getValid());
        publish(ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME,
                sequence,
                keyframeMessage.getBytes(),
                sentTime);
    }

    /*
     * Publish a room delta of a tick against the keyframe of the base tick that takes the first pickup.
     */
    void publishDelta(const uint64_t sequence, const uint64_t tick, const uint64_t baseTick)
    {
        // the first pickup is taken
        ArenaMessages::EntityChange entityChange;
        entityChange.entityId = 1;
        entityChange.changeMask = ArenaDefinitions::CHANGE_FLAGS;
        const ArenaMessages::DeltaMessage deltaMessage(tick, baseTick, 0, {entityChange});
        REQUIRE(deltaMessage.getValid());
        publish(ArenaDefinitions::ArenaMessageType::ROOM_DELTA, sequence, deltaMessage.getBytes());
    }

    /*
     * Publish keyframes until the viewer received one, the bind of udp returns before the socket exists.
     * Get the next free sequence, every keyframe has its sequence as its tick.
     */
    [[nodiscard]] uint64_t publishUntilReceived(const LanViewer::LanViewer &lanViewer)
    {
        // one keyframe a round
        uint64_t sequence = 0;
        REQUIRE(TestSupport::waitFor([this, &lanViewer, &sequence]() {
            ++sequence;
            publishKeyframe(sequence, sequence, PickupCount);
            return lanViewer.getLanViewerStatistics().receivedCount > 0;
        }));
        return sequence + 1;
    }

    // delete copy and move operators
    TestLanFeed(const TestLanFeed &other) = delete;
    TestLanFeed &operator=(const TestLanFeed &other) = delete;
    TestLanFeed(TestLanFeed &&other) noexcept = delete;
    TestLanFeed &operator=(TestLanFeed &&other) noexcept = delete;

protected:
    static constexpr std::string_view testGroup = "239.192.20.251"; // group apart from the programs
    static constexpr uint16_t testPort = 5663; // UDP port apart from the programs
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms;                   // wall time of the envelopes
    static constexpr size_t PickupCount = 6; // pickups of a keyframe of the test

protected:
    HostClock::HostClock hostClock;                 // clock of the feed and the viewers
    std::unique_ptr<Context::Context> context;      // context of the test
    const std::string upstreamEndpoint;             // inproc endpoint of the room node XPUB
    const std::string feedEndpoint;                 // udp:// endpoint of the test group
    const uint32_t roomId;                          // room of the test
    const std::string topic;                        // room topic and group
    std::unique_ptr<Socket::Socket> upstreamSocket; // XPUB that plays the room node
    std::unique_ptr<LanFeed::LanFeed> lanFeed;      // feed under test
};

TEST_CASE_METHOD(TestLanFeed,
                 "Feed counts a snapshot above the datagram payload and never sends it",
                 "[LanFeed][testDatagramCap]")
{
    // initialize a viewer that hears the feed
    std::unique_ptr<LanViewer::LanViewer> lanViewer
        = createLanViewer("viewer", lanFeed->getRecoveryEndpoint());
    REQUIRE(lanViewer->start());
    const uint64_t sequence = publishUntilReceived(*lanViewer);

    // a keyframe of 160 pickups takes more than 1472 bytes, the next small one goes out
    static constexpr size_t largePickupCount = 160;
    publishKeyframe(sequence, sequence, largePickupCount);
    publishKeyframe(sequence + 1, sequence + 1, PickupCount);
    REQUIRE(TestSupport::waitFor([&lanViewer, sequence]() {
        return lanViewer->getLanViewerStatistics().shownTick == sequence + 1;
    }));

    // the large one was counted, kept for the recoveries and never reached the group
    const LanFeed::LanFeedStatistics lanFeedStatistics = lanFeed->getLanFeedStatistics();
    REQUIRE(lanFeedStatistics.oversizeCount == static_cast<uint64_t>(1));
    REQUIRE(lanFeedStatistics.receivedCount
            == lanFeedStatistics.sentCount + lanFeedStatistics.oversizeCount
                   + lanFeedStatistics.droppedCount);
    REQUIRE(lanFeedStatistics.newestTick == sequence + 1);
    const LanViewer::LanViewerStatistics lanViewerStatistics = lanViewer->getLanViewerStatistics();
    REQUIRE(lanViewerStatistics.gapCount == static_cast<uint64_t>(1));
    REQUIRE(lanViewerStatistics.pickupCount == PickupCount);

    // close
    lanViewer->stop();
}

TEST_CASE_METHOD(TestLanFeed,
                 "Viewer finds a gap by the sequence and recovers the state of the feed over TCP",
                 "[LanFeed][testGapRecovery]")
{
    // initialize a viewer that hears the feed and waits for its start recovery
    std::unique_ptr<LanViewer::LanViewer> lanViewer
        = createLanViewer("viewer", lanFeed->getRecoveryEndpoint());
    REQUIRE(lanViewer->start());
    const uint64_t sequence = publishUntilReceived(*lanViewer);
    REQUIRE(TestSupport::waitFor(
        [&lanViewer]() { return lanViewer->getLanViewerStatistics().recoveryCount > 0; }));

    // a keyframe and the delta of the next tick arrive, the delta behind them never left the room node
    const uint64_t keyframeTick = sequence;
    publishKeyframe(sequence, keyframeTick, PickupCount);
    publishDelta(sequence + 1, keyframeTick + 1, keyframeTick);
    const uint64_t recoveriesBefore = lanViewer->getLanViewerStatistics().recoveryCount;

    // the feed never falls silent behind the gap, so only the gap can ask it for its state
    uint64_t offset = 2;
    REQUIRE(TestSupport::waitFor(
        [this, &lanViewer, &offset, sequence, keyframeTick, recoveriesBefore]() {
            ++offset;
            publishDelta(sequence + offset, keyframeTick + offset, keyframeTick);
            return lanViewer->getLanViewerStatistics().recoveryCount > recoveriesBefore;
        }));
    REQUIRE(TestSupport::waitFor([&lanViewer, keyframeTick, offset]() {
        return lanViewer->getLanViewerStatistics().shownTick == keyframeTick + offset;
    }));
    const LanViewer::LanViewerStatistics lanViewerStatistics = lanViewer->getLanViewerStatistics();
    REQUIRE(lanViewerStatistics.gapCount == static_cast<uint64_t>(1));
    REQUIRE(lanViewerStatistics.missingCount == static_cast<uint64_t>(1));
    REQUIRE(lanViewerStatistics.pickupCount == PickupCount - 1);
    REQUIRE(lanViewerStatistics.staleCount == static_cast<uint64_t>(0));

    // close
    lanViewer->stop();
}

TEST_CASE_METHOD(TestLanFeed,
                 "Viewer follows a restarted room whose first datagram was lost",
                 "[LanFeed][testLostRestart]")
{
    // initialize a viewer that shows a room far behind its first datagram
    std::unique_ptr<LanViewer::LanViewer> lanViewer
        = createLanViewer("viewer", lanFeed->getRecoveryEndpoint());
    REQUIRE(lanViewer->start());
    const uint64_t sequence = publishUntilReceived(*lanViewer) + 100;
    publishKeyframe(sequence, sequence, PickupCount);
    REQUIRE(TestSupport::waitFor([&lanViewer, sequence]() {
        return lanViewer->getLanViewerStatistics().shownTick == sequence;
    }));

    // an older datagram of the same room changes nothing
    publishKeyframe(sequence - 1, 2, PickupCount - 1);
    publishDelta(sequence + 1, sequence + 1, sequence);
    REQUIRE(TestSupport::waitFor([&lanViewer, sequence]() {
        return lanViewer->getLanViewerStatistics().shownTick == sequence + 1;
    }));

    // the room starts again and its sequence 1 is lost, the later sent time of sequence 2 shows the new match
    publishKeyframe(2, 2, PickupCount - 1, StartWallTime + 1s);
    REQUIRE(TestSupport::waitFor(
        [&lanViewer]() { return lanViewer->getLanViewerStatistics().shownTick == 2; }));
    publishKeyframe(3, 3, PickupCount - 2, StartWallTime + 2s);
    REQUIRE(TestSupport::waitFor(
        [&lanViewer]() { return lanViewer->getLanViewerStatistics().shownTick == 3; }));
    REQUIRE(lanViewer->getLanViewerStatistics().pickupCount == PickupCount - 2);

    // close
    lanViewer->stop();
}

TEST_CASE_METHOD(TestLanFeed,
                 "Viewer asks again when a recovery request gets no answer in time",
                 "[LanFeed][testUnansweredRecovery]")
{
    // initialize a ROUTER that reads no request
    Socket::Socket silentSocket(*context, Definitions::SocketType::ROUTER, "test-silent-feed");
    REQUIRE(silentSocket.open(SocketOptions::SocketOptions())
            == Definitions::SocketStatusType::OPENED);
    REQUIRE(silentSocket.bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);

    // the viewer gives the request of its start up after the recovery timeout and sends the next one
    std::unique_ptr<LanViewer::LanViewer> lanViewer
        = createLanViewer("viewer", silentSocket.getLastEndpoint());
    REQUIRE(lanViewer->start());
    REQUIRE(TestSupport::waitFor(
        [&lanViewer]() { return lanViewer->getLanViewerStatistics().requestCount == 2; }));
    REQUIRE(lanViewer->getLanViewerStatistics().recoveryCount == static_cast<uint64_t>(0));

    // close
    lanViewer->stop();
    silentSocket.close();
}

TEST_CASE_METHOD(TestLanFeed,
                 "Late viewer gets the keyframe that it missed from the recovery ROUTER",
                 "[LanFeed][testLateJoin]")
{
    // a keyframe goes out before any viewer listens
    publishKeyframe(1, 60, PickupCount);
    REQUIRE(TestSupport::waitFor(
        [this]() { return lanFeed->getLanFeedStatistics().newestTick == 60; }));

    // the late viewer asks at its start, then a delta of that keyframe applies on top of it
    std::unique_ptr<LanViewer::LanViewer> lanViewer
        = createLanViewer("late-viewer", lanFeed->getRecoveryEndpoint());
    REQUIRE(lanViewer->start());
    REQUIRE(TestSupport::waitFor(
        [&lanViewer]() { return lanViewer->getLanViewerStatistics().shownTick == 60; }));
    uint64_t sequence = 2;
    REQUIRE(TestSupport::waitFor([this, &lanViewer, &sequence]() {
        publishDelta(sequence, 60 + sequence, 60);
        ++sequence;
        return lanViewer->getLanViewerStatistics().shownTick > 60;
    }));
    const LanViewer::LanViewerStatistics lanViewerStatistics = lanViewer->getLanViewerStatistics();
    REQUIRE(lanViewerStatistics.recoveryCount >= static_cast<uint64_t>(1));
    REQUIRE(lanViewerStatistics.pickupCount == PickupCount - 1);

    // a silence of the feed gets one more request and no more
    const uint64_t requestsBefore = lanViewer->getLanViewerStatistics().requestCount;
    REQUIRE(TestSupport::waitFor([&lanViewer, requestsBefore]() {
        return lanViewer->getLanViewerStatistics().requestCount == requestsBefore + 1;
    }));
    std::this_thread::sleep_for(ArenaSettings::FEED_SILENCE_MSEC * 3);
    REQUIRE(lanViewer->getLanViewerStatistics().requestCount == requestsBefore + 1);

    // close
    lanViewer->stop();
}

TEST_CASE_METHOD(TestLanFeed,
                 "Recovery ROUTER answers a room topic with its state and refuses another request",
                 "[LanFeed][testRecoveryRequest]")
{
    // initialize a DEALER that asks like a viewer
    Socket::Socket dealerSocket(*context, Definitions::SocketType::DEALER, "test-viewer");
    REQUIRE(dealerSocket.open(SocketOptions::SocketOptions())
            == Definitions::SocketStatusType::OPENED);
    REQUIRE(dealerSocket.connect(lanFeed->getRecoveryEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    const auto askFeed = [&dealerSocket](const std::string &request,
                                         std::vector<zmq::message_t> &answerFrames) {
        std::vector<zmq::message_t> requestFrames;
        requestFrames.emplace_back(request.data(), request.size());
        REQUIRE(dealerSocket.send(requestFrames, false) == Definitions::SocketStatusType::SENT);
        return TestSupport::waitFor([&dealerSocket, &answerFrames]() {
            return dealerSocket.receive(answerFrames, true)
                   == Definitions::SocketStatusType::RECEIVED;
        });
    };

    // a room without a state gets its topic alone
    std::vector<zmq::message_t> answerFrames;
    REQUIRE(askFeed(topic, answerFrames));
    REQUIRE(answerFrames.size() == static_cast<size_t>(1));
    REQUIRE(answerFrames.at(0).to_string() == topic);

    // a keyframe, a delta of it and a roster are the state, in the order in which a viewer applies them
    publishKeyframe(1, 80, PickupCount);
    publishDelta(2, 81, 80);
    const ArenaMessages::RosterMessage rosterMessage(81, {{1, "ada", 3}});
    REQUIRE(rosterMessage.getValid());
    publish(ArenaDefinitions::ArenaMessageType::ROSTER, 3, rosterMessage.getBytes());
    REQUIRE(TestSupport::waitFor(
        [this]() { return lanFeed->getLanFeedStatistics().receivedCount == 3; }));
    REQUIRE(askFeed(topic, answerFrames));
    REQUIRE(answerFrames.size() == static_cast<size_t>(4));
    const std::vector<uint16_t> expectedTypes(
        {ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME),
         ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::ROOM_DELTA),
         ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::ROSTER)});
    for (size_t index = 0; index < expectedTypes.size(); ++index) {
        const Envelope::Envelope envelope(answerFrames.at(index + 1).data<uint8_t>(),
                                          answerFrames.at(index + 1).size());
        REQUIRE(envelope.getValid());
        REQUIRE(envelope.getMessageType() == expectedTypes.at(index));
    }

    // a spectator topic is no room topic, the ROUTER counts it and the next answer is that of the next request
    const std::string spectatorTopic = ArenaMessages::getSpectatorTopic(roomId);
    std::vector<zmq::message_t> refusedFrames;
    refusedFrames.emplace_back(spectatorTopic.data(), spectatorTopic.size());
    REQUIRE(dealerSocket.send(refusedFrames, false) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor(
        [this]() { return lanFeed->getLanFeedStatistics().refusedRequestCount == 1; }));
    REQUIRE(askFeed(topic, answerFrames));
    REQUIRE(answerFrames.at(0).to_string() == topic);
    const LanFeed::LanFeedStatistics lanFeedStatistics = lanFeed->getLanFeedStatistics();
    REQUIRE(lanFeedStatistics.unknownRoomCount == static_cast<uint64_t>(1));
    REQUIRE(lanFeedStatistics.recoveryCount == static_cast<uint64_t>(2));
    REQUIRE(lanFeedStatistics.refusedRequestCount == static_cast<uint64_t>(1));
    REQUIRE(lanFeedStatistics.roomCount == static_cast<uint64_t>(1));

    // close
    dealerSocket.close();
}
