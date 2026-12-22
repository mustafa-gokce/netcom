#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../apps/common/include/ListeningSocket.h"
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
 * Send the requests and count the replies, the last request carries the Peer-Address that the server read.
 */
[[nodiscard]] size_t getReplyCount(zmq::socket_ref client,
                                   zmq::socket_ref server,
                                   size_t requestCount,
                                   std::string &peerAddress);

/*
 * Get the count of the monitor events of the type that the monitor socket holds now.
 */
[[nodiscard]] size_t getEventCount(zmq::socket_t &monitorSocket,
                                   netcom::Definitions::SocketEventType socketEventType);

/*
 * Adopt a listening descriptor with ZMQ_USE_FD, the own one of the example or one that a supervisor passed.
 */
void runUseFd(zmq::context_t &context, int inheritedDescriptor, size_t &mismatchCount);

/*
 * Serve an abstract ipc name and get the user id of the client from its Peer-Address.
 */
[[nodiscard]] std::string runAbstract(zmq::context_t &context, size_t &mismatchCount);

/*
 * Restrict local peers by their user id and remote ones by their address.
 */
void runFilters(zmq::context_t &context, const std::string &userId, size_t &mismatchCount);

/*
 * Connect a REP through a SOCKS5 proxy, with the login of RFC 1929 when a user name is given.
 */
void runSocks(zmq::context_t &context,
              const std::string &proxy,
              const std::string &userName,
              const std::string &password,
              size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockSupervisorPlan
{
    // names, counts and timing of the inherited sockets example
    static constexpr std::string_view abstractName = "netcom-abstract";
    static constexpr std::string_view filteredName = "netcom-filtered";
    static constexpr std::string_view monitorEndpoint = "inproc://inherited.monitor";
    static constexpr std::string_view peerAddressPrefix = "localhost:";     // ipc Peer-Address
    static constexpr bool linuxOptions = NETCOM_EXAMPLE_LINUX_OPTIONS != 0; // of Linux sockets
    static constexpr size_t requestCount = 4;
    static constexpr std::chrono::milliseconds replyTimeout = std::chrono::milliseconds(1000);
};

} // namespace

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t maximumDescriptor = 1023;
    CommandLine::CommandLine commandLine("netcom_example_51_inherited_sockets", "");
    commandLine.addNumberOption("--fd",
                                "N",
                                "adopt the listening descriptor N that a supervisor passed, 3 with "
                                "tools/inherit_socket.py, instead of opening one",
                                0,
                                0,
                                maximumDescriptor);
    commandLine
        .addTextOption("--socks",
                       "HOST:PORT",
                       "SOCKS5 proxy of the socks step, tools/socks5_server.py, empty skips it",
                       "");
    commandLine.addTextOption("--user",
                              "NAME",
                              "user name of RFC 1929 for the proxy, draft API",
                              "");
    commandLine.addTextOption("--password",
                              "TEXT",
                              "password of RFC 1929 for the proxy, draft API",
                              "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    Utils::printLine(Capability::getCapabilityText(Capability::getCapabilityReport()));

    // a supervisor holds the listening socket, the server adopts it
    size_t mismatchCount = 0;
    const int inheritedDescriptor = commandLine.getGiven("--fd")
                                        ? static_cast<int>(commandLine.getNumber("--fd"))
                                        : Definitions::NO_FILE_DESCRIPTOR;
    runUseFd(context, inheritedDescriptor, mismatchCount);

    // abstract names and the credentials of local peers belong to Linux
    if (!MockSupervisorPlan::linuxOptions) {
        Utils::printLine(
            "skip the abstract ipc and the ipc filters: they are features of Linux sockets");
        runFilters(context, "", mismatchCount);
    } else {
        runFilters(context, runAbstract(context, mismatchCount), mismatchCount);
    }

    // the proxy runs outside the example
    const std::string proxy = commandLine.getText("--socks");
    if (proxy.empty()) {
        Utils::printLine("skip the SOCKS5 step: give --socks HOST:PORT of tools/socks5_server.py");
    } else {
        runSocks(context,
                 proxy,
                 commandLine.getText("--user"),
                 commandLine.getText("--password"),
                 mismatchCount);
    }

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

size_t getReplyCount(zmq::socket_ref client,
                     zmq::socket_ref server,
                     const size_t requestCount,
                     std::string &peerAddress)
{
    using namespace netcom;

    // a client that is refused keeps its request queued
    client.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockSupervisorPlan::replyTimeout.count()));
    server.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockSupervisorPlan::replyTimeout.count()));
    size_t replyCount = 0;
    for (size_t index = 0; index < requestCount; ++index) {
        client.send(zmq::buffer("request " + std::to_string(index)));
        zmq::message_t message;
        if (!server.recv(message).has_value()) {
            return replyCount;
        }
        peerAddress = message.gets(Definitions::PEER_ADDRESS_PROPERTY.data());
        server.send(zmq::str_buffer("reply"));
        if (client.recv(message).has_value()) {
            ++replyCount;
        }
    }
    return replyCount;
}

size_t getEventCount(zmq::socket_t &monitorSocket,
                     const netcom::Definitions::SocketEventType socketEventType)
{
    using namespace netcom;

    // read every event that waits
    size_t eventCount = 0;
    std::vector<zmq::message_t> frames(2);
    while (monitorSocket.recv(frames.at(0), zmq::recv_flags::dontwait).has_value()) {
        MonitorHandler::SocketEvent socketEvent;
        if (monitorSocket.recv(frames.at(1)).has_value()
            && Monitor::readSocketEvent(frames, socketEvent)
            && socketEvent.socketEventType == socketEventType) {
            ++eventCount;
        }
    }
    return eventCount;
}

void runUseFd(zmq::context_t &context, const int inheritedDescriptor, size_t &mismatchCount)
{
    using namespace netcom;

    // without a supervisor the example plays it and opens the listener itself
    ListeningSocket::ListeningSocket listeningSocket;
    int descriptor = inheritedDescriptor;
    if (descriptor == Definitions::NO_FILE_DESCRIPTOR) {
        if (!listeningSocket.open(Settings::LOOPBACK_ADDRESS, 0, Settings::LISTEN_BACKLOG)) {
            printCheck("the supervisor opened a listening socket", false, mismatchCount);
            return;
        }
        descriptor = listeningSocket.getDescriptor();
        Utils::printLine("the supervisor listens on port "
                         + std::to_string(listeningSocket.getPort()) + " with descriptor "
                         + std::to_string(descriptor));
    }

    // the bind adopts the descriptor instead of opening a socket, from then on libzmq closes it with the REP
    zmq::socket_t server(context, zmq::socket_type::rep);
    server.set(zmq::sockopt::linger, 0);
    server.set(zmq::sockopt::use_fd, descriptor);
    server.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS));
    listeningSocket.release();
    const std::string endpoint = server.get(zmq::sockopt::last_endpoint);
    Utils::printLine("ZMQ_USE_FD " + std::to_string(server.get(zmq::sockopt::use_fd))
                     + ", last_endpoint " + endpoint);
    printCheck("last_endpoint names the port of the adopted socket",
               listeningSocket.getPort() == 0
                   || endpoint
                          == Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                      listeningSocket.getPort()),
               mismatchCount);

    // a client connects the port of the supervisor
    zmq::socket_t client(context, zmq::socket_type::req);
    client.set(zmq::sockopt::linger, 0);
    client.connect(endpoint);
    std::string peerAddress;
    printCheck("every request over the adopted socket got its reply",
               getReplyCount(client, server, MockSupervisorPlan::requestCount, peerAddress)
                   == MockSupervisorPlan::requestCount,
               mismatchCount);
}

std::string runAbstract(zmq::context_t &context, size_t &mismatchCount)
{
    using namespace netcom;

    // an abstract name has no file, a crashed server leaves nothing behind
    zmq::socket_t server(context, zmq::socket_type::rep);
    zmq::socket_t client(context, zmq::socket_type::req);
    server.set(zmq::sockopt::linger, 0);
    client.set(zmq::sockopt::linger, 0);
    const std::string endpoint = Endpoint::getAbstractIpcEndpoint(MockSupervisorPlan::abstractName);
    server.bind(endpoint);
    client.connect(endpoint);
    std::string peerAddress;
    const size_t replyCount = getReplyCount(client,
                                            server,
                                            MockSupervisorPlan::requestCount,
                                            peerAddress);
    Utils::printLine("round trip over " + server.get(zmq::sockopt::last_endpoint) + " ("
                     + std::to_string(replyCount) + "), Peer-Address " + peerAddress);
    printCheck("every request over the abstract name got its reply",
               replyCount == MockSupervisorPlan::requestCount,
               mismatchCount);

    // the Peer-Address of ipc is localhost:UID:GID:PID of the client process
    const bool credentialsRead = peerAddress.rfind(MockSupervisorPlan::peerAddressPrefix, 0) == 0
                                 && std::count(peerAddress.begin(), peerAddress.end(), ':') == 3;
    printCheck("the Peer-Address of ipc names the user, the group and the process of the client",
               credentialsRead,
               mismatchCount);
    if (!credentialsRead) {
        return {};
    }
    const size_t userStart = MockSupervisorPlan::peerAddressPrefix.size();
    return peerAddress.substr(userStart, peerAddress.find(':', userStart) - userStart);
}

void runFilters(zmq::context_t &context, const std::string &userId, size_t &mismatchCount)
{
    using namespace netcom;

    // the filters are copied into the listener on the bind, so they are set first
    zmq::socket_t monitorSocket(context, zmq::socket_type::pair);
    monitorSocket.set(zmq::sockopt::linger, 0);
    if (!userId.empty()) {
        const int otherUserId = std::stoi(userId) + 1;
        zmq::socket_t server(context, zmq::socket_type::rep);
        zmq::socket_t client(context, zmq::socket_type::req);
        server.set(zmq::sockopt::linger, 0);
        client.set(zmq::sockopt::linger, 0);
        zmq_setsockopt(server.handle(), ZMQ_IPC_FILTER_UID, &otherUserId, sizeof(otherUserId));
        zmq_socket_monitor(server.handle(),
                           std::string(MockSupervisorPlan::monitorEndpoint).c_str(),
                           ZMQ_EVENT_ACCEPT_FAILED);
        monitorSocket.connect(std::string(MockSupervisorPlan::monitorEndpoint));
        server.bind(Endpoint::getAbstractIpcEndpoint(MockSupervisorPlan::filteredName));
        client.connect(Endpoint::getAbstractIpcEndpoint(MockSupervisorPlan::filteredName));
        std::string peerAddress;
        const size_t replyCount = getReplyCount(client, server, 1, peerAddress);
        const size_t refusedCount = getEventCount(monitorSocket,
                                                  Definitions::SocketEventType::ACCEPT_FAILED);
        Utils::printLine("ZMQ_IPC_FILTER_UID " + std::to_string(otherUserId) + ": "
                         + std::to_string(replyCount) + " replies, " + std::to_string(refusedCount)
                         + " ACCEPT_FAILED");
        printCheck("a client of user " + userId + " is refused by a filter of another user",
                   replyCount == 0 && refusedCount >= 1,
                   mismatchCount);
        zmq_socket_monitor(server.handle(), nullptr, 0);
        monitorSocket.disconnect(std::string(MockSupervisorPlan::monitorEndpoint));
    }

    // a remote peer is filtered by its address, only 127.0.0.2 may connect
    zmq::socket_t server(context, zmq::socket_type::rep);
    server.set(zmq::sockopt::linger, 0);
    zmq_setsockopt(server.handle(),
                   ZMQ_TCP_ACCEPT_FILTER,
                   Settings::SOURCE_ADDRESS.data(),
                   Settings::SOURCE_ADDRESS.size());
    server.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS));
    const std::string endpoint = server.get(zmq::sockopt::last_endpoint);
    const uint16_t port = static_cast<uint16_t>(
        std::stoul(endpoint.substr(endpoint.rfind(':') + 1)));
    zmq::socket_t refusedClient(context, zmq::socket_type::req);
    zmq::socket_t sourceClient(context, zmq::socket_type::req);
    refusedClient.set(zmq::sockopt::linger, 0);
    sourceClient.set(zmq::sockopt::linger, 0);
    refusedClient.connect(endpoint);
    std::string peerAddress;
    const size_t refusedReplyCount = getReplyCount(refusedClient, server, 1, peerAddress);
    sourceClient.connect(Endpoint::getSourceTcpEndpoint(Settings::SOURCE_ADDRESS,
                                                        0,
                                                        Settings::LOOPBACK_ADDRESS,
                                                        port));
    const size_t sourceReplyCount = getReplyCount(sourceClient, server, 1, peerAddress);
    printCheck("ZMQ_TCP_ACCEPT_FILTER " + std::string(Settings::SOURCE_ADDRESS)
                   + " refuses 127.0.0.1 and serves the client from " + peerAddress,
               refusedReplyCount == 0 && sourceReplyCount == 1
                   && peerAddress == Settings::SOURCE_ADDRESS,
               mismatchCount);
}

void runSocks(zmq::context_t &context,
              const std::string &proxy,
              const std::string &userName,
              const std::string &password,
              size_t &mismatchCount)
{
    using namespace netcom;

    // the server knows nothing of the proxy, the client connects through it
    Context::Context netcomContext;
    zmq::socket_t server(context, zmq::socket_type::rep);
    server.set(zmq::sockopt::linger, 0);
    server.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS));
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = std::chrono::milliseconds(0);
    socketOptions.socksProxy = proxy;
    socketOptions.socksUserName = userName;
    socketOptions.socksPassword = password;
    Socket::Socket client(netcomContext, Definitions::SocketType::REQ, "socks.client");
    const Definitions::SocketStatusType statusType = client.open(socketOptions);
    const bool draftAvailable = Capability::getCapabilityReport().draftAvailable;
    if (!userName.empty() && !draftAvailable) {
        printCheck("the login of RFC 1929 needs the draft API, netcom refuses it in a stable build",
                   statusType == Definitions::SocketStatusType::OPTION_FAILED,
                   mismatchCount);
        return;
    }
    if (statusType != Definitions::SocketStatusType::OPENED) {
        printCheck("the client through " + proxy + " opened", false, mismatchCount);
        return;
    }

    // the client connects the server through the proxy and talks through its handle
    if (client.connect(server.get(zmq::sockopt::last_endpoint))
        != Definitions::SocketStatusType::CONNECTED) {
        printCheck("the client through " + proxy + " connected", false, mismatchCount);
        return;
    }
    std::string peerAddress;
    const size_t replyCount = getReplyCount(zmq::socket_ref(zmq::from_handle, client.getHandle()),
                                            server,
                                            MockSupervisorPlan::requestCount,
                                            peerAddress);
    printCheck("every request through the SOCKS5 proxy " + proxy + " got its reply, Peer-Address "
                   + peerAddress,
               replyCount == MockSupervisorPlan::requestCount,
               mismatchCount);
}
