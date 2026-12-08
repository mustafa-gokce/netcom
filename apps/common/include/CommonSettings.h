#ifndef NETCOM_COMMON_SETTINGS_H
#define NETCOM_COMMON_SETTINGS_H

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace netcom::CommonSettings {

constexpr int INVALID_COMMAND_LINE_EXIT_CODE = 64; // exit code of a program that is called wrongly
constexpr int FAILED_EXIT_CODE = 1;                // exit code of a program whose work failed
constexpr int SUCCEEDED_EXIT_CODE = 0;             // exit code of a program whose work succeeded

constexpr std::string_view HELP_OPTION = "--help";       // option that prints the usage text
constexpr std::string_view VERSION_OPTION = "--version"; // option that prints the version
constexpr std::string_view OPTIONS_END = "--";           // argument after which no option follows
constexpr std::string_view OPTION_PREFIX = "-";          // start of every option argument

constexpr size_t OPTION_GAP_SIZE = 2;   // spaces between the option column and its description
constexpr size_t USAGE_INDENT_SIZE = 2; // spaces before every option line of the usage text

} // namespace netcom::CommonSettings

#endif // NETCOM_COMMON_SETTINGS_H
