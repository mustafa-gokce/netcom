#include "../include/FluentForward.h"

#include <algorithm>
#include <string>

#include <msgpack.hpp>

#include "../../../core/include/Utils.h"
#include "../../../message/include/Compression.h"
#include "../../../message/include/MessageInspector.h"
#include "../../../message/include/MessageReader.h"
#include "../../../message/include/MessageWriter.h"
#include "../../../security/include/Crypto.h"

namespace netcom::FluentForward {

namespace {

/*
 * Write the EventTime extension of an event.
 */
void writeEventTime(MessageWriter::MessageWriter &messageWriter, const AuditEvent &auditEvent)
{
    // the eight bytes of the time as the extension 0
    const std::array<uint8_t, EVENT_TIME_SIZE> eventTimeBytes = getEventTimeBytes(
        auditEvent.eventTime);
    messageWriter.writeExtension(EVENT_TIME_EXTENSION_TYPE,
                                 eventTimeBytes.data(),
                                 eventTimeBytes.size());
}

/*
 * Write the record map of an event, it keeps the entry bytes and the hash so the receiver can check the chain.
 */
void writeRecord(MessageWriter::MessageWriter &messageWriter, const AuditEvent &auditEvent)
{
    // the four keys in a fixed order
    messageWriter.writeMap(static_cast<uint32_t>(FIELD_COUNT_OF_RECORD));
    messageWriter.writeString("shard");
    messageWriter.writeString(auditEvent.shardName);
    messageWriter.writeString("sequence");
    messageWriter.writeUint(auditEvent.sequence);
    messageWriter.writeString("entry");
    messageWriter.writeBinary(auditEvent.entryBytes.data(), auditEvent.entryBytes.size());
    messageWriter.writeString("hash");
    messageWriter.writeBinary(auditEvent.recordHash.data(), auditEvent.recordHash.size());
}

/*
 * Write one entry: the time and the record.
 */
void writeEntry(MessageWriter::MessageWriter &messageWriter, const AuditEvent &auditEvent)
{
    // an array of the two
    messageWriter.writeArray(static_cast<uint32_t>(FIELD_COUNT_OF_ENTRY));
    writeEventTime(messageWriter, auditEvent);
    writeRecord(messageWriter, auditEvent);
}

/*
 * Write the option map: the chunk id, the event count of every mode but MESSAGE and the compression.
 */
void writeOption(MessageWriter::MessageWriter &messageWriter,
                 const ForwardModeType forwardModeType,
                 const size_t eventCount,
                 const std::string &chunkId)
{
    // a Message has no size, only the compressed mode names its compression
    const bool sized = forwardModeType != ForwardModeType::MESSAGE;
    const bool compressed = forwardModeType == ForwardModeType::COMPRESSED_PACKED_FORWARD;
    messageWriter.writeMap(static_cast<uint32_t>(1 + (sized ? 1 : 0) + (compressed ? 1 : 0)));
    if (sized) {
        messageWriter.writeString(SIZE_KEY);
        messageWriter.writeUint(eventCount);
    }
    messageWriter.writeString(CHUNK_KEY);
    messageWriter.writeString(chunkId);
    if (compressed) {
        messageWriter.writeString(COMPRESSED_KEY);
        messageWriter.writeString(GZIP_VALUE);
    }
}

/*
 * Get the status of a written message and its bytes when it is valid.
 */
[[nodiscard]] Definitions::MessageStatusType getWrittenBytes(
    const MessageWriter::MessageWriter &messageWriter, std::vector<uint8_t> &bytes)
{
    // a writer that refused a value holds no message
    if (!messageWriter.getValid()) {
        bytes.clear();
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }
    bytes = messageWriter.getBytes();
    return Definitions::MessageStatusType::DECODED;
}

} // namespace

std::string_view fromForwardModeType(const ForwardModeType forwardModeType)
{
    switch (forwardModeType) {
    case ForwardModeType::MESSAGE: {
        return {"message"};
    }
    case ForwardModeType::FORWARD: {
        return {"forward"};
    }
    case ForwardModeType::PACKED_FORWARD: {
        return {"packed"};
    }
    case ForwardModeType::COMPRESSED_PACKED_FORWARD: {
        return {"compressed"};
    }
    case ForwardModeType::UNKNOWN:
    default: {
        return {};
    }
    }
}

ForwardModeType toForwardModeType(const std::string_view forwardModeType)
{
    if (forwardModeType == std::string_view("message")) {
        return ForwardModeType::MESSAGE;
    }
    if (forwardModeType == std::string_view("forward")) {
        return ForwardModeType::FORWARD;
    }
    if (forwardModeType == std::string_view("packed")) {
        return ForwardModeType::PACKED_FORWARD;
    }
    if (forwardModeType == std::string_view("compressed")) {
        return ForwardModeType::COMPRESSED_PACKED_FORWARD;
    }
    return ForwardModeType::UNKNOWN;
}

bool getAuditEvent(const LedgerMessages::AuditRecord &auditRecord, AuditEvent &auditEvent)
{
    // the entry names its shard, its sequence and its time
    const LedgerMessages::AuditEntry auditEntry(auditRecord.getEntryBytes().data(),
                                                auditRecord.getEntryBytes().size());
    if (!auditRecord.getValid() || !auditEntry.getValid()) {
        return false;
    }

    // keep the record as an event
    auditEvent.shardName = auditEntry.getShardName();
    auditEvent.sequence = auditEntry.getSequence();
    auditEvent.eventTime = auditEntry.getWallTime();
    auditEvent.entryBytes = auditRecord.getEntryBytes();
    auditEvent.recordHash = auditRecord.getRecordHash();
    return true;
}

std::array<uint8_t, EVENT_TIME_SIZE> getEventTimeBytes(const std::chrono::milliseconds wallTime)
{
    // whole seconds and the rest in nanoseconds, clamped to the 32 bits of the seconds
    static constexpr int64_t millisecondsPerSecond = 1000;
    static constexpr int64_t nanosecondsPerMillisecond = 1000000;
    static constexpr int64_t maximumSeconds = 0xFFFFFFFF;
    const int64_t milliseconds = std::max(wallTime.count(), static_cast<int64_t>(0));
    const int64_t seconds = std::min(milliseconds / millisecondsPerSecond, maximumSeconds);
    const int64_t nanoseconds = seconds == maximumSeconds ? 0
                                                          : (milliseconds % millisecondsPerSecond)
                                                                * nanosecondsPerMillisecond;

    // both numbers big-endian
    static constexpr size_t halfSize = EVENT_TIME_SIZE / 2;
    static constexpr size_t bitsPerByte = 8;
    std::array<uint8_t, EVENT_TIME_SIZE> bytes = {};
    for (size_t index = 0; index < halfSize; ++index) {
        const size_t shift = bitsPerByte * (halfSize - 1 - index);
        bytes.at(index) = static_cast<uint8_t>((static_cast<uint64_t>(seconds) >> shift) & 0xFF);
        bytes.at(halfSize + index) = static_cast<uint8_t>(
            (static_cast<uint64_t>(nanoseconds) >> shift) & 0xFF);
    }
    return bytes;
}

std::string getChunkId(const std::vector<AuditEvent> &auditEvents)
{
    // the record hashes of the events one after the other
    std::vector<uint8_t> hashes;
    std::for_each(auditEvents.cbegin(), auditEvents.cend(), [&hashes](const AuditEvent &auditEvent) {
        hashes.insert(hashes.end(), auditEvent.recordHash.cbegin(), auditEvent.recordHash.cend());
    });

    // the hex digits of the start of their hash
    std::vector<uint8_t> hash;
    if (!Crypto::getHash(hashes.data(), hashes.size(), hash) || hash.size() < CHUNK_ID_SIZE) {
        return {};
    }
    static constexpr size_t byteDigitCount = 2;
    std::string chunkId;
    std::for_each(hash.cbegin(),
                  hash.cbegin() + static_cast<std::ptrdiff_t>(CHUNK_ID_SIZE),
                  [&chunkId](const uint8_t byte) {
                      chunkId += Utils::getHexText(byte, byteDigitCount);
                  });
    return chunkId;
}

Definitions::MessageStatusType getEntryBytes(const AuditEvent &auditEvent,
                                             std::vector<uint8_t> &bytes)
{
    // one entry alone
    MessageWriter::MessageWriter messageWriter;
    writeEntry(messageWriter, auditEvent);
    return getWrittenBytes(messageWriter, bytes);
}

Definitions::MessageStatusType getForwardBytes(const ForwardModeType forwardModeType,
                                               const std::string_view tag,
                                               const std::vector<AuditEvent> &auditEvents,
                                               const std::string &chunkId,
                                               std::vector<uint8_t> &bytes)
{
    // a Message carries one event, the other modes at least one
    bytes.clear();
    const bool message = forwardModeType == ForwardModeType::MESSAGE;
    if (forwardModeType == ForwardModeType::UNKNOWN || auditEvents.empty()
        || (message && auditEvents.size() != 1)) {
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }

    // a Message holds the time and the record of its event in its own fields
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(
        static_cast<uint32_t>(message ? FIELD_COUNT_OF_MESSAGE : FIELD_COUNT_OF_FORWARD));
    messageWriter.writeString(tag);
    if (message) {
        writeEventTime(messageWriter, auditEvents.front());
        writeRecord(messageWriter, auditEvents.front());
    } else if (forwardModeType == ForwardModeType::FORWARD) {
        // the entries as an array of arrays
        messageWriter.writeArray(static_cast<uint32_t>(auditEvents.size()));
        std::for_each(auditEvents.cbegin(),
                      auditEvents.cend(),
                      [&messageWriter](const AuditEvent &auditEvent) {
                          writeEntry(messageWriter, auditEvent);
                      });
    } else {
        // the entries one after the other in one binary, gzipped in the compressed mode
        MessageWriter::MessageWriter entryWriter;
        std::string entries;
        std::for_each(auditEvents.cbegin(),
                      auditEvents.cend(),
                      [&entryWriter, &entries](const AuditEvent &auditEvent) {
                          entryWriter.clear();
                          writeEntry(entryWriter, auditEvent);
                          entries.append(reinterpret_cast<const char *>(entryWriter.getData()),
                                         entryWriter.getSize());
                      });
        std::string packed;
        if (forwardModeType == ForwardModeType::COMPRESSED_PACKED_FORWARD) {
            const Definitions::MessageStatusType deflated
                = Compression::deflate(Compression::CompressionFormatType::GZIP, entries, packed);
            if (deflated != Definitions::MessageStatusType::DECODED) {
                return deflated;
            }
        } else {
            packed = entries;
        }
        messageWriter.writeBinary(reinterpret_cast<const uint8_t *>(packed.data()), packed.size());
    }
    writeOption(messageWriter, forwardModeType, auditEvents.size(), chunkId);
    return getWrittenBytes(messageWriter, bytes);
}

Definitions::MessageStatusType readAck(const uint8_t *data,
                                       const size_t size,
                                       size_t &ackSize,
                                       std::string &chunkId)
{
    // the first object of the bytes must be complete, the bytes behind it belong to the next one
    MessageInspector::MessageInspector messageInspector;
    const Definitions::MessageStatusType inspected = messageInspector.inspect(data, size);
    if (inspected != Definitions::MessageStatusType::DECODED
        && inspected != Definitions::MessageStatusType::TRAILING_BYTES) {
        return inspected;
    }
    ackSize = inspected == Definitions::MessageStatusType::DECODED
                  ? size
                  : messageInspector.getParsedSize();

    // it must be a map with the chunk id under ack
    MessageReader::MessageReader messageReader;
    const Definitions::MessageStatusType opened = messageReader.open(data, ackSize);
    std::vector<msgpack::object_kv> pairs;
    if (opened != Definitions::MessageStatusType::DECODED
        || !MessageReader::readMap(messageReader.getObject(), pairs)) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }
    const std::vector<msgpack::object_kv>::const_iterator ack
        = std::find_if(pairs.cbegin(), pairs.cend(), [](const msgpack::object_kv &pair) {
              std::string key;
              return MessageReader::readString(pair.key, ACK_KEY.size(), key) && key == ACK_KEY;
          });
    if (ack == pairs.cend()
        || !MessageReader::readString(ack->val, MAXIMUM_CHUNK_ID_LENGTH, chunkId)) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }
    return Definitions::MessageStatusType::DECODED;
}

} // namespace netcom::FluentForward
