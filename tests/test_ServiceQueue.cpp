#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/jobq/include/JobqDefinitions.h"
#include "../apps/jobq/include/JobqMessages.h"
#include "../apps/jobq/include/JobqSettings.h"
#include "../apps/jobq/include/ServiceQueue.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestServiceQueue
{
public:
    /*
     * Service queue test fixture.
     */
    TestServiceQueue()
        : serviceQueue("render", 100, 3)
    {}
    ~TestServiceQueue() = default;

    /*
     * Get a queued job of a client with its priority and deadline.
     */
    [[nodiscard]] static ServiceQueue::QueuedJob getQueuedJob(
        const std::string &clientName,
        const uint64_t jobId,
        const JobqDefinitions::PriorityType priorityType = JobqDefinitions::PriorityType::NORMAL,
        const std::chrono::milliseconds deadlineTime = std::chrono::milliseconds::zero())
    {
        // fill the fields that the queue reads
        ServiceQueue::QueuedJob queuedJob;
        queuedJob.jobKey.clientName = clientName;
        queuedJob.jobKey.jobId = jobId;
        queuedJob.priorityType = priorityType;
        queuedJob.deadlineTime = deadlineTime;
        queuedJob.queuedTime = 5ms;
        return queuedJob;
    }

    /*
     * Get a dead letter of a job.
     */
    [[nodiscard]] static JobqMessages::DeadLetter getDeadLetter(const uint64_t jobId)
    {
        // fill the fields of the listing
        JobqMessages::DeadLetter deadLetter;
        deadLetter.jobId = jobId;
        deadLetter.clientName = "client";
        deadLetter.service = "render";
        deadLetter.jobqStatusType = JobqDefinitions::JobqStatusType::DEAD_LETTERED;
        deadLetter.attemptCount = JobqSettings::MAXIMUM_ATTEMPT_COUNT;
        deadLetter.failedTime = std::chrono::milliseconds(static_cast<int64_t>(jobId));
        return deadLetter;
    }

    /*
     * Add the jobs of a client, their job ids start at the first.
     */
    static void addJobs(ServiceQueue::ServiceQueue &serviceQueue,
                        const std::string &clientName,
                        const JobqDefinitions::PriorityType priorityType,
                        const uint64_t first,
                        const uint64_t count)
    {
        // every job must be accepted
        for (uint64_t jobId = first; jobId < first + count; ++jobId) {
            REQUIRE(serviceQueue.addJob(getQueuedJob(clientName, jobId, priorityType))
                    == JobqDefinitions::JobqStatusType::DONE);
        }
    }

    // delete copy and move operators
    TestServiceQueue(const TestServiceQueue &other) = delete;
    TestServiceQueue &operator=(const TestServiceQueue &other) = delete;
    TestServiceQueue(TestServiceQueue &&other) noexcept = delete;
    TestServiceQueue &operator=(TestServiceQueue &&other) noexcept = delete;

protected:
    ServiceQueue::ServiceQueue serviceQueue; // queue of a test
};

TEST_CASE_METHOD(TestServiceQueue,
                 "Queued job and priority lane are empty by default",
                 "[ServiceQueue][testDefaults]")
{
    // check the empty job
    const ServiceQueue::QueuedJob queuedJob;
    REQUIRE(queuedJob.jobKey.clientName.empty());
    REQUIRE(queuedJob.jobKey.jobId == static_cast<uint64_t>(0));
    REQUIRE(queuedJob.priorityType == JobqDefinitions::PriorityType::NORMAL);
    REQUIRE(queuedJob.deadlineTime == 0ms);
    REQUIRE(queuedJob.queuedTime == 0ms);

    // check the empty lane
    const ServiceQueue::PriorityLane priorityLane;
    REQUIRE(priorityLane.clientJobs.empty());
    REQUIRE(priorityLane.clientOrder.empty());
    REQUIRE(priorityLane.pickCount == static_cast<uint32_t>(0));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Queue starts empty and gives nothing",
                 "[ServiceQueue][testEmpty]")
{
    // check the counts
    REQUIRE(serviceQueue.getService() == "render");
    REQUIRE(serviceQueue.getQueuedCount() == static_cast<size_t>(0));
    REQUIRE(serviceQueue.getQueuedCount(JobqDefinitions::PriorityType::HIGH)
            == static_cast<size_t>(0));
    REQUIRE(serviceQueue.getQueuedCount(JobqDefinitions::PriorityType::UNKNOWN)
            == static_cast<size_t>(0));
    REQUIRE(serviceQueue.getDeadLetterCount() == static_cast<size_t>(0));
    REQUIRE(serviceQueue.getDroppedDeadLetterCount() == static_cast<uint64_t>(0));

    // check that nothing comes out
    ServiceQueue::QueuedJob queuedJob = getQueuedJob("keep", 9);
    REQUIRE_FALSE(serviceQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.jobKey.clientName == "keep");
    REQUIRE_FALSE(serviceQueue.removeJob(queuedJob.jobKey));
    REQUIRE(serviceQueue.removeExpiredJobs(1000000ms).empty());
    REQUIRE(serviceQueue.getDeadLetters(10).empty());
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Jobs of one client leave in the order they came and keep their fields",
                 "[ServiceQueue][testClientOrder]")
{
    // add three jobs of one client
    for (uint64_t jobId = 1; jobId <= 3; ++jobId) {
        REQUIRE(serviceQueue.addJob(getQueuedJob("alpha", jobId))
                == JobqDefinitions::JobqStatusType::DONE);
    }
    REQUIRE(serviceQueue.getQueuedCount() == static_cast<size_t>(3));
    REQUIRE(serviceQueue.getQueuedCount(JobqDefinitions::PriorityType::NORMAL)
            == static_cast<size_t>(3));
    REQUIRE(serviceQueue.getQueuedCount(JobqDefinitions::PriorityType::HIGH)
            == static_cast<size_t>(0));

    // take them in order with their fields
    for (uint64_t jobId = 1; jobId <= 3; ++jobId) {
        ServiceQueue::QueuedJob queuedJob;
        REQUIRE(serviceQueue.takeJob(queuedJob));
        REQUIRE(queuedJob.jobKey.clientName == "alpha");
        REQUIRE(queuedJob.jobKey.jobId == jobId);
        REQUIRE(queuedJob.priorityType == JobqDefinitions::PriorityType::NORMAL);
        REQUIRE(queuedJob.queuedTime == 5ms);
    }
    REQUIRE(serviceQueue.getQueuedCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Lanes are picked by the weights 4 to 2 to 1 over 7000 picks",
                 "[ServiceQueue][testLaneWeights]")
{
    // every lane holds more jobs than the picks that it gets
    ServiceQueue::ServiceQueue weightedQueue("weighted", 20000, 3);
    addJobs(weightedQueue, "alpha", JobqDefinitions::PriorityType::HIGH, 0, 5000);
    addJobs(weightedQueue, "alpha", JobqDefinitions::PriorityType::NORMAL, 10000, 5000);
    addJobs(weightedQueue, "alpha", JobqDefinitions::PriorityType::LOW, 20000, 5000);

    // pick 7000 jobs
    std::map<JobqDefinitions::PriorityType, size_t> pickCounts;
    std::vector<JobqDefinitions::PriorityType> firstRound;
    for (size_t pick = 0; pick < 7000; ++pick) {
        ServiceQueue::QueuedJob queuedJob;
        REQUIRE(weightedQueue.takeJob(queuedJob));
        ++pickCounts[queuedJob.priorityType];
        if (pick < 7) {
            firstRound.push_back(queuedJob.priorityType);
        }
    }

    // the lanes got their weights of every round
    REQUIRE(pickCounts[JobqDefinitions::PriorityType::HIGH] == static_cast<size_t>(4000));
    REQUIRE(pickCounts[JobqDefinitions::PriorityType::NORMAL] == static_cast<size_t>(2000));
    REQUIRE(pickCounts[JobqDefinitions::PriorityType::LOW] == static_cast<size_t>(1000));

    // a round is four high, two normal and one low pick
    REQUIRE(firstRound
            == std::vector<JobqDefinitions::PriorityType>{JobqDefinitions::PriorityType::HIGH,
                                                          JobqDefinitions::PriorityType::HIGH,
                                                          JobqDefinitions::PriorityType::HIGH,
                                                          JobqDefinitions::PriorityType::HIGH,
                                                          JobqDefinitions::PriorityType::NORMAL,
                                                          JobqDefinitions::PriorityType::NORMAL,
                                                          JobqDefinitions::PriorityType::LOW});
    REQUIRE(weightedQueue.getQueuedCount(JobqDefinitions::PriorityType::HIGH)
            == static_cast<size_t>(1000));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Empty lane gives its turn to the others",
                 "[ServiceQueue][testWorkConserving]")
{
    // without high jobs the normal and low jobs share the picks and nothing waits idle
    ServiceQueue::ServiceQueue sharedQueue("shared", 20000, 3);
    addJobs(sharedQueue, "alpha", JobqDefinitions::PriorityType::NORMAL, 0, 200);
    addJobs(sharedQueue, "alpha", JobqDefinitions::PriorityType::LOW, 1000, 100);
    size_t normalCount = 0;
    size_t lowCount = 0;
    for (size_t pick = 0; pick < 300; ++pick) {
        ServiceQueue::QueuedJob queuedJob;
        REQUIRE(sharedQueue.takeJob(queuedJob));
        if (queuedJob.priorityType == JobqDefinitions::PriorityType::NORMAL) {
            ++normalCount;
        } else {
            ++lowCount;
        }
    }
    REQUIRE(normalCount == static_cast<size_t>(200));
    REQUIRE(lowCount == static_cast<size_t>(100));
    REQUIRE(sharedQueue.getQueuedCount() == static_cast<size_t>(0));

    // a lone low lane gets every pick
    addJobs(sharedQueue, "alpha", JobqDefinitions::PriorityType::LOW, 2000, 20);
    for (size_t pick = 0; pick < 20; ++pick) {
        ServiceQueue::QueuedJob queuedJob;
        REQUIRE(sharedQueue.takeJob(queuedJob));
        REQUIRE(queuedJob.priorityType == JobqDefinitions::PriorityType::LOW);
    }
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Low job still runs while high jobs keep arriving",
                 "[ServiceQueue][testLowNotStarved]")
{
    // one low job waits and a new high job arrives before every pick
    ServiceQueue::ServiceQueue busyQueue("busy", 100, 3);
    REQUIRE(busyQueue.addJob(getQueuedJob("low", 1, JobqDefinitions::PriorityType::LOW))
            == JobqDefinitions::JobqStatusType::DONE);
    size_t picksUntilLow = 0;
    bool lowTaken = false;
    for (uint64_t jobId = 100; jobId < 200 && !lowTaken; ++jobId) {
        REQUIRE(busyQueue.addJob(getQueuedJob("high", jobId, JobqDefinitions::PriorityType::HIGH))
                == JobqDefinitions::JobqStatusType::DONE);
        ServiceQueue::QueuedJob queuedJob;
        REQUIRE(busyQueue.takeJob(queuedJob));
        ++picksUntilLow;
        lowTaken = queuedJob.priorityType == JobqDefinitions::PriorityType::LOW;
    }

    // it ran after the four high picks of the round
    REQUIRE(lowTaken);
    REQUIRE(picksUntilLow == static_cast<size_t>(5));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Client with 10000 jobs does not starve a client with 10",
                 "[ServiceQueue][testClientTurns]")
{
    // the heavy client fills the queue, the light client follows
    ServiceQueue::ServiceQueue turnQueue("turns", 20000, 3);
    addJobs(turnQueue, "heavy", JobqDefinitions::PriorityType::NORMAL, 1, 10000);
    addJobs(turnQueue, "light", JobqDefinitions::PriorityType::NORMAL, 1, 10);

    // the clients alternate, so the light jobs are done after 20 picks
    std::vector<std::string> clientNames;
    std::vector<uint64_t> lightJobIds;
    for (size_t pick = 0; pick < 20; ++pick) {
        ServiceQueue::QueuedJob queuedJob;
        REQUIRE(turnQueue.takeJob(queuedJob));
        clientNames.push_back(queuedJob.jobKey.clientName);
        if (queuedJob.jobKey.clientName == "light") {
            lightJobIds.push_back(queuedJob.jobKey.jobId);
        }
    }
    for (size_t pick = 0; pick < clientNames.size(); ++pick) {
        REQUIRE(clientNames[pick] == (pick % 2 == 0 ? "heavy" : "light"));
    }
    REQUIRE(lightJobIds == std::vector<uint64_t>{1, 2, 3, 4, 5, 6, 7, 8, 9, 10});

    // the heavy client has the lane to itself afterwards
    ServiceQueue::QueuedJob queuedJob;
    REQUIRE(turnQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.jobKey.clientName == "heavy");
    REQUIRE(queuedJob.jobKey.jobId == static_cast<uint64_t>(11));
    REQUIRE(turnQueue.getQueuedCount() == static_cast<size_t>(9989));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Client that left the lane starts a new turn at the end of the order",
                 "[ServiceQueue][testClientLeavesLane]")
{
    // two clients with one job each
    REQUIRE(serviceQueue.addJob(getQueuedJob("alpha", 1)) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(serviceQueue.addJob(getQueuedJob("beta", 1)) == JobqDefinitions::JobqStatusType::DONE);
    ServiceQueue::QueuedJob queuedJob;
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.jobKey.clientName == "alpha");

    // alpha came back and waits behind beta
    REQUIRE(serviceQueue.addJob(getQueuedJob("alpha", 2)) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.jobKey.clientName == "beta");
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.jobKey.clientName == "alpha");
    REQUIRE(queuedJob.jobKey.jobId == static_cast<uint64_t>(2));
    REQUIRE_FALSE(serviceQueue.takeJob(queuedJob));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Queue refuses a new job at the bound and an unknown priority",
                 "[ServiceQueue][testBound]")
{
    // the bound is 100 queued jobs
    addJobs(serviceQueue, "alpha", JobqDefinitions::PriorityType::NORMAL, 1, 100);
    REQUIRE(serviceQueue.getQueuedCount() == static_cast<size_t>(100));
    REQUIRE(serviceQueue.addJob(getQueuedJob("beta", 1, JobqDefinitions::PriorityType::HIGH))
            == JobqDefinitions::JobqStatusType::QUEUE_FULL);
    REQUIRE(serviceQueue.addJob(getQueuedJob("alpha", 101))
            == JobqDefinitions::JobqStatusType::QUEUE_FULL);
    REQUIRE(serviceQueue.getQueuedCount() == static_cast<size_t>(100));

    // a taken job makes room for one more
    ServiceQueue::QueuedJob queuedJob;
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(serviceQueue.addJob(getQueuedJob("beta", 1, JobqDefinitions::PriorityType::HIGH))
            == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(serviceQueue.addJob(getQueuedJob("beta", 2, JobqDefinitions::PriorityType::HIGH))
            == JobqDefinitions::JobqStatusType::QUEUE_FULL);

    // an unknown priority is refused as a bad header
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(serviceQueue.addJob(getQueuedJob("beta", 3, JobqDefinitions::PriorityType::UNKNOWN))
            == JobqDefinitions::JobqStatusType::INVALID_HEADER);
    REQUIRE(serviceQueue.getQueuedCount() == static_cast<size_t>(99));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Requeued job goes to the front of its client and ignores the bound",
                 "[ServiceQueue][testRequeue]")
{
    // fill the queue to the bound with two clients
    addJobs(serviceQueue, "alpha", JobqDefinitions::PriorityType::NORMAL, 10, 50);
    addJobs(serviceQueue, "beta", JobqDefinitions::PriorityType::NORMAL, 10, 50);
    REQUIRE(serviceQueue.addJob(getQueuedJob("alpha", 99))
            == JobqDefinitions::JobqStatusType::QUEUE_FULL);

    // the requeued jobs are not refused
    serviceQueue.addRequeuedJob(getQueuedJob("alpha", 1));
    serviceQueue.addRequeuedJob(getQueuedJob("gamma", 1, JobqDefinitions::PriorityType::LOW));
    REQUIRE(serviceQueue.getQueuedCount() == static_cast<size_t>(102));
    REQUIRE(serviceQueue.getQueuedCount(JobqDefinitions::PriorityType::LOW)
            == static_cast<size_t>(1));
    REQUIRE(serviceQueue.addJob(getQueuedJob("alpha", 100))
            == JobqDefinitions::JobqStatusType::QUEUE_FULL);

    // the requeued job of alpha runs before its older jobs, beta keeps its turn
    ServiceQueue::QueuedJob queuedJob;
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.jobKey.clientName == "alpha");
    REQUIRE(queuedJob.jobKey.jobId == static_cast<uint64_t>(1));
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.jobKey.clientName == "beta");
    REQUIRE(queuedJob.jobKey.jobId == static_cast<uint64_t>(10));

    // the normal lane used its two picks of the round, the low lane follows
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.jobKey.clientName == "gamma");
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.jobKey.clientName == "alpha");
    REQUIRE(queuedJob.jobKey.jobId == static_cast<uint64_t>(10));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Requeued job of an unknown priority is kept in the normal lane",
                 "[ServiceQueue][testRequeueUnknownPriority]")
{
    // an accepted job must not be lost
    serviceQueue.addRequeuedJob(getQueuedJob("alpha", 1, JobqDefinitions::PriorityType::UNKNOWN));
    REQUIRE(serviceQueue.getQueuedCount(JobqDefinitions::PriorityType::NORMAL)
            == static_cast<size_t>(1));
    ServiceQueue::QueuedJob queuedJob;
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.priorityType == JobqDefinitions::PriorityType::NORMAL);
    REQUIRE(serviceQueue.getQueuedCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Queue with the bound zero takes only requeued jobs",
                 "[ServiceQueue][testZeroBound]")
{
    // no new job fits
    ServiceQueue::ServiceQueue closedQueue("closed", 0, 0);
    REQUIRE(closedQueue.addJob(getQueuedJob("alpha", 1))
            == JobqDefinitions::JobqStatusType::QUEUE_FULL);

    // a requeued job does
    closedQueue.addRequeuedJob(getQueuedJob("alpha", 1));
    REQUIRE(closedQueue.getQueuedCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Queued job is removed by its key from any lane",
                 "[ServiceQueue][testRemoveJob]")
{
    // jobs of two clients in three lanes with the same job id
    REQUIRE(serviceQueue.addJob(getQueuedJob("alpha", 1, JobqDefinitions::PriorityType::HIGH))
            == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(serviceQueue.addJob(getQueuedJob("alpha", 2, JobqDefinitions::PriorityType::NORMAL))
            == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(serviceQueue.addJob(getQueuedJob("alpha", 3, JobqDefinitions::PriorityType::LOW))
            == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(serviceQueue.addJob(getQueuedJob("beta", 1, JobqDefinitions::PriorityType::HIGH))
            == JobqDefinitions::JobqStatusType::DONE);
    JobTable::JobKey jobKey;
    jobKey.clientName = "alpha";
    jobKey.jobId = 3;
    REQUIRE(serviceQueue.removeJob(jobKey));
    REQUIRE(serviceQueue.getQueuedCount(JobqDefinitions::PriorityType::LOW)
            == static_cast<size_t>(0));
    REQUIRE(serviceQueue.getQueuedCount() == static_cast<size_t>(3));

    // it is gone, a second removal and a stranger find nothing
    REQUIRE_FALSE(serviceQueue.removeJob(jobKey));
    jobKey.clientName = "gamma";
    jobKey.jobId = 1;
    REQUIRE_FALSE(serviceQueue.removeJob(jobKey));
    jobKey.clientName = "alpha";
    jobKey.jobId = 99;
    REQUIRE_FALSE(serviceQueue.removeJob(jobKey));

    // the key names the client too
    jobKey.clientName = "beta";
    jobKey.jobId = 1;
    REQUIRE(serviceQueue.removeJob(jobKey));
    ServiceQueue::QueuedJob queuedJob;
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.jobKey.clientName == "alpha");
    REQUIRE(queuedJob.jobKey.jobId == static_cast<uint64_t>(1));
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.jobKey.jobId == static_cast<uint64_t>(2));
    REQUIRE_FALSE(serviceQueue.takeJob(queuedJob));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Removing the last job of a client lets the others keep their turns",
                 "[ServiceQueue][testRemoveKeepsTurns]")
{
    // three clients with two jobs each
    addJobs(serviceQueue, "alpha", JobqDefinitions::PriorityType::NORMAL, 1, 2);
    addJobs(serviceQueue, "beta", JobqDefinitions::PriorityType::NORMAL, 1, 2);
    addJobs(serviceQueue, "gamma", JobqDefinitions::PriorityType::NORMAL, 1, 2);

    // beta leaves with a middle removal of both its jobs
    JobTable::JobKey jobKey;
    jobKey.clientName = "beta";
    jobKey.jobId = 2;
    REQUIRE(serviceQueue.removeJob(jobKey));
    jobKey.jobId = 1;
    REQUIRE(serviceQueue.removeJob(jobKey));

    // the order of the others stays
    std::vector<std::string> taken;
    ServiceQueue::QueuedJob queuedJob;
    while (serviceQueue.takeJob(queuedJob)) {
        taken.push_back(queuedJob.jobKey.clientName + std::to_string(queuedJob.jobKey.jobId));
    }
    REQUIRE(taken == std::vector<std::string>{"alpha1", "gamma1", "alpha2", "gamma2"});
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Jobs whose deadline passed are removed and given back by their deadline",
                 "[ServiceQueue][testExpiry]")
{
    // jobs with deadlines in three lanes, one without a deadline
    REQUIRE(
        serviceQueue.addJob(getQueuedJob("alpha", 1, JobqDefinitions::PriorityType::NORMAL, 300ms))
        == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(serviceQueue.addJob(getQueuedJob("beta", 1, JobqDefinitions::PriorityType::HIGH, 100ms))
            == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(serviceQueue.addJob(getQueuedJob("alpha", 2, JobqDefinitions::PriorityType::LOW, 200ms))
            == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(serviceQueue.addJob(getQueuedJob("alpha", 3)) == JobqDefinitions::JobqStatusType::DONE);

    // nothing is due before the first deadline
    REQUIRE(serviceQueue.removeExpiredJobs(99ms).empty());

    // the deadline itself is due
    std::vector<ServiceQueue::QueuedJob> expiredJobs = serviceQueue.removeExpiredJobs(100ms);
    REQUIRE(expiredJobs.size() == static_cast<size_t>(1));
    REQUIRE(expiredJobs[0].jobKey.clientName == "beta");
    REQUIRE(expiredJobs[0].deadlineTime == 100ms);
    REQUIRE(serviceQueue.getQueuedCount() == static_cast<size_t>(3));
    REQUIRE(serviceQueue.getQueuedCount(JobqDefinitions::PriorityType::HIGH)
            == static_cast<size_t>(0));

    // the rest follows in the order of the deadlines, the job without a deadline stays
    expiredJobs = serviceQueue.removeExpiredJobs(1000000ms);
    REQUIRE(expiredJobs.size() == static_cast<size_t>(2));
    REQUIRE(expiredJobs[0].jobKey.jobId == static_cast<uint64_t>(2));
    REQUIRE(expiredJobs[1].jobKey.jobId == static_cast<uint64_t>(1));
    REQUIRE(serviceQueue.getQueuedCount() == static_cast<size_t>(1));
    REQUIRE(serviceQueue.removeExpiredJobs(1000000ms).empty());
    ServiceQueue::QueuedJob queuedJob;
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.jobKey.jobId == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Job that left the queue does not expire and a requeued job does",
                 "[ServiceQueue][testExpiryAfterLeaving]")
{
    // one job is taken, one is removed, one is requeued, all with the deadline 100 ms
    for (uint64_t jobId = 1; jobId <= 3; ++jobId) {
        REQUIRE(serviceQueue.addJob(
                    getQueuedJob("alpha", jobId, JobqDefinitions::PriorityType::NORMAL, 100ms))
                == JobqDefinitions::JobqStatusType::DONE);
    }
    ServiceQueue::QueuedJob queuedJob;
    REQUIRE(serviceQueue.takeJob(queuedJob));
    REQUIRE(queuedJob.jobKey.jobId == static_cast<uint64_t>(1));
    JobTable::JobKey jobKey;
    jobKey.clientName = "alpha";
    jobKey.jobId = 2;
    REQUIRE(serviceQueue.removeJob(jobKey));
    REQUIRE(serviceQueue.removeExpiredJobs(100ms).size() == static_cast<size_t>(1));

    // the taken job came back from a lost worker and is due now
    serviceQueue.addRequeuedJob(queuedJob);
    const std::vector<ServiceQueue::QueuedJob> expiredJobs = serviceQueue.removeExpiredJobs(100ms);
    REQUIRE(expiredJobs.size() == static_cast<size_t>(1));
    REQUIRE(expiredJobs[0].jobKey.jobId == static_cast<uint64_t>(1));
    REQUIRE(serviceQueue.getQueuedCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Dead letters are bounded, the oldest is dropped and counted",
                 "[ServiceQueue][testDeadLetters]")
{
    // the ring keeps three dead letters
    for (uint64_t jobId = 1; jobId <= 5; ++jobId) {
        serviceQueue.addDeadLetter(getDeadLetter(jobId));
    }
    REQUIRE(serviceQueue.getDeadLetterCount() == static_cast<size_t>(3));
    REQUIRE(serviceQueue.getDroppedDeadLetterCount() == static_cast<uint64_t>(2));

    // the listing starts with the newest
    std::vector<JobqMessages::DeadLetter> deadLetters = serviceQueue.getDeadLetters(10);
    REQUIRE(deadLetters.size() == static_cast<size_t>(3));
    REQUIRE(deadLetters[0].jobId == static_cast<uint64_t>(5));
    REQUIRE(deadLetters[1].jobId == static_cast<uint64_t>(4));
    REQUIRE(deadLetters[2].jobId == static_cast<uint64_t>(3));
    REQUIRE(deadLetters[0].clientName == "client");
    REQUIRE(deadLetters[0].service == "render");
    REQUIRE(deadLetters[0].jobqStatusType == JobqDefinitions::JobqStatusType::DEAD_LETTERED);
    REQUIRE(deadLetters[0].failedTime == 5ms);

    // the maximum count cuts the listing
    deadLetters = serviceQueue.getDeadLetters(2);
    REQUIRE(deadLetters.size() == static_cast<size_t>(2));
    REQUIRE(deadLetters[1].jobId == static_cast<uint64_t>(4));
    REQUIRE(serviceQueue.getDeadLetters(0).empty());
    REQUIRE(serviceQueue.getDeadLetterCount() == static_cast<size_t>(3));
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Queue without room for dead letters counts them as dropped",
                 "[ServiceQueue][testNoDeadLetterRoom]")
{
    // the ring has the size zero
    ServiceQueue::ServiceQueue smallQueue("small", 10, 0);
    smallQueue.addDeadLetter(getDeadLetter(1));
    smallQueue.addDeadLetter(getDeadLetter(2));
    REQUIRE(smallQueue.getDeadLetterCount() == static_cast<size_t>(0));
    REQUIRE(smallQueue.getDroppedDeadLetterCount() == static_cast<uint64_t>(2));
    REQUIRE(smallQueue.getDeadLetters(5).empty());
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Dead letters of the default bound hold no payload and stay bounded",
                 "[ServiceQueue][testDeadLetterBound]")
{
    // more dead letters than the settings keep
    ServiceQueue::ServiceQueue deadQueue("dead",
                                         JobqSettings::MAXIMUM_QUEUED_JOB_COUNT,
                                         JobqSettings::MAXIMUM_DEAD_LETTER_COUNT);
    const uint64_t total = JobqSettings::MAXIMUM_DEAD_LETTER_COUNT + 50;
    for (uint64_t jobId = 1; jobId <= total; ++jobId) {
        deadQueue.addDeadLetter(getDeadLetter(jobId));
    }
    REQUIRE(deadQueue.getDeadLetterCount() == JobqSettings::MAXIMUM_DEAD_LETTER_COUNT);
    REQUIRE(deadQueue.getDroppedDeadLetterCount() == static_cast<uint64_t>(50));
    const std::vector<JobqMessages::DeadLetter> deadLetters = deadQueue.getDeadLetters(
        JobqSettings::MAXIMUM_LISTED_DEAD_LETTER_COUNT);
    REQUIRE(deadLetters.size() == JobqSettings::MAXIMUM_LISTED_DEAD_LETTER_COUNT);
    REQUIRE(deadLetters.front().jobId == total);
}

TEST_CASE_METHOD(TestServiceQueue,
                 "Mixed operations keep the counts and lose no job",
                 "[ServiceQueue][testRandomOperations]")
{
    // a model of the queued jobs checks every step
    ServiceQueue::ServiceQueue randomQueue("random", 500, 3);
    std::set<std::pair<std::string, uint64_t>> model;
    uint64_t state = 12345;
    uint64_t nextJobId = 1;
    const std::vector<std::string> clientNames = {"alpha", "beta", "gamma", "delta"};
    for (size_t step = 0; step < 6000; ++step) {
        // a simple generator picks the operation
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        const uint64_t choice = (state >> 33) % 10;
        const std::string &clientName = clientNames[(state >> 40) % clientNames.size()];
        if (choice < 5) {
            const JobqDefinitions::PriorityType priorityType = JobqDefinitions::toPriorityType(
                static_cast<uint8_t>(1 + (state >> 45) % 3));
            const std::chrono::milliseconds deadlineTime = (state >> 50) % 2 == 0
                                                               ? std::chrono::milliseconds(
                                                                     1 + (state >> 52) % 400)
                                                               : 0ms;
            const ServiceQueue::QueuedJob queuedJob = getQueuedJob(clientName,
                                                                   nextJobId,
                                                                   priorityType,
                                                                   deadlineTime);
            if (randomQueue.addJob(queuedJob) == JobqDefinitions::JobqStatusType::DONE) {
                model.insert(std::make_pair(clientName, nextJobId));
            }
            ++nextJobId;
        } else if (choice < 8) {
            ServiceQueue::QueuedJob queuedJob;
            if (randomQueue.takeJob(queuedJob)) {
                REQUIRE(
                    model.erase(std::make_pair(queuedJob.jobKey.clientName, queuedJob.jobKey.jobId))
                    == static_cast<size_t>(1));
            } else {
                REQUIRE(model.empty());
            }
        } else if (choice < 9) {
            JobTable::JobKey jobKey;
            jobKey.clientName = clientName;
            jobKey.jobId = 1 + (state >> 20) % nextJobId;
            REQUIRE(randomQueue.removeJob(jobKey)
                    == (model.erase(std::make_pair(jobKey.clientName, jobKey.jobId)) == 1));
        } else {
            const std::chrono::milliseconds currentTime(step % 400);
            const std::vector<ServiceQueue::QueuedJob> expiredJobs = randomQueue.removeExpiredJobs(
                currentTime);
            std::for_each(expiredJobs.cbegin(),
                          expiredJobs.cend(),
                          [currentTime, &model](const ServiceQueue::QueuedJob &expiredJob) {
                              // only a job with a deadline that passed expires, and only once
                              REQUIRE_FALSE(expiredJob.deadlineTime == 0ms);
                              REQUIRE(expiredJob.deadlineTime <= currentTime);
                              REQUIRE(model.erase(std::make_pair(expiredJob.jobKey.clientName,
                                                                 expiredJob.jobKey.jobId))
                                      == static_cast<size_t>(1));
                          });
        }
        REQUIRE(randomQueue.getQueuedCount() == model.size());
    }

    // the lane counts add up and the queue gives back exactly the jobs of the model
    REQUIRE(randomQueue.getQueuedCount(JobqDefinitions::PriorityType::HIGH)
                + randomQueue.getQueuedCount(JobqDefinitions::PriorityType::NORMAL)
                + randomQueue.getQueuedCount(JobqDefinitions::PriorityType::LOW)
            == model.size());
    ServiceQueue::QueuedJob queuedJob;
    while (randomQueue.takeJob(queuedJob)) {
        REQUIRE(model.erase(std::make_pair(queuedJob.jobKey.clientName, queuedJob.jobKey.jobId))
                == static_cast<size_t>(1));
    }
    REQUIRE(model.empty());
    REQUIRE(randomQueue.removeExpiredJobs(1000000ms).empty());
}
