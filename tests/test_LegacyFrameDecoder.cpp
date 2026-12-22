#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../apps/fleet/include/LegacyFrameDecoder.h"
#include "../core/include/Definitions.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestLegacyFrameDecoder
{
public:
    /*
     * Legacy frame decoder test fixture.
     */
    TestLegacyFrameDecoder()
        : legacyFrameDecoder(FleetSettings::MAXIMUM_LEGACY_BUFFER_SIZE)
    {}
    ~TestLegacyFrameDecoder() = default;

    // delete copy and move operators
    TestLegacyFrameDecoder(const TestLegacyFrameDecoder &other) = delete;
    TestLegacyFrameDecoder &operator=(const TestLegacyFrameDecoder &other) = delete;
    TestLegacyFrameDecoder(TestLegacyFrameDecoder &&other) noexcept = delete;
    TestLegacyFrameDecoder &operator=(TestLegacyFrameDecoder &&other) noexcept = delete;

    /*
     * Get a sample frame of a device with a counter.
     */
    [[nodiscard]] static LegacyFrameDecoder::LegacyFrame getSampleFrame(
        const uint16_t deviceNumber, const uint16_t messageCounter)
    {
        // a temperature of 21.5 degrees of a device of site 1
        static constexpr int32_t scaledValue = 2150;
        LegacyFrameDecoder::LegacySample legacySample;
        legacySample.siteNumber = 1;
        legacySample.deviceNumber = deviceNumber;
        legacySample.sensorKindType = FleetDefinitions::SensorKindType::TEMPERATURE;
        legacySample.scaledValue = scaledValue;
        LegacyFrameDecoder::LegacyFrame legacyFrame;
        legacyFrame.messageCounter = messageCounter;
        legacyFrame.messageType = FleetDefinitions::LEGACY_SAMPLE_MESSAGE_TYPE;
        legacyFrame.payload = LegacyFrameDecoder::getLegacySamplePayload(legacySample);
        return legacyFrame;
    }

    /*
     * Feed bytes to the decoder of the test.
     */
    [[nodiscard]] bool feed(const std::vector<uint8_t> &bytes)
    {
        // hand the bytes over
        return this->legacyFrameDecoder.feed(bytes.data(), bytes.size());
    }

protected:
    LegacyFrameDecoder::LegacyFrameDecoder legacyFrameDecoder; // decoder under test
};

TEST_CASE_METHOD(TestLegacyFrameDecoder,
                 "A frame survives the round trip with sync bytes, little-endian fields and CRC32",
                 "[LegacyFrameDecoder][testRoundTrip]")
{
    // the bytes start with the sync bytes and keep the numbers little-endian
    LegacyFrameDecoder::LegacyFrame legacyFrame = getSampleFrame(42, 0x1234);
    legacyFrame.flags = 0x5A;
    const std::vector<uint8_t> bytes = LegacyFrameDecoder::getLegacyFrameBytes(legacyFrame);
    REQUIRE(bytes.size()
            == FleetDefinitions::LEGACY_HEADER_SIZE + FleetDefinitions::LEGACY_SAMPLE_PAYLOAD_SIZE
                   + FleetDefinitions::LEGACY_CRC_SIZE);
    REQUIRE(bytes.at(0) == FleetDefinitions::LEGACY_SYNC_BYTE_1);
    REQUIRE(bytes.at(1) == FleetDefinitions::LEGACY_SYNC_BYTE_2);
    REQUIRE(bytes.at(2) == FleetDefinitions::LEGACY_VERSION);
    REQUIRE(bytes.at(3) == 0x5A);
    REQUIRE(bytes.at(4) == 0x34);
    REQUIRE(bytes.at(5) == 0x12);
    REQUIRE(bytes.at(6) == 0x10);
    REQUIRE(bytes.at(7) == 0x00);
    REQUIRE(bytes.at(8) == FleetDefinitions::LEGACY_SAMPLE_PAYLOAD_SIZE);

    // the decoder gives the same frame back and keeps no byte
    REQUIRE(feed(bytes));
    LegacyFrameDecoder::LegacyFrame decodedFrame;
    REQUIRE(legacyFrameDecoder.next(decodedFrame) == Definitions::MessageStatusType::DECODED);
    REQUIRE(decodedFrame.version == FleetDefinitions::LEGACY_VERSION);
    REQUIRE(decodedFrame.flags == 0x5A);
    REQUIRE(decodedFrame.messageCounter == 0x1234);
    REQUIRE(decodedFrame.messageType == FleetDefinitions::LEGACY_SAMPLE_MESSAGE_TYPE);
    REQUIRE(decodedFrame.payload == legacyFrame.payload);
    REQUIRE(legacyFrameDecoder.next(decodedFrame) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(legacyFrameDecoder.getFrameCount() == static_cast<uint64_t>(1));
    REQUIRE(legacyFrameDecoder.getBufferedSize() == static_cast<size_t>(0));
    REQUIRE(legacyFrameDecoder.getSkippedByteCount() == static_cast<uint64_t>(0));
    REQUIRE(legacyFrameDecoder.getCrcErrorCount() == static_cast<uint64_t>(0));

    // an empty payload is a frame too
    LegacyFrameDecoder::LegacyFrame emptyFrame;
    REQUIRE(feed(LegacyFrameDecoder::getLegacyFrameBytes(emptyFrame)));
    REQUIRE(legacyFrameDecoder.next(decodedFrame) == Definitions::MessageStatusType::DECODED);
    REQUIRE(decodedFrame.payload.empty());

    // a payload that its length byte can not hold gives no bytes
    static constexpr size_t unwritablePayloadSize = 256;
    emptyFrame.payload.assign(unwritablePayloadSize, 0);
    REQUIRE(LegacyFrameDecoder::getLegacyFrameBytes(emptyFrame).empty());
}

TEST_CASE_METHOD(TestLegacyFrameDecoder,
                 "One frame split over two reads and two frames in one read are both reassembled",
                 "[LegacyFrameDecoder][testSplitAndMerged]")
{
    // the first part of a frame waits for its rest
    const std::vector<uint8_t> firstBytes = LegacyFrameDecoder::getLegacyFrameBytes(
        getSampleFrame(1, 1));
    static constexpr size_t splitSize = 5;
    REQUIRE(feed(std::vector<uint8_t>(firstBytes.cbegin(), firstBytes.cbegin() + splitSize)));
    LegacyFrameDecoder::LegacyFrame decodedFrame;
    REQUIRE(legacyFrameDecoder.next(decodedFrame) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(legacyFrameDecoder.getBufferedSize() == splitSize);

    // the second read brings the rest of the first frame, the second frame and a part of the third
    const std::vector<uint8_t> secondBytes = LegacyFrameDecoder::getLegacyFrameBytes(
        getSampleFrame(1, 2));
    const std::vector<uint8_t> thirdBytes = LegacyFrameDecoder::getLegacyFrameBytes(
        getSampleFrame(1, 3));
    std::vector<uint8_t> mergedBytes(firstBytes.cbegin() + splitSize, firstBytes.cend());
    mergedBytes.insert(mergedBytes.end(), secondBytes.cbegin(), secondBytes.cend());
    mergedBytes.insert(mergedBytes.end(), thirdBytes.cbegin(), thirdBytes.cbegin() + 1);
    REQUIRE(feed(mergedBytes));
    REQUIRE(legacyFrameDecoder.next(decodedFrame) == Definitions::MessageStatusType::DECODED);
    REQUIRE(decodedFrame.messageCounter == 1);
    REQUIRE(legacyFrameDecoder.next(decodedFrame) == Definitions::MessageStatusType::DECODED);
    REQUIRE(decodedFrame.messageCounter == 2);
    REQUIRE(legacyFrameDecoder.next(decodedFrame) == Definitions::MessageStatusType::TRUNCATED);

    // the third frame ends with the next read
    REQUIRE(feed(std::vector<uint8_t>(thirdBytes.cbegin() + 1, thirdBytes.cend())));
    REQUIRE(legacyFrameDecoder.next(decodedFrame) == Definitions::MessageStatusType::DECODED);
    REQUIRE(decodedFrame.messageCounter == 3);
    REQUIRE(legacyFrameDecoder.getFrameCount() == static_cast<uint64_t>(3));
    REQUIRE(legacyFrameDecoder.getSkippedByteCount() == static_cast<uint64_t>(0));
    REQUIRE(legacyFrameDecoder.getBufferedSize() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestLegacyFrameDecoder,
                 "Bytes before the sync bytes are skipped and counted",
                 "[LegacyFrameDecoder][testGarbage]")
{
    // garbage with a lone first sync byte and a first sync byte before the real pair
    const std::vector<uint8_t> frameBytes = LegacyFrameDecoder::getLegacyFrameBytes(
        getSampleFrame(7, 9));
    std::vector<uint8_t> bytes = {0x00,
                                  0xFF,
                                  FleetDefinitions::LEGACY_SYNC_BYTE_1,
                                  0x11,
                                  0x22,
                                  FleetDefinitions::LEGACY_SYNC_BYTE_1};
    const size_t garbageSize = bytes.size();
    bytes.insert(bytes.end(), frameBytes.cbegin(), frameBytes.cend());
    REQUIRE(feed(bytes));

    // the frame behind the garbage decodes and every garbage byte is counted
    LegacyFrameDecoder::LegacyFrame decodedFrame;
    REQUIRE(legacyFrameDecoder.next(decodedFrame) == Definitions::MessageStatusType::DECODED);
    REQUIRE(decodedFrame.messageCounter == 9);
    REQUIRE(legacyFrameDecoder.getSkippedByteCount() == garbageSize);
    REQUIRE(legacyFrameDecoder.getCrcErrorCount() == static_cast<uint64_t>(0));

    // garbage alone leaves nothing in the buffer but a first sync byte that may start a frame
    REQUIRE(feed({0x01, 0x02, 0x03, FleetDefinitions::LEGACY_SYNC_BYTE_1}));
    REQUIRE(legacyFrameDecoder.next(decodedFrame) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(legacyFrameDecoder.getBufferedSize() == static_cast<size_t>(1));
    REQUIRE(legacyFrameDecoder.getSkippedByteCount() == garbageSize + 3);
}

TEST_CASE_METHOD(TestLegacyFrameDecoder,
                 "A frame that fails its CRC32 is skipped and the next frame is found",
                 "[LegacyFrameDecoder][testCrcError]")
{
    // a flipped payload bit breaks the first frame, the second one is whole
    std::vector<uint8_t> bytes = LegacyFrameDecoder::getLegacyFrameBytes(getSampleFrame(3, 1));
    const size_t brokenSize = bytes.size();
    bytes.at(FleetDefinitions::LEGACY_HEADER_SIZE) ^= 0x01;
    const std::vector<uint8_t> goodBytes = LegacyFrameDecoder::getLegacyFrameBytes(
        getSampleFrame(3, 2));
    bytes.insert(bytes.end(), goodBytes.cbegin(), goodBytes.cend());
    REQUIRE(feed(bytes));

    // the good frame decodes, the broken one is counted once and its bytes are skipped
    LegacyFrameDecoder::LegacyFrame decodedFrame;
    REQUIRE(legacyFrameDecoder.next(decodedFrame) == Definitions::MessageStatusType::DECODED);
    REQUIRE(decodedFrame.messageCounter == 2);
    REQUIRE(legacyFrameDecoder.getCrcErrorCount() == static_cast<uint64_t>(1));
    REQUIRE(legacyFrameDecoder.getSkippedByteCount() == brokenSize);
    REQUIRE(legacyFrameDecoder.getFrameCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestLegacyFrameDecoder,
                 "A payload length above the maximum is TOO_LARGE",
                 "[LegacyFrameDecoder][testTooLarge]")
{
    // a frame with one payload byte more than the maximum
    LegacyFrameDecoder::LegacyFrame largeFrame;
    largeFrame.payload.assign(FleetSettings::MAXIMUM_LEGACY_PAYLOAD_SIZE + 1, 0x42);
    REQUIRE(feed(LegacyFrameDecoder::getLegacyFrameBytes(largeFrame)));

    // its header is enough to refuse it, before its payload is waited for
    LegacyFrameDecoder::LegacyFrame decodedFrame;
    REQUIRE(legacyFrameDecoder.next(decodedFrame) == Definitions::MessageStatusType::TOO_LARGE);
    REQUIRE(legacyFrameDecoder.getFrameCount() == static_cast<uint64_t>(0));

    // a frame of the maximum payload still passes
    LegacyFrameDecoder::LegacyFrameDecoder freshDecoder(FleetSettings::MAXIMUM_LEGACY_BUFFER_SIZE);
    largeFrame.payload.pop_back();
    const std::vector<uint8_t> bytes = LegacyFrameDecoder::getLegacyFrameBytes(largeFrame);
    REQUIRE(freshDecoder.feed(bytes.data(), bytes.size()));
    REQUIRE(freshDecoder.next(decodedFrame) == Definitions::MessageStatusType::DECODED);
    REQUIRE(decodedFrame.payload.size() == FleetSettings::MAXIMUM_LEGACY_PAYLOAD_SIZE);
}

TEST_CASE_METHOD(TestLegacyFrameDecoder,
                 "Bytes beyond the maximum buffer size are refused",
                 "[LegacyFrameDecoder][testBufferLimit]")
{
    // a decoder of a small buffer takes bytes up to its maximum
    static constexpr size_t maximumBufferSize = 32;
    LegacyFrameDecoder::LegacyFrameDecoder smallDecoder(maximumBufferSize);
    const std::vector<uint8_t> halfBytes(maximumBufferSize / 2,
                                         FleetDefinitions::LEGACY_SYNC_BYTE_1);
    REQUIRE(smallDecoder.feed(halfBytes.data(), halfBytes.size()));
    REQUIRE(smallDecoder.feed(halfBytes.data(), halfBytes.size()));
    REQUIRE(smallDecoder.getBufferedSize() == maximumBufferSize);

    // one byte more is refused whole and nothing is added
    const uint8_t extraByte = FleetDefinitions::LEGACY_SYNC_BYTE_1;
    REQUIRE_FALSE(smallDecoder.feed(&extraByte, 1));
    REQUIRE(smallDecoder.getBufferedSize() == maximumBufferSize);
    REQUIRE_FALSE(smallDecoder.feed(nullptr, 0));

    // a read larger than the whole buffer is refused at once
    LegacyFrameDecoder::LegacyFrameDecoder emptyDecoder(maximumBufferSize);
    const std::vector<uint8_t> largeBytes(maximumBufferSize + 1, 0x00);
    REQUIRE_FALSE(emptyDecoder.feed(largeBytes.data(), largeBytes.size()));
    REQUIRE(emptyDecoder.getBufferedSize() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestLegacyFrameDecoder,
                 "A legacy sample survives the round trip, a payload of another size is refused",
                 "[LegacyFrameDecoder][testLegacySample]")
{
    // every field comes back, a negative value too
    LegacyFrameDecoder::LegacySample legacySample;
    legacySample.siteNumber = 12;
    legacySample.deviceNumber = 9999;
    legacySample.sensorKindType = FleetDefinitions::SensorKindType::TEMPERATURE;
    legacySample.scaledValue = -4025;
    const std::vector<uint8_t> payload = LegacyFrameDecoder::getLegacySamplePayload(legacySample);
    REQUIRE(payload.size() == FleetDefinitions::LEGACY_SAMPLE_PAYLOAD_SIZE);
    REQUIRE(payload.at(0) == 12);
    REQUIRE(payload.at(1) == 0x0F);
    REQUIRE(payload.at(2) == 0x27);
    LegacyFrameDecoder::LegacySample readSample;
    REQUIRE(LegacyFrameDecoder::readLegacySample(payload, readSample));
    REQUIRE(readSample.siteNumber == 12);
    REQUIRE(readSample.deviceNumber == 9999);
    REQUIRE(readSample.sensorKindType == FleetDefinitions::SensorKindType::TEMPERATURE);
    REQUIRE(readSample.scaledValue == -4025);

    // an unknown sensor kind reads as UNKNOWN, the gateway refuses it
    std::vector<uint8_t> unknownPayload = payload;
    unknownPayload.at(3) = 0xEE;
    REQUIRE(LegacyFrameDecoder::readLegacySample(unknownPayload, readSample));
    REQUIRE(readSample.sensorKindType == FleetDefinitions::SensorKindType::UNKNOWN);

    // a payload of another size is no sample
    std::vector<uint8_t> shortPayload = payload;
    shortPayload.pop_back();
    REQUIRE_FALSE(LegacyFrameDecoder::readLegacySample(shortPayload, readSample));
    std::vector<uint8_t> longPayload = payload;
    longPayload.push_back(0);
    REQUIRE_FALSE(LegacyFrameDecoder::readLegacySample(longPayload, readSample));
}
