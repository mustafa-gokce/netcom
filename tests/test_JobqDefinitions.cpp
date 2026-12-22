#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>

#include <catch2/catch_all.hpp>

#include "../apps/jobq/include/JobqDefinitions.h"
#include "../core/include/Definitions.h"

using namespace netcom;

class TestJobqDefinitions
{
public:
    /*
     * Jobq definitions test fixture.
     */
    TestJobqDefinitions() = default;
    ~TestJobqDefinitions() = default;

    // delete copy and move operators
    TestJobqDefinitions(const TestJobqDefinitions &other) = delete;
    TestJobqDefinitions &operator=(const TestJobqDefinitions &other) = delete;
    TestJobqDefinitions(TestJobqDefinitions &&other) noexcept = delete;
    TestJobqDefinitions &operator=(TestJobqDefinitions &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Jobq message type can be converted to integer",
                 "[JobqDefinitions][fromMessageType]")
{
    // check every value
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::UNKNOWN)
            == static_cast<uint64_t>(0));
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::SUBMIT)
            == static_cast<uint64_t>(0x0201));
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::ACCEPTED)
            == static_cast<uint64_t>(0x0202));
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::REJECTED)
            == static_cast<uint64_t>(0x0203));
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::READY)
            == static_cast<uint64_t>(0x0204));
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::JOB)
            == static_cast<uint64_t>(0x0205));
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT)
            == static_cast<uint64_t>(0x0206));
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::FAILED)
            == static_cast<uint64_t>(0x0207));
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::DISCONNECT)
            == static_cast<uint64_t>(0x0208));
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CHUNK)
            == static_cast<uint64_t>(0x0209));
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CREDIT)
            == static_cast<uint64_t>(0x020A));
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::STATISTICS)
            == static_cast<uint64_t>(0x020B));
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::TRACE)
            == static_cast<uint64_t>(0x020C));
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::PEER_STATE)
            == static_cast<uint64_t>(0x020D));

    // check that every value lies in the jobq range and the generic range is below
    REQUIRE(Definitions::MAXIMUM_GENERIC_MESSAGE_TYPE < JobqDefinitions::MINIMUM_JOBQ_MESSAGE_TYPE);
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::SUBMIT)
            >= JobqDefinitions::MINIMUM_JOBQ_MESSAGE_TYPE);
    REQUIRE(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::PEER_STATE)
            <= JobqDefinitions::MAXIMUM_JOBQ_MESSAGE_TYPE);
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Jobq message type can be converted from integer",
                 "[JobqDefinitions][toMessageType]")
{
    // check every value
    REQUIRE(JobqDefinitions::toMessageType(0x0000) == JobqDefinitions::MessageType::UNKNOWN);
    REQUIRE(JobqDefinitions::toMessageType(0x0201) == JobqDefinitions::MessageType::SUBMIT);
    REQUIRE(JobqDefinitions::toMessageType(0x0202) == JobqDefinitions::MessageType::ACCEPTED);
    REQUIRE(JobqDefinitions::toMessageType(0x0203) == JobqDefinitions::MessageType::REJECTED);
    REQUIRE(JobqDefinitions::toMessageType(0x0204) == JobqDefinitions::MessageType::READY);
    REQUIRE(JobqDefinitions::toMessageType(0x0205) == JobqDefinitions::MessageType::JOB);
    REQUIRE(JobqDefinitions::toMessageType(0x0206) == JobqDefinitions::MessageType::RESULT);
    REQUIRE(JobqDefinitions::toMessageType(0x0207) == JobqDefinitions::MessageType::FAILED);
    REQUIRE(JobqDefinitions::toMessageType(0x0208) == JobqDefinitions::MessageType::DISCONNECT);
    REQUIRE(JobqDefinitions::toMessageType(0x0209) == JobqDefinitions::MessageType::CHUNK);
    REQUIRE(JobqDefinitions::toMessageType(0x020A) == JobqDefinitions::MessageType::CREDIT);
    REQUIRE(JobqDefinitions::toMessageType(0x020B) == JobqDefinitions::MessageType::STATISTICS);
    REQUIRE(JobqDefinitions::toMessageType(0x020C) == JobqDefinitions::MessageType::TRACE);
    REQUIRE(JobqDefinitions::toMessageType(0x020D) == JobqDefinitions::MessageType::PEER_STATE);

    // check the numbers around the range and inside it that no message uses
    REQUIRE(JobqDefinitions::toMessageType(0x0200) == JobqDefinitions::MessageType::UNKNOWN);
    REQUIRE(JobqDefinitions::toMessageType(0x020E) == JobqDefinitions::MessageType::UNKNOWN);
    REQUIRE(JobqDefinitions::toMessageType(0x02FF) == JobqDefinitions::MessageType::UNKNOWN);
    REQUIRE(JobqDefinitions::toMessageType(0x0001) == JobqDefinitions::MessageType::UNKNOWN);
    REQUIRE(JobqDefinitions::toMessageType(0xFFFF) == JobqDefinitions::MessageType::UNKNOWN);
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Job header key can be converted to string",
                 "[JobqDefinitions][fromHeaderKey]")
{
    // check every key
    REQUIRE(JobqDefinitions::fromHeaderKey(JobqDefinitions::HeaderKey::UNKNOWN).empty());
    REQUIRE(JobqDefinitions::fromHeaderKey(JobqDefinitions::HeaderKey::SERVICE) == "service");
    REQUIRE(JobqDefinitions::fromHeaderKey(JobqDefinitions::HeaderKey::PRIORITY) == "priority");
    REQUIRE(JobqDefinitions::fromHeaderKey(JobqDefinitions::HeaderKey::DEADLINE) == "deadline");
    REQUIRE(JobqDefinitions::fromHeaderKey(JobqDefinitions::HeaderKey::TRACE) == "trace");
    REQUIRE(JobqDefinitions::fromHeaderKey(JobqDefinitions::HeaderKey::ATTEMPT) == "attempt");

    // check a value outside the enum
    REQUIRE(JobqDefinitions::fromHeaderKey(static_cast<JobqDefinitions::HeaderKey>(0xFF)).empty());
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Job header key can be converted from string",
                 "[JobqDefinitions][toHeaderKey]")
{
    // check every key
    REQUIRE(JobqDefinitions::toHeaderKey("service") == JobqDefinitions::HeaderKey::SERVICE);
    REQUIRE(JobqDefinitions::toHeaderKey("priority") == JobqDefinitions::HeaderKey::PRIORITY);
    REQUIRE(JobqDefinitions::toHeaderKey("deadline") == JobqDefinitions::HeaderKey::DEADLINE);
    REQUIRE(JobqDefinitions::toHeaderKey("trace") == JobqDefinitions::HeaderKey::TRACE);
    REQUIRE(JobqDefinitions::toHeaderKey("attempt") == JobqDefinitions::HeaderKey::ATTEMPT);

    // check names that are no key, the match is exact
    REQUIRE(JobqDefinitions::toHeaderKey("") == JobqDefinitions::HeaderKey::UNKNOWN);
    REQUIRE(JobqDefinitions::toHeaderKey("Service") == JobqDefinitions::HeaderKey::UNKNOWN);
    REQUIRE(JobqDefinitions::toHeaderKey("service ") == JobqDefinitions::HeaderKey::UNKNOWN);
    REQUIRE(JobqDefinitions::toHeaderKey("servic") == JobqDefinitions::HeaderKey::UNKNOWN);
    REQUIRE(JobqDefinitions::toHeaderKey("x-note") == JobqDefinitions::HeaderKey::UNKNOWN);
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Priority type can be converted to integer",
                 "[JobqDefinitions][fromPriorityType]")
{
    // check every value
    REQUIRE(JobqDefinitions::fromPriorityType(JobqDefinitions::PriorityType::UNKNOWN)
            == static_cast<uint64_t>(0));
    REQUIRE(JobqDefinitions::fromPriorityType(JobqDefinitions::PriorityType::LOW)
            == static_cast<uint64_t>(1));
    REQUIRE(JobqDefinitions::fromPriorityType(JobqDefinitions::PriorityType::NORMAL)
            == static_cast<uint64_t>(2));
    REQUIRE(JobqDefinitions::fromPriorityType(JobqDefinitions::PriorityType::HIGH)
            == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Priority type can be converted from integer",
                 "[JobqDefinitions][toPriorityType]")
{
    // check every value
    REQUIRE(JobqDefinitions::toPriorityType(0) == JobqDefinitions::PriorityType::UNKNOWN);
    REQUIRE(JobqDefinitions::toPriorityType(1) == JobqDefinitions::PriorityType::LOW);
    REQUIRE(JobqDefinitions::toPriorityType(2) == JobqDefinitions::PriorityType::NORMAL);
    REQUIRE(JobqDefinitions::toPriorityType(3) == JobqDefinitions::PriorityType::HIGH);

    // check the numbers after the last value
    REQUIRE(JobqDefinitions::toPriorityType(4) == JobqDefinitions::PriorityType::UNKNOWN);
    REQUIRE(JobqDefinitions::toPriorityType(0xFF) == JobqDefinitions::PriorityType::UNKNOWN);
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Jobq status type can be converted to integer",
                 "[JobqDefinitions][fromJobqStatusType]")
{
    // check every value
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::UNKNOWN)
            == static_cast<uint64_t>(0));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::DONE)
            == static_cast<uint64_t>(1));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::QUEUE_FULL)
            == static_cast<uint64_t>(2));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED)
            == static_cast<uint64_t>(3));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::PAYLOAD_TOO_LARGE)
            == static_cast<uint64_t>(4));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED)
            == static_cast<uint64_t>(5));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::DEAD_LETTERED)
            == static_cast<uint64_t>(6));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::WORKER_FAILED)
            == static_cast<uint64_t>(7));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::NOT_AUTHORISED)
            == static_cast<uint64_t>(8));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::DRAINING)
            == static_cast<uint64_t>(9));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::NOT_ACTIVE)
            == static_cast<uint64_t>(10));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::UNSUPPORTED_VERSION)
            == static_cast<uint64_t>(11));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::UNKNOWN_WORKER)
            == static_cast<uint64_t>(12));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::TOO_MANY_SERVICES)
            == static_cast<uint64_t>(13));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::INVALID_HEADER)
            == static_cast<uint64_t>(14));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::CANCELLED)
            == static_cast<uint64_t>(15));
    REQUIRE(JobqDefinitions::fromJobqStatusType(JobqDefinitions::JobqStatusType::CORRUPT_RESULT)
            == static_cast<uint64_t>(16));
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Jobq status type can be converted from integer",
                 "[JobqDefinitions][toJobqStatusType]")
{
    // check every value
    REQUIRE(JobqDefinitions::toJobqStatusType(0) == JobqDefinitions::JobqStatusType::UNKNOWN);
    REQUIRE(JobqDefinitions::toJobqStatusType(1) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(JobqDefinitions::toJobqStatusType(2) == JobqDefinitions::JobqStatusType::QUEUE_FULL);
    REQUIRE(JobqDefinitions::toJobqStatusType(3) == JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED);
    REQUIRE(JobqDefinitions::toJobqStatusType(4)
            == JobqDefinitions::JobqStatusType::PAYLOAD_TOO_LARGE);
    REQUIRE(JobqDefinitions::toJobqStatusType(5)
            == JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED);
    REQUIRE(JobqDefinitions::toJobqStatusType(6) == JobqDefinitions::JobqStatusType::DEAD_LETTERED);
    REQUIRE(JobqDefinitions::toJobqStatusType(7) == JobqDefinitions::JobqStatusType::WORKER_FAILED);
    REQUIRE(JobqDefinitions::toJobqStatusType(8) == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
    REQUIRE(JobqDefinitions::toJobqStatusType(9) == JobqDefinitions::JobqStatusType::DRAINING);
    REQUIRE(JobqDefinitions::toJobqStatusType(10) == JobqDefinitions::JobqStatusType::NOT_ACTIVE);
    REQUIRE(JobqDefinitions::toJobqStatusType(11)
            == JobqDefinitions::JobqStatusType::UNSUPPORTED_VERSION);
    REQUIRE(JobqDefinitions::toJobqStatusType(12)
            == JobqDefinitions::JobqStatusType::UNKNOWN_WORKER);
    REQUIRE(JobqDefinitions::toJobqStatusType(13)
            == JobqDefinitions::JobqStatusType::TOO_MANY_SERVICES);
    REQUIRE(JobqDefinitions::toJobqStatusType(14)
            == JobqDefinitions::JobqStatusType::INVALID_HEADER);
    REQUIRE(JobqDefinitions::toJobqStatusType(15) == JobqDefinitions::JobqStatusType::CANCELLED);
    REQUIRE(JobqDefinitions::toJobqStatusType(16)
            == JobqDefinitions::JobqStatusType::CORRUPT_RESULT);

    // check the numbers after the last value
    REQUIRE(JobqDefinitions::toJobqStatusType(17) == JobqDefinitions::JobqStatusType::UNKNOWN);
    REQUIRE(JobqDefinitions::toJobqStatusType(0xFF) == JobqDefinitions::JobqStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Pair state type can be converted to integer",
                 "[JobqDefinitions][fromPairStateType]")
{
    // check every value
    REQUIRE(JobqDefinitions::fromPairStateType(JobqDefinitions::PairStateType::UNKNOWN)
            == static_cast<uint64_t>(0));
    REQUIRE(JobqDefinitions::fromPairStateType(JobqDefinitions::PairStateType::PRIMARY)
            == static_cast<uint64_t>(1));
    REQUIRE(JobqDefinitions::fromPairStateType(JobqDefinitions::PairStateType::BACKUP)
            == static_cast<uint64_t>(2));
    REQUIRE(JobqDefinitions::fromPairStateType(JobqDefinitions::PairStateType::ACTIVE)
            == static_cast<uint64_t>(3));
    REQUIRE(JobqDefinitions::fromPairStateType(JobqDefinitions::PairStateType::PASSIVE)
            == static_cast<uint64_t>(4));
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Pair state type can be converted from integer",
                 "[JobqDefinitions][toPairStateType]")
{
    // check every value
    REQUIRE(JobqDefinitions::toPairStateType(0) == JobqDefinitions::PairStateType::UNKNOWN);
    REQUIRE(JobqDefinitions::toPairStateType(1) == JobqDefinitions::PairStateType::PRIMARY);
    REQUIRE(JobqDefinitions::toPairStateType(2) == JobqDefinitions::PairStateType::BACKUP);
    REQUIRE(JobqDefinitions::toPairStateType(3) == JobqDefinitions::PairStateType::ACTIVE);
    REQUIRE(JobqDefinitions::toPairStateType(4) == JobqDefinitions::PairStateType::PASSIVE);

    // check the numbers after the last value
    REQUIRE(JobqDefinitions::toPairStateType(5) == JobqDefinitions::PairStateType::UNKNOWN);
    REQUIRE(JobqDefinitions::toPairStateType(0xFF) == JobqDefinitions::PairStateType::UNKNOWN);
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Job event type can be converted to integer",
                 "[JobqDefinitions][fromJobEventType]")
{
    // check every value
    REQUIRE(JobqDefinitions::fromJobEventType(JobqDefinitions::JobEventType::UNKNOWN)
            == static_cast<uint64_t>(0));
    REQUIRE(JobqDefinitions::fromJobEventType(JobqDefinitions::JobEventType::SUBMITTED)
            == static_cast<uint64_t>(1));
    REQUIRE(JobqDefinitions::fromJobEventType(JobqDefinitions::JobEventType::JOURNALED)
            == static_cast<uint64_t>(2));
    REQUIRE(JobqDefinitions::fromJobEventType(JobqDefinitions::JobEventType::QUEUED)
            == static_cast<uint64_t>(3));
    REQUIRE(JobqDefinitions::fromJobEventType(JobqDefinitions::JobEventType::DISPATCHED)
            == static_cast<uint64_t>(4));
    REQUIRE(JobqDefinitions::fromJobEventType(JobqDefinitions::JobEventType::REQUEUED)
            == static_cast<uint64_t>(5));
    REQUIRE(JobqDefinitions::fromJobEventType(JobqDefinitions::JobEventType::FINISHED)
            == static_cast<uint64_t>(6));
    REQUIRE(JobqDefinitions::fromJobEventType(JobqDefinitions::JobEventType::DELIVERED)
            == static_cast<uint64_t>(7));
    REQUIRE(JobqDefinitions::fromJobEventType(JobqDefinitions::JobEventType::FAILED)
            == static_cast<uint64_t>(8));
    REQUIRE(JobqDefinitions::fromJobEventType(JobqDefinitions::JobEventType::DEAD_LETTERED)
            == static_cast<uint64_t>(9));
    REQUIRE(JobqDefinitions::fromJobEventType(JobqDefinitions::JobEventType::RECOVERED)
            == static_cast<uint64_t>(10));
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Job event type can be converted from integer",
                 "[JobqDefinitions][toJobEventType]")
{
    // check every value
    REQUIRE(JobqDefinitions::toJobEventType(0) == JobqDefinitions::JobEventType::UNKNOWN);
    REQUIRE(JobqDefinitions::toJobEventType(1) == JobqDefinitions::JobEventType::SUBMITTED);
    REQUIRE(JobqDefinitions::toJobEventType(2) == JobqDefinitions::JobEventType::JOURNALED);
    REQUIRE(JobqDefinitions::toJobEventType(3) == JobqDefinitions::JobEventType::QUEUED);
    REQUIRE(JobqDefinitions::toJobEventType(4) == JobqDefinitions::JobEventType::DISPATCHED);
    REQUIRE(JobqDefinitions::toJobEventType(5) == JobqDefinitions::JobEventType::REQUEUED);
    REQUIRE(JobqDefinitions::toJobEventType(6) == JobqDefinitions::JobEventType::FINISHED);
    REQUIRE(JobqDefinitions::toJobEventType(7) == JobqDefinitions::JobEventType::DELIVERED);
    REQUIRE(JobqDefinitions::toJobEventType(8) == JobqDefinitions::JobEventType::FAILED);
    REQUIRE(JobqDefinitions::toJobEventType(9) == JobqDefinitions::JobEventType::DEAD_LETTERED);
    REQUIRE(JobqDefinitions::toJobEventType(10) == JobqDefinitions::JobEventType::RECOVERED);

    // check the numbers after the last value
    REQUIRE(JobqDefinitions::toJobEventType(11) == JobqDefinitions::JobEventType::UNKNOWN);
    REQUIRE(JobqDefinitions::toJobEventType(0xFF) == JobqDefinitions::JobEventType::UNKNOWN);
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Job state type can be converted to string",
                 "[JobqDefinitions][fromJobStateType]")
{
    // check every value
    REQUIRE(JobqDefinitions::fromJobStateType(JobqDefinitions::JobStateType::UNKNOWN) == "UNKNOWN");
    REQUIRE(JobqDefinitions::fromJobStateType(JobqDefinitions::JobStateType::QUEUED) == "QUEUED");
    REQUIRE(JobqDefinitions::fromJobStateType(JobqDefinitions::JobStateType::RUNNING) == "RUNNING");
    REQUIRE(JobqDefinitions::fromJobStateType(JobqDefinitions::JobStateType::DONE) == "DONE");
    REQUIRE(JobqDefinitions::fromJobStateType(JobqDefinitions::JobStateType::FAILED) == "FAILED");
    REQUIRE(JobqDefinitions::fromJobStateType(JobqDefinitions::JobStateType::DEAD_LETTERED)
            == "DEAD_LETTERED");

    // check a value outside the enum
    REQUIRE(JobqDefinitions::fromJobStateType(static_cast<JobqDefinitions::JobStateType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Job state type can be converted from string",
                 "[JobqDefinitions][toJobStateType]")
{
    // check every value
    REQUIRE(JobqDefinitions::toJobStateType("QUEUED") == JobqDefinitions::JobStateType::QUEUED);
    REQUIRE(JobqDefinitions::toJobStateType("RUNNING") == JobqDefinitions::JobStateType::RUNNING);
    REQUIRE(JobqDefinitions::toJobStateType("DONE") == JobqDefinitions::JobStateType::DONE);
    REQUIRE(JobqDefinitions::toJobStateType("FAILED") == JobqDefinitions::JobStateType::FAILED);
    REQUIRE(JobqDefinitions::toJobStateType("DEAD_LETTERED")
            == JobqDefinitions::JobStateType::DEAD_LETTERED);

    // check names that are no value, the match is exact
    REQUIRE(JobqDefinitions::toJobStateType("UNKNOWN") == JobqDefinitions::JobStateType::UNKNOWN);
    REQUIRE(JobqDefinitions::toJobStateType("") == JobqDefinitions::JobStateType::UNKNOWN);
    REQUIRE(JobqDefinitions::toJobStateType("queued") == JobqDefinitions::JobStateType::UNKNOWN);
    REQUIRE(JobqDefinitions::toJobStateType("QUEUED ") == JobqDefinitions::JobStateType::UNKNOWN);
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Worker state type can be converted to string",
                 "[JobqDefinitions][fromWorkerStateType]")
{
    // check every value
    REQUIRE(JobqDefinitions::fromWorkerStateType(JobqDefinitions::WorkerStateType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(JobqDefinitions::fromWorkerStateType(JobqDefinitions::WorkerStateType::CONNECTING)
            == "CONNECTING");
    REQUIRE(JobqDefinitions::fromWorkerStateType(JobqDefinitions::WorkerStateType::READY)
            == "READY");
    REQUIRE(JobqDefinitions::fromWorkerStateType(JobqDefinitions::WorkerStateType::BUSY) == "BUSY");
    REQUIRE(JobqDefinitions::fromWorkerStateType(JobqDefinitions::WorkerStateType::SUSPECT)
            == "SUSPECT");
    REQUIRE(JobqDefinitions::fromWorkerStateType(JobqDefinitions::WorkerStateType::EXPIRED)
            == "EXPIRED");

    // check a value outside the enum
    REQUIRE(JobqDefinitions::fromWorkerStateType(static_cast<JobqDefinitions::WorkerStateType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Worker state type can be converted from string",
                 "[JobqDefinitions][toWorkerStateType]")
{
    // check every value
    REQUIRE(JobqDefinitions::toWorkerStateType("CONNECTING")
            == JobqDefinitions::WorkerStateType::CONNECTING);
    REQUIRE(JobqDefinitions::toWorkerStateType("READY") == JobqDefinitions::WorkerStateType::READY);
    REQUIRE(JobqDefinitions::toWorkerStateType("BUSY") == JobqDefinitions::WorkerStateType::BUSY);
    REQUIRE(JobqDefinitions::toWorkerStateType("SUSPECT")
            == JobqDefinitions::WorkerStateType::SUSPECT);
    REQUIRE(JobqDefinitions::toWorkerStateType("EXPIRED")
            == JobqDefinitions::WorkerStateType::EXPIRED);

    // check names that are no value, the match is exact
    REQUIRE(JobqDefinitions::toWorkerStateType("UNKNOWN")
            == JobqDefinitions::WorkerStateType::UNKNOWN);
    REQUIRE(JobqDefinitions::toWorkerStateType("") == JobqDefinitions::WorkerStateType::UNKNOWN);
    REQUIRE(JobqDefinitions::toWorkerStateType("connecting")
            == JobqDefinitions::WorkerStateType::UNKNOWN);
    REQUIRE(JobqDefinitions::toWorkerStateType("CONNECTING ")
            == JobqDefinitions::WorkerStateType::UNKNOWN);
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Jobq message type can be shown as text",
                 "[JobqDefinitions][getMessageTypeText]")
{
    // check every value
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::UNKNOWN) == "UNKNOWN");
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::SUBMIT) == "SUBMIT");
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::ACCEPTED)
            == "ACCEPTED");
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::REJECTED)
            == "REJECTED");
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::READY) == "READY");
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::JOB) == "JOB");
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::RESULT) == "RESULT");
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::FAILED) == "FAILED");
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::DISCONNECT)
            == "DISCONNECT");
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::CHUNK) == "CHUNK");
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::CREDIT) == "CREDIT");
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::STATISTICS)
            == "STATISTICS");
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::TRACE) == "TRACE");
    REQUIRE(JobqDefinitions::getMessageTypeText(JobqDefinitions::MessageType::PEER_STATE)
            == "PEER_STATE");

    // check a value outside the enum
    REQUIRE(JobqDefinitions::getMessageTypeText(static_cast<JobqDefinitions::MessageType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Jobq status type can be shown as text",
                 "[JobqDefinitions][getJobqStatusTypeText]")
{
    // check every value
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::DONE) == "DONE");
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::QUEUE_FULL)
            == "QUEUE_FULL");
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED)
            == "QUOTA_EXCEEDED");
    REQUIRE(
        JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::PAYLOAD_TOO_LARGE)
        == "PAYLOAD_TOO_LARGE");
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED)
            == "DEADLINE_EXPIRED");
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::DEAD_LETTERED)
            == "DEAD_LETTERED");
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::WORKER_FAILED)
            == "WORKER_FAILED");
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::NOT_AUTHORISED)
            == "NOT_AUTHORISED");
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::DRAINING)
            == "DRAINING");
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::NOT_ACTIVE)
            == "NOT_ACTIVE");
    REQUIRE(
        JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::UNSUPPORTED_VERSION)
        == "UNSUPPORTED_VERSION");
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::UNKNOWN_WORKER)
            == "UNKNOWN_WORKER");
    REQUIRE(
        JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::TOO_MANY_SERVICES)
        == "TOO_MANY_SERVICES");
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::INVALID_HEADER)
            == "INVALID_HEADER");
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::CANCELLED)
            == "CANCELLED");
    REQUIRE(JobqDefinitions::getJobqStatusTypeText(JobqDefinitions::JobqStatusType::CORRUPT_RESULT)
            == "CORRUPT_RESULT");

    // check a value outside the enum
    REQUIRE(
        JobqDefinitions::getJobqStatusTypeText(static_cast<JobqDefinitions::JobqStatusType>(0xFF))
        == "UNKNOWN");
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Job event type can be shown as text",
                 "[JobqDefinitions][getJobEventTypeText]")
{
    // check every value
    REQUIRE(JobqDefinitions::getJobEventTypeText(JobqDefinitions::JobEventType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(JobqDefinitions::getJobEventTypeText(JobqDefinitions::JobEventType::SUBMITTED)
            == "SUBMITTED");
    REQUIRE(JobqDefinitions::getJobEventTypeText(JobqDefinitions::JobEventType::JOURNALED)
            == "JOURNALED");
    REQUIRE(JobqDefinitions::getJobEventTypeText(JobqDefinitions::JobEventType::QUEUED) == "QUEUED");
    REQUIRE(JobqDefinitions::getJobEventTypeText(JobqDefinitions::JobEventType::DISPATCHED)
            == "DISPATCHED");
    REQUIRE(JobqDefinitions::getJobEventTypeText(JobqDefinitions::JobEventType::REQUEUED)
            == "REQUEUED");
    REQUIRE(JobqDefinitions::getJobEventTypeText(JobqDefinitions::JobEventType::FINISHED)
            == "FINISHED");
    REQUIRE(JobqDefinitions::getJobEventTypeText(JobqDefinitions::JobEventType::DELIVERED)
            == "DELIVERED");
    REQUIRE(JobqDefinitions::getJobEventTypeText(JobqDefinitions::JobEventType::FAILED) == "FAILED");
    REQUIRE(JobqDefinitions::getJobEventTypeText(JobqDefinitions::JobEventType::DEAD_LETTERED)
            == "DEAD_LETTERED");
    REQUIRE(JobqDefinitions::getJobEventTypeText(JobqDefinitions::JobEventType::RECOVERED)
            == "RECOVERED");

    // check a value outside the enum
    REQUIRE(JobqDefinitions::getJobEventTypeText(static_cast<JobqDefinitions::JobEventType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Pair state type can be shown as text",
                 "[JobqDefinitions][getPairStateTypeText]")
{
    // check every value
    REQUIRE(JobqDefinitions::getPairStateTypeText(JobqDefinitions::PairStateType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(JobqDefinitions::getPairStateTypeText(JobqDefinitions::PairStateType::PRIMARY)
            == "PRIMARY");
    REQUIRE(JobqDefinitions::getPairStateTypeText(JobqDefinitions::PairStateType::BACKUP)
            == "BACKUP");
    REQUIRE(JobqDefinitions::getPairStateTypeText(JobqDefinitions::PairStateType::ACTIVE)
            == "ACTIVE");
    REQUIRE(JobqDefinitions::getPairStateTypeText(JobqDefinitions::PairStateType::PASSIVE)
            == "PASSIVE");

    // check a value outside the enum
    REQUIRE(JobqDefinitions::getPairStateTypeText(static_cast<JobqDefinitions::PairStateType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Jobq message type range holds exactly the defined message types",
                 "[JobqDefinitions][isJobqMessageType]")
{
    // check every defined value
    REQUIRE(JobqDefinitions::isJobqMessageType(0x0201));
    REQUIRE(JobqDefinitions::isJobqMessageType(0x0202));
    REQUIRE(JobqDefinitions::isJobqMessageType(0x0203));
    REQUIRE(JobqDefinitions::isJobqMessageType(0x0204));
    REQUIRE(JobqDefinitions::isJobqMessageType(0x0205));
    REQUIRE(JobqDefinitions::isJobqMessageType(0x0206));
    REQUIRE(JobqDefinitions::isJobqMessageType(0x0207));
    REQUIRE(JobqDefinitions::isJobqMessageType(0x0208));
    REQUIRE(JobqDefinitions::isJobqMessageType(0x0209));
    REQUIRE(JobqDefinitions::isJobqMessageType(0x020A));
    REQUIRE(JobqDefinitions::isJobqMessageType(0x020B));
    REQUIRE(JobqDefinitions::isJobqMessageType(0x020C));
    REQUIRE(JobqDefinitions::isJobqMessageType(0x020D));

    // check that no other number of the range, below it or above it counts
    std::set<uint16_t> definedTypes;
    definedTypes.insert(0x0201);
    definedTypes.insert(0x0202);
    definedTypes.insert(0x0203);
    definedTypes.insert(0x0204);
    definedTypes.insert(0x0205);
    definedTypes.insert(0x0206);
    definedTypes.insert(0x0207);
    definedTypes.insert(0x0208);
    definedTypes.insert(0x0209);
    definedTypes.insert(0x020A);
    definedTypes.insert(0x020B);
    definedTypes.insert(0x020C);
    definedTypes.insert(0x020D);
    size_t jobqCount = 0;
    size_t mismatchCount = 0;
    for (uint32_t messageType = 0; messageType <= 0xFFFF; ++messageType) {
        const uint16_t value = static_cast<uint16_t>(messageType);
        const bool defined = definedTypes.find(value) != definedTypes.cend();
        if (JobqDefinitions::isJobqMessageType(value) != defined) {
            ++mismatchCount;
        }
        if (JobqDefinitions::isJobqMessageType(value)) {
            ++jobqCount;
        }
    }
    REQUIRE(mismatchCount == static_cast<size_t>(0));
    REQUIRE(jobqCount == static_cast<size_t>(13));

    // check the generic heartbeat that jobq shares
    REQUIRE_FALSE(JobqDefinitions::isJobqMessageType(
        Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT)));
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Internal service is a name of the mmi namespace",
                 "[JobqDefinitions][isInternalService]")
{
    // check the services that the broker answers
    REQUIRE(JobqDefinitions::isInternalService(JobqDefinitions::MMI_SERVICE));
    REQUIRE(JobqDefinitions::isInternalService(JobqDefinitions::MMI_DEAD_LETTERS));
    REQUIRE(JobqDefinitions::isInternalService("mmi.anything"));
    REQUIRE(JobqDefinitions::isInternalService("mmi."));

    // check names that only look like the namespace
    REQUIRE_FALSE(JobqDefinitions::isInternalService(""));
    REQUIRE_FALSE(JobqDefinitions::isInternalService("mmi"));
    REQUIRE_FALSE(JobqDefinitions::isInternalService("mmi_service"));
    REQUIRE_FALSE(JobqDefinitions::isInternalService("MMI.service"));
    REQUIRE_FALSE(JobqDefinitions::isInternalService(" mmi.service"));
    REQUIRE_FALSE(JobqDefinitions::isInternalService("xmmi.service"));
    REQUIRE_FALSE(JobqDefinitions::isInternalService("render"));
}

TEST_CASE_METHOD(TestJobqDefinitions,
                 "Jobq constants are consistent",
                 "[JobqDefinitions][constants]")
{
    // check the field counts of the bodies of the protocol
    REQUIRE(JobqDefinitions::SUBMIT_FIELD_COUNT == static_cast<uint64_t>(4));
    REQUIRE(JobqDefinitions::UNNAMED_SUBMIT_FIELD_COUNT == static_cast<uint64_t>(3));
    REQUIRE(JobqDefinitions::ACCEPTED_FIELD_COUNT == static_cast<uint64_t>(2));
    REQUIRE(JobqDefinitions::REJECTED_FIELD_COUNT == static_cast<uint64_t>(3));
    REQUIRE(JobqDefinitions::READY_FIELD_COUNT == static_cast<uint64_t>(4));
    REQUIRE(JobqDefinitions::JOB_FIELD_COUNT == static_cast<uint64_t>(3));
    REQUIRE(JobqDefinitions::RESULT_FIELD_COUNT == static_cast<uint64_t>(7));
    REQUIRE(JobqDefinitions::FAILED_FIELD_COUNT == static_cast<uint64_t>(4));
    REQUIRE(JobqDefinitions::DISCONNECT_FIELD_COUNT == static_cast<uint64_t>(2));
    REQUIRE(JobqDefinitions::CHUNK_FIELD_COUNT == static_cast<uint64_t>(4));
    REQUIRE(JobqDefinitions::CREDIT_FIELD_COUNT == static_cast<uint64_t>(3));
    REQUIRE(JobqDefinitions::STATISTICS_FIELD_COUNT == static_cast<uint64_t>(5));
    REQUIRE(JobqDefinitions::SERVICE_STATISTIC_FIELD_COUNT == static_cast<uint64_t>(7));
    REQUIRE(JobqDefinitions::TRACE_FIELD_COUNT == static_cast<uint64_t>(7));
    REQUIRE(JobqDefinitions::PEER_STATE_FIELD_COUNT == static_cast<uint64_t>(2));
    REQUIRE(JobqDefinitions::DEAD_LETTER_FIELD_COUNT == static_cast<uint64_t>(6));

    // check the protocol versions, a broker accepts version 1 and builds version 2
    REQUIRE(JobqDefinitions::JOBQ_PROTOCOL_VERSION == static_cast<uint64_t>(2));
    REQUIRE(JobqDefinitions::MINIMUM_JOBQ_PROTOCOL_VERSION == static_cast<uint64_t>(1));

    // check the topics and the discovery replies
    REQUIRE(JobqDefinitions::STATISTICS_TOPIC == "jobq.statistics");
    REQUIRE(JobqDefinitions::TRACE_TOPIC == "jobq.trace");
    REQUIRE(JobqDefinitions::PEER_STATE_TOPIC == "jobq.peer");
    REQUIRE(JobqDefinitions::SERVICE_FOUND_REPLY == "200");
    REQUIRE(JobqDefinitions::SERVICE_NOT_FOUND_REPLY == "404");
    REQUIRE(JobqDefinitions::MMI_PREFIX == "mmi.");
}
