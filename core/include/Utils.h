#ifndef NETCOM_UTILS_H
#define NETCOM_UTILS_H

#include <string>

namespace netcom::Utils {

/*
 * Print a result line to standard output.
 */
void printLine(const std::string &line);

/*
 * Print a debug message with a timestamp to standard error.
 */
void logDebug(const std::string &debugMessage);

/*
 * Print a warning message with a timestamp to standard error.
 */
void logWarning(const std::string &warningMessage);

/*
 * Get a value as decimal text with the decimal count.
 */
[[nodiscard]] std::string getDecimalText(double value, int decimalCount);

} // namespace netcom::Utils

#endif // NETCOM_UTILS_H
