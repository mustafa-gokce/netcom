#include "../include/SnapshotBuilder.h"

#include <algorithm>
#include <map>

namespace netcom::SnapshotBuilder {

std::vector<ArenaMessages::EntityChange> getEntityChanges(
    const std::vector<ArenaMessages::EntityState> &baseStates,
    const std::vector<ArenaMessages::EntityState> &entityStates)
{
    // walk both lists in rising id order
    std::vector<ArenaMessages::EntityChange> entityChanges;
    size_t baseIndex = 0;
    size_t stateIndex = 0;
    while (baseIndex < baseStates.size() || stateIndex < entityStates.size()) {
        // an entity of the base that is not in the states is gone
        const bool baseLeft = baseIndex < baseStates.size();
        const bool stateLeft = stateIndex < entityStates.size();
        if (baseLeft
            && (!stateLeft
                || baseStates.at(baseIndex).entityId < entityStates.at(stateIndex).entityId)) {
            ArenaMessages::EntityChange entityChange;
            entityChange.entityId = baseStates.at(baseIndex).entityId;
            entityChange.changeMask = ArenaDefinitions::CHANGE_REMOVED;
            entityChange.entityState.entityId = entityChange.entityId;
            entityChanges.push_back(entityChange);
            ++baseIndex;
            continue;
        }

        // an entity that the base lacks is new and carries every field
        const ArenaMessages::EntityState &entityState = entityStates.at(stateIndex);
        static constexpr uint8_t allFieldsMask = ArenaDefinitions::CHANGE_KIND
                                                 | ArenaDefinitions::CHANGE_POSITION
                                                 | ArenaDefinitions::CHANGE_FACING
                                                 | ArenaDefinitions::CHANGE_HEALTH
                                                 | ArenaDefinitions::CHANGE_FLAGS;
        ArenaMessages::EntityChange entityChange;
        entityChange.entityId = entityState.entityId;
        entityChange.entityState = entityState;
        if (!baseLeft || entityState.entityId < baseStates.at(baseIndex).entityId) {
            entityChange.changeMask = allFieldsMask;
            entityChanges.push_back(entityChange);
            ++stateIndex;
            continue;
        }

        // an entity of both lists carries the fields that differ, an id of another kind is a new entity
        const ArenaMessages::EntityState &baseState = baseStates.at(baseIndex);
        if (baseState.entityKindType != entityState.entityKindType) {
            entityChange.changeMask = allFieldsMask;
        }
        if (baseState.positionX != entityState.positionX
            || baseState.positionY != entityState.positionY) {
            entityChange.changeMask |= ArenaDefinitions::CHANGE_POSITION;
        }
        if (baseState.directionType != entityState.directionType) {
            entityChange.changeMask |= ArenaDefinitions::CHANGE_FACING;
        }
        if (baseState.health != entityState.health) {
            entityChange.changeMask |= ArenaDefinitions::CHANGE_HEALTH;
        }
        if (baseState.entityFlags != entityState.entityFlags) {
            entityChange.changeMask |= ArenaDefinitions::CHANGE_FLAGS;
        }
        if (entityChange.changeMask != 0) {
            entityChanges.push_back(entityChange);
        }
        ++baseIndex;
        ++stateIndex;
    }

    // expose the changes
    return entityChanges;
}

bool applyEntityChanges(const std::vector<ArenaMessages::EntityState> &baseStates,
                        const std::vector<ArenaMessages::EntityChange> &entityChanges,
                        std::vector<ArenaMessages::EntityState> &entityStates)
{
    // states by id
    std::map<uint16_t, ArenaMessages::EntityState> statesById;
    std::for_each(baseStates.cbegin(),
                  baseStates.cend(),
                  [&statesById](const ArenaMessages::EntityState &baseState) {
                      statesById[baseState.entityId] = baseState;
                  });

    // apply every change, the first one that does not fit the base refuses all
    const bool applied
        = std::all_of(entityChanges.cbegin(),
                      entityChanges.cend(),
                      [&statesById](const ArenaMessages::EntityChange &entityChange) {
                          // a removal needs its entity
                          const std::map<uint16_t, ArenaMessages::EntityState>::iterator &iterator
                              = statesById.find(entityChange.entityId);
                          if ((entityChange.changeMask & ArenaDefinitions::CHANGE_REMOVED) != 0) {
                              if (iterator == statesById.end()) {
                                  return false;
                              }
                              statesById.erase(iterator);
                              return true;
                          }

                          // an unknown entity needs its kind, a new kind starts from nothing
                          if (iterator == statesById.end()
                              && (entityChange.changeMask & ArenaDefinitions::CHANGE_KIND) == 0) {
                              return false;
                          }
                          ArenaMessages::EntityState entityState;
                          if (iterator != statesById.end()
                              && (entityChange.changeMask & ArenaDefinitions::CHANGE_KIND) == 0) {
                              entityState = iterator->second;
                          }
                          entityState.entityId = entityChange.entityId;

                          // take the fields that the mask names
                          if ((entityChange.changeMask & ArenaDefinitions::CHANGE_KIND) != 0) {
                              entityState.entityKindType = entityChange.entityState.entityKindType;
                          }
                          if ((entityChange.changeMask & ArenaDefinitions::CHANGE_POSITION) != 0) {
                              entityState.positionX = entityChange.entityState.positionX;
                              entityState.positionY = entityChange.entityState.positionY;
                          }
                          if ((entityChange.changeMask & ArenaDefinitions::CHANGE_FACING) != 0) {
                              entityState.directionType = entityChange.entityState.directionType;
                          }
                          if ((entityChange.changeMask & ArenaDefinitions::CHANGE_HEALTH) != 0) {
                              entityState.health = entityChange.entityState.health;
                          }
                          if ((entityChange.changeMask & ArenaDefinitions::CHANGE_FLAGS) != 0) {
                              entityState.entityFlags = entityChange.entityState.entityFlags;
                          }
                          statesById[entityChange.entityId] = entityState;
                          return true;
                      });
    if (!applied) {
        return false;
    }

    // expose the states in rising id order
    entityStates.clear();
    std::for_each(statesById.cbegin(),
                  statesById.cend(),
                  [&entityStates](
                      const std::pair<const uint16_t, ArenaMessages::EntityState> &statePair) {
                      entityStates.push_back(statePair.second);
                  });

    // changes are applied successfully
    return true;
}

SnapshotBuilder::SnapshotBuilder(const ArenaDefinitions::ChannelType channelType,
                                 const uint32_t keyframeInterval)
    : channelType(channelType)
    , keyframeInterval(keyframeInterval)
    , keyframeStates()
    , keyframeTick(0)
    , lastTick(0)
    , keyframeRequested(false)
    , keyframeCount(0)
    , deltaCount(0)
    , byteCount(0)
{}

SnapshotBuilder::~SnapshotBuilder() {}

bool SnapshotBuilder::getSnapshot(const uint64_t tick,
                                  const uint64_t acknowledgedSequence,
                                  const std::vector<ArenaMessages::EntityState> &entityStates,
                                  Snapshot &snapshot)
{
    // channel must be known
    if (this->channelType != ArenaDefinitions::ChannelType::ROOM
        && this->channelType != ArenaDefinitions::ChannelType::PLAYER
        && this->channelType != ArenaDefinitions::ChannelType::SPECTATOR) {
        return false;
    }

    // tick must rise after the first snapshot, a repeated or older tick would rewind the client
    const bool first = this->keyframeCount == 0;
    if (!first && tick <= this->lastTick) {
        return false;
    }

    // keyframe on the first tick, on request, every interval and always for spectators
    bool keyframe = first || this->keyframeRequested
                    || this->channelType == ArenaDefinitions::ChannelType::SPECTATOR
                    || tick - this->keyframeTick >= this->keyframeInterval;

    // the public channels carry no acknowledgement
    const uint64_t acknowledged = this->channelType == ArenaDefinitions::ChannelType::PLAYER
                                      ? acknowledgedSequence
                                      : 0;

    // try a delta against the latest keyframe, else a keyframe
    Snapshot builtSnapshot;
    builtSnapshot.tick = tick;
    if (!keyframe) {
        const ArenaMessages::DeltaMessage deltaMessage(tick,
                                                       this->keyframeTick,
                                                       acknowledged,
                                                       getEntityChanges(this->keyframeStates,
                                                                        entityStates));
        if (deltaMessage.getValid()) {
            builtSnapshot.body = deltaMessage.getBytes();
            builtSnapshot.messageType = ArenaDefinitions::fromArenaMessageType(
                this->channelType == ArenaDefinitions::ChannelType::ROOM
                    ? ArenaDefinitions::ArenaMessageType::ROOM_DELTA
                    : ArenaDefinitions::ArenaMessageType::PLAYER_DELTA);
        } else {
            keyframe = true;
        }
    }

    // a keyframe of every state, the states must fit the wire
    if (keyframe) {
        const ArenaMessages::KeyframeMessage keyframeMessage(tick, acknowledged, entityStates);
        if (!keyframeMessage.getValid()) {
            return false;
        }
        builtSnapshot.body = keyframeMessage.getBytes();
        if (this->channelType == ArenaDefinitions::ChannelType::ROOM) {
            builtSnapshot.messageType = ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME);
        } else if (this->channelType == ArenaDefinitions::ChannelType::PLAYER) {
            builtSnapshot.messageType = ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME);
        } else {
            builtSnapshot.messageType = ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::SPECTATOR_KEYFRAME);
        }
    }
    builtSnapshot.keyframe = keyframe;

    // keep track of the snapshots, a keyframe is the base of the next deltas
    this->lastTick = tick;
    this->byteCount += builtSnapshot.body.size();
    if (keyframe) {
        this->keyframeStates = entityStates;
        this->keyframeTick = tick;
        this->keyframeRequested = false;
        ++this->keyframeCount;
    } else {
        ++this->deltaCount;
    }

    // expose the snapshot
    snapshot = builtSnapshot;
    return true;
}

void SnapshotBuilder::requestKeyframe()
{
    // the next snapshot is a keyframe
    this->keyframeRequested = true;
}

ArenaDefinitions::ChannelType SnapshotBuilder::getChannelType() const
{
    // expose the channel
    return this->channelType;
}

uint64_t SnapshotBuilder::getKeyframeTick() const
{
    // expose the tick of the latest keyframe
    return this->keyframeTick;
}

uint64_t SnapshotBuilder::getKeyframeCount() const
{
    // expose the keyframes built
    return this->keyframeCount;
}

uint64_t SnapshotBuilder::getDeltaCount() const
{
    // expose the deltas built
    return this->deltaCount;
}

uint64_t SnapshotBuilder::getByteCount() const
{
    // expose the body bytes built
    return this->byteCount;
}

} // namespace netcom::SnapshotBuilder
