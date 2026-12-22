#include "../include/JobTable.h"

#include <algorithm>

namespace netcom::JobTable {

namespace {

/*
 * Get whether a job state is one of the final states.
 */
[[nodiscard]] bool isFinalState(const JobqDefinitions::JobStateType jobStateType)
{
    // expose whether the state ends the job
    return jobStateType == JobqDefinitions::JobStateType::DONE
           || jobStateType == JobqDefinitions::JobStateType::FAILED
           || jobStateType == JobqDefinitions::JobStateType::DEAD_LETTERED;
}

/*
 * Get whether a job state is one of the states of an unfinished job.
 */
[[nodiscard]] bool isUnfinishedState(const JobqDefinitions::JobStateType jobStateType)
{
    // expose whether the job still waits or runs
    return jobStateType == JobqDefinitions::JobStateType::QUEUED
           || jobStateType == JobqDefinitions::JobStateType::RUNNING;
}

} // namespace

bool isTransitionAllowed(const JobqDefinitions::JobStateType currentJobStateType,
                         const JobqDefinitions::JobStateType nextJobStateType)
{
    // a queued job is dispatched or ends
    if (currentJobStateType == JobqDefinitions::JobStateType::QUEUED) {
        return nextJobStateType == JobqDefinitions::JobStateType::RUNNING
               || isFinalState(nextJobStateType);
    }

    // a running job is requeued or ends
    if (currentJobStateType == JobqDefinitions::JobStateType::RUNNING) {
        return nextJobStateType == JobqDefinitions::JobStateType::QUEUED
               || isFinalState(nextJobStateType);
    }

    // the final states and an unknown state go nowhere
    return false;
}

JobTable::JobTable(const size_t maximumRetainedJobCount,
                   const std::chrono::milliseconds retentionPeriod,
                   const uint64_t firstDispatchId)
    : maximumRetainedJobCount(maximumRetainedJobCount)
    , retentionPeriod(retentionPeriod)
    , jobs()
    , finishedJobs()
    , stateCounts()
    , dispatchKeys()
    , nextDispatchId(firstDispatchId)
    , nextDispatchSequence(0)
    , dispatchOrder()
    , dispatchSequences()
    , clientUnfinishedCounts()
{}

bool JobTable::addJob(const Job &job)
{
    // job must be in a state of the state machine
    if (job.jobStateType == JobqDefinitions::JobStateType::UNKNOWN) {
        return false;
    }

    // a job of the client with the job id may exist, a retained one included
    const JobKey jobKey = {job.clientName, job.jobId};
    if (this->getJobWithKey(jobKey) != nullptr) {
        return false;
    }

    // keep the job under its own dispatch id
    Job &storedJob = this->jobs[job.clientName][job.jobId];
    storedJob = job;
    storedJob.dispatchId = this->nextDispatchId;
    ++this->nextDispatchId;
    this->dispatchKeys[storedJob.dispatchId] = jobKey;
    this->enterJobState(storedJob);

    // job added successfully
    return true;
}

bool JobTable::dispatchJob(const JobKey &jobKey,
                           const std::string &workerName,
                           const std::chrono::milliseconds currentTime)
{
    // job must be queued
    Job *job = this->getJobWithKey(jobKey);
    if (job == nullptr || !this->changeJobState(*job, JobqDefinitions::JobStateType::RUNNING)) {
        return false;
    }

    // record the attempt
    ++job->attemptCount;
    job->workerName = workerName;
    job->dispatchedTime = currentTime;
    return true;
}

bool JobTable::requeueJob(const JobKey &jobKey)
{
    // job must run
    Job *job = this->getJobWithKey(jobKey);
    if (job == nullptr || !this->changeJobState(*job, JobqDefinitions::JobStateType::QUEUED)) {
        return false;
    }

    // the worker is lost, the attempt count stays
    job->workerName.clear();
    return true;
}

bool JobTable::finishJob(const JobKey &jobKey,
                         const std::vector<uint8_t> &resultBytes,
                         const std::chrono::milliseconds currentTime)
{
    // a queued job finishes by the late result of an earlier attempt
    Job *job = this->getJobWithKey(jobKey);
    if (job == nullptr || !this->changeJobState(*job, JobqDefinitions::JobStateType::DONE)) {
        return false;
    }

    // record the result, a chunked result passes empty
    job->jobqStatusType = JobqDefinitions::JobqStatusType::DONE;
    job->finishedTime = currentTime;
    job->resultBytes = resultBytes;
    return true;
}

bool JobTable::failJob(const JobKey &jobKey,
                       const JobqDefinitions::JobqStatusType jobqStatusType,
                       const std::chrono::milliseconds currentTime)
{
    // job must be unfinished
    Job *job = this->getJobWithKey(jobKey);
    if (job == nullptr || !this->changeJobState(*job, JobqDefinitions::JobStateType::FAILED)) {
        return false;
    }

    // record the reason
    job->jobqStatusType = jobqStatusType;
    job->finishedTime = currentTime;
    return true;
}

bool JobTable::deadLetterJob(const JobKey &jobKey, const std::chrono::milliseconds currentTime)
{
    // job must be unfinished
    Job *job = this->getJobWithKey(jobKey);
    if (job == nullptr
        || !this->changeJobState(*job, JobqDefinitions::JobStateType::DEAD_LETTERED)) {
        return false;
    }

    // record the quarantine
    job->jobqStatusType = JobqDefinitions::JobqStatusType::DEAD_LETTERED;
    job->finishedTime = currentTime;
    return true;
}

size_t JobTable::removeRetainedJobs(const std::chrono::milliseconds currentTime)
{
    // the oldest finished job goes first, when its time ended or the table holds too many
    size_t removedCount = 0;
    while (!this->finishedJobs.empty()) {
        const JobKey jobKey = this->finishedJobs.front();
        const Job *job = this->getJobWithKey(jobKey);
        const bool timeEnded = job != nullptr
                               && currentTime - job->finishedTime >= this->retentionPeriod;
        if (job != nullptr && !timeEnded
            && this->finishedJobs.size() <= this->maximumRetainedJobCount) {
            break;
        }

        // forget the job and its dispatch id
        this->finishedJobs.pop_front();
        if (job != nullptr) {
            this->removeJob(jobKey);
            ++removedCount;
        }
    }
    return removedCount;
}

bool JobTable::getJob(const JobKey &jobKey, Job &job) const
{
    // the table knows the job or not
    const Job *foundJob = this->getJobWithKey(jobKey);
    if (foundJob == nullptr) {
        return false;
    }

    // expose a copy
    job = *foundJob;
    return true;
}

JobqDefinitions::JobStateType JobTable::getJobStateType(const JobKey &jobKey) const
{
    // unknown jobs have no state
    const Job *foundJob = this->getJobWithKey(jobKey);
    if (foundJob == nullptr) {
        return JobqDefinitions::JobStateType::UNKNOWN;
    }

    // expose the state
    return foundJob->jobStateType;
}

bool JobTable::getJobKeyWithDispatchId(const uint64_t dispatchId, JobKey &jobKey) const
{
    // the dispatch id names a job of the table or not
    const std::map<uint64_t, JobKey>::const_iterator keyIterator = this->dispatchKeys.find(
        dispatchId);
    if (keyIterator == this->dispatchKeys.cend()) {
        return false;
    }

    // expose the key
    jobKey = keyIterator->second;
    return true;
}

std::vector<JobKey> JobTable::getWorkerJobs(const std::string &workerName) const
{
    // the running jobs are in the order of their dispatch
    std::vector<JobKey> workerJobs;
    std::for_each(this->dispatchOrder.cbegin(),
                  this->dispatchOrder.cend(),
                  [this, &workerName, &workerJobs](const std::pair<const uint64_t, JobKey> &order) {
                      // keep a job of the worker
                      const Job *job = this->getJobWithKey(order.second);
                      if (job != nullptr && job->workerName == workerName) {
                          workerJobs.push_back(order.second);
                      }
                  });
    return workerJobs;
}

std::vector<JobKey> JobTable::getUnfinishedJobs() const
{
    // the dispatch ids count up with the acceptance
    std::vector<JobKey> unfinishedJobs;
    std::for_each(this->dispatchKeys.cbegin(),
                  this->dispatchKeys.cend(),
                  [this, &unfinishedJobs](const std::pair<const uint64_t, JobKey> &dispatchKey) {
                      // keep a queued or running job
                      if (isUnfinishedState(this->getJobStateType(dispatchKey.second))) {
                          unfinishedJobs.push_back(dispatchKey.second);
                      }
                  });
    return unfinishedJobs;
}

size_t JobTable::getClientUnfinishedCount(const std::string &clientName) const
{
    // a client without unfinished jobs has no entry
    const std::map<std::string, size_t>::const_iterator countIterator = this->clientUnfinishedCounts
                                                                            .find(clientName);
    if (countIterator == this->clientUnfinishedCounts.cend()) {
        return 0;
    }

    // expose the count
    return countIterator->second;
}

size_t JobTable::getStateCount(const JobqDefinitions::JobStateType jobStateType) const
{
    // a state without jobs has no entry
    const std::map<JobqDefinitions::JobStateType, size_t>::const_iterator countIterator
        = this->stateCounts.find(jobStateType);
    if (countIterator == this->stateCounts.cend()) {
        return 0;
    }

    // expose the count
    return countIterator->second;
}

size_t JobTable::getJobCount() const
{
    // expose the number of jobs, every job has one dispatch id
    return this->dispatchKeys.size();
}

bool JobTable::changeJobState(Job &job, const JobqDefinitions::JobStateType jobStateType)
{
    // state machine must allow the change
    if (!isTransitionAllowed(job.jobStateType, jobStateType)) {
        return false;
    }

    // move the job between the counts
    this->leaveJobState(job);
    job.jobStateType = jobStateType;
    this->enterJobState(job);
    return true;
}

void JobTable::enterJobState(Job &job)
{
    // count the state
    ++this->stateCounts[job.jobStateType];
    if (isUnfinishedState(job.jobStateType)) {
        ++this->clientUnfinishedCounts[job.clientName];
    }

    // a running job takes its place in the order of dispatch
    if (job.jobStateType == JobqDefinitions::JobStateType::RUNNING) {
        this->dispatchOrder[this->nextDispatchSequence] = {job.clientName, job.jobId};
        this->dispatchSequences[job.dispatchId] = this->nextDispatchSequence;
        ++this->nextDispatchSequence;
    }

    // a job that ended starts its retention and frees its payload
    if (isFinalState(job.jobStateType)) {
        this->finishedJobs.push_back({job.clientName, job.jobId});
        std::vector<uint8_t>().swap(job.payload);
    }
}

void JobTable::leaveJobState(const Job &job)
{
    // forget the state
    --this->stateCounts[job.jobStateType];
    if (isUnfinishedState(job.jobStateType)) {
        size_t &unfinishedCount = this->clientUnfinishedCounts[job.clientName];
        --unfinishedCount;
        if (unfinishedCount == 0) {
            this->clientUnfinishedCounts.erase(job.clientName);
        }
    }

    // a job that stops running leaves the order of dispatch
    if (job.jobStateType == JobqDefinitions::JobStateType::RUNNING) {
        this->dispatchOrder.erase(this->dispatchSequences[job.dispatchId]);
        this->dispatchSequences.erase(job.dispatchId);
    }
}

void JobTable::removeJob(const JobKey &jobKey)
{
    // forget the counts and the dispatch id of the job
    std::map<uint64_t, Job> &clientJobs = this->jobs[jobKey.clientName];
    const Job &job = clientJobs[jobKey.jobId];
    this->leaveJobState(job);
    this->dispatchKeys.erase(job.dispatchId);
    clientJobs.erase(jobKey.jobId);

    // an empty client map holds memory for nothing
    if (clientJobs.empty()) {
        this->jobs.erase(jobKey.clientName);
    }
}

Job *JobTable::getJobWithKey(const JobKey &jobKey)
{
    // the table knows the client or not
    const std::map<std::string, std::map<uint64_t, Job>>::iterator clientIterator = this->jobs.find(
        jobKey.clientName);
    if (clientIterator == this->jobs.end()) {
        return nullptr;
    }

    // the client has the job id or not
    const std::map<uint64_t, Job>::iterator jobIterator = clientIterator->second.find(jobKey.jobId);
    if (jobIterator == clientIterator->second.end()) {
        return nullptr;
    }

    // expose the job
    return &jobIterator->second;
}

const Job *JobTable::getJobWithKey(const JobKey &jobKey) const
{
    // the table knows the client or not
    const std::map<std::string, std::map<uint64_t, Job>>::const_iterator clientIterator
        = this->jobs.find(jobKey.clientName);
    if (clientIterator == this->jobs.cend()) {
        return nullptr;
    }

    // the client has the job id or not
    const std::map<uint64_t, Job>::const_iterator jobIterator = clientIterator->second.find(
        jobKey.jobId);
    if (jobIterator == clientIterator->second.cend()) {
        return nullptr;
    }

    // expose the job
    return &jobIterator->second;
}

} // namespace netcom::JobTable
