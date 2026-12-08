#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Clock.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"

/*
 * Get whether the poll result lets the loop of the caller go on.
 */
[[nodiscard]] bool getPollUsable(netcom::Poller::PollStatusType pollStatusType);

/*
 * Send the texts as the frames of one message, wait until the socket takes it or the deadline passes.
 * Get false on a timeout or an error.
 */
[[nodiscard]] bool sendTextsWithin(netcom::Socket::Socket &socket,
                                   const netcom::Clock::Clock &clock,
                                   std::chrono::milliseconds deadline,
                                   const std::vector<std::string> &texts);

/*
 * Receive the next message as texts, wait until it arrives or the deadline passes.
 * Get false on a timeout or an error.
 */
[[nodiscard]] bool receiveTextsWithin(netcom::Socket::Socket &socket,
                                      const netcom::Clock::Clock &clock,
                                      std::chrono::milliseconds deadline,
                                      std::vector<std::string> &texts);

/*
 * Get the text with every letter in upper case.
 */
[[nodiscard]] std::string getUpperText(const std::string &text);

/*
 * Body of the proxy thread: bind the ROUTER front end and the DEALER back end and run zmq_proxy between them.
 * The proxy thread opens both sockets, the front endpoint with the port of the system goes into the promise.
 * zmq_proxy returns when the context shuts down, which is the ordered stop.
 */
void runProxy(netcom::Context::Context &context,
              const std::string &backEndpoint,
              std::promise<std::string> &frontEndpointPromise);

/*
 * Body of a worker thread: answer every request of the back end with the request in upper case and the worker number.
 * The worker opens its own REP socket in its own thread and leaves when the context shuts down.
 */
void runWorker(netcom::Context::Context &context,
               const std::string &backEndpoint,
               uint32_t workerIndex,
               std::atomic<uint32_t> &readyCounter,
               uint32_t &answerCount);

/*
 * Body of a client thread: send the requests one after the other and check every reply.
 * The client opens its own REQ socket in its own thread.
 */
void runClient(netcom::Context::Context &context,
               const std::string &frontEndpoint,
               uint32_t clientIndex,
               uint32_t requestCount,
               std::atomic<uint32_t> &correctCounter);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_13_threaded_server", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // settings of the server
    static constexpr uint32_t workerCount = 3;
    static constexpr uint32_t clientCount = 4;
    static constexpr uint32_t requestCount = 5;
    static constexpr uint32_t expectedReplyCount = clientCount * requestCount;
    static constexpr std::chrono::milliseconds startTimeout = 5 * 1000ms;

    // the proxy thread binds the front end for the clients on TCP and the back end for the workers on inproc
    Context::Context context;
    const HostClock::HostClock clock;
    const std::string backEndpoint = Endpoint::getInprocEndpoint("threaded.back");
    std::promise<std::string> frontEndpointPromise;
    std::future<std::string> frontEndpointFuture = frontEndpointPromise.get_future();
    std::thread proxyThread(runProxy,
                            std::ref(context),
                            backEndpoint,
                            std::ref(frontEndpointPromise));

    // the front endpoint is known once the proxy thread has bound it, an empty one says that it failed
    std::string frontEndpoint;
    if (frontEndpointFuture.wait_for(startTimeout) == std::future_status::ready) {
        frontEndpoint = frontEndpointFuture.get();
    }
    if (frontEndpoint.empty()) {
        Utils::logWarning("The proxy thread did not open its sockets");
        context.shutdown();
        proxyThread.join();
        return 1;
    }
    const std::string startedLine = "Started the front end on " + frontEndpoint
                                    + " and the back end on " + backEndpoint;
    Utils::printLine(startedLine);

    // start the workers, each thread opens its own socket and connects to the back end
    std::atomic<uint32_t> readyCounter(0);
    std::vector<uint32_t> answerCounts(workerCount, 0);
    std::vector<std::thread> workerThreads;
    for (uint32_t workerIndex = 0; workerIndex < workerCount; ++workerIndex) {
        workerThreads.emplace_back(runWorker,
                                   std::ref(context),
                                   backEndpoint,
                                   workerIndex,
                                   std::ref(readyCounter),
                                   std::ref(answerCounts.at(workerIndex)));
    }

    // let every worker connect before the first request arrives, the DEALER sends to connected peers only
    const std::chrono::milliseconds readyDeadline = clock.getTime() + startTimeout;
    while (readyCounter < workerCount && clock.getTime() < readyDeadline) {
        std::this_thread::yield();
    }
    const std::string connectedLine = std::to_string(readyCounter)
                                      + " workers are connected to the back end";
    Utils::printLine(connectedLine);

    // start the clients and wait until each has sent its requests
    std::atomic<uint32_t> correctCounter(0);
    std::vector<std::thread> clientThreads;
    for (uint32_t clientIndex = 0; clientIndex < clientCount; ++clientIndex) {
        clientThreads.emplace_back(runClient,
                                   std::ref(context),
                                   frontEndpoint,
                                   clientIndex,
                                   requestCount,
                                   std::ref(correctCounter));
    }
    std::for_each(clientThreads.begin(), clientThreads.end(), [](std::thread &clientThread) {
        clientThread.join();
    });

    // shut the context down: zmq_proxy returns, the workers leave, and every thread closes its own sockets
    context.shutdown();
    proxyThread.join();
    std::for_each(workerThreads.begin(), workerThreads.end(), [](std::thread &workerThread) {
        workerThread.join();
    });

    // print the totals and the share of every worker, the shares vary from run to run
    const std::string sentLine = std::to_string(clientCount) + " clients sent "
                                 + std::to_string(requestCount) + " requests each";
    Utils::printLine(sentLine);
    uint32_t answerCount = 0;
    for (uint32_t workerIndex = 0; workerIndex < workerCount; ++workerIndex) {
        const std::string shareLine = "worker " + std::to_string(workerIndex) + " answered "
                                      + std::to_string(answerCounts.at(workerIndex)) + " requests";
        Utils::printLine(shareLine);
        answerCount += answerCounts.at(workerIndex);
    }
    const std::string receivedLine = "clients received " + std::to_string(correctCounter)
                                     + " correct replies";
    Utils::printLine(receivedLine);

    // every request must have its reply
    if (answerCount != expectedReplyCount || correctCounter != expectedReplyCount) {
        Utils::logWarning("Some requests got no correct reply");
        return 1;
    }
    Utils::printLine("every request got its reply from a worker thread");

    // example finished successfully
    return 0;
}

bool getPollUsable(const netcom::Poller::PollStatusType pollStatusType)
{
    using namespace netcom;

    // a ready, timed out or interrupted poll is polled again
    return pollStatusType == Poller::PollStatusType::READY
           || pollStatusType == Poller::PollStatusType::TIMED_OUT
           || pollStatusType == Poller::PollStatusType::INTERRUPTED;
}

bool sendTextsWithin(netcom::Socket::Socket &socket,
                     const netcom::Clock::Clock &clock,
                     const std::chrono::milliseconds deadline,
                     const std::vector<std::string> &texts)
{
    using namespace netcom;

    // watch the socket until it takes a message
    Poller::Poller poller;
    [[maybe_unused]] const size_t socketIndex = poller.add(socket, Poller::PollEventType::WRITABLE);
    while (clock.getTime() < deadline) {
        // copy every text into a frame and try to send, a send that would have to wait returns WOULD_BLOCK
        std::vector<zmq::message_t> frames;
        std::for_each(texts.cbegin(), texts.cend(), [&frames](const std::string &text) {
            frames.emplace_back(text.data(), text.size());
        });
        const Definitions::SocketStatusType sendStatusType = socket.send(frames, true);
        if (sendStatusType == Definitions::SocketStatusType::SENT) {
            return true;
        }

        // any other result than a send that would block is a failure
        if (sendStatusType != Definitions::SocketStatusType::WOULD_BLOCK) {
            return false;
        }

        // wait until the socket takes a message
        if (!getPollUsable(poller.poll(Settings::POLL_PERIOD_MSEC))) {
            return false;
        }
    }

    // the deadline passed
    return false;
}

bool receiveTextsWithin(netcom::Socket::Socket &socket,
                        const netcom::Clock::Clock &clock,
                        const std::chrono::milliseconds deadline,
                        std::vector<std::string> &texts)
{
    using namespace netcom;

    // watch the socket until it has a message
    Poller::Poller poller;
    [[maybe_unused]] const size_t socketIndex = poller.add(socket, Poller::PollEventType::READABLE);
    while (clock.getTime() < deadline) {
        // try to receive
        std::vector<zmq::message_t> frames;
        const Definitions::SocketStatusType receiveStatusType = socket.receive(frames, true);
        if (receiveStatusType == Definitions::SocketStatusType::RECEIVED) {
            // copy every frame into a text
            texts.clear();
            std::transform(frames.cbegin(),
                           frames.cend(),
                           std::back_inserter(texts),
                           [](const zmq::message_t &frame) { return frame.to_string(); });
            return true;
        }

        // any other result than an empty socket is a failure
        if (receiveStatusType != Definitions::SocketStatusType::WOULD_BLOCK) {
            return false;
        }

        // wait for the message
        if (!getPollUsable(poller.poll(Settings::POLL_PERIOD_MSEC))) {
            return false;
        }
    }

    // the deadline passed
    return false;
}

std::string getUpperText(const std::string &text)
{
    // convert every letter
    std::string upperText = text;
    std::transform(upperText.begin(), upperText.end(), upperText.begin(), [](const char letter) {
        return static_cast<char>(std::toupper(static_cast<uint8_t>(letter)));
    });

    // expose the converted text
    return upperText;
}

void runProxy(netcom::Context::Context &context,
              const std::string &backEndpoint,
              std::promise<std::string> &frontEndpointPromise)
{
    using namespace netcom;

    // open both ends in this thread, the front end on a port that the system picks
    Socket::Socket frontSocket(context, Definitions::SocketType::ROUTER, "front");
    Socket::Socket backSocket(context, Definitions::SocketType::DEALER, "back");
    if (frontSocket.open() != Definitions::SocketStatusType::OPENED
        || frontSocket.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS))
               != Definitions::SocketStatusType::BOUND
        || backSocket.open() != Definitions::SocketStatusType::OPENED
        || backSocket.bind(backEndpoint) != Definitions::SocketStatusType::BOUND) {
        frontEndpointPromise.set_value(std::string());
        return;
    }

    // tell the main thread where the clients connect
    frontEndpointPromise.set_value(frontSocket.getLastEndpoint());

    // move every message with all of its frames between the two ends until the context shuts down
    if (zmq_proxy(frontSocket.getHandle(), backSocket.getHandle(), nullptr) == -1
        && zmq_errno() != ETERM) {
        // warn the user
        const std::string warningMessage = "The proxy failed ("
                                           + std::string(zmq_strerror(zmq_errno())) + ")";
        Utils::logWarning(warningMessage);
    }
}

void runWorker(netcom::Context::Context &context,
               const std::string &backEndpoint,
               const uint32_t workerIndex,
               std::atomic<uint32_t> &readyCounter,
               uint32_t &answerCount)
{
    using namespace netcom;

    // open the REP socket in this thread and connect it to the back end
    const std::string name = "worker " + std::to_string(workerIndex);
    Socket::Socket socket(context, Definitions::SocketType::REP, name);
    if (socket.open() != Definitions::SocketStatusType::OPENED
        || socket.connect(backEndpoint) != Definitions::SocketStatusType::CONNECTED) {
        // warn the user
        const std::string warningMessage = name + " can not open its socket";
        Utils::logWarning(warningMessage);
        return;
    }
    ++readyCounter;

    // answer until the context shuts down
    const HostClock::HostClock clock;
    Poller::Poller poller;
    const size_t socketIndex = poller.add(socket, Poller::PollEventType::READABLE);
    while (true) {
        // a shut down context ends the worker, so does a failed poll
        const Poller::PollStatusType pollStatusType = poller.poll(Settings::POLL_PERIOD_MSEC);
        if (!getPollUsable(pollStatusType)) {
            break;
        }

        // a request of one frame must wait
        std::vector<zmq::message_t> frames;
        if (!poller.getReadable(socketIndex)
            || socket.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
            || frames.size() != 1) {
            continue;
        }

        // answer with the request in upper case and the worker number
        const std::string answer = getUpperText(frames.at(0).to_string()) + " (" + name + ")";
        if (!sendTextsWithin(socket, clock, clock.getTime() + Settings::POLL_PERIOD_MSEC, {answer})) {
            // warn the user
            const std::string warningMessage = name + " can not answer";
            Utils::logWarning(warningMessage);
            break;
        }
        ++answerCount;
    }
}

void runClient(netcom::Context::Context &context,
               const std::string &frontEndpoint,
               const uint32_t clientIndex,
               const uint32_t requestCount,
               std::atomic<uint32_t> &correctCounter)
{
    using namespace netcom;

    // open the REQ socket in this thread and connect it to the front end
    const std::string name = "client " + std::to_string(clientIndex);
    Socket::Socket socket(context, Definitions::SocketType::REQ, name);
    if (socket.open() != Definitions::SocketStatusType::OPENED
        || socket.connect(frontEndpoint) != Definitions::SocketStatusType::CONNECTED) {
        // warn the user
        const std::string warningMessage = name + " can not open its socket";
        Utils::logWarning(warningMessage);
        return;
    }

    // send the requests in lock step: a REQ socket sends the next one after the reply of the last
    const HostClock::HostClock clock;
    std::vector<std::string> texts;
    for (uint32_t requestIndex = 0; requestIndex < requestCount; ++requestIndex) {
        // reply must come within the request timeout, a REQ socket without its reply can not send again
        const std::string request = "hello " + std::to_string(clientIndex) + "."
                                    + std::to_string(requestIndex);
        const std::chrono::milliseconds deadline = clock.getTime() + Settings::REQUEST_TIMEOUT_MSEC;
        if (!sendTextsWithin(socket, clock, deadline, {request})
            || !receiveTextsWithin(socket, clock, deadline, texts) || texts.size() != 1) {
            // warn the user
            const std::string warningMessage = name + " got no reply to " + request;
            Utils::logWarning(warningMessage);
            return;
        }

        // reply must start with the request in upper case
        const std::string expectedStart = getUpperText(request);
        if (texts.at(0).compare(0, expectedStart.size(), expectedStart) != 0) {
            // warn the user
            const std::string warningMessage = name + " got the wrong reply " + texts.at(0);
            Utils::logWarning(warningMessage);
            continue;
        }

        // keep track of the correct replies
        ++correctCounter;
    }
}
