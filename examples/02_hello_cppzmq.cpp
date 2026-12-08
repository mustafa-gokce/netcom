#include <cerrno>
#include <cstddef>
#include <string>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"

/*
 * Send a text as one message, get false when cppzmq reports an empty result or a short send.
 */
[[nodiscard]] bool sendText(zmq::socket_t &socket, const std::string &text);

/*
 * Receive one message as a text, get false when cppzmq reports an empty result.
 */
[[nodiscard]] bool receiveText(zmq::socket_t &socket, std::string &text);

/*
 * Receive without waiting on an idle socket, which gives an empty result and no exception.
 */
[[nodiscard]] bool checkEmptyReceive(zmq::socket_t &socket);

/*
 * Make a call fail on purpose through the C API and show the error that cppzmq would throw for it.
 */
[[nodiscard]] bool checkFailedCall(zmq::socket_t &socket);

/*
 * Let the request socket ask and the reply socket answer for three rounds.
 */
[[nodiscard]] bool runRounds(zmq::socket_t &requestSocket, zmq::socket_t &replySocket);

/*
 * Create the two sockets in the context and run the rounds, the destructors close the sockets.
 */
[[nodiscard]] bool runHello(zmq::context_t &context);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_02_hello_cppzmq", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // create the context, it lives until main returns, so it is destroyed after the sockets of runHello()
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    Utils::printLine("context created");

    // run the round trips
    const bool succeeded = runHello(context);

    // expose whether the round trips ended as expected, the context terminates when main returns
    return succeeded ? 0 : 1;
}

bool sendText(zmq::socket_t &socket, const std::string &text)
{
    // message must be sent, an empty result is EAGAIN and every other failure throws
    const zmq::send_result_t sentSize = socket.send(zmq::buffer(text), zmq::send_flags::none);
    if (!sentSize.has_value()) {
        netcom::Utils::logWarning("The send returned an empty result");
        return false;
    }

    // every byte must be taken
    if (sentSize.value() != text.size()) {
        netcom::Utils::logWarning("The send took fewer bytes than the message has");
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
        netcom::Utils::logWarning("The receive returned an empty result");
        return false;
    }

    // set the text
    text = message.to_string();

    // text received successfully
    return true;
}

bool checkEmptyReceive(zmq::socket_t &socket)
{
    // receive must find nothing and must not throw
    zmq::message_t message;
    const zmq::recv_result_t receivedSize = socket.recv(message, zmq::recv_flags::dontwait);
    if (receivedSize.has_value()) {
        netcom::Utils::logWarning("The idle socket received a message");
        return false;
    }
    netcom::Utils::printLine("receive without waiting returned an empty result");

    // empty receive checked successfully
    return true;
}

bool checkFailedCall(zmq::socket_t &socket)
{
    using namespace netcom;

    // connect through the C API on the handle of the socket, the text is no endpoint
    if (zmq_connect(socket.handle(), "no-such-transport://nowhere") != -1) {
        Utils::logWarning("The C API accepted an endpoint without a transport");
        return false;
    }

    // build the exception object that connect() would throw, it reads zmq_errno
    const zmq::error_t error;
    Utils::printLine("a failed connect() throws zmq::error_t " + std::to_string(error.num()) + " ("
                     + error.what() + ")");

    // error must be the one for an unknown protocol
    if (error.num() != EPROTONOSUPPORT) {
        Utils::logWarning("The error is not EPROTONOSUPPORT");
        return false;
    }

    // failed call checked successfully
    return true;
}

bool runRounds(zmq::socket_t &requestSocket, zmq::socket_t &replySocket)
{
    using namespace netcom;

    // reply socket binds to a port that the system picks, request socket connects to it
    replySocket.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS));
    const std::string endpoint = replySocket.get(zmq::sockopt::last_endpoint);
    requestSocket.connect(endpoint);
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

bool runHello(zmq::context_t &context)
{
    using namespace netcom;

    // create the sockets, a throw here would end the program
    zmq::socket_t requestSocket(context, zmq::socket_type::req);
    zmq::socket_t replySocket(context, zmq::socket_type::rep);
    Utils::printLine("REQ and REP sockets created");

    // set the linger and the receive timeout, so no call waits forever
    const int lingerTimeout = static_cast<int>(Settings::SOCKET_LINGER_TIMEOUT_MSEC.count());
    const int receiveTimeout = static_cast<int>(Settings::REQUEST_TIMEOUT_MSEC.count());
    requestSocket.set(zmq::sockopt::linger, lingerTimeout);
    replySocket.set(zmq::sockopt::linger, lingerTimeout);
    requestSocket.set(zmq::sockopt::rcvtimeo, receiveTimeout);
    replySocket.set(zmq::sockopt::rcvtimeo, receiveTimeout);

    // run the rounds and the two checks of the error paths
    const bool roundsSucceeded = runRounds(requestSocket, replySocket);
    const bool emptyReceiveChecked = checkEmptyReceive(replySocket);
    const bool failedCallChecked = checkFailedCall(requestSocket);

    // expose whether everything ended as expected, the sockets close when this function returns
    Utils::printLine("closing the sockets");
    return roundsSucceeded && emptyReceiveChecked && failedCallChecked;
}
