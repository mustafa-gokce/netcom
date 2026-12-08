#include "../include/Utils.h"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <sstream>

namespace netcom::Utils {

namespace {

/*
 * Lock that keeps the lines of different threads apart.
 */
std::mutex outputLock;

/*
 * Get the time since the first log line as seconds with millisecond decimals in brackets.
 */
[[nodiscard]] std::string getTimestampText()
{
    // get the time since the first call
    static const std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
    const std::chrono::milliseconds elapsedTime
        = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()
                                                                - startTime);

    // expose the seconds with millisecond decimals in brackets
    static constexpr double millisecondsPerSecond = 1000.0;
    static constexpr int decimalCount = 3;
    static constexpr size_t timestampWidth = 10;
    const std::string secondsAsText = getDecimalText(static_cast<double>(elapsedTime.count())
                                                         / millisecondsPerSecond,
                                                     decimalCount);
    const size_t paddingSize = timestampWidth - std::min(timestampWidth, secondsAsText.size());
    return "[" + std::string(paddingSize, ' ') + secondsAsText + "]";
}

} // namespace

void printLine(const std::string &line)
{
    // lock the output to write
    const std::lock_guard<std::mutex> locker(outputLock);

    // print the line at once
    std::cout << line << '\n' << std::flush;
}

void logDebug(const std::string &debugMessage)
{
    // get the debug line with its timestamp
    const std::string debugLine = getTimestampText() + " " + debugMessage;

    // lock the output to write
    const std::lock_guard<std::mutex> locker(outputLock);

    // print the debug line at once
    std::cerr << debugLine << '\n' << std::flush;
}

void logWarning(const std::string &warningMessage)
{
    // get the warning line with its timestamp
    const std::string warningLine = getTimestampText() + " WARNING " + warningMessage;

    // lock the output to write
    const std::lock_guard<std::mutex> locker(outputLock);

    // print the warning line at once
    std::cerr << warningLine << '\n' << std::flush;
}

std::string getDecimalText(const double value, const int decimalCount)
{
    // write the value with a fixed number of decimals
    std::ostringstream valueAsStream;
    valueAsStream << std::fixed << std::setprecision(decimalCount) << value;

    // expose the decimal text
    return valueAsStream.str();
}

} // namespace netcom::Utils
