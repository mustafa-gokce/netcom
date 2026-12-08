#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"

/*
 * Parse the arguments outside the options and get false with the reason on any error.
 */
[[nodiscard]] bool parseArguments(const std::vector<std::string> &arguments,
                                  uint32_t maximumServerCount,
                                  uint32_t &serverCount,
                                  std::string &reason);

/*
 * Set the linger and the receive timeout of a socket, so no context termination and no receive waits forever.
 */
void applyOptions(zmq::socket_t &socket, std::chrono::milliseconds receiveTimeout);

/*
 * Bind a socket to an endpoint through the C API, get false when libzmq refuses it.
 */
[[nodiscard]] bool bindEndpoint(zmq::socket_t &socket, const std::string &endpoint);

/*
 * Connect a socket to an endpoint through the C API, get false when libzmq refuses it.
 */
[[nodiscard]] bool connectEndpoint(zmq::socket_t &socket, const std::string &endpoint);

/*
 * Send a text as one message, get false when libzmq reports an empty result.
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
 * Get whether a send or a receive on the socket fails with EFSM, the error of a broken lock step.
 */
[[nodiscard]] bool failsWithStateError(zmq::socket_t &socket, bool sending);

/*
 * Walk a request socket and a reply socket through the lock step and trigger EFSM on both of them.
 */
[[nodiscard]] bool checkLockStep(zmq::context_t &context);

/*
 * Lose a reply, see the receive timeout, the stuck request socket and the recovery on a new one.
 */
[[nodiscard]] bool checkTimeoutRecovery(zmq::context_t &context);

/*
 * Let the request socket send a second request before the reply, with the correlate option.
 */
[[nodiscard]] bool checkRelaxedCorrelate(zmq::context_t &context);

/*
 * Find the reply socket that received the request and let it answer with its name.
 * The request is in the queue of one server once the send returned, so no receive needs to wait.
 */
[[nodiscard]] bool answerRequest(std::vector<zmq::socket_t> &serverSockets,
                                 const std::string &requestText,
                                 size_t &serverIndex);

/*
 * Connect one request socket to several reply sockets and watch the requests go round in turn.
 */
[[nodiscard]] bool checkRoundRobin(zmq::context_t &context, size_t serverCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_07_req_rep", "");
    commandLine.setArguments("[servers COUNT]", 0, 2);
    commandLine.addNote(
        "servers COUNT connects one REQ socket to 1 to 16 REP sockets, 3 by default.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // settings of the example
    static constexpr uint32_t defaultServerCount = 3;
    static constexpr uint32_t maximumServerCount = 16;

    // the arguments outside the options must be valid
    uint32_t serverCount = defaultServerCount;
    std::string reason;
    if (!parseArguments(commandLine.getArguments(), maximumServerCount, serverCount, reason)) {
        return commandLine.refuse(reason);
    }

    // run the checks, the context is declared before the sockets that the checks create
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    const bool lockStepChecked = checkLockStep(context);
    const bool recoveryChecked = checkTimeoutRecovery(context);
    const bool correlateChecked = checkRelaxedCorrelate(context);
    const bool roundRobinChecked = checkRoundRobin(context, serverCount);

    // expose whether every check ended as expected
    return lockStepChecked && recoveryChecked && correlateChecked && roundRobinChecked ? 0 : 1;
}

bool parseArguments(const std::vector<std::string> &arguments,
                    const uint32_t maximumServerCount,
                    uint32_t &serverCount,
                    std::string &reason)
{
    using namespace netcom;

    // no arguments keep the default
    if (arguments.empty()) {
        return true;
    }

    // the only option is the server count
    if (arguments.size() != 2 || arguments.at(0) != "servers") {
        reason = "expected no argument or servers COUNT";
        return false;
    }

    // server count must be a number in range
    uint32_t parsedCount = 0;
    if (!Utils::parseUint32(arguments.at(1), parsedCount) || parsedCount < 1
        || parsedCount > maximumServerCount) {
        reason = "the server count must be a number from 1 to "
                 + std::to_string(maximumServerCount);
        return false;
    }

    // set the server count
    serverCount = parsedCount;

    // arguments parsed successfully
    return true;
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
        netcom::Utils::logWarning("zmq_bind " + endpoint + " failed with "
                                  + zmq_strerror(zmq_errno()));
        return false;
    }

    // endpoint bound successfully
    return true;
}

bool connectEndpoint(zmq::socket_t &socket, const std::string &endpoint)
{
    // endpoint must be connected
    if (zmq_connect(socket.handle(), endpoint.c_str()) == -1) {
        netcom::Utils::logWarning("zmq_connect " + endpoint + " failed with "
                                  + zmq_strerror(zmq_errno()));
        return false;
    }

    // endpoint connected successfully
    return true;
}

bool sendText(zmq::socket_t &socket, const std::string &text)
{
    // message must be queued, an empty result is EAGAIN and every other failure throws
    const zmq::send_result_t sentSize = socket.send(zmq::buffer(text), zmq::send_flags::none);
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

bool failsWithStateError(zmq::socket_t &socket, const bool sending)
{
    // try the call without waiting, the lock step is checked before anything is queued
    static constexpr size_t bufferSize = 1;
    std::string buffer(bufferSize, 'x');
    const int result = sending
                           ? zmq_send(socket.handle(), buffer.data(), buffer.size(), ZMQ_DONTWAIT)
                           : zmq_recv(socket.handle(), &buffer.front(), buffer.size(), ZMQ_DONTWAIT);

    // expose whether the call failed with EFSM
    return result == -1 && zmq_errno() == EFSM;
}

bool checkLockStep(zmq::context_t &context)
{
    using namespace netcom;

    // join a request socket and a reply socket on inproc
    zmq::socket_t replySocket(context, zmq::socket_type::rep);
    zmq::socket_t requestSocket(context, zmq::socket_type::req);
    applyOptions(replySocket, Settings::REQUEST_TIMEOUT_MSEC);
    applyOptions(requestSocket, Settings::REQUEST_TIMEOUT_MSEC);
    static constexpr std::string_view endpointName = "reqrep-lock-step";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (!bindEndpoint(replySocket, endpoint) || !connectEndpoint(requestSocket, endpoint)) {
        return false;
    }

    // a request socket must send first, a reply socket must receive first
    const bool receiveFirstChecked
        = printAnswer("receive of a request socket before a send gives EFSM",
                      failsWithStateError(requestSocket, false));
    const bool sendFirstChecked = printAnswer("send of a reply socket before a receive gives EFSM",
                                              failsWithStateError(replySocket, true));

    // the request goes out, a second request before the reply breaks the lock step
    const bool requestSent = sendText(requestSocket, "request 1");
    const bool secondSendChecked = printAnswer("second send of a request socket gives EFSM",
                                               requestSent
                                                   && failsWithStateError(requestSocket, true));

    // the reply socket receives the request, a second receive before the reply breaks the lock step
    std::string requestText;
    const bool requestReceived = receiveText(replySocket, requestText);
    const bool secondReceiveChecked = printAnswer("second receive of a reply socket gives EFSM",
                                                  requestReceived
                                                      && failsWithStateError(replySocket, false));

    // the reply goes back and both sockets start the next round
    std::string answerText;
    const bool answered = sendText(replySocket, "reply 1")
                          && receiveText(requestSocket, answerText);
    const bool secondRoundSent = sendText(requestSocket, "request 2");
    std::string secondRequestText;
    const bool roundChecked = printAnswer("after the reply the next round works",
                                          answered && answerText == "reply 1" && secondRoundSent
                                              && receiveText(replySocket, secondRequestText)
                                              && secondRequestText == "request 2");
    return receiveFirstChecked && sendFirstChecked && secondSendChecked && secondReceiveChecked
           && roundChecked;
}

bool checkTimeoutRecovery(zmq::context_t &context)
{
    using namespace netcom;

    // join a request socket with a short receive timeout and a reply socket that will crash
    zmq::socket_t crashingSocket(context, zmq::socket_type::rep);
    zmq::socket_t requestSocket(context, zmq::socket_type::req);
    applyOptions(crashingSocket, Settings::REQUEST_TIMEOUT_MSEC);
    applyOptions(requestSocket, Settings::POLL_PERIOD_MSEC);
    static constexpr std::string_view crashingName = "reqrep-crashing";
    const std::string crashingEndpoint = Endpoint::getInprocEndpoint(crashingName);
    if (!bindEndpoint(crashingSocket, crashingEndpoint)
        || !connectEndpoint(requestSocket, crashingEndpoint)) {
        return false;
    }

    // the server receives the request and crashes, which is a close without a reply
    std::string requestText;
    const bool requested = sendText(requestSocket, "are you there?")
                           && receiveText(crashingSocket, requestText);
    crashingSocket.close();
    Utils::printLine("server received the request and crashed");

    // the request socket waits for its receive timeout and gets an empty result
    std::string lostText;
    const bool timedOut = requested && !receiveText(requestSocket, lostText);
    const bool timeoutChecked = printAnswer("receive ended with an empty result at the timeout",
                                            timedOut && lostText.empty());

    // the request socket still waits for the reply, so it can not send the next request
    const bool stuckChecked = printAnswer("the request socket is stuck, a send gives EFSM",
                                          failsWithStateError(requestSocket, true));

    // close the stuck socket without waiting, create a new one and connect it to a healthy server
    requestSocket.set(zmq::sockopt::linger, 0);
    requestSocket.close();
    zmq::socket_t healthySocket(context, zmq::socket_type::rep);
    zmq::socket_t newRequestSocket(context, zmq::socket_type::req);
    applyOptions(healthySocket, Settings::REQUEST_TIMEOUT_MSEC);
    applyOptions(newRequestSocket, Settings::REQUEST_TIMEOUT_MSEC);
    static constexpr std::string_view healthyName = "reqrep-healthy";
    const std::string healthyEndpoint = Endpoint::getInprocEndpoint(healthyName);
    std::string answerText;
    std::string retriedText;
    const bool recovered = bindEndpoint(healthySocket, healthyEndpoint)
                           && connectEndpoint(newRequestSocket, healthyEndpoint)
                           && sendText(newRequestSocket, "are you there?")
                           && receiveText(healthySocket, retriedText)
                           && sendText(healthySocket, "yes")
                           && receiveText(newRequestSocket, answerText);
    const bool recoveredChecked
        = printAnswer("new request socket got an answer from a healthy server",
                      recovered && answerText == "yes");
    return timeoutChecked && stuckChecked && recoveredChecked;
}

bool checkRelaxedCorrelate(zmq::context_t &context)
{
    using namespace netcom;

    // join a reply socket and a request socket that may send again and tags requests with an id
    zmq::socket_t replySocket(context, zmq::socket_type::rep);
    zmq::socket_t requestSocket(context, zmq::socket_type::req);
    applyOptions(replySocket, Settings::REQUEST_TIMEOUT_MSEC);
    applyOptions(requestSocket, Settings::REQUEST_TIMEOUT_MSEC);
    requestSocket.set(zmq::sockopt::req_relaxed, 1);
    requestSocket.set(zmq::sockopt::req_correlate, 1);
    static constexpr std::string_view endpointName = "reqrep-relaxed";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (!bindEndpoint(replySocket, endpoint) || !connectEndpoint(requestSocket, endpoint)) {
        return false;
    }

    // the second request goes out before the first reply, the relaxed option allows it
    const bool firstSent = sendText(requestSocket, "first");
    std::string firstText;
    const bool firstReceived = firstSent && receiveText(replySocket, firstText);
    const bool secondSent = firstReceived && sendText(requestSocket, "second");
    const bool relaxedChecked = printAnswer("second send before the reply works with req_relaxed",
                                            secondSent);

    // reply to the first request comes late and the correlate option drops it at the request socket
    const bool lateAnswered = secondSent && sendText(replySocket, "answer to first");
    std::string secondText;
    const bool secondReceived = lateAnswered && receiveText(replySocket, secondText);
    const bool secondAnswered = secondReceived && sendText(replySocket, "answer to second");
    std::string answerText;
    const bool answerReceived = secondAnswered && receiveText(requestSocket, answerText);
    const bool correlateChecked
        = printAnswer("request socket kept only the answer to the second request",
                      answerReceived && secondText == "second" && answerText == "answer to second");
    return relaxedChecked && correlateChecked;
}

bool answerRequest(std::vector<zmq::socket_t> &serverSockets,
                   const std::string &requestText,
                   size_t &serverIndex)
{
    // find the server that has the request, the others give an empty result at once
    zmq::message_t request;
    const auto receiveRequest = [&request](zmq::socket_t &serverSocket) {
        // try to receive without waiting
        return serverSocket.recv(request, zmq::recv_flags::dontwait).has_value();
    };
    const std::vector<zmq::socket_t>::iterator &iterator = std::find_if(serverSockets.begin(),
                                                                        serverSockets.end(),
                                                                        receiveRequest);
    if (iterator == serverSockets.end()) {
        netcom::Utils::logWarning("No server received " + requestText);
        return false;
    }

    // request must be the one that was sent
    if (request.to_string() != requestText) {
        netcom::Utils::logWarning("A server received " + request.to_string() + " instead of "
                                  + requestText);
        return false;
    }

    // set the index of the server and answer with its name
    serverIndex = static_cast<size_t>(std::distance(serverSockets.begin(), iterator));
    return sendText(*iterator, "server " + std::to_string(serverIndex));
}

bool checkRoundRobin(zmq::context_t &context, const size_t serverCount)
{
    using namespace netcom;

    // bind one reply socket per server and connect one request socket to all of them in order
    static constexpr std::string_view endpointPrefix = "reqrep-server-";
    std::vector<zmq::socket_t> serverSockets;
    zmq::socket_t requestSocket(context, zmq::socket_type::req);
    applyOptions(requestSocket, Settings::REQUEST_TIMEOUT_MSEC);
    for (size_t index = 0; index < serverCount; ++index) {
        // bind the server of the index and connect the request socket to it
        serverSockets.emplace_back(context, zmq::socket_type::rep);
        applyOptions(serverSockets.back(), Settings::REQUEST_TIMEOUT_MSEC);
        const std::string endpoint = Endpoint::getInprocEndpoint(std::string(endpointPrefix)
                                                                 + std::to_string(index));
        if (!bindEndpoint(serverSockets.back(), endpoint)
            || !connectEndpoint(requestSocket, endpoint)) {
            return false;
        }
    }
    Utils::printLine("one request socket is connected to the reply sockets, reply socket count "
                     + std::to_string(serverCount));

    // send three requests per server, the server that got a request answers it
    static constexpr size_t roundCount = 3;
    std::vector<size_t> answeredCounts(serverCount, 0);
    const size_t requestCount = serverCount * roundCount;
    for (size_t requestIndex = 0; requestIndex < requestCount; ++requestIndex) {
        // request must be sent
        const std::string requestText = "request " + std::to_string(requestIndex + 1);
        if (!sendText(requestSocket, requestText)) {
            return false;
        }

        // a server must answer and the request socket must receive the answer
        size_t serverIndex = 0;
        std::string answerText;
        if (!answerRequest(serverSockets, requestText, serverIndex)
            || !receiveText(requestSocket, answerText)) {
            return false;
        }
        Utils::printLine(requestText + " was answered by " + answerText);
        ++answeredCounts.at(serverIndex);
    }

    // every server must have answered the same number of requests
    const auto answeredEvery = [](const size_t answeredCount) {
        // compare the answers of the server with the rounds
        return answeredCount == roundCount;
    };
    const bool fair = std::all_of(answeredCounts.cbegin(), answeredCounts.cend(), answeredEvery);
    return printAnswer("every server answered " + std::to_string(roundCount) + " requests", fair);
}
