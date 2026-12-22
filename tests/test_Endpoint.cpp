#include <cstdint>
#include <string>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"

using namespace netcom;

class TestEndpoint
{
public:
    /*
     * Endpoint test fixture.
     */
    TestEndpoint() = default;
    ~TestEndpoint() = default;

    // delete copy and move operators
    TestEndpoint(const TestEndpoint &other) = delete;
    TestEndpoint &operator=(const TestEndpoint &other) = delete;
    TestEndpoint(TestEndpoint &&other) noexcept = delete;
    TestEndpoint &operator=(TestEndpoint &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestEndpoint,
                 "TCP endpoints join the address and the port",
                 "[Endpoint][getTcpEndpoint]")
{
    // check names and IPv4 addresses
    REQUIRE(Endpoint::getTcpEndpoint("127.0.0.1", 5555) == "tcp://127.0.0.1:5555");
    REQUIRE(Endpoint::getTcpEndpoint("ledger.local", 1) == "tcp://ledger.local:1");
    REQUIRE(Endpoint::getTcpEndpoint("*", 65535) == "tcp://*:65535");

    // check IPv6 addresses in brackets
    REQUIRE(Endpoint::getTcpEndpoint("::1", 5555) == "tcp://[::1]:5555");
    REQUIRE(Endpoint::getTcpEndpoint("fe80::1", 80) == "tcp://[fe80::1]:80");
}

TEST_CASE_METHOD(TestEndpoint,
                 "TCP wildcard endpoints let the system pick the port",
                 "[Endpoint][getTcpWildcardEndpoint]")
{
    // check the loopback addresses
    REQUIRE(Endpoint::getTcpWildcardEndpoint("127.0.0.1") == "tcp://127.0.0.1:*");
    REQUIRE(Endpoint::getTcpWildcardEndpoint("::1") == "tcp://[::1]:*");
}

TEST_CASE_METHOD(TestEndpoint,
                 "In-process and inter-process endpoints carry their scheme",
                 "[Endpoint][getInprocEndpoint]")
{
    // check the in-process endpoints
    REQUIRE(Endpoint::getInprocEndpoint("workers") == "inproc://workers");
    REQUIRE(Endpoint::getInprocEndpoint("pipe-3") == "inproc://pipe-3");

    // check the inter-process endpoints
    REQUIRE(Endpoint::getIpcEndpoint("/tmp/netcom.ipc") == "ipc:///tmp/netcom.ipc");
    REQUIRE(Endpoint::getIpcEndpoint("netcom.ipc") == "ipc://netcom.ipc");
}

TEST_CASE_METHOD(TestEndpoint,
                 "Built TCP endpoints pass the TCP endpoint check",
                 "[Endpoint][testBuiltTcpEndpoints]")
{
    // check the endpoints of the builders
    REQUIRE(Endpoint::isTcpEndpoint(Endpoint::getTcpEndpoint("127.0.0.1", 5555)));
    REQUIRE(Endpoint::isTcpEndpoint(Endpoint::getTcpEndpoint("::1", 5555)));
    REQUIRE(Endpoint::isTcpEndpoint(Endpoint::getTcpWildcardEndpoint("127.0.0.1")));
    REQUIRE(Endpoint::isTcpEndpoint(Endpoint::getTcpWildcardEndpoint("::1")));
}

TEST_CASE_METHOD(TestEndpoint,
                 "TCP endpoint check accepts command lines",
                 "[Endpoint][isTcpEndpoint]")
{
    // check names, addresses and the wildcard port
    REQUIRE(Endpoint::isTcpEndpoint("tcp://127.0.0.1:5555"));
    REQUIRE(Endpoint::isTcpEndpoint("tcp://localhost:1"));
    REQUIRE(Endpoint::isTcpEndpoint("tcp://*:5555"));
    REQUIRE(Endpoint::isTcpEndpoint("tcp://eth0:5555"));
    REQUIRE(Endpoint::isTcpEndpoint("tcp://ledger-1.example.com:65535"));
    REQUIRE(Endpoint::isTcpEndpoint("tcp://[::1]:5555"));
    REQUIRE(Endpoint::isTcpEndpoint("tcp://[fe80::1:2]:*"));
    REQUIRE(Endpoint::isTcpEndpoint("tcp://127.0.0.1:*"));
}

TEST_CASE_METHOD(TestEndpoint,
                 "TCP endpoint check rejects broken endpoints",
                 "[Endpoint][isTcpEndpoint]")
{
    // check missing parts
    REQUIRE_FALSE(Endpoint::isTcpEndpoint(""));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://127.0.0.1"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://127.0.0.1:"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://:5555"));

    // check ports out of range or not decimal
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://127.0.0.1:0"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://127.0.0.1:65536"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://127.0.0.1:0x10"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://127.0.0.1:-1"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://127.0.0.1:55 55"));

    // check broken hosts
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://[::1:5555"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://[]:5555"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://[local]:5555"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://local host:5555"));

    // check other schemes
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("udp://127.0.0.1:5555"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("TCP://127.0.0.1:5555"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("inproc://workers"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("127.0.0.1:5555"));
}

TEST_CASE_METHOD(TestEndpoint,
                 "In-process endpoint check needs a name",
                 "[Endpoint][isInprocEndpoint]")
{
    // check the accepted endpoints
    REQUIRE(Endpoint::isInprocEndpoint("inproc://workers"));
    REQUIRE(Endpoint::isInprocEndpoint(Endpoint::getInprocEndpoint("pipe")));

    // check the rejected endpoints
    REQUIRE_FALSE(Endpoint::isInprocEndpoint(""));
    REQUIRE_FALSE(Endpoint::isInprocEndpoint("inproc://"));
    REQUIRE_FALSE(Endpoint::isInprocEndpoint("inproc:/workers"));
    REQUIRE_FALSE(Endpoint::isInprocEndpoint("tcp://127.0.0.1:5555"));
    REQUIRE_FALSE(Endpoint::isInprocEndpoint("ipc://workers"));
}

TEST_CASE_METHOD(TestEndpoint,
                 "UDP endpoints join the address and the port",
                 "[Endpoint][getUdpEndpoint]")
{
    // check an address, a name and the wildcard address
    REQUIRE(Endpoint::getUdpEndpoint("127.0.0.1", 5541) == "udp://127.0.0.1:5541");
    REQUIRE(Endpoint::getUdpEndpoint("lo", 5541) == "udp://lo:5541");
    REQUIRE(Endpoint::getUdpEndpoint("*", 5541) == "udp://*:5541");
}

TEST_CASE_METHOD(TestEndpoint,
                 "Multicast endpoints put the interface before the group",
                 "[Endpoint][getMulticastEndpoint]")
{
    // check UDP with an address, a name and without an interface
    REQUIRE(Endpoint::getMulticastEndpoint(Definitions::TransportType::UDP,
                                           "127.0.0.1",
                                           "239.192.20.1",
                                           5540)
            == "udp://127.0.0.1;239.192.20.1:5540");
    REQUIRE(
        Endpoint::getMulticastEndpoint(Definitions::TransportType::UDP, "lo", "239.192.20.1", 5540)
        == "udp://lo;239.192.20.1:5540");
    REQUIRE(Endpoint::getMulticastEndpoint(Definitions::TransportType::UDP, "", "239.192.20.1", 5540)
            == "udp://239.192.20.1:5540");

    // check PGM and EPGM with the address of the interface
    REQUIRE(Endpoint::getMulticastEndpoint(Definitions::TransportType::EPGM,
                                           "127.0.0.1",
                                           "239.192.20.3",
                                           5546)
            == "epgm://127.0.0.1;239.192.20.3:5546");
    REQUIRE(Endpoint::getMulticastEndpoint(Definitions::TransportType::PGM,
                                           "10.9.0.1",
                                           "239.192.20.3",
                                           5546)
            == "pgm://10.9.0.1;239.192.20.3:5546");
}

TEST_CASE_METHOD(TestEndpoint,
                 "Multicast endpoints of PGM refuse an interface name and other transports",
                 "[Endpoint][getMulticastEndpoint]")
{
    // check the interfaces that the builder refuses
    REQUIRE(
        Endpoint::getMulticastEndpoint(Definitions::TransportType::EPGM, "lo", "239.192.20.3", 5546)
            .empty());
    REQUIRE(Endpoint::getMulticastEndpoint(Definitions::TransportType::PGM, "", "239.192.20.3", 5546)
                .empty());
    REQUIRE(Endpoint::getMulticastEndpoint(Definitions::TransportType::EPGM,
                                           "127.0.0.256",
                                           "239.192.20.3",
                                           5546)
                .empty());

    // check the transports that have no such endpoint
    REQUIRE(Endpoint::getMulticastEndpoint(Definitions::TransportType::TCP,
                                           "127.0.0.1",
                                           "239.192.20.1",
                                           5540)
                .empty());
    REQUIRE(
        Endpoint::getMulticastEndpoint(Definitions::TransportType::NORM, "lo", "239.192.20.4", 5547)
            .empty());
}

TEST_CASE_METHOD(TestEndpoint,
                 "NORM endpoints put the node id before the interface",
                 "[Endpoint][getNormEndpoint]")
{
    // check a node id, node id zero and an endpoint without an interface
    REQUIRE(Endpoint::getNormEndpoint(7, "lo", "239.192.20.4", 5547)
            == "norm://7,lo;239.192.20.4:5547");
    REQUIRE(Endpoint::getNormEndpoint(0, "lo", "239.192.20.4", 5547)
            == "norm://lo;239.192.20.4:5547");
    REQUIRE(Endpoint::getNormEndpoint(0, "", "239.192.20.4", 5547) == "norm://239.192.20.4:5547");
}

TEST_CASE_METHOD(TestEndpoint,
                 "Multicast endpoint check accepts every multicast transport with a group",
                 "[Endpoint][isMulticastEndpoint]")
{
    // check the built endpoints
    REQUIRE(Endpoint::isMulticastEndpoint(
        Endpoint::getMulticastEndpoint(Definitions::TransportType::UDP,
                                       "127.0.0.1",
                                       "239.192.20.1",
                                       5540)));
    REQUIRE(Endpoint::isMulticastEndpoint(
        Endpoint::getMulticastEndpoint(Definitions::TransportType::EPGM,
                                       "127.0.0.1",
                                       "239.192.20.3",
                                       5546)));
    REQUIRE(Endpoint::isMulticastEndpoint(Endpoint::getNormEndpoint(7, "lo", "239.192.20.4", 5547)));

    // check the edges of 224.0.0.0/4 and the forms without an interface
    REQUIRE(Endpoint::isMulticastEndpoint("udp://224.0.0.1:5540"));
    REQUIRE(Endpoint::isMulticastEndpoint("udp://239.255.255.255:5540"));
    REQUIRE(Endpoint::isMulticastEndpoint("norm://7,239.192.20.4:5547"));
    REQUIRE(Endpoint::isMulticastEndpoint("pgm://10.9.0.1;239.192.20.3:65535"));
}

TEST_CASE_METHOD(TestEndpoint,
                 "Multicast endpoint check rejects unicast and broken endpoints",
                 "[Endpoint][isMulticastEndpoint]")
{
    // check unicast groups and the edges outside 224.0.0.0/4
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint("udp://127.0.0.1:5541"));
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint("udp://223.255.255.255:5540"));
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint("udp://240.0.0.1:5540"));
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint("udp://*:5540"));

    // check broken groups and ports
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint("udp://239.192.20:5540"));
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint("udp://239.192.20.1.1:5540"));
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint("udp://239.192.20.256:5540"));
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint("udp://239.192.20.1:0"));
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint("udp://239.192.20.1:65536"));
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint("udp://239.192.20.1"));

    // check the transports that do not multicast
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint("tcp://239.192.20.1:5540"));
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint("ws://239.192.20.1:5540"));
    REQUIRE_FALSE(Endpoint::isMulticastEndpoint(""));
}

TEST_CASE_METHOD(TestEndpoint,
                 "Transport of an endpoint follows its scheme",
                 "[Endpoint][getTransportType]")
{
    // check every scheme of libzmq 4.3.5
    REQUIRE(Endpoint::getTransportType("tcp://127.0.0.1:5555") == Definitions::TransportType::TCP);
    REQUIRE(Endpoint::getTransportType("inproc://workers") == Definitions::TransportType::INPROC);
    REQUIRE(Endpoint::getTransportType("ipc:///tmp/netcom.ipc") == Definitions::TransportType::IPC);
    REQUIRE(Endpoint::getTransportType("udp://127.0.0.1:5541") == Definitions::TransportType::UDP);
    REQUIRE(Endpoint::getTransportType("pgm://10.9.0.1;239.192.20.3:5546")
            == Definitions::TransportType::PGM);
    REQUIRE(Endpoint::getTransportType("epgm://127.0.0.1;239.192.20.3:5546")
            == Definitions::TransportType::EPGM);
    REQUIRE(Endpoint::getTransportType("norm://7,lo;239.192.20.4:5547")
            == Definitions::TransportType::NORM);
    REQUIRE(Endpoint::getTransportType("ws://127.0.0.1:5549/netcom")
            == Definitions::TransportType::WS);
    REQUIRE(Endpoint::getTransportType("wss://localhost:5551/netcom")
            == Definitions::TransportType::WSS);
    REQUIRE(Endpoint::getTransportType("tipc://{5552,0,0}") == Definitions::TransportType::TIPC);
    REQUIRE(Endpoint::getTransportType("vmci://1:5552") == Definitions::TransportType::VMCI);

    // check schemes that libzmq 4.3.5 does not know
    REQUIRE(Endpoint::getTransportType("vsock://1:5552") == Definitions::TransportType::UNKNOWN);
    REQUIRE(Endpoint::getTransportType("TCP://127.0.0.1:5555")
            == Definitions::TransportType::UNKNOWN);
    REQUIRE(Endpoint::getTransportType("127.0.0.1:5555") == Definitions::TransportType::UNKNOWN);
}

TEST_CASE_METHOD(TestEndpoint,
                 "WebSocket endpoints join the address, the port and the path",
                 "[Endpoint][getWebSocketEndpoint]")
{
    // check the path, the endpoint without a path and an IPv6 address
    REQUIRE(Endpoint::getWebSocketEndpoint("127.0.0.1", 5549, "/netcom")
            == "ws://127.0.0.1:5549/netcom");
    REQUIRE(Endpoint::getWebSocketEndpoint("127.0.0.1", 5549, "") == "ws://127.0.0.1:5549");
    REQUIRE(Endpoint::getWebSocketEndpoint("::1", 5550, "/fleet") == "ws://[::1]:5550/fleet");

    // check the endpoints over TLS, named by the host of the certificate
    REQUIRE(Endpoint::getSecureWebSocketEndpoint("localhost", 5551, "/netcom")
            == "wss://localhost:5551/netcom");

    // check that a path without its slash is refused
    REQUIRE(Endpoint::getWebSocketEndpoint("127.0.0.1", 5549, "netcom").empty());
    REQUIRE(Endpoint::getSecureWebSocketEndpoint("localhost", 5551, "netcom").empty());
}

TEST_CASE_METHOD(TestEndpoint,
                 "WebSocket endpoint check accepts a host, a port and a path",
                 "[Endpoint][isWebSocketEndpoint]")
{
    // check the built endpoints and the forms that libzmq accepts
    REQUIRE(Endpoint::isWebSocketEndpoint(
        Endpoint::getWebSocketEndpoint("127.0.0.1", 5549, "/netcom")));
    REQUIRE(Endpoint::isWebSocketEndpoint(
        Endpoint::getSecureWebSocketEndpoint("localhost", 5551, "/netcom")));
    REQUIRE(Endpoint::isWebSocketEndpoint("ws://127.0.0.1:5549"));
    REQUIRE(Endpoint::isWebSocketEndpoint("ws://127.0.0.1:*"));
    REQUIRE(Endpoint::isWebSocketEndpoint("ws://[::1]:5550/fleet/live"));

    // check broken hosts, ports and other schemes
    REQUIRE_FALSE(Endpoint::isWebSocketEndpoint("ws://127.0.0.1/netcom"));
    REQUIRE_FALSE(Endpoint::isWebSocketEndpoint("ws://:5549/netcom"));
    REQUIRE_FALSE(Endpoint::isWebSocketEndpoint("ws://127.0.0.1:0/netcom"));
    REQUIRE_FALSE(Endpoint::isWebSocketEndpoint("ws://127.0.0.1:65536"));
    REQUIRE_FALSE(Endpoint::isWebSocketEndpoint("ws://127.0.0.1:55x9"));
    REQUIRE_FALSE(Endpoint::isWebSocketEndpoint("http://127.0.0.1:5549/netcom"));
    REQUIRE_FALSE(Endpoint::isWebSocketEndpoint("tcp://127.0.0.1:5549"));
    REQUIRE_FALSE(Endpoint::isWebSocketEndpoint(""));
}

TEST_CASE_METHOD(TestEndpoint,
                 "Source TCP endpoint names the source and the target separated by a semicolon",
                 "[Endpoint][getSourceTcpEndpoint]")
{
    // the scheme stands once, an IPv6 source and target are bracketed
    REQUIRE(Endpoint::getSourceTcpEndpoint("127.0.0.2", 0, "127.0.0.1", 5553)
            == "tcp://127.0.0.2:0;127.0.0.1:5553");
    REQUIRE(Endpoint::getSourceTcpEndpoint("10.9.0.1", 40001, "10.9.0.2", 5553)
            == "tcp://10.9.0.1:40001;10.9.0.2:5553");
    REQUIRE(Endpoint::getSourceTcpEndpoint("::1", 0, "::1", 5553) == "tcp://[::1]:0;[::1]:5553");
    REQUIRE(Endpoint::getTransportType(
                Endpoint::getSourceTcpEndpoint("127.0.0.2", 0, "127.0.0.1", 5553))
            == Definitions::TransportType::TCP);
}

TEST_CASE_METHOD(TestEndpoint,
                 "Abstract ipc endpoint puts the name behind an at sign",
                 "[Endpoint][getAbstractIpcEndpoint]")
{
    // the at sign names the abstract namespace of Linux, the transport stays ipc
    REQUIRE(Endpoint::getAbstractIpcEndpoint("netcom-abstract") == "ipc://@netcom-abstract");
    REQUIRE(Endpoint::getTransportType(Endpoint::getAbstractIpcEndpoint("netcom-abstract"))
            == Definitions::TransportType::IPC);
}

TEST_CASE_METHOD(TestEndpoint,
                 "VMCI endpoint names a context id and a port, the wildcard context as a star",
                 "[Endpoint][getVmciEndpoint]")
{
    // check the local context, the wildcard context and a guest context
    REQUIRE(Endpoint::getVmciEndpoint(Definitions::VMCI_LOCAL_CONTEXT_ID, 5552) == "vmci://1:5552");
    REQUIRE(Endpoint::getVmciEndpoint(Definitions::VMCI_ANY_CONTEXT_ID, 5552) == "vmci://*:5552");
    REQUIRE(Endpoint::getVmciEndpoint(3, 70000) == "vmci://3:70000");
    REQUIRE(Endpoint::getTransportType(Endpoint::getVmciEndpoint(1, 5552))
            == Definitions::TransportType::VMCI);
}

TEST_CASE_METHOD(TestEndpoint,
                 "TIPC endpoint names a service range to bind and a service instance to connect",
                 "[Endpoint][getTipcEndpoint]")
{
    // check the range of a server and the instance of a client
    REQUIRE(Endpoint::getTipcEndpoint(5552, 0, 0) == "tipc://{5552,0,0}");
    REQUIRE(Endpoint::getTipcEndpoint(5552, 1, 9) == "tipc://{5552,1,9}");
    REQUIRE(Endpoint::getTipcEndpoint(5552, 0) == "tipc://{5552,0}@0.0.0");
    REQUIRE(Endpoint::getTransportType(Endpoint::getTipcEndpoint(5552, 0))
            == Definitions::TransportType::TIPC);

    // check the reserved types and an empty range, which libzmq refuses
    REQUIRE(Endpoint::getTipcEndpoint(Definitions::TIPC_RESERVED_TYPE_COUNT, 0, 0)
            == "tipc://{64,0,0}");
    REQUIRE(Endpoint::getTipcEndpoint(Definitions::TIPC_RESERVED_TYPE_COUNT - 1, 0, 0).empty());
    REQUIRE(Endpoint::getTipcEndpoint(Definitions::TIPC_RESERVED_TYPE_COUNT, 0).empty());
    REQUIRE(Endpoint::getTipcEndpoint(5552, 9, 1).empty());
}
