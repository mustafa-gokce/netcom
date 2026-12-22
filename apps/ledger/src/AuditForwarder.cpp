#include "../include/AuditForwarder.h"

#include <algorithm>
#include <array>
#include <utility>

#include <msgpack.hpp>

#include "../../../core/include/RetryReport.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/MessageReader.h"
#include "../../../message/include/MessageWriter.h"
#include "../include/LedgerDefinitions.h"
#include "../include/LedgerSettings.h"

namespace netcom::AuditForwarder {

namespace {

/*
 * Get the payload of a checkpoint record: the shard name and its acknowledged sequence.
 */
[[nodiscard]] std::vector<uint8_t> getCheckpointPayload(const std::string &shardName,
                                                        const uint64_t sequence)
{
    // an array of the two
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(CHECKPOINT_FIELD_COUNT));
    messageWriter.writeString(shardName);
    messageWriter.writeUint(sequence);
    return messageWriter.getBytes();
}

/*
 * Read the payload of a checkpoint record, false for bytes of another layout.
 */
[[nodiscard]] bool readCheckpointPayload(const std::vector<uint8_t> &payload,
                                         std::string &shardName,
                                         uint64_t &sequence)
{
    // the payload is the array of the shard name and the sequence
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> fields;
    return messageReader.open(payload.data(), payload.size())
               == Definitions::MessageStatusType::DECODED
           && MessageReader::readArray(messageReader.getObject(), CHECKPOINT_FIELD_COUNT, fields)
           && MessageReader::readString(fields.at(0),
                                        LedgerSettings::MAXIMUM_ACCOUNT_NAME_LENGTH,
                                        shardName)
           && MessageReader::readUint64(fields.at(1), sequence);
}

} // namespace

bool readCheckpoint(const std::string &path, std::map<std::string, uint64_t> &acknowledgedSequences)
{
    // a checkpoint that does not exist yet acknowledged nothing
    acknowledgedSequences.clear();
    std::ifstream probe(path, std::ios::binary);
    if (!probe.is_open()) {
        return true;
    }
    probe.close();
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    if (!MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount)) {
        return false;
    }

    // the highest sequence of every shard counts
    std::for_each(journalRecords.cbegin(),
                  journalRecords.cend(),
                  [&acknowledgedSequences](const MessageJournal::JournalRecord &journalRecord) {
                      std::string shardName;
                      uint64_t sequence = 0;
                      if (LedgerDefinitions::toLedgerRecordType(journalRecord.recordType)
                              != LedgerDefinitions::LedgerRecordType::FORWARD_ACKNOWLEDGED
                          || !readCheckpointPayload(journalRecord.payload, shardName, sequence)) {
                          return;
                      }
                      uint64_t &acknowledgedSequence = acknowledgedSequences[shardName];
                      acknowledgedSequence = std::max(acknowledgedSequence, sequence);
                  });
    return true;
}

AuditForwarder::AuditForwarder(Context::Context &context,
                               const Clock::Clock &clock,
                               const AuditForwarderOptions &auditForwarderOptions)
    : GenericWorker::GenericWorker(context, clock, "AuditForwarder")
    , auditForwarderOptions(auditForwarderOptions)
    , streamSocket(context, Definitions::SocketType::STREAM, "AuditForwarder.stream")
    , retryPolicy(auditForwarderOptions.seed)
    , chunkAttempt(0)
    , chunkSendCount(0)
    , chunkFirstTime(std::chrono::milliseconds::zero())
    , chunkDeadline(std::chrono::milliseconds::zero())
    , chunkDue(false)
    , chunkRefused(false)
    , lastTailTime(std::chrono::milliseconds::zero())
    , readCount(0)
    , sentCount(0)
    , resentCount(0)
    , acknowledgedCount(0)
    , exhaustedCount(0)
    , connected(false)
{}

AuditForwarder::~AuditForwarder()
{
    // stop the thread while the members still exist
    this->stop();
}

uint64_t AuditForwarder::getReadCount() const
{
    // expose the count
    return this->readCount.load();
}

uint64_t AuditForwarder::getSentCount() const
{
    // expose the count
    return this->sentCount.load();
}

uint64_t AuditForwarder::getResentCount() const
{
    // expose the count
    return this->resentCount.load();
}

uint64_t AuditForwarder::getAcknowledgedCount() const
{
    // expose the count
    return this->acknowledgedCount.load();
}

uint64_t AuditForwarder::getExhaustedCount() const
{
    // expose the count
    return this->exhaustedCount.load();
}

bool AuditForwarder::getConnected() const
{
    // expose the state
    return this->connected.load();
}

bool AuditForwarder::openSockets(Reactor::Reactor &reactor)
{
    // forget the records and the chunk of an earlier run
    this->storeReader.clear();
    this->queuedSequences.clear();
    this->queuedEvents.clear();
    this->chunkEvents.clear();
    this->chunkBytes.clear();
    this->chunkId.clear();
    this->routingId.clear();
    this->ackBuffer.clear();
    this->chunkDue = false;
    this->chunkRefused = false;
    this->lastTailTime = std::chrono::milliseconds::zero();
    this->connected = false;

    // the checkpoint names the sequences that Fluentd acknowledged before
    if (!readCheckpoint(this->auditForwarderOptions.checkpointPath, this->acknowledgedSequences)) {
        // warn the user
        const std::string warningMessage = "The checkpoint "
                                           + this->auditForwarderOptions.checkpointPath
                                           + " can not be read";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }
    this->checkpoint.reset(
        new MessageJournal::MessageJournal(this->auditForwarderOptions.checkpointPath, true));
    if (!this->checkpoint->open()) {
        // warn the user
        const std::string warningMessage = "The checkpoint "
                                           + this->auditForwarderOptions.checkpointPath
                                           + " can not be opened";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // STREAM speaks plain TCP to Fluentd, libzmq connects again after every end of the connection
    if (this->streamSocket.open() != Definitions::SocketStatusType::OPENED
        || this->streamSocket.connect(this->auditForwarderOptions.fluentdEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }
    [[maybe_unused]] const size_t streamIndex = reactor.addSocket(this->streamSocket);
    return true;
}

void AuditForwarder::closeSockets()
{
    // close in the reverse order
    this->streamSocket.close();
    this->storeStream.close();
    if (this->checkpoint != nullptr) {
        this->checkpoint->close();
    }
    this->connected = false;
}

void AuditForwarder::onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                                       std::vector<zmq::message_t> &frames)
{
    // message must be a routing id and its data
    static constexpr size_t streamFrameCount = 2;
    if (frames.size() != streamFrameCount) {
        return;
    }
    const std::string frameRoutingId = frames.front().to_string();
    const zmq::message_t &data = frames.back();
    const std::chrono::milliseconds currentTime = this->getClock().getTime();

    // a zero-length frame is a new connection, or the end of the open one
    if (data.empty()) {
        if (frameRoutingId == this->routingId) {
            Utils::logDebug("The connection to Fluentd ended");
            this->routingId.clear();
            this->connected = false;
            return;
        }
        this->routingId = frameRoutingId;
        this->ackBuffer.clear();
        this->connected = true;

        // the chunk in flight goes out again on the new connection
        this->chunkDue = true;
        this->chunkDeadline = currentTime;
        this->sendChunk(currentTime);
        return;
    }

    // bytes of another connection are left over from an old one
    if (frameRoutingId == this->routingId) {
        this->handleAckBytes(data.data<uint8_t>(), data.size(), currentTime);
    }
}

void AuditForwarder::maintain(const std::chrono::milliseconds currentTime)
{
    // read the store and form a chunk at the tail period
    if (currentTime - this->lastTailTime >= LedgerSettings::FORWARD_TAIL_PERIOD_MSEC) {
        this->lastTailTime = currentTime;
        this->readStore();
        this->formChunk();
    }

    // the chunk waits for a connection and its deadline
    if (this->chunkEvents.empty() || this->routingId.empty() || currentTime < this->chunkDeadline) {
        return;
    }
    if (this->chunkDue) {
        this->sendChunk(currentTime);
        return;
    }

    // the ack is late, an exhausted policy is reported and starts again
    const uint32_t failedAttempt = this->chunkAttempt - 1;
    if (this->retryPolicy.getExhausted(failedAttempt)) {
        RetryReport::RetryReport retryReport;
        retryReport.requestId = this->chunkEvents.front().sequence;
        retryReport.attemptCount = this->chunkAttempt;
        retryReport.firstAttemptTime = this->chunkFirstTime;
        retryReport.lastAttemptTime = this->chunkDeadline - this->auditForwarderOptions.ackTimeout;
        retryReport.waitedTime = currentTime - this->chunkFirstTime;
        retryReport.lastRequestStatusType = Definitions::RequestStatusType::EXHAUSTED;
        retryReport.endpoints.assign(this->chunkAttempt,
                                     this->auditForwarderOptions.fluentdEndpoint);
        const std::string warningMessage = "The chunk " + this->chunkId + " of "
                                           + this->chunkEvents.front().shardName
                                           + " stays unacknowledged, it is kept: "
                                           + RetryReport::getRetryReportText(retryReport);
        Utils::logWarning(warningMessage);
        ++this->exhaustedCount;
        this->chunkAttempt = 0;
    }
    this->chunkDue = true;
    this->chunkDeadline = currentTime + this->retryPolicy.getDelay(failedAttempt);
}

void AuditForwarder::readStore()
{
    // the store appears with the first record of the follower
    if (!this->storeStream.is_open()) {
        this->storeStream.open(this->auditForwarderOptions.storePath, std::ios::binary);
        if (!this->storeStream.is_open()) {
            return;
        }
    }

    // read while the queue has room, a record that is not complete waits for its rest
    static constexpr size_t blockSize = 65536;
    std::array<char, blockSize> block = {};
    while (this->queuedEvents.size() < LedgerSettings::FORWARD_PENDING_COUNT) {
        this->storeStream.read(block.data(), static_cast<std::streamsize>(block.size()));
        const size_t readSize = static_cast<size_t>(this->storeStream.gcount());
        if (this->storeStream.eof()) {
            this->storeStream.clear();
        }
        if (readSize == 0) {
            return;
        }
        this->storeReader.feed(reinterpret_cast<const uint8_t *>(block.data()), readSize);

        // queue the records that are newer than the acknowledged and the queued ones of their shard
        MessageJournal::JournalRecord journalRecord;
        while (this->storeReader.next(journalRecord) == Definitions::MessageStatusType::DECODED) {
            FluentForward::AuditEvent auditEvent;
            const LedgerMessages::AuditRecord auditRecord(journalRecord.payload.data(),
                                                          journalRecord.payload.size());
            if (LedgerDefinitions::toLedgerRecordType(journalRecord.recordType)
                    != LedgerDefinitions::LedgerRecordType::AUDIT_RECORD
                || !FluentForward::getAuditEvent(auditRecord, auditEvent)) {
                continue;
            }
            const uint64_t acknowledgedSequence = this->acknowledgedSequences[auditEvent.shardName];
            uint64_t &queuedSequence = this->queuedSequences[auditEvent.shardName];
            if (auditEvent.sequence <= std::max(acknowledgedSequence, queuedSequence)) {
                continue;
            }
            queuedSequence = auditEvent.sequence;
            this->queuedEvents.push_back(auditEvent);
            ++this->readCount;
        }
    }
}

void AuditForwarder::formChunk()
{
    // one chunk is in flight at a time, nothing passes records that can not form one
    if (!this->chunkEvents.empty() || this->queuedEvents.empty() || this->chunkRefused) {
        return;
    }

    // take records up to the batch count and the chunk size, a Message carries one
    const size_t batchCount = this->auditForwarderOptions.forwardModeType
                                      == FluentForward::ForwardModeType::MESSAGE
                                  ? 1
                                  : std::max(this->auditForwarderOptions.batchCount,
                                             static_cast<size_t>(1));
    size_t chunkSize = 0;
    while (!this->queuedEvents.empty() && this->chunkEvents.size() < batchCount) {
        const FluentForward::AuditEvent &auditEvent = this->queuedEvents.front();
        std::vector<uint8_t> entryBytes;
        const Definitions::MessageStatusType entryStatusType
            = FluentForward::getEntryBytes(auditEvent, entryBytes);
        const size_t eventSize = entryStatusType == Definitions::MessageStatusType::DECODED
                                     ? entryBytes.size()
                                     : LedgerSettings::FORWARD_CHUNK_SIZE;
        if (!this->chunkEvents.empty()
            && chunkSize + eventSize > LedgerSettings::FORWARD_CHUNK_SIZE) {
            break;
        }
        chunkSize += eventSize;
        this->chunkEvents.push_back(auditEvent);
        this->queuedEvents.pop_front();
    }

    // the chunk id comes from the records, so the same records give the same id
    this->chunkId = FluentForward::getChunkId(this->chunkEvents);
    const Definitions::MessageStatusType messageStatusType
        = FluentForward::getForwardBytes(this->auditForwarderOptions.forwardModeType,
                                         this->auditForwarderOptions.tag,
                                         this->chunkEvents,
                                         this->chunkId,
                                         this->chunkBytes);
    if (messageStatusType != Definitions::MessageStatusType::DECODED || this->chunkId.empty()) {
        // warn the user, the records stay in the store for a run with other settings, such as a shorter tag
        const std::string warningMessage = "The records from "
                                           + std::to_string(this->chunkEvents.front().sequence)
                                           + " of " + this->chunkEvents.front().shardName
                                           + " can not form a chunk: "
                                           + std::string(Definitions::getMessageStatusTypeText(
                                               messageStatusType));
        Utils::logWarning(warningMessage);

        // do not proceed further, the ack of a later chunk would move the checkpoint past these records
        this->chunkEvents.clear();
        this->chunkRefused = true;
        return;
    }

    // a new chunk starts a new policy and goes out at once
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    this->chunkAttempt = 0;
    this->chunkSendCount = 0;
    this->chunkFirstTime = currentTime;
    this->chunkDue = true;
    this->chunkDeadline = currentTime;
}

void AuditForwarder::sendChunk(const std::chrono::milliseconds currentTime)
{
    // chunk and connection must exist
    if (this->chunkEvents.empty() || this->routingId.empty()) {
        return;
    }

    // the routing id names the connection, the bytes go out as they are
    std::vector<zmq::message_t> frames;
    frames.emplace_back(this->routingId.data(), this->routingId.size());
    frames.emplace_back(this->chunkBytes.data(), this->chunkBytes.size());
    if (this->chunkAttempt == 0) {
        this->chunkFirstTime = currentTime;
    }
    if (this->streamSocket.send(frames, true) != Definitions::SocketStatusType::SENT) {
        // a full or gone connection tries again after a delay
        this->chunkDeadline = currentTime + this->retryPolicy.getDelay(this->chunkAttempt);
        return;
    }
    if (this->chunkSendCount == 0) {
        ++this->sentCount;
    } else {
        ++this->resentCount;
    }
    ++this->chunkSendCount;
    ++this->chunkAttempt;
    this->chunkDue = false;
    this->chunkDeadline = currentTime + this->auditForwarderOptions.ackTimeout;
}

void AuditForwarder::handleAckBytes(const uint8_t *data,
                                    const size_t size,
                                    const std::chrono::milliseconds currentTime)
{
    // the bytes must stay below the ack buffer size
    if (this->ackBuffer.size() + size > LedgerSettings::FORWARD_ACK_BUFFER_SIZE) {
        Utils::logWarning("Fluentd sent more bytes than an ack holds, the connection is closed");
        this->closeConnection();
        return;
    }
    this->ackBuffer.insert(this->ackBuffer.end(), data, data + size);

    // read every complete ack, a stale one of an earlier send is dropped
    while (!this->ackBuffer.empty()) {
        size_t ackSize = 0;
        std::string ackChunkId;
        const Definitions::MessageStatusType messageStatusType
            = FluentForward::readAck(this->ackBuffer.data(),
                                     this->ackBuffer.size(),
                                     ackSize,
                                     ackChunkId);
        if (messageStatusType == Definitions::MessageStatusType::TRUNCATED) {
            return;
        }
        if (messageStatusType != Definitions::MessageStatusType::DECODED) {
            Utils::logWarning("Fluentd sent bytes that are no ack, the connection is closed");
            this->closeConnection();
            return;
        }
        this->ackBuffer.erase(this->ackBuffer.begin(),
                              this->ackBuffer.begin() + static_cast<std::ptrdiff_t>(ackSize));
        if (!this->chunkEvents.empty() && ackChunkId == this->chunkId) {
            this->completeChunk();
            this->formChunk();
            this->sendChunk(currentTime);
        }
    }
}

void AuditForwarder::completeChunk()
{
    // the highest sequence of every shard of the chunk
    std::map<std::string, uint64_t> chunkSequences;
    std::for_each(this->chunkEvents.cbegin(),
                  this->chunkEvents.cend(),
                  [&chunkSequences](const FluentForward::AuditEvent &auditEvent) {
                      uint64_t &chunkSequence = chunkSequences[auditEvent.shardName];
                      chunkSequence = std::max(chunkSequence, auditEvent.sequence);
                  });

    // a sequence that is not checkpointed is shipped again after a restart, which stays at least once
    const std::chrono::milliseconds wallTime = this->getClock().getWallTime();
    std::for_each(chunkSequences.cbegin(),
                  chunkSequences.cend(),
                  [this, wallTime](const std::pair<const std::string, uint64_t> &chunkSequence) {
                      this->acknowledgedSequences[chunkSequence.first] = chunkSequence.second;
                      if (!this->checkpoint->append(
                              LedgerDefinitions::fromLedgerRecordType(
                                  LedgerDefinitions::LedgerRecordType::FORWARD_ACKNOWLEDGED),
                              wallTime,
                              getCheckpointPayload(chunkSequence.first, chunkSequence.second))) {
                          Utils::logWarning("The checkpoint can not be written");
                      }
                  });

    // free the chunk
    this->acknowledgedCount += this->chunkEvents.size();
    this->chunkEvents.clear();
    this->chunkBytes.clear();
    this->chunkId.clear();
    this->chunkDue = false;
}

void AuditForwarder::closeConnection()
{
    // a routing id and a zero-length frame close the TCP connection
    std::vector<zmq::message_t> frames;
    frames.emplace_back(this->routingId.data(), this->routingId.size());
    frames.emplace_back();
    [[maybe_unused]] const Definitions::SocketStatusType closeStatusType = this->streamSocket
                                                                               .send(frames, true);

    // libzmq does not connect again after a close of its own, a new connect does
    [[maybe_unused]] const Definitions::SocketStatusType disconnectStatusType
        = this->streamSocket.disconnect(this->auditForwarderOptions.fluentdEndpoint);
    if (this->streamSocket.connect(this->auditForwarderOptions.fluentdEndpoint)
        != Definitions::SocketStatusType::CONNECTED) {
        Utils::logWarning("The forwarder can not connect to Fluentd again");
    }
    this->routingId.clear();
    this->ackBuffer.clear();
    this->connected = false;
}

} // namespace netcom::AuditForwarder
