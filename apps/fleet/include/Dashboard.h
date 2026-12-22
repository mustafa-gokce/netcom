#ifndef NETCOM_DASHBOARD_H
#define NETCOM_DASHBOARD_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "../include/FleetMessages.h"

namespace netcom::Dashboard {

/*
 * Row of the dashboard: the newest value of one topic and its recent values.
 */
struct DashboardRow
{
    std::string topic;                      // topic of the row
    FleetMessages::SampleValue sampleValue; // newest sample of the topic
    std::deque<double> history;             // recent values for the sparkline, oldest first
    uint64_t updateCount = 0;               // samples of the topic
    uint64_t gapCount = 0;                  // samples of the topic that the dashboard missed
};

/*
 * Get the sparkline of values: one character per value from the lowest to the highest.
 * The characters are ASCII, so that every console shows them.
 */
[[nodiscard]] std::string getSparklineText(const std::deque<double> &values, size_t length);

class Dashboard final
{
public:
    /*
     * The model of the terminal dashboard, without sockets or a terminal: a last value table per topic.
     * A dashboard with many topics cannot use conflate, which keeps one message per connection.
     * So it keeps the newest sample of every topic itself and draws at its refresh period whatever arrived.
     * Rows are bounded by the maximum row count, a new topic beyond it is counted and not shown.
     * The frame is plain text with the escape sequences of TerminalSequence, cut to the size of the terminal.
     */
    explicit Dashboard(std::string_view prefix, size_t maximumRowCount);
    ~Dashboard() = default;

    // delete copy constructor and copy assignment operator
    Dashboard(const Dashboard &) = delete;
    Dashboard &operator=(const Dashboard &) = delete;

    // delete move constructor and move assignment operator
    Dashboard(Dashboard &&) = delete;
    Dashboard &operator=(Dashboard &&) = delete;

public:
    /*
     * Keep a sample of a topic as the newest value of its row.
     */
    void onSample(const std::string &topic, const FleetMessages::SampleValue &sampleValue);

    /*
     * Count the samples of a topic that the dashboard missed.
     */
    void onGap(const std::string &topic, uint64_t missingCount);

    /*
     * Count a message that the dashboard could not show, such as an unknown sensor kind.
     */
    void onSkipped();

    /*
     * Set the status line, such as the state of the registry mirror or the last retry report.
     */
    void setStatusText(std::string_view statusText);

    /*
     * Set the number of devices that the registry knows.
     */
    void setDeviceCount(size_t deviceCount);

    /*
     * Get the frame for a terminal of a size: a title, one line per row from the first row and the status line.
     */
    [[nodiscard]] std::string getFrameText(size_t rowCount,
                                           size_t columnCount,
                                           size_t firstRow,
                                           std::chrono::milliseconds wallTime) const;

    /*
     * Get the rows in the order of their topics.
     */
    [[nodiscard]] std::vector<DashboardRow> getDashboardRows() const;

    /*
     * Get the number of rows.
     */
    [[nodiscard]] size_t getRowCount() const;

    /*
     * Get the number of topics beyond the maximum row count.
     * The count stops at the maximum row count, so the memory of the dashboard stays bounded.
     */
    [[nodiscard]] uint64_t getOverflowCount() const;

    /*
     * Get the number of messages that could not be shown.
     */
    [[nodiscard]] uint64_t getSkippedCount() const;

private:
    /*
     * Get the line of a row in the order of the columns of the table.
     */
    [[nodiscard]] static std::vector<std::string> getRowCells(const DashboardRow &dashboardRow,
                                                              std::chrono::milliseconds wallTime);

    /*
     * Get the title line with the prefix, the time, the device count and the row count.
     */
    [[nodiscard]] std::string getTitleLine(std::chrono::milliseconds wallTime) const;

    /*
     * Get the status line with the status text and the counters.
     */
    [[nodiscard]] std::string getStatusLine() const;

private:
    const std::string prefix;                          // prefix of the topics
    const size_t maximumRowCount;                      // most rows
    std::map<std::string, DashboardRow> dashboardRows; // rows by topic
    std::set<std::string> overflowTopics; // topics beyond the maximum, at most the maximum row count
    std::string statusText;               // status line
    size_t deviceCount;                   // devices of the registry
    bool deviceCountKnown;                // a device count was set
    uint64_t skippedCount;                // messages not shown
    uint64_t gapCount;                    // samples missed by the dashboard
};

} // namespace netcom::Dashboard

#endif // NETCOM_DASHBOARD_H
