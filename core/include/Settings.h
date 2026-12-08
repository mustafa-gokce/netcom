#ifndef NETCOM_SETTINGS_H
#define NETCOM_SETTINGS_H

#include <cstddef>

namespace netcom::Settings {

constexpr size_t MaximumMessageSize = MAXIMUM_MESSAGE_SIZE; // bytes of one frame

} // namespace netcom::Settings

// check settings
static_assert(netcom::Settings::MaximumMessageSize >= 1024,
              "Maximum message size must be at least 1024 bytes");

#endif // NETCOM_SETTINGS_H
