#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/SnapshotBuilder.h"
#include "../apps/arena/include/World.h"
#include "../core/include/Settings.h"

using namespace netcom;
using namespace std::chrono_literals;

class TestSnapshotBuilder
{
public:
    /*
     * Snapshot builder test fixture.
     */
    TestSnapshotBuilder()
        : snapshotBuilder(nullptr)
    {
        // initialize snapshot builder of the room channel with a keyframe every four ticks
        this->snapshotBuilder.reset(
            new SnapshotBuilder::SnapshotBuilder(ArenaDefinitions::ChannelType::ROOM, 4));
    }
    ~TestSnapshotBuilder()
    {
        // close snapshot builder
        this->snapshotBuilder.reset(nullptr);
    }

    /*
     * Get the state of an entity.
     */
    [[nodiscard]] static ArenaMessages::EntityState getState(
        const uint16_t entityId,
        const ArenaDefinitions::EntityKindType entityKindType,
        const uint16_t positionX,
        const uint16_t positionY)
    {
        // a living entity that faces north with some health
        ArenaMessages::EntityState entityState;
        entityState.entityId = entityId;
        entityState.entityKindType = entityKindType;
        entityState.positionX = positionX;
        entityState.positionY = positionY;
        entityState.directionType = ArenaDefinitions::DirectionType::NORTH;
        entityState.health = 100;
        entityState.entityFlags = ArenaDefinitions::ENTITY_ALIVE;
        return entityState;
    }

    /*
     * Get three entities, a player, another player and a pickup.
     */
    [[nodiscard]] static std::vector<ArenaMessages::EntityState> getThreeStates()
    {
        // ids rise
        std::vector<ArenaMessages::EntityState> entityStates;
        entityStates.push_back(getState(1, ArenaDefinitions::EntityKindType::PICKUP, 100, 200));
        entityStates.push_back(getState(7, ArenaDefinitions::EntityKindType::PLAYER, 300, 400));
        entityStates.push_back(getState(8, ArenaDefinitions::EntityKindType::PLAYER, 500, 600));
        return entityStates;
    }

    /*
     * Get whether two states are equal in every field.
     */
    [[nodiscard]] static bool getEqual(const ArenaMessages::EntityState &first,
                                       const ArenaMessages::EntityState &second)
    {
        // compare the fields
        return first.entityId == second.entityId && first.entityKindType == second.entityKindType
               && first.positionX == second.positionX && first.positionY == second.positionY
               && first.directionType == second.directionType && first.health == second.health
               && first.entityFlags == second.entityFlags;
    }

    /*
     * Get whether two lists of states are equal.
     */
    [[nodiscard]] static bool getListsEqual(const std::vector<ArenaMessages::EntityState> &first,
                                            const std::vector<ArenaMessages::EntityState> &second)
    {
        // same length and every pair equal
        if (first.size() != second.size()) {
            return false;
        }
        for (size_t index = 0; index < first.size(); ++index) {
            if (!getEqual(first.at(index), second.at(index))) {
                return false;
            }
        }
        return true;
    }

    /*
     * Get random states of ids that rise, a state of an id may have any kind and any value.
     */
    [[nodiscard]] static std::vector<ArenaMessages::EntityState> getRandomStates(std::mt19937 &random)
    {
        // each of 24 ids is in the list with a chance of two in three
        std::vector<ArenaMessages::EntityState> entityStates;
        for (uint16_t entityId = 1; entityId <= 24; ++entityId) {
            if (random() % 3 != 0) {
                ArenaMessages::EntityState entityState;
                entityState.entityId = entityId;
                entityState.entityKindType = ArenaDefinitions::toEntityKindType(
                    static_cast<uint8_t>(1 + random() % 3));
                entityState.positionX = static_cast<uint16_t>(random() % 1000);
                entityState.positionY = static_cast<uint16_t>(random() % 1000);
                entityState.directionType = ArenaDefinitions::toDirectionType(
                    static_cast<uint8_t>(1 + random() % 8));
                entityState.health = static_cast<uint8_t>(random() % 101);
                entityState.entityFlags = static_cast<uint8_t>(random() % 8);
                entityStates.push_back(entityState);
            }
        }
        return entityStates;
    }

    /*
     * Change a few entities of the states: move, turn, hurt, remove, add and reuse an id with another kind.
     */
    static void evolveStates(std::vector<ArenaMessages::EntityState> &entityStates,
                             std::mt19937 &random)
    {
        // the rare events of the match
        for (size_t index = 0; index < entityStates.size(); ++index) {
            const uint32_t event = static_cast<uint32_t>(random() % 10);
            if (event == 0) {
                entityStates.at(index).positionX = static_cast<uint16_t>(random() % 1000);
            } else if (event == 1) {
                entityStates.at(index).positionY = static_cast<uint16_t>(random() % 1000);
            } else if (event == 2) {
                entityStates.at(index).directionType = ArenaDefinitions::toDirectionType(
                    static_cast<uint8_t>(1 + random() % 8));
            } else if (event == 3) {
                entityStates.at(index).health = static_cast<uint8_t>(random() % 101);
            } else if (event == 4) {
                entityStates.at(index).entityFlags = static_cast<uint8_t>(random() % 8);
            } else if (event == 5) {
                // id reused by another kind
                entityStates.at(index).entityKindType = ArenaDefinitions::toEntityKindType(
                    static_cast<uint8_t>(1 + random() % 3));
            }
        }

        // an entity goes now and then and another one arrives
        if (!entityStates.empty() && random() % 4 == 0) {
            entityStates.erase(entityStates.begin()
                               + static_cast<std::ptrdiff_t>(random() % entityStates.size()));
        }
        if (random() % 4 == 0) {
            const std::vector<ArenaMessages::EntityState> newStates = getRandomStates(random);
            if (!newStates.empty()) {
                const ArenaMessages::EntityState &newState = newStates.front();
                const std::vector<ArenaMessages::EntityState>::iterator &iterator
                    = std::find_if(entityStates.begin(),
                                   entityStates.end(),
                                   [&newState](const ArenaMessages::EntityState &entityState) {
                                       return entityState.entityId >= newState.entityId;
                                   });
                if (iterator == entityStates.end() || iterator->entityId != newState.entityId) {
                    entityStates.insert(iterator, newState);
                }
            }
        }
    }

    // delete copy and move operators
    TestSnapshotBuilder(const TestSnapshotBuilder &other) = delete;
    TestSnapshotBuilder &operator=(const TestSnapshotBuilder &other) = delete;
    TestSnapshotBuilder(TestSnapshotBuilder &&other) noexcept = delete;
    TestSnapshotBuilder &operator=(TestSnapshotBuilder &&other) noexcept = delete;

protected:
    std::unique_ptr<SnapshotBuilder::SnapshotBuilder> snapshotBuilder; // snapshot builder under test
};

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder has built nothing at first",
                 "[SnapshotBuilder][testInitialState]")
{
    // check the counters and the channel
    REQUIRE(snapshotBuilder->getChannelType() == ArenaDefinitions::ChannelType::ROOM);
    REQUIRE(snapshotBuilder->getKeyframeTick() == static_cast<uint64_t>(0));
    REQUIRE(snapshotBuilder->getKeyframeCount() == static_cast<uint64_t>(0));
    REQUIRE(snapshotBuilder->getDeltaCount() == static_cast<uint64_t>(0));
    REQUIRE(snapshotBuilder->getByteCount() == static_cast<uint64_t>(0));

    // the snapshot of the default form is empty
    const SnapshotBuilder::Snapshot snapshot;
    REQUIRE(snapshot.messageType == 0);
    REQUIRE(snapshot.tick == static_cast<uint64_t>(0));
    REQUIRE_FALSE(snapshot.keyframe);
    REQUIRE(snapshot.body.empty());
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder sends a keyframe on the first tick",
                 "[SnapshotBuilder][testFirstKeyframe]")
{
    // the first snapshot is a keyframe of the room channel
    SnapshotBuilder::Snapshot snapshot;
    const std::vector<ArenaMessages::EntityState> entityStates = getThreeStates();
    REQUIRE(snapshotBuilder->getSnapshot(10, 55, entityStates, snapshot));
    REQUIRE(snapshot.keyframe);
    REQUIRE(snapshot.tick == static_cast<uint64_t>(10));
    REQUIRE(snapshot.messageType
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME));

    // the body holds the states and no acknowledgement, a room channel has none
    const ArenaMessages::KeyframeMessage keyframeMessage(snapshot.body.data(), snapshot.body.size());
    REQUIRE(keyframeMessage.getValid());
    REQUIRE(keyframeMessage.getTick() == static_cast<uint64_t>(10));
    REQUIRE(keyframeMessage.getAcknowledgedSequence() == static_cast<uint64_t>(0));
    REQUIRE(getListsEqual(keyframeMessage.getEntityStates(), entityStates));

    // counters
    REQUIRE(snapshotBuilder->getKeyframeTick() == static_cast<uint64_t>(10));
    REQUIRE(snapshotBuilder->getKeyframeCount() == static_cast<uint64_t>(1));
    REQUIRE(snapshotBuilder->getDeltaCount() == static_cast<uint64_t>(0));
    REQUIRE(snapshotBuilder->getByteCount() == static_cast<uint64_t>(snapshot.body.size()));
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder accepts tick zero as the first tick",
                 "[SnapshotBuilder][testTickZero]")
{
    // tick zero is a first tick, the next one must be above it
    SnapshotBuilder::Snapshot snapshot;
    REQUIRE(snapshotBuilder->getSnapshot(0, 0, getThreeStates(), snapshot));
    REQUIRE(snapshot.keyframe);
    REQUIRE_FALSE(snapshotBuilder->getSnapshot(0, 0, getThreeStates(), snapshot));
    REQUIRE(snapshotBuilder->getSnapshot(1, 0, getThreeStates(), snapshot));
    REQUIRE_FALSE(snapshot.keyframe);
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder sends deltas against the keyframe between keyframes",
                 "[SnapshotBuilder][testDelta]")
{
    // keyframe at tick 1
    SnapshotBuilder::Snapshot snapshot;
    std::vector<ArenaMessages::EntityState> entityStates = getThreeStates();
    REQUIRE(snapshotBuilder->getSnapshot(1, 0, entityStates, snapshot));

    // a moved entity and a removed one make the delta of tick 2
    entityStates.at(1).positionX = 333;
    entityStates.pop_back();
    REQUIRE(snapshotBuilder->getSnapshot(2, 0, entityStates, snapshot));
    REQUIRE_FALSE(snapshot.keyframe);
    REQUIRE(
        snapshot.messageType
        == ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::ROOM_DELTA));

    // the delta names the keyframe tick and holds a position change and a removal
    const ArenaMessages::DeltaMessage deltaMessage(snapshot.body.data(), snapshot.body.size());
    REQUIRE(deltaMessage.getValid());
    REQUIRE(deltaMessage.getTick() == static_cast<uint64_t>(2));
    REQUIRE(deltaMessage.getBaseTick() == static_cast<uint64_t>(1));
    REQUIRE(deltaMessage.getEntityChanges().size() == static_cast<size_t>(2));
    REQUIRE(deltaMessage.getEntityChanges().at(0).entityId == 7);
    REQUIRE(deltaMessage.getEntityChanges().at(0).changeMask == ArenaDefinitions::CHANGE_POSITION);
    REQUIRE(deltaMessage.getEntityChanges().at(1).entityId == 8);
    REQUIRE(deltaMessage.getEntityChanges().at(1).changeMask == ArenaDefinitions::CHANGE_REMOVED);

    // the counters follow, every body byte is counted
    REQUIRE(snapshotBuilder->getKeyframeCount() == static_cast<uint64_t>(1));
    REQUIRE(snapshotBuilder->getDeltaCount() == static_cast<uint64_t>(1));
    REQUIRE(snapshotBuilder->getKeyframeTick() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder sends an empty delta for a state that did not change",
                 "[SnapshotBuilder][testEmptyDelta]")
{
    // the same states in the next tick
    SnapshotBuilder::Snapshot snapshot;
    REQUIRE(snapshotBuilder->getSnapshot(1, 0, getThreeStates(), snapshot));
    REQUIRE(snapshotBuilder->getSnapshot(2, 0, getThreeStates(), snapshot));
    REQUIRE_FALSE(snapshot.keyframe);
    const ArenaMessages::DeltaMessage deltaMessage(snapshot.body.data(), snapshot.body.size());
    REQUIRE(deltaMessage.getValid());
    REQUIRE(deltaMessage.getEntityChanges().empty());
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder sends a keyframe on every interval",
                 "[SnapshotBuilder][testKeyframeInterval]")
{
    // ticks 1 to 12 with an interval of four
    SnapshotBuilder::Snapshot snapshot;
    std::vector<uint64_t> keyframeTicks;
    for (uint64_t tick = 1; tick <= 12; ++tick) {
        REQUIRE(snapshotBuilder->getSnapshot(tick, 0, getThreeStates(), snapshot));
        if (snapshot.keyframe) {
            keyframeTicks.push_back(tick);
        } else {
            // a delta names the latest keyframe, not the one before
            const ArenaMessages::DeltaMessage deltaMessage(snapshot.body.data(),
                                                           snapshot.body.size());
            REQUIRE(deltaMessage.getBaseTick() == (tick - 1) / 4 * 4 + 1);
        }
    }

    // keyframes at 1, 5 and 9
    REQUIRE(keyframeTicks == std::vector<uint64_t>({1, 5, 9}));
    REQUIRE(snapshotBuilder->getKeyframeCount() == static_cast<uint64_t>(3));
    REQUIRE(snapshotBuilder->getDeltaCount() == static_cast<uint64_t>(9));
    REQUIRE(snapshotBuilder->getKeyframeTick() == static_cast<uint64_t>(9));
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder lets a missed tick cost nothing and keeps the keyframe interval",
                 "[SnapshotBuilder][testSkippedTicks]")
{
    // the room skips ticks, deltas still hold against the keyframe
    SnapshotBuilder::Snapshot snapshot;
    REQUIRE(snapshotBuilder->getSnapshot(1, 0, getThreeStates(), snapshot));
    REQUIRE(snapshotBuilder->getSnapshot(3, 0, getThreeStates(), snapshot));
    REQUIRE_FALSE(snapshot.keyframe);
    REQUIRE(snapshotBuilder->getSnapshot(4, 0, getThreeStates(), snapshot));
    REQUIRE_FALSE(snapshot.keyframe);

    // a jump of more than the interval gives a keyframe
    REQUIRE(snapshotBuilder->getSnapshot(40, 0, getThreeStates(), snapshot));
    REQUIRE(snapshot.keyframe);
    REQUIRE(snapshotBuilder->getKeyframeTick() == static_cast<uint64_t>(40));
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder sends a keyframe on request and then goes on with deltas",
                 "[SnapshotBuilder][testRequestKeyframe]")
{
    // keyframe and delta
    SnapshotBuilder::Snapshot snapshot;
    REQUIRE(snapshotBuilder->getSnapshot(1, 0, getThreeStates(), snapshot));
    REQUIRE(snapshotBuilder->getSnapshot(2, 0, getThreeStates(), snapshot));
    REQUIRE_FALSE(snapshot.keyframe);

    // the answer to a NACK is a keyframe at the next tick
    snapshotBuilder->requestKeyframe();
    REQUIRE(snapshotBuilder->getSnapshot(3, 0, getThreeStates(), snapshot));
    REQUIRE(snapshot.keyframe);
    REQUIRE(snapshotBuilder->getKeyframeTick() == static_cast<uint64_t>(3));

    // the request is used up, the interval counts from the new keyframe
    REQUIRE(snapshotBuilder->getSnapshot(4, 0, getThreeStates(), snapshot));
    REQUIRE_FALSE(snapshot.keyframe);
    REQUIRE(snapshotBuilder->getSnapshot(6, 0, getThreeStates(), snapshot));
    REQUIRE_FALSE(snapshot.keyframe);
    REQUIRE(snapshotBuilder->getSnapshot(7, 0, getThreeStates(), snapshot));
    REQUIRE(snapshot.keyframe);

    // a request before the first snapshot changes nothing, the first one is a keyframe anyway
    SnapshotBuilder::SnapshotBuilder freshBuilder(ArenaDefinitions::ChannelType::ROOM, 4);
    freshBuilder.requestKeyframe();
    REQUIRE(freshBuilder.getSnapshot(1, 0, getThreeStates(), snapshot));
    REQUIRE(snapshot.keyframe);
    REQUIRE(freshBuilder.getSnapshot(2, 0, getThreeStates(), snapshot));
    REQUIRE_FALSE(snapshot.keyframe);
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder carries the acknowledged sequence on the player channel",
                 "[SnapshotBuilder][testPlayerChannel]")
{
    // player channel
    SnapshotBuilder::SnapshotBuilder playerBuilder(ArenaDefinitions::ChannelType::PLAYER, 4);
    REQUIRE(playerBuilder.getChannelType() == ArenaDefinitions::ChannelType::PLAYER);
    SnapshotBuilder::Snapshot snapshot;
    REQUIRE(playerBuilder.getSnapshot(1, 17, getThreeStates(), snapshot));
    REQUIRE(snapshot.messageType
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME));
    const ArenaMessages::KeyframeMessage keyframeMessage(snapshot.body.data(), snapshot.body.size());
    REQUIRE(keyframeMessage.getValid());
    REQUIRE(keyframeMessage.getAcknowledgedSequence() == static_cast<uint64_t>(17));

    // the delta carries the sequence of its tick
    REQUIRE(playerBuilder.getSnapshot(2, 18, getThreeStates(), snapshot));
    REQUIRE(snapshot.messageType
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::PLAYER_DELTA));
    const ArenaMessages::DeltaMessage deltaMessage(snapshot.body.data(), snapshot.body.size());
    REQUIRE(deltaMessage.getValid());
    REQUIRE(deltaMessage.getAcknowledgedSequence() == static_cast<uint64_t>(18));
    REQUIRE(deltaMessage.getBaseTick() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder sends keyframes only on the spectator channel",
                 "[SnapshotBuilder][testSpectatorChannel]")
{
    // every snapshot of the spectator channel is a keyframe, whatever the interval says
    SnapshotBuilder::SnapshotBuilder spectatorBuilder(ArenaDefinitions::ChannelType::SPECTATOR, 20);
    SnapshotBuilder::Snapshot snapshot;
    uint64_t byteCount = 0;
    for (uint64_t tick = 1; tick <= 10; ++tick) {
        REQUIRE(spectatorBuilder.getSnapshot(tick, 99, getThreeStates(), snapshot));
        REQUIRE(snapshot.keyframe);
        REQUIRE(snapshot.messageType
                == ArenaDefinitions::fromArenaMessageType(
                    ArenaDefinitions::ArenaMessageType::SPECTATOR_KEYFRAME));
        const ArenaMessages::KeyframeMessage keyframeMessage(snapshot.body.data(),
                                                             snapshot.body.size());
        REQUIRE(keyframeMessage.getValid());
        REQUIRE(keyframeMessage.getAcknowledgedSequence() == static_cast<uint64_t>(0));
        byteCount += snapshot.body.size();
    }

    // no deltas
    REQUIRE(spectatorBuilder.getKeyframeCount() == static_cast<uint64_t>(10));
    REQUIRE(spectatorBuilder.getDeltaCount() == static_cast<uint64_t>(0));
    REQUIRE(spectatorBuilder.getByteCount() == byteCount);
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder refuses a channel that is unknown",
                 "[SnapshotBuilder][testUnknownChannel]")
{
    // no snapshot for an unknown channel
    SnapshotBuilder::SnapshotBuilder unknownBuilder(ArenaDefinitions::ChannelType::UNKNOWN, 4);
    SnapshotBuilder::Snapshot snapshot;
    REQUIRE_FALSE(unknownBuilder.getSnapshot(1, 0, getThreeStates(), snapshot));
    REQUIRE(unknownBuilder.getKeyframeCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder refuses a tick that does not rise",
                 "[SnapshotBuilder][testTickMustRise]")
{
    // a snapshot of tick 5
    SnapshotBuilder::Snapshot snapshot;
    REQUIRE(snapshotBuilder->getSnapshot(5, 0, getThreeStates(), snapshot));
    const uint64_t byteCount = snapshotBuilder->getByteCount();

    // the same tick and an older one are refused and change nothing
    REQUIRE_FALSE(snapshotBuilder->getSnapshot(5, 0, getThreeStates(), snapshot));
    REQUIRE_FALSE(snapshotBuilder->getSnapshot(4, 0, getThreeStates(), snapshot));
    REQUIRE_FALSE(snapshotBuilder->getSnapshot(0, 0, getThreeStates(), snapshot));
    REQUIRE(snapshotBuilder->getKeyframeCount() == static_cast<uint64_t>(1));
    REQUIRE(snapshotBuilder->getDeltaCount() == static_cast<uint64_t>(0));
    REQUIRE(snapshotBuilder->getByteCount() == byteCount);

    // a refused request does not touch the snapshot that the caller holds
    REQUIRE(snapshot.tick == static_cast<uint64_t>(5));

    // the next tick above is fine
    REQUIRE(snapshotBuilder->getSnapshot(6, 0, getThreeStates(), snapshot));
    REQUIRE(snapshot.tick == static_cast<uint64_t>(6));
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder refuses states that the wire cannot carry",
                 "[SnapshotBuilder][testStatesRefused]")
{
    // a state of an unknown kind
    SnapshotBuilder::Snapshot snapshot;
    std::vector<ArenaMessages::EntityState> entityStates = getThreeStates();
    entityStates.at(1).entityKindType = ArenaDefinitions::EntityKindType::UNKNOWN;
    REQUIRE_FALSE(snapshotBuilder->getSnapshot(1, 0, entityStates, snapshot));

    // ids that do not rise
    entityStates = getThreeStates();
    entityStates.at(2).entityId = 7;
    REQUIRE_FALSE(snapshotBuilder->getSnapshot(1, 0, entityStates, snapshot));

    // more entities than the room can hold
    entityStates.clear();
    for (uint32_t index = 1; index <= ArenaSettings::MAXIMUM_ENTITY_COUNT + 1; ++index) {
        entityStates.push_back(
            getState(static_cast<uint16_t>(index), ArenaDefinitions::EntityKindType::PLAYER, 1, 1));
    }
    REQUIRE_FALSE(snapshotBuilder->getSnapshot(1, 0, entityStates, snapshot));

    // nothing was built or counted, tick 1 is still free
    REQUIRE(snapshotBuilder->getKeyframeCount() == static_cast<uint64_t>(0));
    REQUIRE(snapshotBuilder->getByteCount() == static_cast<uint64_t>(0));
    REQUIRE(snapshotBuilder->getSnapshot(1, 0, getThreeStates(), snapshot));
    REQUIRE(snapshot.keyframe);

    // a delta of a state that cannot go over the wire is refused too, and the request stays
    entityStates = getThreeStates();
    entityStates.at(0).directionType = ArenaDefinitions::DirectionType::UNKNOWN;
    snapshotBuilder->requestKeyframe();
    REQUIRE_FALSE(snapshotBuilder->getSnapshot(2, 0, entityStates, snapshot));
    REQUIRE(snapshotBuilder->getSnapshot(2, 0, getThreeStates(), snapshot));
    REQUIRE(snapshot.keyframe);
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder sends a keyframe instead of a delta that the wire cannot carry",
                 "[SnapshotBuilder][testDeltaTooLarge]")
{
    // as many entities as a keyframe can carry
    const size_t entityCount = std::min(static_cast<size_t>(ArenaSettings::MAXIMUM_ENTITY_COUNT),
                                        Settings::MaximumBinarySize
                                            / ArenaDefinitions::ENTITY_BLOCK_SIZE);
    std::vector<ArenaMessages::EntityState> firstStates;
    std::vector<ArenaMessages::EntityState> secondStates;
    for (size_t index = 1; index <= entityCount; ++index) {
        firstStates.push_back(
            getState(static_cast<uint16_t>(index), ArenaDefinitions::EntityKindType::PLAYER, 1, 1));
        secondStates.push_back(getState(static_cast<uint16_t>(entityCount + index),
                                        ArenaDefinitions::EntityKindType::PROJECTILE,
                                        2,
                                        2));
    }

    // the first tick is a keyframe of the first entities
    SnapshotBuilder::Snapshot snapshot;
    REQUIRE(snapshotBuilder->getSnapshot(1, 0, firstStates, snapshot));
    REQUIRE(snapshot.keyframe);

    // replace every entity, the changes go out as a keyframe
    REQUIRE(snapshotBuilder->getSnapshot(2, 0, secondStates, snapshot));
    REQUIRE(snapshot.keyframe);
    REQUIRE(snapshot.messageType
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME));
    const ArenaMessages::KeyframeMessage keyframeMessage(snapshot.body.data(), snapshot.body.size());
    REQUIRE(keyframeMessage.getValid());
    REQUIRE(getListsEqual(keyframeMessage.getEntityStates(), secondStates));
    REQUIRE(snapshotBuilder->getKeyframeCount() == static_cast<uint64_t>(2));
    REQUIRE(snapshotBuilder->getDeltaCount() == static_cast<uint64_t>(0));

    // the deltas after it are against the new keyframe
    secondStates.at(0).positionX = 3;
    REQUIRE(snapshotBuilder->getSnapshot(3, 0, secondStates, snapshot));
    REQUIRE_FALSE(snapshot.keyframe);
    const ArenaMessages::DeltaMessage deltaMessage(snapshot.body.data(), snapshot.body.size());
    REQUIRE(deltaMessage.getValid());
    REQUIRE(deltaMessage.getBaseTick() == static_cast<uint64_t>(2));
    REQUIRE(deltaMessage.getEntityChanges().size() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder counts every body byte",
                 "[SnapshotBuilder][testByteCount]")
{
    // a keyframe and five deltas with changes
    SnapshotBuilder::Snapshot snapshot;
    std::vector<ArenaMessages::EntityState> entityStates = getThreeStates();
    uint64_t byteCount = 0;
    for (uint64_t tick = 1; tick <= 4; ++tick) {
        entityStates.at(1).positionX = static_cast<uint16_t>(300 + tick);
        REQUIRE(snapshotBuilder->getSnapshot(tick, 0, entityStates, snapshot));
        byteCount += snapshot.body.size();
        REQUIRE(snapshotBuilder->getByteCount() == byteCount);
    }

    // a delta is smaller than the keyframe of three entities
    REQUIRE(snapshotBuilder->getKeyframeCount() == static_cast<uint64_t>(1));
    REQUIRE(snapshotBuilder->getDeltaCount() == static_cast<uint64_t>(3));
    REQUIRE(snapshot.body.size() < byteCount / 4 + 20);
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder changes carry the fields that differ",
                 "[SnapshotBuilder][testEntityChanges]")
{
    // nothing against nothing
    const std::vector<ArenaMessages::EntityState> noStates;
    REQUIRE(SnapshotBuilder::getEntityChanges(noStates, noStates).empty());
    REQUIRE(SnapshotBuilder::getEntityChanges(getThreeStates(), getThreeStates()).empty());

    // new entities carry every field
    const std::vector<ArenaMessages::EntityChange> added
        = SnapshotBuilder::getEntityChanges(noStates, getThreeStates());
    REQUIRE(added.size() == static_cast<size_t>(3));
    REQUIRE(added.at(1).entityId == 7);
    REQUIRE(added.at(1).changeMask
            == (ArenaDefinitions::CHANGE_KIND | ArenaDefinitions::CHANGE_POSITION
                | ArenaDefinitions::CHANGE_FACING | ArenaDefinitions::CHANGE_HEALTH
                | ArenaDefinitions::CHANGE_FLAGS));
    REQUIRE(getEqual(added.at(1).entityState, getThreeStates().at(1)));

    // gone entities carry the removal only
    const std::vector<ArenaMessages::EntityChange> removed
        = SnapshotBuilder::getEntityChanges(getThreeStates(), noStates);
    REQUIRE(removed.size() == static_cast<size_t>(3));
    REQUIRE(removed.at(0).entityId == 1);
    REQUIRE(removed.at(2).changeMask == ArenaDefinitions::CHANGE_REMOVED);

    // one field after the other
    std::vector<ArenaMessages::EntityState> entityStates = getThreeStates();
    entityStates.at(0).positionY = 1;
    entityStates.at(1).directionType = ArenaDefinitions::DirectionType::SOUTH;
    entityStates.at(2).health = 50;
    std::vector<ArenaMessages::EntityChange> changes
        = SnapshotBuilder::getEntityChanges(getThreeStates(), entityStates);
    REQUIRE(changes.size() == static_cast<size_t>(3));
    REQUIRE(changes.at(0).changeMask == ArenaDefinitions::CHANGE_POSITION);
    REQUIRE(changes.at(1).changeMask == ArenaDefinitions::CHANGE_FACING);
    REQUIRE(changes.at(2).changeMask == ArenaDefinitions::CHANGE_HEALTH);
    entityStates = getThreeStates();
    entityStates.at(1).entityFlags = ArenaDefinitions::ENTITY_FIRING;
    changes = SnapshotBuilder::getEntityChanges(getThreeStates(), entityStates);
    REQUIRE(changes.size() == static_cast<size_t>(1));
    REQUIRE(changes.at(0).changeMask == ArenaDefinitions::CHANGE_FLAGS);

    // an id that comes back as another kind is a new entity with every field
    entityStates = getThreeStates();
    entityStates.at(2).entityKindType = ArenaDefinitions::EntityKindType::PROJECTILE;
    changes = SnapshotBuilder::getEntityChanges(getThreeStates(), entityStates);
    REQUIRE(changes.size() == static_cast<size_t>(1));
    REQUIRE_FALSE((changes.at(0).changeMask & ArenaDefinitions::CHANGE_KIND) == 0);
    REQUIRE_FALSE((changes.at(0).changeMask & ArenaDefinitions::CHANGE_POSITION) == 0);
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder refuses changes that do not fit the base",
                 "[SnapshotBuilder][testApplyRefused]")
{
    // a change of an unknown entity without its kind
    ArenaMessages::EntityChange change;
    change.entityId = 99;
    change.changeMask = ArenaDefinitions::CHANGE_POSITION;
    std::vector<ArenaMessages::EntityState> entityStates = getThreeStates();
    const std::vector<ArenaMessages::EntityState> before = entityStates;
    REQUIRE_FALSE(
        SnapshotBuilder::applyEntityChanges(getThreeStates(),
                                            std::vector<ArenaMessages::EntityChange>(1, change),
                                            entityStates));

    // a removal of an unknown entity
    change.changeMask = ArenaDefinitions::CHANGE_REMOVED;
    REQUIRE_FALSE(
        SnapshotBuilder::applyEntityChanges(getThreeStates(),
                                            std::vector<ArenaMessages::EntityChange>(1, change),
                                            entityStates));

    // the result is untouched after a refusal
    REQUIRE(getListsEqual(entityStates, before));

    // a change of an unknown entity with its kind adds it, a known one changes one field
    change.changeMask = ArenaDefinitions::CHANGE_KIND | ArenaDefinitions::CHANGE_POSITION;
    change.entityState = getState(99, ArenaDefinitions::EntityKindType::PROJECTILE, 5, 6);
    ArenaMessages::EntityChange moved;
    moved.entityId = 7;
    moved.changeMask = ArenaDefinitions::CHANGE_HEALTH;
    moved.entityState.health = 12;
    std::vector<ArenaMessages::EntityChange> changes;
    changes.push_back(moved);
    changes.push_back(change);
    REQUIRE(SnapshotBuilder::applyEntityChanges(getThreeStates(), changes, entityStates));
    REQUIRE(entityStates.size() == static_cast<size_t>(4));
    REQUIRE(entityStates.at(1).health == 12);
    REQUIRE(entityStates.at(1).positionX == 300);
    REQUIRE(entityStates.at(3).entityId == 99);
    REQUIRE(entityStates.at(3).positionX == 5);
    REQUIRE(entityStates.at(3).positionY == 6);
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder changes lead from any base to any state",
                 "[SnapshotBuilder][testProperty]")
{
    // a seeded sequence of states with adds, moves, removals and id reuse
    std::mt19937 random(2024);
    std::vector<ArenaMessages::EntityState> currentStates = getRandomStates(random);
    std::vector<ArenaMessages::EntityState> baseStates = currentStates;
    for (uint32_t step = 0; step < 600; ++step) {
        CAPTURE(step);
        evolveStates(currentStates, random);

        // the changes from the base lead to the states
        const std::vector<ArenaMessages::EntityChange> changes
            = SnapshotBuilder::getEntityChanges(baseStates, currentStates);
        std::vector<ArenaMessages::EntityState> appliedStates;
        REQUIRE(SnapshotBuilder::applyEntityChanges(baseStates, changes, appliedStates));
        REQUIRE(getListsEqual(appliedStates, currentStates));

        // the same holds after the wire: bytes and back
        const std::vector<uint8_t> changeBytes = ArenaMessages::getEntityChangeBytes(changes);
        std::vector<ArenaMessages::EntityChange> readChanges;
        REQUIRE((changes.empty() || !changeBytes.empty()));
        REQUIRE(
            ArenaMessages::readEntityChanges(changeBytes.data(), changeBytes.size(), readChanges));
        std::vector<ArenaMessages::EntityState> wireStates;
        REQUIRE(SnapshotBuilder::applyEntityChanges(baseStates, readChanges, wireStates));
        REQUIRE(getListsEqual(wireStates, currentStates));

        // the base is renewed now and then, like the keyframe of a room
        if (step % 7 == 6) {
            baseStates = currentStates;
        }
        if (currentStates.size() < 3) {
            currentStates = getRandomStates(random);
        }
    }
}

TEST_CASE_METHOD(TestSnapshotBuilder,
                 "Snapshot builder lets a client follow a world over keyframes and deltas",
                 "[SnapshotBuilder][testFollowWorld]")
{
    // a world with three players that move and fire for 200 ticks
    World::World world(4);
    std::vector<uint16_t> playerIds;
    for (uint32_t index = 0; index < 3; ++index) {
        playerIds.push_back(world.addPlayer());
    }
    SnapshotBuilder::SnapshotBuilder roomBuilder(ArenaDefinitions::ChannelType::ROOM,
                                                 ArenaSettings::KEYFRAME_INTERVAL_TICKS);
    std::mt19937 random(8);
    std::vector<ArenaMessages::EntityState> clientKeyframe;
    uint64_t clientKeyframeTick = 0;
    for (uint32_t tick = 0; tick < 200; ++tick) {
        // inputs of the players
        std::vector<World::PlayerInput> playerInputs;
        for (size_t index = 0; index < playerIds.size(); ++index) {
            World::PlayerInput playerInput;
            playerInput.entityId = playerIds.at(index);
            playerInput.inputFlags = static_cast<uint8_t>(random() % 32);
            playerInputs.push_back(playerInput);
        }
        world.step(playerInputs);

        // the builder makes the snapshot of the tick
        SnapshotBuilder::Snapshot snapshot;
        REQUIRE(roomBuilder.getSnapshot(world.getTick(), 0, world.getEntityStates(), snapshot));

        // the client takes keyframes and applies deltas to its keyframe
        std::vector<ArenaMessages::EntityState> clientStates;
        if (snapshot.keyframe) {
            const ArenaMessages::KeyframeMessage keyframeMessage(snapshot.body.data(),
                                                                 snapshot.body.size());
            REQUIRE(keyframeMessage.getValid());
            clientKeyframe = keyframeMessage.getEntityStates();
            clientKeyframeTick = keyframeMessage.getTick();
            clientStates = clientKeyframe;
        } else {
            const ArenaMessages::DeltaMessage deltaMessage(snapshot.body.data(),
                                                           snapshot.body.size());
            REQUIRE(deltaMessage.getValid());
            REQUIRE(deltaMessage.getBaseTick() == clientKeyframeTick);
            REQUIRE(SnapshotBuilder::applyEntityChanges(clientKeyframe,
                                                        deltaMessage.getEntityChanges(),
                                                        clientStates));
        }
        CAPTURE(tick);
        REQUIRE(getListsEqual(clientStates, world.getEntityStates()));
    }
    WARN("snapshot bytes of 200 ticks " << roomBuilder.getByteCount() << " keyframes "
                                        << roomBuilder.getKeyframeCount() << " deltas "
                                        << roomBuilder.getDeltaCount());
    REQUIRE(roomBuilder.getKeyframeCount() == static_cast<uint64_t>(10));
    REQUIRE(roomBuilder.getDeltaCount() == static_cast<uint64_t>(190));
}
