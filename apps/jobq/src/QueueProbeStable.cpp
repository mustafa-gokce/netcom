#include "../include/QueueProbeHandler.h"

namespace netcom::QueueProbeHandler {

bool getQueueProbeAvailable()
{
    // the probe needs the draft API of libzmq
    return false;
}

std::unique_ptr<QueueProbeHandler> createQueueProbe([[maybe_unused]] Context::Context &context,
                                                    [[maybe_unused]] const std::string_view name)
{
    // a stable build has no probe
    return nullptr;
}

} // namespace netcom::QueueProbeHandler
