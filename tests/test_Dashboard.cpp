#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/common/include/TerminalSequence.h"
#include "../apps/fleet/include/Dashboard.h"
#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetSettings.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestDashboard
{
public:
    /*
     * Dashboard test fixture, the model is pure.
     */
    TestDashboard()
        : dashboard("site1.", 4)
    {}
    ~TestDashboard() = default;

    /*
     * Get a sample of a sensor kind with a value, taken a second before the wall time of the frames.
     */
    [[nodiscard]] static FleetMessages::SampleValue getSample(
        const FleetDefinitions::SensorKindType sensorKindType, const double value)
    {
        // fill the sample
        FleetMessages::SampleValue sampleValue;
        sampleValue.sensorKindType = sensorKindType;
        sampleValue.sampleTime = WallTime - 1000ms;
        sampleValue.value = value;
        return sampleValue;
    }

    /*
     * Get the visible text of every line of a frame, without the cursor home and the erase sequences.
     */
    [[nodiscard]] static std::vector<std::string> getFrameLines(const std::string &frameText)
    {
        // the frame starts at the top left corner
        const std::string homeText = TerminalSequence::getMoveCursorText(1, 1);
        REQUIRE(frameText.compare(0, homeText.size(), homeText) == 0);

        // split the rest at the line separators and drop the erase sequence at the end of every line
        static constexpr std::string_view lineSeparator = "\r\n";
        const std::string eraseText = TerminalSequence::getEraseLineText();
        std::vector<std::string> lines;
        size_t lineStart = homeText.size();
        while (lineStart <= frameText.size()) {
            const size_t lineEnd = std::min(frameText.find(lineSeparator, lineStart),
                                            frameText.size());
            std::string line = frameText.substr(lineStart, lineEnd - lineStart);
            REQUIRE(line.size() >= eraseText.size());
            REQUIRE(line.compare(line.size() - eraseText.size(), eraseText.size(), eraseText) == 0);
            line.resize(line.size() - eraseText.size());
            lines.push_back(line);
            lineStart = lineEnd + lineSeparator.size();
        }
        return lines;
    }

    // delete copy and move operators
    TestDashboard(const TestDashboard &other) = delete;
    TestDashboard &operator=(const TestDashboard &other) = delete;
    TestDashboard(TestDashboard &&other) noexcept = delete;
    TestDashboard &operator=(TestDashboard &&other) noexcept = delete;

protected:
    static constexpr std::chrono::milliseconds WallTime
        = 1700000000000ms; // wall time of the frames, 22:13:20 UTC

protected:
    Dashboard::Dashboard dashboard; // model under test
};

TEST_CASE_METHOD(TestDashboard,
                 "A sample becomes the newest value of its row and joins its history",
                 "[Dashboard][testRows]")
{
    // the first sample makes the row
    dashboard.onSample("site1.dev0002.temp",
                       getSample(FleetDefinitions::SensorKindType::TEMPERATURE, 21.5));
    REQUIRE(dashboard.getRowCount() == static_cast<size_t>(1));
    std::vector<Dashboard::DashboardRow> dashboardRows = dashboard.getDashboardRows();
    REQUIRE(dashboardRows.at(0).topic == "site1.dev0002.temp");
    REQUIRE(dashboardRows.at(0).sampleValue.value == Catch::Approx(21.5));
    REQUIRE(dashboardRows.at(0).history.size() == static_cast<size_t>(1));
    REQUIRE(dashboardRows.at(0).updateCount == static_cast<uint64_t>(1));

    // the next sample replaces the value and joins the history behind the first one
    dashboard.onSample("site1.dev0002.temp",
                       getSample(FleetDefinitions::SensorKindType::TEMPERATURE, 22.0));
    dashboardRows = dashboard.getDashboardRows();
    REQUIRE(dashboardRows.at(0).sampleValue.value == Catch::Approx(22.0));
    REQUIRE(dashboardRows.at(0).history.size() == static_cast<size_t>(2));
    REQUIRE(dashboardRows.at(0).history.at(0) == Catch::Approx(21.5));
    REQUIRE(dashboardRows.at(0).history.at(1) == Catch::Approx(22.0));
    REQUIRE(dashboardRows.at(0).updateCount == static_cast<uint64_t>(2));

    // rows follow the order of their topics
    dashboard.onSample("site1.dev0001.hum",
                       getSample(FleetDefinitions::SensorKindType::HUMIDITY, 40.0));
    dashboardRows = dashboard.getDashboardRows();
    REQUIRE(dashboardRows.size() == static_cast<size_t>(2));
    REQUIRE(dashboardRows.at(0).topic == "site1.dev0001.hum");
    REQUIRE(dashboardRows.at(1).topic == "site1.dev0002.temp");

    // the history keeps the newest values of the sparkline length
    static constexpr size_t extraCount = 5;
    for (size_t index = 0; index < FleetSettings::SPARKLINE_LENGTH + extraCount; ++index) {
        dashboard.onSample("site1.dev0001.hum",
                           getSample(FleetDefinitions::SensorKindType::HUMIDITY,
                                     static_cast<double>(index)));
    }
    dashboardRows = dashboard.getDashboardRows();
    REQUIRE(dashboardRows.at(0).history.size() == FleetSettings::SPARKLINE_LENGTH);
    REQUIRE(dashboardRows.at(0).history.front() == Catch::Approx(static_cast<double>(extraCount)));
    REQUIRE(dashboardRows.at(0).history.back()
            == Catch::Approx(static_cast<double>(FleetSettings::SPARKLINE_LENGTH + extraCount - 1)));
    REQUIRE(dashboardRows.at(0).updateCount
            == static_cast<uint64_t>(FleetSettings::SPARKLINE_LENGTH + extraCount + 1));
}

TEST_CASE_METHOD(TestDashboard,
                 "The sparkline maps the lowest value to the first character, the highest last",
                 "[Dashboard][testSparkline]")
{
    // lowest, middle and highest value, the middle rounds to the sixth of the ten characters
    REQUIRE(Dashboard::getSparklineText({1.0, 2.0, 3.0}, FleetSettings::SPARKLINE_LENGTH) == "_+@");
    REQUIRE(Dashboard::getSparklineText({3.0, 1.0}, FleetSettings::SPARKLINE_LENGTH) == "@_");

    // a flat line has one level and nothing has no characters
    REQUIRE(Dashboard::getSparklineText({5.0, 5.0, 5.0}, FleetSettings::SPARKLINE_LENGTH) == "___");
    REQUIRE(Dashboard::getSparklineText({}, FleetSettings::SPARKLINE_LENGTH).empty());
    REQUIRE(Dashboard::getSparklineText({1.0, 2.0}, 0).empty());

    // the length keeps the newest values, the range is that of the shown values
    std::deque<double> values;
    static constexpr size_t valueCount = 30;
    for (size_t index = 0; index < valueCount; ++index) {
        values.push_back(static_cast<double>(index));
    }
    const std::string sparklineText = Dashboard::getSparklineText(values,
                                                                  FleetSettings::SPARKLINE_LENGTH);
    REQUIRE(sparklineText.size() == FleetSettings::SPARKLINE_LENGTH);
    REQUIRE(sparklineText.front() == '_');
    REQUIRE(sparklineText.back() == '@');

    // a value that is no finite number gets its own character and leaves the range alone
    const double notANumber = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    REQUIRE(Dashboard::getSparklineText({1.0, notANumber, 3.0, infinity},
                                        FleetSettings::SPARKLINE_LENGTH)
            == "_?@?");
    REQUIRE(Dashboard::getSparklineText({notANumber}, FleetSettings::SPARKLINE_LENGTH) == "?");

    // the largest values do not overflow the range
    const double largest = std::numeric_limits<double>::max();
    REQUIRE(Dashboard::getSparklineText({-largest, 0.0, largest}, FleetSettings::SPARKLINE_LENGTH)
            == "_+@");

    // every character is printable ASCII
    const std::string rampText
        = Dashboard::getSparklineText({0.0, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0},
                                      FleetSettings::SPARKLINE_LENGTH);
    REQUIRE(rampText == "_.:-=+*#%@");
}

TEST_CASE_METHOD(TestDashboard,
                 "The frame holds the title, the rows and the status line within the terminal",
                 "[Dashboard][testFrame]")
{
    // two rows of different sensor kinds and a status text
    dashboard.onSample("site1.dev0001.temp",
                       getSample(FleetDefinitions::SensorKindType::TEMPERATURE, 21.5));
    dashboard.onSample("site1.dev0002.volt",
                       getSample(FleetDefinitions::SensorKindType::VOLTAGE, 3.3));
    dashboard.setDeviceCount(12);
    dashboard.setStatusText("values live");

    // the frame fills the terminal: the title, the header, the dashes, the rows, padding and the status line
    static constexpr size_t rowCount = 10;
    static constexpr size_t columnCount = 120;
    const std::vector<std::string> lines = getFrameLines(
        dashboard.getFrameText(rowCount, columnCount, 0, WallTime));
    REQUIRE(lines.size() == rowCount);
    REQUIRE(lines.at(0) == "Fleet dashboard site1. | 22:13:20 UTC | devices 12 | rows 2");
    REQUIRE(lines.at(1).find("TOPIC") == static_cast<size_t>(0));
    REQUIRE_FALSE(lines.at(1).find("VALUE") == std::string::npos);
    REQUIRE_FALSE(lines.at(1).find("TREND") == std::string::npos);
    REQUIRE(lines.at(2).find("---") == static_cast<size_t>(0));
    REQUIRE(lines.at(3).find("site1.dev0001.temp") == static_cast<size_t>(0));
    REQUIRE_FALSE(lines.at(3).find("21.50") == std::string::npos);
    REQUIRE_FALSE(lines.at(3).find("degC") == std::string::npos);
    REQUIRE_FALSE(lines.at(3).find("1.0s") == std::string::npos);
    REQUIRE(lines.at(4).find("site1.dev0002.volt") == static_cast<size_t>(0));
    REQUIRE_FALSE(lines.at(4).find("3.300") == std::string::npos);
    REQUIRE(lines.at(5).empty());
    REQUIRE(lines.at(rowCount - 1) == "values live | gaps 0 | skipped 0 | overflow 0");

    // every line is cut to the width of the terminal
    static constexpr size_t narrowColumnCount = 16;
    const std::vector<std::string> narrowLines = getFrameLines(
        dashboard.getFrameText(rowCount, narrowColumnCount, 0, WallTime));
    REQUIRE(narrowLines.size() == rowCount);
    REQUIRE(std::all_of(narrowLines.cbegin(), narrowLines.cend(), [](const std::string &line) {
        return line.size() <= narrowColumnCount;
    }));
    REQUIRE(narrowLines.at(0) == "Fleet dashboard ");

    // rows that fit the terminal are all shown, whatever the first row says
    const std::vector<std::string> fittingLines = getFrameLines(
        dashboard.getFrameText(rowCount, columnCount, 1, WallTime));
    REQUIRE(fittingLines.at(3).find("site1.dev0001.temp") == static_cast<size_t>(0));
    REQUIRE(fittingLines.at(4).find("site1.dev0002.volt") == static_cast<size_t>(0));

    // a terminal of one row shows the first row, beyond the last row it keeps the last one in view
    static constexpr size_t smallRowCount = 5;
    const std::vector<std::string> firstLines = getFrameLines(
        dashboard.getFrameText(smallRowCount, columnCount, 0, WallTime));
    REQUIRE(firstLines.size() == smallRowCount);
    REQUIRE(firstLines.at(3).find("site1.dev0001.temp") == static_cast<size_t>(0));
    const std::vector<std::string> scrolledLines = getFrameLines(
        dashboard.getFrameText(smallRowCount, columnCount, 1, WallTime));
    REQUIRE(scrolledLines.at(3).find("site1.dev0002.volt") == static_cast<size_t>(0));
    const std::vector<std::string> beyondLines = getFrameLines(
        dashboard.getFrameText(smallRowCount, columnCount, 7, WallTime));
    REQUIRE(beyondLines.at(3).find("site1.dev0002.volt") == static_cast<size_t>(0));
    REQUIRE(beyondLines.at(smallRowCount - 1) == "values live | gaps 0 | skipped 0 | overflow 0");

    // a dashboard without a registry shows no device count, bytes a terminal would act on are replaced
    Dashboard::Dashboard otherDashboard("", 4);
    otherDashboard.setStatusText("bell\a");
    const std::vector<std::string> otherLines = getFrameLines(
        otherDashboard.getFrameText(rowCount, columnCount, 0, WallTime));
    REQUIRE(otherLines.at(0) == "Fleet dashboard every topic | 22:13:20 UTC | devices - | rows 0");
    REQUIRE(otherLines.at(rowCount - 1) == "bell? | gaps 0 | skipped 0 | overflow 0");
}

TEST_CASE_METHOD(TestDashboard,
                 "A topic beyond the maximum row count is counted and not shown",
                 "[Dashboard][testOverflow]")
{
    // four topics fill the rows
    static constexpr size_t maximumRowCount = 4;
    for (size_t deviceNumber = 1; deviceNumber <= maximumRowCount; ++deviceNumber) {
        dashboard.onSample(FleetDefinitions::getTopic(FleetDefinitions::getDeviceName(1,
                                                                                      deviceNumber),
                                                      FleetDefinitions::SensorKindType::TEMPERATURE),
                           getSample(FleetDefinitions::SensorKindType::TEMPERATURE, 20.0));
    }
    REQUIRE(dashboard.getRowCount() == maximumRowCount);
    REQUIRE(dashboard.getOverflowCount() == static_cast<uint64_t>(0));

    // a fifth topic is counted once however often it comes, a known topic still updates
    dashboard.onSample("site1.dev0005.temp",
                       getSample(FleetDefinitions::SensorKindType::TEMPERATURE, 20.0));
    dashboard.onSample("site1.dev0005.temp",
                       getSample(FleetDefinitions::SensorKindType::TEMPERATURE, 21.0));
    dashboard.onSample("site1.dev0001.temp",
                       getSample(FleetDefinitions::SensorKindType::TEMPERATURE, 25.0));
    REQUIRE(dashboard.getRowCount() == maximumRowCount);
    REQUIRE(dashboard.getOverflowCount() == static_cast<uint64_t>(1));
    REQUIRE(dashboard.getDashboardRows().at(0).sampleValue.value == Catch::Approx(25.0));
    const std::vector<std::string> lines = getFrameLines(
        dashboard.getFrameText(10, 120, 0, WallTime));
    REQUIRE(std::none_of(lines.cbegin(), lines.cend(), [](const std::string &line) {
        return line.find("site1.dev0005") != std::string::npos;
    }));
    REQUIRE(lines.back() == "gaps 0 | skipped 0 | overflow 1");

    // the count stops at the maximum row count, which the status line shows
    static constexpr size_t lastDeviceNumber = 12;
    for (size_t deviceNumber = 6; deviceNumber <= lastDeviceNumber; ++deviceNumber) {
        dashboard.onSample(FleetDefinitions::getTopic(FleetDefinitions::getDeviceName(1,
                                                                                      deviceNumber),
                                                      FleetDefinitions::SensorKindType::TEMPERATURE),
                           getSample(FleetDefinitions::SensorKindType::TEMPERATURE, 20.0));
    }
    REQUIRE(dashboard.getOverflowCount() == static_cast<uint64_t>(maximumRowCount));
    const std::vector<std::string> fullLines = getFrameLines(
        dashboard.getFrameText(10, 120, 0, WallTime));
    REQUIRE(fullLines.back() == "gaps 0 | skipped 0 | overflow 4+");
}

TEST_CASE_METHOD(TestDashboard,
                 "Gaps and skipped messages are counted per row and in the status line",
                 "[Dashboard][testGapsAndSkipped]")
{
    // a gap of a shown topic counts in its row and in the status line, another one in the status line only
    dashboard.onSample("site1.dev0001.temp",
                       getSample(FleetDefinitions::SensorKindType::TEMPERATURE, 21.5));
    dashboard.onGap("site1.dev0001.temp", 3);
    dashboard.onGap("site1.dev0009.temp", 2);
    REQUIRE(dashboard.getDashboardRows().at(0).gapCount == static_cast<uint64_t>(3));

    // a message the dashboard can not show, a topic of another prefix and an unknown sensor kind are skipped
    dashboard.onSkipped();
    dashboard.onSample("site2.dev0001.temp",
                       getSample(FleetDefinitions::SensorKindType::TEMPERATURE, 21.5));
    dashboard.onSample("site1.dev0001.unknown",
                       getSample(FleetDefinitions::SensorKindType::UNKNOWN, 1.0));
    REQUIRE(dashboard.getSkippedCount() == static_cast<uint64_t>(3));
    REQUIRE(dashboard.getRowCount() == static_cast<size_t>(1));

    // the row and the status line show the counts
    dashboard.setStatusText("values live");
    const std::vector<std::string> lines = getFrameLines(
        dashboard.getFrameText(6, 120, 0, WallTime));
    REQUIRE_FALSE(lines.at(3).find(" 3 ") == std::string::npos);
    REQUIRE(lines.back() == "values live | gaps 5 | skipped 3 | overflow 0");
}

TEST_CASE_METHOD(TestDashboard,
                 "A frame for a terminal smaller than the header still fits",
                 "[Dashboard][testTinyTerminal]")
{
    // a row that does not fit a small terminal
    dashboard.onSample("site1.dev0001.temp",
                       getSample(FleetDefinitions::SensorKindType::TEMPERATURE, 21.5));
    dashboard.setStatusText("values live");

    // a terminal without a line or a column shows nothing
    REQUIRE(dashboard.getFrameText(0, 80, 0, WallTime).empty());
    REQUIRE(dashboard.getFrameText(5, 0, 0, WallTime).empty());

    // one line holds the status line, cut to the width
    const std::vector<std::string> oneLine = getFrameLines(
        dashboard.getFrameText(1, 6, 0, WallTime));
    REQUIRE(oneLine == std::vector<std::string>({"values"}));

    // two lines hold the title and the status line
    const std::vector<std::string> twoLines = getFrameLines(
        dashboard.getFrameText(2, 5, 0, WallTime));
    REQUIRE(twoLines == std::vector<std::string>({"Fleet", "value"}));

    // three lines add the header of the table, four its dashes, five the first row
    const std::vector<std::string> threeLines = getFrameLines(
        dashboard.getFrameText(3, 80, 0, WallTime));
    REQUIRE(threeLines.size() == static_cast<size_t>(3));
    REQUIRE(threeLines.at(1).find("TOPIC") == static_cast<size_t>(0));
    const std::vector<std::string> fourLines = getFrameLines(
        dashboard.getFrameText(4, 80, 0, WallTime));
    REQUIRE(fourLines.size() == static_cast<size_t>(4));
    REQUIRE(fourLines.at(2).find("---") == static_cast<size_t>(0));
    REQUIRE(fourLines.at(3).find("values live") == static_cast<size_t>(0));
    const std::vector<std::string> fiveLines = getFrameLines(
        dashboard.getFrameText(5, 80, 0, WallTime));
    REQUIRE(fiveLines.at(3).find("site1.dev0001.temp") == static_cast<size_t>(0));
}
