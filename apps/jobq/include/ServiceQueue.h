#ifndef NETCOM_SERVICE_QUEUE_H
#define NETCOM_SERVICE_QUEUE_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "../include/JobTable.h"
#include "../include/JobqDefinitions.h"
#include "../include/JobqMessages.h"

namespace netcom::ServiceQueue {

/*
 * Job that waits in the queue of its service, its payload stays in the job table.
 */
struct QueuedJob
{
    JobTable::JobKey jobKey; // identity of the job
    JobqDefinitions::PriorityType priorityType
        = JobqDefinitions::PriorityType::NORMAL; // lane of the job
    std::chrono::milliseconds deadlineTime
        = std::chrono::milliseconds::zero(); // steady time of the deadline, zero for none
    std::chrono::milliseconds queuedTime
        = std::chrono::milliseconds::zero(); // steady time at which the job entered the queue
};

/*
 * Priority lane: the jobs of its clients and the round-robin order of the clients.
 */
struct PriorityLane
{
    std::map<std::string, std::deque<QueuedJob>> clientJobs; // jobs of every client in their order
    std::deque<std::string> clientOrder; // clients with jobs, the next one first
    uint32_t pickCount = 0;              // picks of the lane in the current round
};

class ServiceQueue final
{
public:
    /*
     * Bounded queue of one service with three priority lanes picked by weight 4:2:1 in a round.
     * Inside a lane the clients take turns, so a client with many jobs does not starve one with few.
     * A requeued job goes to the front of its client in its lane and does not count against the bound.
     * It keeps a bounded list of dead letters, the oldest one leaves first.
     */
    explicit ServiceQueue(std::string_view service,
                          size_t maximumQueuedCount,
                          size_t maximumDeadLetterCount);
    ~ServiceQueue() = default;

    // delete copy constructor and copy assignment operator
    ServiceQueue(const ServiceQueue &) = delete;
    ServiceQueue &operator=(const ServiceQueue &) = delete;

    // delete move constructor and move assignment operator
    ServiceQueue(ServiceQueue &&) = delete;
    ServiceQueue &operator=(ServiceQueue &&) = delete;

public:
    /*
     * Add a new job at the back of its client in its lane.
     * Get DONE, QUEUE_FULL at the bound or INVALID_HEADER for an unknown priority.
     */
    [[nodiscard]] JobqDefinitions::JobqStatusType addJob(const QueuedJob &queuedJob);

    /*
     * Add a job that came back from a lost worker or from the journal at the front of its client in its lane.
     */
    void addRequeuedJob(const QueuedJob &queuedJob);

    /*
     * Take the next job by lane weight and client turn, false when the queue is empty.
     * A lane without jobs gives its picks of the round to the next lane.
     */
    [[nodiscard]] bool takeJob(QueuedJob &queuedJob);

    /*
     * Remove a queued job, as one that a late result finished, false when it is not queued.
     */
    [[nodiscard]] bool removeJob(const JobTable::JobKey &jobKey);

    /*
     * Remove and get the queued jobs whose deadline is at or before the current time.
     */
    [[nodiscard]] std::vector<QueuedJob> removeExpiredJobs(std::chrono::milliseconds currentTime);

    /*
     * Keep a dead letter, the oldest one is dropped at the bound.
     */
    void addDeadLetter(const JobqMessages::DeadLetter &deadLetter);

public:
    /*
     * Get the newest dead letters, at most the maximum count, the newest first.
     */
    [[nodiscard]] std::vector<JobqMessages::DeadLetter> getDeadLetters(size_t maximumCount) const;

    /*
     * Get the name of the service.
     */
    [[nodiscard]] std::string getService() const;

    /*
     * Get the number of queued jobs.
     */
    [[nodiscard]] size_t getQueuedCount() const;

    /*
     * Get the number of queued jobs of a lane.
     */
    [[nodiscard]] size_t getQueuedCount(JobqDefinitions::PriorityType priorityType) const;

    /*
     * Get the number of kept dead letters.
     */
    [[nodiscard]] size_t getDeadLetterCount() const;

    /*
     * Get the number of dead letters that were dropped at the bound.
     */
    [[nodiscard]] uint64_t getDroppedDeadLetterCount() const;

private:
    /*
     * Get the lane of a priority, null for an unknown priority.
     */
    [[nodiscard]] PriorityLane *getPriorityLane(JobqDefinitions::PriorityType priorityType);

    /*
     * Get the lane of a priority to read it, null for an unknown priority.
     */
    [[nodiscard]] const PriorityLane *getPriorityLane(
        JobqDefinitions::PriorityType priorityType) const;

    /*
     * Take the job of the first lane in the order of the weights that has jobs and picks left in the round.
     * Get false when every lane with jobs used its picks.
     */
    [[nodiscard]] bool takeRoundJob(QueuedJob &queuedJob);

    /*
     * Take the job of the client whose turn it is in a lane, false when the lane is empty or used its picks.
     */
    [[nodiscard]] bool takeLaneJob(PriorityLane &priorityLane,
                                   uint32_t laneWeight,
                                   QueuedJob &queuedJob);

    /*
     * Put a job at the back or at the front of its client in a lane and index its deadline.
     */
    void insertJob(PriorityLane &priorityLane, const QueuedJob &queuedJob, bool atFront);

    /*
     * Remove a queued job from the lane that holds it, false when no lane holds it.
     */
    [[nodiscard]] bool removeQueuedJob(const JobTable::JobKey &jobKey, QueuedJob &queuedJob);

    /*
     * Remove a queued job from a lane, false when the lane does not hold it.
     * It costs the jobs of the one client, which its quota of unfinished jobs bounds.
     */
    [[nodiscard]] bool removeLaneJob(PriorityLane &priorityLane,
                                     const JobTable::JobKey &jobKey,
                                     QueuedJob &queuedJob);

    /*
     * Count a job that left its lane and remove its deadline from the index.
     */
    void forgetJob(const QueuedJob &queuedJob);

private:
    const std::string service;                        // name of the service
    const size_t maximumQueuedCount;                  // bound of the new jobs
    const size_t maximumDeadLetterCount;              // bound of the dead letters
    PriorityLane highLane;                            // lane of the HIGH jobs
    PriorityLane normalLane;                          // lane of the NORMAL jobs
    PriorityLane lowLane;                             // lane of the LOW jobs
    size_t queuedCount;                               // jobs in the three lanes
    std::deque<JobqMessages::DeadLetter> deadLetters; // dead letters, the oldest first
    uint64_t droppedDeadLetterCount;                  // dead letters dropped at the bound
    std::multiset<std::tuple<std::chrono::milliseconds, std::string, uint64_t>>
        deadlines; // deadline, client and job id of every queued job with a deadline
};

} // namespace netcom::ServiceQueue

#endif // NETCOM_SERVICE_QUEUE_H
