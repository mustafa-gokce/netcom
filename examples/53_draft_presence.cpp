#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../transport/include/Capability.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

/*
 * Wait up to the timeout for the condition and get false when it still fails.
 */
[[nodiscard]] bool waitUntil(std::chrono::milliseconds timeout,
                             const std::function<bool()> &condition);

/*
 * Print a PASS or FAIL line with the text and count a failure.
 */
void printCheck(const std::string &text, bool correct, size_t &mismatchCount);

/*
 * Receive the next message of a socket within the receive timeout as one text per frame.
 * Get an empty list when nothing arrived in time.
 */
[[nodiscard]] std::vector<std::string> receiveTexts(netcom::Socket::Socket &socket);

/*
 * Get a property of a received frame as text, empty when the frame has no such property.
 */
[[nodiscard]] std::string getProperty(zmq::message_t &frame, const char *name);

/*
 * Get the port of a socket bound to a TCP wildcard endpoint.
 */
[[nodiscard]] uint16_t getBoundPort(const netcom::Socket::Socket &socket);

/*
 * Track three players in a lobby by the notifications of a ROUTER, and read the properties of a message.
 */
void runLobbyStep(netcom::Context::Context &context, size_t &mismatchCount);

/*
 * Run the hello, the hiccup and the disconnect message of one connection that breaks and comes back.
 */
void runMessageStep(netcom::Context::Context &context, size_t &mismatchCount);

/*
 * Set presence messages on socket types that never send them.
 */
void runIgnoredStep(zmq::context_t &context, size_t &mismatchCount);

/*
 * Count the monitor events of a connect to a closed port over the window, with and without a reconnect stop.
 */
void runReconnectStopStep(netcom::Context::Context &context,
                          std::chrono::milliseconds window,
                          size_t &mismatchCount);

/*
 * Connect a DEALER to the endpoint for the window and count its connect, retry and close events by name.
 */
[[nodiscard]] std::map<std::string, size_t> countConnectEvents(netcom::Context::Context &context,
                                                               const std::string &endpoint,
                                                               int reconnectStop,
                                                               std::chrono::milliseconds window);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockPresencePlan
{
    // numbers of the lobby and of its players
    static constexpr std::chrono::milliseconds receiveTimeout = std::chrono::milliseconds(2000);
    static constexpr std::chrono::milliseconds pollPeriod = std::chrono::milliseconds(5);
    static constexpr std::chrono::milliseconds reconnectPeriod = std::chrono::milliseconds(50);
    static constexpr uint64_t defaultWindow = 600;   // milliseconds of the reconnect stop step
    static constexpr uint64_t minimumWindow = 100;   // shortest window that sees a retry
    static constexpr uint64_t maximumWindow = 10000; // longest window of the step
};

} // namespace

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_53_draft_presence", "");
    commandLine
        .addNumberOption("--window",
                         "MSEC",
                         "time of each connect to the closed port in the reconnect stop step",
                         MockPresencePlan::defaultWindow,
                         MockPresencePlan::minimumWindow,
                         MockPresencePlan::maximumWindow);
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    Utils::printLine(Capability::getCapabilityText(Capability::getCapabilityReport()));

    // the lobby, the presence messages, the ignoring socket types and the reconnect stop
    size_t mismatchCount = 0;
    Context::Context context;
    runLobbyStep(context, mismatchCount);
    runMessageStep(context, mismatchCount);
    zmq::context_t cppzmqContext;
    runIgnoredStep(cppzmqContext, mismatchCount);
    runReconnectStopStep(context,
                         std::chrono::milliseconds(commandLine.getNumber("--window")),
                         mismatchCount);

    // report the result
    if (mismatchCount != 0) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("every step behaved as expected");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

bool waitUntil(const std::chrono::milliseconds timeout, const std::function<bool()> &condition)
{
    // check the condition until the deadline
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                           + timeout;
    while (!condition()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(MockPresencePlan::pollPeriod);
    }
    return true;
}

void printCheck(const std::string &text, const bool correct, size_t &mismatchCount)
{
    using namespace netcom;

    // print the line
    Utils::printLine(std::string(correct ? "PASS " : "FAIL ") + text);

    // count a failure
    if (!correct) {
        ++mismatchCount;
    }
}

std::vector<std::string> receiveTexts(netcom::Socket::Socket &socket)
{
    using namespace netcom;

    // poll the socket without blocking until a message is there
    std::vector<zmq::message_t> frames;
    const bool received = waitUntil(MockPresencePlan::receiveTimeout, [&socket, &frames]() {
        return socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    });

    // one text per frame
    std::vector<std::string> texts;
    if (!received) {
        return texts;
    }
    std::for_each(frames.cbegin(), frames.cend(), [&texts](const zmq::message_t &frame) {
        texts.push_back(frame.to_string());
    });
    return texts;
}

std::string getProperty(zmq::message_t &frame, const char *name)
{
    // libzmq gives a null pointer for a name that the frame does not carry
    const char *value = zmq_msg_gets(frame.handle(), name);
    return value == nullptr ? std::string() : std::string(value);
}

uint16_t getBoundPort(const netcom::Socket::Socket &socket)
{
    // the port follows the last colon of the endpoint
    const std::string endpoint = socket.getLastEndpoint();
    return static_cast<uint16_t>(std::stoul(endpoint.substr(endpoint.rfind(':') + 1)));
}

void runLobbyStep(netcom::Context::Context &context, size_t &mismatchCount)
{
    using namespace netcom;

    // the lobby ROUTER announces every connect and every disconnect of a player
    SocketOptions::SocketOptions lobbyOptions;
    lobbyOptions.routerNotify = ZMQ_NOTIFY_CONNECT | ZMQ_NOTIFY_DISCONNECT;
    Socket::Socket lobby(context, Definitions::SocketType::ROUTER, "lobby");
    printCheck("the lobby ROUTER opens with ZMQ_ROUTER_NOTIFY 3 and binds",
               lobby.open(lobbyOptions) == Definitions::SocketStatusType::OPENED
                   && lobby.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
                          == Definitions::SocketStatusType::BOUND,
               mismatchCount);

    // three players with routing ids connect, each one arrives as its id and an empty frame
    const std::vector<std::string> playerNames = {"P1", "P2", "P3"};
    std::map<std::string, std::unique_ptr<Socket::Socket>> players;
    std::for_each(playerNames.cbegin(),
                  playerNames.cend(),
                  [&context, &lobby, &players, &mismatchCount](const std::string &name) {
                      // the routing id is the name of the player
                      SocketOptions::SocketOptions playerOptions;
                      playerOptions.routingId.assign(name.cbegin(), name.cend());
                      players[name].reset(
                          new Socket::Socket(context, Definitions::SocketType::DEALER, name));
                      if (players[name]->open(playerOptions) != Definitions::SocketStatusType::OPENED
                          || players[name]->connect(lobby.getLastEndpoint())
                                 != Definitions::SocketStatusType::CONNECTED) {
                          printCheck("player " + name + " connects", false, mismatchCount);
                      }
                  });
    std::set<std::string> present;
    for (size_t index = 0; index < players.size(); ++index) {
        const std::vector<std::string> texts = receiveTexts(lobby);
        if (texts.size() == 2 && texts.at(1).empty()) {
            Utils::printLine("presence: " + texts.at(0) + " joined");
            present.insert(texts.at(0));
        }
    }
    printCheck("the lobby read three notifications [P1][], [P2][] and [P3][]",
               present == std::set<std::string>({"P1", "P2", "P3"}),
               mismatchCount);

    /*
     * A message of a player carries its socket type and its address as properties.
     * NOTE: libzmq 4.3.5 keeps the routing id under its wire name Identity, so ZMQ_MSG_PROPERTY_ROUTING_ID finds nothing.
     */
    std::vector<zmq::message_t> moveFrames;
    moveFrames.emplace_back(std::string("move"));
    const bool moveSent = players.at("P3")->send(moveFrames, false)
                          == Definitions::SocketStatusType::SENT;
    std::vector<zmq::message_t> receivedFrames;
    const bool moveReceived = moveSent
                              && waitUntil(MockPresencePlan::receiveTimeout,
                                           [&lobby, &receivedFrames]() {
                                               return lobby.receive(receivedFrames, true)
                                                      == Definitions::SocketStatusType::RECEIVED;
                                           });
    printCheck("the move of P3 has Identity P3, Socket-Type DEALER and Peer-Address "
                   + std::string(Settings::LOOPBACK_ADDRESS) + ", Routing-Id is empty",
               moveReceived && receivedFrames.size() == 2
                   && getProperty(receivedFrames.at(1), "Identity") == "P3"
                   && getProperty(receivedFrames.at(1), ZMQ_MSG_PROPERTY_SOCKET_TYPE) == "DEALER"
                   && getProperty(receivedFrames.at(1), ZMQ_MSG_PROPERTY_PEER_ADDRESS)
                          == Settings::LOOPBACK_ADDRESS
                   && getProperty(receivedFrames.at(1), ZMQ_MSG_PROPERTY_ROUTING_ID).empty(),
               mismatchCount);

    // a player that leaves arrives the same way, the lobby knows it from its own list
    players.at("P2")->close();
    const std::vector<std::string> leaveTexts = receiveTexts(lobby);
    const bool leaveRead = leaveTexts == std::vector<std::string>({"P2", ""})
                           && present.erase("P2") == 1;
    if (leaveRead) {
        Utils::printLine("presence: P2 left");
    }
    printCheck("the lobby read [P2][] when P2 closed, P1 and P3 stay",
               leaveRead && present == std::set<std::string>({"P1", "P3"}),
               mismatchCount);

    // close the players and the lobby
    players.clear();
    lobby.close();
}

void runMessageStep(netcom::Context::Context &context, size_t &mismatchCount)
{
    using namespace netcom;

    // the server keeps a message for a client that leaves
    SocketOptions::SocketOptions serverOptions;
    serverOptions.disconnectMessage = {'b', 'y', 'e'};
    std::unique_ptr<Socket::Socket> server(
        new Socket::Socket(context, Definitions::SocketType::ROUTER, "server"));
    const bool serverBound = server->open(serverOptions) == Definitions::SocketStatusType::OPENED
                             && server->bind(
                                    Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
                                    == Definitions::SocketStatusType::BOUND;
    const uint16_t port = serverBound ? getBoundPort(*server) : 0;

    // the client greets every connection and hears from libzmq when its connection drops
    SocketOptions::SocketOptions clientOptions;
    clientOptions.routingId = {'D', '1'};
    clientOptions.helloMessage = {'h', 'e', 'l', 'l', 'o'};
    clientOptions.hiccupMessage = {'h', 'i', 'c', 'c', 'u', 'p'};
    clientOptions.reconnectPeriod = MockPresencePlan::reconnectPeriod;
    Socket::Socket client(context, Definitions::SocketType::DEALER, "client");
    const bool clientConnected = serverBound
                                 && client.open(clientOptions)
                                        == Definitions::SocketStatusType::OPENED
                                 && client.connect(server->getLastEndpoint())
                                        == Definitions::SocketStatusType::CONNECTED;
    printCheck("the server reads [D1][hello] on the connect",
               clientConnected && receiveTexts(*server) == std::vector<std::string>({"D1", "hello"}),
               mismatchCount);

    // the server goes away, the client reads the hiccup before any reconnect
    server.reset(nullptr);
    printCheck("the client reads [hiccup] when the server closed",
               receiveTexts(client) == std::vector<std::string>({"hiccup"}),
               mismatchCount);

    // a new server on the same port gets the hello of the reconnect
    server.reset(new Socket::Socket(context, Definitions::SocketType::ROUTER, "server"));
    const bool newServerBound
        = server->open(serverOptions) == Definitions::SocketStatusType::OPENED
          && waitUntil(MockPresencePlan::receiveTimeout, [&server, port]() {
                 return server->bind(Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, port))
                        == Definitions::SocketStatusType::BOUND;
             });
    printCheck("a new server on port " + std::to_string(port) + " reads [D1][hello] again",
               newServerBound && receiveTexts(*server) == std::vector<std::string>({"D1", "hello"}),
               mismatchCount);

    // the client leaves, the server reads the disconnect message under the routing id
    client.close();
    printCheck("the server reads [D1][bye] when the client closed",
               receiveTexts(*server) == std::vector<std::string>({"D1", "bye"}),
               mismatchCount);
    server.reset(nullptr);
}

void runIgnoredStep(zmq::context_t &context, size_t &mismatchCount)
{
    // a ROUTER sends no hiccup and a PUB no hello, libzmq stores the bytes all the same
    static constexpr char hiccupText[] = "hiccup";
    static constexpr char helloText[] = "hello";
    zmq::socket_t router(context, zmq::socket_type::router);
    zmq::socket_t publisher(context, zmq::socket_type::pub);
    router.set(zmq::sockopt::linger, 0);
    publisher.set(zmq::sockopt::linger, 0);
    printCheck("ZMQ_HICCUP_MSG on a ROUTER and ZMQ_HELLO_MSG on a PUB are accepted with 0",
               zmq_setsockopt(router.handle(), ZMQ_HICCUP_MSG, hiccupText, std::strlen(hiccupText))
                       == 0
                   && zmq_setsockopt(publisher.handle(),
                                     ZMQ_HELLO_MSG,
                                     helloText,
                                     std::strlen(helloText))
                          == 0,
               mismatchCount);
}

void runReconnectStopStep(netcom::Context::Context &context,
                          const std::chrono::milliseconds window,
                          size_t &mismatchCount)
{
    using namespace netcom;

    // a port that nobody listens on, from a context of its own whose end waits until libzmq closed the listener
    uint16_t closedPort = 0;
    {
        Context::Context placeholderContext;
        Socket::Socket placeholder(placeholderContext, Definitions::SocketType::PULL, "placeholder");
        if (placeholder.open() == Definitions::SocketStatusType::OPENED
            && placeholder.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
                   == Definitions::SocketStatusType::BOUND) {
            closedPort = getBoundPort(placeholder);
        }
    }
    const std::string closedEndpoint = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                                closedPort);

    // without the option the client retries every reconnect period
    std::map<std::string, size_t> retryingCounts = countConnectEvents(context,
                                                                      closedEndpoint,
                                                                      0,
                                                                      window);
    Utils::printLine("without ZMQ_RECONNECT_STOP over " + std::to_string(window.count())
                     + " ms: CONNECT_DELAYED " + std::to_string(retryingCounts["CONNECT_DELAYED"])
                     + ", CONNECT_RETRIED " + std::to_string(retryingCounts["CONNECT_RETRIED"])
                     + ", CLOSED " + std::to_string(retryingCounts["CLOSED"]));
    printCheck("without the option the refused connect retries at least twice",
               retryingCounts["CONNECT_RETRIED"] >= 2,
               mismatchCount);

    // with a stop on a refused connect the first refusal ends the connect
    std::map<std::string, size_t> stoppingCounts
        = countConnectEvents(context, closedEndpoint, ZMQ_RECONNECT_STOP_CONN_REFUSED, window);
    Utils::printLine("with ZMQ_RECONNECT_STOP_CONN_REFUSED: CONNECT_DELAYED "
                     + std::to_string(stoppingCounts["CONNECT_DELAYED"]) + ", CONNECT_RETRIED "
                     + std::to_string(stoppingCounts["CONNECT_RETRIED"]) + ", CLOSED "
                     + std::to_string(stoppingCounts["CLOSED"]));
    printCheck("with ZMQ_RECONNECT_STOP_CONN_REFUSED the counts are 1, 0 and 1",
               stoppingCounts["CONNECT_DELAYED"] == 1 && stoppingCounts["CONNECT_RETRIED"] == 0
                   && stoppingCounts["CLOSED"] == 1,
               mismatchCount);
}

std::map<std::string, size_t> countConnectEvents(netcom::Context::Context &context,
                                                 const std::string &endpoint,
                                                 const int reconnectStop,
                                                 const std::chrono::milliseconds window)
{
    using namespace netcom;

    // the client retries quickly, the reconnect stop comes from the field of SocketOptions
    std::map<std::string, size_t> eventCounts;
    SocketOptions::SocketOptions clientOptions;
    clientOptions.reconnectPeriod = MockPresencePlan::reconnectPeriod;
    clientOptions.reconnectStop = reconnectStop;
    Socket::Socket client(context, Definitions::SocketType::DEALER, "client");
    if (client.open(clientOptions) != Definitions::SocketStatusType::OPENED) {
        return eventCounts;
    }

    // a PAIR receives every event of the client before the connect starts
    const std::string monitorEndpoint = "inproc://presence.monitor."
                                        + std::to_string(reconnectStop);
    zmq::socket_t monitor(context.getContext(), zmq::socket_type::pair);
    monitor.set(zmq::sockopt::linger, 0);
    if (zmq_socket_monitor(client.getHandle(), monitorEndpoint.c_str(), ZMQ_EVENT_ALL) != 0) {
        return eventCounts;
    }
    monitor.connect(monitorEndpoint);
    if (client.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        return eventCounts;
    }

    // count the events by name until the window ends, the second frame of an event holds the endpoint
    const std::map<uint16_t, std::string> eventNames = {{ZMQ_EVENT_CONNECT_DELAYED,
                                                         "CONNECT_DELAYED"},
                                                        {ZMQ_EVENT_CONNECT_RETRIED,
                                                         "CONNECT_RETRIED"},
                                                        {ZMQ_EVENT_CLOSED, "CLOSED"}};
    const std::chrono::steady_clock::time_point endTime = std::chrono::steady_clock::now() + window;
    while (std::chrono::steady_clock::now() < endTime) {
        zmq::message_t eventMessage;
        zmq::message_t endpointMessage;
        if (!monitor.recv(eventMessage, zmq::recv_flags::dontwait).has_value()
            || !monitor.recv(endpointMessage).has_value()) {
            std::this_thread::sleep_for(MockPresencePlan::pollPeriod);
            continue;
        }
        uint16_t event = 0;
        std::memcpy(&event, eventMessage.data(), sizeof(event));
        const std::map<uint16_t, std::string>::const_iterator eventName = eventNames.find(event);
        if (eventName != eventNames.cend()) {
            ++eventCounts[eventName->second];
        }
    }

    // stop the monitor before the client closes
    [[maybe_unused]] const int stopResult = zmq_socket_monitor(client.getHandle(), nullptr, 0);
    client.close();
    return eventCounts;
}
