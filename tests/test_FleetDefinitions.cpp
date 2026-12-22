#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"

using namespace netcom;

class TestFleetDefinitions
{
public:
    /*
     * Fleet definitions test fixture, the functions are pure.
     */
    TestFleetDefinitions()
        : allowedPrefixes({"site1.", "site2.dev0001."})
        , deviceName("site1.dev0042")
    {}
    ~TestFleetDefinitions() = default;

    // delete copy and move operators
    TestFleetDefinitions(const TestFleetDefinitions &other) = delete;
    TestFleetDefinitions &operator=(const TestFleetDefinitions &other) = delete;
    TestFleetDefinitions(TestFleetDefinitions &&other) noexcept = delete;
    TestFleetDefinitions &operator=(TestFleetDefinitions &&other) noexcept = delete;

protected:
    std::vector<std::string> allowedPrefixes; // prefixes of the prefix checks
    std::string deviceName;                   // device of the topic checks
};

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Fleet message type can be converted to integer",
                 "[FleetDefinitions][fromFleetMessageType]")
{
    // check every value by its integer
    REQUIRE(FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::UNKNOWN)
            == 0x0000);
    REQUIRE(FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::SAMPLE)
            == 0x0301);
    REQUIRE(FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::ROW_BATCH)
            == 0x0302);
    REQUIRE(FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::COLUMN_BATCH)
            == 0x0303);
    REQUIRE(
        FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::PRESENCE_UPDATE)
        == 0x0304);
    REQUIRE(
        FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::REGISTRY_UPDATE)
        == 0x0305);
    REQUIRE(
        FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::SNAPSHOT_REQUEST)
        == 0x0306);
    REQUIRE(FleetDefinitions::fromFleetMessageType(
                FleetDefinitions::FleetMessageType::SNAPSHOT_RESPONSE)
            == 0x0307);
    REQUIRE(FleetDefinitions::fromFleetMessageType(
                FleetDefinitions::FleetMessageType::DEVICE_COMMAND_REQUEST)
            == 0x0308);
    REQUIRE(FleetDefinitions::fromFleetMessageType(
                FleetDefinitions::FleetMessageType::DEVICE_COMMAND_RESPONSE)
            == 0x0309);
    REQUIRE(FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::MANIFEST)
            == 0x030A);
    REQUIRE(FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::CHUNK_REQUEST)
            == 0x030B);
    REQUIRE(FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::CHUNK)
            == 0x030C);
    REQUIRE(
        FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::ROLLOUT_STATUS)
        == 0x030D);
    REQUIRE(FleetDefinitions::fromFleetMessageType(
                FleetDefinitions::FleetMessageType::REGISTRY_HEARTBEAT)
            == 0x030E);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Fleet message type can be converted from integer",
                 "[FleetDefinitions][toFleetMessageType]")
{
    // check every integer
    REQUIRE(FleetDefinitions::toFleetMessageType(0x0000)
            == FleetDefinitions::FleetMessageType::UNKNOWN);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x0301)
            == FleetDefinitions::FleetMessageType::SAMPLE);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x0302)
            == FleetDefinitions::FleetMessageType::ROW_BATCH);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x0303)
            == FleetDefinitions::FleetMessageType::COLUMN_BATCH);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x0304)
            == FleetDefinitions::FleetMessageType::PRESENCE_UPDATE);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x0305)
            == FleetDefinitions::FleetMessageType::REGISTRY_UPDATE);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x0306)
            == FleetDefinitions::FleetMessageType::SNAPSHOT_REQUEST);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x0307)
            == FleetDefinitions::FleetMessageType::SNAPSHOT_RESPONSE);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x0308)
            == FleetDefinitions::FleetMessageType::DEVICE_COMMAND_REQUEST);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x0309)
            == FleetDefinitions::FleetMessageType::DEVICE_COMMAND_RESPONSE);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x030A)
            == FleetDefinitions::FleetMessageType::MANIFEST);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x030B)
            == FleetDefinitions::FleetMessageType::CHUNK_REQUEST);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x030C)
            == FleetDefinitions::FleetMessageType::CHUNK);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x030D)
            == FleetDefinitions::FleetMessageType::ROLLOUT_STATUS);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x030E)
            == FleetDefinitions::FleetMessageType::REGISTRY_HEARTBEAT);

    // check integers that name no value
    REQUIRE(FleetDefinitions::toFleetMessageType(0x0300)
            == FleetDefinitions::FleetMessageType::UNKNOWN);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x030F)
            == FleetDefinitions::FleetMessageType::UNKNOWN);
    REQUIRE(FleetDefinitions::toFleetMessageType(0x0001)
            == FleetDefinitions::FleetMessageType::UNKNOWN);
    REQUIRE(FleetDefinitions::toFleetMessageType(0xFFFF)
            == FleetDefinitions::FleetMessageType::UNKNOWN);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Sensor kind type can be converted to integer",
                 "[FleetDefinitions][fromSensorKindType]")
{
    // check every value by its integer
    REQUIRE(FleetDefinitions::fromSensorKindType(FleetDefinitions::SensorKindType::UNKNOWN) == 0);
    REQUIRE(FleetDefinitions::fromSensorKindType(FleetDefinitions::SensorKindType::TEMPERATURE)
            == 1);
    REQUIRE(FleetDefinitions::fromSensorKindType(FleetDefinitions::SensorKindType::HUMIDITY) == 2);
    REQUIRE(FleetDefinitions::fromSensorKindType(FleetDefinitions::SensorKindType::PRESSURE) == 3);
    REQUIRE(FleetDefinitions::fromSensorKindType(FleetDefinitions::SensorKindType::VOLTAGE) == 4);
    REQUIRE(FleetDefinitions::fromSensorKindType(FleetDefinitions::SensorKindType::ENERGY) == 5);
    REQUIRE(FleetDefinitions::fromSensorKindType(FleetDefinitions::SensorKindType::VIBRATION) == 6);
    REQUIRE(FleetDefinitions::fromSensorKindType(FleetDefinitions::SensorKindType::BATTERY) == 7);
    REQUIRE(FleetDefinitions::fromSensorKindType(FleetDefinitions::SensorKindType::SIGNAL) == 8);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Sensor kind type can be converted from integer",
                 "[FleetDefinitions][toSensorKindType]")
{
    // check every integer
    REQUIRE(FleetDefinitions::toSensorKindType(0) == FleetDefinitions::SensorKindType::UNKNOWN);
    REQUIRE(FleetDefinitions::toSensorKindType(1) == FleetDefinitions::SensorKindType::TEMPERATURE);
    REQUIRE(FleetDefinitions::toSensorKindType(2) == FleetDefinitions::SensorKindType::HUMIDITY);
    REQUIRE(FleetDefinitions::toSensorKindType(3) == FleetDefinitions::SensorKindType::PRESSURE);
    REQUIRE(FleetDefinitions::toSensorKindType(4) == FleetDefinitions::SensorKindType::VOLTAGE);
    REQUIRE(FleetDefinitions::toSensorKindType(5) == FleetDefinitions::SensorKindType::ENERGY);
    REQUIRE(FleetDefinitions::toSensorKindType(6) == FleetDefinitions::SensorKindType::VIBRATION);
    REQUIRE(FleetDefinitions::toSensorKindType(7) == FleetDefinitions::SensorKindType::BATTERY);
    REQUIRE(FleetDefinitions::toSensorKindType(8) == FleetDefinitions::SensorKindType::SIGNAL);

    // check integers that name no value
    REQUIRE(FleetDefinitions::toSensorKindType(9) == FleetDefinitions::SensorKindType::UNKNOWN);
    REQUIRE(FleetDefinitions::toSensorKindType(0xFF) == FleetDefinitions::SensorKindType::UNKNOWN);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Number type can be converted to integer",
                 "[FleetDefinitions][fromNumberType]")
{
    // check every value by its integer
    REQUIRE(FleetDefinitions::fromNumberType(FleetDefinitions::NumberType::UNKNOWN) == 0);
    REQUIRE(FleetDefinitions::fromNumberType(FleetDefinitions::NumberType::FLOAT32) == 1);
    REQUIRE(FleetDefinitions::fromNumberType(FleetDefinitions::NumberType::FLOAT64) == 2);
    REQUIRE(FleetDefinitions::fromNumberType(FleetDefinitions::NumberType::INT16) == 3);
    REQUIRE(FleetDefinitions::fromNumberType(FleetDefinitions::NumberType::INT32) == 4);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Number type can be converted from integer",
                 "[FleetDefinitions][toNumberType]")
{
    // check every integer
    REQUIRE(FleetDefinitions::toNumberType(0) == FleetDefinitions::NumberType::UNKNOWN);
    REQUIRE(FleetDefinitions::toNumberType(1) == FleetDefinitions::NumberType::FLOAT32);
    REQUIRE(FleetDefinitions::toNumberType(2) == FleetDefinitions::NumberType::FLOAT64);
    REQUIRE(FleetDefinitions::toNumberType(3) == FleetDefinitions::NumberType::INT16);
    REQUIRE(FleetDefinitions::toNumberType(4) == FleetDefinitions::NumberType::INT32);

    // check integers that name no value
    REQUIRE(FleetDefinitions::toNumberType(5) == FleetDefinitions::NumberType::UNKNOWN);
    REQUIRE(FleetDefinitions::toNumberType(0xFF) == FleetDefinitions::NumberType::UNKNOWN);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Quality flag type can be converted to integer",
                 "[FleetDefinitions][fromQualityFlagType]")
{
    // check every value by its integer
    REQUIRE(FleetDefinitions::fromQualityFlagType(FleetDefinitions::QualityFlagType::NONE) == 0x00);
    REQUIRE(FleetDefinitions::fromQualityFlagType(FleetDefinitions::QualityFlagType::ESTIMATED)
            == 0x01);
    REQUIRE(FleetDefinitions::fromQualityFlagType(FleetDefinitions::QualityFlagType::OUT_OF_RANGE)
            == 0x02);
    REQUIRE(FleetDefinitions::fromQualityFlagType(FleetDefinitions::QualityFlagType::STALE) == 0x04);
    REQUIRE(FleetDefinitions::fromQualityFlagType(FleetDefinitions::QualityFlagType::SENSOR_FAULT)
            == 0x08);
    REQUIRE(FleetDefinitions::fromQualityFlagType(FleetDefinitions::QualityFlagType::CLOCK_UNSYNCED)
            == 0x10);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Quality flag type can be converted from integer",
                 "[FleetDefinitions][toQualityFlagType]")
{
    // check every integer
    REQUIRE(FleetDefinitions::toQualityFlagType(0x00) == FleetDefinitions::QualityFlagType::NONE);
    REQUIRE(FleetDefinitions::toQualityFlagType(0x01)
            == FleetDefinitions::QualityFlagType::ESTIMATED);
    REQUIRE(FleetDefinitions::toQualityFlagType(0x02)
            == FleetDefinitions::QualityFlagType::OUT_OF_RANGE);
    REQUIRE(FleetDefinitions::toQualityFlagType(0x04) == FleetDefinitions::QualityFlagType::STALE);
    REQUIRE(FleetDefinitions::toQualityFlagType(0x08)
            == FleetDefinitions::QualityFlagType::SENSOR_FAULT);
    REQUIRE(FleetDefinitions::toQualityFlagType(0x10)
            == FleetDefinitions::QualityFlagType::CLOCK_UNSYNCED);

    // check integers that name no value, a combination of flags included
    REQUIRE(FleetDefinitions::toQualityFlagType(0x03) == FleetDefinitions::QualityFlagType::NONE);
    REQUIRE(FleetDefinitions::toQualityFlagType(0x20) == FleetDefinitions::QualityFlagType::NONE);
    REQUIRE(FleetDefinitions::toQualityFlagType(0xFF) == FleetDefinitions::QualityFlagType::NONE);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Presence state type can be converted to integer",
                 "[FleetDefinitions][fromPresenceStateType]")
{
    // check every value by its integer
    REQUIRE(FleetDefinitions::fromPresenceStateType(FleetDefinitions::PresenceStateType::UNKNOWN)
            == 0);
    REQUIRE(FleetDefinitions::fromPresenceStateType(FleetDefinitions::PresenceStateType::ONLINE)
            == 1);
    REQUIRE(FleetDefinitions::fromPresenceStateType(FleetDefinitions::PresenceStateType::OFFLINE)
            == 2);
    REQUIRE(FleetDefinitions::fromPresenceStateType(FleetDefinitions::PresenceStateType::EXPIRED)
            == 3);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Presence state type can be converted from integer",
                 "[FleetDefinitions][toPresenceStateType]")
{
    // check every integer
    REQUIRE(FleetDefinitions::toPresenceStateType(0)
            == FleetDefinitions::PresenceStateType::UNKNOWN);
    REQUIRE(FleetDefinitions::toPresenceStateType(1) == FleetDefinitions::PresenceStateType::ONLINE);
    REQUIRE(FleetDefinitions::toPresenceStateType(2)
            == FleetDefinitions::PresenceStateType::OFFLINE);
    REQUIRE(FleetDefinitions::toPresenceStateType(3)
            == FleetDefinitions::PresenceStateType::EXPIRED);

    // check integers that name no value
    REQUIRE(FleetDefinitions::toPresenceStateType(4)
            == FleetDefinitions::PresenceStateType::UNKNOWN);
    REQUIRE(FleetDefinitions::toPresenceStateType(0xFF)
            == FleetDefinitions::PresenceStateType::UNKNOWN);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Device command type can be converted to integer",
                 "[FleetDefinitions][fromDeviceCommandType]")
{
    // check every value by its integer
    REQUIRE(FleetDefinitions::fromDeviceCommandType(FleetDefinitions::DeviceCommandType::UNKNOWN)
            == 0);
    REQUIRE(FleetDefinitions::fromDeviceCommandType(FleetDefinitions::DeviceCommandType::SET_RATE)
            == 1);
    REQUIRE(FleetDefinitions::fromDeviceCommandType(FleetDefinitions::DeviceCommandType::GET_RATE)
            == 2);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Device command type can be converted from integer",
                 "[FleetDefinitions][toDeviceCommandType]")
{
    // check every integer
    REQUIRE(FleetDefinitions::toDeviceCommandType(0)
            == FleetDefinitions::DeviceCommandType::UNKNOWN);
    REQUIRE(FleetDefinitions::toDeviceCommandType(1)
            == FleetDefinitions::DeviceCommandType::SET_RATE);
    REQUIRE(FleetDefinitions::toDeviceCommandType(2)
            == FleetDefinitions::DeviceCommandType::GET_RATE);

    // check integers that name no value
    REQUIRE(FleetDefinitions::toDeviceCommandType(3)
            == FleetDefinitions::DeviceCommandType::UNKNOWN);
    REQUIRE(FleetDefinitions::toDeviceCommandType(0xFF)
            == FleetDefinitions::DeviceCommandType::UNKNOWN);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Rollout state type can be converted to integer",
                 "[FleetDefinitions][fromRolloutStateType]")
{
    // check every value by its integer
    REQUIRE(FleetDefinitions::fromRolloutStateType(FleetDefinitions::RolloutStateType::UNKNOWN)
            == 0);
    REQUIRE(FleetDefinitions::fromRolloutStateType(FleetDefinitions::RolloutStateType::IDLE) == 1);
    REQUIRE(FleetDefinitions::fromRolloutStateType(FleetDefinitions::RolloutStateType::ANNOUNCED)
            == 2);
    REQUIRE(FleetDefinitions::fromRolloutStateType(FleetDefinitions::RolloutStateType::DOWNLOADING)
            == 3);
    REQUIRE(FleetDefinitions::fromRolloutStateType(FleetDefinitions::RolloutStateType::VERIFYING)
            == 4);
    REQUIRE(FleetDefinitions::fromRolloutStateType(FleetDefinitions::RolloutStateType::ACTIVATED)
            == 5);
    REQUIRE(FleetDefinitions::fromRolloutStateType(FleetDefinitions::RolloutStateType::FAILED) == 6);
    REQUIRE(FleetDefinitions::fromRolloutStateType(FleetDefinitions::RolloutStateType::HALTED) == 7);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Rollout state type can be converted from integer",
                 "[FleetDefinitions][toRolloutStateType]")
{
    // check every integer
    REQUIRE(FleetDefinitions::toRolloutStateType(0) == FleetDefinitions::RolloutStateType::UNKNOWN);
    REQUIRE(FleetDefinitions::toRolloutStateType(1) == FleetDefinitions::RolloutStateType::IDLE);
    REQUIRE(FleetDefinitions::toRolloutStateType(2)
            == FleetDefinitions::RolloutStateType::ANNOUNCED);
    REQUIRE(FleetDefinitions::toRolloutStateType(3)
            == FleetDefinitions::RolloutStateType::DOWNLOADING);
    REQUIRE(FleetDefinitions::toRolloutStateType(4)
            == FleetDefinitions::RolloutStateType::VERIFYING);
    REQUIRE(FleetDefinitions::toRolloutStateType(5)
            == FleetDefinitions::RolloutStateType::ACTIVATED);
    REQUIRE(FleetDefinitions::toRolloutStateType(6) == FleetDefinitions::RolloutStateType::FAILED);
    REQUIRE(FleetDefinitions::toRolloutStateType(7) == FleetDefinitions::RolloutStateType::HALTED);

    // check integers that name no value
    REQUIRE(FleetDefinitions::toRolloutStateType(8) == FleetDefinitions::RolloutStateType::UNKNOWN);
    REQUIRE(FleetDefinitions::toRolloutStateType(0xFF)
            == FleetDefinitions::RolloutStateType::UNKNOWN);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Batch layout type can be converted to string",
                 "[FleetDefinitions][fromBatchLayoutType]")
{
    // check every value by its name
    REQUIRE(FleetDefinitions::fromBatchLayoutType(FleetDefinitions::BatchLayoutType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(FleetDefinitions::fromBatchLayoutType(FleetDefinitions::BatchLayoutType::ROW) == "ROW");
    REQUIRE(FleetDefinitions::fromBatchLayoutType(FleetDefinitions::BatchLayoutType::COLUMN)
            == "COLUMN");

    // check a value outside the enum
    REQUIRE(
        FleetDefinitions::fromBatchLayoutType(static_cast<FleetDefinitions::BatchLayoutType>(0xFF))
        == "UNKNOWN");
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Batch layout type can be converted from string",
                 "[FleetDefinitions][toBatchLayoutType]")
{
    // check every name
    REQUIRE(FleetDefinitions::toBatchLayoutType("UNKNOWN")
            == FleetDefinitions::BatchLayoutType::UNKNOWN);
    REQUIRE(FleetDefinitions::toBatchLayoutType("ROW") == FleetDefinitions::BatchLayoutType::ROW);
    REQUIRE(FleetDefinitions::toBatchLayoutType("COLUMN")
            == FleetDefinitions::BatchLayoutType::COLUMN);

    // check texts that name no value
    REQUIRE(FleetDefinitions::toBatchLayoutType("") == FleetDefinitions::BatchLayoutType::UNKNOWN);
    REQUIRE(FleetDefinitions::toBatchLayoutType("row")
            == FleetDefinitions::BatchLayoutType::UNKNOWN);
    REQUIRE(FleetDefinitions::toBatchLayoutType("ROW ")
            == FleetDefinitions::BatchLayoutType::UNKNOWN);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Consumer class type can be converted to string",
                 "[FleetDefinitions][fromConsumerClassType]")
{
    // check every value by its name
    REQUIRE(FleetDefinitions::fromConsumerClassType(FleetDefinitions::ConsumerClassType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(FleetDefinitions::fromConsumerClassType(FleetDefinitions::ConsumerClassType::DASHBOARD)
            == "DASHBOARD");
    REQUIRE(FleetDefinitions::fromConsumerClassType(FleetDefinitions::ConsumerClassType::ALERTER)
            == "ALERTER");
    REQUIRE(FleetDefinitions::fromConsumerClassType(FleetDefinitions::ConsumerClassType::RECORDER)
            == "RECORDER");
    REQUIRE(FleetDefinitions::fromConsumerClassType(FleetDefinitions::ConsumerClassType::ANALYTICS)
            == "ANALYTICS");

    // check a value outside the enum
    REQUIRE(FleetDefinitions::fromConsumerClassType(
                static_cast<FleetDefinitions::ConsumerClassType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Consumer class type can be converted from string",
                 "[FleetDefinitions][toConsumerClassType]")
{
    // check every name
    REQUIRE(FleetDefinitions::toConsumerClassType("UNKNOWN")
            == FleetDefinitions::ConsumerClassType::UNKNOWN);
    REQUIRE(FleetDefinitions::toConsumerClassType("DASHBOARD")
            == FleetDefinitions::ConsumerClassType::DASHBOARD);
    REQUIRE(FleetDefinitions::toConsumerClassType("ALERTER")
            == FleetDefinitions::ConsumerClassType::ALERTER);
    REQUIRE(FleetDefinitions::toConsumerClassType("RECORDER")
            == FleetDefinitions::ConsumerClassType::RECORDER);
    REQUIRE(FleetDefinitions::toConsumerClassType("ANALYTICS")
            == FleetDefinitions::ConsumerClassType::ANALYTICS);

    // check texts that name no value
    REQUIRE(FleetDefinitions::toConsumerClassType("")
            == FleetDefinitions::ConsumerClassType::UNKNOWN);
    REQUIRE(FleetDefinitions::toConsumerClassType("dashboard")
            == FleetDefinitions::ConsumerClassType::UNKNOWN);
    REQUIRE(FleetDefinitions::toConsumerClassType(" ALERTER")
            == FleetDefinitions::ConsumerClassType::UNKNOWN);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Alert state type can be converted to string",
                 "[FleetDefinitions][fromAlertStateType]")
{
    // check every value by its name
    REQUIRE(FleetDefinitions::fromAlertStateType(FleetDefinitions::AlertStateType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(FleetDefinitions::fromAlertStateType(FleetDefinitions::AlertStateType::NORMAL)
            == "NORMAL");
    REQUIRE(FleetDefinitions::fromAlertStateType(FleetDefinitions::AlertStateType::WARNING)
            == "WARNING");
    REQUIRE(FleetDefinitions::fromAlertStateType(FleetDefinitions::AlertStateType::ALARM)
            == "ALARM");
    REQUIRE(FleetDefinitions::fromAlertStateType(FleetDefinitions::AlertStateType::OFFLINE)
            == "OFFLINE");

    // check a value outside the enum
    REQUIRE(FleetDefinitions::fromAlertStateType(static_cast<FleetDefinitions::AlertStateType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Alert state type can be converted from string",
                 "[FleetDefinitions][toAlertStateType]")
{
    // check every name
    REQUIRE(FleetDefinitions::toAlertStateType("UNKNOWN")
            == FleetDefinitions::AlertStateType::UNKNOWN);
    REQUIRE(FleetDefinitions::toAlertStateType("NORMAL")
            == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(FleetDefinitions::toAlertStateType("WARNING")
            == FleetDefinitions::AlertStateType::WARNING);
    REQUIRE(FleetDefinitions::toAlertStateType("ALARM") == FleetDefinitions::AlertStateType::ALARM);
    REQUIRE(FleetDefinitions::toAlertStateType("OFFLINE")
            == FleetDefinitions::AlertStateType::OFFLINE);

    // check texts that name no value
    REQUIRE(FleetDefinitions::toAlertStateType("") == FleetDefinitions::AlertStateType::UNKNOWN);
    REQUIRE(FleetDefinitions::toAlertStateType("normal")
            == FleetDefinitions::AlertStateType::UNKNOWN);
    REQUIRE(FleetDefinitions::toAlertStateType("ALARM ")
            == FleetDefinitions::AlertStateType::UNKNOWN);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Alert rule type can be converted to string",
                 "[FleetDefinitions][fromAlertRuleType]")
{
    // check every value by its name
    REQUIRE(FleetDefinitions::fromAlertRuleType(FleetDefinitions::AlertRuleType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(FleetDefinitions::fromAlertRuleType(FleetDefinitions::AlertRuleType::THRESHOLD)
            == "THRESHOLD");
    REQUIRE(FleetDefinitions::fromAlertRuleType(FleetDefinitions::AlertRuleType::RATE_OF_CHANGE)
            == "RATE_OF_CHANGE");
    REQUIRE(FleetDefinitions::fromAlertRuleType(FleetDefinitions::AlertRuleType::SILENCE)
            == "SILENCE");

    // check a value outside the enum
    REQUIRE(FleetDefinitions::fromAlertRuleType(static_cast<FleetDefinitions::AlertRuleType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Alert rule type can be converted from string",
                 "[FleetDefinitions][toAlertRuleType]")
{
    // check every name
    REQUIRE(FleetDefinitions::toAlertRuleType("UNKNOWN")
            == FleetDefinitions::AlertRuleType::UNKNOWN);
    REQUIRE(FleetDefinitions::toAlertRuleType("THRESHOLD")
            == FleetDefinitions::AlertRuleType::THRESHOLD);
    REQUIRE(FleetDefinitions::toAlertRuleType("RATE_OF_CHANGE")
            == FleetDefinitions::AlertRuleType::RATE_OF_CHANGE);
    REQUIRE(FleetDefinitions::toAlertRuleType("SILENCE")
            == FleetDefinitions::AlertRuleType::SILENCE);

    // check texts that name no value
    REQUIRE(FleetDefinitions::toAlertRuleType("") == FleetDefinitions::AlertRuleType::UNKNOWN);
    REQUIRE(FleetDefinitions::toAlertRuleType("threshold")
            == FleetDefinitions::AlertRuleType::UNKNOWN);
    REQUIRE(FleetDefinitions::toAlertRuleType("SILENCE ")
            == FleetDefinitions::AlertRuleType::UNKNOWN);
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Fleet message types, rollout states and presence states have their texts",
                 "[FleetDefinitions][testStateTexts]")
{
    // check the texts of the message types at both ends of the range
    REQUIRE(FleetDefinitions::getFleetMessageTypeText(FleetDefinitions::FleetMessageType::SAMPLE)
            == "SAMPLE");
    REQUIRE(FleetDefinitions::getFleetMessageTypeText(
                FleetDefinitions::FleetMessageType::REGISTRY_HEARTBEAT)
            == "REGISTRY_HEARTBEAT");
    REQUIRE(FleetDefinitions::getFleetMessageTypeText(FleetDefinitions::FleetMessageType::UNKNOWN)
            == "UNKNOWN");

    // check the texts of the states
    REQUIRE(FleetDefinitions::getRolloutStateTypeText(FleetDefinitions::RolloutStateType::ACTIVATED)
            == "ACTIVATED");
    REQUIRE(FleetDefinitions::getRolloutStateTypeText(FleetDefinitions::RolloutStateType::HALTED)
            == "HALTED");
    REQUIRE(FleetDefinitions::getRolloutStateTypeText(
                static_cast<FleetDefinitions::RolloutStateType>(0xFF))
            == "UNKNOWN");
    REQUIRE(FleetDefinitions::getPresenceStateTypeText(FleetDefinitions::PresenceStateType::ONLINE)
            == "ONLINE");
    REQUIRE(FleetDefinitions::getPresenceStateTypeText(FleetDefinitions::PresenceStateType::EXPIRED)
            == "EXPIRED");
    REQUIRE(FleetDefinitions::getPresenceStateTypeText(
                static_cast<FleetDefinitions::PresenceStateType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "The fleet message types lie in their range and no library type does",
                 "[FleetDefinitions][testMessageTypeRange]")
{
    // check every fleet message type
    for (uint16_t messageType = FleetDefinitions::fromFleetMessageType(
             FleetDefinitions::FleetMessageType::SAMPLE);
         messageType <= FleetDefinitions::fromFleetMessageType(
             FleetDefinitions::FleetMessageType::REGISTRY_HEARTBEAT);
         ++messageType) {
        REQUIRE(FleetDefinitions::getFleetMessageTypeInRange(messageType));
        REQUIRE(FleetDefinitions::toFleetMessageType(messageType)
                != FleetDefinitions::FleetMessageType::UNKNOWN);
    }

    // check the edges of the range
    REQUIRE(
        FleetDefinitions::getFleetMessageTypeInRange(FleetDefinitions::MINIMUM_FLEET_MESSAGE_TYPE));
    REQUIRE(
        FleetDefinitions::getFleetMessageTypeInRange(FleetDefinitions::MAXIMUM_FLEET_MESSAGE_TYPE));
    REQUIRE_FALSE(FleetDefinitions::getFleetMessageTypeInRange(
        FleetDefinitions::MINIMUM_FLEET_MESSAGE_TYPE - 1));
    REQUIRE_FALSE(FleetDefinitions::getFleetMessageTypeInRange(
        FleetDefinitions::MAXIMUM_FLEET_MESSAGE_TYPE + 1));

    // check the message types of the library
    REQUIRE_FALSE(FleetDefinitions::getFleetMessageTypeInRange(
        Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT)));
    REQUIRE_FALSE(FleetDefinitions::getFleetMessageTypeInRange(
        Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE)));
    REQUIRE_FALSE(FleetDefinitions::getFleetMessageTypeInRange(0));
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Device names have a site, the separator and four digits, and nothing else is one",
                 "[FleetDefinitions][testDeviceNames]")
{
    // check the names that the builders give
    REQUIRE(FleetDefinitions::getSiteName(1) == "site1");
    REQUIRE(FleetDefinitions::getSiteName(999) == "site999");
    REQUIRE(FleetDefinitions::getDeviceName(1, 42) == "site1.dev0042");
    REQUIRE(FleetDefinitions::getDeviceName(12, 9999) == "site12.dev9999");
    REQUIRE(FleetDefinitions::getDeviceNameValid("site1.dev0042"));
    REQUIRE(FleetDefinitions::getDeviceNameValid("site999.dev0000"));

    // check texts that are no device name
    REQUIRE_FALSE(FleetDefinitions::getDeviceNameValid(""));
    REQUIRE_FALSE(FleetDefinitions::getDeviceNameValid("site1"));
    REQUIRE_FALSE(FleetDefinitions::getDeviceNameValid("site.dev0042"));
    REQUIRE_FALSE(FleetDefinitions::getDeviceNameValid("site1000.dev0042"));
    REQUIRE_FALSE(FleetDefinitions::getDeviceNameValid("site1.dev042"));
    REQUIRE_FALSE(FleetDefinitions::getDeviceNameValid("site1.dev00042"));
    REQUIRE_FALSE(FleetDefinitions::getDeviceNameValid("site1.dev004x"));
    REQUIRE_FALSE(FleetDefinitions::getDeviceNameValid("place1.dev0042"));
    REQUIRE_FALSE(FleetDefinitions::getDeviceNameValid("site1.node0042"));
    REQUIRE_FALSE(FleetDefinitions::getDeviceNameValid("site1.dev0042.temp"));
    REQUIRE_FALSE(FleetDefinitions::getDeviceNameValid("site1_dev0042"));

    // check the site of a name
    REQUIRE(FleetDefinitions::getSiteNameOfDeviceName("site12.dev0001") == "site12");
    REQUIRE(FleetDefinitions::getSiteNameOfDeviceName("site12.dev01").empty());
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "A topic reads back into site, device and sensor, a malformed topic is refused",
                 "[FleetDefinitions][testReadTopic]")
{
    // check the topic of every sensor kind
    for (uint8_t sensorKindIndex = 1; sensorKindIndex <= FleetDefinitions::MAXIMUM_SENSOR_KIND;
         ++sensorKindIndex) {
        const FleetDefinitions::SensorKindType sensorKindType = FleetDefinitions::toSensorKindType(
            sensorKindIndex);
        const std::string topic = FleetDefinitions::getTopic(deviceName, sensorKindType);
        std::string siteName;
        std::string readDeviceName;
        FleetDefinitions::SensorKindType readSensorKindType
            = FleetDefinitions::SensorKindType::UNKNOWN;
        REQUIRE(FleetDefinitions::readTopic(topic, siteName, readDeviceName, readSensorKindType));
        REQUIRE(siteName == "site1");
        REQUIRE(readDeviceName == deviceName);
        REQUIRE(readSensorKindType == sensorKindType);
    }

    // check a sensor level that names no kind
    std::string siteName;
    std::string readDeviceName;
    FleetDefinitions::SensorKindType readSensorKindType
        = FleetDefinitions::SensorKindType::TEMPERATURE;
    REQUIRE(FleetDefinitions::readTopic("site1.dev0042.flow",
                                        siteName,
                                        readDeviceName,
                                        readSensorKindType));
    REQUIRE(readSensorKindType == FleetDefinitions::SensorKindType::UNKNOWN);

    // check malformed topics
    REQUIRE_FALSE(FleetDefinitions::readTopic("", siteName, readDeviceName, readSensorKindType));
    REQUIRE_FALSE(
        FleetDefinitions::readTopic("site1.dev0042", siteName, readDeviceName, readSensorKindType));
    REQUIRE_FALSE(
        FleetDefinitions::readTopic("site1.dev0042.", siteName, readDeviceName, readSensorKindType));
    REQUIRE_FALSE(FleetDefinitions::readTopic("site1.dev42.temp",
                                              siteName,
                                              readDeviceName,
                                              readSensorKindType));
    REQUIRE_FALSE(
        FleetDefinitions::readTopic("rollout.site1", siteName, readDeviceName, readSensorKindType));
    REQUIRE_FALSE(
        FleetDefinitions::readTopic("site1.dev0042."
                                        + std::string(FleetDefinitions::MAXIMUM_TOPIC_SIZE, 't'),
                                    siteName,
                                    readDeviceName,
                                    readSensorKindType));

    // check the topics of the manifests
    REQUIRE(FleetDefinitions::getRolloutTopic("site7") == "rollout.site7");
}

TEST_CASE_METHOD(
    TestFleetDefinitions,
    "Topic prefixes of one and two levels end with the separator, more levels give the whole topic",
    "[FleetDefinitions][testTopicPrefix]")
{
    // check the levels of a sample topic
    const std::string topic
        = FleetDefinitions::getTopic(deviceName, FleetDefinitions::SensorKindType::TEMPERATURE);
    REQUIRE(topic == "site1.dev0042.temp");
    REQUIRE(FleetDefinitions::getTopicPrefix(topic, 0).empty());
    REQUIRE(FleetDefinitions::getTopicPrefix(topic, 1) == "site1.");
    REQUIRE(FleetDefinitions::getTopicPrefix(topic, 2) == "site1.dev0042.");
    REQUIRE(FleetDefinitions::getTopicPrefix(topic, FleetDefinitions::TOPIC_LEVEL_COUNT) == topic);
    REQUIRE(FleetDefinitions::getTopicPrefix(topic, FleetDefinitions::TOPIC_LEVEL_COUNT + 1)
            == topic);

    // check the prefix of a device
    REQUIRE(FleetDefinitions::getDevicePrefix(deviceName) == "site1.dev0042.");
    REQUIRE(FleetDefinitions::getTopicPrefix(topic, 2)
            == FleetDefinitions::getDevicePrefix(deviceName));
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Every sensor kind has a name, unit, number type and range, its name finds it",
                 "[FleetDefinitions][testSensorProperties]")
{
    // check every kind
    for (uint8_t sensorKindIndex = 1; sensorKindIndex <= FleetDefinitions::MAXIMUM_SENSOR_KIND;
         ++sensorKindIndex) {
        const FleetDefinitions::SensorKindType sensorKindType = FleetDefinitions::toSensorKindType(
            sensorKindIndex);
        const FleetDefinitions::SensorProperties sensorProperties
            = FleetDefinitions::getSensorProperties(sensorKindType);
        REQUIRE_FALSE(sensorProperties.name.empty());
        REQUIRE_FALSE(sensorProperties.unit.empty());
        REQUIRE_FALSE(sensorProperties.numberType == FleetDefinitions::NumberType::UNKNOWN);
        REQUIRE(sensorProperties.scale >= 1.0);
        REQUIRE(sensorProperties.minimumValue < sensorProperties.maximumValue);
        REQUIRE(FleetDefinitions::getSensorKindTypeWithName(sensorProperties.name)
                == sensorKindType);
        REQUIRE(FleetDefinitions::getSensorKindTypeOfIndex(static_cast<size_t>(sensorKindIndex - 1))
                == sensorKindType);
    }

    // check that an integer kind holds its scaled range
    const FleetDefinitions::SensorProperties temperatureProperties
        = FleetDefinitions::getSensorProperties(FleetDefinitions::SensorKindType::TEMPERATURE);
    REQUIRE(temperatureProperties.name == "temp");
    REQUIRE(temperatureProperties.numberType == FleetDefinitions::NumberType::INT16);
    REQUIRE(temperatureProperties.maximumValue * temperatureProperties.scale <= 32767.0);
    REQUIRE(temperatureProperties.minimumValue * temperatureProperties.scale >= -32768.0);

    // check the kinds after the last one and an unknown kind
    REQUIRE(FleetDefinitions::getSensorKindTypeOfIndex(FleetDefinitions::MAXIMUM_SENSOR_KIND)
            == FleetDefinitions::SensorKindType::TEMPERATURE);
    REQUIRE(FleetDefinitions::getSensorKindTypeWithName("flow")
            == FleetDefinitions::SensorKindType::UNKNOWN);
    REQUIRE(FleetDefinitions::getSensorKindTypeWithName("")
            == FleetDefinitions::SensorKindType::UNKNOWN);
    REQUIRE(FleetDefinitions::getSensorKindTypeWithName("temp ")
            == FleetDefinitions::SensorKindType::UNKNOWN);
    REQUIRE(FleetDefinitions::getSensorProperties(FleetDefinitions::SensorKindType::UNKNOWN)
                .name.empty());

    // check the element sizes of the number types
    REQUIRE(FleetDefinitions::getNumberTypeSize(FleetDefinitions::NumberType::UNKNOWN)
            == static_cast<size_t>(0));
    REQUIRE(FleetDefinitions::getNumberTypeSize(FleetDefinitions::NumberType::FLOAT32)
            == static_cast<size_t>(4));
    REQUIRE(FleetDefinitions::getNumberTypeSize(FleetDefinitions::NumberType::FLOAT64)
            == static_cast<size_t>(8));
    REQUIRE(FleetDefinitions::getNumberTypeSize(FleetDefinitions::NumberType::INT16)
            == static_cast<size_t>(2));
    REQUIRE(FleetDefinitions::getNumberTypeSize(FleetDefinitions::NumberType::INT32)
            == static_cast<size_t>(4));
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "Key names replace the separator and give the device name back",
                 "[FleetDefinitions][testKeyNames]")
{
    // check the round trip
    REQUIRE(FleetDefinitions::getKeyName(deviceName) == "site1_dev0042");
    REQUIRE(FleetDefinitions::getDeviceNameOfKeyName("site1_dev0042") == deviceName);

    // check names that belong to no device
    REQUIRE(FleetDefinitions::getDeviceNameOfKeyName("fleet-proxy").empty());
    REQUIRE(FleetDefinitions::getDeviceNameOfKeyName("site1_dev42").empty());
    REQUIRE(FleetDefinitions::getDeviceNameOfKeyName("site1_dev0042_x").empty());
    REQUIRE(FleetDefinitions::getDeviceNameOfKeyName("").empty());
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "A prefix check is byte by byte, only the empty prefix allows the empty one",
                 "[FleetDefinitions][testPrefixAllowed]")
{
    // check topics and prefixes inside the allowed prefixes
    REQUIRE(FleetDefinitions::getPrefixAllowed("site1.dev0042.temp", allowedPrefixes));
    REQUIRE(FleetDefinitions::getPrefixAllowed("site1.", allowedPrefixes));
    REQUIRE(FleetDefinitions::getPrefixAllowed("site2.dev0001.hum", allowedPrefixes));

    // check topics and prefixes outside them, byte by byte
    REQUIRE_FALSE(FleetDefinitions::getPrefixAllowed("site10.dev0001.temp", allowedPrefixes));
    REQUIRE_FALSE(FleetDefinitions::getPrefixAllowed("site1", allowedPrefixes));
    REQUIRE_FALSE(FleetDefinitions::getPrefixAllowed("site2.", allowedPrefixes));
    REQUIRE_FALSE(FleetDefinitions::getPrefixAllowed("SITE1.dev0042.temp", allowedPrefixes));
    REQUIRE_FALSE(FleetDefinitions::getPrefixAllowed("", allowedPrefixes));

    // check the empty list and the empty allowed prefix
    REQUIRE_FALSE(FleetDefinitions::getPrefixAllowed("site1.", std::vector<std::string>()));
    REQUIRE(FleetDefinitions::getPrefixAllowed("", std::vector<std::string>(1, std::string())));
    REQUIRE(
        FleetDefinitions::getPrefixAllowed("site9.", std::vector<std::string>(1, std::string())));
}

TEST_CASE_METHOD(TestFleetDefinitions,
                 "The batch, snapshot and chunk limits follow the message limits of Settings",
                 "[FleetDefinitions][testLimits]")
{
    // check that a batch fits one array and a chunk one binary of this build
    REQUIRE(FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT >= static_cast<size_t>(1));
    REQUIRE(FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT <= Settings::MaximumArraySize);
    REQUIRE(FleetSettings::CHUNK_SIZE >= static_cast<size_t>(1));
    REQUIRE(FleetSettings::CHUNK_SIZE <= Settings::MaximumBinarySize / 2);
    REQUIRE(FleetSettings::CREDIT_WINDOW >= static_cast<size_t>(1));
    REQUIRE(FleetSettings::CREDIT_WINDOW <= Settings::MaximumPendingRequests);

    // check that a page of the registry fits one frame
    REQUIRE(FleetSettings::SNAPSHOT_PAGE_ENTRY_COUNT >= static_cast<size_t>(1));
    REQUIRE(FleetSettings::SNAPSHOT_PAGE_ENTRY_COUNT * 128 <= Settings::MaximumMessageSize);

    // check that a name, a version and a topic fit their limits
    REQUIRE(FleetDefinitions::getDeviceName(FleetSettings::MAXIMUM_SITE_COUNT,
                                            FleetSettings::MAXIMUM_DEVICE_NUMBER)
                .size()
            <= FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE);
    REQUIRE(FleetDefinitions::getTopic(
                FleetDefinitions::getDeviceName(FleetSettings::MAXIMUM_SITE_COUNT,
                                                FleetSettings::MAXIMUM_DEVICE_NUMBER),
                FleetDefinitions::SensorKindType::ENERGY)
                .size()
            <= FleetDefinitions::MAXIMUM_TOPIC_SIZE);

    // check the batch limit of the default and of the small limits
    REQUIRE(FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT
            == std::min(static_cast<size_t>(256), Settings::MaximumArraySize));
}
