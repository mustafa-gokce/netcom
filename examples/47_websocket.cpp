#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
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
#include "../transport/include/Monitor.h"
#include "../transport/include/MonitorHandler.h"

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
 * Get a metadata property of a received message, "none" when the connection has no metadata.
 */
[[nodiscard]] std::string getPropertyText(zmq::message_t &message, const char *propertyName);

/*
 * Start the monitor of a socket on an inproc PAIR, get false when libzmq refuses it.
 */
[[nodiscard]] bool startMonitor(zmq::socket_t &socket,
                                zmq::socket_t &monitorSocket,
                                const std::string &monitorEndpoint);

/*
 * Read every event that waits on the PAIR of a monitor and print it.
 */
void readSocketEvents(zmq::socket_t &monitorSocket,
                      std::vector<netcom::MonitorHandler::SocketEvent> &socketEvents);

/*
 * Get the event of a ws handshake that failed with ZMQ_PROTOCOL_ERROR_WS_UNSPECIFIED, the end when there is none.
 */
[[nodiscard]] std::vector<netcom::MonitorHandler::SocketEvent>::const_iterator getFailedHandshake(
    const std::vector<netcom::MonitorHandler::SocketEvent> &socketEvents);

/*
 * Get true when the connection of the failed handshake was disconnected after the failure.
 */
[[nodiscard]] bool isDisconnectedAfter(
    const std::vector<netcom::MonitorHandler::SocketEvent> &socketEvents,
    std::vector<netcom::MonitorHandler::SocketEvent>::const_iterator failure);

/*
 * Run round trips of a REQ and a REP over the endpoint and check the replies and their properties.
 */
[[nodiscard]] bool runRequestReply(zmq::context_t &context,
                                   zmq::socket_t &replier,
                                   const std::string &endpoint,
                                   size_t roundTripCount);

/*
 * Send a GET without the upgrade headers from a STREAM to the port of the endpoint and get the monitor events.
 */
[[nodiscard]] std::vector<netcom::MonitorHandler::SocketEvent> runPlainGet(
    zmq::context_t &context, zmq::socket_t &monitorSocket, uint16_t port);

/*
 * Publish topics over the endpoint until the SUB hears the probe, then count what the SUB of one prefix receives.
 */
[[nodiscard]] bool runPublishSubscribe(zmq::context_t &context,
                                       const std::string &endpoint,
                                       size_t messageCount);

/*
 * Answer every request on the endpoint for the seconds and print the handshake failures of the monitor.
 */
[[nodiscard]] int serveRequests(zmq::context_t &context,
                                const std::string &endpoint,
                                std::chrono::seconds runTime);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockWebPlan
{
    // texts and timing of the WebSocket example
    static constexpr std::string_view monitorEndpoint
        = "inproc://websocket.monitor";                          // PAIR of the monitor
    static constexpr std::string_view requestText = "ping";      // body of every request
    static constexpr std::string_view replyPrefix = "pong to ";  // start of every reply
    static constexpr std::string_view topicPrefix = "fleet.";    // prefix that the SUB takes
    static constexpr std::string_view otherPrefix = "arena.";    // prefix that the SUB never sees
    static constexpr std::string_view probeText = "fleet.probe"; // shows that the SUB is subscribed
    static constexpr size_t roundTripCount = 4;
    static constexpr size_t publicationCount = 10;
    static constexpr std::chrono::milliseconds receiveTimeout = std::chrono::milliseconds(2000);
    static constexpr std::chrono::milliseconds probePeriod = std::chrono::milliseconds(20);
    static constexpr std::chrono::milliseconds eventTimeout = std::chrono::milliseconds(2000);
    static constexpr std::chrono::milliseconds servePeriod = std::chrono::milliseconds(100);
};

} // namespace

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t maximumServeSeconds = 3600;
    CommandLine::CommandLine commandLine("netcom_example_47_websocket", "");
    commandLine.addNumberOption("--port",
                                "PORT",
                                "port of ws://127.0.0.1:PORT/netcom",
                                Settings::WEBSOCKET_PORT,
                                1024,
                                65535);
    commandLine.addNumberOption("--serve",
                                "SECONDS",
                                "serve tools/zws_client.py for that long instead of the checks",
                                0,
                                0,
                                maximumServeSeconds);
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const uint16_t port = static_cast<uint16_t>(commandLine.getNumber("--port"));
    const std::string endpoint = Endpoint::getWebSocketEndpoint(Settings::LOOPBACK_ADDRESS,
                                                                port,
                                                                Settings::WEBSOCKET_PATH);

    // this build must have ws, which libzmq names in upper case
    size_t mismatchCount = 0;
    const Capability::CapabilityReport capabilityReport = Capability::getCapabilityReport();
    Utils::printLine(Capability::getCapabilityText(capabilityReport));
    Utils::printLine(Capability::getTransportText(capabilityReport));
    printCheck("zmq_has(\"WS\") is 1 in this build", zmq_has("WS") == 1, mismatchCount);
    printCheck("zmq_has(\"ws\") is 0, the name is upper case", zmq_has("ws") == 0, mismatchCount);
    if (!capabilityReport.wsAvailable) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the server mode answers a client that is not libzmq
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    if (commandLine.getNumber("--serve") > 0) {
        return serveRequests(context,
                             endpoint,
                             std::chrono::seconds(commandLine.getNumber("--serve")));
    }

    // a REP binds the endpoint with its path, last_endpoint names the path
    zmq::socket_t replier(context, zmq::socket_type::rep);
    replier.set(zmq::sockopt::linger, 0);
    replier.bind(endpoint);
    printCheck("last_endpoint of the REP is " + endpoint,
               replier.get(zmq::sockopt::last_endpoint) == endpoint,
               mismatchCount);
    zmq::socket_t monitorSocket(context, zmq::socket_type::pair);
    printCheck("the monitor of the REP started",
               startMonitor(replier, monitorSocket, std::string(MockWebPlan::monitorEndpoint)),
               mismatchCount);

    // requests over the endpoint, then over another path of the same port
    const bool roundTripsDone = runRequestReply(context,
                                                replier,
                                                endpoint,
                                                MockWebPlan::roundTripCount);
    Utils::printLine("round trip over " + endpoint + " ("
                     + std::to_string(roundTripsDone ? MockWebPlan::roundTripCount : 0) + ")");
    printCheck("every request got its reply over ws", roundTripsDone, mismatchCount);
    const std::string otherEndpoint = Endpoint::getWebSocketEndpoint(Settings::LOOPBACK_ADDRESS,
                                                                     port,
                                                                     "/other");
    printCheck("a REQ that asks for " + otherEndpoint
                   + " reaches the same REP: the server reads no path",
               runRequestReply(context, replier, otherEndpoint, 1),
               mismatchCount);

    // a plain GET without the upgrade fails the handshake
    const std::vector<MonitorHandler::SocketEvent> socketEvents = runPlainGet(context,
                                                                              monitorSocket,
                                                                              port);
    const std::vector<MonitorHandler::SocketEvent>::const_iterator failure = getFailedHandshake(
        socketEvents);
    printCheck("a plain GET gave HANDSHAKE_FAILED_PROTOCOL with ZMQ_PROTOCOL_ERROR_WS_UNSPECIFIED",
               failure != socketEvents.end(),
               mismatchCount);
    printCheck("DISCONNECTED of that connection followed the failed handshake",
               isDisconnectedAfter(socketEvents, failure),
               mismatchCount);
    zmq_socket_monitor(replier.handle(), nullptr, 0);
    replier.close();

    // a bind without a path takes the root path, the wildcard port is picked by the system
    zmq::socket_t rootReplier(context, zmq::socket_type::rep);
    rootReplier.set(zmq::sockopt::linger, 0);
    rootReplier.bind(std::string(Definitions::WS_ENDPOINT_PREFIX)
                     + std::string(Settings::LOOPBACK_ADDRESS) + ":"
                     + std::string(Definitions::WILDCARD_PORT));
    const std::string rootEndpoint = rootReplier.get(zmq::sockopt::last_endpoint);
    Utils::printLine("a bind of ws://127.0.0.1:* reports " + rootEndpoint);
    printCheck("last_endpoint without a path ends with /",
               !rootEndpoint.empty() && rootEndpoint.back() == Definitions::PATH_SEPARATOR,
               mismatchCount);
    rootReplier.close();

    // publish and subscribe over the endpoint of the REP that was closed
    printCheck("the SUB received every publication of its prefix and none of another one",
               runPublishSubscribe(context, endpoint, MockWebPlan::publicationCount),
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
    static constexpr std::chrono::milliseconds checkPeriod = std::chrono::milliseconds(1);
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                           + timeout;
    while (!condition()) {
        // do not wait beyond the deadline
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }

        // wait for the next check
        std::this_thread::sleep_for(checkPeriod);
    }

    // condition held successfully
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

std::string getPropertyText(zmq::message_t &message, const char *propertyName)
{
    // a client of bare ZWS2.0 runs no mechanism, so its messages carry no metadata, not even Peer-Address
    const char *property = zmq_msg_gets(message.handle(), propertyName);
    if (property == nullptr) {
        return "none";
    }
    return property;
}

bool startMonitor(zmq::socket_t &socket,
                  zmq::socket_t &monitorSocket,
                  const std::string &monitorEndpoint)
{
    // libzmq publishes the events on the inproc endpoint, the PAIR reads them
    if (zmq_socket_monitor(socket.handle(), monitorEndpoint.c_str(), ZMQ_EVENT_ALL) != 0) {
        return false;
    }
    monitorSocket.set(zmq::sockopt::linger, 0);
    monitorSocket.connect(monitorEndpoint);
    return true;
}

void readSocketEvents(zmq::socket_t &monitorSocket,
                      std::vector<netcom::MonitorHandler::SocketEvent> &socketEvents)
{
    using namespace netcom;

    // an event is two frames, netcom's Monitor reads them
    std::vector<zmq::message_t> frames(2);
    while (monitorSocket.recv(frames.at(0), zmq::recv_flags::dontwait).has_value()) {
        if (!monitorSocket.recv(frames.at(1), zmq::recv_flags::dontwait).has_value()) {
            return;
        }
        MonitorHandler::SocketEvent socketEvent;
        if (Monitor::readSocketEvent(frames, socketEvent)) {
            static constexpr size_t valueDigitCount = 8;
            Utils::printLine(
                "monitor "
                + std::string(Definitions::getSocketEventTypeText(socketEvent.socketEventType))
                + " value 0x" + Utils::getHexText(socketEvent.value, valueDigitCount) + " "
                + socketEvent.endpoint);
            socketEvents.push_back(socketEvent);
        }
    }
}

std::vector<netcom::MonitorHandler::SocketEvent>::const_iterator getFailedHandshake(
    const std::vector<netcom::MonitorHandler::SocketEvent> &socketEvents)
{
    using namespace netcom;

    // libzmq reports the protocol error of ws as the value of the event
    return std::find_if(socketEvents.begin(),
                        socketEvents.end(),
                        [](const MonitorHandler::SocketEvent &socketEvent) {
                            return socketEvent.socketEventType
                                       == Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL
                                   && socketEvent.value == ZMQ_PROTOCOL_ERROR_WS_UNSPECIFIED;
                        });
}

bool isDisconnectedAfter(
    const std::vector<netcom::MonitorHandler::SocketEvent> &socketEvents,
    const std::vector<netcom::MonitorHandler::SocketEvent>::const_iterator failure)
{
    using namespace netcom;

    // the last ACCEPTED before the failure names the file descriptor of the failed connection
    if (failure == socketEvents.end()) {
        return false;
    }
    const std::vector<MonitorHandler::SocketEvent>::const_reverse_iterator accepted
        = std::find_if(std::make_reverse_iterator(failure),
                       socketEvents.rend(),
                       [](const MonitorHandler::SocketEvent &socketEvent) {
                           return socketEvent.socketEventType
                                  == Definitions::SocketEventType::ACCEPTED;
                       });
    if (accepted == socketEvents.rend()) {
        return false;
    }

    // its DISCONNECTED carries the same file descriptor
    const uint32_t descriptor = accepted->value;
    return std::any_of(failure,
                       socketEvents.end(),
                       [descriptor](const MonitorHandler::SocketEvent &socketEvent) {
                           return socketEvent.socketEventType
                                      == Definitions::SocketEventType::DISCONNECTED
                                  && socketEvent.value == descriptor;
                       });
}

bool runRequestReply(zmq::context_t &context,
                     zmq::socket_t &replier,
                     const std::string &endpoint,
                     const size_t roundTripCount)
{
    using namespace netcom;

    // a REQ connects, libzmq offers ZWS2.0/NULL and ZWS2.0 in its upgrade
    zmq::socket_t requester(context, zmq::socket_type::req);
    requester.set(zmq::sockopt::linger, 0);
    requester.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockWebPlan::receiveTimeout.count()));
    replier.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockWebPlan::receiveTimeout.count()));
    requester.connect(endpoint);

    // every request comes back with the reply prefix and the properties of the connection
    for (size_t index = 0; index < roundTripCount; ++index) {
        zmq::message_t request;
        zmq::message_t reply;
        requester.send(zmq::buffer(MockWebPlan::requestText));
        if (!replier.recv(request).has_value()) {
            return false;
        }
        const std::string peerAddress = getPropertyText(request,
                                                        Definitions::PEER_ADDRESS_PROPERTY.data());
        replier.send(zmq::buffer(std::string(MockWebPlan::replyPrefix) + request.to_string()));
        if (!requester.recv(reply).has_value()
            || reply.to_string()
                   != std::string(MockWebPlan::replyPrefix)
                          + std::string(MockWebPlan::requestText)) {
            return false;
        }
        if (index == 0) {
            Utils::printLine("Peer-Address on the REP side: " + peerAddress
                             + ", Socket-Type of the reply: "
                             + getPropertyText(reply, "Socket-Type"));
        }
    }

    // every round trip succeeded
    return true;
}

std::vector<netcom::MonitorHandler::SocketEvent> runPlainGet(zmq::context_t &context,
                                                             zmq::socket_t &monitorSocket,
                                                             const uint16_t port)
{
    using namespace netcom;

    // the events of the round trips go first
    std::vector<MonitorHandler::SocketEvent> earlierEvents;
    readSocketEvents(monitorSocket, earlierEvents);

    // a STREAM speaks raw TCP, its first message names the connection
    zmq::socket_t streamSocket(context, zmq::socket_type::stream);
    streamSocket.set(zmq::sockopt::linger, 0);
    streamSocket.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockWebPlan::receiveTimeout.count()));
    streamSocket.connect(Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, port));
    std::vector<zmq::message_t> connectFrames(2);
    if (!streamSocket.recv(connectFrames.at(0)).has_value()
        || !streamSocket.recv(connectFrames.at(1)).has_value()) {
        return {};
    }

    // the GET has no Upgrade, no key and no subprotocol
    const std::string request = "GET " + std::string(Settings::WEBSOCKET_PATH)
                                + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port)
                                + "\r\n\r\n";
    Utils::printLine("a STREAM sends: GET " + std::string(Settings::WEBSOCKET_PATH)
                     + " HTTP/1.1 without Upgrade");
    streamSocket.send(connectFrames.at(0), zmq::send_flags::sndmore);
    streamSocket.send(zmq::buffer(request));

    // the REP closes the connection, the monitor tells why, the closed REQs of the round trips show up too
    std::vector<MonitorHandler::SocketEvent> socketEvents;
    [[maybe_unused]] const bool eventsArrived
        = waitUntil(MockWebPlan::eventTimeout, [&monitorSocket, &socketEvents]() {
              readSocketEvents(monitorSocket, socketEvents);
              return isDisconnectedAfter(socketEvents, getFailedHandshake(socketEvents));
          });
    return socketEvents;
}

bool runPublishSubscribe(zmq::context_t &context,
                         const std::string &endpoint,
                         const size_t messageCount)
{
    using namespace netcom;

    // the SUB takes one prefix, the subscription travels as a message that starts with 1
    zmq::socket_t publisher(context, zmq::socket_type::pub);
    zmq::socket_t subscriber(context, zmq::socket_type::sub);
    publisher.set(zmq::sockopt::linger, 0);
    subscriber.set(zmq::sockopt::linger, 0);
    publisher.bind(endpoint);
    subscriber.set(zmq::sockopt::subscribe, std::string(MockWebPlan::topicPrefix));
    subscriber.connect(endpoint);

    // probes until the PUB applied the subscription, a late joiner loses what went before
    std::chrono::steady_clock::time_point nextProbe = std::chrono::steady_clock::now();
    const bool subscribed
        = waitUntil(MockWebPlan::receiveTimeout, [&publisher, &subscriber, &nextProbe]() {
              if (std::chrono::steady_clock::now() >= nextProbe) {
                  nextProbe += MockWebPlan::probePeriod;
                  publisher.send(zmq::buffer(MockWebPlan::probeText), zmq::send_flags::dontwait);
              }
              zmq::message_t message;
              return subscriber.recv(message, zmq::recv_flags::dontwait).has_value();
          });
    if (!subscribed) {
        return false;
    }

    // every message of the prefix arrives, none of the other one
    for (size_t index = 0; index < messageCount; ++index) {
        publisher.send(zmq::buffer(std::string(MockWebPlan::otherPrefix) + std::to_string(index)));
        publisher.send(zmq::buffer(std::string(MockWebPlan::topicPrefix) + std::to_string(index)));
    }
    size_t topicCount = 0;
    size_t otherCount = 0;
    [[maybe_unused]] const bool allArrived
        = waitUntil(MockWebPlan::receiveTimeout,
                    [&subscriber, &topicCount, &otherCount, messageCount]() {
                        zmq::message_t message;
                        while (subscriber.recv(message, zmq::recv_flags::dontwait).has_value()) {
                            const std::string text = message.to_string();
                            if (text.rfind(MockWebPlan::otherPrefix, 0) == 0) {
                                ++otherCount;
                            } else if (text != MockWebPlan::probeText) {
                                ++topicCount;
                            }
                        }
                        return topicCount >= messageCount;
                    });
    Utils::printLine("the SUB of \"" + std::string(MockWebPlan::topicPrefix) + "\" received "
                     + std::to_string(topicCount) + " of " + std::to_string(messageCount) + " and "
                     + std::to_string(otherCount) + " of \"" + std::string(MockWebPlan::otherPrefix)
                     + "\"");
    return topicCount == messageCount && otherCount == 0;
}

int serveRequests(zmq::context_t &context,
                  const std::string &endpoint,
                  const std::chrono::seconds runTime)
{
    using namespace netcom;

    // the REP answers every request, the monitor shows what a wrong client does
    zmq::socket_t replier(context, zmq::socket_type::rep);
    replier.set(zmq::sockopt::linger, 0);
    replier.bind(endpoint);
    zmq::socket_t monitorSocket(context, zmq::socket_type::pair);
    if (!startMonitor(replier, monitorSocket, std::string(MockWebPlan::monitorEndpoint))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("ready on " + replier.get(zmq::sockopt::last_endpoint) + " for "
                     + std::to_string(runTime.count()) + " s");

    // poll the REP and the monitor until the time is up
    std::vector<MonitorHandler::SocketEvent> socketEvents;
    uint64_t answeredCount = 0;
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                           + runTime;
    while (std::chrono::steady_clock::now() < deadline) {
        std::vector<zmq::pollitem_t> pollItems = {{replier.handle(), 0, ZMQ_POLLIN, 0},
                                                  {monitorSocket.handle(), 0, ZMQ_POLLIN, 0}};
        zmq::poll(pollItems, MockWebPlan::servePeriod);
        readSocketEvents(monitorSocket, socketEvents);
        zmq::message_t request;
        if (replier.recv(request, zmq::recv_flags::dontwait).has_value()) {
            const std::string text = request.to_string();
            Utils::printLine("request \"" + text + "\" Peer-Address "
                             + getPropertyText(request, Definitions::PEER_ADDRESS_PROPERTY.data()));
            replier.send(zmq::buffer(std::string(MockWebPlan::replyPrefix) + text));
            ++answeredCount;
        }
    }
    zmq_socket_monitor(replier.handle(), nullptr, 0);
    Utils::printLine("answered " + std::to_string(answeredCount) + " requests");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
