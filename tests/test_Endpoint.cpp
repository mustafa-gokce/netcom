#include <cstdint>
#include <string>

#include <catch2/catch_all.hpp>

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
