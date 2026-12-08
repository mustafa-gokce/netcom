#ifndef NETCOM_COMMON_SETTINGS_H
#define NETCOM_COMMON_SETTINGS_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "../../../core/include/Settings.h"

namespace netcom::CommonSettings {

using namespace std::chrono_literals;

constexpr int INVALID_COMMAND_LINE_EXIT_CODE = 64; // exit code of a program that is called wrongly
constexpr int FAILED_EXIT_CODE = 1;                // exit code of a program whose work failed
constexpr int SUCCEEDED_EXIT_CODE = 0;             // exit code of a program whose work succeeded

constexpr std::string_view HELP_OPTION = "--help";       // option that prints the usage text
constexpr std::string_view VERSION_OPTION = "--version"; // option that prints the version
constexpr std::string_view CONTROL_OPTION = "--control"; // option that names the control endpoint
constexpr std::string_view OPTIONS_END = "--";           // argument after which no option follows
constexpr std::string_view OPTION_PREFIX = "-";          // start of every option argument
constexpr std::string_view STARTED_PREFIX = "Started ";  // start of the line that scripts parse

constexpr size_t OPTION_GAP_SIZE = 2;   // spaces between the option column and its description
constexpr size_t TABLE_GAP_SIZE = 2;    // spaces between two columns of a text table
constexpr size_t USAGE_INDENT_SIZE = 2; // spaces before every option line of the usage text

constexpr std::chrono::milliseconds DEFAULT_CONTROL_TIMEOUT_MSEC
    = Settings::REQUEST_TIMEOUT_MSEC; // wait of one ping or control attempt
constexpr std::chrono::milliseconds DEFAULT_SEND_WAIT_MSEC
    = Settings::REQUEST_TIMEOUT_MSEC; // wait for the first subscription

} // namespace netcom::CommonSettings

#endif // NETCOM_COMMON_SETTINGS_H
