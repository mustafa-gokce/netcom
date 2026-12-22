#ifndef NETCOM_ROOM_H
#define NETCOM_ROOM_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../include/ArenaDefinitions.h"
#include "../include/ArenaMessages.h"
#include "../include/InputQueue.h"
#include "../include/InterestFilter.h"
#include "../include/ReplayRecorder.h"
#include "../include/SnapshotBuilder.h"
#include "../include/World.h"

namespace netcom::Room {

/*
 * Message that a tick of a room sends: on the room topic, to one player session or on the spectator topic.
 */
struct RoomPacket
{
    ArenaDefinitions::ChannelType channelType
        = ArenaDefinitions::ChannelType::UNKNOWN; // channel of the message
    uint16_t entityId = 0;                        // player of a PLAYER message, zero on the topics
    uint16_t messageType = 0;                     // arena message type of the envelope
    std::vector<uint8_t> body;                    // MessagePack body of the envelope
};

/*
 * Player of a room with its name, score and input record.
 */
struct RoomPlayer
{
    uint16_t entityId = 0;          // entity of the player
    std::string name;               // name of the player
    uint32_t score = 0;             // hits of the player
    uint64_t refusedInputCount = 0; // inputs that the queue refused
    bool connected = true;          // session of the player is not lost
    uint64_t kickScore = 0; // refused inputs that no honest client sends, the late ones not counted
};

class Room final
{
public:
    /*
     * One match of up to the capacity of players on a world of its own seed (added in L099, filtering L105).
     * A tick takes one input per player from its queue, steps the world, records the replay and builds the snapshots.
     * The room topic gets the public state and the roster, each player its filtered view with its acknowledged input.
     * The spectator topic gets a keyframe of the state SPECTATOR_DELAY_TICKS old, and only while somebody watches.
     * A spectator keyframe goes out when the watching starts, on request and every SPECTATOR_INTERVAL_TICKS.
     * The room is single-threaded and knows no socket, the simulation worker sends its packets.
     */
    explicit Room(uint32_t roomId, uint64_t seed, size_t capacity);
    ~Room();

    // delete copy constructor and copy assignment operator
    Room(const Room &) = delete;
    Room &operator=(const Room &) = delete;

    // delete move constructor and move assignment operator
    Room(Room &&) = delete;
    Room &operator=(Room &&) = delete;

public:
    /*
     * Record the match into a new replay file of the directory, get false when the file can not be created.
     */
    [[nodiscard]] bool startRecording(const std::string &directory,
                                      std::chrono::milliseconds tickPeriod,
                                      std::chrono::milliseconds wallTime);

    /*
     * Seat a player and get ACCEPTED with its entity id, ROOM_FULL or NAME_INVALID.
     * The next player snapshot of the new player is a keyframe.
     */
    [[nodiscard]] ArenaDefinitions::ArenaStatusType addPlayer(const std::string &name,
                                                              std::chrono::milliseconds wallTime,
                                                              uint16_t &entityId);

    /*
     * Remove a player, get false for an unknown player.
     */
    [[nodiscard]] bool removePlayer(uint16_t entityId, std::chrono::milliseconds wallTime);

    /*
     * Mark the session of a player as lost or connected again, a lost player stands still.
     */
    void setConnected(uint16_t entityId, bool connected);

    /*
     * Queue an input of a player and get the verdict, UNKNOWN for an unknown player.
     * A refusal adds one to the kick score of the player, a TOO_LATE refusal excepted.
     * An input behind the lag window comes from a slow network or an overloaded room and gives its sender nothing.
     */
    [[nodiscard]] ArenaDefinitions::InputVerdictType addInput(
        uint16_t entityId, const ArenaMessages::InputMessage &inputMessage);

    /*
     * Make the next snapshot of a channel a keyframe, the answer to a NACK or to a new spectator.
     */
    void requestKeyframe(uint16_t entityId, ArenaDefinitions::ChannelType channelType);

    /*
     * Turn the spectator topic on or off, the simulation sees the subscriptions of its spectator XPUB.
     */
    void setWatched(bool watched);

    /*
     * Run one tick and append its packets.
     */
    void step(std::chrono::milliseconds wallTime, std::vector<RoomPacket> &roomPackets);

    /*
     * End the match: close the replay with its end record.
     */
    void close(std::chrono::milliseconds wallTime);

public:
    /*
     * Get the room id.
     */
    [[nodiscard]] uint32_t getRoomId() const;

    /*
     * Get the seed of the world.
     */
    [[nodiscard]] uint64_t getSeed() const;

    /*
     * Get the tick of the world.
     */
    [[nodiscard]] uint64_t getTick() const;

    /*
     * Get the capacity of players.
     */
    [[nodiscard]] size_t getCapacity() const;

    /*
     * Get the number of seated players.
     */
    [[nodiscard]] size_t getPlayerCount() const;

    /*
     * Get the seated players by rising entity id.
     */
    [[nodiscard]] std::vector<RoomPlayer> getRoomPlayers() const;

    /*
     * Get a seated player, false for an unknown entity id.
     */
    [[nodiscard]] bool getRoomPlayer(uint16_t entityId, RoomPlayer &roomPlayer) const;

    /*
     * Get the world checksum.
     */
    [[nodiscard]] uint32_t getChecksum() const;

    /*
     * Get the world.
     */
    [[nodiscard]] const World::World &getWorld() const;

    /*
     * Get whether the spectator topic is on.
     */
    [[nodiscard]] bool getWatched() const;

    /*
     * Get the path of the replay file, empty without a recording.
     */
    [[nodiscard]] std::string getReplayPath() const;

private:
    /*
     * Append the packets of the room topic, the public snapshot and the roster.
     */
    void addRoomPackets(uint64_t tick, std::vector<RoomPacket> &roomPackets);

    /*
     * Append the packet of the view of every connected player.
     */
    void addPlayerPackets(uint64_t tick, std::vector<RoomPacket> &roomPackets);

    /*
     * Append the spectator keyframe of the delayed state when one is due, only while the room is watched.
     */
    void addSpectatorPackets(uint64_t tick, std::vector<RoomPacket> &roomPackets);

private:
    const uint32_t roomId;                                     // id of the room
    const size_t capacity;                                     // players at most
    World::World world;                                        // world of the match
    InterestFilter::InterestFilter interestFilter;             // view of each player
    SnapshotBuilder::SnapshotBuilder roomSnapshotBuilder;      // snapshots of the room topic
    SnapshotBuilder::SnapshotBuilder spectatorSnapshotBuilder; // snapshots of the spectator topic
    std::map<uint16_t, RoomPlayer> roomPlayers;                // seated players by entity id
    std::map<uint16_t, std::unique_ptr<InputQueue::InputQueue>>
        inputQueues; // input queue of each player
    std::map<uint16_t, std::unique_ptr<SnapshotBuilder::SnapshotBuilder>>
        playerSnapshotBuilders; // view snapshots
    std::deque<std::vector<ArenaMessages::EntityState>>
        delayedStates; // full states of the spectator delay
    std::unique_ptr<ReplayRecorder::ReplayRecorder>
        replayRecorder;              // replay of the match, empty for none
    bool watched;                    // spectator topic is on
    bool spectatorKeyframeRequested; // next tick sends a spectator keyframe
    bool rosterChanged;              // roster goes out with the next tick
    bool closed;                     // match ended and its replay is closed
};

} // namespace netcom::Room

#endif // NETCOM_ROOM_H
