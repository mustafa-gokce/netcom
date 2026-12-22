#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/AlertRules.h"
#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetSettings.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestAlertRules
{
public:
    /*
     * Alert rules test fixture, the rules are pure.
     */
    TestAlertRules()
        : alertRules()
    {}
    ~TestAlertRules() = default;

    /*
     * Get a sample of a sensor kind with a value and a wall time.
     */
    [[nodiscard]] static FleetMessages::SampleValue getSample(
        const FleetDefinitions::SensorKindType sensorKindType,
        const double value,
        const std::chrono::milliseconds sampleTime)
    {
        // fill the sample
        FleetMessages::SampleValue sampleValue;
        sampleValue.sensorKindType = sensorKindType;
        sampleValue.sampleTime = sampleTime;
        sampleValue.value = value;
        return sampleValue;
    }

    /*
     * Get a temperature sample.
     */
    [[nodiscard]] static FleetMessages::SampleValue getTemperature(const double value)
    {
        // expose the sample
        return getSample(FleetDefinitions::SensorKindType::TEMPERATURE, value, 1000ms);
    }

    /*
     * Read the text of a file of the source tree, the path is relative to the root of the tree.
     */
    [[nodiscard]] static std::string readSourceFile(const std::string &relativePath)
    {
        // try the working directory, which is the root of the tree when the tests run from there
        std::ifstream stream(relativePath, std::ios::in | std::ios::binary);

        // try the root of the tree one level above this file, the name of this file may be relative to the build
        if (!stream.is_open()) {
            const std::string sourcePath = __FILE__;
            const std::string sourceDirectory = sourcePath.substr(0,
                                                                  sourcePath.find_last_of("/\\")
                                                                      + 1);
            stream.open(sourceDirectory + "../" + relativePath, std::ios::in | std::ios::binary);
        }
        REQUIRE(stream.is_open());
        return std::string((std::istreambuf_iterator<char>(stream)),
                           std::istreambuf_iterator<char>());
    }

    // delete copy and move operators
    TestAlertRules(const TestAlertRules &other) = delete;
    TestAlertRules &operator=(const TestAlertRules &other) = delete;
    TestAlertRules(TestAlertRules &&other) noexcept = delete;
    TestAlertRules &operator=(TestAlertRules &&other) noexcept = delete;

protected:
    static constexpr std::string_view Topic
        = "site1.dev0001.temp"; // topic of the samples of the tests

protected:
    AlertRules::AlertRules alertRules; // rules under test
};

TEST_CASE_METHOD(TestAlertRules,
                 "The rules file of apps/fleet parses and every kind of line is read",
                 "[AlertRules][testParse]")
{
    // the rules file of the case study parses
    std::string errorText;
    REQUIRE(alertRules.parse(readSourceFile("apps/fleet/rules.txt"), errorText));
    CAPTURE(errorText);
    REQUIRE(errorText.empty());
    const std::vector<AlertRules::AlertRule> &alertRulesOfFile = alertRules.getAlertRules();
    REQUIRE(alertRulesOfFile.size() == static_cast<size_t>(7));

    // a threshold line
    REQUIRE(alertRulesOfFile.at(0).alertRuleType == FleetDefinitions::AlertRuleType::THRESHOLD);
    REQUIRE(alertRulesOfFile.at(0).prefix == "site");
    REQUIRE(alertRulesOfFile.at(0).sensorKindType == FleetDefinitions::SensorKindType::TEMPERATURE);
    REQUIRE(alertRulesOfFile.at(0).above);
    REQUIRE(alertRulesOfFile.at(0).warningLimit == Catch::Approx(35.0));
    REQUIRE(alertRulesOfFile.at(0).alarmLimit == Catch::Approx(45.0));
    REQUIRE(alertRulesOfFile.at(0).lineNumber > static_cast<size_t>(0));
    REQUIRE_FALSE(alertRulesOfFile.at(1).above);

    // a rate line
    REQUIRE(alertRulesOfFile.at(2).alertRuleType == FleetDefinitions::AlertRuleType::RATE_OF_CHANGE);
    REQUIRE(alertRulesOfFile.at(2).largestChange == Catch::Approx(5.0));
    REQUIRE(alertRulesOfFile.at(2).window == 60s);

    // a silence line
    REQUIRE(alertRulesOfFile.at(6).alertRuleType == FleetDefinitions::AlertRuleType::SILENCE);
    REQUIRE(alertRulesOfFile.at(6).prefix == "site");
    REQUIRE(alertRulesOfFile.at(6).window == 10s);

    // comments, blank lines, extra white space and carriage returns do not matter
    AlertRules::AlertRules otherRules;
    const std::string messyText
        = std::string("# comment\r\n\r\n  threshold   site1.  hum below 30 20  # trailing\r\n\t\n")
          + "rate site1. volt 0.5 5\n" + "silence site2. 1";
    REQUIRE(otherRules.parse(messyText, errorText));
    REQUIRE(otherRules.getAlertRules().size() == static_cast<size_t>(3));
    REQUIRE(otherRules.getAlertRules().at(0).lineNumber == static_cast<size_t>(3));
    REQUIRE(otherRules.getAlertRules().at(1).lineNumber == static_cast<size_t>(5));
    REQUIRE(otherRules.getAlertRules().at(1).largestChange == Catch::Approx(0.5));
    REQUIRE(otherRules.getAlertRules().at(2).window == 1s);

    // a file that does not exist is an error with the path
    AlertRules::AlertRules fileRules;
    REQUIRE_FALSE(fileRules.load("/this/file/does/not/exist.txt", errorText));
    REQUIRE(errorText.find("exist.txt") < errorText.size());
}

TEST_CASE_METHOD(TestAlertRules,
                 "A malformed line refuses the whole file with its line number",
                 "[AlertRules][testParseErrors]")
{
    // every text has one wrong line, the number of that line is in the error
    struct ErrorCase
    {
        std::string rulesText;      // text with a wrong line
        std::string expectedNumber; // line number in the error text
    };
    static const std::vector<ErrorCase> errorCases({
        {"bogus site1. temp 1 2", "line 1:"},
        {"threshold site1. temp above 35", "line 1:"},
        {"threshold site1. temp above 35 45 50", "line 1:"},
        {"threshold site1. nothing above 35 45", "line 1:"},
        {"threshold site1. temp sideways 35 45", "line 1:"},
        {"threshold site1. temp above warm 45", "line 1:"},
        {"threshold site1. temp above 35 hot", "line 1:"},
        {"threshold site1. temp above nan 45", "line 1:"},
        {"threshold site1. temp above 1e999 2", "line 1:"},
        {"threshold site1. temp above 45 35", "line 1:"},
        {"threshold site1. temp above 35 35", "line 1:"},
        {"threshold site1. temp below 5 6", "line 1:"},
        {"rate site1. temp 0 60", "line 1:"},
        {"rate site1. temp -1 60", "line 1:"},
        {"rate site1. temp 5 0", "line 1:"},
        {"rate site1. temp 5 86401", "line 1:"},
        {"rate site1. temp 5 6.5", "line 1:"},
        {"rate site1. temp 5", "line 1:"},
        {"silence site1.", "line 1:"},
        {"silence site1. 0", "line 1:"},
        {"silence site1. ten", "line 1:"},
        {"silence site1. 10 20", "line 1:"},
        {"silence site1.\x01x 10", "line 1:"},
        {"# comment\n\nthreshold site1. temp above 35 45\nrate site1. temp 5 x\n", "line 4:"},
        {"silence site1. 10\nsilence site2. 10\nwrong\n", "line 3:"},
    });
    for (size_t index = 0; index < errorCases.size(); ++index) {
        CAPTURE(index);
        AlertRules::AlertRules errorRules;
        std::string errorText;
        REQUIRE_FALSE(errorRules.parse(errorCases.at(index).rulesText, errorText));
        CAPTURE(errorText);
        REQUIRE(errorText.find(errorCases.at(index).expectedNumber) == static_cast<size_t>(0));
        REQUIRE(errorRules.getAlertRules().empty());
    }

    // a file that fails leaves the rules of the earlier parse
    std::string errorText;
    REQUIRE(alertRules.parse("silence site1. 10\n", errorText));
    REQUIRE_FALSE(alertRules.parse("silence site1. 10\nsilence site1. x\n", errorText));
    REQUIRE(alertRules.getAlertRules().size() == static_cast<size_t>(1));

    // too long a prefix is refused
    REQUIRE_FALSE(alertRules.parse("silence "
                                       + std::string(FleetDefinitions::MAXIMUM_TOPIC_SIZE + 1, 'a')
                                       + " 10\n",
                                   errorText));
    REQUIRE(alertRules.parse("silence " + std::string(FleetDefinitions::MAXIMUM_TOPIC_SIZE, 'a')
                                 + " 10\n",
                             errorText));

    // the maximum count is allowed and one more is refused with its line
    std::string rulesText;
    for (size_t index = 0; index < FleetSettings::MAXIMUM_ALERT_RULE_COUNT; ++index) {
        rulesText += "silence site" + std::to_string(index) + ". 10\n";
    }
    REQUIRE(alertRules.parse(rulesText, errorText));
    REQUIRE(alertRules.getAlertRules().size() == FleetSettings::MAXIMUM_ALERT_RULE_COUNT);
    rulesText += "silence extra. 10\n";
    REQUIRE_FALSE(alertRules.parse(rulesText, errorText));
    CAPTURE(errorText);
    REQUIRE(
        errorText.find("line " + std::to_string(FleetSettings::MAXIMUM_ALERT_RULE_COUNT + 1) + ":")
        == static_cast<size_t>(0));
    REQUIRE(alertRules.getAlertRules().size() == FleetSettings::MAXIMUM_ALERT_RULE_COUNT);
}

TEST_CASE_METHOD(TestAlertRules,
                 "A threshold goes NORMAL, WARNING, ALARM and back with hysteresis",
                 "[AlertRules][testThreshold]")
{
    // a rule above its limits
    std::string errorText;
    REQUIRE(alertRules.parse("threshold site1. temp above 35 45\n", errorText));
    const std::string topic(Topic);
    REQUIRE(alertRules.getAlertStateType(topic, 0) == FleetDefinitions::AlertStateType::NORMAL);

    // inside the limits nothing happens
    REQUIRE(alertRules.onSample(topic, getTemperature(30.0), 1ms).empty());

    // the warning limit itself warns
    std::vector<AlertRules::AlertEvent> alertEvents = alertRules.onSample(topic,
                                                                          getTemperature(35.0),
                                                                          2ms);
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).subject == topic);
    REQUIRE(alertEvents.at(0).ruleIndex == static_cast<size_t>(0));
    REQUIRE(alertEvents.at(0).previousAlertStateType == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::WARNING);
    REQUIRE(alertEvents.at(0).value == Catch::Approx(35.0));
    REQUIRE(alertEvents.at(0).wallTime == 1000ms);
    REQUIRE(alertRules.getAlertStateType(topic, 0) == FleetDefinitions::AlertStateType::WARNING);

    // a value on the limit does not flap, the warning ends one percent below the limit
    REQUIRE(alertRules.onSample(topic, getTemperature(34.9), 3ms).empty());
    REQUIRE(alertRules.onSample(topic, getTemperature(35.0), 4ms).empty());
    REQUIRE(alertRules.onSample(topic, getTemperature(34.66), 5ms).empty());
    alertEvents = alertRules.onSample(topic, getTemperature(34.6), 6ms);
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).previousAlertStateType == FleetDefinitions::AlertStateType::WARNING);
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(alertRules.getAlertStateType(topic, 0) == FleetDefinitions::AlertStateType::NORMAL);

    // the alarm limit alarms at once from NORMAL and holds like the warning
    alertEvents = alertRules.onSample(topic, getTemperature(45.0), 7ms);
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).previousAlertStateType == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::ALARM);
    REQUIRE(alertRules.onSample(topic, getTemperature(44.9), 8ms).empty());
    REQUIRE(alertRules.onSample(topic, getTemperature(44.6), 9ms).empty());

    // back inside the alarm limit by its band the state is WARNING, which holds above 34.65
    alertEvents = alertRules.onSample(topic, getTemperature(44.5), 10ms);
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).previousAlertStateType == FleetDefinitions::AlertStateType::ALARM);
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::WARNING);
    REQUIRE(alertRules.onSample(topic, getTemperature(36.0), 11ms).empty());
    alertEvents = alertRules.onSample(topic, getTemperature(20.0), 12ms);
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::NORMAL);

    // a fall from ALARM below every limit is one change to NORMAL
    REQUIRE(alertRules.onSample(topic, getTemperature(50.0), 13ms).size() == static_cast<size_t>(1));
    alertEvents = alertRules.onSample(topic, getTemperature(20.0), 14ms);
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).previousAlertStateType == FleetDefinitions::AlertStateType::ALARM);
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::NORMAL);

    // every topic has its own state
    REQUIRE(alertRules.onSample("site1.dev0002.temp", getTemperature(40.0), 15ms).size()
            == static_cast<size_t>(1));
    REQUIRE(alertRules.getAlertStateType("site1.dev0002.temp", 0)
            == FleetDefinitions::AlertStateType::WARNING);
    REQUIRE(alertRules.getAlertStateType(topic, 0) == FleetDefinitions::AlertStateType::NORMAL);

    // a rule below its limits mirrors the rule above
    AlertRules::AlertRules belowRules;
    REQUIRE(belowRules.parse("threshold site1. batt below 20 10\nthreshold site1. temp below 5 0\n",
                             errorText));
    const std::string batteryTopic = "site1.dev0001.batt";
    const FleetDefinitions::SensorKindType batteryKind = FleetDefinitions::SensorKindType::BATTERY;
    REQUIRE(belowRules.onSample(batteryTopic, getSample(batteryKind, 25.0, 1ms), 1ms).empty());
    REQUIRE(belowRules.onSample(batteryTopic, getSample(batteryKind, 20.0, 1ms), 2ms).size()
            == static_cast<size_t>(1));
    REQUIRE(belowRules.onSample(batteryTopic, getSample(batteryKind, 20.1, 1ms), 3ms).empty());
    REQUIRE(belowRules.onSample(batteryTopic, getSample(batteryKind, 20.3, 1ms), 4ms).size()
            == static_cast<size_t>(1));
    REQUIRE(belowRules.getAlertStateType(batteryTopic, 0)
            == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(belowRules.onSample(batteryTopic, getSample(batteryKind, 10.0, 1ms), 5ms).size()
            == static_cast<size_t>(1));
    REQUIRE(belowRules.getAlertStateType(batteryTopic, 0)
            == FleetDefinitions::AlertStateType::ALARM);
    REQUIRE(belowRules.onSample(batteryTopic, getSample(batteryKind, 5.0, 1ms), 6ms).empty());

    // a limit of zero takes its band from the other limit
    REQUIRE(belowRules.onSample(Topic.data(), getTemperature(0.0), 7ms).size()
            == static_cast<size_t>(1));
    REQUIRE(belowRules.getAlertStateType(std::string(Topic), 1)
            == FleetDefinitions::AlertStateType::ALARM);
    REQUIRE(belowRules.onSample(Topic.data(), getTemperature(0.04), 8ms).empty());
    const std::vector<AlertRules::AlertEvent> zeroEvents = belowRules.onSample(Topic.data(),
                                                                               getTemperature(0.06),
                                                                               9ms);
    REQUIRE(zeroEvents.size() == static_cast<size_t>(1));
    REQUIRE(zeroEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::WARNING);
}

TEST_CASE_METHOD(TestAlertRules,
                 "A change larger than the rate within the window raises ALARM",
                 "[AlertRules][testRateOfChange]")
{
    // a change of 5 within 60 seconds
    std::string errorText;
    REQUIRE(alertRules.parse("rate site1. temp 5 60\n", errorText));
    const std::string topic(Topic);

    // slow changes stay inside the rate
    REQUIRE(alertRules.onSample(topic, getTemperature(20.0), 0s).empty());
    REQUIRE(alertRules.onSample(topic, getTemperature(22.0), 10s).empty());

    // the span of the window passes the rate
    std::vector<AlertRules::AlertEvent> alertEvents = alertRules.onSample(topic,
                                                                          getTemperature(26.0),
                                                                          20s);
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).previousAlertStateType == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::ALARM);
    REQUIRE(alertEvents.at(0).value == Catch::Approx(6.0));
    REQUIRE(alertRules.onSample(topic, getTemperature(26.0), 30s).empty());

    // the old values leave the window and the change falls
    alertEvents = alertRules.onSample(topic, getTemperature(26.0), 70s);
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(alertEvents.at(0).value == Catch::Approx(4.0));

    // a drop is a change too
    REQUIRE(alertRules.onSample(topic, getTemperature(22.0), 71s).empty());
    alertEvents = alertRules.onSample(topic, getTemperature(20.9), 72s);
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::ALARM);

    // the alarm holds while the change is within one percent of the rate, 4.97 of 5
    const std::string heldTopic = "site1.dev0002.temp";
    REQUIRE(alertRules.onSample(heldTopic, getTemperature(0.0), 100s).empty());
    REQUIRE(alertRules.onSample(heldTopic, getTemperature(5.1), 110s).size()
            == static_cast<size_t>(1));
    REQUIRE(alertRules.onSample(heldTopic, getTemperature(0.13), 140s).empty());
    REQUIRE(alertRules.onSample(heldTopic, getTemperature(0.13), 161s).empty());
    REQUIRE(alertRules.getAlertStateType(heldTopic, 0) == FleetDefinitions::AlertStateType::ALARM);
    alertEvents = alertRules.onSample(heldTopic, getTemperature(0.13), 171s);
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::NORMAL);

    // a silent topic loses its window, the next sample starts a new one
    REQUIRE(alertRules.maintain(200s, 0ms).empty());
    alertEvents = alertRules.onSample(topic, getTemperature(21.2), 300s);
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(alertEvents.at(0).value == Catch::Approx(0.0));

    // another sensor is no sample of the rule
    REQUIRE(alertRules.getSkippedCount() == static_cast<uint64_t>(0));
    REQUIRE(alertRules
                .onSample("site1.dev0001.hum",
                          getSample(FleetDefinitions::SensorKindType::HUMIDITY, 90.0, 1s),
                          301s)
                .empty());
    REQUIRE(alertRules.getSkippedCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestAlertRules,
                 "A silent device goes OFFLINE and its next sample brings it back",
                 "[AlertRules][testSilence]")
{
    // devices of site1 may be silent for 10 seconds
    std::string errorText;
    REQUIRE(alertRules.parse("silence site1. 10\n", errorText));
    REQUIRE(alertRules.onSample("site1.dev0001.temp", getTemperature(20.0), 0s).empty());
    REQUIRE(alertRules
                .onSample("site1.dev0002.hum",
                          getSample(FleetDefinitions::SensorKindType::HUMIDITY, 50.0, 0ms),
                          0s)
                .empty());
    REQUIRE(alertRules.maintain(5s, 5000ms).empty());

    // only the device that fell silent goes OFFLINE
    REQUIRE(alertRules.onSample("site1.dev0002.temp", getTemperature(21.0), 8s).empty());
    const std::vector<AlertRules::AlertEvent> alertEvents = alertRules.maintain(10s, 10000ms);
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).subject == "site1.dev0001");
    REQUIRE(alertEvents.at(0).ruleIndex == static_cast<size_t>(0));
    REQUIRE(alertEvents.at(0).previousAlertStateType == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::OFFLINE);
    REQUIRE(alertEvents.at(0).wallTime == 10000ms);
    REQUIRE(alertRules.getAlertStateType("site1.dev0001", 0)
            == FleetDefinitions::AlertStateType::OFFLINE);
    REQUIRE(alertRules.getAlertStateType("site1.dev0002", 0)
            == FleetDefinitions::AlertStateType::NORMAL);

    // the event comes once
    REQUIRE(alertRules.maintain(11s, 11000ms).empty());
    REQUIRE(alertRules.maintain(17s, 17000ms).empty());

    // the next sample of any sensor brings the device back
    const std::vector<AlertRules::AlertEvent> backEvents
        = alertRules.onSample("site1.dev0001.hum",
                              getSample(FleetDefinitions::SensorKindType::HUMIDITY, 40.0, 12345ms),
                              18s);
    REQUIRE(backEvents.size() == static_cast<size_t>(1));
    REQUIRE(backEvents.at(0).previousAlertStateType == FleetDefinitions::AlertStateType::OFFLINE);
    REQUIRE(backEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(backEvents.at(0).wallTime == 12345ms);
    REQUIRE(alertRules.getAlertStateType("site1.dev0001", 0)
            == FleetDefinitions::AlertStateType::NORMAL);

    // both go OFFLINE after another silence
    const std::vector<AlertRules::AlertEvent> laterEvents = alertRules.maintain(27s, 27000ms);
    REQUIRE(laterEvents.size() == static_cast<size_t>(1));
    REQUIRE(laterEvents.at(0).subject == "site1.dev0002");
    const std::vector<AlertRules::AlertEvent> lastEvents = alertRules.maintain(28s, 28000ms);
    REQUIRE(lastEvents.size() == static_cast<size_t>(1));
    REQUIRE(lastEvents.at(0).subject == "site1.dev0001");

    // devices outside the prefix are not tracked
    REQUIRE(alertRules.onSample("site2.dev0001.temp", getTemperature(20.0), 29s).empty());
    REQUIRE(alertRules.maintain(1000s, 1000000ms).empty());
}

TEST_CASE_METHOD(TestAlertRules,
                 "Samples of unknown kinds or outside every rule are counted and skipped",
                 "[AlertRules][testSkipped]")
{
    // temperature rules of site1
    std::string errorText;
    REQUIRE(
        alertRules
            .parse("threshold site1. temp above 35 45\nthreshold site1.dev0001. temp above 30 40\n",
                   errorText));

    // a sample of an unknown kind is counted and skipped
    FleetMessages::SampleValue unknownSample = getTemperature(50.0);
    unknownSample.sensorKindType = FleetDefinitions::SensorKindType::UNKNOWN;
    REQUIRE(alertRules.onSample("site1.dev0001.mystery", unknownSample, 1ms).empty());
    REQUIRE(alertRules.getSkippedCount() == static_cast<uint64_t>(1));

    // a topic outside every prefix is counted and skipped
    REQUIRE(alertRules.onSample("site2.dev0001.temp", getTemperature(50.0), 2ms).empty());
    REQUIRE(alertRules.getSkippedCount() == static_cast<uint64_t>(2));

    // a sensor that no rule watches is counted and skipped
    REQUIRE(alertRules
                .onSample("site1.dev0001.hum",
                          getSample(FleetDefinitions::SensorKindType::HUMIDITY, 99.0, 1ms),
                          3ms)
                .empty());
    REQUIRE(alertRules.getSkippedCount() == static_cast<uint64_t>(3));

    // a value that is not finite never changes a state and is counted and skipped
    REQUIRE(alertRules.onSample("site1.dev0001.temp", getTemperature(50.0), 3ms).size()
            == static_cast<size_t>(2));
    REQUIRE(alertRules
                .onSample("site1.dev0001.temp",
                          getTemperature(std::numeric_limits<double>::quiet_NaN()),
                          3ms)
                .empty());
    REQUIRE(alertRules
                .onSample("site1.dev0001.temp",
                          getTemperature(-std::numeric_limits<double>::infinity()),
                          3ms)
                .empty());
    REQUIRE(alertRules.getSkippedCount() == static_cast<uint64_t>(5));
    REQUIRE(alertRules.getAlertStateType("site1.dev0001.temp", 0)
            == FleetDefinitions::AlertStateType::ALARM);
    REQUIRE(alertRules.onSample("site1.dev0001.temp", getTemperature(20.0), 3ms).size()
            == static_cast<size_t>(2));

    // a sample that a rule takes is not counted and every matching prefix has its say in the order of the rules
    const std::vector<AlertRules::AlertEvent> alertEvents
        = alertRules.onSample("site1.dev0001.temp", getTemperature(36.0), 4ms);
    REQUIRE(alertEvents.size() == static_cast<size_t>(2));
    REQUIRE(alertEvents.at(0).ruleIndex == static_cast<size_t>(0));
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::WARNING);
    REQUIRE(alertEvents.at(1).ruleIndex == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(1).alertStateType == FleetDefinitions::AlertStateType::WARNING);
    REQUIRE(alertRules.getSkippedCount() == static_cast<uint64_t>(5));

    // a prefix longer than the topic never matches
    REQUIRE(alertRules.onSample("site1", getTemperature(50.0), 5ms).empty());
    REQUIRE(alertRules.getSkippedCount() == static_cast<uint64_t>(6));

    // a new parse forgets the states
    REQUIRE(alertRules.parse("threshold site1. temp above 35 45\n", errorText));
    REQUIRE(alertRules.getAlertStateType("site1.dev0001.temp", 0)
            == FleetDefinitions::AlertStateType::NORMAL);
}

TEST_CASE_METHOD(TestAlertRules,
                 "Rules are found by prefix, the other rules of a full table are not touched",
                 "[AlertRules][testPrefixIndex]")
{
    // the maximum count of rules with a prefix of their own each
    std::string rulesText;
    for (size_t index = 0; index < FleetSettings::MAXIMUM_ALERT_RULE_COUNT; ++index) {
        rulesText += "threshold site" + std::to_string(index) + ". temp above 35 45\n";
    }
    std::string errorText;
    REQUIRE(alertRules.parse(rulesText, errorText));

    // a flood of samples of one site changes the state of its rule only
    uint64_t eventCount = 0;
    for (size_t sampleIndex = 0; sampleIndex < 20000; ++sampleIndex) {
        const double value = sampleIndex % 2 == 0 ? 40.0 : 20.0;
        eventCount += alertRules.onSample("site7.dev0001.temp", getTemperature(value), 1ms).size();
    }
    REQUIRE(eventCount == static_cast<uint64_t>(20000));
    REQUIRE(alertRules.getAlertStateType("site7.dev0001.temp", 7)
            == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(alertRules.getAlertStateType("site7.dev0001.temp", 8)
            == FleetDefinitions::AlertStateType::NORMAL);

    // the rule of site100 takes the samples of site100 and no other rule does
    const std::vector<AlertRules::AlertEvent> alertEvents
        = alertRules.onSample("site100.dev0001.temp", getTemperature(40.0), 2ms);
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).ruleIndex == static_cast<size_t>(100));
}

TEST_CASE_METHOD(TestAlertRules,
                 "The text of an event names the subject, the rule, the states and the value",
                 "[AlertRules][testEventText]")
{
    // an event of a threshold
    AlertRules::AlertEvent alertEvent;
    alertEvent.subject = "site1.dev0001.temp";
    alertEvent.ruleIndex = 2;
    alertEvent.previousAlertStateType = FleetDefinitions::AlertStateType::NORMAL;
    alertEvent.alertStateType = FleetDefinitions::AlertStateType::WARNING;
    alertEvent.value = 36.5;
    alertEvent.wallTime = 1700000000000ms;
    REQUIRE(AlertRules::getAlertEventText(alertEvent)
            == "ALERT site1.dev0001.temp rule 2 NORMAL -> WARNING value 36.50 at 1700000000000");

    // an event of a silence
    alertEvent.subject = "site1.dev0002";
    alertEvent.ruleIndex = 0;
    alertEvent.previousAlertStateType = FleetDefinitions::AlertStateType::NORMAL;
    alertEvent.alertStateType = FleetDefinitions::AlertStateType::OFFLINE;
    alertEvent.value = 0.0;
    REQUIRE(AlertRules::getAlertEventText(alertEvent)
            == "ALERT site1.dev0002 rule 0 NORMAL -> OFFLINE value 0.00 at 1700000000000");
}
