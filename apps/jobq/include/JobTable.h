#ifndef NETCOM_JOB_TABLE_H
#define NETCOM_JOB_TABLE_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

#include "../include/JobqDefinitions.h"
#include "../include/JobqMessages.h"

namespace netcom::JobTable {

/*
 * Identity of a job at the broker, the client identity and the job id that the client chose.
 */
struct JobKey
{
    std::string clientName; // identity of the client that submitted the job
    uint64_t jobId = 0;     // job id of the client
};

/*
 * Job that the broker keeps from its acceptance until its retention ends.
 */
struct Job
{
    std::string clientName;            // identity of the client that submitted the job
    uint64_t jobId = 0;                // job id of the client
    uint64_t dispatchId = 0;           // id of the job at the workers
    JobqMessages::JobHeader jobHeader; // header of the job as the client sent it
    std::vector<uint8_t> payload;      // opaque payload of the job
    JobqDefinitions::JobStateType jobStateType
        = JobqDefinitions::JobStateType::QUEUED; // state of the job
    JobqDefinitions::JobqStatusType jobqStatusType
        = JobqDefinitions::JobqStatusType::UNKNOWN; // outcome of a finished job
    uint32_t attemptCount = 0;                      // attempts that went to a worker
    std::string workerName;                         // worker of the running attempt
    std::chrono::milliseconds acceptedTime
        = std::chrono::milliseconds::zero(); // steady time of the acceptance
    std::chrono::milliseconds deadlineTime
        = std::chrono::milliseconds::zero(); // steady time of the deadline, zero for none
    std::chrono::milliseconds dispatchedTime
        = std::chrono::milliseconds::zero(); // steady time of the last dispatch
    std::chrono::milliseconds finishedTime
        = std::chrono::milliseconds::zero(); // steady time of the end, the start of the retention
    std::vector<uint8_t> resultBytes;        // bytes of an inline result kept against duplicates
};

/*
 * Get whether the job state machine allows a change from one state to another.
 * QUEUED goes to RUNNING, DONE, FAILED or DEAD_LETTERED, RUNNING to QUEUED, DONE, FAILED or DEAD_LETTERED.
 * DONE, FAILED and DEAD_LETTERED are final.
 */
[[nodiscard]] bool isTransitionAllowed(JobqDefinitions::JobStateType currentJobStateType,
                                       JobqDefinitions::JobStateType nextJobStateType);

class JobTable final
{
public:
    /*
     * Jobs of a broker by client identity and job id, with the job state machine as the only way to change a state.
     * A finished job stays for the retention period to answer a duplicate submission, at most the retained count of them.
     * Every job gets a dispatch id that names it to the workers, because two clients may choose the same job id.
     * The dispatch ids count up from the first one, which the broker takes from its start time so that a restart never reuses one.
     */
    explicit JobTable(size_t maximumRetainedJobCount,
                      std::chrono::milliseconds retentionPeriod,
                      uint64_t firstDispatchId);
    ~JobTable() = default;

    // delete copy constructor and copy assignment operator
    JobTable(const JobTable &) = delete;
    JobTable &operator=(const JobTable &) = delete;

    // delete move constructor and move assignment operator
    JobTable(JobTable &&) = delete;
    JobTable &operator=(JobTable &&) = delete;

public:
    /*
     * Add an accepted job in the state that it carries, QUEUED for a new one, and give it the next dispatch id.
     * Get false when the client already has a job with the job id.
     */
    [[nodiscard]] bool addJob(const Job &job);

    /*
     * Hand a queued job to a worker: RUNNING, one more attempt and the worker name.
     */
    [[nodiscard]] bool dispatchJob(const JobKey &jobKey,
                                   const std::string &workerName,
                                   std::chrono::milliseconds currentTime);

    /*
     * Put a running job back into QUEUED after its worker was lost, the attempt count stays.
     */
    [[nodiscard]] bool requeueJob(const JobKey &jobKey);

    /*
     * Finish a queued or running job with a result, an inline result is kept for duplicates.
     * A result of an earlier attempt finishes the job too, a later result finds it DONE and is dropped.
     */
    [[nodiscard]] bool finishJob(const JobKey &jobKey,
                                 const std::vector<uint8_t> &resultBytes,
                                 std::chrono::milliseconds currentTime);

    /*
     * End a queued or running job without a result, with the reason.
     */
    [[nodiscard]] bool failJob(const JobKey &jobKey,
                               JobqDefinitions::JobqStatusType jobqStatusType,
                               std::chrono::milliseconds currentTime);

    /*
     * Quarantine a queued or running job that used its maximum attempts.
     */
    [[nodiscard]] bool deadLetterJob(const JobKey &jobKey, std::chrono::milliseconds currentTime);

    /*
     * Remove the finished jobs whose retention period ended and the oldest above the retained count.
     * Get the number of removed jobs.
     */
    [[nodiscard]] size_t removeRetainedJobs(std::chrono::milliseconds currentTime);

public:
    /*
     * Get a copy of a job, false when the table does not know it.
     */
    [[nodiscard]] bool getJob(const JobKey &jobKey, Job &job) const;

    /*
     * Get the state of a job, UNKNOWN when the table does not know it.
     */
    [[nodiscard]] JobqDefinitions::JobStateType getJobStateType(const JobKey &jobKey) const;

    /*
     * Get the key of a job from the dispatch id that a worker sent, false when the table does not know it.
     */
    [[nodiscard]] bool getJobKeyWithDispatchId(uint64_t dispatchId, JobKey &jobKey) const;

    /*
     * Get the keys of the jobs that run on a worker, in the order of their dispatch.
     */
    [[nodiscard]] std::vector<JobKey> getWorkerJobs(const std::string &workerName) const;

    /*
     * Get the keys of the queued and running jobs, the content of a journal snapshot.
     */
    [[nodiscard]] std::vector<JobKey> getUnfinishedJobs() const;

    /*
     * Get the number of queued and running jobs of a client.
     */
    [[nodiscard]] size_t getClientUnfinishedCount(const std::string &clientName) const;

    /*
     * Get the number of jobs in a state.
     */
    [[nodiscard]] size_t getStateCount(JobqDefinitions::JobStateType jobStateType) const;

    /*
     * Get the number of jobs of the table, the retained ones included.
     */
    [[nodiscard]] size_t getJobCount() const;

private:
    /*
     * Change the state of a job through the state machine and keep the counts.
     */
    [[nodiscard]] bool changeJobState(Job &job, JobqDefinitions::JobStateType jobStateType);

    /*
     * Count a job that entered the table or a state, the running order and the client counts follow.
     * A job that ended gives up its payload, only the result stays against duplicates.
     */
    void enterJobState(Job &job);

    /*
     * Forget a job that left a state, the running order and the client counts follow.
     */
    void leaveJobState(const Job &job);

    /*
     * Remove a finished job with its dispatch id and its client map when that is empty.
     */
    void removeJob(const JobKey &jobKey);

    /*
     * Find a job, null when the table does not know it.
     */
    [[nodiscard]] Job *getJobWithKey(const JobKey &jobKey);
    [[nodiscard]] const Job *getJobWithKey(const JobKey &jobKey) const;

private:
    const size_t maximumRetainedJobCount;                // finished jobs kept against duplicates
    const std::chrono::milliseconds retentionPeriod;     // time that a finished job stays
    std::map<std::string, std::map<uint64_t, Job>> jobs; // jobs by client identity and job id
    std::deque<JobKey> finishedJobs;                     // finished jobs in the order of their end
    std::map<JobqDefinitions::JobStateType, size_t> stateCounts; // number of jobs in every state
    std::map<uint64_t, JobKey> dispatchKeys;                     // job keys by dispatch id
    uint64_t nextDispatchId;       // dispatch id of the next added job
    uint64_t nextDispatchSequence; // number of the next dispatch, it orders the running jobs
    std::map<uint64_t, JobKey> dispatchOrder; // running jobs by the number of their dispatch
    std::map<uint64_t, uint64_t>
        dispatchSequences; // number of the dispatch of a running job by dispatch id
    std::map<std::string, size_t> clientUnfinishedCounts; // queued and running jobs of every client
};

} // namespace netcom::JobTable

#endif // NETCOM_JOB_TABLE_H
