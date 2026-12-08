#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"

/*
 * Warn the user that a call of the libzmq C API returned -1, with the text of zmq_errno.
 */
void warnZmqError(const std::string &callName);

/*
 * Set the linger and the receive timeout of a socket, so no context termination and no receive waits forever.
 */
void applyOptions(zmq::socket_t &socket, std::chrono::milliseconds receiveTimeout);

/*
 * Bind a socket to an endpoint through the C API, get false and warn the user when it fails.
 */
[[nodiscard]] bool bindEndpoint(zmq::socket_t &socket, const std::string &endpoint);

/*
 * Bind a socket to an endpoint that was unbound a moment ago, trying again after EADDRINUSE.
 * libzmq frees the port in its I/O thread, a moment after the unbind returned.
 */
[[nodiscard]] bool bindEndpointAgain(zmq::socket_t &socket, const std::string &endpoint);

/*
 * Connect a socket to an endpoint through the C API, get false and warn the user when it fails.
 */
[[nodiscard]] bool connectEndpoint(zmq::socket_t &socket, const std::string &endpoint);

/*
 * Send a text as one message without waiting, get false when libzmq reports an empty result.
 */
[[nodiscard]] bool sendText(zmq::socket_t &socket, const std::string &text);

/*
 * Receive a message as a text within the receive timeout of the socket, get false for none.
 */
[[nodiscard]] bool receiveText(zmq::socket_t &socket, std::string &text);

/*
 * Print a yes or no line and get the answer, so the program can check it.
 */
[[nodiscard]] bool printAnswer(const std::string &question, bool answer);

/*
 * Connect before bind on inproc and show that two contexts do not share their inproc names.
 */
[[nodiscard]] bool checkInproc(zmq::context_t &context);

/*
 * Bind and connect an ipc endpoint where the platform has ipc, or print that it has not.
 * A path that is too long for the socket address is refused.
 */
[[nodiscard]] bool checkIpc(zmq::context_t &context);

/*
 * Bind a tcp wildcard port, read the port back, refuse a used port and bind a host name.
 */
[[nodiscard]] bool checkTcp(zmq::context_t &context);

/*
 * Connect a tcp socket to a port where nobody listens and bind the port afterwards.
 */
[[nodiscard]] bool checkTcpConnectBeforeBind(zmq::context_t &context);

/*
 * Bind the IPv6 loopback address where the host has it, or print that it has not.
 */
[[nodiscard]] bool checkIpv6(zmq::context_t &context);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_05_transports", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // run the checks, the context is declared before the sockets that the checks create
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    const bool inprocChecked = checkInproc(context);
    const bool ipcChecked = checkIpc(context);
    const bool tcpChecked = checkTcp(context);
    const bool connectBeforeBindChecked = checkTcpConnectBeforeBind(context);
    const bool ipv6Checked = checkIpv6(context);

    // expose whether every check ended as expected
    const bool succeeded = inprocChecked && ipcChecked && tcpChecked && connectBeforeBindChecked
                           && ipv6Checked;
    return succeeded ? 0 : 1;
}

void warnZmqError(const std::string &callName)
{
    // warn the user
    const std::string warningMessage = callName + " failed with " + std::to_string(zmq_errno())
                                       + " (" + zmq_strerror(zmq_errno()) + ")";
    netcom::Utils::logWarning(warningMessage);
}

void applyOptions(zmq::socket_t &socket, const std::chrono::milliseconds receiveTimeout)
{
    // set the linger of Settings and the receive timeout
    socket.set(zmq::sockopt::linger,
               static_cast<int>(netcom::Settings::SOCKET_LINGER_TIMEOUT_MSEC.count()));
    socket.set(zmq::sockopt::rcvtimeo, static_cast<int>(receiveTimeout.count()));
}

bool bindEndpoint(zmq::socket_t &socket, const std::string &endpoint)
{
    // endpoint must be bound
    if (zmq_bind(socket.handle(), endpoint.c_str()) == -1) {
        warnZmqError("zmq_bind " + endpoint);
        return false;
    }

    // endpoint bound successfully
    return true;
}

bool bindEndpointAgain(zmq::socket_t &socket, const std::string &endpoint)
{
    using namespace netcom;

    // try again every millisecond until the port is free or the request timeout is over
    static constexpr std::chrono::milliseconds tryPeriod = std::chrono::milliseconds(1);
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                           + Settings::REQUEST_TIMEOUT_MSEC;
    while (zmq_bind(socket.handle(), endpoint.c_str()) == -1) {
        // only a port that is still in use is worth another try
        if (zmq_errno() != EADDRINUSE || std::chrono::steady_clock::now() >= deadline) {
            warnZmqError("zmq_bind " + endpoint);
            return false;
        }
        std::this_thread::sleep_for(tryPeriod);
    }

    // endpoint bound successfully
    return true;
}

bool connectEndpoint(zmq::socket_t &socket, const std::string &endpoint)
{
    // endpoint must be connected
    if (zmq_connect(socket.handle(), endpoint.c_str()) == -1) {
        warnZmqError("zmq_connect " + endpoint);
        return false;
    }

    // endpoint connected successfully
    return true;
}

bool sendText(zmq::socket_t &socket, const std::string &text)
{
    // message must be queued
    const zmq::send_result_t sentSize = socket.send(zmq::buffer(text), zmq::send_flags::dontwait);
    if (!sentSize.has_value()) {
        netcom::Utils::logWarning("The send returned an empty result");
        return false;
    }

    // text sent successfully
    return true;
}

bool receiveText(zmq::socket_t &socket, std::string &text)
{
    // message must arrive before the receive timeout of the socket
    zmq::message_t message;
    const zmq::recv_result_t receivedSize = socket.recv(message, zmq::recv_flags::none);
    if (!receivedSize.has_value()) {
        return false;
    }

    // set the text
    text = message.to_string();

    // text received successfully
    return true;
}

bool printAnswer(const std::string &question, const bool answer)
{
    // print the answer
    netcom::Utils::printLine(question + ": " + (answer ? "yes" : "no"));

    // expose the answer
    return answer;
}

bool checkInproc(zmq::context_t &context)
{
    using namespace netcom;

    // connect first and send, the endpoint does not exist yet, since 4.0.0 inproc allows that
    zmq::socket_t connectSocket(context, zmq::socket_type::pair);
    zmq::socket_t bindSocket(context, zmq::socket_type::pair);
    applyOptions(connectSocket, Settings::REQUEST_TIMEOUT_MSEC);
    applyOptions(bindSocket, Settings::REQUEST_TIMEOUT_MSEC);
    static constexpr std::string_view endpointName = "transports-inproc";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    const bool connected = connectEndpoint(connectSocket, endpoint)
                           && sendText(connectSocket, "early");
    Utils::printLine("connected and sent before the bind of " + endpoint);

    // bind afterwards, the message waits in the pipe and arrives now
    std::string text;
    const bool bound = connected && bindEndpoint(bindSocket, endpoint);
    const bool receivedChecked = printAnswer("message of a connect before bind arrived",
                                             bound && receiveText(bindSocket, text)
                                                 && text == "early");

    // a socket of another context has its own inproc names, so it never meets the bound socket
    zmq::socket_t separateSocket(context, zmq::socket_type::pair);
    applyOptions(separateSocket, Settings::POLL_PERIOD_MSEC);
    static constexpr std::string_view separateName = "transports-separate";
    const std::string separateEndpoint = Endpoint::getInprocEndpoint(separateName);
    zmq::context_t otherContext(Settings::IO_THREAD_COUNT);
    zmq::socket_t otherSocket(otherContext, zmq::socket_type::pair);
    applyOptions(otherSocket, Settings::POLL_PERIOD_MSEC);
    otherSocket.set(zmq::sockopt::linger, 0);
    const bool otherSent = bindEndpoint(separateSocket, separateEndpoint)
                           && connectEndpoint(otherSocket, separateEndpoint)
                           && sendText(otherSocket, "lost");
    std::string lostText;
    const bool separatedChecked
        = printAnswer("socket of another context never reaches the endpoint",
                      otherSent && !receiveText(separateSocket, lostText) && lostText.empty());

    // the message waits for a bind of the same name in its own context, which receives it
    zmq::socket_t otherBindSocket(otherContext, zmq::socket_type::pair);
    applyOptions(otherBindSocket, Settings::REQUEST_TIMEOUT_MSEC);
    std::string waitingText;
    const bool waitedChecked
        = printAnswer("message arrived at the bind of the same name in its own context",
                      otherSent && bindEndpoint(otherBindSocket, separateEndpoint)
                          && receiveText(otherBindSocket, waitingText) && waitingText == "lost");
    return receivedChecked && separatedChecked && waitedChecked;
}

bool checkIpc(zmq::context_t &context)
{
    using namespace netcom;

    // ask libzmq whether this build has ipc, a MinGW build without afunix.h has not
    if (zmq_has("ipc") == 0) {
        Utils::printLine("ipc is not available on this platform, skipped");
        return true;
    }
    Utils::printLine("ipc is available on this platform");

    // bind a wildcard path, libzmq picks a file name of its own and removes the file on close
    zmq::socket_t bindSocket(context, zmq::socket_type::pair);
    zmq::socket_t connectSocket(context, zmq::socket_type::pair);
    applyOptions(bindSocket, Settings::REQUEST_TIMEOUT_MSEC);
    applyOptions(connectSocket, Settings::REQUEST_TIMEOUT_MSEC);
    const std::string wildcardEndpoint = Endpoint::getIpcEndpoint(Definitions::WILDCARD_PORT);
    const bool bound = bindEndpoint(bindSocket, wildcardEndpoint);
    const std::string endpoint = bound ? bindSocket.get(zmq::sockopt::last_endpoint)
                                       : std::string();

    // connect and send through the socket file
    std::string text;
    const bool exchanged = bound && connectEndpoint(connectSocket, endpoint)
                           && sendText(connectSocket, "through a file")
                           && receiveText(bindSocket, text);
    const bool exchangedChecked = printAnswer("message went through the ipc socket file",
                                              exchanged && text == "through a file");

    // a path longer than the sun_path of the system is refused with ENAMETOOLONG
    static constexpr size_t longPathSize = 300;
    zmq::socket_t longSocket(context, zmq::socket_type::pair);
    applyOptions(longSocket, Settings::POLL_PERIOD_MSEC);
    const std::string longEndpoint = Endpoint::getIpcEndpoint(std::string(longPathSize, 'a'));
    const bool refused = zmq_bind(longSocket.handle(), longEndpoint.c_str()) == -1;
    const int refusedError = zmq_errno();
    Utils::printLine("bind of a path of " + std::to_string(longPathSize)
                     + " characters failed with \"" + zmq_strerror(refusedError) + "\"");
    const bool refusedChecked = printAnswer("too long path is refused with ENAMETOOLONG",
                                            refused && refusedError == ENAMETOOLONG);
    return exchangedChecked && refusedChecked;
}

bool checkTcp(zmq::context_t &context)
{
    using namespace netcom;

    // bind the wildcard port, the system picks a free port and last_endpoint tells it
    zmq::socket_t bindSocket(context, zmq::socket_type::pair);
    zmq::socket_t connectSocket(context, zmq::socket_type::pair);
    applyOptions(bindSocket, Settings::REQUEST_TIMEOUT_MSEC);
    applyOptions(connectSocket, Settings::REQUEST_TIMEOUT_MSEC);
    const std::string wildcardEndpoint = Endpoint::getTcpWildcardEndpoint(
        Settings::LOOPBACK_ADDRESS);
    if (!bindEndpoint(bindSocket, wildcardEndpoint)) {
        return false;
    }
    const std::string endpoint = bindSocket.get(zmq::sockopt::last_endpoint);
    const size_t portPosition = endpoint.rfind(':');
    uint16_t port = 0;
    const bool portChecked = printAnswer("system picked a port that last_endpoint tells",
                                         portPosition != std::string::npos
                                             && Utils::parseUint16(endpoint.substr(portPosition + 1),
                                                                   port)
                                             && port != 0 && endpoint != wildcardEndpoint);

    // the port is taken now, a second bind of it fails with EADDRINUSE
    zmq::socket_t secondSocket(context, zmq::socket_type::pair);
    applyOptions(secondSocket, Settings::POLL_PERIOD_MSEC);
    const bool inUse = zmq_bind(secondSocket.handle(), endpoint.c_str()) == -1;
    const int inUseError = zmq_errno();
    Utils::printLine(std::string("second bind failed with \"") + zmq_strerror(inUseError) + "\"");
    const bool inUseChecked = printAnswer("second bind of the same port is refused with EADDRINUSE",
                                          inUse && inUseError == EADDRINUSE);

    // libzmq 4.3.5 resolves a host name on bind too, netcom binds the address of Settings
    zmq::socket_t nameSocket(context, zmq::socket_type::pair);
    applyOptions(nameSocket, Settings::POLL_PERIOD_MSEC);
    static constexpr std::string_view hostName = "localhost";
    const bool nameBound = bindEndpoint(nameSocket, Endpoint::getTcpWildcardEndpoint(hostName));
    const bool nameChecked = printAnswer("bind of a host name works in libzmq 4.3.5", nameBound);

    // connect and send through the port
    std::string text;
    const bool exchanged = connectEndpoint(connectSocket, endpoint)
                           && sendText(connectSocket, "through a port")
                           && receiveText(bindSocket, text);
    const bool exchangedChecked = printAnswer("message went through the tcp port",
                                              exchanged && text == "through a port");
    return portChecked && inUseChecked && nameChecked && exchangedChecked;
}

bool checkTcpConnectBeforeBind(zmq::context_t &context)
{
    using namespace netcom;

    // let the system pick a free port and unbind it again, so nobody listens on it
    zmq::socket_t pushSocket(context, zmq::socket_type::push);
    applyOptions(pushSocket, Settings::REQUEST_TIMEOUT_MSEC);
    zmq::socket_t pullSocket(context, zmq::socket_type::pull);
    applyOptions(pullSocket, Settings::REQUEST_TIMEOUT_MSEC);
    const std::string wildcardEndpoint = Endpoint::getTcpWildcardEndpoint(
        Settings::LOOPBACK_ADDRESS);
    if (!bindEndpoint(pullSocket, wildcardEndpoint)) {
        return false;
    }
    const std::string endpoint = pullSocket.get(zmq::sockopt::last_endpoint);
    if (zmq_unbind(pullSocket.handle(), endpoint.c_str()) == -1) {
        warnZmqError("zmq_unbind " + endpoint);
        return false;
    }

    // connect and send while nobody listens, the message waits in the pipe of the connection
    if (!connectEndpoint(pushSocket, endpoint) || !sendText(pushSocket, "before the bind")) {
        return false;
    }

    // bind the port again, the connection then reaches it and delivers the message
    std::string text;
    const bool bound = bindEndpointAgain(pullSocket, endpoint);
    return printAnswer("connect before bind on tcp delivered",
                       bound && receiveText(pullSocket, text) && text == "before the bind");
}

bool checkIpv6(zmq::context_t &context)
{
    using namespace netcom;

    // a socket needs the ipv6 option before it binds an IPv6 address
    zmq::socket_t bindSocket(context, zmq::socket_type::pair);
    zmq::socket_t connectSocket(context, zmq::socket_type::pair);
    applyOptions(bindSocket, Settings::REQUEST_TIMEOUT_MSEC);
    applyOptions(connectSocket, Settings::REQUEST_TIMEOUT_MSEC);
    bindSocket.set(zmq::sockopt::ipv6, 1);
    connectSocket.set(zmq::sockopt::ipv6, 1);

    // a host without the IPv6 loopback address refuses the bind, which is no failure of the example
    static constexpr std::string_view loopbackAddress = "::1";
    const std::string wildcardEndpoint = Endpoint::getTcpWildcardEndpoint(loopbackAddress);
    if (zmq_bind(bindSocket.handle(), wildcardEndpoint.c_str()) == -1) {
        Utils::printLine(std::string("IPv6 loopback is not available on this host (")
                         + zmq_strerror(zmq_errno()) + "), skipped");
        return true;
    }

    // connect and send through the IPv6 endpoint
    const std::string endpoint = bindSocket.get(zmq::sockopt::last_endpoint);
    std::string text;
    const bool exchanged = connectEndpoint(connectSocket, endpoint)
                           && sendText(connectSocket, "through IPv6")
                           && receiveText(bindSocket, text);
    return printAnswer("message went through the IPv6 loopback address",
                       exchanged && text == "through IPv6");
}
