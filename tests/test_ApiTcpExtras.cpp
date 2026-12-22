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

#include "../apps/common/include/ListeningSocket.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Monitor.h"
#include "../transport/include/MonitorHandler.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace netcom;

namespace {

/*
 * Get the port of a bound TCP endpoint, the digits after its last colon.
 */
[[nodiscard]] uint16_t getEndpointPort(const std::string &endpoint)
{
    return static_cast<uint16_t>(std::stoul(endpoint.substr(endpoint.rfind(':') + 1)));
}

/*
 * Get true when a request reaches the server within the timeout and its reply comes back.
 */
[[nodiscard]] bool isRoundTripDone(zmq::socket_t &client,
                                   zmq::socket_t &server,
                                   std::string &peerAddress)
{
    // a client that never connects keeps its request queued
    static constexpr std::chrono::milliseconds receiveTimeout = std::chrono::milliseconds(1000);
    server.set(zmq::sockopt::rcvtimeo, static_cast<int>(receiveTimeout.count()));
    client.set(zmq::sockopt::rcvtimeo, static_cast<int>(receiveTimeout.count()));
    REQUIRE(client.send(zmq::str_buffer("ping")).has_value());
    zmq::message_t message;
    if (!server.recv(message).has_value()) {
        return false;
    }
    peerAddress = message.gets(Definitions::PEER_ADDRESS_PROPERTY.data());
    REQUIRE(server.send(zmq::str_buffer("pong")).has_value());
    return client.recv(message).has_value();
}

/*
 * Get the events of a type that wait on a monitor socket, waiting until at least one arrived or the time is over.
 */
[[nodiscard]] size_t getEventCount(zmq::socket_t &monitorSocket,
                                   const Definitions::SocketEventType socketEventType)
{
    // the monitor gets its events from the I/O thread
    size_t eventCount = 0;
    const bool eventArrived = TestSupport::waitFor([&monitorSocket, &eventCount, socketEventType]() {
        std::vector<zmq::message_t> frames(2);
        while (monitorSocket.recv(frames.at(0), zmq::recv_flags::dontwait).has_value()) {
            REQUIRE(monitorSocket.recv(frames.at(1)).has_value());
            MonitorHandler::SocketEvent socketEvent;
            REQUIRE(Monitor::readSocketEvent(frames, socketEvent));
            if (socketEvent.socketEventType == socketEventType) {
                ++eventCount;
            }
        }
        return eventCount != 0;
    });
    return eventArrived ? eventCount : 0;
}

/*
 * Get the bytes that a peer of a STREAM sent until there are the given count, the routing id names the peer.
 */
[[nodiscard]] std::string getStreamBytes(zmq::socket_t &stream,
                                         std::string &routingId,
                                         const size_t byteCount)
{
    // a connect arrives as an empty frame, data may come in several pieces
    std::string bytes;
    REQUIRE(TestSupport::waitFor([&stream, &routingId, &bytes, byteCount]() {
        zmq::message_t identity;
        zmq::message_t data;
        while (stream.recv(identity, zmq::recv_flags::dontwait).has_value()) {
            REQUIRE(stream.recv(data).has_value());
            routingId = identity.to_string();
            bytes += data.to_string();
        }
        return bytes.size() >= byteCount;
    }));
    return bytes;
}

/*
 * Send bytes to the peer of a STREAM.
 */
void sendStreamBytes(zmq::socket_t &stream, const std::string &routingId, const std::string &bytes)
{
    // the routing id frame names the peer, the next frame is the data
    REQUIRE(stream.send(zmq::buffer(routingId), zmq::send_flags::sndmore).has_value());
    REQUIRE(stream.send(zmq::buffer(bytes)).has_value());
}

} // namespace

class TestApiTcpExtras
{
public:
    /*
     * TCP options of multi-homed hosts test fixture.
     */
    TestApiTcpExtras()
        : context(Settings::IO_THREAD_COUNT)
        , server(context, zmq::socket_type::rep)
        , client(context, zmq::socket_type::req)
    {
        // close without waiting for queued requests
        server.set(zmq::sockopt::linger, 0);
        client.set(zmq::sockopt::linger, 0);
    }
    ~TestApiTcpExtras() = default;

    // delete copy and move operators
    TestApiTcpExtras(const TestApiTcpExtras &other) = delete;
    TestApiTcpExtras &operator=(const TestApiTcpExtras &other) = delete;
    TestApiTcpExtras(TestApiTcpExtras &&other) noexcept = delete;
    TestApiTcpExtras &operator=(TestApiTcpExtras &&other) noexcept = delete;

    zmq::context_t context; // context of the sockets
    zmq::socket_t server;   // REP that binds
    zmq::socket_t client;   // REQ that connects
};

TEST_CASE_METHOD(TestApiTcpExtras,
                 "Client that connects from a source address shows that address to the server",
                 "[ApiTcpExtras][testSourceAddress]")
{
    // the server binds the first loopback address, the client leaves from the second one
    server.bind(TestSupport::getWildcardEndpoint());
    const uint16_t port = getEndpointPort(server.get(zmq::sockopt::last_endpoint));
    const std::string endpoint = Endpoint::getSourceTcpEndpoint(Settings::SOURCE_ADDRESS,
                                                                0,
                                                                Settings::LOOPBACK_ADDRESS,
                                                                port);
    REQUIRE(endpoint == "tcp://127.0.0.2:0;127.0.0.1:" + std::to_string(port));
    client.connect(endpoint);
    REQUIRE(client.get(zmq::sockopt::last_endpoint) == endpoint);

    // Peer-Address names the source, not the address that the server bound
    std::string peerAddress;
    REQUIRE(isRoundTripDone(client, server, peerAddress));
    REQUIRE(peerAddress == Settings::SOURCE_ADDRESS);
}

TEST_CASE_METHOD(
    TestApiTcpExtras,
    "Bind of an interface by name takes its address, another address binds the same port",
    "[ApiTcpExtras][testInterfaceBind]")
{
    // interface names, devices and the type of service of a connection are options of Linux sockets
    if (NETCOM_TEST_EXPECTED_LINUX_OPTIONS == 0) {
        SKIP("interface names, devices and the type of service are options of Linux sockets");
    }

    // libzmq resolves the name lo to the address of the device
    server.bind("tcp://lo:*");
    const std::string endpoint = server.get(zmq::sockopt::last_endpoint);
    const uint16_t port = getEndpointPort(endpoint);
    REQUIRE(endpoint == Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, port));

    // a second network of the host binds the same port on its own address
    zmq::socket_t managementServer(context, zmq::socket_type::rep);
    managementServer.set(zmq::sockopt::linger, 0);
    managementServer.bind(Endpoint::getTcpEndpoint(Settings::SOURCE_ADDRESS, port));
    REQUIRE(managementServer.get(zmq::sockopt::last_endpoint)
            == Endpoint::getTcpEndpoint(Settings::SOURCE_ADDRESS, port));

    // a wildcard bind of the same port would take both addresses, so it fails
    zmq::socket_t wildcardServer(context, zmq::socket_type::rep);
    wildcardServer.set(zmq::sockopt::linger, 0);
    REQUIRE(zmq_bind(wildcardServer.handle(), ("tcp://*:" + std::to_string(port)).c_str()) == -1);
    REQUIRE(zmq_errno() == EADDRINUSE);

    // each address reaches its own socket
    client.connect(Endpoint::getTcpEndpoint(Settings::SOURCE_ADDRESS, port));
    std::string peerAddress;
    REQUIRE(isRoundTripDone(client, managementServer, peerAddress));
    REQUIRE(peerAddress == Settings::LOOPBACK_ADDRESS);
}

TEST_CASE_METHOD(TestApiTcpExtras,
                 "Client pinned to lo connects, a client pinned to a missing device retries",
                 "[ApiTcpExtras][testBindToDevice]")
{
    // interface names, devices and the type of service of a connection are options of Linux sockets
    if (NETCOM_TEST_EXPECTED_LINUX_OPTIONS == 0) {
        SKIP("interface names, devices and the type of service are options of Linux sockets");
    }

    // the device is a text of at most 15 characters and is read back with its zero byte
    server.bind(TestSupport::getWildcardEndpoint());
    const std::string endpoint = server.get(zmq::sockopt::last_endpoint);
    client.set(zmq::sockopt::bindtodevice, "lo");
    REQUIRE(client.get(zmq::sockopt::bindtodevice) == std::string("lo\0", 3));

    // a socket pinned to lo reaches the server on 127.0.0.1, libzmq has SO_BINDTODEVICE since the fix of L122
    client.connect(endpoint);
    std::string peerAddress;
    REQUIRE(isRoundTripDone(client, server, peerAddress));

    // a missing device fails every connect, the monitor shows the retries and no connection
    zmq::socket_t lostClient(context, zmq::socket_type::req);
    lostClient.set(zmq::sockopt::linger, 0);
    lostClient.set(zmq::sockopt::bindtodevice, "netcom0");
    const std::string monitorEndpoint = TestSupport::getUniqueInprocEndpoint("device.monitor");
    REQUIRE(zmq_socket_monitor(lostClient.handle(), monitorEndpoint.c_str(), ZMQ_EVENT_ALL) == 0);
    zmq::socket_t monitorSocket(context, zmq::socket_type::pair);
    monitorSocket.set(zmq::sockopt::linger, 0);
    monitorSocket.connect(monitorEndpoint);
    lostClient.connect(endpoint);
    std::vector<MonitorHandler::SocketEvent> socketEvents;
    REQUIRE(TestSupport::waitFor([&monitorSocket, &socketEvents]() {
        std::vector<zmq::message_t> frames(2);
        while (monitorSocket.recv(frames.at(0), zmq::recv_flags::dontwait).has_value()) {
            REQUIRE(monitorSocket.recv(frames.at(1)).has_value());
            MonitorHandler::SocketEvent socketEvent;
            REQUIRE(Monitor::readSocketEvent(frames, socketEvent));
            socketEvents.push_back(socketEvent);
        }
        return std::count_if(socketEvents.begin(),
                             socketEvents.end(),
                             [](const MonitorHandler::SocketEvent &socketEvent) {
                                 return socketEvent.socketEventType
                                        == Definitions::SocketEventType::CONNECT_RETRIED;
                             })
               >= 2;
    }));
    REQUIRE(std::none_of(socketEvents.begin(),
                         socketEvents.end(),
                         [](const MonitorHandler::SocketEvent &socketEvent) {
                             return socketEvent.socketEventType
                                    == Definitions::SocketEventType::CONNECTED;
                         }));
    REQUIRE(zmq_socket_monitor(lostClient.handle(), nullptr, 0) == 0);
}

TEST_CASE_METHOD(TestApiTcpExtras,
                 "Type of service is set and read back, a negative one fails with EINVAL",
                 "[ApiTcpExtras][testTypeOfService]")
{
    // the byte 0xB8 is DSCP 46, Expedited Forwarding
    client.set(zmq::sockopt::tos, Settings::EXPEDITED_FORWARDING_TOS);
    REQUIRE(client.get(zmq::sockopt::tos) == Settings::EXPEDITED_FORWARDING_TOS);
    const int negativeTypeOfService = -1;
    REQUIRE(zmq_setsockopt(client.handle(),
                           ZMQ_TOS,
                           &negativeTypeOfService,
                           sizeof(negativeTypeOfService))
            == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // a marked client still talks to an unmarked server, IP_TOS on a connection is an option of Linux sockets
    if (NETCOM_TEST_EXPECTED_LINUX_OPTIONS == 0) {
        SKIP("the type of service of a connection is an option of Linux sockets");
    }
    server.bind(TestSupport::getWildcardEndpoint());
    client.connect(server.get(zmq::sockopt::last_endpoint));
    std::string peerAddress;
    REQUIRE(isRoundTripDone(client, server, peerAddress));
}

TEST_CASE_METHOD(TestApiTcpExtras,
                 "Socket of netcom applies the type of service and the device of its options",
                 "[ApiTcpExtras][testSocketOptions]")
{
    // interface names, devices and the type of service of a connection are options of Linux sockets
    if (NETCOM_TEST_EXPECTED_LINUX_OPTIONS == 0) {
        SKIP("interface names, devices and the type of service are options of Linux sockets");
    }

    // the options reach libzmq through the open of the socket
    Context::Context netcomContext;
    SocketOptions::SocketOptions socketOptions;
    socketOptions.typeOfService = Settings::EXPEDITED_FORWARDING_TOS;
    socketOptions.bindToDevice = "lo";
    Socket::Socket socket(netcomContext, Definitions::SocketType::PUSH, "marked");
    REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    int typeOfService = 0;
    size_t typeOfServiceSize = sizeof(typeOfService);
    REQUIRE(zmq_getsockopt(socket.getHandle(), ZMQ_TOS, &typeOfService, &typeOfServiceSize) == 0);
    REQUIRE(typeOfService == Settings::EXPEDITED_FORWARDING_TOS);
    std::vector<char> device(Definitions::DEVICE_NAME_SIZE);
    size_t deviceSize = device.size();
    REQUIRE(zmq_getsockopt(socket.getHandle(), ZMQ_BINDTODEVICE, device.data(), &deviceSize) == 0);
    REQUIRE(std::string(device.data()) == "lo");
    socket.close();

    // the priority is a draft option, netcom refuses a value above 6 in every build
    socketOptions = SocketOptions::SocketOptions();
    socketOptions.priority = Settings::MAXIMUM_UNPRIVILEGED_PRIORITY;
    Socket::Socket prioritySocket(netcomContext, Definitions::SocketType::PUSH, "priority");
    REQUIRE(prioritySocket.open(socketOptions)
            == (static_cast<bool>(NETCOM_TEST_EXPECTED_DRAFT)
                    ? Definitions::SocketStatusType::OPENED
                    : Definitions::SocketStatusType::OPTION_FAILED));
    prioritySocket.close();
    socketOptions.priority = Settings::MAXIMUM_UNPRIVILEGED_PRIORITY + 1;
    Socket::Socket abortingSocket(netcomContext, Definitions::SocketType::PUSH, "aborting");
    REQUIRE(abortingSocket.open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
}

TEST_CASE_METHOD(
    TestApiTcpExtras,
    "Server adopts a listening socket of its supervisor and closes it with its own socket",
    "[ApiTcpExtras][testUseFd]")
{
    // the supervisor listens, the server binds without opening a socket
    ListeningSocket::ListeningSocket listeningSocket;
    REQUIRE(listeningSocket.open(Settings::LOOPBACK_ADDRESS, 0, Settings::LISTEN_BACKLOG));
    const uint16_t port = listeningSocket.getPort();
    REQUIRE(server.get(zmq::sockopt::use_fd) == Definitions::NO_FILE_DESCRIPTOR);
    server.set(zmq::sockopt::use_fd, listeningSocket.getDescriptor());
    REQUIRE(server.get(zmq::sockopt::use_fd) == listeningSocket.getDescriptor());

    // the endpoint of the bind is only a text, last_endpoint names the socket that was adopted
    server.bind(TestSupport::getWildcardEndpoint());
    listeningSocket.release();
    REQUIRE(server.get(zmq::sockopt::last_endpoint)
            == Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, port));
    client.connect(Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, port));
    std::string peerAddress;
    REQUIRE(isRoundTripDone(client, server, peerAddress));

    // libzmq closes the adopted socket, so the port can be bound again afterwards
    server.close();
    zmq::socket_t nextServer(context, zmq::socket_type::rep);
    nextServer.set(zmq::sockopt::linger, 0);
    const std::string endpoint = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, port);
    REQUIRE(TestSupport::waitFor([&nextServer, &endpoint]() {
        return zmq_bind(nextServer.handle(), endpoint.c_str()) == 0;
    }));

    // a socket of netcom adopts the descriptor of its options
    Context::Context netcomContext;
    ListeningSocket::ListeningSocket nextListeningSocket;
    REQUIRE(nextListeningSocket.open(Settings::LOOPBACK_ADDRESS, 0, Settings::LISTEN_BACKLOG));
    SocketOptions::SocketOptions socketOptions;
    socketOptions.useFd = nextListeningSocket.getDescriptor();
    Socket::Socket socket(netcomContext, Definitions::SocketType::PULL, "adopting");
    REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(socket.bind(TestSupport::getWildcardEndpoint()) == Definitions::SocketStatusType::BOUND);
    nextListeningSocket.release();
    REQUIRE(socket.getLastEndpoint()
            == Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, nextListeningSocket.getPort()));
}

TEST_CASE_METHOD(TestApiTcpExtras,
                 "Backlog of a listener and the IPv4 only switch are set and read back",
                 "[ApiTcpExtras][testBacklog]")
{
    // the backlog is the argument of listen(), 100 by default
    REQUIRE(server.get(zmq::sockopt::backlog) == Settings::LISTEN_BACKLOG);
    server.set(zmq::sockopt::backlog, 5);
    REQUIRE(server.get(zmq::sockopt::backlog) == 5);

    // ZMQ_IPV4ONLY is the deprecated inverse of ZMQ_IPV6, cppzmq has no name for it
    int ipv4Only = 0;
    size_t ipv4OnlySize = sizeof(ipv4Only);
    REQUIRE(zmq_getsockopt(server.handle(), ZMQ_IPV4ONLY, &ipv4Only, &ipv4OnlySize) == 0);
    REQUIRE(ipv4Only == 1);
    ipv4Only = 0;
    REQUIRE(zmq_setsockopt(server.handle(), ZMQ_IPV4ONLY, &ipv4Only, sizeof(ipv4Only)) == 0);
    REQUIRE(server.get(zmq::sockopt::ipv6));

    // a socket of netcom applies the backlog of its options
    Context::Context netcomContext;
    SocketOptions::SocketOptions socketOptions;
    socketOptions.backlog = 5;
    Socket::Socket socket(netcomContext, Definitions::SocketType::PULL, "backlog");
    REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    int backlog = 0;
    size_t backlogSize = sizeof(backlog);
    REQUIRE(zmq_getsockopt(socket.getHandle(), ZMQ_BACKLOG, &backlog, &backlogSize) == 0);
    REQUIRE(backlog == 5);
}

TEST_CASE_METHOD(
    TestApiTcpExtras,
    "Abstract ipc name serves a local peer, the credential filters refuse another user",
    "[ApiTcpExtras][testIpcFilter]")
{
    // abstract names and the credentials of a peer are features of Linux sockets
    if (NETCOM_TEST_EXPECTED_LINUX_OPTIONS == 0) {
        SKIP("abstract ipc names and the credentials of local peers are features of Linux sockets");
    }

    // the Peer-Address of ipc is localhost:UID:GID:PID
    const std::string endpoint = Endpoint::getAbstractIpcEndpoint(
        TestSupport::getUniqueInprocEndpoint("abstract").substr(std::string("inproc://").size()));
    server.bind(endpoint);
    REQUIRE(server.get(zmq::sockopt::last_endpoint) == endpoint);
    client.connect(endpoint);
    std::string peerAddress;
    REQUIRE(isRoundTripDone(client, server, peerAddress));
    REQUIRE(peerAddress.rfind("localhost:", 0) == static_cast<size_t>(0));
    REQUIRE(std::count(peerAddress.begin(), peerAddress.end(), ':') == 3);
    const size_t userStart = std::string("localhost:").size();
    const int userId = std::stoi(
        peerAddress.substr(userStart, peerAddress.find(':', userStart) - userStart));
    const int processId = std::stoi(peerAddress.substr(peerAddress.rfind(':') + 1));

    // a filter of another user refuses the client, the listener reports ACCEPT_FAILED
    zmq::socket_t filteredServer(context, zmq::socket_type::rep);
    filteredServer.set(zmq::sockopt::linger, 0);
    const int otherUserId = userId + 1;
    REQUIRE(zmq_setsockopt(filteredServer.handle(),
                           ZMQ_IPC_FILTER_UID,
                           &otherUserId,
                           sizeof(otherUserId))
            == 0);
    int filterUserId = 0;
    size_t filterUserIdSize = sizeof(filterUserId);
    REQUIRE(
        zmq_getsockopt(filteredServer.handle(), ZMQ_IPC_FILTER_UID, &filterUserId, &filterUserIdSize)
        == -1);
    REQUIRE(zmq_errno() == EINVAL);
    const std::string monitorEndpoint = TestSupport::getUniqueInprocEndpoint("filter.monitor");
    REQUIRE(
        zmq_socket_monitor(filteredServer.handle(), monitorEndpoint.c_str(), ZMQ_EVENT_ACCEPT_FAILED)
        == 0);
    zmq::socket_t monitorSocket(context, zmq::socket_type::pair);
    monitorSocket.set(zmq::sockopt::linger, 0);
    monitorSocket.connect(monitorEndpoint);
    const std::string filteredEndpoint = endpoint + ".filtered";
    filteredServer.bind(filteredEndpoint);
    zmq::socket_t refusedClient(context, zmq::socket_type::req);
    refusedClient.set(zmq::sockopt::linger, 0);
    refusedClient.connect(filteredEndpoint);
    REQUIRE(getEventCount(monitorSocket, Definitions::SocketEventType::ACCEPT_FAILED)
            >= static_cast<size_t>(1));
    REQUIRE_FALSE(isRoundTripDone(refusedClient, filteredServer, peerAddress));
    REQUIRE(zmq_socket_monitor(filteredServer.handle(), nullptr, 0) == 0);

    // the filters are a list, the process id of the client is on it now
    zmq::socket_t processServer(context, zmq::socket_type::rep);
    processServer.set(zmq::sockopt::linger, 0);
    REQUIRE(
        zmq_setsockopt(processServer.handle(), ZMQ_IPC_FILTER_UID, &otherUserId, sizeof(otherUserId))
        == 0);
    REQUIRE(zmq_setsockopt(processServer.handle(), ZMQ_IPC_FILTER_PID, &processId, sizeof(processId))
            == 0);
    processServer.bind(endpoint + ".process");
    zmq::socket_t processClient(context, zmq::socket_type::req);
    processClient.set(zmq::sockopt::linger, 0);
    processClient.connect(endpoint + ".process");
    REQUIRE(isRoundTripDone(processClient, processServer, peerAddress));
}

TEST_CASE_METHOD(TestApiTcpExtras,
                 "Accept filter of tcp serves only the listed addresses",
                 "[ApiTcpExtras][testTcpAcceptFilter]")
{
    // a text that is no address is refused
    const std::string wrongAddress = "not-an-address";
    REQUIRE(zmq_setsockopt(server.handle(),
                           ZMQ_TCP_ACCEPT_FILTER,
                           wrongAddress.data(),
                           wrongAddress.size())
            == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // only 127.0.0.2 may connect, the filter is set before the bind
    REQUIRE(zmq_setsockopt(server.handle(),
                           ZMQ_TCP_ACCEPT_FILTER,
                           Settings::SOURCE_ADDRESS.data(),
                           Settings::SOURCE_ADDRESS.size())
            == 0);
    const std::string monitorEndpoint = TestSupport::getUniqueInprocEndpoint("accept.monitor");
    REQUIRE(zmq_socket_monitor(server.handle(), monitorEndpoint.c_str(), ZMQ_EVENT_ACCEPT_FAILED)
            == 0);
    zmq::socket_t monitorSocket(context, zmq::socket_type::pair);
    monitorSocket.set(zmq::sockopt::linger, 0);
    monitorSocket.connect(monitorEndpoint);
    server.bind(TestSupport::getWildcardEndpoint());
    const uint16_t port = getEndpointPort(server.get(zmq::sockopt::last_endpoint));

    // a client of 127.0.0.1 is refused, one that connects from 127.0.0.2 is served
    client.connect(Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, port));
    REQUIRE(getEventCount(monitorSocket, Definitions::SocketEventType::ACCEPT_FAILED)
            >= static_cast<size_t>(1));
    std::string peerAddress;
    REQUIRE_FALSE(isRoundTripDone(client, server, peerAddress));
    REQUIRE(zmq_socket_monitor(server.handle(), nullptr, 0) == 0);
    zmq::socket_t sourceClient(context, zmq::socket_type::req);
    sourceClient.set(zmq::sockopt::linger, 0);
    sourceClient.connect(Endpoint::getSourceTcpEndpoint(Settings::SOURCE_ADDRESS,
                                                        0,
                                                        Settings::LOOPBACK_ADDRESS,
                                                        port));
    REQUIRE(isRoundTripDone(sourceClient, server, peerAddress));
    REQUIRE(peerAddress == Settings::SOURCE_ADDRESS);
}

TEST_CASE_METHOD(TestApiTcpExtras,
                 "Client with a SOCKS5 proxy sends the greeting and the CONNECT of RFC 1928",
                 "[ApiTcpExtras][testSocksProxy]")
{
    // a STREAM plays the proxy and reads the raw bytes of the client
    zmq::socket_t proxy(context, zmq::socket_type::stream);
    proxy.set(zmq::sockopt::linger, 0);
    proxy.bind(TestSupport::getWildcardEndpoint());
    const std::string proxyEndpoint = proxy.get(zmq::sockopt::last_endpoint);
    const std::string proxyAddress = proxyEndpoint.substr(std::string("tcp://").size());

    // a socket of netcom takes the proxy from its options
    Context::Context netcomContext;
    SocketOptions::SocketOptions socketOptions;
    socketOptions.socksProxy = proxyAddress;
    Socket::Socket socket(netcomContext, Definitions::SocketType::REQ, "proxied");
    REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(zmq::socket_ref(zmq::from_handle, socket.getHandle()).get(zmq::sockopt::socks_proxy)
            == proxyAddress);
    REQUIRE(socket.connect(
                Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, Settings::MULTI_HOMED_PORT))
            == Definitions::SocketStatusType::CONNECTED);

    // the greeting offers the method 00, no authentication, without a user name
    std::string routingId;
    REQUIRE(getStreamBytes(proxy, routingId, 3) == std::string("\x05\x01\x00", 3));
    sendStreamBytes(proxy, routingId, std::string("\x05\x00", 2));

    // the CONNECT names the IPv4 address and the port of the target in network order
    const std::string request = getStreamBytes(proxy, routingId, 10);
    REQUIRE(request
            == std::string("\x05\x01\x00\x01\x7F\x00\x00\x01", 8)
                   + std::string(1, static_cast<char>(Settings::MULTI_HOMED_PORT >> 8))
                   + std::string(1, static_cast<char>(Settings::MULTI_HOMED_PORT & 0xFF)));

    // a refused CONNECT closes the connection, the client tries again with a new greeting
    sendStreamBytes(proxy, routingId, std::string("\x05\x05\x00\x01\x00\x00\x00\x00\x00\x00", 10));
    std::string nextRoutingId;
    REQUIRE(getStreamBytes(proxy, nextRoutingId, 3) == std::string("\x05\x01\x00", 3));
    REQUIRE_FALSE(nextRoutingId == routingId);
}
