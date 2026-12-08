#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Utils.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/Publisher.h"
#include "../patterns/include/SequenceTracker.h"
#include "../patterns/include/Subscriber.h"
#include "../patterns/include/SubscriberHandler.h"
#include "../transport/include/Context.h"
#include "../transport/include/Proxy.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

namespace {

class MockPrintHandler final : public netcom::SubscriberHandler::SubscriberHandler
{
public:
    /*
     * Handler that prints every publication and every gap and counts them.
     */
    MockPrintHandler()
        : netcom::SubscriberHandler::SubscriberHandler()
        , publicationCount(0)
        , gapCount(0)
    {}
    ~MockPrintHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockPrintHandler(const MockPrintHandler &) = delete;
    MockPrintHandler &operator=(const MockPrintHandler &) = delete;

    // delete move constructor and move assignment operator
    MockPrintHandler(MockPrintHandler &&) = delete;
    MockPrintHandler &operator=(MockPrintHandler &&) = delete;

public:
    /*
     * Print the topic and the sequence of the publication.
     */
    void onReceivedPublication(const std::string &topic,
                               const netcom::Envelope::Envelope &envelope) final
    {
        // count the publication and print it
        ++this->publicationCount;
        netcom::Utils::printLine("  subscriber got " + topic + " with sequence "
                                 + std::to_string(envelope.getRequestId()));
    }

    /*
     * Print the missing sequences of the topic.
     */
    void onReceivedGap(const std::string &topic,
                       const uint64_t firstMissing,
                       const uint64_t lastMissing) final
    {
        // count the gap and print it
        ++this->gapCount;
        netcom::Utils::printLine("  subscriber found a gap in " + topic + ": sequences "
                                 + std::to_string(firstMissing) + " to "
                                 + std::to_string(lastMissing) + " are missing");
    }

public:
    /*
     * Get the number of publications.
     */
    [[nodiscard]] size_t getPublicationCount() const
    {
        // expose the publications
        return this->publicationCount;
    }

    /*
     * Get the number of gaps.
     */
    [[nodiscard]] size_t getGapCount() const
    {
        // expose the gaps
        return this->gapCount;
    }

private:
    size_t publicationCount; // publications heard
    size_t gapCount;         // gaps heard
};

} // namespace

/*
 * Wait up to ten seconds for the condition and get false when it still fails.
 */
[[nodiscard]] bool waitUntil(const std::function<bool()> &condition);

/*
 * Hand the messages of the subscriber to it until its handler heard the wanted number of publications.
 */
[[nodiscard]] bool waitForPublications(netcom::Subscriber::Subscriber &subscriber,
                                       const MockPrintHandler &printHandler,
                                       size_t publicationCount);

/*
 * Print a PASS or FAIL line with the text and count a failure.
 */
void printCheck(const std::string &text, bool correct, size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_32_pub_sub_proxy", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // the proxy of the example forwards from XSUB to XPUB and copies every message to a capture socket
    HostClock::HostClock hostClock;
    Context::Context context;
    size_t mismatchCount = 0;
    Proxy::ProxyConfiguration proxyConfiguration;
    proxyConfiguration.frontendSocketType = Definitions::SocketType::XSUB;
    proxyConfiguration.frontendEndpoint = Endpoint::getInprocEndpoint("example32.frontend");
    proxyConfiguration.backendSocketType = Definitions::SocketType::XPUB;
    proxyConfiguration.backendEndpoint = Endpoint::getInprocEndpoint("example32.backend");
    proxyConfiguration.captureEndpoint = Endpoint::getInprocEndpoint("example32.capture");
    Proxy::Proxy proxy(context, hostClock, "example32", proxyConfiguration);
    if (!proxy.start()) {
        Utils::logWarning("The proxy did not start");
        return 1;
    }
    Utils::printLine("the proxy runs: frontend XSUB, backend XPUB and a capture socket");

    // the tracer listens to the capture socket before anybody subscribes (the Espresso pattern)
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
    Socket::Socket tracer(context, Definitions::SocketType::SUB, "tracer");
    if (tracer.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || tracer.connect(proxyConfiguration.captureEndpoint)
               != Definitions::SocketStatusType::CONNECTED
        || tracer.subscribe("") != Definitions::SocketStatusType::OPENED) {
        Utils::logWarning("The tracer did not open");
        return 1;
    }

    // the publisher binds an endpoint of its own and also connects to the frontend of the proxy
    Publisher::Publisher publisher(context,
                                   hostClock,
                                   "publisher",
                                   Definitions::SocketType::XPUB,
                                   false);
    if (publisher.open(Endpoint::getInprocEndpoint("example32.publisher"), socketOptions)
            != Definitions::SocketStatusType::BOUND
        || publisher.getSocket().connect(proxyConfiguration.frontendEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        Utils::logWarning("The publisher did not open");
        return 1;
    }

    // the subscriber listens to the topics that start with "temp." and reaches them through the backend
    MockPrintHandler printHandler;
    Subscriber::Subscriber subscriber(context, printHandler, "subscriber", false);
    if (subscriber.open(proxyConfiguration.backendEndpoint, socketOptions)
            != Definitions::SocketStatusType::CONNECTED
        || subscriber.subscribe("temp.") != Definitions::SocketStatusType::OPENED) {
        Utils::logWarning("The subscriber did not open");
        return 1;
    }

    // the subscription passes both sockets of the proxy and arrives at the XPUB of the publisher
    const bool subscribed = waitUntil([&publisher]() {
        std::vector<zmq::message_t> frames;
        while (publisher.getSocket().receive(frames, true)
               == Definitions::SocketStatusType::RECEIVED) {
            publisher.onReceivedMessage(frames);
        }
        return publisher.getSubscriptionCount() == 1;
    });
    printCheck("the subscription reached the publisher through the proxy",
               subscribed,
               mismatchCount);

    // three topics count from 1 each ("humidity.room" has no subscriber and never reaches the proxy)
    Utils::printLine("publishing temp.room, temp.room, humidity.room and temp.lab");
    const Definitions::SocketStatusType firstStatusType
        = publisher.publish("temp.room", 1, std::vector<uint8_t>({1}));
    const Definitions::SocketStatusType secondStatusType
        = publisher.publish("temp.room", 1, std::vector<uint8_t>({2}));
    const Definitions::SocketStatusType thirdStatusType
        = publisher.publish("humidity.room", 2, std::vector<uint8_t>({3}));
    const Definitions::SocketStatusType fourthStatusType
        = publisher.publish("temp.lab", 1, std::vector<uint8_t>({4}));
    const bool published = firstStatusType == Definitions::SocketStatusType::SENT
                           && secondStatusType == Definitions::SocketStatusType::SENT
                           && thirdStatusType == Definitions::SocketStatusType::SENT
                           && fourthStatusType == Definitions::SocketStatusType::SENT;
    const bool heardThree = waitForPublications(subscriber, printHandler, 3);
    printCheck("the subscriber heard the three temp. publications in order",
               published && heardThree && printHandler.getGapCount() == 0,
               mismatchCount);

    // the proxy counts frames (three publications of two frames in and one subscription frame back)
    Proxy::ProxyStatistics proxyStatistics;
    const bool counted = proxy.getStatistics(proxyStatistics);
    Utils::printLine(
        "  frontend received " + std::to_string(proxyStatistics.frontendReceivedMessageCount)
        + " frames and sent " + std::to_string(proxyStatistics.frontendSentMessageCount)
        + ", backend received " + std::to_string(proxyStatistics.backendReceivedMessageCount)
        + " and sent " + std::to_string(proxyStatistics.backendSentMessageCount));
    printCheck("the counters of the proxy match the traffic",
               counted && proxyStatistics.frontendReceivedMessageCount == 6
                   && proxyStatistics.frontendSentMessageCount == 1
                   && proxyStatistics.backendReceivedMessageCount == 1
                   && proxyStatistics.backendSentMessageCount == 6,
               mismatchCount);

    // pause: the proxy stops forwarding and the messages wait in the sockets
    Utils::printLine("pausing the proxy and publishing two more temp.room publications");
    const bool paused = proxy.pause();
    const Definitions::SocketStatusType fifthStatusType
        = publisher.publish("temp.room", 1, std::vector<uint8_t>({5}));
    const Definitions::SocketStatusType sixthStatusType
        = publisher.publish("temp.room", 1, std::vector<uint8_t>({6}));
    std::vector<zmq::message_t> frames;
    const bool nothingWhilePaused = subscriber.getSocket().receive(frames, true)
                                    == Definitions::SocketStatusType::WOULD_BLOCK;
    const bool countedPaused = proxy.getStatistics(proxyStatistics);
    printCheck("the paused proxy held the publications back",
               paused && proxy.getPaused() && nothingWhilePaused && countedPaused
                   && proxyStatistics.frontendReceivedMessageCount == 6
                   && fifthStatusType == Definitions::SocketStatusType::SENT
                   && sixthStatusType == Definitions::SocketStatusType::SENT,
               mismatchCount);

    // resume: the held publications arrive without a loss
    Utils::printLine("resuming the proxy");
    const bool resumed = proxy.resume();
    const bool heardFive = waitForPublications(subscriber, printHandler, 5);
    printCheck("the resumed proxy delivered both publications without a gap",
               resumed && !proxy.getPaused() && heardFive && printHandler.getGapCount() == 0,
               mismatchCount);

    // the tracer got a copy of the subscription and of the five publications that the proxy forwarded
    size_t tracedPublicationCount = 0;
    size_t tracedSubscriptionCount = 0;
    const bool traced = waitUntil([&tracer, &tracedPublicationCount, &tracedSubscriptionCount]() {
        std::vector<zmq::message_t> tracedFrames;
        while (tracer.receive(tracedFrames, true) == Definitions::SocketStatusType::RECEIVED) {
            if (tracedFrames.size() == 2) {
                ++tracedPublicationCount;
            } else {
                ++tracedSubscriptionCount;
            }
        }
        return tracedPublicationCount == 5;
    });
    Utils::printLine("  the tracer saw " + std::to_string(tracedPublicationCount)
                     + " publications and " + std::to_string(tracedSubscriptionCount)
                     + " subscription");
    printCheck("the capture socket copied the traffic",
               traced && tracedSubscriptionCount == 1,
               mismatchCount);

    // a gap, a duplicate and a restart in raw frames of "temp.room" (its tracker expects 5 next)
    Utils::printLine("feeding the subscriber the sequences 7, 7 and 1 of temp.room by hand");
    const size_t publicationsBefore = printHandler.getPublicationCount();
    const std::vector<uint64_t> sequences = {7, 7, 1};
    std::for_each(sequences.cbegin(),
                  sequences.cend(),
                  [&subscriber, &hostClock](const uint64_t sequence) {
                      const std::string topic = "temp.room";
                      const Envelope::Envelope envelope(1,
                                                        sequence,
                                                        hostClock.getWallTime(),
                                                        std::vector<uint8_t>({9}));
                      std::vector<zmq::message_t> injectedFrames;
                      injectedFrames.emplace_back(topic.data(), topic.size());
                      injectedFrames.emplace_back(envelope.getBytes().data(),
                                                  envelope.getBytes().size());
                      [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                          = subscriber.onReceivedMessage(injectedFrames);
                  });
    const SequenceTracker::SequenceTracker &sequenceTracker = subscriber.getSequenceTracker();
    printCheck("sequence 7 was a gap, the second 7 a duplicate and sequence 1 a new epoch",
               printHandler.getGapCount() == 1 && sequenceTracker.getGapCount() == 1
                   && sequenceTracker.getDuplicateCount() == 1
                   && sequenceTracker.getRestartCount() == 1
                   && printHandler.getPublicationCount() == publicationsBefore + 2,
               mismatchCount);

    // terminate: the proxy ends and frees its endpoints
    proxy.stop();
    printCheck("the proxy ended", !proxy.getRunning(), mismatchCount);

    // every step must have behaved as expected
    if (mismatchCount != 0) {
        Utils::logWarning("Some steps did not behave as expected");
        return 1;
    }

    // report that every step matched
    Utils::printLine("every step behaved as expected");

    // example finished successfully
    return 0;
}

bool waitUntil(const std::function<bool()> &condition)
{
    // check the condition every millisecond until the deadline
    static constexpr std::chrono::seconds waitTimeout = std::chrono::seconds(10);
    static constexpr std::chrono::milliseconds checkPeriod = std::chrono::milliseconds(1);
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                           + waitTimeout;
    while (!condition()) {
        // do not wait beyond the deadline
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }

        // wait for the next check
        std::this_thread::sleep_for(checkPeriod);
    }

    // condition held successfully
    return true;
}

bool waitForPublications(netcom::Subscriber::Subscriber &subscriber,
                         const MockPrintHandler &printHandler,
                         const size_t publicationCount)
{
    using namespace netcom;

    // hand every waiting message to the subscriber (its handler prints what arrives)
    return waitUntil([&subscriber, &printHandler, publicationCount]() {
        std::vector<zmq::message_t> frames;
        while (subscriber.getSocket().receive(frames, true)
               == Definitions::SocketStatusType::RECEIVED) {
            [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                = subscriber.onReceivedMessage(frames);
        }
        return printHandler.getPublicationCount() >= publicationCount;
    });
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
