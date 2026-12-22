#include "../include/BrokerJournal.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/MessageReader.h"
#include "../../../message/include/MessageStreamReader.h"
#include "../../../message/include/MessageWriter.h"
#include "../include/JobqMessages.h"
#include "../include/JobqSettings.h"

namespace netcom::BrokerJournal {

namespace {

/*
 * Get the number of fields of the payload of a record type, zero for an unknown record type.
 */
[[nodiscard]] size_t getFieldCount(const JournalRecordType journalRecordType)
{
    // the payloads of the protocol
    static constexpr size_t acceptedFieldCount = 2;
    static constexpr size_t dispatchedFieldCount = 4;
    static constexpr size_t requeuedFieldCount = 3;
    static constexpr size_t finishedFieldCount = 3;
    static constexpr size_t snapshotFieldCount = 1;
    switch (journalRecordType) {
    case JournalRecordType::JOB_ACCEPTED: {
        return acceptedFieldCount;
    }
    case JournalRecordType::JOB_DISPATCHED: {
        return dispatchedFieldCount;
    }
    case JournalRecordType::JOB_REQUEUED: {
        return requeuedFieldCount;
    }
    case JournalRecordType::JOB_FINISHED: {
        return finishedFieldCount;
    }
    case JournalRecordType::SNAPSHOT_STARTED:
    case JournalRecordType::SNAPSHOT_FINISHED: {
        return snapshotFieldCount;
    }
    case JournalRecordType::UNKNOWN:
    default: {
        return 0;
    }
    }
}

/*
 * Get the number of records of a snapshot with its jobs.
 */
[[nodiscard]] uint64_t getSnapshotRecordCount(const uint64_t jobCount)
{
    // a marker starts the snapshot and one ends it
    static constexpr uint64_t markerCount = 2;
    return jobCount + markerCount;
}

/*
 * Get whether a name of a client or a worker is one that a replay reads back.
 */
[[nodiscard]] bool getPeerNameValid(const std::string_view name)
{
    // a client identity or a worker name is never empty and has at most the peer name size
    return !name.empty() && name.size() <= JobqSettings::MAXIMUM_PEER_NAME_SIZE;
}

/*
 * Get the bytes of the payload of an accepted job: the client identity and the bytes of its request.
 * Get empty bytes when the two do not fit in a record.
 */
[[nodiscard]] std::vector<uint8_t> getAcceptedPayload(const std::string &clientName,
                                                      const std::vector<uint8_t> &requestBytes)
{
    // write the fields in order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(getFieldCount(JournalRecordType::JOB_ACCEPTED)));
    messageWriter.writeString(clientName);
    messageWriter.writeBinary(requestBytes.data(), requestBytes.size());

    // the fields must be within the limits
    if (!messageWriter.getValid()) {
        return std::vector<uint8_t>();
    }
    return messageWriter.getBytes();
}

/*
 * Get the bytes of the payload of a record that names a job with its attempt or its outcome.
 * A dispatch names its worker too.
 * Get empty bytes for a name that a replay would refuse.
 */
[[nodiscard]] std::vector<uint8_t> getJobPayload(const JournalRecordType journalRecordType,
                                                 const JobTable::JobKey &jobKey,
                                                 const uint64_t number,
                                                 const std::string_view workerName)
{
    // names must be ones that a replay reads back
    const bool dispatched = journalRecordType == JournalRecordType::JOB_DISPATCHED;
    if (!getPeerNameValid(jobKey.clientName) || (dispatched && !getPeerNameValid(workerName))) {
        return std::vector<uint8_t>();
    }

    // the job, its attempt or outcome, and the worker of a dispatch
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(getFieldCount(journalRecordType)));
    messageWriter.writeString(jobKey.clientName);
    messageWriter.writeUint(jobKey.jobId);
    messageWriter.writeUint(number);
    if (dispatched) {
        messageWriter.writeString(workerName);
    }

    // the fields must be within the limits
    if (!messageWriter.getValid()) {
        return std::vector<uint8_t>();
    }
    return messageWriter.getBytes();
}

/*
 * Get the bytes of the payload of a snapshot marker with the number of jobs of the snapshot.
 */
[[nodiscard]] std::vector<uint8_t> getSnapshotPayload(const uint64_t jobCount)
{
    // one field
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(
        static_cast<uint32_t>(getFieldCount(JournalRecordType::SNAPSHOT_STARTED)));
    messageWriter.writeUint(jobCount);
    return messageWriter.getBytes();
}

/*
 * Get whether a file can be opened for reading.
 */
[[nodiscard]] bool getFileExists(const std::string &path)
{
    // the file must open as binary
    const std::ifstream file(path, std::ios::in | std::ios::binary);
    return file.is_open();
}

/*
 * Get the deadline of a job on the steady clock from its deadline on the wall clock, zero for none.
 */
[[nodiscard]] std::chrono::milliseconds getSteadyDeadline(
    const Clock::Clock &clock, const std::chrono::milliseconds wallDeadline)
{
    // a job without a deadline stays without one
    if (wallDeadline == std::chrono::milliseconds::zero()) {
        return std::chrono::milliseconds::zero();
    }

    // the time that is left, cut to a century either way so that no sum overflows
    static constexpr std::chrono::milliseconds century = std::chrono::hours(100 * 365 * 24);
    const std::chrono::milliseconds wallTime = clock.getWallTime();
    std::chrono::milliseconds remainingTime = century;
    if (wallDeadline < wallTime - century) {
        remainingTime = -century;
    } else if (wallDeadline < wallTime + century) {
        remainingTime = wallDeadline - wallTime;
    }

    // zero would mean no deadline, a deadline that passed stays in the past
    const std::chrono::milliseconds steadyDeadline = clock.getTime() + remainingTime;
    if (steadyDeadline == std::chrono::milliseconds::zero()) {
        return std::chrono::milliseconds(1);
    }
    return steadyDeadline;
}

/*
 * Read the job of an accepted record from the client identity and the bytes of its request.
 * A record of a snapshot holds a job message whose attempt key is the attempt count.
 * A live record holds the submit request of the client, whose attempt key is never trusted.
 */
[[nodiscard]] bool readAcceptedJob(const Clock::Clock &clock,
                                   const std::string &clientName,
                                   const std::vector<uint8_t> &requestBytes,
                                   const bool snapshotRecord,
                                   JobTable::Job &job)
{
    // the request must pass the reader of its message with its limits
    JobTable::Job readJob;
    readJob.clientName = clientName;
    if (snapshotRecord) {
        const JobqMessages::JobMessage jobMessage(requestBytes.data(), requestBytes.size());
        if (!jobMessage.getValid()) {
            return false;
        }
        readJob.jobId = jobMessage.getJobId();
        readJob.jobHeader = jobMessage.getJobHeader();
        readJob.payload = jobMessage.getPayload();
        readJob.attemptCount = jobMessage.getJobHeader().attempt;
    } else {
        const JobqMessages::SubmitRequest submitRequest(requestBytes.data(), requestBytes.size());
        if (!submitRequest.getValid()) {
            return false;
        }
        readJob.jobId = submitRequest.getJobId();
        readJob.jobHeader = submitRequest.getJobHeader();
        readJob.payload = submitRequest.getPayload();
        readJob.attemptCount = 0;
    }

    // the job waits in its queue again, its deadline on the steady clock of this run
    readJob.jobStateType = JobqDefinitions::JobStateType::QUEUED;
    readJob.acceptedTime = clock.getTime();
    readJob.deadlineTime = getSteadyDeadline(clock, readJob.jobHeader.deadline);
    job = readJob;

    // job read successfully
    return true;
}

/*
 * Read the number of jobs of a snapshot marker of the given type.
 */
[[nodiscard]] bool readSnapshotCount(const MessageJournal::JournalRecord &journalRecord,
                                     const JournalRecordType journalRecordType,
                                     uint64_t &jobCount)
{
    // record must be the marker with its one field
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    return toJournalRecordType(journalRecord.recordType) == journalRecordType
           && messageReader.open(journalRecord.payload.data(), journalRecord.payload.size())
                  == Definitions::MessageStatusType::DECODED
           && MessageReader::readArray(messageReader.getObject(),
                                       getFieldCount(journalRecordType),
                                       elements)
           && MessageReader::readUint64(elements[0], jobCount);
}

/*
 * Get whether a compacted file is complete: intact, a start marker, the accepted jobs that it names, an end marker.
 * The file holds only unfinished jobs, so it is read at once.
 */
[[nodiscard]] bool getSnapshotComplete(const std::string &compactionPath)
{
    // every record must be intact and the two markers must be there
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    const bool read = MessageJournal::readJournalRecords(compactionPath,
                                                         journalRecords,
                                                         skippedByteCount);
    if (!read || skippedByteCount != 0
        || journalRecords.size() < static_cast<size_t>(getSnapshotRecordCount(0))) {
        return false;
    }

    // the markers name the same number of jobs, and as many records lie between them
    uint64_t startedCount = 0;
    uint64_t finishedCount = 0;
    const bool markersRead = readSnapshotCount(journalRecords.front(),
                                               JournalRecordType::SNAPSHOT_STARTED,
                                               startedCount)
                             && readSnapshotCount(journalRecords.back(),
                                                  JournalRecordType::SNAPSHOT_FINISHED,
                                                  finishedCount);
    if (!markersRead || startedCount != finishedCount
        || getSnapshotRecordCount(startedCount) != static_cast<uint64_t>(journalRecords.size())) {
        return false;
    }

    // every record between the markers is an accepted job
    return std::all_of(journalRecords.cbegin() + 1,
                       journalRecords.cend() - 1,
                       [](const MessageJournal::JournalRecord &journalRecord) {
                           return toJournalRecordType(journalRecord.recordType)
                                  == JournalRecordType::JOB_ACCEPTED;
                       });
}

/*
 * Read the key of the job that a record names from its first two fields.
 */
[[nodiscard]] bool readJobKey(const std::vector<msgpack::object> &elements, JobTable::JobKey &jobKey)
{
    // the client identity is a name of a peer, the job id a number
    return MessageReader::readString(elements[0],
                                     JobqSettings::MAXIMUM_PEER_NAME_SIZE,
                                     jobKey.clientName)
           && !jobKey.clientName.empty() && MessageReader::readUint64(elements[1], jobKey.jobId);
}

} // namespace

uint16_t fromJournalRecordType(const JournalRecordType journalRecordType)
{
    return static_cast<uint16_t>(journalRecordType);
}

JournalRecordType toJournalRecordType(const uint16_t journalRecordType)
{
    switch (static_cast<JournalRecordType>(journalRecordType)) {
    case JournalRecordType::JOB_ACCEPTED: {
        return JournalRecordType::JOB_ACCEPTED;
    }
    case JournalRecordType::JOB_DISPATCHED: {
        return JournalRecordType::JOB_DISPATCHED;
    }
    case JournalRecordType::JOB_REQUEUED: {
        return JournalRecordType::JOB_REQUEUED;
    }
    case JournalRecordType::JOB_FINISHED: {
        return JournalRecordType::JOB_FINISHED;
    }
    case JournalRecordType::SNAPSHOT_STARTED: {
        return JournalRecordType::SNAPSHOT_STARTED;
    }
    case JournalRecordType::SNAPSHOT_FINISHED: {
        return JournalRecordType::SNAPSHOT_FINISHED;
    }
    case JournalRecordType::UNKNOWN:
    default: {
        return JournalRecordType::UNKNOWN;
    }
    }
}

BrokerJournal::BrokerJournal(const Clock::Clock &clock,
                             const std::string &path,
                             const bool flushEveryRecord)
    : clock(clock)
    , path(path)
    , flushEveryRecord(flushEveryRecord)
    , messageJournal(path, flushEveryRecord)
    , unflushedCount(0)
    , firstUnflushedTime(std::chrono::milliseconds::zero())
    , recordCount(0)
    , replayedJobs()
    , replayedAcceptances()
    , snapshotJobCount(0)
{}

bool BrokerJournal::open(JournalReplay &journalReplay)
{
    // start with an empty result and a closed file
    journalReplay = JournalReplay();
    this->close();
    this->recordCount = 0;

    // a broker without a journal has nothing to replay and writes nothing
    if (this->path.empty()) {
        return true;
    }

    // the end of an interrupted compaction comes first
    bool compactionRecovered = false;
    if (!this->recoverCompaction(compactionRecovered)) {
        return false;
    }
    journalReplay.compactionRecovered = compactionRecovered;

    // replay the journal, a journal that does not exist yet starts empty
    if (getFileExists(this->path) && !this->replayFile(this->path, journalReplay)) {
        return false;
    }
    this->recordCount = journalReplay.recordCount;

    // new records must not follow damaged bytes, so a damaged journal is written again from its jobs
    if (journalReplay.skippedByteCount > 0) {
        // warn the user
        const std::string warningMessage = "BrokerJournal skipped "
                                           + std::to_string(journalReplay.skippedByteCount)
                                           + " damaged bytes of " + this->path
                                           + " and writes it again";
        Utils::logWarning(warningMessage);

        // the snapshot of the replayed jobs takes the place of the journal
        if (!this->writeSnapshot(journalReplay.unfinishedJobs) || !this->replaceJournal()) {
            return false;
        }
        this->recordCount = getSnapshotRecordCount(journalReplay.unfinishedJobs.size());
    }

    // records are appended from here on
    if (!this->messageJournal.open()) {
        Utils::logWarning("BrokerJournal can not open " + this->path + " for appending");
        return false;
    }

    // notify the user
    const std::string debugMessage = "BrokerJournal replayed "
                                     + std::to_string(journalReplay.recordCount) + " records of "
                                     + this->path + ": "
                                     + std::to_string(journalReplay.unfinishedJobs.size())
                                     + " unfinished jobs, "
                                     + std::to_string(journalReplay.finishedCount)
                                     + " finished jobs, "
                                     + std::to_string(journalReplay.skippedByteCount)
                                     + " skipped bytes";
    Utils::logDebug(debugMessage);

    // journal opened successfully
    return true;
}

bool BrokerJournal::appendAccepted(const std::string &clientName,
                                   const std::vector<uint8_t> &submitBytes)
{
    // a broker without a journal accepts every record and writes none
    if (this->path.empty()) {
        return true;
    }

    // client identity must be one that a replay reads back
    if (!getPeerNameValid(clientName)) {
        Utils::logWarning("BrokerJournal refuses a job of a client name with "
                          + std::to_string(clientName.size()) + " bytes");
        return false;
    }

    // request must be one that a replay reads back
    const JobqMessages::SubmitRequest submitRequest(submitBytes.data(), submitBytes.size());
    if (!submitRequest.getValid()) {
        Utils::logWarning("BrokerJournal refuses a job of " + clientName
                          + " whose request can not be read");
        return false;
    }

    /*
     * A request whose header holds keys that this broker does not know may not fit beside the identity.
     * It is written again with the known keys, which always fit, because the job header reserve size leaves room.
     */
    std::vector<uint8_t> payload = getAcceptedPayload(clientName, submitBytes);
    if (payload.empty()) {
        const JobqMessages::SubmitRequest knownRequest(submitRequest.getJobId(),
                                                       submitRequest.getJobHeader(),
                                                       submitRequest.getPayload(),
                                                       submitRequest.getClientName());
        if (knownRequest.getValid()) {
            payload = getAcceptedPayload(clientName, knownRequest.getBytes());
        }
    }
    return this->appendRecord(JournalRecordType::JOB_ACCEPTED, payload);
}

bool BrokerJournal::appendDispatched(const JobTable::JobKey &jobKey,
                                     const uint32_t attempt,
                                     const std::string_view workerName)
{
    // write the job, its attempt and its worker
    return this->appendRecord(JournalRecordType::JOB_DISPATCHED,
                              getJobPayload(JournalRecordType::JOB_DISPATCHED,
                                            jobKey,
                                            attempt,
                                            workerName));
}

bool BrokerJournal::appendRequeued(const JobTable::JobKey &jobKey, const uint32_t attempt)
{
    // write the job and its attempt
    return this->appendRecord(JournalRecordType::JOB_REQUEUED,
                              getJobPayload(JournalRecordType::JOB_REQUEUED,
                                            jobKey,
                                            attempt,
                                            std::string_view()));
}

bool BrokerJournal::appendFinished(const JobTable::JobKey &jobKey,
                                   const JobqDefinitions::JobqStatusType jobqStatusType)
{
    // write the job and its outcome
    return this->appendRecord(JournalRecordType::JOB_FINISHED,
                              getJobPayload(JournalRecordType::JOB_FINISHED,
                                            jobKey,
                                            JobqDefinitions::fromJobqStatusType(jobqStatusType),
                                            std::string_view()));
}

bool BrokerJournal::flush()
{
    // a broker without a journal has nothing to flush
    if (this->path.empty()) {
        return true;
    }

    // the records go to the system
    if (!this->messageJournal.flush()) {
        Utils::logWarning("BrokerJournal can not flush " + this->path);
        return false;
    }
    this->unflushedCount = 0;
    this->firstUnflushedTime = std::chrono::milliseconds::zero();

    // journal flushed successfully
    return true;
}

bool BrokerJournal::getFlushDue(const std::chrono::milliseconds currentTime) const
{
    // records that are flushed one by one never wait, a batch waits at most the flush period
    return !this->flushEveryRecord && this->unflushedCount > 0
           && currentTime - this->firstUnflushedTime >= JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC;
}

bool BrokerJournal::compact(const std::vector<JobTable::Job> &unfinishedJobs)
{
    // a broker without a journal has nothing to compact
    if (this->path.empty()) {
        return true;
    }

    // journal must be open
    if (!this->messageJournal.getOpened()) {
        Utils::logWarning("BrokerJournal can not compact " + this->path + ", it is not open");
        return false;
    }

    /*
     * The records are flushed and the snapshot is complete before the journal is touched.
     * The caller compacts at the compaction record count, so a failure starts the count again.
     * A lasting failure is retried once per compaction record count and reported every time.
     */
    if (!this->flush() || !this->writeSnapshot(unfinishedJobs)) {
        this->recordCount = 0;
        return false;
    }

    // the file moves over the journal while no stream holds the journal
    this->messageJournal.close();
    if (!this->replaceJournal()) {
        this->recordCount = 0;

        // a journal that is gone must not be created empty, the next start takes the complete compacted file
        if (!getFileExists(this->path)) {
            Utils::logWarning("BrokerJournal stops appending, " + this->getCompactionPath()
                              + " takes the place of " + this->path + " at the next start");
            return false;
        }

        // the old journal is whole, its records go on and the compacted file is not needed
        if (std::remove(this->getCompactionPath().c_str()) != 0) {
            Utils::logWarning("BrokerJournal can not delete " + this->getCompactionPath());
        }
        if (!this->messageJournal.open()) {
            Utils::logWarning("BrokerJournal can not open " + this->path + " again");
        }
        return false;
    }

    // the journal goes on after its snapshot
    if (!this->messageJournal.open()) {
        Utils::logWarning("BrokerJournal can not open " + this->path + " after its compaction");
        return false;
    }
    this->recordCount = getSnapshotRecordCount(unfinishedJobs.size());

    // journal compacted successfully
    return true;
}

void BrokerJournal::close()
{
    // flush and close the file
    this->messageJournal.close();
    this->unflushedCount = 0;
    this->firstUnflushedTime = std::chrono::milliseconds::zero();
}

bool BrokerJournal::getOpened() const
{
    // expose whether the file is open
    return this->messageJournal.getOpened();
}

bool BrokerJournal::getFlushEveryRecord() const
{
    // expose the mode
    return this->flushEveryRecord;
}

size_t BrokerJournal::getUnflushedCount() const
{
    // expose the count
    return this->unflushedCount;
}

uint64_t BrokerJournal::getRecordCount() const
{
    // expose the count
    return this->recordCount;
}

std::string BrokerJournal::getPath() const
{
    // expose the path
    return this->path;
}

std::string BrokerJournal::getCompactionPath() const
{
    // a broker without a journal has no compacted file
    if (this->path.empty()) {
        return std::string();
    }

    // the suffix follows the path
    return this->path + std::string(JobqSettings::JOURNAL_COMPACTION_SUFFIX);
}

bool BrokerJournal::appendRecord(const JournalRecordType journalRecordType,
                                 const std::vector<uint8_t> &payload)
{
    // a broker without a journal accepts every record and writes none
    if (this->path.empty()) {
        return true;
    }

    // the fields must have fitted in the payload
    if (payload.empty()) {
        Utils::logWarning("BrokerJournal can not write a record of the type "
                          + std::to_string(fromJournalRecordType(journalRecordType))
                          + " that a replay would refuse");
        return false;
    }

    // the record carries the wall time of the clock, in record mode it is flushed before the call returns
    if (!this->messageJournal.append(fromJournalRecordType(journalRecordType),
                                     this->clock.getWallTime(),
                                     payload)) {
        Utils::logWarning("BrokerJournal can not append to " + this->path);
        return false;
    }
    ++this->recordCount;

    // a batch waits for its flush, its first record starts the flush period
    if (!this->flushEveryRecord) {
        if (this->unflushedCount == 0) {
            this->firstUnflushedTime = this->clock.getTime();
        }
        ++this->unflushedCount;
    }

    // record appended successfully
    return true;
}

bool BrokerJournal::replayFile(const std::string &filePath, JournalReplay &journalReplay)
{
    // file must be opened as binary, the text mode of Windows changes bytes
    std::ifstream file(filePath, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        Utils::logWarning("BrokerJournal can not read " + filePath);
        return false;
    }

    // the replay starts without jobs
    this->replayedJobs.clear();
    this->replayedAcceptances.clear();
    this->snapshotJobCount = 0;

    // hand the file to the stream reader in chunks and apply the intact records after every chunk
    static constexpr size_t chunkSize = 4096;
    std::array<char, chunkSize> chunk = {};
    MessageStreamReader::MessageStreamReader messageStreamReader;
    MessageJournal::JournalRecord journalRecord;
    bool fileContinues = true;
    while (fileContinues) {
        // a short chunk ends the file, the end lets the reader skip a torn tail and find the records behind it
        file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        messageStreamReader.feed(reinterpret_cast<const uint8_t *>(chunk.data()),
                                 static_cast<size_t>(file.gcount()));
        fileContinues = file.good();
        if (!fileContinues) {
            messageStreamReader.endStream();
        }

        // apply every record that is ready, an intact record whose content is refused counts as skipped
        Definitions::MessageStatusType messageStatusType = messageStreamReader.next(journalRecord);
        while (messageStatusType == Definitions::MessageStatusType::DECODED) {
            ++journalReplay.recordCount;
            if (!this->applyRecord(journalRecord, journalReplay)) {
                journalReplay.skippedByteCount
                    += MessageJournal::getJournalRecordBytes(journalRecord).size();
            }
            messageStatusType = messageStreamReader.next(journalRecord);
        }

        // memory must be available for every record
        if (messageStatusType == Definitions::MessageStatusType::OUT_OF_MEMORY) {
            Utils::logWarning("BrokerJournal has no memory for a record of " + filePath);
            return false;
        }
    }

    // file must be read up to its end
    if (file.bad()) {
        Utils::logWarning("BrokerJournal can not read " + filePath + " to its end");
        return false;
    }
    journalReplay.skippedByteCount += messageStreamReader.getSkippedByteCount();

    // the jobs that did not finish wait in the order of their acceptance
    std::transform(this->replayedJobs.cbegin(),
                   this->replayedJobs.cend(),
                   std::back_inserter(journalReplay.unfinishedJobs),
                   [](const std::pair<const uint64_t, JobTable::Job> &entry) {
                       return entry.second;
                   });
    this->replayedJobs.clear();
    this->replayedAcceptances.clear();

    // file replayed successfully
    return true;
}

bool BrokerJournal::applyRecord(const MessageJournal::JournalRecord &journalRecord,
                                JournalReplay &journalReplay)
{
    // payload must be an array with the fields of a known record type
    const JournalRecordType journalRecordType = toJournalRecordType(journalRecord.recordType);
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    const bool fieldsRead = journalRecordType != JournalRecordType::UNKNOWN
                            && messageReader.open(journalRecord.payload.data(),
                                                  journalRecord.payload.size())
                                   == Definitions::MessageStatusType::DECODED
                            && MessageReader::readArray(messageReader.getObject(),
                                                        getFieldCount(journalRecordType),
                                                        elements);
    if (!fieldsRead) {
        return false;
    }

    // a snapshot names the number of its jobs, its end makes the accepted jobs live ones again
    if (journalRecordType == JournalRecordType::SNAPSHOT_STARTED
        || journalRecordType == JournalRecordType::SNAPSHOT_FINISHED) {
        uint64_t jobCount = 0;
        if (!MessageReader::readUint64(elements[0], jobCount)) {
            return false;
        }
        this->snapshotJobCount = journalRecordType == JournalRecordType::SNAPSHOT_STARTED ? jobCount
                                                                                          : 0;
        return true;
    }

    // an accepted job of a snapshot carries its attempt count, a live one starts without attempts
    if (journalRecordType == JournalRecordType::JOB_ACCEPTED) {
        const bool snapshotRecord = this->snapshotJobCount > 0;
        if (snapshotRecord) {
            --this->snapshotJobCount;
        }
        std::string clientName;
        std::vector<uint8_t> requestBytes;
        JobTable::Job job;
        const bool jobRead
            = MessageReader::readString(elements[0],
                                        JobqSettings::MAXIMUM_PEER_NAME_SIZE,
                                        clientName)
              && !clientName.empty()
              && MessageReader::readBinary(elements[1], Settings::MaximumBinarySize, requestBytes)
              && readAcceptedJob(this->clock, clientName, requestBytes, snapshotRecord, job);
        if (!jobRead) {
            return false;
        }

        // a second acceptance of a job that is still open keeps the first one
        const std::pair<std::string, uint64_t> jobKey = std::make_pair(job.clientName, job.jobId);
        if (this->replayedAcceptances.find(jobKey) != this->replayedAcceptances.cend()) {
            return true;
        }

        // the job follows every job that was accepted before it and is still open
        const uint64_t acceptance = this->replayedJobs.empty()
                                        ? 0
                                        : this->replayedJobs.crbegin()->first + 1;
        this->replayedAcceptances.emplace(jobKey, acceptance);
        this->replayedJobs.emplace(acceptance, job);
        return true;
    }

    // every other record names a job and carries its attempt or its outcome
    JobTable::JobKey jobKey;
    uint32_t attempt = 0;
    std::string workerName;
    bool numberRead = false;
    if (journalRecordType == JournalRecordType::JOB_FINISHED) {
        uint8_t status = 0;
        numberRead = MessageReader::readUint8(elements[2], status);
    } else {
        numberRead = MessageReader::readUint32(elements[2], attempt);
    }
    const bool workerRead = journalRecordType != JournalRecordType::JOB_DISPATCHED
                            || MessageReader::readString(elements[3],
                                                         JobqSettings::MAXIMUM_PEER_NAME_SIZE,
                                                         workerName);
    if (!readJobKey(elements, jobKey) || !numberRead || !workerRead) {
        return false;
    }

    // a job that the replay does not hold finished before or came before a snapshot, it needs nothing
    const std::map<std::pair<std::string, uint64_t>, uint64_t>::iterator acceptanceIterator
        = this->replayedAcceptances.find(std::make_pair(jobKey.clientName, jobKey.jobId));
    if (acceptanceIterator == this->replayedAcceptances.end()) {
        return true;
    }

    // a finished job leaves the replay
    if (journalRecordType == JournalRecordType::JOB_FINISHED) {
        this->replayedJobs.erase(acceptanceIterator->second);
        this->replayedAcceptances.erase(acceptanceIterator);
        ++journalReplay.finishedCount;
        return true;
    }

    // a dispatch or a requeue never lowers the attempt count, so a poison job stays counted
    JobTable::Job &job = this->replayedJobs.at(acceptanceIterator->second);
    job.attemptCount = std::max(job.attemptCount, attempt);
    return true;
}

bool BrokerJournal::recoverCompaction(bool &compactionRecovered) const
{
    // nothing is left behind when there is no compacted file
    compactionRecovered = false;
    const std::string compactionPath = this->getCompactionPath();
    if (!getFileExists(compactionPath)) {
        return true;
    }

    // a complete one without a journal is the end of a compaction whose journal went before the rename
    if (getSnapshotComplete(compactionPath) && !getFileExists(this->path)) {
        if (!this->replaceJournal()) {
            return false;
        }
        compactionRecovered = true;

        // warn the user
        Utils::logWarning("BrokerJournal finished the interrupted compaction of " + this->path);
        return true;
    }

    /*
     * An incomplete one is a compaction that did not end, a complete one beside the journal did not rename.
     * The journal is whole in both cases, because the rename is the last step of a compaction.
     */
    if (std::remove(compactionPath.c_str()) != 0) {
        Utils::logWarning("BrokerJournal can not delete " + compactionPath);
        return false;
    }

    // warn the user
    Utils::logWarning("BrokerJournal deleted " + compactionPath
                      + " of a compaction that did not finish");
    return true;
}

bool BrokerJournal::writeSnapshot(const std::vector<JobTable::Job> &unfinishedJobs) const
{
    // a compacted file of an earlier run must not be extended
    const std::string compactionPath = this->getCompactionPath();
    if (getFileExists(compactionPath) && std::remove(compactionPath.c_str()) != 0) {
        Utils::logWarning("BrokerJournal can not delete " + compactionPath);
        return false;
    }

    // the snapshot is flushed once, at its end
    MessageJournal::MessageJournal snapshotJournal(compactionPath, false);
    if (!snapshotJournal.open()) {
        Utils::logWarning("BrokerJournal can not create " + compactionPath);
        return false;
    }
    const std::chrono::milliseconds wallTime = this->clock.getWallTime();
    const uint64_t jobCount = unfinishedJobs.size();
    bool written = snapshotJournal.append(fromJournalRecordType(JournalRecordType::SNAPSHOT_STARTED),
                                          wallTime,
                                          getSnapshotPayload(jobCount));

    // every job goes with its attempt count in the attempt key of its header
    written = written
              && std::all_of(unfinishedJobs.cbegin(),
                             unfinishedJobs.cend(),
                             [this, &snapshotJournal, wallTime](const JobTable::Job &job) {
                                 // a record that a replay would refuse must not be written, it would lose the job
                                 JobqMessages::JobHeader jobHeader = job.jobHeader;
                                 jobHeader.attempt = job.attemptCount;
                                 const JobqMessages::JobMessage jobMessage(job.jobId,
                                                                           jobHeader,
                                                                           job.payload);
                                 const std::vector<uint8_t> payload
                                     = getAcceptedPayload(job.clientName, jobMessage.getBytes());
                                 JobTable::Job readJob;
                                 const bool readable = jobMessage.getValid()
                                                       && getPeerNameValid(job.clientName)
                                                       && !payload.empty()
                                                       && readAcceptedJob(this->clock,
                                                                          job.clientName,
                                                                          jobMessage.getBytes(),
                                                                          true,
                                                                          readJob);
                                 if (!readable) {
                                     Utils::logWarning("BrokerJournal can not write the job "
                                                       + std::to_string(job.jobId) + " of "
                                                       + job.clientName + " to a snapshot");
                                     return false;
                                 }
                                 return snapshotJournal.append(fromJournalRecordType(
                                                                   JournalRecordType::JOB_ACCEPTED),
                                                               wallTime,
                                                               payload);
                             });
    written = written
              && snapshotJournal.append(fromJournalRecordType(JournalRecordType::SNAPSHOT_FINISHED),
                                        wallTime,
                                        getSnapshotPayload(jobCount));

    // the file must be with the system before it may replace the journal
    written = written && snapshotJournal.flush();
    snapshotJournal.close();
    if (!written) {
        Utils::logWarning("BrokerJournal can not write " + compactionPath);
        if (std::remove(compactionPath.c_str()) != 0) {
            Utils::logWarning("BrokerJournal can not delete " + compactionPath);
        }
        return false;
    }

    // snapshot written successfully
    return true;
}

bool BrokerJournal::replaceJournal() const
{
    // a rename replaces the journal in one step where the system allows it
    const std::string compactionPath = this->getCompactionPath();
    if (std::rename(compactionPath.c_str(), this->path.c_str()) == 0) {
        return true;
    }

    // NOTE: a rename on Windows does not replace a file, so the journal goes first
    if (getFileExists(this->path) && std::remove(this->path.c_str()) == 0
        && std::rename(compactionPath.c_str(), this->path.c_str()) == 0) {
        return true;
    }

    // warn the user
    Utils::logWarning("BrokerJournal can not move " + compactionPath + " over " + this->path);
    return false;
}

} // namespace netcom::BrokerJournal
