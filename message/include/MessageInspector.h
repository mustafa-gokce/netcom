#ifndef NETCOM_MESSAGE_INSPECTOR_H
#define NETCOM_MESSAGE_INSPECTOR_H

#include <cstddef>

#include "../../core/include/Settings.h"

namespace netcom::MessageInspector {

/*
 * Limits of a decoded message, the defaults are the build values of Settings.
 */
struct MessageLimits
{
    size_t maximumMessageSize = Settings::MaximumMessageSize;     // largest message in bytes
    size_t maximumArraySize = Settings::MaximumArraySize;         // most elements of one array
    size_t maximumMapSize = Settings::MaximumMapSize;             // most pairs of one map
    size_t maximumStringSize = Settings::MaximumStringSize;       // largest string in bytes
    size_t maximumBinarySize = Settings::MaximumBinarySize;       // largest binary in bytes
    size_t maximumExtensionSize = Settings::MaximumExtensionSize; // largest extension in bytes
    size_t maximumNestingDepth = Settings::MaximumNestingDepth;   // deepest nesting of containers
};

} // namespace netcom::MessageInspector

#endif // NETCOM_MESSAGE_INSPECTOR_H
