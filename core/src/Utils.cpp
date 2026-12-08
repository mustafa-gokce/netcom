#include "../include/Utils.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <mutex>
#include <sstream>

namespace netcom::Utils {

namespace {

/*
 * Running flag that the stop handlers clear and the threads read, lock-free so that a signal handler may write it.
 */
std::atomic<bool> runningFlag(true);
static_assert(std::atomic<bool>::is_always_lock_free, "the running flag must be lock-free");

/*
 * Lock that keeps the lines of different threads apart.
 */
std::mutex outputLock;

/*
 * Clear the running flag, a lock-free write that a signal handler may make.
 */
void handleStopSignal([[maybe_unused]] const int signalNumber)
{
    // clear the running flag
    runningFlag = false;
}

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

void installStopHandlers()
{
    // install the interrupt handler
    if (std::signal(SIGINT, handleStopSignal) == SIG_ERR) {
        logWarning("Can not install the interrupt handler");
    }

    // NOTE: no other process can send the terminate signal on Windows
    if (std::signal(SIGTERM, handleStopSignal) == SIG_ERR) {
        logWarning("Can not install the terminate handler");
    }
}

bool getRunning()
{
    // expose whether no stop has been asked for
    return runningFlag;
}

void setRunning(const bool running)
{
    // set the running flag
    runningFlag = running;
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

std::string getHexText(const uint8_t *data, const size_t size)
{
    // data must exist
    if (data == nullptr) {
        return {};
    }

    // iterate over the bytes
    static constexpr size_t byteDigitCount = 2;
    std::string dataAsHexText;
    std::for_each(data, data + size, [&dataAsHexText](const uint8_t byte) {
        // separate the bytes by a space
        if (!dataAsHexText.empty()) {
            dataAsHexText.push_back(' ');
        }

        // add the two hex digits of the byte
        dataAsHexText += getHexText(byte, byteDigitCount);
    });

    // expose the hex text
    return dataAsHexText;
}

std::string getHexText(const uint64_t value, const size_t digitCount)
{
    // digit count must fit the value
    static constexpr size_t bitsPerDigit = 4;
    static constexpr size_t maximumDigitCount = 2 * sizeof(uint64_t);
    if (digitCount > maximumDigitCount) {
        return {};
    }

    // add the digits from the highest one
    static constexpr std::string_view hexDigits = "0123456789ABCDEF";
    static constexpr uint64_t digitMask = 0xF;
    std::string valueAsHexText;
    for (size_t index = digitCount; index > 0; --index) {
        const uint64_t digit = (value >> (bitsPerDigit * (index - 1))) & digitMask;
        valueAsHexText.push_back(hexDigits[static_cast<size_t>(digit)]);
    }

    // expose the hex text
    return valueAsHexText;
}

} // namespace netcom::Utils
