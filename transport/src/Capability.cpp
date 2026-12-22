#include "../include/Capability.h"

#include <zmq.h>

namespace netcom::Capability {

namespace {

/*
 * Get whether the linked libzmq was built with a capability.
 */
[[nodiscard]] bool getBuiltIn(const std::string &capability)
{
    // expose whether libzmq answers yes
    return zmq_has(capability.c_str()) == 1;
}

/*
 * Get the flag of a capability as the text 1 or 0.
 */
[[nodiscard]] std::string getFlagText(const bool available)
{
    // expose the flag
    return available ? std::string("1") : std::string("0");
}

} // namespace

CapabilityReport getCapabilityReport()
{
    // read the version of the linked library
    CapabilityReport capabilityReport;
    zmq_version(&capabilityReport.majorVersion,
                &capabilityReport.minorVersion,
                &capabilityReport.patchVersion);

    // read what the linked library was built with
    capabilityReport.curveAvailable = getBuiltIn("curve");
    capabilityReport.ipcAvailable = getBuiltIn("ipc");
    capabilityReport.draftAvailable = getBuiltIn("draft");
    capabilityReport.tipcAvailable = getBuiltIn("tipc");
    capabilityReport.pgmAvailable = getBuiltIn("pgm");
    capabilityReport.normAvailable = getBuiltIn("norm");
    capabilityReport.gssapiAvailable = getBuiltIn("gssapi");
    capabilityReport.wsAvailable = getBuiltIn("WS");
    capabilityReport.wssAvailable = getBuiltIn("WSS");
    capabilityReport.vmciAvailable = getBuiltIn("vmci");

    // expose the report
    return capabilityReport;
}

std::string getCapabilityText(const CapabilityReport &capabilityReport)
{
    // expose the version and the flags in a fixed order
    return "libzmq " + std::to_string(capabilityReport.majorVersion) + "."
           + std::to_string(capabilityReport.minorVersion) + "."
           + std::to_string(capabilityReport.patchVersion)
           + " curve=" + getFlagText(capabilityReport.curveAvailable)
           + " ipc=" + getFlagText(capabilityReport.ipcAvailable)
           + " draft=" + getFlagText(capabilityReport.draftAvailable)
           + " tipc=" + getFlagText(capabilityReport.tipcAvailable)
           + " pgm=" + getFlagText(capabilityReport.pgmAvailable)
           + " norm=" + getFlagText(capabilityReport.normAvailable)
           + " gssapi=" + getFlagText(capabilityReport.gssapiAvailable);
}

std::string getTransportText(const CapabilityReport &capabilityReport)
{
    // the transports of every build first, then the optional ones in a fixed order
    std::string transportText = "transports tcp inproc";
    if (capabilityReport.ipcAvailable) {
        transportText += " ipc";
    }
    if (capabilityReport.draftAvailable) {
        transportText += " udp";
    }
    if (capabilityReport.pgmAvailable) {
        transportText += " pgm epgm";
    }
    if (capabilityReport.normAvailable) {
        transportText += " norm";
    }
    if (capabilityReport.wsAvailable) {
        transportText += " ws";
    }
    if (capabilityReport.wssAvailable) {
        transportText += " wss";
    }
    if (capabilityReport.tipcAvailable) {
        transportText += " tipc";
    }
    if (capabilityReport.vmciAvailable) {
        transportText += " vmci";
    }

    // expose the text
    return transportText;
}

} // namespace netcom::Capability
