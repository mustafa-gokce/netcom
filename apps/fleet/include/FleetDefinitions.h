#ifndef NETCOM_FLEET_DEFINITIONS_H
#define NETCOM_FLEET_DEFINITIONS_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace netcom::FleetDefinitions {

constexpr uint16_t MINIMUM_FLEET_MESSAGE_TYPE = 0x0300; // lowest message type of the fleet range
constexpr uint16_t MAXIMUM_FLEET_MESSAGE_TYPE = 0x03FF; // highest message type of the fleet range

constexpr size_t SAMPLE_FIELD_COUNT = 4;                  // fields of a sample array
constexpr size_t ROW_BATCH_FIELD_COUNT = 3;               // fields of a row batch array
constexpr size_t COLUMN_BATCH_FIELD_COUNT = 3;            // fields of a column batch array
constexpr size_t COLUMN_FIELD_COUNT = 6;                  // fields of one column of a column batch
constexpr size_t PRESENCE_UPDATE_FIELD_COUNT = 5;         // fields of a presence update array
constexpr size_t REGISTRY_ENTRY_FIELD_COUNT = 7;          // fields of a registry entry array
constexpr size_t SNAPSHOT_REQUEST_FIELD_COUNT = 3;        // fields of a snapshot request array
constexpr size_t SNAPSHOT_RESPONSE_FIELD_COUNT = 3;       // fields of a snapshot response array
constexpr size_t DEVICE_COMMAND_REQUEST_FIELD_COUNT = 3;  // fields of a device command request
constexpr size_t DEVICE_COMMAND_RESPONSE_FIELD_COUNT = 4; // fields of a device command response
constexpr size_t MANIFEST_FIELD_COUNT = 6;                // fields of a manifest array
constexpr size_t CHUNK_REQUEST_FIELD_COUNT = 4;           // fields of a chunk request array
constexpr size_t CHUNK_FIELD_COUNT = 3;                   // fields of a chunk array
constexpr size_t ROLLOUT_STATUS_FIELD_COUNT = 7;          // fields of a rollout status array
constexpr size_t REGISTRY_HEARTBEAT_FIELD_COUNT = 2;      // fields of a registry heartbeat array

constexpr size_t MAXIMUM_DEVICE_NAME_SIZE = 32; // bytes of a device name
constexpr size_t MAXIMUM_VERSION_SIZE = 32;     // bytes of a firmware version
constexpr size_t MAXIMUM_DETAIL_SIZE = 128;     // bytes of the detail text of a rollout status
constexpr size_t MAXIMUM_TOPIC_SIZE = 64;       // bytes of a topic
constexpr size_t DEVICE_NUMBER_DIGIT_COUNT = 4; // digits of the number in a device name
constexpr size_t SITE_NUMBER_DIGIT_COUNT = 3;   // most digits of the number in a site name
constexpr uint8_t MAXIMUM_SENSOR_KIND = 8;      // highest sensor kind
constexpr size_t TOPIC_LEVEL_COUNT = 3;         // levels of a sample topic: site, device, sensor
constexpr size_t TIME_DELTA_SIZE = 4;           // bytes of one time delta of a column
constexpr size_t QUALITY_FLAGS_SIZE = 1;        // bytes of the quality flags of one sample

constexpr char TOPIC_SEPARATOR = '.';                  // byte between two levels of a topic
constexpr char KEY_NAME_SEPARATOR = '_';               // byte between site and device in a key name
constexpr std::string_view SITE_NAME_PREFIX = "site";  // start of a site name
constexpr std::string_view DEVICE_NAME_PREFIX = "dev"; // start of the device level of a name
constexpr std::string_view ROLLOUT_TOPIC_START = "rollout"; // first level of a manifest topic

constexpr uint8_t LEGACY_SYNC_BYTE_1 = 0xA5; // first byte of a legacy frame
constexpr uint8_t LEGACY_SYNC_BYTE_2 = 0xC3; // second byte of a legacy frame
constexpr uint8_t LEGACY_VERSION = 1;        // version of the legacy frame
constexpr size_t LEGACY_HEADER_SIZE = 9;     // sync, version, flags, counter, type and length
constexpr size_t LEGACY_CRC_SIZE = 4;        // CRC32 at the end of a legacy frame
constexpr uint16_t LEGACY_SAMPLE_MESSAGE_TYPE = 0x0010; // legacy message of one sample
constexpr size_t LEGACY_SAMPLE_PAYLOAD_SIZE = 8; // site, device number, sensor kind and value
constexpr int32_t LEGACY_VALUE_SCALE = 100;      // legacy values are hundredths

/*
 * Fleet message type.
 */
enum class FleetMessageType : uint16_t {
    UNKNOWN = 0x0000,                 // unknown fleet message type
    SAMPLE = 0x0301,                  // one sample of a sensor on the live path
    ROW_BATCH = 0x0302,               // samples of a device as rows on the durable path
    COLUMN_BATCH = 0x0303,            // samples of a device as columns on the durable path
    PRESENCE_UPDATE = 0x0304,         // presence of a device for the registry
    REGISTRY_UPDATE = 0x0305,         // change of a registry entry
    SNAPSHOT_REQUEST = 0x0306,        // request of a page of the registry
    SNAPSHOT_RESPONSE = 0x0307,       // page of the registry
    DEVICE_COMMAND_REQUEST = 0x0308,  // command for a simulated device
    DEVICE_COMMAND_RESPONSE = 0x0309, // answer of a simulated device to a command
    MANIFEST = 0x030A,                // firmware image of a rollout
    CHUNK_REQUEST = 0x030B,           // request of a chunk of the firmware image
    CHUNK = 0x030C,                   // chunk of the firmware image
    ROLLOUT_STATUS = 0x030D,          // state of a device in a rollout
    REGISTRY_HEARTBEAT = 0x030E,      // sequence and size of the registry while nothing changes
};

/*
 * Fleet message type to integer.
 */
uint16_t fromFleetMessageType(FleetMessageType fleetMessageType);

/*
 * Integer to fleet message type.
 */
FleetMessageType toFleetMessageType(uint16_t fleetMessageType);

/*
 * Sensor kind type.
 */
enum class SensorKindType : uint8_t {
    UNKNOWN = 0,     // unknown sensor kind
    TEMPERATURE = 1, // temperature in degrees Celsius
    HUMIDITY = 2,    // relative humidity in percent
    PRESSURE = 3,    // air pressure in hectopascal
    VOLTAGE = 4,     // supply voltage in volts
    ENERGY = 5,      // energy counter in kilowatt hours
    VIBRATION = 6,   // vibration speed in millimetres per second
    BATTERY = 7,     // battery charge in percent
    SIGNAL = 8,      // radio signal strength in dBm
};

/*
 * Sensor kind type to integer.
 */
uint8_t fromSensorKindType(SensorKindType sensorKindType);

/*
 * Integer to sensor kind type.
 */
SensorKindType toSensorKindType(uint8_t sensorKindType);

/*
 * Number type, the element type of a column and the encoding of a sample value.
 */
enum class NumberType : uint8_t {
    UNKNOWN = 0, // unknown number type
    FLOAT32 = 1, // IEEE 754 single precision, 4 bytes
    FLOAT64 = 2, // IEEE 754 double precision, 8 bytes
    INT16 = 3,   // value times the scale of the sensor as a signed 16-bit integer, 2 bytes
    INT32 = 4,   // value times the scale of the sensor as a signed 32-bit integer, 4 bytes
};

/*
 * Number type to integer.
 */
uint8_t fromNumberType(NumberType numberType);

/*
 * Integer to number type.
 */
NumberType toNumberType(uint8_t numberType);

/*
 * Quality flag type, the bits of the quality flags of a sample.
 */
enum class QualityFlagType : uint8_t {
    NONE = 0x00,           // good sample
    ESTIMATED = 0x01,      // value was estimated, not measured
    OUT_OF_RANGE = 0x02,   // value lies outside the range of the sensor
    STALE = 0x04,          // value was measured before the last sample period
    SENSOR_FAULT = 0x08,   // sensor reported a fault
    CLOCK_UNSYNCED = 0x10, // wall clock of the device is not synchronised
};

/*
 * Quality flag type to integer.
 */
uint8_t fromQualityFlagType(QualityFlagType qualityFlagType);

/*
 * Integer to quality flag type, a combination of flags gives NONE.
 */
QualityFlagType toQualityFlagType(uint8_t qualityFlagType);

/*
 * Batch layout type.
 */
enum class BatchLayoutType : uint8_t {
    UNKNOWN = 0, // unknown batch layout
    ROW = 1,     // one array of fields per sample
    COLUMN = 2,  // one binary column per field and sensor
};

/*
 * Batch layout type to string.
 */
std::string_view fromBatchLayoutType(BatchLayoutType batchLayoutType);

/*
 * String to batch layout type.
 */
BatchLayoutType toBatchLayoutType(std::string_view batchLayoutType);

/*
 * Consumer class type, the loss policy and the ZAP domain of a consumer.
 */
enum class ConsumerClassType : uint8_t {
    UNKNOWN = 0,   // unknown consumer class
    DASHBOARD = 1, // live and lossy, the newest value matters
    ALERTER = 2,   // live and lossless up to its queue, a gap is reported
    RECORDER = 3,  // durable, blocks instead of dropping
    ANALYTICS = 4, // live and lossy, a subset of the sites
};

/*
 * Consumer class type to string.
 */
std::string_view fromConsumerClassType(ConsumerClassType consumerClassType);

/*
 * String to consumer class type.
 */
ConsumerClassType toConsumerClassType(std::string_view consumerClassType);

/*
 * Presence state type.
 */
enum class PresenceStateType : uint8_t {
    UNKNOWN = 0, // unknown presence state
    ONLINE = 1,  // device renews its presence
    OFFLINE = 2, // device said goodbye, the entry is removed
    EXPIRED = 3, // device was silent for its time to live, the entry is removed
};

/*
 * Presence state type to integer.
 */
uint8_t fromPresenceStateType(PresenceStateType presenceStateType);

/*
 * Integer to presence state type.
 */
PresenceStateType toPresenceStateType(uint8_t presenceStateType);

/*
 * Device command type.
 */
enum class DeviceCommandType : uint8_t {
    UNKNOWN = 0,  // unknown device command
    SET_RATE = 1, // set the samples per second of every sensor of the device
    GET_RATE = 2, // get the samples per second of the device
};

/*
 * Device command type to integer.
 */
uint8_t fromDeviceCommandType(DeviceCommandType deviceCommandType);

/*
 * Integer to device command type.
 */
DeviceCommandType toDeviceCommandType(uint8_t deviceCommandType);

/*
 * Rollout state type.
 */
enum class RolloutStateType : uint8_t {
    UNKNOWN = 0,     // unknown rollout state
    IDLE = 1,        // device runs its firmware and waits for a rollout
    ANNOUNCED = 2,   // device knows the manifest of a rollout
    DOWNLOADING = 3, // device fetches chunks under its credit window
    VERIFYING = 4,   // device checks the hash of the whole image
    ACTIVATED = 5,   // device runs the new image
    FAILED = 6,      // device gave up the rollout and reported why
    HALTED = 7,      // rollout stopped before the wave of the device
};

/*
 * Rollout state type to integer.
 */
uint8_t fromRolloutStateType(RolloutStateType rolloutStateType);

/*
 * Integer to rollout state type.
 */
RolloutStateType toRolloutStateType(uint8_t rolloutStateType);

/*
 * Alert state type, the state of a topic or a device in the alerter.
 */
enum class AlertStateType : uint8_t {
    UNKNOWN = 0, // unknown alert state
    NORMAL = 1,  // value inside its limits
    WARNING = 2, // value passed the warning limit
    ALARM = 3,   // value passed the alarm limit or changed too fast
    OFFLINE = 4, // device silent for longer than its silence limit
};

/*
 * Alert state type to string.
 */
std::string_view fromAlertStateType(AlertStateType alertStateType);

/*
 * String to alert state type.
 */
AlertStateType toAlertStateType(std::string_view alertStateType);

/*
 * Alert rule type, the kind of a line of the rules file.
 */
enum class AlertRuleType : uint8_t {
    UNKNOWN = 0,        // unknown alert rule
    THRESHOLD = 1,      // warning and alarm limits of a value
    RATE_OF_CHANGE = 2, // largest change of a value within a time window
    SILENCE = 3,        // longest silence of a device
};

/*
 * Alert rule type to string.
 */
std::string_view fromAlertRuleType(AlertRuleType alertRuleType);

/*
 * String to alert rule type.
 */
AlertRuleType toAlertRuleType(std::string_view alertRuleType);

/*
 * Properties of a sensor kind: the topic level, the unit, the encoding and the range of its values.
 */
struct SensorProperties
{
    std::string_view name;                       // level of the topic, such as temp
    std::string_view unit;                       // unit of the value
    NumberType numberType = NumberType::UNKNOWN; // encoding of the value in rows and columns
    double scale = 1.0;                          // factor of an integer encoding
    double minimumValue = 0.0;                   // lowest value of the sensor
    double maximumValue = 0.0;                   // highest value of the sensor
};

/*
 * Get fleet message type as text.
 */
[[nodiscard]] std::string_view getFleetMessageTypeText(FleetMessageType fleetMessageType);

/*
 * Get whether a message type lies in the range of the fleet.
 */
[[nodiscard]] bool getFleetMessageTypeInRange(uint16_t messageType);

/*
 * Get rollout state type as text.
 */
[[nodiscard]] std::string_view getRolloutStateTypeText(RolloutStateType rolloutStateType);

/*
 * Get presence state type as text.
 */
[[nodiscard]] std::string_view getPresenceStateTypeText(PresenceStateType presenceStateType);

/*
 * Get the properties of a sensor kind, an unknown kind has an empty name and the number type UNKNOWN.
 */
[[nodiscard]] SensorProperties getSensorProperties(SensorKindType sensorKindType);

/*
 * Get the sensor kind with a name such as temp, UNKNOWN for a name of no kind.
 */
[[nodiscard]] SensorKindType getSensorKindTypeWithName(std::string_view sensorName);

/*
 * Get the sensor kind of a sensor index of a device, the kinds repeat after the last one.
 */
[[nodiscard]] SensorKindType getSensorKindTypeOfIndex(size_t sensorIndex);

/*
 * Get the size of one element of a number type in bytes, zero for UNKNOWN.
 */
[[nodiscard]] size_t getNumberTypeSize(NumberType numberType);

/*
 * Get the name of a site from its number, site 1 is site1.
 */
[[nodiscard]] std::string getSiteName(size_t siteNumber);

/*
 * Get the name of a device from its site number and its device number, such as site1.dev0042.
 */
[[nodiscard]] std::string getDeviceName(size_t siteNumber, size_t deviceNumber);

/*
 * Get whether a text is a device name: a site name, the separator and dev with four digits.
 */
[[nodiscard]] bool getDeviceNameValid(std::string_view deviceName);

/*
 * Get the site name of a device name, empty for a text that is no device name.
 */
[[nodiscard]] std::string getSiteNameOfDeviceName(std::string_view deviceName);

/*
 * Get the topic of a sensor of a device, such as site1.dev0042.temp.
 */
[[nodiscard]] std::string getTopic(std::string_view deviceName, SensorKindType sensorKindType);

/*
 * Get the prefix of every topic of a device, such as site1.dev0042. with the separator at its end.
 */
[[nodiscard]] std::string getDevicePrefix(std::string_view deviceName);

/*
 * Read a topic of the form site.device.sensor into its site, device name and sensor kind.
 * Get false when the topic does not have that form, a sensor level that names no kind gives UNKNOWN.
 */
[[nodiscard]] bool readTopic(std::string_view topic,
                             std::string &siteName,
                             std::string &deviceName,
                             SensorKindType &sensorKindType);

/*
 * Get the prefix of the first levels of a topic with the separator at its end, the whole topic for fewer levels.
 */
[[nodiscard]] std::string getTopicPrefix(std::string_view topic, size_t levelCount);

/*
 * Get the topic of the manifests of a site, such as rollout.site1.
 */
[[nodiscard]] std::string getRolloutTopic(std::string_view siteName);

/*
 * Get the key file name of a device name, the separator of the topic becomes an underscore.
 * Key file names may not hold the separator of the topics, see KeyStore.
 */
[[nodiscard]] std::string getKeyName(std::string_view deviceName);

/*
 * Get the device name of a key file name, empty for a name that belongs to no device.
 */
[[nodiscard]] std::string getDeviceNameOfKeyName(std::string_view keyName);

/*
 * Get whether a topic or a subscription prefix starts with one of the allowed prefixes, byte by byte.
 * An empty list allows nothing, an empty allowed prefix allows everything.
 */
[[nodiscard]] bool getPrefixAllowed(std::string_view topicOrPrefix,
                                    const std::vector<std::string> &allowedPrefixes);

} // namespace netcom::FleetDefinitions

// check definitions
static_assert(netcom::FleetDefinitions::MINIMUM_FLEET_MESSAGE_TYPE
                  < netcom::FleetDefinitions::MAXIMUM_FLEET_MESSAGE_TYPE,
              "Fleet message type range must not be empty");
static_assert(netcom::FleetDefinitions::LEGACY_HEADER_SIZE == 9,
              "Legacy header size must be 9 bytes");
static_assert(netcom::FleetDefinitions::LEGACY_SAMPLE_PAYLOAD_SIZE == 8,
              "Legacy sample payload size must be 8 bytes");

#endif // NETCOM_FLEET_DEFINITIONS_H
