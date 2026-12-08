#ifndef NETCOM_CAPABILITY_H
#define NETCOM_CAPABILITY_H

#include <string>

namespace netcom::Capability {

/*
 * Capabilities of the linked libzmq, read from zmq_version and zmq_has at run time.
 */
struct CapabilityReport
{
    int majorVersion = 0;         // major version of the linked libzmq
    int minorVersion = 0;         // minor version of the linked libzmq
    int patchVersion = 0;         // patch version of the linked libzmq
    bool curveAvailable = false;  // CURVE security mechanism is built in
    bool ipcAvailable = false;    // inter-process transport is built in
    bool draftAvailable = false;  // draft API is built in
    bool tipcAvailable = false;   // TIPC transport is built in, as the build host decided
    bool pgmAvailable = false;    // PGM multicast transport is built in
    bool normAvailable = false;   // NORM multicast transport is built in
    bool gssapiAvailable = false; // GSSAPI security mechanism is built in
};

/*
 * Get the capabilities of the linked libzmq.
 */
[[nodiscard]] CapabilityReport getCapabilityReport();

/*
 * Get the capabilities as one line of text.
 * An example is libzmq 4.3.5 curve=1 ipc=1 draft=0 tipc=0 pgm=0 norm=0 gssapi=0.
 */
[[nodiscard]] std::string getCapabilityText(const CapabilityReport &capabilityReport);

} // namespace netcom::Capability

#endif // NETCOM_CAPABILITY_H
