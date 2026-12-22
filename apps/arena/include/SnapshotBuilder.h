#ifndef NETCOM_SNAPSHOT_BUILDER_H
#define NETCOM_SNAPSHOT_BUILDER_H

#include <cstddef>
#include <cstdint>
#include <vector>

#include "../include/ArenaDefinitions.h"
#include "../include/ArenaMessages.h"

namespace netcom::SnapshotBuilder {

/*
 * Snapshot of a channel for one tick: the message type and the body of its envelope.
 */
struct Snapshot
{
    uint16_t messageType = 0;  // keyframe or delta type of the channel
    uint64_t tick = 0;         // tick of the state
    bool keyframe = false;     // snapshot is a keyframe
    std::vector<uint8_t> body; // MessagePack body of the envelope
};

/*
 * Get the changes that lead from the base states to the states, both in rising id order.
 * A new entity carries every field, a gone entity only CHANGE_REMOVED, an unchanged one is left out.
 */
[[nodiscard]] std::vector<ArenaMessages::EntityChange> getEntityChanges(
    const std::vector<ArenaMessages::EntityState> &baseStates,
    const std::vector<ArenaMessages::EntityState> &entityStates);

/*
 * Apply changes to the base states and get the resulting states in rising id order.
 * Get false for a change of an unknown entity without CHANGE_KIND or a removal of an unknown entity.
 */
[[nodiscard]] bool applyEntityChanges(const std::vector<ArenaMessages::EntityState> &baseStates,
                                      const std::vector<ArenaMessages::EntityChange> &entityChanges,
                                      std::vector<ArenaMessages::EntityState> &entityStates);

class SnapshotBuilder final
{
public:
    /*
     * Keyframes and deltas of one channel: the room topic, one player session or the spectator topic.
     * A keyframe goes out on the first tick, every keyframe interval and after a NACK, a delta on the other ticks.
     * Every delta is against the latest keyframe, so a lost delta costs nothing and only a lost keyframe is NACKed.
     * A delta that the wire can not carry, with more changes than a room has entities or too many bytes, becomes a keyframe.
     * The spectator channel sends keyframes only, single-frame messages that a conflated socket may replace.
     * The bytes of every snapshot are counted for the bandwidth budget.
     */
    explicit SnapshotBuilder(ArenaDefinitions::ChannelType channelType, uint32_t keyframeInterval);
    ~SnapshotBuilder();

    // delete copy constructor and copy assignment operator
    SnapshotBuilder(const SnapshotBuilder &) = delete;
    SnapshotBuilder &operator=(const SnapshotBuilder &) = delete;

    // delete move constructor and move assignment operator
    SnapshotBuilder(SnapshotBuilder &&) = delete;
    SnapshotBuilder &operator=(SnapshotBuilder &&) = delete;

public:
    /*
     * Build the snapshot of the tick from the states in rising id order and the acknowledged input sequence.
     * Get false for a tick that is not above the last one and for states that the wire can not carry.
     */
    [[nodiscard]] bool getSnapshot(uint64_t tick,
                                   uint64_t acknowledgedSequence,
                                   const std::vector<ArenaMessages::EntityState> &entityStates,
                                   Snapshot &snapshot);

    /*
     * Make the next snapshot a keyframe, the answer to a NACK and to a join.
     */
    void requestKeyframe();

public:
    /*
     * Get the channel of the builder.
     */
    [[nodiscard]] ArenaDefinitions::ChannelType getChannelType() const;

    /*
     * Get the tick of the latest keyframe, zero before the first.
     */
    [[nodiscard]] uint64_t getKeyframeTick() const;

    /*
     * Get the number of keyframes built.
     */
    [[nodiscard]] uint64_t getKeyframeCount() const;

    /*
     * Get the number of deltas built.
     */
    [[nodiscard]] uint64_t getDeltaCount() const;

    /*
     * Get the number of body bytes built.
     */
    [[nodiscard]] uint64_t getByteCount() const;

private:
    const ArenaDefinitions::ChannelType channelType;        // channel of the snapshots
    const uint32_t keyframeInterval;                        // ticks from one keyframe to the next
    std::vector<ArenaMessages::EntityState> keyframeStates; // states of the latest keyframe
    uint64_t keyframeTick;                                  // tick of the latest keyframe
    uint64_t lastTick;                                      // tick of the latest snapshot
    bool keyframeRequested;                                 // next snapshot is a keyframe
    uint64_t keyframeCount;                                 // keyframes built
    uint64_t deltaCount;                                    // deltas built
    uint64_t byteCount;                                     // body bytes built
};

} // namespace netcom::SnapshotBuilder

#endif // NETCOM_SNAPSHOT_BUILDER_H
