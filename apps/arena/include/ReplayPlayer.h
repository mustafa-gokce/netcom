#ifndef NETCOM_REPLAY_PLAYER_H
#define NETCOM_REPLAY_PLAYER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>

#include "../../../message/include/MessageJournal.h"
#include "../../../message/include/MessageStreamReader.h"
#include "../include/World.h"

namespace netcom::ReplayPlayer {

/*
 * Result of a replay.
 */
struct ReplayResult
{
    uint32_t roomId = 0;            // room of the match
    uint64_t seed = 0;              // seed of the match
    uint64_t tickCount = 0;         // ticks replayed
    uint64_t checksumCount = 0;     // recorded checksums compared
    uint64_t mismatchCount = 0;     // recorded checksums that the replay did not reach
    uint64_t firstMismatchTick = 0; // tick of the first mismatch, zero for none
    uint32_t finalChecksum = 0;     // checksum of the world after the last tick
    size_t skippedByteCount = 0;    // bytes of torn or damaged records that were skipped
    bool ended = false;             // file holds the end record, false for a match cut by a crash
};

/*
 * Get the result as one line of text, such as "replay: room 9 seed 2 ticks 600 checksums 30 mismatches 0".
 */
[[nodiscard]] std::string getReplayResultText(const ReplayResult &replayResult);

class ReplayPlayer final
{
public:
    /*
     * Player of a recorded match: it rebuilds the world from the seed and feeds it the recorded inputs (added in L103).
     * The file goes to the streaming reader in chunks while the ticks run, so a match of any length takes little memory.
     * A damaged record and a torn tail are skipped and counted, so a match cut by a crash replays up to the torn record.
     * The joins and leaves of a tick are applied before its inputs, the ticks of lost records run without inputs.
     * A record of an unknown type or of an arena version that this build does not know ends the replay with false.
     * A checksum mismatch is counted and the replay goes on, the first mismatch names the tick where the builds parted.
     */
    ReplayPlayer();
    ~ReplayPlayer();

    // delete copy constructor and copy assignment operator
    ReplayPlayer(const ReplayPlayer &) = delete;
    ReplayPlayer &operator=(const ReplayPlayer &) = delete;

    // delete move constructor and move assignment operator
    ReplayPlayer(ReplayPlayer &&) = delete;
    ReplayPlayer &operator=(ReplayPlayer &&) = delete;

public:
    /*
     * Open a replay file and read its header, get false for a file that can not be read or has no valid header.
     */
    [[nodiscard]] bool load(const std::string &path);

    /*
     * Replay the next tick, get false at the end of the records or on a malformed record.
     */
    [[nodiscard]] bool stepTick();

    /*
     * Replay every remaining tick and get the result, false for a malformed record.
     */
    [[nodiscard]] bool play(ReplayResult &playedResult);

public:
    /*
     * Get the world at the current tick, the view of netcom_arena_replay draws it.
     */
    [[nodiscard]] const World::World &getWorld() const;

    /*
     * Get the result so far.
     */
    [[nodiscard]] ReplayResult getReplayResult() const;

    /*
     * Get the tick period of the match.
     */
    [[nodiscard]] std::chrono::milliseconds getTickPeriod() const;

    /*
     * Get whether every record of the file is replayed.
     */
    [[nodiscard]] bool getEnded() const;

private:
    /*
     * Read the next intact record of the file ahead, get false when the file can not be read.
     * The chunks of the file go to the streaming reader until a record is whole or the file has ended.
     */
    [[nodiscard]] bool readNextRecord();

    /*
     * Apply the record that was read ahead and read the one after it, get false for a refused record.
     */
    [[nodiscard]] bool applyNextRecord(bool &tickRun);

    /*
     * Read the header record, rebuild the world from its seed and take the room and the tick period, get false for a bad header.
     */
    [[nodiscard]] bool readHeader(const MessageJournal::JournalRecord &journalRecord);

    /*
     * Apply one record after the header, get false for a malformed record, an unknown type or a record behind the end.
     * A join, a leave or inputs for a tick that the world has run already are refused too.
     * Set the tick run flag when the record ran a tick.
     */
    [[nodiscard]] bool applyRecord(const MessageJournal::JournalRecord &journalRecord,
                                   bool &tickRun);

    /*
     * Run ticks without inputs until the world reached the tick, the ticks of records that were lost.
     * Get false when the gap is longer than the longest accepted gap.
     */
    [[nodiscard]] bool catchUp(uint64_t tick);

    /*
     * Count a recorded fact that the replay did not reach and keep the tick of the first one.
     */
    void addMismatch(uint64_t tick);

private:
    std::ifstream file;                                           // replay file, read in chunks
    MessageStreamReader::MessageStreamReader messageStreamReader; // reader of the records of the file
    MessageJournal::JournalRecord nextRecord; // record read ahead, the next one to replay
    bool nextRecordHeld;                      // a record is read ahead
    bool fileEnded;                           // file is read up to its end
    World::World world;                       // replayed world, rebuilt from the seed on the load
    std::chrono::milliseconds tickPeriod;     // tick period of the match
    ReplayResult replayResult;                // result so far
    bool loaded;                              // file is loaded with a valid header
    bool failed;                              // replay met a record that it refuses
};

} // namespace netcom::ReplayPlayer

#endif // NETCOM_REPLAY_PLAYER_H
