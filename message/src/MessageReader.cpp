#include "../include/MessageReader.h"

#include <cmath>
#include <limits>
#include <new>

namespace netcom::MessageReader {

namespace {

/*
 * Get whether msgpack-c may point into the input bytes for a string, binary or extension instead of copying it.
 * Get false for every object, so the decoded object outlives the received bytes.
 */
bool getReferenced([[maybe_unused]] const msgpack::type::object_type objectType,
                   [[maybe_unused]] const size_t size,
                   [[maybe_unused]] void *userData)
{
    // copy the bytes of every object into the zone
    return false;
}

/*
 * Get the value of bytes in big endian order.
 */
uint64_t getBigEndianValue(const uint8_t *data, const size_t byteCount)
{
    // add the bytes from the most significant one
    static constexpr size_t bitsPerByte = 8;
    uint64_t value = 0;
    for (size_t index = 0; index < byteCount; ++index) {
        value = (value << bitsPerByte) | data[index];
    }

    // expose the value
    return value;
}

/*
 * Get whether the bytes are well formed UTF-8: no overlong form, no surrogate and nothing above U+10FFFF.
 */
bool getValidUtf8(const uint8_t *data, const size_t size)
{
    // check the sequences one after the other
    size_t index = 0;
    while (index < size) {
        // an ASCII byte stands alone
        const uint8_t leadByte = data[index];
        if (leadByte <= 0x7F) {
            ++index;
            continue;
        }

        // lead byte gives the continuation count and the smallest code point
        size_t continuationCount = 0;
        uint32_t codePoint = 0;
        uint32_t smallestCodePoint = 0;
        if (leadByte >= 0xC2 && leadByte <= 0xDF) {
            continuationCount = 1;
            codePoint = leadByte & 0x1F;
            smallestCodePoint = 0x80;
        } else if (leadByte >= 0xE0 && leadByte <= 0xEF) {
            continuationCount = 2;
            codePoint = leadByte & 0x0F;
            smallestCodePoint = 0x800;
        } else if (leadByte >= 0xF0 && leadByte <= 0xF4) {
            continuationCount = 3;
            codePoint = leadByte & 0x07;
            smallestCodePoint = 0x10000;
        } else {
            return false;
        }

        // the continuation bytes must be there
        if (size - index <= continuationCount) {
            return false;
        }

        // every continuation byte adds six bits
        for (size_t offset = 1; offset <= continuationCount; ++offset) {
            const uint8_t continuationByte = data[index + offset];
            if ((continuationByte & 0xC0) != 0x80) {
                return false;
            }
            codePoint = (codePoint << 6) | (continuationByte & 0x3F);
        }

        // code point must use its shortest form and be a Unicode scalar value
        if (codePoint < smallestCodePoint || codePoint > 0x10FFFF
            || (codePoint >= 0xD800 && codePoint <= 0xDFFF)) {
            return false;
        }
        index += continuationCount + 1;
    }

    // text is valid
    return true;
}

} // namespace

bool readUint8(const msgpack::object &object, uint8_t &value)
{
    // object must hold a positive integer
    if (object.type != msgpack::type::object_type::POSITIVE_INTEGER) {
        return false;
    }

    // integer must fit into 8 bits
    if (object.via.u64 > std::numeric_limits<uint8_t>::max()) {
        return false;
    }

    // set the value
    value = static_cast<uint8_t>(object.via.u64);

    // integer read successfully
    return true;
}

bool readUint16(const msgpack::object &object, uint16_t &value)
{
    // object must hold a positive integer
    if (object.type != msgpack::type::object_type::POSITIVE_INTEGER) {
        return false;
    }

    // integer must fit into 16 bits
    if (object.via.u64 > std::numeric_limits<uint16_t>::max()) {
        return false;
    }

    // set the value
    value = static_cast<uint16_t>(object.via.u64);

    // integer read successfully
    return true;
}

bool readUint32(const msgpack::object &object, uint32_t &value)
{
    // object must hold a positive integer
    if (object.type != msgpack::type::object_type::POSITIVE_INTEGER) {
        return false;
    }

    // integer must fit into 32 bits
    if (object.via.u64 > std::numeric_limits<uint32_t>::max()) {
        return false;
    }

    // set the value
    value = static_cast<uint32_t>(object.via.u64);

    // integer read successfully
    return true;
}

bool readUint64(const msgpack::object &object, uint64_t &value)
{
    // object must hold a positive integer
    if (object.type != msgpack::type::object_type::POSITIVE_INTEGER) {
        return false;
    }

    // set the value
    value = object.via.u64;

    // integer read successfully
    return true;
}

bool readInt64(const msgpack::object &object, int64_t &value)
{
    // a negative integer always fits
    if (object.type == msgpack::type::object_type::NEGATIVE_INTEGER) {
        value = object.via.i64;
        return true;
    }

    // object must hold a positive integer
    if (object.type != msgpack::type::object_type::POSITIVE_INTEGER) {
        return false;
    }

    // integer must fit into 63 bits
    if (object.via.u64 > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        return false;
    }

    // set the value
    value = static_cast<int64_t>(object.via.u64);

    // integer read successfully
    return true;
}

bool readBool(const msgpack::object &object, bool &value)
{
    // object must hold a boolean
    if (object.type != msgpack::type::object_type::BOOLEAN) {
        return false;
    }

    // set the value
    value = object.via.boolean;

    // boolean read successfully
    return true;
}

bool readDouble(const msgpack::object &object, double &value)
{
    // object must hold a float
    if (object.type != msgpack::type::object_type::FLOAT32
        && object.type != msgpack::type::object_type::FLOAT64) {
        return false;
    }

    // float must be finite
    if (!std::isfinite(object.via.f64)) {
        return false;
    }

    // set the value
    value = object.via.f64;

    // float read successfully
    return true;
}

bool readString(const msgpack::object &object, const size_t maximumSize, std::string &value)
{
    // object must hold a string
    if (object.type != msgpack::type::object_type::STR) {
        return false;
    }

    // string must be within the maximum size
    if (object.via.str.size > maximumSize) {
        return false;
    }

    // an empty string needs no bytes
    if (object.via.str.size == 0) {
        value.clear();
        return true;
    }

    // string must be valid UTF-8
    if (!getValidUtf8(reinterpret_cast<const uint8_t *>(object.via.str.ptr), object.via.str.size)) {
        return false;
    }

    // set the value
    value.assign(object.via.str.ptr, object.via.str.size);

    // string read successfully
    return true;
}

bool readBinary(const msgpack::object &object, const size_t maximumSize, std::vector<uint8_t> &value)
{
    // object must hold a binary
    if (object.type != msgpack::type::object_type::BIN) {
        return false;
    }

    // binary must be within the maximum size
    if (object.via.bin.size > maximumSize) {
        return false;
    }

    // an empty binary needs no bytes
    if (object.via.bin.size == 0) {
        value.clear();
        return true;
    }

    // set the value
    const uint8_t *data = reinterpret_cast<const uint8_t *>(object.via.bin.ptr);
    value.assign(data, data + object.via.bin.size);

    // binary read successfully
    return true;
}

bool readArray(const msgpack::object &object,
               const size_t fieldCount,
               std::vector<msgpack::object> &elements)
{
    // object must hold an array
    if (object.type != msgpack::type::object_type::ARRAY) {
        return false;
    }

    // array must hold every field
    if (object.via.array.size < fieldCount) {
        return false;
    }

    // set the elements
    elements.clear();
    if (object.via.array.size > 0) {
        elements.assign(object.via.array.ptr, object.via.array.ptr + object.via.array.size);
    }

    // array read successfully
    return true;
}

bool readMap(const msgpack::object &object, std::vector<msgpack::object_kv> &pairs)
{
    // object must hold a map
    if (object.type != msgpack::type::object_type::MAP) {
        return false;
    }

    // set the pairs
    pairs.clear();
    if (object.via.map.size > 0) {
        pairs.assign(object.via.map.ptr, object.via.map.ptr + object.via.map.size);
    }

    // map read successfully
    return true;
}

bool readTimestamp(const msgpack::object &object, std::chrono::milliseconds &wallTime)
{
    // object must hold the timestamp extension
    static constexpr int8_t timestampExtensionType = -1;
    if (object.type != msgpack::type::object_type::EXT
        || object.via.ext.type() != timestampExtensionType) {
        return false;
    }

    // read the seconds and the nanoseconds of the layout
    static constexpr size_t timestamp32Size = 4;
    static constexpr size_t timestamp64Size = 8;
    static constexpr size_t timestamp96Size = 12;
    static constexpr size_t nanosecondsSize = 4;
    static constexpr size_t nanosecondsShift = 34;
    static constexpr uint64_t secondsMask64 = (static_cast<uint64_t>(1) << nanosecondsShift) - 1;
    const uint8_t *data = reinterpret_cast<const uint8_t *>(object.via.ext.data());
    int64_t seconds = 0;
    uint64_t nanoseconds = 0;
    if (object.via.ext.size == timestamp32Size) {
        // timestamp 32 holds whole seconds
        seconds = static_cast<int64_t>(getBigEndianValue(data, timestamp32Size));
    } else if (object.via.ext.size == timestamp64Size) {
        // timestamp 64 holds 30 bits of nanoseconds above 34 bits of seconds
        const uint64_t packedValue = getBigEndianValue(data, timestamp64Size);
        nanoseconds = packedValue >> nanosecondsShift;
        seconds = static_cast<int64_t>(packedValue & secondsMask64);
    } else if (object.via.ext.size == timestamp96Size) {
        // timestamp 96 holds 32 bits of nanoseconds and 64 bits of seconds
        nanoseconds = getBigEndianValue(data, nanosecondsSize);
        seconds = static_cast<int64_t>(getBigEndianValue(data + nanosecondsSize, timestamp64Size));
    } else {
        return false;
    }

    // nanoseconds must be within one second
    static constexpr uint64_t nanosecondsPerSecond = 1000000000;
    if (nanoseconds >= nanosecondsPerSecond) {
        return false;
    }

    // count the rest of a time before 1970 back from the next second
    static constexpr int64_t millisecondsPerSecond = 1000;
    static constexpr uint64_t nanosecondsPerMillisecond = 1000000;
    int64_t wholeSeconds = seconds;
    int64_t restMilliseconds = static_cast<int64_t>(nanoseconds / nanosecondsPerMillisecond);
    if (seconds < 0) {
        ++wholeSeconds;
        restMilliseconds -= millisecondsPerSecond;
    }

    // time must fit into milliseconds of 64 bits
    if (wholeSeconds > std::numeric_limits<int64_t>::max() / millisecondsPerSecond
        || wholeSeconds < std::numeric_limits<int64_t>::min() / millisecondsPerSecond) {
        return false;
    }
    const int64_t wholeMilliseconds = wholeSeconds * millisecondsPerSecond;
    if (restMilliseconds > 0
        && wholeMilliseconds > std::numeric_limits<int64_t>::max() - restMilliseconds) {
        return false;
    }
    if (restMilliseconds < 0
        && wholeMilliseconds < std::numeric_limits<int64_t>::min() - restMilliseconds) {
        return false;
    }

    // set the wall time
    wallTime = std::chrono::milliseconds(wholeMilliseconds + restMilliseconds);

    // timestamp read successfully
    return true;
}

bool readExtension(const msgpack::object &object,
                   const int8_t extensionType,
                   std::vector<uint8_t> &value)
{
    // object must hold an extension of the type
    if (object.type != msgpack::type::object_type::EXT || object.via.ext.type() != extensionType) {
        return false;
    }

    // an empty extension needs no bytes
    if (object.via.ext.size == 0) {
        value.clear();
        return true;
    }

    // set the value
    const uint8_t *data = reinterpret_cast<const uint8_t *>(object.via.ext.data());
    value.assign(data, data + object.via.ext.size);

    // extension read successfully
    return true;
}

MessageReader::MessageReader()
    : MessageReader(MessageInspector::MessageLimits())
{}

MessageReader::MessageReader(const MessageInspector::MessageLimits &messageLimits)
    : messageLimits(messageLimits)
    , objectZone()
    , unpackedObject()
    , opened(false)
{}

MessageReader::~MessageReader() {}

Definitions::MessageStatusType MessageReader::open(const uint8_t *data, const size_t size)
{
    // forget the last message
    this->close();

    // size must be within the maximum message size before a byte is touched
    if (size > this->messageLimits.maximumMessageSize) {
        return Definitions::MessageStatusType::TOO_LARGE;
    }

    // inspect the bytes without allocating an object
    MessageInspector::MessageInspector messageInspector(this->messageLimits);
    const Definitions::MessageStatusType inspectedMessageStatusType = messageInspector.inspect(data,
                                                                                               size);
    if (inspectedMessageStatusType != Definitions::MessageStatusType::DECODED) {
        return inspectedMessageStatusType;
    }

    // count the type byte in the extension limit as msgpack-c does
    size_t extensionSize = this->messageLimits.maximumExtensionSize;
    if (extensionSize < std::numeric_limits<size_t>::max()) {
        ++extensionSize;
    }

    // hand the limits to msgpack-c
    const msgpack::unpack_limit unpackLimit(this->messageLimits.maximumArraySize,
                                            this->messageLimits.maximumMapSize,
                                            this->messageLimits.maximumStringSize,
                                            this->messageLimits.maximumBinarySize,
                                            extensionSize,
                                            this->messageLimits.maximumNestingDepth);
    size_t offset = 0;

    // try to unpack the bytes with the limits into the zone
    try {
        this->unpackedObject = msgpack::unpack(this->objectZone,
                                               reinterpret_cast<const char *>(data),
                                               size,
                                               offset,
                                               getReferenced,
                                               nullptr,
                                               unpackLimit);
    }

    // bytes end inside an object
    catch ([[maybe_unused]] const msgpack::insufficient_bytes &error) {
        this->close();
        return Definitions::MessageStatusType::TRUNCATED;
    }

    // object is above a limit
    catch ([[maybe_unused]] const msgpack::size_overflow &error) {
        this->close();
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }

    // bytes are not MessagePack
    catch ([[maybe_unused]] const msgpack::unpack_error &error) {
        this->close();
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // memory for the object is not available
    catch ([[maybe_unused]] const std::bad_alloc &error) {
        this->close();
        return Definitions::MessageStatusType::OUT_OF_MEMORY;
    }

    // object must end with the message
    if (offset != size) {
        this->close();
        return Definitions::MessageStatusType::TRAILING_BYTES;
    }

    // message decoded successfully
    this->opened = true;
    return Definitions::MessageStatusType::DECODED;
}

void MessageReader::close()
{
    // forget the object and the memory of the zone
    this->unpackedObject = msgpack::object();
    this->objectZone.clear();
    this->opened = false;
}

const msgpack::object &MessageReader::getObject() const
{
    // expose the object
    return this->unpackedObject;
}

bool MessageReader::getOpened() const
{
    // expose whether an object is decoded
    return this->opened;
}

} // namespace netcom::MessageReader
