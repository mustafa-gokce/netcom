#include "../include/FleetDefinitions.h"

#include <algorithm>

namespace netcom::FleetDefinitions {

namespace {

/*
 * Get whether a text holds only decimal digits.
 */
[[nodiscard]] bool getDigits(const std::string_view text)
{
    // every byte must be a digit
    return std::all_of(text.cbegin(), text.cend(), [](const char character) {
        // compare with the digit range
        return character >= '0' && character <= '9';
    });
}

} // namespace

uint16_t fromFleetMessageType(const FleetMessageType fleetMessageType)
{
    return static_cast<uint16_t>(fleetMessageType);
}

FleetMessageType toFleetMessageType(const uint16_t fleetMessageType)
{
    switch (static_cast<FleetMessageType>(fleetMessageType)) {
    case FleetMessageType::SAMPLE: {
        return FleetMessageType::SAMPLE;
    }
    case FleetMessageType::ROW_BATCH: {
        return FleetMessageType::ROW_BATCH;
    }
    case FleetMessageType::COLUMN_BATCH: {
        return FleetMessageType::COLUMN_BATCH;
    }
    case FleetMessageType::PRESENCE_UPDATE: {
        return FleetMessageType::PRESENCE_UPDATE;
    }
    case FleetMessageType::REGISTRY_UPDATE: {
        return FleetMessageType::REGISTRY_UPDATE;
    }
    case FleetMessageType::SNAPSHOT_REQUEST: {
        return FleetMessageType::SNAPSHOT_REQUEST;
    }
    case FleetMessageType::SNAPSHOT_RESPONSE: {
        return FleetMessageType::SNAPSHOT_RESPONSE;
    }
    case FleetMessageType::DEVICE_COMMAND_REQUEST: {
        return FleetMessageType::DEVICE_COMMAND_REQUEST;
    }
    case FleetMessageType::DEVICE_COMMAND_RESPONSE: {
        return FleetMessageType::DEVICE_COMMAND_RESPONSE;
    }
    case FleetMessageType::MANIFEST: {
        return FleetMessageType::MANIFEST;
    }
    case FleetMessageType::CHUNK_REQUEST: {
        return FleetMessageType::CHUNK_REQUEST;
    }
    case FleetMessageType::CHUNK: {
        return FleetMessageType::CHUNK;
    }
    case FleetMessageType::ROLLOUT_STATUS: {
        return FleetMessageType::ROLLOUT_STATUS;
    }
    case FleetMessageType::REGISTRY_HEARTBEAT: {
        return FleetMessageType::REGISTRY_HEARTBEAT;
    }
    case FleetMessageType::UNKNOWN:
    default: {
        return FleetMessageType::UNKNOWN;
    }
    }
}

uint8_t fromSensorKindType(const SensorKindType sensorKindType)
{
    return static_cast<uint8_t>(sensorKindType);
}

SensorKindType toSensorKindType(const uint8_t sensorKindType)
{
    switch (static_cast<SensorKindType>(sensorKindType)) {
    case SensorKindType::TEMPERATURE: {
        return SensorKindType::TEMPERATURE;
    }
    case SensorKindType::HUMIDITY: {
        return SensorKindType::HUMIDITY;
    }
    case SensorKindType::PRESSURE: {
        return SensorKindType::PRESSURE;
    }
    case SensorKindType::VOLTAGE: {
        return SensorKindType::VOLTAGE;
    }
    case SensorKindType::ENERGY: {
        return SensorKindType::ENERGY;
    }
    case SensorKindType::VIBRATION: {
        return SensorKindType::VIBRATION;
    }
    case SensorKindType::BATTERY: {
        return SensorKindType::BATTERY;
    }
    case SensorKindType::SIGNAL: {
        return SensorKindType::SIGNAL;
    }
    case SensorKindType::UNKNOWN:
    default: {
        return SensorKindType::UNKNOWN;
    }
    }
}

uint8_t fromNumberType(const NumberType numberType)
{
    return static_cast<uint8_t>(numberType);
}

NumberType toNumberType(const uint8_t numberType)
{
    switch (static_cast<NumberType>(numberType)) {
    case NumberType::FLOAT32: {
        return NumberType::FLOAT32;
    }
    case NumberType::FLOAT64: {
        return NumberType::FLOAT64;
    }
    case NumberType::INT16: {
        return NumberType::INT16;
    }
    case NumberType::INT32: {
        return NumberType::INT32;
    }
    case NumberType::UNKNOWN:
    default: {
        return NumberType::UNKNOWN;
    }
    }
}

uint8_t fromQualityFlagType(const QualityFlagType qualityFlagType)
{
    return static_cast<uint8_t>(qualityFlagType);
}

QualityFlagType toQualityFlagType(const uint8_t qualityFlagType)
{
    switch (static_cast<QualityFlagType>(qualityFlagType)) {
    case QualityFlagType::ESTIMATED: {
        return QualityFlagType::ESTIMATED;
    }
    case QualityFlagType::OUT_OF_RANGE: {
        return QualityFlagType::OUT_OF_RANGE;
    }
    case QualityFlagType::STALE: {
        return QualityFlagType::STALE;
    }
    case QualityFlagType::SENSOR_FAULT: {
        return QualityFlagType::SENSOR_FAULT;
    }
    case QualityFlagType::CLOCK_UNSYNCED: {
        return QualityFlagType::CLOCK_UNSYNCED;
    }
    case QualityFlagType::NONE:
    default: {
        return QualityFlagType::NONE;
    }
    }
}

std::string_view fromBatchLayoutType(const BatchLayoutType batchLayoutType)
{
    switch (batchLayoutType) {
    case BatchLayoutType::ROW: {
        return {"ROW"};
    }
    case BatchLayoutType::COLUMN: {
        return {"COLUMN"};
    }
    case BatchLayoutType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

BatchLayoutType toBatchLayoutType(const std::string_view batchLayoutType)
{
    if (batchLayoutType == std::string_view("ROW")) {
        return BatchLayoutType::ROW;
    }
    if (batchLayoutType == std::string_view("COLUMN")) {
        return BatchLayoutType::COLUMN;
    }
    return BatchLayoutType::UNKNOWN;
}

std::string_view fromConsumerClassType(const ConsumerClassType consumerClassType)
{
    switch (consumerClassType) {
    case ConsumerClassType::DASHBOARD: {
        return {"DASHBOARD"};
    }
    case ConsumerClassType::ALERTER: {
        return {"ALERTER"};
    }
    case ConsumerClassType::RECORDER: {
        return {"RECORDER"};
    }
    case ConsumerClassType::ANALYTICS: {
        return {"ANALYTICS"};
    }
    case ConsumerClassType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

ConsumerClassType toConsumerClassType(const std::string_view consumerClassType)
{
    if (consumerClassType == std::string_view("DASHBOARD")) {
        return ConsumerClassType::DASHBOARD;
    }
    if (consumerClassType == std::string_view("ALERTER")) {
        return ConsumerClassType::ALERTER;
    }
    if (consumerClassType == std::string_view("RECORDER")) {
        return ConsumerClassType::RECORDER;
    }
    if (consumerClassType == std::string_view("ANALYTICS")) {
        return ConsumerClassType::ANALYTICS;
    }
    return ConsumerClassType::UNKNOWN;
}

uint8_t fromPresenceStateType(const PresenceStateType presenceStateType)
{
    return static_cast<uint8_t>(presenceStateType);
}

PresenceStateType toPresenceStateType(const uint8_t presenceStateType)
{
    switch (static_cast<PresenceStateType>(presenceStateType)) {
    case PresenceStateType::ONLINE: {
        return PresenceStateType::ONLINE;
    }
    case PresenceStateType::OFFLINE: {
        return PresenceStateType::OFFLINE;
    }
    case PresenceStateType::EXPIRED: {
        return PresenceStateType::EXPIRED;
    }
    case PresenceStateType::UNKNOWN:
    default: {
        return PresenceStateType::UNKNOWN;
    }
    }
}

uint8_t fromDeviceCommandType(const DeviceCommandType deviceCommandType)
{
    return static_cast<uint8_t>(deviceCommandType);
}

DeviceCommandType toDeviceCommandType(const uint8_t deviceCommandType)
{
    switch (static_cast<DeviceCommandType>(deviceCommandType)) {
    case DeviceCommandType::SET_RATE: {
        return DeviceCommandType::SET_RATE;
    }
    case DeviceCommandType::GET_RATE: {
        return DeviceCommandType::GET_RATE;
    }
    case DeviceCommandType::UNKNOWN:
    default: {
        return DeviceCommandType::UNKNOWN;
    }
    }
}

uint8_t fromRolloutStateType(const RolloutStateType rolloutStateType)
{
    return static_cast<uint8_t>(rolloutStateType);
}

RolloutStateType toRolloutStateType(const uint8_t rolloutStateType)
{
    switch (static_cast<RolloutStateType>(rolloutStateType)) {
    case RolloutStateType::IDLE: {
        return RolloutStateType::IDLE;
    }
    case RolloutStateType::ANNOUNCED: {
        return RolloutStateType::ANNOUNCED;
    }
    case RolloutStateType::DOWNLOADING: {
        return RolloutStateType::DOWNLOADING;
    }
    case RolloutStateType::VERIFYING: {
        return RolloutStateType::VERIFYING;
    }
    case RolloutStateType::ACTIVATED: {
        return RolloutStateType::ACTIVATED;
    }
    case RolloutStateType::FAILED: {
        return RolloutStateType::FAILED;
    }
    case RolloutStateType::HALTED: {
        return RolloutStateType::HALTED;
    }
    case RolloutStateType::UNKNOWN:
    default: {
        return RolloutStateType::UNKNOWN;
    }
    }
}

std::string_view fromAlertStateType(const AlertStateType alertStateType)
{
    switch (alertStateType) {
    case AlertStateType::NORMAL: {
        return {"NORMAL"};
    }
    case AlertStateType::WARNING: {
        return {"WARNING"};
    }
    case AlertStateType::ALARM: {
        return {"ALARM"};
    }
    case AlertStateType::OFFLINE: {
        return {"OFFLINE"};
    }
    case AlertStateType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

AlertStateType toAlertStateType(const std::string_view alertStateType)
{
    if (alertStateType == std::string_view("NORMAL")) {
        return AlertStateType::NORMAL;
    }
    if (alertStateType == std::string_view("WARNING")) {
        return AlertStateType::WARNING;
    }
    if (alertStateType == std::string_view("ALARM")) {
        return AlertStateType::ALARM;
    }
    if (alertStateType == std::string_view("OFFLINE")) {
        return AlertStateType::OFFLINE;
    }
    return AlertStateType::UNKNOWN;
}

std::string_view fromAlertRuleType(const AlertRuleType alertRuleType)
{
    switch (alertRuleType) {
    case AlertRuleType::THRESHOLD: {
        return {"THRESHOLD"};
    }
    case AlertRuleType::RATE_OF_CHANGE: {
        return {"RATE_OF_CHANGE"};
    }
    case AlertRuleType::SILENCE: {
        return {"SILENCE"};
    }
    case AlertRuleType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

AlertRuleType toAlertRuleType(const std::string_view alertRuleType)
{
    if (alertRuleType == std::string_view("THRESHOLD")) {
        return AlertRuleType::THRESHOLD;
    }
    if (alertRuleType == std::string_view("RATE_OF_CHANGE")) {
        return AlertRuleType::RATE_OF_CHANGE;
    }
    if (alertRuleType == std::string_view("SILENCE")) {
        return AlertRuleType::SILENCE;
    }
    return AlertRuleType::UNKNOWN;
}

std::string_view getFleetMessageTypeText(const FleetMessageType fleetMessageType)
{
    switch (fleetMessageType) {
    case FleetMessageType::SAMPLE: {
        return {"SAMPLE"};
    }
    case FleetMessageType::ROW_BATCH: {
        return {"ROW_BATCH"};
    }
    case FleetMessageType::COLUMN_BATCH: {
        return {"COLUMN_BATCH"};
    }
    case FleetMessageType::PRESENCE_UPDATE: {
        return {"PRESENCE_UPDATE"};
    }
    case FleetMessageType::REGISTRY_UPDATE: {
        return {"REGISTRY_UPDATE"};
    }
    case FleetMessageType::SNAPSHOT_REQUEST: {
        return {"SNAPSHOT_REQUEST"};
    }
    case FleetMessageType::SNAPSHOT_RESPONSE: {
        return {"SNAPSHOT_RESPONSE"};
    }
    case FleetMessageType::DEVICE_COMMAND_REQUEST: {
        return {"DEVICE_COMMAND_REQUEST"};
    }
    case FleetMessageType::DEVICE_COMMAND_RESPONSE: {
        return {"DEVICE_COMMAND_RESPONSE"};
    }
    case FleetMessageType::MANIFEST: {
        return {"MANIFEST"};
    }
    case FleetMessageType::CHUNK_REQUEST: {
        return {"CHUNK_REQUEST"};
    }
    case FleetMessageType::CHUNK: {
        return {"CHUNK"};
    }
    case FleetMessageType::ROLLOUT_STATUS: {
        return {"ROLLOUT_STATUS"};
    }
    case FleetMessageType::REGISTRY_HEARTBEAT: {
        return {"REGISTRY_HEARTBEAT"};
    }
    case FleetMessageType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

std::string_view getRolloutStateTypeText(const RolloutStateType rolloutStateType)
{
    switch (rolloutStateType) {
    case RolloutStateType::IDLE: {
        return {"IDLE"};
    }
    case RolloutStateType::ANNOUNCED: {
        return {"ANNOUNCED"};
    }
    case RolloutStateType::DOWNLOADING: {
        return {"DOWNLOADING"};
    }
    case RolloutStateType::VERIFYING: {
        return {"VERIFYING"};
    }
    case RolloutStateType::ACTIVATED: {
        return {"ACTIVATED"};
    }
    case RolloutStateType::FAILED: {
        return {"FAILED"};
    }
    case RolloutStateType::HALTED: {
        return {"HALTED"};
    }
    case RolloutStateType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

std::string_view getPresenceStateTypeText(const PresenceStateType presenceStateType)
{
    switch (presenceStateType) {
    case PresenceStateType::ONLINE: {
        return {"ONLINE"};
    }
    case PresenceStateType::OFFLINE: {
        return {"OFFLINE"};
    }
    case PresenceStateType::EXPIRED: {
        return {"EXPIRED"};
    }
    case PresenceStateType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

bool getFleetMessageTypeInRange(const uint16_t messageType)
{
    // message type must lie inside the range of the fleet
    return messageType >= MINIMUM_FLEET_MESSAGE_TYPE && messageType <= MAXIMUM_FLEET_MESSAGE_TYPE;
}

SensorProperties getSensorProperties(const SensorKindType sensorKindType)
{
    // name, unit, encoding and range of every sensor kind
    switch (sensorKindType) {
    case SensorKindType::TEMPERATURE: {
        return {"temp", "degC", NumberType::INT16, 100.0, -40.0, 125.0};
    }
    case SensorKindType::HUMIDITY: {
        return {"hum", "%", NumberType::INT16, 100.0, 0.0, 100.0};
    }
    case SensorKindType::PRESSURE: {
        return {"pres", "hPa", NumberType::FLOAT32, 1.0, 300.0, 1100.0};
    }
    case SensorKindType::VOLTAGE: {
        return {"volt", "V", NumberType::INT16, 1000.0, 0.0, 32.0};
    }
    case SensorKindType::ENERGY: {
        return {"energy", "kWh", NumberType::FLOAT64, 1.0, 0.0, 1000000000.0};
    }
    case SensorKindType::VIBRATION: {
        return {"vib", "mm/s", NumberType::FLOAT32, 1.0, 0.0, 100.0};
    }
    case SensorKindType::BATTERY: {
        return {"batt", "%", NumberType::INT16, 10.0, 0.0, 100.0};
    }
    case SensorKindType::SIGNAL: {
        return {"rssi", "dBm", NumberType::INT16, 1.0, -120.0, 0.0};
    }
    case SensorKindType::UNKNOWN:
    default: {
        return {};
    }
    }
}

SensorKindType getSensorKindTypeWithName(const std::string_view sensorName)
{
    // look for the kind whose topic level is the name
    for (uint8_t sensorKindIndex = 1; sensorKindIndex <= MAXIMUM_SENSOR_KIND; ++sensorKindIndex) {
        const SensorKindType sensorKindType = toSensorKindType(sensorKindIndex);
        if (getSensorProperties(sensorKindType).name == sensorName) {
            return sensorKindType;
        }
    }

    // name belongs to no kind
    return SensorKindType::UNKNOWN;
}

SensorKindType getSensorKindTypeOfIndex(const size_t sensorIndex)
{
    // kinds repeat after the last one
    return toSensorKindType(static_cast<uint8_t>(sensorIndex % MAXIMUM_SENSOR_KIND + 1));
}

size_t getNumberTypeSize(const NumberType numberType)
{
    // size of one element
    switch (numberType) {
    case NumberType::FLOAT32: {
        return sizeof(float);
    }
    case NumberType::FLOAT64: {
        return sizeof(double);
    }
    case NumberType::INT16: {
        return sizeof(int16_t);
    }
    case NumberType::INT32: {
        return sizeof(int32_t);
    }
    case NumberType::UNKNOWN:
    default: {
        return 0;
    }
    }
}

std::string getSiteName(const size_t siteNumber)
{
    // site and its number
    return std::string(SITE_NAME_PREFIX) + std::to_string(siteNumber);
}

std::string getDeviceName(const size_t siteNumber, const size_t deviceNumber)
{
    // pad the device number to its digits
    std::string deviceNumberText = std::to_string(deviceNumber);
    if (deviceNumberText.size() < DEVICE_NUMBER_DIGIT_COUNT) {
        deviceNumberText.insert(0, DEVICE_NUMBER_DIGIT_COUNT - deviceNumberText.size(), '0');
    }

    // site level, separator and device level
    return getSiteName(siteNumber) + TOPIC_SEPARATOR + std::string(DEVICE_NAME_PREFIX)
           + deviceNumberText;
}

bool getDeviceNameValid(const std::string_view deviceName)
{
    // name must fit its limit and hold one separator
    const size_t separatorIndex = deviceName.find(TOPIC_SEPARATOR);
    if (deviceName.size() > MAXIMUM_DEVICE_NAME_SIZE || separatorIndex == std::string_view::npos) {
        return false;
    }

    // site level must be site with one to three digits
    const std::string_view siteName = deviceName.substr(0, separatorIndex);
    const std::string_view siteNumberText = siteName.substr(
        std::min(siteName.size(), SITE_NAME_PREFIX.size()));
    if (siteName.compare(0, SITE_NAME_PREFIX.size(), SITE_NAME_PREFIX) != 0
        || siteNumberText.empty() || siteNumberText.size() > SITE_NUMBER_DIGIT_COUNT
        || !getDigits(siteNumberText)) {
        return false;
    }

    // device level must be dev with exactly four digits
    const std::string_view deviceLevel = deviceName.substr(separatorIndex + 1);
    const std::string_view deviceNumberText = deviceLevel.substr(
        std::min(deviceLevel.size(), DEVICE_NAME_PREFIX.size()));
    return deviceLevel.compare(0, DEVICE_NAME_PREFIX.size(), DEVICE_NAME_PREFIX) == 0
           && deviceNumberText.size() == DEVICE_NUMBER_DIGIT_COUNT && getDigits(deviceNumberText);
}

std::string getSiteNameOfDeviceName(const std::string_view deviceName)
{
    // text must be a device name
    if (!getDeviceNameValid(deviceName)) {
        return {};
    }

    // site level
    return std::string(deviceName.substr(0, deviceName.find(TOPIC_SEPARATOR)));
}

std::string getTopic(const std::string_view deviceName, const SensorKindType sensorKindType)
{
    // device levels, separator and sensor level
    return getDevicePrefix(deviceName) + std::string(getSensorProperties(sensorKindType).name);
}

std::string getDevicePrefix(const std::string_view deviceName)
{
    // device levels and the separator
    return std::string(deviceName) + TOPIC_SEPARATOR;
}

bool readTopic(const std::string_view topic,
               std::string &siteName,
               std::string &deviceName,
               SensorKindType &sensorKindType)
{
    // topic must hold the device levels and one sensor level
    const size_t sensorSeparatorIndex = topic.rfind(TOPIC_SEPARATOR);
    if (topic.size() > MAXIMUM_TOPIC_SIZE || sensorSeparatorIndex == std::string_view::npos) {
        return false;
    }
    const std::string_view readDeviceName = topic.substr(0, sensorSeparatorIndex);
    const std::string_view sensorName = topic.substr(sensorSeparatorIndex + 1);
    if (!getDeviceNameValid(readDeviceName) || sensorName.empty()) {
        return false;
    }

    // keep the levels, a sensor level that names no kind gives UNKNOWN
    siteName = getSiteNameOfDeviceName(readDeviceName);
    deviceName = std::string(readDeviceName);
    sensorKindType = getSensorKindTypeWithName(sensorName);
    return true;
}

std::string getTopicPrefix(const std::string_view topic, const size_t levelCount)
{
    // walk over the separators of the levels
    size_t prefixSize = 0;
    for (size_t levelIndex = 0; levelIndex < levelCount; ++levelIndex) {
        const size_t separatorIndex = topic.find(TOPIC_SEPARATOR, prefixSize);
        if (separatorIndex == std::string_view::npos) {
            return std::string(topic);
        }
        prefixSize = separatorIndex + 1;
    }

    // levels with the separator at their end
    return std::string(topic.substr(0, prefixSize));
}

std::string getRolloutTopic(const std::string_view siteName)
{
    // rollout level, separator and site level
    return std::string(ROLLOUT_TOPIC_START) + TOPIC_SEPARATOR + std::string(siteName);
}

std::string getKeyName(const std::string_view deviceName)
{
    // replace the separator of the topics
    std::string keyName(deviceName);
    std::replace(keyName.begin(), keyName.end(), TOPIC_SEPARATOR, KEY_NAME_SEPARATOR);
    return keyName;
}

std::string getDeviceNameOfKeyName(const std::string_view keyName)
{
    // replace the first key name separator by the separator of the topics
    std::string deviceName(keyName);
    const size_t separatorIndex = deviceName.find(KEY_NAME_SEPARATOR);
    if (separatorIndex == std::string::npos) {
        return {};
    }
    deviceName.at(separatorIndex) = TOPIC_SEPARATOR;

    // result must be a device name
    if (!getDeviceNameValid(deviceName)) {
        return {};
    }
    return deviceName;
}

bool getPrefixAllowed(const std::string_view topicOrPrefix,
                      const std::vector<std::string> &allowedPrefixes)
{
    // topic or prefix must start with one of the allowed prefixes
    return std::any_of(allowedPrefixes.cbegin(),
                       allowedPrefixes.cend(),
                       [&topicOrPrefix](const std::string &allowedPrefix) {
                           // compare the bytes of the allowed prefix
                           return topicOrPrefix.size() >= allowedPrefix.size()
                                  && topicOrPrefix.compare(0, allowedPrefix.size(), allowedPrefix)
                                         == 0;
                       });
}

} // namespace netcom::FleetDefinitions
