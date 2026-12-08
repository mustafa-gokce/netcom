#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"

/*
 * Free function that libzmq calls once when the last reference to a zero-copy message is closed.
 * The hint is the counter of the calls.
 */
void countFreedBuffer(void *data, void *hint);

/*
 * Print the size and the text of a message under a label.
 */
void printMessage(const std::string &label, const zmq::message_t &message);

/*
 * Print a yes or no line and get the answer, so the program can check it.
 */
[[nodiscard]] bool printAnswer(const std::string &question, bool answer);

/*
 * Join two pair sockets on an inproc endpoint through the C API, get false when libzmq refuses it.
 * The linger and the receive timeout come from Settings, so no context termination and no receive waits forever.
 */
[[nodiscard]] bool joinPair(zmq::socket_t &bindSocket,
                            zmq::socket_t &connectSocket,
                            std::string_view endpointName);

/*
 * Create messages from a size, from data, from a string and from a range, and show which copy.
 */
[[nodiscard]] bool checkConstructors();

/*
 * Move a message, copy it by reference counting and see that a small message is copied for real.
 */
[[nodiscard]] bool checkMoveAndCopy();

/*
 * Show the send and receive results, the empty result of EAGAIN and a truncated receive.
 */
[[nodiscard]] bool checkResults(zmq::context_t &context);

/*
 * Send a buffer without a copy through a free function and a constant one through zmq_send_const.
 */
[[nodiscard]] bool checkZeroCopy();

/*
 * Receive a message of a netcom Socket within the request timeout, get the status of the last try.
 */
[[nodiscard]] netcom::Definitions::SocketStatusType receiveWithin(
    netcom::Socket::Socket &socket, std::vector<zmq::message_t> &frames);

/*
 * Get the text of the first frame of a message of a netcom Socket.
 */
[[nodiscard]] std::string getFirstFrameText(const std::vector<zmq::message_t> &frames);

/*
 * Print the status of a call of a netcom Socket and get whether it is the expected one.
 */
[[nodiscard]] bool printStatus(const std::string &call,
                               netcom::Definitions::SocketStatusType socketStatusType,
                               netcom::Definitions::SocketStatusType expectedStatusType);

/*
 * Let a request and a reply socket of netcom talk and make each status of the boundary appear.
 */
[[nodiscard]] bool checkSocketBoundary();

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_04_messages_buffers", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // run the checks, the cppzmq context is declared before the sockets that the checks create
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    const bool constructorsChecked = checkConstructors();
    const bool moveAndCopyChecked = checkMoveAndCopy();
    const bool resultsChecked = checkResults(context);
    const bool zeroCopyChecked = checkZeroCopy();
    const bool socketBoundaryChecked = checkSocketBoundary();

    // expose whether every check ended as expected
    const bool succeeded = constructorsChecked && moveAndCopyChecked && resultsChecked
                           && zeroCopyChecked && socketBoundaryChecked;
    return succeeded ? 0 : 1;
}

void countFreedBuffer([[maybe_unused]] void *data, void *hint)
{
    // count the call, libzmq may call it from the thread that closes the last reference
    std::atomic<size_t> *freedCount = static_cast<std::atomic<size_t> *>(hint);
    ++(*freedCount);
}

void printMessage(const std::string &label, const zmq::message_t &message)
{
    // print the size and the bytes as text
    netcom::Utils::printLine(label + ": " + std::to_string(message.size()) + " bytes \""
                             + message.to_string() + "\"");
}

bool printAnswer(const std::string &question, const bool answer)
{
    // print the answer
    netcom::Utils::printLine(question + ": " + (answer ? "yes" : "no"));

    // expose the answer
    return answer;
}

bool joinPair(zmq::socket_t &bindSocket,
              zmq::socket_t &connectSocket,
              const std::string_view endpointName)
{
    using namespace netcom;

    // set the linger of both sockets and the receive timeout of the receiving one
    const int lingerTimeout = static_cast<int>(Settings::SOCKET_LINGER_TIMEOUT_MSEC.count());
    const int receiveTimeout = static_cast<int>(Settings::REQUEST_TIMEOUT_MSEC.count());
    bindSocket.set(zmq::sockopt::linger, lingerTimeout);
    connectSocket.set(zmq::sockopt::linger, lingerTimeout);
    bindSocket.set(zmq::sockopt::rcvtimeo, receiveTimeout);

    // endpoint must be bound
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (zmq_bind(bindSocket.handle(), endpoint.c_str()) == -1) {
        Utils::logWarning("zmq_bind " + endpoint + " failed with " + zmq_strerror(zmq_errno()));
        return false;
    }

    // endpoint must be connected
    if (zmq_connect(connectSocket.handle(), endpoint.c_str()) == -1) {
        Utils::logWarning("zmq_connect " + endpoint + " failed with " + zmq_strerror(zmq_errno()));
        return false;
    }

    // pair joined successfully
    return true;
}

bool checkConstructors()
{
    using namespace netcom;

    // a message without arguments is empty
    const zmq::message_t emptyMessage;
    printMessage("empty message", emptyMessage);

    // a message of a size holds that many bytes that the caller fills, here with the same letter
    static constexpr size_t sizedMessageSize = 5;
    zmq::message_t sizedMessage(sizedMessageSize);
    std::fill_n(static_cast<char *>(sizedMessage.data()), sizedMessage.size(), 'a');
    printMessage("message of a size", sizedMessage);

    // a message of a string copies the bytes, so the string may change afterwards
    std::string source = "original";
    const zmq::message_t textMessage(source);
    source = "changed!";
    printMessage("message of a string", textMessage);

    // a message of data and a size and a message of a range copy the bytes too
    const std::string bytesText = "bytes";
    const zmq::message_t dataMessage(bytesText.data(), bytesText.size());
    printMessage("message of data and size", dataMessage);
    const std::vector<uint8_t> rangeBytes(bytesText.cbegin(), bytesText.cend());
    const zmq::message_t rangeMessage(rangeBytes.cbegin(), rangeBytes.cend());
    printMessage("message of a range", rangeMessage);

    // every expectation must hold
    const bool emptyChecked = printAnswer("empty message is empty", emptyMessage.empty());
    const bool sizedChecked = printAnswer("message of a size has its size",
                                          sizedMessage.size() == sizedMessageSize);
    const bool copyChecked = printAnswer("message of a string kept the old text",
                                         textMessage.to_string() == "original");
    const bool dataChecked = printAnswer("data and range messages are equal",
                                         dataMessage.to_string() == rangeMessage.to_string());
    return emptyChecked && sizedChecked && copyChecked && dataChecked;
}

bool checkMoveAndCopy()
{
    using namespace netcom;

    // a move hands the content over and leaves the source empty
    zmq::message_t original(std::string("moved text"));
    zmq::message_t moved;
    moved.move(original);
    printMessage("moved message", moved);
    printMessage("message after the move", original);
    const bool moveChecked = printAnswer("source is empty after the move",
                                         original.empty() && moved.to_string() == "moved text");

    // a large message is shared by reference counting, so a copy needs no new bytes
    static constexpr size_t largeMessageSize = 100;
    zmq::message_t largeMessage(largeMessageSize);
    zmq::message_t largeCopy;
    largeCopy.copy(largeMessage);
    const bool sharedChecked = printAnswer("copy of a large message shares its bytes",
                                           largeCopy.data() == largeMessage.data());

    // a small message is stored inside the message and copied for real
    static constexpr size_t smallMessageSize = 5;
    zmq::message_t smallMessage(smallMessageSize);
    zmq::message_t smallCopy;
    smallCopy.copy(smallMessage);
    const bool storedChecked = printAnswer("copy of a small message has its own bytes",
                                           smallCopy.data() != smallMessage.data()
                                               && smallCopy.size() == smallMessage.size());
    return moveChecked && sharedChecked && storedChecked;
}

bool checkResults(zmq::context_t &context)
{
    using namespace netcom;

    // join two pair sockets on inproc
    zmq::socket_t bindSocket(context, zmq::socket_type::pair);
    zmq::socket_t connectSocket(context, zmq::socket_type::pair);
    static constexpr std::string_view endpointName = "messages-results";
    if (!joinPair(bindSocket, connectSocket, endpointName)) {
        return false;
    }

    // a receive that finds no message is an empty result, only a real error throws
    zmq::message_t idleMessage;
    const zmq::recv_result_t idleResult = bindSocket.recv(idleMessage, zmq::recv_flags::dontwait);
    const bool idleChecked = printAnswer("receive without a message is an empty result",
                                         !idleResult.has_value());

    // a send result holds the number of bytes that were queued
    const std::string text = "0123456789";
    const zmq::send_result_t sendResult = connectSocket.send(zmq::buffer(text),
                                                             zmq::send_flags::none);
    const bool sendChecked = printAnswer("send result holds the size of the message",
                                         sendResult.has_value()
                                             && sendResult.value() == text.size());

    // a receive into a message holds the size of the message
    zmq::message_t receivedMessage;
    const zmq::recv_result_t receiveResult = bindSocket.recv(receivedMessage, zmq::recv_flags::none);
    printMessage("received message", receivedMessage);
    const bool receiveChecked = printAnswer("receive result holds the size of the message",
                                            receiveResult.has_value()
                                                && receiveResult.value() == text.size());

    // a receive into a smaller buffer cuts the message and the cut bytes are lost
    const zmq::send_result_t secondSendResult = connectSocket.send(zmq::buffer(text),
                                                                   zmq::send_flags::none);
    static constexpr size_t smallBufferSize = 4;
    std::vector<char> smallBuffer(smallBufferSize);
    const zmq::recv_buffer_result_t bufferResult = bindSocket.recv(zmq::buffer(smallBuffer));
    const bool truncationChecked = secondSendResult.has_value() && bufferResult.has_value()
                                   && bufferResult->truncated();
    if (bufferResult.has_value()) {
        Utils::printLine("receive into a buffer of " + std::to_string(bufferResult->size)
                         + " bytes cut a message of "
                         + std::to_string(bufferResult->untruncated_size) + " bytes");
    }
    const bool truncatedChecked = printAnswer("receive into a small buffer reports the truncation",
                                              truncationChecked);
    return idleChecked && sendChecked && receiveChecked && truncatedChecked;
}

bool checkZeroCopy()
{
    using namespace netcom;

    // the buffer and the counter outlive the context, its termination frees every last message
    std::atomic<size_t> freedCount(0);
    std::string payload = "this buffer is sent without a copy";
    zmq::context_t context(Settings::IO_THREAD_COUNT);

    // join two pair sockets on inproc
    zmq::socket_t bindSocket(context, zmq::socket_type::pair);
    zmq::socket_t connectSocket(context, zmq::socket_type::pair);
    static constexpr std::string_view endpointName = "messages-zero-copy";
    if (!joinPair(bindSocket, connectSocket, endpointName)) {
        return false;
    }

    // hand the buffer to libzmq, which calls the free function when it is done with it
    zmq::message_t sentMessage(payload.data(), payload.size(), countFreedBuffer, &freedCount);
    const zmq::send_result_t sendResult = connectSocket.send(sentMessage, zmq::send_flags::none);
    const bool sentChecked = printAnswer("send of the zero-copy message queued it",
                                         sendResult.has_value() && sentMessage.empty());
    const bool notFreedChecked = printAnswer("free function was not called by the send",
                                             freedCount.load() == 0);

    // inproc passes the very same bytes to the receiver
    zmq::message_t receivedMessage;
    const zmq::recv_result_t receiveResult = bindSocket.recv(receivedMessage, zmq::recv_flags::none);
    printMessage("received message", receivedMessage);
    const bool sameChecked = printAnswer("receiver sees the buffer of the sender",
                                         receiveResult.has_value()
                                             && receivedMessage.data() == payload.data());

    // the buffer belongs to libzmq until the last message that refers to it is closed
    receivedMessage.rebuild();
    const bool freedChecked = printAnswer("free function was called once after the close",
                                          freedCount.load() == 1);

    // a constant buffer needs no free function, libzmq never frees it
    static constexpr std::string_view constantText = "constant text";
    const int constantSize = zmq_send_const(connectSocket.handle(),
                                            constantText.data(),
                                            constantText.size(),
                                            0);
    const zmq::recv_result_t constantResult = bindSocket.recv(receivedMessage,
                                                              zmq::recv_flags::none);
    printMessage("received constant", receivedMessage);
    const bool constantChecked = printAnswer("receiver sees the constant buffer",
                                             constantSize != -1 && constantResult.has_value()
                                                 && receivedMessage.data() == constantText.data());
    return sentChecked && notFreedChecked && sameChecked && freedChecked && constantChecked;
}

netcom::Definitions::SocketStatusType receiveWithin(netcom::Socket::Socket &socket,
                                                    std::vector<zmq::message_t> &frames)
{
    using namespace netcom;

    // try without blocking until the message arrives or the request timeout is over
    static constexpr std::chrono::milliseconds tryPeriod = std::chrono::milliseconds(1);
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                           + Settings::REQUEST_TIMEOUT_MSEC;
    Definitions::SocketStatusType socketStatusType = socket.receive(frames, true);
    while (socketStatusType == Definitions::SocketStatusType::WOULD_BLOCK
           && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(tryPeriod);
        socketStatusType = socket.receive(frames, true);
    }

    // expose the status of the last try
    return socketStatusType;
}

std::string getFirstFrameText(const std::vector<zmq::message_t> &frames)
{
    // expose the first frame as text
    return frames.empty() ? std::string() : frames.front().to_string();
}

bool printStatus(const std::string &call,
                 const netcom::Definitions::SocketStatusType socketStatusType,
                 const netcom::Definitions::SocketStatusType expectedStatusType)
{
    // print the status
    netcom::Utils::printLine(
        call + ": " + std::string(netcom::Definitions::fromSocketStatusType(socketStatusType)));

    // expose whether the status is the expected one
    return socketStatusType == expectedStatusType;
}

bool checkSocketBoundary()
{
    using namespace netcom;

    // create the context first and the sockets after it, so the sockets are destroyed first
    Context::Context context;
    Socket::Socket replySocket(context, Definitions::SocketType::REP, "reply");
    Socket::Socket requestSocket(context, Definitions::SocketType::REQ, "request");
    static constexpr std::string_view endpointName = "messages-boundary";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    const bool prepared = replySocket.open() == Definitions::SocketStatusType::OPENED
                          && requestSocket.open() == Definitions::SocketStatusType::OPENED
                          && replySocket.bind(endpoint) == Definitions::SocketStatusType::BOUND
                          && requestSocket.connect(endpoint)
                                 == Definitions::SocketStatusType::CONNECTED;
    if (!prepared) {
        Utils::logWarning("The sockets can not be opened and joined");
        return false;
    }
    Utils::printLine("sockets opened, bound and connected");

    // a receive on a socket without a message does not block when it is told so
    std::vector<zmq::message_t> replyFrames;
    const bool wouldBlockChecked = printStatus("receive on an idle reply socket",
                                               replySocket.receive(replyFrames, true),
                                               Definitions::SocketStatusType::WOULD_BLOCK);

    // a request is sent and its frames are empty afterwards
    std::vector<zmq::message_t> requestFrames;
    requestFrames.emplace_back(std::string("status?"));
    const bool sentChecked = printStatus("first send of the request socket",
                                         requestSocket.send(requestFrames, false),
                                         Definitions::SocketStatusType::SENT);

    // a second request before the reply breaks the lock step, the status is WRONG_STATE
    std::vector<zmq::message_t> secondFrames;
    secondFrames.emplace_back(std::string("again?"));
    const bool wrongStateChecked = printStatus("second send of the request socket",
                                               requestSocket.send(secondFrames, false),
                                               Definitions::SocketStatusType::WRONG_STATE);

    // the reply socket receives the request and answers it
    const bool receivedChecked = printStatus("receive of the reply socket",
                                             receiveWithin(replySocket, replyFrames),
                                             Definitions::SocketStatusType::RECEIVED);
    Utils::printLine("reply socket received \"" + getFirstFrameText(replyFrames) + "\"");
    std::vector<zmq::message_t> answerFrames;
    answerFrames.emplace_back(std::string("ok"));
    const bool answeredChecked = printStatus("send of the reply socket",
                                             replySocket.send(answerFrames, false),
                                             Definitions::SocketStatusType::SENT);
    std::vector<zmq::message_t> receivedFrames;
    const bool answerReceivedChecked = printStatus("receive of the request socket",
                                                   receiveWithin(requestSocket, receivedFrames),
                                                   Definitions::SocketStatusType::RECEIVED);
    Utils::printLine("request socket received \"" + getFirstFrameText(receivedFrames) + "\"");

    // a call from another thread is refused, a socket belongs to the thread that opened it
    Definitions::SocketStatusType otherThreadStatusType = Definitions::SocketStatusType::UNKNOWN;
    const auto receiveInOtherThread = [&requestSocket, &otherThreadStatusType]() {
        // try a receive in a thread that did not open the socket
        std::vector<zmq::message_t> otherFrames;
        otherThreadStatusType = requestSocket.receive(otherFrames, true);
    };
    std::thread otherThread(receiveInOtherThread);
    otherThread.join();
    const bool wrongThreadChecked = printStatus("receive in another thread",
                                                otherThreadStatusType,
                                                Definitions::SocketStatusType::WRONG_THREAD);

    // a shut down context ends every call with TERMINATED
    context.shutdown();
    const bool terminatedChecked = printStatus("receive after the shutdown",
                                               replySocket.receive(replyFrames, true),
                                               Definitions::SocketStatusType::TERMINATED);

    // the counters of a socket count the messages that went through it
    const bool counterChecked
        = printAnswer("request socket counted one sent and one received message",
                      requestSocket.getOutgoingMessageCounter() == 1
                          && requestSocket.getIncomingMessageCounter() == 1);
    return wouldBlockChecked && sentChecked && wrongStateChecked && receivedChecked
           && answeredChecked && answerReceivedChecked && wrongThreadChecked && terminatedChecked
           && counterChecked;
}
