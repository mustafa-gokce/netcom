#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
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
#include "../transport/include/Context.h"
#include "../transport/include/Monitor.h"
#include "../transport/include/MonitorHandler.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

/*
 * Print a PASS or FAIL line with the text and count a failure.
 */
void printCheck(const std::string &text, bool correct, size_t &mismatchCount);

/*
 * Send one request and get the Peer-Address of the server side, empty when no reply came back in time.
 */
[[nodiscard]] std::string getPeerAddress(zmq::socket_t &client, zmq::socket_t &server);

/*
 * Connect a REQ pinned to a device for the time of a probe and get the count of its CONNECT_RETRIED events.
 */
[[nodiscard]] size_t getRetryCount(zmq::context_t &context,
                                   zmq::socket_t &server,
                                   const std::string &endpoint,
                                   const std::string &device,
                                   bool &replied);

/*
 * Pin a client to the device and one to a missing device and check that only the first one gets its reply.
 */
void runDeviceSteps(zmq::context_t &context,
                    zmq::socket_t &server,
                    const std::string &endpoint,
                    const std::string &device,
                    size_t &mismatchCount);

/*
 * Push the messages from a PUSH that marks its packets with the type of service byte to a PULL.
 */
[[nodiscard]] size_t pushMarkedMessages(zmq::context_t &context,
                                        const std::string &endpoint,
                                        int typeOfService,
                                        size_t messageCount);

/*
 * Set SO_PRIORITY through the C API past the guard of netcom and push one message, which aborts above 6.
 */
[[nodiscard]] int pushWithRawPriority(zmq::context_t &context,
                                      const std::string &endpoint,
                                      int priority);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockHostPlan
{
    // names, counts and timing of the multi-homed example, ZMQ_PRIORITY is named only by a draft zmq.h
    static constexpr std::string_view monitorEndpoint = "inproc://multi.homed.monitor";
    static constexpr std::string_view missingDevice = "netcom0"; // device the host lacks
    static constexpr int priorityOption = 112;                   // number of ZMQ_PRIORITY
    static constexpr bool linuxOptions = NETCOM_EXAMPLE_LINUX_OPTIONS != 0; // of Linux sockets
    static constexpr std::chrono::milliseconds replyTimeout = std::chrono::milliseconds(1000);
    static constexpr std::chrono::milliseconds probeTime = std::chrono::milliseconds(500);
};

} // namespace

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t maximumMessageCount = 100000;
    static constexpr uint64_t maximumTypeOfService = 255;
    static constexpr uint64_t maximumPriority = 15;
    CommandLine::CommandLine commandLine("netcom_example_50_multi_homed", "");
    commandLine.addTextOption("--address",
                              "ADDRESS",
                              "address of the data network, 10.9.0.1 is d0 of the multicast lab",
                              Settings::LOOPBACK_ADDRESS);
    commandLine.addTextOption("--device",
                              "NAME",
                              "device of the pinned client, d0 in the lab",
                              "lo");
    commandLine.addNumberOption("--port",
                                "PORT",
                                "port of both networks",
                                Settings::MULTI_HOMED_PORT,
                                1024,
                                65535);
    commandLine.addNumberOption("--tos",
                                "BYTE",
                                "ZMQ_TOS of the PUSH, 184 is 0xB8, DSCP 46",
                                static_cast<uint64_t>(Settings::EXPEDITED_FORWARDING_TOS),
                                0,
                                maximumTypeOfService);
    commandLine.addNumberOption("--messages",
                                "N",
                                "messages of the marked PUSH",
                                5,
                                1,
                                maximumMessageCount);
    commandLine.addNumberOption(
        "--raw-priority",
        "N",
        "ZMQ_PRIORITY set past the guard of netcom for one push instead of the checks, "
        "above 6 it aborts without CAP_NET_ADMIN",
        0,
        0,
        maximumPriority);
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const std::string address = commandLine.getText("--address");
    const std::string device = commandLine.getText("--device");
    const uint16_t port = static_cast<uint16_t>(commandLine.getNumber("--port"));
    const std::string dataEndpoint = Endpoint::getTcpEndpoint(address, port);
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    const Capability::CapabilityReport capabilityReport = Capability::getCapabilityReport();
    Utils::printLine(Capability::getCapabilityText(capabilityReport));

    // the raw priority mode shows what the guard of netcom prevents
    if (commandLine.getGiven("--raw-priority")) {
        return pushWithRawPriority(context,
                                   dataEndpoint,
                                   static_cast<int>(commandLine.getNumber("--raw-priority")));
    }

    // the data network and the management network bind the same port on their own address
    size_t mismatchCount = 0;
    zmq::socket_t dataServer(context, zmq::socket_type::rep);
    zmq::socket_t managementServer(context, zmq::socket_type::rep);
    dataServer.set(zmq::sockopt::linger, 0);
    managementServer.set(zmq::sockopt::linger, 0);
    dataServer.bind(dataEndpoint);
    const std::string managementEndpoint = Endpoint::getTcpEndpoint(Settings::SOURCE_ADDRESS, port);
    managementServer.bind(managementEndpoint);
    Utils::printLine("data network on " + dataServer.get(zmq::sockopt::last_endpoint)
                     + ", management network on "
                     + managementServer.get(zmq::sockopt::last_endpoint));

    // a client leaves from the address of the management network
    zmq::socket_t sourceClient(context, zmq::socket_type::req);
    sourceClient.set(zmq::sockopt::linger, 0);
    sourceClient.connect(Endpoint::getSourceTcpEndpoint(Settings::SOURCE_ADDRESS, 0, address, port));
    const std::string peerAddress = getPeerAddress(sourceClient, dataServer);
    Utils::printLine("Peer-Address on the REP side: " + peerAddress);
    printCheck("the client that connects from " + std::string(Settings::SOURCE_ADDRESS)
                   + " shows that address",
               peerAddress == Settings::SOURCE_ADDRESS,
               mismatchCount);

    // the device and the type of service are options of Linux sockets
    if (!MockHostPlan::linuxOptions) {
        Utils::printLine(
            "skip the device and the type of service: they are options of Linux sockets");
    } else {
        runDeviceSteps(context, dataServer, dataEndpoint, device, mismatchCount);
        const int typeOfService = static_cast<int>(commandLine.getNumber("--tos"));
        const size_t messageCount = commandLine.getNumber("--messages");
        const size_t pushedCount = pushMarkedMessages(context,
                                                      Endpoint::getTcpWildcardEndpoint(address),
                                                      typeOfService,
                                                      messageCount);
        printCheck("the PULL received " + std::to_string(pushedCount) + " of "
                       + std::to_string(messageCount) + " messages of the PUSH with ZMQ_TOS "
                       + Utils::getHexText(static_cast<uint64_t>(typeOfService), 2),
                   pushedCount == messageCount,
                   mismatchCount);
    }

    // the priority is a draft option, netcom refuses a value that would abort the process
    Context::Context netcomContext;
    SocketOptions::SocketOptions socketOptions;
    socketOptions.priority = Settings::MAXIMUM_UNPRIVILEGED_PRIORITY;
    Socket::Socket prioritySocket(netcomContext, Definitions::SocketType::PUSH, "priority");
    const Definitions::SocketStatusType expectedStatusType
        = capabilityReport.draftAvailable ? Definitions::SocketStatusType::OPENED
                                          : Definitions::SocketStatusType::OPTION_FAILED;
    printCheck("priority 6 opens in a draft build and is refused in a stable one",
               prioritySocket.open(socketOptions) == expectedStatusType,
               mismatchCount);
    prioritySocket.close();
    socketOptions.priority = Settings::MAXIMUM_UNPRIVILEGED_PRIORITY + 1;
    Socket::Socket guardedSocket(netcomContext, Definitions::SocketType::PUSH, "guarded");
    printCheck("priority 7 is refused by netcom before libzmq can abort on it",
               guardedSocket.open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED,
               mismatchCount);

    // report the result
    if (mismatchCount != 0) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("every step behaved as expected");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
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

std::string getPeerAddress(zmq::socket_t &client, zmq::socket_t &server)
{
    using namespace netcom;

    // a client that never connects keeps its request queued
    client.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockHostPlan::replyTimeout.count()));
    server.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockHostPlan::replyTimeout.count()));
    zmq::message_t message;
    std::string peerAddress;
    client.send(zmq::str_buffer("ping"));
    if (!server.recv(message).has_value()) {
        return {};
    }
    peerAddress = message.gets(Definitions::PEER_ADDRESS_PROPERTY.data());
    server.send(zmq::str_buffer("pong"));
    if (!client.recv(message).has_value()) {
        return {};
    }
    return peerAddress;
}

size_t getRetryCount(zmq::context_t &context,
                     zmq::socket_t &server,
                     const std::string &endpoint,
                     const std::string &device,
                     bool &replied)
{
    using namespace netcom;

    // the device is set before the connect, libzmq pins every connection of the socket
    zmq::socket_t client(context, zmq::socket_type::req);
    client.set(zmq::sockopt::linger, 0);
    client.set(zmq::sockopt::bindtodevice, device);
    zmq::socket_t monitorSocket(context, zmq::socket_type::pair);
    monitorSocket.set(zmq::sockopt::linger, 0);
    const std::string monitorEndpoint = std::string(MockHostPlan::monitorEndpoint) + "." + device;
    if (zmq_socket_monitor(client.handle(), monitorEndpoint.c_str(), ZMQ_EVENT_CONNECT_RETRIED)
        != 0) {
        return 0;
    }
    monitorSocket.connect(monitorEndpoint);
    client.connect(endpoint);

    // the request reaches the server only over a connection on the device
    server.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockHostPlan::probeTime.count()));
    client.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockHostPlan::replyTimeout.count()));
    client.send(zmq::str_buffer("pinned"));
    zmq::message_t message;
    replied = server.recv(message).has_value() && server.send(zmq::str_buffer("pong")).has_value()
              && client.recv(message).has_value();

    // count the retries of the probe time
    size_t retryCount = 0;
    std::vector<zmq::message_t> frames(2);
    while (monitorSocket.recv(frames.at(0), zmq::recv_flags::dontwait).has_value()) {
        MonitorHandler::SocketEvent socketEvent;
        if (monitorSocket.recv(frames.at(1)).has_value()
            && Monitor::readSocketEvent(frames, socketEvent)
            && socketEvent.socketEventType == Definitions::SocketEventType::CONNECT_RETRIED) {
            ++retryCount;
        }
    }
    zmq_socket_monitor(client.handle(), nullptr, 0);
    return retryCount;
}

void runDeviceSteps(zmq::context_t &context,
                    zmq::socket_t &server,
                    const std::string &endpoint,
                    const std::string &device,
                    size_t &mismatchCount)
{
    using namespace netcom;

    // a client pinned to the device of the data network connects, one pinned to a missing device retries
    bool replied = false;
    const size_t deviceRetryCount = getRetryCount(context, server, endpoint, device, replied);
    printCheck("the client pinned to " + device + " got its reply", replied, mismatchCount);
    const size_t missingRetryCount = getRetryCount(context,
                                                   server,
                                                   endpoint,
                                                   std::string(MockHostPlan::missingDevice),
                                                   replied);
    Utils::printLine("the client pinned to " + std::string(MockHostPlan::missingDevice)
                     + " retried " + std::to_string(missingRetryCount) + " times in "
                     + std::to_string(MockHostPlan::probeTime.count()) + " ms");
    printCheck("the client pinned to a missing device got nothing and kept retrying",
               !replied && missingRetryCount >= 2 && deviceRetryCount == 0,
               mismatchCount);
}

size_t pushMarkedMessages(zmq::context_t &context,
                          const std::string &endpoint,
                          const int typeOfService,
                          const size_t messageCount)
{
    using namespace netcom;

    // the PULL binds unmarked, the PUSH marks every packet it sends
    zmq::socket_t pull(context, zmq::socket_type::pull);
    zmq::socket_t push(context, zmq::socket_type::push);
    pull.set(zmq::sockopt::linger, 0);
    push.set(zmq::sockopt::linger, 0);
    push.set(zmq::sockopt::tos, typeOfService);
    pull.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockHostPlan::replyTimeout.count()));
    pull.bind(endpoint);
    push.connect(pull.get(zmq::sockopt::last_endpoint));
    Utils::printLine("ZMQ_TOS of the PUSH reads back "
                     + Utils::getHexText(static_cast<uint64_t>(push.get(zmq::sockopt::tos)), 2)
                     + ", of the PULL "
                     + Utils::getHexText(static_cast<uint64_t>(pull.get(zmq::sockopt::tos)), 2));

    // every message arrives, the marking changes only the queue of the network
    size_t receivedCount = 0;
    for (size_t index = 0; index < messageCount; ++index) {
        push.send(zmq::buffer("sample " + std::to_string(index)));
        zmq::message_t message;
        if (pull.recv(message).has_value()) {
            ++receivedCount;
        }
    }
    return receivedCount;
}

int pushWithRawPriority(zmq::context_t &context, const std::string &endpoint, const int priority)
{
    using namespace netcom;

    // a stable libzmq does not know the option, a draft one stores any value from 0
    zmq::socket_t pull(context, zmq::socket_type::pull);
    zmq::socket_t push(context, zmq::socket_type::push);
    pull.set(zmq::sockopt::linger, 0);
    push.set(zmq::sockopt::linger, 0);
    if (zmq_setsockopt(push.handle(), MockHostPlan::priorityOption, &priority, sizeof(priority))
        != 0) {
        const int optionError = zmq_errno();
        Utils::printLine("ZMQ_PRIORITY " + std::to_string(priority) + " refused with errno "
                         + std::to_string(optionError) + " " + zmq_strerror(optionError)
                         + ", the build has no draft API");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("ZMQ_PRIORITY " + std::to_string(priority)
                     + " was stored, the I/O thread sets SO_PRIORITY on connect");

    // the connect gives the setting to the kernel, which refuses above 6 without CAP_NET_ADMIN
    pull.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockHostPlan::replyTimeout.count()));
    pull.bind(endpoint);
    push.connect(endpoint);
    push.send(zmq::str_buffer("prioritized"));
    zmq::message_t message;
    if (!pull.recv(message).has_value()) {
        Utils::printLine("the message did not arrive");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("the message arrived with priority " + std::to_string(priority));
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
