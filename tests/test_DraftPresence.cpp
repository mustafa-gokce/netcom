#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace netcom;

class TestDraftPresence
{
public:
    /*
     * Draft presence test fixture: router notifications, hello, disconnect and hiccup messages, reconnect stop.
     */
    TestDraftPresence() = default;
    ~TestDraftPresence() = default;

    /*
     * Open a socket that closes without waiting and gives up a receive after the receive timeout.
     */
    [[nodiscard]] zmq::socket_t openSocket(const zmq::socket_type socketType)
    {
        // the socket never waits for unsent messages at close
        zmq::socket_t socket(context, socketType);
        socket.set(zmq::sockopt::linger, 0);
        socket.set(zmq::sockopt::rcvtimeo, static_cast<int>(ReceiveTimeout.count()));
        return socket;
    }

    /*
     * Set a message option of the draft API through the C API.
     * Get false when libzmq refuses it.
     */
    [[nodiscard]] static bool setMessageOption(zmq::socket_t &socket,
                                               const int option,
                                               const std::string_view message)
    {
        // write the bytes of the message
        return zmq_setsockopt(socket.handle(), option, message.data(), message.size()) == 0;
    }

    /*
     * Receive every frame of one message as text, empty when nothing arrives in time.
     */
    [[nodiscard]] static std::vector<std::string> receiveTexts(zmq::socket_t &socket)
    {
        // collect the frames until the last one
        std::vector<std::string> texts;
        zmq::message_t message;
        while (socket.recv(message).has_value()) {
            texts.push_back(message.to_string());
            if (!message.more()) {
                break;
            }
        }
        return texts;
    }

    /*
     * Get a property of a received message as text, empty when the message has no such property.
     */
    [[nodiscard]] static std::string getProperty(zmq::message_t &message, const char *name)
    {
        // libzmq gives a null pointer for an unknown name
        const char *value = zmq_msg_gets(message.handle(), name);
        return value == nullptr ? std::string() : std::string(value);
    }

    /*
     * Start a monitor of every event on the socket and connect the PAIR that receives them.
     */
    [[nodiscard]] zmq::socket_t openMonitor(zmq::socket_t &socket, const std::string &endpoint)
    {
        // libzmq binds the inproc endpoint of the events
        REQUIRE(zmq_socket_monitor(socket.handle(), endpoint.c_str(), ZMQ_EVENT_ALL) == 0);
        zmq::socket_t monitor = openSocket(zmq::socket_type::pair);
        monitor.set(zmq::sockopt::rcvtimeo, 0);
        monitor.connect(endpoint);
        return monitor;
    }

    /*
     * Read the event id of the next event of a monitor, false when no event is waiting.
     */
    [[nodiscard]] static bool readEvent(zmq::socket_t &monitor, uint16_t &event)
    {
        // read the first frame of the event, the second one holds the endpoint
        zmq::message_t eventMessage;
        if (!monitor.recv(eventMessage, zmq::recv_flags::dontwait).has_value()) {
            return false;
        }
        zmq::message_t endpointMessage;
        REQUIRE(monitor.recv(endpointMessage).has_value());
        REQUIRE(eventMessage.size() == sizeof(uint16_t) + sizeof(uint32_t));
        std::memcpy(&event, eventMessage.data(), sizeof(event));
        return true;
    }

    /*
     * Count the events of a monitor by their event id that arrive within the duration.
     */
    [[nodiscard]] static std::map<uint16_t, size_t> countEvents(
        zmq::socket_t &monitor, const std::chrono::milliseconds duration)
    {
        std::map<uint16_t, size_t> eventCounts;
        const std::chrono::steady_clock::time_point endTime = std::chrono::steady_clock::now()
                                                              + duration;
        while (std::chrono::steady_clock::now() < endTime) {
            uint16_t event = 0;
            if (!readEvent(monitor, event)) {
                std::this_thread::sleep_for(PollPeriod);
                continue;
            }
            ++eventCounts[event];
        }
        return eventCounts;
    }

    /*
     * Count the events of a monitor until one event id has arrived the given times, then for the retry window more.
     */
    [[nodiscard]] static std::map<uint16_t, size_t> countEventsAfter(zmq::socket_t &monitor,
                                                                     const uint16_t lastEvent,
                                                                     const size_t lastCount)
    {
        // the wait is long, Windows tries a refused connect again before it reports the refusal
        std::map<uint16_t, size_t> eventCounts;
        const std::chrono::steady_clock::time_point endTime = std::chrono::steady_clock::now()
                                                              + RefusalTimeout;
        while (std::chrono::steady_clock::now() < endTime
               && (eventCounts.count(lastEvent) == 0 || eventCounts.at(lastEvent) < lastCount)) {
            uint16_t event = 0;
            if (!readEvent(monitor, event)) {
                std::this_thread::sleep_for(PollPeriod);
                continue;
            }
            ++eventCounts[event];
        }

        // an event that follows the last one, a retry after a refusal among them, arrives within the window
        const std::map<uint16_t, size_t> laterCounts = countEvents(monitor, RetryWindow);
        std::for_each(laterCounts.cbegin(),
                      laterCounts.cend(),
                      [&eventCounts](const std::pair<const uint16_t, size_t> &laterCount) {
                          eventCounts[laterCount.first] += laterCount.second;
                      });
        return eventCounts;
    }

    /*
     * Get the port of a socket bound to the wildcard port of the loopback address.
     */
    [[nodiscard]] static uint16_t getBoundPort(zmq::socket_t &socket)
    {
        // the port follows the last colon of the endpoint
        const std::string endpoint = socket.get(zmq::sockopt::last_endpoint);
        return static_cast<uint16_t>(std::stoul(endpoint.substr(endpoint.rfind(':') + 1)));
    }

    // delete copy and move operators
    TestDraftPresence(const TestDraftPresence &other) = delete;
    TestDraftPresence &operator=(const TestDraftPresence &other) = delete;
    TestDraftPresence(TestDraftPresence &&other) noexcept = delete;
    TestDraftPresence &operator=(TestDraftPresence &&other) noexcept = delete;

protected:
    static constexpr std::chrono::milliseconds ReceiveTimeout = std::chrono::milliseconds(2000);
    static constexpr std::chrono::milliseconds SilenceTimeout = std::chrono::milliseconds(200);
    static constexpr std::chrono::milliseconds PollPeriod = std::chrono::milliseconds(5);
    static constexpr std::chrono::milliseconds RetryWindow = std::chrono::milliseconds(600);
    static constexpr std::chrono::milliseconds RefusalTimeout = std::chrono::milliseconds(10000);
    static constexpr int ShortReconnectPeriod = 50; // milliseconds between two reconnects
    static constexpr int ShortHandshakeTimeout = 50; // milliseconds of a handshake without a greeting

    zmq::context_t context; // context of the sockets
};

TEST_CASE_METHOD(TestDraftPresence,
                 "Router notifies a connect and a disconnect with an empty message from the peer",
                 "[DraftPresence][testRouterNotify]")
{
    // the default is off, both values together are 3 and a larger mask is refused
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    REQUIRE(router.get(zmq::sockopt::router_notify) == 0);
    router.set(zmq::sockopt::router_notify, ZMQ_NOTIFY_CONNECT | ZMQ_NOTIFY_DISCONNECT);
    REQUIRE(router.get(zmq::sockopt::router_notify) == ZMQ_NOTIFY_CONNECT + ZMQ_NOTIFY_DISCONNECT);
    const int tooLargeMask = (ZMQ_NOTIFY_CONNECT | ZMQ_NOTIFY_DISCONNECT) + 1;
    REQUIRE(zmq_setsockopt(router.handle(), ZMQ_ROUTER_NOTIFY, &tooLargeMask, sizeof(tooLargeMask))
            == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // only a ROUTER takes the notifications
    zmq::socket_t player = openSocket(zmq::socket_type::dealer);
    const int notifyConnect = ZMQ_NOTIFY_CONNECT;
    REQUIRE(zmq_setsockopt(player.handle(), ZMQ_ROUTER_NOTIFY, &notifyConnect, sizeof(notifyConnect))
            == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // the connect of a player arrives as its routing id and an empty frame
    router.bind(TestSupport::getWildcardEndpoint());
    player.set(zmq::sockopt::routing_id, "P1");
    player.connect(router.get(zmq::sockopt::last_endpoint));
    REQUIRE(receiveTexts(router) == std::vector<std::string>({"P1", ""}));

    // an empty message of the player itself looks the same, the notification has no flag
    player.send(zmq::message_t(), zmq::send_flags::none);
    REQUIRE(receiveTexts(router) == std::vector<std::string>({"P1", ""}));

    // the close of the player arrives the same way
    player.close();
    REQUIRE(receiveTexts(router) == std::vector<std::string>({"P1", ""}));
}

TEST_CASE_METHOD(
    TestDraftPresence,
    "Hello on every connection, hiccup on the client, disconnect message on the server",
    "[DraftPresence][testHelloDisconnectHiccup]")
{
    // the server keeps a message for a peer that leaves
    zmq::socket_t server = openSocket(zmq::socket_type::router);
    REQUIRE(setMessageOption(server, ZMQ_DISCONNECT_MSG, "bye"));
    server.bind(TestSupport::getWildcardEndpoint());
    const std::string endpoint = server.get(zmq::sockopt::last_endpoint);
    const uint16_t port = getBoundPort(server);

    // the client greets every connection and hears from libzmq when one drops
    zmq::socket_t client = openSocket(zmq::socket_type::dealer);
    client.set(zmq::sockopt::routing_id, "D1");
    client.set(zmq::sockopt::reconnect_ivl, ShortReconnectPeriod);
    REQUIRE(setMessageOption(client, ZMQ_HELLO_MSG, "hello"));
    REQUIRE(setMessageOption(client, ZMQ_HICCUP_MSG, "hiccup"));
    client.connect(endpoint);
    REQUIRE(receiveTexts(server) == std::vector<std::string>({"D1", "hello"}));

    // the server goes away, the client reads the hiccup before any reconnect
    server.close();
    REQUIRE(receiveTexts(client) == std::vector<std::string>({"hiccup"}));

    // a new server on the same port gets the hello of the reconnect
    zmq::socket_t newServer = openSocket(zmq::socket_type::router);
    REQUIRE(setMessageOption(newServer, ZMQ_DISCONNECT_MSG, "bye"));
    REQUIRE(TestSupport::waitFor([&newServer, port]() {
        return zmq_bind(newServer.handle(),
                        Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, port).c_str())
               == 0;
    }));
    REQUIRE(receiveTexts(newServer) == std::vector<std::string>({"D1", "hello"}));

    // the client leaves, the server reads the disconnect message under its routing id
    client.close();
    REQUIRE(receiveTexts(newServer) == std::vector<std::string>({"D1", "bye"}));
}

TEST_CASE_METHOD(TestDraftPresence,
                 "Presence messages on a socket type without them return 0 and do nothing",
                 "[DraftPresence][testIgnoringSocketTypes]")
{
    // a ROUTER stores a hiccup message, a PUB a hello message and a DEALER a disconnect message
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    REQUIRE(setMessageOption(router, ZMQ_HICCUP_MSG, "hiccup"));
    zmq::socket_t publisher = openSocket(zmq::socket_type::pub);
    REQUIRE(setMessageOption(publisher, ZMQ_HELLO_MSG, "hello"));
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    REQUIRE(setMessageOption(dealer, ZMQ_DISCONNECT_MSG, "bye"));

    // the subscriber of the PUB receives no hello
    publisher.bind(TestSupport::getWildcardEndpoint());
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::subscribe, "");
    subscriber.set(zmq::sockopt::rcvtimeo, static_cast<int>(SilenceTimeout.count()));
    subscriber.connect(publisher.get(zmq::sockopt::last_endpoint));
    REQUIRE(receiveTexts(subscriber).empty());

    // the DEALER that accepted a peer and lost it reads no disconnect message
    dealer.bind(TestSupport::getWildcardEndpoint());
    dealer.set(zmq::sockopt::rcvtimeo, static_cast<int>(SilenceTimeout.count()));
    zmq::socket_t peer = openSocket(zmq::socket_type::dealer);
    peer.connect(dealer.get(zmq::sockopt::last_endpoint));
    peer.send(zmq::str_buffer("ping"), zmq::send_flags::none);
    dealer.set(zmq::sockopt::rcvtimeo, static_cast<int>(ReceiveTimeout.count()));
    REQUIRE(receiveTexts(dealer) == std::vector<std::string>({"ping"}));
    peer.close();
    dealer.set(zmq::sockopt::rcvtimeo, static_cast<int>(SilenceTimeout.count()));
    REQUIRE(receiveTexts(dealer).empty());
}

TEST_CASE_METHOD(TestDraftPresence,
                 "Reconnect stop ends the retries of a refused connect and of a failed handshake",
                 "[DraftPresence][testReconnectStop]")
{
    // a port that nobody listens on, from a context of its own whose end waits until libzmq closed the listener
    uint16_t closedPort = 0;
    {
        zmq::context_t placeholderContext;
        zmq::socket_t placeholder(placeholderContext, zmq::socket_type::pull);
        placeholder.set(zmq::sockopt::linger, 0);
        placeholder.bind(TestSupport::getWildcardEndpoint());
        closedPort = getBoundPort(placeholder);
    }
    const std::string closedEndpoint = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                                closedPort);

    // without the option the client retries every reconnect period
    zmq::socket_t retrying = openSocket(zmq::socket_type::dealer);
    retrying.set(zmq::sockopt::reconnect_ivl, ShortReconnectPeriod);
    REQUIRE(retrying.get(zmq::sockopt::reconnect_stop) == 0);
    zmq::socket_t retryingMonitor = openMonitor(retrying,
                                                TestSupport::getUniqueInprocEndpoint(
                                                    "presence.retrying"));
    retrying.connect(closedEndpoint);
    const std::map<uint16_t, size_t> retryingCounts = countEventsAfter(retryingMonitor,
                                                                       ZMQ_EVENT_CONNECT_RETRIED,
                                                                       2);
    REQUIRE(retryingCounts.count(ZMQ_EVENT_CONNECT_RETRIED) == static_cast<size_t>(1));
    REQUIRE(retryingCounts.at(ZMQ_EVENT_CONNECT_RETRIED) >= static_cast<size_t>(2));

    // with a stop on a refused connect the first refusal ends the connect, no retry follows
    zmq::socket_t stopping = openSocket(zmq::socket_type::dealer);
    stopping.set(zmq::sockopt::reconnect_ivl, ShortReconnectPeriod);
    stopping.set(zmq::sockopt::reconnect_stop, ZMQ_RECONNECT_STOP_CONN_REFUSED);
    REQUIRE(stopping.get(zmq::sockopt::reconnect_stop) == ZMQ_RECONNECT_STOP_CONN_REFUSED);
    zmq::socket_t stoppingMonitor = openMonitor(stopping,
                                                TestSupport::getUniqueInprocEndpoint(
                                                    "presence.stopping"));
    stopping.connect(closedEndpoint);
    const std::map<uint16_t, size_t> stoppingCounts = countEventsAfter(stoppingMonitor,
                                                                       ZMQ_EVENT_CLOSED,
                                                                       1);
    REQUIRE(stoppingCounts.count(ZMQ_EVENT_CONNECT_RETRIED) == static_cast<size_t>(0));
    REQUIRE(stoppingCounts.count(ZMQ_EVENT_CONNECT_DELAYED) == static_cast<size_t>(1));
    REQUIRE(stoppingCounts.at(ZMQ_EVENT_CONNECT_DELAYED) == static_cast<size_t>(1));
    REQUIRE(stoppingCounts.count(ZMQ_EVENT_CLOSED) == static_cast<size_t>(1));

    // a STREAM peer never greets, the handshake times out and the client connects again
    zmq::socket_t silentPeer = openSocket(zmq::socket_type::stream);
    silentPeer.bind(TestSupport::getWildcardEndpoint());
    const std::string silentEndpoint = silentPeer.get(zmq::sockopt::last_endpoint);
    zmq::socket_t greeting = openSocket(zmq::socket_type::dealer);
    greeting.set(zmq::sockopt::reconnect_ivl, ShortReconnectPeriod);
    greeting.set(zmq::sockopt::handshake_ivl, ShortHandshakeTimeout);
    zmq::socket_t greetingMonitor = openMonitor(greeting,
                                                TestSupport::getUniqueInprocEndpoint(
                                                    "presence.greeting"));
    greeting.connect(silentEndpoint);
    const std::map<uint16_t, size_t> greetingCounts = countEvents(greetingMonitor, RetryWindow);
    REQUIRE(greetingCounts.count(ZMQ_EVENT_CONNECTED) == static_cast<size_t>(1));
    REQUIRE(greetingCounts.at(ZMQ_EVENT_CONNECTED) >= static_cast<size_t>(2));

    // with a stop on a failed handshake the first timeout ends the connect
    zmq::socket_t giving = openSocket(zmq::socket_type::dealer);
    giving.set(zmq::sockopt::reconnect_ivl, ShortReconnectPeriod);
    giving.set(zmq::sockopt::handshake_ivl, ShortHandshakeTimeout);
    giving.set(zmq::sockopt::reconnect_stop, ZMQ_RECONNECT_STOP_HANDSHAKE_FAILED);
    zmq::socket_t givingMonitor = openMonitor(giving,
                                              TestSupport::getUniqueInprocEndpoint(
                                                  "presence.giving"));
    giving.connect(silentEndpoint);
    const std::map<uint16_t, size_t> givingCounts = countEvents(givingMonitor, RetryWindow);
    REQUIRE(givingCounts.count(ZMQ_EVENT_CONNECTED) == static_cast<size_t>(1));
    REQUIRE(givingCounts.at(ZMQ_EVENT_CONNECTED) == static_cast<size_t>(1));
    REQUIRE(givingCounts.count(ZMQ_EVENT_HANDSHAKE_FAILED_NO_DETAIL) == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestDraftPresence,
                 "Reconnect stop after a disconnect ends the ipc retries of a refused connect",
                 "[DraftPresence][testReconnectStopAfterDisconnect]")
{
    // an abstract ipc name without a listener refuses the connect with ECONNREFUSED, a feature of Linux sockets
    if (NETCOM_TEST_EXPECTED_LINUX_OPTIONS == 0) {
        SKIP("abstract ipc names are a feature of Linux sockets");
    }
    const std::string refusedEndpoint = Endpoint::getAbstractIpcEndpoint(
        TestSupport::getUniqueInprocEndpoint("refused").substr(std::string("inproc://").size()));

    // two clients disconnect an endpoint, only one of them has the flag
    zmq::socket_t server = openSocket(zmq::socket_type::router);
    server.bind(TestSupport::getWildcardEndpoint());
    const std::string serverEndpoint = server.get(zmq::sockopt::last_endpoint);
    zmq::socket_t retrying = openSocket(zmq::socket_type::dealer);
    retrying.set(zmq::sockopt::reconnect_ivl, ShortReconnectPeriod);
    zmq::socket_t stopping = openSocket(zmq::socket_type::dealer);
    stopping.set(zmq::sockopt::reconnect_ivl, ShortReconnectPeriod);
    stopping.set(zmq::sockopt::reconnect_stop, ZMQ_RECONNECT_STOP_AFTER_DISCONNECT);
    retrying.connect(serverEndpoint);
    stopping.connect(serverEndpoint);
    retrying.disconnect(serverEndpoint);
    stopping.disconnect(serverEndpoint);

    // without the flag the refused ipc connect retries every reconnect period
    zmq::socket_t retryingMonitor = openMonitor(retrying,
                                                TestSupport::getUniqueInprocEndpoint(
                                                    "presence.retrying.ipc"));
    retrying.connect(refusedEndpoint);
    const std::map<uint16_t, size_t> retryingCounts = countEvents(retryingMonitor, RetryWindow);
    REQUIRE(retryingCounts.count(ZMQ_EVENT_CONNECT_RETRIED) == static_cast<size_t>(1));
    REQUIRE(retryingCounts.at(ZMQ_EVENT_CONNECT_RETRIED) >= static_cast<size_t>(2));

    /*
     * With the flag, after a disconnect of the socket, the first refusal ends the connect.
     * NOTE: libzmq 4.3.5 never initialises the flag of the disconnect, valgrind reports ipc_connecter.cpp:79.
     * So before any disconnect of the socket the first refusal may end the connect as well.
     */
    zmq::socket_t stoppingMonitor = openMonitor(stopping,
                                                TestSupport::getUniqueInprocEndpoint(
                                                    "presence.stopping.ipc"));
    stopping.connect(refusedEndpoint);
    const std::map<uint16_t, size_t> stoppingCounts = countEvents(stoppingMonitor, RetryWindow);
    REQUIRE(stoppingCounts.count(ZMQ_EVENT_CLOSED) == static_cast<size_t>(1));
    REQUIRE(stoppingCounts.at(ZMQ_EVENT_CLOSED) == static_cast<size_t>(1));
    REQUIRE(stoppingCounts.count(ZMQ_EVENT_CONNECT_RETRIED) == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestDraftPresence,
                 "Message properties name the routing id, socket type and address of the peer",
                 "[DraftPresence][testPropertyNames]")
{
    // a DEALER with a routing id sends to a ROUTER over tcp
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    router.bind(TestSupport::getWildcardEndpoint());
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    dealer.set(zmq::sockopt::routing_id, "P7");
    dealer.connect(router.get(zmq::sockopt::last_endpoint));
    dealer.send(zmq::str_buffer("move"), zmq::send_flags::none);
    zmq::message_t routingId;
    zmq::message_t body;
    REQUIRE(router.recv(routingId).has_value());
    REQUIRE(router.recv(body).has_value());

    // the handshake stores the routing id under its wire name Identity, the name Routing-Id finds nothing
    REQUIRE(std::string(ZMQ_MSG_PROPERTY_ROUTING_ID) == "Routing-Id");
    REQUIRE(zmq_msg_gets(body.handle(), ZMQ_MSG_PROPERTY_ROUTING_ID) == nullptr);
    REQUIRE(getProperty(body, "Identity") == "P7");

    // the socket type comes from the handshake too, the engine adds the address
    REQUIRE(getProperty(body, ZMQ_MSG_PROPERTY_SOCKET_TYPE) == "DEALER");
    REQUIRE(getProperty(body, ZMQ_MSG_PROPERTY_PEER_ADDRESS) == Settings::LOOPBACK_ADDRESS);

    // without ZAP the user id is no property of the message
    REQUIRE(zmq_msg_gets(body.handle(), ZMQ_MSG_PROPERTY_USER_ID) == nullptr);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestDraftPresence,
                 "Socket of netcom applies the presence options and refuses a notify on a DEALER",
                 "[DraftPresence][testSocketOptions]")
{
    // a ROUTER of netcom with notifications and a disconnect message
    Context::Context netcomContext;
    SocketOptions::SocketOptions serverOptions;
    serverOptions.routerNotify = ZMQ_NOTIFY_CONNECT | ZMQ_NOTIFY_DISCONNECT;
    serverOptions.disconnectMessage = {'b', 'y', 'e'};
    Socket::Socket server(netcomContext, Definitions::SocketType::ROUTER, "lobby");
    REQUIRE(server.open(serverOptions) == Definitions::SocketStatusType::OPENED);
    int routerNotify = 0;
    size_t routerNotifySize = sizeof(routerNotify);
    REQUIRE(zmq_getsockopt(server.getHandle(), ZMQ_ROUTER_NOTIFY, &routerNotify, &routerNotifySize)
            == 0);
    REQUIRE(routerNotify == serverOptions.routerNotify);

    // a DEALER of netcom with a hello and a stop on a refused connect
    SocketOptions::SocketOptions clientOptions;
    clientOptions.helloMessage = {'h', 'i'};
    clientOptions.hiccupMessage = {'l', 'o', 's', 't'};
    clientOptions.reconnectStop = ZMQ_RECONNECT_STOP_CONN_REFUSED;
    Socket::Socket client(netcomContext, Definitions::SocketType::DEALER, "player");
    REQUIRE(client.open(clientOptions) == Definitions::SocketStatusType::OPENED);
    int reconnectStop = 0;
    size_t reconnectStopSize = sizeof(reconnectStop);
    REQUIRE(
        zmq_getsockopt(client.getHandle(), ZMQ_RECONNECT_STOP, &reconnectStop, &reconnectStopSize)
        == 0);
    REQUIRE(reconnectStop == ZMQ_RECONNECT_STOP_CONN_REFUSED);

    // libzmq refuses a notify on a DEALER, the open names the field
    clientOptions.routerNotify = ZMQ_NOTIFY_CONNECT;
    Socket::Socket refused(netcomContext, Definitions::SocketType::DEALER, "refused");
    REQUIRE(refused.open(clientOptions) == Definitions::SocketStatusType::OPTION_FAILED);
}
