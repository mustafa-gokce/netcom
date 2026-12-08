#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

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
#include "../transport/include/SocketOptions.h"

/*
 * Get the options of a socket with small high-water marks, so that a few messages fill a queue.
 */
[[nodiscard]] netcom::SocketOptions::SocketOptions getSmallQueueOptions(int highWaterMark);

/*
 * Open the sockets of a pair over inproc: the first one binds the endpoint, the second one connects to it.
 * Get false when a socket can not be opened.
 */
[[nodiscard]] bool openPair(netcom::Socket::Socket &bindingSocket,
                            const netcom::SocketOptions::SocketOptions &bindingOptions,
                            netcom::Socket::Socket &connectingSocket,
                            const netcom::SocketOptions::SocketOptions &connectingOptions,
                            std::string_view endpointName);

/*
 * Send the text as one message without waiting, with the routing id as the first frame when it is not empty.
 */
[[nodiscard]] netcom::Definitions::SocketStatusType sendText(netcom::Socket::Socket &socket,
                                                             const std::string &routingId,
                                                             const std::string &text);

/*
 * Receive the next message without waiting and get its last frame as text.
 * Get false when no message waits.
 */
[[nodiscard]] bool receiveText(netcom::Socket::Socket &socket, std::string &text);

/*
 * Publish probes until the subscriber gets one, then empty the queue of the subscriber.
 * Get false when no probe arrives before the deadline: the subscription did not reach the publisher.
 */
[[nodiscard]] bool waitForSubscription(netcom::Socket::Socket &publisher,
                                       netcom::Socket::Socket &subscriber,
                                       const netcom::Clock::Clock &clock,
                                       std::chrono::milliseconds deadline);

/*
 * Send the numbers 1 to the attempt count to the peer without waiting.
 * The sends that were taken and the sends that said WOULD_BLOCK are counted.
 * Get false when a send failed for another reason.
 */
[[nodiscard]] bool flood(netcom::Socket::Socket &sender,
                         const std::string &routingId,
                         uint32_t attemptCount,
                         uint32_t &sentCounter,
                         uint32_t &blockedCounter);

/*
 * Receive the messages that wait without waiting and get their number, the text of the last one is kept.
 */
[[nodiscard]] uint32_t drain(netcom::Socket::Socket &receiver, std::string &lastText);

/*
 * Print the counters of a flood on one line.
 */
void printFlood(const std::string &pattern,
                uint32_t sentCounter,
                uint32_t blockedCounter,
                uint32_t receivedCounter);

/*
 * Flood a PUSH socket whose peer does not read: the sends block, nothing is lost.
 */
[[nodiscard]] bool runPushPull(netcom::Context::Context &context,
                               const netcom::SocketOptions::SocketOptions &queueOptions,
                               uint32_t attemptCount);

/*
 * Flood a PUB socket whose subscriber does not read: the sends never block, the messages above the queue are lost.
 */
[[nodiscard]] bool runPubSub(netcom::Context::Context &context,
                             const netcom::Clock::Clock &clock,
                             const netcom::SocketOptions::SocketOptions &queueOptions,
                             uint32_t attemptCount);

/*
 * Flood a DEALER whose router does not read, then flood the dealer from the router: the first blocks, the second drops.
 */
[[nodiscard]] bool runDealerRouter(netcom::Context::Context &context,
                                   const netcom::SocketOptions::SocketOptions &queueOptions,
                                   uint32_t attemptCount);

/*
 * Publish to a conflated subscriber that does not read: only the newest message is kept.
 */
[[nodiscard]] bool runConflate(netcom::Context::Context &context,
                               const netcom::Clock::Clock &clock,
                               const netcom::SocketOptions::SocketOptions &queueOptions);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_15_backpressure", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // settings of the example, a queue of 5 messages on each side and 100 messages to send
    static constexpr int highWaterMark = 5;
    static constexpr uint32_t attemptCount = 100;

    // the sockets of the example live in this thread, every pair talks over inproc
    Context::Context context;
    const HostClock::HostClock clock;
    const SocketOptions::SocketOptions queueOptions = getSmallQueueOptions(highWaterMark);
    const std::string queueLine = "queue of " + std::to_string(highWaterMark)
                                  + " messages on each side, inproc adds both sides to one queue";
    Utils::printLine(queueLine);

    // every pattern must behave as expected, every experiment runs even when one failed
    const bool pushPullBehaved = runPushPull(context, queueOptions, attemptCount);
    const bool pubSubBehaved = runPubSub(context, clock, queueOptions, attemptCount);
    const bool dealerRouterBehaved = runDealerRouter(context, queueOptions, attemptCount);
    const bool conflateBehaved = runConflate(context, clock, queueOptions);
    if (!pushPullBehaved || !pubSubBehaved || !dealerRouterBehaved || !conflateBehaved) {
        Utils::logWarning("A pattern did not behave as expected");
        return 1;
    }
    Utils::printLine("PUSH and DEALER blocked, PUB and ROUTER dropped, conflate kept one");

    // example finished successfully
    return 0;
}

netcom::SocketOptions::SocketOptions getSmallQueueOptions(const int highWaterMark)
{
    using namespace netcom;

    // both queues of a socket hold the same number of messages
    SocketOptions::SocketOptions socketOptions;
    socketOptions.sendHighWaterMark = highWaterMark;
    socketOptions.receiveHighWaterMark = highWaterMark;

    // unsent messages do not delay the end of the example
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();

    // expose the options
    return socketOptions;
}

bool openPair(netcom::Socket::Socket &bindingSocket,
              const netcom::SocketOptions::SocketOptions &bindingOptions,
              netcom::Socket::Socket &connectingSocket,
              const netcom::SocketOptions::SocketOptions &connectingOptions,
              const std::string_view endpointName)
{
    using namespace netcom;

    // the options of a socket are set before it binds or connects, most apply only from the next bind or connect
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (bindingSocket.open(bindingOptions) != Definitions::SocketStatusType::OPENED
        || bindingSocket.bind(endpoint) != Definitions::SocketStatusType::BOUND
        || connectingSocket.open(connectingOptions) != Definitions::SocketStatusType::OPENED
        || connectingSocket.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        // warn the user
        const std::string warningMessage = "Can not open the sockets of " + endpoint;
        Utils::logWarning(warningMessage);
        return false;
    }

    // pair opened successfully
    return true;
}

netcom::Definitions::SocketStatusType sendText(netcom::Socket::Socket &socket,
                                               const std::string &routingId,
                                               const std::string &text)
{
    // a ROUTER message starts with the routing id of its peer
    std::vector<zmq::message_t> frames;
    if (!routingId.empty()) {
        frames.emplace_back(routingId.data(), routingId.size());
    }
    frames.emplace_back(text.data(), text.size());

    // send without waiting, a socket that would wait for room gives WOULD_BLOCK instead
    return socket.send(frames, true);
}

bool receiveText(netcom::Socket::Socket &socket, std::string &text)
{
    using namespace netcom;

    // message must wait
    std::vector<zmq::message_t> frames;
    if (socket.receive(frames, true) != Definitions::SocketStatusType::RECEIVED) {
        return false;
    }

    // the text is the last frame, a ROUTER message has its routing id in front
    text = frames.back().to_string();

    // text received successfully
    return true;
}

bool waitForSubscription(netcom::Socket::Socket &publisher,
                         netcom::Socket::Socket &subscriber,
                         const netcom::Clock::Clock &clock,
                         const std::chrono::milliseconds deadline)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // settings of the probes
    static constexpr std::chrono::milliseconds probePeriod = 10ms;

    // publish a probe after every wait, the publisher drops it until the subscription has arrived
    Poller::Poller poller;
    const size_t subscriberIndex = poller.add(subscriber, Poller::PollEventType::READABLE);
    bool subscribed = false;
    while (!subscribed && clock.getTime() < deadline) {
        // probe must be taken, a PUB socket never says WOULD_BLOCK
        if (sendText(publisher, std::string(), "probe") != Definitions::SocketStatusType::SENT) {
            return false;
        }

        // a probe that arrives proves the subscription
        subscribed = poller.poll(probePeriod) == Poller::PollStatusType::READY
                     && poller.getReadable(subscriberIndex);
    }

    // empty the queue of the subscriber, the floods count from zero
    std::string probeText;
    [[maybe_unused]] const uint32_t probeCount = drain(subscriber, probeText);

    // expose whether the subscription arrived
    return subscribed;
}

bool flood(netcom::Socket::Socket &sender,
           const std::string &routingId,
           const uint32_t attemptCount,
           uint32_t &sentCounter,
           uint32_t &blockedCounter)
{
    using namespace netcom;

    // send the numbers one after the other
    for (uint32_t number = 1; number <= attemptCount; ++number) {
        // a send is taken or says that the queue is full
        const Definitions::SocketStatusType sendStatusType = sendText(sender,
                                                                      routingId,
                                                                      std::to_string(number));
        if (sendStatusType == Definitions::SocketStatusType::SENT) {
            ++sentCounter;
            continue;
        }
        if (sendStatusType == Definitions::SocketStatusType::WOULD_BLOCK) {
            ++blockedCounter;
            continue;
        }

        // warn the user
        const std::string warningMessage = "A send failed for another reason than a full queue: "
                                           + std::string(
                                               Definitions::fromSocketStatusType(sendStatusType));
        Utils::logWarning(warningMessage);
        return false;
    }

    // flood sent successfully
    return true;
}

uint32_t drain(netcom::Socket::Socket &receiver, std::string &lastText)
{
    // take every message that waits
    uint32_t receivedCounter = 0;
    while (receiveText(receiver, lastText)) {
        ++receivedCounter;
    }

    // expose the number of messages
    return receivedCounter;
}

void printFlood(const std::string &pattern,
                const uint32_t sentCounter,
                const uint32_t blockedCounter,
                const uint32_t receivedCounter)
{
    using namespace netcom;

    // the lost messages are the taken sends that never arrived
    const uint32_t lostCounter = sentCounter - std::min(sentCounter, receivedCounter);
    const std::string floodLine = pattern + ": " + std::to_string(sentCounter) + " sent, "
                                  + std::to_string(blockedCounter) + " WOULD_BLOCK, "
                                  + std::to_string(receivedCounter) + " received, "
                                  + std::to_string(lostCounter) + " lost";
    Utils::printLine(floodLine);
}

bool runPushPull(netcom::Context::Context &context,
                 const netcom::SocketOptions::SocketOptions &queueOptions,
                 const uint32_t attemptCount)
{
    using namespace netcom;

    // sockets must open
    Socket::Socket pushSocket(context, Definitions::SocketType::PUSH, "push");
    Socket::Socket pullSocket(context, Definitions::SocketType::PULL, "pull");
    if (!openPair(pushSocket, queueOptions, pullSocket, queueOptions, "backpressure.push")) {
        return false;
    }

    // flood must not fail
    uint32_t sentCounter = 0;
    uint32_t blockedCounter = 0;
    if (!flood(pushSocket, std::string(), attemptCount, sentCounter, blockedCounter)) {
        return false;
    }

    // PUSH blocks when its queue is full and loses nothing: every taken send arrives
    std::string lastText;
    const uint32_t receivedCounter = drain(pullSocket, lastText);
    printFlood("PUSH", sentCounter, blockedCounter, receivedCounter);
    return sentCounter > 0 && blockedCounter > 0 && receivedCounter == sentCounter;
}

bool runPubSub(netcom::Context::Context &context,
               const netcom::Clock::Clock &clock,
               const netcom::SocketOptions::SocketOptions &queueOptions,
               const uint32_t attemptCount)
{
    using namespace netcom;

    // sockets must open and the subscription must reach the publisher
    Socket::Socket pubSocket(context, Definitions::SocketType::PUB, "pub");
    Socket::Socket subSocket(context, Definitions::SocketType::SUB, "sub");
    if (!openPair(pubSocket, queueOptions, subSocket, queueOptions, "backpressure.pub")
        || subSocket.subscribe("") != Definitions::SocketStatusType::OPENED
        || !waitForSubscription(pubSocket,
                                subSocket,
                                clock,
                                clock.getTime() + Settings::TEST_WAIT_TIMEOUT_MSEC)) {
        Utils::logWarning("The subscriber of the PUB flood did not subscribe");
        return false;
    }

    // flood must not fail
    uint32_t sentCounter = 0;
    uint32_t blockedCounter = 0;
    if (!flood(pubSocket, std::string(), attemptCount, sentCounter, blockedCounter)) {
        return false;
    }

    // a PUB without xpub_nodrop never blocks, the subscriber gets what fits into the queue and the rest is lost
    std::string lastText;
    const uint32_t receivedCounter = drain(subSocket, lastText);
    printFlood("PUB", sentCounter, blockedCounter, receivedCounter);
    return blockedCounter == 0 && sentCounter == attemptCount && receivedCounter > 0
           && receivedCounter < sentCounter;
}

bool runDealerRouter(netcom::Context::Context &context,
                     const netcom::SocketOptions::SocketOptions &queueOptions,
                     const uint32_t attemptCount)
{
    using namespace netcom;

    // the dealer names itself, so that the router can address it
    static constexpr std::string_view dealerId = "dealer-1";
    SocketOptions::SocketOptions dealerOptions = queueOptions;
    dealerOptions.routingId.assign(dealerId.cbegin(), dealerId.cend());

    // sockets must open
    Socket::Socket routerSocket(context, Definitions::SocketType::ROUTER, "router");
    Socket::Socket dealerSocket(context, Definitions::SocketType::DEALER, "dealer");
    if (!openPair(routerSocket, queueOptions, dealerSocket, dealerOptions, "backpressure.router")) {
        return false;
    }

    // dealer flood must not fail
    uint32_t dealerSentCounter = 0;
    uint32_t dealerBlockedCounter = 0;
    if (!flood(dealerSocket, std::string(), attemptCount, dealerSentCounter, dealerBlockedCounter)) {
        return false;
    }

    // DEALER blocks like PUSH, every taken send arrives
    std::string lastText;
    const uint32_t dealerReceivedCounter = drain(routerSocket, lastText);
    printFlood("DEALER", dealerSentCounter, dealerBlockedCounter, dealerReceivedCounter);

    // router flood must not fail
    uint32_t routerSentCounter = 0;
    uint32_t routerBlockedCounter = 0;
    if (!flood(routerSocket,
               std::string(dealerId),
               attemptCount,
               routerSentCounter,
               routerBlockedCounter)) {
        return false;
    }

    // ROUTER drops like PUB: the dealer does not read during the flood, and the router does not notice the loss
    const uint32_t routerReceivedCounter = drain(dealerSocket, lastText);
    printFlood("ROUTER", routerSentCounter, routerBlockedCounter, routerReceivedCounter);
    return dealerSentCounter > 0 && dealerBlockedCounter > 0
           && dealerReceivedCounter == dealerSentCounter && routerBlockedCounter == 0
           && routerSentCounter == attemptCount && routerReceivedCounter > 0
           && routerReceivedCounter < routerSentCounter;
}

bool runConflate(netcom::Context::Context &context,
                 const netcom::Clock::Clock &clock,
                 const netcom::SocketOptions::SocketOptions &queueOptions)
{
    using namespace netcom;

    // settings of the experiment
    static constexpr uint32_t conflateCount = 10;

    // the subscriber keeps only the newest message, a queue of one
    SocketOptions::SocketOptions conflateOptions = queueOptions;
    conflateOptions.conflate = true;

    // sockets must open and the subscription must reach the publisher
    Socket::Socket publisher(context, Definitions::SocketType::PUB, "conflate pub");
    Socket::Socket subscriber(context, Definitions::SocketType::SUB, "conflate sub");
    if (!openPair(publisher, queueOptions, subscriber, conflateOptions, "backpressure.conflate")
        || subscriber.subscribe("") != Definitions::SocketStatusType::OPENED
        || !waitForSubscription(publisher,
                                subscriber,
                                clock,
                                clock.getTime() + Settings::TEST_WAIT_TIMEOUT_MSEC)) {
        Utils::logWarning("The conflated subscriber did not subscribe");
        return false;
    }

    // flood must not fail
    uint32_t sentCounter = 0;
    uint32_t blockedCounter = 0;
    if (!flood(publisher, std::string(), conflateCount, sentCounter, blockedCounter)) {
        return false;
    }

    // each message replaced the one before, the subscriber gets the last one only
    std::string lastText;
    const uint32_t receivedCounter = drain(subscriber, lastText);
    printFlood("conflate", sentCounter, blockedCounter, receivedCounter);
    const std::string newestLine = "the conflated subscriber kept the newest message: " + lastText;
    Utils::printLine(newestLine);
    return receivedCounter == 1 && lastText == std::to_string(conflateCount);
}
