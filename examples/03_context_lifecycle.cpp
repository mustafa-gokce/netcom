#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zmq.h>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"

/*
 * Parse the arguments outside the options and get false with the reason on any error.
 */
[[nodiscard]] bool parseArguments(const std::vector<std::string> &arguments,
                                  bool &hangRequested,
                                  std::string &reason);

/*
 * Warn the user that a call of the libzmq C API returned -1 or null, with the text of zmq_errno.
 */
void warnZmqError(const std::string &callName);

/*
 * Create a socket of a type in the context, get null and warn the user when libzmq refuses it.
 */
void *createSocket(void *context, int socketType, const std::string &typeName);

/*
 * Set an integer option of a socket, get false and warn the user when libzmq refuses it.
 */
[[nodiscard]] bool setIntegerOption(void *socket,
                                    int option,
                                    int value,
                                    const std::string &optionName);

/*
 * Get an integer option of a socket, get false and warn the user when libzmq refuses it.
 */
[[nodiscard]] bool getIntegerOption(void *socket,
                                    int option,
                                    int &value,
                                    const std::string &optionName);

/*
 * Close every socket that was created, then terminate the context, the only order that ends.
 * Get false and warn the user when libzmq refuses one of the calls.
 */
[[nodiscard]] bool closeAndTerminate(void *context, const std::vector<void *> &sockets);

/*
 * Get whether the last error of libzmq is the expected one, print the error either way.
 */
[[nodiscard]] bool isExpectedError(const std::string &failedCallText, int expectedError);

/*
 * Bind the reply socket, connect the request socket and send one message through them.
 */
[[nodiscard]] bool exchangeMessage(void *replySocket, void *requestSocket);

/*
 * Bind, connect, exchange one message and close the sockets before the context is terminated.
 */
[[nodiscard]] bool checkCleanOrder();

/*
 * Bind one inproc endpoint with two sockets, the second fails with EADDRINUSE until an unbind.
 */
[[nodiscard]] bool bindTwice(void *firstSocket, void *secondSocket);

/*
 * Bind the same inproc endpoint twice, get EADDRINUSE and bind it again after the unbind.
 */
[[nodiscard]] bool checkAddressInUse();

/*
 * Connect a push socket to a port where nobody listens and queue one message for that peer.
 */
[[nodiscard]] bool queueUnsentMessage(void *pushSocket);

/*
 * Queue a message for a peer that is not there and measure how long the context termination takes.
 */
[[nodiscard]] bool measureTermination(int lingerTimeout, std::chrono::milliseconds &elapsedTime);

/*
 * Compare the termination time of a socket without linger with the one of a socket with linger.
 */
[[nodiscard]] bool checkLinger();

/*
 * Block a thread in a receive, shut the context down and watch the receive end with ETERM.
 */
[[nodiscard]] bool checkBlockedCall();

/*
 * Close a socket with the default linger of libzmq 4.3.5 and terminate the context, which hangs.
 */
[[nodiscard]] bool runHang();

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_03_context_lifecycle", "");
    commandLine.setArguments("[hang]", 0, 1);
    commandLine.addNote("Without arguments the lifecycle checks run and end by themselves.");
    commandLine.addNote("hang shows the hang of the default linger, which waits for Ctrl-C.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // the arguments outside the options must be valid
    bool hangRequested = false;
    std::string reason;
    if (!parseArguments(commandLine.getArguments(), hangRequested, reason)) {
        return commandLine.refuse(reason);
    }

    // hang mode shows the classic hang and does not end by itself
    if (hangRequested) {
        return runHang() ? 0 : 1;
    }

    // run the checks, every one of them creates and terminates its own context
    const bool cleanOrderChecked = checkCleanOrder();
    const bool addressInUseChecked = checkAddressInUse();
    const bool lingerChecked = checkLinger();
    const bool blockedCallChecked = checkBlockedCall();

    // expose whether every check ended as expected
    return cleanOrderChecked && addressInUseChecked && lingerChecked && blockedCallChecked ? 0 : 1;
}

bool parseArguments(const std::vector<std::string> &arguments,
                    bool &hangRequested,
                    std::string &reason)
{
    // no arguments run the checks
    if (arguments.empty()) {
        return true;
    }

    // the only argument is hang
    if (arguments.size() != 1 || arguments.at(0) != "hang") {
        reason = "expected no argument or hang";
        return false;
    }

    // set the hang mode
    hangRequested = true;

    // arguments parsed successfully
    return true;
}

void warnZmqError(const std::string &callName)
{
    // warn the user
    const std::string warningMessage = callName + " failed with " + std::to_string(zmq_errno())
                                       + " (" + zmq_strerror(zmq_errno()) + ")";
    netcom::Utils::logWarning(warningMessage);
}

void *createSocket(void *context, const int socketType, const std::string &typeName)
{
    // socket must be created
    void *socket = zmq_socket(context, socketType);
    if (socket == nullptr) {
        warnZmqError("zmq_socket " + typeName);
        return nullptr;
    }

    // expose the socket
    return socket;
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

bool getIntegerOption(void *socket, const int option, int &value, const std::string &optionName)
{
    // option must be readable
    size_t size = sizeof(value);
    if (zmq_getsockopt(socket, option, &value, &size) == -1) {
        warnZmqError("zmq_getsockopt " + optionName);
        return false;
    }

    // option read successfully
    return true;
}

bool closeAndTerminate(void *context, const std::vector<void *> &sockets)
{
    // close every socket that was created, a socket that is still open makes the termination wait
    bool closed = true;
    std::for_each(sockets.cbegin(), sockets.cend(), [&closed](void *socket) {
        // a socket that was not created has nothing to close
        if (socket == nullptr) {
            return;
        }

        // socket must be closed
        if (zmq_close(socket) == -1) {
            warnZmqError("zmq_close");
            closed = false;
        }
    });

    // context must terminate, it waits until every closed socket has sent its messages or used up its linger
    if (zmq_ctx_term(context) == -1) {
        warnZmqError("zmq_ctx_term");
        return false;
    }

    // expose whether every socket was closed
    return closed;
}

bool isExpectedError(const std::string &failedCallText, const int expectedError)
{
    // print the error
    const int actualError = zmq_errno();
    netcom::Utils::printLine(failedCallText + " with the error \"" + zmq_strerror(actualError)
                             + "\"");

    // error must be the expected one
    if (actualError != expectedError) {
        netcom::Utils::logWarning(failedCallText + ", but not with the expected error");
        return false;
    }

    // error is the expected one
    return true;
}

bool exchangeMessage(void *replySocket, void *requestSocket)
{
    using namespace netcom;

    // read the default linger of libzmq 4.3.5 before it is replaced
    int defaultLinger = 0;
    if (!getIntegerOption(replySocket, ZMQ_LINGER, defaultLinger, "ZMQ_LINGER")) {
        return false;
    }
    Utils::printLine("default linger of a socket: " + std::to_string(defaultLinger));

    // set a linger on both sockets, which is never infinite, and a receive timeout
    const int lingerTimeout = static_cast<int>(Settings::SOCKET_LINGER_TIMEOUT_MSEC.count());
    const int receiveTimeout = static_cast<int>(Settings::REQUEST_TIMEOUT_MSEC.count());
    if (!setIntegerOption(replySocket, ZMQ_LINGER, lingerTimeout, "ZMQ_LINGER")
        || !setIntegerOption(requestSocket, ZMQ_LINGER, lingerTimeout, "ZMQ_LINGER")
        || !setIntegerOption(replySocket, ZMQ_RCVTIMEO, receiveTimeout, "ZMQ_RCVTIMEO")) {
        return false;
    }

    // bind first and connect second
    static constexpr std::string_view endpointName = "lifecycle-order";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (zmq_bind(replySocket, endpoint.c_str()) == -1) {
        warnZmqError("zmq_bind");
        return false;
    }
    if (zmq_connect(requestSocket, endpoint.c_str()) == -1) {
        warnZmqError("zmq_connect");
        return false;
    }

    // request must be sent
    static constexpr std::string_view questionText = "ping";
    if (zmq_send(requestSocket, questionText.data(), questionText.size(), 0) == -1) {
        warnZmqError("zmq_send");
        return false;
    }

    // request must arrive
    static constexpr size_t bufferSize = 16;
    std::vector<char> buffer(bufferSize);
    if (zmq_recv(replySocket, buffer.data(), buffer.size(), 0) == -1) {
        warnZmqError("zmq_recv");
        return false;
    }
    Utils::printLine("bound, connected and exchanged one message on " + endpoint);

    // message exchanged successfully
    return true;
}

bool checkCleanOrder()
{
    using namespace netcom;

    // create the context first, the sockets are created in it
    void *context = zmq_ctx_new();
    if (context == nullptr) {
        warnZmqError("zmq_ctx_new");
        return false;
    }
    void *replySocket = createSocket(context, ZMQ_REP, "ZMQ_REP");
    void *requestSocket = createSocket(context, ZMQ_REQ, "ZMQ_REQ");

    // exchange the message when both sockets exist
    const bool exchanged = replySocket != nullptr && requestSocket != nullptr
                           && exchangeMessage(replySocket, requestSocket);

    // close every socket first, then terminate the context
    Utils::printLine("closing the sockets, then terminating the context");
    const std::vector<void *> sockets = {replySocket, requestSocket};
    const bool terminated = closeAndTerminate(context, sockets);
    if (terminated) {
        Utils::printLine("context terminated");
    }

    // expose whether everything ended as expected
    return exchanged && terminated;
}

bool bindTwice(void *firstSocket, void *secondSocket)
{
    using namespace netcom;

    // set a linger on both sockets
    const int lingerTimeout = static_cast<int>(Settings::SOCKET_LINGER_TIMEOUT_MSEC.count());
    if (!setIntegerOption(firstSocket, ZMQ_LINGER, lingerTimeout, "ZMQ_LINGER")
        || !setIntegerOption(secondSocket, ZMQ_LINGER, lingerTimeout, "ZMQ_LINGER")) {
        return false;
    }

    // first bind takes the endpoint
    static constexpr std::string_view endpointName = "lifecycle-address";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (zmq_bind(firstSocket, endpoint.c_str()) == -1) {
        warnZmqError("first zmq_bind");
        return false;
    }

    // second bind of the same endpoint must fail with EADDRINUSE
    if (zmq_bind(secondSocket, endpoint.c_str()) != -1) {
        Utils::logWarning("The second zmq_bind took an endpoint that is in use");
        return false;
    }
    if (!isExpectedError("second zmq_bind returned -1", EADDRINUSE)) {
        return false;
    }

    // unbind frees an inproc endpoint at once
    if (zmq_unbind(firstSocket, endpoint.c_str()) == -1) {
        warnZmqError("zmq_unbind");
        return false;
    }

    // second bind must take the free endpoint
    if (zmq_bind(secondSocket, endpoint.c_str()) == -1) {
        warnZmqError("second zmq_bind after the unbind");
        return false;
    }
    Utils::printLine("after zmq_unbind the second zmq_bind took the endpoint");

    // endpoint bound twice successfully
    return true;
}

bool checkAddressInUse()
{
    // create the context and two reply sockets
    void *context = zmq_ctx_new();
    if (context == nullptr) {
        warnZmqError("zmq_ctx_new");
        return false;
    }
    void *firstSocket = createSocket(context, ZMQ_REP, "ZMQ_REP");
    void *secondSocket = createSocket(context, ZMQ_REP, "ZMQ_REP");

    // bind twice when both sockets exist
    const bool boundTwice = firstSocket != nullptr && secondSocket != nullptr
                            && bindTwice(firstSocket, secondSocket);

    // close both sockets before the context is terminated
    const std::vector<void *> sockets = {firstSocket, secondSocket};
    const bool terminated = closeAndTerminate(context, sockets);

    // expose whether everything ended as expected
    return boundTwice && terminated;
}

bool queueUnsentMessage(void *pushSocket)
{
    using namespace netcom;

    // connect to port 1, which is privileged by default on Linux, so no ordinary program listens on it
    static constexpr uint16_t unusedPort = 1;
    const std::string endpoint = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, unusedPort);
    if (zmq_connect(pushSocket, endpoint.c_str()) == -1) {
        warnZmqError("zmq_connect");
        return false;
    }

    // message is queued at once, the pipe to the peer exists while the connection does not
    static constexpr std::string_view messageText = "unsent";
    if (zmq_send(pushSocket, messageText.data(), messageText.size(), ZMQ_DONTWAIT) == -1) {
        warnZmqError("zmq_send");
        return false;
    }

    // message queued successfully
    return true;
}

bool measureTermination(const int lingerTimeout, std::chrono::milliseconds &elapsedTime)
{
    // create the context and a push socket
    void *context = zmq_ctx_new();
    if (context == nullptr) {
        warnZmqError("zmq_ctx_new");
        return false;
    }
    void *pushSocket = createSocket(context, ZMQ_PUSH, "ZMQ_PUSH");

    // queue the message with the linger of the measurement
    const bool queued = pushSocket != nullptr
                        && setIntegerOption(pushSocket, ZMQ_LINGER, lingerTimeout, "ZMQ_LINGER")
                        && queueUnsentMessage(pushSocket);

    // close the socket and time the termination of the context
    const std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
    const std::vector<void *> sockets = {pushSocket};
    const bool terminated = closeAndTerminate(context, sockets);
    elapsedTime = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - startTime);

    // expose whether everything ended as expected
    return queued && terminated;
}

bool checkLinger()
{
    using namespace netcom;

    // measure the termination without linger and with the linger of Settings
    std::chrono::milliseconds withoutLingerTime = std::chrono::milliseconds::zero();
    std::chrono::milliseconds withLingerTime = std::chrono::milliseconds::zero();
    const int lingerTimeout = static_cast<int>(Settings::SOCKET_LINGER_TIMEOUT_MSEC.count());
    if (!measureTermination(0, withoutLingerTime)
        || !measureTermination(lingerTimeout, withLingerTime)) {
        return false;
    }

    // termination without linger must not wait for the unsent message
    const bool endedAtOnce = withoutLingerTime < Settings::SOCKET_LINGER_TIMEOUT_MSEC;
    Utils::printLine(std::string("linger 0 terminated before the linger timeout: ")
                     + (endedAtOnce ? "yes" : "no"));

    // termination with linger must wait for the linger timeout, give or take the libzmq timer
    static constexpr std::chrono::milliseconds timerTolerance = std::chrono::milliseconds(50);
    const bool waitedForLinger = withLingerTime + timerTolerance
                                 >= Settings::SOCKET_LINGER_TIMEOUT_MSEC;
    Utils::printLine(std::string("linger ") + std::to_string(lingerTimeout)
                     + " waited for the linger timeout: " + (waitedForLinger ? "yes" : "no"));

    // expose whether both measurements are as expected
    return endedAtOnce && waitedForLinger;
}

bool checkBlockedCall()
{
    using namespace netcom;

    // create the context
    void *context = zmq_ctx_new();
    if (context == nullptr) {
        warnZmqError("zmq_ctx_new");
        return false;
    }

    // start a thread that owns a reply socket and blocks in a receive without a timeout
    std::promise<void> readyPromise;
    std::future<void> readyFuture = readyPromise.get_future();
    std::atomic<int> receiveError(0);
    const auto receiveBlocked = [context, &readyPromise, &receiveError]() {
        // sockets belong to the thread that uses them, so the thread creates its own
        void *replySocket = createSocket(context, ZMQ_REP, "ZMQ_REP in the thread");
        const int lingerTimeout = static_cast<int>(Settings::SOCKET_LINGER_TIMEOUT_MSEC.count());
        const bool prepared = replySocket != nullptr
                              && setIntegerOption(replySocket,
                                                  ZMQ_LINGER,
                                                  lingerTimeout,
                                                  "ZMQ_LINGER");

        // tell the other thread that the receive starts, ETERM comes in either order
        readyPromise.set_value();
        static constexpr size_t bufferSize = 16;
        std::vector<char> buffer(bufferSize);
        if (prepared && zmq_recv(replySocket, buffer.data(), buffer.size(), 0) == -1) {
            receiveError.store(zmq_errno());
        }

        // close the socket in its own thread, the termination of the context waits for it
        if (replySocket != nullptr && zmq_close(replySocket) == -1) {
            warnZmqError("zmq_close in the thread");
        }
    };
    std::thread blockedThread(receiveBlocked);

    // wait until the thread is about to receive, then shut the context down from this thread
    const bool started = readyFuture.wait_for(Settings::TEST_WAIT_TIMEOUT_MSEC)
                         == std::future_status::ready;
    const bool shutDown = zmq_ctx_shutdown(context) != -1;
    if (!shutDown) {
        warnZmqError("zmq_ctx_shutdown");
    }
    Utils::printLine("context shut down");
    blockedThread.join();

    // receive of the thread must have ended with ETERM
    const bool receiveTerminated = receiveError.load() == ETERM;
    Utils::printLine("blocked zmq_recv returned -1 with the error \""
                     + std::string(zmq_strerror(receiveError.load())) + "\"");

    // a socket can not be created in a shut down context
    void *lateSocket = zmq_socket(context, ZMQ_REQ);
    const bool lateRefused = lateSocket == nullptr
                             && isExpectedError("zmq_socket after the shutdown returned null",
                                                ETERM);

    // terminate the context, the thread closed its socket
    const std::vector<void *> sockets = {lateSocket};
    const bool terminated = closeAndTerminate(context, sockets);

    // expose whether everything ended as expected
    return started && shutDown && receiveTerminated && lateRefused && terminated;
}

bool runHang()
{
    using namespace netcom;

    // create the context and a push socket with the default linger, which is -1 and waits forever
    void *context = zmq_ctx_new();
    if (context == nullptr) {
        warnZmqError("zmq_ctx_new");
        return false;
    }
    void *pushSocket = createSocket(context, ZMQ_PUSH, "ZMQ_PUSH");
    int defaultLinger = 0;
    const bool queued = pushSocket != nullptr
                        && getIntegerOption(pushSocket, ZMQ_LINGER, defaultLinger, "ZMQ_LINGER")
                        && queueUnsentMessage(pushSocket);
    Utils::printLine("default linger of a socket: " + std::to_string(defaultLinger));
    if (queued) {
        Utils::printLine("one message waits for a peer that never comes");
        Utils::printLine("closing the socket and terminating the context, press Ctrl-C to stop");
    }

    // close the socket and terminate the context, which waits for the message forever
    const std::vector<void *> sockets = {pushSocket};
    return closeAndTerminate(context, sockets) && queued;
}
