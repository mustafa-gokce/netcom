#include "../include/FleetMessages.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <locale>
#include <map>
#include <sstream>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Settings.h"
#include "../../../message/include/MessageReader.h"
#include "../../../message/include/MessageWriter.h"
#include "../include/FleetSettings.h"

namespace netcom::FleetMessages {

namespace {

/*
 * Get the result of writing the fields of a message and keep the written bytes when it succeeded.
 */
[[nodiscard]] Definitions::MessageStatusType getBuiltMessageStatusType(
    const MessageWriter::MessageWriter &messageWriter, std::vector<uint8_t> &bytes)
{
    // fields must be within the limits
    if (!messageWriter.getValid()) {
        bytes.clear();
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }

    // keep the bytes
    bytes = messageWriter.getBytes();

    // message built successfully
    return Definitions::MessageStatusType::DECODED;
}

/*
 * Get the result of decoding the bytes of a message as an array of at least the field count.
 */
[[nodiscard]] Definitions::MessageStatusType getOpenedMessageStatusType(
    const uint8_t *data,
    const size_t size,
    const size_t fieldCount,
    std::vector<msgpack::object> &elements,
    MessageReader::MessageReader &messageReader)
{
    // bytes must be a message
    const Definitions::MessageStatusType openedMessageStatusType = messageReader.open(data, size);
    if (openedMessageStatusType != Definitions::MessageStatusType::DECODED) {
        return openedMessageStatusType;
    }

    // message must be an array that holds the fields
    if (!MessageReader::readArray(messageReader.getObject(), fieldCount, elements)) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // message opened successfully
    return Definitions::MessageStatusType::DECODED;
}

/*
 * Get whether a text fits its maximum size in bytes.
 */
[[nodiscard]] bool getTextFits(const std::string_view text, const size_t maximumSize)
{
    // compare the size
    return text.size() <= maximumSize;
}

/*
 * Get the scaled integer of a value for an integer number type, false when it does not fit the type.
 */
[[nodiscard]] bool getScaledValue(const double value,
                                  const double scale,
                                  const FleetDefinitions::NumberType numberType,
                                  int64_t &scaledValue)
{
    // value must be finite
    const double scaled = std::round(value * scale);
    if (!std::isfinite(scaled)) {
        return false;
    }

    // scaled value must fit the integer type
    const double minimumValue = numberType == FleetDefinitions::NumberType::INT16
                                    ? static_cast<double>(std::numeric_limits<int16_t>::min())
                                    : static_cast<double>(std::numeric_limits<int32_t>::min());
    const double maximumValue = numberType == FleetDefinitions::NumberType::INT16
                                    ? static_cast<double>(std::numeric_limits<int16_t>::max())
                                    : static_cast<double>(std::numeric_limits<int32_t>::max());
    if (scaled < minimumValue || scaled > maximumValue) {
        return false;
    }

    // keep the scaled value
    scaledValue = static_cast<int64_t>(scaled);
    return true;
}

/*
 * Get whether a number type is one of the integer types.
 */
[[nodiscard]] bool getIntegerNumberType(const FleetDefinitions::NumberType numberType)
{
    // compare with the integer types
    return numberType == FleetDefinitions::NumberType::INT16
           || numberType == FleetDefinitions::NumberType::INT32;
}

/*
 * Get the scale of a sensor kind, one for a kind without one.
 */
[[nodiscard]] double getScale(const FleetDefinitions::SensorKindType sensorKindType)
{
    // an unknown kind has the scale one
    const double scale = FleetDefinitions::getSensorProperties(sensorKindType).scale;
    return scale > 0.0 ? scale : 1.0;
}

/*
 * Write the four fields of a sample as an array, false when its value does not fit its encoding.
 */
[[nodiscard]] bool writeSampleValue(MessageWriter::MessageWriter &messageWriter,
                                    const SampleValue &sampleValue)
{
    // sensor kind must be known
    const FleetDefinitions::SensorProperties sensorProperties
        = FleetDefinitions::getSensorProperties(sampleValue.sensorKindType);
    if (sensorProperties.numberType == FleetDefinitions::NumberType::UNKNOWN) {
        return false;
    }

    // value of an integer sensor must fit its type
    int64_t scaledValue = 0;
    const bool integerValue = getIntegerNumberType(sensorProperties.numberType);
    if (integerValue
        && !getScaledValue(sampleValue.value,
                           sensorProperties.scale,
                           sensorProperties.numberType,
                           scaledValue)) {
        return false;
    }

    // write the fields in wire order
    messageWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::SAMPLE_FIELD_COUNT));
    messageWriter.writeUint(FleetDefinitions::fromSensorKindType(sampleValue.sensorKindType));
    messageWriter.writeTimestamp(sampleValue.sampleTime);
    if (integerValue) {
        messageWriter.writeInt(scaledValue);
    } else {
        messageWriter.writeDouble(sampleValue.value);
    }
    messageWriter.writeUint(sampleValue.qualityFlags);
    return true;
}

/*
 * Read the four fields of a sample, an unknown sensor kind is read with the scale one.
 */
[[nodiscard]] bool readSampleValue(const msgpack::object &object, SampleValue &sampleValue)
{
    // read the fields in wire order
    std::vector<msgpack::object> elements;
    uint8_t sensorKindTypeAsInteger = 0;
    if (!MessageReader::readArray(object, FleetDefinitions::SAMPLE_FIELD_COUNT, elements)
        || !MessageReader::readUint8(elements.at(0), sensorKindTypeAsInteger)
        || !MessageReader::readTimestamp(elements.at(1), sampleValue.sampleTime)
        || !MessageReader::readUint8(elements.at(3), sampleValue.qualityFlags)) {
        return false;
    }
    sampleValue.sensorKindType = FleetDefinitions::toSensorKindType(sensorKindTypeAsInteger);

    // value is a float or a scaled integer
    int64_t scaledValue = 0;
    if (MessageReader::readDouble(elements.at(2), sampleValue.value)) {
        return true;
    }
    if (!MessageReader::readInt64(elements.at(2), scaledValue)) {
        return false;
    }
    sampleValue.value = static_cast<double>(scaledValue) / getScale(sampleValue.sensorKindType);
    return true;
}

/*
 * Write the seven fields of a registry entry as an array.
 */
void writeRegistryEntry(MessageWriter::MessageWriter &messageWriter,
                        const RegistryEntry &registryEntry)
{
    // write the fields in wire order
    messageWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::REGISTRY_ENTRY_FIELD_COUNT));
    messageWriter.writeString(registryEntry.deviceName);
    messageWriter.writeUint(registryEntry.sequence);
    messageWriter.writeUint(
        FleetDefinitions::fromPresenceStateType(registryEntry.presenceStateType));
    messageWriter.writeString(registryEntry.firmwareVersion);
    messageWriter.writeUint(registryEntry.sampleRate);
    messageWriter.writeUint(
        static_cast<uint64_t>(std::max(registryEntry.timeToLive.count(), static_cast<int64_t>(0))));
    messageWriter.writeTimestamp(registryEntry.lastSeenTime);
}

/*
 * Get whether the texts of a registry entry fit their limits.
 */
[[nodiscard]] bool getRegistryEntryFits(const RegistryEntry &registryEntry)
{
    // compare the sizes
    return getTextFits(registryEntry.deviceName, FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE)
           && getTextFits(registryEntry.firmwareVersion, FleetDefinitions::MAXIMUM_VERSION_SIZE);
}

/*
 * Read the seven fields of a registry entry, false for a field of the wrong type or an unknown presence state.
 */
[[nodiscard]] bool readRegistryEntry(const msgpack::object &object, RegistryEntry &registryEntry)
{
    // read the fields in wire order
    std::vector<msgpack::object> elements;
    uint8_t presenceStateTypeAsInteger = 0;
    uint64_t timeToLive = 0;
    if (!MessageReader::readArray(object, FleetDefinitions::REGISTRY_ENTRY_FIELD_COUNT, elements)
        || !MessageReader::readString(elements.at(0),
                                      FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE,
                                      registryEntry.deviceName)
        || !MessageReader::readUint64(elements.at(1), registryEntry.sequence)
        || !MessageReader::readUint8(elements.at(2), presenceStateTypeAsInteger)
        || !MessageReader::readString(elements.at(3),
                                      FleetDefinitions::MAXIMUM_VERSION_SIZE,
                                      registryEntry.firmwareVersion)
        || !MessageReader::readUint32(elements.at(4), registryEntry.sampleRate)
        || !MessageReader::readUint64(elements.at(5), timeToLive)
        || !MessageReader::readTimestamp(elements.at(6), registryEntry.lastSeenTime)) {
        return false;
    }

    // presence state must be one of the protocol
    registryEntry.presenceStateType = FleetDefinitions::toPresenceStateType(
        presenceStateTypeAsInteger);
    if (registryEntry.presenceStateType == FleetDefinitions::PresenceStateType::UNKNOWN
        || timeToLive > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        return false;
    }
    registryEntry.timeToLive = std::chrono::milliseconds(static_cast<int64_t>(timeToLive));
    return true;
}

/*
 * Append the low bytes of a value to a buffer, little-endian.
 */
void appendLittleEndian(std::vector<uint8_t> &buffer, const uint64_t value, const size_t byteCount)
{
    // lowest byte first
    for (size_t byteIndex = 0; byteIndex < byteCount; ++byteIndex) {
        buffer.push_back(static_cast<uint8_t>((value >> (8 * byteIndex)) & 0xFF));
    }
}

/*
 * Read a little-endian value of a number of bytes.
 */
[[nodiscard]] uint64_t readLittleEndian(const uint8_t *data, const size_t byteCount)
{
    // lowest byte first
    uint64_t value = 0;
    for (size_t byteIndex = 0; byteIndex < byteCount; ++byteIndex) {
        value |= static_cast<uint64_t>(data[byteIndex]) << (8 * byteIndex);
    }

    // expose the value
    return value;
}

/*
 * Append one value to a column of a number type, false when it does not fit the type.
 */
[[nodiscard]] bool appendColumnValue(std::vector<uint8_t> &values,
                                     const double value,
                                     const double scale,
                                     const FleetDefinitions::NumberType numberType)
{
    // floats keep their IEEE 754 bits
    if (numberType == FleetDefinitions::NumberType::FLOAT32) {
        const float singleValue = static_cast<float>(value);
        if (!std::isfinite(singleValue)) {
            return false;
        }
        uint32_t bits = 0;
        std::memcpy(&bits, &singleValue, sizeof(bits));
        appendLittleEndian(values, bits, sizeof(bits));
        return true;
    }
    if (numberType == FleetDefinitions::NumberType::FLOAT64) {
        if (!std::isfinite(value)) {
            return false;
        }
        uint64_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        appendLittleEndian(values, bits, sizeof(bits));
        return true;
    }

    // integers keep the scaled value in two's complement
    int64_t scaledValue = 0;
    if (!getScaledValue(value, scale, numberType, scaledValue)) {
        return false;
    }
    appendLittleEndian(values,
                       static_cast<uint64_t>(scaledValue),
                       FleetDefinitions::getNumberTypeSize(numberType));
    return true;
}

/*
 * Read one value of a column of a number type, false for a float that is not finite.
 */
[[nodiscard]] bool readColumnValue(const uint8_t *data,
                                   const double scale,
                                   const FleetDefinitions::NumberType numberType,
                                   double &value)
{
    // floats from their IEEE 754 bits
    if (numberType == FleetDefinitions::NumberType::FLOAT32) {
        const uint32_t bits = static_cast<uint32_t>(readLittleEndian(data, sizeof(uint32_t)));
        float singleValue = 0.0F;
        std::memcpy(&singleValue, &bits, sizeof(singleValue));
        value = static_cast<double>(singleValue);
        return std::isfinite(value);
    }
    if (numberType == FleetDefinitions::NumberType::FLOAT64) {
        const uint64_t bits = readLittleEndian(data, sizeof(uint64_t));
        std::memcpy(&value, &bits, sizeof(value));
        return std::isfinite(value);
    }

    // integers from two's complement
    if (numberType == FleetDefinitions::NumberType::INT16) {
        const uint16_t bits = static_cast<uint16_t>(readLittleEndian(data, sizeof(uint16_t)));
        int16_t scaledValue = 0;
        std::memcpy(&scaledValue, &bits, sizeof(scaledValue));
        value = static_cast<double>(scaledValue) / scale;
        return true;
    }
    const uint32_t bits = static_cast<uint32_t>(readLittleEndian(data, sizeof(uint32_t)));
    int32_t scaledValue = 0;
    std::memcpy(&scaledValue, &bits, sizeof(scaledValue));
    value = static_cast<double>(scaledValue) / scale;
    return true;
}

/*
 * Write one column of the samples of one sensor kind, false when a sample does not fit the layout.
 */
[[nodiscard]] bool writeColumn(MessageWriter::MessageWriter &messageWriter,
                               const uint8_t sensorKindTypeAsInteger,
                               const std::vector<SampleValue> &sampleValues,
                               const FleetDefinitions::NumberType numberType)
{
    // number type of the column and the time of its first sample
    const FleetDefinitions::SensorKindType sensorKindType = FleetDefinitions::toSensorKindType(
        sensorKindTypeAsInteger);
    const FleetDefinitions::NumberType columnNumberType
        = numberType == FleetDefinitions::NumberType::UNKNOWN
              ? FleetDefinitions::getSensorProperties(sensorKindType).numberType
              : numberType;
    const std::chrono::milliseconds baseTime = sampleValues.front().sampleTime;

    // deltas, values and qualities of every sample, the delta must fit 32 bits and the value its number type
    std::vector<uint8_t> timeDeltas;
    std::vector<uint8_t> values;
    std::vector<uint8_t> qualities;
    const bool fitting
        = std::all_of(sampleValues.cbegin(),
                      sampleValues.cend(),
                      [baseTime, sensorKindType, columnNumberType, &timeDeltas, &values, &qualities](
                          const SampleValue &sampleValue) {
                          // delta and value must fit the layout
                          const int64_t timeDelta = (sampleValue.sampleTime - baseTime).count();
                          if (timeDelta < 0
                              || timeDelta
                                     > static_cast<int64_t>(std::numeric_limits<uint32_t>::max())
                              || !appendColumnValue(values,
                                                    sampleValue.value,
                                                    getScale(sensorKindType),
                                                    columnNumberType)) {
                              return false;
                          }

                          // keep the delta and the quality
                          appendLittleEndian(timeDeltas,
                                             static_cast<uint64_t>(timeDelta),
                                             FleetDefinitions::TIME_DELTA_SIZE);
                          qualities.push_back(sampleValue.qualityFlags);

                          // sample fits the layout
                          return true;
                      });
    if (!fitting) {
        return false;
    }

    // write the fields of the column in wire order
    messageWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::COLUMN_FIELD_COUNT));
    messageWriter.writeUint(sensorKindTypeAsInteger);
    messageWriter.writeUint(FleetDefinitions::fromNumberType(columnNumberType));
    messageWriter.writeTimestamp(baseTime);
    messageWriter.writeBinary(timeDeltas.data(), timeDeltas.size());
    messageWriter.writeBinary(values.data(), values.size());
    messageWriter.writeBinary(qualities.data(), qualities.size());

    // column written successfully
    return true;
}

/*
 * Write the columns of the samples of a batch, false when a sample does not fit the layout.
 */
[[nodiscard]] bool writeColumns(MessageWriter::MessageWriter &messageWriter,
                                const std::vector<SampleValue> &sampleValues,
                                const FleetDefinitions::NumberType numberType)
{
    // every sample must have a known sensor kind
    const bool known
        = std::all_of(sampleValues.cbegin(), sampleValues.cend(), [](const SampleValue &sampleValue) {
              return FleetDefinitions::getSensorProperties(sampleValue.sensorKindType).numberType
                     != FleetDefinitions::NumberType::UNKNOWN;
          });
    if (!known) {
        return false;
    }

    // group the samples by sensor kind in the order of the kinds
    std::map<uint8_t, std::vector<SampleValue>> columnSamples;
    std::for_each(sampleValues.cbegin(),
                  sampleValues.cend(),
                  [&columnSamples](const SampleValue &sampleValue) {
                      columnSamples[FleetDefinitions::fromSensorKindType(sampleValue.sensorKindType)]
                          .push_back(sampleValue);
                  });

    // write one column per sensor kind
    messageWriter.writeArray(static_cast<uint32_t>(columnSamples.size()));
    return std::all_of(columnSamples.cbegin(),
                       columnSamples.cend(),
                       [&messageWriter, numberType](
                           const std::pair<const uint8_t, std::vector<SampleValue>> &column) {
                           return writeColumn(messageWriter,
                                              column.first,
                                              column.second,
                                              numberType);
                       });
}

/*
 * Read one column of a batch into the samples, false for a malformed column.
 * A column of an unknown sensor kind or number type is skipped and counted.
 */
[[nodiscard]] bool readColumn(const msgpack::object &object,
                              std::vector<SampleValue> &sampleValues,
                              size_t &skippedCount)
{
    // read the fields in wire order
    std::vector<msgpack::object> elements;
    uint8_t sensorKindTypeAsInteger = 0;
    uint8_t numberTypeAsInteger = 0;
    std::chrono::milliseconds baseTime = std::chrono::milliseconds::zero();
    std::vector<uint8_t> timeDeltas;
    std::vector<uint8_t> values;
    std::vector<uint8_t> qualities;
    if (!MessageReader::readArray(object, FleetDefinitions::COLUMN_FIELD_COUNT, elements)
        || !MessageReader::readUint8(elements.at(0), sensorKindTypeAsInteger)
        || !MessageReader::readUint8(elements.at(1), numberTypeAsInteger)
        || !MessageReader::readTimestamp(elements.at(2), baseTime)
        || !MessageReader::readBinary(elements.at(3), Settings::MaximumBinarySize, timeDeltas)
        || !MessageReader::readBinary(elements.at(4), Settings::MaximumBinarySize, values)
        || !MessageReader::readBinary(elements.at(5), Settings::MaximumBinarySize, qualities)) {
        return false;
    }

    // skip a column that this version cannot read
    const FleetDefinitions::SensorKindType sensorKindType = FleetDefinitions::toSensorKindType(
        sensorKindTypeAsInteger);
    const FleetDefinitions::NumberType numberType = FleetDefinitions::toNumberType(
        numberTypeAsInteger);
    if (sensorKindType == FleetDefinitions::SensorKindType::UNKNOWN
        || numberType == FleetDefinitions::NumberType::UNKNOWN) {
        ++skippedCount;
        return true;
    }

    // the three binaries must describe the same samples
    const size_t sampleCount = qualities.size();
    const size_t elementSize = FleetDefinitions::getNumberTypeSize(numberType);
    if (timeDeltas.size() != sampleCount * FleetDefinitions::TIME_DELTA_SIZE
        || values.size() != sampleCount * elementSize) {
        return false;
    }

    // read every sample of the column
    for (size_t sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex) {
        SampleValue sampleValue;
        sampleValue.sensorKindType = sensorKindType;
        sampleValue.sampleTime = baseTime
                                 + std::chrono::milliseconds(static_cast<int64_t>(
                                     readLittleEndian(timeDeltas.data()
                                                          + sampleIndex
                                                                * FleetDefinitions::TIME_DELTA_SIZE,
                                                      FleetDefinitions::TIME_DELTA_SIZE)));
        sampleValue.qualityFlags = qualities.at(sampleIndex);
        if (!readColumnValue(values.data() + sampleIndex * elementSize,
                             getScale(sensorKindType),
                             numberType,
                             sampleValue.value)) {
            return false;
        }
        sampleValues.push_back(sampleValue);
    }
    return true;
}

/*
 * Get the number of chunks of an image, false when the sizes are not those of a rollout.
 */
[[nodiscard]] bool getImageChunkCount(const uint64_t imageSize,
                                      const uint64_t chunkSize,
                                      uint32_t &chunkCount)
{
    // sizes must lie inside the limits of a rollout
    if (imageSize == 0 || imageSize > FleetSettings::MAXIMUM_IMAGE_SIZE || chunkSize == 0
        || chunkSize > Settings::MaximumBinarySize) {
        return false;
    }

    // every chunk is full but the last one
    const uint64_t fullChunkCount = (imageSize + chunkSize - 1) / chunkSize;
    if (fullChunkCount > std::numeric_limits<uint32_t>::max()) {
        return false;
    }
    chunkCount = static_cast<uint32_t>(fullChunkCount);
    return true;
}

/*
 * Write the text of a value for JSON in its shortest form that reads back as the same double.
 * The classic locale keeps the decimal point a dot whatever the locale of the process is.
 */
[[nodiscard]] std::string getJsonNumber(const double value)
{
    // a value that JSON can not hold is null
    if (!std::isfinite(value)) {
        return "null";
    }

    // try more significant digits until the text reads back as the value
    static constexpr int maximumPrecision = std::numeric_limits<double>::max_digits10;
    std::string text;
    for (int precision = 1; precision <= maximumPrecision; ++precision) {
        std::ostringstream stream;
        stream.imbue(std::locale::classic());
        stream.precision(precision);
        stream << value;
        text = stream.str();
        std::istringstream readStream(text);
        readStream.imbue(std::locale::classic());
        double readValue = 0.0;
        readStream >> readValue;
        uint64_t readBits = 0;
        uint64_t valueBits = 0;
        std::memcpy(&readBits, &readValue, sizeof(readBits));
        std::memcpy(&valueBits, &value, sizeof(valueBits));
        if (!readStream.fail() && readBits == valueBits) {
            break;
        }
    }

    // expose the text
    return text;
}

} // namespace

Sample::Sample(const SampleValue &sampleValue)
    : GenericMessage()
    , sampleValue(sampleValue)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    if (!writeSampleValue(messageWriter, this->sampleValue)) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        this->sampleValue = SampleValue();
        return;
    }

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->sampleValue = SampleValue();
    }
}

Sample::Sample(const uint8_t *data, const size_t size)
    : GenericMessage()
    , sampleValue()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    this->messageStatusType = messageReader.open(data, size);
    if (!this->getValid()) {
        return;
    }

    // read the fields of the sample
    SampleValue readSampleValueOfMessage;
    if (!readSampleValue(messageReader.getObject(), readSampleValueOfMessage)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->sampleValue = readSampleValueOfMessage;
    this->bytes.assign(data, data + size);
}

const SampleValue &Sample::getSampleValue() const
{
    // expose the sample
    return this->sampleValue;
}

RowBatch::RowBatch(const std::string_view deviceName,
                   const uint64_t batchSequence,
                   const std::vector<SampleValue> &sampleValues)
    : GenericMessage()
    , deviceName(deviceName)
    , batchSequence(batchSequence)
    , sampleValues(sampleValues)
    , skippedCount(0)
{
    // write the fields in wire order, every sample must fit its encoding
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::ROW_BATCH_FIELD_COUNT));
    messageWriter.writeString(this->deviceName);
    messageWriter.writeUint(this->batchSequence);
    messageWriter.writeArray(static_cast<uint32_t>(this->sampleValues.size()));
    const bool samplesWritten = std::all_of(this->sampleValues.cbegin(),
                                            this->sampleValues.cend(),
                                            [&messageWriter](const SampleValue &sampleValue) {
                                                // write one row
                                                return writeSampleValue(messageWriter, sampleValue);
                                            });

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!samplesWritten
        || !getTextFits(this->deviceName, FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE)
        || this->sampleValues.size() > FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        this->bytes.clear();
    }
    if (!this->getValid()) {
        this->deviceName.clear();
        this->batchSequence = 0;
        this->sampleValues.clear();
    }
}

RowBatch::RowBatch(const uint8_t *data, const size_t size)
    : GenericMessage()
    , deviceName()
    , batchSequence(0)
    , sampleValues()
    , skippedCount(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         FleetDefinitions::ROW_BATCH_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::string readDeviceName;
    uint64_t readBatchSequence = 0;
    std::vector<msgpack::object> rowObjects;
    if (!MessageReader::readString(elements.at(0),
                                   FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE,
                                   readDeviceName)
        || !MessageReader::readUint64(elements.at(1), readBatchSequence)
        || !MessageReader::readArray(elements.at(2), 0, rowObjects)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // batch must hold at most the maximum samples
    if (rowObjects.size() > FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        return;
    }

    // read every row, a row of an unknown sensor kind is skipped and counted
    std::vector<SampleValue> readSampleValues;
    size_t readSkippedCount = 0;
    const bool readable = std::all_of(rowObjects.cbegin(),
                                      rowObjects.cend(),
                                      [&readSampleValues,
                                       &readSkippedCount](const msgpack::object &rowObject) {
                                          // row must be a sample
                                          SampleValue sampleValue;
                                          if (!readSampleValue(rowObject, sampleValue)) {
                                              return false;
                                          }

                                          // skip a row of an unknown sensor kind
                                          if (sampleValue.sensorKindType
                                              == FleetDefinitions::SensorKindType::UNKNOWN) {
                                              ++readSkippedCount;
                                              return true;
                                          }

                                          // keep the sample
                                          readSampleValues.push_back(sampleValue);
                                          return true;
                                      });
    if (!readable) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->deviceName = readDeviceName;
    this->batchSequence = readBatchSequence;
    this->sampleValues = readSampleValues;
    this->skippedCount = readSkippedCount;
    this->bytes.assign(data, data + size);
}

std::string RowBatch::getDeviceName() const
{
    // expose the device name
    return this->deviceName;
}

uint64_t RowBatch::getBatchSequence() const
{
    // expose the batch sequence
    return this->batchSequence;
}

const std::vector<SampleValue> &RowBatch::getSampleValues() const
{
    // expose the samples
    return this->sampleValues;
}

size_t RowBatch::getSkippedCount() const
{
    // expose the skipped count
    return this->skippedCount;
}

ColumnBatch::ColumnBatch(const std::string_view deviceName,
                         const uint64_t batchSequence,
                         const std::vector<SampleValue> &sampleValues,
                         const FleetDefinitions::NumberType numberType)
    : GenericMessage()
    , deviceName(deviceName)
    , batchSequence(batchSequence)
    , sampleValues(sampleValues)
    , skippedCount(0)
{
    // write the fields in wire order, every sample must fit the layout
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::COLUMN_BATCH_FIELD_COUNT));
    messageWriter.writeString(this->deviceName);
    messageWriter.writeUint(this->batchSequence);
    const bool columnsWritten = writeColumns(messageWriter, this->sampleValues, numberType);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!columnsWritten
        || !getTextFits(this->deviceName, FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE)
        || this->sampleValues.size() > FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        this->bytes.clear();
    }
    if (!this->getValid()) {
        this->deviceName.clear();
        this->batchSequence = 0;
        this->sampleValues.clear();
    }
}

ColumnBatch::ColumnBatch(const uint8_t *data, const size_t size)
    : GenericMessage()
    , deviceName()
    , batchSequence(0)
    , sampleValues()
    , skippedCount(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         FleetDefinitions::COLUMN_BATCH_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::string readDeviceName;
    uint64_t readBatchSequence = 0;
    std::vector<msgpack::object> columnObjects;
    if (!MessageReader::readString(elements.at(0),
                                   FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE,
                                   readDeviceName)
        || !MessageReader::readUint64(elements.at(1), readBatchSequence)
        || !MessageReader::readArray(elements.at(2), 0, columnObjects)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // read every column, a column that this version cannot read is skipped and counted
    std::vector<SampleValue> readSampleValues;
    size_t readSkippedCount = 0;
    const bool readable = std::all_of(columnObjects.cbegin(),
                                      columnObjects.cend(),
                                      [&readSampleValues,
                                       &readSkippedCount](const msgpack::object &columnObject) {
                                          return readColumn(columnObject,
                                                            readSampleValues,
                                                            readSkippedCount);
                                      });
    if (!readable) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // batch must hold at most the maximum samples
    if (readSampleValues.size() > FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        return;
    }

    // keep the fields and the bytes that they came from
    this->deviceName = readDeviceName;
    this->batchSequence = readBatchSequence;
    this->sampleValues = readSampleValues;
    this->skippedCount = readSkippedCount;
    this->bytes.assign(data, data + size);
}

std::string ColumnBatch::getDeviceName() const
{
    // expose the device name
    return this->deviceName;
}

uint64_t ColumnBatch::getBatchSequence() const
{
    // expose the batch sequence
    return this->batchSequence;
}

const std::vector<SampleValue> &ColumnBatch::getSampleValues() const
{
    // expose the samples
    return this->sampleValues;
}

size_t ColumnBatch::getSkippedCount() const
{
    // expose the skipped count
    return this->skippedCount;
}

PresenceUpdate::PresenceUpdate(const std::string_view deviceName,
                               const FleetDefinitions::PresenceStateType presenceStateType,
                               const std::string_view firmwareVersion,
                               const uint32_t sampleRate,
                               const std::chrono::milliseconds timeToLive)
    : GenericMessage()
    , deviceName(deviceName)
    , presenceStateType(presenceStateType)
    , firmwareVersion(firmwareVersion)
    , sampleRate(sampleRate)
    , timeToLive(timeToLive)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::PRESENCE_UPDATE_FIELD_COUNT));
    messageWriter.writeString(this->deviceName);
    messageWriter.writeUint(FleetDefinitions::fromPresenceStateType(this->presenceStateType));
    messageWriter.writeString(this->firmwareVersion);
    messageWriter.writeUint(this->sampleRate);
    messageWriter.writeUint(
        static_cast<uint64_t>(std::max(this->timeToLive.count(), static_cast<int64_t>(0))));

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!getTextFits(this->deviceName, FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE)
        || !getTextFits(this->firmwareVersion, FleetDefinitions::MAXIMUM_VERSION_SIZE)
        || this->presenceStateType == FleetDefinitions::PresenceStateType::UNKNOWN) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        this->bytes.clear();
    }
    if (!this->getValid()) {
        this->deviceName.clear();
        this->presenceStateType = FleetDefinitions::PresenceStateType::UNKNOWN;
        this->firmwareVersion.clear();
        this->sampleRate = 0;
        this->timeToLive = std::chrono::milliseconds::zero();
    }
}

PresenceUpdate::PresenceUpdate(const uint8_t *data, const size_t size)
    : GenericMessage()
    , deviceName()
    , presenceStateType(FleetDefinitions::PresenceStateType::UNKNOWN)
    , firmwareVersion()
    , sampleRate(0)
    , timeToLive(std::chrono::milliseconds::zero())
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, FleetDefinitions::PRESENCE_UPDATE_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::string readDeviceName;
    uint8_t presenceStateTypeAsInteger = 0;
    std::string readFirmwareVersion;
    uint32_t readSampleRate = 0;
    uint64_t readTimeToLive = 0;
    if (!MessageReader::readString(elements.at(0),
                                   FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE,
                                   readDeviceName)
        || !MessageReader::readUint8(elements.at(1), presenceStateTypeAsInteger)
        || !MessageReader::readString(elements.at(2),
                                      FleetDefinitions::MAXIMUM_VERSION_SIZE,
                                      readFirmwareVersion)
        || !MessageReader::readUint32(elements.at(3), readSampleRate)
        || !MessageReader::readUint64(elements.at(4), readTimeToLive)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // presence state must be one of the protocol and the time to live must fit
    const FleetDefinitions::PresenceStateType readPresenceStateType
        = FleetDefinitions::toPresenceStateType(presenceStateTypeAsInteger);
    if (readPresenceStateType == FleetDefinitions::PresenceStateType::UNKNOWN
        || readTimeToLive > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->deviceName = readDeviceName;
    this->presenceStateType = readPresenceStateType;
    this->firmwareVersion = readFirmwareVersion;
    this->sampleRate = readSampleRate;
    this->timeToLive = std::chrono::milliseconds(static_cast<int64_t>(readTimeToLive));
    this->bytes.assign(data, data + size);
}

std::string PresenceUpdate::getDeviceName() const
{
    // expose the device name
    return this->deviceName;
}

FleetDefinitions::PresenceStateType PresenceUpdate::getPresenceStateType() const
{
    // expose the presence state
    return this->presenceStateType;
}

std::string PresenceUpdate::getFirmwareVersion() const
{
    // expose the firmware version
    return this->firmwareVersion;
}

uint32_t PresenceUpdate::getSampleRate() const
{
    // expose the sample rate
    return this->sampleRate;
}

std::chrono::milliseconds PresenceUpdate::getTimeToLive() const
{
    // expose the time to live
    return this->timeToLive;
}

RegistryUpdate::RegistryUpdate(const RegistryEntry &registryEntry)
    : GenericMessage()
    , registryEntry(registryEntry)
{
    // write the fields of the entry
    MessageWriter::MessageWriter messageWriter;
    writeRegistryEntry(messageWriter, this->registryEntry);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!getRegistryEntryFits(this->registryEntry)
        || this->registryEntry.presenceStateType == FleetDefinitions::PresenceStateType::UNKNOWN) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        this->bytes.clear();
    }
    if (!this->getValid()) {
        this->registryEntry = RegistryEntry();
    }
}

RegistryUpdate::RegistryUpdate(const uint8_t *data, const size_t size)
    : GenericMessage()
    , registryEntry()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    this->messageStatusType = messageReader.open(data, size);
    if (!this->getValid()) {
        return;
    }

    // read the fields of the entry
    RegistryEntry readEntry;
    if (!readRegistryEntry(messageReader.getObject(), readEntry)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->registryEntry = readEntry;
    this->bytes.assign(data, data + size);
}

const RegistryEntry &RegistryUpdate::getRegistryEntry() const
{
    // expose the entry
    return this->registryEntry;
}

RegistryHeartbeat::RegistryHeartbeat(const uint64_t sequence, const uint64_t entryCount)
    : GenericMessage()
    , sequence(sequence)
    , entryCount(entryCount)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(
        static_cast<uint32_t>(FleetDefinitions::REGISTRY_HEARTBEAT_FIELD_COUNT));
    messageWriter.writeUint(this->sequence);
    messageWriter.writeUint(this->entryCount);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->sequence = 0;
        this->entryCount = 0;
    }
}

RegistryHeartbeat::RegistryHeartbeat(const uint8_t *data, const size_t size)
    : GenericMessage()
    , sequence(0)
    , entryCount(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, FleetDefinitions::REGISTRY_HEARTBEAT_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readSequence = 0;
    uint64_t readEntryCount = 0;
    if (!MessageReader::readUint64(elements.at(0), readSequence)
        || !MessageReader::readUint64(elements.at(1), readEntryCount)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->sequence = readSequence;
    this->entryCount = readEntryCount;
    this->bytes.assign(data, data + size);
}

uint64_t RegistryHeartbeat::getSequence() const
{
    // expose the sequence
    return this->sequence;
}

uint64_t RegistryHeartbeat::getEntryCount() const
{
    // expose the entry count
    return this->entryCount;
}

SnapshotRequest::SnapshotRequest(const std::string_view prefix,
                                 const std::string_view afterKey,
                                 const uint32_t maximumCount)
    : GenericMessage()
    , prefix(prefix)
    , afterKey(afterKey)
    , maximumCount(maximumCount)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::SNAPSHOT_REQUEST_FIELD_COUNT));
    messageWriter.writeString(this->prefix);
    messageWriter.writeString(this->afterKey);
    messageWriter.writeUint(this->maximumCount);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!getTextFits(this->prefix, FleetDefinitions::MAXIMUM_TOPIC_SIZE)
        || !getTextFits(this->afterKey, FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE)) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        this->bytes.clear();
    }
    if (!this->getValid()) {
        this->prefix.clear();
        this->afterKey.clear();
        this->maximumCount = 0;
    }
}

SnapshotRequest::SnapshotRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , prefix()
    , afterKey()
    , maximumCount(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, FleetDefinitions::SNAPSHOT_REQUEST_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::string readPrefix;
    std::string readAfterKey;
    uint32_t readMaximumCount = 0;
    if (!MessageReader::readString(elements.at(0), FleetDefinitions::MAXIMUM_TOPIC_SIZE, readPrefix)
        || !MessageReader::readString(elements.at(1),
                                      FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE,
                                      readAfterKey)
        || !MessageReader::readUint32(elements.at(2), readMaximumCount)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->prefix = readPrefix;
    this->afterKey = readAfterKey;
    this->maximumCount = readMaximumCount;
    this->bytes.assign(data, data + size);
}

std::string SnapshotRequest::getPrefix() const
{
    // expose the prefix
    return this->prefix;
}

std::string SnapshotRequest::getAfterKey() const
{
    // expose the after key
    return this->afterKey;
}

uint32_t SnapshotRequest::getMaximumCount() const
{
    // expose the maximum count
    return this->maximumCount;
}

SnapshotResponse::SnapshotResponse(const uint64_t sequence,
                                   const std::vector<RegistryEntry> &registryEntries,
                                   const bool complete)
    : GenericMessage()
    , sequence(sequence)
    , registryEntries(registryEntries)
    , complete(complete)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::SNAPSHOT_RESPONSE_FIELD_COUNT));
    messageWriter.writeUint(this->sequence);
    messageWriter.writeArray(static_cast<uint32_t>(this->registryEntries.size()));
    std::for_each(this->registryEntries.cbegin(),
                  this->registryEntries.cend(),
                  [&messageWriter](const RegistryEntry &registryEntry) {
                      // write one entry
                      writeRegistryEntry(messageWriter, registryEntry);
                  });
    messageWriter.writeBool(this->complete);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!std::all_of(this->registryEntries.cbegin(),
                     this->registryEntries.cend(),
                     getRegistryEntryFits)
        || this->registryEntries.size() > FleetSettings::SNAPSHOT_PAGE_ENTRY_COUNT) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        this->bytes.clear();
    }
    if (!this->getValid()) {
        this->sequence = 0;
        this->registryEntries.clear();
        this->complete = false;
    }
}

SnapshotResponse::SnapshotResponse(const uint8_t *data, const size_t size)
    : GenericMessage()
    , sequence(0)
    , registryEntries()
    , complete(false)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, FleetDefinitions::SNAPSHOT_RESPONSE_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readSequence = 0;
    std::vector<msgpack::object> entryObjects;
    bool readComplete = false;
    if (!MessageReader::readUint64(elements.at(0), readSequence)
        || !MessageReader::readArray(elements.at(1), 0, entryObjects)
        || !MessageReader::readBool(elements.at(2), readComplete)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // read every entry
    std::vector<RegistryEntry> readEntries;
    const bool readable = std::all_of(entryObjects.cbegin(),
                                      entryObjects.cend(),
                                      [&readEntries](const msgpack::object &entryObject) {
                                          // entry must be readable
                                          RegistryEntry registryEntry;
                                          if (!readRegistryEntry(entryObject, registryEntry)) {
                                              return false;
                                          }

                                          // keep the entry
                                          readEntries.push_back(registryEntry);
                                          return true;
                                      });
    if (!readable) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->sequence = readSequence;
    this->registryEntries = readEntries;
    this->complete = readComplete;
    this->bytes.assign(data, data + size);
}

uint64_t SnapshotResponse::getSequence() const
{
    // expose the sequence
    return this->sequence;
}

const std::vector<RegistryEntry> &SnapshotResponse::getRegistryEntries() const
{
    // expose the entries
    return this->registryEntries;
}

bool SnapshotResponse::getComplete() const
{
    // expose whether the page is the last one
    return this->complete;
}

DeviceCommandRequest::DeviceCommandRequest(
    const std::string_view deviceName,
    const FleetDefinitions::DeviceCommandType deviceCommandType,
    const uint32_t value)
    : GenericMessage()
    , deviceName(deviceName)
    , deviceCommandType(deviceCommandType)
    , value(value)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(
        static_cast<uint32_t>(FleetDefinitions::DEVICE_COMMAND_REQUEST_FIELD_COUNT));
    messageWriter.writeString(this->deviceName);
    messageWriter.writeUint(FleetDefinitions::fromDeviceCommandType(this->deviceCommandType));
    messageWriter.writeUint(this->value);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!getTextFits(this->deviceName, FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE)
        || this->deviceCommandType == FleetDefinitions::DeviceCommandType::UNKNOWN) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        this->bytes.clear();
    }
    if (!this->getValid()) {
        this->deviceName.clear();
        this->deviceCommandType = FleetDefinitions::DeviceCommandType::UNKNOWN;
        this->value = 0;
    }
}

DeviceCommandRequest::DeviceCommandRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , deviceName()
    , deviceCommandType(FleetDefinitions::DeviceCommandType::UNKNOWN)
    , value(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, FleetDefinitions::DEVICE_COMMAND_REQUEST_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    std::string readDeviceName;
    uint8_t deviceCommandTypeAsInteger = 0;
    uint32_t readValue = 0;
    if (!MessageReader::readString(elements.at(0),
                                   FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE,
                                   readDeviceName)
        || !MessageReader::readUint8(elements.at(1), deviceCommandTypeAsInteger)
        || !MessageReader::readUint32(elements.at(2), readValue)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // command must be one of the protocol
    const FleetDefinitions::DeviceCommandType readDeviceCommandType
        = FleetDefinitions::toDeviceCommandType(deviceCommandTypeAsInteger);
    if (readDeviceCommandType == FleetDefinitions::DeviceCommandType::UNKNOWN) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->deviceName = readDeviceName;
    this->deviceCommandType = readDeviceCommandType;
    this->value = readValue;
    this->bytes.assign(data, data + size);
}

std::string DeviceCommandRequest::getDeviceName() const
{
    // expose the device name
    return this->deviceName;
}

FleetDefinitions::DeviceCommandType DeviceCommandRequest::getDeviceCommandType() const
{
    // expose the command
    return this->deviceCommandType;
}

uint32_t DeviceCommandRequest::getValue() const
{
    // expose the value
    return this->value;
}

DeviceCommandResponse::DeviceCommandResponse(
    const std::string_view deviceName,
    const FleetDefinitions::DeviceCommandType deviceCommandType,
    const bool accepted,
    const uint32_t value)
    : GenericMessage()
    , deviceName(deviceName)
    , deviceCommandType(deviceCommandType)
    , accepted(accepted)
    , value(value)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(
        static_cast<uint32_t>(FleetDefinitions::DEVICE_COMMAND_RESPONSE_FIELD_COUNT));
    messageWriter.writeString(this->deviceName);
    messageWriter.writeUint(FleetDefinitions::fromDeviceCommandType(this->deviceCommandType));
    messageWriter.writeBool(this->accepted);
    messageWriter.writeUint(this->value);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!getTextFits(this->deviceName, FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE)) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        this->bytes.clear();
    }
    if (!this->getValid()) {
        this->deviceName.clear();
        this->deviceCommandType = FleetDefinitions::DeviceCommandType::UNKNOWN;
        this->accepted = false;
        this->value = 0;
    }
}

DeviceCommandResponse::DeviceCommandResponse(const uint8_t *data, const size_t size)
    : GenericMessage()
    , deviceName()
    , deviceCommandType(FleetDefinitions::DeviceCommandType::UNKNOWN)
    , accepted(false)
    , value(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(
        data, size, FleetDefinitions::DEVICE_COMMAND_RESPONSE_FIELD_COUNT, elements, messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order, an unknown command is answered as not accepted
    std::string readDeviceName;
    uint8_t deviceCommandTypeAsInteger = 0;
    bool readAccepted = false;
    uint32_t readValue = 0;
    if (!MessageReader::readString(elements.at(0),
                                   FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE,
                                   readDeviceName)
        || !MessageReader::readUint8(elements.at(1), deviceCommandTypeAsInteger)
        || !MessageReader::readBool(elements.at(2), readAccepted)
        || !MessageReader::readUint32(elements.at(3), readValue)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->deviceName = readDeviceName;
    this->deviceCommandType = FleetDefinitions::toDeviceCommandType(deviceCommandTypeAsInteger);
    this->accepted = readAccepted;
    this->value = readValue;
    this->bytes.assign(data, data + size);
}

std::string DeviceCommandResponse::getDeviceName() const
{
    // expose the device name
    return this->deviceName;
}

FleetDefinitions::DeviceCommandType DeviceCommandResponse::getDeviceCommandType() const
{
    // expose the command
    return this->deviceCommandType;
}

bool DeviceCommandResponse::getAccepted() const
{
    // expose whether the device accepted
    return this->accepted;
}

uint32_t DeviceCommandResponse::getValue() const
{
    // expose the value
    return this->value;
}

Manifest::Manifest(const uint64_t rolloutId,
                   const std::string_view version,
                   const uint64_t imageSize,
                   const uint32_t chunkSize,
                   const std::vector<uint8_t> &hash)
    : GenericMessage()
    , rolloutId(rolloutId)
    , version(version)
    , imageSize(imageSize)
    , chunkSize(chunkSize)
    , chunkCount(0)
    , hash(hash)
{
    // sizes and the hash must be those of a rollout
    const bool sizesValid = getImageChunkCount(this->imageSize, this->chunkSize, this->chunkCount);

    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::MANIFEST_FIELD_COUNT));
    messageWriter.writeUint(this->rolloutId);
    messageWriter.writeString(this->version);
    messageWriter.writeUint(this->imageSize);
    messageWriter.writeUint(this->chunkSize);
    messageWriter.writeUint(this->chunkCount);
    messageWriter.writeBinary(this->hash.data(), this->hash.size());

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!sizesValid || this->hash.size() != Definitions::HASH_SIZE
        || !getTextFits(this->version, FleetDefinitions::MAXIMUM_VERSION_SIZE)) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        this->bytes.clear();
    }
    if (!this->getValid()) {
        this->rolloutId = 0;
        this->version.clear();
        this->imageSize = 0;
        this->chunkSize = 0;
        this->chunkCount = 0;
        this->hash.clear();
    }
}

Manifest::Manifest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , rolloutId(0)
    , version()
    , imageSize(0)
    , chunkSize(0)
    , chunkCount(0)
    , hash()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         FleetDefinitions::MANIFEST_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readRolloutId = 0;
    std::string readVersion;
    uint64_t readImageSize = 0;
    uint32_t readChunkSize = 0;
    uint32_t readChunkCount = 0;
    std::vector<uint8_t> readHash;
    if (!MessageReader::readUint64(elements.at(0), readRolloutId)
        || !MessageReader::readString(elements.at(1),
                                      FleetDefinitions::MAXIMUM_VERSION_SIZE,
                                      readVersion)
        || !MessageReader::readUint64(elements.at(2), readImageSize)
        || !MessageReader::readUint32(elements.at(3), readChunkSize)
        || !MessageReader::readUint32(elements.at(4), readChunkCount)
        || !MessageReader::readBinary(elements.at(5), Definitions::HASH_SIZE, readHash)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // chunk count must follow from the sizes and the hash must be whole
    uint32_t expectedChunkCount = 0;
    if (!getImageChunkCount(readImageSize, readChunkSize, expectedChunkCount)
        || expectedChunkCount != readChunkCount || readHash.size() != Definitions::HASH_SIZE) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->rolloutId = readRolloutId;
    this->version = readVersion;
    this->imageSize = readImageSize;
    this->chunkSize = readChunkSize;
    this->chunkCount = readChunkCount;
    this->hash = readHash;
    this->bytes.assign(data, data + size);
}

uint64_t Manifest::getRolloutId() const
{
    // expose the rollout id
    return this->rolloutId;
}

std::string Manifest::getVersion() const
{
    // expose the version
    return this->version;
}

uint64_t Manifest::getImageSize() const
{
    // expose the image size
    return this->imageSize;
}

uint32_t Manifest::getChunkSize() const
{
    // expose the chunk size
    return this->chunkSize;
}

uint32_t Manifest::getChunkCount() const
{
    // expose the chunk count
    return this->chunkCount;
}

const std::vector<uint8_t> &Manifest::getHash() const
{
    // expose the hash
    return this->hash;
}

ChunkRequest::ChunkRequest(const uint64_t rolloutId,
                           const std::string_view deviceName,
                           const uint32_t chunkIndex,
                           const uint32_t confirmedChunkCount)
    : GenericMessage()
    , rolloutId(rolloutId)
    , deviceName(deviceName)
    , chunkIndex(chunkIndex)
    , confirmedChunkCount(confirmedChunkCount)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::CHUNK_REQUEST_FIELD_COUNT));
    messageWriter.writeUint(this->rolloutId);
    messageWriter.writeString(this->deviceName);
    messageWriter.writeUint(this->chunkIndex);
    messageWriter.writeUint(this->confirmedChunkCount);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!getTextFits(this->deviceName, FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE)) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        this->bytes.clear();
    }
    if (!this->getValid()) {
        this->rolloutId = 0;
        this->deviceName.clear();
        this->chunkIndex = 0;
        this->confirmedChunkCount = 0;
    }
}

ChunkRequest::ChunkRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , rolloutId(0)
    , deviceName()
    , chunkIndex(0)
    , confirmedChunkCount(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         FleetDefinitions::CHUNK_REQUEST_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readRolloutId = 0;
    std::string readDeviceName;
    uint32_t readChunkIndex = 0;
    uint32_t readConfirmedChunkCount = 0;
    if (!MessageReader::readUint64(elements.at(0), readRolloutId)
        || !MessageReader::readString(elements.at(1),
                                      FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE,
                                      readDeviceName)
        || !MessageReader::readUint32(elements.at(2), readChunkIndex)
        || !MessageReader::readUint32(elements.at(3), readConfirmedChunkCount)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->rolloutId = readRolloutId;
    this->deviceName = readDeviceName;
    this->chunkIndex = readChunkIndex;
    this->confirmedChunkCount = readConfirmedChunkCount;
    this->bytes.assign(data, data + size);
}

uint64_t ChunkRequest::getRolloutId() const
{
    // expose the rollout id
    return this->rolloutId;
}

std::string ChunkRequest::getDeviceName() const
{
    // expose the device name
    return this->deviceName;
}

uint32_t ChunkRequest::getChunkIndex() const
{
    // expose the chunk index
    return this->chunkIndex;
}

uint32_t ChunkRequest::getConfirmedChunkCount() const
{
    // expose the confirmed chunk count
    return this->confirmedChunkCount;
}

Chunk::Chunk(const uint64_t rolloutId,
             const uint32_t chunkIndex,
             const std::vector<uint8_t> &chunkData)
    : GenericMessage()
    , rolloutId(rolloutId)
    , chunkIndex(chunkIndex)
    , chunkData(chunkData)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::CHUNK_FIELD_COUNT));
    messageWriter.writeUint(this->rolloutId);
    messageWriter.writeUint(this->chunkIndex);
    messageWriter.writeBinary(this->chunkData.data(), this->chunkData.size());

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->rolloutId = 0;
        this->chunkIndex = 0;
        this->chunkData.clear();
    }
}

Chunk::Chunk(const uint8_t *data, const size_t size)
    : GenericMessage()
    , rolloutId(0)
    , chunkIndex(0)
    , chunkData()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         FleetDefinitions::CHUNK_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readRolloutId = 0;
    uint32_t readChunkIndex = 0;
    std::vector<uint8_t> readChunkData;
    if (!MessageReader::readUint64(elements.at(0), readRolloutId)
        || !MessageReader::readUint32(elements.at(1), readChunkIndex)
        || !MessageReader::readBinary(elements.at(2), Settings::MaximumBinarySize, readChunkData)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->rolloutId = readRolloutId;
    this->chunkIndex = readChunkIndex;
    this->chunkData = readChunkData;
    this->bytes.assign(data, data + size);
}

uint64_t Chunk::getRolloutId() const
{
    // expose the rollout id
    return this->rolloutId;
}

uint32_t Chunk::getChunkIndex() const
{
    // expose the chunk index
    return this->chunkIndex;
}

const std::vector<uint8_t> &Chunk::getChunkData() const
{
    // expose the chunk data
    return this->chunkData;
}

RolloutStatus::RolloutStatus(const uint64_t rolloutId,
                             const std::string_view deviceName,
                             const FleetDefinitions::RolloutStateType rolloutStateType,
                             const std::string_view version,
                             const uint32_t confirmedChunkCount,
                             const uint32_t resumeCount,
                             const std::string_view detail)
    : GenericMessage()
    , rolloutId(rolloutId)
    , deviceName(deviceName)
    , rolloutStateType(rolloutStateType)
    , version(version)
    , confirmedChunkCount(confirmedChunkCount)
    , resumeCount(resumeCount)
    , detail(detail)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(FleetDefinitions::ROLLOUT_STATUS_FIELD_COUNT));
    messageWriter.writeUint(this->rolloutId);
    messageWriter.writeString(this->deviceName);
    messageWriter.writeUint(FleetDefinitions::fromRolloutStateType(this->rolloutStateType));
    messageWriter.writeString(this->version);
    messageWriter.writeUint(this->confirmedChunkCount);
    messageWriter.writeUint(this->resumeCount);
    messageWriter.writeString(this->detail);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!getTextFits(this->deviceName, FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE)
        || !getTextFits(this->version, FleetDefinitions::MAXIMUM_VERSION_SIZE)
        || !getTextFits(this->detail, FleetDefinitions::MAXIMUM_DETAIL_SIZE)
        || this->rolloutStateType == FleetDefinitions::RolloutStateType::UNKNOWN) {
        this->messageStatusType = Definitions::MessageStatusType::LIMIT_EXCEEDED;
        this->bytes.clear();
    }
    if (!this->getValid()) {
        this->rolloutId = 0;
        this->deviceName.clear();
        this->rolloutStateType = FleetDefinitions::RolloutStateType::UNKNOWN;
        this->version.clear();
        this->confirmedChunkCount = 0;
        this->resumeCount = 0;
        this->detail.clear();
    }
}

RolloutStatus::RolloutStatus(const uint8_t *data, const size_t size)
    : GenericMessage()
    , rolloutId(0)
    , deviceName()
    , rolloutStateType(FleetDefinitions::RolloutStateType::UNKNOWN)
    , version()
    , confirmedChunkCount(0)
    , resumeCount(0)
    , detail()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedMessageStatusType(data,
                                                         size,
                                                         FleetDefinitions::ROLLOUT_STATUS_FIELD_COUNT,
                                                         elements,
                                                         messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readRolloutId = 0;
    std::string readDeviceName;
    uint8_t rolloutStateTypeAsInteger = 0;
    std::string readVersion;
    uint32_t readConfirmedChunkCount = 0;
    uint32_t readResumeCount = 0;
    std::string readDetail;
    if (!MessageReader::readUint64(elements.at(0), readRolloutId)
        || !MessageReader::readString(elements.at(1),
                                      FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE,
                                      readDeviceName)
        || !MessageReader::readUint8(elements.at(2), rolloutStateTypeAsInteger)
        || !MessageReader::readString(elements.at(3),
                                      FleetDefinitions::MAXIMUM_VERSION_SIZE,
                                      readVersion)
        || !MessageReader::readUint32(elements.at(4), readConfirmedChunkCount)
        || !MessageReader::readUint32(elements.at(5), readResumeCount)
        || !MessageReader::readString(elements.at(6),
                                      FleetDefinitions::MAXIMUM_DETAIL_SIZE,
                                      readDetail)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // state must be one of the protocol
    const FleetDefinitions::RolloutStateType readRolloutStateType
        = FleetDefinitions::toRolloutStateType(rolloutStateTypeAsInteger);
    if (readRolloutStateType == FleetDefinitions::RolloutStateType::UNKNOWN) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->rolloutId = readRolloutId;
    this->deviceName = readDeviceName;
    this->rolloutStateType = readRolloutStateType;
    this->version = readVersion;
    this->confirmedChunkCount = readConfirmedChunkCount;
    this->resumeCount = readResumeCount;
    this->detail = readDetail;
    this->bytes.assign(data, data + size);
}

uint64_t RolloutStatus::getRolloutId() const
{
    // expose the rollout id
    return this->rolloutId;
}

std::string RolloutStatus::getDeviceName() const
{
    // expose the device name
    return this->deviceName;
}

FleetDefinitions::RolloutStateType RolloutStatus::getRolloutStateType() const
{
    // expose the rollout state
    return this->rolloutStateType;
}

std::string RolloutStatus::getVersion() const
{
    // expose the version
    return this->version;
}

uint32_t RolloutStatus::getConfirmedChunkCount() const
{
    // expose the confirmed chunk count
    return this->confirmedChunkCount;
}

uint32_t RolloutStatus::getResumeCount() const
{
    // expose the resume count
    return this->resumeCount;
}

std::string RolloutStatus::getDetail() const
{
    // expose the detail
    return this->detail;
}

size_t getRowBatchMapSize(const std::string_view deviceName,
                          const uint64_t batchSequence,
                          const std::vector<SampleValue> &sampleValues)
{
    // write the batch with a field name before every value
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeMap(static_cast<uint32_t>(FleetDefinitions::ROW_BATCH_FIELD_COUNT));
    messageWriter.writeString("device");
    messageWriter.writeString(deviceName);
    messageWriter.writeString("sequence");
    messageWriter.writeUint(batchSequence);
    messageWriter.writeString("samples");
    messageWriter.writeArray(static_cast<uint32_t>(sampleValues.size()));
    std::for_each(sampleValues.cbegin(),
                  sampleValues.cend(),
                  [&messageWriter](const SampleValue &sampleValue) {
                      // write one row as a map
                      messageWriter.writeMap(
                          static_cast<uint32_t>(FleetDefinitions::SAMPLE_FIELD_COUNT));
                      messageWriter.writeString("kind");
                      messageWriter.writeUint(
                          FleetDefinitions::fromSensorKindType(sampleValue.sensorKindType));
                      messageWriter.writeString("time");
                      messageWriter.writeTimestamp(sampleValue.sampleTime);

                      // value in the encoding of the row form, so only the field names differ
                      const FleetDefinitions::SensorProperties sensorProperties
                          = FleetDefinitions::getSensorProperties(sampleValue.sensorKindType);
                      int64_t scaledValue = 0;
                      messageWriter.writeString("value");
                      if (getIntegerNumberType(sensorProperties.numberType)
                          && getScaledValue(sampleValue.value,
                                            sensorProperties.scale,
                                            sensorProperties.numberType,
                                            scaledValue)) {
                          messageWriter.writeInt(scaledValue);
                      } else {
                          messageWriter.writeDouble(sampleValue.value);
                      }
                      messageWriter.writeString("quality");
                      messageWriter.writeUint(sampleValue.qualityFlags);
                  });

    // size of a valid batch, zero otherwise
    return messageWriter.getValid() ? messageWriter.getBytes().size() : 0;
}

size_t getRowBatchJsonSize(const std::string_view deviceName,
                           const uint64_t batchSequence,
                           const std::vector<SampleValue> &sampleValues)
{
    // write the batch as compact JSON with the sensor names and the times in milliseconds
    std::string json = "{\"device\":\"" + std::string(deviceName)
                       + "\",\"sequence\":" + std::to_string(batchSequence) + ",\"samples\":[";
    for (size_t sampleIndex = 0; sampleIndex < sampleValues.size(); ++sampleIndex) {
        const SampleValue &sampleValue = sampleValues.at(sampleIndex);
        json += sampleIndex == 0 ? "{" : ",{";
        json += "\"kind\":\""
                + std::string(FleetDefinitions::getSensorProperties(sampleValue.sensorKindType).name)
                + "\",\"time\":" + std::to_string(sampleValue.sampleTime.count())
                + ",\"value\":" + getJsonNumber(sampleValue.value)
                + ",\"quality\":" + std::to_string(sampleValue.qualityFlags) + "}";
    }
    json += "]}";

    // size of the text
    return json.size();
}

} // namespace netcom::FleetMessages
