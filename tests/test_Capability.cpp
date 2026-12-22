#include <cstring>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <sodium.h>
#include <zmq.h>

#include "../core/include/Definitions.h"
#include "../transport/include/Capability.h"

using namespace netcom;

class TestCapability
{
public:
    /*
     * Capability test fixture.
     */
    TestCapability() = default;
    ~TestCapability() = default;

    /*
     * Get whether libzmq was built with a capability.
     */
    [[nodiscard]] static bool getCapability(const std::string &capability)
    {
        // expose whether the capability is built in
        return zmq_has(capability.c_str()) == 1;
    }

    // delete copy and move operators
    TestCapability(const TestCapability &other) = delete;
    TestCapability &operator=(const TestCapability &other) = delete;
    TestCapability(TestCapability &&other) noexcept = delete;
    TestCapability &operator=(TestCapability &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestCapability, "Linked libzmq is the pinned version", "[Capability][testVersion]")
{
    // get the version of the linked library
    int major = 0;
    int minor = 0;
    int patch = 0;
    zmq_version(&major, &minor, &patch);

    // check the version of the pinned submodule
    REQUIRE(major == 4);
    REQUIRE(minor == 3);
    REQUIRE(patch == 5);
}

TEST_CASE_METHOD(TestCapability, "Linked libzmq has CURVE security", "[Capability][testCurve]")
{
    // check the CURVE mechanism
    REQUIRE(getCapability("curve"));
}

TEST_CASE_METHOD(TestCapability,
                 "CURVE key pair has keys of the Z85 text size",
                 "[Capability][testCurveKeyPair]")
{
    // create a key pair with room for the terminating zero
    std::vector<char> publicKey(Definitions::CURVE_KEY_TEXT_SIZE + 1, '\0');
    std::vector<char> secretKey(Definitions::CURVE_KEY_TEXT_SIZE + 1, '\0');
    REQUIRE(zmq_curve_keypair(publicKey.data(), secretKey.data()) == 0);

    // check the sizes and that the keys differ
    REQUIRE(std::strlen(publicKey.data()) == Definitions::CURVE_KEY_TEXT_SIZE);
    REQUIRE(std::strlen(secretKey.data()) == Definitions::CURVE_KEY_TEXT_SIZE);
    REQUIRE_FALSE(publicKey == secretKey);
}

TEST_CASE_METHOD(TestCapability,
                 "Linked libzmq has inter-process sockets where the platform table expects them",
                 "[Capability][testIpc]")
{
    // check the inter-process transport against the platform
    REQUIRE(getCapability("ipc") == static_cast<bool>(NETCOM_TEST_EXPECTED_IPC));
}

TEST_CASE_METHOD(TestCapability,
                 "Linked libzmq has the draft API only in the draft API build",
                 "[Capability][testDraft]")
{
    // check the draft API against the build switch
    REQUIRE(getCapability("draft") == static_cast<bool>(NETCOM_TEST_EXPECTED_DRAFT));
}

TEST_CASE_METHOD(TestCapability,
                 "Linked libzmq has no multicast transport or mechanism that netcom does not use",
                 "[Capability][testUnusedCapabilities]")
{
    // check the transports and the mechanism that the build leaves out, TIPC follows the build host
    REQUIRE_FALSE(getCapability("pgm"));
    REQUIRE_FALSE(getCapability("norm"));
    REQUIRE_FALSE(getCapability("gssapi"));
}

TEST_CASE_METHOD(TestCapability, "Linked libsodium initializes", "[Capability][testSodium]")
{
    // check the initialization, 1 means it was initialized before
    REQUIRE(sodium_init() >= 0);
}

TEST_CASE_METHOD(TestCapability,
                 "Capabilities of the build are reported",
                 "[Capability][testReport]")
{
    // get the version of the linked library
    int major = 0;
    int minor = 0;
    int patch = 0;
    zmq_version(&major, &minor, &patch);

    // report the capabilities for the platform table
    REQUIRE(sodium_init() >= 0);
    WARN("libzmq " << major << "." << minor << "." << patch << " curve=" << zmq_has("curve")
                   << " ipc=" << zmq_has("ipc") << " draft=" << zmq_has("draft") << " tipc="
                   << zmq_has("tipc") << " pgm=" << zmq_has("pgm") << " norm=" << zmq_has("norm")
                   << " gssapi=" << zmq_has("gssapi") << ", libsodium " << sodium_version_string()
                   << " random=" << randombytes_implementation_name());
}

TEST_CASE_METHOD(TestCapability,
                 "Report of the capabilities equals what libzmq answers",
                 "[Capability][testGetReport]")
{
    // get the report and the answers of libzmq
    const Capability::CapabilityReport capabilityReport = Capability::getCapabilityReport();
    int major = 0;
    int minor = 0;
    int patch = 0;
    zmq_version(&major, &minor, &patch);

    // check the version and the pinned release
    REQUIRE(capabilityReport.majorVersion == major);
    REQUIRE(capabilityReport.minorVersion == minor);
    REQUIRE(capabilityReport.patchVersion == patch);
    REQUIRE(capabilityReport.majorVersion == 4);
    REQUIRE(capabilityReport.minorVersion == 3);
    REQUIRE(capabilityReport.patchVersion == 5);

    // check every flag against zmq_has
    REQUIRE(capabilityReport.curveAvailable == getCapability("curve"));
    REQUIRE(capabilityReport.ipcAvailable == getCapability("ipc"));
    REQUIRE(capabilityReport.draftAvailable == getCapability("draft"));
    REQUIRE(capabilityReport.tipcAvailable == getCapability("tipc"));
    REQUIRE(capabilityReport.pgmAvailable == getCapability("pgm"));
    REQUIRE(capabilityReport.normAvailable == getCapability("norm"));
    REQUIRE(capabilityReport.gssapiAvailable == getCapability("gssapi"));
    REQUIRE(capabilityReport.wsAvailable == getCapability("WS"));
    REQUIRE(capabilityReport.wssAvailable == getCapability("WSS"));
    REQUIRE(capabilityReport.vmciAvailable == getCapability("vmci"));
}

TEST_CASE_METHOD(TestCapability,
                 "Report of the capabilities matches the platform table",
                 "[Capability][testReportAgainstTable]")
{
    // check the capabilities that the build decides, the CURVE mechanism and the transports of netcom
    const Capability::CapabilityReport capabilityReport = Capability::getCapabilityReport();
    REQUIRE(capabilityReport.curveAvailable);
    REQUIRE(capabilityReport.ipcAvailable == static_cast<bool>(NETCOM_TEST_EXPECTED_IPC));
    REQUIRE(capabilityReport.draftAvailable == static_cast<bool>(NETCOM_TEST_EXPECTED_DRAFT));
    REQUIRE_FALSE(capabilityReport.pgmAvailable);
    REQUIRE_FALSE(capabilityReport.normAvailable);
    REQUIRE_FALSE(capabilityReport.gssapiAvailable);
}

TEST_CASE_METHOD(TestCapability,
                 "Text of the capabilities lists the version and every flag in a fixed order",
                 "[Capability][testText]")
{
    // describe a report with its own values
    Capability::CapabilityReport capabilityReport;
    capabilityReport.majorVersion = 4;
    capabilityReport.minorVersion = 3;
    capabilityReport.patchVersion = 5;
    capabilityReport.curveAvailable = true;
    capabilityReport.ipcAvailable = true;
    capabilityReport.draftAvailable = false;
    capabilityReport.tipcAvailable = false;
    capabilityReport.pgmAvailable = true;
    capabilityReport.normAvailable = false;
    capabilityReport.gssapiAvailable = true;

    // check the text
    REQUIRE(Capability::getCapabilityText(capabilityReport)
            == "libzmq 4.3.5 curve=1 ipc=1 draft=0 tipc=0 pgm=1 norm=0 gssapi=1");
}

TEST_CASE_METHOD(TestCapability,
                 "Text of an empty report shows zero everywhere",
                 "[Capability][testTextEmpty]")
{
    // check the text of a report with its defaults
    REQUIRE(Capability::getCapabilityText(Capability::CapabilityReport())
            == "libzmq 0.0.0 curve=0 ipc=0 draft=0 tipc=0 pgm=0 norm=0 gssapi=0");
}

TEST_CASE_METHOD(TestCapability,
                 "Text of the linked libzmq starts with the pinned version and CURVE",
                 "[Capability][testTextOfBuild]")
{
    // describe the linked library
    const std::string capabilityText = Capability::getCapabilityText(
        Capability::getCapabilityReport());

    // check the start of the text and the flags that the platform table fixes
    REQUIRE(capabilityText.rfind("libzmq 4.3.5 curve=1 ipc=", 0) == static_cast<size_t>(0));
    REQUIRE(capabilityText.find(std::string(" ipc=") + (NETCOM_TEST_EXPECTED_IPC ? "1" : "0")
                                + " draft=" + (NETCOM_TEST_EXPECTED_DRAFT ? "1" : "0"))
            != std::string::npos);
    REQUIRE_FALSE(capabilityText.find(" pgm=0 norm=0 gssapi=0") == std::string::npos);
}

TEST_CASE_METHOD(TestCapability,
                 "Linked libzmq has the transports of its transport test build and no other",
                 "[Capability][testTransportBuilds]")
{
    // check each transport against its build switch, libzmq names the WebSocket transports in upper case
    REQUIRE(getCapability("WS") == static_cast<bool>(NETCOM_TEST_EXPECTED_WS));
    REQUIRE(getCapability("WSS") == static_cast<bool>(NETCOM_TEST_EXPECTED_WSS));
    REQUIRE(getCapability("pgm") == static_cast<bool>(NETCOM_TEST_EXPECTED_PGM));
    REQUIRE(getCapability("norm") == static_cast<bool>(NETCOM_TEST_EXPECTED_NORM));
    REQUIRE(getCapability("vmci") == static_cast<bool>(NETCOM_TEST_EXPECTED_VMCI));
}

TEST_CASE_METHOD(
    TestCapability,
    "Transport text names tcp and inproc always and each optional transport of the report",
    "[Capability][testTransportText]")
{
    // a report without any optional transport
    Capability::CapabilityReport capabilityReport;
    REQUIRE(Capability::getTransportText(capabilityReport) == "transports tcp inproc");

    // every optional transport in its fixed order, udp follows the draft API
    capabilityReport.ipcAvailable = true;
    capabilityReport.draftAvailable = true;
    capabilityReport.pgmAvailable = true;
    capabilityReport.normAvailable = true;
    capabilityReport.tipcAvailable = true;
    REQUIRE(Capability::getTransportText(capabilityReport)
            == "transports tcp inproc ipc udp pgm epgm norm tipc");
    capabilityReport.wsAvailable = true;
    capabilityReport.wssAvailable = true;
    REQUIRE(Capability::getTransportText(capabilityReport)
            == "transports tcp inproc ipc udp pgm epgm norm ws wss tipc");
    capabilityReport.vmciAvailable = true;
    REQUIRE(Capability::getTransportText(capabilityReport)
            == "transports tcp inproc ipc udp pgm epgm norm ws wss tipc vmci");

    // the linked library names pgm and epgm only in the PGM test build
    const std::string transportText = Capability::getTransportText(
        Capability::getCapabilityReport());
    const bool pgmNamed = transportText.find(" pgm epgm") < transportText.size();
    REQUIRE(pgmNamed == static_cast<bool>(NETCOM_TEST_EXPECTED_PGM));

    // the linked library names ws only in the WebSocket and TLS test builds
    const bool wsNamed = transportText.find(" ws") < transportText.size();
    REQUIRE(wsNamed == static_cast<bool>(NETCOM_TEST_EXPECTED_WS));
    const bool vmciNamed = transportText.find(" vmci") < transportText.size();
    REQUIRE(vmciNamed == static_cast<bool>(NETCOM_TEST_EXPECTED_VMCI));
}
