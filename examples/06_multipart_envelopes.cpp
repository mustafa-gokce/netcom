#include <cerrno>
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
 * Print a yes or no line and get the answer, so the program can check it.
 */
[[nodiscard]] bool printAnswer(const std::string &question, bool answer);

/*
 * Get the bytes of a frame as hex text.
 */
[[nodiscard]] std::string getFrameHex(const zmq::message_t &frame);

/*
 * Print every frame of a message with its number, its size and its bytes in hex.
 */
void printFrames(const std::string &label, const std::vector<zmq::message_t> &frames);

/*
 * Receive every frame of one message with the rcvmore loop, get false when a receive finds nothing.
 */
[[nodiscard]] bool receiveFrames(zmq::socket_t &socket, std::vector<zmq::message_t> &frames);

/*
 * Send frames with sndmore and receive them with the rcvmore loop, a message arrives whole or not.
 */
[[nodiscard]] bool checkMultipart(zmq::context_t &context);

/*
 * Send and receive messages with send_multipart, recv_multipart and multipart_t.
 */
[[nodiscard]] bool checkHelpers(zmq::context_t &context);

/*
 * Send a request to a router and answer it, show the routing id frame and the empty delimiter.
 */
[[nodiscard]] bool checkRequestEnvelope(zmq::context_t &context);

/*
 * Send from a dealer with a chosen routing id and no delimiter, and show the rules of routing ids.
 */
[[nodiscard]] bool checkRoutingId(zmq::context_t &context);

/*
 * Send more frames than the netcom build allows through the Socket boundary, get TOO_MANY_FRAMES.
 */
[[nodiscard]] bool checkFrameLimit();

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_06_multipart_envelopes", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // run the checks, the context is declared before the sockets that the checks create
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    const bool multipartChecked = checkMultipart(context);
    const bool helpersChecked = checkHelpers(context);
    const bool envelopeChecked = checkRequestEnvelope(context);
    const bool routingIdChecked = checkRoutingId(context);
    const bool frameLimitChecked = checkFrameLimit();

    // expose whether every check ended as expected
    const bool succeeded = multipartChecked && helpersChecked && envelopeChecked && routingIdChecked
                           && frameLimitChecked;
    return succeeded ? 0 : 1;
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

bool printAnswer(const std::string &question, const bool answer)
{
    // print the answer
    netcom::Utils::printLine(question + ": " + (answer ? "yes" : "no"));

    // expose the answer
    return answer;
}

std::string getFrameHex(const zmq::message_t &frame)
{
    // an empty frame has no bytes to show
    if (frame.empty()) {
        return "(empty)";
    }

    // expose the bytes as hex
    return netcom::Utils::getHexText(static_cast<const uint8_t *>(frame.data()), frame.size());
}

void printFrames(const std::string &label, const std::vector<zmq::message_t> &frames)
{
    // print the label with the frame count
    netcom::Utils::printLine(label + ", frame count " + std::to_string(frames.size()));

    // print every frame with its number
    for (size_t index = 0; index < frames.size(); ++index) {
        netcom::Utils::printLine("  frame " + std::to_string(index) + ", "
                                 + std::to_string(frames.at(index).size())
                                 + " bytes: " + getFrameHex(frames.at(index)));
    }
}

bool receiveFrames(zmq::socket_t &socket, std::vector<zmq::message_t> &frames)
{
    // receive frames until the last one of the message
    frames.clear();
    bool more = true;
    while (more) {
        // frame must arrive before the receive timeout of the socket
        frames.emplace_back();
        const zmq::recv_result_t receivedSize = socket.recv(frames.back(), zmq::recv_flags::none);
        if (!receivedSize.has_value()) {
            netcom::Utils::logWarning("The receive returned an empty result");
            return false;
        }

        // more flag of the frame says whether another frame of the message follows
        more = frames.back().more();
    }

    // frames received successfully
    return true;
}

bool checkMultipart(zmq::context_t &context)
{
    using namespace netcom;

    // join two pair sockets on inproc
    zmq::socket_t bindSocket(context, zmq::socket_type::pair);
    zmq::socket_t connectSocket(context, zmq::socket_type::pair);
    applyOptions(bindSocket);
    applyOptions(connectSocket);
    static constexpr std::string_view endpointName = "multipart-frames";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (!bindEndpoint(bindSocket, endpoint) || !connectEndpoint(connectSocket, endpoint)) {
        return false;
    }

    // the first frame is sent with sndmore, the message is not complete yet
    const zmq::send_result_t firstResult = connectSocket.send(zmq::buffer(std::string("header")),
                                                              zmq::send_flags::sndmore);
    zmq::message_t earlyFrame;
    const zmq::recv_result_t earlyResult = bindSocket.recv(earlyFrame, zmq::recv_flags::dontwait);
    const bool atomicChecked = printAnswer("receiver sees nothing before the last frame",
                                           firstResult.has_value() && !earlyResult.has_value());

    // the last frame is sent without sndmore, now the three frames arrive together
    const zmq::send_result_t secondResult = connectSocket.send(zmq::buffer(std::string("body")),
                                                               zmq::send_flags::sndmore);
    const zmq::send_result_t thirdResult = connectSocket.send(zmq::buffer(std::string("trailer")),
                                                              zmq::send_flags::none);
    std::vector<zmq::message_t> frames;
    const bool received = secondResult.has_value() && thirdResult.has_value()
                          && receiveFrames(bindSocket, frames);
    printFrames("received with the rcvmore loop", frames);
    const bool threeChecked = printAnswer("three frames arrived in order",
                                          received && frames.size() == 3
                                              && frames.at(0).to_string() == "header"
                                              && frames.at(1).to_string() == "body"
                                              && frames.at(2).to_string() == "trailer");

    // a receive that stops early leaves the rest of the message for the next receive
    const zmq::send_result_t againFirstResult = connectSocket.send(zmq::buffer(std::string("one")),
                                                                   zmq::send_flags::sndmore);
    const zmq::send_result_t againSecondResult = connectSocket.send(zmq::buffer(std::string("two")),
                                                                    zmq::send_flags::none);
    zmq::message_t firstFrame;
    zmq::message_t nextFrame;
    const zmq::recv_result_t firstFrameResult = bindSocket.recv(firstFrame, zmq::recv_flags::none);
    const zmq::recv_result_t nextFrameResult = bindSocket.recv(nextFrame, zmq::recv_flags::none);
    const bool leftoverChecked
        = printAnswer("next receive returned the second frame of the same message",
                      againFirstResult.has_value() && againSecondResult.has_value()
                          && firstFrameResult.has_value() && nextFrameResult.has_value()
                          && firstFrame.more() && !nextFrame.more()
                          && nextFrame.to_string() == "two");
    return atomicChecked && threeChecked && leftoverChecked;
}

bool checkHelpers(zmq::context_t &context)
{
    using namespace netcom;

    // join two pair sockets on inproc
    zmq::socket_t bindSocket(context, zmq::socket_type::pair);
    zmq::socket_t connectSocket(context, zmq::socket_type::pair);
    applyOptions(bindSocket);
    applyOptions(connectSocket);
    static constexpr std::string_view endpointName = "multipart-helpers";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (!bindEndpoint(bindSocket, endpoint) || !connectEndpoint(connectSocket, endpoint)) {
        return false;
    }

    // send_multipart sends every message of a range with sndmore, except the last one
    std::vector<zmq::message_t> sentFrames;
    sentFrames.emplace_back(std::string("alpha"));
    sentFrames.emplace_back(std::string("beta"));
    sentFrames.emplace_back(std::string("gamma"));
    const zmq::send_result_t sendResult = zmq::send_multipart(connectSocket, sentFrames);

    // recv_multipart writes every frame of the next message to an output iterator
    std::vector<zmq::message_t> receivedFrames;
    const zmq::recv_result_t receiveResult = zmq::recv_multipart(bindSocket,
                                                                 std::back_inserter(receivedFrames));
    printFrames("received with recv_multipart", receivedFrames);
    const bool helperChecked = printAnswer("send_multipart and recv_multipart moved three frames",
                                           sendResult.has_value() && receiveResult.has_value()
                                               && receiveResult.value() == receivedFrames.size()
                                               && receivedFrames.size() == 3
                                               && receivedFrames.at(2).to_string() == "gamma");

    // multipart_t keeps the frames in a queue, pushstr adds one in front and popstr takes the front
    zmq::multipart_t sentMultipart;
    sentMultipart.addstr("body");
    sentMultipart.pushstr("header");
    const bool multipartSent = sentMultipart.send(connectSocket);
    zmq::multipart_t receivedMultipart;
    const bool multipartReceived = receivedMultipart.recv(bindSocket);
    const std::string firstText = receivedMultipart.popstr();
    const std::string secondText = receivedMultipart.popstr();
    const bool multipartChecked
        = printAnswer("multipart_t sent header and body and popstr read them in order",
                      multipartSent && multipartReceived && firstText == "header"
                          && secondText == "body" && receivedMultipart.empty());
    return helperChecked && multipartChecked;
}

bool checkRequestEnvelope(zmq::context_t &context)
{
    using namespace netcom;

    // join a request socket and a router socket on inproc
    zmq::socket_t routerSocket(context, zmq::socket_type::router);
    zmq::socket_t requestSocket(context, zmq::socket_type::req);
    applyOptions(routerSocket);
    applyOptions(requestSocket);
    static constexpr std::string_view endpointName = "multipart-envelope";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (!bindEndpoint(routerSocket, endpoint) || !connectEndpoint(requestSocket, endpoint)) {
        return false;
    }

    // the request socket sends one frame, its envelope is added by the socket and removed again
    const zmq::send_result_t requestResult = requestSocket.send(zmq::buffer(std::string("ping")),
                                                                zmq::send_flags::none);
    std::vector<zmq::message_t> requestFrames;
    const bool requestReceived = requestResult.has_value()
                                 && receiveFrames(routerSocket, requestFrames);

    // router put the routing id of the connection in front, the request socket added the delimiter
    static constexpr size_t generatedIdSize = 5;
    const bool shapeChecked = requestReceived && requestFrames.size() == 3;
    const bool idChecked
        = printAnswer("frame 0 is a generated routing id of 5 bytes that starts with 00",
                      shapeChecked && requestFrames.at(0).size() == generatedIdSize
                          && static_cast<const uint8_t *>(requestFrames.at(0).data())[0] == 0);
    const bool delimiterChecked = printAnswer("frame 1 is the empty delimiter",
                                              shapeChecked && requestFrames.at(1).empty());
    const bool bodyChecked = printAnswer("frame 2 is the body that the request socket sent",
                                         shapeChecked && requestFrames.at(2).to_string() == "ping");
    Utils::printLine("frames of the request at the router: routing id, delimiter, body");

    // the router answers with the same envelope, so the request socket gets only the body
    std::vector<zmq::message_t> replyFrames;
    replyFrames.emplace_back(requestFrames.at(0).data(), requestFrames.at(0).size());
    replyFrames.emplace_back();
    replyFrames.emplace_back(std::string("pong"));
    const zmq::send_result_t replyResult = zmq::send_multipart(routerSocket, replyFrames);
    std::vector<zmq::message_t> answerFrames;
    const bool answerReceived = replyResult.has_value()
                                && receiveFrames(requestSocket, answerFrames);
    printFrames("frames of the answer at the request socket", answerFrames);
    const bool answerChecked = printAnswer("request socket got the body without an envelope",
                                           answerReceived && answerFrames.size() == 1
                                               && answerFrames.at(0).to_string() == "pong");
    return idChecked && delimiterChecked && bodyChecked && answerChecked;
}

bool checkRoutingId(zmq::context_t &context)
{
    using namespace netcom;

    // join a dealer socket with a chosen routing id and a router socket on inproc
    zmq::socket_t routerSocket(context, zmq::socket_type::router);
    zmq::socket_t dealerSocket(context, zmq::socket_type::dealer);
    applyOptions(routerSocket);
    applyOptions(dealerSocket);
    static constexpr std::string_view chosenId = "client-A";
    dealerSocket.set(zmq::sockopt::routing_id, std::string(chosenId));
    static constexpr std::string_view endpointName = "multipart-routing-id";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (!bindEndpoint(routerSocket, endpoint) || !connectEndpoint(dealerSocket, endpoint)) {
        return false;
    }

    // a dealer adds no delimiter, the router sees the chosen id and the body
    const zmq::send_result_t requestResult = dealerSocket.send(zmq::buffer(std::string("hello")),
                                                               zmq::send_flags::none);
    std::vector<zmq::message_t> requestFrames;
    const bool requestReceived = requestResult.has_value()
                                 && receiveFrames(routerSocket, requestFrames);
    printFrames("frames of the dealer message at the router", requestFrames);
    const bool dealerChecked = printAnswer("router sees the chosen id and the body, no delimiter",
                                           requestReceived && requestFrames.size() == 2
                                               && requestFrames.at(0).to_string() == chosenId
                                               && requestFrames.at(1).to_string() == "hello");

    // a routing id has 1 to 255 bytes, an empty one and a long one are refused with EINVAL
    static constexpr size_t tooLongIdSize = 256;
    const std::string tooLongId(tooLongIdSize, 'x');
    zmq::socket_t refusedSocket(context, zmq::socket_type::dealer);
    applyOptions(refusedSocket);
    const bool emptyRefused = zmq_setsockopt(refusedSocket.handle(), ZMQ_ROUTING_ID, "", 0) == -1
                              && zmq_errno() == EINVAL;
    const bool longRefused = zmq_setsockopt(refusedSocket.handle(),
                                            ZMQ_ROUTING_ID,
                                            tooLongId.data(),
                                            tooLongId.size())
                                 == -1
                             && zmq_errno() == EINVAL;
    const bool ruleChecked
        = printAnswer("routing ids of 0 and of 256 bytes are refused with EINVAL",
                      emptyRefused && longRefused);
    return dealerChecked && ruleChecked;
}

bool checkFrameLimit()
{
    using namespace netcom;

    // open a pair of sockets of the transport library
    Context::Context context;
    Socket::Socket bindSocket(context, Definitions::SocketType::PAIR, "bind");
    Socket::Socket connectSocket(context, Definitions::SocketType::PAIR, "connect");
    static constexpr std::string_view endpointName = "multipart-limit";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    const bool prepared = bindSocket.open() == Definitions::SocketStatusType::OPENED
                          && connectSocket.open() == Definitions::SocketStatusType::OPENED
                          && bindSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND
                          && connectSocket.connect(endpoint)
                                 == Definitions::SocketStatusType::CONNECTED;
    if (!prepared) {
        Utils::logWarning("The sockets can not be opened and joined");
        return false;
    }

    // a message of the maximum frame count is sent, one frame more is refused and nothing is sent
    std::vector<zmq::message_t> allowedFrames(Settings::MaximumFrameCount);
    const Definitions::SocketStatusType allowedStatusType = connectSocket.send(allowedFrames, false);
    std::vector<zmq::message_t> tooManyFrames(Settings::MaximumFrameCount + 1);
    const Definitions::SocketStatusType refusedStatusType = connectSocket.send(tooManyFrames, false);
    Utils::printLine("send of " + std::to_string(Settings::MaximumFrameCount) + " frames: "
                     + std::string(Definitions::fromSocketStatusType(allowedStatusType)));
    Utils::printLine("send of " + std::to_string(Settings::MaximumFrameCount + 1) + " frames: "
                     + std::string(Definitions::fromSocketStatusType(refusedStatusType)));
    return printAnswer("frame limit of this build is enforced by the Socket",
                       allowedStatusType == Definitions::SocketStatusType::SENT
                           && refusedStatusType == Definitions::SocketStatusType::TOO_MANY_FRAMES
                           && tooManyFrames.size() == Settings::MaximumFrameCount + 1);
}
