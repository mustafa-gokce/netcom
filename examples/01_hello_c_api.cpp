#include <chrono>
#include <cstddef>
#include <string>
#include <vector>

#include <zmq.h>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"

/*
 * Warn the user that a call of the libzmq C API returned -1, with the text of zmq_errno.
 */
void warnZmqError(const std::string &callName);

/*
 * Set an integer option of a socket, get false and warn the user when libzmq refuses it.
 */
[[nodiscard]] bool setIntegerOption(void *socket,
                                    int option,
                                    int value,
                                    const std::string &optionName);

/*
 * Get the endpoint that a socket was last bound to, get an empty text when libzmq refuses.
 */
[[nodiscard]] std::string getLastEndpoint(void *socket);

/*
 * Send a text as one message, get false when libzmq fails or does not take every byte.
 */
[[nodiscard]] bool sendText(void *socket, const std::string &text);

/*
 * Receive one message as a text, get false when libzmq fails or the message does not fit.
 */
[[nodiscard]] bool receiveText(void *socket, std::string &text);

/*
 * Let the request socket ask and the reply socket answer for three rounds.
 */
[[nodiscard]] bool runRounds(void *requestSocket, void *replySocket);

/*
 * Create the two sockets in the context, run the rounds and close the sockets again.
 */
[[nodiscard]] bool runHello(void *context);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_01_hello_c_api", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // create the context, which owns every socket of this process
    void *context = zmq_ctx_new();
    if (context == nullptr) {
        warnZmqError("zmq_ctx_new");
        return 1;
    }
    Utils::printLine("context created");

    // run the round trips
    const bool succeeded = runHello(context);

    // terminate the context, which waits until every socket is closed
    if (zmq_ctx_term(context) == -1) {
        warnZmqError("zmq_ctx_term");
        return 1;
    }
    Utils::printLine("context terminated");

    // expose whether the round trips ended as expected
    return succeeded ? 0 : 1;
}

void warnZmqError(const std::string &callName)
{
    // warn the user
    const std::string warningMessage = callName + " failed with " + std::to_string(zmq_errno())
                                       + " (" + zmq_strerror(zmq_errno()) + ")";
    netcom::Utils::logWarning(warningMessage);
}

bool setIntegerOption(void *socket, const int option, const int value, const std::string &optionName)
{
    // option must be accepted
    if (zmq_setsockopt(socket, option, &value, sizeof(value)) == -1) {
        warnZmqError("zmq_setsockopt " + optionName);
        return false;
    }

    // option set successfully
    return true;
}

std::string getLastEndpoint(void *socket)
{
    // ask libzmq for the endpoint, which ends with a zero byte
    static constexpr size_t endpointBufferSize = 256;
    std::vector<char> buffer(endpointBufferSize);
    size_t size = buffer.size();
    if (zmq_getsockopt(socket, ZMQ_LAST_ENDPOINT, buffer.data(), &size) == -1) {
        warnZmqError("zmq_getsockopt ZMQ_LAST_ENDPOINT");
        return {};
    }

    // expose the endpoint without the zero byte
    return std::string(buffer.data());
}

bool sendText(void *socket, const std::string &text)
{
    // message must be sent
    const int sentSize = zmq_send(socket, text.data(), text.size(), 0);
    if (sentSize == -1) {
        warnZmqError("zmq_send");
        return false;
    }

    // every byte must be taken
    if (static_cast<size_t>(sentSize) != text.size()) {
        netcom::Utils::logWarning("zmq_send took fewer bytes than the message has");
        return false;
    }

    // text sent successfully
    return true;
}

bool receiveText(void *socket, std::string &text)
{
    // message must arrive before the receive timeout of the socket
    static constexpr size_t receiveBufferSize = 64;
    std::vector<char> buffer(receiveBufferSize);
    const int receivedSize = zmq_recv(socket, buffer.data(), buffer.size(), 0);
    if (receivedSize == -1) {
        warnZmqError("zmq_recv");
        return false;
    }

    // message must fit, zmq_recv returns its full size even when it cut the message
    if (static_cast<size_t>(receivedSize) > buffer.size()) {
        netcom::Utils::logWarning("zmq_recv cut the message, the buffer is too small");
        return false;
    }

    // set the text
    text.assign(buffer.data(), static_cast<size_t>(receivedSize));

    // text received successfully
    return true;
}

bool runRounds(void *requestSocket, void *replySocket)
{
    using namespace netcom;

    // reply socket binds to a port that the system picks, request socket connects to it
    const std::string wildcardEndpoint = Endpoint::getTcpWildcardEndpoint(
        Settings::LOOPBACK_ADDRESS);
    if (zmq_bind(replySocket, wildcardEndpoint.c_str()) == -1) {
        warnZmqError("zmq_bind");
        return false;
    }
    const std::string endpoint = getLastEndpoint(replySocket);
    if (endpoint.empty()) {
        return false;
    }
    if (zmq_connect(requestSocket, endpoint.c_str()) == -1) {
        warnZmqError("zmq_connect");
        return false;
    }
    Utils::printLine("reply socket bound, request socket connected");

    // keep three rounds in lock step, the request socket allows no second send before the reply
    static constexpr size_t roundCount = 3;
    for (size_t round = 1; round <= roundCount; ++round) {
        // request socket asks
        const std::string roundText = "round " + std::to_string(round) + ": ";
        if (!sendText(requestSocket, "Hello")) {
            return false;
        }
        Utils::printLine(roundText + "REQ sent Hello");

        // reply socket receives the question
        std::string question;
        if (!receiveText(replySocket, question) || question != "Hello") {
            Utils::logWarning("The reply socket did not receive Hello");
            return false;
        }
        Utils::printLine(roundText + "REP received " + question);

        // reply socket answers
        if (!sendText(replySocket, "World")) {
            return false;
        }
        Utils::printLine(roundText + "REP sent World");

        // request socket receives the answer
        std::string answer;
        if (!receiveText(requestSocket, answer) || answer != "World") {
            Utils::logWarning("The request socket did not receive World");
            return false;
        }
        Utils::printLine(roundText + "REQ received " + answer);
    }

    // rounds ended successfully
    return true;
}

bool runHello(void *context)
{
    using namespace netcom;

    // create the sockets, a failure closes the socket that exists
    void *requestSocket = zmq_socket(context, ZMQ_REQ);
    if (requestSocket == nullptr) {
        warnZmqError("zmq_socket ZMQ_REQ");
        return false;
    }
    void *replySocket = zmq_socket(context, ZMQ_REP);
    if (replySocket == nullptr) {
        warnZmqError("zmq_socket ZMQ_REP");

        // close the request socket that exists
        [[maybe_unused]] const int requestCloseResult = zmq_close(requestSocket);
        return false;
    }
    Utils::printLine("REQ and REP sockets created");

    // set the linger and the receive timeout, so no call waits forever
    const int lingerTimeout = static_cast<int>(Settings::SOCKET_LINGER_TIMEOUT_MSEC.count());
    const int receiveTimeout = static_cast<int>(Settings::REQUEST_TIMEOUT_MSEC.count());
    const bool optionsSet
        = setIntegerOption(requestSocket, ZMQ_LINGER, lingerTimeout, "ZMQ_LINGER")
          && setIntegerOption(replySocket, ZMQ_LINGER, lingerTimeout, "ZMQ_LINGER")
          && setIntegerOption(requestSocket, ZMQ_RCVTIMEO, receiveTimeout, "ZMQ_RCVTIMEO")
          && setIntegerOption(replySocket, ZMQ_RCVTIMEO, receiveTimeout, "ZMQ_RCVTIMEO");

    // run the rounds when the options are set
    const bool roundsSucceeded = optionsSet && runRounds(requestSocket, replySocket);

    // close both sockets before the context is terminated
    const int requestCloseResult = zmq_close(requestSocket);
    const int replyCloseResult = zmq_close(replySocket);
    if (requestCloseResult == -1 || replyCloseResult == -1) {
        warnZmqError("zmq_close");
        return false;
    }
    Utils::printLine("sockets closed");

    // expose whether the rounds ended as expected
    return roundsSucceeded;
}
