#include "../include/Room.h"

#include <algorithm>
#include <utility>

#include "../../../core/include/Utils.h"
#include "../include/ArenaSettings.h"

namespace netcom::Room {

Room::Room(const uint32_t roomId, const uint64_t seed, const size_t capacity)
    : roomId(roomId)
    , capacity(capacity)
    , world(seed)
    , interestFilter(this->world, ArenaSettings::VIEW_RADIUS)
    , roomSnapshotBuilder(ArenaDefinitions::ChannelType::ROOM,
                          ArenaSettings::KEYFRAME_INTERVAL_TICKS)
    , spectatorSnapshotBuilder(ArenaDefinitions::ChannelType::SPECTATOR,
                               ArenaSettings::SPECTATOR_INTERVAL_TICKS)
    , roomPlayers()
    , inputQueues()
    , playerSnapshotBuilders()
    , delayedStates()
    , replayRecorder(nullptr)
    , watched(false)
    , spectatorKeyframeRequested(false)
    , rosterChanged(false)
    , closed(false)
{}

Room::~Room()
{
    // end the match when nobody ended it, the replay gets its end record without a wall time
    if (!this->closed) {
        this->close(std::chrono::milliseconds::zero());
    }
}

bool Room::startRecording(const std::string &directory,
                          const std::chrono::milliseconds tickPeriod,
                          const std::chrono::milliseconds wallTime)
{
    // recording must have a directory
    if (directory.empty()) {
        return false;
    }

    // the replay of a match is one file named after the room and the seed
    const std::string path = directory + "/"
                             + ReplayRecorder::getReplayFileName(this->roomId,
                                                                 this->world.getSeed());
    this->replayRecorder.reset(new ReplayRecorder::ReplayRecorder(path));

    // file must be created, a file that exists is refused
    if (!this->replayRecorder->open(this->roomId, this->world.getSeed(), tickPeriod, wallTime)) {
        // warn the user
        const std::string warningMessage = "Room " + std::to_string(this->roomId)
                                           + " records no replay, the file " + path
                                           + " can not be created";
        Utils::logWarning(warningMessage);

        // do not proceed further
        this->replayRecorder.reset(nullptr);
        return false;
    }

    // players that sat before the recording are part of the match
    std::for_each(this->roomPlayers.cbegin(),
                  this->roomPlayers.cend(),
                  [this, wallTime](const std::pair<const uint16_t, RoomPlayer> &entry) {
                      // a failed write closes the replay, the match goes on
                      [[maybe_unused]] const bool recorded
                          = this->replayRecorder->addPlayerJoined(this->world.getTick() + 1,
                                                                  entry.first,
                                                                  entry.second.name,
                                                                  wallTime);
                  });

    // recording started successfully
    return true;
}

ArenaDefinitions::ArenaStatusType Room::addPlayer(const std::string &name,
                                                  const std::chrono::milliseconds wallTime,
                                                  uint16_t &entityId)
{
    // no seat yet
    entityId = 0;

    // name must be valid
    if (!ArenaMessages::getNameValid(name)) {
        return ArenaDefinitions::ArenaStatusType::NAME_INVALID;
    }

    // room must be open and have a seat left
    if (this->closed || this->roomPlayers.size() >= this->capacity) {
        return ArenaDefinitions::ArenaStatusType::ROOM_FULL;
    }

    // world must have an entity left
    const uint16_t newEntityId = this->world.addPlayer();
    if (newEntityId == 0) {
        return ArenaDefinitions::ArenaStatusType::ROOM_FULL;
    }

    // seat the player
    RoomPlayer roomPlayer;
    roomPlayer.entityId = newEntityId;
    roomPlayer.name = name;
    roomPlayer.score = 0;
    roomPlayer.refusedInputCount = 0;
    roomPlayer.connected = true;
    roomPlayer.kickScore = 0;
    this->roomPlayers[newEntityId] = roomPlayer;
    this->inputQueues[newEntityId].reset(
        new InputQueue::InputQueue(ArenaSettings::INPUT_QUEUE_SIZE,
                                   ArenaSettings::MAXIMUM_INPUT_LEAD_TICKS,
                                   ArenaSettings::MAXIMUM_INPUT_LAG_TICKS));
    this->playerSnapshotBuilders[newEntityId].reset(
        new SnapshotBuilder::SnapshotBuilder(ArenaDefinitions::ChannelType::PLAYER,
                                             ArenaSettings::KEYFRAME_INTERVAL_TICKS));

    // the roster and the room topic tell everybody about the new player
    this->rosterChanged = true;
    this->roomSnapshotBuilder.requestKeyframe();

    // keep track of the player in the replay before the inputs of the next tick
    if (this->replayRecorder != nullptr) {
        [[maybe_unused]] const bool recorded = this->replayRecorder
                                                   ->addPlayerJoined(this->world.getTick() + 1,
                                                                     newEntityId,
                                                                     name,
                                                                     wallTime);
    }

    // player seated successfully
    entityId = newEntityId;
    return ArenaDefinitions::ArenaStatusType::ACCEPTED;
}

bool Room::removePlayer(const uint16_t entityId, const std::chrono::milliseconds wallTime)
{
    // player must be seated
    const std::map<uint16_t, RoomPlayer>::iterator roomPlayerIterator = this->roomPlayers.find(
        entityId);
    if (roomPlayerIterator == this->roomPlayers.end()) {
        return false;
    }

    // free the seat
    [[maybe_unused]] const bool removed = this->world.removePlayer(entityId);
    this->roomPlayers.erase(roomPlayerIterator);
    this->inputQueues.erase(entityId);
    this->playerSnapshotBuilders.erase(entityId);
    this->rosterChanged = true;

    // keep track of the player in the replay before the inputs of the next tick
    if (this->replayRecorder != nullptr) {
        [[maybe_unused]] const bool recorded
            = this->replayRecorder->addPlayerLeft(this->world.getTick() + 1, entityId, wallTime);
    }

    // player removed successfully
    return true;
}

void Room::setConnected(const uint16_t entityId, const bool connected)
{
    // player must be seated
    const std::map<uint16_t, RoomPlayer>::iterator roomPlayerIterator = this->roomPlayers.find(
        entityId);
    if (roomPlayerIterator == this->roomPlayers.end()) {
        return;
    }

    // a player that came back gets keyframes of its view and of the room topic
    if (connected && !roomPlayerIterator->second.connected) {
        this->playerSnapshotBuilders.at(entityId)->requestKeyframe();
        this->roomSnapshotBuilder.requestKeyframe();
    }
    roomPlayerIterator->second.connected = connected;
}

ArenaDefinitions::InputVerdictType Room::addInput(const uint16_t entityId,
                                                  const ArenaMessages::InputMessage &inputMessage)
{
    // player must be seated
    const std::map<uint16_t, std::unique_ptr<InputQueue::InputQueue>>::iterator inputQueueIterator
        = this->inputQueues.find(entityId);
    if (inputQueueIterator == this->inputQueues.end()) {
        return ArenaDefinitions::InputVerdictType::UNKNOWN;
    }

    // the queue checks the input against the tick that the next step runs
    InputQueue::QueuedInput queuedInput;
    queuedInput.sequence = inputMessage.getSequence();
    queuedInput.tick = inputMessage.getTick();
    queuedInput.inputFlags = inputMessage.getInputFlags();
    const ArenaDefinitions::InputVerdictType inputVerdictType
        = inputQueueIterator->second->push(this->world.getTick() + 1, queuedInput);

    // keep track of the refusals of the player, a late input comes from lag and never counts towards a kick
    RoomPlayer &roomPlayer = this->roomPlayers.at(entityId);
    roomPlayer.refusedInputCount = inputQueueIterator->second->getRefusedCount();
    if (inputVerdictType != ArenaDefinitions::InputVerdictType::ACCEPTED
        && inputVerdictType != ArenaDefinitions::InputVerdictType::MOVED_LATE
        && inputVerdictType != ArenaDefinitions::InputVerdictType::TOO_LATE) {
        ++roomPlayer.kickScore;
    }
    return inputVerdictType;
}

void Room::requestKeyframe(const uint16_t entityId, const ArenaDefinitions::ChannelType channelType)
{
    // room topic
    if (channelType == ArenaDefinitions::ChannelType::ROOM) {
        this->roomSnapshotBuilder.requestKeyframe();
        return;
    }

    // spectator topic, the next tick sends its keyframe
    if (channelType == ArenaDefinitions::ChannelType::SPECTATOR) {
        this->spectatorKeyframeRequested = true;
        return;
    }

    // view of a seated player
    const std::map<uint16_t, std::unique_ptr<SnapshotBuilder::SnapshotBuilder>>::iterator
        snapshotBuilderIterator
        = this->playerSnapshotBuilders.find(entityId);
    if (channelType == ArenaDefinitions::ChannelType::PLAYER
        && snapshotBuilderIterator != this->playerSnapshotBuilders.end()) {
        snapshotBuilderIterator->second->requestKeyframe();
    }
}

void Room::setWatched(const bool watched)
{
    // the first spectator gets a keyframe at once
    if (watched && !this->watched) {
        this->spectatorKeyframeRequested = true;
    }
    this->watched = watched;
}

void Room::step(const std::chrono::milliseconds wallTime, std::vector<RoomPacket> &roomPackets)
{
    // room must be open
    if (this->closed) {
        return;
    }

    // take one input of every player for the tick, a lost player stands still
    const uint64_t stepTick = this->world.getTick() + 1;
    std::vector<World::PlayerInput> playerInputs;
    std::for_each(this->roomPlayers.cbegin(),
                  this->roomPlayers.cend(),
                  [this, stepTick, &playerInputs](
                      const std::pair<const uint16_t, RoomPlayer> &entry) {
                      // player must have an input for the tick and a session that is not lost
                      InputQueue::QueuedInput queuedInput;
                      if (!this->inputQueues.at(entry.first)->pop(stepTick, queuedInput)
                          || !entry.second.connected) {
                          return;
                      }

                      // hand the input to the world
                      World::PlayerInput playerInput;
                      playerInput.entityId = entry.first;
                      playerInput.sequence = queuedInput.sequence;
                      playerInput.inputFlags = queuedInput.inputFlags;
                      playerInputs.push_back(playerInput);
                  });

    // step the world
    this->world.step(playerInputs);
    const uint64_t tick = this->world.getTick();

    // keep track of the inputs and the checksum of the keyframe ticks in the replay
    if (this->replayRecorder != nullptr) {
        [[maybe_unused]] const bool inputsRecorded
            = this->replayRecorder->addTickInputs(tick, playerInputs, wallTime);
        if (tick % ArenaSettings::KEYFRAME_INTERVAL_TICKS == 0) {
            [[maybe_unused]] const bool checksumRecorded
                = this->replayRecorder->addChecksum(tick, this->world.getChecksum(), wallTime);
        }
    }

    // keep track of the scores, a changed score goes out in the roster
    std::for_each(this->roomPlayers.begin(),
                  this->roomPlayers.end(),
                  [this](std::pair<const uint16_t, RoomPlayer> &entry) {
                      // a score that the world changed marks the roster
                      World::Entity entity;
                      if (this->world.getEntity(entry.first, entity)
                          && entity.score != entry.second.score) {
                          entry.second.score = entity.score;
                          this->rosterChanged = true;
                      }
                  });

    // build the snapshots of every channel
    this->addRoomPackets(tick, roomPackets);
    this->addPlayerPackets(tick, roomPackets);
    this->addSpectatorPackets(tick, roomPackets);
}

void Room::close(const std::chrono::milliseconds wallTime)
{
    // match must not be closed yet
    if (this->closed) {
        return;
    }
    this->closed = true;

    // write the end record of the replay
    if (this->replayRecorder != nullptr) {
        [[maybe_unused]] const bool recorded = this->replayRecorder->close(this->world.getTick(),
                                                                           wallTime);
    }
}

uint32_t Room::getRoomId() const
{
    // expose the room id
    return this->roomId;
}

uint64_t Room::getSeed() const
{
    // expose the seed of the world
    return this->world.getSeed();
}

uint64_t Room::getTick() const
{
    // expose the tick of the world
    return this->world.getTick();
}

size_t Room::getCapacity() const
{
    // expose the capacity
    return this->capacity;
}

size_t Room::getPlayerCount() const
{
    // expose the number of seated players
    return this->roomPlayers.size();
}

std::vector<RoomPlayer> Room::getRoomPlayers() const
{
    // expose the players by rising entity id
    std::vector<RoomPlayer> currentRoomPlayers;
    std::for_each(this->roomPlayers.cbegin(),
                  this->roomPlayers.cend(),
                  [&currentRoomPlayers](const std::pair<const uint16_t, RoomPlayer> &entry) {
                      currentRoomPlayers.push_back(entry.second);
                  });
    return currentRoomPlayers;
}

bool Room::getRoomPlayer(const uint16_t entityId, RoomPlayer &roomPlayer) const
{
    // player must be seated
    const std::map<uint16_t, RoomPlayer>::const_iterator roomPlayerIterator = this->roomPlayers.find(
        entityId);
    if (roomPlayerIterator == this->roomPlayers.end()) {
        return false;
    }

    // expose the player
    roomPlayer = roomPlayerIterator->second;
    return true;
}

uint32_t Room::getChecksum() const
{
    // expose the checksum of the world
    return this->world.getChecksum();
}

const World::World &Room::getWorld() const
{
    // expose the world
    return this->world;
}

bool Room::getWatched() const
{
    // expose whether the spectator topic is on
    return this->watched;
}

std::string Room::getReplayPath() const
{
    // a room without a recording has no path
    if (this->replayRecorder == nullptr) {
        return std::string();
    }

    // expose the path of the replay file
    return this->replayRecorder->getPath();
}

void Room::addRoomPackets(const uint64_t tick, std::vector<RoomPacket> &roomPackets)
{
    // public state of the room, the acknowledged sequence of a topic is zero
    SnapshotBuilder::Snapshot snapshot;
    const bool snapshotBuilt = this->roomSnapshotBuilder
                                   .getSnapshot(tick,
                                                0,
                                                this->interestFilter.getPublicStates(),
                                                snapshot);
    if (snapshotBuilt) {
        RoomPacket roomPacket;
        roomPacket.channelType = ArenaDefinitions::ChannelType::ROOM;
        roomPacket.entityId = 0;
        roomPacket.messageType = snapshot.messageType;
        roomPacket.body = snapshot.body;
        roomPackets.push_back(roomPacket);
    }

    // roster follows a change and every keyframe, so a subscriber that joined late learns the names
    if (!this->rosterChanged && !(snapshotBuilt && snapshot.keyframe)) {
        return;
    }
    this->rosterChanged = false;

    // name and score of every seated player
    std::vector<ArenaMessages::RosterEntry> rosterEntries;
    std::for_each(this->roomPlayers.cbegin(),
                  this->roomPlayers.cend(),
                  [&rosterEntries](const std::pair<const uint16_t, RoomPlayer> &entry) {
                      // keep track of the player
                      ArenaMessages::RosterEntry rosterEntry;
                      rosterEntry.entityId = entry.first;
                      rosterEntry.name = entry.second.name;
                      rosterEntry.score = entry.second.score;
                      rosterEntries.push_back(rosterEntry);
                  });

    // roster must fit its message, a roster of the small-limit build may not
    const ArenaMessages::RosterMessage rosterMessage(tick, rosterEntries);
    if (!rosterMessage.getValid()) {
        return;
    }

    // append the roster
    RoomPacket rosterPacket;
    rosterPacket.channelType = ArenaDefinitions::ChannelType::ROOM;
    rosterPacket.entityId = 0;
    rosterPacket.messageType = ArenaDefinitions::fromArenaMessageType(
        ArenaDefinitions::ArenaMessageType::ROSTER);
    rosterPacket.body = rosterMessage.getBytes();
    roomPackets.push_back(rosterPacket);
}

void Room::addPlayerPackets(const uint64_t tick, std::vector<RoomPacket> &roomPackets)
{
    // every connected player gets its own view with its last applied input
    std::for_each(this->roomPlayers.cbegin(),
                  this->roomPlayers.cend(),
                  [this, tick, &roomPackets](const std::pair<const uint16_t, RoomPlayer> &entry) {
                      // a lost player gets nothing until it is back
                      if (!entry.second.connected) {
                          return;
                      }

                      // view of the player with the sequence of its last applied input
                      SnapshotBuilder::Snapshot snapshot;
                      if (!this->playerSnapshotBuilders.at(entry.first)
                               ->getSnapshot(tick,
                                             this->inputQueues.at(entry.first)->getAppliedSequence(),
                                             this->interestFilter.getVisibleStates(entry.first),
                                             snapshot)) {
                          return;
                      }

                      // append the view
                      RoomPacket roomPacket;
                      roomPacket.channelType = ArenaDefinitions::ChannelType::PLAYER;
                      roomPacket.entityId = entry.first;
                      roomPacket.messageType = snapshot.messageType;
                      roomPacket.body = snapshot.body;
                      roomPackets.push_back(roomPacket);
                  });
}

void Room::addSpectatorPackets(const uint64_t tick, std::vector<RoomPacket> &roomPackets)
{
    // keep the full states of the delay, the oldest one is the state of the spectators
    this->delayedStates.push_back(this->world.getEntityStates());
    while (this->delayedStates.size()
           > static_cast<size_t>(ArenaSettings::SPECTATOR_DELAY_TICKS) + 1) {
        this->delayedStates.pop_front();
    }

    // the feed runs only while somebody watches and the delay has passed
    if (!this->watched || tick <= ArenaSettings::SPECTATOR_DELAY_TICKS) {
        return;
    }

    // a keyframe is due on request, for the first time and a spectator interval after the latest one
    const uint64_t delayedTick = tick - ArenaSettings::SPECTATOR_DELAY_TICKS;
    if (!this->spectatorKeyframeRequested && this->spectatorSnapshotBuilder.getKeyframeCount() != 0
        && delayedTick - this->spectatorSnapshotBuilder.getKeyframeTick()
               < ArenaSettings::SPECTATOR_INTERVAL_TICKS) {
        return;
    }

    // the spectator channel carries keyframes only, so a conflated socket may replace any of them
    SnapshotBuilder::Snapshot snapshot;
    if (!this->spectatorSnapshotBuilder.getSnapshot(delayedTick,
                                                    0,
                                                    this->delayedStates.front(),
                                                    snapshot)) {
        return;
    }
    this->spectatorKeyframeRequested = false;

    // append the keyframe
    RoomPacket roomPacket;
    roomPacket.channelType = ArenaDefinitions::ChannelType::SPECTATOR;
    roomPacket.entityId = 0;
    roomPacket.messageType = snapshot.messageType;
    roomPacket.body = snapshot.body;
    roomPackets.push_back(roomPacket);
}

} // namespace netcom::Room
