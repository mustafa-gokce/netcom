#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/jobq/include/JobTable.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestJobTable
{
public:
    /*
     * Job table test fixture.
     */
    TestJobTable()
        : retentionPeriod(1000ms)
        , maximumRetainedJobCount(5)
        , firstDispatchId(1000)
        , states({JobqDefinitions::JobStateType::UNKNOWN,
                  JobqDefinitions::JobStateType::QUEUED,
                  JobqDefinitions::JobStateType::RUNNING,
                  JobqDefinitions::JobStateType::DONE,
                  JobqDefinitions::JobStateType::FAILED,
                  JobqDefinitions::JobStateType::DEAD_LETTERED})
    {}
    ~TestJobTable() = default;

    /*
     * Get a new job of a client in the state.
     */
    [[nodiscard]] static JobTable::Job getTestJob(
        const std::string &clientName,
        const uint64_t jobId,
        const JobqDefinitions::JobStateType jobStateType = JobqDefinitions::JobStateType::QUEUED)
    {
        // fill the fields that the broker sets before it adds a job
        JobTable::Job job;
        job.clientName = clientName;
        job.jobId = jobId;
        job.jobHeader.service = "render";
        job.payload = {1, 2, 3, 4};
        job.jobStateType = jobStateType;
        job.acceptedTime = 5ms;
        return job;
    }

    /*
     * Get whether two byte vectors are equal, the test report does not print them.
     */
    [[nodiscard]] static bool getBytesEqual(const std::vector<uint8_t> &first,
                                            const std::vector<uint8_t> &second)
    {
        // compare without printing the bytes
        return first == second;
    }

    /*
     * Get the key of a job.
     */
    [[nodiscard]] static JobTable::JobKey getTestKey(const std::string &clientName,
                                                     const uint64_t jobId)
    {
        // the client name and the job id
        JobTable::JobKey jobKey;
        jobKey.clientName = clientName;
        jobKey.jobId = jobId;
        return jobKey;
    }

    /*
     * Get whether two keys name the same job.
     */
    [[nodiscard]] static bool getKeysEqual(const JobTable::JobKey &first,
                                           const JobTable::JobKey &second)
    {
        // the same client and the same job id
        return first.clientName == second.clientName && first.jobId == second.jobId;
    }

    /*
     * Get whether a state is final.
     */
    [[nodiscard]] static bool isFinalState(const JobqDefinitions::JobStateType jobStateType)
    {
        // DONE, FAILED and DEAD_LETTERED end a job
        return jobStateType == JobqDefinitions::JobStateType::DONE
               || jobStateType == JobqDefinitions::JobStateType::FAILED
               || jobStateType == JobqDefinitions::JobStateType::DEAD_LETTERED;
    }

    // delete copy and move operators
    TestJobTable(const TestJobTable &other) = delete;
    TestJobTable &operator=(const TestJobTable &other) = delete;
    TestJobTable(TestJobTable &&other) noexcept = delete;
    TestJobTable &operator=(TestJobTable &&other) noexcept = delete;

protected:
    const std::chrono::milliseconds retentionPeriod;         // retention of the small table
    const size_t maximumRetainedJobCount;                    // retained jobs of the small table
    const uint64_t firstDispatchId;                          // first dispatch id of the tables
    const std::vector<JobqDefinitions::JobStateType> states; // every state with the unknown one
};

TEST_CASE_METHOD(TestJobTable,
                 "Job state machine allows exactly the documented transitions",
                 "[JobTable][isTransitionAllowed]")
{
    // queued job goes to running or ends
    REQUIRE(JobTable::isTransitionAllowed(JobqDefinitions::JobStateType::QUEUED,
                                          JobqDefinitions::JobStateType::RUNNING));
    REQUIRE(JobTable::isTransitionAllowed(JobqDefinitions::JobStateType::QUEUED,
                                          JobqDefinitions::JobStateType::DONE));
    REQUIRE(JobTable::isTransitionAllowed(JobqDefinitions::JobStateType::QUEUED,
                                          JobqDefinitions::JobStateType::FAILED));
    REQUIRE(JobTable::isTransitionAllowed(JobqDefinitions::JobStateType::QUEUED,
                                          JobqDefinitions::JobStateType::DEAD_LETTERED));

    // running job goes back to the queue or ends
    REQUIRE(JobTable::isTransitionAllowed(JobqDefinitions::JobStateType::RUNNING,
                                          JobqDefinitions::JobStateType::QUEUED));
    REQUIRE(JobTable::isTransitionAllowed(JobqDefinitions::JobStateType::RUNNING,
                                          JobqDefinitions::JobStateType::DONE));
    REQUIRE(JobTable::isTransitionAllowed(JobqDefinitions::JobStateType::RUNNING,
                                          JobqDefinitions::JobStateType::FAILED));
    REQUIRE(JobTable::isTransitionAllowed(JobqDefinitions::JobStateType::RUNNING,
                                          JobqDefinitions::JobStateType::DEAD_LETTERED));

    // no state stays in itself
    REQUIRE_FALSE(JobTable::isTransitionAllowed(JobqDefinitions::JobStateType::QUEUED,
                                                JobqDefinitions::JobStateType::QUEUED));
    REQUIRE_FALSE(JobTable::isTransitionAllowed(JobqDefinitions::JobStateType::RUNNING,
                                                JobqDefinitions::JobStateType::RUNNING));
}

TEST_CASE_METHOD(TestJobTable,
                 "Final and unknown job states go nowhere",
                 "[JobTable][isTransitionAllowed]")
{
    // check every pair that starts in a final or the unknown state
    size_t checkedCount = 0;
    for (size_t current = 0; current < states.size(); ++current) {
        const bool startsFree = states.at(current) == JobqDefinitions::JobStateType::QUEUED
                                || states.at(current) == JobqDefinitions::JobStateType::RUNNING;
        for (size_t next = 0; next < states.size(); ++next) {
            if (!startsFree) {
                REQUIRE_FALSE(JobTable::isTransitionAllowed(states.at(current), states.at(next)));
                ++checkedCount;
            }
        }
    }
    REQUIRE(checkedCount == 4 * states.size());

    // nothing goes to the unknown state
    REQUIRE_FALSE(JobTable::isTransitionAllowed(JobqDefinitions::JobStateType::QUEUED,
                                                JobqDefinitions::JobStateType::UNKNOWN));
    REQUIRE_FALSE(JobTable::isTransitionAllowed(JobqDefinitions::JobStateType::RUNNING,
                                                JobqDefinitions::JobStateType::UNKNOWN));

    // a value outside the enum is no state
    const JobqDefinitions::JobStateType outside = static_cast<JobqDefinitions::JobStateType>(0xFF);
    REQUIRE_FALSE(JobTable::isTransitionAllowed(outside, JobqDefinitions::JobStateType::QUEUED));
    REQUIRE_FALSE(JobTable::isTransitionAllowed(JobqDefinitions::JobStateType::QUEUED, outside));
}

TEST_CASE_METHOD(TestJobTable, "Job table starts empty", "[JobTable][JobTable]")
{
    // check every count and lookup of a new table
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(0));
    for (size_t index = 0; index < states.size(); ++index) {
        REQUIRE(jobTable.getStateCount(states.at(index)) == static_cast<uint64_t>(0));
    }
    REQUIRE(jobTable.getUnfinishedJobs().empty());
    REQUIRE(jobTable.getWorkerJobs("worker").empty());
    REQUIRE(jobTable.getClientUnfinishedCount("client") == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getJobStateType(getTestKey("client", 1))
            == JobqDefinitions::JobStateType::UNKNOWN);
    JobTable::Job job;
    REQUIRE_FALSE(jobTable.getJob(getTestKey("client", 1), job));
    JobTable::JobKey jobKey;
    REQUIRE_FALSE(jobTable.getJobKeyWithDispatchId(firstDispatchId, jobKey));
    REQUIRE(jobTable.removeRetainedJobs(1000000ms) == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobTable, "Job can be added with a dispatch id", "[JobTable][addJob]")
{
    // add two jobs
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.addJob(getTestJob("client-a", 2)));

    // check that the dispatch ids count up from the first one and that the job is stored as given
    JobTable::Job first;
    JobTable::Job second;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), first));
    REQUIRE(jobTable.getJob(getTestKey("client-a", 2), second));
    REQUIRE(first.dispatchId == firstDispatchId);
    REQUIRE(second.dispatchId == firstDispatchId + 1);
    REQUIRE(first.jobStateType == JobqDefinitions::JobStateType::QUEUED);
    REQUIRE(getBytesEqual(first.payload, std::vector<uint8_t>({1, 2, 3, 4})));
    REQUIRE(first.jobHeader.service == "render");
    REQUIRE(first.acceptedTime == 5ms);
    REQUIRE(first.attemptCount == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(2));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::QUEUED)
            == static_cast<uint64_t>(2));

    // the dispatch id resolves to the key
    JobTable::JobKey jobKey;
    REQUIRE(jobTable.getJobKeyWithDispatchId(firstDispatchId + 1, jobKey));
    REQUIRE(getKeysEqual(jobKey, getTestKey("client-a", 2)));
}

TEST_CASE_METHOD(TestJobTable,
                 "Dispatch id of the caller is replaced by the one of the table",
                 "[JobTable][addJob]")
{
    // add a job that carries a dispatch id of its own
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    JobTable::Job job = getTestJob("client-a", 1);
    job.dispatchId = 7;
    REQUIRE(jobTable.addJob(job));

    // check that the table chose the id
    JobTable::Job stored;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), stored));
    REQUIRE(stored.dispatchId == firstDispatchId);
    JobTable::JobKey jobKey;
    REQUIRE_FALSE(jobTable.getJobKeyWithDispatchId(7, jobKey));
}

TEST_CASE_METHOD(TestJobTable,
                 "Two clients may use the same job id",
                 "[JobTable][addJob][getJobKeyWithDispatchId]")
{
    // both clients choose job id 1
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.addJob(getTestJob("client-b", 1)));
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(2));

    // the dispatch ids differ and name the right client
    JobTable::Job clientAJob;
    JobTable::Job clientBJob;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), clientAJob));
    REQUIRE(jobTable.getJob(getTestKey("client-b", 1), clientBJob));
    REQUIRE_FALSE(clientAJob.dispatchId == clientBJob.dispatchId);
    JobTable::JobKey jobKey;
    REQUIRE(jobTable.getJobKeyWithDispatchId(clientBJob.dispatchId, jobKey));
    REQUIRE(jobKey.clientName == "client-b");
    REQUIRE(jobKey.jobId == static_cast<uint64_t>(1));

    // a change of one job leaves the other
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-1", 10ms));
    REQUIRE(jobTable.getJobStateType(getTestKey("client-a", 1))
            == JobqDefinitions::JobStateType::RUNNING);
    REQUIRE(jobTable.getJobStateType(getTestKey("client-b", 1))
            == JobqDefinitions::JobStateType::QUEUED);
    REQUIRE(jobTable.getClientUnfinishedCount("client-a") == static_cast<uint64_t>(1));
    REQUIRE(jobTable.getClientUnfinishedCount("client-b") == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestJobTable, "Existing job key is refused", "[JobTable][addJob]")
{
    // add a job
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));

    // the same key is refused whatever the job carries, and it takes no dispatch id
    JobTable::Job other = getTestJob("client-a", 1);
    other.payload = {9};
    REQUIRE_FALSE(jobTable.addJob(other));
    JobTable::Job stored;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), stored));
    REQUIRE(getBytesEqual(stored.payload, std::vector<uint8_t>({1, 2, 3, 4})));
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(1));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::QUEUED)
            == static_cast<uint64_t>(1));
    REQUIRE(jobTable.addJob(getTestJob("client-a", 2)));
    JobTable::Job next;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 2), next));
    REQUIRE(next.dispatchId == firstDispatchId + 1);
}

TEST_CASE_METHOD(TestJobTable,
                 "Retained finished job is refused as a duplicate",
                 "[JobTable][addJob]")
{
    // finish a job and add its key again, which a resubmission after a failover does
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 1), {7, 7}, 10ms));
    REQUIRE_FALSE(jobTable.addJob(getTestJob("client-a", 1)));
    JobTable::Job stored;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), stored));
    REQUIRE(stored.jobStateType == JobqDefinitions::JobStateType::DONE);
    REQUIRE(getBytesEqual(stored.resultBytes, std::vector<uint8_t>({7, 7})));

    // after the retention the key is free again
    REQUIRE(jobTable.removeRetainedJobs(10ms + retentionPeriod) == static_cast<uint64_t>(1));
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
}

TEST_CASE_METHOD(TestJobTable, "Job without a state is refused", "[JobTable][addJob]")
{
    // the unknown state is no state of the state machine
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE_FALSE(
        jobTable.addJob(getTestJob("client-a", 1, JobqDefinitions::JobStateType::UNKNOWN)));
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::UNKNOWN)
            == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobTable, "Job can be added in the state that it carries", "[JobTable][addJob]")
{
    // a recovered job may run and a finished one may be kept
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    JobTable::Job running = getTestJob("client-a", 1, JobqDefinitions::JobStateType::RUNNING);
    running.workerName = "worker-1";
    REQUIRE(jobTable.addJob(running));
    JobTable::Job done = getTestJob("client-a", 2, JobqDefinitions::JobStateType::DONE);
    done.finishedTime = 20ms;
    REQUIRE(jobTable.addJob(done));

    // the counts and the lists follow the states
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::RUNNING)
            == static_cast<uint64_t>(1));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::DONE) == static_cast<uint64_t>(1));
    REQUIRE(jobTable.getClientUnfinishedCount("client-a") == static_cast<uint64_t>(1));
    REQUIRE(jobTable.getWorkerJobs("worker-1").size() == static_cast<size_t>(1));
    REQUIRE(jobTable.getUnfinishedJobs().size() == static_cast<size_t>(1));

    // the finished job is retained and leaves with its time
    REQUIRE(jobTable.removeRetainedJobs(20ms + retentionPeriod) == static_cast<uint64_t>(1));
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestJobTable, "Queued job can be dispatched", "[JobTable][dispatchJob]")
{
    // dispatch a job
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-1", 250ms));

    // the job runs on the worker for its first attempt
    JobTable::Job job;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), job));
    REQUIRE(job.jobStateType == JobqDefinitions::JobStateType::RUNNING);
    REQUIRE(job.attemptCount == static_cast<uint64_t>(1));
    REQUIRE(job.workerName == "worker-1");
    REQUIRE(job.dispatchedTime == 250ms);
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::QUEUED)
            == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::RUNNING)
            == static_cast<uint64_t>(1));
    REQUIRE(jobTable.getClientUnfinishedCount("client-a") == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestJobTable, "Dispatch is refused outside the queue", "[JobTable][dispatchJob]")
{
    // an unknown job and a running job can not be dispatched
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE_FALSE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-1", 1ms));
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-1", 1ms));
    REQUIRE_FALSE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-2", 2ms));

    // the second dispatch changed nothing
    JobTable::Job job;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), job));
    REQUIRE(job.attemptCount == static_cast<uint64_t>(1));
    REQUIRE(job.workerName == "worker-1");
    REQUIRE(job.dispatchedTime == 1ms);

    // a finished job can not be dispatched either
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 1), {}, 3ms));
    REQUIRE_FALSE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-1", 4ms));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::RUNNING)
            == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobTable, "Running job can be requeued", "[JobTable][requeueJob]")
{
    // dispatch and requeue a job
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-1", 10ms));
    REQUIRE(jobTable.requeueJob(getTestKey("client-a", 1)));

    // the attempt count stays and the worker is gone
    JobTable::Job job;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), job));
    REQUIRE(job.jobStateType == JobqDefinitions::JobStateType::QUEUED);
    REQUIRE(job.attemptCount == static_cast<uint64_t>(1));
    REQUIRE(job.workerName.empty());
    REQUIRE(jobTable.getWorkerJobs("worker-1").empty());
    REQUIRE(jobTable.getClientUnfinishedCount("client-a") == static_cast<uint64_t>(1));

    // the next dispatch is the second attempt
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-2", 20ms));
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), job));
    REQUIRE(job.attemptCount == static_cast<uint64_t>(2));
    REQUIRE(job.workerName == "worker-2");
}

TEST_CASE_METHOD(TestJobTable, "Requeue is refused outside running", "[JobTable][requeueJob]")
{
    // unknown, queued and finished jobs can not be requeued
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE_FALSE(jobTable.requeueJob(getTestKey("client-a", 1)));
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE_FALSE(jobTable.requeueJob(getTestKey("client-a", 1)));
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 1), {}, 1ms));
    REQUIRE_FALSE(jobTable.requeueJob(getTestKey("client-a", 1)));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::DONE) == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestJobTable, "Running job can be finished", "[JobTable][finishJob]")
{
    // finish a running job with an inline result
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-1", 10ms));
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 1), {5, 6, 7}, 30ms));

    // the job keeps its result and its end time
    JobTable::Job job;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), job));
    REQUIRE(job.jobStateType == JobqDefinitions::JobStateType::DONE);
    REQUIRE(job.jobqStatusType == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(getBytesEqual(job.resultBytes, std::vector<uint8_t>({5, 6, 7})));
    REQUIRE(job.finishedTime == 30ms);
    REQUIRE(job.attemptCount == static_cast<uint64_t>(1));
    REQUIRE(jobTable.getClientUnfinishedCount("client-a") == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getWorkerJobs("worker-1").empty());
    REQUIRE(jobTable.getUnfinishedJobs().empty());
}

TEST_CASE_METHOD(TestJobTable,
                 "Queued job is finished by a late result of an earlier attempt",
                 "[JobTable][finishJob]")
{
    // the worker of attempt 1 was lost, the job went back to the queue, then its result arrived
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-1", 10ms));
    REQUIRE(jobTable.requeueJob(getTestKey("client-a", 1)));
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 1), {1}, 20ms));
    REQUIRE(jobTable.getJobStateType(getTestKey("client-a", 1))
            == JobqDefinitions::JobStateType::DONE);

    // a later result finds the job done and is refused
    REQUIRE_FALSE(jobTable.finishJob(getTestKey("client-a", 1), {2}, 30ms));
    JobTable::Job job;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), job));
    REQUIRE(getBytesEqual(job.resultBytes, std::vector<uint8_t>({1})));
    REQUIRE(job.finishedTime == 20ms);
}

TEST_CASE_METHOD(TestJobTable,
                 "Chunked result keeps no bytes against duplicates",
                 "[JobTable][finishJob]")
{
    // a chunked result passes no bytes
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-1", 10ms));
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 1), std::vector<uint8_t>(), 30ms));
    JobTable::Job job;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), job));
    REQUIRE(job.jobStateType == JobqDefinitions::JobStateType::DONE);
    REQUIRE(job.resultBytes.empty());
}

TEST_CASE_METHOD(TestJobTable,
                 "Finished job gives up its payload",
                 "[JobTable][finishJob][failJob][deadLetterJob]")
{
    // end three jobs in the three final states
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    for (uint64_t jobId = 1; jobId <= 3; ++jobId) {
        REQUIRE(jobTable.addJob(getTestJob("client-a", jobId)));
    }
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 1), {}, 1ms));
    REQUIRE(jobTable.failJob(getTestKey("client-a", 2),
                             JobqDefinitions::JobqStatusType::CANCELLED,
                             1ms));
    REQUIRE(jobTable.deadLetterJob(getTestKey("client-a", 3), 1ms));

    // the retained jobs hold no payload, their header stays
    for (uint64_t jobId = 1; jobId <= 3; ++jobId) {
        JobTable::Job job;
        REQUIRE(jobTable.getJob(getTestKey("client-a", jobId), job));
        REQUIRE(job.payload.empty());
        REQUIRE(job.jobHeader.service == "render");
    }
}

TEST_CASE_METHOD(TestJobTable, "Finish is refused for a final job", "[JobTable][finishJob]")
{
    // an unknown job, a failed job and a dead-lettered job do not finish
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE_FALSE(jobTable.finishJob(getTestKey("client-a", 1), {}, 1ms));
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.addJob(getTestJob("client-a", 2)));
    REQUIRE(jobTable.failJob(getTestKey("client-a", 1),
                             JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED,
                             2ms));
    REQUIRE(jobTable.deadLetterJob(getTestKey("client-a", 2), 2ms));
    REQUIRE_FALSE(jobTable.finishJob(getTestKey("client-a", 1), {1}, 3ms));
    REQUIRE_FALSE(jobTable.finishJob(getTestKey("client-a", 2), {1}, 3ms));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::DONE) == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::FAILED)
            == static_cast<uint64_t>(1));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::DEAD_LETTERED)
            == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestJobTable, "Job can be failed with a reason", "[JobTable][failJob]")
{
    // fail a queued and a running job
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.addJob(getTestJob("client-a", 2)));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 2), "worker-1", 5ms));
    REQUIRE(jobTable.failJob(getTestKey("client-a", 1),
                             JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED,
                             40ms));
    REQUIRE(jobTable.failJob(getTestKey("client-a", 2),
                             JobqDefinitions::JobqStatusType::WORKER_FAILED,
                             50ms));

    // the reasons and the end times are recorded
    JobTable::Job first;
    JobTable::Job second;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), first));
    REQUIRE(jobTable.getJob(getTestKey("client-a", 2), second));
    REQUIRE(first.jobStateType == JobqDefinitions::JobStateType::FAILED);
    REQUIRE(first.jobqStatusType == JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED);
    REQUIRE(first.finishedTime == 40ms);
    REQUIRE(second.jobqStatusType == JobqDefinitions::JobqStatusType::WORKER_FAILED);
    REQUIRE(second.finishedTime == 50ms);
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::FAILED)
            == static_cast<uint64_t>(2));
    REQUIRE(jobTable.getClientUnfinishedCount("client-a") == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getWorkerJobs("worker-1").empty());

    // a failed job fails no more
    REQUIRE_FALSE(jobTable.failJob(getTestKey("client-a", 1),
                                   JobqDefinitions::JobqStatusType::CANCELLED,
                                   60ms));
    REQUIRE_FALSE(jobTable.failJob(getTestKey("client-a", 9),
                                   JobqDefinitions::JobqStatusType::CANCELLED,
                                   60ms));
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), first));
    REQUIRE(first.jobqStatusType == JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED);
}

TEST_CASE_METHOD(TestJobTable, "Job can be dead-lettered", "[JobTable][deadLetterJob]")
{
    // use the attempts of a job and quarantine it
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    for (uint32_t attempt = 1; attempt <= 3; ++attempt) {
        REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-1", 10ms));
        if (attempt < static_cast<uint64_t>(3)) {
            REQUIRE(jobTable.requeueJob(getTestKey("client-a", 1)));
        }
    }
    REQUIRE(jobTable.deadLetterJob(getTestKey("client-a", 1), 99ms));

    // the job records the quarantine and its attempts
    JobTable::Job job;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), job));
    REQUIRE(job.jobStateType == JobqDefinitions::JobStateType::DEAD_LETTERED);
    REQUIRE(job.jobqStatusType == JobqDefinitions::JobqStatusType::DEAD_LETTERED);
    REQUIRE(job.attemptCount == static_cast<uint64_t>(3));
    REQUIRE(job.finishedTime == 99ms);
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::DEAD_LETTERED)
            == static_cast<uint64_t>(1));
    REQUIRE_FALSE(jobTable.deadLetterJob(getTestKey("client-a", 1), 100ms));
    REQUIRE_FALSE(jobTable.deadLetterJob(getTestKey("client-a", 2), 100ms));
}

TEST_CASE_METHOD(TestJobTable,
                 "Finished job leaves the table when its retention ends",
                 "[JobTable][removeRetainedJobs]")
{
    // finish a job at 100 ms
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 1), {1}, 100ms));
    JobTable::Job job;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), job));

    // one millisecond before the end of the retention it stays
    REQUIRE(jobTable.removeRetainedJobs(100ms + retentionPeriod - 1ms) == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(1));

    // at the end it goes with its dispatch id
    REQUIRE(jobTable.removeRetainedJobs(100ms + retentionPeriod) == static_cast<uint64_t>(1));
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::DONE) == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getJobStateType(getTestKey("client-a", 1))
            == JobqDefinitions::JobStateType::UNKNOWN);
    JobTable::JobKey jobKey;
    REQUIRE_FALSE(jobTable.getJobKeyWithDispatchId(job.dispatchId, jobKey));
    REQUIRE(jobTable.removeRetainedJobs(100ms + retentionPeriod * 2) == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobTable, "Unfinished jobs are never removed", "[JobTable][removeRetainedJobs]")
{
    // queued and running jobs of a table that is far past every retention
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.addJob(getTestJob("client-a", 2)));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 2), "worker-1", 1ms));
    REQUIRE(jobTable.removeRetainedJobs(std::chrono::milliseconds::max())
            == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(2));
    REQUIRE(jobTable.getUnfinishedJobs().size() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestJobTable,
                 "Oldest finished jobs go first above the retained count",
                 "[JobTable][removeRetainedJobs]")
{
    // finish 8 jobs inside one retention period, the table keeps 5
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    for (uint64_t jobId = 1; jobId <= 8; ++jobId) {
        REQUIRE(jobTable.addJob(getTestJob("client-a", jobId)));
    }
    for (uint64_t jobId = 1; jobId <= 8; ++jobId) {
        REQUIRE(jobTable.finishJob(getTestKey("client-a", jobId),
                                   {},
                                   std::chrono::milliseconds(static_cast<int64_t>(jobId))));
    }
    REQUIRE(jobTable.removeRetainedJobs(10ms) == static_cast<uint64_t>(3));

    // the three oldest are gone, the newest five stay
    for (uint64_t jobId = 1; jobId <= 3; ++jobId) {
        REQUIRE(jobTable.getJobStateType(getTestKey("client-a", jobId))
                == JobqDefinitions::JobStateType::UNKNOWN);
    }
    for (uint64_t jobId = 4; jobId <= 8; ++jobId) {
        REQUIRE(jobTable.getJobStateType(getTestKey("client-a", jobId))
                == JobqDefinitions::JobStateType::DONE);
    }
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(5));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::DONE) == static_cast<uint64_t>(5));
}

TEST_CASE_METHOD(TestJobTable,
                 "Retained count does not count unfinished jobs",
                 "[JobTable][removeRetainedJobs]")
{
    // twenty unfinished jobs and five finished ones are within the bounds
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    for (uint64_t jobId = 1; jobId <= 25; ++jobId) {
        REQUIRE(jobTable.addJob(getTestJob("client-a", jobId)));
    }
    for (uint64_t jobId = 1; jobId <= 5; ++jobId) {
        REQUIRE(jobTable.finishJob(getTestKey("client-a", jobId), {}, 1ms));
    }
    REQUIRE(jobTable.removeRetainedJobs(2ms) == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(25));
}

TEST_CASE_METHOD(TestJobTable,
                 "Removal frees the dispatch ids and the client maps",
                 "[JobTable][removeRetainedJobs]")
{
    // finish the jobs of two clients and let them go
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    std::vector<uint64_t> dispatchIds;
    for (uint64_t jobId = 1; jobId <= 3; ++jobId) {
        REQUIRE(jobTable.addJob(getTestJob("client-a", jobId)));
        REQUIRE(jobTable.addJob(getTestJob("client-b", jobId)));
    }
    for (uint64_t jobId = 1; jobId <= 3; ++jobId) {
        JobTable::Job job;
        REQUIRE(jobTable.getJob(getTestKey("client-a", jobId), job));
        dispatchIds.push_back(job.dispatchId);
        REQUIRE(jobTable.getJob(getTestKey("client-b", jobId), job));
        dispatchIds.push_back(job.dispatchId);
        REQUIRE(jobTable.finishJob(getTestKey("client-a", jobId), {}, 10ms));
        REQUIRE(jobTable.failJob(getTestKey("client-b", jobId),
                                 JobqDefinitions::JobqStatusType::CANCELLED,
                                 10ms));
    }
    REQUIRE(jobTable.removeRetainedJobs(10ms + retentionPeriod) == static_cast<uint64_t>(6));

    // nothing of the jobs is left
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::DONE) == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::FAILED)
            == static_cast<uint64_t>(0));
    for (size_t index = 0; index < dispatchIds.size(); ++index) {
        JobTable::JobKey jobKey;
        REQUIRE_FALSE(jobTable.getJobKeyWithDispatchId(dispatchIds.at(index), jobKey));
    }

    // a new job of a removed client takes a dispatch id that was never used
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    JobTable::Job job;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), job));
    REQUIRE(job.dispatchId == firstDispatchId + 6);
}

TEST_CASE_METHOD(TestJobTable,
                 "Removal of retained jobs handles a time before the end",
                 "[JobTable][removeRetainedJobs]")
{
    // a clock that stands still or is read earlier removes nothing
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 1), {}, 500ms));
    REQUIRE(jobTable.removeRetainedJobs(0ms) == static_cast<uint64_t>(0));
    REQUIRE(jobTable.removeRetainedJobs(500ms) == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestJobTable,
                 "Workers get their running jobs in the order of their dispatch",
                 "[JobTable][getWorkerJobs]")
{
    // add four jobs and dispatch them in another order than they were added
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    for (uint64_t jobId = 1; jobId <= 4; ++jobId) {
        REQUIRE(jobTable.addJob(getTestJob("client-a", jobId)));
    }
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 3), "worker-1", 1ms));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-1", 1ms));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 4), "worker-2", 1ms));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 2), "worker-1", 1ms));

    // the list follows the dispatch, not the job id, and holds only the jobs of the worker
    const std::vector<JobTable::JobKey> workerJobs = jobTable.getWorkerJobs("worker-1");
    REQUIRE(workerJobs.size() == static_cast<size_t>(3));
    REQUIRE(workerJobs.at(0).jobId == static_cast<uint64_t>(3));
    REQUIRE(workerJobs.at(1).jobId == static_cast<uint64_t>(1));
    REQUIRE(workerJobs.at(2).jobId == static_cast<uint64_t>(2));
    REQUIRE(jobTable.getWorkerJobs("worker-2").size() == static_cast<size_t>(1));
    REQUIRE(jobTable.getWorkerJobs("worker-3").empty());

    // a requeued job goes to the end of the order when it runs again
    REQUIRE(jobTable.requeueJob(getTestKey("client-a", 3)));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 3), "worker-1", 2ms));
    const std::vector<JobTable::JobKey> again = jobTable.getWorkerJobs("worker-1");
    REQUIRE(again.size() == static_cast<size_t>(3));
    REQUIRE(again.at(0).jobId == static_cast<uint64_t>(1));
    REQUIRE(again.at(1).jobId == static_cast<uint64_t>(2));
    REQUIRE(again.at(2).jobId == static_cast<uint64_t>(3));

    // a finished job leaves the list
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 1), {}, 3ms));
    REQUIRE(jobTable.getWorkerJobs("worker-1").size() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestJobTable, "Workers get the jobs of every client", "[JobTable][getWorkerJobs]")
{
    // two clients with the same job id on one worker
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    REQUIRE(jobTable.addJob(getTestJob("client-b", 1)));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-b", 1), "worker-1", 1ms));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 1), "worker-1", 1ms));
    const std::vector<JobTable::JobKey> workerJobs = jobTable.getWorkerJobs("worker-1");
    REQUIRE(workerJobs.size() == static_cast<size_t>(2));
    REQUIRE(workerJobs.at(0).clientName == "client-b");
    REQUIRE(workerJobs.at(1).clientName == "client-a");
}

TEST_CASE_METHOD(TestJobTable,
                 "Unfinished jobs are listed in the order of their acceptance",
                 "[JobTable][getUnfinishedJobs]")
{
    // add five jobs and end two of them
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-b", 9)));
    REQUIRE(jobTable.addJob(getTestJob("client-a", 5)));
    REQUIRE(jobTable.addJob(getTestJob("client-c", 1)));
    REQUIRE(jobTable.addJob(getTestJob("client-a", 2)));
    REQUIRE(jobTable.addJob(getTestJob("client-b", 1)));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-c", 1), "worker-1", 1ms));
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 5), {}, 2ms));
    REQUIRE(jobTable.failJob(getTestKey("client-b", 1),
                             JobqDefinitions::JobqStatusType::CANCELLED,
                             2ms));

    // queued and running jobs stay in the order of their dispatch ids
    const std::vector<JobTable::JobKey> unfinished = jobTable.getUnfinishedJobs();
    REQUIRE(unfinished.size() == static_cast<size_t>(3));
    REQUIRE(getKeysEqual(unfinished.at(0), getTestKey("client-b", 9)));
    REQUIRE(getKeysEqual(unfinished.at(1), getTestKey("client-c", 1)));
    REQUIRE(getKeysEqual(unfinished.at(2), getTestKey("client-a", 2)));
}

TEST_CASE_METHOD(TestJobTable,
                 "Client count holds the queued and running jobs only",
                 "[JobTable][getClientUnfinishedCount]")
{
    // a client with a queued, a running, a finished and a failed job
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    for (uint64_t jobId = 1; jobId <= 4; ++jobId) {
        REQUIRE(jobTable.addJob(getTestJob("client-a", jobId)));
    }
    REQUIRE(jobTable.addJob(getTestJob("client-b", 1)));
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 2), "worker-1", 1ms));
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 3), {}, 2ms));
    REQUIRE(jobTable.failJob(getTestKey("client-a", 4),
                             JobqDefinitions::JobqStatusType::CANCELLED,
                             2ms));

    // the retained jobs are not counted
    REQUIRE(jobTable.getClientUnfinishedCount("client-a") == static_cast<uint64_t>(2));
    REQUIRE(jobTable.getClientUnfinishedCount("client-b") == static_cast<uint64_t>(1));
    REQUIRE(jobTable.getClientUnfinishedCount("client-c") == static_cast<uint64_t>(0));
    REQUIRE(jobTable.getJobCount() == static_cast<uint64_t>(5));

    // the count follows a requeue and an end
    REQUIRE(jobTable.requeueJob(getTestKey("client-a", 2)));
    REQUIRE(jobTable.getClientUnfinishedCount("client-a") == static_cast<uint64_t>(2));
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 2), {}, 3ms));
    REQUIRE(jobTable.finishJob(getTestKey("client-a", 1), {}, 3ms));
    REQUIRE(jobTable.getClientUnfinishedCount("client-a") == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobTable, "Job is handed out as a copy", "[JobTable][getJob]")
{
    // change the copy
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstDispatchId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", 1)));
    JobTable::Job job;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), job));
    job.jobStateType = JobqDefinitions::JobStateType::DONE;
    job.payload.clear();

    // the table still holds the job as it was
    JobTable::Job stored;
    REQUIRE(jobTable.getJob(getTestKey("client-a", 1), stored));
    REQUIRE(stored.jobStateType == JobqDefinitions::JobStateType::QUEUED);
    REQUIRE(stored.payload.size() == static_cast<size_t>(4));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::QUEUED)
            == static_cast<uint64_t>(1));

    // a job of another client with the same id is not found
    REQUIRE_FALSE(jobTable.getJob(getTestKey("client-b", 1), stored));
    REQUIRE_FALSE(jobTable.getJob(getTestKey("client-a", 2), stored));
}

TEST_CASE_METHOD(TestJobTable,
                 "Dispatch ids start at the first one that the broker gives",
                 "[JobTable][JobTable]")
{
    // a broker takes the first id from its start time shifted left by 20 bits
    const uint64_t startTime = 1767225600123;
    const uint64_t firstId = startTime << 20;
    JobTable::JobTable jobTable(maximumRetainedJobCount, retentionPeriod, firstId);
    REQUIRE(jobTable.addJob(getTestJob("client-a", std::numeric_limits<uint64_t>::max())));
    REQUIRE(jobTable.addJob(getTestJob("client-a", 0)));
    JobTable::Job job;
    REQUIRE(jobTable.getJob(getTestKey("client-a", std::numeric_limits<uint64_t>::max()), job));
    REQUIRE(job.dispatchId == firstId);
    REQUIRE(jobTable.getJob(getTestKey("client-a", 0), job));
    REQUIRE(job.dispatchId == firstId + 1);

    // job ids at both ends of the range are ordinary keys
    JobTable::JobKey jobKey;
    REQUIRE(jobTable.getJobKeyWithDispatchId(firstId, jobKey));
    REQUIRE(jobKey.jobId == std::numeric_limits<uint64_t>::max());
    REQUIRE(jobTable.dispatchJob(getTestKey("client-a", 0), "worker-1", 1ms));
    REQUIRE(
        jobTable.finishJob(getTestKey("client-a", std::numeric_limits<uint64_t>::max()), {}, 1ms));
}

TEST_CASE_METHOD(TestJobTable,
                 "Random operations keep the job table consistent",
                 "[JobTable][property]")
{
    // a table of 3 clients with 24 job ids each, 2 workers and a model of every key
    static constexpr size_t jobIdCount = 24;
    static constexpr size_t stepCount = 10000;
    static constexpr size_t retainedMaximum = 10;
    const std::vector<std::string> clients = {"client-a", "client-b", "client-c"};
    const std::vector<std::string> workerNames = {"worker-1", "worker-2"};
    const std::chrono::milliseconds retention = 1200ms;
    const size_t keyCount = clients.size() * jobIdCount;
    JobTable::JobTable jobTable(retainedMaximum, retention, firstDispatchId);
    std::vector<JobqDefinitions::JobStateType> modelStates(keyCount,
                                                           JobqDefinitions::JobStateType::UNKNOWN);
    std::vector<JobqDefinitions::JobStateType> observedStates(keyCount,
                                                              JobqDefinitions::JobStateType::UNKNOWN);
    std::vector<std::chrono::milliseconds> modelEnds(keyCount, 0ms);
    std::vector<uint32_t> modelAttempts(keyCount, 0);
    std::vector<std::string> modelWorkers(keyCount);
    std::vector<uint64_t> modelDispatchIds(keyCount, 0);
    std::vector<uint64_t> modelDispatchSequences(keyCount, 0);
    std::set<uint64_t> usedDispatchIds;
    std::mt19937 engine(20261207);
    std::chrono::milliseconds currentTime = 0ms;
    uint64_t addedCount = 0;
    uint64_t dispatchSequence = 0;
    size_t legalCount = 0;
    size_t illegalCount = 0;
    size_t removedCount = 0;
    size_t agedRemovedCount = 0;
    size_t boundRemovedCount = 0;

    // the model index of a key: the clients in order, the job ids of a client in order
    const auto getKeyIndex = [&clients](const JobTable::JobKey &jobKey) {
        // find the client, then step to the job id
        const std::vector<std::string>::const_iterator clientIterator = std::find(clients.cbegin(),
                                                                                  clients.cend(),
                                                                                  jobKey.clientName);
        return static_cast<size_t>(clientIterator - clients.cbegin()) * jobIdCount
               + static_cast<size_t>(jobKey.jobId);
    };

    // every property that does not hold is counted, the first step that broke one is kept
    size_t firstBrokenStep = stepCount;
    size_t legalityBrokenCount = 0;
    size_t jobBrokenCount = 0;
    size_t transitionBrokenCount = 0;
    size_t countBrokenCount = 0;
    size_t dispatchBrokenCount = 0;
    size_t retentionBrokenCount = 0;
    const auto countBroken =
        [&firstBrokenStep](const bool holds, const size_t step, size_t &brokenCount) {
            // count a property that does not hold
            if (!holds) {
                firstBrokenStep = std::min(firstBrokenStep, step);
                ++brokenCount;
            }
        };

    // one random operation per step, then every property
    for (size_t step = 0; step < stepCount; ++step) {
        // pick an operation, a key, a worker and the time that passed
        const size_t clientIndex = engine() % clients.size();
        const uint64_t jobId = engine() % jobIdCount;
        const size_t keyIndex = clientIndex * jobIdCount + static_cast<size_t>(jobId);
        const JobTable::JobKey jobKey = getTestKey(clients.at(clientIndex), jobId);
        const std::string &workerName = workerNames.at(engine() % workerNames.size());
        const size_t operation = engine() % 8;
        currentTime += std::chrono::milliseconds(static_cast<int64_t>(engine() % 20));
        const JobqDefinitions::JobStateType modelState = modelStates.at(keyIndex);
        const std::vector<uint8_t> resultBytes = jobId % 2 == 0 ? std::vector<uint8_t>({1, 2})
                                                                : std::vector<uint8_t>();

        // the table must agree with the model on whether the operation is legal
        const bool unfinished = modelState == JobqDefinitions::JobStateType::QUEUED
                                || modelState == JobqDefinitions::JobStateType::RUNNING;
        bool expected = true;
        bool actual = true;
        size_t removedNow = 0;
        JobqDefinitions::JobStateType nextState = modelState;
        if (operation == 0) {
            expected = modelState == JobqDefinitions::JobStateType::UNKNOWN;
            actual = jobTable.addJob(getTestJob(clients.at(clientIndex), jobId));
            nextState = JobqDefinitions::JobStateType::QUEUED;
        } else if (operation == 1 || operation == 2) {
            expected = modelState == JobqDefinitions::JobStateType::QUEUED;
            actual = jobTable.dispatchJob(jobKey, workerName, currentTime);
            nextState = JobqDefinitions::JobStateType::RUNNING;
        } else if (operation == 3) {
            expected = modelState == JobqDefinitions::JobStateType::RUNNING;
            actual = jobTable.requeueJob(jobKey);
            nextState = JobqDefinitions::JobStateType::QUEUED;
        } else if (operation == 4) {
            expected = unfinished;
            actual = jobTable.finishJob(jobKey, resultBytes, currentTime);
            nextState = JobqDefinitions::JobStateType::DONE;
        } else if (operation == 5) {
            expected = unfinished;
            actual = jobTable.failJob(jobKey,
                                      JobqDefinitions::JobqStatusType::WORKER_FAILED,
                                      currentTime);
            nextState = JobqDefinitions::JobStateType::FAILED;
        } else if (operation == 6) {
            expected = unfinished;
            actual = jobTable.deadLetterJob(jobKey, currentTime);
            nextState = JobqDefinitions::JobStateType::DEAD_LETTERED;
        } else {
            removedNow = jobTable.removeRetainedJobs(currentTime);
            removedCount += removedNow;
        }
        countBroken(actual == expected, step, legalityBrokenCount);

        // a legal operation moves the model along
        if (operation != 7 && actual) {
            modelStates.at(keyIndex) = nextState;
            ++legalCount;
        } else if (operation != 7) {
            ++illegalCount;
        }
        if (operation == 0 && actual) {
            JobTable::Job job;
            const bool found = jobTable.getJob(jobKey, job);
            countBroken(found && job.dispatchId == firstDispatchId + addedCount,
                        step,
                        dispatchBrokenCount);
            countBroken(usedDispatchIds.insert(job.dispatchId).second, step, dispatchBrokenCount);
            modelAttempts.at(keyIndex) = 0;
            modelWorkers.at(keyIndex).clear();
            modelDispatchIds.at(keyIndex) = job.dispatchId;
            ++addedCount;
        }
        if ((operation == 1 || operation == 2) && actual) {
            ++modelAttempts.at(keyIndex);
            modelWorkers.at(keyIndex) = workerName;
            modelDispatchSequences.at(keyIndex) = dispatchSequence;
            ++dispatchSequence;
        }
        if (operation == 3 && actual) {
            modelWorkers.at(keyIndex).clear();
        }
        if (operation >= 4 && operation <= 6 && actual) {
            modelEnds.at(keyIndex) = currentTime;
        }

        // compare every key of the table with the model
        std::map<JobqDefinitions::JobStateType, size_t> recount;
        std::map<std::string, size_t> clientRecount;
        std::set<uint64_t> liveDispatchIds;
        size_t liveCount = 0;
        size_t finishedCount = 0;
        size_t vanishedCount = 0;
        size_t youngVanishedCount = 0;
        for (size_t entryIndex = 0; entryIndex < keyCount; ++entryIndex) {
            const std::string &entryClient = clients.at(entryIndex / jobIdCount);
            const JobTable::JobKey entryKey = getTestKey(entryClient, entryIndex % jobIdCount);
            const JobqDefinitions::JobStateType entryModelState = modelStates.at(entryIndex);
            const JobqDefinitions::JobStateType previousState = observedStates.at(entryIndex);
            const JobqDefinitions::JobStateType observedState = jobTable.getJobStateType(entryKey);
            observedStates.at(entryIndex) = observedState;

            // a state changes only by the operation on its key, a removal or the state machine
            const bool added = previousState == JobqDefinitions::JobStateType::UNKNOWN
                               && observedState == JobqDefinitions::JobStateType::QUEUED
                               && operation == 0 && entryIndex == keyIndex;
            const bool removed = isFinalState(previousState)
                                 && observedState == JobqDefinitions::JobStateType::UNKNOWN
                                 && operation == 7;
            const bool moved = entryIndex == keyIndex
                               && JobTable::isTransitionAllowed(previousState, observedState);
            countBroken(previousState == observedState || added || removed || moved,
                        step,
                        transitionBrokenCount);

            // a removed job was final and its dispatch id names nothing any more
            if (entryModelState != JobqDefinitions::JobStateType::UNKNOWN
                && observedState == JobqDefinitions::JobStateType::UNKNOWN) {
                JobTable::JobKey resolvedKey;
                countBroken(isFinalState(entryModelState) && operation == 7,
                            step,
                            retentionBrokenCount);
                countBroken(!jobTable.getJobKeyWithDispatchId(modelDispatchIds.at(entryIndex),
                                                              resolvedKey),
                            step,
                            dispatchBrokenCount);
                if (currentTime - modelEnds.at(entryIndex) < retention) {
                    ++youngVanishedCount;
                    ++boundRemovedCount;
                } else {
                    ++agedRemovedCount;
                }
                modelStates.at(entryIndex) = JobqDefinitions::JobStateType::UNKNOWN;
                ++vanishedCount;
                continue;
            }

            // the table holds the jobs of the model and no other
            JobTable::Job job;
            if (!jobTable.getJob(entryKey, job)) {
                countBroken(entryModelState == JobqDefinitions::JobStateType::UNKNOWN,
                            step,
                            jobBrokenCount);
                continue;
            }
            countBroken(job.jobStateType == entryModelState && job.clientName == entryClient
                            && job.jobId == entryKey.jobId
                            && job.attemptCount == modelAttempts.at(entryIndex),
                        step,
                        jobBrokenCount);
            ++recount[job.jobStateType];
            ++liveCount;

            // a finished job keeps its end and an inline result, an unfinished one its payload and worker
            if (isFinalState(job.jobStateType)) {
                const std::vector<uint8_t> keptBytes
                    = job.jobStateType == JobqDefinitions::JobStateType::DONE && job.jobId % 2 == 0
                          ? std::vector<uint8_t>({1, 2})
                          : std::vector<uint8_t>();
                countBroken(job.finishedTime == modelEnds.at(entryIndex) && job.payload.empty()
                                && getBytesEqual(job.resultBytes, keptBytes),
                            step,
                            jobBrokenCount);
                countBroken(operation != 7 || currentTime - job.finishedTime < retention,
                            step,
                            retentionBrokenCount);
                ++finishedCount;
            } else {
                countBroken(getBytesEqual(job.payload, std::vector<uint8_t>({1, 2, 3, 4}))
                                && job.workerName == modelWorkers.at(entryIndex),
                            step,
                            jobBrokenCount);
                ++clientRecount[job.clientName];
            }

            // the dispatch id is the one of the addition, unique and resolves to the key
            JobTable::JobKey resolvedKey;
            countBroken(job.dispatchId == modelDispatchIds.at(entryIndex)
                            && liveDispatchIds.insert(job.dispatchId).second
                            && jobTable.getJobKeyWithDispatchId(job.dispatchId, resolvedKey)
                            && getKeysEqual(resolvedKey, entryKey),
                        step,
                        dispatchBrokenCount);
        }

        // the counts equal a recount
        countBroken(jobTable.getJobCount() == liveCount, step, countBrokenCount);
        for (size_t index = 0; index < states.size(); ++index) {
            const JobqDefinitions::JobStateType jobStateType = states.at(index);
            countBroken(jobTable.getStateCount(jobStateType) == recount[jobStateType],
                        step,
                        countBrokenCount);
        }
        for (size_t index = 0; index < clients.size(); ++index) {
            const std::string &clientName = clients.at(index);
            countBroken(jobTable.getClientUnfinishedCount(clientName) == clientRecount[clientName],
                        step,
                        countBrokenCount);
        }

        // the unfinished jobs come in the order of their acceptance
        const std::vector<JobTable::JobKey> unfinishedJobs = jobTable.getUnfinishedJobs();
        countBroken(unfinishedJobs.size()
                        == recount[JobqDefinitions::JobStateType::QUEUED]
                               + recount[JobqDefinitions::JobStateType::RUNNING],
                    step,
                    countBrokenCount);
        for (size_t index = 0; index < unfinishedJobs.size(); ++index) {
            const size_t entryIndex = getKeyIndex(unfinishedJobs.at(index));
            const bool ordered = index == 0
                                 || modelDispatchIds.at(entryIndex) > modelDispatchIds.at(
                                        getKeyIndex(unfinishedJobs.at(index - 1)));
            countBroken(ordered
                            && (modelStates.at(entryIndex) == JobqDefinitions::JobStateType::QUEUED
                                || modelStates.at(entryIndex)
                                       == JobqDefinitions::JobStateType::RUNNING),
                        step,
                        dispatchBrokenCount);
        }

        // the running jobs of a worker come in the order of their dispatch
        size_t workerRunningCount = 0;
        for (size_t workerIndex = 0; workerIndex < workerNames.size(); ++workerIndex) {
            const std::vector<JobTable::JobKey> workerJobs = jobTable.getWorkerJobs(
                workerNames.at(workerIndex));
            for (size_t index = 0; index < workerJobs.size(); ++index) {
                const size_t entryIndex = getKeyIndex(workerJobs.at(index));
                const bool ordered = index == 0
                                     || modelDispatchSequences.at(entryIndex)
                                            > modelDispatchSequences.at(
                                                getKeyIndex(workerJobs.at(index - 1)));
                countBroken(ordered
                                && modelStates.at(entryIndex)
                                       == JobqDefinitions::JobStateType::RUNNING
                                && modelWorkers.at(entryIndex) == workerNames.at(workerIndex),
                            step,
                            dispatchBrokenCount);
            }
            workerRunningCount += workerJobs.size();
        }
        countBroken(workerRunningCount == recount[JobqDefinitions::JobStateType::RUNNING],
                    step,
                    countBrokenCount);

        // a removal reports what it removed, keeps the count bound and drops a young job only for it
        countBroken(removedNow == vanishedCount, step, retentionBrokenCount);
        countBroken(operation != 7 || finishedCount <= retainedMaximum, step, retentionBrokenCount);
        countBroken(youngVanishedCount == 0 || finishedCount == retainedMaximum,
                    step,
                    retentionBrokenCount);
    }

    // every property held at every step
    CAPTURE(firstBrokenStep);
    REQUIRE(legalityBrokenCount == static_cast<size_t>(0));
    REQUIRE(jobBrokenCount == static_cast<size_t>(0));
    REQUIRE(transitionBrokenCount == static_cast<size_t>(0));
    REQUIRE(countBrokenCount == static_cast<size_t>(0));
    REQUIRE(dispatchBrokenCount == static_cast<size_t>(0));
    REQUIRE(retentionBrokenCount == static_cast<size_t>(0));

    // the run did what it was meant to
    REQUIRE(legalCount > static_cast<size_t>(1000));
    REQUIRE(illegalCount > static_cast<size_t>(1000));
    REQUIRE(removedCount > static_cast<size_t>(100));
    REQUIRE(agedRemovedCount > static_cast<size_t>(100));
    REQUIRE(boundRemovedCount > static_cast<size_t>(100));
    REQUIRE(addedCount > static_cast<uint64_t>(100));
    REQUIRE(usedDispatchIds.size() == addedCount);

    // far in the future only the unfinished jobs are left and the memory of the others is free
    const size_t unfinishedBefore = jobTable.getUnfinishedJobs().size();
    const size_t removedAtEnd = jobTable.removeRetainedJobs(currentTime + 10 * retention);
    REQUIRE(removedAtEnd <= retainedMaximum);
    REQUIRE(jobTable.getJobCount() == unfinishedBefore);
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::DONE) == static_cast<size_t>(0));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::FAILED) == static_cast<size_t>(0));
    REQUIRE(jobTable.getStateCount(JobqDefinitions::JobStateType::DEAD_LETTERED)
            == static_cast<size_t>(0));
}
