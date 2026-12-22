#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <zmq.h>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Utils.h"

/*
 * Print a check as a PASS or a FAIL line and count a failure.
 */
void printCheck(const std::string &text, bool correct, size_t &mismatchCount);

/*
 * Open a socket of the type that closes without waiting.
 */
void *openSocket(void *context, int socketType);

/*
 * Receive one message as a text with zmq_recv, an empty text after the receive timeout.
 */
[[nodiscard]] std::string receiveText(void *socket);

/*
 * Create and end contexts with zmq_init, zmq_term and zmq_ctx_destroy, then with their current names.
 */
void runContextStep(size_t &mismatchCount);

/*
 * Pass one message through zmq_device of the type, the device ends when its context terminates.
 */
void runDeviceStep(int deviceType, size_t &mismatchCount);

/*
 * Send and receive with zmq_sendmsg, zmq_recvmsg, zmq_sendiov and zmq_recviov.
 */
void runMessageStep(size_t &mismatchCount);

/*
 * Read the descriptor of a TCP connection with ZMQ_SRCFD and with the property "__fd" behind it.
 */
void runSourceDescriptorStep(size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockLegacyPlan
{
    // numbers of the legacy calls
    static constexpr int ioThreads = 1;         // I/O threads of zmq_init
    static constexpr int receiveTimeout = 2000; // milliseconds of a receive
};

struct MockIoVector
{
    // the layout of struct iovec: a pointer to the bytes and their count
    void *base = nullptr;
    size_t length = 0;
};

} // namespace

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_55_legacy_api", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // every deprecated call once, each beside its port
    size_t mismatchCount = 0;
    runContextStep(mismatchCount);
    runDeviceStep(ZMQ_QUEUE, mismatchCount);
    runDeviceStep(ZMQ_FORWARDER, mismatchCount);
    runDeviceStep(ZMQ_STREAMER, mismatchCount);
    runMessageStep(mismatchCount);
    runSourceDescriptorStep(mismatchCount);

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

void *openSocket(void *context, const int socketType)
{
    // the socket never waits for unsent messages at close and gives up a receive
    void *socket = zmq_socket(context, socketType);
    const int linger = 0;
    zmq_setsockopt(socket, ZMQ_LINGER, &linger, sizeof(linger));
    zmq_setsockopt(socket,
                   ZMQ_RCVTIMEO,
                   &MockLegacyPlan::receiveTimeout,
                   sizeof(MockLegacyPlan::receiveTimeout));
    return socket;
}

std::string receiveText(void *socket)
{
    // a message of at most the size of the buffer
    std::vector<char> buffer(256);
    const int size = zmq_recv(socket, buffer.data(), buffer.size(), 0);
    if (size < 0) {
        return {};
    }
    return std::string(buffer.data(), static_cast<size_t>(size));
}

void runContextStep(size_t &mismatchCount)
{
    // zmq_init takes the I/O threads, zmq_ctx_new sets them as an option
    void *oldContext = zmq_init(MockLegacyPlan::ioThreads);
    const bool created = oldContext != nullptr
                         && zmq_ctx_get(oldContext, ZMQ_IO_THREADS) == MockLegacyPlan::ioThreads;
    const bool terminated = zmq_term(oldContext) == 0;
    printCheck("zmq_init(1) and zmq_term: port to zmq_ctx_new and zmq_ctx_term",
               created && terminated,
               mismatchCount);

    // zmq_ctx_destroy is the old name of zmq_ctx_term
    void *otherContext = zmq_ctx_new();
    printCheck("zmq_ctx_destroy: port to zmq_ctx_term",
               zmq_ctx_destroy(otherContext) == 0,
               mismatchCount);
}

void runDeviceStep(const int deviceType, size_t &mismatchCount)
{
    // the socket types of each device: the front faces the senders, the back the receivers
    const std::string name = deviceType == ZMQ_QUEUE       ? "ZMQ_QUEUE"
                             : deviceType == ZMQ_FORWARDER ? "ZMQ_FORWARDER"
                                                           : "ZMQ_STREAMER";
    const int frontType = deviceType == ZMQ_QUEUE       ? ZMQ_ROUTER
                          : deviceType == ZMQ_FORWARDER ? ZMQ_XSUB
                                                        : ZMQ_PULL;
    const int backType = deviceType == ZMQ_QUEUE       ? ZMQ_DEALER
                         : deviceType == ZMQ_FORWARDER ? ZMQ_XPUB
                                                       : ZMQ_PUSH;
    const int senderType = deviceType == ZMQ_QUEUE       ? ZMQ_REQ
                           : deviceType == ZMQ_FORWARDER ? ZMQ_PUB
                                                         : ZMQ_PUSH;
    const int receiverType = deviceType == ZMQ_QUEUE       ? ZMQ_REP
                             : deviceType == ZMQ_FORWARDER ? ZMQ_SUB
                                                           : ZMQ_PULL;

    // the device runs in its thread until the context terminates
    void *context = zmq_ctx_new();
    void *front = openSocket(context, frontType);
    void *back = openSocket(context, backType);
    zmq_bind(front, "inproc://legacy-front");
    zmq_bind(back, "inproc://legacy-back");
    int deviceResult = 0;
    int deviceError = 0;
    std::thread deviceThread([deviceType, front, back, &deviceResult, &deviceError]() {
        deviceResult = zmq_device(deviceType, front, back);
        deviceError = zmq_errno();
        zmq_close(front);
        zmq_close(back);
    });

    // a subscriber takes part only after its subscription went through the device
    void *sender = openSocket(context, senderType);
    void *receiver = openSocket(context, receiverType);
    zmq_connect(sender, "inproc://legacy-front");
    zmq_connect(receiver, "inproc://legacy-back");
    if (receiverType == ZMQ_SUB) {
        zmq_setsockopt(receiver, ZMQ_SUBSCRIBE, "", 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    zmq_send(sender, "job", 3, 0);
    const std::string text = receiveText(receiver);

    // the context ends the device with ETERM
    zmq_close(sender);
    zmq_close(receiver);
    zmq_ctx_term(context);
    deviceThread.join();
    printCheck("zmq_device(" + name + ") passed " + text + " and ended with "
                   + zmq_strerror(deviceError) + ": port to zmq_proxy",
               text == "job" && deviceResult == -1 && deviceError == ETERM,
               mismatchCount);
}

void runMessageStep(size_t &mismatchCount)
{
    // a PAIR of sockets on inproc
    void *context = zmq_ctx_new();
    void *left = openSocket(context, ZMQ_PAIR);
    void *right = openSocket(context, ZMQ_PAIR);
    zmq_bind(left, "inproc://legacy-pair");
    zmq_connect(right, "inproc://legacy-pair");

    // zmq_sendmsg and zmq_recvmsg are zmq_msg_send and zmq_msg_recv with the arguments in another order
    zmq_msg_t message;
    zmq_msg_init_size(&message, 3);
    std::memcpy(zmq_msg_data(&message), "abc", 3);
    const int sentSize = zmq_sendmsg(left, &message, 0);
    zmq_msg_close(&message);
    zmq_msg_init(&message);
    const int receivedSize = zmq_recvmsg(right, &message, 0);
    const std::string text(static_cast<const char *>(zmq_msg_data(&message)),
                           zmq_msg_size(&message));
    zmq_msg_close(&message);
    printCheck("zmq_sendmsg and zmq_recvmsg: " + std::to_string(sentSize) + " and "
                   + std::to_string(receivedSize) + " bytes of " + text
                   + ": port to zmq_msg_send and zmq_msg_recv",
               sentSize == 3 && receivedSize == 3 && text == "abc",
               mismatchCount);

    // with ZMQ_SNDMORE the vectors are the parts of one message, zmq_recviov allocates each part with malloc
    std::string first = "head";
    std::string second = "body";
    std::vector<MockIoVector> sentVectors(2);
    sentVectors.at(0).base = &first.at(0);
    sentVectors.at(0).length = first.size();
    sentVectors.at(1).base = &second.at(0);
    sentVectors.at(1).length = second.size();
    const int sentCount = zmq_sendiov(left,
                                      reinterpret_cast<struct iovec *>(sentVectors.data()),
                                      sentVectors.size(),
                                      ZMQ_SNDMORE);
    std::vector<MockIoVector> receivedVectors(4);
    size_t receivedCount = receivedVectors.size();
    const int readCount = zmq_recviov(right,
                                      reinterpret_cast<struct iovec *>(receivedVectors.data()),
                                      &receivedCount,
                                      0);
    std::string parts;
    for (size_t index = 0; index < receivedCount; ++index) {
        parts += (index == 0 ? "" : "/")
                 + std::string(static_cast<const char *>(receivedVectors.at(index).base),
                               receivedVectors.at(index).length);
        std::free(receivedVectors.at(index).base);
    }
    printCheck("zmq_sendiov with ZMQ_SNDMORE gave " + std::to_string(sentCount)
                   + ", the size of the last part, zmq_recviov read " + std::to_string(readCount)
                   + " parts: " + parts + ": port to zmq_msg_send with ZMQ_SNDMORE",
               sentCount == 4 && readCount == 2 && parts == "head/body",
               mismatchCount);
    zmq_close(left);
    zmq_close(right);
    zmq_ctx_term(context);
}

void runSourceDescriptorStep(size_t &mismatchCount)
{
    // a message that came over TCP carries the descriptor of its connection
    void *context = zmq_ctx_new();
    void *server = openSocket(context, ZMQ_PULL);
    void *client = openSocket(context, ZMQ_PUSH);
    zmq_bind(server, "tcp://127.0.0.1:*");
    std::vector<char> endpoint(256);
    size_t endpointSize = endpoint.size();
    zmq_getsockopt(server, ZMQ_LAST_ENDPOINT, endpoint.data(), &endpointSize);
    zmq_connect(client, endpoint.data());
    zmq_send(client, "x", 1, 0);
    zmq_msg_t message;
    zmq_msg_init(&message);
    const bool received = zmq_msg_recv(&message, server, 0) == 1;
    const int descriptor = zmq_msg_get(&message, ZMQ_SRCFD);
    const char *property = zmq_msg_gets(&message, "__fd");
    const std::string propertyText = property == nullptr ? "" : property;
    zmq_msg_close(&message);
    printCheck(
        "ZMQ_SRCFD " + std::to_string(descriptor) + ", the property __fd \"" + propertyText
            + "\": the descriptor is a detail of the engine, port to the Peer-Address property",
        received && descriptor >= 0 && propertyText == std::to_string(descriptor),
        mismatchCount);
    zmq_close(client);
    zmq_close(server);
    zmq_ctx_term(context);
}
