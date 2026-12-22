#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/MessageReader.h"
#include "../message/include/MessageWriter.h"
#include "../security/include/Crypto.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestFleetMessages
{
public:
    /*
     * Fleet messages test fixture: samples of every sensor kind and a reader of the golden files.
     * The example values are those of tools/msgpack_reference.py --fleet, so the golden files compare byte by byte.
     */
    TestFleetMessages()
        : sampleValues()
        , goldenSampleValues()
        , deviceName("site1.dev0001")
        , sampleTime(1700000000123ms)
        , image()
    {
        // two rounds of every sensor kind, a quarter of a second apart
        const std::vector<double> firstValues
            = {21.5, 45.25, 1013.25, 12.034, 12345.678, 3.25, 87.5, -67.0};
        const std::vector<double> secondValues
            = {21.55, 45.3, 1013.2, 12.03, 12345.7, 3.4, 87.4, -68.0};
        for (size_t sensorIndex = 0; sensorIndex < firstValues.size(); ++sensorIndex) {
            this->sampleValues.push_back(
                this->getSampleValue(FleetDefinitions::getSensorKindTypeOfIndex(sensorIndex),
                                     0ms,
                                     firstValues.at(sensorIndex),
                                     0));
        }
        for (size_t sensorIndex = 0; sensorIndex < secondValues.size(); ++sensorIndex) {
            this->sampleValues.push_back(
                this->getSampleValue(FleetDefinitions::getSensorKindTypeOfIndex(sensorIndex),
                                     250ms,
                                     secondValues.at(sensorIndex),
                                     1));
        }

        // the batch of the golden files: four sensors in two rounds half a second apart
        this->goldenSampleValues
            = {this->getSampleValue(FleetDefinitions::SensorKindType::TEMPERATURE, 0ms, 21.5, 0),
               this->getSampleValue(FleetDefinitions::SensorKindType::HUMIDITY, 0ms, 45.25, 0),
               this->getSampleValue(FleetDefinitions::SensorKindType::PRESSURE, 0ms, 1013.25, 0),
               this->getSampleValue(FleetDefinitions::SensorKindType::VOLTAGE, 0ms, 12.034, 0),
               this->getSampleValue(FleetDefinitions::SensorKindType::TEMPERATURE, 500ms, 21.55, 0),
               this->getSampleValue(FleetDefinitions::SensorKindType::HUMIDITY, 500ms, 45.3, 1),
               this->getSampleValue(FleetDefinitions::SensorKindType::PRESSURE, 500ms, 1013.2, 0),
               this->getSampleValue(FleetDefinitions::SensorKindType::VOLTAGE, 500ms, 12.03, 2)};

        // image of the golden rollout
        static constexpr size_t imageSize = 100;
        static constexpr size_t byteFactor = 7;
        for (size_t byteIndex = 0; byteIndex < imageSize; ++byteIndex) {
            this->image.push_back(static_cast<uint8_t>((byteIndex * byteFactor) & 0xFF));
        }
    }
    ~TestFleetMessages() = default;

    // delete copy and move operators
    TestFleetMessages(const TestFleetMessages &other) = delete;
    TestFleetMessages &operator=(const TestFleetMessages &other) = delete;
    TestFleetMessages(TestFleetMessages &&other) noexcept = delete;
    TestFleetMessages &operator=(TestFleetMessages &&other) noexcept = delete;

protected:
    /*
     * Get a sample of a sensor kind at an offset from the sample time of the fixture.
     */
    [[nodiscard]] FleetMessages::SampleValue getSampleValue(
        const FleetDefinitions::SensorKindType sensorKindType,
        const std::chrono::milliseconds offset,
        const double value,
        const uint8_t qualityFlags) const
    {
        // fields of the sample
        FleetMessages::SampleValue sampleValue;
        sampleValue.sensorKindType = sensorKindType;
        sampleValue.sampleTime = this->sampleTime + offset;
        sampleValue.value = value;
        sampleValue.qualityFlags = qualityFlags;
        return sampleValue;
    }

    /*
     * Get the registry entry of the golden files.
     */
    [[nodiscard]] FleetMessages::RegistryEntry getRegistryEntry() const
    {
        // fields of the entry
        FleetMessages::RegistryEntry registryEntry;
        registryEntry.deviceName = this->deviceName;
        registryEntry.sequence = 42;
        registryEntry.presenceStateType = FleetDefinitions::PresenceStateType::ONLINE;
        registryEntry.firmwareVersion = "1.0.0";
        registryEntry.sampleRate = 2;
        registryEntry.timeToLive = 10000ms;
        registryEntry.lastSeenTime = this->sampleTime;
        return registryEntry;
    }

    /*
     * Get the samples of a batch ordered by sensor kind, the order in which a column batch gives them back.
     */
    [[nodiscard]] static std::vector<FleetMessages::SampleValue> getColumnOrder(
        const std::vector<FleetMessages::SampleValue> &sampleValues)
    {
        // stable sort by kind keeps the order of the samples of one kind
        std::vector<FleetMessages::SampleValue> orderedSampleValues = sampleValues;
        std::stable_sort(orderedSampleValues.begin(),
                         orderedSampleValues.end(),
                         [](const FleetMessages::SampleValue &sampleValue,
                            const FleetMessages::SampleValue &otherSampleValue) {
                             return FleetDefinitions::fromSensorKindType(sampleValue.sensorKindType)
                                    < FleetDefinitions::fromSensorKindType(
                                        otherSampleValue.sensorKindType);
                         });
        return orderedSampleValues;
    }

    /*
     * Check that decoded samples equal the sent ones within a tolerance of their value.
     */
    static void requireSampleValues(const std::vector<FleetMessages::SampleValue> &readSampleValues,
                                    const std::vector<FleetMessages::SampleValue> &sentSampleValues,
                                    const double relativeTolerance)
    {
        // every field of every sample
        REQUIRE(readSampleValues.size() == sentSampleValues.size());
        for (size_t sampleIndex = 0; sampleIndex < sentSampleValues.size(); ++sampleIndex) {
            const FleetMessages::SampleValue &readSampleValue = readSampleValues.at(sampleIndex);
            const FleetMessages::SampleValue &sentSampleValue = sentSampleValues.at(sampleIndex);
            const double resolution
                = 0.5 / FleetDefinitions::getSensorProperties(sentSampleValue.sensorKindType).scale;
            REQUIRE(readSampleValue.sensorKindType == sentSampleValue.sensorKindType);
            REQUIRE(readSampleValue.sampleTime == sentSampleValue.sampleTime);
            REQUIRE(readSampleValue.qualityFlags == sentSampleValue.qualityFlags);
            REQUIRE(readSampleValue.value
                    == Catch::Approx(sentSampleValue.value)
                           .epsilon(relativeTolerance)
                           .margin(resolution));
        }
    }

    /*
     * Read the bytes of a file, get false when the file can not be opened.
     */
    [[nodiscard]] static bool readFile(const std::string &path, std::vector<uint8_t> &content)
    {
        // file must be opened
        std::ifstream file(path, std::ios::in | std::ios::binary);
        if (!file.is_open()) {
            return false;
        }

        // read all bytes
        content.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        return true;
    }

    /*
     * Read a golden file of tests/test_data/fleet that tools/msgpack_reference.py --fleet wrote.
     * Get empty bytes when the file is in neither place.
     */
    [[nodiscard]] static std::vector<uint8_t> readGoldenFile(const std::string &name)
    {
        // try the copy that CMake put next to the test executable
        std::vector<uint8_t> content;
        if (readFile("tests/test_data/fleet/" + name + ".msgpack", content)) {
            return content;
        }

        // try the source tree next to this file
        const std::string sourcePath = __FILE__;
        const std::string sourceDirectory = sourcePath.substr(0, sourcePath.find_last_of("/\\") + 1);
        if (readFile(sourceDirectory + "test_data/fleet/" + name + ".msgpack", content)) {
            return content;
        }

        // golden file is missing
        return std::vector<uint8_t>();
    }

    /*
     * Get bytes as hex text, so that a failing comparison prints readable bytes.
     */
    [[nodiscard]] static std::string getHex(const std::vector<uint8_t> &bytes)
    {
        // expose the bytes as hex text
        return Utils::getHexText(bytes.data(), bytes.size());
    }

protected:
    std::vector<FleetMessages::SampleValue> sampleValues;       // samples of every sensor kind
    std::vector<FleetMessages::SampleValue> goldenSampleValues; // samples of the golden batches
    std::string deviceName;                                     // device of the batches
    std::chrono::milliseconds sampleTime;                       // wall time of the first samples
    std::vector<uint8_t> image;                                 // image of the golden rollout
};

TEST_CASE_METHOD(TestFleetMessages,
                 "A sample survives the round trip in both value encodings",
                 "[FleetMessages][testSampleRoundTrip]")
{
    // check every sensor kind, integer kinds travel scaled and float kinds as float 64
    for (size_t sampleIndex = 0; sampleIndex < sampleValues.size(); ++sampleIndex) {
        const FleetMessages::SampleValue &sampleValue = sampleValues.at(sampleIndex);
        const FleetMessages::Sample sample(sampleValue);
        REQUIRE(sample.getValid());
        const FleetMessages::Sample readSample(sample.getBytes().data(), sample.getBytes().size());
        REQUIRE(readSample.getValid());
        REQUIRE(getHex(readSample.getBytes()) == getHex(sample.getBytes()));
        requireSampleValues(std::vector<FleetMessages::SampleValue>(1, readSample.getSampleValue()),
                            std::vector<FleetMessages::SampleValue>(1, sampleValue),
                            0.0);
    }

    // check that a float kind keeps its value exactly
    const FleetMessages::Sample pressureSample(sampleValues.at(2));
    const FleetMessages::Sample readPressureSample(pressureSample.getBytes().data(),
                                                   pressureSample.getBytes().size());
    REQUIRE(readPressureSample.getSampleValue().value == Catch::Approx(1013.25).epsilon(0.0));

    // check that an integer kind keeps the value of its resolution
    const FleetMessages::Sample temperatureSample(
        getSampleValue(FleetDefinitions::SensorKindType::TEMPERATURE, 0ms, 21.456, 0));
    const FleetMessages::Sample readTemperatureSample(temperatureSample.getBytes().data(),
                                                      temperatureSample.getBytes().size());
    REQUIRE(readTemperatureSample.getSampleValue().value == Catch::Approx(21.46));

    // check that a value outside its integer type is refused
    const FleetMessages::Sample hotSample(
        getSampleValue(FleetDefinitions::SensorKindType::TEMPERATURE, 0ms, 400.0, 0));
    REQUIRE_FALSE(hotSample.getValid());
    REQUIRE(hotSample.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
}

TEST_CASE_METHOD(TestFleetMessages,
                 "A sample of an unknown sensor kind decodes as UNKNOWN and is never an error",
                 "[FleetMessages][testSampleUnknownKind]")
{
    // write a sample of a kind that a newer version added, once as a float and once as an integer
    static constexpr uint8_t newerSensorKind = FleetDefinitions::MAXIMUM_SENSOR_KIND + 1;
    MessageWriter::MessageWriter floatWriter;
    floatWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::SAMPLE_FIELD_COUNT));
    floatWriter.writeUint(newerSensorKind);
    floatWriter.writeTimestamp(sampleTime);
    floatWriter.writeDouble(1.5);
    floatWriter.writeUint(0);
    MessageWriter::MessageWriter integerWriter;
    integerWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::SAMPLE_FIELD_COUNT));
    integerWriter.writeUint(newerSensorKind);
    integerWriter.writeTimestamp(sampleTime);
    integerWriter.writeInt(-15);
    integerWriter.writeUint(0);

    // check that both decode with the kind UNKNOWN and the scale one
    const FleetMessages::Sample floatSample(floatWriter.getData(), floatWriter.getSize());
    REQUIRE(floatSample.getValid());
    REQUIRE(floatSample.getSampleValue().sensorKindType
            == FleetDefinitions::SensorKindType::UNKNOWN);
    REQUIRE(floatSample.getSampleValue().value == Catch::Approx(1.5));
    REQUIRE(floatSample.getSampleValue().sampleTime == sampleTime);
    const FleetMessages::Sample integerSample(integerWriter.getData(), integerWriter.getSize());
    REQUIRE(integerSample.getValid());
    REQUIRE(integerSample.getSampleValue().sensorKindType
            == FleetDefinitions::SensorKindType::UNKNOWN);
    REQUIRE(integerSample.getSampleValue().value == Catch::Approx(-15.0));

    // check that a sender never writes a sample of an unknown kind
    const FleetMessages::Sample unknownSample(
        getSampleValue(FleetDefinitions::SensorKindType::UNKNOWN, 0ms, 1.0, 0));
    REQUIRE_FALSE(unknownSample.getValid());
    REQUIRE(unknownSample.getBytes().empty());
}

TEST_CASE_METHOD(TestFleetMessages,
                 "Row and column batches give back the samples within their number precision",
                 "[FleetMessages][testBatchLayouts]")
{
    // check the row layout in the order of the samples
    const FleetMessages::RowBatch rowBatch(deviceName, 7, sampleValues);
    REQUIRE(rowBatch.getValid());
    const FleetMessages::RowBatch readRowBatch(rowBatch.getBytes().data(),
                                               rowBatch.getBytes().size());
    REQUIRE(readRowBatch.getValid());
    REQUIRE(readRowBatch.getDeviceName() == deviceName);
    REQUIRE(readRowBatch.getBatchSequence() == static_cast<uint64_t>(7));
    REQUIRE(readRowBatch.getSkippedCount() == static_cast<size_t>(0));
    requireSampleValues(readRowBatch.getSampleValues(), sampleValues, 0.0);

    // check the column layout in every number type that holds the samples, in the order of the kinds
    const std::vector<FleetMessages::SampleValue> orderedSampleValues = getColumnOrder(sampleValues);
    const std::vector<FleetDefinitions::NumberType> numberTypes
        = {FleetDefinitions::NumberType::UNKNOWN,
           FleetDefinitions::NumberType::FLOAT32,
           FleetDefinitions::NumberType::FLOAT64,
           FleetDefinitions::NumberType::INT16,
           FleetDefinitions::NumberType::INT32};
    const std::vector<double> relativeTolerances = {1.0e-6, 1.0e-6, 0.0, 1.0e-4, 1.0e-4};
    for (size_t typeIndex = 0; typeIndex < numberTypes.size(); ++typeIndex) {
        const FleetMessages::ColumnBatch columnBatch(deviceName,
                                                     8,
                                                     sampleValues,
                                                     numberTypes.at(typeIndex));
        REQUIRE(columnBatch.getValid());
        const FleetMessages::ColumnBatch readColumnBatch(columnBatch.getBytes().data(),
                                                         columnBatch.getBytes().size());
        REQUIRE(readColumnBatch.getValid());
        REQUIRE(readColumnBatch.getDeviceName() == deviceName);
        REQUIRE(readColumnBatch.getBatchSequence() == static_cast<uint64_t>(8));
        REQUIRE(readColumnBatch.getSkippedCount() == static_cast<size_t>(0));
        requireSampleValues(readColumnBatch.getSampleValues(),
                            orderedSampleValues,
                            relativeTolerances.at(typeIndex));
    }

    // check that an empty batch is a batch
    const FleetMessages::ColumnBatch emptyBatch(deviceName,
                                                9,
                                                std::vector<FleetMessages::SampleValue>());
    REQUIRE(emptyBatch.getValid());
    const FleetMessages::ColumnBatch readEmptyBatch(emptyBatch.getBytes().data(),
                                                    emptyBatch.getBytes().size());
    REQUIRE(readEmptyBatch.getValid());
    REQUIRE(readEmptyBatch.getSampleValues().empty());
}

TEST_CASE_METHOD(TestFleetMessages,
                 "Column bytes are little-endian with the stated element type",
                 "[FleetMessages][testColumnBytes]")
{
    // a batch of two temperatures and one pressure
    const std::vector<FleetMessages::SampleValue> columnSampleValues
        = {getSampleValue(FleetDefinitions::SensorKindType::TEMPERATURE, 0ms, 21.5, 0),
           getSampleValue(FleetDefinitions::SensorKindType::TEMPERATURE, 250ms, 21.55, 2),
           getSampleValue(FleetDefinitions::SensorKindType::PRESSURE, 0ms, 1013.25, 0)};
    const FleetMessages::ColumnBatch columnBatch(deviceName, 1, columnSampleValues);
    REQUIRE(columnBatch.getValid());

    // open the columns
    MessageReader::MessageReader messageReader;
    REQUIRE(messageReader.open(columnBatch.getBytes().data(), columnBatch.getBytes().size())
            == Definitions::MessageStatusType::DECODED);
    std::vector<msgpack::object> batchFields;
    std::vector<msgpack::object> columns;
    REQUIRE(MessageReader::readArray(messageReader.getObject(),
                                     FleetDefinitions::COLUMN_BATCH_FIELD_COUNT,
                                     batchFields));
    REQUIRE(MessageReader::readArray(batchFields.at(2), 2, columns));
    REQUIRE(columns.size() == static_cast<size_t>(2));

    // check the temperature column: INT16 hundredths, 32-bit deltas and one quality byte per sample
    std::vector<msgpack::object> temperatureFields;
    REQUIRE(MessageReader::readArray(columns.at(0),
                                     FleetDefinitions::COLUMN_FIELD_COUNT,
                                     temperatureFields));
    uint8_t sensorKind = 0;
    uint8_t numberType = 0;
    std::chrono::milliseconds baseTime = 0ms;
    std::vector<uint8_t> timeDeltas;
    std::vector<uint8_t> values;
    std::vector<uint8_t> qualities;
    REQUIRE(MessageReader::readUint8(temperatureFields.at(0), sensorKind));
    REQUIRE(MessageReader::readUint8(temperatureFields.at(1), numberType));
    REQUIRE(MessageReader::readTimestamp(temperatureFields.at(2), baseTime));
    REQUIRE(
        MessageReader::readBinary(temperatureFields.at(3), Settings::MaximumBinarySize, timeDeltas));
    REQUIRE(MessageReader::readBinary(temperatureFields.at(4), Settings::MaximumBinarySize, values));
    REQUIRE(
        MessageReader::readBinary(temperatureFields.at(5), Settings::MaximumBinarySize, qualities));
    REQUIRE(sensorKind
            == FleetDefinitions::fromSensorKindType(FleetDefinitions::SensorKindType::TEMPERATURE));
    REQUIRE(numberType == FleetDefinitions::fromNumberType(FleetDefinitions::NumberType::INT16));
    REQUIRE(baseTime == sampleTime);
    REQUIRE(timeDeltas == std::vector<uint8_t>({0x00, 0x00, 0x00, 0x00, 0xFA, 0x00, 0x00, 0x00}));
    REQUIRE(values == std::vector<uint8_t>({0x66, 0x08, 0x6B, 0x08}));
    REQUIRE(qualities == std::vector<uint8_t>({0x00, 0x02}));

    // check the pressure column: FLOAT32 bits of 1013.25, lowest byte first
    std::vector<msgpack::object> pressureFields;
    REQUIRE(MessageReader::readArray(columns.at(1),
                                     FleetDefinitions::COLUMN_FIELD_COUNT,
                                     pressureFields));
    REQUIRE(MessageReader::readUint8(pressureFields.at(1), numberType));
    REQUIRE(MessageReader::readBinary(pressureFields.at(4), Settings::MaximumBinarySize, values));
    REQUIRE(numberType == FleetDefinitions::fromNumberType(FleetDefinitions::NumberType::FLOAT32));
    REQUIRE(values == std::vector<uint8_t>({0x00, 0x50, 0x7D, 0x44}));

    // check a forced FLOAT64 column of the pressure, eight bytes lowest first
    const FleetMessages::ColumnBatch
        float64Batch(deviceName,
                     1,
                     std::vector<FleetMessages::SampleValue>(1, columnSampleValues.at(2)),
                     FleetDefinitions::NumberType::FLOAT64);
    REQUIRE(messageReader.open(float64Batch.getBytes().data(), float64Batch.getBytes().size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(MessageReader::readArray(messageReader.getObject(),
                                     FleetDefinitions::COLUMN_BATCH_FIELD_COUNT,
                                     batchFields));
    REQUIRE(MessageReader::readArray(batchFields.at(2), 1, columns));
    REQUIRE(MessageReader::readArray(columns.at(0),
                                     FleetDefinitions::COLUMN_FIELD_COUNT,
                                     pressureFields));
    REQUIRE(MessageReader::readBinary(pressureFields.at(4), Settings::MaximumBinarySize, values));
    REQUIRE(values == std::vector<uint8_t>({0x00, 0x00, 0x00, 0x00, 0x00, 0xAA, 0x8F, 0x40}));
}

TEST_CASE_METHOD(TestFleetMessages,
                 "A batch beyond its sample count, delta width or number range is refused",
                 "[FleetMessages][testBatchLimits]")
{
    // check one sample more than a batch holds
    const std::vector<FleetMessages::SampleValue>
        largeSampleValues(FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT + 1, sampleValues.at(0));
    const FleetMessages::RowBatch largeRowBatch(deviceName, 1, largeSampleValues);
    const FleetMessages::ColumnBatch largeColumnBatch(deviceName, 1, largeSampleValues);
    REQUIRE(largeRowBatch.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(largeColumnBatch.getMessageStatusType()
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(largeRowBatch.getBytes().empty());
    REQUIRE(largeColumnBatch.getSampleValues().empty());

    // check a full batch
    const std::vector<FleetMessages::SampleValue>
        fullSampleValues(FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT, sampleValues.at(0));
    REQUIRE(FleetMessages::RowBatch(deviceName, 1, fullSampleValues).getValid());
    REQUIRE(FleetMessages::ColumnBatch(deviceName, 1, fullSampleValues).getValid());

    // check a delta beyond 32 bits and a negative delta, which only the rows can carry
    static constexpr std::chrono::milliseconds largestDelta = std::chrono::milliseconds(
        std::numeric_limits<uint32_t>::max());
    const std::vector<FleetMessages::SampleValue> wideSampleValues = {
        getSampleValue(FleetDefinitions::SensorKindType::TEMPERATURE, 0ms, 20.0, 0),
        getSampleValue(FleetDefinitions::SensorKindType::TEMPERATURE, largestDelta + 1ms, 20.0, 0)};
    REQUIRE(FleetMessages::RowBatch(deviceName, 1, wideSampleValues).getValid());
    REQUIRE(FleetMessages::ColumnBatch(deviceName, 1, wideSampleValues).getMessageStatusType()
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<FleetMessages::SampleValue> widestSampleValues
        = {getSampleValue(FleetDefinitions::SensorKindType::TEMPERATURE, 0ms, 20.0, 0),
           getSampleValue(FleetDefinitions::SensorKindType::TEMPERATURE, largestDelta, 20.0, 0)};
    REQUIRE(FleetMessages::ColumnBatch(deviceName, 1, widestSampleValues).getValid());
    const std::vector<FleetMessages::SampleValue> backwardSampleValues
        = {getSampleValue(FleetDefinitions::SensorKindType::TEMPERATURE, 10ms, 20.0, 0),
           getSampleValue(FleetDefinitions::SensorKindType::TEMPERATURE, 0ms, 20.0, 0)};
    REQUIRE(FleetMessages::ColumnBatch(deviceName, 1, backwardSampleValues).getMessageStatusType()
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // check values outside the range of their integer type, a float column holds them
    const std::vector<FleetMessages::SampleValue> hotSampleValues(
        1, getSampleValue(FleetDefinitions::SensorKindType::TEMPERATURE, 0ms, 400.0, 0));
    REQUIRE_FALSE(FleetMessages::RowBatch(deviceName, 1, hotSampleValues).getValid());
    REQUIRE_FALSE(FleetMessages::ColumnBatch(deviceName, 1, hotSampleValues).getValid());
    REQUIRE(FleetMessages::ColumnBatch(deviceName,
                                       1,
                                       hotSampleValues,
                                       FleetDefinitions::NumberType::FLOAT32)
                .getValid());
    const std::vector<FleetMessages::SampleValue> energySampleValues(
        1, getSampleValue(FleetDefinitions::SensorKindType::ENERGY, 0ms, 1000000.0, 0));
    REQUIRE_FALSE(FleetMessages::ColumnBatch(deviceName,
                                             1,
                                             energySampleValues,
                                             FleetDefinitions::NumberType::INT16)
                      .getValid());
    REQUIRE(FleetMessages::ColumnBatch(deviceName,
                                       1,
                                       energySampleValues,
                                       FleetDefinitions::NumberType::INT32)
                .getValid());

    // check a device name above its limit
    const std::string longDeviceName(FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE + 1, 'd');
    REQUIRE_FALSE(FleetMessages::RowBatch(longDeviceName, 1, goldenSampleValues).getValid());
    REQUIRE_FALSE(FleetMessages::ColumnBatch(longDeviceName, 1, goldenSampleValues).getValid());
}

TEST_CASE_METHOD(TestFleetMessages,
                 "Unknown columns and rows are skipped and counted, malformed ones refuse it",
                 "[FleetMessages][testTolerantDecoding]")
{
    // a row batch with one row of a newer sensor kind between two known ones
    static constexpr uint8_t newerSensorKind = FleetDefinitions::MAXIMUM_SENSOR_KIND + 1;
    MessageWriter::MessageWriter rowWriter;
    rowWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::ROW_BATCH_FIELD_COUNT));
    rowWriter.writeString(deviceName);
    rowWriter.writeUint(3);
    rowWriter.writeArray(3);
    for (size_t rowIndex = 0; rowIndex < 3; ++rowIndex) {
        rowWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::SAMPLE_FIELD_COUNT));
        const uint8_t sensorKind = rowIndex == 1 ? newerSensorKind : static_cast<uint8_t>(1);
        rowWriter.writeUint(sensorKind);
        rowWriter.writeTimestamp(sampleTime);
        rowWriter.writeInt(2000);
        rowWriter.writeUint(0);
    }
    const FleetMessages::RowBatch rowBatch(rowWriter.getData(), rowWriter.getSize());
    REQUIRE(rowBatch.getValid());
    REQUIRE(rowBatch.getSkippedCount() == static_cast<size_t>(1));
    REQUIRE(rowBatch.getSampleValues().size() == static_cast<size_t>(2));
    REQUIRE(rowBatch.getSampleValues().at(1).value == Catch::Approx(20.0));

    // a column batch with a column of a newer kind and one of a newer number type
    const std::vector<uint8_t> oneDelta(FleetDefinitions::TIME_DELTA_SIZE, 0);
    const std::vector<uint8_t> oneValue = {0xD0, 0x07};
    const std::vector<uint8_t> oneQuality(1, 0);
    const std::vector<std::pair<uint8_t, uint8_t>> columnTypes = {{1, 3},
                                                                  {newerSensorKind, 3},
                                                                  {2, 9}};
    MessageWriter::MessageWriter columnWriter;
    columnWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::COLUMN_BATCH_FIELD_COUNT));
    columnWriter.writeString(deviceName);
    columnWriter.writeUint(4);
    columnWriter.writeArray(static_cast<uint32_t>(columnTypes.size()));
    for (size_t columnIndex = 0; columnIndex < columnTypes.size(); ++columnIndex) {
        columnWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::COLUMN_FIELD_COUNT));
        columnWriter.writeUint(columnTypes.at(columnIndex).first);
        columnWriter.writeUint(columnTypes.at(columnIndex).second);
        columnWriter.writeTimestamp(sampleTime);
        columnWriter.writeBinary(oneDelta.data(), oneDelta.size());
        columnWriter.writeBinary(oneValue.data(), oneValue.size());
        columnWriter.writeBinary(oneQuality.data(), oneQuality.size());
    }
    const FleetMessages::ColumnBatch columnBatch(columnWriter.getData(), columnWriter.getSize());
    REQUIRE(columnBatch.getValid());
    REQUIRE(columnBatch.getSkippedCount() == static_cast<size_t>(2));
    REQUIRE(columnBatch.getSampleValues().size() == static_cast<size_t>(1));
    REQUIRE(columnBatch.getSampleValues().at(0).value == Catch::Approx(20.0));

    // a row that is no sample refuses the batch
    MessageWriter::MessageWriter malformedRowWriter;
    malformedRowWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::ROW_BATCH_FIELD_COUNT));
    malformedRowWriter.writeString(deviceName);
    malformedRowWriter.writeUint(5);
    malformedRowWriter.writeArray(1);
    malformedRowWriter.writeString("not a sample");
    const FleetMessages::RowBatch malformedRowBatch(malformedRowWriter.getData(),
                                                    malformedRowWriter.getSize());
    REQUIRE(malformedRowBatch.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a column whose binaries describe different sample counts refuses the batch
    const std::vector<uint8_t> twoQualities(2, 0);
    MessageWriter::MessageWriter malformedColumnWriter;
    malformedColumnWriter.writeArray(
        static_cast<uint32_t>(FleetDefinitions::COLUMN_BATCH_FIELD_COUNT));
    malformedColumnWriter.writeString(deviceName);
    malformedColumnWriter.writeUint(6);
    malformedColumnWriter.writeArray(1);
    malformedColumnWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::COLUMN_FIELD_COUNT));
    malformedColumnWriter.writeUint(1);
    malformedColumnWriter.writeUint(3);
    malformedColumnWriter.writeTimestamp(sampleTime);
    malformedColumnWriter.writeBinary(oneDelta.data(), oneDelta.size());
    malformedColumnWriter.writeBinary(oneValue.data(), oneValue.size());
    malformedColumnWriter.writeBinary(twoQualities.data(), twoQualities.size());
    const FleetMessages::ColumnBatch malformedColumnBatch(malformedColumnWriter.getData(),
                                                          malformedColumnWriter.getSize());
    REQUIRE(malformedColumnBatch.getMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(malformedColumnBatch.getSampleValues().empty());
}

TEST_CASE_METHOD(TestFleetMessages,
                 "Registry updates, snapshot pages and heartbeats keep every field",
                 "[FleetMessages][testRegistryMessages]")
{
    // check a registry update
    const FleetMessages::RegistryUpdate registryUpdate(getRegistryEntry());
    REQUIRE(registryUpdate.getValid());
    const FleetMessages::RegistryUpdate readRegistryUpdate(registryUpdate.getBytes().data(),
                                                           registryUpdate.getBytes().size());
    REQUIRE(readRegistryUpdate.getValid());
    const FleetMessages::RegistryEntry &readRegistryEntry = readRegistryUpdate.getRegistryEntry();
    REQUIRE(readRegistryEntry.deviceName == deviceName);
    REQUIRE(readRegistryEntry.sequence == static_cast<uint64_t>(42));
    REQUIRE(readRegistryEntry.presenceStateType == FleetDefinitions::PresenceStateType::ONLINE);
    REQUIRE(readRegistryEntry.firmwareVersion == "1.0.0");
    REQUIRE(readRegistryEntry.sampleRate == static_cast<uint32_t>(2));
    REQUIRE(readRegistryEntry.timeToLive == 10000ms);
    REQUIRE(readRegistryEntry.lastSeenTime == sampleTime);

    // check a heartbeat
    const FleetMessages::RegistryHeartbeat registryHeartbeat(43, 1000);
    const FleetMessages::RegistryHeartbeat readRegistryHeartbeat(registryHeartbeat.getBytes().data(),
                                                                 registryHeartbeat.getBytes().size());
    REQUIRE(readRegistryHeartbeat.getValid());
    REQUIRE(readRegistryHeartbeat.getSequence() == static_cast<uint64_t>(43));
    REQUIRE(readRegistryHeartbeat.getEntryCount() == static_cast<uint64_t>(1000));

    // check a snapshot request and a page of two entries
    const FleetMessages::SnapshotRequest snapshotRequest("site1.", deviceName, 8);
    const FleetMessages::SnapshotRequest readSnapshotRequest(snapshotRequest.getBytes().data(),
                                                             snapshotRequest.getBytes().size());
    REQUIRE(readSnapshotRequest.getValid());
    REQUIRE(readSnapshotRequest.getPrefix() == "site1.");
    REQUIRE(readSnapshotRequest.getAfterKey() == deviceName);
    REQUIRE(readSnapshotRequest.getMaximumCount() == static_cast<uint32_t>(8));
    FleetMessages::RegistryEntry secondRegistryEntry = getRegistryEntry();
    secondRegistryEntry.deviceName = "site1.dev0002";
    secondRegistryEntry.sequence = 44;
    const FleetMessages::SnapshotResponse snapshotResponse(44,
                                                           std::vector<FleetMessages::RegistryEntry>(
                                                               {getRegistryEntry(),
                                                                secondRegistryEntry}),
                                                           true);
    const FleetMessages::SnapshotResponse readSnapshotResponse(snapshotResponse.getBytes().data(),
                                                               snapshotResponse.getBytes().size());
    REQUIRE(readSnapshotResponse.getValid());
    REQUIRE(readSnapshotResponse.getSequence() == static_cast<uint64_t>(44));
    REQUIRE(readSnapshotResponse.getComplete());
    REQUIRE(readSnapshotResponse.getRegistryEntries().size() == static_cast<size_t>(2));
    REQUIRE(readSnapshotResponse.getRegistryEntries().at(1).deviceName == "site1.dev0002");
    REQUIRE(readSnapshotResponse.getRegistryEntries().at(1).sequence == static_cast<uint64_t>(44));

    // check that a page above its entry count and an entry without presence are refused
    const std::vector<FleetMessages::RegistryEntry> largePage(FleetSettings::SNAPSHOT_PAGE_ENTRY_COUNT
                                                                  + 1,
                                                              getRegistryEntry());
    REQUIRE(FleetMessages::SnapshotResponse(45, largePage, false).getMessageStatusType()
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    FleetMessages::RegistryEntry unknownRegistryEntry = getRegistryEntry();
    unknownRegistryEntry.presenceStateType = FleetDefinitions::PresenceStateType::UNKNOWN;
    REQUIRE_FALSE(FleetMessages::RegistryUpdate(unknownRegistryEntry).getValid());

    // check the presence updates and the device commands that feed the registry
    const FleetMessages::PresenceUpdate presenceUpdate(deviceName,
                                                       FleetDefinitions::PresenceStateType::OFFLINE,
                                                       "1.2.0",
                                                       5,
                                                       FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC);
    const FleetMessages::PresenceUpdate readPresenceUpdate(presenceUpdate.getBytes().data(),
                                                           presenceUpdate.getBytes().size());
    REQUIRE(readPresenceUpdate.getValid());
    REQUIRE(readPresenceUpdate.getDeviceName() == deviceName);
    REQUIRE(readPresenceUpdate.getPresenceStateType()
            == FleetDefinitions::PresenceStateType::OFFLINE);
    REQUIRE(readPresenceUpdate.getFirmwareVersion() == "1.2.0");
    REQUIRE(readPresenceUpdate.getSampleRate() == static_cast<uint32_t>(5));
    REQUIRE(readPresenceUpdate.getTimeToLive() == FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC);
    const FleetMessages::DeviceCommandRequest
        deviceCommandRequest(deviceName, FleetDefinitions::DeviceCommandType::SET_RATE, 10);
    const FleetMessages::DeviceCommandRequest
        readDeviceCommandRequest(deviceCommandRequest.getBytes().data(),
                                 deviceCommandRequest.getBytes().size());
    REQUIRE(readDeviceCommandRequest.getValid());
    REQUIRE(readDeviceCommandRequest.getDeviceName() == deviceName);
    REQUIRE(readDeviceCommandRequest.getDeviceCommandType()
            == FleetDefinitions::DeviceCommandType::SET_RATE);
    REQUIRE(readDeviceCommandRequest.getValue() == static_cast<uint32_t>(10));
    const FleetMessages::DeviceCommandResponse
        deviceCommandResponse(deviceName, FleetDefinitions::DeviceCommandType::GET_RATE, false, 3);
    const FleetMessages::DeviceCommandResponse
        readDeviceCommandResponse(deviceCommandResponse.getBytes().data(),
                                  deviceCommandResponse.getBytes().size());
    REQUIRE(readDeviceCommandResponse.getValid());
    REQUIRE(readDeviceCommandResponse.getDeviceCommandType()
            == FleetDefinitions::DeviceCommandType::GET_RATE);
    REQUIRE_FALSE(readDeviceCommandResponse.getAccepted());
    REQUIRE(readDeviceCommandResponse.getValue() == static_cast<uint32_t>(3));
    REQUIRE_FALSE(FleetMessages::DeviceCommandRequest(deviceName,
                                                      FleetDefinitions::DeviceCommandType::UNKNOWN,
                                                      1)
                      .getValid());
}

TEST_CASE_METHOD(TestFleetMessages,
                 "A manifest whose chunk count does not follow from its sizes is malformed",
                 "[FleetMessages][testManifest]")
{
    // check a manifest and its chunk count
    std::vector<uint8_t> imageHash;
    REQUIRE(Crypto::getHash(image.data(), image.size(), imageHash));
    const FleetMessages::Manifest manifest(3, "1.1.0", image.size(), 64, imageHash);
    REQUIRE(manifest.getValid());
    REQUIRE(manifest.getChunkCount() == static_cast<uint32_t>(2));
    const FleetMessages::Manifest readManifest(manifest.getBytes().data(),
                                               manifest.getBytes().size());
    REQUIRE(readManifest.getValid());
    REQUIRE(readManifest.getRolloutId() == static_cast<uint64_t>(3));
    REQUIRE(readManifest.getVersion() == "1.1.0");
    REQUIRE(readManifest.getImageSize() == image.size());
    REQUIRE(readManifest.getChunkSize() == static_cast<uint32_t>(64));
    REQUIRE(readManifest.getChunkCount() == static_cast<uint32_t>(2));
    REQUIRE(readManifest.getHash() == imageHash);

    // check manifests whose chunk count does not follow from the sizes
    const std::vector<uint32_t> wrongChunkCounts = {1, 3, 0};
    for (size_t countIndex = 0; countIndex < wrongChunkCounts.size(); ++countIndex) {
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::MANIFEST_FIELD_COUNT));
        messageWriter.writeUint(3);
        messageWriter.writeString("1.1.0");
        messageWriter.writeUint(image.size());
        messageWriter.writeUint(64);
        messageWriter.writeUint(wrongChunkCounts.at(countIndex));
        messageWriter.writeBinary(imageHash.data(), imageHash.size());
        const FleetMessages::Manifest wrongManifest(messageWriter.getData(),
                                                    messageWriter.getSize());
        REQUIRE(wrongManifest.getMessageStatusType()
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    }

    // check sizes and hashes that no rollout has
    REQUIRE_FALSE(FleetMessages::Manifest(3, "1.1.0", 0, 64, imageHash).getValid());
    REQUIRE_FALSE(FleetMessages::Manifest(3, "1.1.0", 100, 0, imageHash).getValid());
    REQUIRE_FALSE(
        FleetMessages::Manifest(3, "1.1.0", FleetSettings::MAXIMUM_IMAGE_SIZE + 1, 64, imageHash)
            .getValid());
    REQUIRE_FALSE(
        FleetMessages::Manifest(3, "1.1.0", 100, 64, std::vector<uint8_t>(16, 0)).getValid());
    REQUIRE_FALSE(
        FleetMessages::Manifest(3,
                                std::string(FleetDefinitions::MAXIMUM_VERSION_SIZE + 1, '1'),
                                100,
                                64,
                                imageHash)
            .getValid());
}

TEST_CASE_METHOD(TestFleetMessages,
                 "Chunk requests, chunks and rollout statuses keep every field",
                 "[FleetMessages][testRolloutMessages]")
{
    // check a chunk request
    const FleetMessages::ChunkRequest chunkRequest(3, deviceName, 5, 4);
    const FleetMessages::ChunkRequest readChunkRequest(chunkRequest.getBytes().data(),
                                                       chunkRequest.getBytes().size());
    REQUIRE(readChunkRequest.getValid());
    REQUIRE(readChunkRequest.getRolloutId() == static_cast<uint64_t>(3));
    REQUIRE(readChunkRequest.getDeviceName() == deviceName);
    REQUIRE(readChunkRequest.getChunkIndex() == static_cast<uint32_t>(5));
    REQUIRE(readChunkRequest.getConfirmedChunkCount() == static_cast<uint32_t>(4));

    // check a chunk of the largest size
    const std::vector<uint8_t> chunkData(FleetSettings::CHUNK_SIZE, 0x5A);
    const FleetMessages::Chunk chunk(3, 5, chunkData);
    REQUIRE(chunk.getValid());
    const FleetMessages::Chunk readChunk(chunk.getBytes().data(), chunk.getBytes().size());
    REQUIRE(readChunk.getValid());
    REQUIRE(readChunk.getRolloutId() == static_cast<uint64_t>(3));
    REQUIRE(readChunk.getChunkIndex() == static_cast<uint32_t>(5));
    REQUIRE(readChunk.getChunkData() == chunkData);
    REQUIRE_FALSE(
        FleetMessages::Chunk(3, 5, std::vector<uint8_t>(Settings::MaximumBinarySize + 1, 0))
            .getValid());

    // check a rollout status with its detail
    const FleetMessages::RolloutStatus rolloutStatus(3,
                                                     deviceName,
                                                     FleetDefinitions::RolloutStateType::FAILED,
                                                     "1.0.0",
                                                     4,
                                                     2,
                                                     "chunk 4 refused");
    const FleetMessages::RolloutStatus readRolloutStatus(rolloutStatus.getBytes().data(),
                                                         rolloutStatus.getBytes().size());
    REQUIRE(readRolloutStatus.getValid());
    REQUIRE(readRolloutStatus.getRolloutId() == static_cast<uint64_t>(3));
    REQUIRE(readRolloutStatus.getDeviceName() == deviceName);
    REQUIRE(readRolloutStatus.getRolloutStateType() == FleetDefinitions::RolloutStateType::FAILED);
    REQUIRE(readRolloutStatus.getVersion() == "1.0.0");
    REQUIRE(readRolloutStatus.getConfirmedChunkCount() == static_cast<uint32_t>(4));
    REQUIRE(readRolloutStatus.getResumeCount() == static_cast<uint32_t>(2));
    REQUIRE(readRolloutStatus.getDetail() == "chunk 4 refused");

    // check a detail above its limit and a status without a state
    REQUIRE_FALSE(
        FleetMessages::RolloutStatus(3,
                                     deviceName,
                                     FleetDefinitions::RolloutStateType::FAILED,
                                     "1.0.0",
                                     0,
                                     0,
                                     std::string(FleetDefinitions::MAXIMUM_DETAIL_SIZE + 1, 'x'))
            .getValid());
    REQUIRE_FALSE(FleetMessages::RolloutStatus(
                      3, deviceName, FleetDefinitions::RolloutStateType::UNKNOWN, "1.0.0", 0, 0, "")
                      .getValid());
}

TEST_CASE_METHOD(TestFleetMessages,
                 "Every message refuses a truncated body and a body of another type",
                 "[FleetMessages][testTruncatedAndForeign]")
{
    // the bodies of every message type
    std::vector<uint8_t> imageHash;
    REQUIRE(Crypto::getHash(image.data(), image.size(), imageHash));
    const std::vector<std::vector<uint8_t>> bodies
        = {FleetMessages::Sample(sampleValues.at(0)).getBytes(),
           FleetMessages::RowBatch(deviceName, 1, goldenSampleValues).getBytes(),
           FleetMessages::ColumnBatch(deviceName, 1, goldenSampleValues).getBytes(),
           FleetMessages::PresenceUpdate(deviceName,
                                         FleetDefinitions::PresenceStateType::ONLINE,
                                         "1.0.0",
                                         1,
                                         10000ms)
               .getBytes(),
           FleetMessages::RegistryUpdate(getRegistryEntry()).getBytes(),
           FleetMessages::RegistryHeartbeat(1, 2).getBytes(),
           FleetMessages::SnapshotRequest("site1.", "", 8).getBytes(),
           FleetMessages::SnapshotResponse(
               1, std::vector<FleetMessages::RegistryEntry>(1, getRegistryEntry()), true)
               .getBytes(),
           FleetMessages::DeviceCommandRequest(deviceName,
                                               FleetDefinitions::DeviceCommandType::SET_RATE,
                                               10)
               .getBytes(),
           FleetMessages::DeviceCommandResponse(deviceName,
                                                FleetDefinitions::DeviceCommandType::SET_RATE,
                                                true,
                                                10)
               .getBytes(),
           FleetMessages::Manifest(3, "1.1.0", image.size(), 64, imageHash).getBytes(),
           FleetMessages::ChunkRequest(3, deviceName, 1, 1).getBytes(),
           FleetMessages::Chunk(3, 1, image).getBytes(),
           FleetMessages::RolloutStatus(
               3, deviceName, FleetDefinitions::RolloutStateType::IDLE, "1.0.0", 0, 0, "")
               .getBytes()};

    // the decoders of every message type in the same order
    const std::vector<std::function<bool(const std::vector<uint8_t> &)>> decoders
        = {[](const std::vector<uint8_t> &body) {
               return FleetMessages::Sample(body.data(), body.size()).getValid();
           },
           [](const std::vector<uint8_t> &body) {
               return FleetMessages::RowBatch(body.data(), body.size()).getValid();
           },
           [](const std::vector<uint8_t> &body) {
               return FleetMessages::ColumnBatch(body.data(), body.size()).getValid();
           },
           [](const std::vector<uint8_t> &body) {
               return FleetMessages::PresenceUpdate(body.data(), body.size()).getValid();
           },
           [](const std::vector<uint8_t> &body) {
               return FleetMessages::RegistryUpdate(body.data(), body.size()).getValid();
           },
           [](const std::vector<uint8_t> &body) {
               return FleetMessages::RegistryHeartbeat(body.data(), body.size()).getValid();
           },
           [](const std::vector<uint8_t> &body) {
               return FleetMessages::SnapshotRequest(body.data(), body.size()).getValid();
           },
           [](const std::vector<uint8_t> &body) {
               return FleetMessages::SnapshotResponse(body.data(), body.size()).getValid();
           },
           [](const std::vector<uint8_t> &body) {
               return FleetMessages::DeviceCommandRequest(body.data(), body.size()).getValid();
           },
           [](const std::vector<uint8_t> &body) {
               return FleetMessages::DeviceCommandResponse(body.data(), body.size()).getValid();
           },
           [](const std::vector<uint8_t> &body) {
               return FleetMessages::Manifest(body.data(), body.size()).getValid();
           },
           [](const std::vector<uint8_t> &body) {
               return FleetMessages::ChunkRequest(body.data(), body.size()).getValid();
           },
           [](const std::vector<uint8_t> &body) {
               return FleetMessages::Chunk(body.data(), body.size()).getValid();
           },
           [](const std::vector<uint8_t> &body) {
               return FleetMessages::RolloutStatus(body.data(), body.size()).getValid();
           }};
    REQUIRE(bodies.size() == decoders.size());

    // check that every decoder takes its own body whole and refuses it without its last byte
    for (size_t messageIndex = 0; messageIndex < bodies.size(); ++messageIndex) {
        const std::vector<uint8_t> &body = bodies.at(messageIndex);
        REQUIRE_FALSE(body.empty());
        REQUIRE(decoders.at(messageIndex)(body));
        REQUIRE_FALSE(decoders.at(messageIndex)(std::vector<uint8_t>(body.begin(), body.end() - 1)));
        REQUIRE_FALSE(decoders.at(messageIndex)(std::vector<uint8_t>()));
    }

    // check that every decoder refuses the body of the next message type
    for (size_t messageIndex = 0; messageIndex < bodies.size(); ++messageIndex) {
        const size_t otherIndex = (messageIndex + 1) % bodies.size();
        REQUIRE_FALSE(decoders.at(messageIndex)(bodies.at(otherIndex)));
    }
}

TEST_CASE_METHOD(TestFleetMessages,
                 "The bytes of every message equal its golden file of tests/test_data/fleet",
                 "[FleetMessages][testGoldenFiles]")
{
    // the messages of tools/msgpack_reference.py --fleet
    std::vector<uint8_t> imageHash;
    REQUIRE(Crypto::getHash(image.data(), image.size(), imageHash));
    const std::vector<uint8_t> lastChunkData(image.begin() + 64, image.end());
    const std::vector<std::pair<std::string, std::vector<uint8_t>>> goldenMessages
        = {{"sample-int", FleetMessages::Sample(goldenSampleValues.at(0)).getBytes()},
           {"sample-float", FleetMessages::Sample(goldenSampleValues.at(2)).getBytes()},
           {"row-batch", FleetMessages::RowBatch(deviceName, 7, goldenSampleValues).getBytes()},
           {"column-batch-auto",
            FleetMessages::ColumnBatch(deviceName, 7, goldenSampleValues).getBytes()},
           {"column-batch-float32",
            FleetMessages::ColumnBatch(deviceName,
                                       7,
                                       goldenSampleValues,
                                       FleetDefinitions::NumberType::FLOAT32)
                .getBytes()},
           {"column-batch-float64",
            FleetMessages::ColumnBatch(deviceName,
                                       7,
                                       goldenSampleValues,
                                       FleetDefinitions::NumberType::FLOAT64)
                .getBytes()},
           {"column-batch-int16",
            FleetMessages::ColumnBatch(deviceName,
                                       7,
                                       goldenSampleValues,
                                       FleetDefinitions::NumberType::INT16)
                .getBytes()},
           {"column-batch-int32",
            FleetMessages::ColumnBatch(deviceName,
                                       7,
                                       goldenSampleValues,
                                       FleetDefinitions::NumberType::INT32)
                .getBytes()},
           {"presence-update",
            FleetMessages::PresenceUpdate(deviceName,
                                          FleetDefinitions::PresenceStateType::ONLINE,
                                          "1.0.0",
                                          2,
                                          10000ms)
                .getBytes()},
           {"registry-update", FleetMessages::RegistryUpdate(getRegistryEntry()).getBytes()},
           {"registry-heartbeat", FleetMessages::RegistryHeartbeat(42, 1000).getBytes()},
           {"snapshot-request",
            FleetMessages::SnapshotRequest("site1.", deviceName, 256).getBytes()},
           {"snapshot-response",
            FleetMessages::SnapshotResponse(
                42, std::vector<FleetMessages::RegistryEntry>(1, getRegistryEntry()), true)
                .getBytes()},
           {"device-command-request",
            FleetMessages::DeviceCommandRequest(deviceName,
                                                FleetDefinitions::DeviceCommandType::SET_RATE,
                                                10)
                .getBytes()},
           {"device-command-response",
            FleetMessages::DeviceCommandResponse(deviceName,
                                                 FleetDefinitions::DeviceCommandType::SET_RATE,
                                                 true,
                                                 10)
                .getBytes()},
           {"manifest", FleetMessages::Manifest(3, "1.1.0", image.size(), 64, imageHash).getBytes()},
           {"chunk-request", FleetMessages::ChunkRequest(3, deviceName, 1, 1).getBytes()},
           {"chunk", FleetMessages::Chunk(3, 1, lastChunkData).getBytes()},
           {"rollout-status",
            FleetMessages::RolloutStatus(
                3, deviceName, FleetDefinitions::RolloutStateType::VERIFYING, "1.0.0", 1, 0, "")
                .getBytes()}};

    // check every message against its file
    for (size_t messageIndex = 0; messageIndex < goldenMessages.size(); ++messageIndex) {
        const std::pair<std::string, std::vector<uint8_t>> &goldenMessage = goldenMessages.at(
            messageIndex);
        const std::vector<uint8_t> goldenBytes = readGoldenFile(goldenMessage.first);
        REQUIRE_FALSE(goldenBytes.empty());
        REQUIRE(getHex(goldenMessage.second) == getHex(goldenBytes));
    }
}

TEST_CASE_METHOD(TestFleetMessages,
                 "The map form and JSON of a batch are larger than the array form",
                 "[FleetMessages][testSizes]")
{
    // sizes of the forms of one batch
    const size_t rowSize = FleetMessages::RowBatch(deviceName, 7, sampleValues).getBytes().size();
    const size_t mapSize = FleetMessages::getRowBatchMapSize(deviceName, 7, sampleValues);
    const size_t jsonSize = FleetMessages::getRowBatchJsonSize(deviceName, 7, sampleValues);

    // check the order of the sizes
    REQUIRE(rowSize > static_cast<size_t>(0));
    REQUIRE(mapSize > rowSize);
    REQUIRE(jsonSize > mapSize);

    // check that a map row differs from an array row by its field names only
    static constexpr size_t mapKeyBytesPerRow = 5 + 5 + 6 + 8;
    static constexpr size_t mapKeyBytesOfBatch = 7 + 9 + 8;
    REQUIRE(mapSize == rowSize + sampleValues.size() * mapKeyBytesPerRow + mapKeyBytesOfBatch);

    // check that JSON writes the shortest text that reads back
    const std::vector<FleetMessages::SampleValue>
        oneSample(1, getSampleValue(FleetDefinitions::SensorKindType::ENERGY, 0ms, 12345.678, 0));
    const size_t oneSampleJsonSize = FleetMessages::getRowBatchJsonSize(deviceName, 7, oneSample);
    const std::string expectedJson
        = "{\"device\":\"site1.dev0001\",\"sequence\":7,\"samples\":[{\"kind\":\"energy\","
          "\"time\":1700000000123,\"value\":12345.678,\"quality\":0}]}";
    REQUIRE(oneSampleJsonSize == expectedJson.size());
}
