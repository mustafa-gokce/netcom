#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/jobq/include/BrokerJournal.h"
#include "../apps/jobq/include/JobTable.h"
#include "../apps/jobq/include/JobqDefinitions.h"
#include "../apps/jobq/include/JobqMessages.h"
#include "../apps/jobq/include/JobqSettings.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../message/include/MessageJournal.h"
#include "../message/include/MessageWriter.h"
#include "../tests/MockClock.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestBrokerJournal
{
public:
    /*
     * Broker journal test fixture.
     */
    TestBrokerJournal()
        : mockClock(1000ms, 1700000000000ms)
        , path("netcom_test_broker_journal.journal")
        , compactionPath("netcom_test_broker_journal.journal.compact")
        , copyPath("netcom_test_broker_journal_copy.journal")
    {
        // start without files of an earlier run
        this->removeFiles();
    }
    ~TestBrokerJournal()
    {
        // remove the files of the test
        this->removeFiles();
    }

    /*
     * Remove the journal files of the fixture.
     */
    void removeFiles() const
    {
        // a file that does not exist is not an error here
        [[maybe_unused]] const int firstResult = std::remove(this->path.c_str());
        [[maybe_unused]] const int secondResult = std::remove(this->compactionPath.c_str());
        [[maybe_unused]] const int thirdResult = std::remove(this->copyPath.c_str());
        [[maybe_unused]] const int fourthResult = std::remove((this->copyPath + ".compact").c_str());
    }

    /*
     * Get the bytes of a file, empty when it does not exist.
     */
    [[nodiscard]] static std::vector<uint8_t> readBytes(const std::string &filePath)
    {
        // read in binary mode
        std::ifstream file(filePath, std::ios::in | std::ios::binary);
        return std::vector<uint8_t>(std::istreambuf_iterator<char>(file),
                                    std::istreambuf_iterator<char>());
    }

    /*
     * Write bytes to a file, the old content goes.
     */
    static void writeBytes(const std::string &filePath, const std::vector<uint8_t> &bytes)
    {
        // write in binary mode
        std::ofstream file(filePath, std::ios::out | std::ios::trunc | std::ios::binary);
        file.write(reinterpret_cast<const char *>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    }

    /*
     * Get whether a file exists.
     */
    [[nodiscard]] static bool getFileExists(const std::string &filePath)
    {
        // the file must open
        const std::ifstream file(filePath, std::ios::in | std::ios::binary);
        return file.is_open();
    }

    /*
     * Get the first bytes of a vector.
     */
    [[nodiscard]] static std::vector<uint8_t> getPrefix(const std::vector<uint8_t> &bytes,
                                                        const size_t size)
    {
        // never more than the vector has
        return std::vector<uint8_t>(bytes.cbegin(),
                                    bytes.cbegin()
                                        + static_cast<std::ptrdiff_t>(std::min(size, bytes.size())));
    }

    /*
     * Get a job with a service header and a payload of a few bytes.
     */
    [[nodiscard]] static JobTable::Job getJob(
        const std::string &clientName,
        const uint64_t jobId,
        const JobqDefinitions::PriorityType priorityType = JobqDefinitions::PriorityType::NORMAL,
        const std::chrono::milliseconds wallDeadline = std::chrono::milliseconds::zero())
    {
        // fill what a submit request carries
        JobTable::Job job;
        job.clientName = clientName;
        job.jobId = jobId;
        job.jobHeader.service = "render";
        job.jobHeader.priorityType = priorityType;
        job.jobHeader.deadline = wallDeadline;
        job.payload = {0x01, 0x02, static_cast<uint8_t>(jobId & 0xFF)};
        return job;
    }

    /*
     * Get the bytes of the submit request of a job.
     */
    [[nodiscard]] static std::vector<uint8_t> getSubmitBytes(const JobTable::Job &job)
    {
        // the bytes that the broker keeps in the journal
        const JobqMessages::SubmitRequest submitRequest(job.jobId, job.jobHeader, job.payload, "");
        REQUIRE(submitRequest.getValid());
        return submitRequest.getBytes();
    }

    /*
     * Get the key of a job.
     */
    [[nodiscard]] static JobTable::JobKey getKey(const std::string &clientName, const uint64_t jobId)
    {
        // the identity of the job
        JobTable::JobKey jobKey;
        jobKey.clientName = clientName;
        jobKey.jobId = jobId;
        return jobKey;
    }

    /*
     * Get the jobs of a replay as text lines of the client, the job id and the attempt count.
     */
    [[nodiscard]] static std::vector<std::string> getLines(
        const BrokerJournal::JournalReplay &journalReplay)
    {
        // one line per job in the order of the replay
        std::vector<std::string> lines;
        std::transform(journalReplay.unfinishedJobs.cbegin(),
                       journalReplay.unfinishedJobs.cend(),
                       std::back_inserter(lines),
                       [](const JobTable::Job &job) {
                           return job.clientName + ":" + std::to_string(job.jobId) + ":"
                                  + std::to_string(job.attemptCount);
                       });
        return lines;
    }

    /*
     * Replay the journal file in a journal of its own.
     */
    [[nodiscard]] bool replay(const std::string &filePath,
                              BrokerJournal::JournalReplay &journalReplay) const
    {
        // a journal that is opened and closed again
        BrokerJournal::BrokerJournal brokerJournal(this->mockClock, filePath, true);
        const bool opened = brokerJournal.open(journalReplay);
        brokerJournal.close();
        return opened;
    }

    /*
     * Get a payload for a journal record with an array of the fields.
     */
    [[nodiscard]] static std::vector<uint8_t> getTextPayload(const std::string &text)
    {
        // pack [text, bin]
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeArray(2);
        messageWriter.writeString(text);
        messageWriter.writeBinary(reinterpret_cast<const uint8_t *>(text.data()), text.size());
        return messageWriter.getBytes();
    }

    /*
     * Write the ten records of the script and give the size of the file after each of them.
     * Jobs: alpha 1, beta 1 and alpha 2, the first two attempts of alpha 1, beta 1 finishes and alpha 1 too.
     */
    [[nodiscard]] std::vector<size_t> writeScript(BrokerJournal::BrokerJournal &brokerJournal) const
    {
        // the journal must be open
        BrokerJournal::JournalReplay journalReplay;
        REQUIRE(brokerJournal.open(journalReplay));
        std::vector<size_t> sizes;
        sizes.push_back(readBytes(this->path).size());

        // the ten records
        const JobTable::Job alpha1 = getJob("alpha", 1);
        const JobTable::Job beta1 = getJob("beta", 1, JobqDefinitions::PriorityType::HIGH);
        const JobTable::Job alpha2 = getJob("alpha", 2, JobqDefinitions::PriorityType::LOW);
        REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(alpha1)));
        sizes.push_back(readBytes(this->path).size());
        REQUIRE(brokerJournal.appendAccepted("beta", getSubmitBytes(beta1)));
        sizes.push_back(readBytes(this->path).size());
        REQUIRE(brokerJournal.appendDispatched(getKey("alpha", 1), 1, "worker-1"));
        sizes.push_back(readBytes(this->path).size());
        REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(alpha2)));
        sizes.push_back(readBytes(this->path).size());
        REQUIRE(brokerJournal.appendDispatched(getKey("beta", 1), 1, "worker-2"));
        sizes.push_back(readBytes(this->path).size());
        REQUIRE(brokerJournal.appendRequeued(getKey("alpha", 1), 1));
        sizes.push_back(readBytes(this->path).size());
        REQUIRE(brokerJournal.appendDispatched(getKey("alpha", 1), 2, "worker-1"));
        sizes.push_back(readBytes(this->path).size());
        REQUIRE(
            brokerJournal.appendFinished(getKey("beta", 1), JobqDefinitions::JobqStatusType::DONE));
        sizes.push_back(readBytes(this->path).size());
        REQUIRE(brokerJournal.appendRequeued(getKey("alpha", 1), 2));
        sizes.push_back(readBytes(this->path).size());
        REQUIRE(brokerJournal.appendFinished(getKey("alpha", 1),
                                             JobqDefinitions::JobqStatusType::WORKER_FAILED));
        sizes.push_back(readBytes(this->path).size());
        return sizes;
    }

    // delete copy and move operators
    TestBrokerJournal(const TestBrokerJournal &other) = delete;
    TestBrokerJournal &operator=(const TestBrokerJournal &other) = delete;
    TestBrokerJournal(TestBrokerJournal &&other) noexcept = delete;
    TestBrokerJournal &operator=(TestBrokerJournal &&other) noexcept = delete;

protected:
    MockClock::MockClock mockClock;   // clock of the journal
    const std::string path;           // journal file of a test
    const std::string compactionPath; // compacted file of the journal
    const std::string copyPath;       // second journal file of a test
};

TEST_CASE_METHOD(TestBrokerJournal,
                 "Journal record types convert to numbers and back",
                 "[BrokerJournal][testRecordTypes]")
{
    // the numbers of the protocol
    REQUIRE(BrokerJournal::fromJournalRecordType(BrokerJournal::JournalRecordType::JOB_ACCEPTED)
            == 1);
    REQUIRE(BrokerJournal::fromJournalRecordType(BrokerJournal::JournalRecordType::JOB_DISPATCHED)
            == 2);
    REQUIRE(BrokerJournal::fromJournalRecordType(BrokerJournal::JournalRecordType::JOB_REQUEUED)
            == 3);
    REQUIRE(BrokerJournal::fromJournalRecordType(BrokerJournal::JournalRecordType::JOB_FINISHED)
            == 4);
    REQUIRE(BrokerJournal::fromJournalRecordType(BrokerJournal::JournalRecordType::SNAPSHOT_STARTED)
            == 5);
    REQUIRE(BrokerJournal::fromJournalRecordType(BrokerJournal::JournalRecordType::SNAPSHOT_FINISHED)
            == 6);
    REQUIRE(BrokerJournal::fromJournalRecordType(BrokerJournal::JournalRecordType::UNKNOWN) == 0);

    // back again, anything else is unknown
    REQUIRE(BrokerJournal::toJournalRecordType(1) == BrokerJournal::JournalRecordType::JOB_ACCEPTED);
    REQUIRE(BrokerJournal::toJournalRecordType(2)
            == BrokerJournal::JournalRecordType::JOB_DISPATCHED);
    REQUIRE(BrokerJournal::toJournalRecordType(3) == BrokerJournal::JournalRecordType::JOB_REQUEUED);
    REQUIRE(BrokerJournal::toJournalRecordType(4) == BrokerJournal::JournalRecordType::JOB_FINISHED);
    REQUIRE(BrokerJournal::toJournalRecordType(5)
            == BrokerJournal::JournalRecordType::SNAPSHOT_STARTED);
    REQUIRE(BrokerJournal::toJournalRecordType(6)
            == BrokerJournal::JournalRecordType::SNAPSHOT_FINISHED);
    REQUIRE(BrokerJournal::toJournalRecordType(0) == BrokerJournal::JournalRecordType::UNKNOWN);
    REQUIRE(BrokerJournal::toJournalRecordType(7) == BrokerJournal::JournalRecordType::UNKNOWN);
    REQUIRE(BrokerJournal::toJournalRecordType(65535) == BrokerJournal::JournalRecordType::UNKNOWN);
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Journal replay has no content by default",
                 "[BrokerJournal][testDefaultReplay]")
{
    // check the empty result
    const BrokerJournal::JournalReplay journalReplay;
    REQUIRE(journalReplay.unfinishedJobs.empty());
    REQUIRE(journalReplay.recordCount == static_cast<uint64_t>(0));
    REQUIRE(journalReplay.finishedCount == static_cast<uint64_t>(0));
    REQUIRE(journalReplay.skippedByteCount == static_cast<size_t>(0));
    REQUIRE_FALSE(journalReplay.compactionRecovered);
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Journal without a path does no input or output and accepts every record",
                 "[BrokerJournal][testNoPath]")
{
    // the broker runs without a journal
    BrokerJournal::BrokerJournal brokerJournal(mockClock, std::string(), true);
    BrokerJournal::JournalReplay journalReplay;
    journalReplay.recordCount = 99;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(journalReplay.recordCount == static_cast<uint64_t>(0));
    REQUIRE(journalReplay.unfinishedJobs.empty());
    REQUIRE_FALSE(brokerJournal.getOpened());
    REQUIRE(brokerJournal.getPath().empty());
    REQUIRE(brokerJournal.getCompactionPath().empty());

    // every append succeeds and nothing is kept
    const JobTable::Job job = getJob("alpha", 1);
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(job)));
    REQUIRE(brokerJournal.appendDispatched(getKey("alpha", 1), 1, "worker"));
    REQUIRE(brokerJournal.appendRequeued(getKey("alpha", 1), 1));
    REQUIRE(brokerJournal.appendFinished(getKey("alpha", 1), JobqDefinitions::JobqStatusType::DONE));
    REQUIRE(brokerJournal.flush());
    REQUIRE(brokerJournal.compact(std::vector<JobTable::Job>{job}));
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(0));
    REQUIRE(brokerJournal.getUnflushedCount() == static_cast<size_t>(0));
    mockClock.advanceTime(1000ms);
    REQUIRE_FALSE(brokerJournal.getFlushDue(mockClock.getTime()));
    brokerJournal.close();
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Journal creates its file and replays nothing from a new one",
                 "[BrokerJournal][testOpenNew]")
{
    // the file does not exist
    REQUIRE_FALSE(getFileExists(path));
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    REQUIRE_FALSE(brokerJournal.getOpened());
    REQUIRE(brokerJournal.getPath() == path);
    REQUIRE(brokerJournal.getCompactionPath() == compactionPath);
    REQUIRE(brokerJournal.getFlushEveryRecord());
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(brokerJournal.getOpened());
    REQUIRE(getFileExists(path));
    REQUIRE(journalReplay.unfinishedJobs.empty());
    REQUIRE(journalReplay.recordCount == static_cast<uint64_t>(0));
    REQUIRE_FALSE(journalReplay.compactionRecovered);
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(0));

    // opening an open journal again replays the same file
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(brokerJournal.getOpened());
    brokerJournal.close();
    REQUIRE_FALSE(brokerJournal.getOpened());
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Journal does not open in a directory that does not exist and refuses appends",
                 "[BrokerJournal][testOpenFails]")
{
    // the directory is not there
    const std::string missingPath = "netcom_no_such_directory/a.journal";
    BrokerJournal::BrokerJournal brokerJournal(mockClock, missingPath, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE_FALSE(brokerJournal.open(journalReplay));
    REQUIRE_FALSE(brokerJournal.getOpened());

    // nothing can be done without an open journal
    const JobTable::Job job = getJob("alpha", 1);
    REQUIRE_FALSE(brokerJournal.appendAccepted("alpha", getSubmitBytes(job)));
    REQUIRE_FALSE(brokerJournal.appendDispatched(getKey("alpha", 1), 1, "worker"));
    REQUIRE_FALSE(brokerJournal.appendRequeued(getKey("alpha", 1), 1));
    REQUIRE_FALSE(
        brokerJournal.appendFinished(getKey("alpha", 1), JobqDefinitions::JobqStatusType::DONE));
    REQUIRE_FALSE(brokerJournal.flush());
    REQUIRE_FALSE(brokerJournal.compact(std::vector<JobTable::Job>{job}));
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(0));

    // a journal that was never opened refuses too
    BrokerJournal::BrokerJournal closedJournal(mockClock, path, true);
    REQUIRE_FALSE(closedJournal.appendAccepted("alpha", getSubmitBytes(job)));
    REQUIRE_FALSE(getFileExists(path));
}

TEST_CASE_METHOD(
    TestBrokerJournal,
    "Accepted job comes back with its header, payload and deadline on the steady clock",
    "[BrokerJournal][testAcceptedReplay]")
{
    // a job with a deadline 500 ms ahead and one without
    const JobTable::Job first = getJob("alpha",
                                       7,
                                       JobqDefinitions::PriorityType::HIGH,
                                       mockClock.getWallTime() + 500ms);
    const JobTable::Job second = getJob("beta", 8);
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        BrokerJournal::JournalReplay journalReplay;
        REQUIRE(brokerJournal.open(journalReplay));
        REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(first)));
        REQUIRE(brokerJournal.appendAccepted("beta", getSubmitBytes(second)));
        REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(2));
    }

    // the broker starts 200 ms later
    mockClock.advanceTime(200ms);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(replay(path, journalReplay));
    REQUIRE(journalReplay.recordCount == static_cast<uint64_t>(2));
    REQUIRE(journalReplay.finishedCount == static_cast<uint64_t>(0));
    REQUIRE(journalReplay.skippedByteCount == static_cast<size_t>(0));
    REQUIRE(journalReplay.unfinishedJobs.size() == static_cast<size_t>(2));
    const JobTable::Job &alpha = journalReplay.unfinishedJobs[0];
    REQUIRE(alpha.clientName == "alpha");
    REQUIRE(alpha.jobId == static_cast<uint64_t>(7));
    REQUIRE(alpha.jobHeader.service == "render");
    REQUIRE(alpha.jobHeader.priorityType == JobqDefinitions::PriorityType::HIGH);
    REQUIRE(alpha.payload == first.payload);
    REQUIRE(alpha.jobStateType == JobqDefinitions::JobStateType::QUEUED);
    REQUIRE(alpha.attemptCount == static_cast<uint32_t>(0));
    REQUIRE(alpha.acceptedTime == mockClock.getTime());

    // 300 ms are left of the deadline and the steady clock stands at 1200 ms
    REQUIRE(alpha.deadlineTime == 1500ms);
    const JobTable::Job &beta = journalReplay.unfinishedJobs[1];
    REQUIRE(beta.clientName == "beta");
    REQUIRE(beta.deadlineTime == 0ms);
    REQUIRE(beta.jobHeader.priorityType == JobqDefinitions::PriorityType::NORMAL);
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Deadline that passed while the broker was down is still a deadline",
                 "[BrokerJournal][testDeadlineInThePast]")
{
    // the deadline is 5 seconds before the restart
    const JobTable::Job job = getJob("alpha",
                                     1,
                                     JobqDefinitions::PriorityType::NORMAL,
                                     mockClock.getWallTime() + 100ms);
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        BrokerJournal::JournalReplay journalReplay;
        REQUIRE(brokerJournal.open(journalReplay));
        REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(job)));
    }
    mockClock.advanceTime(5100ms);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(replay(path, journalReplay));
    REQUIRE(journalReplay.unfinishedJobs.size() == static_cast<size_t>(1));
    REQUIRE_FALSE(journalReplay.unfinishedJobs[0].deadlineTime == 0ms);
    REQUIRE(journalReplay.unfinishedJobs[0].deadlineTime <= mockClock.getTime());

    // a steady clock that stands at the deadline gives the one millisecond mark, not zero
    MockClock::MockClock startClock(0ms, 1700000000000ms);
    BrokerJournal::BrokerJournal startJournal(startClock, path, true);
    BrokerJournal::JournalReplay startReplay;
    REQUIRE(startJournal.open(startReplay));
    REQUIRE(startReplay.unfinishedJobs.size() == static_cast<size_t>(1));
    REQUIRE_FALSE(startReplay.unfinishedJobs[0].deadlineTime == 0ms);
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Replay after every record count gives the jobs of that point",
                 "[BrokerJournal][testReplayEveryRecordCount]")
{
    // write the script and keep the sizes of the file after every record
    std::vector<size_t> sizes;
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        sizes = writeScript(brokerJournal);
        REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(10));
    }
    REQUIRE(sizes.size() == static_cast<size_t>(11));
    const std::vector<uint8_t> bytes = readBytes(path);
    REQUIRE(bytes.size() == sizes.back());

    // the jobs and the finished count after every record
    const std::vector<std::vector<std::string>> expectedLines
        = {{},
           {"alpha:1:0"},
           {"alpha:1:0", "beta:1:0"},
           {"alpha:1:1", "beta:1:0"},
           {"alpha:1:1", "beta:1:0", "alpha:2:0"},
           {"alpha:1:1", "beta:1:1", "alpha:2:0"},
           {"alpha:1:1", "beta:1:1", "alpha:2:0"},
           {"alpha:1:2", "beta:1:1", "alpha:2:0"},
           {"alpha:1:2", "alpha:2:0"},
           {"alpha:1:2", "alpha:2:0"},
           {"alpha:2:0"}};
    const std::vector<uint64_t> expectedFinished = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2};
    for (size_t count = 0; count < sizes.size(); ++count) {
        CAPTURE(count);
        writeBytes(copyPath, getPrefix(bytes, sizes[count]));
        BrokerJournal::JournalReplay journalReplay;
        REQUIRE(replay(copyPath, journalReplay));
        REQUIRE(journalReplay.recordCount == static_cast<uint64_t>(count));
        REQUIRE(journalReplay.finishedCount == expectedFinished[count]);
        REQUIRE(journalReplay.skippedByteCount == static_cast<size_t>(0));
        REQUIRE(getLines(journalReplay) == expectedLines[count]);
        REQUIRE_FALSE(journalReplay.compactionRecovered);
    }
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Replay restores the lane and the deadline of every job after the script",
                 "[BrokerJournal][testReplayFields]")
{
    // the last job of the script has the low lane
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        REQUIRE(writeScript(brokerJournal).size() == static_cast<size_t>(11));
    }
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(replay(path, journalReplay));
    REQUIRE(journalReplay.unfinishedJobs.size() == static_cast<size_t>(1));
    REQUIRE(journalReplay.unfinishedJobs[0].jobHeader.priorityType
            == JobqDefinitions::PriorityType::LOW);
    REQUIRE(journalReplay.unfinishedJobs[0].payload == getJob("alpha", 2).payload);
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Attempt counts survive restarts so that a poison job stays counted",
                 "[BrokerJournal][testAttemptsSurvive]")
{
    // the job is accepted and dispatched, the broker dies before it hears of the worker
    const JobTable::Job job = getJob("alpha", 1);
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        BrokerJournal::JournalReplay journalReplay;
        REQUIRE(brokerJournal.open(journalReplay));
        REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(job)));
        REQUIRE(brokerJournal.appendDispatched(getKey("alpha", 1), 1, "worker"));
    }

    // every restart finds the attempt and the next dispatch adds one
    for (uint32_t attempt = 1; attempt <= JobqSettings::MAXIMUM_ATTEMPT_COUNT; ++attempt) {
        CAPTURE(attempt);
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        BrokerJournal::JournalReplay journalReplay;
        REQUIRE(brokerJournal.open(journalReplay));
        REQUIRE(journalReplay.unfinishedJobs.size() == static_cast<size_t>(1));
        REQUIRE(journalReplay.unfinishedJobs[0].attemptCount == attempt);
        REQUIRE(brokerJournal.appendDispatched(getKey("alpha", 1), attempt + 1, "worker"));
    }

    // a compaction keeps the count too
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(journalReplay.unfinishedJobs[0].attemptCount == JobqSettings::MAXIMUM_ATTEMPT_COUNT + 1);
    REQUIRE(brokerJournal.compact(journalReplay.unfinishedJobs));
    BrokerJournal::JournalReplay compactedReplay;
    REQUIRE(brokerJournal.open(compactedReplay));
    REQUIRE(getLines(compactedReplay) == std::vector<std::string>{"alpha:1:4"});
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Requeue keeps the job and never lowers its attempt count",
                 "[BrokerJournal][testRequeueKeepsAttempt]")
{
    // dispatch twice, then a late requeue record of the first attempt
    const JobTable::Job job = getJob("alpha", 1);
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(job)));
    REQUIRE(brokerJournal.appendDispatched(getKey("alpha", 1), 2, "worker"));
    REQUIRE(brokerJournal.appendRequeued(getKey("alpha", 1), 1));
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(getLines(journalReplay) == std::vector<std::string>{"alpha:1:2"});
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Records of jobs that the journal does not know change nothing",
                 "[BrokerJournal][testUnknownJobRecords]")
{
    // dispatch, requeue and finish of a job that was never accepted, and of a finished one
    const JobTable::Job job = getJob("alpha", 1);
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(brokerJournal.appendDispatched(getKey("ghost", 1), 1, "worker"));
    REQUIRE(brokerJournal.appendRequeued(getKey("ghost", 1), 1));
    REQUIRE(brokerJournal.appendFinished(getKey("ghost", 1), JobqDefinitions::JobqStatusType::DONE));
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(job)));
    REQUIRE(brokerJournal.appendFinished(getKey("alpha", 1), JobqDefinitions::JobqStatusType::DONE));
    REQUIRE(brokerJournal.appendDispatched(getKey("alpha", 1), 5, "worker"));
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(journalReplay.unfinishedJobs.empty());
    REQUIRE(journalReplay.recordCount == static_cast<uint64_t>(6));
    REQUIRE(journalReplay.finishedCount == static_cast<uint64_t>(1));
    REQUIRE(journalReplay.skippedByteCount == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Second acceptance of an open job is ignored and one of a finished job is new",
                 "[BrokerJournal][testDuplicateAcceptance]")
{
    // the job is accepted twice, finished, and accepted again with another payload
    JobTable::Job job = getJob("alpha", 1);
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(job)));
    REQUIRE(brokerJournal.appendDispatched(getKey("alpha", 1), 1, "worker"));
    job.payload = {0x09};
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(job)));
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(getLines(journalReplay) == std::vector<std::string>{"alpha:1:1"});
    REQUIRE(journalReplay.unfinishedJobs[0].payload == getJob("alpha", 1).payload);
    REQUIRE(brokerJournal.appendFinished(getKey("alpha", 1), JobqDefinitions::JobqStatusType::DONE));
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(job)));
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(getLines(journalReplay) == std::vector<std::string>{"alpha:1:0"});
    REQUIRE(journalReplay.unfinishedJobs[0].payload == job.payload);
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Attempt key that a client sends in its request is not an attempt count",
                 "[BrokerJournal][testClientAttemptIgnored]")
{
    // the request of the client carries the attempt 7, a job message has the same layout
    JobTable::Job job = getJob("alpha", 1);
    JobqMessages::JobHeader jobHeader = job.jobHeader;
    jobHeader.attempt = 7;
    const JobqMessages::JobMessage jobMessage(job.jobId, jobHeader, job.payload);
    REQUIRE(jobMessage.getValid());
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(brokerJournal.appendAccepted("alpha", jobMessage.getBytes()));
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(getLines(journalReplay) == std::vector<std::string>{"alpha:1:0"});
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Torn tail at every byte of the last record is skipped and counted",
                 "[BrokerJournal][testTornTail]")
{
    // write the script, the last record is the tenth
    std::vector<size_t> sizes;
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        sizes = writeScript(brokerJournal);
    }
    const std::vector<uint8_t> bytes = readBytes(path);
    const size_t lastStart = sizes[9];
    const size_t lastEnd = sizes[10];
    REQUIRE(lastEnd > lastStart);
    const JobTable::Job later = getJob("gamma", 3);

    // the file ends after offset bytes of the last record
    for (size_t offset = 0; offset < lastEnd - lastStart; ++offset) {
        CAPTURE(offset);
        writeBytes(copyPath, getPrefix(bytes, lastStart + offset));
        {
            BrokerJournal::BrokerJournal brokerJournal(mockClock, copyPath, true);
            BrokerJournal::JournalReplay journalReplay;
            REQUIRE(brokerJournal.open(journalReplay));
            REQUIRE(journalReplay.recordCount == static_cast<uint64_t>(9));
            REQUIRE(journalReplay.skippedByteCount == offset);
            REQUIRE(getLines(journalReplay) == std::vector<std::string>{"alpha:1:2", "alpha:2:0"});

            // a new record must not follow garbage
            REQUIRE(brokerJournal.appendAccepted("gamma", getSubmitBytes(later)));
        }
        BrokerJournal::JournalReplay appendedReplay;
        REQUIRE(replay(copyPath, appendedReplay));
        REQUIRE(appendedReplay.skippedByteCount == static_cast<size_t>(0));
        REQUIRE(getLines(appendedReplay)
                == std::vector<std::string>{"alpha:1:2", "alpha:2:0", "gamma:3:0"});
    }
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Flipped byte in a record skips that record and keeps the others",
                 "[BrokerJournal][testFlippedByte]")
{
    // three accepted jobs
    std::vector<size_t> sizes;
    sizes.push_back(0);
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        BrokerJournal::JournalReplay journalReplay;
        REQUIRE(brokerJournal.open(journalReplay));
        for (uint64_t jobId = 1; jobId <= 3; ++jobId) {
            REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(getJob("alpha", jobId))));
            sizes.push_back(readBytes(path).size());
        }
    }
    const std::vector<uint8_t> bytes = readBytes(path);

    // flip every byte of the middle record in turn
    for (size_t position = sizes[1]; position < sizes[2]; ++position) {
        CAPTURE(position);
        std::vector<uint8_t> flipped = bytes;
        flipped[position] = static_cast<uint8_t>(flipped[position] ^ 0xFF);
        writeBytes(copyPath, flipped);
        BrokerJournal::JournalReplay journalReplay;
        REQUIRE(replay(copyPath, journalReplay));
        REQUIRE(getLines(journalReplay) == std::vector<std::string>{"alpha:1:0", "alpha:3:0"});
        REQUIRE(journalReplay.skippedByteCount > static_cast<size_t>(0));

        // the journal was written again without the damaged record
        BrokerJournal::JournalReplay cleanReplay;
        REQUIRE(replay(copyPath, cleanReplay));
        REQUIRE(cleanReplay.skippedByteCount == static_cast<size_t>(0));
        REQUIRE(getLines(cleanReplay) == std::vector<std::string>{"alpha:1:0", "alpha:3:0"});
    }
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Record with a good CRC32 but content that the readers refuse is skipped",
                 "[BrokerJournal][testUntrustedContent]")
{
    // records of the message journal with the right type and wrong content
    {
        MessageJournal::MessageJournal messageJournal(path, true);
        REQUIRE(messageJournal.open());
        const std::chrono::milliseconds wallTime = mockClock.getWallTime();

        // submit bytes that are not a request
        REQUIRE(messageJournal.append(1, wallTime, getTextPayload("alpha")));

        // a client identity that is too long
        const JobTable::Job job = getJob("alpha", 2);
        MessageWriter::MessageWriter longName;
        longName.writeArray(2);
        longName.writeString(std::string(JobqSettings::MAXIMUM_PEER_NAME_SIZE + 1, 'a'));
        longName.writeBinary(getSubmitBytes(job).data(), getSubmitBytes(job).size());
        REQUIRE(messageJournal.append(1, wallTime, longName.getBytes()));

        // an unknown record type and an empty payload
        REQUIRE(messageJournal.append(99, wallTime, getTextPayload("alpha")));
        REQUIRE(messageJournal.append(1, wallTime, std::vector<uint8_t>{0xC0}));

        // a dispatch record with a text in place of the attempt
        MessageWriter::MessageWriter badAttempt;
        badAttempt.writeArray(4);
        badAttempt.writeString("alpha");
        badAttempt.writeUint(1);
        badAttempt.writeString("one");
        badAttempt.writeString("worker");
        REQUIRE(messageJournal.append(2, wallTime, badAttempt.getBytes()));
    }

    // an intact job follows
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        BrokerJournal::JournalReplay journalReplay;
        REQUIRE(brokerJournal.open(journalReplay));
        REQUIRE(journalReplay.unfinishedJobs.empty());
        REQUIRE(journalReplay.recordCount == static_cast<uint64_t>(5));
        REQUIRE(journalReplay.skippedByteCount > static_cast<size_t>(0));
        REQUIRE(brokerJournal.appendAccepted("beta", getSubmitBytes(getJob("beta", 1))));
    }
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(replay(path, journalReplay));
    REQUIRE(getLines(journalReplay) == std::vector<std::string>{"beta:1:0"});
    REQUIRE(journalReplay.skippedByteCount == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Journal refuses a job with a bad client identity or too many bytes",
                 "[BrokerJournal][testAppendLimits]")
{
    // the replay would refuse these identities, so the append does first
    const JobTable::Job job = getJob("alpha", 1);
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE_FALSE(brokerJournal.appendAccepted(std::string(), getSubmitBytes(job)));
    REQUIRE_FALSE(
        brokerJournal.appendAccepted(std::string(JobqSettings::MAXIMUM_PEER_NAME_SIZE + 1, 'a'),
                                     getSubmitBytes(job)));
    REQUIRE(brokerJournal.appendAccepted(std::string(JobqSettings::MAXIMUM_PEER_NAME_SIZE, 'a'),
                                         getSubmitBytes(job)));

    // a request above the maximum binary size does not fit in a record
    REQUIRE_FALSE(
        brokerJournal.appendAccepted("alpha",
                                     std::vector<uint8_t>(Settings::MaximumBinarySize + 1, 0x00)));
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(1));

    // the largest payload with its header still fits and replays
    JobTable::Job largeJob = getJob(std::string(JobqSettings::MAXIMUM_PEER_NAME_SIZE, 'b'), 2);
    largeJob.jobHeader.service = std::string(JobqSettings::MAXIMUM_SERVICE_NAME_SIZE, 's');
    largeJob.jobHeader.deadline = mockClock.getWallTime() + 1000ms;
    largeJob.jobHeader.traceId = 0xFFFFFFFFFFFFFFFFULL;
    largeJob.payload.assign(JobqSettings::MaximumPayloadSize, 0x5A);
    REQUIRE(brokerJournal.appendAccepted(largeJob.clientName, getSubmitBytes(largeJob)));
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(journalReplay.unfinishedJobs.size() == static_cast<size_t>(2));
    REQUIRE(journalReplay.unfinishedJobs[1].payload.size() == JobqSettings::MaximumPayloadSize);

    // and it stays that way through a compaction with its attempt key
    largeJob.attemptCount = 3;
    journalReplay.unfinishedJobs[1].attemptCount = 3;
    REQUIRE(brokerJournal.compact(journalReplay.unfinishedJobs));
    BrokerJournal::JournalReplay compactedReplay;
    REQUIRE(brokerJournal.open(compactedReplay));
    REQUIRE(compactedReplay.unfinishedJobs.size() == static_cast<size_t>(2));
    REQUIRE(compactedReplay.unfinishedJobs[1].attemptCount == static_cast<uint32_t>(3));
    REQUIRE(compactedReplay.unfinishedJobs[1].jobHeader.traceId == 0xFFFFFFFFFFFFFFFFULL);
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Record mode puts every record in the file before the append returns",
                 "[BrokerJournal][testFlushEveryRecord]")
{
    // no flush call, and the file already has the record
    const JobTable::Job job = getJob("alpha", 1);
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    size_t previousSize = readBytes(path).size();
    for (uint64_t jobId = 1; jobId <= 5; ++jobId) {
        CAPTURE(jobId);
        REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(getJob("alpha", jobId))));
        REQUIRE(readBytes(path).size() > previousSize);
        previousSize = readBytes(path).size();
        REQUIRE(brokerJournal.getUnflushedCount() == static_cast<size_t>(0));
        mockClock.advanceTime(1000ms);
        REQUIRE_FALSE(brokerJournal.getFlushDue(mockClock.getTime()));
    }
    BrokerJournal::JournalReplay otherReplay;
    REQUIRE(replay(path, otherReplay));
    REQUIRE(otherReplay.unfinishedJobs.size() == static_cast<size_t>(5));
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Batch mode counts the records that wait and is due after the flush period",
                 "[BrokerJournal][testBatchFlush]")
{
    // three records wait
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, false);
    REQUIRE_FALSE(brokerJournal.getFlushEveryRecord());
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE_FALSE(brokerJournal.getFlushDue(mockClock.getTime()));
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(getJob("alpha", 1))));
    mockClock.advanceTime(JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC / 2);
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(getJob("alpha", 2))));
    REQUIRE(brokerJournal.appendDispatched(getKey("alpha", 1), 1, "worker"));
    REQUIRE(brokerJournal.getUnflushedCount() == static_cast<size_t>(3));

    // the period counts from the first record of the batch
    REQUIRE_FALSE(brokerJournal.getFlushDue(mockClock.getTime()));
    mockClock.advanceTime(JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC / 2);
    REQUIRE(brokerJournal.getFlushDue(mockClock.getTime()));

    // the flush empties the batch and the file has the records
    REQUIRE(brokerJournal.flush());
    REQUIRE(brokerJournal.getUnflushedCount() == static_cast<size_t>(0));
    REQUIRE_FALSE(brokerJournal.getFlushDue(mockClock.getTime()));
    BrokerJournal::JournalReplay otherReplay;
    REQUIRE(replay(path, otherReplay));
    REQUIRE(otherReplay.recordCount == static_cast<uint64_t>(3));

    // a new batch starts its own period
    mockClock.advanceTime(5000ms);
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(getJob("alpha", 3))));
    REQUIRE(brokerJournal.getUnflushedCount() == static_cast<size_t>(1));
    REQUIRE_FALSE(brokerJournal.getFlushDue(mockClock.getTime()));
    mockClock.advanceTime(JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC);
    REQUIRE(brokerJournal.getFlushDue(mockClock.getTime()));

    // closing flushes the rest
    brokerJournal.close();
    REQUIRE(brokerJournal.getUnflushedCount() == static_cast<size_t>(0));
    BrokerJournal::JournalReplay closedReplay;
    REQUIRE(replay(path, closedReplay));
    REQUIRE(closedReplay.recordCount == static_cast<uint64_t>(4));
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Compaction writes the unfinished jobs and the journal goes on after it",
                 "[BrokerJournal][testCompact]")
{
    // the script leaves one job, alpha 2, and a new job arrives after the compaction
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    REQUIRE(writeScript(brokerJournal).size() == static_cast<size_t>(11));
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(10));
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(replay(path, journalReplay));
    REQUIRE(brokerJournal.compact(journalReplay.unfinishedJobs));
    REQUIRE(brokerJournal.getOpened());
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(3));
    REQUIRE_FALSE(getFileExists(compactionPath));
    REQUIRE(brokerJournal.appendAccepted("gamma", getSubmitBytes(getJob("gamma", 5))));
    REQUIRE(brokerJournal.appendDispatched(getKey("alpha", 2), 1, "worker"));
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(5));

    // the replay starts at the snapshot
    BrokerJournal::JournalReplay compactedReplay;
    REQUIRE(replay(path, compactedReplay));
    REQUIRE(compactedReplay.recordCount == static_cast<uint64_t>(5));
    REQUIRE(compactedReplay.skippedByteCount == static_cast<size_t>(0));
    REQUIRE(getLines(compactedReplay) == std::vector<std::string>{"alpha:2:1", "gamma:5:0"});
    REQUIRE(compactedReplay.unfinishedJobs[0].jobHeader.priorityType
            == JobqDefinitions::PriorityType::LOW);
    REQUIRE(compactedReplay.unfinishedJobs[0].payload == getJob("alpha", 2).payload);
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Compaction in batch mode flushes the waiting records first",
                 "[BrokerJournal][testCompactBatch]")
{
    // two records wait when the compaction starts
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, false);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    const JobTable::Job first = getJob("alpha", 1);
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(first)));
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(getJob("alpha", 2))));
    REQUIRE(brokerJournal.getUnflushedCount() == static_cast<size_t>(2));
    JobTable::Job running = first;
    running.attemptCount = 2;
    REQUIRE(brokerJournal.compact(std::vector<JobTable::Job>{running}));
    REQUIRE(brokerJournal.getUnflushedCount() == static_cast<size_t>(0));
    brokerJournal.close();
    BrokerJournal::JournalReplay compactedReplay;
    REQUIRE(replay(path, compactedReplay));
    REQUIRE(getLines(compactedReplay) == std::vector<std::string>{"alpha:1:2"});
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Compaction that fails leaves the journal as it was",
                 "[BrokerJournal][testCompactFails]")
{
    // a job that does not fit in a snapshot record stops the compaction
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(getJob("alpha", 1))));
    const std::vector<uint8_t> before = readBytes(path);
    JobTable::Job brokenJob = getJob("beta", 2);
    brokenJob.jobHeader.service.clear();
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(1));
    REQUIRE_FALSE(brokerJournal.compact(std::vector<JobTable::Job>{brokenJob}));
    REQUIRE(readBytes(path) == before);
    REQUIRE_FALSE(getFileExists(compactionPath));
    REQUIRE(brokerJournal.getOpened());

    // the next attempt waits for as many records again, so a lasting failure is not retried at once
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(0));

    // the journal still takes records
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(getJob("alpha", 3))));
    BrokerJournal::JournalReplay otherReplay;
    REQUIRE(replay(path, otherReplay));
    REQUIRE(getLines(otherReplay) == std::vector<std::string>{"alpha:1:0", "alpha:3:0"});
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Compaction replaces a compacted file that an earlier run left",
                 "[BrokerJournal][testCompactOverStaleFile]")
{
    // a stale compacted file with garbage
    writeBytes(compactionPath, std::vector<uint8_t>{0x01, 0x02, 0x03});
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE_FALSE(getFileExists(compactionPath));
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(getJob("alpha", 1))));
    writeBytes(compactionPath, std::vector<uint8_t>{0x01, 0x02, 0x03});
    REQUIRE(brokerJournal.compact(std::vector<JobTable::Job>{getJob("alpha", 1)}));
    BrokerJournal::JournalReplay compactedReplay;
    REQUIRE(replay(path, compactedReplay));
    REQUIRE(getLines(compactedReplay) == std::vector<std::string>{"alpha:1:0"});
    REQUIRE(compactedReplay.recordCount == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Compacted file without its journal becomes the journal",
                 "[BrokerJournal][testCompactionRecovered]")
{
    // write the snapshot to the compacted file and lose the journal as a crash between the two steps would
    std::vector<JobTable::Job> unfinishedJobs;
    unfinishedJobs.push_back(getJob("alpha", 1));
    unfinishedJobs.back().attemptCount = 2;
    unfinishedJobs.push_back(getJob("beta", 2, JobqDefinitions::PriorityType::HIGH));
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        BrokerJournal::JournalReplay journalReplay;
        REQUIRE(brokerJournal.open(journalReplay));
        REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(getJob("alpha", 1))));
        REQUIRE(brokerJournal.compact(unfinishedJobs));
    }
    writeBytes(compactionPath, readBytes(path));
    REQUIRE(std::remove(path.c_str()) == 0);

    // the broker starts
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(journalReplay.compactionRecovered);
    REQUIRE(getLines(journalReplay) == std::vector<std::string>{"alpha:1:2", "beta:2:0"});
    REQUIRE_FALSE(getFileExists(compactionPath));
    REQUIRE(getFileExists(path));
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(4));

    // the next start finds an ordinary journal
    REQUIRE(brokerJournal.appendFinished(getKey("beta", 2), JobqDefinitions::JobqStatusType::DONE));
    brokerJournal.close();
    BrokerJournal::JournalReplay nextReplay;
    REQUIRE(replay(path, nextReplay));
    REQUIRE_FALSE(nextReplay.compactionRecovered);
    REQUIRE(getLines(nextReplay) == std::vector<std::string>{"alpha:1:2"});
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Compaction interrupted while the compacted file is written leaves the journal",
                 "[BrokerJournal][testCompactionInterruptedWriting]")
{
    // the whole compacted file of the script and its journal
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        REQUIRE_FALSE(writeScript(brokerJournal).empty());
    }
    const std::vector<uint8_t> journalBytes = readBytes(path);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(replay(path, journalReplay));
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, copyPath, true);
        BrokerJournal::JournalReplay copyReplay;
        REQUIRE(brokerJournal.open(copyReplay));
        REQUIRE(brokerJournal.compact(journalReplay.unfinishedJobs));
    }
    const std::vector<uint8_t> compactBytes = readBytes(copyPath);
    REQUIRE_FALSE(compactBytes.empty());
    REQUIRE(std::remove(copyPath.c_str()) == 0);

    // the file ends after every number of bytes, the last number is the whole file less one byte
    for (size_t length = 0; length < compactBytes.size(); ++length) {
        CAPTURE(length);
        writeBytes(path, journalBytes);
        writeBytes(compactionPath, getPrefix(compactBytes, length));
        BrokerJournal::JournalReplay recoveredReplay;
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        REQUIRE(brokerJournal.open(recoveredReplay));
        REQUIRE_FALSE(recoveredReplay.compactionRecovered);
        REQUIRE_FALSE(getFileExists(compactionPath));
        REQUIRE(recoveredReplay.recordCount == static_cast<uint64_t>(10));
        REQUIRE(getLines(recoveredReplay) == std::vector<std::string>{"alpha:2:0"});
        REQUIRE(recoveredReplay.finishedCount == static_cast<uint64_t>(2));
    }
}

TEST_CASE_METHOD(
    TestBrokerJournal,
    "Incomplete compacted file without a journal is deleted and the journal starts empty",
    "[BrokerJournal][testIncompleteCompactionWithoutJournal]")
{
    // a snapshot that has its first two records only
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, copyPath, true);
        BrokerJournal::JournalReplay journalReplay;
        REQUIRE(brokerJournal.open(journalReplay));
        REQUIRE(brokerJournal.compact(
            std::vector<JobTable::Job>{getJob("alpha", 1), getJob("alpha", 2)}));
    }
    const std::vector<uint8_t> complete = readBytes(copyPath);
    REQUIRE(std::remove(copyPath.c_str()) == 0);

    // the compacted file has no end record
    MessageJournal::MessageJournal messageJournal(compactionPath, true);
    REQUIRE(messageJournal.open());
    std::vector<MessageJournal::JournalRecord> records;
    size_t skippedByteCount = 0;
    writeBytes(copyPath, complete);
    REQUIRE(MessageJournal::readJournalRecords(copyPath, records, skippedByteCount));
    REQUIRE(records.size() == static_cast<size_t>(4));
    for (size_t index = 0; index < 3; ++index) {
        REQUIRE(messageJournal.append(records[index].recordType,
                                      records[index].wallTime,
                                      records[index].payload));
    }
    messageJournal.close();
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE_FALSE(journalReplay.compactionRecovered);
    REQUIRE(journalReplay.unfinishedJobs.empty());
    REQUIRE_FALSE(getFileExists(compactionPath));
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Compacted file whose job count does not match its records is not complete",
                 "[BrokerJournal][testCompactionCountMismatch]")
{
    // the snapshot says three jobs and holds one
    {
        MessageJournal::MessageJournal messageJournal(compactionPath, true);
        REQUIRE(messageJournal.open());
        const std::chrono::milliseconds wallTime = mockClock.getWallTime();
        MessageWriter::MessageWriter marker;
        marker.writeArray(1);
        marker.writeUint(3);
        REQUIRE(messageJournal.append(5, wallTime, marker.getBytes()));
        const JobTable::Job job = getJob("alpha", 1);
        MessageWriter::MessageWriter accepted;
        accepted.writeArray(2);
        accepted.writeString("alpha");
        accepted.writeBinary(getSubmitBytes(job).data(), getSubmitBytes(job).size());
        REQUIRE(messageJournal.append(1, wallTime, accepted.getBytes()));
        REQUIRE(messageJournal.append(6, wallTime, marker.getBytes()));
    }
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE_FALSE(journalReplay.compactionRecovered);
    REQUIRE(journalReplay.unfinishedJobs.empty());
    REQUIRE_FALSE(getFileExists(compactionPath));
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Compaction interrupted before the rename keeps the journal and drops its copy",
                 "[BrokerJournal][testCompactionInterruptedBeforeRename]")
{
    // the compacted file is complete and the journal still holds everything
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        REQUIRE(writeScript(brokerJournal).size() == static_cast<size_t>(11));
    }
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(replay(path, journalReplay));
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, copyPath, true);
        BrokerJournal::JournalReplay copyReplay;
        REQUIRE(brokerJournal.open(copyReplay));
        REQUIRE(brokerJournal.compact(journalReplay.unfinishedJobs));
    }
    writeBytes(compactionPath, readBytes(copyPath));
    const std::vector<uint8_t> journalBytes = readBytes(path);
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay recoveredReplay;
    REQUIRE(brokerJournal.open(recoveredReplay));
    REQUIRE_FALSE(recoveredReplay.compactionRecovered);
    REQUIRE_FALSE(getFileExists(compactionPath));
    REQUIRE(readBytes(path) == journalBytes);
    REQUIRE(getLines(recoveredReplay) == std::vector<std::string>{"alpha:2:0"});
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Large journal is small again after its compaction",
                 "[BrokerJournal][testCompactionBounded]")
{
    // thousands of jobs came and went, a few stay
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, false);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    std::vector<JobTable::Job> unfinishedJobs;
    for (uint64_t jobId = 1; jobId <= 3000; ++jobId) {
        const JobTable::Job job = getJob("alpha", jobId);
        REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(job)));
        if (jobId % 300 == 0) {
            unfinishedJobs.push_back(job);
            continue;
        }
        REQUIRE(brokerJournal.appendDispatched(getKey("alpha", jobId), 1, "worker"));
        REQUIRE(brokerJournal.appendFinished(getKey("alpha", jobId),
                                             JobqDefinitions::JobqStatusType::DONE));
    }
    REQUIRE(brokerJournal.flush());
    const size_t largeSize = readBytes(path).size();
    REQUIRE(unfinishedJobs.size() == static_cast<size_t>(10));
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(3000 + 2 * 2990));

    // the journal holds the jobs that stay and nothing else
    REQUIRE(brokerJournal.compact(unfinishedJobs));
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(12));
    const size_t smallSize = readBytes(path).size();
    REQUIRE(smallSize * 100 < largeSize);
    BrokerJournal::JournalReplay compactedReplay;
    REQUIRE(replay(path, compactedReplay));
    REQUIRE(compactedReplay.unfinishedJobs.size() == static_cast<size_t>(10));
    REQUIRE(compactedReplay.unfinishedJobs[0].jobId == static_cast<uint64_t>(300));
    REQUIRE(compactedReplay.unfinishedJobs[9].jobId == static_cast<uint64_t>(3000));
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Record count reaches the compaction count and a compaction resets it",
                 "[BrokerJournal][testCompactionDue]")
{
    // records in batch mode, the compaction is due at the setting
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, false);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    for (size_t count = 1; count < JobqSettings::JOURNAL_COMPACTION_RECORD_COUNT; ++count) {
        REQUIRE(brokerJournal.appendFinished(getKey("alpha", count),
                                             JobqDefinitions::JobqStatusType::DONE));
    }
    REQUIRE(brokerJournal.getRecordCount() < JobqSettings::JOURNAL_COMPACTION_RECORD_COUNT);
    REQUIRE(brokerJournal.appendFinished(getKey("alpha", 0), JobqDefinitions::JobqStatusType::DONE));
    REQUIRE(brokerJournal.getRecordCount() >= JobqSettings::JOURNAL_COMPACTION_RECORD_COUNT);
    REQUIRE(brokerJournal.compact(std::vector<JobTable::Job>()));
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(2));
    REQUIRE(readBytes(path).size() < static_cast<size_t>(200));
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Journal reopened after a compaction continues the sequence of its records",
                 "[BrokerJournal][testSequenceAfterCompaction]")
{
    // sequences of the records in the file are one more than before
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(getJob("alpha", 1))));
    REQUIRE(brokerJournal.compact(std::vector<JobTable::Job>{getJob("alpha", 1)}));
    REQUIRE(brokerJournal.appendAccepted("alpha", getSubmitBytes(getJob("alpha", 2))));
    REQUIRE(
        brokerJournal.compact(std::vector<JobTable::Job>{getJob("alpha", 1), getJob("alpha", 2)}));
    REQUIRE(brokerJournal.appendFinished(getKey("alpha", 1), JobqDefinitions::JobqStatusType::DONE));
    brokerJournal.close();
    std::vector<MessageJournal::JournalRecord> records;
    size_t skippedByteCount = 0;
    REQUIRE(MessageJournal::readJournalRecords(path, records, skippedByteCount));
    REQUIRE(skippedByteCount == static_cast<size_t>(0));
    REQUIRE(records.size() == static_cast<size_t>(5));
    for (size_t index = 0; index < records.size(); ++index) {
        CAPTURE(index);
        REQUIRE(records[index].sequence == static_cast<uint64_t>(index + 1));
    }
    REQUIRE(records[0].recordType
            == BrokerJournal::fromJournalRecordType(
                BrokerJournal::JournalRecordType::SNAPSHOT_STARTED));
    REQUIRE(records[4].recordType
            == BrokerJournal::fromJournalRecordType(BrokerJournal::JournalRecordType::JOB_FINISHED));
    REQUIRE(records[0].wallTime == mockClock.getWallTime());
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Request with unknown header keys that does not fit beside the identity is kept",
                 "[BrokerJournal][testUnknownKeysFit]")
{
    // the largest payload and an unknown binary key that grows until the request does not fit beside the identity
    const JobTable::Job job = getJob(std::string(JobqSettings::MAXIMUM_PEER_NAME_SIZE, 'c'), 9);
    const std::vector<uint8_t> payload(JobqSettings::MaximumPayloadSize, 0x33);
    std::vector<uint8_t> submitBytes;
    size_t extraSize = 0;
    bool fitting = true;
    while (fitting) {
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeArray(static_cast<uint32_t>(JobqDefinitions::UNNAMED_SUBMIT_FIELD_COUNT));
        messageWriter.writeUint(job.jobId);
        messageWriter.writeMap(3);
        messageWriter.writeString("service");
        messageWriter.writeString("render");
        messageWriter.writeString("priority");
        messageWriter.writeUint(
            JobqDefinitions::fromPriorityType(JobqDefinitions::PriorityType::HIGH));
        messageWriter.writeString("x-newer");
        const std::vector<uint8_t> extraBytes(extraSize, 0x78);
        messageWriter.writeBinary(extraBytes.data(), extraBytes.size());
        messageWriter.writeBinary(payload.data(), payload.size());
        REQUIRE(messageWriter.getValid());
        submitBytes = messageWriter.getBytes();
        MessageWriter::MessageWriter recordWriter;
        recordWriter.writeArray(2);
        recordWriter.writeString(job.clientName);
        recordWriter.writeBinary(submitBytes.data(), submitBytes.size());
        fitting = recordWriter.getValid();
        ++extraSize;
    }
    const JobqMessages::SubmitRequest submitRequest(submitBytes.data(), submitBytes.size());
    REQUIRE(submitRequest.getValid());

    // the record holds the request with its known keys, so the job is not refused and comes back
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(brokerJournal.appendAccepted(job.clientName, submitBytes));
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(journalReplay.skippedByteCount == static_cast<size_t>(0));
    REQUIRE(journalReplay.unfinishedJobs.size() == static_cast<size_t>(1));
    REQUIRE(journalReplay.unfinishedJobs[0].payload == payload);
    REQUIRE(journalReplay.unfinishedJobs[0].jobHeader.priorityType
            == JobqDefinitions::PriorityType::HIGH);
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Journal refuses records that its replay would refuse",
                 "[BrokerJournal][testAppendRefusals]")
{
    // bytes that are not a submit request, and names that are empty or too long
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE_FALSE(brokerJournal.appendAccepted("alpha", std::vector<uint8_t>{0x93, 0x01, 0x02}));
    REQUIRE_FALSE(brokerJournal.appendAccepted("alpha", std::vector<uint8_t>()));
    const std::string longName(JobqSettings::MAXIMUM_PEER_NAME_SIZE + 1, 'w');
    REQUIRE_FALSE(brokerJournal.appendDispatched(getKey("alpha", 1), 1, longName));
    REQUIRE_FALSE(brokerJournal.appendDispatched(getKey("alpha", 1), 1, std::string()));
    REQUIRE_FALSE(brokerJournal.appendRequeued(getKey(std::string(), 1), 1));
    REQUIRE_FALSE(
        brokerJournal.appendFinished(getKey(longName, 1), JobqDefinitions::JobqStatusType::DONE));
    REQUIRE(brokerJournal.getRecordCount() == static_cast<uint64_t>(0));

    // the file holds nothing
    BrokerJournal::JournalReplay otherReplay;
    REQUIRE(replay(path, otherReplay));
    REQUIRE(otherReplay.recordCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Accepted job after a snapshot is a live one whose attempt key is not trusted",
                 "[BrokerJournal][testLiveAfterSnapshot]")
{
    // a snapshot with one job of two attempts, then a request that carries the attempt 7
    JobTable::Job running = getJob("alpha", 1);
    running.attemptCount = 2;
    JobqMessages::JobHeader jobHeader = getJob("beta", 2).jobHeader;
    jobHeader.attempt = 7;
    const JobqMessages::JobMessage jobMessage(2, jobHeader, getJob("beta", 2).payload);
    REQUIRE(jobMessage.getValid());
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(brokerJournal.compact(std::vector<JobTable::Job>{running}));
    REQUIRE(brokerJournal.appendAccepted("beta", jobMessage.getBytes()));
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(getLines(journalReplay) == std::vector<std::string>{"alpha:1:2", "beta:2:0"});
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Deadline far from the clock is cut to a century and does not overflow",
                 "[BrokerJournal][testFarDeadline]")
{
    // deadlines a thousand years ahead and behind
    const std::chrono::milliseconds thousandYears = std::chrono::hours(1000 * 365 * 24);
    const std::chrono::milliseconds century = std::chrono::hours(100 * 365 * 24);
    BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(brokerJournal.appendAccepted("alpha",
                                         getSubmitBytes(
                                             getJob("alpha",
                                                    1,
                                                    JobqDefinitions::PriorityType::NORMAL,
                                                    mockClock.getWallTime() + thousandYears))));
    REQUIRE(brokerJournal.appendAccepted("alpha",
                                         getSubmitBytes(
                                             getJob("alpha",
                                                    2,
                                                    JobqDefinitions::PriorityType::NORMAL,
                                                    mockClock.getWallTime() - thousandYears))));
    REQUIRE(brokerJournal.open(journalReplay));
    REQUIRE(journalReplay.unfinishedJobs.size() == static_cast<size_t>(2));
    REQUIRE(journalReplay.unfinishedJobs[0].deadlineTime == mockClock.getTime() + century);
    REQUIRE(journalReplay.unfinishedJobs[1].deadlineTime == mockClock.getTime() - century);
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Replay of a damaged compacted journal keeps the attempts of its snapshot",
                 "[BrokerJournal][testDamagedSnapshotRewrite]")
{
    // a snapshot of two jobs with attempts, a later job and a torn tail
    std::vector<JobTable::Job> unfinishedJobs;
    unfinishedJobs.push_back(getJob("alpha", 1));
    unfinishedJobs.back().attemptCount = 2;
    unfinishedJobs.push_back(getJob("beta", 2));
    unfinishedJobs.back().attemptCount = 1;
    {
        BrokerJournal::BrokerJournal brokerJournal(mockClock, path, true);
        BrokerJournal::JournalReplay journalReplay;
        REQUIRE(brokerJournal.open(journalReplay));
        REQUIRE(brokerJournal.compact(unfinishedJobs));
        REQUIRE(brokerJournal.appendAccepted("gamma", getSubmitBytes(getJob("gamma", 3))));
    }
    std::vector<uint8_t> bytes = readBytes(path);
    bytes.push_back(0x95);
    bytes.push_back(0x01);
    writeBytes(path, bytes);

    // the journal is written again and the attempts stay, a second start finds it clean
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(replay(path, journalReplay));
    REQUIRE(journalReplay.skippedByteCount == static_cast<size_t>(2));
    REQUIRE(getLines(journalReplay)
            == std::vector<std::string>{"alpha:1:2", "beta:2:1", "gamma:3:0"});
    BrokerJournal::JournalReplay cleanReplay;
    REQUIRE(replay(path, cleanReplay));
    REQUIRE(cleanReplay.skippedByteCount == static_cast<size_t>(0));
    REQUIRE(cleanReplay.recordCount == static_cast<uint64_t>(5));
    REQUIRE(getLines(cleanReplay) == getLines(journalReplay));
}

TEST_CASE_METHOD(TestBrokerJournal,
                 "Journal measures a flush per record against a flush per batch",
                 "[BrokerJournal][testFlushCost]")
{
    // the submit requests of the jobs are ready before the clock runs
    static constexpr uint64_t recordCount = 5000;
    std::vector<std::vector<uint8_t>> submitBytes;
    for (uint64_t jobId = 1; jobId <= recordCount; ++jobId) {
        submitBytes.push_back(getSubmitBytes(getJob("cost", jobId)));
    }

    // append every job on the host clock, a batch journal flushes when its period passed as the broker does
    const HostClock::HostClock hostClock;
    const std::function<std::chrono::milliseconds(bool)> measure =
        [this, &hostClock, &submitBytes](const bool flushEveryRecord) {
            removeFiles();
            BrokerJournal::BrokerJournal brokerJournal(hostClock, path, flushEveryRecord);
            BrokerJournal::JournalReplay journalReplay;
            REQUIRE(brokerJournal.open(journalReplay));
            const std::chrono::milliseconds startTime = hostClock.getTime();
            size_t appendedCount = 0;
            std::for_each(submitBytes.cbegin(),
                          submitBytes.cend(),
                          [&brokerJournal, &hostClock, &appendedCount](
                              const std::vector<uint8_t> &bytes) {
                              // a record counts when it is written and a flush that was due worked
                              const bool appended = brokerJournal.appendAccepted("cost", bytes);
                              const bool flushed = !brokerJournal.getFlushDue(hostClock.getTime())
                                                   || brokerJournal.flush();
                              if (appended && flushed) {
                                  ++appendedCount;
                              }
                          });
            REQUIRE(brokerJournal.flush());
            const std::chrono::milliseconds elapsedTime = hostClock.getTime() - startTime;
            brokerJournal.close();
            REQUIRE(appendedCount == submitBytes.size());
            return elapsedTime;
        };
    const std::chrono::milliseconds recordTime = measure(true);
    const std::chrono::milliseconds batchTime = measure(false);

    // both journals hold every job, the times depend on the machine and are only shown
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(replay(path, journalReplay));
    REQUIRE(journalReplay.unfinishedJobs.size() == static_cast<size_t>(recordCount));
    WARN("flush per record " << recordTime.count() * 1000 / static_cast<int64_t>(recordCount)
                             << " us per record, flush per batch "
                             << batchTime.count() * 1000 / static_cast<int64_t>(recordCount)
                             << " us per record, " << recordCount << " records of "
                             << submitBytes.front().size() << " bytes");
}
