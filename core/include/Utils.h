#ifndef NETCOM_UTILS_H
#define NETCOM_UTILS_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace netcom::Utils {

/*
 * Print a result line to standard output.
 */
void printLine(const std::string &line);

/*
 * Print a line to standard error without a timestamp, such as the usage text of a wrong command line.
 */
void printErrorLine(const std::string &line);

/*
 * Print a debug message with a timestamp to standard error.
 */
void logDebug(const std::string &debugMessage);

/*
 * Print a warning message with a timestamp to standard error.
 */
void logWarning(const std::string &warningMessage);

/*
 * Install the interrupt and terminate handlers that clear the running flag.
 */
void installStopHandlers();

/*
 * Get whether the process has not been asked to stop yet.
 */
[[nodiscard]] bool getRunning();

/*
 * Set whether the process keeps running, a stop request clears it like a stop signal does.
 */
void setRunning(bool running);

/*
 * Parse a decimal or 0x prefixed hexadecimal text to a 16 bit integer.
 * Get false when the text is no such number.
 */
[[nodiscard]] bool parseUint16(std::string_view text, uint16_t &value);

/*
 * Parse a decimal or 0x prefixed hexadecimal text to a 32 bit integer.
 * Get false when the text is no such number.
 */
[[nodiscard]] bool parseUint32(std::string_view text, uint32_t &value);

/*
 * Parse a decimal or 0x prefixed hexadecimal text to a 64 bit integer.
 * Get false when the text is no such number.
 */
[[nodiscard]] bool parseUint64(std::string_view text, uint64_t &value);

/*
 * Get a value as decimal text with the decimal count.
 */
[[nodiscard]] std::string getDecimalText(double value, int decimalCount);

/*
 * Get the bytes as space separated upper case hex text.
 * Get the value as upper case hex text with the digit count, empty for more than 16 digits.
 */
[[nodiscard]] std::string getHexText(const uint8_t *data, size_t size);
[[nodiscard]] std::string getHexText(uint64_t value, size_t digitCount);

} // namespace netcom::Utils

#endif // NETCOM_UTILS_H
