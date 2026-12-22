#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/InterestFilter.h"
#include "../apps/arena/include/ReplayPlayer.h"
#include "../apps/arena/include/Room.h"

using namespace netcom;
using namespace std::chrono_literals;

class TestRoom
{
public:
    /*
     * Room test fixture.
     */
    TestRoom()
        : wallTime(1700000000000ms)
        , roomPackets()
        , replayPaths()
    {
        // initialize the packets of the latest ticks
        this->roomPackets.clear();
    }
    ~TestRoom()
    {
        // remove the replay files of the tests
        for (size_t index = 0; index < this->replayPaths.size(); ++index) {
            [[maybe_unused]] const int result = std::remove(this->replayPaths.at(index).c_str());
        }
    }

    /*
     * Seat a player and require that it got a seat, get its entity id.
     */
    [[nodiscard]] uint16_t getSeatedPlayer(Room::Room &room, const std::string &name) const
    {
        // seat the player
        uint16_t entityId = 0;
        REQUIRE(room.addPlayer(name, this->wallTime, entityId)
                == ArenaDefinitions::ArenaStatusType::ACCEPTED);
        REQUIRE_FALSE(entityId == static_cast<uint16_t>(0));

        // expose the entity id
        return entityId;
    }

    /*
     * Run the ticks and keep the packets of the last one.
     */
    void runTicks(Room::Room &room, const size_t tickCount)
    {
        // run every tick
        for (size_t index = 0; index < tickCount; ++index) {
            this->roomPackets.clear();
            room.step(this->wallTime, this->roomPackets);
        }
    }

    /*
     * Get the packets of the last tick of one channel and entity, in the order of the tick.
     */
    [[nodiscard]] std::vector<Room::RoomPacket> getPackets(
        const ArenaDefinitions::ChannelType channelType, const uint16_t entityId) const
    {
        // keep the packets of the channel
        std::vector<Room::RoomPacket> channelPackets;
        for (size_t index = 0; index < this->roomPackets.size(); ++index) {
            const Room::RoomPacket &roomPacket = this->roomPackets.at(index);
            if (roomPacket.channelType == channelType && roomPacket.entityId == entityId) {
                channelPackets.push_back(roomPacket);
            }
        }
        return channelPackets;
    }

    /*
     * Get the number of packets of the last tick with a message type.
     */
    [[nodiscard]] size_t getPacketCount(
        const ArenaDefinitions::ArenaMessageType arenaMessageType) const
    {
        // count the packets
        size_t packetCount = 0;
        for (size_t index = 0; index < this->roomPackets.size(); ++index) {
            if (this->roomPackets.at(index).messageType
                == ArenaDefinitions::fromArenaMessageType(arenaMessageType)) {
                ++packetCount;
            }
        }
        return packetCount;
    }

    /*
     * Get the entity states of a keyframe packet.
     */
    [[nodiscard]] static std::vector<ArenaMessages::EntityState> getKeyframeStates(
        const Room::RoomPacket &roomPacket)
    {
        // decode the keyframe
        const ArenaMessages::KeyframeMessage keyframeMessage(roomPacket.body.data(),
                                                             roomPacket.body.size());
        REQUIRE(keyframeMessage.getValid());
        return keyframeMessage.getEntityStates();
    }

    /*
     * Get whether the states hold an entity of the kind.
     */
    [[nodiscard]] static bool getHoldsKind(
        const std::vector<ArenaMessages::EntityState> &entityStates,
        const ArenaDefinitions::EntityKindType entityKindType)
    {
        // look for the kind
        for (size_t index = 0; index < entityStates.size(); ++index) {
            if (entityStates.at(index).entityKindType == entityKindType) {
                return true;
            }
        }
        return false;
    }

    /*
     * Get whether the states hold an entity id.
     */
    [[nodiscard]] static bool getHoldsEntity(
        const std::vector<ArenaMessages::EntityState> &entityStates, const uint16_t entityId)
    {
        // look for the id
        for (size_t index = 0; index < entityStates.size(); ++index) {
            if (entityStates.at(index).entityId == entityId) {
                return true;
            }
        }
        return false;
    }

    /*
     * Get the input of a player for the tick after the latest one.
     */
    [[nodiscard]] static ArenaMessages::InputMessage getInput(const Room::Room &room,
                                                              const uint64_t sequence,
                                                              const uint8_t inputFlags)
    {
        // the input is for the tick that the next step runs
        return ArenaMessages::InputMessage(sequence, room.getTick() + 1, inputFlags);
    }

    /*
     * Keep the path of a replay file, so the fixture removes it.
     */
    void setReplayPath(const std::string &replayPath)
    {
        // keep track of the file
        this->replayPaths.push_back(replayPath);
    }

    // delete copy and move operators
    TestRoom(const TestRoom &other) = delete;
    TestRoom &operator=(const TestRoom &other) = delete;
    TestRoom(TestRoom &&other) noexcept = delete;
    TestRoom &operator=(TestRoom &&other) noexcept = delete;

protected:
    static constexpr uint64_t seed = 7;   // seed of the rooms of the tests
    static constexpr size_t capacity = 4; // seats of the rooms of the tests

    const std::chrono::milliseconds wallTime;  // wall time of the replay records
    std::vector<Room::RoomPacket> roomPackets; // packets of the latest tick
    std::vector<std::string> replayPaths;      // replay files that the fixture removes
};

TEST_CASE_METHOD(TestRoom, "Room reports its identity and starts empty", "[Room][getRoomId]")
{
    // create the room
    Room::Room room(9, seed, capacity);

    // the room starts without players or ticks
    REQUIRE(room.getRoomId() == static_cast<uint32_t>(9));
    REQUIRE(room.getSeed() == seed);
    REQUIRE(room.getCapacity() == capacity);
    REQUIRE(room.getTick() == static_cast<uint64_t>(0));
    REQUIRE(room.getPlayerCount() == static_cast<size_t>(0));
    REQUIRE(room.getRoomPlayers().empty());
    REQUIRE_FALSE(room.getWatched());
    REQUIRE(room.getReplayPath().empty());
    REQUIRE(room.getChecksum() == room.getWorld().getChecksum());
}

TEST_CASE_METHOD(TestRoom, "Room seats players with their names and entity ids", "[Room][addPlayer]")
{
    // seat two players
    Room::Room room(1, seed, capacity);
    const uint16_t firstEntityId = getSeatedPlayer(room, "ada");
    const uint16_t secondEntityId = getSeatedPlayer(room, "bob_2");

    // the seats have different ids and the names
    REQUIRE_FALSE(firstEntityId == secondEntityId);
    REQUIRE(room.getPlayerCount() == static_cast<size_t>(2));
    const std::vector<Room::RoomPlayer> roomPlayers = room.getRoomPlayers();
    REQUIRE(roomPlayers.size() == static_cast<size_t>(2));
    REQUIRE(roomPlayers.at(0).entityId == firstEntityId);
    REQUIRE(roomPlayers.at(0).name == "ada");
    REQUIRE(roomPlayers.at(0).score == static_cast<uint32_t>(0));
    REQUIRE(roomPlayers.at(0).connected);
    REQUIRE(roomPlayers.at(1).entityId == secondEntityId);
    REQUIRE(roomPlayers.at(1).name == "bob_2");

    // a seated player is found by its entity id
    Room::RoomPlayer roomPlayer;
    REQUIRE(room.getRoomPlayer(secondEntityId, roomPlayer));
    REQUIRE(roomPlayer.name == "bob_2");
    REQUIRE_FALSE(room.getRoomPlayer(999, roomPlayer));
    REQUIRE(room.getWorld().getPlayerCount() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestRoom, "Room refuses a name that is not valid", "[Room][addPlayer]")
{
    // every invalid name gets NAME_INVALID and no seat
    Room::Room room(1, seed, capacity);
    static const std::vector<std::string> names
        = {"", "has space", "semi;colon", "seventeen_letters_", "a/b", "name\n"};
    for (size_t index = 0; index < names.size(); ++index) {
        uint16_t entityId = 77;
        REQUIRE(room.addPlayer(names.at(index), wallTime, entityId)
                == ArenaDefinitions::ArenaStatusType::NAME_INVALID);
        REQUIRE(entityId == static_cast<uint16_t>(0));
    }
    REQUIRE(room.getPlayerCount() == static_cast<size_t>(0));

    // the longest valid name and the shortest one are seated
    REQUIRE_FALSE(getSeatedPlayer(room, "sixteen_letters_") == static_cast<uint16_t>(0));
    REQUIRE_FALSE(getSeatedPlayer(room, "z") == static_cast<uint16_t>(0));
}

TEST_CASE_METHOD(TestRoom, "Room refuses a player above its capacity", "[Room][addPlayer]")
{
    // fill every seat
    Room::Room room(1, seed, 2);
    const uint16_t firstEntityId = getSeatedPlayer(room, "ada");
    const uint16_t secondEntityId = getSeatedPlayer(room, "bob");

    // the next player finds the room full
    uint16_t entityId = 55;
    REQUIRE(room.addPlayer("cyd", wallTime, entityId)
            == ArenaDefinitions::ArenaStatusType::ROOM_FULL);
    REQUIRE(entityId == static_cast<uint16_t>(0));
    REQUIRE(room.getPlayerCount() == static_cast<size_t>(2));

    // a seat that was freed is taken by the next player
    REQUIRE(room.removePlayer(secondEntityId, wallTime));
    REQUIRE(room.getPlayerCount() == static_cast<size_t>(1));
    const uint16_t thirdEntityId = getSeatedPlayer(room, "cyd");
    REQUIRE_FALSE(thirdEntityId == firstEntityId);
    REQUIRE(room.getPlayerCount() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestRoom, "Room removes a seated player only once", "[Room][removePlayer]")
{
    // seat and remove a player
    Room::Room room(1, seed, capacity);
    const uint16_t entityId = getSeatedPlayer(room, "ada");
    REQUIRE(room.removePlayer(entityId, wallTime));

    // the second removal and the removal of a stranger find nobody
    REQUIRE_FALSE(room.removePlayer(entityId, wallTime));
    REQUIRE_FALSE(room.removePlayer(4000, wallTime));
    REQUIRE(room.getPlayerCount() == static_cast<size_t>(0));
    REQUIRE(room.getWorld().getPlayerCount() == static_cast<size_t>(0));

    // an input of the removed player is unknown
    REQUIRE(room.addInput(entityId, getInput(room, 1, ArenaDefinitions::INPUT_RIGHT))
            == ArenaDefinitions::InputVerdictType::UNKNOWN);
}

TEST_CASE_METHOD(TestRoom,
                 "Room sends a keyframe to a new player and deltas after it",
                 "[Room][step]")
{
    // the first tick of a player is a keyframe on its own channel
    Room::Room room(1, seed, capacity);
    const uint16_t entityId = getSeatedPlayer(room, "ada");
    runTicks(room, 1);
    std::vector<Room::RoomPacket> playerPackets = getPackets(ArenaDefinitions::ChannelType::PLAYER,
                                                             entityId);
    REQUIRE(playerPackets.size() == static_cast<size_t>(1));
    REQUIRE(playerPackets.at(0).messageType
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME));
    const ArenaMessages::KeyframeMessage firstKeyframe(playerPackets.at(0).body.data(),
                                                       playerPackets.at(0).body.size());
    REQUIRE(firstKeyframe.getValid());
    REQUIRE(firstKeyframe.getTick() == static_cast<uint64_t>(1));
    REQUIRE(getHoldsEntity(firstKeyframe.getEntityStates(), entityId));

    // the next tick is a delta against the keyframe
    runTicks(room, 1);
    playerPackets = getPackets(ArenaDefinitions::ChannelType::PLAYER, entityId);
    REQUIRE(playerPackets.size() == static_cast<size_t>(1));
    REQUIRE(playerPackets.at(0).messageType
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::PLAYER_DELTA));
    const ArenaMessages::DeltaMessage delta(playerPackets.at(0).body.data(),
                                            playerPackets.at(0).body.size());
    REQUIRE(delta.getValid());
    REQUIRE(delta.getTick() == static_cast<uint64_t>(2));
    REQUIRE(delta.getBaseTick() == static_cast<uint64_t>(1));

    // the keyframe interval brings the next keyframe
    runTicks(room, ArenaSettings::KEYFRAME_INTERVAL_TICKS - 1);
    playerPackets = getPackets(ArenaDefinitions::ChannelType::PLAYER, entityId);
    REQUIRE(playerPackets.size() == static_cast<size_t>(1));
    REQUIRE(playerPackets.at(0).messageType
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME));
}

TEST_CASE_METHOD(TestRoom,
                 "Room gives a player that joins later a keyframe of its own",
                 "[Room][step]")
{
    // the first player is past its keyframe
    Room::Room room(1, seed, capacity);
    const uint16_t firstEntityId = getSeatedPlayer(room, "ada");
    runTicks(room, 3);

    // the second player joins and gets a keyframe while the first gets a delta
    const uint16_t secondEntityId = getSeatedPlayer(room, "bob");
    runTicks(room, 1);
    const std::vector<Room::RoomPacket> firstPackets
        = getPackets(ArenaDefinitions::ChannelType::PLAYER, firstEntityId);
    const std::vector<Room::RoomPacket> secondPackets
        = getPackets(ArenaDefinitions::ChannelType::PLAYER, secondEntityId);
    REQUIRE(firstPackets.size() == static_cast<size_t>(1));
    REQUIRE(secondPackets.size() == static_cast<size_t>(1));
    REQUIRE(firstPackets.at(0).messageType
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::PLAYER_DELTA));
    REQUIRE(secondPackets.at(0).messageType
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME));

    // the room topic gets a keyframe and the roster for the new player too
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME)
            == static_cast<size_t>(1));
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::ROSTER) == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRoom,
                 "Room answers a keyframe request of every channel with a keyframe",
                 "[Room][requestKeyframe]")
{
    // run past the first keyframe
    Room::Room room(1, seed, capacity);
    const uint16_t entityId = getSeatedPlayer(room, "ada");
    runTicks(room, 3);
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::PLAYER_DELTA)
            == static_cast<size_t>(1));
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::ROOM_DELTA)
            == static_cast<size_t>(1));

    // a request of the player channel makes only its next snapshot a keyframe
    room.requestKeyframe(entityId, ArenaDefinitions::ChannelType::PLAYER);
    runTicks(room, 1);
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME)
            == static_cast<size_t>(1));
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::ROOM_DELTA)
            == static_cast<size_t>(1));

    // many requests of the room channel in one tick cost one keyframe
    room.requestKeyframe(entityId, ArenaDefinitions::ChannelType::ROOM);
    room.requestKeyframe(entityId, ArenaDefinitions::ChannelType::ROOM);
    room.requestKeyframe(0, ArenaDefinitions::ChannelType::ROOM);
    runTicks(room, 1);
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME)
            == static_cast<size_t>(1));
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::PLAYER_DELTA)
            == static_cast<size_t>(1));
    runTicks(room, 1);
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::ROOM_DELTA)
            == static_cast<size_t>(1));

    // a request of an unknown player or of an unknown channel changes nothing
    room.requestKeyframe(4000, ArenaDefinitions::ChannelType::PLAYER);
    room.requestKeyframe(entityId, ArenaDefinitions::ChannelType::UNKNOWN);
    runTicks(room, 1);
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::PLAYER_DELTA)
            == static_cast<size_t>(1));
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::ROOM_DELTA)
            == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRoom, "Room puts only public state on the room topic", "[Room][step]")
{
    // two players and some ticks
    Room::Room room(1, seed, capacity);
    const uint16_t firstEntityId = getSeatedPlayer(room, "ada");
    const uint16_t secondEntityId = getSeatedPlayer(room, "bob");
    runTicks(room, 1);

    // the room keyframe holds pickups and no player
    const std::vector<Room::RoomPacket> topicPackets
        = getPackets(ArenaDefinitions::ChannelType::ROOM, 0);
    REQUIRE_FALSE(topicPackets.empty());
    REQUIRE(topicPackets.at(0).messageType
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME));
    const std::vector<ArenaMessages::EntityState> publicStates = getKeyframeStates(
        topicPackets.at(0));
    REQUIRE(getHoldsKind(publicStates, ArenaDefinitions::EntityKindType::PICKUP));
    REQUIRE_FALSE(getHoldsKind(publicStates, ArenaDefinitions::EntityKindType::PLAYER));
    REQUIRE_FALSE(getHoldsKind(publicStates, ArenaDefinitions::EntityKindType::PROJECTILE));
    REQUIRE_FALSE(getHoldsEntity(publicStates, firstEntityId));
    REQUIRE_FALSE(getHoldsEntity(publicStates, secondEntityId));
}

TEST_CASE_METHOD(TestRoom,
                 "Room filters the view of every player by distance and line of sight",
                 "[Room][step]")
{
    // find a seed where the two players do not see each other
    uint64_t foundSeed = 0;
    for (uint64_t candidateSeed = 1; candidateSeed < 200 && foundSeed == 0; ++candidateSeed) {
        Room::Room candidateRoom(1, candidateSeed, capacity);
        const uint16_t firstEntityId = getSeatedPlayer(candidateRoom, "ada");
        const uint16_t secondEntityId = getSeatedPlayer(candidateRoom, "bob");
        const InterestFilter::InterestFilter candidateFilter(candidateRoom.getWorld(),
                                                             ArenaSettings::VIEW_RADIUS);
        World::Entity firstEntity;
        World::Entity secondEntity;
        REQUIRE(candidateRoom.getWorld().getEntity(firstEntityId, firstEntity));
        REQUIRE(candidateRoom.getWorld().getEntity(secondEntityId, secondEntity));
        if (!candidateFilter.getVisible(firstEntity, secondEntity)
            && !candidateFilter.getVisible(secondEntity, firstEntity)) {
            foundSeed = candidateSeed;
        }
    }
    REQUIRE_FALSE(foundSeed == static_cast<uint64_t>(0));

    // each player sees itself and not the other one, the room topic shows neither
    Room::Room room(1, foundSeed, capacity);
    const uint16_t firstEntityId = getSeatedPlayer(room, "ada");
    const uint16_t secondEntityId = getSeatedPlayer(room, "bob");
    runTicks(room, 1);
    const std::vector<Room::RoomPacket> firstPackets
        = getPackets(ArenaDefinitions::ChannelType::PLAYER, firstEntityId);
    const std::vector<Room::RoomPacket> secondPackets
        = getPackets(ArenaDefinitions::ChannelType::PLAYER, secondEntityId);
    REQUIRE(firstPackets.size() == static_cast<size_t>(1));
    REQUIRE(secondPackets.size() == static_cast<size_t>(1));
    const std::vector<ArenaMessages::EntityState> firstStates = getKeyframeStates(
        firstPackets.at(0));
    const std::vector<ArenaMessages::EntityState> secondStates = getKeyframeStates(
        secondPackets.at(0));
    REQUIRE(getHoldsEntity(firstStates, firstEntityId));
    REQUIRE_FALSE(getHoldsEntity(firstStates, secondEntityId));
    REQUIRE(getHoldsEntity(secondStates, secondEntityId));
    REQUIRE_FALSE(getHoldsEntity(secondStates, firstEntityId));
}

TEST_CASE_METHOD(TestRoom,
                 "Room acknowledges the applied input sequence in the view of the player",
                 "[Room][addInput]")
{
    // queue one input for the next tick
    Room::Room room(1, seed, capacity);
    const uint16_t entityId = getSeatedPlayer(room, "ada");
    REQUIRE(room.addInput(entityId, getInput(room, 5, ArenaDefinitions::INPUT_RIGHT))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    runTicks(room, 1);

    // the keyframe carries the sequence of the input that the tick applied
    const std::vector<Room::RoomPacket> playerPackets
        = getPackets(ArenaDefinitions::ChannelType::PLAYER, entityId);
    REQUIRE(playerPackets.size() == static_cast<size_t>(1));
    const ArenaMessages::KeyframeMessage keyframe(playerPackets.at(0).body.data(),
                                                  playerPackets.at(0).body.size());
    REQUIRE(keyframe.getValid());
    REQUIRE(keyframe.getAcknowledgedSequence() == static_cast<uint64_t>(5));

    // the room topic carries no acknowledgement
    const std::vector<Room::RoomPacket> topicPackets
        = getPackets(ArenaDefinitions::ChannelType::ROOM, 0);
    const ArenaMessages::KeyframeMessage topicKeyframe(topicPackets.at(0).body.data(),
                                                       topicPackets.at(0).body.size());
    REQUIRE(topicKeyframe.getAcknowledgedSequence() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestRoom,
                 "Room refuses inputs that break the rules and counts them",
                 "[Room][addInput]")
{
    // an honest input is accepted
    Room::Room room(1, seed, capacity);
    const uint16_t entityId = getSeatedPlayer(room, "ada");
    REQUIRE(room.addInput(entityId, getInput(room, 1, ArenaDefinitions::INPUT_UP))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);

    // a second input for the same tick, a replayed sequence, a future tick and unknown flags are refused
    REQUIRE(room.addInput(entityId, getInput(room, 2, ArenaDefinitions::INPUT_UP))
            == ArenaDefinitions::InputVerdictType::OVER_RATE);
    REQUIRE(room.addInput(entityId, getInput(room, 1, ArenaDefinitions::INPUT_UP))
            == ArenaDefinitions::InputVerdictType::DUPLICATE);
    REQUIRE(
        room.addInput(entityId,
                      ArenaMessages::InputMessage(3,
                                                  room.getTick() + 1
                                                      + ArenaSettings::MAXIMUM_INPUT_LEAD_TICKS + 1,
                                                  ArenaDefinitions::INPUT_UP))
        == ArenaDefinitions::InputVerdictType::TOO_EARLY);
    REQUIRE(room.addInput(entityId, ArenaMessages::InputMessage(4, room.getTick() + 2, 0x80))
            == ArenaDefinitions::InputVerdictType::INVALID_FLAGS);

    // the player record counts the refusals
    Room::RoomPlayer roomPlayer;
    REQUIRE(room.getRoomPlayer(entityId, roomPlayer));
    REQUIRE(roomPlayer.refusedInputCount == static_cast<uint64_t>(4));
}

TEST_CASE_METHOD(TestRoom,
                 "Room counts late inputs as refused but not towards a kick",
                 "[Room][addInput]")
{
    // a player that lags: each tick one accepted input and one for a tick behind the lag window
    Room::Room room(1, seed, capacity);
    const uint16_t entityId = getSeatedPlayer(room, "ada");
    std::vector<Room::RoomPacket> ignoredPackets;
    for (uint32_t index = 0; index < ArenaSettings::MAXIMUM_INPUT_LAG_TICKS + 2; ++index) {
        room.step(wallTime, ignoredPackets);
    }
    uint64_t sequence = 1;
    static constexpr size_t tickCount = 2 * ArenaSettings::KICK_REJECTED_INPUT_COUNT;
    for (size_t index = 0; index < tickCount; ++index) {
        REQUIRE(room.addInput(entityId, getInput(room, sequence, ArenaDefinitions::INPUT_RIGHT))
                == ArenaDefinitions::InputVerdictType::ACCEPTED);
        ++sequence;
        const uint64_t lateTick = room.getTick() - ArenaSettings::MAXIMUM_INPUT_LAG_TICKS - 1;
        REQUIRE(room.addInput(entityId,
                              ArenaMessages::InputMessage(sequence,
                                                          lateTick,
                                                          ArenaDefinitions::INPUT_RIGHT))
                == ArenaDefinitions::InputVerdictType::TOO_LATE);
        ++sequence;
        room.step(wallTime, ignoredPackets);
    }

    // every refusal is counted, none of them towards a kick
    Room::RoomPlayer roomPlayer;
    REQUIRE(room.getRoomPlayer(entityId, roomPlayer));
    REQUIRE(roomPlayer.refusedInputCount == static_cast<uint64_t>(tickCount));
    REQUIRE(roomPlayer.kickScore == static_cast<uint64_t>(0));

    // a speed hack whose inputs lie beyond the lead window reaches the kick count, accepted inputs between them or not
    for (size_t index = 0; index < ArenaSettings::KICK_REJECTED_INPUT_COUNT; ++index) {
        REQUIRE(room.addInput(entityId, getInput(room, sequence, ArenaDefinitions::INPUT_RIGHT))
                == ArenaDefinitions::InputVerdictType::ACCEPTED);
        ++sequence;
        const uint64_t earlyTick = room.getTick() + 2 + ArenaSettings::MAXIMUM_INPUT_LEAD_TICKS;
        REQUIRE(room.addInput(entityId,
                              ArenaMessages::InputMessage(sequence,
                                                          earlyTick,
                                                          ArenaDefinitions::INPUT_RIGHT))
                == ArenaDefinitions::InputVerdictType::TOO_EARLY);
        ++sequence;
        room.step(wallTime, ignoredPackets);
    }
    REQUIRE(room.getRoomPlayer(entityId, roomPlayer));
    REQUIRE(roomPlayer.kickScore == static_cast<uint64_t>(ArenaSettings::KICK_REJECTED_INPUT_COUNT));
}

TEST_CASE_METHOD(TestRoom,
                 "Room moves a player once for each tick whatever the number of inputs",
                 "[Room][step]")
{
    // an honest walker sends one input per tick, a speed hacker many
    Room::Room honestRoom(1, seed, capacity);
    Room::Room hackerRoom(1, seed, capacity);
    const uint16_t honestId = getSeatedPlayer(honestRoom, "ada");
    const uint16_t hackerId = getSeatedPlayer(hackerRoom, "ada");
    uint64_t honestSequence = 1;
    uint64_t hackerSequence = 1;
    static constexpr size_t tickCount = 8;
    for (size_t index = 0; index < tickCount; ++index) {
        REQUIRE(
            honestRoom.addInput(honestId,
                                getInput(honestRoom, honestSequence, ArenaDefinitions::INPUT_RIGHT))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
        ++honestSequence;
        REQUIRE(
            hackerRoom.addInput(hackerId,
                                getInput(hackerRoom, hackerSequence, ArenaDefinitions::INPUT_RIGHT))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
        ++hackerSequence;
        for (size_t extra = 0; extra < 3; ++extra) {
            REQUIRE(hackerRoom.addInput(hackerId,
                                        getInput(hackerRoom,
                                                 hackerSequence,
                                                 ArenaDefinitions::INPUT_RIGHT))
                    == ArenaDefinitions::InputVerdictType::OVER_RATE);
            ++hackerSequence;
        }
        std::vector<Room::RoomPacket> ignoredPackets;
        honestRoom.step(wallTime, ignoredPackets);
        hackerRoom.step(wallTime, ignoredPackets);
    }

    // both players stand at the same place and the hacker got refused inputs
    World::Entity honestEntity;
    World::Entity hackerEntity;
    REQUIRE(honestRoom.getWorld().getEntity(honestId, honestEntity));
    REQUIRE(hackerRoom.getWorld().getEntity(hackerId, hackerEntity));
    REQUIRE(honestEntity.positionX == hackerEntity.positionX);
    REQUIRE(honestEntity.positionY == hackerEntity.positionY);
    Room::RoomPlayer roomPlayer;
    REQUIRE(hackerRoom.getRoomPlayer(hackerId, roomPlayer));
    REQUIRE(roomPlayer.refusedInputCount == tickCount * 3);
}

TEST_CASE_METHOD(TestRoom,
                 "Room lets a lost player stand still and keyframes it when it is back",
                 "[Room][setConnected]")
{
    // the player walks while it is connected
    Room::Room room(1, seed, capacity);
    const uint16_t entityId = getSeatedPlayer(room, "ada");
    uint64_t sequence = 1;
    REQUIRE(room.addInput(entityId, getInput(room, sequence, ArenaDefinitions::INPUT_RIGHT))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    ++sequence;
    runTicks(room, 1);
    World::Entity walked;
    REQUIRE(room.getWorld().getEntity(entityId, walked));

    // a lost player gets no snapshot and its inputs do nothing
    room.setConnected(entityId, false);
    Room::RoomPlayer roomPlayer;
    REQUIRE(room.getRoomPlayer(entityId, roomPlayer));
    REQUIRE_FALSE(roomPlayer.connected);
    REQUIRE(room.addInput(entityId, getInput(room, sequence, ArenaDefinitions::INPUT_RIGHT))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    ++sequence;
    runTicks(room, 1);
    REQUIRE(getPackets(ArenaDefinitions::ChannelType::PLAYER, entityId).empty());
    World::Entity stood;
    REQUIRE(room.getWorld().getEntity(entityId, stood));
    REQUIRE(stood.positionX == walked.positionX);
    REQUIRE(stood.positionY == walked.positionY);

    // the player is back and gets a keyframe at once
    room.setConnected(entityId, true);
    runTicks(room, 1);
    const std::vector<Room::RoomPacket> playerPackets
        = getPackets(ArenaDefinitions::ChannelType::PLAYER, entityId);
    REQUIRE(playerPackets.size() == static_cast<size_t>(1));
    REQUIRE(playerPackets.at(0).messageType
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME));

    // an unknown player is ignored
    room.setConnected(4000, false);
    REQUIRE(room.getPlayerCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRoom,
                 "Room publishes the roster on a change and on every room keyframe",
                 "[Room][step]")
{
    // the join puts the roster on the first tick
    Room::Room room(1, seed, capacity);
    const uint16_t firstEntityId = getSeatedPlayer(room, "ada");
    const uint16_t secondEntityId = getSeatedPlayer(room, "bob");
    runTicks(room, 1);
    const std::vector<Room::RoomPacket> topicPackets
        = getPackets(ArenaDefinitions::ChannelType::ROOM, 0);
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::ROSTER) == static_cast<size_t>(1));
    const Room::RoomPacket &rosterPacket = topicPackets.at(topicPackets.size() - 1);
    const ArenaMessages::RosterMessage rosterMessage(rosterPacket.body.data(),
                                                     rosterPacket.body.size());
    REQUIRE(rosterMessage.getValid());
    REQUIRE(rosterMessage.getTick() == static_cast<uint64_t>(1));
    REQUIRE(rosterMessage.getRosterEntries().size() == static_cast<size_t>(2));
    REQUIRE(rosterMessage.getRosterEntries().at(0).entityId == firstEntityId);
    REQUIRE(rosterMessage.getRosterEntries().at(0).name == "ada");
    REQUIRE(rosterMessage.getRosterEntries().at(0).score == static_cast<uint32_t>(0));
    REQUIRE(rosterMessage.getRosterEntries().at(1).entityId == secondEntityId);
    REQUIRE(rosterMessage.getRosterEntries().at(1).name == "bob");

    // a quiet tick has no roster
    runTicks(room, 1);
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::ROSTER) == static_cast<size_t>(0));

    // a leave changes the roster
    REQUIRE(room.removePlayer(secondEntityId, wallTime));
    runTicks(room, 1);
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::ROSTER) == static_cast<size_t>(1));

    // a keyframe tick repeats it for the subscribers that came late
    runTicks(room, ArenaSettings::KEYFRAME_INTERVAL_TICKS - 3);
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME)
            == static_cast<size_t>(0));
    runTicks(room, 1);
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME)
            == static_cast<size_t>(1));
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::ROSTER) == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRoom,
                 "Room publishes the spectator feed only while it is watched and delayed",
                 "[Room][setWatched]")
{
    // nobody watches for a long time, so nothing goes out
    Room::Room room(1, seed, capacity);
    const uint16_t entityId = getSeatedPlayer(room, "ada");
    std::map<uint64_t, std::vector<uint8_t>> stateBytes;
    for (size_t index = 0; index < ArenaSettings::SPECTATOR_DELAY_TICKS + 10; ++index) {
        REQUIRE(room.addInput(entityId, getInput(room, index + 1, ArenaDefinitions::INPUT_RIGHT))
                == ArenaDefinitions::InputVerdictType::ACCEPTED);
        runTicks(room, 1);
        REQUIRE(getPackets(ArenaDefinitions::ChannelType::SPECTATOR, 0).empty());
        stateBytes[room.getTick()] = ArenaMessages::getEntityBlockBytes(
            room.getWorld().getEntityStates());
    }

    // the first spectator turns the feed on, it shows the state of the delay ago
    room.setWatched(true);
    REQUIRE(room.getWatched());
    REQUIRE(room.addInput(entityId,
                          getInput(room,
                                   ArenaSettings::SPECTATOR_DELAY_TICKS + 11,
                                   ArenaDefinitions::INPUT_RIGHT))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    runTicks(room, 1);
    stateBytes[room.getTick()] = ArenaMessages::getEntityBlockBytes(
        room.getWorld().getEntityStates());
    const std::vector<Room::RoomPacket> spectatorPackets
        = getPackets(ArenaDefinitions::ChannelType::SPECTATOR, 0);
    REQUIRE(spectatorPackets.size() == static_cast<size_t>(1));
    REQUIRE(spectatorPackets.at(0).messageType
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::SPECTATOR_KEYFRAME));
    const ArenaMessages::KeyframeMessage keyframe(spectatorPackets.at(0).body.data(),
                                                  spectatorPackets.at(0).body.size());
    REQUIRE(keyframe.getValid());
    REQUIRE(keyframe.getTick() == room.getTick() - ArenaSettings::SPECTATOR_DELAY_TICKS);

    // NOTE: the bytes compare as numbers, Catch2 v3.7.1 can abort on a raw 0x1B in a wrapped line
    const std::vector<uint8_t> keyframeBytes = ArenaMessages::getEntityBlockBytes(
        keyframe.getEntityStates());
    const std::vector<uint8_t> &delayedBytes = stateBytes.at(keyframe.getTick());
    REQUIRE(std::vector<uint32_t>(keyframeBytes.cbegin(), keyframeBytes.cend())
            == std::vector<uint32_t>(delayedBytes.cbegin(), delayedBytes.cend()));

    // the spectator sees the players, unlike the room topic
    REQUIRE(getHoldsKind(keyframe.getEntityStates(), ArenaDefinitions::EntityKindType::PLAYER));

    // the next keyframe follows a spectator interval later and not before
    runTicks(room, ArenaSettings::SPECTATOR_INTERVAL_TICKS - 1);
    REQUIRE(getPackets(ArenaDefinitions::ChannelType::SPECTATOR, 0).empty());
    runTicks(room, 1);
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::SPECTATOR_KEYFRAME)
            == static_cast<size_t>(1));
    const std::vector<Room::RoomPacket> intervalPackets
        = getPackets(ArenaDefinitions::ChannelType::SPECTATOR, 0);
    const ArenaMessages::KeyframeMessage intervalKeyframe(intervalPackets.at(0).body.data(),
                                                          intervalPackets.at(0).body.size());
    REQUIRE(intervalKeyframe.getTick()
            == keyframe.getTick() + ArenaSettings::SPECTATOR_INTERVAL_TICKS);

    // a request of the spectator channel brings a keyframe with the next tick
    runTicks(room, 1);
    REQUIRE(getPackets(ArenaDefinitions::ChannelType::SPECTATOR, 0).empty());
    room.requestKeyframe(0, ArenaDefinitions::ChannelType::SPECTATOR);
    runTicks(room, 1);
    REQUIRE(getPacketCount(ArenaDefinitions::ArenaMessageType::SPECTATOR_KEYFRAME)
            == static_cast<size_t>(1));

    // the last spectator leaves and the feed stops
    room.setWatched(false);
    REQUIRE_FALSE(room.getWatched());
    runTicks(room, 2);
    REQUIRE(getPackets(ArenaDefinitions::ChannelType::SPECTATOR, 0).empty());

    // the feed starts again with a keyframe of a state of the delay ago
    room.setWatched(true);
    runTicks(room, 1);
    REQUIRE(getPackets(ArenaDefinitions::ChannelType::SPECTATOR, 0).size()
            == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRoom,
                 "Room records its match into a replay that the replay player reproduces",
                 "[Room][startRecording]")
{
    // record a match of two players
    Room::Room room(9101, seed, capacity);
    REQUIRE(room.startRecording(".", ArenaSettings::TICK_PERIOD_MSEC, wallTime));
    setReplayPath(room.getReplayPath());
    REQUIRE(room.getReplayPath() == "./room-9101-7.replay");
    const uint16_t firstEntityId = getSeatedPlayer(room, "ada");
    const uint16_t secondEntityId = getSeatedPlayer(room, "bob");
    static constexpr size_t tickCount = 45;
    for (size_t index = 0; index < tickCount; ++index) {
        const uint8_t inputFlags = index % 7 == 0 ? ArenaDefinitions::INPUT_FIRE
                                                  : ArenaDefinitions::INPUT_RIGHT;
        REQUIRE(room.addInput(firstEntityId, getInput(room, index + 1, inputFlags))
                == ArenaDefinitions::InputVerdictType::ACCEPTED);
        if (index <= 20) {
            REQUIRE(room.addInput(secondEntityId,
                                  getInput(room, index + 1, ArenaDefinitions::INPUT_DOWN))
                    == ArenaDefinitions::InputVerdictType::ACCEPTED);
        }
        runTicks(room, 1);
        if (index == 20) {
            REQUIRE(room.removePlayer(secondEntityId, wallTime));
        }
    }
    const uint32_t finalChecksum = room.getChecksum();
    room.close(wallTime);

    // the replay holds every tick, the checksums of the keyframe ticks and the end
    ReplayPlayer::ReplayPlayer replayPlayer;
    REQUIRE(replayPlayer.load(room.getReplayPath()));
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE(replayPlayer.play(replayResult));
    REQUIRE(replayResult.roomId == static_cast<uint32_t>(9101));
    REQUIRE(replayResult.seed == seed);
    REQUIRE(replayResult.tickCount == tickCount);
    REQUIRE(replayResult.checksumCount == tickCount / ArenaSettings::KEYFRAME_INTERVAL_TICKS);
    REQUIRE(replayResult.mismatchCount == static_cast<uint64_t>(0));
    REQUIRE(replayResult.ended);
    REQUIRE(replayResult.finalChecksum == finalChecksum);

    // closing twice changes nothing and a closed room runs no ticks
    room.close(wallTime);
    const uint64_t tick = room.getTick();
    runTicks(room, 2);
    REQUIRE(room.getTick() == tick);
    REQUIRE(roomPackets.empty());
}

TEST_CASE_METHOD(TestRoom,
                 "Room refuses a replay file that exists and a directory that does not",
                 "[Room][startRecording]")
{
    // the first match takes the file
    Room::Room firstRoom(9102, seed, capacity);
    REQUIRE(firstRoom.startRecording(".", ArenaSettings::TICK_PERIOD_MSEC, wallTime));
    setReplayPath(firstRoom.getReplayPath());

    // a second match of the same room and seed finds the file and records nothing
    Room::Room secondRoom(9102, seed, capacity);
    REQUIRE_FALSE(secondRoom.startRecording(".", ArenaSettings::TICK_PERIOD_MSEC, wallTime));
    REQUIRE(secondRoom.getReplayPath().empty());

    // a directory that does not exist and an empty directory name record nothing either
    Room::Room thirdRoom(9103, seed, capacity);
    REQUIRE_FALSE(thirdRoom.startRecording("netcom_no_such_directory",
                                           ArenaSettings::TICK_PERIOD_MSEC,
                                           wallTime));
    REQUIRE_FALSE(thirdRoom.startRecording("", ArenaSettings::TICK_PERIOD_MSEC, wallTime));
    REQUIRE(thirdRoom.getReplayPath().empty());

    // the room without a replay plays on
    const uint16_t entityId = getSeatedPlayer(thirdRoom, "ada");
    runTicks(thirdRoom, 2);
    REQUIRE(getPackets(ArenaDefinitions::ChannelType::PLAYER, entityId).size()
            == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRoom,
                 "Room is deterministic for the same seed and the same inputs",
                 "[Room][getChecksum]")
{
    // two rooms with the same seed and the same inputs
    Room::Room firstRoom(1, seed, capacity);
    Room::Room secondRoom(2, seed, capacity);
    const uint16_t firstId = getSeatedPlayer(firstRoom, "ada");
    const uint16_t secondId = getSeatedPlayer(secondRoom, "ada");
    REQUIRE(firstId == secondId);
    for (size_t index = 0; index < 30; ++index) {
        const uint8_t inputFlags = index % 3 == 0 ? ArenaDefinitions::INPUT_DOWN
                                                  : ArenaDefinitions::INPUT_RIGHT;
        REQUIRE(firstRoom.addInput(firstId, getInput(firstRoom, index + 1, inputFlags))
                == ArenaDefinitions::InputVerdictType::ACCEPTED);
        REQUIRE(secondRoom.addInput(secondId, getInput(secondRoom, index + 1, inputFlags))
                == ArenaDefinitions::InputVerdictType::ACCEPTED);
        std::vector<Room::RoomPacket> ignoredPackets;
        firstRoom.step(wallTime, ignoredPackets);
        secondRoom.step(wallTime, ignoredPackets);
    }

    // the checksums agree and a room with another seed differs
    REQUIRE(firstRoom.getChecksum() == secondRoom.getChecksum());
    Room::Room otherRoom(3, seed + 1, capacity);
    const uint16_t otherId = getSeatedPlayer(otherRoom, "ada");
    REQUIRE_FALSE(otherId == static_cast<uint16_t>(0));
    std::vector<Room::RoomPacket> ignoredPackets;
    for (size_t index = 0; index < 30; ++index) {
        otherRoom.step(wallTime, ignoredPackets);
    }
    REQUIRE_FALSE(otherRoom.getChecksum() == firstRoom.getChecksum());
}
