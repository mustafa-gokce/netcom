#ifndef NETCOM_FLEET_MESSAGES_H
#define NETCOM_FLEET_MESSAGES_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../../../message/include/ControlMessages.h"
#include "../include/FleetDefinitions.h"

namespace netcom::FleetMessages {

/*
 * Sample of one sensor: its kind, its wall time, its value and its quality flags.
 */
struct SampleValue
{
    FleetDefinitions::SensorKindType sensorKindType
        = FleetDefinitions::SensorKindType::UNKNOWN; // kind of the sensor
    std::chrono::milliseconds sampleTime
        = std::chrono::milliseconds::zero(); // wall time of the sample in milliseconds since 1970
    double value = 0.0;                      // value in the unit of the sensor kind
    uint8_t qualityFlags = 0;                // quality flag bits of the sample
};

/*
 * Entry of the device registry: a device, the registry sequence of its last change and its presence.
 */
struct RegistryEntry
{
    std::string deviceName; // name of the device, the key of the entry
    uint64_t sequence = 0;  // registry sequence of the last change of the entry
    FleetDefinitions::PresenceStateType presenceStateType
        = FleetDefinitions::PresenceStateType::UNKNOWN; // presence, OFFLINE and EXPIRED remove the entry
    std::string firmwareVersion;                        // firmware version that the device runs
    uint32_t sampleRate = 0; // samples per second of every sensor of the device
    std::chrono::milliseconds timeToLive
        = std::chrono::milliseconds::zero(); // silence after which the registry removes the entry
    std::chrono::milliseconds lastSeenTime = std::chrono::milliseconds::
        zero(); // wall time of the last presence update in milliseconds since 1970
};

class Sample final : public ControlMessages::GenericMessage
{
public:
    /*
     * One sample on the live path, the body of a SAMPLE envelope on the topic site.device.sensor.
     * The fields are the array [sensor kind, sample time as the timestamp extension, value, quality flags].
     * The value is a float 64 for a sensor whose number type is a float and a scaled integer otherwise.
     * Decoding accepts both forms for every sensor kind, so a newer device may change the encoding.
     */
    explicit Sample(const SampleValue &sampleValue);
    explicit Sample(const uint8_t *data, size_t size);
    ~Sample() = default;

    // default copy constructor and copy assignment operator
    Sample(const Sample &) = default;
    Sample &operator=(const Sample &) = default;

    // default move constructor and move assignment operator
    Sample(Sample &&) = default;
    Sample &operator=(Sample &&) = default;

public:
    /*
     * Get the sample, a scaled integer comes back divided by the scale of its sensor kind.
     */
    [[nodiscard]] const SampleValue &getSampleValue() const;

private:
    SampleValue sampleValue; // sample of the message
};

class RowBatch final : public ControlMessages::GenericMessage
{
public:
    /*
     * Samples of one device on the durable path in the row layout, the body of a ROW_BATCH envelope.
     * The fields are the array [device name, batch sequence, rows], every row is the array of a Sample.
     * The batch sequence grows by one per batch of the device, so the recorder can count missing batches.
     * More samples than the maximum batch sample count give LIMIT_EXCEEDED.
     */
    explicit RowBatch(std::string_view deviceName,
                      uint64_t batchSequence,
                      const std::vector<SampleValue> &sampleValues);
    explicit RowBatch(const uint8_t *data, size_t size);
    ~RowBatch() = default;

    // default copy constructor and copy assignment operator
    RowBatch(const RowBatch &) = default;
    RowBatch &operator=(const RowBatch &) = default;

    // default move constructor and move assignment operator
    RowBatch(RowBatch &&) = default;
    RowBatch &operator=(RowBatch &&) = default;

public:
    /*
     * Get the name of the device of the batch.
     */
    [[nodiscard]] std::string getDeviceName() const;

    /*
     * Get the batch sequence of the device.
     */
    [[nodiscard]] uint64_t getBatchSequence() const;

    /*
     * Get the samples of the batch in their order.
     */
    [[nodiscard]] const std::vector<SampleValue> &getSampleValues() const;

    /*
     * Get the number of rows that were skipped because their sensor kind is unknown.
     */
    [[nodiscard]] size_t getSkippedCount() const;

private:
    std::string deviceName;                // name of the device
    uint64_t batchSequence;                // batch sequence of the device
    std::vector<SampleValue> sampleValues; // samples of the batch
    size_t skippedCount;                   // rows of an unknown sensor kind
};

class ColumnBatch final : public ControlMessages::GenericMessage
{
public:
    /*
     * Samples of one device on the durable path in the column layout, the body of a COLUMN_BATCH envelope.
     * The fields are the array [device name, batch sequence, columns], one column per sensor kind of the batch.
     * A column is the array [sensor kind, number type, base time, time deltas, values, qualities].
     * The base time is the timestamp extension of the first sample of the column.
     * The time deltas are a bin of unsigned 32-bit milliseconds after the base time, little-endian.
     * The values are a bin of elements of the number type, little-endian, IEEE 754 for the floats.
     * The qualities are a bin of one byte of quality flags per sample.
     * The number type UNKNOWN takes the number type of every sensor kind from its properties.
     * A delta that does not fit 32 bits, or a scaled value outside its integer type, gives LIMIT_EXCEEDED.
     */
    explicit ColumnBatch(
        std::string_view deviceName,
        uint64_t batchSequence,
        const std::vector<SampleValue> &sampleValues,
        FleetDefinitions::NumberType numberType = FleetDefinitions::NumberType::UNKNOWN);
    explicit ColumnBatch(const uint8_t *data, size_t size);
    ~ColumnBatch() = default;

    // default copy constructor and copy assignment operator
    ColumnBatch(const ColumnBatch &) = default;
    ColumnBatch &operator=(const ColumnBatch &) = default;

    // default move constructor and move assignment operator
    ColumnBatch(ColumnBatch &&) = default;
    ColumnBatch &operator=(ColumnBatch &&) = default;

public:
    /*
     * Get the name of the device of the batch.
     */
    [[nodiscard]] std::string getDeviceName() const;

    /*
     * Get the batch sequence of the device.
     */
    [[nodiscard]] uint64_t getBatchSequence() const;

    /*
     * Get the samples of the batch column by column, in the order of their sensor kinds and then of their times.
     */
    [[nodiscard]] const std::vector<SampleValue> &getSampleValues() const;

    /*
     * Get the number of columns that were skipped because their sensor kind or their number type is unknown.
     */
    [[nodiscard]] size_t getSkippedCount() const;

private:
    std::string deviceName;                // name of the device
    uint64_t batchSequence;                // batch sequence of the device
    std::vector<SampleValue> sampleValues; // samples of the batch
    size_t skippedCount;                   // columns of an unknown sensor kind or number type
};

class PresenceUpdate final : public ControlMessages::GenericMessage
{
public:
    /*
     * Presence of a device for the registry, the body of a PRESENCE_UPDATE envelope over PUSH.
     * The fields are the array [device name, presence state, firmware version, sample rate, time to live].
     * A device renews its presence before its time to live passes and says OFFLINE when it stops.
     */
    explicit PresenceUpdate(std::string_view deviceName,
                            FleetDefinitions::PresenceStateType presenceStateType,
                            std::string_view firmwareVersion,
                            uint32_t sampleRate,
                            std::chrono::milliseconds timeToLive);
    explicit PresenceUpdate(const uint8_t *data, size_t size);
    ~PresenceUpdate() = default;

    // default copy constructor and copy assignment operator
    PresenceUpdate(const PresenceUpdate &) = default;
    PresenceUpdate &operator=(const PresenceUpdate &) = default;

    // default move constructor and move assignment operator
    PresenceUpdate(PresenceUpdate &&) = default;
    PresenceUpdate &operator=(PresenceUpdate &&) = default;

public:
    /*
     * Get the name of the device.
     */
    [[nodiscard]] std::string getDeviceName() const;

    /*
     * Get the presence state of the device.
     */
    [[nodiscard]] FleetDefinitions::PresenceStateType getPresenceStateType() const;

    /*
     * Get the firmware version of the device.
     */
    [[nodiscard]] std::string getFirmwareVersion() const;

    /*
     * Get the samples per second of the device.
     */
    [[nodiscard]] uint32_t getSampleRate() const;

    /*
     * Get the silence after which the registry removes the device.
     */
    [[nodiscard]] std::chrono::milliseconds getTimeToLive() const;

private:
    std::string deviceName;                                // name of the device
    FleetDefinitions::PresenceStateType presenceStateType; // presence state of the device
    std::string firmwareVersion;                           // firmware version of the device
    uint32_t sampleRate;                                   // samples per second of the device
    std::chrono::milliseconds timeToLive;                  // silence that removes the device
};

class RegistryUpdate final : public ControlMessages::GenericMessage
{
public:
    /*
     * Change of one registry entry, the body of a REGISTRY_UPDATE envelope on the topic of the device name.
     * The fields are the array of the entry with the last seen time as the timestamp extension:
     * [device name, sequence, presence state, firmware version, sample rate, time to live, last seen time].
     * The registry sequence travels in the body, because the envelope request id is the sequence of the topic.
     */
    explicit RegistryUpdate(const RegistryEntry &registryEntry);
    explicit RegistryUpdate(const uint8_t *data, size_t size);
    ~RegistryUpdate() = default;

    // default copy constructor and copy assignment operator
    RegistryUpdate(const RegistryUpdate &) = default;
    RegistryUpdate &operator=(const RegistryUpdate &) = default;

    // default move constructor and move assignment operator
    RegistryUpdate(RegistryUpdate &&) = default;
    RegistryUpdate &operator=(RegistryUpdate &&) = default;

public:
    /*
     * Get the changed entry.
     */
    [[nodiscard]] const RegistryEntry &getRegistryEntry() const;

private:
    RegistryEntry registryEntry; // changed entry
};

class RegistryHeartbeat final : public ControlMessages::GenericMessage
{
public:
    /*
     * Heartbeat of the registry, the body of a REGISTRY_HEARTBEAT envelope on the registry heartbeat topic.
     * The fields are the array [sequence, entry count].
     * A mirror that hears it knows that the registry lives and how many entries a whole replica holds at that sequence.
     */
    explicit RegistryHeartbeat(uint64_t sequence, uint64_t entryCount);
    explicit RegistryHeartbeat(const uint8_t *data, size_t size);
    ~RegistryHeartbeat() = default;

    // default copy constructor and copy assignment operator
    RegistryHeartbeat(const RegistryHeartbeat &) = default;
    RegistryHeartbeat &operator=(const RegistryHeartbeat &) = default;

    // default move constructor and move assignment operator
    RegistryHeartbeat(RegistryHeartbeat &&) = default;
    RegistryHeartbeat &operator=(RegistryHeartbeat &&) = default;

public:
    /*
     * Get the registry sequence of the last change.
     */
    [[nodiscard]] uint64_t getSequence() const;

    /*
     * Get the number of entries of the registry.
     */
    [[nodiscard]] uint64_t getEntryCount() const;

private:
    uint64_t sequence;   // registry sequence of the last change
    uint64_t entryCount; // entries of the registry
};

class SnapshotRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request of one page of the registry, the body of a SNAPSHOT_REQUEST envelope.
     * The fields are the array [prefix, after key, maximum count].
     * The page holds the entries of the prefix whose device names follow the after key.
     * An empty after key starts at the first entry.
     * The registry answers at most the snapshot page entry count of FleetSettings, whatever the maximum count says.
     */
    explicit SnapshotRequest(std::string_view prefix,
                             std::string_view afterKey,
                             uint32_t maximumCount);
    explicit SnapshotRequest(const uint8_t *data, size_t size);
    ~SnapshotRequest() = default;

    // default copy constructor and copy assignment operator
    SnapshotRequest(const SnapshotRequest &) = default;
    SnapshotRequest &operator=(const SnapshotRequest &) = default;

    // default move constructor and move assignment operator
    SnapshotRequest(SnapshotRequest &&) = default;
    SnapshotRequest &operator=(SnapshotRequest &&) = default;

public:
    /*
     * Get the prefix of the device names, empty for the whole registry.
     */
    [[nodiscard]] std::string getPrefix() const;

    /*
     * Get the device name after which the page starts, empty for the first page.
     */
    [[nodiscard]] std::string getAfterKey() const;

    /*
     * Get the most entries that the client wants in the page.
     */
    [[nodiscard]] uint32_t getMaximumCount() const;

private:
    std::string prefix;    // prefix of the device names
    std::string afterKey;  // device name after which the page starts
    uint32_t maximumCount; // most entries of the page
};

class SnapshotResponse final : public ControlMessages::GenericMessage
{
public:
    /*
     * Page of the registry, the body of a SNAPSHOT_RESPONSE envelope.
     * The fields are the array [sequence, entries, complete].
     * The sequence is that of the registry when the page was taken, the entries follow the order of their names.
     * Complete tells whether the page is the last one of the prefix.
     */
    explicit SnapshotResponse(uint64_t sequence,
                              const std::vector<RegistryEntry> &registryEntries,
                              bool complete);
    explicit SnapshotResponse(const uint8_t *data, size_t size);
    ~SnapshotResponse() = default;

    // default copy constructor and copy assignment operator
    SnapshotResponse(const SnapshotResponse &) = default;
    SnapshotResponse &operator=(const SnapshotResponse &) = default;

    // default move constructor and move assignment operator
    SnapshotResponse(SnapshotResponse &&) = default;
    SnapshotResponse &operator=(SnapshotResponse &&) = default;

public:
    /*
     * Get the registry sequence when the page was taken.
     */
    [[nodiscard]] uint64_t getSequence() const;

    /*
     * Get the entries of the page in the order of their device names.
     */
    [[nodiscard]] const std::vector<RegistryEntry> &getRegistryEntries() const;

    /*
     * Get whether the page is the last one of the prefix.
     */
    [[nodiscard]] bool getComplete() const;

private:
    uint64_t sequence;                          // registry sequence of the page
    std::vector<RegistryEntry> registryEntries; // entries of the page
    bool complete;                              // page is the last one
};

class DeviceCommandRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Command for one simulated device over the command channel, the body of a DEVICE_COMMAND_REQUEST envelope.
     * The fields are the array [device name, device command, value].
     */
    explicit DeviceCommandRequest(std::string_view deviceName,
                                  FleetDefinitions::DeviceCommandType deviceCommandType,
                                  uint32_t value);
    explicit DeviceCommandRequest(const uint8_t *data, size_t size);
    ~DeviceCommandRequest() = default;

    // default copy constructor and copy assignment operator
    DeviceCommandRequest(const DeviceCommandRequest &) = default;
    DeviceCommandRequest &operator=(const DeviceCommandRequest &) = default;

    // default move constructor and move assignment operator
    DeviceCommandRequest(DeviceCommandRequest &&) = default;
    DeviceCommandRequest &operator=(DeviceCommandRequest &&) = default;

public:
    /*
     * Get the name of the device.
     */
    [[nodiscard]] std::string getDeviceName() const;

    /*
     * Get the command.
     */
    [[nodiscard]] FleetDefinitions::DeviceCommandType getDeviceCommandType() const;

    /*
     * Get the value of the command, such as the new sample rate.
     */
    [[nodiscard]] uint32_t getValue() const;

private:
    std::string deviceName;                                // name of the device
    FleetDefinitions::DeviceCommandType deviceCommandType; // command
    uint32_t value;                                        // value of the command
};

class DeviceCommandResponse final : public ControlMessages::GenericMessage
{
public:
    /*
     * Answer of a simulated device to a command, the body of a DEVICE_COMMAND_RESPONSE envelope.
     * The fields are the array [device name, device command, accepted, value], the value is the rate afterwards.
     */
    explicit DeviceCommandResponse(std::string_view deviceName,
                                   FleetDefinitions::DeviceCommandType deviceCommandType,
                                   bool accepted,
                                   uint32_t value);
    explicit DeviceCommandResponse(const uint8_t *data, size_t size);
    ~DeviceCommandResponse() = default;

    // default copy constructor and copy assignment operator
    DeviceCommandResponse(const DeviceCommandResponse &) = default;
    DeviceCommandResponse &operator=(const DeviceCommandResponse &) = default;

    // default move constructor and move assignment operator
    DeviceCommandResponse(DeviceCommandResponse &&) = default;
    DeviceCommandResponse &operator=(DeviceCommandResponse &&) = default;

public:
    /*
     * Get the name of the device.
     */
    [[nodiscard]] std::string getDeviceName() const;

    /*
     * Get the answered command.
     */
    [[nodiscard]] FleetDefinitions::DeviceCommandType getDeviceCommandType() const;

    /*
     * Get whether the device accepted the command.
     */
    [[nodiscard]] bool getAccepted() const;

    /*
     * Get the value of the device after the command, such as its sample rate.
     */
    [[nodiscard]] uint32_t getValue() const;

private:
    std::string deviceName;                                // name of the device
    FleetDefinitions::DeviceCommandType deviceCommandType; // answered command
    bool accepted;                                         // device accepted the command
    uint32_t value;                                        // value after the command
};

class Manifest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Firmware image of a rollout, the body of a MANIFEST envelope on the topic rollout.<site> and in answers.
     * The fields are the array [rollout id, version, image size, chunk size, chunk count, hash].
     * The hash is the 32-byte BLAKE2b hash of the whole image from Crypto::getHash.
     * A chunk count that does not match the image size and the chunk size gives MALFORMED_PAYLOAD.
     */
    explicit Manifest(uint64_t rolloutId,
                      std::string_view version,
                      uint64_t imageSize,
                      uint32_t chunkSize,
                      const std::vector<uint8_t> &hash);
    explicit Manifest(const uint8_t *data, size_t size);
    ~Manifest() = default;

    // default copy constructor and copy assignment operator
    Manifest(const Manifest &) = default;
    Manifest &operator=(const Manifest &) = default;

    // default move constructor and move assignment operator
    Manifest(Manifest &&) = default;
    Manifest &operator=(Manifest &&) = default;

public:
    /*
     * Get the id of the rollout.
     */
    [[nodiscard]] uint64_t getRolloutId() const;

    /*
     * Get the firmware version of the image.
     */
    [[nodiscard]] std::string getVersion() const;

    /*
     * Get the size of the image in bytes.
     */
    [[nodiscard]] uint64_t getImageSize() const;

    /*
     * Get the size of every chunk but the last one in bytes.
     */
    [[nodiscard]] uint32_t getChunkSize() const;

    /*
     * Get the number of chunks of the image.
     */
    [[nodiscard]] uint32_t getChunkCount() const;

    /*
     * Get the hash of the whole image.
     */
    [[nodiscard]] const std::vector<uint8_t> &getHash() const;

private:
    uint64_t rolloutId;        // id of the rollout
    std::string version;       // firmware version of the image
    uint64_t imageSize;        // bytes of the image
    uint32_t chunkSize;        // bytes of a chunk
    uint32_t chunkCount;       // chunks of the image
    std::vector<uint8_t> hash; // hash of the image
};

class ChunkRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request of one chunk of an image by a device, the body of a CHUNK_REQUEST envelope.
     * The fields are the array [rollout id, device name, chunk index, confirmed chunk count].
     * The confirmed count is the credit grant: the server sends a chunk only inside the credit window after it.
     */
    explicit ChunkRequest(uint64_t rolloutId,
                          std::string_view deviceName,
                          uint32_t chunkIndex,
                          uint32_t confirmedChunkCount);
    explicit ChunkRequest(const uint8_t *data, size_t size);
    ~ChunkRequest() = default;

    // default copy constructor and copy assignment operator
    ChunkRequest(const ChunkRequest &) = default;
    ChunkRequest &operator=(const ChunkRequest &) = default;

    // default move constructor and move assignment operator
    ChunkRequest(ChunkRequest &&) = default;
    ChunkRequest &operator=(ChunkRequest &&) = default;

public:
    /*
     * Get the id of the rollout.
     */
    [[nodiscard]] uint64_t getRolloutId() const;

    /*
     * Get the name of the device that asks.
     */
    [[nodiscard]] std::string getDeviceName() const;

    /*
     * Get the index of the chunk, the first chunk is 0.
     */
    [[nodiscard]] uint32_t getChunkIndex() const;

    /*
     * Get the number of chunks that the device confirmed in a row from the first one.
     */
    [[nodiscard]] uint32_t getConfirmedChunkCount() const;

private:
    uint64_t rolloutId;           // id of the rollout
    std::string deviceName;       // name of the device
    uint32_t chunkIndex;          // index of the chunk
    uint32_t confirmedChunkCount; // chunks confirmed in a row
};

class Chunk final : public ControlMessages::GenericMessage
{
public:
    /*
     * One chunk of an image, the body of a CHUNK envelope.
     * The fields are the array [rollout id, chunk index, data].
     */
    explicit Chunk(uint64_t rolloutId, uint32_t chunkIndex, const std::vector<uint8_t> &chunkData);
    explicit Chunk(const uint8_t *data, size_t size);
    ~Chunk() = default;

    // default copy constructor and copy assignment operator
    Chunk(const Chunk &) = default;
    Chunk &operator=(const Chunk &) = default;

    // default move constructor and move assignment operator
    Chunk(Chunk &&) = default;
    Chunk &operator=(Chunk &&) = default;

public:
    /*
     * Get the id of the rollout.
     */
    [[nodiscard]] uint64_t getRolloutId() const;

    /*
     * Get the index of the chunk.
     */
    [[nodiscard]] uint32_t getChunkIndex() const;

    /*
     * Get the bytes of the chunk.
     */
    [[nodiscard]] const std::vector<uint8_t> &getChunkData() const;

private:
    uint64_t rolloutId;             // id of the rollout
    uint32_t chunkIndex;            // index of the chunk
    std::vector<uint8_t> chunkData; // bytes of the chunk
};

class RolloutStatus final : public ControlMessages::GenericMessage
{
public:
    /*
     * State of a device in a rollout, the body of a ROLLOUT_STATUS envelope.
     * The fields are the array [rollout id, device name, rollout state, version, confirmed chunks, resumes, detail].
     * An IDLE status of a device whose wave is open is answered with the manifest.
     * So a device that missed the announcement on the live path still takes part.
     */
    explicit RolloutStatus(uint64_t rolloutId,
                           std::string_view deviceName,
                           FleetDefinitions::RolloutStateType rolloutStateType,
                           std::string_view version,
                           uint32_t confirmedChunkCount,
                           uint32_t resumeCount,
                           std::string_view detail);
    explicit RolloutStatus(const uint8_t *data, size_t size);
    ~RolloutStatus() = default;

    // default copy constructor and copy assignment operator
    RolloutStatus(const RolloutStatus &) = default;
    RolloutStatus &operator=(const RolloutStatus &) = default;

    // default move constructor and move assignment operator
    RolloutStatus(RolloutStatus &&) = default;
    RolloutStatus &operator=(RolloutStatus &&) = default;

public:
    /*
     * Get the id of the rollout, 0 for a device that knows no rollout.
     */
    [[nodiscard]] uint64_t getRolloutId() const;

    /*
     * Get the name of the device.
     */
    [[nodiscard]] std::string getDeviceName() const;

    /*
     * Get the state of the device in the rollout.
     */
    [[nodiscard]] FleetDefinitions::RolloutStateType getRolloutStateType() const;

    /*
     * Get the firmware version that the device runs.
     */
    [[nodiscard]] std::string getVersion() const;

    /*
     * Get the number of chunks that the device confirmed in a row from the first one.
     */
    [[nodiscard]] uint32_t getConfirmedChunkCount() const;

    /*
     * Get the number of times that the device resumed the download after a dropout.
     */
    [[nodiscard]] uint32_t getResumeCount() const;

    /*
     * Get the detail of a failure, empty otherwise.
     */
    [[nodiscard]] std::string getDetail() const;

private:
    uint64_t rolloutId;                                  // id of the rollout
    std::string deviceName;                              // name of the device
    FleetDefinitions::RolloutStateType rolloutStateType; // state of the device
    std::string version;                                 // firmware version of the device
    uint32_t confirmedChunkCount;                        // chunks confirmed in a row
    uint32_t resumeCount;                                // resumes after a dropout
    std::string detail;                                  // detail of a failure
};

/*
 * Get the size of the samples of a row batch in the map form, every row a map with field names as keys.
 */
[[nodiscard]] size_t getRowBatchMapSize(std::string_view deviceName,
                                        uint64_t batchSequence,
                                        const std::vector<SampleValue> &sampleValues);

/*
 * Get the size of the samples of a row batch as compact JSON text with field names, for the size comparison.
 */
[[nodiscard]] size_t getRowBatchJsonSize(std::string_view deviceName,
                                         uint64_t batchSequence,
                                         const std::vector<SampleValue> &sampleValues);

} // namespace netcom::FleetMessages

#endif // NETCOM_FLEET_MESSAGES_H
