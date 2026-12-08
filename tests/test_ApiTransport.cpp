#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

class TestApiTransport
{
public:
    /*
     * ZeroMQ transport API test fixture.
     */
    TestApiTransport()
    {
        // initialize context
        this->context.reset(new zmq::context_t());
    }
    ~TestApiTransport()
    {
        // close context (every socket of a test is closed before)
        this->context.reset(nullptr);
    }

    /*
     * Open a socket of the type that drops unsent messages at close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const zmq::socket_type socketType)
    {
        // open the socket with a linger of zero
        zmq::socket_t socket(*this->context, socketType);
        socket.set(zmq::sockopt::linger, 0);

        // expose the socket
        return socket;
    }

    /*
     * Get the endpoint that a socket bound last, with the port that the system picked for a wildcard.
     */
    [[nodiscard]] static std::string getBoundEndpoint(zmq::socket_t &socket)
    {
        // expose the last endpoint of the socket
        return socket.get(zmq::sockopt::last_endpoint);
    }

    /*
     * Get the port of a TCP endpoint, zero when the text has no port.
     */
    [[nodiscard]] static uint16_t getPort(const std::string &endpoint)
    {
        // the port follows the last colon
        const size_t colonPosition = endpoint.rfind(':');
        if (colonPosition == std::string::npos) {
            return 0;
        }

        // the port must be a number
        const std::string portText = endpoint.substr(colonPosition + 1);
        if (portText.empty() || portText.find_first_not_of("0123456789") != std::string::npos) {
            return 0;
        }

        // expose the port
        return static_cast<uint16_t>(std::stoul(portText));
    }

    /*
     * Send one text over a socket and receive it on another one.
     * Get the received text, empty when nothing arrives in time.
     */
    [[nodiscard]] static std::string sendAndReceive(zmq::socket_t &sender,
                                                    zmq::socket_t &receiver,
                                                    const std::string &text)
    {
        // send the text
        if (!sender.send(zmq::buffer(text), zmq::send_flags::dontwait).has_value()) {
            return std::string();
        }

        // wait for the text
        zmq::message_t message;
        const bool received = TestSupport::waitFor([&receiver, &message]() {
            return receiver.recv(message, zmq::recv_flags::dontwait).has_value();
        });
        if (!received) {
            return std::string();
        }

        // expose the text
        return message.to_string();
    }

    /*
     * Get a name that no other process of the machine uses for an abstract inter-process endpoint.
     */
    [[nodiscard]] static std::string getUniqueIpcEndpoint()
    {
        // the clock makes the name unique over processes, the counter of the support over sockets
        const int64_t clockTicks = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::string name = TestSupport::getUniqueInprocEndpoint("ipc");
        return Endpoint::getIpcEndpoint("@netcom-" + std::to_string(clockTicks) + "-"
                                        + name.substr(name.rfind('-') + 1));
    }

    // delete copy and move operators
    TestApiTransport(const TestApiTransport &other) = delete;
    TestApiTransport &operator=(const TestApiTransport &other) = delete;
    TestApiTransport(TestApiTransport &&other) noexcept = delete;
    TestApiTransport &operator=(TestApiTransport &&other) noexcept = delete;

protected:
    std::unique_ptr<zmq::context_t> context; // context of the sockets of the case
};

TEST_CASE_METHOD(TestApiTransport,
                 "In-process endpoint connects sockets of one context in both orders",
                 "[ApiTransport][testInproc]")
{
    // bind first, then connect
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("inproc");
    puller.bind(endpoint);
    pusher.connect(endpoint);
    REQUIRE(sendAndReceive(pusher, puller, "bind first") == "bind first");

    // the endpoint name is the whole address, the last endpoint returns it as it was given
    REQUIRE(getBoundEndpoint(puller) == endpoint);
    REQUIRE(Endpoint::isInprocEndpoint(endpoint));
}

TEST_CASE_METHOD(TestApiTransport,
                 "In-process connect before bind queues the message until the bind",
                 "[ApiTransport][testInprocConnectBeforeBind]")
{
    // connect first, the endpoint does not exist yet
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("connect-before-bind");
    pusher.connect(endpoint);

    // the message waits in the pipe that the connect created
    REQUIRE(pusher.send(zmq::buffer(std::string("early")), zmq::send_flags::dontwait).has_value());

    // the bind completes the connection and the message arrives
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    puller.bind(endpoint);
    zmq::message_t message;
    REQUIRE(TestSupport::waitFor([&puller, &message]() {
        return puller.recv(message, zmq::recv_flags::dontwait).has_value();
    }));
    REQUIRE(message.to_string() == "early");
}

TEST_CASE_METHOD(TestApiTransport,
                 "In-process names belong to one context and one socket binds a name once",
                 "[ApiTransport][testInprocScope]")
{
    // the same name binds in two contexts
    zmq::context_t otherContext;
    zmq::socket_t first = openSocket(zmq::socket_type::pull);
    zmq::socket_t second(otherContext, zmq::socket_type::pull);
    second.set(zmq::sockopt::linger, 0);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("scope");
    REQUIRE(zmq_bind(first.handle(), endpoint.c_str()) == 0);
    REQUIRE(zmq_bind(second.handle(), endpoint.c_str()) == 0);

    // the same name does not bind twice in one context, neither on the same socket nor on another one
    REQUIRE(zmq_bind(first.handle(), endpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == EADDRINUSE);
    zmq::socket_t third = openSocket(zmq::socket_type::pull);
    REQUIRE(zmq_bind(third.handle(), endpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == EADDRINUSE);

    // an empty name is no endpoint
    REQUIRE(zmq_bind(third.handle(), "inproc://") == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestApiTransport,
                 "TCP wildcard bind picks a free port that the last endpoint tells",
                 "[ApiTransport][testTcpWildcard]")
{
    // bind the wildcard port of the loopback address
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    puller.bind(TestSupport::getWildcardEndpoint());
    const std::string endpoint = getBoundEndpoint(puller);

    // the endpoint names the address and a real port
    REQUIRE(Endpoint::isTcpEndpoint(endpoint));
    REQUIRE(endpoint.find("tcp://" + std::string(Settings::LOOPBACK_ADDRESS) + ":")
            == static_cast<size_t>(0));
    REQUIRE(getPort(endpoint) > 0);
    REQUIRE(Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, getPort(endpoint)) == endpoint);

    // a second wildcard bind gets another port
    zmq::socket_t otherPuller = openSocket(zmq::socket_type::pull);
    otherPuller.bind(TestSupport::getWildcardEndpoint());
    REQUIRE_FALSE(getPort(getBoundEndpoint(otherPuller)) == getPort(endpoint));

    // a client connects to the endpoint that the last endpoint gave
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    pusher.connect(endpoint);
    REQUIRE(sendAndReceive(pusher, puller, "over tcp") == "over tcp");
}

TEST_CASE_METHOD(TestApiTransport,
                 "Port zero binds like the wildcard port and the last endpoint tells the port",
                 "[ApiTransport][testTcpPortZero]")
{
    // port zero is a wildcard port as well (tests bind the loopback address only, never every interface)
    zmq::socket_t zeroPuller = openSocket(zmq::socket_type::pull);
    zeroPuller.bind(Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, 0));
    const std::string endpoint = getBoundEndpoint(zeroPuller);
    REQUIRE(getPort(endpoint) > 0);

    // a client reaches the port that the last endpoint told
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    pusher.connect(endpoint);
    REQUIRE(sendAndReceive(pusher, zeroPuller, "port zero") == "port zero");
}

TEST_CASE_METHOD(TestApiTransport,
                 "TCP connect before bind delivers when the server appears",
                 "[ApiTransport][testTcpConnectBeforeBind]")
{
    // learn a free port and give it back (the end of its context is the point at which the listener is gone)
    std::string endpoint;
    {
        zmq::context_t reservationContext;
        zmq::socket_t reservation(reservationContext, zmq::socket_type::pull);
        reservation.set(zmq::sockopt::linger, 0);
        reservation.bind(TestSupport::getWildcardEndpoint());
        endpoint = getBoundEndpoint(reservation);
        reservation.close();
        reservationContext.close();
    }

    // connect to the port that nobody serves, the connect call succeeds at once and the message queues
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    pusher.connect(endpoint);
    REQUIRE(pusher.send(zmq::buffer(std::string("waiting")), zmq::send_flags::dontwait).has_value());

    // the server appears on the same port and the client connects by its retry
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    puller.set(zmq::sockopt::rcvtimeo, static_cast<int>(Settings::TEST_WAIT_TIMEOUT_MSEC.count()));
    puller.bind(endpoint);
    zmq::message_t message;
    const zmq::recv_result_t result = puller.recv(message, zmq::recv_flags::none);
    REQUIRE(result.has_value());
    REQUIRE(message.to_string() == "waiting");
}

TEST_CASE_METHOD(TestApiTransport,
                 "Bind and connect fail with the error number of the reason",
                 "[ApiTransport][testBindErrors]")
{
    // an address that a socket holds does not bind a second time
    zmq::socket_t holder = openSocket(zmq::socket_type::pull);
    holder.bind(TestSupport::getWildcardEndpoint());
    const std::string endpoint = getBoundEndpoint(holder);
    zmq::socket_t rival = openSocket(zmq::socket_type::pull);
    REQUIRE(zmq_bind(rival.handle(), endpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == EADDRINUSE);

    // an address that is not on this computer does not bind (a documentation address, never assigned)
    REQUIRE(zmq_bind(rival.handle(), "tcp://192.0.2.1:*") == -1);
    REQUIRE(zmq_errno() == EADDRNOTAVAIL);

    // text that is no endpoint, a missing port and a missing scheme are invalid arguments
    REQUIRE(zmq_bind(rival.handle(), "nonsense") == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_bind(rival.handle(), "tcp://127.0.0.1") == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_bind(rival.handle(), "") == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_connect(rival.handle(), "nonsense") == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // a wildcard port cannot be connected to
    REQUIRE(zmq_connect(rival.handle(), "tcp://127.0.0.1:*") == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // an unknown scheme is an unsupported protocol
    REQUIRE(zmq_bind(rival.handle(), "foo://bar") == -1);
    REQUIRE(zmq_errno() == EPROTONOSUPPORT);
    REQUIRE(zmq_connect(rival.handle(), "foo://bar") == -1);
    REQUIRE(zmq_errno() == EPROTONOSUPPORT);
}

TEST_CASE_METHOD(TestApiTransport,
                 "Transports that this build lacks are refused with EPROTONOSUPPORT",
                 "[ApiTransport][testUnsupportedTransports]")
{
    // the multicast, VMware and WebSocket transports are not built into the library (the protocol is checked first)
    std::vector<std::string> endpoints;
    endpoints.push_back("pgm://eth0;239.0.0.1:*");
    endpoints.push_back("epgm://eth0;239.0.0.1:*");
    endpoints.push_back("norm://239.0.0.1:*");
    endpoints.push_back("vmci://*:*");
    endpoints.push_back("ws://127.0.0.1:*");
    endpoints.push_back("wss://127.0.0.1:*");
    zmq::socket_t socket = openSocket(zmq::socket_type::pull);
    std::for_each(endpoints.cbegin(), endpoints.cend(), [&socket](const std::string &endpoint) {
        CAPTURE(endpoint);
        REQUIRE(zmq_bind(socket.handle(), endpoint.c_str()) == -1);
        REQUIRE(zmq_errno() == EPROTONOSUPPORT);
        REQUIRE(zmq_connect(socket.handle(), endpoint.c_str()) == -1);
        REQUIRE(zmq_errno() == EPROTONOSUPPORT);
    });

    // the datagram transport belongs to the draft sockets, so this socket type is not compatible
    REQUIRE(zmq_bind(socket.handle(), "udp://127.0.0.1:*") == -1);
    REQUIRE(zmq_errno() == ENOCOMPATPROTO);
}

TEST_CASE_METHOD(TestApiTransport,
                 "DNS names work on connect and a name that does not resolve fails on bind only",
                 "[ApiTransport][testDnsNames]")
{
    // bind with the name localhost, libzmq 4.3.5 resolves names on bind as well
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    puller.bind("tcp://localhost:*");
    const std::string endpoint = getBoundEndpoint(puller);
    REQUIRE(Endpoint::isTcpEndpoint(endpoint));

    // connect with the name, the client resolves it when it connects
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    pusher.connect(Endpoint::getTcpEndpoint("localhost", getPort(endpoint)));
    REQUIRE(sendAndReceive(pusher, puller, "by name") == "by name");

    // a name that never resolves fails on bind with ENODEV, a connect to it only retries later
    const std::string unresolvedEndpoint = Endpoint::getTcpEndpoint("no-such-host.invalid",
                                                                    getPort(endpoint));
    zmq::socket_t unresolved = openSocket(zmq::socket_type::pull);
    REQUIRE(zmq_bind(unresolved.handle(), unresolvedEndpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == ENODEV);
    zmq::socket_t lonelyPusher = openSocket(zmq::socket_type::push);
    REQUIRE(zmq_connect(lonelyPusher.handle(), unresolvedEndpoint.c_str()) == 0);
}

TEST_CASE_METHOD(TestApiTransport,
                 "Unbind and disconnect end the endpoint and refuse an endpoint they do not know",
                 "[ApiTransport][testUnbindDisconnect]")
{
    // bind and unbind an in-process endpoint, then bind it again
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("unbind");
    REQUIRE(zmq_bind(puller.handle(), endpoint.c_str()) == 0);
    REQUIRE(zmq_unbind(puller.handle(), endpoint.c_str()) == 0);
    REQUIRE(zmq_bind(puller.handle(), endpoint.c_str()) == 0);

    // an endpoint that was never bound is unknown
    REQUIRE(zmq_unbind(puller.handle(), "inproc://never-bound") == -1);
    REQUIRE(zmq_errno() == ENOENT);

    // connect and disconnect, the second disconnect does not know the endpoint any more
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    pusher.connect(endpoint);
    REQUIRE(zmq_disconnect(pusher.handle(), endpoint.c_str()) == 0);
    REQUIRE(zmq_disconnect(pusher.handle(), endpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == ENOENT);

    // after the disconnect the pusher has no peer, a send that must not block fails
    REQUIRE_FALSE(
        pusher.send(zmq::buffer(std::string("none")), zmq::send_flags::dontwait).has_value());

    // connect again and the message flows
    pusher.connect(endpoint);
    REQUIRE(sendAndReceive(pusher, puller, "again") == "again");

    // cppzmq takes the endpoint as a string too
    pusher.disconnect(endpoint);
    puller.unbind(endpoint);
}

TEST_CASE_METHOD(TestApiTransport,
                 "Unbind of a TCP wildcard endpoint needs the endpoint that the last endpoint told",
                 "[ApiTransport][testUnbindWildcard]")
{
    // bind a wildcard port
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    puller.bind(TestSupport::getWildcardEndpoint());
    const std::string endpoint = getBoundEndpoint(puller);

    // the wildcard text is no bound endpoint, the resolved one is
    REQUIRE(zmq_unbind(puller.handle(), TestSupport::getWildcardEndpoint().c_str()) == -1);
    REQUIRE(zmq_unbind(puller.handle(), endpoint.c_str()) == 0);

    // the port is free again, as soon as the I/O thread closed the listener
    zmq::socket_t other = openSocket(zmq::socket_type::pull);
    REQUIRE(TestSupport::waitFor(
        [&other, &endpoint]() { return zmq_bind(other.handle(), endpoint.c_str()) == 0; }));
}

TEST_CASE_METHOD(TestApiTransport,
                 "One socket binds several endpoints and connects to several servers",
                 "[ApiTransport][testManyEndpoints]")
{
    // a puller that listens on an in-process and on a TCP endpoint
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    const std::string inprocEndpoint = TestSupport::getUniqueInprocEndpoint("many");
    puller.bind(inprocEndpoint);
    puller.bind(TestSupport::getWildcardEndpoint());
    const std::string tcpEndpoint = getBoundEndpoint(puller);

    // a pusher that sends to both
    zmq::socket_t inprocPusher = openSocket(zmq::socket_type::push);
    zmq::socket_t tcpPusher = openSocket(zmq::socket_type::push);
    inprocPusher.connect(inprocEndpoint);
    tcpPusher.connect(tcpEndpoint);
    REQUIRE(sendAndReceive(inprocPusher, puller, "inside") == "inside");
    REQUIRE(sendAndReceive(tcpPusher, puller, "outside") == "outside");

    // a pusher that connects to two pullers sends to each of them in turn
    zmq::socket_t otherPuller = openSocket(zmq::socket_type::pull);
    const std::string otherEndpoint = TestSupport::getUniqueInprocEndpoint("many-other");
    otherPuller.bind(otherEndpoint);
    zmq::socket_t fanPusher = openSocket(zmq::socket_type::push);
    fanPusher.connect(inprocEndpoint);
    fanPusher.connect(otherEndpoint);
    REQUIRE(sendAndReceive(fanPusher, puller, "first") == "first");
    REQUIRE(sendAndReceive(fanPusher, otherPuller, "second") == "second");
}

TEST_CASE_METHOD(TestApiTransport,
                 "Inter-process endpoint follows the platform table",
                 "[ApiTransport][testIpc]")
{
    // the capability probe agrees with the platform table
    const bool ipcExpected = static_cast<bool>(NETCOM_TEST_EXPECTED_IPC);
    REQUIRE((zmq_has("ipc") == 1) == ipcExpected);

    // a build without the transport refuses it
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    const std::string endpoint = getUniqueIpcEndpoint();
    if (!ipcExpected) {
        REQUIRE(zmq_bind(puller.handle(), endpoint.c_str()) == -1);
        REQUIRE(zmq_errno() == EPROTONOSUPPORT);
        REQUIRE(zmq_connect(puller.handle(), endpoint.c_str()) == -1);
        REQUIRE(zmq_errno() == EPROTONOSUPPORT);
        return;
    }

    // a build with the transport connects the two sockets (the name is in the abstract namespace of Linux)
    puller.bind(endpoint);
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    pusher.connect(endpoint);
    REQUIRE(getBoundEndpoint(puller) == endpoint);
    REQUIRE(sendAndReceive(pusher, puller, "between processes") == "between processes");

    // the name is taken while the socket holds it
    zmq::socket_t rival = openSocket(zmq::socket_type::pull);
    REQUIRE(zmq_bind(rival.handle(), endpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == EADDRINUSE);
}

TEST_CASE_METHOD(TestApiTransport,
                 "IPv6 loopback works with the IPv6 option and is refused without it",
                 "[ApiTransport][testIpv6]")
{
    // the IPv6 loopback address is only there on a host with IPv6, so skip without it
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    puller.set(zmq::sockopt::ipv6, 1);
    const std::string wildcardEndpoint = Endpoint::getTcpWildcardEndpoint("::1");
    if (zmq_bind(puller.handle(), wildcardEndpoint.c_str()) == -1) {
        SKIP("The host has no IPv6 loopback address");
    }

    // the last endpoint shows the address in brackets and the port
    const std::string endpoint = getBoundEndpoint(puller);
    REQUIRE(endpoint.find("tcp://[::1]:") == static_cast<size_t>(0));
    REQUIRE(getPort(endpoint) > 0);

    // a client with the option connects and exchanges a message
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    pusher.set(zmq::sockopt::ipv6, 1);
    pusher.connect(endpoint);
    REQUIRE(sendAndReceive(pusher, puller, "over ipv6") == "over ipv6");

    // a socket without the option does not bind an IPv6 address
    zmq::socket_t plainPuller = openSocket(zmq::socket_type::pull);
    REQUIRE(zmq_bind(plainPuller.handle(), wildcardEndpoint.c_str()) == -1);
    REQUIRE(zmq_errno() == ENODEV);
}

TEST_CASE_METHOD(TestApiTransport,
                 "Request and reply cross a TCP connection and an in-process endpoint alike",
                 "[ApiTransport][testRequestReply]")
{
    // serve on both transports with two reply sockets
    zmq::socket_t tcpServer = openSocket(zmq::socket_type::rep);
    tcpServer.bind(TestSupport::getWildcardEndpoint());
    zmq::socket_t inprocServer = openSocket(zmq::socket_type::rep);
    const std::string inprocEndpoint = TestSupport::getUniqueInprocEndpoint("request-reply");
    inprocServer.bind(inprocEndpoint);

    // ask both
    zmq::socket_t tcpClient = openSocket(zmq::socket_type::req);
    tcpClient.connect(getBoundEndpoint(tcpServer));
    zmq::socket_t inprocClient = openSocket(zmq::socket_type::req);
    inprocClient.connect(inprocEndpoint);
    REQUIRE(sendAndReceive(tcpClient, tcpServer, "tcp question") == "tcp question");
    REQUIRE(sendAndReceive(tcpServer, tcpClient, "tcp answer") == "tcp answer");
    REQUIRE(sendAndReceive(inprocClient, inprocServer, "inproc question") == "inproc question");
    REQUIRE(sendAndReceive(inprocServer, inprocClient, "inproc answer") == "inproc answer");
}
