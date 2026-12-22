#include "../include/JobqDefinitions.h"

namespace netcom::JobqDefinitions {

uint16_t fromMessageType(const MessageType messageType)
{
    return static_cast<uint16_t>(messageType);
}

MessageType toMessageType(const uint16_t messageType)
{
    switch (static_cast<MessageType>(messageType)) {
    case MessageType::SUBMIT: {
        return MessageType::SUBMIT;
    }
    case MessageType::ACCEPTED: {
        return MessageType::ACCEPTED;
    }
    case MessageType::REJECTED: {
        return MessageType::REJECTED;
    }
    case MessageType::READY: {
        return MessageType::READY;
    }
    case MessageType::JOB: {
        return MessageType::JOB;
    }
    case MessageType::RESULT: {
        return MessageType::RESULT;
    }
    case MessageType::FAILED: {
        return MessageType::FAILED;
    }
    case MessageType::DISCONNECT: {
        return MessageType::DISCONNECT;
    }
    case MessageType::CHUNK: {
        return MessageType::CHUNK;
    }
    case MessageType::CREDIT: {
        return MessageType::CREDIT;
    }
    case MessageType::STATISTICS: {
        return MessageType::STATISTICS;
    }
    case MessageType::TRACE: {
        return MessageType::TRACE;
    }
    case MessageType::PEER_STATE: {
        return MessageType::PEER_STATE;
    }
    case MessageType::UNKNOWN:
    default: {
        return MessageType::UNKNOWN;
    }
    }
}

std::string_view fromHeaderKey(const HeaderKey headerKey)
{
    switch (headerKey) {
    case HeaderKey::SERVICE: {
        return {"service"};
    }
    case HeaderKey::PRIORITY: {
        return {"priority"};
    }
    case HeaderKey::DEADLINE: {
        return {"deadline"};
    }
    case HeaderKey::TRACE: {
        return {"trace"};
    }
    case HeaderKey::ATTEMPT: {
        return {"attempt"};
    }
    case HeaderKey::UNKNOWN:
    default: {
        return {};
    }
    }
}

HeaderKey toHeaderKey(const std::string_view headerKey)
{
    if (headerKey == std::string_view("service")) {
        return HeaderKey::SERVICE;
    }
    if (headerKey == std::string_view("priority")) {
        return HeaderKey::PRIORITY;
    }
    if (headerKey == std::string_view("deadline")) {
        return HeaderKey::DEADLINE;
    }
    if (headerKey == std::string_view("trace")) {
        return HeaderKey::TRACE;
    }
    if (headerKey == std::string_view("attempt")) {
        return HeaderKey::ATTEMPT;
    }
    return HeaderKey::UNKNOWN;
}

uint8_t fromPriorityType(const PriorityType priorityType)
{
    return static_cast<uint8_t>(priorityType);
}

PriorityType toPriorityType(const uint8_t priorityType)
{
    switch (static_cast<PriorityType>(priorityType)) {
    case PriorityType::LOW: {
        return PriorityType::LOW;
    }
    case PriorityType::NORMAL: {
        return PriorityType::NORMAL;
    }
    case PriorityType::HIGH: {
        return PriorityType::HIGH;
    }
    case PriorityType::UNKNOWN:
    default: {
        return PriorityType::UNKNOWN;
    }
    }
}

std::string_view fromJobStateType(const JobStateType jobStateType)
{
    switch (jobStateType) {
    case JobStateType::QUEUED: {
        return {"QUEUED"};
    }
    case JobStateType::RUNNING: {
        return {"RUNNING"};
    }
    case JobStateType::DONE: {
        return {"DONE"};
    }
    case JobStateType::FAILED: {
        return {"FAILED"};
    }
    case JobStateType::DEAD_LETTERED: {
        return {"DEAD_LETTERED"};
    }
    case JobStateType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

JobStateType toJobStateType(const std::string_view jobStateType)
{
    if (jobStateType == std::string_view("QUEUED")) {
        return JobStateType::QUEUED;
    }
    if (jobStateType == std::string_view("RUNNING")) {
        return JobStateType::RUNNING;
    }
    if (jobStateType == std::string_view("DONE")) {
        return JobStateType::DONE;
    }
    if (jobStateType == std::string_view("FAILED")) {
        return JobStateType::FAILED;
    }
    if (jobStateType == std::string_view("DEAD_LETTERED")) {
        return JobStateType::DEAD_LETTERED;
    }
    return JobStateType::UNKNOWN;
}

uint8_t fromJobqStatusType(const JobqStatusType jobqStatusType)
{
    return static_cast<uint8_t>(jobqStatusType);
}

JobqStatusType toJobqStatusType(const uint8_t jobqStatusType)
{
    switch (static_cast<JobqStatusType>(jobqStatusType)) {
    case JobqStatusType::DONE: {
        return JobqStatusType::DONE;
    }
    case JobqStatusType::QUEUE_FULL: {
        return JobqStatusType::QUEUE_FULL;
    }
    case JobqStatusType::QUOTA_EXCEEDED: {
        return JobqStatusType::QUOTA_EXCEEDED;
    }
    case JobqStatusType::PAYLOAD_TOO_LARGE: {
        return JobqStatusType::PAYLOAD_TOO_LARGE;
    }
    case JobqStatusType::DEADLINE_EXPIRED: {
        return JobqStatusType::DEADLINE_EXPIRED;
    }
    case JobqStatusType::DEAD_LETTERED: {
        return JobqStatusType::DEAD_LETTERED;
    }
    case JobqStatusType::WORKER_FAILED: {
        return JobqStatusType::WORKER_FAILED;
    }
    case JobqStatusType::NOT_AUTHORISED: {
        return JobqStatusType::NOT_AUTHORISED;
    }
    case JobqStatusType::DRAINING: {
        return JobqStatusType::DRAINING;
    }
    case JobqStatusType::NOT_ACTIVE: {
        return JobqStatusType::NOT_ACTIVE;
    }
    case JobqStatusType::UNSUPPORTED_VERSION: {
        return JobqStatusType::UNSUPPORTED_VERSION;
    }
    case JobqStatusType::UNKNOWN_WORKER: {
        return JobqStatusType::UNKNOWN_WORKER;
    }
    case JobqStatusType::TOO_MANY_SERVICES: {
        return JobqStatusType::TOO_MANY_SERVICES;
    }
    case JobqStatusType::INVALID_HEADER: {
        return JobqStatusType::INVALID_HEADER;
    }
    case JobqStatusType::CANCELLED: {
        return JobqStatusType::CANCELLED;
    }
    case JobqStatusType::CORRUPT_RESULT: {
        return JobqStatusType::CORRUPT_RESULT;
    }
    case JobqStatusType::UNKNOWN:
    default: {
        return JobqStatusType::UNKNOWN;
    }
    }
}

uint8_t fromPairStateType(const PairStateType pairStateType)
{
    return static_cast<uint8_t>(pairStateType);
}

PairStateType toPairStateType(const uint8_t pairStateType)
{
    switch (static_cast<PairStateType>(pairStateType)) {
    case PairStateType::PRIMARY: {
        return PairStateType::PRIMARY;
    }
    case PairStateType::BACKUP: {
        return PairStateType::BACKUP;
    }
    case PairStateType::ACTIVE: {
        return PairStateType::ACTIVE;
    }
    case PairStateType::PASSIVE: {
        return PairStateType::PASSIVE;
    }
    case PairStateType::UNKNOWN:
    default: {
        return PairStateType::UNKNOWN;
    }
    }
}

uint8_t fromJobEventType(const JobEventType jobEventType)
{
    return static_cast<uint8_t>(jobEventType);
}

JobEventType toJobEventType(const uint8_t jobEventType)
{
    switch (static_cast<JobEventType>(jobEventType)) {
    case JobEventType::SUBMITTED: {
        return JobEventType::SUBMITTED;
    }
    case JobEventType::JOURNALED: {
        return JobEventType::JOURNALED;
    }
    case JobEventType::QUEUED: {
        return JobEventType::QUEUED;
    }
    case JobEventType::DISPATCHED: {
        return JobEventType::DISPATCHED;
    }
    case JobEventType::REQUEUED: {
        return JobEventType::REQUEUED;
    }
    case JobEventType::FINISHED: {
        return JobEventType::FINISHED;
    }
    case JobEventType::DELIVERED: {
        return JobEventType::DELIVERED;
    }
    case JobEventType::FAILED: {
        return JobEventType::FAILED;
    }
    case JobEventType::DEAD_LETTERED: {
        return JobEventType::DEAD_LETTERED;
    }
    case JobEventType::RECOVERED: {
        return JobEventType::RECOVERED;
    }
    case JobEventType::UNKNOWN:
    default: {
        return JobEventType::UNKNOWN;
    }
    }
}

std::string_view fromWorkerStateType(const WorkerStateType workerStateType)
{
    switch (workerStateType) {
    case WorkerStateType::CONNECTING: {
        return {"CONNECTING"};
    }
    case WorkerStateType::READY: {
        return {"READY"};
    }
    case WorkerStateType::BUSY: {
        return {"BUSY"};
    }
    case WorkerStateType::SUSPECT: {
        return {"SUSPECT"};
    }
    case WorkerStateType::EXPIRED: {
        return {"EXPIRED"};
    }
    case WorkerStateType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

WorkerStateType toWorkerStateType(const std::string_view workerStateType)
{
    if (workerStateType == std::string_view("CONNECTING")) {
        return WorkerStateType::CONNECTING;
    }
    if (workerStateType == std::string_view("READY")) {
        return WorkerStateType::READY;
    }
    if (workerStateType == std::string_view("BUSY")) {
        return WorkerStateType::BUSY;
    }
    if (workerStateType == std::string_view("SUSPECT")) {
        return WorkerStateType::SUSPECT;
    }
    if (workerStateType == std::string_view("EXPIRED")) {
        return WorkerStateType::EXPIRED;
    }
    return WorkerStateType::UNKNOWN;
}

std::string_view getMessageTypeText(const MessageType messageType)
{
    switch (messageType) {
    case MessageType::SUBMIT: {
        return {"SUBMIT"};
    }
    case MessageType::ACCEPTED: {
        return {"ACCEPTED"};
    }
    case MessageType::REJECTED: {
        return {"REJECTED"};
    }
    case MessageType::READY: {
        return {"READY"};
    }
    case MessageType::JOB: {
        return {"JOB"};
    }
    case MessageType::RESULT: {
        return {"RESULT"};
    }
    case MessageType::FAILED: {
        return {"FAILED"};
    }
    case MessageType::DISCONNECT: {
        return {"DISCONNECT"};
    }
    case MessageType::CHUNK: {
        return {"CHUNK"};
    }
    case MessageType::CREDIT: {
        return {"CREDIT"};
    }
    case MessageType::STATISTICS: {
        return {"STATISTICS"};
    }
    case MessageType::TRACE: {
        return {"TRACE"};
    }
    case MessageType::PEER_STATE: {
        return {"PEER_STATE"};
    }
    case MessageType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

std::string_view getJobqStatusTypeText(const JobqStatusType jobqStatusType)
{
    switch (jobqStatusType) {
    case JobqStatusType::DONE: {
        return {"DONE"};
    }
    case JobqStatusType::QUEUE_FULL: {
        return {"QUEUE_FULL"};
    }
    case JobqStatusType::QUOTA_EXCEEDED: {
        return {"QUOTA_EXCEEDED"};
    }
    case JobqStatusType::PAYLOAD_TOO_LARGE: {
        return {"PAYLOAD_TOO_LARGE"};
    }
    case JobqStatusType::DEADLINE_EXPIRED: {
        return {"DEADLINE_EXPIRED"};
    }
    case JobqStatusType::DEAD_LETTERED: {
        return {"DEAD_LETTERED"};
    }
    case JobqStatusType::WORKER_FAILED: {
        return {"WORKER_FAILED"};
    }
    case JobqStatusType::NOT_AUTHORISED: {
        return {"NOT_AUTHORISED"};
    }
    case JobqStatusType::DRAINING: {
        return {"DRAINING"};
    }
    case JobqStatusType::NOT_ACTIVE: {
        return {"NOT_ACTIVE"};
    }
    case JobqStatusType::UNSUPPORTED_VERSION: {
        return {"UNSUPPORTED_VERSION"};
    }
    case JobqStatusType::UNKNOWN_WORKER: {
        return {"UNKNOWN_WORKER"};
    }
    case JobqStatusType::TOO_MANY_SERVICES: {
        return {"TOO_MANY_SERVICES"};
    }
    case JobqStatusType::INVALID_HEADER: {
        return {"INVALID_HEADER"};
    }
    case JobqStatusType::CANCELLED: {
        return {"CANCELLED"};
    }
    case JobqStatusType::CORRUPT_RESULT: {
        return {"CORRUPT_RESULT"};
    }
    case JobqStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

std::string_view getJobEventTypeText(const JobEventType jobEventType)
{
    switch (jobEventType) {
    case JobEventType::SUBMITTED: {
        return {"SUBMITTED"};
    }
    case JobEventType::JOURNALED: {
        return {"JOURNALED"};
    }
    case JobEventType::QUEUED: {
        return {"QUEUED"};
    }
    case JobEventType::DISPATCHED: {
        return {"DISPATCHED"};
    }
    case JobEventType::REQUEUED: {
        return {"REQUEUED"};
    }
    case JobEventType::FINISHED: {
        return {"FINISHED"};
    }
    case JobEventType::DELIVERED: {
        return {"DELIVERED"};
    }
    case JobEventType::FAILED: {
        return {"FAILED"};
    }
    case JobEventType::DEAD_LETTERED: {
        return {"DEAD_LETTERED"};
    }
    case JobEventType::RECOVERED: {
        return {"RECOVERED"};
    }
    case JobEventType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

std::string_view getPairStateTypeText(const PairStateType pairStateType)
{
    switch (pairStateType) {
    case PairStateType::PRIMARY: {
        return {"PRIMARY"};
    }
    case PairStateType::BACKUP: {
        return {"BACKUP"};
    }
    case PairStateType::ACTIVE: {
        return {"ACTIVE"};
    }
    case PairStateType::PASSIVE: {
        return {"PASSIVE"};
    }
    case PairStateType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

bool isJobqMessageType(const uint16_t messageType)
{
    // expose whether the number is one of the defined message types
    return toMessageType(messageType) != MessageType::UNKNOWN;
}

bool isInternalService(const std::string_view service)
{
    // expose whether the service name starts with the internal prefix
    return service.substr(0, MMI_PREFIX.size()) == MMI_PREFIX;
}

} // namespace netcom::JobqDefinitions
