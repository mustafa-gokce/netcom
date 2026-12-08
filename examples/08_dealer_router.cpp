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
#include <zmq_addon.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

/*
 * Parse the arguments outside the options and get false with the reason on any error.
 */
[[nodiscard]] bool parseArguments(const std::vector<std::string> &arguments,
                                  uint32_t maximumClientCount,
                                  uint32_t &clientCount,
                                  std::string &reason);

/*
 * Set the linger and the receive timeout of a socket, so no context termination and no receive waits forever.
 */
void applyOptions(zmq::socket_t &socket);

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
 * Send two requests from every dealer without waiting and answer them in the reverse order.
 * Every dealer matches its answers to its requests by their text.
 */
[[nodiscard]] bool checkRequestsInFlight(zmq::context_t &context, size_t clientCount);

/*
 * Send to a routing id that no peer has, once without and once with the router mandatory option.
 */
[[nodiscard]] bool checkRouterMandatory(zmq::context_t &context);

/*
 * Get the same refusal as a status of the Socket boundary of netcom.
 */
[[nodiscard]] bool checkUnroutableStatus();

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_08_dealer_router", "");
    commandLine.setArguments("[clients COUNT]", 0, 2);
    commandLine.addNote(
        "clients COUNT connects 1 to 16 DEALER sockets to one ROUTER socket, 3 by default.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // settings of the example
    static constexpr uint32_t defaultClientCount = 3;
    static constexpr uint32_t maximumClientCount = 16;

    // the arguments outside the options must be valid
    uint32_t clientCount = defaultClientCount;
    std::string reason;
    if (!parseArguments(commandLine.getArguments(), maximumClientCount, clientCount, reason)) {
        return commandLine.refuse(reason);
    }

    // run the checks, the context is declared before the sockets that the checks create
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    const bool inFlightChecked = checkRequestsInFlight(context, clientCount);
    const bool mandatoryChecked = checkRouterMandatory(context);
    const bool unroutableChecked = checkUnroutableStatus();

    // expose whether every check ended as expected
    return inFlightChecked && mandatoryChecked && unroutableChecked ? 0 : 1;
}

bool parseArguments(const std::vector<std::string> &arguments,
                    const uint32_t maximumClientCount,
                    uint32_t &clientCount,
                    std::string &reason)
{
    using namespace netcom;

    // no arguments keep the default
    if (arguments.empty()) {
        return true;
    }

    // the only option is the client count
    if (arguments.size() != 2 || arguments.at(0) != "clients") {
        reason = "expected no argument or clients COUNT";
        return false;
    }

    // client count must be a number in range
    uint32_t parsedCount = 0;
    if (!Utils::parseUint32(arguments.at(1), parsedCount) || parsedCount < 1
        || parsedCount > maximumClientCount) {
        reason = "the client count must be a number from 1 to "
                 + std::to_string(maximumClientCount);
        return false;
    }

    // set the client count
    clientCount = parsedCount;

    // arguments parsed successfully
    return true;
}

void applyOptions(zmq::socket_t &socket)
{
    // set the linger and the receive timeout of Settings
    socket.set(zmq::sockopt::linger,
               static_cast<int>(netcom::Settings::SOCKET_LINGER_TIMEOUT_MSEC.count()));
    socket.set(zmq::sockopt::rcvtimeo,
               static_cast<int>(netcom::Settings::REQUEST_TIMEOUT_MSEC.count()));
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

bool checkRequestsInFlight(zmq::context_t &context, const size_t clientCount)
{
    using namespace netcom;

    // bind the router and connect one dealer per client, every dealer has its own routing id
    zmq::socket_t routerSocket(context, zmq::socket_type::router);
    applyOptions(routerSocket);
    static constexpr std::string_view endpointName = "dealer-router-flight";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (!bindEndpoint(routerSocket, endpoint)) {
        return false;
    }
    std::vector<zmq::socket_t> dealerSockets;
    for (size_t index = 0; index < clientCount; ++index) {
        // choose the routing id of the dealer before it connects
        dealerSockets.emplace_back(context, zmq::socket_type::dealer);
        applyOptions(dealerSockets.back());
        dealerSockets.back().set(zmq::sockopt::routing_id, "client-" + std::to_string(index));
        if (!connectEndpoint(dealerSockets.back(), endpoint)) {
            return false;
        }
    }
    Utils::printLine("dealer count " + std::to_string(clientCount)
                     + ", all connected to one router");

    // every dealer sends two requests without waiting for an answer, a request socket could not
    static constexpr size_t requestCountPerClient = 2;
    for (size_t index = 0; index < clientCount; ++index) {
        // send the requests of the client, the text names the client and the request
        for (size_t request = 0; request < requestCountPerClient; ++request) {
            if (!sendText(dealerSockets.at(index),
                          "request " + std::to_string(index) + "-" + std::to_string(request))) {
                return false;
            }
        }
    }
    Utils::printLine("requests in flight: " + std::to_string(clientCount * requestCountPerClient)
                     + ", no dealer has waited for an answer");

    // the router receives every request with the routing id of its sender in front
    std::vector<std::vector<zmq::message_t>> requests(clientCount * requestCountPerClient);
    const auto receiveRequest = [&routerSocket](std::vector<zmq::message_t> &request) {
        // request must arrive with two frames, the routing id and the body
        const zmq::recv_result_t receiveResult = zmq::recv_multipart(routerSocket,
                                                                     std::back_inserter(request));
        return receiveResult.has_value() && request.size() == 2;
    };
    if (!std::all_of(requests.begin(), requests.end(), receiveRequest)) {
        Utils::logWarning("The router did not receive a message of two frames");
        return false;
    }

    // the router answers in the reverse order of the arrival, the routing id names the peer
    const auto answerRequest = [&routerSocket](const std::vector<zmq::message_t> &request) {
        // answer with a copy of the routing id and a body that names the request
        std::vector<zmq::message_t> answerFrames;
        answerFrames.emplace_back(request.at(0).data(), request.at(0).size());
        answerFrames.emplace_back("answer to " + request.at(1).to_string());
        return zmq::send_multipart(routerSocket, answerFrames).has_value();
    };
    if (!std::all_of(requests.crbegin(), requests.crend(), answerRequest)) {
        Utils::logWarning("The router can not send an answer");
        return false;
    }

    // every dealer receives its own answers in the reverse order of its requests, no one else's
    bool answered = true;
    for (size_t index = 0; index < clientCount; ++index) {
        // receive both answers of the client and compare them with its requests
        std::string firstAnswer;
        std::string secondAnswer;
        const bool received = receiveText(dealerSockets.at(index), firstAnswer)
                              && receiveText(dealerSockets.at(index), secondAnswer);
        Utils::printLine("client-" + std::to_string(index) + " received \"" + firstAnswer
                         + "\" and \"" + secondAnswer + "\"");
        answered = answered && received
                   && firstAnswer == "answer to request " + std::to_string(index) + "-1"
                   && secondAnswer == "answer to request " + std::to_string(index) + "-0";
    }
    return printAnswer("every dealer got the answers to its own requests, matched by their text",
                       answered);
}

bool checkRouterMandatory(zmq::context_t &context)
{
    using namespace netcom;

    // a router without the mandatory option drops a message for an unknown routing id silently
    zmq::socket_t quietSocket(context, zmq::socket_type::router);
    applyOptions(quietSocket);
    static constexpr std::string_view unknownId = "nobody";
    static constexpr std::string_view bodyText = "hello";
    const int quietIdResult = zmq_send(quietSocket.handle(),
                                       unknownId.data(),
                                       unknownId.size(),
                                       ZMQ_SNDMORE | ZMQ_DONTWAIT);
    const int quietBodyResult = zmq_send(quietSocket.handle(),
                                         bodyText.data(),
                                         bodyText.size(),
                                         ZMQ_DONTWAIT);
    const bool quietChecked
        = printAnswer("router without router_mandatory reports success and drops",
                      quietIdResult != -1 && quietBodyResult != -1);

    // a router with the mandatory option refuses it with EHOSTUNREACH
    zmq::socket_t mandatorySocket(context, zmq::socket_type::router);
    applyOptions(mandatorySocket);
    mandatorySocket.set(zmq::sockopt::router_mandatory, 1);
    const int mandatoryResult = zmq_send(mandatorySocket.handle(),
                                         unknownId.data(),
                                         unknownId.size(),
                                         ZMQ_SNDMORE | ZMQ_DONTWAIT);
    const int mandatoryError = zmq_errno();
    Utils::printLine(std::string("send to \"") + std::string(unknownId) + "\" failed with \""
                     + zmq_strerror(mandatoryError) + "\"");
    const bool mandatoryChecked
        = printAnswer("router with router_mandatory refuses with EHOSTUNREACH",
                      mandatoryResult == -1 && mandatoryError == EHOSTUNREACH);

    // the same router sends to a routing id that is connected
    static constexpr std::string_view endpointName = "dealer-router-mandatory";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    zmq::socket_t dealerSocket(context, zmq::socket_type::dealer);
    applyOptions(dealerSocket);
    static constexpr std::string_view knownId = "known";
    dealerSocket.set(zmq::sockopt::routing_id, std::string(knownId));
    std::string text;
    const bool delivered = bindEndpoint(mandatorySocket, endpoint)
                           && connectEndpoint(dealerSocket, endpoint)
                           && sendText(dealerSocket, "hi");
    std::vector<zmq::message_t> arrival;
    const bool arrived = delivered
                         && zmq::recv_multipart(mandatorySocket, std::back_inserter(arrival))
                                .has_value();
    std::vector<zmq::message_t> answerFrames;
    answerFrames.emplace_back(knownId.data(), knownId.size());
    answerFrames.emplace_back(bodyText.data(), bodyText.size());
    const bool answered = arrived && zmq::send_multipart(mandatorySocket, answerFrames).has_value()
                          && receiveText(dealerSocket, text);
    const bool knownChecked
        = printAnswer("router with router_mandatory sends to a known routing id",
                      answered && text == bodyText);
    return quietChecked && mandatoryChecked && knownChecked;
}

bool checkUnroutableStatus()
{
    using namespace netcom;

    // open a router of the transport library with the mandatory option
    Context::Context context;
    Socket::Socket routerSocket(context, Definitions::SocketType::ROUTER, "router");
    SocketOptions::SocketOptions socketOptions;
    socketOptions.routerMandatory = true;
    if (routerSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED) {
        Utils::logWarning("The router socket can not be opened");
        return false;
    }

    // a message for an unknown routing id is a status, not an exception and not a silent drop
    std::vector<zmq::message_t> frames;
    frames.emplace_back(std::string("nobody"));
    frames.emplace_back(std::string("hello"));
    const Definitions::SocketStatusType socketStatusType = routerSocket.send(frames, true);
    Utils::printLine("send to an unknown routing id: "
                     + std::string(Definitions::fromSocketStatusType(socketStatusType)));
    return printAnswer("Socket reports UNROUTABLE",
                       socketStatusType == Definitions::SocketStatusType::UNROUTABLE);
}
