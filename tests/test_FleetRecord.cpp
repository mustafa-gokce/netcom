#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>
#include <msgpack.h>

#include "../apps/fleet/c/FleetRecord.h"
#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../core/include/Definitions.h"
#include "../message/include/Envelope.h"
#include "../tests/TestSupport.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestFleetRecord
{
public:
    /*
     * Fleet record test fixture: the encoder in C against the messages of the C++ fleet and their golden files.
     * The buffers are those of a device, fixed in size and owned by the test.
     */
    TestFleetRecord()
        : bodyStorage()
        , envelopeStorage()
        , bodyBuffer()
        , envelopeBuffer()
    {
        // the buffers point at the storage of the fixture
        fleetInitBuffer(&this->bodyBuffer, this->bodyStorage.data(), this->bodyStorage.size());
        fleetInitBuffer(&this->envelopeBuffer,
                        this->envelopeStorage.data(),
                        this->envelopeStorage.size());
    }

    ~TestFleetRecord() = default;

    /*
     * Get the bytes that a buffer holds.
     */
    [[nodiscard]] static std::vector<uint8_t> getBytes(const FleetBuffer &buffer)
    {
        // the written part of the storage
        return std::vector<uint8_t>(buffer.data, buffer.data + buffer.size);
    }

    /*
     * Get the result code of msgpack_unpack_next of the C library and the offset that it reached.
     */
    [[nodiscard]] static msgpack_unpack_return unpackNext(const std::vector<uint8_t> &bytes,
                                                          size_t &offset)
    {
        // one object into a zone that the call owns
        msgpack_unpacked unpacked;
        msgpack_unpacked_init(&unpacked);
        offset = 0;
        const msgpack_unpack_return result = msgpack_unpack_next(&unpacked,
                                                                 reinterpret_cast<const char *>(
                                                                     bytes.data()),
                                                                 bytes.size(),
                                                                 &offset);
        msgpack_unpacked_destroy(&unpacked);
        return result;
    }

    // delete copy and move operators
    TestFleetRecord(const TestFleetRecord &other) = delete;
    TestFleetRecord &operator=(const TestFleetRecord &other) = delete;
    TestFleetRecord(TestFleetRecord &&other) noexcept = delete;
    TestFleetRecord &operator=(TestFleetRecord &&other) noexcept = delete;

protected:
    static constexpr size_t BodyCapacity = 64;      // bytes of the body storage of a device
    static constexpr size_t EnvelopeCapacity = 128; // bytes of the envelope storage of a device
    static constexpr int64_t SampleTime = 1700000000123; // wall time of the golden samples

    std::array<uint8_t, BodyCapacity> bodyStorage;         // storage of the body
    std::array<uint8_t, EnvelopeCapacity> envelopeStorage; // storage of the envelope
    FleetBuffer bodyBuffer;                                // fixed buffer of the body
    FleetBuffer envelopeBuffer;                            // fixed buffer of the envelope
};

TEST_CASE_METHOD(TestFleetRecord,
                 "The sensor table in C equals the one of the C++ fleet",
                 "[FleetRecord][testSensorTable]")
{
    // every known kind has the name, the scale and the number type of FleetDefinitions
    for (uint8_t sensorKind = 1; sensorKind <= FleetDefinitions::MAXIMUM_SENSOR_KIND; ++sensorKind) {
        const struct FleetSensor *sensor = fleetGetSensor(sensorKind);
        REQUIRE_FALSE(sensor == nullptr);
        const FleetDefinitions::SensorProperties sensorProperties
            = FleetDefinitions::getSensorProperties(FleetDefinitions::toSensorKindType(sensorKind));
        REQUIRE(sensor->sensorKind == sensorKind);
        REQUIRE(std::string(sensor->name) == sensorProperties.name);
        REQUIRE(sensor->scale == Catch::Approx(sensorProperties.scale));
        REQUIRE(static_cast<uint8_t>(sensor->numberType)
                == static_cast<uint8_t>(sensorProperties.numberType));
    }

    // the kinds around the table are unknown
    REQUIRE(fleetGetSensor(0) == nullptr);
    REQUIRE(fleetGetSensor(FleetDefinitions::MAXIMUM_SENSOR_KIND + 1) == nullptr);
}

TEST_CASE_METHOD(TestFleetRecord,
                 "A sample packed in C equals the golden file of the C++ sample byte for byte",
                 "[FleetRecord][testGoldenSamples]")
{
    // an integer sensor and a float sensor of tools/msgpack_reference.py --fleet
    REQUIRE(fleetWriteSample(&bodyBuffer, 1, SampleTime, 21.5, 0) == 0);
    REQUIRE(TestSupport::getHexText(getBytes(bodyBuffer))
            == TestSupport::getHexText(TestSupport::readTestDataFile("fleet/sample-int.msgpack")));
    fleetClearBuffer(&bodyBuffer);
    REQUIRE(fleetWriteSample(&bodyBuffer, 3, SampleTime, 1013.25, 0) == 0);
    REQUIRE(
        TestSupport::getHexText(getBytes(bodyBuffer))
        == TestSupport::getHexText(TestSupport::readTestDataFile("fleet/sample-float.msgpack")));

    // every kind with a time before 1970 and quality flags, against the C++ encoder
    for (uint8_t sensorKind = 1; sensorKind <= FleetDefinitions::MAXIMUM_SENSOR_KIND; ++sensorKind) {
        FleetMessages::SampleValue sampleValue;
        sampleValue.sensorKindType = FleetDefinitions::toSensorKindType(sensorKind);
        sampleValue.sampleTime = -1500ms;
        sampleValue.value = 12.5;
        sampleValue.qualityFlags = 3;
        fleetClearBuffer(&bodyBuffer);
        REQUIRE(fleetWriteSample(&bodyBuffer, sensorKind, -1500, 12.5, 3) == 0);
        REQUIRE(TestSupport::getHexText(getBytes(bodyBuffer))
                == TestSupport::getHexText(FleetMessages::Sample(sampleValue).getBytes()));
    }
}

TEST_CASE_METHOD(TestFleetRecord,
                 "An envelope packed in C equals the C++ envelope of the same sample",
                 "[FleetRecord][testEnvelope]")
{
    // the sample in its envelope with the topic sequence and the sent time
    REQUIRE(fleetWriteSample(&bodyBuffer, 2, SampleTime, 45.25, 1) == 0);
    REQUIRE(fleetWriteEnvelope(&envelopeBuffer,
                               FLEET_RECORD_SAMPLE_MESSAGE_TYPE,
                               7,
                               SampleTime,
                               bodyBuffer.data,
                               bodyBuffer.size)
            == 0);
    const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                          FleetDefinitions::FleetMessageType::SAMPLE),
                                      7,
                                      std::chrono::milliseconds(SampleTime),
                                      getBytes(bodyBuffer));
    REQUIRE(envelope.getValid());
    REQUIRE(TestSupport::getHexText(getBytes(envelopeBuffer))
            == TestSupport::getHexText(envelope.getBytes()));
    REQUIRE(FLEET_RECORD_PROTOCOL_VERSION == Definitions::PROTOCOL_VERSION);

    // the C++ fleet decodes what the C device sent
    const Envelope::Envelope readEnvelope(envelopeBuffer.data, envelopeBuffer.size);
    REQUIRE(readEnvelope.getValid());
    const FleetMessages::Sample sample(readEnvelope.getBody().data(), readEnvelope.getBody().size());
    REQUIRE(sample.getValid());
    REQUIRE(sample.getSampleValue().sensorKindType == FleetDefinitions::SensorKindType::HUMIDITY);
    REQUIRE(sample.getSampleValue().value == Catch::Approx(45.25));
    REQUIRE(sample.getSampleValue().qualityFlags == 1);
}

TEST_CASE_METHOD(TestFleetRecord,
                 "The C library packs the bytes of the golden map and the 32-bit timestamp",
                 "[FleetRecord][testCLibraryBytes]")
{
    // {"a": 1, "b": [1, 2.5, nil]} into a buffer of the C library
    msgpack_sbuffer buffer;
    msgpack_sbuffer_init(&buffer);
    msgpack_packer packer;
    msgpack_packer_init(&packer, &buffer, msgpack_sbuffer_write);
    REQUIRE(msgpack_pack_map(&packer, 2) == 0);
    REQUIRE(msgpack_pack_str_with_body(&packer, "a", 1) == 0);
    REQUIRE(msgpack_pack_int(&packer, 1) == 0);
    REQUIRE(msgpack_pack_str_with_body(&packer, "b", 1) == 0);
    REQUIRE(msgpack_pack_array(&packer, 3) == 0);
    REQUIRE(msgpack_pack_int(&packer, 1) == 0);
    REQUIRE(msgpack_pack_double(&packer, 2.5) == 0);
    REQUIRE(msgpack_pack_nil(&packer) == 0);
    const std::vector<uint8_t> mapBytes(buffer.data, buffer.data + buffer.size);
    REQUIRE(TestSupport::getHexText(mapBytes)
            == TestSupport::getHexText(TestSupport::readTestDataFile("format/map_mixed.msgpack")));

    // 1577836800 s without nanoseconds takes the 32-bit form and reads back
    msgpack_sbuffer_clear(&buffer);
    msgpack_timestamp timestamp;
    timestamp.tv_sec = 1577836800;
    timestamp.tv_nsec = 0;
    REQUIRE(msgpack_pack_timestamp(&packer, &timestamp) == 0);
    const std::vector<uint8_t> timestampBytes(buffer.data, buffer.data + buffer.size);
    REQUIRE(TestSupport::getHexText(timestampBytes) == "D6 FF 5E 0B E1 00");
    msgpack_unpacked unpacked;
    msgpack_unpacked_init(&unpacked);
    REQUIRE(msgpack_unpack_next(&unpacked, buffer.data, buffer.size, nullptr)
            == MSGPACK_UNPACK_SUCCESS);
    msgpack_timestamp readTimestamp = {0, 0};
    REQUIRE(msgpack_object_to_timestamp(&unpacked.data, &readTimestamp));
    REQUIRE(readTimestamp.tv_sec == 1577836800);
    REQUIRE(readTimestamp.tv_nsec == static_cast<uint32_t>(0));
    msgpack_unpacked_destroy(&unpacked);
    msgpack_sbuffer_destroy(&buffer);
}

TEST_CASE_METHOD(TestFleetRecord,
                 "The fixed buffer refuses what does not fit and the encoder refuses wrong samples",
                 "[FleetRecord][testRefusals]")
{
    // a body of a few bytes is too small for a sample and stays spoiled until it is cleared
    std::array<uint8_t, 4> tinyStorage = {};
    FleetBuffer tinyBuffer;
    fleetInitBuffer(&tinyBuffer, tinyStorage.data(), tinyStorage.size());
    REQUIRE(fleetWriteSample(&tinyBuffer, 1, SampleTime, 21.5, 0) == -1);
    REQUIRE_FALSE(tinyBuffer.overflowed == 0);
    REQUIRE(tinyBuffer.size <= tinyStorage.size());
    fleetClearBuffer(&tinyBuffer);
    REQUIRE(tinyBuffer.overflowed == 0);
    REQUIRE(tinyBuffer.size == static_cast<size_t>(0));

    // an envelope whose body does not fit
    const std::vector<uint8_t> largeBody(EnvelopeCapacity, 0xC0);
    REQUIRE(fleetWriteEnvelope(&envelopeBuffer, 1, 1, SampleTime, largeBody.data(), largeBody.size())
            == -1);

    // an unknown kind, a value outside the 16 bits of its scale and a value that is not finite
    REQUIRE(fleetWriteSample(&bodyBuffer, 0, SampleTime, 1.0, 0) == -1);
    REQUIRE(fleetWriteSample(&bodyBuffer, 1, SampleTime, 400.0, 0) == -1);
    REQUIRE(fleetWriteSample(&bodyBuffer, 1, SampleTime, std::numeric_limits<double>::infinity(), 0)
            == -1);

    // a float sensor has no scale to exceed, its value must be finite too as in the C++ encoder
    static const std::vector<uint8_t> floatKinds = {3, 5, 6};
    std::for_each(floatKinds.cbegin(), floatKinds.cend(), [this](const uint8_t sensorKind) {
        REQUIRE(fleetWriteSample(&bodyBuffer,
                                 sensorKind,
                                 SampleTime,
                                 std::numeric_limits<double>::infinity(),
                                 0)
                == -1);
        REQUIRE(fleetWriteSample(&bodyBuffer,
                                 sensorKind,
                                 SampleTime,
                                 std::numeric_limits<double>::quiet_NaN(),
                                 0)
                == -1);
    });
    REQUIRE(bodyBuffer.size == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestFleetRecord,
                 "The C unpacker answers with return codes where the C++ one throws",
                 "[FleetRecord][testReturnCodes]")
{
    // a reserved byte is a parse error, the C++ unpacker throws msgpack::parse_error ([testExceptionTypes])
    size_t offset = 0;
    REQUIRE(unpackNext({0xC1}, offset) == MSGPACK_UNPACK_PARSE_ERROR);

    // an array that misses an element reads every byte and asks for more, C++ throws msgpack::insufficient_bytes
    const std::vector<uint8_t> shortArray = {0x92, 0x01};
    REQUIRE(unpackNext(shortArray, offset) == MSGPACK_UNPACK_CONTINUE);
    REQUIRE(offset == shortArray.size());

    // two objects give SUCCESS after the first one, the caller loops for the next
    REQUIRE(unpackNext({0x01, 0x02}, offset) == MSGPACK_UNPACK_SUCCESS);
    REQUIRE(offset == static_cast<size_t>(1));

    // without limits four billion elements are asked for at once, C++ throws std::bad_alloc, a sanitizer stops
    if (!TestSupport::isSanitizerOn()) {
        REQUIRE(unpackNext({0xDD, 0xFF, 0xFF, 0xFF, 0xFF}, offset) == MSGPACK_UNPACK_NOMEM_ERROR);
    }
}
