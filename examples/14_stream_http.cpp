#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Clock.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"

/*
 * Get the target of a request line such as GET /index.html HTTP/1.1, empty for a line that is not a GET request.
 */
[[nodiscard]] std::string getRequestTarget(const std::string &requestLine);

/*
 * Get the status of the reply to a target, 200 OK for the root and 404 Not Found for everything else.
 */
[[nodiscard]] std::string getStatusText(const std::string &target);

/*
 * Get the reply of the server to the first line of an HTTP request, the status line, headers and body in one text.
 */
[[nodiscard]] std::string getHttpResponse(const std::string &requestLine);

/*
 * Send the routing id and the bytes of a STREAM message, empty bytes close the connection of the peer.
 */
[[nodiscard]] bool sendStreamMessage(netcom::Socket::Socket &socket,
                                     const std::string &routingId,
                                     const std::string &bytes);

/*
 * Receive a STREAM message without waiting, get false when none waits.
 * An empty text of bytes is the notification that a peer connected or disconnected.
 */
[[nodiscard]] bool receiveStreamMessage(netcom::Socket::Socket &socket,
                                        std::string &routingId,
                                        std::string &bytes);

/*
 * Serve the HTTP requests of the STREAM socket until the request limit, the deadline, the stop request or a signal.
 * A request limit of 0 serves without a limit.
 * Get the number of served requests.
 */
[[nodiscard]] uint32_t serveRequests(netcom::Socket::Socket &server,
                                     const netcom::Clock::Clock &clock,
                                     std::chrono::milliseconds deadline,
                                     uint32_t requestLimit,
                                     const std::atomic<bool> &stopRequested);

/*
 * Body of the client thread of the self-test: connect as a raw TCP peer, send the request line and read the reply.
 * The client opens its own STREAM socket in its own thread.
 */
void runClient(netcom::Context::Context &context,
               const std::string &endpoint,
               const std::string &requestLine,
               std::string &response);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t defaultPort = 8080;
    static constexpr uint64_t maximumPort = std::numeric_limits<uint16_t>::max();
    static constexpr uint64_t maximumRequestLimit = std::numeric_limits<uint32_t>::max();
    CommandLine::CommandLine commandLine("netcom_example_14_stream_http", "");
    commandLine.setArguments("[serve]", 0, 1);
    commandLine.addNumberOption("--port",
                                "PORT",
                                "port of the web server with serve",
                                defaultPort,
                                1,
                                maximumPort);
    commandLine.addNumberOption("--requests",
                                "COUNT",
                                "requests after which serve ends, 0 for no limit",
                                0,
                                0,
                                maximumRequestLimit);
    commandLine.addNote(
        "Without arguments a STREAM socket plays the web client and the server answers it.");
    commandLine.addNote("serve waits for a real web client, such as curl, until Ctrl-C.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // the only argument is serve, and the options of the web server need it
    const std::vector<std::string> &arguments = commandLine.getArguments();
    const bool serve = !arguments.empty();
    if (serve && arguments.front() != "serve") {
        return commandLine.refuse("expected no argument or serve");
    }
    if (!serve && (commandLine.getGiven("--port") || commandLine.getGiven("--requests"))) {
        return commandLine.refuse("the options --port and --requests need serve");
    }
    const uint16_t port = static_cast<uint16_t>(commandLine.getNumber("--port"));
    const uint32_t requestLimit = static_cast<uint32_t>(commandLine.getNumber("--requests"));

    // settings of the example
    static constexpr std::chrono::milliseconds selfTestTimeout = 10 * 1000ms;
    static constexpr uint32_t selfTestRequestCount = 2;

    // the server socket binds a wildcard port in the self-test and the given port in the serve mode
    Context::Context context;
    const HostClock::HostClock clock;
    Socket::Socket server(context, Definitions::SocketType::STREAM, "server");
    std::string serverEndpoint = Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS);
    if (serve) {
        serverEndpoint = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, port);
    }
    if (server.open() != Definitions::SocketStatusType::OPENED
        || server.bind(serverEndpoint) != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "Can not bind the STREAM server to " + serverEndpoint;
        Utils::logWarning(warningMessage);
        return 1;
    }
    const std::string startedLine = "Started the STREAM server on " + server.getLastEndpoint();
    Utils::printLine(startedLine);

    // the serve mode answers web clients until Ctrl-C or the request limit
    std::atomic<bool> stopRequested(false);
    if (serve) {
        Utils::installStopHandlers();
        const uint32_t servedCounter = serveRequests(server,
                                                     clock,
                                                     std::chrono::milliseconds::max(),
                                                     requestLimit,
                                                     stopRequested);
        const std::string stoppedLine = "Stopped the STREAM server after "
                                        + std::to_string(servedCounter) + " requests";
        Utils::printLine(stoppedLine);
        return 0;
    }

    // the self-test lets a second STREAM socket in another thread play the web client
    static constexpr std::string_view foundRequestLine = "GET / HTTP/1.1";
    static constexpr std::string_view missingRequestLine = "GET /missing HTTP/1.1";
    std::string foundResponse;
    std::string missingResponse;
    const std::string boundEndpoint = server.getLastEndpoint();
    std::thread clientThread(
        [&context, &boundEndpoint, &foundResponse, &missingResponse, &stopRequested]() {
            runClient(context, boundEndpoint, std::string(foundRequestLine), foundResponse);
            runClient(context, boundEndpoint, std::string(missingRequestLine), missingResponse);
            stopRequested = true;
        });

    // serve until the client is done, the server must stay in its loop until each close went out
    const uint32_t servedCounter = serveRequests(server,
                                                 clock,
                                                 clock.getTime() + selfTestTimeout,
                                                 0,
                                                 stopRequested);
    clientThread.join();

    // client must have read both replies
    const std::string readLine = "client read " + std::to_string(foundResponse.size())
                                 + " bytes for / and " + std::to_string(missingResponse.size())
                                 + " bytes for /missing";
    Utils::printLine(readLine);
    if (servedCounter != selfTestRequestCount
        || foundResponse != getHttpResponse(std::string(foundRequestLine))
        || missingResponse != getHttpResponse(std::string(missingRequestLine))) {
        Utils::logWarning("The replies of the server are not what the client expected");
        return 1;
    }
    Utils::printLine("the client got a 200 for / and a 404 for /missing");

    // example finished successfully
    return 0;
}

std::string getRequestTarget(const std::string &requestLine)
{
    // line must start with the method
    static constexpr std::string_view methodText = "GET ";
    if (requestLine.compare(0, methodText.size(), methodText) != 0) {
        return {};
    }

    // target must end with a space before the version
    const size_t targetEnd = requestLine.find(' ', methodText.size());
    if (targetEnd == std::string::npos) {
        return {};
    }

    // expose the target
    return requestLine.substr(methodText.size(), targetEnd - methodText.size());
}

std::string getStatusText(const std::string &target)
{
    // the root is the only page
    if (target == "/") {
        return "200 OK";
    }

    // expose the status of every other target
    return "404 Not Found";
}

std::string getHttpResponse(const std::string &requestLine)
{
    // answer the root with a page and everything else with a 404
    const std::string target = getRequestTarget(requestLine);
    std::string body = "not found\n";
    if (target == "/") {
        body = "hello from a STREAM socket\n";
    }

    // the connection closes after the reply, so the client knows where the reply ends
    return "HTTP/1.1 " + getStatusText(target) + "\r\nContent-Type: text/plain\r\nContent-Length: "
           + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

bool sendStreamMessage(netcom::Socket::Socket &socket,
                       const std::string &routingId,
                       const std::string &bytes)
{
    using namespace netcom;

    // a STREAM message is the routing id of the peer and its bytes
    std::vector<zmq::message_t> frames;
    frames.emplace_back(routingId.data(), routingId.size());
    frames.emplace_back(bytes.data(), bytes.size());

    // expose whether the message was queued
    return socket.send(frames, true) == Definitions::SocketStatusType::SENT;
}

bool receiveStreamMessage(netcom::Socket::Socket &socket, std::string &routingId, std::string &bytes)
{
    using namespace netcom;

    // message must wait and have the two frames of a STREAM message
    std::vector<zmq::message_t> frames;
    if (socket.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
        || frames.size() != 2) {
        return false;
    }

    // copy the frames
    routingId = frames.at(0).to_string();
    bytes = frames.at(1).to_string();

    // message received successfully
    return true;
}

uint32_t serveRequests(netcom::Socket::Socket &server,
                       const netcom::Clock::Clock &clock,
                       const std::chrono::milliseconds deadline,
                       const uint32_t requestLimit,
                       const std::atomic<bool> &stopRequested)
{
    using namespace netcom;

    // settings of the server, a request must end with an empty line within its maximum size
    static constexpr size_t maximumRequestSize = 8192;
    static constexpr std::string_view headerEndText = "\r\n\r\n";
    static constexpr std::string_view lineEndText = "\r\n";

    // watch the server socket
    Poller::Poller poller;
    const size_t serverIndex = poller.add(server, Poller::PollEventType::READABLE);

    // bytes that arrived for every connected peer, by routing id
    std::map<std::string, std::string> peerBytes;
    uint32_t servedCounter = 0;
    while ((requestLimit == 0 || servedCounter < requestLimit) && clock.getTime() < deadline
           && !stopRequested && Utils::getRunning()) {
        // wait for a message, a timed out or interrupted poll is polled again
        const Poller::PollStatusType pollStatusType = poller.poll(Settings::POLL_PERIOD_MSEC);
        if (pollStatusType == Poller::PollStatusType::TIMED_OUT
            || pollStatusType == Poller::PollStatusType::INTERRUPTED) {
            continue;
        }

        // poll must have found the server readable
        if (pollStatusType != Poller::PollStatusType::READY || !poller.getReadable(serverIndex)) {
            break;
        }

        // read the messages that wait
        std::string routingId;
        std::string bytes;
        while (receiveStreamMessage(server, routingId, bytes)) {
            // an empty message for a new routing id says that a peer connected
            const bool known = peerBytes.count(routingId) != 0;
            if (bytes.empty() && !known) {
                peerBytes[routingId] = std::string();
                Utils::printLine("server: a peer connected");
                continue;
            }

            // an empty message for a known routing id says that the peer closed first
            if (bytes.empty()) {
                peerBytes.erase(routingId);
                Utils::printLine("server: a peer left");
                continue;
            }

            // collect the bytes until the request ends with an empty line, a request may arrive in pieces
            std::string &received = peerBytes[routingId];
            received += bytes;
            const size_t headerEnd = received.find(headerEndText);
            if (headerEnd == std::string::npos && received.size() <= maximumRequestSize) {
                continue;
            }

            // a request without an end within the maximum size closes the peer, the map must not grow without a limit
            if (headerEnd == std::string::npos) {
                const std::string closedLine = "server: a request above "
                                               + std::to_string(maximumRequestSize)
                                               + " bytes without an end, the peer is closed";
                Utils::printLine(closedLine);
                peerBytes.erase(routingId);
                if (!sendStreamMessage(server, routingId, std::string())) {
                    Utils::logWarning("The server can not close the peer");
                }
                continue;
            }

            // answer the request line and close the connection with an empty message
            const std::string requestLine = received.substr(0, received.find(lineEndText));
            peerBytes.erase(routingId);
            const std::string servedLine = "server: " + requestLine + " -> "
                                           + getStatusText(getRequestTarget(requestLine));
            Utils::printLine(servedLine);
            if (!sendStreamMessage(server, routingId, getHttpResponse(requestLine))
                || !sendStreamMessage(server, routingId, std::string())) {
                Utils::logWarning("The server can not answer the peer");
            }
            ++servedCounter;
        }
    }

    // expose the number of requests
    return servedCounter;
}

void runClient(netcom::Context::Context &context,
               const std::string &endpoint,
               const std::string &requestLine,
               std::string &response)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // a raw TCP peer is a STREAM socket, which sends no ZeroMQ greeting
    static constexpr std::chrono::milliseconds clientTimeout = 5 * 1000ms;
    Socket::Socket client(context, Definitions::SocketType::STREAM, "client");
    if (client.open() != Definitions::SocketStatusType::OPENED
        || client.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        // warn the user
        const std::string warningMessage = "The client can not connect to " + endpoint;
        Utils::logWarning(warningMessage);
        return;
    }

    // read the messages of the client in a loop: first the connect notification, then the reply, then the close
    const HostClock::HostClock clock;
    const std::chrono::milliseconds deadline = clock.getTime() + clientTimeout;
    Poller::Poller poller;
    [[maybe_unused]] const size_t clientIndex = poller.add(client, Poller::PollEventType::READABLE);
    bool requestSent = false;
    bool closed = false;
    response.clear();
    while (!closed && clock.getTime() < deadline) {
        // a message must arrive
        std::string routingId;
        std::string bytes;
        if (poller.poll(Settings::POLL_PERIOD_MSEC) != Poller::PollStatusType::READY
            || !receiveStreamMessage(client, routingId, bytes)) {
            continue;
        }

        // the first empty message is the connect notification, its routing id names the server
        if (!requestSent && bytes.empty()) {
            requestSent = sendStreamMessage(client,
                                            routingId,
                                            requestLine + "\r\nHost: localhost\r\n\r\n");
            continue;
        }

        // an empty message after the request is the close of the connection, the reply is complete
        if (bytes.empty()) {
            closed = true;
            continue;
        }

        // keep the bytes of the reply
        response += bytes;
    }
}
