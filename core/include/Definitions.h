#ifndef NETCOM_DEFINITIONS_H
#define NETCOM_DEFINITIONS_H

#include <cstddef>
#include <string_view>

namespace netcom::Definitions {

constexpr std::string_view TCP_ENDPOINT_PREFIX = "tcp://";       // scheme of a TCP endpoint
constexpr std::string_view INPROC_ENDPOINT_PREFIX = "inproc://"; // scheme of an in-process endpoint
constexpr std::string_view IPC_ENDPOINT_PREFIX = "ipc://"; // scheme of an inter-process endpoint
constexpr std::string_view WILDCARD_PORT = "*";            // port that the system picks on bind

constexpr size_t CURVE_KEY_TEXT_SIZE = 40; // Z85 text of a CURVE key in characters

} // namespace netcom::Definitions

#endif // NETCOM_DEFINITIONS_H
