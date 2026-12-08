#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.h>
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
#include "../transport/include/SocketOptions.h"

/*
 * Parse the arguments outside the options and get false with the reason on any error.
 * The mode is empty for the self-test, server or client otherwise.
 */
[[nodiscard]] bool parseArguments(const std::vector<std::string> &arguments,
                                  std::string &mode,
                                  std::string &endpoint,
                                  std::string &reason);

/*
 * Get the options of a socket with the short heartbeats of this example.
 */
[[nodiscard]] netcom::SocketOptions::SocketOptions getHeartbeatOptions();

/*
 * Get the 64 bytes of the greeting of a ZMTP 3.1 peer with the NULL mechanism.
 */
[[nodiscard]] std::string getGreeting();

/*
 * Get the READY command of a ZMTP peer that announces its socket type, with the flags and the size in front.
 */
[[nodiscard]] std::string getReadyCommand(std::string_view socketTypeText);

/*
 * Receive a STREAM message without waiting, get false when none waits.
 * An empty text of bytes is the notification that a peer connected or disconnected.
 */
[[nodiscard]] bool receiveStreamMessage(netcom::Socket::Socket &socket,
                                        std::string &routingId,
                                        std::string &bytes);

/*
 * Send the routing id and the bytes of a STREAM message.
 */
[[nodiscard]] bool sendStreamMessage(netcom::Socket::Socket &socket,
                                     const std::string &routingId,
                                     const std::string &bytes);

/*
 * Send the text as a message of one frame without waiting.
 */
[[nodiscard]] bool sendText(netcom::Socket::Socket &socket, const std::string &text);

/*
 * Wait until the socket is readable or the time passes, get true when it is readable.
 */
[[nodiscard]] bool waitReadable(netcom::Socket::Socket &socket, std::chrono::milliseconds waitTime);

/*
 * Wait until the router receives a message or the deadline passes and get the routing id of its sender.
 * Get false on a timeout or an error.
 */
[[nodiscard]] bool receiveRoutingId(netcom::Socket::Socket &router,
                                    const netcom::Clock::Clock &clock,
                                    std::chrono::milliseconds deadline,
                                    std::string &routingId);

/*
 * Let a raw TCP peer connect to a ZMTP server that waits for the handshake and measure when the server drops it.
 * Get false when the peer was not dropped in time.
 */
[[nodiscard]] bool runHandshakeTimeout(netcom::Context::Context &context,
                                       const netcom::Clock::Clock &clock);

/*
 * Let a dealer with heartbeats connect to a peer that greets and never answers, and measure when the dealer drops it.
 * Get false when no heartbeat was sent or the peer was not dropped in time.
 */
[[nodiscard]] bool runDeadPeer(netcom::Context::Context &context, const netcom::Clock::Clock &clock);

/*
 * Keep a dealer and a router connected through a silence that is longer than the heartbeat timeout.
 * Get false when the connection did not survive.
 */
[[nodiscard]] bool runLivePeer(netcom::Context::Context &context, const netcom::Clock::Clock &clock);

/*
 * Get the name of a socket event of the libzmq C API.
 */
[[nodiscard]] std::string_view getEventText(uint16_t eventId);

/*
 * Read the event id and the endpoint of a message of the socket monitor.
 * Get false when the frames hold no event.
 */
[[nodiscard]] bool readEvent(const std::vector<zmq::message_t> &frames,
                             uint16_t &eventId,
                             std::string &endpoint);

/*
 * Run the server mode: a router with heartbeats that answers every message with the same frames.
 */
[[nodiscard]] bool runServer(netcom::Context::Context &context,
                             const netcom::Clock::Clock &clock,
                             uint16_t port,
                             uint32_t seconds);

/*
 * Run the client mode: a dealer with heartbeats that sends every half second and prints what its monitor sees.
 */
[[nodiscard]] bool runClient(netcom::Context::Context &context,
                             const netcom::Clock::Clock &clock,
                             const std::string &endpoint,
                             uint32_t seconds);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t maximumPort = std::numeric_limits<uint16_t>::max();
    static constexpr uint64_t defaultSeconds = 10;
    static constexpr uint64_t maximumSeconds = 86400;
    CommandLine::CommandLine commandLine("netcom_example_16_heartbeats", "");
    commandLine.setArguments("[server | client ENDPOINT]", 0, 2);
    commandLine.addNumberOption("--port",
                                "PORT",
                                "port of the server, 0 lets the system pick it",
                                0,
                                0,
                                maximumPort);
    commandLine.addNumberOption("--seconds",
                                "N",
                                "run time of the server or the client in seconds",
                                defaultSeconds,
                                1,
                                maximumSeconds);
    commandLine.addNote(
        "Without arguments the example runs three experiments on the loopback interface.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // the arguments outside the options must be valid
    std::string mode;
    std::string endpoint;
    std::string reason;
    if (!parseArguments(commandLine.getArguments(), mode, endpoint, reason)) {
        return commandLine.refuse(reason);
    }

    // only the server takes a port, and the self-test has a run time of its own
    if (mode != "server" && commandLine.getGiven("--port")) {
        return commandLine.refuse("the option --port needs server");
    }
    if (mode.empty() && commandLine.getGiven("--seconds")) {
        return commandLine.refuse("the option --seconds needs server or client");
    }
    const uint16_t port = static_cast<uint16_t>(commandLine.getNumber("--port"));
    const uint32_t seconds = static_cast<uint32_t>(commandLine.getNumber("--seconds"));

    // the server mode runs until its time passes or Ctrl-C
    Context::Context context;
    const HostClock::HostClock clock;
    if (mode == "server") {
        Utils::installStopHandlers();
        return runServer(context, clock, port, seconds) ? 0 : 1;
    }

    // the client mode runs until its time passes or Ctrl-C too
    if (mode == "client") {
        Utils::installStopHandlers();
        return runClient(context, clock, endpoint, seconds) ? 0 : 1;
    }

    // the self-test runs the three experiments one after the other, a peer that never greets comes first
    Utils::printLine("experiment 1: a peer that never greets");
    if (!runHandshakeTimeout(context, clock)) {
        Utils::logWarning("The handshake timeout did not drop the silent peer");
        return 1;
    }

    // a peer that greets and then goes dead
    Utils::printLine("experiment 2: a peer that greets and then goes dead");
    if (!runDeadPeer(context, clock)) {
        Utils::logWarning("The heartbeats did not find the dead peer");
        return 1;
    }

    // a peer that is alive but silent
    Utils::printLine("experiment 3: a peer that is alive but silent");
    if (!runLivePeer(context, clock)) {
        Utils::logWarning("The heartbeats did not keep the live peer");
        return 1;
    }

    // example finished successfully
    return 0;
}

bool parseArguments(const std::vector<std::string> &arguments,
                    std::string &mode,
                    std::string &endpoint,
                    std::string &reason)
{
    using namespace netcom;

    // no arguments run the self-test
    if (arguments.empty()) {
        return true;
    }

    // the server takes no endpoint
    mode = arguments.front();
    if (mode == "server" && arguments.size() == 1) {
        return true;
    }

    // the client needs the TCP endpoint of the server
    static constexpr size_t clientArgumentCount = 2;
    if (mode == "client" && arguments.size() == clientArgumentCount
        && Endpoint::isTcpEndpoint(arguments.back())) {
        endpoint = arguments.back();
        return true;
    }

    // everything else is wrong
    reason = "expected no argument, server or client with the tcp endpoint of the server";
    return false;
}

netcom::SocketOptions::SocketOptions getHeartbeatOptions()
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // a PING every 100 ms, a silence of 300 ms after it drops the connection on both sides
    SocketOptions::SocketOptions socketOptions;
    socketOptions.heartbeatPeriod = 100ms;
    socketOptions.heartbeatTimeout = 300ms;
    socketOptions.heartbeatTimeToLive = 300ms;

    // unsent messages do not delay the end of the example
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();

    // expose the options
    return socketOptions;
}

std::string getGreeting()
{
    // settings of the greeting
    static constexpr size_t signatureSize = 10;
    static constexpr size_t mechanismSize = 20;
    static constexpr size_t fillerSize = 31;

    // signature: 0xFF, eight bytes that libzmq fills with the number 1, 0x7F
    std::string greeting("\xFF\x00\x00\x00\x00\x00\x00\x00\x01\x7F", signatureSize);

    // version 3.1, the version with the PING and PONG commands, then the mechanism NULL padded to 20 bytes
    greeting += std::string("\x03\x01", 2);
    static constexpr std::string_view mechanismText = "NULL";
    greeting += mechanismText;
    greeting += std::string(mechanismSize - mechanismText.size(), '\0');

    // the NULL mechanism has no server side, so the as-server byte is 0, and 31 bytes of filler end the greeting
    greeting += '\x00';
    greeting += std::string(fillerSize, '\0');

    // expose the greeting
    return greeting;
}

std::string getReadyCommand(const std::string_view socketTypeText)
{
    // settings of the command
    static constexpr std::string_view commandName = "READY";
    static constexpr std::string_view propertyName = "Socket-Type";
    static constexpr char commandFlags = '\x04';
    static constexpr size_t valueLengthHighSize = 3;

    // the body is the command name and the property Socket-Type, each with its length
    std::string body;
    body += static_cast<char>(commandName.size());
    body += commandName;
    body += static_cast<char>(propertyName.size());
    body += propertyName;

    // the value of a property has a length of four bytes in network byte order, the three high bytes are zero
    body += std::string(valueLengthHighSize, '\0');
    body += static_cast<char>(socketTypeText.size());
    body += socketTypeText;

    // a command is flagged 0x04, followed by its size in one byte
    std::string command;
    command += commandFlags;
    command += static_cast<char>(body.size());
    command += body;

    // expose the command
    return command;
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

bool sendText(netcom::Socket::Socket &socket, const std::string &text)
{
    using namespace netcom;

    // send one frame without waiting
    std::vector<zmq::message_t> frames;
    frames.emplace_back(text.data(), text.size());

    // expose whether the message was queued
    return socket.send(frames, true) == Definitions::SocketStatusType::SENT;
}

bool waitReadable(netcom::Socket::Socket &socket, const std::chrono::milliseconds waitTime)
{
    using namespace netcom;

    // poll the one socket
    Poller::Poller poller;
    const size_t socketIndex = poller.add(socket, Poller::PollEventType::READABLE);

    // expose whether the socket became readable
    return poller.poll(waitTime) == Poller::PollStatusType::READY
           && poller.getReadable(socketIndex);
}

bool receiveRoutingId(netcom::Socket::Socket &router,
                      const netcom::Clock::Clock &clock,
                      const std::chrono::milliseconds deadline,
                      std::string &routingId)
{
    using namespace netcom;

    // poll until a message arrives or the deadline passes
    while (clock.getTime() < deadline) {
        // a message of a routing id and a body must wait
        std::vector<zmq::message_t> frames;
        if (!waitReadable(router, Settings::POLL_PERIOD_MSEC)
            || router.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
            || frames.size() != 2) {
            continue;
        }

        // set the routing id that the router gave the connection
        routingId = frames.at(0).to_string();

        // routing id received successfully
        return true;
    }

    // the deadline passed
    return false;
}

bool runHandshakeTimeout(netcom::Context::Context &context, const netcom::Clock::Clock &clock)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // settings of the experiment
    static constexpr std::chrono::milliseconds handshakeTimeout = 300ms;
    static constexpr std::chrono::milliseconds timerMargin = 50ms;
    static constexpr std::chrono::milliseconds experimentTimeout = 5 * 1000ms;

    // the server gives a new connection 300 ms to finish the ZMTP handshake
    SocketOptions::SocketOptions serverOptions;
    serverOptions.handshakeTimeout = handshakeTimeout;
    serverOptions.lingerTimeout = std::chrono::milliseconds::zero();
    Socket::Socket server(context, Definitions::SocketType::ROUTER, "handshake server");
    Socket::Socket peer(context, Definitions::SocketType::STREAM, "raw peer");
    if (server.open(serverOptions) != Definitions::SocketStatusType::OPENED
        || server.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
               != Definitions::SocketStatusType::BOUND
        || peer.open() != Definitions::SocketStatusType::OPENED
        || peer.connect(server.getLastEndpoint()) != Definitions::SocketStatusType::CONNECTED) {
        Utils::logWarning("Can not open the sockets of the handshake experiment");
        return false;
    }

    // the raw peer is a plain TCP client: it never sends the ZMTP greeting
    const std::chrono::milliseconds deadline = clock.getTime() + experimentTimeout;
    std::chrono::milliseconds connectTime = std::chrono::milliseconds::zero();
    bool connected = false;
    bool dropped = false;
    while (!dropped && clock.getTime() < deadline) {
        // a notification must arrive, the bytes of the greeting of the server are skipped
        std::string routingId;
        std::string bytes;
        if (!waitReadable(peer, Settings::POLL_PERIOD_MSEC)
            || !receiveStreamMessage(peer, routingId, bytes) || !bytes.empty()) {
            continue;
        }

        // the first empty message is the connect
        if (!connected) {
            connected = true;
            connectTime = clock.getTime();
            Utils::printLine("the raw peer is connected and stays silent");
            continue;
        }

        // the second empty message is the drop
        dropped = true;
    }

    // server must have dropped the peer
    const std::chrono::milliseconds elapsedTime = clock.getTime() - connectTime;
    if (!dropped) {
        return false;
    }
    const std::string droppedLine = "the server dropped the silent peer after "
                                    + std::to_string(elapsedTime.count())
                                    + " ms, its handshake timeout is "
                                    + std::to_string(handshakeTimeout.count()) + " ms";
    Utils::printLine(droppedLine);

    // expose whether the drop came after the handshake timeout, less a margin for the timer
    return elapsedTime >= handshakeTimeout - timerMargin;
}

bool runDeadPeer(netcom::Context::Context &context, const netcom::Clock::Clock &clock)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // settings of the experiment
    static constexpr std::chrono::milliseconds timerMargin = 50ms;
    static constexpr std::chrono::milliseconds experimentTimeout = 5 * 1000ms;
    static constexpr std::string_view pingText = "PING";

    // the fake peer is a STREAM socket that speaks ZMTP by hand, the dealer is a real socket with heartbeats
    const SocketOptions::SocketOptions heartbeatOptions = getHeartbeatOptions();
    Socket::Socket fakePeer(context, Definitions::SocketType::STREAM, "fake peer");
    Socket::Socket dealer(context, Definitions::SocketType::DEALER, "dealer");
    if (fakePeer.open() != Definitions::SocketStatusType::OPENED
        || fakePeer.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
               != Definitions::SocketStatusType::BOUND
        || dealer.open(heartbeatOptions) != Definitions::SocketStatusType::OPENED
        || dealer.connect(fakePeer.getLastEndpoint()) != Definitions::SocketStatusType::CONNECTED) {
        Utils::logWarning("Can not open the sockets of the dead peer experiment");
        return false;
    }

    // serve the dealer until it drops the connection
    const std::chrono::milliseconds deadline = clock.getTime() + experimentTimeout;
    std::chrono::milliseconds readyTime = std::chrono::milliseconds::zero();
    std::chrono::milliseconds pingTime = std::chrono::milliseconds::zero();
    std::string received;
    bool connected = false;
    bool pingSeen = false;
    bool dropped = false;
    while (!dropped && clock.getTime() < deadline) {
        // bytes or a notification must arrive
        std::string routingId;
        std::string bytes;
        if (!waitReadable(fakePeer, Settings::POLL_PERIOD_MSEC)
            || !receiveStreamMessage(fakePeer, routingId, bytes)) {
            continue;
        }

        // the second empty message is the drop
        if (bytes.empty() && connected) {
            dropped = true;
            continue;
        }

        // the first empty message is the connect, answer with the greeting and READY, then never speak again
        if (bytes.empty()) {
            connected = true;
            readyTime = clock.getTime();
            dropped = !sendStreamMessage(fakePeer,
                                         routingId,
                                         getGreeting() + getReadyCommand("ROUTER"));
            Utils::printLine("the fake peer greeted the dealer and went dead");
            continue;
        }

        // look for the first PING command of the dealer in its bytes
        received += bytes;
        if (!pingSeen && received.find(pingText) != std::string::npos) {
            pingSeen = true;
            pingTime = clock.getTime();
            const std::string pingLine = "the fake peer saw a PING after "
                                         + std::to_string((pingTime - readyTime).count())
                                         + " ms and does not answer";
            Utils::printLine(pingLine);
        }
    }

    // dealer must have sent a PING and dropped the peer
    const std::chrono::milliseconds elapsedTime = clock.getTime() - readyTime;
    if (!dropped || !pingSeen) {
        return false;
    }
    const std::string droppedLine = "the dealer dropped the dead peer after "
                                    + std::to_string(elapsedTime.count())
                                    + " ms without any message to send, its heartbeat timeout is "
                                    + std::to_string(heartbeatOptions.heartbeatTimeout.count())
                                    + " ms";
    Utils::printLine(droppedLine);

    // expose whether the drop came one heartbeat timeout after the PING, less a margin for the timer
    return elapsedTime >= (pingTime - readyTime) + heartbeatOptions.heartbeatTimeout - timerMargin;
}

bool runLivePeer(netcom::Context::Context &context, const netcom::Clock::Clock &clock)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // settings of the experiment, the silence is longer than the heartbeat period and the timeout together
    static constexpr std::chrono::milliseconds silenceTime = 1000ms;
    static constexpr std::chrono::milliseconds experimentTimeout = 5 * 1000ms;

    // a real router answers the PING commands of the dealer by itself
    Socket::Socket router(context, Definitions::SocketType::ROUTER, "live router");
    Socket::Socket dealer(context, Definitions::SocketType::DEALER, "live dealer");
    if (router.open(getHeartbeatOptions()) != Definitions::SocketStatusType::OPENED
        || router.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
               != Definitions::SocketStatusType::BOUND
        || dealer.open(getHeartbeatOptions()) != Definitions::SocketStatusType::OPENED
        || dealer.connect(router.getLastEndpoint()) != Definitions::SocketStatusType::CONNECTED) {
        Utils::logWarning("Can not open the sockets of the live peer experiment");
        return false;
    }

    // first message must arrive, the router names the connection with a routing id of its own
    std::string firstRoutingId;
    if (!sendText(dealer, "hello")
        || !receiveRoutingId(router, clock, clock.getTime() + experimentTimeout, firstRoutingId)) {
        Utils::logWarning("The first message of the live peer did not arrive");
        return false;
    }

    // nobody sends a message for a second, the router must not see anything
    const bool silent = !waitReadable(router, silenceTime);
    const std::string silenceLine = "no message for " + std::to_string(silenceTime.count())
                                    + " ms, the heartbeats ran in the background";
    Utils::printLine(silenceLine);

    // second message must arrive
    std::string secondRoutingId;
    if (!sendText(dealer, "still here")
        || !receiveRoutingId(router, clock, clock.getTime() + experimentTimeout, secondRoutingId)) {
        Utils::logWarning("The second message of the live peer did not arrive");
        return false;
    }

    // a reconnect would have given the connection a new routing id
    const bool sameConnection = firstRoutingId == secondRoutingId;
    const std::string survivedLine = std::string("the message arrived on the same connection: ")
                                     + (sameConnection ? "yes" : "no");
    Utils::printLine(survivedLine);

    // expose whether the connection survived the silence
    return silent && sameConnection;
}

std::string_view getEventText(const uint16_t eventId)
{
    switch (eventId) {
    case ZMQ_EVENT_CONNECTED: {
        return {"CONNECTED"};
    }
    case ZMQ_EVENT_CONNECT_DELAYED: {
        return {"CONNECT_DELAYED"};
    }
    case ZMQ_EVENT_CONNECT_RETRIED: {
        return {"CONNECT_RETRIED"};
    }
    case ZMQ_EVENT_DISCONNECTED: {
        return {"DISCONNECTED"};
    }
    case ZMQ_EVENT_HANDSHAKE_FAILED_NO_DETAIL: {
        return {"HANDSHAKE_FAILED_NO_DETAIL"};
    }
    case ZMQ_EVENT_HANDSHAKE_SUCCEEDED: {
        return {"HANDSHAKE_SUCCEEDED"};
    }
    default: {
        return {"OTHER"};
    }
    }
}

bool readEvent(const std::vector<zmq::message_t> &frames, uint16_t &eventId, std::string &endpoint)
{
    // settings of an event, the first frame holds a 16-bit id and a 32-bit value
    static constexpr size_t eventFrameCount = 2;
    static constexpr size_t eventHeaderSize = sizeof(uint16_t) + sizeof(uint32_t);

    // frames must hold an event
    if (frames.size() != eventFrameCount || frames.at(0).size() != eventHeaderSize) {
        return false;
    }

    // libzmq writes the id in the byte order of the host, the endpoint follows in the second frame
    std::memcpy(&eventId, frames.at(0).data(), sizeof(eventId));
    endpoint = frames.at(1).to_string();

    // event read successfully
    return true;
}

bool runServer(netcom::Context::Context &context,
               const netcom::Clock::Clock &clock,
               const uint16_t port,
               const uint32_t seconds)
{
    using namespace netcom;

    // the router binds the given port, port 0 lets the system pick one
    Socket::Socket router(context, Definitions::SocketType::ROUTER, "heartbeat server");
    std::string endpoint = Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS);
    if (port != 0) {
        endpoint = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, port);
    }
    if (router.open(getHeartbeatOptions()) != Definitions::SocketStatusType::OPENED
        || router.bind(endpoint) != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "Can not bind the server to " + endpoint;
        Utils::logWarning(warningMessage);
        return false;
    }
    const std::string startedLine = "Started the heartbeat server on " + router.getLastEndpoint();
    Utils::printLine(startedLine);

    // answer every message with its own frames until the time passes
    const std::chrono::milliseconds endTime = clock.getTime() + std::chrono::seconds(seconds);
    uint32_t echoCounter = 0;
    while (clock.getTime() < endTime && Utils::getRunning()) {
        // a message must wait and go back
        std::vector<zmq::message_t> frames;
        if (!waitReadable(router, Settings::POLL_PERIOD_MSEC)
            || router.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
            || router.send(frames, true) != Definitions::SocketStatusType::SENT) {
            continue;
        }

        // keep track of messages
        ++echoCounter;
    }
    const std::string stoppedLine = "Stopped the heartbeat server after "
                                    + std::to_string(echoCounter) + " echoes";
    Utils::printLine(stoppedLine);

    // server ran successfully
    return true;
}

bool runClient(netcom::Context::Context &context,
               const netcom::Clock::Clock &clock,
               const std::string &endpoint,
               const uint32_t seconds)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // settings of the client
    static constexpr std::chrono::milliseconds sendPeriod = 500ms;
    static constexpr std::chrono::milliseconds pollTimeout = 50ms;
    static constexpr int eventMask = ZMQ_EVENT_CONNECTED | ZMQ_EVENT_CONNECT_RETRIED
                                     | ZMQ_EVENT_DISCONNECTED | ZMQ_EVENT_HANDSHAKE_FAILED_NO_DETAIL
                                     | ZMQ_EVENT_HANDSHAKE_SUCCEEDED;

    // dealer must open with the heartbeat options
    Socket::Socket dealer(context, Definitions::SocketType::DEALER, "heartbeat client");
    if (dealer.open(getHeartbeatOptions()) != Definitions::SocketStatusType::OPENED) {
        return false;
    }

    // libzmq binds the monitor endpoint with its own PAIR and sends the events of the mask to it
    const std::string monitorEndpoint = Endpoint::getInprocEndpoint("heartbeats.monitor");
    if (zmq_socket_monitor(dealer.getHandle(), monitorEndpoint.c_str(), eventMask) == -1) {
        // warn the user
        const std::string warningMessage = "Can not monitor the client ("
                                           + std::string(zmq_strerror(zmq_errno())) + ")";
        Utils::logWarning(warningMessage);
        return false;
    }

    // the events arrive on a PAIR of this thread, then the dealer connects
    SocketOptions::SocketOptions monitorOptions;
    monitorOptions.lingerTimeout = std::chrono::milliseconds::zero();
    Socket::Socket monitorSocket(context, Definitions::SocketType::PAIR, "heartbeat monitor");
    if (monitorSocket.open(monitorOptions) != Definitions::SocketStatusType::OPENED
        || monitorSocket.connect(monitorEndpoint) != Definitions::SocketStatusType::CONNECTED
        || dealer.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        // warn the user
        const std::string warningMessage = "Can not open the client for " + endpoint;
        Utils::logWarning(warningMessage);
        return false;
    }
    const std::string startedLine = "Started the heartbeat client for " + endpoint;
    Utils::printLine(startedLine);

    // send a message every half second and print the replies and the events
    Poller::Poller poller;
    const size_t dealerIndex = poller.add(dealer, Poller::PollEventType::READABLE);
    const size_t monitorIndex = poller.add(monitorSocket, Poller::PollEventType::READABLE);
    const std::chrono::milliseconds startTime = clock.getTime();
    const std::chrono::milliseconds endTime = startTime + std::chrono::seconds(seconds);
    std::chrono::milliseconds nextSendTime = startTime;
    uint32_t sentCounter = 0;
    uint32_t replyCounter = 0;
    while (clock.getTime() < endTime && Utils::getRunning()) {
        // send the next message when it is due, a dealer without a connection queues it
        if (clock.getTime() >= nextSendTime) {
            const bool sent = sendText(dealer, "message " + std::to_string(sentCounter + 1));
            nextSendTime += sendPeriod;
            if (sent) {
                ++sentCounter;
            }
        }

        // wait for a reply or an event
        const Poller::PollStatusType pollStatusType = poller.poll(pollTimeout);
        if (pollStatusType != Poller::PollStatusType::READY) {
            continue;
        }

        // print the reply
        std::vector<zmq::message_t> frames;
        if (poller.getReadable(dealerIndex)
            && dealer.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            ++replyCounter;
            const std::string replyLine = "reply: " + frames.at(0).to_string();
            Utils::printLine(replyLine);
        }

        // print the event with the time since the start
        uint16_t eventId = 0;
        std::string eventEndpoint;
        if (poller.getReadable(monitorIndex)
            && monitorSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED
            && readEvent(frames, eventId, eventEndpoint)) {
            const std::chrono::milliseconds elapsedTime = clock.getTime() - startTime;
            const std::string eventLine = "event after " + std::to_string(elapsedTime.count())
                                          + " ms: " + std::string(getEventText(eventId)) + " "
                                          + eventEndpoint;
            Utils::printLine(eventLine);
        }
    }

    // stop the monitor before the dealer closes, then print the totals
    if (zmq_socket_monitor(dealer.getHandle(), nullptr, 0) == -1) {
        Utils::logWarning("Can not stop the monitor of the client");
    }
    const std::string stoppedLine = "Stopped the heartbeat client after "
                                    + std::to_string(sentCounter) + " messages and "
                                    + std::to_string(replyCounter) + " replies";
    Utils::printLine(stoppedLine);

    // client ran successfully
    return true;
}
