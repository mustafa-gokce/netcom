#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/Room.h"
#include "../apps/arena/include/RoomServer.h"
#include "../apps/arena/include/SnapshotBuilder.h"
#include "../apps/arena/include/World.h"
#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"
#include "../security/include/Crypto.h"
#include "../security/include/KeyStore.h"
#include "../security/include/TokenAuthority.h"
#include "../tests/MockClock.h"
#include "../tests/MockPlayer.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"

using namespace netcom;
using namespace std::chrono_literals;

class TestArenaCheats
{
public:
    /*
     * Arena cheats test fixture, a room node that demands tickets.
     */
    TestArenaCheats()
        : context()
        , mockClock(1000ms, 1700000000000ms)
        , ticketKey(Crypto::getRandomBytes(ArenaSettings::TICKET_KEY_SIZE))
        , roomNodeConfiguration()
        , roomServer(nullptr)
    {
        // initialize the configuration of a node with a ticket key on in-process endpoints
        this->roomNodeConfiguration.nodeId = 3;
        this->roomNodeConfiguration.commandEndpoint = TestSupport::getUniqueInprocEndpoint(
            "cheat-command");
        this->roomNodeConfiguration.snapshotEndpoint = TestSupport::getUniqueInprocEndpoint(
            "cheat-snapshot");
        this->roomNodeConfiguration.spectatorEndpoint = TestSupport::getUniqueInprocEndpoint(
            "cheat-spectator");
        this->roomNodeConfiguration.advertisedAddress = "127.0.0.1";
        this->roomNodeConfiguration.seed = 21;
        this->roomNodeConfiguration.roomCapacity = 4;
        this->roomNodeConfiguration.maximumRoomCount = 4;
        this->roomNodeConfiguration.ticketKey = this->ticketKey;
    }
    ~TestArenaCheats()
    {
        // close the room node before the context goes
        this->roomServer.reset(nullptr);
    }

    /*
     * Start the room node.
     */
    void startServer()
    {
        // the node starts its simulation
        this->roomServer.reset(
            new RoomServer::RoomServer(context, mockClock, "cheat room", roomNodeConfiguration));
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
     * Issue a ticket for a name and an audience under a key.
     */
    [[nodiscard]] std::vector<uint8_t> getTicket(const std::vector<uint8_t> &key,
                                                 const std::string &name,
                                                 const std::string &audience) const
    {
        // the binding is the name
        const TokenAuthority::TokenAuthority issuer(mockClock,
                                                    key,
                                                    ArenaSettings::TICKET_LIFETIME_MSEC);
        TokenAuthority::Token token;
        REQUIRE(issuer.issue(name, audience, std::vector<uint8_t>(name.cbegin(), name.cend()), token)
                == TokenAuthority::TokenStatusType::VALID);
        return TokenAuthority::getTokenBytes(token);
    }

    /*
     * Issue a good ticket of the node for a name and a room.
     */
    [[nodiscard]] std::vector<uint8_t> getGoodTicket(const std::string &name,
                                                     const uint32_t roomId) const
    {
        // the audience names this node and the room
        return this->getTicket(this->ticketKey,
                               name,
                               ArenaMessages::getTicketAudience(roomNodeConfiguration.nodeId,
                                                                roomId));
    }

    /*
     * Join with a ticket and get the status of the answer.
     */
    [[nodiscard]] ArenaDefinitions::ArenaStatusType getJoinStatus(MockPlayer::MockPlayer &player,
                                                                  const uint32_t roomId,
                                                                  const std::string &name,
                                                                  const std::vector<uint8_t> &ticket)
    {
        // send the join and wait for the answer to this request
        const uint64_t requestId = player.sendJoin(ArenaDefinitions::ARENA_PROTOCOL_VERSION,
                                                   roomId,
                                                   name,
                                                   ticket);
        uint64_t answeredRequestId = 0;
        const ArenaMessages::JoinResult joinResult = player.getJoinResult(answeredRequestId);
        REQUIRE(answeredRequestId == requestId);
        return joinResult.arenaStatusType;
    }

    /*
     * Run the ticks of the room node, up to the catch-up ticks of one wake-up at a time.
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

    // delete copy and move operators
    TestArenaCheats(const TestArenaCheats &other) = delete;
    TestArenaCheats &operator=(const TestArenaCheats &other) = delete;
    TestArenaCheats(TestArenaCheats &&other) noexcept = delete;
    TestArenaCheats &operator=(TestArenaCheats &&other) noexcept = delete;

protected:
    Context::Context context;             // context of the node and the players
    MockClock::MockClock mockClock;       // clock that the test moves
    const std::vector<uint8_t> ticketKey; // key of the tickets of the node
    RoomSimulation::RoomNodeConfiguration roomNodeConfiguration; // configuration of the node
    std::unique_ptr<RoomServer::RoomServer> roomServer;          // node under test
};

TEST_CASE_METHOD(TestArenaCheats,
                 "Arena cheats: a join without a ticket is refused",
                 "[ArenaCheats][testTicket]")
{
    // the node demands a ticket
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    REQUIRE(getJoinStatus(player, 1, "ada", std::vector<uint8_t>())
            == ArenaDefinitions::ArenaStatusType::TICKET_REQUIRED);
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(0));

    // the same name with a good ticket gets the seat
    REQUIRE(getJoinStatus(player, 1, "ada", getGoodTicket("ada", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestArenaCheats,
                 "Arena cheats: a replayed ticket gives TICKET_REUSED",
                 "[ArenaCheats][testTicket]")
{
    // one player uses the ticket
    startServer();
    MockPlayer::MockPlayer first(context, 1);
    MockPlayer::MockPlayer second(context, 2);
    REQUIRE(first.open(roomServer->getCommandEndpoint()));
    REQUIRE(second.open(roomServer->getCommandEndpoint()));
    const std::vector<uint8_t> ticket = getGoodTicket("ada", 1);
    REQUIRE(getJoinStatus(first, 1, "ada", ticket) == ArenaDefinitions::ArenaStatusType::ACCEPTED);

    // another session shows a copy of the ticket, it is refused and the first seat stays
    REQUIRE(getJoinStatus(second, 1, "ada", ticket)
            == ArenaDefinitions::ArenaStatusType::TICKET_REUSED);
    REQUIRE(getStatistics().reusedTicketCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(1));

    // the first player leaves and the ticket is still used up
    first.sendLeave();
    REQUIRE(TestSupport::waitFor(
        [this]() { return getStatistics().sessionCount == static_cast<uint64_t>(0); }));
    REQUIRE(getJoinStatus(second, 1, "ada", ticket)
            == ArenaDefinitions::ArenaStatusType::TICKET_REUSED);
    REQUIRE(getJoinStatus(second, 1, "ada", getGoodTicket("ada", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
}

TEST_CASE_METHOD(TestArenaCheats,
                 "Arena cheats: a full nonce table refuses new tickets until the used ones expire",
                 "[ArenaCheats][testTicket]")
{
    // a node that remembers two ticket nonces seats two players
    static constexpr size_t usedTicketCount = 2;
    roomNodeConfiguration.maximumUsedTicketCount = usedTicketCount;
    startServer();
    MockPlayer::MockPlayer first(context, 1);
    MockPlayer::MockPlayer second(context, 2);
    MockPlayer::MockPlayer third(context, 3);
    REQUIRE(first.open(roomServer->getCommandEndpoint()));
    REQUIRE(second.open(roomServer->getCommandEndpoint()));
    REQUIRE(third.open(roomServer->getCommandEndpoint()));
    const std::vector<uint8_t> firstTicket = getGoodTicket("ada", 1);
    REQUIRE(getJoinStatus(first, 1, "ada", firstTicket)
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(getJoinStatus(second, 1, "bob", getGoodTicket("bob", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);

    // a third good ticket finds the table full and gets no seat
    REQUIRE(getJoinStatus(third, 1, "eve", getGoodTicket("eve", 1))
            == ArenaDefinitions::ArenaStatusType::NODE_FULL);
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(2));

    // a leave frees the seat but not the nonce, the ticket stays used until it expires
    first.sendLeave();
    REQUIRE(TestSupport::waitFor(
        [this]() { return getStatistics().sessionCount == static_cast<uint64_t>(1); }));
    REQUIRE(getJoinStatus(third, 1, "eve", getGoodTicket("eve", 1))
            == ArenaDefinitions::ArenaStatusType::NODE_FULL);

    // once the used tickets expired, their nonces go and a fresh ticket gets the seat
    mockClock.advanceTime(ArenaSettings::TICKET_LIFETIME_MSEC + 1000ms);
    REQUIRE(getJoinStatus(third, 1, "eve", getGoodTicket("eve", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);

    // the forgotten nonce lets no replay in, its ticket is expired
    REQUIRE(getJoinStatus(first, 1, "ada", firstTicket)
            == ArenaDefinitions::ArenaStatusType::TICKET_EXPIRED);
}

TEST_CASE_METHOD(TestArenaCheats,
                 "Arena cheats: forged tickets are refused",
                 "[ArenaCheats][testTicket]")
{
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    const std::string audience = ArenaMessages::getTicketAudience(roomNodeConfiguration.nodeId, 1);

    // a ticket under another key
    const std::vector<uint8_t> otherKey = Crypto::getRandomBytes(ArenaSettings::TICKET_KEY_SIZE);
    REQUIRE(getJoinStatus(player, 1, "ada", getTicket(otherKey, "ada", audience))
            == ArenaDefinitions::ArenaStatusType::TICKET_INVALID);

    // random bytes and one byte of a good ticket changed, in the authenticator and in the middle
    REQUIRE(getJoinStatus(player, 1, "ada", Crypto::getRandomBytes(80))
            == ArenaDefinitions::ArenaStatusType::TICKET_INVALID);
    std::vector<uint8_t> tampered = getGoodTicket("ada", 1);
    tampered.at(tampered.size() - 1) ^= 0x01;
    REQUIRE(getJoinStatus(player, 1, "ada", tampered)
            == ArenaDefinitions::ArenaStatusType::TICKET_INVALID);
    tampered = getGoodTicket("ada", 1);
    tampered.at(tampered.size() / 2) ^= 0x01;
    REQUIRE(getJoinStatus(player, 1, "ada", tampered)
            == ArenaDefinitions::ArenaStatusType::TICKET_INVALID);

    // a good ticket of another player does not carry the name of this one
    REQUIRE(getJoinStatus(player, 1, "eve", getGoodTicket("ada", 1))
            == ArenaDefinitions::ArenaStatusType::TICKET_INVALID);

    // nothing was seated and every refusal was counted, a forged ticket does not use a nonce up
    REQUIRE(getStatistics().refusedTicketCount == static_cast<uint64_t>(5));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(0));
    REQUIRE(getJoinStatus(player, 1, "ada", getGoodTicket("ada", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
}

TEST_CASE_METHOD(TestArenaCheats,
                 "Arena cheats: an expired ticket is refused",
                 "[ArenaCheats][testTicket]")
{
    // a ticket that waits longer than its lifetime
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    const std::vector<uint8_t> ticket = getGoodTicket("ada", 1);
    mockClock.advanceTime(ArenaSettings::TICKET_LIFETIME_MSEC + 1000ms);
    REQUIRE(getJoinStatus(player, 1, "ada", ticket)
            == ArenaDefinitions::ArenaStatusType::TICKET_EXPIRED);
    REQUIRE(getStatistics().refusedTicketCount == static_cast<uint64_t>(1));

    // a fresh ticket works
    REQUIRE(getJoinStatus(player, 1, "ada", getGoodTicket("ada", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
}

TEST_CASE_METHOD(TestArenaCheats,
                 "Arena cheats: a ticket for another room or node is refused",
                 "[ArenaCheats][testTicket]")
{
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));

    const std::string name = "ada";
    const std::string otherNodeAudience
        = ArenaMessages::getTicketAudience(roomNodeConfiguration.nodeId + 1, 1);

    // a ticket for room 2 does not open room 1, and one for another node does not open this node
    REQUIRE(getJoinStatus(player, 1, "ada", getGoodTicket("ada", 2))
            == ArenaDefinitions::ArenaStatusType::TICKET_INVALID);
    REQUIRE(getJoinStatus(player, 1, name, getTicket(ticketKey, name, otherNodeAudience))
            == ArenaDefinitions::ArenaStatusType::TICKET_INVALID);

    // the ticket of the lobby for the lobby itself, a node token, is no join ticket either
    REQUIRE(getJoinStatus(player, 1, "ada", getTicket(ticketKey, "ada", "arena.lobby"))
            == ArenaDefinitions::ArenaStatusType::TICKET_INVALID);
    REQUIRE(getStatistics().refusedTicketCount == static_cast<uint64_t>(3));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestArenaCheats,
                 "Arena cheats: inputs from the future are refused and counted",
                 "[ArenaCheats][testSpeedHack]")
{
    // a player is seated and sees its first keyframe
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    REQUIRE(getJoinStatus(player, 1, "ada", getGoodTicket("ada", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    advanceTicks(2);
    REQUIRE(TestSupport::waitFor([&player]() {
        player.receiveAll();
        return player.getKeyframeCount() >= static_cast<uint64_t>(1);
    }));

    // five inputs beyond the lead of the room, to move ahead of the clock
    static constexpr uint64_t futureCount = 5;
    for (uint64_t sequence = 1; sequence <= futureCount; ++sequence) {
        player.sendInput(sequence,
                         player.getSnapshotTick() + ArenaSettings::MAXIMUM_INPUT_LEAD_TICKS + 20
                             + sequence,
                         ArenaDefinitions::INPUT_RIGHT);
    }
    REQUIRE(TestSupport::waitFor([this]() {
        return getStatistics().simulationStatistics.refusedInputCount == futureCount;
    }));

    // the player did not move and no input was acknowledged
    advanceTicks(3);
    player.receiveAll();
    REQUIRE(player.getAcknowledgedSequence() == static_cast<uint64_t>(0));
    REQUIRE(getStatistics().kickCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestArenaCheats,
                 "Arena cheats: a speed hacker walks no farther than an honest player",
                 "[ArenaCheats][testSpeedHack]")
{
    // the same room twice, an honest walker and a walker that sends many inputs for each tick and future ones
    Room::Room honestRoom(1, 5, 4);
    Room::Room hackerRoom(1, 5, 4);
    uint16_t honestId = 0;
    uint16_t hackerId = 0;
    REQUIRE(honestRoom.addPlayer("ada", 1700000000000ms, honestId)
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(hackerRoom.addPlayer("ada", 1700000000000ms, hackerId)
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    uint64_t honestSequence = 1;
    uint64_t hackerSequence = 1;
    std::vector<Room::RoomPacket> ignoredPackets;
    static constexpr size_t tickCount = 20;
    for (size_t index = 0; index < tickCount; ++index) {
        REQUIRE(honestRoom.addInput(honestId,
                                    ArenaMessages::InputMessage(honestSequence,
                                                                honestRoom.getTick() + 1,
                                                                ArenaDefinitions::INPUT_RIGHT))
                == ArenaDefinitions::InputVerdictType::ACCEPTED);
        ++honestSequence;
        REQUIRE(hackerRoom.addInput(hackerId,
                                    ArenaMessages::InputMessage(hackerSequence,
                                                                hackerRoom.getTick() + 1,
                                                                ArenaDefinitions::INPUT_RIGHT))
                == ArenaDefinitions::InputVerdictType::ACCEPTED);
        ++hackerSequence;
        for (size_t extra = 0; extra < 4; ++extra) {
            REQUIRE(hackerRoom.addInput(hackerId,
                                        ArenaMessages::InputMessage(hackerSequence,
                                                                    hackerRoom.getTick() + 1,
                                                                    ArenaDefinitions::INPUT_RIGHT))
                    != ArenaDefinitions::InputVerdictType::ACCEPTED);
            ++hackerSequence;
            REQUIRE(hackerRoom.addInput(hackerId,
                                        ArenaMessages::InputMessage(
                                            hackerSequence,
                                            hackerRoom.getTick() + 1
                                                + ArenaSettings::MAXIMUM_INPUT_LEAD_TICKS + 5,
                                            ArenaDefinitions::INPUT_RIGHT))
                    == ArenaDefinitions::InputVerdictType::TOO_EARLY);
            ++hackerSequence;
        }
        honestRoom.step(1700000000000ms, ignoredPackets);
        hackerRoom.step(1700000000000ms, ignoredPackets);
    }

    // both stand at the same place
    World::Entity honestEntity;
    World::Entity hackerEntity;
    REQUIRE(honestRoom.getWorld().getEntity(honestId, honestEntity));
    REQUIRE(hackerRoom.getWorld().getEntity(hackerId, hackerEntity));
    REQUIRE(hackerEntity.positionX == honestEntity.positionX);
    REQUIRE(hackerEntity.positionY == honestEntity.positionY);
    REQUIRE(honestRoom.getChecksum() == hackerRoom.getChecksum());
}

TEST_CASE_METHOD(TestArenaCheats,
                 "Arena cheats: an input flood is rate limited, then kicked and banned",
                 "[ArenaCheats][testFlood]")
{
    // two players, one of them floods the node without a tick between the messages
    startServer();
    MockPlayer::MockPlayer flooder(context, 1);
    MockPlayer::MockPlayer honest(context, 2);
    REQUIRE(flooder.open(roomServer->getCommandEndpoint()));
    REQUIRE(honest.open(roomServer->getCommandEndpoint()));
    REQUIRE(getJoinStatus(flooder, 1, "mallory", getGoodTicket("mallory", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(getJoinStatus(honest, 1, "ada", getGoodTicket("ada", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    static constexpr uint64_t floodCount = 200;
    for (uint64_t sequence = 1; sequence <= floodCount; ++sequence) {
        flooder.sendInput(sequence, 1, ArenaDefinitions::INPUT_RIGHT);
    }

    // the node dropped what is above the burst, then kicked the flooder for good
    Envelope::Envelope kickEnvelope;
    REQUIRE(TestSupport::waitFor([&flooder, &kickEnvelope]() {
        return flooder.take(ArenaDefinitions::ArenaMessageType::KICK, kickEnvelope);
    }));
    const ArenaMessages::KickMessage kickMessage(kickEnvelope.getBody().data(),
                                                 kickEnvelope.getBody().size());
    REQUIRE(kickMessage.getKickReasonType() == ArenaDefinitions::KickReasonType::FLOODING);
    REQUIRE(getStatistics().rateLimitedCount
            >= static_cast<uint64_t>(ArenaSettings::KICK_REJECTED_INPUT_COUNT));
    REQUIRE(getStatistics().kickCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
    REQUIRE(TestSupport::waitFor([this]() {
        return getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(1);
    }));

    // the name is banned even with a new ticket and a new session id
    MockPlayer::MockPlayer returning(context, 3);
    REQUIRE(returning.open(roomServer->getCommandEndpoint()));
    REQUIRE(getJoinStatus(returning, 1, "mallory", getGoodTicket("mallory", 1))
            == ArenaDefinitions::ArenaStatusType::BANNED);
    REQUIRE(getStatistics().bannedJoinCount == static_cast<uint64_t>(1));

    // another name is welcome and the ban ends after the ban period
    REQUIRE(getJoinStatus(returning, 1, "grace", getGoodTicket("grace", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    mockClock.advanceTime(ArenaSettings::BAN_PERIOD_MSEC + ArenaSettings::TICK_PERIOD_MSEC);
    MockPlayer::MockPlayer later(context, 4);
    REQUIRE(later.open(roomServer->getCommandEndpoint()));
    REQUIRE(getJoinStatus(later, 1, "mallory", getGoodTicket("mallory", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
}

TEST_CASE_METHOD(TestArenaCheats,
                 "Arena cheats: a player whose inputs the room keeps refusing is kicked and banned",
                 "[ArenaCheats][testCheating]")
{
    // a player is seated in room 1
    startServer();
    MockPlayer::MockPlayer cheater(context, 1);
    REQUIRE(cheater.open(roomServer->getCommandEndpoint()));
    REQUIRE(getJoinStatus(cheater, 1, "mallory", getGoodTicket("mallory", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    advanceTicks(1);

    // inputs for ticks far ahead, one a refill period, so the rate limit never drops one
    static constexpr uint64_t futureTick = 1000000;
    for (uint64_t sequence = 1; sequence <= ArenaSettings::KICK_REJECTED_INPUT_COUNT; ++sequence) {
        mockClock.advanceTime(ArenaSettings::INPUT_REFILL_PERIOD_MSEC);
        [[maybe_unused]] const uint64_t requestId = cheater.sendInput(sequence,
                                                                      futureTick + sequence,
                                                                      ArenaDefinitions::INPUT_RIGHT);
        REQUIRE(TestSupport::waitFor([this, sequence]() {
            return getStatistics().simulationStatistics.refusedInputCount >= sequence;
        }));
    }

    // the room kicks the player for cheating, not for flooding
    Envelope::Envelope kickEnvelope;
    REQUIRE(TestSupport::waitFor([&cheater, &kickEnvelope]() {
        return cheater.take(ArenaDefinitions::ArenaMessageType::KICK, kickEnvelope);
    }));
    const ArenaMessages::KickMessage kickMessage(kickEnvelope.getBody().data(),
                                                 kickEnvelope.getBody().size());
    REQUIRE(kickMessage.getKickReasonType() == ArenaDefinitions::KickReasonType::CHEATING);
    REQUIRE(getStatistics().rateLimitedCount == static_cast<uint64_t>(0));
    REQUIRE(getStatistics().kickCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().simulationStatistics.kickCount == static_cast<uint64_t>(1));
    REQUIRE(getStatistics().simulationStatistics.refusedInputCount
            == static_cast<uint64_t>(ArenaSettings::KICK_REJECTED_INPUT_COUNT));
    REQUIRE(TestSupport::waitFor([this]() {
        return getStatistics().sessionCount == static_cast<uint64_t>(0)
               && getStatistics().simulationStatistics.playerCount == static_cast<uint64_t>(0);
    }));

    // the name is banned even with a new ticket and a new session id
    MockPlayer::MockPlayer returning(context, 2);
    REQUIRE(returning.open(roomServer->getCommandEndpoint()));
    REQUIRE(getJoinStatus(returning, 1, "mallory", getGoodTicket("mallory", 1))
            == ArenaDefinitions::ArenaStatusType::BANNED);
    REQUIRE(getStatistics().bannedJoinCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestArenaCheats,
                 "Arena cheats: a steady honest rate is never limited",
                 "[ArenaCheats][testFlood]")
{
    // an honest client sends one input for each tick for many ticks
    startServer();
    MockPlayer::MockPlayer player(context, 1);
    REQUIRE(player.open(roomServer->getCommandEndpoint()));
    REQUIRE(getJoinStatus(player, 1, "ada", getGoodTicket("ada", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    advanceTicks(1);
    static constexpr uint64_t inputCount = 100;
    for (uint64_t sequence = 1; sequence <= inputCount; ++sequence) {
        player.sendInput(sequence, player.getSnapshotTick() + 2, ArenaDefinitions::INPUT_UP);
        advanceTicks(1);
        player.receiveAll();
    }
    REQUIRE(getStatistics().rateLimitedCount == static_cast<uint64_t>(0));
    REQUIRE(getStatistics().kickCount == static_cast<uint64_t>(0));
    REQUIRE(getStatistics().sessionCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestArenaCheats,
                 "Arena cheats: an empty-prefix subscriber sees no player or projectile",
                 "[ArenaCheats][testInterest]")
{
    // a room with two players on a node
    startServer();
    MockPlayer::MockPlayer first(context, 1);
    MockPlayer::MockPlayer second(context, 2);
    REQUIRE(first.open(roomServer->getCommandEndpoint()));
    REQUIRE(second.open(roomServer->getCommandEndpoint()));
    REQUIRE(getJoinStatus(first, 1, "ada", getGoodTicket("ada", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(getJoinStatus(second, 1, "bob", getGoodTicket("bob", 1))
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);

    // an outsider subscribes to everything on the snapshot endpoint, no ticket and no session
    Socket::Socket outsider(context, Definitions::SocketType::SUB, "outsider");
    REQUIRE(outsider.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(outsider.connect(roomServer->getSnapshotEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(outsider.subscribe("") == Definitions::SocketStatusType::OPENED);

    // the players fire and move while the outsider listens for a few keyframe intervals
    std::vector<zmq::message_t> frames;
    size_t keyframeCount = 0;
    size_t rosterCount = 0;
    size_t deltaCount = 0;
    size_t pickupCount = 0;
    const size_t tickCount = ArenaSettings::KEYFRAME_INTERVAL_TICKS * 3;
    for (size_t index = 0; index < tickCount; ++index) {
        first.receiveAll();
        second.receiveAll();
        const uint64_t tick = first.getSnapshotTick() + 1;
        first.sendInput(index + 1,
                        tick,
                        index % 2 == 0 ? ArenaDefinitions::INPUT_FIRE
                                       : ArenaDefinitions::INPUT_RIGHT);
        second.sendInput(index + 1,
                         tick,
                         index % 3 == 0 ? ArenaDefinitions::INPUT_FIRE
                                        : ArenaDefinitions::INPUT_LEFT);
        advanceTicks(1);
        while (outsider.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            REQUIRE(frames.size() == static_cast<size_t>(2));
            Envelope::Envelope envelope;
            REQUIRE(Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                           frames.at(1).size(),
                                           envelope)
                    == Definitions::MessageStatusType::DECODED);
            const uint16_t messageType = envelope.getMessageType();
            if (messageType
                == ArenaDefinitions::fromArenaMessageType(
                    ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME)) {
                const ArenaMessages::KeyframeMessage keyframeMessage(envelope.getBody().data(),
                                                                     envelope.getBody().size());
                REQUIRE(keyframeMessage.getValid());
                ++keyframeCount;
                for (size_t entityIndex = 0; entityIndex < keyframeMessage.getEntityStates().size();
                     ++entityIndex) {
                    const ArenaDefinitions::EntityKindType entityKindType
                        = keyframeMessage.getEntityStates().at(entityIndex).entityKindType;
                    REQUIRE(entityKindType == ArenaDefinitions::EntityKindType::PICKUP);
                    ++pickupCount;
                }
            } else if (messageType
                       == ArenaDefinitions::fromArenaMessageType(
                           ArenaDefinitions::ArenaMessageType::ROOM_DELTA)) {
                const ArenaMessages::DeltaMessage deltaMessage(envelope.getBody().data(),
                                                               envelope.getBody().size());
                REQUIRE(deltaMessage.getValid());
                ++deltaCount;
                for (size_t changeIndex = 0; changeIndex < deltaMessage.getEntityChanges().size();
                     ++changeIndex) {
                    const ArenaMessages::EntityChange &entityChange
                        = deltaMessage.getEntityChanges().at(changeIndex);
                    if ((entityChange.changeMask & ArenaDefinitions::CHANGE_KIND) != 0) {
                        REQUIRE(entityChange.entityState.entityKindType
                                == ArenaDefinitions::EntityKindType::PICKUP);
                    }
                }
            } else {
                REQUIRE(messageType
                        == ArenaDefinitions::fromArenaMessageType(
                            ArenaDefinitions::ArenaMessageType::ROSTER));
                const ArenaMessages::RosterMessage rosterMessage(envelope.getBody().data(),
                                                                 envelope.getBody().size());
                REQUIRE(rosterMessage.getValid());
                REQUIRE(rosterMessage.getRosterEntries().size() == static_cast<size_t>(2));
                ++rosterCount;
            }
        }
    }

    // the outsider saw the room, and only its public part
    REQUIRE(keyframeCount >= static_cast<size_t>(1));
    REQUIRE(rosterCount >= static_cast<size_t>(1));
    REQUIRE(deltaCount >= static_cast<size_t>(1));
    REQUIRE(pickupCount >= static_cast<size_t>(1));
}
