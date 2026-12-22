#include "../include/Dashboard.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include "../../../core/include/Utils.h"
#include "../../common/include/TerminalSequence.h"
#include "../../common/include/TextTable.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetSettings.h"

namespace netcom::Dashboard {

namespace {

/*
 * Get a text that a terminal shows as it is: every byte outside printable ASCII becomes a question mark.
 */
[[nodiscard]] std::string getPrintableText(const std::string_view text)
{
    // replace the control bytes and the bytes above ASCII
    static constexpr char firstPrintable = ' ';
    static constexpr char lastPrintable = '~';
    static constexpr char unprintableCharacter = '?';
    std::string printableText(text);
    std::replace_if(
        printableText.begin(),
        printableText.end(),
        [](const char character) { return character < firstPrintable || character > lastPrintable; },
        unprintableCharacter);
    return printableText;
}

/*
 * Get the time of day of a wall time in UTC as HH:MM:SS.
 */
[[nodiscard]] std::string getTimeOfDayText(const std::chrono::milliseconds wallTime)
{
    // split the seconds of the day, a time before 1970 counts back from midnight
    static constexpr int64_t secondsPerDay = 86400;
    static constexpr int64_t secondsPerHour = 3600;
    static constexpr int64_t secondsPerMinute = 60;
    const int64_t seconds = std::chrono::duration_cast<std::chrono::seconds>(wallTime).count();
    const int64_t secondOfDay = ((seconds % secondsPerDay) + secondsPerDay) % secondsPerDay;
    const int64_t hours = secondOfDay / secondsPerHour;
    const int64_t minutes = (secondOfDay % secondsPerHour) / secondsPerMinute;
    const int64_t secondOfMinute = secondOfDay % secondsPerMinute;

    // write two digits per field
    static constexpr int64_t singleDigitLimit = 10;
    const auto getTwoDigits = [](const int64_t value) {
        return (value < singleDigitLimit ? "0" : "") + std::to_string(value);
    };
    return getTwoDigits(hours) + ":" + getTwoDigits(minutes) + ":" + getTwoDigits(secondOfMinute);
}

/*
 * Get the decimals of a value of a sensor kind, from the factor of its integer encoding.
 */
[[nodiscard]] int getDecimalCount(const FleetDefinitions::SensorKindType sensorKindType)
{
    // a factor of 100 gives two decimals, a float encoding none, at most six
    static constexpr double decimalBase = 10.0;
    static constexpr int maximumDecimalCount = 6;
    const double scale = FleetDefinitions::getSensorProperties(sensorKindType).scale;
    if (!(scale > 1.0)) {
        return 0;
    }
    const int decimalCount = static_cast<int>(std::lround(std::log(scale) / std::log(decimalBase)));
    return std::clamp(decimalCount, 0, maximumDecimalCount);
}

/*
 * Get the letters of the quality flags of a sample, a dash for a good sample.
 */
[[nodiscard]] std::string getQualityText(const uint8_t qualityFlags)
{
    // one letter per flag in the order of the bits
    static constexpr std::pair<FleetDefinitions::QualityFlagType, char> qualityLetters[]
        = {{FleetDefinitions::QualityFlagType::ESTIMATED, 'E'},
           {FleetDefinitions::QualityFlagType::OUT_OF_RANGE, 'R'},
           {FleetDefinitions::QualityFlagType::STALE, 'S'},
           {FleetDefinitions::QualityFlagType::SENSOR_FAULT, 'F'},
           {FleetDefinitions::QualityFlagType::CLOCK_UNSYNCED, 'C'}};
    std::string qualityText;
    std::for_each(std::cbegin(qualityLetters),
                  std::cend(qualityLetters),
                  [qualityFlags, &qualityText](
                      const std::pair<FleetDefinitions::QualityFlagType, char> &qualityLetter) {
                      // flag must be set
                      if ((qualityFlags & FleetDefinitions::fromQualityFlagType(qualityLetter.first))
                          == 0) {
                          return;
                      }
                      qualityText.push_back(qualityLetter.second);
                  });

    // expose the letters
    return qualityText.empty() ? std::string("-") : qualityText;
}

/*
 * Get the age of a sample at a wall time in seconds with one decimal, a dash for a sample without a time.
 */
[[nodiscard]] std::string getAgeText(const std::chrono::milliseconds sampleTime,
                                     const std::chrono::milliseconds wallTime)
{
    // sample must carry its time
    if (sampleTime <= std::chrono::milliseconds::zero()) {
        return "-";
    }

    // a sample of a device clock ahead of this one is no older than now
    static constexpr double millisecondsPerSecond = 1000.0;
    const std::chrono::milliseconds age = std::max(wallTime - sampleTime,
                                                   std::chrono::milliseconds::zero());
    return Utils::getDecimalText(static_cast<double>(age.count()) / millisecondsPerSecond, 1) + "s";
}

} // namespace

std::string getSparklineText(const std::deque<double> &values, const size_t length)
{
    // the sparkline shows the newest values that fit its length
    const size_t valueCount = std::min(values.size(), length);
    const std::deque<double>::const_iterator firstValue = values.cend()
                                                          - static_cast<std::ptrdiff_t>(valueCount);

    // find the lowest and the highest finite value
    double lowestValue = 0.0;
    double highestValue = 0.0;
    bool finiteFound = false;
    std::for_each(firstValue,
                  values.cend(),
                  [&lowestValue, &highestValue, &finiteFound](const double value) {
                      // value must be a finite number
                      if (!std::isfinite(value)) {
                          return;
                      }
                      lowestValue = finiteFound ? std::min(lowestValue, value) : value;
                      highestValue = finiteFound ? std::max(highestValue, value) : value;
                      finiteFound = true;
                  });

    /*
     * Map every value to its share of the range between the lowest and the highest value.
     * The characters are ASCII from the lowest level to the highest, so every console shows them.
     * The halves keep the range finite for values near the largest double, a flat range shows the first character.
     */
    static constexpr std::string_view sparklineCharacters = "_.:-=+*#%@";
    static constexpr char notANumberCharacter = '?';
    const double halfRange = highestValue / 2.0 - lowestValue / 2.0;
    const size_t highestIndex = sparklineCharacters.size() - 1;
    std::string sparklineText;
    std::transform(firstValue,
                   values.cend(),
                   std::back_inserter(sparklineText),
                   [lowestValue, halfRange, highestIndex](const double value) {
                       // a value that is no finite number has no place in the range
                       if (!std::isfinite(value)) {
                           return notANumberCharacter;
                       }

                       // a flat range has one level
                       if (!(halfRange > 0.0)) {
                           return sparklineCharacters.front();
                       }

                       // round the share to the nearest character
                       const double share = std::clamp((value / 2.0 - lowestValue / 2.0) / halfRange,
                                                       0.0,
                                                       1.0);
                       const size_t index = static_cast<size_t>(
                           std::lround(share * static_cast<double>(highestIndex)));
                       return sparklineCharacters.at(std::min(index, highestIndex));
                   });

    // expose the sparkline
    return sparklineText;
}

Dashboard::Dashboard(const std::string_view prefix, const size_t maximumRowCount)
    : prefix(prefix)
    , maximumRowCount(maximumRowCount)
    , dashboardRows()
    , overflowTopics()
    , statusText()
    , deviceCount(0)
    , deviceCountKnown(false)
    , skippedCount(0)
    , gapCount(0)
{}

void Dashboard::onSample(const std::string &topic, const FleetMessages::SampleValue &sampleValue)
{
    // sample must belong to the prefix and to a known sensor kind
    if (topic.compare(0, this->prefix.size(), this->prefix) != 0
        || FleetDefinitions::getSensorProperties(sampleValue.sensorKindType).name.empty()) {
        ++this->skippedCount;
        return;
    }

    // a new topic beyond the maximum row count is counted once and not shown
    std::map<std::string, DashboardRow>::iterator iterator = this->dashboardRows.find(topic);
    if (iterator == this->dashboardRows.end()) {
        if (this->dashboardRows.size() >= this->maximumRowCount) {
            if (this->overflowTopics.size() < this->maximumRowCount) {
                [[maybe_unused]] const bool inserted = this->overflowTopics.insert(topic).second;
            }
            return;
        }
        iterator = this->dashboardRows.emplace(topic, DashboardRow()).first;
        iterator->second.topic = topic;
    }

    // the sample becomes the newest value and joins the bounded history
    DashboardRow &dashboardRow = iterator->second;
    dashboardRow.sampleValue = sampleValue;
    dashboardRow.history.push_back(sampleValue.value);
    if (dashboardRow.history.size() > FleetSettings::SPARKLINE_LENGTH) {
        dashboardRow.history.pop_front();
    }
    ++dashboardRow.updateCount;
}

void Dashboard::onGap(const std::string &topic, const uint64_t missingCount)
{
    // count the missed samples for the status line and for the row of the topic
    this->gapCount += missingCount;
    const std::map<std::string, DashboardRow>::iterator &iterator = this->dashboardRows.find(topic);
    if (iterator != this->dashboardRows.end()) {
        iterator->second.gapCount += missingCount;
    }
}

void Dashboard::onSkipped()
{
    // count the message
    ++this->skippedCount;
}

void Dashboard::setStatusText(const std::string_view statusText)
{
    // keep the text for the next frame
    this->statusText = statusText;
}

void Dashboard::setDeviceCount(const size_t deviceCount)
{
    // keep the count for the next frame
    this->deviceCount = deviceCount;
    this->deviceCountKnown = true;
}

std::string Dashboard::getFrameText(const size_t rowCount,
                                    const size_t columnCount,
                                    const size_t firstRow,
                                    const std::chrono::milliseconds wallTime) const
{
    // a terminal without a line or a column shows nothing
    if (rowCount == 0 || columnCount == 0) {
        return std::string();
    }

    /*
     * The status line is the last line, the title the first one when two lines fit.
     * The table takes the lines between them: its header, its dashes and the rows from the first row.
     */
    std::vector<std::string> lines;
    if (rowCount >= 2) {
        lines.push_back(this->getTitleLine(wallTime));
    }
    static constexpr size_t frameLineCount = 2;
    static constexpr size_t headerLineCount = 2;
    const size_t tableLineCount = rowCount > frameLineCount ? rowCount - frameLineCount : 0;
    if (tableLineCount > 0) {
        // the visible rows start at the first row, which stops where the last row fills the table
        const size_t visibleRowCount = tableLineCount > headerLineCount
                                           ? tableLineCount - headerLineCount
                                           : 0;
        const size_t lastFirstRow = this->dashboardRows.size() > visibleRowCount
                                        ? this->dashboardRows.size() - visibleRowCount
                                        : 0;
        const size_t shownFirstRow = std::min(firstRow, lastFirstRow);
        const size_t shownRowCount = std::min(visibleRowCount,
                                              this->dashboardRows.size() - shownFirstRow);

        // lay out the visible rows only, a large table costs no more than a screen
        TextTable::TextTable textTable;
        [[maybe_unused]] const bool columnsAdded
            = textTable.addColumn("TOPIC", TextTable::AlignmentType::LEFT)
              && textTable.addColumn("VALUE", TextTable::AlignmentType::RIGHT)
              && textTable.addColumn("UNIT", TextTable::AlignmentType::LEFT)
              && textTable.addColumn("Q", TextTable::AlignmentType::LEFT)
              && textTable.addColumn("AGE", TextTable::AlignmentType::RIGHT)
              && textTable.addColumn("UPDATES", TextTable::AlignmentType::RIGHT)
              && textTable.addColumn("GAPS", TextTable::AlignmentType::RIGHT)
              && textTable.addColumn("TREND", TextTable::AlignmentType::LEFT);
        const std::map<std::string, DashboardRow>::const_iterator firstShown
            = std::next(this->dashboardRows.cbegin(), static_cast<std::ptrdiff_t>(shownFirstRow));
        std::for_each(firstShown,
                      std::next(firstShown, static_cast<std::ptrdiff_t>(shownRowCount)),
                      [&textTable, wallTime](const std::pair<const std::string, DashboardRow> &row) {
                          [[maybe_unused]] const bool rowAdded = textTable.addRow(
                              getRowCells(row.second, wallTime));
                      });
        const std::vector<std::string> tableLines = textTable.getLines();
        std::copy_n(tableLines.cbegin(),
                    std::min(tableLines.size(), tableLineCount),
                    std::back_inserter(lines));
    }

    // a short frame is padded, so the status line stays at the bottom and old lines are erased
    while (lines.size() + 1 < rowCount) {
        lines.push_back(std::string());
    }
    lines.push_back(this->getStatusLine());

    // cursor home, then each line cut to the width with its erase to the end of the line
    std::string frameText = TerminalSequence::getMoveCursorText(1, 1);
    for (size_t index = 0; index < lines.size(); ++index) {
        frameText += lines.at(index).substr(0, columnCount);
        frameText += TerminalSequence::getEraseLineText();

        // the lines are separated by a carriage return and a line feed, the last one has none
        if (index + 1 < lines.size()) {
            frameText += "\r\n";
        }
    }

    // expose the frame
    return frameText;
}

std::vector<DashboardRow> Dashboard::getDashboardRows() const
{
    // copy the rows in the order of their topics
    std::vector<DashboardRow> rows;
    rows.reserve(this->dashboardRows.size());
    std::transform(this->dashboardRows.cbegin(),
                   this->dashboardRows.cend(),
                   std::back_inserter(rows),
                   [](const std::pair<const std::string, DashboardRow> &row) { return row.second; });
    return rows;
}

size_t Dashboard::getRowCount() const
{
    // expose the number of rows
    return this->dashboardRows.size();
}

uint64_t Dashboard::getOverflowCount() const
{
    // expose the number of topics without a row
    return this->overflowTopics.size();
}

uint64_t Dashboard::getSkippedCount() const
{
    // expose the number of skipped messages
    return this->skippedCount;
}

std::vector<std::string> Dashboard::getRowCells(const DashboardRow &dashboardRow,
                                                const std::chrono::milliseconds wallTime)
{
    // one cell per column, the value with the decimals of its sensor kind
    const FleetMessages::SampleValue &sampleValue = dashboardRow.sampleValue;
    return {getPrintableText(dashboardRow.topic),
            Utils::getDecimalText(sampleValue.value, getDecimalCount(sampleValue.sensorKindType)),
            std::string(FleetDefinitions::getSensorProperties(sampleValue.sensorKindType).unit),
            getQualityText(sampleValue.qualityFlags),
            getAgeText(sampleValue.sampleTime, wallTime),
            std::to_string(dashboardRow.updateCount),
            std::to_string(dashboardRow.gapCount),
            getSparklineText(dashboardRow.history, FleetSettings::SPARKLINE_LENGTH)};
}

std::string Dashboard::getTitleLine(const std::chrono::milliseconds wallTime) const
{
    // the prefix, the time, the devices of the registry and the rows
    const std::string shownPrefix = this->prefix.empty() ? std::string("every topic")
                                                         : getPrintableText(this->prefix);
    const std::string deviceText = this->deviceCountKnown ? std::to_string(this->deviceCount)
                                                          : std::string("-");
    return "Fleet dashboard " + shownPrefix + " | " + getTimeOfDayText(wallTime) + " UTC | devices "
           + deviceText + " | rows " + std::to_string(this->dashboardRows.size());
}

std::string Dashboard::getStatusLine() const
{
    // the status text and the counters, a full overflow count shows that it stopped counting
    const std::string overflowText = std::to_string(this->overflowTopics.size())
                                     + (this->overflowTopics.size() >= this->maximumRowCount
                                                && this->maximumRowCount > 0
                                            ? "+"
                                            : "");
    const std::string countersText = "gaps " + std::to_string(this->gapCount) + " | skipped "
                                     + std::to_string(this->skippedCount) + " | overflow "
                                     + overflowText;
    return this->statusText.empty() ? countersText
                                    : getPrintableText(this->statusText) + " | " + countersText;
}

} // namespace netcom::Dashboard
