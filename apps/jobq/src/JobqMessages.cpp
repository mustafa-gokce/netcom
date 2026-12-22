#include "../include/JobqMessages.h"

#include <algorithm>
#include <limits>

#include "../../../core/include/Settings.h"
#include "../../../message/include/MessageReader.h"
#include "../../../message/include/MessageWriter.h"
#include "../include/JobqSettings.h"

namespace netcom::JobqMessages {

namespace {

/*
 * Get the result of writing the fields of a message and keep the written bytes when it succeeded.
 */
[[nodiscard]] Definitions::MessageStatusType getBuiltMessageStatusType(
    const MessageWriter::MessageWriter &messageWriter, std::vector<uint8_t> &bytes)
{
    // fields must be within the limits
    if (!messageWriter.getValid()) {
        bytes.clear();
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }

    // keep the bytes
    bytes = messageWriter.getBytes();

    // message built successfully
    return Definitions::MessageStatusType::DECODED;
}

/*
 * Get the result of decoding the bytes of a message as an array of at least the field count.
 */
[[nodiscard]] Definitions::MessageStatusType getOpenedMessageStatusType(
    const uint8_t *data,
    const size_t size,
    const size_t fieldCount,
    std::vector<msgpack::object> &elements,
    MessageReader::MessageReader &messageReader)
{
    // bytes must be a message
    const Definitions::MessageStatusType openedMessageStatusType = messageReader.open(data, size);
    if (openedMessageStatusType != Definitions::MessageStatusType::DECODED) {
        return openedMessageStatusType;
    }

    // message must be an array that holds the fields
    if (!MessageReader::readArray(messageReader.getObject(), fieldCount, elements)) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // message opened successfully
    return Definitions::MessageStatusType::DECODED;
}

/*
 * Write a time span as unsigned milliseconds, a negative one as zero.
 */
void writeMilliseconds(MessageWriter::MessageWriter &messageWriter,
                       const std::chrono::milliseconds time)
{
    // a time span is never negative on the wire
    messageWriter.writeUint(
        static_cast<uint64_t>(std::max(time, std::chrono::milliseconds::zero()).count()));
}

/*
 * Read unsigned milliseconds, get false for another type and for a value above the largest time span.
 */
[[nodiscard]] bool readMilliseconds(const msgpack::object &object, std::chrono::milliseconds &time)
{
    // value must fit a time span
    uint64_t value = 0;
    if (!MessageReader::readUint64(object, value)
        || value > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        return false;
    }

    // keep the time span
    time = std::chrono::milliseconds(static_cast<int64_t>(value));
    return true;
}

/*
 * Read a status, get false for a number that is no status, zero is a status only when none is allowed.
 */
[[nodiscard]] bool readJobqStatusType(const msgpack::object &object,
                                      const bool noneAllowed,
                                      JobqDefinitions::JobqStatusType &jobqStatusType)
{
    // value must be a small number
    uint8_t value = 0;
    if (!MessageReader::readUint8(object, value)) {
        return false;
    }

    // zero stands for no status where the message allows it
    if (value == 0 && noneAllowed) {
        jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
        return true;
    }

    // number must name a status
    const JobqDefinitions::JobqStatusType readType = JobqDefinitions::toJobqStatusType(value);
    if (readType == JobqDefinitions::JobqStatusType::UNKNOWN) {
        return false;
    }

    // keep the status
    jobqStatusType = readType;
    return true;
}

/*
 * Read a pair state, get false for a number that is no pair state.
 */
[[nodiscard]] bool readPairStateType(const msgpack::object &object,
                                     JobqDefinitions::PairStateType &pairStateType)
{
    // value must be a small number
    uint8_t value = 0;
    if (!MessageReader::readUint8(object, value)) {
        return false;
    }

    // number must name a pair state
    const JobqDefinitions::PairStateType readType = JobqDefinitions::toPairStateType(value);
    if (readType == JobqDefinitions::PairStateType::UNKNOWN) {
        return false;
    }

    // keep the pair state
    pairStateType = readType;
    return true;
}

/*
 * Read a job event, get false for a number that is no job event.
 */
[[nodiscard]] bool readJobEventType(const msgpack::object &object,
                                    JobqDefinitions::JobEventType &jobEventType)
{
    // value must be a small number
    uint8_t value = 0;
    if (!MessageReader::readUint8(object, value)) {
        return false;
    }

    // number must name a job event
    const JobqDefinitions::JobEventType readType = JobqDefinitions::toJobEventType(value);
    if (readType == JobqDefinitions::JobEventType::UNKNOWN) {
        return false;
    }

    // keep the job event
    jobEventType = readType;
    return true;
}

/*
 * Read a service name of 1 to the maximum number of bytes.
 */
[[nodiscard]] bool readServiceName(const msgpack::object &object, std::string &service)
{
    // a service always has a name
    return MessageReader::readString(object, JobqSettings::MAXIMUM_SERVICE_NAME_SIZE, service)
           && !service.empty();
}

/*
 * Read a name of a peer, empty or up to the maximum number of bytes.
 */
[[nodiscard]] bool readPeerName(const msgpack::object &object, std::string &name)
{
    // an empty name stands for none
    return MessageReader::readString(object, JobqSettings::MAXIMUM_PEER_NAME_SIZE, name);
}

/*
 * Read a credit of 1 to the maximum worker credit.
 */
[[nodiscard]] bool readCredit(const msgpack::object &object, uint32_t &credit)
{
    // a credit of zero would stop the flow for good
    return MessageReader::readUint32(object, credit) && credit >= 1
           && credit <= JobqSettings::MAXIMUM_WORKER_CREDIT;
}

/*
 * Write the header of a job as a map of its keys, the attempt only when the message carries it.
 * A deadline and a trace id of zero stand for none and are not written.
 */
void writeJobHeader(MessageWriter::MessageWriter &messageWriter,
                    const JobHeader &jobHeader,
                    const bool attemptWritten)
{
    // count the keys, the service and the priority are always written
    uint32_t keyCount = 2;
    if (jobHeader.deadline != std::chrono::milliseconds::zero()) {
        ++keyCount;
    }
    if (jobHeader.traceId != 0) {
        ++keyCount;
    }
    if (attemptWritten) {
        ++keyCount;
    }

    // write the keys that are always there
    messageWriter.writeMap(keyCount);
    messageWriter.writeString(JobqDefinitions::fromHeaderKey(JobqDefinitions::HeaderKey::SERVICE));
    messageWriter.writeString(jobHeader.service);
    messageWriter.writeString(JobqDefinitions::fromHeaderKey(JobqDefinitions::HeaderKey::PRIORITY));
    messageWriter.writeUint(JobqDefinitions::fromPriorityType(jobHeader.priorityType));

    // write the keys that are set
    if (jobHeader.deadline != std::chrono::milliseconds::zero()) {
        messageWriter.writeString(
            JobqDefinitions::fromHeaderKey(JobqDefinitions::HeaderKey::DEADLINE));
        messageWriter.writeTimestamp(jobHeader.deadline);
    }
    if (jobHeader.traceId != 0) {
        messageWriter.writeString(JobqDefinitions::fromHeaderKey(JobqDefinitions::HeaderKey::TRACE));
        messageWriter.writeUint(jobHeader.traceId);
    }
    if (attemptWritten) {
        messageWriter.writeString(
            JobqDefinitions::fromHeaderKey(JobqDefinitions::HeaderKey::ATTEMPT));
        messageWriter.writeUint(jobHeader.attempt);
    }
}

/*
 * Read the header of a job, a key that this build does not know is skipped.
 * The attempt key is read only when the message carries it, a client may send one and it is ignored.
 */
[[nodiscard]] bool readJobHeader(const msgpack::object &object,
                                 const bool attemptRead,
                                 JobHeader &jobHeader)
{
    // header must be a map of at most the key count
    std::vector<msgpack::object_kv> pairs;
    if (!MessageReader::readMap(object, pairs)
        || pairs.size() > JobqSettings::MAXIMUM_HEADER_KEY_COUNT) {
        return false;
    }

    // read every key once
    JobHeader readHeader;
    std::vector<std::string> keys;
    bool serviceRead = false;
    const bool pairsRead = std::all_of(
        pairs.cbegin(),
        pairs.cend(),
        [&readHeader, &keys, &serviceRead, attemptRead](const msgpack::object_kv &pair) {
            // key must be text that no other pair of the map has
            std::string key;
            if (!MessageReader::readString(pair.key, Settings::MaximumStringSize, key)
                || std::find(keys.cbegin(), keys.cend(), key) != keys.cend()) {
                return false;
            }
            keys.push_back(key);

            // read the value of a known key
            switch (JobqDefinitions::toHeaderKey(key)) {
            case JobqDefinitions::HeaderKey::SERVICE: {
                serviceRead = readServiceName(pair.val, readHeader.service);
                return serviceRead;
            }
            case JobqDefinitions::HeaderKey::PRIORITY: {
                // priority must be one of the three
                uint8_t priority = 0;
                if (!MessageReader::readUint8(pair.val, priority)) {
                    return false;
                }
                readHeader.priorityType = JobqDefinitions::toPriorityType(priority);
                return readHeader.priorityType != JobqDefinitions::PriorityType::UNKNOWN;
            }
            case JobqDefinitions::HeaderKey::DEADLINE: {
                return MessageReader::readTimestamp(pair.val, readHeader.deadline);
            }
            case JobqDefinitions::HeaderKey::TRACE: {
                return MessageReader::readUint64(pair.val, readHeader.traceId);
            }
            case JobqDefinitions::HeaderKey::ATTEMPT: {
                // only the broker sets the attempt
                return !attemptRead || MessageReader::readUint32(pair.val, readHeader.attempt);
            }
            case JobqDefinitions::HeaderKey::UNKNOWN:
            default: {
                // a newer writer added the key
                return true;
            }
            }
        });

    // the service is the one required key
    if (!pairsRead || !serviceRead) {
        return false;
    }

    // keep the header
    jobHeader = readHeader;
    return true;
}

} // namespace

SubmitRequest::SubmitRequest(const uint64_t jobId,
                             const JobHeader &jobHeader,
                             const std::vector<uint8_t> &payload,
                             const std::string_view clientName)
    : GenericMessage()
    , jobId(jobId)
    , jobHeader(jobHeader)
    , payload(payload)
    , clientName(clientName)
{
    // write the fields in wire order, a client without a name writes the older layout
    const bool named = !this->clientName.empty();
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(
        named ? JobqDefinitions::SUBMIT_FIELD_COUNT : JobqDefinitions::UNNAMED_SUBMIT_FIELD_COUNT));
    messageWriter.writeUint(this->jobId);
    writeJobHeader(messageWriter, this->jobHeader, false);
    messageWriter.writeBinary(this->payload.data(), this->payload.size());
    if (named) {
        messageWriter.writeString(this->clientName);
    }

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->jobId = 0;
        this->jobHeader = JobHeader();
        this->payload.clear();
        this->clientName.clear();
    }
}

SubmitRequest::SubmitRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , jobId(0)
    , jobHeader()
    , payload()
    , clientName()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         JobqDefinitions::UNNAMED_SUBMIT_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order, the client name only when the body holds it
    uint64_t readJobId = 0;
    JobHeader readHeader;
    std::vector<uint8_t> readPayload;
    std::string readClientName;
    const bool named = elements.size() >= JobqDefinitions::SUBMIT_FIELD_COUNT;
    if (!MessageReader::readUint64(elements[0], readJobId)
        || !readJobHeader(elements[1], false, readHeader)
        || !MessageReader::readBinary(elements[2], JobqSettings::MaximumPayloadSize, readPayload)
        || (named && !readPeerName(elements[3], readClientName))) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->jobId = readJobId;
    this->jobHeader = readHeader;
    this->payload = readPayload;
    this->clientName = readClientName;
    this->bytes.assign(data, data + size);
}

uint64_t SubmitRequest::getJobId() const
{
    // expose the job id
    return this->jobId;
}

const JobHeader &SubmitRequest::getJobHeader() const
{
    // expose the header
    return this->jobHeader;
}

const std::vector<uint8_t> &SubmitRequest::getPayload() const
{
    // expose the payload
    return this->payload;
}

const std::string &SubmitRequest::getClientName() const
{
    // expose the client name
    return this->clientName;
}

AcceptedResponse::AcceptedResponse(const uint64_t jobId, const uint64_t queuedCount)
    : GenericMessage()
    , jobId(jobId)
    , queuedCount(queuedCount)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JobqDefinitions::ACCEPTED_FIELD_COUNT));
    messageWriter.writeUint(this->jobId);
    messageWriter.writeUint(this->queuedCount);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->jobId = 0;
        this->queuedCount = 0;
    }
}

AcceptedResponse::AcceptedResponse(const uint8_t *data, const size_t size)
    : GenericMessage()
    , jobId(0)
    , queuedCount(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         JobqDefinitions::ACCEPTED_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readJobId = 0;
    uint64_t readQueuedCount = 0;
    if (!MessageReader::readUint64(elements[0], readJobId)
        || !MessageReader::readUint64(elements[1], readQueuedCount)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->jobId = readJobId;
    this->queuedCount = readQueuedCount;
    this->bytes.assign(data, data + size);
}

uint64_t AcceptedResponse::getJobId() const
{
    // expose the job id
    return this->jobId;
}

uint64_t AcceptedResponse::getQueuedCount() const
{
    // expose the queued count
    return this->queuedCount;
}

RejectedResponse::RejectedResponse(const uint64_t jobId,
                                   const JobqDefinitions::JobqStatusType jobqStatusType,
                                   const uint64_t limit)
    : GenericMessage()
    , jobId(jobId)
    , jobqStatusType(jobqStatusType)
    , limit(limit)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JobqDefinitions::REJECTED_FIELD_COUNT));
    messageWriter.writeUint(this->jobId);
    messageWriter.writeUint(JobqDefinitions::fromJobqStatusType(this->jobqStatusType));
    messageWriter.writeUint(this->limit);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->jobId = 0;
        this->jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
        this->limit = 0;
    }
}

RejectedResponse::RejectedResponse(const uint8_t *data, const size_t size)
    : GenericMessage()
    , jobId(0)
    , jobqStatusType(JobqDefinitions::JobqStatusType::UNKNOWN)
    , limit(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         JobqDefinitions::REJECTED_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readJobId = 0;
    JobqDefinitions::JobqStatusType readStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    uint64_t readLimit = 0;
    if (!MessageReader::readUint64(elements[0], readJobId)
        || !readJobqStatusType(elements[1], false, readStatusType)
        || !MessageReader::readUint64(elements[2], readLimit)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->jobId = readJobId;
    this->jobqStatusType = readStatusType;
    this->limit = readLimit;
    this->bytes.assign(data, data + size);
}

uint64_t RejectedResponse::getJobId() const
{
    // expose the job id
    return this->jobId;
}

JobqDefinitions::JobqStatusType RejectedResponse::getJobqStatusType() const
{
    // expose the reason
    return this->jobqStatusType;
}

uint64_t RejectedResponse::getLimit() const
{
    // expose the limit
    return this->limit;
}

ReadyMessage::ReadyMessage(const uint8_t protocolVersion,
                           const std::string_view workerName,
                           const std::string_view service,
                           const uint32_t credit)
    : GenericMessage()
    , protocolVersion(protocolVersion)
    , workerName(workerName)
    , service(service)
    , credit(credit)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JobqDefinitions::READY_FIELD_COUNT));
    messageWriter.writeUint(this->protocolVersion);
    messageWriter.writeString(this->workerName);
    messageWriter.writeString(this->service);
    messageWriter.writeUint(this->credit);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->protocolVersion = 0;
        this->workerName.clear();
        this->service.clear();
        this->credit = 0;
    }
}

ReadyMessage::ReadyMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , protocolVersion(0)
    , workerName()
    , service()
    , credit(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         JobqDefinitions::READY_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint8_t readProtocolVersion = 0;
    std::string readWorkerName;
    std::string readService;
    uint32_t readCreditCount = 0;
    if (!MessageReader::readUint8(elements[0], readProtocolVersion)
        || !readPeerName(elements[1], readWorkerName) || !readServiceName(elements[2], readService)
        || !readCredit(elements[3], readCreditCount)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->protocolVersion = readProtocolVersion;
    this->workerName = readWorkerName;
    this->service = readService;
    this->credit = readCreditCount;
    this->bytes.assign(data, data + size);
}

uint8_t ReadyMessage::getProtocolVersion() const
{
    // expose the protocol version
    return this->protocolVersion;
}

std::string ReadyMessage::getWorkerName() const
{
    // expose the worker name
    return this->workerName;
}

std::string ReadyMessage::getService() const
{
    // expose the service
    return this->service;
}

uint32_t ReadyMessage::getCredit() const
{
    // expose the credit
    return this->credit;
}

JobMessage::JobMessage(const uint64_t jobId,
                       const JobHeader &jobHeader,
                       const std::vector<uint8_t> &payload)
    : GenericMessage()
    , jobId(jobId)
    , jobHeader(jobHeader)
    , payload(payload)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JobqDefinitions::JOB_FIELD_COUNT));
    messageWriter.writeUint(this->jobId);
    writeJobHeader(messageWriter, this->jobHeader, true);
    messageWriter.writeBinary(this->payload.data(), this->payload.size());

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->jobId = 0;
        this->jobHeader = JobHeader();
        this->payload.clear();
    }
}

JobMessage::JobMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , jobId(0)
    , jobHeader()
    , payload()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         JobqDefinitions::JOB_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readJobId = 0;
    JobHeader readHeader;
    std::vector<uint8_t> readPayload;
    if (!MessageReader::readUint64(elements[0], readJobId)
        || !readJobHeader(elements[1], true, readHeader)
        || !MessageReader::readBinary(elements[2], JobqSettings::MaximumPayloadSize, readPayload)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->jobId = readJobId;
    this->jobHeader = readHeader;
    this->payload = readPayload;
    this->bytes.assign(data, data + size);
}

uint64_t JobMessage::getJobId() const
{
    // expose the job id
    return this->jobId;
}

const JobHeader &JobMessage::getJobHeader() const
{
    // expose the header
    return this->jobHeader;
}

const std::vector<uint8_t> &JobMessage::getPayload() const
{
    // expose the payload
    return this->payload;
}

ResultMessage::ResultMessage(const uint64_t jobId,
                             const uint32_t attempt,
                             const JobqDefinitions::JobqStatusType jobqStatusType,
                             const std::vector<uint8_t> &payload,
                             const uint64_t chunkCount,
                             const uint64_t resultSize,
                             const uint32_t resultChecksum)
    : GenericMessage()
    , jobId(jobId)
    , attempt(attempt)
    , jobqStatusType(jobqStatusType)
    , payload(payload)
    , chunkCount(chunkCount)
    , resultSize(resultSize)
    , resultChecksum(resultChecksum)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JobqDefinitions::RESULT_FIELD_COUNT));
    messageWriter.writeUint(this->jobId);
    messageWriter.writeUint(this->attempt);
    messageWriter.writeUint(JobqDefinitions::fromJobqStatusType(this->jobqStatusType));
    messageWriter.writeBinary(this->payload.data(), this->payload.size());
    messageWriter.writeUint(this->chunkCount);
    messageWriter.writeUint(this->resultSize);
    messageWriter.writeUint(this->resultChecksum);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->jobId = 0;
        this->attempt = 0;
        this->jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
        this->payload.clear();
        this->chunkCount = 0;
        this->resultSize = 0;
        this->resultChecksum = 0;
    }
}

ResultMessage::ResultMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , jobId(0)
    , attempt(0)
    , jobqStatusType(JobqDefinitions::JobqStatusType::UNKNOWN)
    , payload()
    , chunkCount(0)
    , resultSize(0)
    , resultChecksum(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         JobqDefinitions::RESULT_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readJobId = 0;
    uint32_t readAttempt = 0;
    JobqDefinitions::JobqStatusType readStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    std::vector<uint8_t> readPayload;
    uint64_t readChunkCount = 0;
    uint64_t readResultSize = 0;
    uint32_t readResultChecksum = 0;
    if (!MessageReader::readUint64(elements[0], readJobId)
        || !MessageReader::readUint32(elements[1], readAttempt)
        || !readJobqStatusType(elements[2], false, readStatusType)
        || !MessageReader::readBinary(elements[3], JobqSettings::MaximumPayloadSize, readPayload)
        || !MessageReader::readUint64(elements[4], readChunkCount)
        || !MessageReader::readUint64(elements[5], readResultSize)
        || !MessageReader::readUint32(elements[6], readResultChecksum)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->jobId = readJobId;
    this->attempt = readAttempt;
    this->jobqStatusType = readStatusType;
    this->payload = readPayload;
    this->chunkCount = readChunkCount;
    this->resultSize = readResultSize;
    this->resultChecksum = readResultChecksum;
    this->bytes.assign(data, data + size);
}

uint64_t ResultMessage::getJobId() const
{
    // expose the job id
    return this->jobId;
}

uint32_t ResultMessage::getAttempt() const
{
    // expose the attempt
    return this->attempt;
}

JobqDefinitions::JobqStatusType ResultMessage::getJobqStatusType() const
{
    // expose the outcome
    return this->jobqStatusType;
}

const std::vector<uint8_t> &ResultMessage::getPayload() const
{
    // expose the inline result
    return this->payload;
}

uint64_t ResultMessage::getChunkCount() const
{
    // expose the chunk count
    return this->chunkCount;
}

uint64_t ResultMessage::getResultSize() const
{
    // expose the result size
    return this->resultSize;
}

uint32_t ResultMessage::getResultChecksum() const
{
    // expose the result checksum
    return this->resultChecksum;
}

FailedMessage::FailedMessage(const uint64_t jobId,
                             const JobqDefinitions::JobqStatusType jobqStatusType,
                             const uint32_t attemptCount,
                             const std::string_view reasonText)
    : GenericMessage()
    , jobId(jobId)
    , jobqStatusType(jobqStatusType)
    , attemptCount(attemptCount)
    , reasonText(reasonText)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JobqDefinitions::FAILED_FIELD_COUNT));
    messageWriter.writeUint(this->jobId);
    messageWriter.writeUint(JobqDefinitions::fromJobqStatusType(this->jobqStatusType));
    messageWriter.writeUint(this->attemptCount);
    messageWriter.writeString(this->reasonText);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->jobId = 0;
        this->jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
        this->attemptCount = 0;
        this->reasonText.clear();
    }
}

FailedMessage::FailedMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , jobId(0)
    , jobqStatusType(JobqDefinitions::JobqStatusType::UNKNOWN)
    , attemptCount(0)
    , reasonText()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         JobqDefinitions::FAILED_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readJobId = 0;
    JobqDefinitions::JobqStatusType readStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    uint32_t readAttemptCount = 0;
    std::string readReasonText;
    if (!MessageReader::readUint64(elements[0], readJobId)
        || !readJobqStatusType(elements[1], false, readStatusType)
        || !MessageReader::readUint32(elements[2], readAttemptCount)
        || !MessageReader::readString(elements[3], Settings::MaximumStringSize, readReasonText)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->jobId = readJobId;
    this->jobqStatusType = readStatusType;
    this->attemptCount = readAttemptCount;
    this->reasonText = readReasonText;
    this->bytes.assign(data, data + size);
}

uint64_t FailedMessage::getJobId() const
{
    // expose the job id
    return this->jobId;
}

JobqDefinitions::JobqStatusType FailedMessage::getJobqStatusType() const
{
    // expose the reason
    return this->jobqStatusType;
}

uint32_t FailedMessage::getAttemptCount() const
{
    // expose the attempt count
    return this->attemptCount;
}

std::string FailedMessage::getReasonText() const
{
    // expose the reason text
    return this->reasonText;
}

DisconnectMessage::DisconnectMessage(const JobqDefinitions::JobqStatusType jobqStatusType,
                                     const std::string_view reasonText)
    : GenericMessage()
    , jobqStatusType(jobqStatusType)
    , reasonText(reasonText)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JobqDefinitions::DISCONNECT_FIELD_COUNT));
    messageWriter.writeUint(JobqDefinitions::fromJobqStatusType(this->jobqStatusType));
    messageWriter.writeString(this->reasonText);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
        this->reasonText.clear();
    }
}

DisconnectMessage::DisconnectMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , jobqStatusType(JobqDefinitions::JobqStatusType::UNKNOWN)
    , reasonText()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         JobqDefinitions::DISCONNECT_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    JobqDefinitions::JobqStatusType readStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    std::string readReasonText;
    if (!readJobqStatusType(elements[0], false, readStatusType)
        || !MessageReader::readString(elements[1], Settings::MaximumStringSize, readReasonText)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->jobqStatusType = readStatusType;
    this->reasonText = readReasonText;
    this->bytes.assign(data, data + size);
}

JobqDefinitions::JobqStatusType DisconnectMessage::getJobqStatusType() const
{
    // expose the reason
    return this->jobqStatusType;
}

std::string DisconnectMessage::getReasonText() const
{
    // expose the reason text
    return this->reasonText;
}

ChunkMessage::ChunkMessage(const uint64_t jobId,
                           const uint32_t attempt,
                           const uint64_t chunkIndex,
                           const uint64_t chunkCount)
    : GenericMessage()
    , jobId(jobId)
    , attempt(attempt)
    , chunkIndex(chunkIndex)
    , chunkCount(chunkCount)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JobqDefinitions::CHUNK_FIELD_COUNT));
    messageWriter.writeUint(this->jobId);
    messageWriter.writeUint(this->attempt);
    messageWriter.writeUint(this->chunkIndex);
    messageWriter.writeUint(this->chunkCount);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->jobId = 0;
        this->attempt = 0;
        this->chunkIndex = 0;
        this->chunkCount = 0;
    }
}

ChunkMessage::ChunkMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , jobId(0)
    , attempt(0)
    , chunkIndex(0)
    , chunkCount(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         JobqDefinitions::CHUNK_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readJobId = 0;
    uint32_t readAttempt = 0;
    uint64_t readChunkIndex = 0;
    uint64_t readChunkCount = 0;
    if (!MessageReader::readUint64(elements[0], readJobId)
        || !MessageReader::readUint32(elements[1], readAttempt)
        || !MessageReader::readUint64(elements[2], readChunkIndex)
        || !MessageReader::readUint64(elements[3], readChunkCount)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->jobId = readJobId;
    this->attempt = readAttempt;
    this->chunkIndex = readChunkIndex;
    this->chunkCount = readChunkCount;
    this->bytes.assign(data, data + size);
}

uint64_t ChunkMessage::getJobId() const
{
    // expose the job id
    return this->jobId;
}

uint32_t ChunkMessage::getAttempt() const
{
    // expose the attempt
    return this->attempt;
}

uint64_t ChunkMessage::getChunkIndex() const
{
    // expose the chunk index
    return this->chunkIndex;
}

uint64_t ChunkMessage::getChunkCount() const
{
    // expose the chunk count
    return this->chunkCount;
}

CreditMessage::CreditMessage(const uint64_t jobId, const uint32_t attempt, const uint32_t credit)
    : GenericMessage()
    , jobId(jobId)
    , attempt(attempt)
    , credit(credit)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JobqDefinitions::CREDIT_FIELD_COUNT));
    messageWriter.writeUint(this->jobId);
    messageWriter.writeUint(this->attempt);
    messageWriter.writeUint(this->credit);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->jobId = 0;
        this->attempt = 0;
        this->credit = 0;
    }
}

CreditMessage::CreditMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , jobId(0)
    , attempt(0)
    , credit(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         JobqDefinitions::CREDIT_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readJobId = 0;
    uint32_t readAttempt = 0;
    uint32_t readCreditCount = 0;
    if (!MessageReader::readUint64(elements[0], readJobId)
        || !MessageReader::readUint32(elements[1], readAttempt)
        || !readCredit(elements[2], readCreditCount)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->jobId = readJobId;
    this->attempt = readAttempt;
    this->credit = readCreditCount;
    this->bytes.assign(data, data + size);
}

uint64_t CreditMessage::getJobId() const
{
    // expose the job id
    return this->jobId;
}

uint32_t CreditMessage::getAttempt() const
{
    // expose the attempt
    return this->attempt;
}

uint32_t CreditMessage::getCredit() const
{
    // expose the credit
    return this->credit;
}

StatisticsMessage::StatisticsMessage(
    const std::string_view brokerName,
    const JobqDefinitions::PairStateType pairStateType,
    const bool draining,
    const std::vector<ControlMessages::ControlStatistic> &controlStatistics,
    const std::vector<ServiceStatistic> &serviceStatistics)
    : GenericMessage()
    , brokerName(brokerName)
    , pairStateType(pairStateType)
    , draining(draining)
    , controlStatistics(controlStatistics)
    , serviceStatistics(serviceStatistics)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JobqDefinitions::STATISTICS_FIELD_COUNT));
    messageWriter.writeString(this->brokerName);
    messageWriter.writeUint(JobqDefinitions::fromPairStateType(this->pairStateType));
    messageWriter.writeBool(this->draining);
    messageWriter.writeArray(static_cast<uint32_t>(this->controlStatistics.size()));
    std::for_each(this->controlStatistics.cbegin(),
                  this->controlStatistics.cend(),
                  [&messageWriter](const ControlMessages::ControlStatistic &controlStatistic) {
                      // write one counter as in a control response
                      messageWriter.writeArray(
                          static_cast<uint32_t>(Definitions::CONTROL_STATISTIC_FIELD_COUNT));
                      messageWriter.writeString(controlStatistic.name);
                      messageWriter.writeUint(controlStatistic.value);
                  });
    messageWriter.writeArray(static_cast<uint32_t>(this->serviceStatistics.size()));
    std::for_each(this->serviceStatistics.cbegin(),
                  this->serviceStatistics.cend(),
                  [&messageWriter](const ServiceStatistic &serviceStatistic) {
                      // write one service row
                      messageWriter.writeArray(
                          static_cast<uint32_t>(JobqDefinitions::SERVICE_STATISTIC_FIELD_COUNT));
                      messageWriter.writeString(serviceStatistic.service);
                      messageWriter.writeUint(serviceStatistic.queuedCount);
                      messageWriter.writeUint(serviceStatistic.runningCount);
                      messageWriter.writeUint(serviceStatistic.workerCount);
                      messageWriter.writeUint(serviceStatistic.deadLetterCount);
                      writeMilliseconds(messageWriter, serviceStatistic.medianWaitTime);
                      writeMilliseconds(messageWriter, serviceStatistic.tailWaitTime);
                  });

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->brokerName.clear();
        this->pairStateType = JobqDefinitions::PairStateType::UNKNOWN;
        this->draining = false;
        this->controlStatistics.clear();
        this->serviceStatistics.clear();
    }
}

StatisticsMessage::StatisticsMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , brokerName()
    , pairStateType(JobqDefinitions::PairStateType::UNKNOWN)
    , draining(false)
    , controlStatistics()
    , serviceStatistics()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         JobqDefinitions::STATISTICS_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::string readBrokerName;
    JobqDefinitions::PairStateType readPairState = JobqDefinitions::PairStateType::UNKNOWN;
    bool readDraining = false;
    std::vector<msgpack::object> counterObjects;
    std::vector<msgpack::object> serviceObjects;
    if (!readPeerName(elements[0], readBrokerName) || !readPairStateType(elements[1], readPairState)
        || !MessageReader::readBool(elements[2], readDraining)
        || !MessageReader::readArray(elements[3], 0, counterObjects)
        || !MessageReader::readArray(elements[4], 0, serviceObjects)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // read every counter as an array of its name and its value
    std::vector<ControlMessages::ControlStatistic> readControlStatistics;
    const bool countersRead
        = std::all_of(counterObjects.cbegin(),
                      counterObjects.cend(),
                      [&readControlStatistics](const msgpack::object &counterObject) {
                          // read the fields of one counter
                          std::vector<msgpack::object> counterElements;
                          ControlMessages::ControlStatistic controlStatistic;
                          if (!MessageReader::readArray(counterObject,
                                                        Definitions::CONTROL_STATISTIC_FIELD_COUNT,
                                                        counterElements)
                              || !MessageReader::readString(counterElements[0],
                                                            Settings::MaximumStringSize,
                                                            controlStatistic.name)
                              || !MessageReader::readUint64(counterElements[1],
                                                            controlStatistic.value)) {
                              return false;
                          }

                          // keep the counter
                          readControlStatistics.push_back(controlStatistic);
                          return true;
                      });

    // read every service as an array of its seven fields
    std::vector<ServiceStatistic> readServiceStatistics;
    const bool servicesRead
        = countersRead
          && std::all_of(
              serviceObjects.cbegin(),
              serviceObjects.cend(),
              [&readServiceStatistics](const msgpack::object &serviceObject) {
                  // read the fields of one service
                  std::vector<msgpack::object> rowElements;
                  ServiceStatistic serviceStatistic;
                  if (!MessageReader::readArray(serviceObject,
                                                JobqDefinitions::SERVICE_STATISTIC_FIELD_COUNT,
                                                rowElements)
                      || !readServiceName(rowElements[0], serviceStatistic.service)
                      || !MessageReader::readUint64(rowElements[1], serviceStatistic.queuedCount)
                      || !MessageReader::readUint64(rowElements[2], serviceStatistic.runningCount)
                      || !MessageReader::readUint64(rowElements[3], serviceStatistic.workerCount)
                      || !MessageReader::readUint64(rowElements[4], serviceStatistic.deadLetterCount)
                      || !readMilliseconds(rowElements[5], serviceStatistic.medianWaitTime)
                      || !readMilliseconds(rowElements[6], serviceStatistic.tailWaitTime)) {
                      return false;
                  }

                  // keep the service
                  readServiceStatistics.push_back(serviceStatistic);
                  return true;
              });
    if (!servicesRead) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->brokerName = readBrokerName;
    this->pairStateType = readPairState;
    this->draining = readDraining;
    this->controlStatistics = readControlStatistics;
    this->serviceStatistics = readServiceStatistics;
    this->bytes.assign(data, data + size);
}

std::string StatisticsMessage::getBrokerName() const
{
    // expose the broker name
    return this->brokerName;
}

JobqDefinitions::PairStateType StatisticsMessage::getPairStateType() const
{
    // expose the pair state
    return this->pairStateType;
}

bool StatisticsMessage::getDraining() const
{
    // expose the drain
    return this->draining;
}

const std::vector<ControlMessages::ControlStatistic> &StatisticsMessage::getControlStatistics() const
{
    // expose the counters
    return this->controlStatistics;
}

const std::vector<ServiceStatistic> &StatisticsMessage::getServiceStatistics() const
{
    // expose the services
    return this->serviceStatistics;
}

TraceMessage::TraceMessage(const uint64_t jobId,
                           const uint64_t traceId,
                           const JobqDefinitions::JobEventType jobEventType,
                           const std::string_view service,
                           const std::string_view workerName,
                           const uint32_t attempt,
                           const JobqDefinitions::JobqStatusType jobqStatusType)
    : GenericMessage()
    , jobId(jobId)
    , traceId(traceId)
    , jobEventType(jobEventType)
    , service(service)
    , workerName(workerName)
    , attempt(attempt)
    , jobqStatusType(jobqStatusType)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JobqDefinitions::TRACE_FIELD_COUNT));
    messageWriter.writeUint(this->jobId);
    messageWriter.writeUint(this->traceId);
    messageWriter.writeUint(JobqDefinitions::fromJobEventType(this->jobEventType));
    messageWriter.writeString(this->service);
    messageWriter.writeString(this->workerName);
    messageWriter.writeUint(this->attempt);
    messageWriter.writeUint(JobqDefinitions::fromJobqStatusType(this->jobqStatusType));

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->jobId = 0;
        this->traceId = 0;
        this->jobEventType = JobqDefinitions::JobEventType::UNKNOWN;
        this->service.clear();
        this->workerName.clear();
        this->attempt = 0;
        this->jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    }
}

TraceMessage::TraceMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , jobId(0)
    , traceId(0)
    , jobEventType(JobqDefinitions::JobEventType::UNKNOWN)
    , service()
    , workerName()
    , attempt(0)
    , jobqStatusType(JobqDefinitions::JobqStatusType::UNKNOWN)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         JobqDefinitions::TRACE_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order, a step without an outcome sends zero as its status
    uint64_t readJobId = 0;
    uint64_t readTraceId = 0;
    JobqDefinitions::JobEventType readEventType = JobqDefinitions::JobEventType::UNKNOWN;
    std::string readService;
    std::string readWorkerName;
    uint32_t readAttempt = 0;
    JobqDefinitions::JobqStatusType readStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    if (!MessageReader::readUint64(elements[0], readJobId)
        || !MessageReader::readUint64(elements[1], readTraceId)
        || !readJobEventType(elements[2], readEventType)
        || !readServiceName(elements[3], readService) || !readPeerName(elements[4], readWorkerName)
        || !MessageReader::readUint32(elements[5], readAttempt)
        || !readJobqStatusType(elements[6], true, readStatusType)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->jobId = readJobId;
    this->traceId = readTraceId;
    this->jobEventType = readEventType;
    this->service = readService;
    this->workerName = readWorkerName;
    this->attempt = readAttempt;
    this->jobqStatusType = readStatusType;
    this->bytes.assign(data, data + size);
}

uint64_t TraceMessage::getJobId() const
{
    // expose the job id
    return this->jobId;
}

uint64_t TraceMessage::getTraceId() const
{
    // expose the trace id
    return this->traceId;
}

JobqDefinitions::JobEventType TraceMessage::getJobEventType() const
{
    // expose the step
    return this->jobEventType;
}

std::string TraceMessage::getService() const
{
    // expose the service
    return this->service;
}

std::string TraceMessage::getWorkerName() const
{
    // expose the worker name
    return this->workerName;
}

uint32_t TraceMessage::getAttempt() const
{
    // expose the attempt
    return this->attempt;
}

JobqDefinitions::JobqStatusType TraceMessage::getJobqStatusType() const
{
    // expose the outcome
    return this->jobqStatusType;
}

PeerStateMessage::PeerStateMessage(const JobqDefinitions::PairStateType pairStateType,
                                   const std::string_view brokerName)
    : GenericMessage()
    , pairStateType(pairStateType)
    , brokerName(brokerName)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JobqDefinitions::PEER_STATE_FIELD_COUNT));
    messageWriter.writeUint(JobqDefinitions::fromPairStateType(this->pairStateType));
    messageWriter.writeString(this->brokerName);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->pairStateType = JobqDefinitions::PairStateType::UNKNOWN;
        this->brokerName.clear();
    }
}

PeerStateMessage::PeerStateMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , pairStateType(JobqDefinitions::PairStateType::UNKNOWN)
    , brokerName()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         JobqDefinitions::PEER_STATE_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    JobqDefinitions::PairStateType readPairState = JobqDefinitions::PairStateType::UNKNOWN;
    std::string readBrokerName;
    if (!readPairStateType(elements[0], readPairState)
        || !readPeerName(elements[1], readBrokerName)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->pairStateType = readPairState;
    this->brokerName = readBrokerName;
    this->bytes.assign(data, data + size);
}

JobqDefinitions::PairStateType PeerStateMessage::getPairStateType() const
{
    // expose the pair state
    return this->pairStateType;
}

std::string PeerStateMessage::getBrokerName() const
{
    // expose the broker name
    return this->brokerName;
}

DeadLetterList::DeadLetterList(const std::vector<DeadLetter> &deadLetters)
    : GenericMessage()
    , deadLetters(deadLetters)
{
    // write the dead letters as an array of arrays
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(this->deadLetters.size()));
    std::for_each(this->deadLetters.cbegin(),
                  this->deadLetters.cend(),
                  [&messageWriter](const DeadLetter &deadLetter) {
                      // write one dead letter in wire order
                      messageWriter.writeArray(
                          static_cast<uint32_t>(JobqDefinitions::DEAD_LETTER_FIELD_COUNT));
                      messageWriter.writeUint(deadLetter.jobId);
                      messageWriter.writeString(deadLetter.clientName);
                      messageWriter.writeString(deadLetter.service);
                      messageWriter.writeUint(
                          JobqDefinitions::fromJobqStatusType(deadLetter.jobqStatusType));
                      messageWriter.writeUint(deadLetter.attemptCount);
                      writeMilliseconds(messageWriter, deadLetter.failedTime);
                  });

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->deadLetters.clear();
    }
}

DeadLetterList::DeadLetterList(const uint8_t *data, const size_t size)
    : GenericMessage()
    , deadLetters()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data, size, 0, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // a listing holds at most the listed maximum
    if (elements.size() > JobqSettings::MAXIMUM_LISTED_DEAD_LETTER_COUNT) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // read every dead letter as an array of its six fields
    std::vector<DeadLetter> readDeadLetters;
    const bool deadLettersRead = std::all_of(
        elements.cbegin(), elements.cend(), [&readDeadLetters](const msgpack::object &element) {
            // read the fields of one dead letter
            std::vector<msgpack::object> letterElements;
            DeadLetter deadLetter;
            if (!MessageReader::readArray(element,
                                          JobqDefinitions::DEAD_LETTER_FIELD_COUNT,
                                          letterElements)
                || !MessageReader::readUint64(letterElements[0], deadLetter.jobId)
                || !readPeerName(letterElements[1], deadLetter.clientName)
                || !readServiceName(letterElements[2], deadLetter.service)
                || !readJobqStatusType(letterElements[3], false, deadLetter.jobqStatusType)
                || !MessageReader::readUint32(letterElements[4], deadLetter.attemptCount)
                || !readMilliseconds(letterElements[5], deadLetter.failedTime)) {
                return false;
            }

            // keep the dead letter
            readDeadLetters.push_back(deadLetter);
            return true;
        });
    if (!deadLettersRead) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->deadLetters = readDeadLetters;
    this->bytes.assign(data, data + size);
}

const std::vector<DeadLetter> &DeadLetterList::getDeadLetters() const
{
    // expose the dead letters
    return this->deadLetters;
}

} // namespace netcom::JobqMessages
