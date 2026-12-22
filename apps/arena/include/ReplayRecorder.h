#ifndef NETCOM_REPLAY_RECORDER_H
#define NETCOM_REPLAY_RECORDER_H

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../../../message/include/MessageJournal.h"
#include "../include/ArenaDefinitions.h"
#include "../include/World.h"

namespace netcom::ReplayRecorder {

/*
 * Get the file name of the replay of a match, room-<room id>-<seed>.replay, so two matches never share a file.
 */
[[nodiscard]] std::string getReplayFileName(uint32_t roomId, uint64_t seed);

class ReplayRecorder final
{
public:
    /*
     * Recorder of one match into a MessageJournal (added in L103).
     * The records are the header, every join and leave, the inputs of every tick and the checksum of every keyframe tick.
     * The world is deterministic, so the inputs are enough to rebuild every state, the checksums prove it.
     * A file that exists is refused, a journal would append a second match to the first.
     * A failed write closes the recorder with a warning, the room goes on without its replay.
     */
    explicit ReplayRecorder(const std::string &path);
    ~ReplayRecorder();

    // delete copy constructor and copy assignment operator
    ReplayRecorder(const ReplayRecorder &) = delete;
    ReplayRecorder &operator=(const ReplayRecorder &) = delete;

    // delete move constructor and move assignment operator
    ReplayRecorder(ReplayRecorder &&) = delete;
    ReplayRecorder &operator=(ReplayRecorder &&) = delete;

public:
    /*
     * Create the file and write the header: room id, seed, arena version and tick period.
     * Get false for a file that exists or can not be created.
     */
    [[nodiscard]] bool open(uint32_t roomId,
                            uint64_t seed,
                            std::chrono::milliseconds tickPeriod,
                            std::chrono::milliseconds wallTime);

    /*
     * Record a player that joined before the inputs of the tick.
     */
    [[nodiscard]] bool addPlayerJoined(uint64_t tick,
                                       uint16_t entityId,
                                       const std::string &name,
                                       std::chrono::milliseconds wallTime);

    /*
     * Record a player that left before the inputs of the tick.
     */
    [[nodiscard]] bool addPlayerLeft(uint64_t tick,
                                     uint16_t entityId,
                                     std::chrono::milliseconds wallTime);

    /*
     * Record the inputs that the world got in the tick, a tick without inputs is recorded too.
     */
    [[nodiscard]] bool addTickInputs(uint64_t tick,
                                     const std::vector<World::PlayerInput> &playerInputs,
                                     std::chrono::milliseconds wallTime);

    /*
     * Record the world checksum after the tick.
     */
    [[nodiscard]] bool addChecksum(uint64_t tick,
                                   uint32_t checksum,
                                   std::chrono::milliseconds wallTime);

    /*
     * Write the end record with the last tick and close the file.
     */
    [[nodiscard]] bool close(uint64_t tick, std::chrono::milliseconds wallTime);

public:
    /*
     * Get whether the recorder writes.
     */
    [[nodiscard]] bool getOpened() const;

    /*
     * Get the path of the file.
     */
    [[nodiscard]] std::string getPath() const;

    /*
     * Get the number of records written.
     */
    [[nodiscard]] uint64_t getRecordCount() const;

private:
    /*
     * Append a record and close the recorder after a failed write.
     */
    [[nodiscard]] bool append(ArenaDefinitions::ReplayRecordType replayRecordType,
                              std::chrono::milliseconds wallTime,
                              const std::vector<uint8_t> &payload);

private:
    const std::string path;                                  // path of the replay file
    std::unique_ptr<MessageJournal::MessageJournal> journal; // journal of the match, empty when closed
    uint64_t recordCount;                                    // records written
};

} // namespace netcom::ReplayRecorder

#endif // NETCOM_REPLAY_RECORDER_H
