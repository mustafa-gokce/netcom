#ifndef NETCOM_LEGACY_FRAME_DECODER_H
#define NETCOM_LEGACY_FRAME_DECODER_H

#include <cstddef>
#include <cstdint>
#include <vector>

#include "../../../core/include/Definitions.h"
#include "../include/FleetDefinitions.h"

namespace netcom::LegacyFrameDecoder {

/*
 * Frame of a legacy device in the shape of the serial frames of course 1:
 * A5 C3 | version | flags | counter (2) | type (2) | payload length (1) | payload | CRC32 (4).
 * Every field of two or four bytes is little-endian.
 * The CRC32 covers the bytes from the version to the end of the payload.
 */
struct LegacyFrame
{
    uint8_t version = FleetDefinitions::LEGACY_VERSION; // version of the frame
    uint8_t flags = 0;                                  // flags of the frame
    uint16_t messageCounter = 0;                        // counter of the device, one more per frame
    uint16_t messageType = 0;                           // type of the payload
    std::vector<uint8_t> payload;                       // payload of the frame
};

/*
 * Sample of the payload of a legacy sample frame: site (1), device (2), sensor kind (1), value in hundredths (4).
 */
struct LegacySample
{
    uint8_t siteNumber = 0;    // number of the site of the device
    uint16_t deviceNumber = 0; // number of the device in its site
    FleetDefinitions::SensorKindType sensorKindType
        = FleetDefinitions::SensorKindType::UNKNOWN; // kind of the sensor
    int32_t scaledValue = 0;                         // value times the legacy value scale
};

/*
 * Get the bytes of a frame with its sync bytes and its CRC32, empty for a payload that its length byte can not hold.
 * A payload above the maximum legacy payload size is built, so a test can show that the decoder refuses it.
 */
[[nodiscard]] std::vector<uint8_t> getLegacyFrameBytes(const LegacyFrame &legacyFrame);

/*
 * Get the payload of a legacy sample.
 */
[[nodiscard]] std::vector<uint8_t> getLegacySamplePayload(const LegacySample &legacySample);

/*
 * Read a legacy sample from the payload of a sample frame, false for a payload of another size.
 */
[[nodiscard]] bool readLegacySample(const std::vector<uint8_t> &payload, LegacySample &legacySample);

class LegacyFrameDecoder final
{
public:
    /*
     * Reassembly of legacy frames from the bytes of a TCP stream.
     * A stream may split a frame over several reads or bring several frames in one read.
     * Bytes before the sync bytes and frames that fail their CRC32 are skipped up to the next sync bytes and counted.
     * A payload length above the maximum legacy payload size is TOO_LARGE.
     * A buffer that would pass its maximum size is TOO_LARGE too, both mean an abusive peer that the gateway closes.
     */
    explicit LegacyFrameDecoder(size_t maximumBufferSize);
    ~LegacyFrameDecoder() = default;

    // default copy constructor and copy assignment operator
    LegacyFrameDecoder(const LegacyFrameDecoder &) = default;
    LegacyFrameDecoder &operator=(const LegacyFrameDecoder &) = default;

    // default move constructor and move assignment operator
    LegacyFrameDecoder(LegacyFrameDecoder &&) = default;
    LegacyFrameDecoder &operator=(LegacyFrameDecoder &&) = default;

public:
    /*
     * Add the bytes of a read, get false when they would pass the maximum buffer size and were not added.
     */
    [[nodiscard]] bool feed(const uint8_t *data, size_t size);

    /*
     * Get the next frame: DECODED with a frame, TRUNCATED when more bytes are needed.
     * TOO_LARGE means a payload length above the maximum.
     * A frame that fails its CRC32 is skipped and the search goes on.
     */
    [[nodiscard]] Definitions::MessageStatusType next(LegacyFrame &legacyFrame);

    /*
     * Get the number of bytes skipped to find the sync bytes.
     */
    [[nodiscard]] uint64_t getSkippedByteCount() const;

    /*
     * Get the number of frames that failed their CRC32.
     */
    [[nodiscard]] uint64_t getCrcErrorCount() const;

    /*
     * Get the number of frames decoded.
     */
    [[nodiscard]] uint64_t getFrameCount() const;

    /*
     * Get the number of bytes that wait for the rest of their frame.
     */
    [[nodiscard]] size_t getBufferedSize() const;

private:
    /*
     * Drop bytes from the start of the buffer and count them as skipped.
     */
    void skipBytes(size_t count);

private:
    size_t maximumBufferSize;    // most bytes that wait
    std::vector<uint8_t> buffer; // bytes that wait
    uint64_t skippedByteCount;   // bytes skipped
    uint64_t crcErrorCount;      // frames that failed their CRC32
    uint64_t frameCount;         // frames decoded
};

} // namespace netcom::LegacyFrameDecoder

#endif // NETCOM_LEGACY_FRAME_DECODER_H
