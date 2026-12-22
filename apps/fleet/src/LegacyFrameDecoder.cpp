#include "../include/LegacyFrameDecoder.h"

#include <algorithm>
#include <limits>

#include "../../../core/include/CRC32.h"
#include "../include/FleetSettings.h"

namespace netcom::LegacyFrameDecoder {

namespace {

/*
 * Append a 16-bit value to bytes, little-endian.
 */
void appendUint16(std::vector<uint8_t> &bytes, const uint16_t value)
{
    // append the bytes from the least significant one
    bytes.push_back(static_cast<uint8_t>(value));
    bytes.push_back(static_cast<uint8_t>(value >> 8));
}

/*
 * Append a 32-bit value to bytes, little-endian.
 */
void appendUint32(std::vector<uint8_t> &bytes, const uint32_t value)
{
    // append the bytes from the least significant one
    bytes.push_back(static_cast<uint8_t>(value));
    bytes.push_back(static_cast<uint8_t>(value >> 8));
    bytes.push_back(static_cast<uint8_t>(value >> 16));
    bytes.push_back(static_cast<uint8_t>(value >> 24));
}

/*
 * Read a 16-bit value of two bytes, little-endian.
 */
uint16_t readUint16(const uint8_t *data)
{
    // join the bytes from the least significant one
    return static_cast<uint16_t>(data[0] | (data[1] << 8));
}

/*
 * Read a 32-bit value of four bytes, little-endian.
 */
uint32_t readUint32(const uint8_t *data)
{
    // join the bytes from the least significant one
    return static_cast<uint32_t>(data[0]) | (static_cast<uint32_t>(data[1]) << 8)
           | (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 24);
}

/*
 * Read the fields of a frame whose bytes start with the sync bytes and whose CRC32 matched.
 */
void readFrame(const uint8_t *data, const size_t payloadSize, LegacyFrame &legacyFrame)
{
    // header fields after the sync bytes, the numbers little-endian
    static constexpr size_t versionOffset = 2;
    static constexpr size_t flagsOffset = 3;
    static constexpr size_t counterOffset = 4;
    static constexpr size_t typeOffset = 6;
    legacyFrame.version = data[versionOffset];
    legacyFrame.flags = data[flagsOffset];
    legacyFrame.messageCounter = readUint16(data + counterOffset);
    legacyFrame.messageType = readUint16(data + typeOffset);

    // payload after the header
    const uint8_t *payload = data + FleetDefinitions::LEGACY_HEADER_SIZE;
    legacyFrame.payload.assign(payload, payload + payloadSize);
}

} // namespace

std::vector<uint8_t> getLegacyFrameBytes(const LegacyFrame &legacyFrame)
{
    // payload must fit its length byte
    if (legacyFrame.payload.size() > std::numeric_limits<uint8_t>::max()) {
        return {};
    }

    // sync bytes, header and payload
    std::vector<uint8_t> bytes;
    bytes.reserve(FleetDefinitions::LEGACY_HEADER_SIZE + legacyFrame.payload.size()
                  + FleetDefinitions::LEGACY_CRC_SIZE);
    bytes.push_back(FleetDefinitions::LEGACY_SYNC_BYTE_1);
    bytes.push_back(FleetDefinitions::LEGACY_SYNC_BYTE_2);
    bytes.push_back(legacyFrame.version);
    bytes.push_back(legacyFrame.flags);
    appendUint16(bytes, legacyFrame.messageCounter);
    appendUint16(bytes, legacyFrame.messageType);
    bytes.push_back(static_cast<uint8_t>(legacyFrame.payload.size()));
    bytes.insert(bytes.end(), legacyFrame.payload.cbegin(), legacyFrame.payload.cend());

    // CRC32 from the version to the end of the payload
    static constexpr size_t syncSize = 2;
    appendUint32(bytes, CRC32::getCRC32(bytes.data() + syncSize, bytes.size() - syncSize));
    return bytes;
}

std::vector<uint8_t> getLegacySamplePayload(const LegacySample &legacySample)
{
    // site, device, sensor kind and the value in hundredths
    std::vector<uint8_t> payload;
    payload.reserve(FleetDefinitions::LEGACY_SAMPLE_PAYLOAD_SIZE);
    payload.push_back(legacySample.siteNumber);
    appendUint16(payload, legacySample.deviceNumber);
    payload.push_back(FleetDefinitions::fromSensorKindType(legacySample.sensorKindType));
    appendUint32(payload, static_cast<uint32_t>(legacySample.scaledValue));
    return payload;
}

bool readLegacySample(const std::vector<uint8_t> &payload, LegacySample &legacySample)
{
    // payload must have the size of a sample
    if (payload.size() != FleetDefinitions::LEGACY_SAMPLE_PAYLOAD_SIZE) {
        return false;
    }

    // read the fields in wire order, a sensor kind that names no kind gives UNKNOWN
    static constexpr size_t siteOffset = 0;
    static constexpr size_t deviceOffset = 1;
    static constexpr size_t kindOffset = 3;
    static constexpr size_t valueOffset = 4;
    legacySample.siteNumber = payload.at(siteOffset);
    legacySample.deviceNumber = readUint16(payload.data() + deviceOffset);
    legacySample.sensorKindType = FleetDefinitions::toSensorKindType(payload.at(kindOffset));
    legacySample.scaledValue = static_cast<int32_t>(readUint32(payload.data() + valueOffset));

    // sample read successfully
    return true;
}

LegacyFrameDecoder::LegacyFrameDecoder(const size_t maximumBufferSize)
    : maximumBufferSize(maximumBufferSize)
    , buffer()
    , skippedByteCount(0)
    , crcErrorCount(0)
    , frameCount(0)
{}

bool LegacyFrameDecoder::feed(const uint8_t *data, const size_t size)
{
    // bytes must exist
    if (data == nullptr) {
        return false;
    }

    // buffer must take every byte of the read, more bytes than a buffer holds come only from an abusive peer
    if (size > this->maximumBufferSize - std::min(this->buffer.size(), this->maximumBufferSize)) {
        return false;
    }

    // keep the bytes behind the waiting ones
    this->buffer.insert(this->buffer.end(), data, data + size);
    return true;
}

Definitions::MessageStatusType LegacyFrameDecoder::next(LegacyFrame &legacyFrame)
{
    // search the buffered bytes for the next frame
    static constexpr size_t syncSize = 2;
    while (true) {
        // bytes before the first sync byte are skipped
        const std::vector<uint8_t>::const_iterator syncByte
            = std::find(this->buffer.cbegin(),
                        this->buffer.cend(),
                        FleetDefinitions::LEGACY_SYNC_BYTE_1);
        this->skipBytes(static_cast<size_t>(syncByte - this->buffer.cbegin()));

        // candidate must hold both sync bytes, a first sync byte alone is skipped
        if (this->buffer.size() < syncSize) {
            return Definitions::MessageStatusType::TRUNCATED;
        }
        if (this->buffer.at(1) != FleetDefinitions::LEGACY_SYNC_BYTE_2) {
            this->skipBytes(1);
            continue;
        }

        // header must be buffered
        if (this->buffer.size() < FleetDefinitions::LEGACY_HEADER_SIZE) {
            return Definitions::MessageStatusType::TRUNCATED;
        }

        // payload length, the last byte of the header, must fit the limit before its bytes are waited for
        const size_t payloadSize = this->buffer.at(FleetDefinitions::LEGACY_HEADER_SIZE - 1);
        if (payloadSize > FleetSettings::MAXIMUM_LEGACY_PAYLOAD_SIZE) {
            this->skipBytes(1);
            return Definitions::MessageStatusType::TOO_LARGE;
        }

        // whole frame must be buffered
        const size_t crcOffset = FleetDefinitions::LEGACY_HEADER_SIZE + payloadSize;
        if (this->buffer.size() < crcOffset + FleetDefinitions::LEGACY_CRC_SIZE) {
            return Definitions::MessageStatusType::TRUNCATED;
        }

        // CRC32 must match, a mismatch skips one byte only because the next frame may start inside the candidate
        const uint32_t crc = CRC32::getCRC32(this->buffer.data() + syncSize, crcOffset - syncSize);
        if (crc != readUint32(this->buffer.data() + crcOffset)) {
            ++this->crcErrorCount;
            this->skipBytes(1);
            continue;
        }

        // read the frame and consume its bytes
        readFrame(this->buffer.data(), payloadSize, legacyFrame);
        this->buffer.erase(this->buffer.begin(),
                           this->buffer.begin()
                               + static_cast<std::ptrdiff_t>(crcOffset
                                                             + FleetDefinitions::LEGACY_CRC_SIZE));
        ++this->frameCount;
        return Definitions::MessageStatusType::DECODED;
    }
}

uint64_t LegacyFrameDecoder::getSkippedByteCount() const
{
    // expose the number of skipped bytes
    return this->skippedByteCount;
}

uint64_t LegacyFrameDecoder::getCrcErrorCount() const
{
    // expose the number of CRC32 errors
    return this->crcErrorCount;
}

uint64_t LegacyFrameDecoder::getFrameCount() const
{
    // expose the number of decoded frames
    return this->frameCount;
}

size_t LegacyFrameDecoder::getBufferedSize() const
{
    // expose the number of waiting bytes
    return this->buffer.size();
}

void LegacyFrameDecoder::skipBytes(const size_t count)
{
    // drop the bytes from the start of the buffer and count them
    const size_t skippedCount = std::min(count, this->buffer.size());
    this->buffer.erase(this->buffer.begin(),
                       this->buffer.begin() + static_cast<std::ptrdiff_t>(skippedCount));
    this->skippedByteCount += skippedCount;
}

} // namespace netcom::LegacyFrameDecoder
