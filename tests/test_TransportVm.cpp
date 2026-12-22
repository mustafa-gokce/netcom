#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Capability.h"

namespace {

/*
 * Get true when a request of the client reaches the server and its reply comes back.
 */
[[nodiscard]] bool isRoundTripDone(zmq::socket_t &client, zmq::socket_t &server)
{
    // a client that found no server keeps the request queued
    static constexpr std::chrono::milliseconds receiveTimeout = std::chrono::milliseconds(2000);
    server.set(zmq::sockopt::rcvtimeo, static_cast<int>(receiveTimeout.count()));
    client.set(zmq::sockopt::rcvtimeo, static_cast<int>(receiveTimeout.count()));
    REQUIRE(client.send(zmq::str_buffer("ping")).has_value());
    zmq::message_t message;
    if (!server.recv(message).has_value() || message.to_string() != "ping") {
        return false;
    }
    REQUIRE(server.send(zmq::str_buffer("pong")).has_value());
    return client.recv(message).has_value() && message.to_string() == "pong";
}

} // namespace

class TestTransportVm
{
public:
    /*
     * Transports of virtual machines test fixture.
     */
    TestTransportVm()
        : context(netcom::Settings::IO_THREAD_COUNT)
        , server(context, zmq::socket_type::rep)
        , client(context, zmq::socket_type::req)
    {
        // close without waiting for queued requests
        server.set(zmq::sockopt::linger, 0);
        client.set(zmq::sockopt::linger, 0);
    }
    ~TestTransportVm() = default;

    // delete copy and move operators
    TestTransportVm(const TestTransportVm &other) = delete;
    TestTransportVm &operator=(const TestTransportVm &other) = delete;
    TestTransportVm(TestTransportVm &&other) noexcept = delete;
    TestTransportVm &operator=(TestTransportVm &&other) noexcept = delete;

    zmq::context_t context; // context of the sockets
    zmq::socket_t server;   // REP that binds
    zmq::socket_t client;   // REQ that connects
};

TEST_CASE_METHOD(TestTransportVm,
                 "Linked libzmq has the VMCI transport in the VMCI test build",
                 "[TransportVm][testCapability]")
{
    // check the transport of the build
    REQUIRE(zmq_has("vmci") == NETCOM_TEST_EXPECTED_VMCI);
    REQUIRE(netcom::Capability::getCapabilityReport().vmciAvailable
            == static_cast<bool>(NETCOM_TEST_EXPECTED_VMCI));
}

TEST_CASE_METHOD(TestTransportVm,
                 "Request and reply travel over vmci to the context id of the local host",
                 "[TransportVm][testVmciRoundTrip]")
{
    // the VMware header finds the vsock family with a datagram socket, without one the bind fails
    const std::string bindEndpoint
        = netcom::Endpoint::getVmciEndpoint(netcom::Definitions::VMCI_ANY_CONTEXT_ID,
                                            netcom::Settings::VM_TRANSPORT_PORT);
    if (zmq_bind(server.handle(), bindEndpoint.c_str()) != 0) {
        const int bindError = zmq_errno();
        SKIP("no vsock family without a datagram vsock transport, the bind failed with errno "
             + std::to_string(bindError));
    }
    REQUIRE(server.get(zmq::sockopt::last_endpoint) == bindEndpoint);

    // context id 1 is the local host, vsock_loopback carries it
    client.connect(netcom::Endpoint::getVmciEndpoint(netcom::Definitions::VMCI_LOCAL_CONTEXT_ID,
                                                     netcom::Settings::VM_TRANSPORT_PORT));
    REQUIRE(isRoundTripDone(client, server));
}

TEST_CASE_METHOD(
    TestTransportVm,
    "VMCI bind on the wildcard port gets a port of 32 bits, a message has no Peer-Address",
    "[TransportVm][testVmciWildcard]")
{
    // the wildcard port of AF_VSOCK is any free port of 32 bits
    const std::string wildcardEndpoint = std::string(netcom::Definitions::VMCI_ENDPOINT_PREFIX)
                                         + "*:" + std::string(netcom::Definitions::WILDCARD_PORT);
    if (zmq_bind(server.handle(), wildcardEndpoint.c_str()) != 0) {
        const int bindError = zmq_errno();
        SKIP("no vsock family without a datagram vsock transport, the bind failed with errno "
             + std::to_string(bindError));
    }
    const std::string endpoint = server.get(zmq::sockopt::last_endpoint);
    const std::string port = endpoint.substr(endpoint.rfind(':') + 1);
    REQUIRE_FALSE(port.empty());
    REQUIRE(std::all_of(port.begin(), port.end(), [](const char character) {
        return character >= '0' && character <= '9';
    }));

    // the request carries no Peer-Address, libzmq reads none from a vsock address
    client.connect(netcom::Endpoint::getVmciEndpoint(netcom::Definitions::VMCI_LOCAL_CONTEXT_ID,
                                                     static_cast<uint32_t>(std::stoul(port))));
    static constexpr std::chrono::milliseconds receiveTimeout = std::chrono::milliseconds(2000);
    server.set(zmq::sockopt::rcvtimeo, static_cast<int>(receiveTimeout.count()));
    REQUIRE(client.send(zmq::str_buffer("ping")).has_value());
    zmq::message_t message;
    REQUIRE(server.recv(message).has_value());
    REQUIRE(zmq_msg_gets(message.handle(), netcom::Definitions::PEER_ADDRESS_PROPERTY.data())
            == nullptr);
}

TEST_CASE_METHOD(TestTransportVm,
                 "VMCI options take 64 bit sizes and an int timeout and can not be read back",
                 "[TransportVm][testVmciOptions]")
{
    // a build without VMCI refuses every VMCI option
    if (NETCOM_TEST_EXPECTED_VMCI == 0) {
        SKIP("this build has no vmci");
    }

    // the three buffer sizes are 64 bit numbers, an int is refused
    static constexpr uint64_t bufferSize = 262144;
    static constexpr int connectTimeout = 500;
    const std::vector<int> sizeOptions = {ZMQ_VMCI_BUFFER_SIZE,
                                          ZMQ_VMCI_BUFFER_MIN_SIZE,
                                          ZMQ_VMCI_BUFFER_MAX_SIZE};
    REQUIRE(std::all_of(sizeOptions.begin(), sizeOptions.end(), [this](const int option) {
        const int smallSize = static_cast<int>(bufferSize);
        return zmq_setsockopt(client.handle(), option, &bufferSize, sizeof(bufferSize)) == 0
               && zmq_setsockopt(client.handle(), option, &smallSize, sizeof(smallSize)) == -1
               && zmq_errno() == EINVAL;
    }));
    REQUIRE(zmq_setsockopt(client.handle(),
                           ZMQ_VMCI_CONNECT_TIMEOUT,
                           &connectTimeout,
                           sizeof(connectTimeout))
            == 0);

    // none of the four options can be read back
    std::vector<int> options = sizeOptions;
    options.push_back(ZMQ_VMCI_CONNECT_TIMEOUT);
    REQUIRE(std::all_of(options.begin(), options.end(), [this](const int option) {
        uint64_t value = 0;
        size_t valueSize = sizeof(value);
        return zmq_getsockopt(client.handle(), option, &value, &valueSize) == -1
               && zmq_errno() == EINVAL;
    }));
}

TEST_CASE_METHOD(TestTransportVm,
                 "Request over TIPC reaches a service name looked up on any node",
                 "[TransportVm][testTipc]")
{
    // a build host without linux/tipc.h has no tipc
    if (zmq_has("tipc") == 0) {
        SKIP("this build has no tipc");
    }

    // without the module the kernel has no AF_TIPC
    const std::string bindEndpoint
        = netcom::Endpoint::getTipcEndpoint(netcom::Settings::VM_TRANSPORT_PORT, 0, 0);
    if (zmq_bind(server.handle(), bindEndpoint.c_str()) != 0) {
        REQUIRE(zmq_errno() == EAFNOSUPPORT);
        SKIP("the tipc module is not loaded, the bind failed with EAFNOSUPPORT");
    }

    // last_endpoint names the port id of the socket, not the service range
    const std::string lastEndpoint = server.get(zmq::sockopt::last_endpoint);
    REQUIRE(lastEndpoint.rfind(std::string(netcom::Definitions::TIPC_ENDPOINT_PREFIX) + "<", 0)
            == static_cast<size_t>(0));

    // a client that looks the name up on any node reaches the server
    client.connect(netcom::Endpoint::getTipcEndpoint(netcom::Settings::VM_TRANSPORT_PORT, 0));
    REQUIRE(isRoundTripDone(client, server));
}

TEST_CASE_METHOD(TestTransportVm,
                 "TIPC client without a domain looks in 1.0.0, finds no server and connects again",
                 "[TransportVm][testTipcDefaultDomain]")
{
    // a build host without linux/tipc.h has no tipc
    if (zmq_has("tipc") == 0) {
        SKIP("this build has no tipc");
    }
    const std::string bindEndpoint
        = netcom::Endpoint::getTipcEndpoint(netcom::Settings::VM_TRANSPORT_PORT, 0, 0);
    if (zmq_bind(server.handle(), bindEndpoint.c_str()) != 0) {
        REQUIRE(zmq_errno() == EAFNOSUPPORT);
        SKIP("the tipc module is not loaded, the bind failed with EAFNOSUPPORT");
    }

    // libzmq fills in the domain 1.0.0, a node without an address of that zone finds nothing there
    const std::string monitorEndpoint = netcom::TestSupport::getUniqueInprocEndpoint(
        "tipc.monitor");
    REQUIRE(zmq_socket_monitor(client.handle(), monitorEndpoint.c_str(), ZMQ_EVENT_ALL) == 0);
    zmq::socket_t monitorSocket(context, zmq::socket_type::pair);
    monitorSocket.set(zmq::sockopt::linger, 0);
    monitorSocket.connect(monitorEndpoint);
    const std::string connectEndpoint = std::string(netcom::Definitions::TIPC_ENDPOINT_PREFIX) + "{"
                                        + std::to_string(netcom::Settings::VM_TRANSPORT_PORT)
                                        + ",0}";
    client.connect(connectEndpoint);
    REQUIRE(
        netcom::TestSupport::waitForEvent(monitorSocket,
                                          netcom::Definitions::SocketEventType::CONNECT_RETRIED));
    REQUIRE(zmq_socket_monitor(client.handle(), nullptr, 0) == 0);
}
