#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <sstream>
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
 * Read a PEM file of the certificate directory, empty when it can not be read.
 */
[[nodiscard]] std::string readPemFile(const std::string &certificateDirectory,
                                      const std::string &fileName);

/*
 * Set a text option of the WSS draft names through the handle and get false when libzmq refuses it.
 */
[[nodiscard]] bool setTextOption(zmq::socket_t &socket, int option, const std::string &text);

/*
 * Connect a REQ with the trust choices of a case, send requests and get the count of replies within the timeout.
 */
[[nodiscard]] size_t runClient(zmq::context_t &context,
                               zmq::socket_t &server,
                               const std::string &endpoint,
                               const std::string &trustPem,
                               const std::string &hostName,
                               bool trustSystem,
                               size_t requestCount);

/*
 * Connect a REQ that trusts the wrong authority and get the first events of its monitor.
 */
[[nodiscard]] std::vector<netcom::MonitorHandler::SocketEvent> getFailedClientEvents(
    zmq::context_t &context, const std::string &endpoint, const std::string &trustPem);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockTlsPlan
{
    // names, texts and timing of the secure WebSocket example
    static constexpr std::string_view monitorEndpoint
        = "inproc://secure.websocket.monitor";                       // PAIR of the client monitor
    static constexpr std::string_view certificateHost = "localhost"; // name in the server certificate
    static constexpr std::string_view wrongHost = "example.org";     // name the certificate lacks
    static constexpr size_t roundTripCount = 4;
    static constexpr std::chrono::milliseconds replyTimeout = std::chrono::milliseconds(1500);
    static constexpr std::chrono::milliseconds eventTimeout = std::chrono::milliseconds(3000);
    static constexpr std::string_view certificateDirectory
        = NETCOM_EXAMPLE_CERT_DIRECTORY; // written by the configure of the TLS test build
};

} // namespace

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_48_secure_websocket", "");
    commandLine.addTextOption(
        "--cert-dir",
        "DIR",
        "ca.pem, server.pem, server.key and other-ca.pem of tools/make_test_certs.sh",
        std::string(MockTlsPlan::certificateDirectory));
    commandLine.addNumberOption("--port",
                                "PORT",
                                "port of wss://127.0.0.1:PORT/netcom",
                                Settings::SECURE_WEBSOCKET_PORT,
                                1024,
                                65535);
    commandLine.addFlag(
        "--no-key",
        "bind without ZMQ_WSS_KEY_PEM and ZMQ_WSS_CERT_PEM: libzmq asserts and the process "
        "aborts");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const std::string certificateDirectory = commandLine.getText("--cert-dir");
    const uint16_t port = static_cast<uint16_t>(commandLine.getNumber("--port"));

    // this build must have wss, which libzmq names in upper case
    size_t mismatchCount = 0;
    const Capability::CapabilityReport capabilityReport = Capability::getCapabilityReport();
    Utils::printLine(Capability::getCapabilityText(capabilityReport));
    Utils::printLine(Capability::getTransportText(capabilityReport));
    printCheck("zmq_has(\"WSS\") is 1 in this build", zmq_has("WSS") == 1, mismatchCount);
    printCheck("zmq_has(\"wss\") is 0, the name is upper case", zmq_has("wss") == 0, mismatchCount);
    if (!capabilityReport.wssAvailable) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the server reads its key and certificate on bind, a missing one stops the process inside libzmq
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    zmq::socket_t server(context, zmq::socket_type::rep);
    server.set(zmq::sockopt::linger, 0);
    const std::string serverKey = readPemFile(certificateDirectory, "server.key");
    const std::string serverCertificate = readPemFile(certificateDirectory, "server.pem");
    const std::string trustedAuthority = readPemFile(certificateDirectory, "ca.pem");
    const std::string otherAuthority = readPemFile(certificateDirectory, "other-ca.pem");
    printCheck("the four PEM files of " + certificateDirectory + " were read",
               !serverKey.empty() && !serverCertificate.empty() && !trustedAuthority.empty()
                   && !otherAuthority.empty(),
               mismatchCount);
    if (!commandLine.getFlag("--no-key")) {
        printCheck("the server took ZMQ_WSS_KEY_PEM and ZMQ_WSS_CERT_PEM",
                   setTextOption(server, ZMQ_WSS_KEY_PEM, serverKey)
                       && setTextOption(server, ZMQ_WSS_CERT_PEM, serverCertificate),
                   mismatchCount);
    }
    const std::string bindEndpoint = Endpoint::getSecureWebSocketEndpoint(Settings::LOOPBACK_ADDRESS,
                                                                          port,
                                                                          Settings::WEBSOCKET_PATH);
    Utils::printLine("binding " + bindEndpoint);
    server.bind(bindEndpoint);
    printCheck("last_endpoint of the REP is " + bindEndpoint,
               server.get(zmq::sockopt::last_endpoint) == bindEndpoint,
               mismatchCount);

    // a client that trusts the authority and checks the name of the certificate
    const std::string endpoint = Endpoint::getSecureWebSocketEndpoint(MockTlsPlan::certificateHost,
                                                                      port,
                                                                      Settings::WEBSOCKET_PATH);
    const size_t replyCount = runClient(context,
                                        server,
                                        endpoint,
                                        trustedAuthority,
                                        std::string(MockTlsPlan::certificateHost),
                                        false,
                                        MockTlsPlan::roundTripCount);
    Utils::printLine("round trip over " + endpoint + " (" + std::to_string(replyCount) + ")");
    printCheck("the client that trusts ca.pem and names localhost got every reply",
               replyCount == MockTlsPlan::roundTripCount,
               mismatchCount);

    // a client that trusts another authority fails the TLS handshake and tries again
    const std::vector<MonitorHandler::SocketEvent> socketEvents
        = getFailedClientEvents(context, endpoint, otherAuthority);
    printCheck("the client that trusts other-ca.pem saw HANDSHAKE_FAILED_NO_DETAIL",
               std::any_of(socketEvents.begin(),
                           socketEvents.end(),
                           [](const MonitorHandler::SocketEvent &socketEvent) {
                               return socketEvent.socketEventType
                                      == Definitions::SocketEventType::HANDSHAKE_FAILED_NO_DETAIL;
                           }),
               mismatchCount);
    printCheck("then it connected again, CONNECT_RETRIED",
               !socketEvents.empty()
                   && socketEvents.back().socketEventType
                          == Definitions::SocketEventType::CONNECT_RETRIED,
               mismatchCount);
    if (!socketEvents.empty()) {
        Utils::printLine("the monitor of the client names its endpoint "
                         + socketEvents.front().endpoint);
    }

    // a wrong name, no name at all, and the trust of the system
    printCheck("the client that names " + std::string(MockTlsPlan::wrongHost) + " got no reply",
               runClient(context,
                         server,
                         endpoint,
                         trustedAuthority,
                         std::string(MockTlsPlan::wrongHost),
                         false,
                         1)
                   == 0,
               mismatchCount);
    const std::string addressEndpoint
        = Endpoint::getSecureWebSocketEndpoint(Settings::LOOPBACK_ADDRESS,
                                               port,
                                               Settings::WEBSOCKET_PATH);
    printCheck("the client without ZMQ_WSS_HOSTNAME got its reply over " + addressEndpoint
                   + ": no name is checked",
               runClient(context, server, addressEndpoint, trustedAuthority, "", false, 1) == 1,
               mismatchCount);
    printCheck(
        "the client that trusts the authorities of the system got no reply",
        runClient(context, server, endpoint, "", std::string(MockTlsPlan::certificateHost), true, 1)
            == 0,
        mismatchCount);

    // the options are write-only
    static constexpr size_t optionTextSize = 256;
    std::vector<char> optionText(optionTextSize);
    size_t optionTextLength = optionText.size();
    const bool optionRead = zmq_getsockopt(server.handle(),
                                           ZMQ_WSS_CERT_PEM,
                                           optionText.data(),
                                           &optionTextLength)
                            == 0;
    printCheck("reading ZMQ_WSS_CERT_PEM back fails with EINVAL, the WSS options are write-only",
               !optionRead && zmq_errno() == EINVAL,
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

std::string readPemFile(const std::string &certificateDirectory, const std::string &fileName)
{
    // the whole file is one PEM text
    std::ifstream file(certificateDirectory + "/" + fileName);
    if (!file.is_open()) {
        return {};
    }
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

bool setTextOption(zmq::socket_t &socket, const int option, const std::string &text)
{
    // cppzmq has no wrapper for the WSS draft names
    return zmq_setsockopt(socket.handle(), option, text.data(), text.size()) == 0;
}

size_t runClient(zmq::context_t &context,
                 zmq::socket_t &server,
                 const std::string &endpoint,
                 const std::string &trustPem,
                 const std::string &hostName,
                 const bool trustSystem,
                 const size_t requestCount)
{
    using namespace netcom;

    // the trust choices go in before the connect, the engine reads them per connection
    zmq::socket_t client(context, zmq::socket_type::req);
    client.set(zmq::sockopt::linger, 0);
    client.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockTlsPlan::replyTimeout.count()));
    server.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockTlsPlan::replyTimeout.count()));
    if (!trustPem.empty() && !setTextOption(client, ZMQ_WSS_TRUST_PEM, trustPem)) {
        return 0;
    }
    if (!hostName.empty() && !setTextOption(client, ZMQ_WSS_HOSTNAME, hostName)) {
        return 0;
    }
    const int trustSystemValue = trustSystem ? 1 : 0;
    if (zmq_setsockopt(client.handle(),
                       ZMQ_WSS_TRUST_SYSTEM,
                       &trustSystemValue,
                       sizeof(trustSystemValue))
        != 0) {
        return 0;
    }
    client.connect(endpoint);

    // every reply that comes back within the timeout counts
    size_t replyCount = 0;
    for (size_t index = 0; index < requestCount; ++index) {
        zmq::message_t message;
        client.send(zmq::str_buffer("ping"));
        if (!server.recv(message).has_value()) {
            return replyCount;
        }
        if (index == 0) {
            Utils::printLine("the server got a request, Peer-Address "
                             + std::string(message.gets(Definitions::PEER_ADDRESS_PROPERTY.data())));
        }
        server.send(zmq::str_buffer("pong"));
        if (client.recv(message).has_value()) {
            ++replyCount;
        }
    }
    return replyCount;
}

std::vector<netcom::MonitorHandler::SocketEvent> getFailedClientEvents(zmq::context_t &context,
                                                                       const std::string &endpoint,
                                                                       const std::string &trustPem)
{
    using namespace netcom;

    // the monitor of the client starts before its connect
    zmq::socket_t client(context, zmq::socket_type::req);
    client.set(zmq::sockopt::linger, 0);
    zmq::socket_t monitorSocket(context, zmq::socket_type::pair);
    monitorSocket.set(zmq::sockopt::linger, 0);
    if (!setTextOption(client, ZMQ_WSS_TRUST_PEM, trustPem)
        || !setTextOption(client, ZMQ_WSS_HOSTNAME, std::string(MockTlsPlan::certificateHost))
        || zmq_socket_monitor(client.handle(),
                              std::string(MockTlsPlan::monitorEndpoint).c_str(),
                              ZMQ_EVENT_ALL)
               != 0) {
        return {};
    }
    monitorSocket.connect(std::string(MockTlsPlan::monitorEndpoint));
    client.connect(endpoint);

    // print the events up to the first retry
    std::vector<MonitorHandler::SocketEvent> socketEvents;
    [[maybe_unused]] const bool retried
        = waitUntil(MockTlsPlan::eventTimeout, [&monitorSocket, &socketEvents]() {
              std::vector<zmq::message_t> frames(2);
              while (monitorSocket.recv(frames.at(0), zmq::recv_flags::dontwait).has_value()) {
                  if (!monitorSocket.recv(frames.at(1), zmq::recv_flags::dontwait).has_value()) {
                      return false;
                  }
                  MonitorHandler::SocketEvent socketEvent;
                  if (!Monitor::readSocketEvent(frames, socketEvent)) {
                      continue;
                  }
                  static constexpr size_t valueDigitCount = 8;
                  Utils::printLine(
                      "client monitor "
                      + std::string(Definitions::getSocketEventTypeText(socketEvent.socketEventType))
                      + " value 0x" + Utils::getHexText(socketEvent.value, valueDigitCount));
                  socketEvents.push_back(socketEvent);
                  if (socketEvent.socketEventType == Definitions::SocketEventType::CONNECT_RETRIED) {
                      return true;
                  }
              }
              return false;
          });
    zmq_socket_monitor(client.handle(), nullptr, 0);
    return socketEvents;
}
