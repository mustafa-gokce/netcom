#include "../../include/AcceptedConnection.h"

namespace netcom::AcceptedConnection {

bool shutDownAcceptedConnection([[maybe_unused]] const int64_t descriptor,
                                [[maybe_unused]] const uint16_t localPort)
{
    // NOTE: recv and send of a socket that was shut down fail with WSAESHUTDOWN, libzmq 4.3.5 aborts the process on it
    return false;
}

} // namespace netcom::AcceptedConnection
