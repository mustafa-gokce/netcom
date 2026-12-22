#include "../include/AlertRules.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <locale>
#include <sstream>

#include "../../../core/include/Utils.h"
#include "../include/FleetSettings.h"

namespace netcom::AlertRules {

namespace {

/*
 * Get the words of a line, separated by white space.
 */
[[nodiscard]] std::vector<std::string> getWords(const std::string &line)
{
    // read word after word
    std::vector<std::string> words;
    std::istringstream stream(line);
    std::string word;
    while (stream >> word) {
        words.push_back(word);
    }

    // expose the words
    return words;
}

/*
 * Read a finite decimal number from a whole word.
 */
[[nodiscard]] bool readNumber(const std::string &text, double &number)
{
    // the word must be one number and nothing else
    std::istringstream stream(text);
    stream.imbue(std::locale::classic());
    double readValue = 0.0;
    std::string rest;
    if (!(stream >> readValue) || (stream >> rest) || !std::isfinite(readValue)) {
        return false;
    }

    // number read successfully
    number = readValue;
    return true;
}

/*
 * Read a number of seconds from 1 up to one day as a duration.
 */
[[nodiscard]] bool readSeconds(const std::string &text, std::chrono::milliseconds &duration)
{
    // seconds must be a whole number within a day
    static constexpr uint32_t maximumSeconds = 86400;
    static constexpr int64_t millisecondsPerSecond = 1000;
    uint32_t seconds = 0;
    if (!Utils::parseUint32(text, seconds) || seconds < 1 || seconds > maximumSeconds) {
        return false;
    }

    // duration read successfully
    duration = std::chrono::milliseconds(static_cast<int64_t>(seconds) * millisecondsPerSecond);
    return true;
}

/*
 * Read the prefix of a rule, a word of topic characters up to the maximum topic size.
 */
[[nodiscard]] bool readPrefix(const std::string &text)
{
    // prefix must fit a topic and hold no control character
    const bool printable = std::all_of(text.cbegin(), text.cend(), [](const char character) {
        return static_cast<uint8_t>(character) > ' ' && static_cast<uint8_t>(character) < '\x7F';
    });
    return !text.empty() && text.size() <= FleetDefinitions::MAXIMUM_TOPIC_SIZE && printable;
}

/*
 * Read the rule of one line from its words and get false with the reason in the text.
 */
[[nodiscard]] bool readRule(const std::vector<std::string> &words,
                            const size_t lineNumber,
                            AlertRule &alertRule,
                            std::string &reason)
{
    // the first word names the kind
    static constexpr size_t thresholdWordCount = 6;
    static constexpr size_t rateWordCount = 5;
    static constexpr size_t silenceWordCount = 3;
    AlertRule readAlertRule;
    readAlertRule.lineNumber = lineNumber;
    const std::string &kind = words.at(0);
    if (kind == "threshold") {
        readAlertRule.alertRuleType = FleetDefinitions::AlertRuleType::THRESHOLD;
    } else if (kind == "rate") {
        readAlertRule.alertRuleType = FleetDefinitions::AlertRuleType::RATE_OF_CHANGE;
    } else if (kind == "silence") {
        readAlertRule.alertRuleType = FleetDefinitions::AlertRuleType::SILENCE;
    } else {
        reason = "unknown rule kind " + kind;
        return false;
    }

    // the words must fit the kind
    const size_t expectedWordCount
        = readAlertRule.alertRuleType == FleetDefinitions::AlertRuleType::THRESHOLD
              ? thresholdWordCount
              : (readAlertRule.alertRuleType == FleetDefinitions::AlertRuleType::RATE_OF_CHANGE
                     ? rateWordCount
                     : silenceWordCount);
    if (words.size() != expectedWordCount) {
        reason = kind + " takes " + std::to_string(expectedWordCount - 1) + " words, not "
                 + std::to_string(words.size() - 1);
        return false;
    }

    // the prefix follows the kind
    if (!readPrefix(words.at(1))) {
        reason = "the prefix " + words.at(1) + " is not a topic prefix";
        return false;
    }
    readAlertRule.prefix = words.at(1);

    // a silence rule has its seconds only
    if (readAlertRule.alertRuleType == FleetDefinitions::AlertRuleType::SILENCE) {
        if (!readSeconds(words.at(2), readAlertRule.window)) {
            reason = "the seconds " + words.at(2) + " are not a whole number from 1 to 86400";
            return false;
        }
        alertRule = readAlertRule;
        return true;
    }

    // the sensor follows the prefix of the other rules
    readAlertRule.sensorKindType = FleetDefinitions::getSensorKindTypeWithName(words.at(2));
    if (readAlertRule.sensorKindType == FleetDefinitions::SensorKindType::UNKNOWN) {
        reason = "the sensor " + words.at(2) + " is unknown";
        return false;
    }

    // a rate rule has its change and its seconds
    if (readAlertRule.alertRuleType == FleetDefinitions::AlertRuleType::RATE_OF_CHANGE) {
        if (!readNumber(words.at(3), readAlertRule.largestChange)
            || readAlertRule.largestChange <= 0.0) {
            reason = "the change " + words.at(3) + " is not a number above 0";
            return false;
        }
        if (!readSeconds(words.at(4), readAlertRule.window)) {
            reason = "the seconds " + words.at(4) + " are not a whole number from 1 to 86400";
            return false;
        }
        alertRule = readAlertRule;
        return true;
    }

    // a threshold rule has its direction and its two limits
    if (words.at(3) != "above" && words.at(3) != "below") {
        reason = "the direction " + words.at(3) + " is neither above nor below";
        return false;
    }
    readAlertRule.above = words.at(3) == "above";
    if (!readNumber(words.at(4), readAlertRule.warningLimit)
        || !readNumber(words.at(5), readAlertRule.alarmLimit)) {
        reason = "the limits " + words.at(4) + " and " + words.at(5) + " are not numbers";
        return false;
    }

    // the alarm limit lies beyond the warning limit in the direction of the rule
    const bool ordered = readAlertRule.above
                             ? readAlertRule.warningLimit < readAlertRule.alarmLimit
                             : readAlertRule.warningLimit > readAlertRule.alarmLimit;
    if (!ordered) {
        reason = "the alarm limit must lie beyond the warning limit";
        return false;
    }

    // rule read successfully
    alertRule = readAlertRule;
    return true;
}

/*
 * Get the width of the hysteresis band of a limit, one percent of it or of the other limit when it is zero.
 */
[[nodiscard]] double getBandWidth(const double limit, const double otherLimit)
{
    // one percent of the limit
    static constexpr double hysteresisFactor = 0.01;
    if (limit > 0.0 || limit < 0.0) {
        return std::fabs(limit) * hysteresisFactor;
    }

    // expose the band of a zero limit
    return std::fabs(otherLimit) * hysteresisFactor;
}

/*
 * Get the state of a threshold rule for a value, a state is left only when the value is back by the band.
 */
[[nodiscard]] FleetDefinitions::AlertStateType getThresholdAlertStateType(
    const AlertRule &alertRule,
    const FleetDefinitions::AlertStateType previousAlertStateType,
    const double value)
{
    // a rule below its limits is a rule above them with the sign turned
    const double direction = alertRule.above ? 1.0 : -1.0;
    const double directedValue = value * direction;
    const double directedWarningLimit = alertRule.warningLimit * direction;
    const double directedAlarmLimit = alertRule.alarmLimit * direction;
    const double warningBand = getBandWidth(alertRule.warningLimit, alertRule.alarmLimit);
    const double alarmBand = getBandWidth(alertRule.alarmLimit, alertRule.warningLimit);

    // alarm holds until the value is back inside the alarm limit by its band
    const bool inAlarm = directedValue >= directedAlarmLimit
                         || (previousAlertStateType == FleetDefinitions::AlertStateType::ALARM
                             && directedValue >= directedAlarmLimit - alarmBand);
    if (inAlarm) {
        return FleetDefinitions::AlertStateType::ALARM;
    }

    // warning holds until the value is back inside the warning limit by its band
    const bool warned = previousAlertStateType == FleetDefinitions::AlertStateType::WARNING
                        || previousAlertStateType == FleetDefinitions::AlertStateType::ALARM;
    if (directedValue >= directedWarningLimit
        || (warned && directedValue >= directedWarningLimit - warningBand)) {
        return FleetDefinitions::AlertStateType::WARNING;
    }

    // value is inside its limits
    return FleetDefinitions::AlertStateType::NORMAL;
}

} // namespace

std::string getAlertEventText(const AlertEvent &alertEvent)
{
    // one line with the subject, the rule, both states, the value and the time
    static constexpr int decimalCount = 2;
    return "ALERT " + alertEvent.subject + " rule " + std::to_string(alertEvent.ruleIndex) + " "
           + std::string(FleetDefinitions::fromAlertStateType(alertEvent.previousAlertStateType))
           + " -> " + std::string(FleetDefinitions::fromAlertStateType(alertEvent.alertStateType))
           + " value " + Utils::getDecimalText(alertEvent.value, decimalCount) + " at "
           + std::to_string(alertEvent.wallTime.count());
}

AlertRules::AlertRules()
    : alertRules()
    , alertStateTypes()
    , ruleIndexesOfPrefixes()
    , prefixLengths()
    , rateWindows()
    , silenceTrackers()
    , nextSweepTime(std::chrono::milliseconds::zero())
    , skippedCount(0)
{}

bool AlertRules::parse(const std::string &rulesText, std::string &errorText)
{
    // read the rules line by line, one wrong line refuses all of them
    std::vector<AlertRule> parsedAlertRules;
    std::istringstream lines(rulesText);
    std::string line;
    size_t lineNumber = 0;
    while (std::getline(lines, line)) {
        // a comment ends the line
        ++lineNumber;
        const size_t commentIndex = line.find('#');
        if (commentIndex != std::string::npos) {
            line.erase(commentIndex);
        }

        // an empty line holds no rule
        const std::vector<std::string> words = getWords(line);
        if (words.empty()) {
            continue;
        }

        // the count of the rules is bounded
        if (parsedAlertRules.size() >= FleetSettings::MAXIMUM_ALERT_RULE_COUNT) {
            errorText = "line " + std::to_string(lineNumber) + ": more than "
                        + std::to_string(FleetSettings::MAXIMUM_ALERT_RULE_COUNT) + " rules";
            return false;
        }

        // the line must be a rule
        AlertRule alertRule;
        std::string reason;
        if (!readRule(words, lineNumber, alertRule, reason)) {
            errorText = "line " + std::to_string(lineNumber) + ": " + reason;
            return false;
        }
        parsedAlertRules.push_back(alertRule);
    }

    // take the rules and forget every state of the old ones
    this->alertRules = parsedAlertRules;
    this->alertStateTypes.clear();
    this->rateWindows.clear();
    this->silenceTrackers.clear();
    this->ruleIndexesOfPrefixes.clear();
    this->prefixLengths.clear();
    for (size_t ruleIndex = 0; ruleIndex < this->alertRules.size(); ++ruleIndex) {
        // index the rule by its prefix
        const AlertRule &alertRule = this->alertRules.at(ruleIndex);
        this->ruleIndexesOfPrefixes[alertRule.prefix].push_back(ruleIndex);
        if (std::find(this->prefixLengths.cbegin(),
                      this->prefixLengths.cend(),
                      alertRule.prefix.size())
            == this->prefixLengths.cend()) {
            this->prefixLengths.push_back(alertRule.prefix.size());
        }

        // a silence rule tracks its devices
        if (alertRule.alertRuleType == FleetDefinitions::AlertRuleType::SILENCE) {
            this->silenceTrackers[ruleIndex].reset(
                new HeartbeatTracker::HeartbeatTracker(alertRule.window));
        }
    }
    std::sort(this->prefixLengths.begin(), this->prefixLengths.end());

    // rules parsed successfully
    errorText.clear();
    return true;
}

bool AlertRules::load(const std::string &path, std::string &errorText)
{
    // file must open
    std::ifstream stream(path, std::ios::in | std::ios::binary);
    if (!stream.is_open()) {
        errorText = "the rules file " + path + " can not be opened";
        return false;
    }

    // read every byte of the file
    const std::string rulesText((std::istreambuf_iterator<char>(stream)),
                                std::istreambuf_iterator<char>());
    if (stream.bad()) {
        errorText = "the rules file " + path + " can not be read";
        return false;
    }

    // parse the text
    return this->parse(rulesText, errorText);
}

std::vector<AlertEvent> AlertRules::onSample(const std::string &topic,
                                             const FleetMessages::SampleValue &sampleValue,
                                             const std::chrono::milliseconds currentTime)
{
    // a sample of an unknown sensor kind or with a value that is not finite is counted and skipped
    std::vector<AlertEvent> alertEvents;
    if (sampleValue.sensorKindType == FleetDefinitions::SensorKindType::UNKNOWN
        || !std::isfinite(sampleValue.value)) {
        ++this->skippedCount;
        return alertEvents;
    }

    // find the rules of every prefix of the topic, the index holds only the lengths of the prefixes
    std::vector<size_t> ruleIndexes;
    std::for_each(this->prefixLengths.cbegin(),
                  this->prefixLengths.cend(),
                  [this, &topic, &ruleIndexes](const size_t prefixLength) {
                      // prefix must fit the topic and belong to a rule
                      if (prefixLength > topic.size()) {
                          return;
                      }
                      const std::unordered_map<std::string, std::vector<size_t>>::const_iterator
                          &iterator
                          = this->ruleIndexesOfPrefixes.find(topic.substr(0, prefixLength));
                      if (iterator == this->ruleIndexesOfPrefixes.cend()) {
                          return;
                      }

                      // keep track of the rules
                      ruleIndexes.insert(ruleIndexes.end(),
                                         iterator->second.cbegin(),
                                         iterator->second.cend());
                  });
    std::sort(ruleIndexes.begin(), ruleIndexes.end());

    // check the sample against every rule that watches it
    bool taken = false;
    std::for_each(
        ruleIndexes.cbegin(),
        ruleIndexes.cend(),
        [this, &topic, &sampleValue, currentTime, &taken, &alertEvents](const size_t ruleIndex) {
            const AlertRule &alertRule = this->alertRules.at(ruleIndex);
            if (alertRule.alertRuleType == FleetDefinitions::AlertRuleType::SILENCE) {
                // a silence rule takes every sample of a device, whose name comes from the topic
                std::string siteName;
                std::string deviceName;
                FleetDefinitions::SensorKindType topicSensorKindType
                    = FleetDefinitions::SensorKindType::UNKNOWN;
                if (FleetDefinitions::readTopic(topic, siteName, deviceName, topicSensorKindType)) {
                    taken = true;
                    this->checkSilence(deviceName, sampleValue, currentTime, ruleIndex, alertEvents);
                }
                return;
            }

            // the other rules take the samples of their sensor
            if (alertRule.sensorKindType != sampleValue.sensorKindType) {
                return;
            }
            taken = true;
            if (alertRule.alertRuleType == FleetDefinitions::AlertRuleType::THRESHOLD) {
                this->checkThreshold(topic, sampleValue, ruleIndex, alertEvents);
            } else {
                this->checkRate(topic, sampleValue, currentTime, ruleIndex, alertEvents);
            }
        });

    // a sample that no rule took is counted
    if (!taken) {
        ++this->skippedCount;
    }

    // expose the state changes
    return alertEvents;
}

std::vector<AlertEvent> AlertRules::maintain(const std::chrono::milliseconds currentTime,
                                             const std::chrono::milliseconds wallTime)
{
    // every silence rule expires its silent devices
    std::vector<AlertEvent> alertEvents;
    std::for_each(
        this->silenceTrackers.cbegin(),
        this->silenceTrackers.cend(),
        [this, currentTime, wallTime, &alertEvents](
            const std::pair<const size_t, std::unique_ptr<HeartbeatTracker::HeartbeatTracker>>
                &silenceTracker) {
            // the devices that were silent for the limit go OFFLINE
            const std::vector<std::string> expiredDevices = silenceTracker.second->getExpiredPeers(
                currentTime);
            std::for_each(expiredDevices.cbegin(),
                          expiredDevices.cend(),
                          [this, &silenceTracker, wallTime, &alertEvents](
                              const std::string &expiredDevice) {
                              this->setAlertStateType(expiredDevice,
                                                      silenceTracker.first,
                                                      FleetDefinitions::AlertStateType::OFFLINE,
                                                      0.0,
                                                      wallTime,
                                                      alertEvents);
                          });
        });

    // the windows of the topics that fell silent are forgotten once per second
    if (currentTime < this->nextSweepTime) {
        return alertEvents;
    }
    static constexpr std::chrono::milliseconds sweepPeriod = std::chrono::milliseconds(1000);
    this->nextSweepTime = currentTime + sweepPeriod;
    std::for_each(
        this->rateWindows.begin(),
        this->rateWindows.end(),
        [this, currentTime](
            std::pair<const size_t, std::unordered_map<std::string, RateWindow>> &ruleWindows) {
            // a window whose newest value left the window holds nothing
            const std::chrono::milliseconds window = this->alertRules.at(ruleWindows.first).window;
            std::unordered_map<std::string, RateWindow>::iterator iterator = ruleWindows.second
                                                                                 .begin();
            while (iterator != ruleWindows.second.end()) {
                const RateWindow &rateWindow = iterator->second;
                if (rateWindow.maximums.empty()
                    || currentTime - rateWindow.maximums.back().first > window) {
                    iterator = ruleWindows.second.erase(iterator);
                } else {
                    ++iterator;
                }
            }
        });

    // expose the state changes
    return alertEvents;
}

FleetDefinitions::AlertStateType AlertRules::getAlertStateType(const std::string &subject,
                                                               const size_t ruleIndex) const
{
    // a subject that the rule has not seen, or has seen inside its limits, is NORMAL
    const std::map<std::pair<std::string, size_t>, FleetDefinitions::AlertStateType>::const_iterator
        &iterator
        = this->alertStateTypes.find(std::make_pair(subject, ruleIndex));
    if (iterator == this->alertStateTypes.cend()) {
        return FleetDefinitions::AlertStateType::NORMAL;
    }

    // expose the state
    return iterator->second;
}

const std::vector<AlertRule> &AlertRules::getAlertRules() const
{
    // expose the rules
    return this->alertRules;
}

uint64_t AlertRules::getSkippedCount() const
{
    // expose the number of samples that no rule took
    return this->skippedCount;
}

void AlertRules::checkThreshold(const std::string &topic,
                                const FleetMessages::SampleValue &sampleValue,
                                const size_t ruleIndex,
                                std::vector<AlertEvent> &alertEvents)
{
    // the state follows the value with the hysteresis of the rule
    const FleetDefinitions::AlertStateType alertStateType
        = getThresholdAlertStateType(this->alertRules.at(ruleIndex),
                                     this->getAlertStateType(topic, ruleIndex),
                                     sampleValue.value);
    this->setAlertStateType(topic,
                            ruleIndex,
                            alertStateType,
                            sampleValue.value,
                            sampleValue.sampleTime,
                            alertEvents);
}

void AlertRules::checkRate(const std::string &topic,
                           const FleetMessages::SampleValue &sampleValue,
                           const std::chrono::milliseconds currentTime,
                           const size_t ruleIndex,
                           std::vector<AlertEvent> &alertEvents)
{
    // add the value to the monotonic queues of the topic
    static constexpr double hysteresisFactor = 0.99;
    const AlertRule &alertRule = this->alertRules.at(ruleIndex);
    RateWindow &rateWindow = this->rateWindows[ruleIndex][topic];
    while (!rateWindow.maximums.empty() && rateWindow.maximums.back().second <= sampleValue.value) {
        rateWindow.maximums.pop_back();
    }
    rateWindow.maximums.emplace_back(currentTime, sampleValue.value);
    while (!rateWindow.minimums.empty() && rateWindow.minimums.back().second >= sampleValue.value) {
        rateWindow.minimums.pop_back();
    }
    rateWindow.minimums.emplace_back(currentTime, sampleValue.value);

    // values that left the window are dropped from the front
    while (currentTime - rateWindow.maximums.front().first > alertRule.window) {
        rateWindow.maximums.pop_front();
    }
    while (currentTime - rateWindow.minimums.front().first > alertRule.window) {
        rateWindow.minimums.pop_front();
    }

    // the change is the span of the window, an alarm ends when it is back by one percent
    const double change = rateWindow.maximums.front().second - rateWindow.minimums.front().second;
    const bool alarmed = this->getAlertStateType(topic, ruleIndex)
                         == FleetDefinitions::AlertStateType::ALARM;
    const bool inAlarm = change > alertRule.largestChange
                         || (alarmed && change >= alertRule.largestChange * hysteresisFactor);
    this->setAlertStateType(topic,
                            ruleIndex,
                            inAlarm ? FleetDefinitions::AlertStateType::ALARM
                                    : FleetDefinitions::AlertStateType::NORMAL,
                            change,
                            sampleValue.sampleTime,
                            alertEvents);
}

void AlertRules::checkSilence(const std::string &deviceName,
                              const FleetMessages::SampleValue &sampleValue,
                              const std::chrono::milliseconds currentTime,
                              const size_t ruleIndex,
                              std::vector<AlertEvent> &alertEvents)
{
    // tracker of the rule must exist
    const std::map<size_t, std::unique_ptr<HeartbeatTracker::HeartbeatTracker>>::const_iterator
        &iterator
        = this->silenceTrackers.find(ruleIndex);
    if (iterator == this->silenceTrackers.cend()) {
        return;
    }

    // the device was heard
    iterator->second->setSeen(deviceName, currentTime);

    // an OFFLINE device is back with its next sample
    if (this->getAlertStateType(deviceName, ruleIndex)
        != FleetDefinitions::AlertStateType::OFFLINE) {
        return;
    }
    this->setAlertStateType(deviceName,
                            ruleIndex,
                            FleetDefinitions::AlertStateType::NORMAL,
                            0.0,
                            sampleValue.sampleTime,
                            alertEvents);
}

void AlertRules::setAlertStateType(const std::string &subject,
                                   const size_t ruleIndex,
                                   const FleetDefinitions::AlertStateType alertStateType,
                                   const double value,
                                   const std::chrono::milliseconds wallTime,
                                   std::vector<AlertEvent> &alertEvents)
{
    // nothing changes with the same state
    const FleetDefinitions::AlertStateType previousAlertStateType
        = this->getAlertStateType(subject, ruleIndex);
    if (previousAlertStateType == alertStateType) {
        return;
    }

    // NORMAL is the state of an unknown subject, so only the other states are kept
    if (alertStateType == FleetDefinitions::AlertStateType::NORMAL) {
        this->alertStateTypes.erase(std::make_pair(subject, ruleIndex));
    } else {
        this->alertStateTypes[std::make_pair(subject, ruleIndex)] = alertStateType;
    }

    // keep track of the change
    AlertEvent alertEvent;
    alertEvent.subject = subject;
    alertEvent.ruleIndex = ruleIndex;
    alertEvent.previousAlertStateType = previousAlertStateType;
    alertEvent.alertStateType = alertStateType;
    alertEvent.value = value;
    alertEvent.wallTime = wallTime;
    alertEvents.push_back(alertEvent);
}

} // namespace netcom::AlertRules
