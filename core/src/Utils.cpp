#include "../include/Utils.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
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

/*
 * Parse a decimal or 0x prefixed hexadecimal text to an integer up to the maximum.
 * Get false when the text is no such number.
 */
[[nodiscard]] bool parseNumber(const std::string_view text, const uint64_t maximum, uint64_t &value)
{
    // get the digits and their base
    static constexpr std::string_view hexadecimalPrefix = "0x";
    const bool hexadecimal = text.size() > hexadecimalPrefix.size()
                             && text.substr(0, hexadecimalPrefix.size()) == hexadecimalPrefix;
    const std::string_view digits = hexadecimal ? text.substr(hexadecimalPrefix.size()) : text;
    static constexpr int decimalBase = 10;
    static constexpr int hexadecimalBase = 16;
    const int base = hexadecimal ? hexadecimalBase : decimalBase;

    // digits must be digits of the base only
    static constexpr std::string_view decimalDigits = "0123456789";
    static constexpr std::string_view hexadecimalDigits = "0123456789ABCDEFabcdef";
    const std::string_view baseDigits = hexadecimal ? hexadecimalDigits : decimalDigits;
    if (digits.empty() || digits.find_first_not_of(baseDigits) != std::string_view::npos) {
        return false;
    }

    // digits must form one number of 64 bits
    const std::string digitsAsText(digits);
    char *end = nullptr;
    errno = 0;
    const uint64_t textAsNumber = std::strtoull(digitsAsText.c_str(), &end, base);
    if (errno == ERANGE || end != digitsAsText.c_str() + digitsAsText.size()) {
        return false;
    }

    // number must not exceed the maximum
    if (textAsNumber > maximum) {
        return false;
    }

    // set the value
    value = textAsNumber;

    // text parsed successfully
    return true;
}

} // namespace

void printLine(const std::string &line)
{
    // lock the output to write
    const std::lock_guard<std::mutex> locker(outputLock);

    // print the line at once
    std::cout << line << '\n' << std::flush;
}

void printErrorLine(const std::string &line)
{
    // lock the output to write
    const std::lock_guard<std::mutex> locker(outputLock);

    // print the line at once
    std::cerr << line << '\n' << std::flush;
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

bool parseUint16(const std::string_view text, uint16_t &value)
{
    // text must be a number of 16 bits
    uint64_t textAsNumber = 0;
    if (!parseNumber(text, std::numeric_limits<uint16_t>::max(), textAsNumber)) {
        return false;
    }

    // set the value
    value = static_cast<uint16_t>(textAsNumber);

    // text parsed successfully
    return true;
}

bool parseUint32(const std::string_view text, uint32_t &value)
{
    // text must be a number of 32 bits
    uint64_t textAsNumber = 0;
    if (!parseNumber(text, std::numeric_limits<uint32_t>::max(), textAsNumber)) {
        return false;
    }

    // set the value
    value = static_cast<uint32_t>(textAsNumber);

    // text parsed successfully
    return true;
}

bool parseUint64(const std::string_view text, uint64_t &value)
{
    // text must be a number of 64 bits
    return parseNumber(text, std::numeric_limits<uint64_t>::max(), value);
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
