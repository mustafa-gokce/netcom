#ifndef NETCOM_JOBQ_DEFINITIONS_H
#define NETCOM_JOBQ_DEFINITIONS_H

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "../../../core/include/Definitions.h"

namespace netcom::JobqDefinitions {

constexpr uint16_t MINIMUM_JOBQ_MESSAGE_TYPE = 0x0200; // lowest message type of the jobq range
constexpr uint16_t MAXIMUM_JOBQ_MESSAGE_TYPE = 0x02FF; // highest message type of the jobq range

constexpr uint8_t JOBQ_PROTOCOL_VERSION = 2;         // jobq protocol version of this build
constexpr uint8_t MINIMUM_JOBQ_PROTOCOL_VERSION = 1; // oldest worker protocol that a broker accepts

constexpr size_t SUBMIT_FIELD_COUNT = 4; // fields of a submit request array with the client name
constexpr size_t UNNAMED_SUBMIT_FIELD_COUNT
    = 3; // fields of the older submit request layout, without the name
constexpr size_t ACCEPTED_FIELD_COUNT = 2;          // fields of an accepted response array
constexpr size_t REJECTED_FIELD_COUNT = 3;          // fields of a rejected response array
constexpr size_t READY_FIELD_COUNT = 4;             // fields of a ready message array
constexpr size_t JOB_FIELD_COUNT = 3;               // fields of a job message array
constexpr size_t RESULT_FIELD_COUNT = 7;            // fields of a result message array
constexpr size_t FAILED_FIELD_COUNT = 4;            // fields of a failed message array
constexpr size_t DISCONNECT_FIELD_COUNT = 2;        // fields of a disconnect message array
constexpr size_t CHUNK_FIELD_COUNT = 4;             // fields of a chunk message array
constexpr size_t CREDIT_FIELD_COUNT = 3;            // fields of a credit message array
constexpr size_t STATISTICS_FIELD_COUNT = 5;        // fields of a statistics message array
constexpr size_t SERVICE_STATISTIC_FIELD_COUNT = 7; // fields of one service of a statistics message
constexpr size_t TRACE_FIELD_COUNT = 7;             // fields of a trace message array
constexpr size_t PEER_STATE_FIELD_COUNT = 2;        // fields of a peer state message array
constexpr size_t DEAD_LETTER_FIELD_COUNT = 6;       // fields of one dead letter of a listing

constexpr size_t CLIENT_ROUTING_FRAME_COUNT = 1; // routing frames of a client message at the broker
constexpr size_t TAP_ROUTING_FRAME_COUNT = 2; // routing frames of a client message through the tap
constexpr size_t WORKER_ROUTING_FRAME_COUNT = 1; // routing frames of a worker message at the broker

constexpr std::string_view MMI_PREFIX = "mmi.";                  // services that the broker answers
constexpr std::string_view MMI_SERVICE = "mmi.service";          // discovery of a service by name
constexpr std::string_view MMI_DEAD_LETTERS = "mmi.deadletters"; // dead letters of a service
constexpr std::string_view SERVICE_FOUND_REPLY = "200";     // discovery reply of a served service
constexpr std::string_view SERVICE_NOT_FOUND_REPLY = "404"; // discovery reply of an unknown service
constexpr std::string_view STATISTICS_TOPIC = "jobq.statistics"; // topic of the statistics feed
constexpr std::string_view TRACE_TOPIC = "jobq.trace";           // topic of the job trace events
constexpr std::string_view PEER_STATE_TOPIC = "jobq.peer";       // topic of the Binary Star state

/*
 * Jobq message type, the range 0x0200 to 0x02FF of the envelope message type.
 * HEARTBEAT is the generic message type of the library.
 */
enum class MessageType : uint16_t {
    UNKNOWN = 0x0000,    // unknown jobq message type
    SUBMIT = 0x0201,     // client submits a job to a service
    ACCEPTED = 0x0202,   // broker stored and queued a submitted job
    REJECTED = 0x0203,   // broker refused a submitted job
    READY = 0x0204,      // worker registers for a service with its credit
    JOB = 0x0205,        // broker hands a job to a worker
    RESULT = 0x0206,     // worker answers a job, the broker forwards it to the client
    FAILED = 0x0207,     // broker tells the client that a job ended without a result
    DISCONNECT = 0x0208, // broker or worker ends their registration
    CHUNK = 0x0209,      // one chunk of a large result with its data frame
    CREDIT = 0x020A,     // client grants a worker chunks of a large result
    STATISTICS = 0x020B, // broker publishes its counters
    TRACE = 0x020C,      // broker publishes a state change of a traced job
    PEER_STATE = 0x020D, // broker of a pair publishes its Binary Star state
};

/*
 * Jobq message type to integer.
 */
uint16_t fromMessageType(MessageType messageType);

/*
 * Integer to jobq message type.
 */
MessageType toMessageType(uint16_t messageType);

/*
 * Job header keys.
 */
enum class HeaderKey : uint8_t {
    UNKNOWN,
    SERVICE,
    PRIORITY,
    DEADLINE,
    TRACE,
    ATTEMPT,
};

/*
 * Job header key to string.
 */
std::string_view fromHeaderKey(HeaderKey headerKey);

/*
 * String to job header key.
 */
HeaderKey toHeaderKey(std::string_view headerKey);

/*
 * Priority type of a job.
 */
enum class PriorityType : uint8_t {
    UNKNOWN = 0, // unknown priority
    LOW = 1,     // job runs when the higher lanes leave room
    NORMAL = 2,  // job of the default lane
    HIGH = 3,    // job of the lane with the most picks per round
};

/*
 * Priority type to integer.
 */
uint8_t fromPriorityType(PriorityType priorityType);

/*
 * Integer to priority type.
 */
PriorityType toPriorityType(uint8_t priorityType);

/*
 * Job state type, the states of the job state machine.
 */
enum class JobStateType : uint8_t {
    UNKNOWN = 0,       // unknown job state
    QUEUED = 1,        // job waits in the queue of its service
    RUNNING = 2,       // job runs on a worker
    DONE = 3,          // job finished with a result
    FAILED = 4,        // job ended without a result and is not retried
    DEAD_LETTERED = 5, // job failed every attempt and is quarantined
};

/*
 * Job state type to string.
 */
std::string_view fromJobStateType(JobStateType jobStateType);

/*
 * String to job state type.
 */
JobStateType toJobStateType(std::string_view jobStateType);

/*
 * Jobq status type, the outcome of a job and the reason of a refusal.
 */
enum class JobqStatusType : uint8_t {
    UNKNOWN = 0,              // reason not given or not understood
    DONE = 1,                 // job finished and its result follows
    QUEUE_FULL = 2,           // bounded queue of the service is full
    QUOTA_EXCEEDED = 3,       // client is above its submission rate or its unfinished jobs
    PAYLOAD_TOO_LARGE = 4,    // payload is above the maximum payload size
    DEADLINE_EXPIRED = 5,     // deadline passed before a worker finished the job
    DEAD_LETTERED = 6,        // job failed its maximum attempts and is quarantined
    WORKER_FAILED = 7,        // worker can not run the job, a retry would fail again
    NOT_AUTHORISED = 8,       // key of the peer may not use the service or the role
    DRAINING = 9,             // broker or worker stops and takes no new work
    NOT_ACTIVE = 10,          // broker is the passive one of its pair
    UNSUPPORTED_VERSION = 11, // jobq protocol version of the worker is not accepted
    UNKNOWN_WORKER = 12,      // broker does not know the worker, it must send READY again
    TOO_MANY_SERVICES = 13,   // broker serves the maximum number of services
    INVALID_HEADER = 14,      // header misses the service or holds a value out of range
    CANCELLED = 15,           // stream of a large result was given up
    CORRUPT_RESULT = 16,      // large result failed its size or CRC32 check
};

/*
 * Jobq status type to integer.
 */
uint8_t fromJobqStatusType(JobqStatusType jobqStatusType);

/*
 * Integer to jobq status type.
 */
JobqStatusType toJobqStatusType(uint8_t jobqStatusType);

/*
 * Pair state type, the states of the Binary Star pair.
 */
enum class PairStateType : uint8_t {
    UNKNOWN = 0, // unknown pair state
    PRIMARY = 1, // primary broker waits for its peer or a client
    BACKUP = 2,  // backup broker waits for its peer
    ACTIVE = 3,  // broker serves clients and workers
    PASSIVE = 4, // broker stands by and refuses clients and workers
};

/*
 * Pair state type to integer.
 */
uint8_t fromPairStateType(PairStateType pairStateType);

/*
 * Integer to pair state type.
 */
PairStateType toPairStateType(uint8_t pairStateType);

/*
 * Job event type, the steps of a job that a trace shows.
 */
enum class JobEventType : uint8_t {
    UNKNOWN = 0,       // unknown job event
    SUBMITTED = 1,     // broker received the job
    JOURNALED = 2,     // broker stored the job in its journal
    QUEUED = 3,        // job entered the queue of its service
    DISPATCHED = 4,    // job went to a worker
    REQUEUED = 5,      // job came back to the queue after its worker was lost
    FINISHED = 6,      // worker answered the job
    DELIVERED = 7,     // result went to the client
    FAILED = 8,        // job ended without a result
    DEAD_LETTERED = 9, // job was quarantined after its last attempt
    RECOVERED = 10,    // job came back from the journal after a restart
};

/*
 * Job event type to integer.
 */
uint8_t fromJobEventType(JobEventType jobEventType);

/*
 * Integer to job event type.
 */
JobEventType toJobEventType(uint8_t jobEventType);

/*
 * Worker state type, the states of a worker as the broker and the worker see it.
 */
enum class WorkerStateType : uint8_t {
    UNKNOWN = 0,    // unknown worker state
    CONNECTING = 1, // worker connects and has not sent READY
    READY = 2,      // worker has credit for jobs
    BUSY = 3,       // worker runs as many jobs as its credit allows
    SUSPECT = 4,    // worker was silent for more than one heartbeat period
    EXPIRED = 5,    // worker was silent for the liveness count and is forgotten
};

/*
 * Worker state type to string.
 */
std::string_view fromWorkerStateType(WorkerStateType workerStateType);

/*
 * String to worker state type.
 */
WorkerStateType toWorkerStateType(std::string_view workerStateType);

/*
 * Get jobq message type as text.
 */
[[nodiscard]] std::string_view getMessageTypeText(MessageType messageType);

/*
 * Get jobq status type as text.
 */
[[nodiscard]] std::string_view getJobqStatusTypeText(JobqStatusType jobqStatusType);

/*
 * Get job event type as text.
 */
[[nodiscard]] std::string_view getJobEventTypeText(JobEventType jobEventType);

/*
 * Get pair state type as text.
 */
[[nodiscard]] std::string_view getPairStateTypeText(PairStateType pairStateType);

/*
 * Get whether a message type lies in the jobq range.
 */
[[nodiscard]] bool isJobqMessageType(uint16_t messageType);

/*
 * Get whether a service name belongs to the broker itself, the mmi namespace.
 */
[[nodiscard]] bool isInternalService(std::string_view service);

} // namespace netcom::JobqDefinitions

// check definitions
static_assert(netcom::JobqDefinitions::MINIMUM_JOBQ_MESSAGE_TYPE
                  > netcom::Definitions::MAXIMUM_GENERIC_MESSAGE_TYPE,
              "Minimum jobq message type must be above the generic range");
static_assert(netcom::JobqDefinitions::MINIMUM_JOBQ_PROTOCOL_VERSION
                  <= netcom::JobqDefinitions::JOBQ_PROTOCOL_VERSION,
              "Minimum jobq protocol version must be at most the jobq protocol version");

#endif // NETCOM_JOBQ_DEFINITIONS_H
