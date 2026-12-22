#include "../include/ServiceQueue.h"

#include <algorithm>
#include <cstddef>
#include <numeric>
#include <utility>

#include "../include/JobqSettings.h"

namespace netcom::ServiceQueue {

ServiceQueue::ServiceQueue(const std::string_view service,
                           const size_t maximumQueuedCount,
                           const size_t maximumDeadLetterCount)
    : service(service)
    , maximumQueuedCount(maximumQueuedCount)
    , maximumDeadLetterCount(maximumDeadLetterCount)
    , highLane()
    , normalLane()
    , lowLane()
    , queuedCount(0)
    , deadLetters()
    , droppedDeadLetterCount(0)
    , deadlines()
{}

JobqDefinitions::JobqStatusType ServiceQueue::addJob(const QueuedJob &queuedJob)
{
    // priority must name a lane
    PriorityLane *priorityLane = this->getPriorityLane(queuedJob.priorityType);
    if (priorityLane == nullptr) {
        return JobqDefinitions::JobqStatusType::INVALID_HEADER;
    }

    // queue must have room for a new job
    if (this->queuedCount >= this->maximumQueuedCount) {
        return JobqDefinitions::JobqStatusType::QUEUE_FULL;
    }

    // the job waits behind the jobs of its client
    this->insertJob(*priorityLane, queuedJob, false);

    // job queued successfully
    return JobqDefinitions::JobqStatusType::DONE;
}

void ServiceQueue::addRequeuedJob(const QueuedJob &queuedJob)
{
    // an accepted job must not be lost, so a job of an unknown priority takes the normal lane
    PriorityLane *priorityLane = this->getPriorityLane(queuedJob.priorityType);
    QueuedJob requeuedJob = queuedJob;
    if (priorityLane == nullptr) {
        priorityLane = &this->normalLane;
        requeuedJob.priorityType = JobqDefinitions::PriorityType::NORMAL;
    }

    // the bound does not apply to a job that was accepted before, it goes before the other jobs of its client
    this->insertJob(*priorityLane, requeuedJob, true);
}

bool ServiceQueue::takeJob(QueuedJob &queuedJob)
{
    // nothing to take from an empty queue
    if (this->queuedCount == 0) {
        return false;
    }

    // a lane with jobs and picks left in the round takes its turn
    if (this->takeRoundJob(queuedJob)) {
        return true;
    }

    // every lane with jobs used its picks, the next round starts
    this->highLane.pickCount = 0;
    this->normalLane.pickCount = 0;
    this->lowLane.pickCount = 0;
    return this->takeRoundJob(queuedJob);
}

bool ServiceQueue::removeJob(const JobTable::JobKey &jobKey)
{
    // the job leaves its lane, the caller does not need it
    QueuedJob queuedJob;
    return this->removeQueuedJob(jobKey, queuedJob);
}

std::vector<QueuedJob> ServiceQueue::removeExpiredJobs(const std::chrono::milliseconds currentTime)
{
    // the deadline index is sorted, so the expired jobs are its first entries
    std::vector<QueuedJob> expiredJobs;
    while (!this->deadlines.empty() && std::get<0>(*this->deadlines.cbegin()) <= currentTime) {
        // the job leaves its lane and its entry, an entry without a job is dropped so that the loop ends
        JobTable::JobKey jobKey;
        jobKey.clientName = std::get<1>(*this->deadlines.cbegin());
        jobKey.jobId = std::get<2>(*this->deadlines.cbegin());
        QueuedJob queuedJob;
        if (this->removeQueuedJob(jobKey, queuedJob)) {
            expiredJobs.push_back(queuedJob);
        } else {
            this->deadlines.erase(this->deadlines.cbegin());
        }
    }

    // expose the jobs in the order of their deadlines
    return expiredJobs;
}

void ServiceQueue::addDeadLetter(const JobqMessages::DeadLetter &deadLetter)
{
    // keep the newest dead letters, the oldest leave first and are counted
    this->deadLetters.push_back(deadLetter);
    while (this->deadLetters.size() > this->maximumDeadLetterCount) {
        this->deadLetters.pop_front();
        ++this->droppedDeadLetterCount;
    }
}

std::vector<JobqMessages::DeadLetter> ServiceQueue::getDeadLetters(const size_t maximumCount) const
{
    // the newest first, at most the maximum count
    const size_t count = std::min(maximumCount, this->deadLetters.size());
    return std::vector<JobqMessages::DeadLetter>(this->deadLetters.crbegin(),
                                                 this->deadLetters.crbegin()
                                                     + static_cast<std::ptrdiff_t>(count));
}

std::string ServiceQueue::getService() const
{
    // expose the name
    return this->service;
}

size_t ServiceQueue::getQueuedCount() const
{
    // expose the count
    return this->queuedCount;
}

size_t ServiceQueue::getQueuedCount(const JobqDefinitions::PriorityType priorityType) const
{
    // a priority without a lane has no jobs
    const PriorityLane *priorityLane = this->getPriorityLane(priorityType);
    if (priorityLane == nullptr) {
        return 0;
    }

    // the jobs of every client of the lane
    return std::accumulate(priorityLane->clientJobs.cbegin(),
                           priorityLane->clientJobs.cend(),
                           static_cast<size_t>(0),
                           [](const size_t sum,
                              const std::pair<const std::string, std::deque<QueuedJob>> &entry) {
                               return sum + entry.second.size();
                           });
}

size_t ServiceQueue::getDeadLetterCount() const
{
    // expose the count
    return this->deadLetters.size();
}

uint64_t ServiceQueue::getDroppedDeadLetterCount() const
{
    // expose the count
    return this->droppedDeadLetterCount;
}

PriorityLane *ServiceQueue::getPriorityLane(const JobqDefinitions::PriorityType priorityType)
{
    // pick the lane of the priority
    switch (priorityType) {
    case JobqDefinitions::PriorityType::HIGH: {
        return &this->highLane;
    }
    case JobqDefinitions::PriorityType::NORMAL: {
        return &this->normalLane;
    }
    case JobqDefinitions::PriorityType::LOW: {
        return &this->lowLane;
    }
    case JobqDefinitions::PriorityType::UNKNOWN:
    default: {
        return nullptr;
    }
    }
}

const PriorityLane *ServiceQueue::getPriorityLane(
    const JobqDefinitions::PriorityType priorityType) const
{
    // pick the lane of the priority
    switch (priorityType) {
    case JobqDefinitions::PriorityType::HIGH: {
        return &this->highLane;
    }
    case JobqDefinitions::PriorityType::NORMAL: {
        return &this->normalLane;
    }
    case JobqDefinitions::PriorityType::LOW: {
        return &this->lowLane;
    }
    case JobqDefinitions::PriorityType::UNKNOWN:
    default: {
        return nullptr;
    }
    }
}

bool ServiceQueue::takeRoundJob(QueuedJob &queuedJob)
{
    // the lanes in the order of their weight, a lane without jobs or picks gives its turn to the next one
    return this->takeLaneJob(this->highLane, JobqSettings::HIGH_PRIORITY_WEIGHT, queuedJob)
           || this->takeLaneJob(this->normalLane, JobqSettings::NORMAL_PRIORITY_WEIGHT, queuedJob)
           || this->takeLaneJob(this->lowLane, JobqSettings::LOW_PRIORITY_WEIGHT, queuedJob);
}

bool ServiceQueue::takeLaneJob(PriorityLane &priorityLane,
                               const uint32_t laneWeight,
                               QueuedJob &queuedJob)
{
    // lane must have a client with jobs and picks left in the round
    if (priorityLane.clientOrder.empty() || priorityLane.pickCount >= laneWeight) {
        return false;
    }

    // the client whose turn it is must have jobs, a client without them leaves the order
    const std::string clientName = priorityLane.clientOrder.front();
    priorityLane.clientOrder.pop_front();
    const std::map<std::string, std::deque<QueuedJob>>::iterator clientIterator
        = priorityLane.clientJobs.find(clientName);
    if (clientIterator == priorityLane.clientJobs.end()) {
        return false;
    }

    // take the first job of the client
    queuedJob = clientIterator->second.front();
    clientIterator->second.pop_front();
    ++priorityLane.pickCount;

    // a client without jobs leaves the map, a client with more waits for its next turn
    if (clientIterator->second.empty()) {
        priorityLane.clientJobs.erase(clientIterator);
    } else {
        priorityLane.clientOrder.push_back(clientName);
    }
    this->forgetJob(queuedJob);

    // job taken successfully
    return true;
}

void ServiceQueue::insertJob(PriorityLane &priorityLane,
                             const QueuedJob &queuedJob,
                             const bool atFront)
{
    // a client with its first job in the lane takes its turn at the end of the order
    std::map<std::string, std::deque<QueuedJob>>::iterator clientIterator
        = priorityLane.clientJobs.find(queuedJob.jobKey.clientName);
    if (clientIterator == priorityLane.clientJobs.end()) {
        clientIterator = priorityLane.clientJobs
                             .emplace(queuedJob.jobKey.clientName, std::deque<QueuedJob>())
                             .first;
        priorityLane.clientOrder.push_back(queuedJob.jobKey.clientName);
    }

    // a new job goes to the back of its client, a requeued job to the front
    if (atFront) {
        clientIterator->second.push_front(queuedJob);
    } else {
        clientIterator->second.push_back(queuedJob);
    }

    // keep track of the jobs and their deadlines
    ++this->queuedCount;
    if (queuedJob.deadlineTime != std::chrono::milliseconds::zero()) {
        this->deadlines.emplace(queuedJob.deadlineTime,
                                queuedJob.jobKey.clientName,
                                queuedJob.jobKey.jobId);
    }
}

bool ServiceQueue::removeQueuedJob(const JobTable::JobKey &jobKey, QueuedJob &queuedJob)
{
    // the key does not name the lane, so every lane is asked
    return this->removeLaneJob(this->highLane, jobKey, queuedJob)
           || this->removeLaneJob(this->normalLane, jobKey, queuedJob)
           || this->removeLaneJob(this->lowLane, jobKey, queuedJob);
}

bool ServiceQueue::removeLaneJob(PriorityLane &priorityLane,
                                 const JobTable::JobKey &jobKey,
                                 QueuedJob &queuedJob)
{
    // client must have jobs in the lane
    const std::map<std::string, std::deque<QueuedJob>>::iterator clientIterator
        = priorityLane.clientJobs.find(jobKey.clientName);
    if (clientIterator == priorityLane.clientJobs.end()) {
        return false;
    }

    // job must be one of them
    std::deque<QueuedJob> &clientJobs = clientIterator->second;
    const std::deque<QueuedJob>::iterator jobIterator
        = std::find_if(clientJobs.begin(), clientJobs.end(), [&jobKey](const QueuedJob &clientJob) {
              return clientJob.jobKey.jobId == jobKey.jobId;
          });
    if (jobIterator == clientJobs.end()) {
        return false;
    }

    // remove it, a client without jobs leaves the map and the order
    queuedJob = *jobIterator;
    clientJobs.erase(jobIterator);
    if (clientJobs.empty()) {
        priorityLane.clientJobs.erase(clientIterator);
        const std::deque<std::string>::iterator orderIterator
            = std::find(priorityLane.clientOrder.begin(),
                        priorityLane.clientOrder.end(),
                        jobKey.clientName);
        if (orderIterator != priorityLane.clientOrder.end()) {
            priorityLane.clientOrder.erase(orderIterator);
        }
    }
    this->forgetJob(queuedJob);

    // job removed successfully
    return true;
}

void ServiceQueue::forgetJob(const QueuedJob &queuedJob)
{
    // keep track of the jobs
    --this->queuedCount;

    // one entry of the deadline index belongs to a job with a deadline
    if (queuedJob.deadlineTime == std::chrono::milliseconds::zero()) {
        return;
    }
    const std::multiset<std::tuple<std::chrono::milliseconds, std::string, uint64_t>>::iterator
        deadlineIterator
        = this->deadlines.find(std::make_tuple(queuedJob.deadlineTime,
                                               queuedJob.jobKey.clientName,
                                               queuedJob.jobKey.jobId));
    if (deadlineIterator != this->deadlines.end()) {
        this->deadlines.erase(deadlineIterator);
    }
}

} // namespace netcom::ServiceQueue
