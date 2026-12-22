#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <zmq.h>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../apps/common/include/ListeningSocket.h"
#include "../apps/common/include/PendingSignal.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"

/*
 * Print a check as a PASS or a FAIL line and count a failure.
 */
void printCheck(const std::string &text, bool correct, size_t &mismatchCount);

/*
 * Send a text as one message, get false when libzmq refuses it.
 */
[[nodiscard]] bool sendText(void *socket, const std::string &text);

/*
 * Receive one message as a text, an empty text when none arrived.
 */
[[nodiscard]] std::string receiveText(void *socket);

/*
 * Wait for a socket and a raw descriptor with zmq_poller_wait and zmq_poller_wait_all, then modify and remove them.
 */
void runCallsStep(void *context, size_t &mismatchCount);

/*
 * Wait on the descriptor of a poller as an outer event loop does and drain the poller after every wake-up.
 */
void runOuterLoopStep(void *context, uint64_t messageCount, size_t &mismatchCount);

/*
 * Wait with zmq_ppoll and a mask that unblocks a pending signal, ENOTSUP on Windows.
 */
void runSignalStep(void *context, size_t &mismatchCount);

/*
 * Create a message that copies a buffer with zmq_msg_init_buffer.
 */
void runBufferStep(size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockPollerPlan
{
    // numbers of the waits and of the outer loop
    static constexpr int waitTimeout = 2000;   // milliseconds of a wait that expects an event
    static constexpr int silenceTimeout = 100; // milliseconds of a wait that expects none
    static constexpr int backlog = 4;          // backlog of the listening socket
    static constexpr int connectRounds = 40;   // waits until the TCP connection reaches the backlog
    static constexpr int connectPause = 25;    // milliseconds of a pause between the rounds
    static constexpr uint64_t defaultMessages = 3;   // messages of the outer loop step
    static constexpr uint64_t minimumMessages = 1;   // fewest messages of the step
    static constexpr uint64_t maximumMessages = 100; // most messages of the step
};

} // namespace

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_54_draft_poller", "");
    commandLine.addNumberOption("--messages",
                                "N",
                                "messages that wake the outer loop, one at a time",
                                MockPollerPlan::defaultMessages,
                                MockPollerPlan::minimumMessages,
                                MockPollerPlan::maximumMessages);
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // the calls, the outer loop, the signal mask and the buffer
    size_t mismatchCount = 0;
    void *context = zmq_ctx_new();
    runCallsStep(context, mismatchCount);
    runOuterLoopStep(context, commandLine.getNumber("--messages"), mismatchCount);
    runSignalStep(context, mismatchCount);
    runBufferStep(mismatchCount);
    zmq_ctx_term(context);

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

bool sendText(void *socket, const std::string &text)
{
    // the whole text goes as one message
    return zmq_send(socket, text.data(), text.size(), 0) == static_cast<int>(text.size());
}

std::string receiveText(void *socket)
{
    // the message must arrive
    zmq_msg_t message;
    zmq_msg_init(&message);
    std::string text;
    if (zmq_msg_recv(&message, socket, ZMQ_DONTWAIT) != -1) {
        text.assign(static_cast<const char *>(zmq_msg_data(&message)), zmq_msg_size(&message));
    }
    zmq_msg_close(&message);
    return text;
}

void runCallsStep(void *context, size_t &mismatchCount)
{
    using namespace netcom;

    // a SERVER, a CLIENT and a listening TCP socket that a DEALER connects to
    void *server = zmq_socket(context, ZMQ_SERVER);
    void *client = zmq_socket(context, ZMQ_CLIENT);
    void *dealer = zmq_socket(context, ZMQ_DEALER);
    const int linger = 0;
    zmq_setsockopt(dealer, ZMQ_LINGER, &linger, sizeof(linger));
    zmq_bind(server, "inproc://draft-poller-calls");
    zmq_connect(client, "inproc://draft-poller-calls");
    ListeningSocket::ListeningSocket listeningSocket;
    const bool listening = listeningSocket.open(Settings::LOOPBACK_ADDRESS,
                                                0,
                                                MockPollerPlan::backlog);
    const zmq_fd_t descriptor = static_cast<zmq_fd_t>(listeningSocket.getDescriptor());

    // the poller watches the server and the raw descriptor, each with its user data
    void *poller = zmq_poller_new();
    std::string serverName = "server";
    std::string descriptorName = "listening socket";
    const bool added = zmq_poller_add(poller, server, &serverName, ZMQ_POLLIN) == 0
                       && zmq_poller_add_fd(poller, descriptor, &descriptorName, ZMQ_POLLIN) == 0;
    printCheck("zmq_poller_add and zmq_poller_add_fd: size "
                   + std::to_string(zmq_poller_size(poller)),
               listening && added && zmq_poller_size(poller) == 2,
               mismatchCount);

    // a message and a connection make both ready, wait_all reports them in one call
    const bool sent = sendText(client, "job");
    zmq_connect(dealer, ("tcp://127.0.0.1:" + std::to_string(listeningSocket.getPort())).c_str());
    std::vector<zmq_poller_event_t> events(2);
    int readyCount = 0;
    for (int round = 0; round < MockPollerPlan::connectRounds && readyCount < 2; ++round) {
        std::this_thread::sleep_for(std::chrono::milliseconds(MockPollerPlan::connectPause));
        readyCount = zmq_poller_wait_all(poller,
                                         events.data(),
                                         static_cast<int>(events.size()),
                                         MockPollerPlan::waitTimeout);
    }
    std::string names;
    for (int index = 0; index < readyCount; ++index) {
        names += (index == 0 ? "" : ", ")
                 + *static_cast<std::string *>(events.at(static_cast<size_t>(index)).user_data);
    }
    printCheck("zmq_poller_wait_all: " + std::to_string(readyCount) + " ready (" + names + ")",
               sent && readyCount == 2,
               mismatchCount);

    // without POLLIN on the descriptor only the server wakes zmq_poller_wait
    zmq_poller_modify_fd(poller, descriptor, 0);
    zmq_poller_event_t event = {};
    const bool serverReady = zmq_poller_wait(poller, &event, MockPollerPlan::waitTimeout) == 0
                             && event.socket == server;
    printCheck("zmq_poller_modify_fd 0, zmq_poller_wait: the server alone, it reads "
                   + receiveText(server),
               serverReady,
               mismatchCount);

    // removed items leave an empty poller that has nothing to report
    zmq_poller_modify(poller, server, ZMQ_POLLIN | ZMQ_POLLOUT);
    zmq_poller_remove(poller, server);
    zmq_poller_remove_fd(poller, descriptor);
    const int emptyResult = zmq_poller_wait(poller, &event, 0);
    printCheck("zmq_poller_remove and zmq_poller_remove_fd: size "
                   + std::to_string(zmq_poller_size(poller)) + ", a wait gives "
                   + zmq_strerror(zmq_errno()),
               zmq_poller_size(poller) == 0 && emptyResult == -1 && zmq_errno() == EAGAIN,
               mismatchCount);
    zmq_poller_destroy(&poller);
    zmq_close(dealer);
    zmq_close(client);
    zmq_close(server);
}

void runOuterLoopStep(void *context, const uint64_t messageCount, size_t &mismatchCount)
{
    using namespace netcom;

    // a poller of a classic socket only has no descriptor
    void *server = zmq_socket(context, ZMQ_SERVER);
    void *client = zmq_socket(context, ZMQ_CLIENT);
    void *dealer = zmq_socket(context, ZMQ_DEALER);
    zmq_bind(server, "inproc://draft-poller-loop");
    zmq_connect(client, "inproc://draft-poller-loop");
    void *poller = zmq_poller_new();
    zmq_poller_add(poller, dealer, nullptr, ZMQ_POLLIN);
    zmq_fd_t descriptor = 0;
    const bool refused = zmq_poller_fd(poller, &descriptor) == -1 && zmq_errno() == EINVAL;
    printCheck("zmq_poller_fd with a DEALER only: " + std::string(zmq_strerror(zmq_errno())),
               refused,
               mismatchCount);
    zmq_poller_remove(poller, dealer);

    // a thread-safe SERVER gives the poller a descriptor for the outer loop
    zmq_poller_add(poller, server, nullptr, ZMQ_POLLIN);
    const bool hasDescriptor = zmq_poller_fd(poller, &descriptor) == 0;
    printCheck("zmq_poller_fd with a SERVER: a descriptor", hasDescriptor, mismatchCount);

    // the outer loop waits on the descriptor, then drains the poller with a zero wait before it waits again
    zmq_pollitem_t item = {nullptr, descriptor, ZMQ_POLLIN, 0};
    zmq_poller_event_t event = {};
    for (uint64_t index = 0; index < messageCount; ++index) {
        const std::string text = "message " + std::to_string(index + 1);
        const bool sent = sendText(client, text);
        const int outerResult = zmq_poll(&item,
                                         1,
                                         index == 0 ? MockPollerPlan::silenceTimeout
                                                    : MockPollerPlan::waitTimeout);
        size_t drainedCount = 0;
        while (zmq_poller_wait(poller, &event, 0) == 0) {
            drainedCount += receiveText(server).empty() ? static_cast<size_t>(0)
                                                        : static_cast<size_t>(1);
        }
        printCheck(text + ": the outer wait gave " + std::to_string(outerResult) + " (revents "
                       + std::to_string(item.revents) + "), the drain read "
                       + std::to_string(drainedCount),
                   sent && drainedCount == 1 && (index == 0 || outerResult == 1),
                   mismatchCount);
    }
    zmq_poller_destroy(&poller);
    zmq_close(dealer);
    zmq_close(client);
    zmq_close(server);
}

void runSignalStep(void *context, size_t &mismatchCount)
{
    using namespace netcom;

    // a DEALER without a message and a pending SIGUSR1
    void *dealer = zmq_socket(context, ZMQ_DEALER);
    zmq_pollitem_t item = {dealer, 0, ZMQ_POLLIN, 0};
    PendingSignal::PendingSignal pendingSignal;
    if (!pendingSignal.open()) {
        const int result = pendingSignal.wait(&item, 1, MockPollerPlan::silenceTimeout);
        printCheck("zmq_ppoll on this platform: " + std::string(zmq_strerror(zmq_errno())),
                   result == -1 && zmq_errno() == ENOTSUP,
                   mismatchCount);
        zmq_close(dealer);
        return;
    }

    // the mask unblocks the signal during the wait, the handler runs and the wait ends
    const int result = pendingSignal.wait(&item, 1, MockPollerPlan::waitTimeout);
    const int errorNumber = zmq_errno();
    printCheck("zmq_ppoll with SIGUSR1 pending: " + std::to_string(result) + " "
                   + zmq_strerror(errorNumber)
                   + ", the handler ran: " + (pendingSignal.getDelivered() ? "yes" : "no"),
               result == -1 && errorNumber == EINTR && pendingSignal.getDelivered(),
               mismatchCount);
    pendingSignal.close();
    zmq_close(dealer);
}

void runBufferStep(size_t &mismatchCount)
{
    // the message copies the bytes, a later change of the buffer stays outside
    std::string buffer = "abc";
    zmq_msg_t message;
    const bool created = zmq_msg_init_buffer(&message, buffer.data(), buffer.size()) == 0;
    buffer.at(0) = 'x';
    const std::string text(static_cast<const char *>(zmq_msg_data(&message)),
                           zmq_msg_size(&message));
    printCheck("zmq_msg_init_buffer: the message holds " + text + " after the buffer became "
                   + buffer,
               created && text == "abc",
               mismatchCount);
    zmq_msg_close(&message);
}
