#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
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
#include "../transport/include/Monitor.h"
#include "../transport/include/MonitorHandler.h"
#include "../transport/include/Reactor.h"
#include "../transport/include/ReactorHandler.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

class MockEventLog final : public netcom::MonitorHandler::MonitorHandler
{
public:
    /*
     * Mock monitor handler that keeps every event of one monitored socket in the order of its arrival.
     */
    MockEventLog()
        : netcom::MonitorHandler::MonitorHandler()
        , socketEvents()
    {}
    ~MockEventLog() final {}

    // delete copy constructor and copy assignment operator
    MockEventLog(const MockEventLog &) = delete;
    MockEventLog &operator=(const MockEventLog &) = delete;

    // delete move constructor and move assignment operator
    MockEventLog(MockEventLog &&) = delete;
    MockEventLog &operator=(MockEventLog &&) = delete;

public:
    /*
     * Listen for an event of the monitored socket and keep it.
     */
    void onReceivedSocketEvent(const netcom::MonitorHandler::SocketEvent &socketEvent) final
    {
        // keep track of events
        this->socketEvents.push_back(socketEvent);
    }

public:
    /*
     * Get the events in the order of their arrival.
     */
    [[nodiscard]] const std::vector<netcom::MonitorHandler::SocketEvent> &getSocketEvents() const
    {
        // expose the events
        return this->socketEvents;
    }

    /*
     * Get the number of events of a type.
     */
    [[nodiscard]] size_t getCount(netcom::Definitions::SocketEventType socketEventType) const
    {
        // count the events of the type
        return static_cast<size_t>(
            std::count_if(this->socketEvents.cbegin(),
                          this->socketEvents.cend(),
                          [socketEventType](const netcom::MonitorHandler::SocketEvent &socketEvent) {
                              return socketEvent.socketEventType == socketEventType;
                          }));
    }

private:
    std::vector<netcom::MonitorHandler::SocketEvent> socketEvents; // events of the socket
};

class MockEventDispatcher final : public netcom::ReactorHandler::ReactorHandler
{
public:
    /*
     * Mock reactor handler that hands the messages of each monitor socket to its monitor.
     */
    MockEventDispatcher()
        : netcom::ReactorHandler::ReactorHandler()
        , monitors()
        , firstEventHexLine()
    {}
    ~MockEventDispatcher() final {}

    // delete copy constructor and copy assignment operator
    MockEventDispatcher(const MockEventDispatcher &) = delete;
    MockEventDispatcher &operator=(const MockEventDispatcher &) = delete;

    // delete move constructor and move assignment operator
    MockEventDispatcher(MockEventDispatcher &&) = delete;
    MockEventDispatcher &operator=(MockEventDispatcher &&) = delete;

public:
    /*
     * Keep the bytes of the first frame of the first event and hand the message to the monitor of the socket index.
     */
    void onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames) final
    {
        // the monitor of the socket must be known
        const std::map<size_t, netcom::Monitor::Monitor *>::const_iterator monitorIterator
            = this->monitors.find(socketIndex);
        if (monitorIterator == this->monitors.cend()) {
            return;
        }

        // show the raw header of the first event once
        if (this->firstEventHexLine.empty() && !frames.empty()) {
            this->firstEventHexLine = netcom::Utils::getHexText(static_cast<const uint8_t *>(
                                                                    frames.at(0).data()),
                                                                frames.at(0).size());
        }

        // the monitor decodes the frames, tells its handler and warns about a message without an event
        [[maybe_unused]] const bool handled = monitorIterator->second->onReceivedMessage(frames);
    }

    /*
     * Check the timers, the deadlines of the example are in its loops.
     */
    void maintain([[maybe_unused]] const std::chrono::milliseconds currentTime) final {}

public:
    /*
     * Hand the messages of the socket index to a monitor.
     */
    void addMonitor(const size_t socketIndex, netcom::Monitor::Monitor &monitor)
    {
        // keep track of the monitor
        this->monitors[socketIndex] = &monitor;
    }

    /*
     * Get the bytes of the first frame of the first event as hex text.
     */
    [[nodiscard]] const std::string &getFirstEventHexLine() const
    {
        // expose the line
        return this->firstEventHexLine;
    }

private:
    std::map<size_t, netcom::Monitor::Monitor *> monitors; // monitor of each socket index
    std::string firstEventHexLine;                         // first frame of the first event as hex
};

/*
 * Get the explanation of the value of an event, empty when the value is only a file descriptor.
 */
[[nodiscard]] std::string getValueText(netcom::Definitions::SocketEventType socketEventType,
                                       uint32_t value);

/*
 * Print the events of a log that follow the printed ones, one line each, and count them as printed.
 */
void printEvents(const std::string &label, const MockEventLog &eventLog, size_t &printedCount);

/*
 * Poll the reactor until the condition holds or the timeout passes.
 * Get false at the timeout.
 */
[[nodiscard]] bool runUntil(netcom::Reactor::Reactor &reactor,
                            const netcom::Clock::Clock &clock,
                            std::chrono::milliseconds timeout,
                            const std::function<bool()> &condition);

/*
 * Get the options of the sockets of the example: no linger and short reconnect periods.
 */
[[nodiscard]] netcom::SocketOptions::SocketOptions getExampleOptions();

/*
 * Let a server and a client meet and part, and print the events that each of them sees.
 */
[[nodiscard]] bool runConnection(netcom::Context::Context &context,
                                 const netcom::Clock::Clock &clock);

/*
 * Connect a client to an endpoint where nobody listens, and print the retries until five of them were seen.
 */
[[nodiscard]] bool runReconnect(netcom::Context::Context &context,
                                const netcom::Clock::Clock &clock,
                                const std::string &endpoint);

/*
 * Let a client with the PLAIN mechanism meet a server with the NULL mechanism, and print the failed handshake.
 */
[[nodiscard]] bool runMismatch(netcom::Context::Context &context, const netcom::Clock::Clock &clock);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_19_monitor", "");
    commandLine.setArguments("[mismatch | ENDPOINT]", 0, 1);
    commandLine.addNote(
        "Without arguments a server and a client meet and part, and both print their events.");
    commandLine.addNote("mismatch lets a PLAIN client meet a NULL server, the handshake fails.");
    commandLine.addNote("A TCP ENDPOINT, such as tcp://127.0.0.1:1, lets a client retry a connect "
                        "that nobody answers.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // settings of the example
    static constexpr int invalidCommandLineExitCode = 64;

    // without arguments the example runs the connection story, mismatch and an endpoint select the others
    const std::vector<std::string> arguments(argv + 1, argv + argc);
    if (arguments.size() > 1
        || (arguments.size() == 1 && arguments.at(0) != "mismatch"
            && !Endpoint::isTcpEndpoint(arguments.at(0)))) {
        Utils::printErrorLine(commandLine.getUsageText());
        return invalidCommandLineExitCode;
    }

    // one context and one clock for the story
    Context::Context context;
    const HostClock::HostClock clock;
    bool succeeded = false;
    if (arguments.empty()) {
        succeeded = runConnection(context, clock);
    } else if (arguments.at(0) == "mismatch") {
        succeeded = runMismatch(context, clock);
    } else {
        succeeded = runReconnect(context, clock, arguments.at(0));
    }

    // the story must have told what the guide says
    if (!succeeded) {
        Utils::logWarning("The monitor did not report the events that the story needs");
        return 1;
    }

    // example finished successfully
    return 0;
}

std::string getValueText(const netcom::Definitions::SocketEventType socketEventType,
                         const uint32_t value)
{
    using namespace netcom;

    // a protocol error is a 32-bit code
    static constexpr size_t protocolErrorDigitCount = 8;

    // the value depends on the event
    switch (socketEventType) {
    case Definitions::SocketEventType::CONNECT_RETRIED: {
        return "next attempt in " + std::to_string(value) + " ms";
    }
    case Definitions::SocketEventType::BIND_FAILED:
    case Definitions::SocketEventType::ACCEPT_FAILED:
    case Definitions::SocketEventType::CLOSE_FAILED: {
        return "error number " + std::to_string(value);
    }
    case Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL: {
        return value == static_cast<uint32_t>(ZMQ_PROTOCOL_ERROR_ZMTP_MECHANISM_MISMATCH)
                   ? "mechanism mismatch"
                   : "protocol error " + Utils::getHexText(value, protocolErrorDigitCount);
    }
    case Definitions::SocketEventType::HANDSHAKE_FAILED_AUTH: {
        return "status code " + std::to_string(value);
    }

    // the others carry a file descriptor, which differs from run to run, an errno that is not printed, or nothing
    case Definitions::SocketEventType::UNKNOWN:
    case Definitions::SocketEventType::CONNECTED:
    case Definitions::SocketEventType::CONNECT_DELAYED:
    case Definitions::SocketEventType::LISTENING:
    case Definitions::SocketEventType::ACCEPTED:
    case Definitions::SocketEventType::CLOSED:
    case Definitions::SocketEventType::DISCONNECTED:
    case Definitions::SocketEventType::MONITOR_STOPPED:
    case Definitions::SocketEventType::HANDSHAKE_FAILED_NO_DETAIL:
    case Definitions::SocketEventType::HANDSHAKE_SUCCEEDED:
    default: {
        return {};
    }
    }
}

void printEvents(const std::string &label, const MockEventLog &eventLog, size_t &printedCount)
{
    using namespace netcom;

    // print one line for every event after the printed ones
    const std::vector<MonitorHandler::SocketEvent> &socketEvents = eventLog.getSocketEvents();
    for (size_t index = printedCount; index < socketEvents.size(); ++index) {
        const MonitorHandler::SocketEvent &socketEvent = socketEvents.at(index);
        const std::string valueText = getValueText(socketEvent.socketEventType, socketEvent.value);
        Utils::printLine(
            label + " "
            + std::string(Definitions::getSocketEventTypeText(socketEvent.socketEventType))
            + (valueText.empty() ? "" : " (" + valueText + ")") + " " + socketEvent.endpoint);
    }
    printedCount = socketEvents.size();
}

bool runUntil(netcom::Reactor::Reactor &reactor,
              const netcom::Clock::Clock &clock,
              const std::chrono::milliseconds timeout,
              const std::function<bool()> &condition)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // poll in short steps until the condition holds, the reactor hands the events to the monitors
    static constexpr std::chrono::milliseconds pollTimeout = 10ms;
    const std::chrono::milliseconds deadline = clock.getTime() + timeout;
    while (!condition()) {
        // the deadline ends the wait
        if (clock.getTime() >= deadline) {
            return false;
        }

        // a failed poll ends the wait too
        if (reactor.runOnce(pollTimeout) == Poller::PollStatusType::FAILED) {
            return false;
        }
    }

    // condition held successfully
    return true;
}

netcom::SocketOptions::SocketOptions getExampleOptions()
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // no linger, so closing never waits, and reconnect periods that keep the story short
    static constexpr std::chrono::milliseconds reconnectPeriod = 50ms;
    static constexpr std::chrono::milliseconds reconnectMaximumPeriod = 400ms;
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = 0ms;
    socketOptions.reconnectPeriod = reconnectPeriod;
    socketOptions.reconnectMaximumPeriod = reconnectMaximumPeriod;

    // expose the options
    return socketOptions;
}

bool runConnection(netcom::Context::Context &context, const netcom::Clock::Clock &clock)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // a server and a client, each with a monitor, and one reactor that reads both monitors
    static constexpr std::chrono::milliseconds storyTimeout = 10 * 1000ms;
    MockEventLog serverLog;
    MockEventLog clientLog;
    MockEventDispatcher dispatcher;
    Socket::Socket server(context, Definitions::SocketType::ROUTER, "server");
    Socket::Socket client(context, Definitions::SocketType::DEALER, "client");
    Monitor::Monitor serverMonitor(context, serverLog, "server");
    Monitor::Monitor clientMonitor(context, clientLog, "client");
    Reactor::Reactor reactor(dispatcher, clock);

    // the server opens first and its monitor starts before it binds, so the listening event is not missed
    if (server.open(getExampleOptions()) != Definitions::SocketStatusType::OPENED
        || !serverMonitor.open(server)) {
        return false;
    }
    dispatcher.addMonitor(reactor.addSocket(serverMonitor.getSocket()), serverMonitor);
    if (server.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
        != Definitions::SocketStatusType::BOUND) {
        return false;
    }
    const std::string endpoint = server.getLastEndpoint();
    Utils::printLine("the server listens on " + endpoint);
    if (!runUntil(reactor, clock, storyTimeout, [&serverLog]() {
            return serverLog.getCount(Definitions::SocketEventType::LISTENING) == 1;
        })) {
        return false;
    }

    // the client connects and both sides finish the handshake
    if (client.open(getExampleOptions()) != Definitions::SocketStatusType::OPENED
        || !clientMonitor.open(client)) {
        return false;
    }
    dispatcher.addMonitor(reactor.addSocket(clientMonitor.getSocket()), clientMonitor);
    if (client.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }
    if (!runUntil(reactor, clock, storyTimeout, [&serverLog, &clientLog]() {
            return serverLog.getCount(Definitions::SocketEventType::HANDSHAKE_SUCCEEDED) == 1
                   && clientLog.getCount(Definitions::SocketEventType::HANDSHAKE_SUCCEEDED) == 1;
        })) {
        return false;
    }

    // the client leaves and the server notices the loss of the connection
    clientMonitor.close();
    client.close();
    if (!runUntil(reactor, clock, storyTimeout, [&serverLog]() {
            return serverLog.getCount(Definitions::SocketEventType::DISCONNECTED) == 1;
        })) {
        return false;
    }

    // print what each side saw, the raw bytes of the first event first
    Utils::printLine("first event as bytes: " + dispatcher.getFirstEventHexLine());
    size_t serverPrintedCount = 0;
    size_t clientPrintedCount = 0;
    printEvents("server", serverLog, serverPrintedCount);
    printEvents("client", clientLog, clientPrintedCount);

    // each side saw the events of its role
    return serverLog.getCount(Definitions::SocketEventType::ACCEPTED) == 1
           && clientLog.getCount(Definitions::SocketEventType::CONNECTED) == 1
           && clientLog.getCount(Definitions::SocketEventType::CONNECT_DELAYED) == 1;
}

bool runReconnect(netcom::Context::Context &context,
                  const netcom::Clock::Clock &clock,
                  const std::string &endpoint)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // one client with a monitor, nobody answers, and a refused attempt takes about two seconds on Windows
    static constexpr std::chrono::milliseconds storyTimeout = 30 * 1000ms;
    static constexpr size_t retryLimit = 5;
    MockEventLog clientLog;
    MockEventDispatcher dispatcher;
    Socket::Socket client(context, Definitions::SocketType::DEALER, "client");
    Monitor::Monitor clientMonitor(context, clientLog, "client");
    Reactor::Reactor reactor(dispatcher, clock);
    const SocketOptions::SocketOptions socketOptions = getExampleOptions();
    if (client.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || !clientMonitor.open(client)) {
        return false;
    }
    dispatcher.addMonitor(reactor.addSocket(clientMonitor.getSocket()), clientMonitor);
    if (client.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }
    Utils::printLine("the client connects to " + endpoint + " with a reconnect period of "
                     + std::to_string(socketOptions.reconnectPeriod.count()) + " ms up to "
                     + std::to_string(socketOptions.reconnectMaximumPeriod.count()) + " ms");

    // print every event when it arrives, until the fifth retry
    size_t printedCount = 0;
    const bool retried = runUntil(reactor, clock, storyTimeout, [&clientLog, &printedCount]() {
        printEvents("client", clientLog, printedCount);
        return clientLog.getCount(Definitions::SocketEventType::CONNECT_RETRIED) >= retryLimit;
    });
    if (!retried) {
        return false;
    }

    // every wait is as long as the one before or longer, and none is above the longest period
    uint32_t previousInterval = 0;
    bool intervalsGrew = true;
    const uint32_t maximumInterval = static_cast<uint32_t>(
        socketOptions.reconnectMaximumPeriod.count());
    const std::vector<MonitorHandler::SocketEvent> &socketEvents = clientLog.getSocketEvents();
    std::for_each(socketEvents.cbegin(),
                  socketEvents.cend(),
                  [&previousInterval, &intervalsGrew, maximumInterval](
                      const MonitorHandler::SocketEvent &socketEvent) {
                      // event must be a retry
                      if (socketEvent.socketEventType
                          != Definitions::SocketEventType::CONNECT_RETRIED) {
                          return;
                      }

                      // wait must not shrink and must stay inside the maximum
                      if (socketEvent.value < previousInterval
                          || socketEvent.value > maximumInterval) {
                          intervalsGrew = false;
                      }
                      previousInterval = socketEvent.value;
                  });
    if (!intervalsGrew) {
        return false;
    }
    Utils::printLine("the waits grew up to the longest reconnect period");
    return true;
}

bool runMismatch(netcom::Context::Context &context, const netcom::Clock::Clock &clock)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // a server with the NULL mechanism and a client that insists on PLAIN
    static constexpr std::chrono::milliseconds storyTimeout = 10 * 1000ms;
    MockEventLog serverLog;
    MockEventDispatcher dispatcher;
    Socket::Socket server(context, Definitions::SocketType::ROUTER, "server");
    Socket::Socket client(context, Definitions::SocketType::DEALER, "client");
    Monitor::Monitor serverMonitor(context, serverLog, "server");
    Reactor::Reactor reactor(dispatcher, clock);
    if (server.open(getExampleOptions()) != Definitions::SocketStatusType::OPENED
        || !serverMonitor.open(server)) {
        return false;
    }
    dispatcher.addMonitor(reactor.addSocket(serverMonitor.getSocket()), serverMonitor);
    if (server.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
        != Definitions::SocketStatusType::BOUND) {
        return false;
    }
    SocketOptions::SocketOptions clientOptions = getExampleOptions();
    clientOptions.mechanismType = Definitions::MechanismType::PLAIN;
    clientOptions.plainUserName = "user";
    clientOptions.plainPassword = "password";
    if (client.open(clientOptions) != Definitions::SocketStatusType::OPENED
        || client.connect(server.getLastEndpoint()) != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // the server refuses the greeting of the client in the handshake
    if (!runUntil(reactor, clock, storyTimeout, [&serverLog]() {
            return serverLog.getCount(Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL) >= 1
                   && serverLog.getCount(Definitions::SocketEventType::DISCONNECTED) >= 1;
        })) {
        return false;
    }
    size_t printedCount = 0;
    printEvents("server", serverLog, printedCount);

    // no connection was ever ready for messages
    return serverLog.getCount(Definitions::SocketEventType::HANDSHAKE_SUCCEEDED) == 0;
}
