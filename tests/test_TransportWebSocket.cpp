#include <algorithm>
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
#include "../transport/include/Context.h"
#include "../transport/include/Monitor.h"
#include "../transport/include/MonitorHandler.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace netcom;

namespace {

/*
 * Get a WebSocket endpoint of the tests on the loopback address with the wildcard port and a path.
 */
[[nodiscard]] std::string getTestEndpoint(const std::string &path)
{
    // the system picks the port, the path follows it
    return std::string(netcom::Definitions::WS_ENDPOINT_PREFIX)
           + std::string(netcom::Settings::LOOPBACK_ADDRESS) + ":"
           + std::string(netcom::Definitions::WILDCARD_PORT) + path;
}

/*
 * Get the port of a bound WebSocket endpoint such as ws://127.0.0.1:41234/netcom.
 */
[[nodiscard]] uint16_t getEndpointPort(const std::string &endpoint)
{
    // the port stands between the last colon and the path
    const size_t portIndex = endpoint.rfind(':') + 1;
    const size_t pathIndex = endpoint.find(netcom::Definitions::PATH_SEPARATOR, portIndex);
    return static_cast<uint16_t>(std::stoul(endpoint.substr(portIndex, pathIndex - portIndex)));
}

/*
 * Send a request from a STREAM, which speaks raw TCP, and get the monitor events of the server until a disconnect.
 */
[[nodiscard]] std::vector<netcom::MonitorHandler::SocketEvent> getEventsOfRequest(
    zmq::context_t &context,
    zmq::socket_t &monitorSocket,
    const uint16_t port,
    const std::string &request)
{
    // the first message of a STREAM names the connection
    zmq::socket_t streamSocket(context, zmq::socket_type::stream);
    streamSocket.set(zmq::sockopt::linger, 0);
    streamSocket.set(zmq::sockopt::reconnect_ivl, -1);
    streamSocket.connect(netcom::Endpoint::getTcpEndpoint(netcom::Settings::LOOPBACK_ADDRESS, port));
    std::vector<zmq::message_t> connectFrames(2);
    REQUIRE(streamSocket.recv(connectFrames.at(0)).has_value());
    REQUIRE(streamSocket.recv(connectFrames.at(1)).has_value());
    REQUIRE(streamSocket.send(connectFrames.at(0), zmq::send_flags::sndmore).has_value());
    REQUIRE(streamSocket.send(zmq::buffer(request)).has_value());

    // the events of the server arrive on the PAIR of its monitor
    std::vector<netcom::MonitorHandler::SocketEvent> socketEvents;
    REQUIRE(netcom::TestSupport::waitFor([&monitorSocket, &socketEvents]() {
        std::vector<zmq::message_t> frames(2);
        while (monitorSocket.recv(frames.at(0), zmq::recv_flags::dontwait).has_value()) {
            REQUIRE(monitorSocket.recv(frames.at(1)).has_value());
            netcom::MonitorHandler::SocketEvent socketEvent;
            REQUIRE(netcom::Monitor::readSocketEvent(frames, socketEvent));
            socketEvents.push_back(socketEvent);
        }
        return !socketEvents.empty()
               && socketEvents.back().socketEventType
                      == netcom::Definitions::SocketEventType::DISCONNECTED;
    }));
    return socketEvents;
}

} // namespace

class TestTransportWebSocket
{
public:
    /*
     * WebSocket transport test fixture.
     */
    TestTransportWebSocket() = default;
    ~TestTransportWebSocket() = default;

    // delete copy and move operators
    TestTransportWebSocket(const TestTransportWebSocket &other) = delete;
    TestTransportWebSocket &operator=(const TestTransportWebSocket &other) = delete;
    TestTransportWebSocket(TestTransportWebSocket &&other) noexcept = delete;
    TestTransportWebSocket &operator=(TestTransportWebSocket &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestTransportWebSocket,
                 "Linked libzmq has the WebSocket transport in the WebSocket test build",
                 "[TransportWebSocket][testCapability]")
{
    // check the transport of the build, libzmq names it in upper case
    REQUIRE(zmq_has("WS") == NETCOM_TEST_EXPECTED_WS);

    // check that the name in lower case is unknown and that the report follows libzmq
    REQUIRE(zmq_has("ws") == 0);
    REQUIRE(Capability::getCapabilityReport().wsAvailable);
}

TEST_CASE_METHOD(
    TestTransportWebSocket,
    "Sockets of netcom carry requests and replies over a WebSocket endpoint with a path",
    "[TransportWebSocket][testRoundTrip]")
{
    // initialize the context and the two sockets
    Context::Context context;
    Socket::Socket server(context, Definitions::SocketType::REP, "server");
    Socket::Socket client(context, Definitions::SocketType::REQ, "client");
    REQUIRE(server.open(SocketOptions::SocketOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(client.open(SocketOptions::SocketOptions()) == Definitions::SocketStatusType::OPENED);

    // the server binds a path, its last endpoint keeps the path
    REQUIRE(server.bind(getTestEndpoint(std::string(Settings::WEBSOCKET_PATH)))
            == Definitions::SocketStatusType::BOUND);
    const std::string endpoint = server.getLastEndpoint();
    REQUIRE(Endpoint::isWebSocketEndpoint(endpoint));
    REQUIRE(endpoint
            == Endpoint::getWebSocketEndpoint(Settings::LOOPBACK_ADDRESS,
                                              getEndpointPort(endpoint),
                                              Settings::WEBSOCKET_PATH));
    REQUIRE(client.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // a request and its reply pass the WebSocket framing unchanged
    std::vector<zmq::message_t> frames;
    frames.emplace_back(std::string("ping"));
    REQUIRE(client.send(frames, false) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor([&server, &frames]() {
        return server.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.size() == static_cast<size_t>(1));
    REQUIRE(frames.at(0).to_string() == "ping");
    REQUIRE(std::string(frames.at(0).gets(Definitions::PEER_ADDRESS_PROPERTY.data()))
            == Settings::LOOPBACK_ADDRESS);
    frames.clear();
    frames.emplace_back(std::string("pong"));
    REQUIRE(server.send(frames, false) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor([&client, &frames]() {
        return client.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.at(0).to_string() == "pong");

    // a libzmq client offers ZWS2.0/NULL first, the server chooses it, so the reply names the socket type of the server
    REQUIRE(std::string(frames.at(0).gets("Socket-Type")) == "REP");

    // close
    client.close();
    server.close();
}

TEST_CASE_METHOD(TestTransportWebSocket,
                 "Server of a WebSocket endpoint reads no path and reports / without one",
                 "[TransportWebSocket][testPath]")
{
    // a REP on a path and a REQ that asks for another path of the same port
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    zmq::socket_t replier(context, zmq::socket_type::rep);
    zmq::socket_t requester(context, zmq::socket_type::req);
    replier.set(zmq::sockopt::linger, 0);
    requester.set(zmq::sockopt::linger, 0);
    replier.bind(getTestEndpoint("/netcom"));
    const uint16_t port = getEndpointPort(replier.get(zmq::sockopt::last_endpoint));
    requester.connect(Endpoint::getWebSocketEndpoint(Settings::LOOPBACK_ADDRESS, port, "/other"));

    // the request reaches the REP all the same
    zmq::message_t message;
    REQUIRE(requester.send(zmq::str_buffer("ping")).has_value());
    REQUIRE(replier.recv(message).has_value());
    REQUIRE(message.to_string() == "ping");

    // a bind without a path reports the root path
    zmq::socket_t rootReplier(context, zmq::socket_type::rep);
    rootReplier.set(zmq::sockopt::linger, 0);
    rootReplier.bind(getTestEndpoint(""));
    const std::string rootEndpoint = rootReplier.get(zmq::sockopt::last_endpoint);
    REQUIRE(rootEndpoint
            == Endpoint::getWebSocketEndpoint(Settings::LOOPBACK_ADDRESS,
                                              getEndpointPort(rootEndpoint),
                                              "/"));
}

TEST_CASE_METHOD(TestTransportWebSocket,
                 "Subscriber of a WebSocket endpoint receives the publications of its prefix only",
                 "[TransportWebSocket][testPublishSubscribe]")
{
    // a PUB binds, a SUB of one prefix connects
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    zmq::socket_t publisher(context, zmq::socket_type::pub);
    zmq::socket_t subscriber(context, zmq::socket_type::sub);
    publisher.set(zmq::sockopt::linger, 0);
    subscriber.set(zmq::sockopt::linger, 0);
    publisher.bind(getTestEndpoint("/fleet"));
    subscriber.set(zmq::sockopt::subscribe, "site1.");
    subscriber.connect(publisher.get(zmq::sockopt::last_endpoint));

    // the probes go out until the subscription reached the PUB
    REQUIRE(TestSupport::waitFor([&publisher, &subscriber]() {
        REQUIRE(
            publisher.send(zmq::str_buffer("site1.probe"), zmq::send_flags::dontwait).has_value());
        zmq::message_t message;
        return subscriber.recv(message, zmq::recv_flags::dontwait).has_value();
    }));

    // the other prefix is filtered by the PUB, the next publication of the prefix arrives
    REQUIRE(
        publisher.send(zmq::str_buffer("site2.dev0001.temp"), zmq::send_flags::none).has_value());
    REQUIRE(
        publisher.send(zmq::str_buffer("site1.dev0001.temp"), zmq::send_flags::none).has_value());
    std::vector<std::string> topics;
    REQUIRE(TestSupport::waitFor([&subscriber, &topics]() {
        zmq::message_t message;
        while (subscriber.recv(message, zmq::recv_flags::dontwait).has_value()) {
            topics.push_back(message.to_string());
        }
        return !topics.empty() && topics.back() == "site1.dev0001.temp";
    }));
    REQUIRE(std::all_of(topics.begin(), topics.end(), [](const std::string &topic) {
        return topic.rfind("site1.", 0) == 0;
    }));
}

TEST_CASE_METHOD(
    TestTransportWebSocket,
    "Upgrade without the WebSocket headers or with an unknown subprotocol fails the handshake",
    "[TransportWebSocket][testBadUpgrade]")
{
    // a REP with a monitor of every event
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    zmq::socket_t replier(context, zmq::socket_type::rep);
    replier.set(zmq::sockopt::linger, 0);
    replier.bind(getTestEndpoint("/netcom"));
    const uint16_t port = getEndpointPort(replier.get(zmq::sockopt::last_endpoint));
    const std::string monitorEndpoint = TestSupport::getUniqueInprocEndpoint("websocket.monitor");
    REQUIRE(zmq_socket_monitor(replier.handle(), monitorEndpoint.c_str(), ZMQ_EVENT_ALL) == 0);
    zmq::socket_t monitorSocket(context, zmq::socket_type::pair);
    monitorSocket.set(zmq::sockopt::linger, 0);
    monitorSocket.connect(monitorEndpoint);

    // a plain GET: accepted, the protocol error of ws, disconnected
    const std::string plainGet = "GET /netcom HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
    std::vector<MonitorHandler::SocketEvent> socketEvents = getEventsOfRequest(context,
                                                                               monitorSocket,
                                                                               port,
                                                                               plainGet);
    REQUIRE(socketEvents.size() == static_cast<size_t>(3));
    REQUIRE(socketEvents.at(0).socketEventType == Definitions::SocketEventType::ACCEPTED);
    REQUIRE(socketEvents.at(1).socketEventType
            == Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL);
    REQUIRE(socketEvents.at(1).value == static_cast<uint32_t>(ZMQ_PROTOCOL_ERROR_WS_UNSPECIFIED));
    REQUIRE(socketEvents.at(2).socketEventType == Definitions::SocketEventType::DISCONNECTED);

    // an upgrade with a subprotocol that libzmq does not speak ends the same way
    const std::string wrongProtocol
        = "GET /netcom HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
          "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Protocol: ZWS3.0\r\n"
          "Sec-WebSocket-Version: 13\r\n\r\n";
    socketEvents = getEventsOfRequest(context, monitorSocket, port, wrongProtocol);
    REQUIRE(socketEvents.size() == static_cast<size_t>(3));
    REQUIRE(socketEvents.at(1).socketEventType
            == Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL);
    REQUIRE(socketEvents.at(1).value == static_cast<uint32_t>(ZMQ_PROTOCOL_ERROR_WS_UNSPECIFIED));
    REQUIRE(socketEvents.at(2).socketEventType == Definitions::SocketEventType::DISCONNECTED);

    // stop the monitor
    REQUIRE(zmq_socket_monitor(replier.handle(), nullptr, 0) == 0);
}

TEST_CASE_METHOD(TestTransportWebSocket,
                 "Endpoint of wss fails with EPROTONOSUPPORT in a build without TLS",
                 "[TransportWebSocket][testSecureWithoutTls]")
{
    // the TLS test build has wss, tests/test_DraftSecureWebSocket.cpp covers it there
    if (NETCOM_TEST_EXPECTED_WSS != 0) {
        SKIP("this build has wss");
    }

    // libzmq without WITH_TLS does not know the scheme
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    zmq::socket_t server(context, zmq::socket_type::rep);
    REQUIRE(zmq_bind(server.handle(),
                     Endpoint::getSecureWebSocketEndpoint(Settings::LOOPBACK_ADDRESS,
                                                          Settings::SECURE_WEBSOCKET_PORT,
                                                          Settings::WEBSOCKET_PATH)
                         .c_str())
            == -1);
    REQUIRE(zmq_errno() == EPROTONOSUPPORT);
    REQUIRE(zmq_connect(server.handle(),
                        Endpoint::getSecureWebSocketEndpoint("localhost",
                                                             Settings::SECURE_WEBSOCKET_PORT,
                                                             Settings::WEBSOCKET_PATH)
                            .c_str())
            == -1);
    REQUIRE(zmq_errno() == EPROTONOSUPPORT);
}
