#ifndef NETCOM_BROKER_JOURNAL_H
#define NETCOM_BROKER_JOURNAL_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../../../core/include/Clock.h"
#include "../../../message/include/MessageJournal.h"
#include "../include/JobTable.h"
#include "../include/JobqDefinitions.h"

namespace netcom::BrokerJournal {

/*
 * Journal record type, the record type of every jobq record of the message journal.
 */
enum class JournalRecordType : uint16_t {
    UNKNOWN = 0,           // unknown journal record
    JOB_ACCEPTED = 1,      // client identity and the submit request of an accepted job
    JOB_DISPATCHED = 2,    // job went to a worker with its attempt
    JOB_REQUEUED = 3,      // job came back to its queue
    JOB_FINISHED = 4,      // job ended with its outcome and leaves the journal
    SNAPSHOT_STARTED = 5,  // compacted journal starts, its accepted jobs follow
    SNAPSHOT_FINISHED = 6, // compacted journal holds every unfinished job
};

/*
 * Journal record type to integer.
 */
uint16_t fromJournalRecordType(JournalRecordType journalRecordType);

/*
 * Integer to journal record type.
 */
JournalRecordType toJournalRecordType(uint16_t journalRecordType);

/*
 * Result of a journal replay.
 */
struct JournalReplay
{
    std::vector<JobTable::Job> unfinishedJobs; // jobs that were queued or running, all QUEUED again
    uint64_t recordCount = 0;                  // records that were read
    uint64_t finishedCount = 0;                // jobs that the journal saw finish
    size_t skippedByteCount = 0;               // bytes of corrupt records and a torn tail
    bool compactionRecovered = false; // compacted journal of an interrupted compaction was used
};

class BrokerJournal final
{
public:
    /*
     * Store and forward journal of the broker: an accepted job is in the file before its ACCEPTED goes out.
     * Records are flushed one by one or in batches, a batch at most the journal flush period long.
     * A flush survives a crash of the process, not a power cut, because std::ofstream does not sync.
     * The replay reads the file in chunks through the message stream reader and stops at a torn tail.
     * A compaction writes the unfinished jobs to the compacted file and renames it over the journal.
     */
    explicit BrokerJournal(const Clock::Clock &clock,
                           const std::string &path,
                           bool flushEveryRecord);
    ~BrokerJournal() = default;

    // delete copy constructor and copy assignment operator
    BrokerJournal(const BrokerJournal &) = delete;
    BrokerJournal &operator=(const BrokerJournal &) = delete;

    // delete move constructor and move assignment operator
    BrokerJournal(BrokerJournal &&) = delete;
    BrokerJournal &operator=(BrokerJournal &&) = delete;

public:
    /*
     * Replay the journal into the unfinished jobs and open it for appending.
     * A compacted file without its journal is the end of an interrupted compaction and is taken as the journal.
     * Every recovered job is QUEUED with its attempt count, its deadline back on the steady clock.
     */
    [[nodiscard]] bool open(JournalReplay &journalReplay);

    /*
     * Append the acceptance of a job with its client identity and the bytes of its submit request.
     */
    [[nodiscard]] bool appendAccepted(const std::string &clientName,
                                      const std::vector<uint8_t> &submitBytes);

    /*
     * Append the dispatch of a job to a worker.
     */
    [[nodiscard]] bool appendDispatched(const JobTable::JobKey &jobKey,
                                        uint32_t attempt,
                                        std::string_view workerName);

    /*
     * Append the return of a job to its queue.
     */
    [[nodiscard]] bool appendRequeued(const JobTable::JobKey &jobKey, uint32_t attempt);

    /*
     * Append the end of a job with its outcome.
     */
    [[nodiscard]] bool appendFinished(const JobTable::JobKey &jobKey,
                                      JobqDefinitions::JobqStatusType jobqStatusType);

    /*
     * Flush the records of the batch, the caller sends the ACCEPTED messages of the batch after it.
     */
    [[nodiscard]] bool flush();

    /*
     * Get whether the batch waited the journal flush period and must be flushed now.
     */
    [[nodiscard]] bool getFlushDue(std::chrono::milliseconds currentTime) const;

    /*
     * Write the unfinished jobs to the compacted file, rename it over the journal and append to it from then on.
     */
    [[nodiscard]] bool compact(const std::vector<JobTable::Job> &unfinishedJobs);

    /*
     * Flush and close the journal.
     */
    void close();

public:
    /*
     * Get whether the journal is open.
     */
    [[nodiscard]] bool getOpened() const;

    /*
     * Get whether the journal flushes after every record.
     */
    [[nodiscard]] bool getFlushEveryRecord() const;

    /*
     * Get the number of records that wait for a flush.
     */
    [[nodiscard]] size_t getUnflushedCount() const;

    /*
     * Get the number of records since the last compaction, a compaction is due at the compaction record count.
     */
    [[nodiscard]] uint64_t getRecordCount() const;

    /*
     * Get the path of the journal.
     */
    [[nodiscard]] std::string getPath() const;

    /*
     * Get the path of the compacted file.
     */
    [[nodiscard]] std::string getCompactionPath() const;

private:
    /*
     * Append a record with the wall time of the clock and flush it when every record is flushed.
     */
    [[nodiscard]] bool appendRecord(JournalRecordType journalRecordType,
                                    const std::vector<uint8_t> &payload);

    /*
     * Replay one file into the replay result.
     * The file is read in chunks, so only the unfinished jobs of a long journal are held in memory.
     */
    [[nodiscard]] bool replayFile(const std::string &filePath, JournalReplay &journalReplay);

    /*
     * Apply one intact record to the replayed jobs, false for a record whose content can not be trusted.
     */
    [[nodiscard]] bool applyRecord(const MessageJournal::JournalRecord &journalRecord,
                                   JournalReplay &journalReplay);

    /*
     * Finish or discard the compacted file that an interrupted compaction left behind.
     * A complete one without its journal becomes the journal, any other one is deleted.
     */
    [[nodiscard]] bool recoverCompaction(bool &compactionRecovered) const;

    /*
     * Write the unfinished jobs with their attempt counts as a snapshot to the compacted file and flush it.
     */
    [[nodiscard]] bool writeSnapshot(const std::vector<JobTable::Job> &unfinishedJobs) const;

    /*
     * Move the compacted file over the journal, where a rename does not replace a file the journal goes first.
     */
    [[nodiscard]] bool replaceJournal() const;

private:
    const Clock::Clock &clock;                      // reference for clock
    const std::string path;                         // path of the journal
    const bool flushEveryRecord;                    // flush after every record
    MessageJournal::MessageJournal messageJournal;  // journal file
    size_t unflushedCount;                          // records that wait for a flush
    std::chrono::milliseconds firstUnflushedTime;   // steady time of the oldest unflushed record
    uint64_t recordCount;                           // records since the last compaction attempt
    std::map<uint64_t, JobTable::Job> replayedJobs; // unfinished jobs of a replay by acceptance
    std::map<std::pair<std::string, uint64_t>, uint64_t>
        replayedAcceptances;   // acceptance of every unfinished job of a replay by its key
    uint64_t snapshotJobCount; // jobs of a snapshot that a replay has still to read
};

} // namespace netcom::BrokerJournal

#endif // NETCOM_BROKER_JOURNAL_H
