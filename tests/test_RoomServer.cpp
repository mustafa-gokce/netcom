#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/RoomServer.h"
#include "../apps/arena/include/SnapshotBuilder.h"
#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../security/include/Crypto.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/KeyStore.h"
#include "../security/include/TokenAuthority.h"
#include "../tests/MockClock.h"
#include "../tests/MockPlayer.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace netcom;
using namespace std::chrono_literals;

namespace {

/*
 * Room topic as a subscriber sees it.
 */
struct RoomTopicView
{
    uint64_t messageCount = 0;  // messages read
    uint64_t lastRequestId = 0; // topic sequence of the latest message
    uint64_t lastTick = 0;      // tick of the latest keyframe or delta
    uint64_t keyframeTick = 0;  // tick of the latest keyframe
    uint64_t baseTick = 0;      // keyframe tick that the latest delta is based on
    ArenaDefinitions::ArenaMessageType lastSnapshotType
        = ArenaDefinitions::ArenaMessageType::UNKNOWN; // type of the latest keyframe or delta
};

/*
 * Read every waiting message of the room topic into the view.
 */
void readRoomTopic(Socket::Socket &subscriber,
                   const std::string &topic,
                   RoomTopicView &roomTopicView)
{
    // receive without blocking
    std::vector<zmq::message_t> frames;
    while (subscriber.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
        // message is the topic and one envelope with the topic sequence as request id
        Envelope::Envelope envelope;
        REQUIRE(frames.size() == static_cast<size_t>(2));
        REQUIRE(frames.at(0).to_string() == topic);
        REQUIRE(Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                       frames.at(1).size(),
                                       envelope)
                == Definitions::MessageStatusType::DECODED);
        ++roomTopicView.messageCount;
        roomTopicView.lastRequestId = envelope.getRequestId();

        // a keyframe is the base of the next deltas
        const ArenaDefinitions::ArenaMessageType arenaMessageType
            = ArenaDefinitions::toArenaMessageType(envelope.getMessageType());
        if (arenaMessageType == ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME) {
            const ArenaMessages::KeyframeMessage keyframeMessage(envelope.getBody().data(),
                                                                 envelope.getBody().size());
            REQUIRE(keyframeMessage.getValid());
            roomTopicView.keyframeTick = keyframeMessage.getTick();
            roomTopicView.lastTick = keyframeMessage.getTick();
            roomTopicView.lastSnapshotType = arenaMessageType;
        }

        // a delta names its base
        if (arenaMessageType == ArenaDefinitions::ArenaMessageType::ROOM_DELTA) {
            const ArenaMessages::DeltaMessage deltaMessage(envelope.getBody().data(),
                                                           envelope.getBody().size());
            REQUIRE(deltaMessage.getValid());
            roomTopicView.baseTick = deltaMessage.getBaseTick();
            roomTopicView.lastTick = deltaMessage.getTick();
            roomTopicView.lastSnapshotType = arenaMessageType;
        }
    }
}

/*
 * Read the node reports that the lobby received, keep the latest one, get false when none waited.
 */
[[nodiscard]] bool receiveNodeStatus(Socket::Socket &lobby, ArenaMessages::NodeStatus &nodeStatus)
{
    // receive without blocking
    bool received = false;
    std::vector<zmq::message_t> frames;
    while (lobby.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
        // message is the routing id of the node and one envelope with a report
        Envelope::Envelope envelope;
        REQUIRE(frames.size() == static_cast<size_t>(2));
        REQUIRE(Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                       frames.at(1).size(),
                                       envelope)
                == Definitions::MessageStatusType::DECODED);
        REQUIRE(envelope.getMessageType()
                == ArenaDefinitions::fromArenaMessageType(
                    ArenaDefinitions::ArenaMessageType::NODE_REPORT));
        const ArenaMessages::NodeReport nodeReport(envelope.getBody().data(),
                                                   envelope.getBody().size());
        REQUIRE(nodeReport.getValid());
        nodeStatus = nodeReport.getNodeStatus();
        received = true;
    }
    return received;
}

} // namespace

class TestRoomServer
{
public:
    /*
     * Room server test fixture.
     */
    TestRoomServer()
        : context()
        , mockClock(1000ms, 1700000000000ms)
        , clockGate()
        , gateClock(mockClock, clockGate)
        , roomNodeConfiguration()
        , roomServer(nullptr)
    {
        // initialize the configuration of a node without lobby and without CURVE on in-process endpoints
        this->roomNodeConfiguration.nodeId = 1;
        this->roomNodeConfiguration.commandEndpoint = TestSupport::getUniqueInprocEndpoint(
            "room-command");
        this->roomNodeConfiguration.snapshotEndpoint = TestSupport::getUniqueInprocEndpoint(
            "room-snapshot");
        this->roomNodeConfiguration.spectatorEndpoint = TestSupport::getUniqueInprocEndpoint(
            "room-spectator");
        this->roomNodeConfiguration.advertisedAddress = "127.0.0.1";
        this->roomNodeConfiguration.seed = 11;
        this->roomNodeConfiguration.roomCapacity = 4;
        this->roomNodeConfiguration.maximumRoomCount = 4;
    }
    ~TestRoomServer()
    {
        // close the room node before the context goes
        this->roomServer.reset(nullptr);
    }

    /*
     * Start the room node with the configuration of the fixture.
     */
    void startServer(const std::string &name = "room")
    {
        // the node starts its simulation, its threads read the clock through the gate
        this->roomServer.reset(
            new RoomServer::RoomServer(context, gateClock, name, roomNodeConfiguration));
        REQUIRE(this->roomServer->start());
    }

    /*
     * Get the statistics of the node.
     */
    [[nodiscard]] RoomServer::RoomServerStatistics getStatistics() const
    {
        // expose the counters
        return this->roomServer->getRoomServerStatistics();
    }

    /*
     * Run the ticks of the room node, up to the catch-up ticks of one wake-up at a time.
     * A node that ran every due tick before runs exactly the ticks of the count.
     */
    void advanceTicks(const size_t tickCount)
    {
        // every period of the clock is one tick, a wake-up runs up to the catch-up ticks
        size_t remainingCount = tickCount;
        while (remainingCount > 0) {
            const size_t stepCount = std::min(remainingCount,
                                              static_cast<size_t>(
                                                  ArenaSettings::MAXIMUM_CATCH_UP_TICKS));
            const uint64_t expectedTickCount = this->getStatistics().simulationStatistics.tickCount
                                               + stepCount;
            mockClock.advanceTime(ArenaSettings::TICK_PERIOD_MSEC * static_cast<int64_t>(stepCount));
            REQUIRE(TestSupport::waitFor([this, expectedTickCount]() {
                return this->getStatistics().simulationStatistics.tickCount >= expectedTickCount;
            }));
            remainingCount -= stepCount;
        }
    }

    /*
     * Move the clock by a step each time the condition fails, up to the test wait timeout.
     */
    [[nodiscard]] bool waitForClock(const std::chrono::milliseconds step,
                                    const std::function<bool()> &condition)
    {
        // check, then move the clock once the simulation ran a tick of the last step
        uint64_t stepTickCount = this->getStatistics().simulationStatistics.tickCount;
        bool stepTaken = false;
        return TestSupport::waitFor([this, step, &condition, &stepTickCount, &stepTaken]() {
            if (condition()) {
                return true;
            }
            const uint64_t tickCount = this->getStatistics().simulationStatistics.tickCount;
            if (stepTaken && tickCount == stepTickCount) {
                return false;
            }
            stepTickCount = tickCount;
            stepTaken = true;
            mockClock.advanceTime(step);
            return false;
        });
    }

    /*
     * Join a player to the room of the id and require that it got a seat.
     */
    [[nodiscard]] ArenaMessages::JoinResult getJoinedPlayer(MockPlayer::MockPlayer &player,
                                                            const std::string &name,
                                                            const uint32_t roomId)
    {
        // open join and its answer
        const uint64_t requestId = player.sendJoin(ArenaDefinitions::ARENA_PROTOCOL_VERSION,
                                                   roomId,
                                                   name);
        uint64_t answeredRequestId = 0;
        const ArenaMessages::JoinResult joinResult = player.getJoinResult(answeredRequestId);
        REQUIRE(answeredRequestId == requestId);
        REQUIRE(joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
        REQUIRE_FALSE(joinResult.entityId == static_cast<uint16_t>(0));
        return joinResult;
    }

    /*
     * Get the status of the answer to a join.
     */
    [[nodiscard]] ArenaDefinitions::ArenaStatusType getJoinStatus(MockPlayer::MockPlayer &player,
                                                                  const uint8_t version,
                                                                  const uint32_t roomId,
                                                                  const std::string &name)
    {
        // send the join and wait for the answer to this request
        const uint64_t requestId = player.sendJoin(version, roomId, name);
        uint64_t answeredRequestId = 0;
        const ArenaMessages::JoinResult joinResult = player.getJoinResult(answeredRequestId);
        REQUIRE(answeredRequestId == requestId);
        return joinResult.arenaStatusType;
    }

    /*
     * Send texts as the frames of one message without waiting and get the status of the send.
     */
    [[nodiscard]] static Definitions::SocketStatusType sendTexts(
        Socket::Socket &socket, const std::vector<std::string> &texts)
    {
        // one frame of each text
        std::vector<zmq::message_t> frames;
        std::for_each(texts.cbegin(), texts.cend(), [&frames](const std::string &text) {
            // copy the text
            frames.emplace_back(text.data(), text.size());
        });
        return socket.send(frames, true);
    }

    // delete copy and move operators
    TestRoomServer(const TestRoomServer &other) = delete;
    TestRoomServer &operator=(const TestRoomServer &other) = delete;
    TestRoomServer(TestRoomServer &&other) noexcept = delete;
    TestRoomServer &operator=(TestRoomServer &&other) noexcept = delete;

protected:
    Context::Context context;       // context of the node and the players
    MockClock::MockClock mockClock; // clock that the test moves
    MockClock::ClockGate clockGate; // gate that holds the readers of the wall time
    MockClock::GateClock gateClock; // clock of the node that can hold its threads
    RoomSimulation::RoomNodeConfiguration roomNodeConfiguration; // configuration of the node
    std::unique_ptr<RoomServer::RoomServer> roomServer;          // node under test
};

TEST_CASE_METHOD(TestRoomServer,
                 "Room server answers a join with a seat and a keyframe",
                 "[RoomServer][testJoin]")
{
    // join an open room of a node without ticket key
    startServer();
    REQUIRE(roomServer->getCommandEndpoint() == roomNodeConfiguration.commandEndpoint);
    REQUIRE(roomServer->getServerKey().empty());
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    const uint64_t requestId = player.sendJoin(ArenaDefinitions::ARENA_PROTOCOL_VERSION, 0, "ada");
    uint64_t answeredRequestId = 0;
    const ArenaMessages::JoinResult joinResult = player.getJoinResult(answeredRequestId);

    // the answer carries the seat, the world and the endpoints of the node
    REQUIRE(answeredRequestId == requestId);
    REQUIRE(joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(joinResult.roomId == static_cast<uint32_t>(1));
    REQUIRE_FALSE(joinResult.entityId == static_cast<uint16_t>(0));
    REQUIRE(joinResult.tick == static_cast<uint64_t>(0));
    REQUIRE(joinResult.tickPeriod == ArenaSettings::TICK_PERIOD_MSEC);
    REQUIRE(joinResult.seed == roomNodeConfiguration.seed);
    REQUIRE(joinResult.snapshotEndpoint == roomServer->getSnapshotEndpoint());
    REQUIRE_FALSE(joinResult.resumed);
    REQUIRE(getStatistics().acceptedJoinCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().simulationStatistics.roomCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(1));

    // the first tick sends the view of the player as a keyframe
    REQUIRE(waitForClock(ArenaSettings::TICK_PERIOD_MSEC, [&player]() {
        player.receiveAll();
        return player.getKeyframeCount() >= static_cast<uint64_t>(1);
    }));
    REQUIRE(player.getKeyframeStates().size() >= static_cast<size_t>(1));
    REQUIRE(std::any_of(player.getKeyframeStates().cbegin(),
                        player.getKeyframeStates().cend(),
                        [&joinResult](const ArenaMessages::EntityState &entityState) {
                            // state must be the one of the player
                            return entityState.entityId == joinResult.entityId;
                        }));

    // later ticks send deltas
    REQUIRE(waitForClock(ArenaSettings::TICK_PERIOD_MSEC, [&player]() {
        player.receiveAll();
        return player.getDeltaCount() >= static_cast<uint64_t>(2);
    }));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server opens rooms for players and fills a room before the next",
                 "[RoomServer][testRooms]")
{
    // two players of a room of two seats and a third one
    roomNodeConfiguration.roomCapacity = 2;
    startServer();
    MockPlayer::MockPlayer first(context, 1);
    MockPlayer::MockPlayer second(context, 2);
    MockPlayer::MockPlayer third(context, 3);
    REQUIRE(first.open(roomServer->getCommandEndpoint()));
    REQUIRE(second.open(roomServer->getCommandEndpoint()));
    REQUIRE(third.open(roomServer->getCommandEndpoint()));
    const ArenaMessages::JoinResult firstResult = getJoinedPlayer(first, "ada", 0);
    const ArenaMessages::JoinResult secondResult = getJoinedPlayer(second, "bob", 0);
    const ArenaMessages::JoinResult thirdResult = getJoinedPlayer(third, "cyd", 0);

    // the first two share a room, the third opens the next one with the next seed
    REQUIRE(firstResult.roomId == secondResult.roomId);
    REQUIRE_FALSE(thirdResult.roomId == firstResult.roomId);
    REQUIRE(firstResult.seed == roomNodeConfiguration.seed);
    REQUIRE(thirdResult.seed == roomNodeConfiguration.seed + 1);
    REQUIRE(getStatistics().simulationStatistics.roomCount == static_cast<uint64_t>(2));
    REQUIRE(getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server refuses a join when the room or the node is full",
                 "[RoomServer][testFull]")
{
    // one room of one seat
    roomNodeConfiguration.roomCapacity = 1;
    roomNodeConfiguration.maximumRoomCount = 1;
    startServer();
    MockPlayer::MockPlayer first(context, 1);
    MockPlayer::MockPlayer second(context, 2);
    MockPlayer::MockPlayer third(context, 3);
    REQUIRE(first.open(roomServer->getCommandEndpoint()));
    REQUIRE(second.open(roomServer->getCommandEndpoint()));
    REQUIRE(third.open(roomServer->getCommandEndpoint()));
    const ArenaMessages::JoinResult firstResult = getJoinedPlayer(first, "ada", 0);

    // a named room that is full says so, any room finds the node full
    REQUIRE(
        getJoinStatus(second, ArenaDefinitions::ARENA_PROTOCOL_VERSION, firstResult.roomId, "bob")
        == ArenaDefinitions::ArenaStatusType::ROOM_FULL);
    REQUIRE(getJoinStatus(third, ArenaDefinitions::ARENA_PROTOCOL_VERSION, 0, "cyd")
            == ArenaDefinitions::ArenaStatusType::NODE_FULL);
    REQUIRE(getStatistics().refusedJoinCount == static_cast<uint64_t>(2));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));

    // a refused player may try again when the seat is free
    first.sendLeave();
    REQUIRE(TestSupport::waitFor([this]() {
        return getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(0);
    }));
    REQUIRE(
        getJoinStatus(second, ArenaDefinitions::ARENA_PROTOCOL_VERSION, firstResult.roomId, "bob")
        == ArenaDefinitions::ArenaStatusType::ACCEPTED);
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server acknowledges the inputs of a player",
                 "[RoomServer][testInput]")
{
    // join, run the first tick and wait for the first view while the clock stands
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    const ArenaMessages::JoinResult joinResult = getJoinedPlayer(player, "ada", 0);
    advanceTicks(1);
    REQUIRE(TestSupport::waitFor([&player]() {
        player.receiveAll();
        return player.getKeyframeCount() >= static_cast<uint64_t>(1);
    }));

    // inputs for the next ticks reach the input queue before any of those ticks runs
    const uint64_t firstTick = player.getSnapshotTick() + 1;
    static constexpr uint64_t inputCount = 5;
    for (uint64_t sequence = 1; sequence <= inputCount; ++sequence) {
        player.sendInput(sequence, firstTick + sequence - 1, ArenaDefinitions::INPUT_RIGHT);
    }
    REQUIRE(TestSupport::waitFor([this]() {
        return getStatistics().simulationStatistics.acceptedInputCount == inputCount;
    }));

    // the room applies one input a tick and acknowledges the last one
    advanceTicks(inputCount);
    REQUIRE(TestSupport::waitFor([&player]() {
        player.receiveAll();
        return player.getAcknowledgedSequence() == inputCount;
    }));
    REQUIRE(getStatistics().simulationStatistics.refusedInputCount == static_cast<uint64_t>(0));
    REQUIRE_FALSE(joinResult.entityId == static_cast<uint16_t>(0));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server moves a session to the connection of its new join",
                 "[RoomServer][testRejoin]")
{
    // the first connection joins and plays
    startServer();
    MockPlayer::MockPlayer first(context, 1);
    REQUIRE(first.open(roomServer->getCommandEndpoint()));
    const ArenaMessages::JoinResult firstResult = getJoinedPlayer(first, "ada", 0);
    REQUIRE(waitForClock(ArenaSettings::TICK_PERIOD_MSEC, [&first]() {
        first.receiveAll();
        return first.getKeyframeCount() >= static_cast<uint64_t>(1);
    }));

    // a second connection with the same session id resumes in the seat
    MockPlayer::MockPlayer second(context, 1);
    REQUIRE(second.open(roomServer->getCommandEndpoint()));
    const uint64_t requestId = second.sendJoin(ArenaDefinitions::ARENA_PROTOCOL_VERSION, 0, "ada");
    uint64_t answeredRequestId = 0;
    const ArenaMessages::JoinResult secondResult = second.getJoinResult(answeredRequestId);
    REQUIRE(answeredRequestId == requestId);
    REQUIRE(secondResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::RESUMED);
    REQUIRE(secondResult.resumed);
    REQUIRE(secondResult.entityId == firstResult.entityId);
    REQUIRE(secondResult.roomId == firstResult.roomId);
    REQUIRE(secondResult.seed == firstResult.seed);
    REQUIRE(getStatistics().resumedJoinCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().movedSessionCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(1));

    // the new connection gets a keyframe at once
    REQUIRE(waitForClock(ArenaSettings::TICK_PERIOD_MSEC, [&second]() {
        second.receiveAll();
        return second.getKeyframeCount() >= static_cast<uint64_t>(1);
    }));

    // the old connection speaks for no session, its leave keeps the seat and its input is told to join
    first.sendLeave();
    first.sendInput(1, secondResult.tick + 1, ArenaDefinitions::INPUT_UP);
    Envelope::Envelope kickEnvelope;
    REQUIRE(TestSupport::waitFor([&first, &kickEnvelope]() {
        return first.take(ArenaDefinitions::ArenaMessageType::KICK, kickEnvelope);
    }));
    const ArenaMessages::KickMessage kickMessage(kickEnvelope.getBody().data(),
                                                 kickEnvelope.getBody().size());
    REQUIRE(kickMessage.getKickReasonType() == ArenaDefinitions::KickReasonType::EXPIRED);
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().simulationStatistics.acceptedInputCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server refuses to resume a session under another name",
                 "[RoomServer][testRejoin]")
{
    // a session joins as ada
    startServer();
    MockPlayer::MockPlayer first(context, 1);
    REQUIRE(first.open(roomServer->getCommandEndpoint()));
    REQUIRE_FALSE(getJoinedPlayer(first, "ada", 0).entityId == static_cast<uint16_t>(0));

    // the same session id with another name is refused and the seat stays
    REQUIRE(getJoinStatus(first, ArenaDefinitions::ARENA_PROTOCOL_VERSION, 0, "bob")
            == ArenaDefinitions::ArenaStatusType::NAME_INVALID);
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(1));

    // a second connection with the session id and another name does not take the session over
    MockPlayer::MockPlayer second(context, 1);
    REQUIRE(second.open(roomServer->getCommandEndpoint()));
    REQUIRE(getJoinStatus(second, ArenaDefinitions::ARENA_PROTOCOL_VERSION, 0, "bob")
            == ArenaDefinitions::ArenaStatusType::NAME_INVALID);
    REQUIRE(getStatistics().movedSessionCount == static_cast<uint64_t>(0));
    const uint64_t keyframeCount = first.getKeyframeCount();
    first.sendNack(ArenaDefinitions::ChannelType::PLAYER, 0);
    REQUIRE(waitForClock(ArenaSettings::TICK_PERIOD_MSEC, [&first, keyframeCount]() {
        first.receiveAll();
        return first.getKeyframeCount() > keyframeCount;
    }));
}

TEST_CASE_METHOD(
    TestRoomServer,
    "Room server moves a session whose old connection stopped reading with a full queue",
    "[RoomServer][testRejoinFullQueue]")
{
    // the first connection joins with a receive queue of one message and stops reading
    startServer();
    MockPlayer::MockPlayer first(context, 1);
    REQUIRE(first.open(roomServer->getCommandEndpoint(), std::string(), 1));
    const ArenaMessages::JoinResult firstResult = getJoinedPlayer(first, "ada", 0);

    // the snapshots of the ticks fill the queue to it, a NACK of the room topic wakes the room
    const uint64_t maximumTickCount = 4 * static_cast<uint64_t>(Settings::SEND_HIGH_WATER_MARK);
    uint64_t tickCount = 0;
    while (getStatistics().blockedSendCount == 0 && tickCount < maximumTickCount) {
        const uint64_t expectedTickCount = getStatistics().simulationStatistics.tickCount
                                           + ArenaSettings::MAXIMUM_CATCH_UP_TICKS;
        mockClock.advanceTime(ArenaSettings::TICK_PERIOD_MSEC
                              * static_cast<int64_t>(ArenaSettings::MAXIMUM_CATCH_UP_TICKS));
        first.sendNack(ArenaDefinitions::ChannelType::ROOM, 0);
        REQUIRE(TestSupport::waitFor([this, expectedTickCount]() {
            return getStatistics().simulationStatistics.tickCount >= expectedTickCount;
        }));
        tickCount += ArenaSettings::MAXIMUM_CATCH_UP_TICKS;
    }
    REQUIRE(getStatistics().blockedSendCount > static_cast<uint64_t>(0));
    REQUIRE(getStatistics().lostSessionCount == static_cast<uint64_t>(0));

    // one more message of the old connection waits in the node, then a second connection joins
    first.sendHeartbeat();
    MockPlayer::MockPlayer second(context, 1);
    REQUIRE(second.open(roomServer->getCommandEndpoint()));
    const uint64_t requestId = second.sendJoin(ArenaDefinitions::ARENA_PROTOCOL_VERSION, 0, "ada");
    uint64_t answeredRequestId = 0;
    const ArenaMessages::JoinResult secondResult = second.getJoinResult(answeredRequestId);
    REQUIRE(answeredRequestId == requestId);
    REQUIRE(secondResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::RESUMED);
    REQUIRE(secondResult.entityId == firstResult.entityId);
    REQUIRE(getStatistics().movedSessionCount == static_cast<uint64_t>(1));

    // the old connection reads its full queue again, which a router with handover does not survive
    REQUIRE(TestSupport::waitFor([&first]() {
        first.receiveAll();
        return first.getDeltaCount() + first.getKeyframeCount()
               >= static_cast<uint64_t>(Settings::SEND_HIGH_WATER_MARK);
    }));

    // the node goes on with the seat on the new connection and tells the old one to join
    REQUIRE(waitForClock(ArenaSettings::TICK_PERIOD_MSEC, [&second]() {
        second.receiveAll();
        return second.getKeyframeCount() >= static_cast<uint64_t>(1);
    }));
    first.sendInput(1, secondResult.tick + 1, ArenaDefinitions::INPUT_UP);
    Envelope::Envelope kickEnvelope;
    REQUIRE(TestSupport::waitFor([&first, &kickEnvelope]() {
        return first.take(ArenaDefinitions::ArenaMessageType::KICK, kickEnvelope);
    }));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(
    TestRoomServer,
    "Room server needs no handover, which aborts libzmq on a full pipe that a poll read from",
    "[RoomServer][testHandoverFault]")
{
    // libzmq ids as in the node, NETCOM_TEST_HANDOVER_FAULT shows one chosen id with router_handover
    const bool handover = std::getenv("NETCOM_TEST_HANDOVER_FAULT") != nullptr;
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("handover-fault");
    SocketOptions::SocketOptions routerOptions;
    routerOptions.routerMandatory = true;
    routerOptions.routerHandover = handover;
    routerOptions.sendHighWaterMark = 1;
    Socket::Socket router(context, Definitions::SocketType::ROUTER, "handover router");
    REQUIRE(router.open(routerOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(router.bind(endpoint) == Definitions::SocketStatusType::BOUND);

    // the first connection joins and the router learns its routing id
    SocketOptions::SocketOptions dealerOptions;
    dealerOptions.receiveHighWaterMark = 1;
    if (handover) {
        dealerOptions.routingId = std::vector<uint8_t>(ArenaSettings::SESSION_ID_SIZE, 1);
    }
    Socket::Socket first(context, Definitions::SocketType::DEALER, "first connection");
    REQUIRE(first.open(dealerOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(first.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(sendTexts(first, {"join"}) == Definitions::SocketStatusType::SENT);
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([&router, &frames]() {
        return router.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    const std::string firstId = frames.at(0).to_string();

    // the first connection does not read until its pipe in the router is full
    REQUIRE(TestSupport::waitFor([&router, &firstId]() {
        return sendTexts(router, {firstId, "snapshot"})
               == Definitions::SocketStatusType::WOULD_BLOCK;
    }));

    // its next message waits in the router, which a poll reads ahead
    REQUIRE(sendTexts(first, {"input"}) == Definitions::SocketStatusType::SENT);
    Poller::Poller poller;
    const size_t routerIndex = poller.add(router, Poller::PollEventType::READABLE);
    REQUIRE(TestSupport::waitFor([&poller, routerIndex]() {
        return poller.poll(0ms) == Poller::PollStatusType::READY && poller.getReadable(routerIndex);
    }));

    // a second connection of the session joins and the poll lets the router take it in
    Socket::Socket second(context, Definitions::SocketType::DEALER, "second connection");
    REQUIRE(second.open(dealerOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(second.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(sendTexts(second, {"join"}) == Definitions::SocketStatusType::SENT);
    REQUIRE(poller.poll(0ms) == Poller::PollStatusType::READY);

    // the first connection reads again, so its pipe in the router takes messages again
    REQUIRE(TestSupport::waitFor([&first, &frames]() {
        return first.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));

    // with router_handover libzmq 4.3.5 aborts in this poll (socket_base.cpp:2089), without it the router goes on
    REQUIRE(poller.poll(0ms) == Poller::PollStatusType::READY);
    REQUIRE(router.receive(frames, true) == Definitions::SocketStatusType::RECEIVED);
    REQUIRE(frames.at(0).to_string() == firstId);
    REQUIRE(frames.at(1).to_string() == "input");
    REQUIRE(TestSupport::waitFor([&router, &frames]() {
        return router.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    const std::string secondId = frames.at(0).to_string();
    REQUIRE_FALSE(secondId == firstId);
    REQUIRE(sendTexts(router, {firstId, "to the old connection"})
            == Definitions::SocketStatusType::SENT);
    REQUIRE(sendTexts(router, {secondId, "to the new connection"})
            == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor([&second, &frames]() {
        return second.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.at(0).to_string() == "to the new connection");
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server loses a silent session and expires its seat",
                 "[RoomServer][testHeartbeat]")
{
    // a player joins and then stays silent
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    const ArenaMessages::JoinResult joinResult = getJoinedPlayer(player, "ada", 0);
    REQUIRE_FALSE(joinResult.entityId == static_cast<uint16_t>(0));

    // the session is lost after the timeout, the seat stays
    mockClock.advanceTime(ArenaSettings::SESSION_TIMEOUT_MSEC + 200ms);
    REQUIRE(TestSupport::waitFor(
        [this]() { return getStatistics().lostSessionCount == static_cast<uint64_t>(1); }));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().expiredSessionCount == static_cast<uint64_t>(0));

    // a seat that stays lost is freed after the expiry and the player is told
    mockClock.advanceTime(ArenaSettings::SESSION_EXPIRY_MSEC + 200ms);
    REQUIRE(TestSupport::waitFor(
        [this]() { return getStatistics().expiredSessionCount == static_cast<uint64_t>(1); }));
    REQUIRE(TestSupport::waitFor([this]() {
        return getStatistics().simulationStatistics.roomCount == static_cast<uint64_t>(0);
    }));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(0));
    Envelope::Envelope kickEnvelope;
    REQUIRE(TestSupport::waitFor([&player, &kickEnvelope]() {
        return player.take(ArenaDefinitions::ArenaMessageType::KICK, kickEnvelope);
    }));
    const ArenaMessages::KickMessage kickMessage(kickEnvelope.getBody().data(),
                                                 kickEnvelope.getBody().size());
    REQUIRE(kickMessage.getKickReasonType() == ArenaDefinitions::KickReasonType::EXPIRED);
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server resumes a lost session at its next heartbeat",
                 "[RoomServer][testHeartbeat]")
{
    // a player joins and is lost
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    REQUIRE_FALSE(getJoinedPlayer(player, "ada", 0).entityId == static_cast<uint16_t>(0));
    REQUIRE(waitForClock(ArenaSettings::TICK_PERIOD_MSEC, [&player]() {
        player.receiveAll();
        return player.getKeyframeCount() >= static_cast<uint64_t>(1);
    }));
    mockClock.advanceTime(ArenaSettings::SESSION_TIMEOUT_MSEC + 200ms);
    REQUIRE(TestSupport::waitFor(
        [this]() { return getStatistics().lostSessionCount == static_cast<uint64_t>(1); }));

    // the heartbeat brings the session back and the view starts again with a keyframe
    const uint64_t keyframeCount = player.getKeyframeCount();
    player.sendHeartbeat();
    REQUIRE(TestSupport::waitFor(
        [this]() { return getStatistics().resumedJoinCount == static_cast<uint64_t>(1); }));
    REQUIRE(waitForClock(ArenaSettings::TICK_PERIOD_MSEC, [&player, keyframeCount]() {
        player.receiveAll();
        return player.getKeyframeCount() > keyframeCount;
    }));

    // the session counts as alive and does not expire
    mockClock.advanceTime(ArenaSettings::SESSION_EXPIRY_MSEC);
    player.sendHeartbeat();
    REQUIRE(getStatistics().expiredSessionCount == static_cast<uint64_t>(0));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server resumes a lost session at its next input",
                 "[RoomServer][testHeartbeat]")
{
    // a player joins, is lost and sends an input again
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    REQUIRE_FALSE(getJoinedPlayer(player, "ada", 0).entityId == static_cast<uint16_t>(0));
    mockClock.advanceTime(ArenaSettings::SESSION_TIMEOUT_MSEC + 200ms);
    REQUIRE(TestSupport::waitFor(
        [this]() { return getStatistics().lostSessionCount == static_cast<uint64_t>(1); }));
    player.sendInput(1, 1000, ArenaDefinitions::INPUT_UP);

    // the seat is resumed and the input is judged by the room
    REQUIRE(TestSupport::waitFor(
        [this]() { return getStatistics().resumedJoinCount == static_cast<uint64_t>(1); }));
    REQUIRE(TestSupport::waitFor([this]() {
        return getStatistics().simulationStatistics.refusedInputCount == static_cast<uint64_t>(1);
    }));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server leaves a seat free at a leave",
                 "[RoomServer][testLeave]")
{
    // a player joins and leaves
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    REQUIRE_FALSE(getJoinedPlayer(player, "ada", 0).entityId == static_cast<uint16_t>(0));
    player.sendLeave();

    // the session is gone at once and the empty room closes
    REQUIRE(TestSupport::waitFor([this]() {
        return getStatistics().sessionCount == static_cast<uint64_t>(0)
               && getStatistics().simulationStatistics.roomCount == static_cast<uint64_t>(0);
    }));
    REQUIRE(getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(0));

    // the player joins again as a new session
    REQUIRE_FALSE(getJoinedPlayer(player, "ada", 0).entityId == static_cast<uint16_t>(0));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server sends a leave again that found the PAIR full",
                 "[RoomServer][testLeave]")
{
    // a PAIR of one command at each end and two seated players
    roomNodeConfiguration.pairQueueSize = 1;
    startServer();
    MockPlayer::MockPlayer first(context, 1);
    MockPlayer::MockPlayer second(context, 2);
    REQUIRE(first.open(roomServer->getCommandEndpoint()));
    REQUIRE(second.open(roomServer->getCommandEndpoint()));
    REQUIRE_FALSE(getJoinedPlayer(first, "ada", 0).entityId == static_cast<uint16_t>(0));
    REQUIRE_FALSE(getJoinedPlayer(second, "bob", 0).entityId == static_cast<uint16_t>(0));
    REQUIRE(getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(2));

    // the simulation stops at its next reading of the wall time, so nobody reads the PAIR
    clockGate.close();
    REQUIRE(clockGate.waitForHeldReader());

    // the inputs of the first player fill the PAIR
    static constexpr uint64_t inputCount = 8;
    for (uint64_t sequence = 1; sequence <= inputCount; ++sequence) {
        [[maybe_unused]] const uint64_t requestId = first.sendInput(sequence,
                                                                    sequence,
                                                                    ArenaDefinitions::INPUT_UP);
    }
    REQUIRE(TestSupport::waitFor(
        [this]() { return getStatistics().droppedCommandCount >= static_cast<uint64_t>(1); }));

    // the leave of the second player finds the PAIR full, its session goes at once and its seat stays
    const uint64_t droppedCount = getStatistics().droppedCommandCount;
    second.sendLeave();
    REQUIRE(TestSupport::waitFor(
        [this]() { return getStatistics().sessionCount == static_cast<uint64_t>(1); }));
    REQUIRE(getStatistics().droppedCommandCount > droppedCount);
    REQUIRE(getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(2));

    // the kept leave goes once the simulation reads again and frees the seat, no ghost stays
    clockGate.open();
    REQUIRE(TestSupport::waitFor([this]() {
        return getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(1);
    }));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server recovers a subscriber that lost messages with a NACK and a keyframe",
                 "[RoomServer][testNack]")
{
    // a player joins to be able to send a NACK
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    const ArenaMessages::JoinResult joinResult = getJoinedPlayer(player, "ada", 0);

    // the subscriber has a receive queue of one message, so the publisher drops what it does not read
    Socket::Socket subscriber(context, Definitions::SocketType::SUB, "mock subscriber");
    SocketOptions::SocketOptions subscriberOptions;
    subscriberOptions.receiveHighWaterMark = 1;
    REQUIRE(subscriber.open(subscriberOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(subscriber.connect(roomServer->getSnapshotEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    const std::string topic = ArenaMessages::getRoomTopic(joinResult.roomId);
    REQUIRE(subscriber.subscribe(topic) == Definitions::SocketStatusType::OPENED);

    // the room runs tick by tick until the subscriber holds a keyframe
    RoomTopicView roomTopicView;
    static constexpr size_t maximumWaitTickCount = ArenaSettings::KEYFRAME_INTERVAL_TICKS * 3;
    size_t waitTickCount = 0;
    while (roomTopicView.keyframeTick == 0 && waitTickCount < maximumWaitTickCount) {
        advanceTicks(1);
        readRoomTopic(subscriber, topic, roomTopicView);
        ++waitTickCount;
    }
    REQUIRE_FALSE(roomTopicView.keyframeTick == static_cast<uint64_t>(0));

    // the subscriber stops reading for more ticks than the pipe holds, the PUB and the SUB queues
    static constexpr size_t silentTickCount = 1300;
    static constexpr size_t heartbeatTickCount = 10;
    for (size_t round = 0; round < silentTickCount / heartbeatTickCount; ++round) {
        advanceTicks(heartbeatTickCount);
        player.receiveAll();
        player.sendHeartbeat();
    }

    // it reads what the pipe kept, the newest messages were dropped
    const uint64_t messageCount = roomTopicView.messageCount;
    readRoomTopic(subscriber, topic, roomTopicView);
    const uint64_t keptKeyframeTick = roomTopicView.keyframeTick;
    REQUIRE(roomTopicView.messageCount > messageCount);
    const uint64_t roomTick = getStatistics().simulationStatistics.tickCount;
    REQUIRE(roomTopicView.lastTick < roomTick);
    const uint64_t keptRequestId = roomTopicView.lastRequestId;

    // the next tick is a delta against a keyframe that the subscriber never got
    advanceTicks(1);
    REQUIRE(TestSupport::waitFor([&subscriber, &topic, &roomTopicView, roomTick]() {
        readRoomTopic(subscriber, topic, roomTopicView);
        return roomTopicView.lastTick == roomTick + 1;
    }));
    REQUIRE(roomTopicView.lastSnapshotType == ArenaDefinitions::ArenaMessageType::ROOM_DELTA);
    REQUIRE(roomTopicView.lastRequestId > keptRequestId + 1);
    REQUIRE(roomTopicView.baseTick > keptKeyframeTick);

    // the NACK goes out while the interval would bring the next keyframe only later
    const uint64_t gapTick = roomTopicView.lastTick;
    REQUIRE(gapTick + 1 - roomTopicView.baseTick < ArenaSettings::KEYFRAME_INTERVAL_TICKS);
    const uint64_t nackCount = getStatistics().simulationStatistics.nackCount;
    player.sendNack(ArenaDefinitions::ChannelType::ROOM, roomTopicView.keyframeTick);
    REQUIRE(TestSupport::waitFor([this, nackCount]() {
        return getStatistics().simulationStatistics.nackCount == nackCount + 1;
    }));

    // the very next tick is the keyframe that the NACK asked for
    advanceTicks(1);
    REQUIRE(TestSupport::waitFor([&subscriber, &topic, &roomTopicView, gapTick]() {
        readRoomTopic(subscriber, topic, roomTopicView);
        return roomTopicView.lastTick == gapTick + 1;
    }));
    REQUIRE(roomTopicView.lastSnapshotType == ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME);
    REQUIRE(roomTopicView.keyframeTick == gapTick + 1);

    // the subscriber is in sync again, the next delta is based on that keyframe
    advanceTicks(1);
    REQUIRE(TestSupport::waitFor([&subscriber, &topic, &roomTopicView, gapTick]() {
        readRoomTopic(subscriber, topic, roomTopicView);
        return roomTopicView.lastTick == gapTick + 2;
    }));
    REQUIRE(roomTopicView.lastSnapshotType == ArenaDefinitions::ArenaMessageType::ROOM_DELTA);
    REQUIRE(roomTopicView.baseTick == gapTick + 1);
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server answers a NACK of the player view with a keyframe",
                 "[RoomServer][testNack]")
{
    // a player past its first keyframe
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    REQUIRE_FALSE(getJoinedPlayer(player, "ada", 0).entityId == static_cast<uint16_t>(0));
    REQUIRE(waitForClock(ArenaSettings::TICK_PERIOD_MSEC, [&player]() {
        player.receiveAll();
        return player.getDeltaCount() >= static_cast<uint64_t>(2);
    }));

    // the NACK of the player channel brings the next keyframe
    const uint64_t keyframeCount = player.getKeyframeCount();
    player.sendNack(ArenaDefinitions::ChannelType::PLAYER, player.getSnapshotTick());
    REQUIRE(waitForClock(ArenaSettings::TICK_PERIOD_MSEC, [&player, keyframeCount]() {
        player.receiveAll();
        return player.getKeyframeCount() > keyframeCount;
    }));
    REQUIRE(getStatistics().simulationStatistics.nackCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server refuses a join of another version",
                 "[RoomServer][testVersion]")
{
    // newer and older versions get an explicit answer with their request id
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    REQUIRE(getJoinStatus(player, ArenaDefinitions::ARENA_PROTOCOL_VERSION + 1, 0, "ada")
            == ArenaDefinitions::ArenaStatusType::UNSUPPORTED_VERSION);
    REQUIRE(getJoinStatus(player, 0, 0, "ada")
            == ArenaDefinitions::ArenaStatusType::UNSUPPORTED_VERSION);

    // no session or seat came of it, the node still serves the right version
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(0));
    REQUIRE(getStatistics().refusedJoinCount == static_cast<uint64_t>(2));
    REQUIRE(getJoinStatus(player, ArenaDefinitions::ARENA_PROTOCOL_VERSION, 0, "ada")
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server refuses a name that is not valid",
                 "[RoomServer][testName]")
{
    // a name with a space is refused
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    REQUIRE(getJoinStatus(player, ArenaDefinitions::ARENA_PROTOCOL_VERSION, 0, "bad name")
            == ArenaDefinitions::ArenaStatusType::NAME_INVALID);
    REQUIRE(getJoinStatus(player,
                          ArenaDefinitions::ARENA_PROTOCOL_VERSION,
                          0,
                          "this_name_is_longer_than_sixteen")
            == ArenaDefinitions::ArenaStatusType::NAME_INVALID);
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server answers an unknown message type with an error",
                 "[RoomServer][testUnsupported]")
{
    // a message type that the room does not implement
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    const std::vector<uint8_t> body = ControlMessages::HeartbeatMessage("mock", 1).getBytes();
    static constexpr uint16_t unknownType = 0x0477;
    const uint64_t requestId = player.send(unknownType, body);
    Envelope::Envelope envelope;
    REQUIRE(TestSupport::waitFor([&player, &envelope]() { return player.takeError(envelope); }));

    // the answer names the reason and the request
    const ControlMessages::ErrorResponse errorResponse(envelope.getBody().data(),
                                                       envelope.getBody().size());
    REQUIRE(errorResponse.getValid());
    REQUIRE(errorResponse.getRefusedMessageStatusType()
            == Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
    REQUIRE(errorResponse.getRequestId() == requestId);
    REQUIRE(getStatistics().unsupportedCount == static_cast<uint64_t>(1));

    // a generic type of the library that a room does not serve is unsupported as well
    const uint64_t controlRequestId = player.send(Definitions::fromMessageType(
                                                      Definitions::MessageType::CONTROL_REQUEST),
                                                  body);
    REQUIRE(TestSupport::waitFor([&player, &envelope]() { return player.takeError(envelope); }));
    REQUIRE(envelope.getRequestId() == controlRequestId);
    REQUIRE(getStatistics().unsupportedCount == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server answers a message that is not an envelope with an error",
                 "[RoomServer][testMalformed]")
{
    // bytes without an envelope
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    player.sendBytes(std::vector<uint8_t>{0xC1, 0x00, 0x01});
    Envelope::Envelope envelope;
    REQUIRE(TestSupport::waitFor([&player, &envelope]() { return player.takeError(envelope); }));
    const ControlMessages::ErrorResponse errorResponse(envelope.getBody().data(),
                                                       envelope.getBody().size());
    REQUIRE(errorResponse.getValid());
    REQUIRE(errorResponse.getRequestId() == static_cast<uint64_t>(0));
    REQUIRE(getStatistics().malformedCount == static_cast<uint64_t>(1));

    // a join with a body that is no join request is refused with the request id
    const uint64_t requestId = player.send(ArenaDefinitions::fromArenaMessageType(
                                               ArenaDefinitions::ArenaMessageType::JOIN_REQUEST),
                                           ControlMessages::HeartbeatMessage("mock", 1).getBytes());
    REQUIRE(TestSupport::waitFor([&player, &envelope]() { return player.takeError(envelope); }));
    REQUIRE(envelope.getRequestId() == requestId);
    REQUIRE(getStatistics().malformedCount == static_cast<uint64_t>(2));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server tells a session that it does not know to join again",
                 "[RoomServer][testUnknownSession]")
{
    // a player that never joined sends an input and a NACK
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    player.sendInput(1, 5, ArenaDefinitions::INPUT_UP);
    player.sendNack(ArenaDefinitions::ChannelType::ROOM, 0);

    // both get a KICK with the reason EXPIRED and no session or seat comes of them
    for (size_t index = 0; index < 2; ++index) {
        Envelope::Envelope kickEnvelope;
        REQUIRE(TestSupport::waitFor([&player, &kickEnvelope]() {
            return player.take(ArenaDefinitions::ArenaMessageType::KICK, kickEnvelope);
        }));
        const ArenaMessages::KickMessage kickMessage(kickEnvelope.getBody().data(),
                                                     kickEnvelope.getBody().size());
        REQUIRE(kickMessage.getKickReasonType() == ArenaDefinitions::KickReasonType::EXPIRED);
    }
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(0));
    REQUIRE(getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server kicks every session when it stops",
                 "[RoomServer][testStop]")
{
    // two players are seated
    startServer();
    MockPlayer::MockPlayer first(context, 1);
    MockPlayer::MockPlayer second(context, 2);
    REQUIRE(first.open(roomServer->getCommandEndpoint()));
    REQUIRE(second.open(roomServer->getCommandEndpoint()));
    REQUIRE_FALSE(getJoinedPlayer(first, "ada", 0).entityId == static_cast<uint16_t>(0));
    REQUIRE_FALSE(getJoinedPlayer(second, "bob", 0).entityId == static_cast<uint16_t>(0));

    // the stop tells both that the room closes
    roomServer->stop();
    REQUIRE_FALSE(roomServer->getRunning());
    Envelope::Envelope firstEnvelope;
    Envelope::Envelope secondEnvelope;
    REQUIRE(TestSupport::waitFor([&first, &firstEnvelope]() {
        return first.take(ArenaDefinitions::ArenaMessageType::KICK, firstEnvelope);
    }));
    REQUIRE(TestSupport::waitFor([&second, &secondEnvelope]() {
        return second.take(ArenaDefinitions::ArenaMessageType::KICK, secondEnvelope);
    }));
    const ArenaMessages::KickMessage firstKick(firstEnvelope.getBody().data(),
                                               firstEnvelope.getBody().size());
    const ArenaMessages::KickMessage secondKick(secondEnvelope.getBody().data(),
                                                secondEnvelope.getBody().size());
    REQUIRE(firstKick.getKickReasonType() == ArenaDefinitions::KickReasonType::ROOM_CLOSED);
    REQUIRE(secondKick.getKickReasonType() == ArenaDefinitions::KickReasonType::ROOM_CLOSED);

    // the endpoints are gone with the sockets
    REQUIRE(roomServer->getCommandEndpoint().empty());
    REQUIRE(roomServer->getSnapshotEndpoint().empty());
    REQUIRE(roomServer->getSpectatorEndpoint().empty());
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server starts again after a stop with a clean slate",
                 "[RoomServer][testRestart]")
{
    // a player joins and the node stops
    startServer();
    {
        MockPlayer::MockPlayer player(context, 1);
        REQUIRE(player.open(roomServer->getCommandEndpoint()));
        REQUIRE_FALSE(getJoinedPlayer(player, "ada", 0).entityId == static_cast<uint16_t>(0));
        roomServer->stop();
    }

    // the node starts again, the old seat is gone and the same name joins a new room
    REQUIRE(roomServer->start());
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    const ArenaMessages::JoinResult joinResult = getJoinedPlayer(player, "ada", 0);
    REQUIRE(joinResult.roomId == static_cast<uint32_t>(1));
    REQUIRE(joinResult.seed == roomNodeConfiguration.seed);
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server does not start on an endpoint that is taken or a key that is short",
                 "[RoomServer][testStart]")
{
    // a second node on the same command endpoint can not bind
    startServer();
    RoomServer::RoomServer secondServer(context, mockClock, "second", roomNodeConfiguration);
    REQUIRE_FALSE(secondServer.start());
    REQUIRE_FALSE(secondServer.getRunning());

    // a ticket key that is not as long as the key is refused
    RoomSimulation::RoomNodeConfiguration shortKeyConfiguration = roomNodeConfiguration;
    shortKeyConfiguration.commandEndpoint = TestSupport::getUniqueInprocEndpoint("room-command");
    shortKeyConfiguration.snapshotEndpoint = TestSupport::getUniqueInprocEndpoint("room-snapshot");
    shortKeyConfiguration.spectatorEndpoint = TestSupport::getUniqueInprocEndpoint(
        "room-spectator");
    shortKeyConfiguration.ticketKey = std::vector<uint8_t>(ArenaSettings::TICKET_KEY_SIZE - 1, 7);
    RoomServer::RoomServer shortKeyServer(context, mockClock, "short", shortKeyConfiguration);
    REQUIRE_FALSE(shortKeyServer.start());

    // a key directory without the key pair of the room is refused too
    RoomSimulation::RoomNodeConfiguration noKeyConfiguration = shortKeyConfiguration;
    noKeyConfiguration.ticketKey.clear();
    noKeyConfiguration.keyDirectory = "netcom_no_such_directory";
    RoomServer::RoomServer noKeyServer(context, mockClock, "nokey", noKeyConfiguration);
    REQUIRE_FALSE(noKeyServer.start());
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server publishes a spectator feed only while somebody subscribes",
                 "[RoomServer][testSpectator]")
{
    // a player opens room 1
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    const ArenaMessages::JoinResult joinResult = getJoinedPlayer(player, "ada", 0);
    REQUIRE(getStatistics().simulationStatistics.watchedRoomCount == static_cast<uint64_t>(0));

    // two spectators subscribe to the topic of the room, the room is watched once
    const std::string topic = ArenaMessages::getSpectatorTopic(joinResult.roomId);
    Socket::Socket firstSpectator(context, Definitions::SocketType::SUB, "first spectator");
    Socket::Socket secondSpectator(context, Definitions::SocketType::SUB, "second spectator");
    REQUIRE(firstSpectator.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(secondSpectator.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(firstSpectator.connect(roomServer->getSpectatorEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(secondSpectator.connect(roomServer->getSpectatorEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(firstSpectator.subscribe(topic) == Definitions::SocketStatusType::OPENED);
    REQUIRE(secondSpectator.subscribe(topic) == Definitions::SocketStatusType::OPENED);
    REQUIRE(TestSupport::waitFor([this]() {
        return getStatistics().simulationStatistics.watchedRoomCount == static_cast<uint64_t>(1);
    }));

    // a subscription to another room or to another kind of topic watches nothing
    Socket::Socket otherSpectator(context, Definitions::SocketType::SUB, "other spectator");
    REQUIRE(otherSpectator.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(otherSpectator.connect(roomServer->getSpectatorEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(otherSpectator.subscribe(ArenaMessages::getSpectatorTopic(joinResult.roomId + 5))
            == Definitions::SocketStatusType::OPENED);
    REQUIRE(otherSpectator.subscribe(ArenaMessages::getRoomTopic(joinResult.roomId))
            == Definitions::SocketStatusType::OPENED);
    REQUIRE(otherSpectator.subscribe("spectate.1") == Definitions::SocketStatusType::OPENED);
    REQUIRE(getStatistics().simulationStatistics.watchedRoomCount == static_cast<uint64_t>(1));

    // after the delay the feed has a keyframe in one frame: the topic, the byte 00 and the envelope
    advanceTicks(ArenaSettings::SPECTATOR_DELAY_TICKS + 2);
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([&firstSpectator, &frames]() {
        return firstSpectator.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.size() == static_cast<size_t>(1));
    const std::vector<uint8_t> frameBytes(static_cast<const uint8_t *>(frames.at(0).data()),
                                          static_cast<const uint8_t *>(frames.at(0).data())
                                              + frames.at(0).size());
    REQUIRE(frameBytes.size() > topic.size() + 1);
    REQUIRE(std::string(frameBytes.cbegin(),
                        frameBytes.cbegin() + static_cast<std::ptrdiff_t>(topic.size()))
            == topic);
    REQUIRE(frameBytes.at(topic.size()) == static_cast<uint8_t>(0));
    Envelope::Envelope envelope;
    REQUIRE(Envelope::readEnvelope(frameBytes.data() + topic.size() + 1,
                                   frameBytes.size() - topic.size() - 1,
                                   envelope)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(envelope.getMessageType()
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::SPECTATOR_KEYFRAME));
    REQUIRE(envelope.getRequestId() >= static_cast<uint64_t>(1));
    REQUIRE(getStatistics().simulationStatistics.spectatorFrameCount > static_cast<uint64_t>(0));

    // one spectator leaves and the room stays watched, the last one leaves and it is not
    REQUIRE(firstSpectator.unsubscribe(topic) == Definitions::SocketStatusType::OPENED);
    advanceTicks(2);
    REQUIRE(getStatistics().simulationStatistics.watchedRoomCount == static_cast<uint64_t>(1));
    REQUIRE(secondSpectator.unsubscribe(topic) == Definitions::SocketStatusType::OPENED);
    REQUIRE(TestSupport::waitFor([this]() {
        return getStatistics().simulationStatistics.watchedRoomCount == static_cast<uint64_t>(0);
    }));
    const uint64_t frameCount = getStatistics().simulationStatistics.spectatorFrameCount;
    advanceTicks(3);
    REQUIRE(getStatistics().simulationStatistics.spectatorFrameCount == frameCount);
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server records the match of a room into a replay file",
                 "[RoomServer][testRecord]")
{
    // a node that records into the working directory
    roomNodeConfiguration.recordDirectory = ".";
    roomNodeConfiguration.seed = 9301;
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    const ArenaMessages::JoinResult joinResult = getJoinedPlayer(player, "ada", 0);
    advanceTicks(5);

    // the file exists while the room is open and the end record follows the stop
    const std::string path = "./room-" + std::to_string(joinResult.roomId) + "-9301.replay";
    std::FILE *file = std::fopen(path.c_str(), "rb");
    REQUIRE_FALSE(file == nullptr);
    REQUIRE(std::fclose(file) == 0);
    roomServer->stop();
    REQUIRE(std::remove(path.c_str()) == 0);
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server reports its endpoints, load and rooms to the lobby with a node token",
                 "[RoomServer][testReport]")
{
    // a lobby ROUTER of the test and a node with a ticket key that advertises another address
    Socket::Socket lobby(context, Definitions::SocketType::ROUTER, "mock lobby");
    REQUIRE(lobby.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(lobby.bind(TestSupport::getWildcardEndpoint()) == Definitions::SocketStatusType::BOUND);
    const std::vector<uint8_t> ticketKey = Crypto::getRandomBytes(ArenaSettings::TICKET_KEY_SIZE);
    roomNodeConfiguration.lobbyEndpoint = lobby.getLastEndpoint();
    roomNodeConfiguration.commandEndpoint = TestSupport::getWildcardEndpoint();
    roomNodeConfiguration.snapshotEndpoint = TestSupport::getWildcardEndpoint();
    roomNodeConfiguration.spectatorEndpoint = TestSupport::getWildcardEndpoint();
    roomNodeConfiguration.advertisedAddress = "10.1.2.3";
    roomNodeConfiguration.nodeId = 2;
    roomNodeConfiguration.ticketKey = ticketKey;
    startServer();

    // the first report comes without a player, a report that finds no connection yet waits a period
    ArenaMessages::NodeStatus firstStatus;
    REQUIRE(waitForClock(ArenaSettings::NODE_REPORT_PERIOD_MSEC, [&lobby, &firstStatus]() {
        return receiveNodeStatus(lobby, firstStatus);
    }));

    // the endpoints name the advertised address and the bound ports, never a wildcard
    REQUIRE(firstStatus.nodeId == static_cast<uint32_t>(2));
    const std::string bound = roomServer->getCommandEndpoint();
    const std::string advertisedPrefix = "tcp://10.1.2.3:";
    REQUIRE(firstStatus.commandEndpoint == advertisedPrefix + bound.substr(bound.rfind(':') + 1));
    REQUIRE(firstStatus.commandEndpoint.find('*') == std::string::npos);
    REQUIRE(firstStatus.commandEndpoint.find("0.0.0.0") == std::string::npos);
    REQUIRE(firstStatus.snapshotEndpoint.rfind(advertisedPrefix, 0) == static_cast<size_t>(0));
    REQUIRE(firstStatus.spectatorEndpoint.rfind(advertisedPrefix, 0) == static_cast<size_t>(0));
    REQUIRE(firstStatus.serverKey.empty());
    REQUIRE(firstStatus.capacity == static_cast<uint32_t>(roomNodeConfiguration.maximumRoomCount));
    REQUIRE(firstStatus.playerCount == static_cast<uint32_t>(0));
    REQUIRE(firstStatus.nodeRooms.empty());

    // the node token is of the ticket key, for the lobby, bound to the command endpoint
    TokenAuthority::TokenAuthority verifier(mockClock,
                                            ticketKey,
                                            ArenaSettings::TICKET_LIFETIME_MSEC);
    TokenAuthority::Token firstToken;
    REQUIRE(
        TokenAuthority::readToken(firstStatus.token.data(), firstStatus.token.size(), firstToken));
    const std::vector<uint8_t> binding(firstStatus.commandEndpoint.cbegin(),
                                       firstStatus.commandEndpoint.cend());
    REQUIRE(firstToken.subject == "node.2");
    REQUIRE(verifier.verify(firstToken, "arena.lobby", binding)
            == TokenAuthority::TokenStatusType::VALID);
    REQUIRE(verifier.verify(firstToken, "arena.node.2.room.1", binding)
            == TokenAuthority::TokenStatusType::WRONG_AUDIENCE);

    // a player joins with a ticket and the next report names the room and the player
    const TokenAuthority::TokenAuthority issuer(mockClock,
                                                ticketKey,
                                                ArenaSettings::TICKET_LIFETIME_MSEC);
    TokenAuthority::Token ticket;
    REQUIRE(issuer.issue("ada",
                         ArenaMessages::getTicketAudience(2, 1),
                         std::vector<uint8_t>{'a', 'd', 'a'},
                         ticket)
            == TokenAuthority::TokenStatusType::VALID);
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    const std::string joinName = "ada";
    player.sendJoin(ArenaDefinitions::ARENA_PROTOCOL_VERSION,
                    1,
                    joinName,
                    TokenAuthority::getTokenBytes(ticket));
    uint64_t requestId = 0;
    REQUIRE(player.getJoinResult(requestId).arenaStatusType
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    ArenaMessages::NodeStatus laterStatus;
    REQUIRE(waitForClock(ArenaSettings::NODE_REPORT_PERIOD_MSEC, [&lobby, &laterStatus]() {
        return receiveNodeStatus(lobby, laterStatus)
               && laterStatus.playerCount == static_cast<uint32_t>(1);
    }));
    REQUIRE(laterStatus.nodeRooms.size() == static_cast<size_t>(1));
    REQUIRE(laterStatus.nodeRooms.at(0).roomId == static_cast<uint32_t>(1));
    REQUIRE(laterStatus.nodeRooms.at(0).playerNames == std::vector<std::string>{"ada"});
    REQUIRE(laterStatus.capacity
            == static_cast<uint32_t>(roomNodeConfiguration.maximumRoomCount - 1));

    // every report has a token of its own
    TokenAuthority::Token laterToken;
    REQUIRE(
        TokenAuthority::readToken(laterStatus.token.data(), laterStatus.token.size(), laterToken));

    // NOTE: the nonces compare as numbers, Catch2 v3.7.1 can abort on a raw 0x1B in a wrapped line
    REQUIRE_FALSE(std::vector<uint32_t>(laterToken.nonce.cbegin(), laterToken.nonce.cend())
                  == std::vector<uint32_t>(firstToken.nonce.cbegin(), firstToken.nonce.cend()));
    REQUIRE(getStatistics().nodeReportCount >= static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server runs without a lobby and sends no report",
                 "[RoomServer][testReport]")
{
    // a node without lobby endpoint reports nothing and still serves joins
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    REQUIRE_FALSE(getJoinedPlayer(player, "ada", 0).entityId == static_cast<uint16_t>(0));
    mockClock.advanceTime(ArenaSettings::NODE_REPORT_PERIOD_MSEC * 3);
    advanceTicks(2);
    REQUIRE(getStatistics().nodeReportCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server counts a message to a connection that is gone as unroutable",
                 "[RoomServer][testUnroutable]")
{
    // a player joins over TCP and goes away
    roomNodeConfiguration.commandEndpoint = TestSupport::getWildcardEndpoint();
    startServer();
    {
        MockPlayer::MockPlayer player(context, 1);
        REQUIRE(player.open(roomServer->getCommandEndpoint()));
        REQUIRE_FALSE(getJoinedPlayer(player, "ada", 0).entityId == static_cast<uint16_t>(0));
        player.close();
    }

    // the snapshots of the lost seat hit a connection that is gone, the mandatory router counts them
    REQUIRE(waitForClock(ArenaSettings::TICK_PERIOD_MSEC, [this]() {
        return getStatistics().unroutableCount > static_cast<uint64_t>(0);
    }));
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server advertises the loopback address in place of a wildcard",
                 "[RoomServer][testReport]")
{
    // a lobby ROUTER of the test and a node that was told to advertise the wildcard address
    Socket::Socket lobby(context, Definitions::SocketType::ROUTER, "mock lobby");
    REQUIRE(lobby.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(lobby.bind(TestSupport::getWildcardEndpoint()) == Definitions::SocketStatusType::BOUND);
    roomNodeConfiguration.lobbyEndpoint = lobby.getLastEndpoint();
    roomNodeConfiguration.commandEndpoint = TestSupport::getWildcardEndpoint();
    roomNodeConfiguration.snapshotEndpoint = TestSupport::getWildcardEndpoint();
    roomNodeConfiguration.spectatorEndpoint = TestSupport::getWildcardEndpoint();
    roomNodeConfiguration.advertisedAddress = "0.0.0.0";
    startServer();

    // every endpoint of the report names the loopback address, the report has no token without a ticket key
    ArenaMessages::NodeStatus nodeStatus;
    REQUIRE(waitForClock(ArenaSettings::NODE_REPORT_PERIOD_MSEC,
                         [&lobby, &nodeStatus]() { return receiveNodeStatus(lobby, nodeStatus); }));
    const std::string loopbackPrefix = "tcp://" + std::string(Settings::LOOPBACK_ADDRESS) + ":";
    REQUIRE(nodeStatus.commandEndpoint.rfind(loopbackPrefix, 0) == static_cast<size_t>(0));
    REQUIRE(nodeStatus.snapshotEndpoint.rfind(loopbackPrefix, 0) == static_cast<size_t>(0));
    REQUIRE(nodeStatus.spectatorEndpoint.rfind(loopbackPrefix, 0) == static_cast<size_t>(0));
    REQUIRE(nodeStatus.token.empty());
}

TEST_CASE_METHOD(TestRoomServer,
                 "Room server on CURVE serves a player that pins its key and no other",
                 "[RoomServer][testCurve]")
{
    // write the key pair of the room node, the command channel runs over TCP
    CurveKeyPair::CurveKeyPair curveKeyPair;
    REQUIRE(CurveKeys::generate(curveKeyPair) == CurveKeys::KeyStatusType::VALID);
    const KeyStore::KeyStore keyStore("tests");
    const std::string keyName(ArenaDefinitions::ROOM_KEY_NAME);
    REQUIRE(keyStore.saveKeyPair(keyName, curveKeyPair) == CurveKeys::KeyStatusType::VALID);
    roomNodeConfiguration.keyDirectory = "tests";
    roomNodeConfiguration.commandEndpoint = TestSupport::getWildcardEndpoint();
    startServer();
    REQUIRE(roomServer->getServerKey() == curveKeyPair.publicKey);

    // a player that pins another key and a player without CURVE send their joins first
    CurveKeyPair::CurveKeyPair otherKeyPair;
    REQUIRE(CurveKeys::generate(otherKeyPair) == CurveKeys::KeyStatusType::VALID);
    MockPlayer::MockPlayer impostor(context, 2);
    MockPlayer::MockPlayer plain(context, 3);
    REQUIRE(impostor.open(roomServer->getCommandEndpoint(), otherKeyPair.publicKey));
    REQUIRE(plain.open(roomServer->getCommandEndpoint()));
    impostor.sendRefusedJoin("eve");
    plain.sendRefusedJoin("bob");

    // the player that pins the key of the node joins
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint(), curveKeyPair.publicKey));
    REQUIRE_FALSE(getJoinedPlayer(player, "ada", 0).entityId == static_cast<uint16_t>(0));

    // the handshakes of the others fail, so they get no answer and no session
    REQUIRE(impostor.getReceivedCount(ArenaDefinitions::ArenaMessageType::JOIN_RESPONSE)
            == static_cast<size_t>(0));
    REQUIRE(plain.getReceivedCount(ArenaDefinitions::ArenaMessageType::JOIN_RESPONSE)
            == static_cast<size_t>(0));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().acceptedJoinCount == static_cast<uint64_t>(1));

    // remove the key files again
    roomServer->stop();
    [[maybe_unused]] const int publicResult = std::remove(
        keyStore.getPublicKeyPath(keyName).c_str());
    [[maybe_unused]] const int secretResult = std::remove(
        keyStore.getSecretKeyPath(keyName).c_str());
}
