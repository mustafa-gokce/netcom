#include "../include/MessageStreamReader.h"

#include <algorithm>
#include <limits>
#include <new>

#include <msgpack.hpp>

#include "../../core/include/CRC32.h"
#include "../include/MessageReader.h"

namespace netcom::MessageStreamReader {

namespace {

/*
 * Get whether the byte starts an unsigned integer: a positive fixint or uint8, uint16, uint32 and uint64.
 */
[[nodiscard]] bool isUnsignedIntegerStart(const uint8_t byte)
{
    // positive fixint or one of the four fixed width formats
    return byte <= 0x7F || (byte >= 0xCC && byte <= 0xCF);
}

/*
 * Get the size of the smallest MessagePack format of an unsigned 32-bit integer.
 */
[[nodiscard]] size_t getUnsignedIntegerSize(const uint32_t value)
{
    // the writer packs every integer in its smallest format
    if (value <= 0x7F) {
        return 1;
    }
    if (value <= std::numeric_limits<uint8_t>::max()) {
        return 2;
    }
    if (value <= std::numeric_limits<uint16_t>::max()) {
        return 3;
    }
    return 5;
}

} // namespace

MessageStreamReader::MessageStreamReader()
    : MessageStreamReader(MessageInspector::MessageLimits())
{}

MessageStreamReader::MessageStreamReader(const MessageInspector::MessageLimits &messageLimits)
    : messageLimits(messageLimits)
    , buffer()
    , bufferStart(0)
    , streamEnded(false)
    , skippedByteCount(0)
    , recordCount(0)
{}

MessageStreamReader::~MessageStreamReader() {}

void MessageStreamReader::feed(const uint8_t *data, const size_t size)
{
    // a chunk without bytes changes nothing
    if (data == nullptr || size == 0) {
        return;
    }

    // a new chunk after the end starts a new stream
    this->streamEnded = false;

    // forget the bytes that are read already
    if (this->bufferStart > 0) {
        this->buffer.erase(this->buffer.begin(),
                           this->buffer.begin() + static_cast<std::ptrdiff_t>(this->bufferStart));
        this->bufferStart = 0;
    }

    // keep the chunk behind the buffered bytes
    this->buffer.insert(this->buffer.end(), data, data + size);
}

Definitions::MessageStatusType MessageStreamReader::next(MessageJournal::JournalRecord &journalRecord)
{
    // read from the start of the buffer until a record is intact or the bytes run out
    while (true) {
        // skip the bytes that can not start a record
        this->skipToRecordStart();
        if (this->bufferStart == this->buffer.size()) {
            return Definitions::MessageStatusType::TRUNCATED;
        }

        // try to read a record
        size_t recordSize = 0;
        const Definitions::MessageStatusType readMessageStatusType = this->readRecord(journalRecord,
                                                                                      recordSize);

        // an intact record is taken from the buffer
        if (readMessageStatusType == Definitions::MessageStatusType::DECODED) {
            this->bufferStart += recordSize;
            ++this->recordCount;
            return Definitions::MessageStatusType::DECODED;
        }

        // memory is not available, the bytes stay for the next call
        if (readMessageStatusType == Definitions::MessageStatusType::OUT_OF_MEMORY) {
            return Definitions::MessageStatusType::OUT_OF_MEMORY;
        }

        // an unfinished record waits for more bytes, unless it would pass the maximum message size or no bytes follow
        if (readMessageStatusType == Definitions::MessageStatusType::TRUNCATED && !this->streamEnded
            && this->buffer.size() - this->bufferStart < this->messageLimits.maximumMessageSize) {
            return Definitions::MessageStatusType::TRUNCATED;
        }

        // the first byte starts no record, skip it and look at the next byte
        ++this->bufferStart;
        ++this->skippedByteCount;
    }
}

void MessageStreamReader::endStream()
{
    // the buffered bytes can not be completed any more
    this->streamEnded = true;
}

void MessageStreamReader::clear()
{
    // forget the bytes and the counters
    this->buffer.clear();
    this->bufferStart = 0;
    this->streamEnded = false;
    this->skippedByteCount = 0;
    this->recordCount = 0;
}

size_t MessageStreamReader::getSkippedByteCount() const
{
    // expose the skipped bytes
    return this->skippedByteCount;
}

size_t MessageStreamReader::getBufferedSize() const
{
    // expose the bytes that are not read yet
    return this->buffer.size() - this->bufferStart;
}

uint64_t MessageStreamReader::getRecordCount() const
{
    // expose the records read
    return this->recordCount;
}

Definitions::MessageStatusType MessageStreamReader::readRecord(
    MessageJournal::JournalRecord &journalRecord, size_t &size)
{
    // a record never spans more than the maximum message size
    const uint8_t *data = this->buffer.data() + this->bufferStart;
    const size_t availableSize = std::min(this->buffer.size() - this->bufferStart,
                                          this->messageLimits.maximumMessageSize);

    // the sequence follows the array header, check it before msgpack-c allocates anything
    if (availableSize >= 2 && !isUnsignedIntegerStart(data[1])) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // count the type byte in the extension limit as msgpack-c does
    size_t extensionSize = this->messageLimits.maximumExtensionSize;
    if (extensionSize < std::numeric_limits<size_t>::max()) {
        ++extensionSize;
    }

    // a record is one array of scalars, nothing in it nests deeper
    static constexpr size_t recordNestingDepth = 1;
    const msgpack::unpack_limit unpackLimit(std::min(this->messageLimits.maximumArraySize,
                                                     Definitions::JOURNAL_RECORD_FIELD_COUNT),
                                            this->messageLimits.maximumMapSize,
                                            this->messageLimits.maximumStringSize,
                                            this->messageLimits.maximumBinarySize,
                                            extensionSize,
                                            std::min(this->messageLimits.maximumNestingDepth,
                                                     recordNestingDepth));
    size_t offset = 0;
    msgpack::object_handle objectHandle;

    // try to unpack the first object of the bytes, a copy of its strings and binaries stays in the handle
    try {
        objectHandle = msgpack::unpack(reinterpret_cast<const char *>(data),
                                       availableSize,
                                       offset,
                                       nullptr,
                                       nullptr,
                                       unpackLimit);
    }

    // bytes end inside the record
    catch ([[maybe_unused]] const msgpack::insufficient_bytes &error) {
        return Definitions::MessageStatusType::TRUNCATED;
    }

    // object is above a limit
    catch ([[maybe_unused]] const msgpack::size_overflow &error) {
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }

    // bytes are not MessagePack
    catch ([[maybe_unused]] const msgpack::unpack_error &error) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // memory for the object is not available
    catch ([[maybe_unused]] const std::bad_alloc &error) {
        return Definitions::MessageStatusType::OUT_OF_MEMORY;
    }

    // layout must be sequence, wall time, record type, payload and CRC32
    std::vector<msgpack::object> elements;
    MessageJournal::JournalRecord record;
    int64_t wallTimeCount = 0;
    uint32_t crc32 = 0;
    if (!MessageReader::readArray(objectHandle.get(),
                                  Definitions::JOURNAL_RECORD_FIELD_COUNT,
                                  elements)
        || elements.size() != Definitions::JOURNAL_RECORD_FIELD_COUNT
        || !MessageReader::readUint64(elements[0], record.sequence)
        || !MessageReader::readInt64(elements[1], wallTimeCount)
        || !MessageReader::readUint16(elements[2], record.recordType)
        || !MessageReader::readBinary(elements[3],
                                      this->messageLimits.maximumBinarySize,
                                      record.payload)
        || !MessageReader::readUint32(elements[4], crc32)) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }
    record.wallTime = std::chrono::milliseconds(wallTimeCount);

    // the CRC32 field comes last in its smallest format, the CRC32 covers the fields before it
    const size_t crc32Size = getUnsignedIntegerSize(crc32);
    if (offset < 1 + crc32Size) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }
    const size_t checkedSize = offset - 1 - crc32Size;
    if (CRC32::getCRC32(data + 1, checkedSize) != crc32) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // record is intact
    journalRecord = record;
    size = offset;
    return Definitions::MessageStatusType::DECODED;
}

void MessageStreamReader::skipToRecordStart()
{
    // skip every byte up to the next array header of a record, a fixarray of five fields
    static constexpr uint8_t recordArrayHeader = 0x95;
    const std::vector<uint8_t>::const_iterator firstIterator = this->buffer.cbegin()
                                                               + static_cast<std::ptrdiff_t>(
                                                                   this->bufferStart);
    const std::vector<uint8_t>::const_iterator headerIterator = std::find(firstIterator,
                                                                          this->buffer.cend(),
                                                                          recordArrayHeader);
    const size_t skippedSize = static_cast<size_t>(headerIterator - firstIterator);
    this->bufferStart += skippedSize;
    this->skippedByteCount += skippedSize;
}

} // namespace netcom::MessageStreamReader
