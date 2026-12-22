#ifndef NETCOM_REPLAYER_H
#define NETCOM_REPLAYER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "../../../message/include/MessageJournal.h"
#include "../../../message/include/MessageStreamReader.h"
#include "../include/RecordingIndex.h"
#include "../include/ReplayHandler.h"

namespace netcom::Replayer {

class Replayer final
{
public:
    /*
     * Replay of a recording: the files of its index in their order, read in chunks through a stream reader.
     * The wall time of a record is measured from the first record and divided by the speed.
     * A record is handed to the handler when that time is due on the steady clock of the caller.
     * A speed of 0 replays as fast as the records can be read.
     * Corrupt bytes are skipped up to the next intact record and reported with their offset, the replay goes on.
     * A file of the index that cannot be opened is reported as skipped bytes at offset 0 and the next one is read.
     */
    explicit Replayer(const std::string &directory, ReplayHandler::ReplayHandler &replayHandler);
    ~Replayer() = default;

    // delete copy constructor and copy assignment operator
    Replayer(const Replayer &) = delete;
    Replayer &operator=(const Replayer &) = delete;

    // delete move constructor and move assignment operator
    Replayer(Replayer &&) = delete;
    Replayer &operator=(Replayer &&) = delete;

public:
    /*
     * Load the index of the directory and get whether it names at least one file.
     */
    [[nodiscard]] bool open();

    /*
     * Hand the records that are due at the current time to the handler.
     * The first call sets the start of the replay; get false when the recording ended.
     */
    [[nodiscard]] bool replay(std::chrono::milliseconds currentTime, uint32_t speed);

    /*
     * Get the number of records replayed.
     */
    [[nodiscard]] uint64_t getRecordCount() const;

    /*
     * Get the number of corrupt bytes skipped.
     */
    [[nodiscard]] uint64_t getSkippedByteCount() const;

    /*
     * Get the number of times that corrupt bytes were skipped.
     */
    [[nodiscard]] uint64_t getSkipCount() const;

    /*
     * Get the number of files of the recording.
     */
    [[nodiscard]] size_t getFileCount() const;

private:
    /*
     * Read the next record into the waiting record, opening the next file when one ends.
     * Get false when no record is left.
     */
    [[nodiscard]] bool readNextRecord();

    /*
     * Report the bytes that the reader skipped since the last report, they start at the consumed offset.
     */
    void reportSkippedBytes();

    /*
     * Open the file of the index at the file index and get false when it can not be opened.
     */
    [[nodiscard]] bool openFile();

private:
    ReplayHandler::ReplayHandler &replayHandler;           // reference for the replay handler
    RecordingIndex::RecordingIndex recordingIndex;         // index of the recording
    MessageStreamReader::MessageStreamReader streamReader; // records of the current file
    std::ifstream stream;                                  // current file
    size_t fileIndex;                                      // index of the current file
    uint64_t fileOffset;             // bytes of the current file fed to the reader
    uint64_t consumedOffset;         // bytes of the current file that records or skips used
    size_t reportedSkippedByteCount; // skipped bytes of the reader that were reported
    bool fileOpened;                 // current file is open
    bool streamEnded;                // reader got the end of the current file
    MessageJournal::JournalRecord waitingRecord; // next record to replay
    bool recordWaiting;                          // a record waits for its time
    bool started;                                // the first call set the start
    std::chrono::milliseconds startTime;         // steady time of the first call
    std::chrono::milliseconds firstWallTime;     // wall time of the first record
    uint64_t recordCount;                        // records replayed
    uint64_t skippedByteCount;                   // corrupt bytes skipped
    uint64_t skipCount;                          // skips of corrupt bytes
};

} // namespace netcom::Replayer

#endif // NETCOM_REPLAYER_H
