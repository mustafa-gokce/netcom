#include "../include/MessageWriter.h"

#include <array>
#include <cmath>
#include <limits>

namespace netcom::MessageWriter {

namespace {

/*
 * Store the lowest bytes of a value with the most significant byte first.
 */
void storeBigEndian(uint8_t *destination, const uint64_t value, const size_t byteCount)
{
    // store the bytes from the most significant one
    static constexpr size_t bitsPerByte = 8;
    for (size_t index = 0; index < byteCount; ++index) {
        const size_t shift = bitsPerByte * (byteCount - 1 - index);
        destination[index] = static_cast<uint8_t>((value >> shift) & 0xFF);
    }
}

} // namespace

MessageWriter::MessageWriter()
    : MessageWriter(MessageInspector::MessageLimits())
{}

MessageWriter::MessageWriter(const MessageInspector::MessageLimits &messageLimits)
    : messageLimits(messageLimits)
    , buffer()
    , packer(this->buffer)
    , valid(true)
{}

MessageWriter::~MessageWriter() {}

void MessageWriter::writeArray(const uint32_t size)
{
    // writer must be valid
    if (!this->valid) {
        return;
    }

    // element count must be within the maximum array size
    if (size > this->messageLimits.maximumArraySize) {
        this->valid = false;
        return;
    }

    // write the header
    this->packer.pack_array(size);
    this->valid = this->buffer.size() <= this->messageLimits.maximumMessageSize;
}

void MessageWriter::writeMap(const uint32_t size)
{
    // writer must be valid
    if (!this->valid) {
        return;
    }

    // pair count must be within the maximum map size
    if (size > this->messageLimits.maximumMapSize) {
        this->valid = false;
        return;
    }

    // write the header
    this->packer.pack_map(size);
    this->valid = this->buffer.size() <= this->messageLimits.maximumMessageSize;
}

void MessageWriter::writeNil()
{
    // writer must be valid
    if (!this->valid) {
        return;
    }

    // write nil
    this->packer.pack_nil();
    this->valid = this->buffer.size() <= this->messageLimits.maximumMessageSize;
}

void MessageWriter::writeBool(const bool value)
{
    // writer must be valid
    if (!this->valid) {
        return;
    }

    // write the boolean
    if (value) {
        this->packer.pack_true();
    } else {
        this->packer.pack_false();
    }
    this->valid = this->buffer.size() <= this->messageLimits.maximumMessageSize;
}

void MessageWriter::writeUint(const uint64_t value)
{
    // writer must be valid
    if (!this->valid) {
        return;
    }

    // write the integer in its smallest format
    this->packer.pack_uint64(value);
    this->valid = this->buffer.size() <= this->messageLimits.maximumMessageSize;
}

void MessageWriter::writeInt(const int64_t value)
{
    // writer must be valid
    if (!this->valid) {
        return;
    }

    // write the integer in its smallest format
    this->packer.pack_int64(value);
    this->valid = this->buffer.size() <= this->messageLimits.maximumMessageSize;
}

void MessageWriter::writeDouble(const double value)
{
    // writer must be valid
    if (!this->valid) {
        return;
    }

    // value must be finite
    if (!std::isfinite(value)) {
        this->valid = false;
        return;
    }

    // write the float
    this->packer.pack_double(value);
    this->valid = this->buffer.size() <= this->messageLimits.maximumMessageSize;
}

void MessageWriter::writeString(const std::string_view value)
{
    // writer must be valid
    if (!this->valid) {
        return;
    }

    // string must be within the maximum string size
    if (value.size() > this->messageLimits.maximumStringSize) {
        this->valid = false;
        return;
    }

    // string must fit into the maximum message size
    if (!this->getSizeAllowed(value.size())) {
        return;
    }

    // write the header and the bytes
    this->packer.pack_str(static_cast<uint32_t>(value.size()));
    this->packer.pack_str_body(value.data(), static_cast<uint32_t>(value.size()));
    this->valid = this->buffer.size() <= this->messageLimits.maximumMessageSize;
}

void MessageWriter::writeBinary(const uint8_t *data, const size_t size)
{
    // writer must be valid
    if (!this->valid) {
        return;
    }

    // bytes must exist
    if (data == nullptr && size > 0) {
        this->valid = false;
        return;
    }

    // binary must be within the maximum binary size
    if (size > this->messageLimits.maximumBinarySize) {
        this->valid = false;
        return;
    }

    // binary must fit into the maximum message size
    if (!this->getSizeAllowed(size)) {
        return;
    }

    // write the header and the bytes
    this->packer.pack_bin(static_cast<uint32_t>(size));
    this->packer.pack_bin_body(reinterpret_cast<const char *>(data), static_cast<uint32_t>(size));
    this->valid = this->buffer.size() <= this->messageLimits.maximumMessageSize;
}

void MessageWriter::writeTimestamp(const std::chrono::milliseconds wallTime)
{
    // writer must be valid
    if (!this->valid) {
        return;
    }

    // split the time into whole seconds and a rest that is never negative
    static constexpr int64_t millisecondsPerSecond = 1000;
    static constexpr int64_t nanosecondsPerMillisecond = 1000000;
    const int64_t wallMilliseconds = wallTime.count();
    int64_t seconds = wallMilliseconds / millisecondsPerSecond;
    int64_t restMilliseconds = wallMilliseconds % millisecondsPerSecond;
    if (restMilliseconds < 0) {
        restMilliseconds += millisecondsPerSecond;
        --seconds;
    }
    const uint64_t nanoseconds = static_cast<uint64_t>(restMilliseconds * nanosecondsPerMillisecond);

    // choose the smallest layout of the timestamp
    static constexpr int8_t timestampExtensionType = -1;
    static constexpr size_t timestamp32Size = 4;
    static constexpr size_t timestamp64Size = 8;
    static constexpr size_t timestamp96Size = 12;
    static constexpr size_t nanosecondsSize = 4;
    static constexpr size_t secondsSize = 8;
    static constexpr uint64_t maximumSeconds32 = 0xFFFFFFFF;
    static constexpr size_t nanosecondsShift = 34;
    static constexpr uint64_t secondsLimit64 = static_cast<uint64_t>(1) << nanosecondsShift;
    std::array<uint8_t, timestamp96Size> bytes = {};
    size_t byteCount = timestamp96Size;
    if (seconds >= 0 && static_cast<uint64_t>(seconds) <= maximumSeconds32 && nanoseconds == 0) {
        // timestamp 32 holds whole seconds
        byteCount = timestamp32Size;
        storeBigEndian(bytes.data(), static_cast<uint64_t>(seconds), timestamp32Size);
    } else if (seconds >= 0 && static_cast<uint64_t>(seconds) < secondsLimit64) {
        // timestamp 64 holds 30 bits of nanoseconds above 34 bits of seconds
        byteCount = timestamp64Size;
        storeBigEndian(bytes.data(),
                       (nanoseconds << nanosecondsShift) | static_cast<uint64_t>(seconds),
                       timestamp64Size);
    } else {
        // timestamp 96 holds 32 bits of nanoseconds and 64 bits of seconds
        storeBigEndian(bytes.data(), nanoseconds, nanosecondsSize);
        storeBigEndian(bytes.data() + nanosecondsSize, static_cast<uint64_t>(seconds), secondsSize);
    }

    // write the extension
    this->packer.pack_ext(byteCount, timestampExtensionType);
    this->packer.pack_ext_body(reinterpret_cast<const char *>(bytes.data()),
                               static_cast<uint32_t>(byteCount));
    this->valid = this->buffer.size() <= this->messageLimits.maximumMessageSize;
}

void MessageWriter::writeExtension(const int8_t extensionType,
                                   const uint8_t *data,
                                   const size_t size)
{
    // writer must be valid
    if (!this->valid) {
        return;
    }

    // type must belong to the application
    if (extensionType < 0) {
        this->valid = false;
        return;
    }

    // bytes must exist
    if (data == nullptr && size > 0) {
        this->valid = false;
        return;
    }

    // extension must be within the maximum extension size
    if (size > this->messageLimits.maximumExtensionSize) {
        this->valid = false;
        return;
    }

    // extension must fit into the maximum message size
    if (!this->getSizeAllowed(size)) {
        return;
    }

    // write the header and the bytes
    this->packer.pack_ext(size, extensionType);
    this->packer.pack_ext_body(reinterpret_cast<const char *>(data), static_cast<uint32_t>(size));
    this->valid = this->buffer.size() <= this->messageLimits.maximumMessageSize;
}

void MessageWriter::writeObject(const msgpack::object &object)
{
    // writer must be valid
    if (!this->valid) {
        return;
    }

    // object must be within the limits when it is packed alone
    msgpack::sbuffer objectBuffer;
    msgpack::pack(objectBuffer, object);
    MessageInspector::MessageInspector messageInspector(this->messageLimits);
    if (messageInspector.inspect(reinterpret_cast<const uint8_t *>(objectBuffer.data()),
                                 objectBuffer.size())
        != Definitions::MessageStatusType::DECODED) {
        this->valid = false;
        return;
    }

    // object must fit into the maximum message size
    if (!this->getSizeAllowed(objectBuffer.size())) {
        return;
    }

    // append the bytes of the object
    this->buffer.write(objectBuffer.data(), objectBuffer.size());
}

void MessageWriter::clear()
{
    // forget the written bytes
    this->buffer.clear();
    this->valid = true;
}

bool MessageWriter::getValid() const
{
    // expose the validity
    return this->valid;
}

std::vector<uint8_t> MessageWriter::getBytes() const
{
    // an invalid writer has no bytes
    if (!this->valid) {
        return {};
    }

    // expose a copy of the bytes
    return std::vector<uint8_t>(this->getData(), this->getData() + this->getSize());
}

const uint8_t *MessageWriter::getData() const
{
    // an invalid writer has no bytes
    if (!this->valid) {
        return nullptr;
    }

    // expose the bytes
    return reinterpret_cast<const uint8_t *>(this->buffer.data());
}

size_t MessageWriter::getSize() const
{
    // an invalid writer has no bytes
    if (!this->valid) {
        return 0;
    }

    // expose the size
    return this->buffer.size();
}

bool MessageWriter::getSizeAllowed(const size_t size)
{
    // size must fit into the 32 bits of a MessagePack header
    if (size > std::numeric_limits<uint32_t>::max()) {
        this->valid = false;
        return false;
    }

    // written bytes and the next bytes must fit into the maximum message size
    const size_t writtenSize = this->buffer.size();
    if (writtenSize > this->messageLimits.maximumMessageSize
        || size > this->messageLimits.maximumMessageSize - writtenSize) {
        this->valid = false;
        return false;
    }

    // size fits successfully
    return true;
}

} // namespace netcom::MessageWriter
