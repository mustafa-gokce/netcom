#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/Publisher.h"
#include "../patterns/include/Subscriber.h"
#include "../patterns/include/SubscriberHandler.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Proxy.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

class MockSubscriberHandler final : public SubscriberHandler::SubscriberHandler
{
public:
    /*
     * Mock subscriber handler that keeps the topic and the sequence of every publication and counts the gaps.
     */
    MockSubscriberHandler()
        : SubscriberHandler::SubscriberHandler()
        , publications()
        , gapCount(0)
    {}
    ~MockSubscriberHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockSubscriberHandler(const MockSubscriberHandler &) = delete;
    MockSubscriberHandler &operator=(const MockSubscriberHandler &) = delete;

    // delete move constructor and move assignment operator
    MockSubscriberHandler(MockSubscriberHandler &&) = delete;
    MockSubscriberHandler &operator=(MockSubscriberHandler &&) = delete;

public:
    /*
     * Record the topic and the sequence.
     */
    void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope) final
    {
        // keep track of the publication
        this->publications.push_back(topic + " " + std::to_string(envelope.getRequestId()));
    }

    /*
     * Count the gap.
     */
    void onReceivedGap([[maybe_unused]] const std::string &topic,
                       [[maybe_unused]] const uint64_t firstMissing,
                       [[maybe_unused]] const uint64_t lastMissing) final
    {
        // keep track of the gap
        ++this->gapCount;
    }

public:
    /*
     * Get the texts of the publications.
     */
    [[nodiscard]] const std::vector<std::string> &getPublications() const
    {
        // expose the publications
        return this->publications;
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
    std::vector<std::string> publications; // topic and sequence of every publication
    size_t gapCount;                       // gaps
};

} // namespace

class TestProxy
{
public:
    /*
     * Proxy test fixture.
     */
    TestProxy()
        : mockClock(3000ms)
        , context(nullptr)
        , proxyCounter(0)
    {
        // initialize context
        this->context.reset(new Context::Context());
    }
    ~TestProxy()
    {
        // close context
        this->context.reset(nullptr);
    }

    /*
     * Get a proxy name that no other proxy of the test uses, so the pipe and control endpoints are unique.
     */
    [[nodiscard]] std::string getName()
    {
        // expose the next name
        return "proxy" + std::to_string(++this->proxyCounter);
    }

    /*
     * Get the configuration of a proxy on in-process endpoints that no other test uses.
     */
    [[nodiscard]] static Proxy::ProxyConfiguration getConfiguration(
        const Definitions::SocketType frontendSocketType,
        const Definitions::SocketType backendSocketType,
        const bool withCapture)
    {
        // build the configuration
        Proxy::ProxyConfiguration proxyConfiguration;
        proxyConfiguration.frontendSocketType = frontendSocketType;
        proxyConfiguration.frontendEndpoint = TestSupport::getUniqueInprocEndpoint("proxy-front");
        proxyConfiguration.backendSocketType = backendSocketType;
        proxyConfiguration.backendEndpoint = TestSupport::getUniqueInprocEndpoint("proxy-back");
        if (withCapture) {
            proxyConfiguration.captureEndpoint = TestSupport::getUniqueInprocEndpoint("proxy-tap");
        }
        return proxyConfiguration;
    }

    /*
     * Open a socket of the test without lingering.
     */
    [[nodiscard]] std::unique_ptr<Socket::Socket> openSocket(
        const Definitions::SocketType socketType, const std::string &name)
    {
        // open the socket
        std::unique_ptr<Socket::Socket> socket(new Socket::Socket(*this->context, socketType, name));
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = 0ms;
        REQUIRE(socket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
        return socket;
    }

    /*
     * Open a socket of the test and connect it to an endpoint.
     */
    [[nodiscard]] std::unique_ptr<Socket::Socket> connectSocket(
        const std::string &name,
        const Definitions::SocketType socketType,
        const std::string &endpoint)
    {
        // open and connect the socket
        std::unique_ptr<Socket::Socket> socket = this->openSocket(socketType, name);
        REQUIRE(socket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
        return socket;
    }

    /*
     * Send the texts as the frames of one message.
     */
    [[nodiscard]] static bool sendTexts(Socket::Socket &socket,
                                        const std::vector<std::string> &texts)
    {
        // build the frames and send them without waiting
        std::vector<zmq::message_t> frames;
        std::for_each(texts.cbegin(), texts.cend(), [&frames](const std::string &text) {
            frames.emplace_back(text.data(), text.size());
        });
        return socket.send(frames, true) == Definitions::SocketStatusType::SENT;
    }

    /*
     * Wait for a message and get the texts of its frames.
     */
    [[nodiscard]] static bool receiveTexts(Socket::Socket &socket, std::vector<std::string> &texts)
    {
        // wait for the message
        std::vector<zmq::message_t> frames;
        if (!TestSupport::waitFor([&socket, &frames]() {
                return socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
            })) {
            return false;
        }

        // keep the texts of the frames
        texts = getTexts(frames);
        return true;
    }

    /*
     * Get the texts of the frames.
     */
    [[nodiscard]] static std::vector<std::string> getTexts(const std::vector<zmq::message_t> &frames)
    {
        // convert every frame
        std::vector<std::string> texts;
        std::for_each(frames.cbegin(), frames.cend(), [&texts](const zmq::message_t &frame) {
            texts.push_back(frame.to_string());
        });
        return texts;
    }

    /*
     * Receive the messages of a socket until one starts with the wanted text and keep its frame texts.
     * Tell whether a message that starts with the earlier text came before it.
     */
    [[nodiscard]] static bool waitForMessage(Socket::Socket &socket,
                                             const std::string &wantedText,
                                             const std::string &earlierText,
                                             bool &earlierSeen,
                                             std::vector<std::string> &texts)
    {
        // read the waiting messages
        return TestSupport::waitFor([&socket, &wantedText, &earlierText, &earlierSeen, &texts]() {
            std::vector<zmq::message_t> frames;
            while (socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
                earlierSeen = earlierSeen || frames.at(0).to_string() == earlierText;
                if (frames.at(0).to_string() == wantedText) {
                    texts = getTexts(frames);
                    return true;
                }
            }
            return false;
        });
    }

    /*
     * Get whether a socket has a message to receive right now.
     */
    [[nodiscard]] static bool hasMessage(Socket::Socket &socket)
    {
        // try to receive without waiting
        std::vector<zmq::message_t> frames;
        return socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }

    /*
     * Get the statistics of a proxy, the test fails when the proxy does not answer.
     */
    [[nodiscard]] static Proxy::ProxyStatistics getStatistics(Proxy::Proxy &proxy)
    {
        // ask the proxy
        Proxy::ProxyStatistics proxyStatistics;
        REQUIRE(proxy.getStatistics(proxyStatistics));
        return proxyStatistics;
    }

    /*
     * Hand the waiting messages to a subscriber until its handler holds the wanted number of publications.
     */
    [[nodiscard]] static bool waitForPublications(Subscriber::Subscriber &subscriber,
                                                  const MockSubscriberHandler &subscriberHandler,
                                                  const size_t count)
    {
        // hand every waiting message to the subscriber
        return TestSupport::waitFor([&subscriber, &subscriberHandler, count]() {
            std::vector<zmq::message_t> frames;
            while (subscriber.getSocket().receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                    = subscriber.onReceivedMessage(frames);
            }
            return subscriberHandler.getPublications().size() >= count;
        });
    }

    // delete copy and move operators
    TestProxy(const TestProxy &other) = delete;
    TestProxy &operator=(const TestProxy &other) = delete;
    TestProxy(TestProxy &&other) noexcept = delete;
    TestProxy &operator=(TestProxy &&other) noexcept = delete;

protected:
    MockClock::MockClock mockClock;            // clock of the proxies
    std::unique_ptr<Context::Context> context; // context of the sockets
    size_t proxyCounter;                       // proxies named so far
};

TEST_CASE_METHOD(TestProxy,
                 "Proxy commands convert to strings and back",
                 "[Proxy][testCommandConversion]")
{
    REQUIRE(Proxy::fromProxyCommandType(Proxy::ProxyCommandType::UNKNOWN)
            == std::string_view("UNKNOWN"));
    REQUIRE(Proxy::fromProxyCommandType(Proxy::ProxyCommandType::PAUSE)
            == std::string_view("PAUSE"));
    REQUIRE(Proxy::fromProxyCommandType(Proxy::ProxyCommandType::RESUME)
            == std::string_view("RESUME"));
    REQUIRE(Proxy::fromProxyCommandType(Proxy::ProxyCommandType::TERMINATE)
            == std::string_view("TERMINATE"));
    REQUIRE(Proxy::fromProxyCommandType(Proxy::ProxyCommandType::STATISTICS)
            == std::string_view("STATISTICS"));
    REQUIRE(Proxy::toProxyCommandType("PAUSE") == Proxy::ProxyCommandType::PAUSE);
    REQUIRE(Proxy::toProxyCommandType("RESUME") == Proxy::ProxyCommandType::RESUME);
    REQUIRE(Proxy::toProxyCommandType("TERMINATE") == Proxy::ProxyCommandType::TERMINATE);
    REQUIRE(Proxy::toProxyCommandType("STATISTICS") == Proxy::ProxyCommandType::STATISTICS);

    // anything else is unknown (the text is case sensitive)
    REQUIRE(Proxy::toProxyCommandType("UNKNOWN") == Proxy::ProxyCommandType::UNKNOWN);
    REQUIRE(Proxy::toProxyCommandType("pause") == Proxy::ProxyCommandType::UNKNOWN);
    REQUIRE(Proxy::toProxyCommandType("") == Proxy::ProxyCommandType::UNKNOWN);
}

TEST_CASE_METHOD(TestProxy,
                 "The statistics reply is read only when it has eight frames of eight bytes",
                 "[Proxy][testReadStatistics]")
{
    // eight numbers in the order of the reply (frontend receive and send, backend receive and send)
    std::vector<zmq::message_t> frames;
    for (uint64_t number = 1; number <= 8; ++number) {
        const uint64_t value = number * 100;
        frames.emplace_back(&value, sizeof(value));
    }
    Proxy::ProxyStatistics proxyStatistics;
    REQUIRE(Proxy::readProxyStatistics(frames, proxyStatistics));
    REQUIRE(proxyStatistics.frontendReceivedMessageCount == static_cast<uint64_t>(100));
    REQUIRE(proxyStatistics.frontendReceivedByteCount == static_cast<uint64_t>(200));
    REQUIRE(proxyStatistics.frontendSentMessageCount == static_cast<uint64_t>(300));
    REQUIRE(proxyStatistics.frontendSentByteCount == static_cast<uint64_t>(400));
    REQUIRE(proxyStatistics.backendReceivedMessageCount == static_cast<uint64_t>(500));
    REQUIRE(proxyStatistics.backendReceivedByteCount == static_cast<uint64_t>(600));
    REQUIRE(proxyStatistics.backendSentMessageCount == static_cast<uint64_t>(700));
    REQUIRE(proxyStatistics.backendSentByteCount == static_cast<uint64_t>(800));

    // a reply with seven or nine frames is refused and the counters stay
    Proxy::ProxyStatistics untouched;
    untouched.frontendReceivedMessageCount = 42;
    frames.pop_back();
    REQUIRE_FALSE(Proxy::readProxyStatistics(frames, untouched));
    const uint64_t value = 9;
    frames.emplace_back(&value, sizeof(value));
    frames.emplace_back(&value, sizeof(value));
    REQUIRE_FALSE(Proxy::readProxyStatistics(frames, untouched));
    REQUIRE(untouched.frontendReceivedMessageCount == static_cast<uint64_t>(42));

    // a frame of another size is refused
    frames.pop_back();
    const uint32_t shortValue = 1;
    frames.pop_back();
    frames.emplace_back(&shortValue, sizeof(shortValue));
    REQUIRE_FALSE(Proxy::readProxyStatistics(frames, untouched));
    REQUIRE(untouched.frontendReceivedMessageCount == static_cast<uint64_t>(42));

    // no frame at all
    frames.clear();
    REQUIRE_FALSE(Proxy::readProxyStatistics(frames, untouched));
}

TEST_CASE_METHOD(TestProxy,
                 "Proxy that was not started refuses its commands",
                 "[Proxy][testNotStarted]")
{
    Proxy::Proxy proxy(*context,
                       mockClock,
                       getName(),
                       getConfiguration(Definitions::SocketType::PULL,
                                        Definitions::SocketType::PUSH,
                                        false));
    REQUIRE_FALSE(proxy.getRunning());
    REQUIRE_FALSE(proxy.getPaused());
    REQUIRE(proxy.getFrontendEndpoint().empty());
    REQUIRE(proxy.getBackendEndpoint().empty());
    REQUIRE(proxy.getCaptureEndpoint().empty());
    REQUIRE_FALSE(proxy.pause());
    REQUIRE_FALSE(proxy.resume());
    REQUIRE_FALSE(proxy.getPaused());
    Proxy::ProxyStatistics proxyStatistics;
    REQUIRE_FALSE(proxy.getStatistics(proxyStatistics));

    // stopping a proxy that never ran does nothing
    proxy.stop();
    REQUIRE_FALSE(proxy.getRunning());
}

TEST_CASE_METHOD(TestProxy,
                 "Start binds the sockets in the thread of the proxy and stop ends it",
                 "[Proxy][testStartStop]")
{
    // start the proxy
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::XSUB, Definitions::SocketType::XPUB, true);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());
    REQUIRE(proxy.getRunning());
    REQUIRE(proxy.getFrontendEndpoint() == proxyConfiguration.frontendEndpoint);
    REQUIRE(proxy.getBackendEndpoint() == proxyConfiguration.backendEndpoint);
    REQUIRE(proxy.getCaptureEndpoint() == proxyConfiguration.captureEndpoint);
    REQUIRE_FALSE(proxy.getPaused());

    // a second start is refused and changes nothing
    REQUIRE_FALSE(proxy.start());
    REQUIRE(proxy.getRunning());

    // stop ends the thread and frees the endpoints
    proxy.stop();
    REQUIRE_FALSE(proxy.getRunning());
    REQUIRE(proxy.getFrontendEndpoint().empty());
    REQUIRE(proxy.getBackendEndpoint().empty());
    REQUIRE(proxy.getCaptureEndpoint().empty());

    // stopping again does nothing
    proxy.stop();
    REQUIRE_FALSE(proxy.getRunning());
}

TEST_CASE_METHOD(TestProxy,
                 "Proxy that binds the port of the system tells the endpoints",
                 "[Proxy][testWildcardEndpoints]")
{
    // both ends and the capture take a port of the system
    Proxy::ProxyConfiguration proxyConfiguration;
    proxyConfiguration.frontendSocketType = Definitions::SocketType::PULL;
    proxyConfiguration.frontendEndpoint = TestSupport::getWildcardEndpoint();
    proxyConfiguration.backendSocketType = Definitions::SocketType::PUSH;
    proxyConfiguration.backendEndpoint = TestSupport::getWildcardEndpoint();
    proxyConfiguration.captureEndpoint = TestSupport::getWildcardEndpoint();
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());
    const std::string frontendEndpoint = proxy.getFrontendEndpoint();
    const std::string backendEndpoint = proxy.getBackendEndpoint();
    const std::string captureEndpoint = proxy.getCaptureEndpoint();
    REQUIRE(frontendEndpoint.find('*') == std::string::npos);
    REQUIRE(backendEndpoint.find('*') == std::string::npos);
    REQUIRE(captureEndpoint.find('*') == std::string::npos);
    REQUIRE_FALSE(frontendEndpoint == backendEndpoint);
    REQUIRE_FALSE(captureEndpoint == frontendEndpoint);
    REQUIRE_FALSE(captureEndpoint == backendEndpoint);

    // a message goes through the ports that the proxy told
    std::unique_ptr<Socket::Socket> producer = connectSocket("producer",
                                                             Definitions::SocketType::PUSH,
                                                             frontendEndpoint);
    std::unique_ptr<Socket::Socket> worker = connectSocket("worker",
                                                           Definitions::SocketType::PULL,
                                                           backendEndpoint);
    REQUIRE(sendTexts(*producer, {"over tcp"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(*worker, texts));
    REQUIRE(texts == std::vector<std::string>({"over tcp"}));
}

TEST_CASE_METHOD(TestProxy,
                 "A stopped proxy starts again on the same endpoints",
                 "[Proxy][testRestart]")
{
    // first run
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::PULL, Definitions::SocketType::PUSH, true);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    for (size_t run = 0; run < 3; ++run) {
        CAPTURE(run);
        REQUIRE(proxy.start());
        std::unique_ptr<Socket::Socket> producer = connectSocket("producer",
                                                                 Definitions::SocketType::PUSH,
                                                                 proxyConfiguration.frontendEndpoint);
        std::unique_ptr<Socket::Socket> worker = connectSocket("worker",
                                                               Definitions::SocketType::PULL,
                                                               proxyConfiguration.backendEndpoint);
        const std::string text = "run " + std::to_string(run);
        REQUIRE(sendTexts(*producer, {text}));
        std::vector<std::string> texts;
        REQUIRE(receiveTexts(*worker, texts));
        REQUIRE(texts == std::vector<std::string>({text}));

        // every run opens a new control socket with fresh counters
        Proxy::ProxyStatistics proxyStatistics = getStatistics(proxy);
        REQUIRE(proxyStatistics.frontendReceivedMessageCount == static_cast<uint64_t>(1));
        proxy.stop();
        REQUIRE_FALSE(proxy.getRunning());
    }
}

TEST_CASE_METHOD(TestProxy,
                 "Start fails when an endpoint is taken or wrong and the proxy can start later",
                 "[Proxy][testStartFailures]")
{
    // a socket holds the frontend endpoint
    Proxy::ProxyConfiguration proxyConfiguration = getConfiguration(Definitions::SocketType::PULL,
                                                                    Definitions::SocketType::PUSH,
                                                                    false);
    std::unique_ptr<Socket::Socket> holder = openSocket(Definitions::SocketType::PULL, "holder");
    REQUIRE(holder->bind(proxyConfiguration.frontendEndpoint)
            == Definitions::SocketStatusType::BOUND);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE_FALSE(proxy.start());
    REQUIRE_FALSE(proxy.getRunning());
    REQUIRE(proxy.getFrontendEndpoint().empty());

    // a proxy that did not start has no commands
    REQUIRE_FALSE(proxy.pause());
    proxy.stop();

    // the backend and the capture endpoint can be wrong too
    Proxy::ProxyConfiguration backendConfiguration = getConfiguration(Definitions::SocketType::PULL,
                                                                      Definitions::SocketType::PUSH,
                                                                      false);
    backendConfiguration.backendEndpoint = "bogus://nowhere";
    Proxy::Proxy backendProxy(*context, mockClock, getName(), backendConfiguration);
    REQUIRE_FALSE(backendProxy.start());
    Proxy::ProxyConfiguration captureConfiguration = getConfiguration(Definitions::SocketType::PULL,
                                                                      Definitions::SocketType::PUSH,
                                                                      true);
    captureConfiguration.captureEndpoint = "bogus://nowhere";
    Proxy::Proxy captureProxy(*context, mockClock, getName(), captureConfiguration);
    REQUIRE_FALSE(captureProxy.start());

    // an empty endpoint can not be bound
    Proxy::ProxyConfiguration emptyConfiguration;
    emptyConfiguration.frontendSocketType = Definitions::SocketType::PULL;
    emptyConfiguration.backendSocketType = Definitions::SocketType::PUSH;
    Proxy::Proxy emptyProxy(*context, mockClock, getName(), emptyConfiguration);
    REQUIRE_FALSE(emptyProxy.start());

    // the first proxy starts after the holder left
    REQUIRE(holder->unbind(proxyConfiguration.frontendEndpoint)
            == Definitions::SocketStatusType::OPENED);
    holder->close();
    holder.reset(nullptr);
    REQUIRE(proxy.start());
    REQUIRE(proxy.getRunning());
}

TEST_CASE_METHOD(TestProxy,
                 "Two proxies of the same name can not run in one context",
                 "[Proxy][testSameName]")
{
    // the name decides the pipe and the control endpoint
    const std::string name = getName();
    Proxy::Proxy first(*context,
                       mockClock,
                       name,
                       getConfiguration(Definitions::SocketType::PULL,
                                        Definitions::SocketType::PUSH,
                                        false));
    Proxy::Proxy second(*context,
                        mockClock,
                        name,
                        getConfiguration(Definitions::SocketType::PULL,
                                         Definitions::SocketType::PUSH,
                                         false));
    REQUIRE(first.start());
    REQUIRE_FALSE(second.start());
    Proxy::ProxyStatistics proxyStatistics;
    REQUIRE(first.getStatistics(proxyStatistics));
}

TEST_CASE_METHOD(TestProxy,
                 "XSUB and XPUB proxy forwards publications and subscriptions",
                 "[Proxy][testForwarder]")
{
    // publisher and subscriber connect to the two ends
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::XSUB, Definitions::SocketType::XPUB, false);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());
    std::unique_ptr<Socket::Socket> publisher = connectSocket("publisher",
                                                              Definitions::SocketType::XPUB,
                                                              proxyConfiguration.frontendEndpoint);
    std::unique_ptr<Socket::Socket> subscriber = connectSocket("subscriber",
                                                               Definitions::SocketType::SUB,
                                                               proxyConfiguration.backendEndpoint);
    REQUIRE(subscriber->subscribe("weather.") == Definitions::SocketStatusType::OPENED);

    // the subscription travels through both sockets of the proxy to the publisher
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([&publisher, &frames]() {
        return publisher->receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.size() == static_cast<size_t>(1));
    REQUIRE(frames.at(0).to_string() == std::string("\x01weather.", 9));

    // only the matching publication arrives
    REQUIRE(sendTexts(*publisher, {"sport.score", "1:0"}));
    REQUIRE(sendTexts(*publisher, {"weather.rain", "wet"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(*subscriber, texts));
    REQUIRE(texts == std::vector<std::string>({"weather.rain", "wet"}));
    REQUIRE_FALSE(hasMessage(*subscriber));

    // the unsubscription travels back too
    REQUIRE(subscriber->unsubscribe("weather.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(TestSupport::waitFor([&publisher, &frames]() {
        return publisher->receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.at(0).to_string() == std::string("\x00weather.", 9));
}

TEST_CASE_METHOD(
    TestProxy,
    "Publisher and subscriber of netcom work through the proxy and keep their sequences",
    "[Proxy][testPublisherSubscriber]")
{
    // the pub binds its own endpoint and also connects to the frontend of the proxy
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::XSUB, Definitions::SocketType::XPUB, false);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());
    Publisher::Publisher pub(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    REQUIRE(pub.open(TestSupport::getUniqueInprocEndpoint("proxy-own"))
            == Definitions::SocketStatusType::BOUND);
    REQUIRE(pub.getSocket().connect(proxyConfiguration.frontendEndpoint)
            == Definitions::SocketStatusType::CONNECTED);
    MockSubscriberHandler subscriberHandler;
    Subscriber::Subscriber subscriber(*context, subscriberHandler, "subscriber", false);
    REQUIRE(subscriber.open(proxyConfiguration.backendEndpoint)
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("t.") == Definitions::SocketStatusType::OPENED);

    // wait until the subscription reached the pub through the proxy
    REQUIRE(TestSupport::waitFor([&pub]() {
        std::vector<zmq::message_t> frames;
        while (pub.getSocket().receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            pub.onReceivedMessage(frames);
        }
        return pub.getSubscriptionCount() == 1;
    }));

    // three publications arrive in order
    static constexpr size_t publicationCount = 3;
    for (size_t publicationIndex = 0; publicationIndex < publicationCount; ++publicationIndex) {
        REQUIRE(pub.publish("t.a", 1, std::vector<uint8_t>())
                == Definitions::SocketStatusType::SENT);
    }
    REQUIRE(waitForPublications(subscriber, subscriberHandler, publicationCount));

    // a paused proxy holds the next ones back (a running one forwards what waits before a second reply)
    REQUIRE(proxy.pause());
    REQUIRE(pub.publish("t.a", 1, std::vector<uint8_t>()) == Definitions::SocketStatusType::SENT);
    REQUIRE(pub.publish("t.a", 1, std::vector<uint8_t>()) == Definitions::SocketStatusType::SENT);
    REQUIRE(getStatistics(proxy).frontendReceivedMessageCount
            == static_cast<uint64_t>(publicationCount * 2));
    REQUIRE(getStatistics(proxy).frontendReceivedMessageCount
            == static_cast<uint64_t>(publicationCount * 2));
    REQUIRE_FALSE(hasMessage(subscriber.getSocket()));
    REQUIRE(subscriberHandler.getPublications().size() == publicationCount);

    // the resumed proxy delivers them without a loss or a gap
    REQUIRE(proxy.resume());
    REQUIRE(waitForPublications(subscriber, subscriberHandler, 5));
    REQUIRE(subscriberHandler.getPublications()
            == std::vector<std::string>({"t.a 1", "t.a 2", "t.a 3", "t.a 4", "t.a 5"}));
    REQUIRE(subscriberHandler.getGapCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestProxy,
                 "ROUTER and DEALER proxy carries requests to servers and replies back",
                 "[Proxy][testQueue]")
{
    // clients on the ROUTER frontend and servers on the DEALER backend
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::ROUTER, Definitions::SocketType::DEALER, false);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());
    std::unique_ptr<Socket::Socket> client = connectSocket("client",
                                                           Definitions::SocketType::REQ,
                                                           proxyConfiguration.frontendEndpoint);
    std::unique_ptr<Socket::Socket> server = connectSocket("server",
                                                           Definitions::SocketType::REP,
                                                           proxyConfiguration.backendEndpoint);

    // three round trips (the reply finds its way back by the routing id)
    static constexpr size_t roundTripCount = 3;
    for (size_t roundTripIndex = 0; roundTripIndex < roundTripCount; ++roundTripIndex) {
        const std::string request = "ping " + std::to_string(roundTripIndex);
        const std::string reply = "pong " + std::to_string(roundTripIndex);
        REQUIRE(sendTexts(*client, {request}));
        std::vector<std::string> texts;
        REQUIRE(receiveTexts(*server, texts));
        REQUIRE(texts == std::vector<std::string>({request}));
        REQUIRE(sendTexts(*server, {reply}));
        REQUIRE(receiveTexts(*client, texts));
        REQUIRE(texts == std::vector<std::string>({reply}));
    }

    // every direction counts three frames per round trip (routing id, empty delimiter and text)
    const Proxy::ProxyStatistics proxyStatistics = getStatistics(proxy);
    REQUIRE(proxyStatistics.frontendReceivedMessageCount
            == static_cast<uint64_t>(roundTripCount * 3));
    REQUIRE(proxyStatistics.backendSentMessageCount == static_cast<uint64_t>(roundTripCount * 3));
    REQUIRE(proxyStatistics.backendReceivedMessageCount
            == static_cast<uint64_t>(roundTripCount * 3));
    REQUIRE(proxyStatistics.frontendSentMessageCount == static_cast<uint64_t>(roundTripCount * 3));
}

TEST_CASE_METHOD(TestProxy,
                 "ROUTER and DEALER proxy shares requests between two servers",
                 "[Proxy][testQueueTwoServers]")
{
    // two servers on the backend (the DEALER of the proxy deals the requests out in turn)
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::ROUTER, Definitions::SocketType::DEALER, false);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());
    std::unique_ptr<Socket::Socket> firstServer = connectSocket("first",
                                                                Definitions::SocketType::REP,
                                                                proxyConfiguration.backendEndpoint);
    std::unique_ptr<Socket::Socket> secondServer = connectSocket("second",
                                                                 Definitions::SocketType::REP,
                                                                 proxyConfiguration.backendEndpoint);
    std::unique_ptr<Socket::Socket> client = connectSocket("client",
                                                           Definitions::SocketType::DEALER,
                                                           proxyConfiguration.frontendEndpoint);

    // send jobs until both servers got one (the DEALER client sends the empty delimiter itself)
    size_t firstCount = 0;
    size_t secondCount = 0;
    size_t sentCount = 0;
    REQUIRE(TestSupport::waitFor(
        [&client, &firstServer, &secondServer, &firstCount, &secondCount, &sentCount]() {
            // send one job
            [[maybe_unused]] const bool sent = sendTexts(*client,
                                                         {"", "job " + std::to_string(sentCount)});
            ++sentCount;

            // every server answers the jobs that it got
            std::vector<zmq::message_t> frames;
            std::vector<zmq::message_t> replyFrames;
            while (firstServer->receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
                ++firstCount;
                replyFrames.clear();
                replyFrames.emplace_back("done", 4);
                [[maybe_unused]] const Definitions::SocketStatusType sendStatusType
                    = firstServer->send(replyFrames, true);
            }
            while (secondServer->receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
                ++secondCount;
                replyFrames.clear();
                replyFrames.emplace_back("done", 4);
                [[maybe_unused]] const Definitions::SocketStatusType sendStatusType
                    = secondServer->send(replyFrames, true);
            }
            return firstCount > 0 && secondCount > 0;
        }));

    // the replies find their way back to the client
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(*client, texts));
    REQUIRE(texts == std::vector<std::string>({"", "done"}));
}

TEST_CASE_METHOD(TestProxy,
                 "PULL and PUSH proxy counts the messages and the bytes",
                 "[Proxy][testStatistics]")
{
    // streamer
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::PULL, Definitions::SocketType::PUSH, false);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());

    // before any traffic every counter is zero
    Proxy::ProxyStatistics proxyStatistics = getStatistics(proxy);
    REQUIRE(proxyStatistics.frontendReceivedMessageCount == static_cast<uint64_t>(0));
    REQUIRE(proxyStatistics.frontendReceivedByteCount == static_cast<uint64_t>(0));
    REQUIRE(proxyStatistics.frontendSentMessageCount == static_cast<uint64_t>(0));
    REQUIRE(proxyStatistics.frontendSentByteCount == static_cast<uint64_t>(0));
    REQUIRE(proxyStatistics.backendReceivedMessageCount == static_cast<uint64_t>(0));
    REQUIRE(proxyStatistics.backendReceivedByteCount == static_cast<uint64_t>(0));
    REQUIRE(proxyStatistics.backendSentMessageCount == static_cast<uint64_t>(0));
    REQUIRE(proxyStatistics.backendSentByteCount == static_cast<uint64_t>(0));

    // send five messages of five bytes and one of two frames (the counters count frames)
    std::unique_ptr<Socket::Socket> producer = connectSocket("producer",
                                                             Definitions::SocketType::PUSH,
                                                             proxyConfiguration.frontendEndpoint);
    std::unique_ptr<Socket::Socket> worker = connectSocket("worker",
                                                           Definitions::SocketType::PULL,
                                                           proxyConfiguration.backendEndpoint);
    static constexpr size_t messageCount = 5;
    std::vector<std::string> texts;
    for (size_t messageIndex = 0; messageIndex < messageCount; ++messageIndex) {
        REQUIRE(sendTexts(*producer, {"12345"}));
        REQUIRE(receiveTexts(*worker, texts));
    }
    REQUIRE(sendTexts(*producer, {"ab", "cde"}));
    REQUIRE(receiveTexts(*worker, texts));
    REQUIRE(texts == std::vector<std::string>({"ab", "cde"}));

    // the other two directions stay at zero (the data flows into the frontend and out of the backend)
    proxyStatistics = getStatistics(proxy);
    REQUIRE(proxyStatistics.frontendReceivedMessageCount == static_cast<uint64_t>(7));
    REQUIRE(proxyStatistics.frontendReceivedByteCount == static_cast<uint64_t>(30));
    REQUIRE(proxyStatistics.backendSentMessageCount == static_cast<uint64_t>(7));
    REQUIRE(proxyStatistics.backendSentByteCount == static_cast<uint64_t>(30));
    REQUIRE(proxyStatistics.frontendSentMessageCount == static_cast<uint64_t>(0));
    REQUIRE(proxyStatistics.backendReceivedMessageCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestProxy,
                 "Pause holds messages back in the sockets and resume delivers them",
                 "[Proxy][testPauseResume]")
{
    // streamer with a producer and a worker
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::PULL, Definitions::SocketType::PUSH, false);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());
    std::unique_ptr<Socket::Socket> producer = connectSocket("producer",
                                                             Definitions::SocketType::PUSH,
                                                             proxyConfiguration.frontendEndpoint);
    std::unique_ptr<Socket::Socket> worker = connectSocket("worker",
                                                           Definitions::SocketType::PULL,
                                                           proxyConfiguration.backendEndpoint);

    // the running proxy forwards
    std::vector<std::string> texts;
    REQUIRE(sendTexts(*producer, {"first"}));
    REQUIRE(receiveTexts(*worker, texts));
    REQUIRE(texts == std::vector<std::string>({"first"}));
    REQUIRE_FALSE(proxy.getPaused());

    // the paused proxy reads its control socket only (the messages wait in the frontend)
    REQUIRE(proxy.pause());
    REQUIRE(proxy.getPaused());
    REQUIRE(sendTexts(*producer, {"held 1"}));
    REQUIRE(sendTexts(*producer, {"held 2"}));
    REQUIRE(getStatistics(proxy).frontendReceivedMessageCount == static_cast<uint64_t>(1));
    REQUIRE_FALSE(hasMessage(*worker));

    // a second reply still counts one message (a running proxy forwards what waits before it)
    REQUIRE(getStatistics(proxy).frontendReceivedMessageCount == static_cast<uint64_t>(1));
    REQUIRE_FALSE(hasMessage(*worker));

    // pausing twice leaves it paused
    REQUIRE(proxy.pause());
    REQUIRE(proxy.getPaused());
    REQUIRE_FALSE(hasMessage(*worker));

    // the resumed proxy forwards what waited in its order
    REQUIRE(proxy.resume());
    REQUIRE_FALSE(proxy.getPaused());
    REQUIRE(receiveTexts(*worker, texts));
    REQUIRE(texts == std::vector<std::string>({"held 1"}));
    REQUIRE(receiveTexts(*worker, texts));
    REQUIRE(texts == std::vector<std::string>({"held 2"}));
    REQUIRE(getStatistics(proxy).frontendReceivedMessageCount == static_cast<uint64_t>(3));

    // resuming a proxy that runs changes nothing and new messages flow
    REQUIRE(proxy.resume());
    REQUIRE_FALSE(proxy.getPaused());
    REQUIRE(sendTexts(*producer, {"last"}));
    REQUIRE(receiveTexts(*worker, texts));
    REQUIRE(texts == std::vector<std::string>({"last"}));
}

TEST_CASE_METHOD(TestProxy,
                 "Capture socket receives a copy of every message",
                 "[Proxy][testCapture]")
{
    // streamer with a capture socket
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::PULL, Definitions::SocketType::PUSH, true);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());
    std::unique_ptr<Socket::Socket> producer = connectSocket("producer",
                                                             Definitions::SocketType::PUSH,
                                                             proxyConfiguration.frontendEndpoint);
    std::unique_ptr<Socket::Socket> worker = connectSocket("worker",
                                                           Definitions::SocketType::PULL,
                                                           proxyConfiguration.backendEndpoint);
    std::unique_ptr<Socket::Socket> tracer = connectSocket("tracer",
                                                           Definitions::SocketType::SUB,
                                                           proxyConfiguration.captureEndpoint);
    REQUIRE(tracer->subscribe("") == Definitions::SocketStatusType::OPENED);

    // send probes until the tracer gets one (a capture PUB drops what comes before the subscription)
    REQUIRE(TestSupport::waitFor([&producer, &tracer]() {
        [[maybe_unused]] const bool sent = sendTexts(*producer, {"probe"});
        return hasMessage(*tracer);
    }));

    // the tracer sees two more messages after the probes (one of them with two frames)
    REQUIRE(sendTexts(*producer, {"alpha"}));
    REQUIRE(sendTexts(*producer, {"beta", "gamma"}));
    std::vector<std::string> tracerTexts;
    bool alphaSeen = false;
    REQUIRE(waitForMessage(*tracer, "beta", "alpha", alphaSeen, tracerTexts));
    REQUIRE(alphaSeen);
    REQUIRE(tracerTexts == std::vector<std::string>({"beta", "gamma"}));

    // the worker got the same messages after the probes
    std::vector<std::string> workerTexts;
    bool workerAlphaSeen = false;
    REQUIRE(waitForMessage(*worker, "beta", "alpha", workerAlphaSeen, workerTexts));
    REQUIRE(workerAlphaSeen);
    REQUIRE(workerTexts == tracerTexts);
}

TEST_CASE_METHOD(TestProxy,
                 "Control endpoint answers the commands of another peer in the context",
                 "[Proxy][testControlEndpoint]")
{
    // streamer
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::PULL, Definitions::SocketType::PUSH, false);
    const std::string name = getName();
    Proxy::Proxy proxy(*context, mockClock, name, proxyConfiguration);
    REQUIRE(proxy.start());

    // another REQ socket sends the commands as text to inproc://<name>.control
    std::unique_ptr<Socket::Socket> controller = connectSocket("controller",
                                                               Definitions::SocketType::REQ,
                                                               Endpoint::getInprocEndpoint(
                                                                   name + ".control"));
    std::vector<zmq::message_t> frames;
    REQUIRE(sendTexts(*controller, {"STATISTICS"}));

    // read the eight frames by the libzmq handle (the socket class keeps four in the small limit build)
    void *handle = controller->getHandle();
    REQUIRE_FALSE(handle == nullptr);
    REQUIRE(TestSupport::waitFor([handle, &frames]() {
        frames.clear();
        frames.emplace_back();
        if (zmq_msg_recv(frames.back().handle(), handle, ZMQ_DONTWAIT) < 0) {
            return false;
        }
        int moreFrames = 0;
        size_t moreSize = sizeof(moreFrames);
        while (zmq_getsockopt(handle, ZMQ_RCVMORE, &moreFrames, &moreSize) == 0 && moreFrames != 0) {
            frames.emplace_back();
            if (zmq_msg_recv(frames.back().handle(), handle, ZMQ_DONTWAIT) < 0) {
                return false;
            }
        }
        return true;
    }));
    Proxy::ProxyStatistics proxyStatistics;
    REQUIRE(frames.size() == static_cast<size_t>(8));
    REQUIRE(Proxy::readProxyStatistics(frames, proxyStatistics));
    REQUIRE(proxyStatistics.frontendReceivedMessageCount == static_cast<uint64_t>(0));

    // an unknown command gets an empty reply and the proxy goes on
    std::vector<std::string> texts;
    REQUIRE(sendTexts(*controller, {"NONSENSE"}));
    REQUIRE(receiveTexts(*controller, texts));
    REQUIRE(texts == std::vector<std::string>({""}));
    REQUIRE(proxy.getStatistics(proxyStatistics));
}

TEST_CASE_METHOD(TestProxy,
                 "Stop terminates the proxy through its control socket and frees its endpoints",
                 "[Proxy][testTerminate]")
{
    // run the proxy with traffic still queued
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::PULL, Definitions::SocketType::PUSH, true);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());
    std::unique_ptr<Socket::Socket> producer = connectSocket("producer",
                                                             Definitions::SocketType::PUSH,
                                                             proxyConfiguration.frontendEndpoint);
    REQUIRE(sendTexts(*producer, {"queued"}));
    REQUIRE(proxy.pause());

    // stop works also on a paused proxy
    proxy.stop();
    REQUIRE_FALSE(proxy.getRunning());
    REQUIRE_FALSE(proxy.getPaused());
    REQUIRE_FALSE(proxy.pause());
    Proxy::ProxyStatistics proxyStatistics;
    REQUIRE_FALSE(proxy.getStatistics(proxyStatistics));

    // a socket can bind the endpoints of the proxy at once
    std::unique_ptr<Socket::Socket> binder = openSocket(Definitions::SocketType::PULL, "binder");
    REQUIRE(binder->bind(proxyConfiguration.frontendEndpoint)
            == Definitions::SocketStatusType::BOUND);
    std::unique_ptr<Socket::Socket> captureBinder = openSocket(Definitions::SocketType::PUB,
                                                               "capture");
    REQUIRE(captureBinder->bind(proxyConfiguration.captureEndpoint)
            == Definitions::SocketStatusType::BOUND);
}

TEST_CASE_METHOD(TestProxy, "Destroying a running proxy stops its thread", "[Proxy][testDestructor]")
{
    // the proxy goes out of scope while it runs (its thread must end before its members die)
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::XSUB, Definitions::SocketType::XPUB, false);
    const std::string name = getName();
    {
        Proxy::Proxy proxy(*context, mockClock, name, proxyConfiguration);
        REQUIRE(proxy.start());
        Proxy::ProxyStatistics proxyStatistics;
        REQUIRE(proxy.getStatistics(proxyStatistics));
    }

    // a new proxy of the same name and endpoints starts
    Proxy::Proxy again(*context, mockClock, name, proxyConfiguration);
    REQUIRE(again.start());
}

TEST_CASE_METHOD(TestProxy,
                 "Shutdown of the context ends the proxy and stop returns at once",
                 "[Proxy][testContextShutdown]")
{
    // the context shuts down under the running proxy
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::PULL, Definitions::SocketType::PUSH, false);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());
    Proxy::ProxyStatistics proxyStatistics;
    REQUIRE(proxy.getStatistics(proxyStatistics));
    context->shutdown();
    REQUIRE(TestSupport::waitFor([&proxy]() { return !proxy.getRunning(); }));

    // the commands fail at once (the control socket has nobody to talk to)
    REQUIRE_FALSE(proxy.getStatistics(proxyStatistics));
    proxy.stop();
    REQUIRE_FALSE(proxy.getRunning());
}

TEST_CASE_METHOD(TestProxy,
                 "The commands belong to the thread that sent the first one",
                 "[Proxy][testThreadRules]")
{
    // this thread sends the first command and so owns the control socket
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::PULL, Definitions::SocketType::PUSH, false);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());
    Proxy::ProxyStatistics proxyStatistics;
    REQUIRE(proxy.getStatistics(proxyStatistics));

    // another thread is refused by every command and by stop
    bool paused = true;
    bool resumed = true;
    bool counted = true;
    bool stillRunning = false;
    std::thread otherThread([&proxy, &paused, &resumed, &counted, &stillRunning]() {
        Proxy::ProxyStatistics otherStatistics;
        paused = proxy.pause();
        resumed = proxy.resume();
        counted = proxy.getStatistics(otherStatistics);
        proxy.stop();
        stillRunning = proxy.getRunning();
    });
    otherThread.join();
    REQUIRE_FALSE(paused);
    REQUIRE_FALSE(resumed);
    REQUIRE_FALSE(counted);
    REQUIRE(stillRunning);
    REQUIRE_FALSE(proxy.getPaused());

    // the owner thread works as before and stops it
    REQUIRE(proxy.pause());
    REQUIRE(proxy.resume());
    REQUIRE(proxy.getStatistics(proxyStatistics));
    proxy.stop();
    REQUIRE_FALSE(proxy.getRunning());
}

TEST_CASE_METHOD(TestProxy,
                 "The endpoint getters can be read from another thread while the proxy runs",
                 "[Proxy][testEndpointThread]")
{
    // streamer on a port of the system
    Proxy::ProxyConfiguration proxyConfiguration;
    proxyConfiguration.frontendSocketType = Definitions::SocketType::PULL;
    proxyConfiguration.frontendEndpoint = TestSupport::getWildcardEndpoint();
    proxyConfiguration.backendSocketType = Definitions::SocketType::PUSH;
    proxyConfiguration.backendEndpoint = TestSupport::getWildcardEndpoint();
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());

    // another thread reads the endpoints (the getters hold their mutex)
    std::string frontendEndpoint;
    std::string backendEndpoint;
    bool paused = true;
    std::thread otherThread([&proxy, &frontendEndpoint, &backendEndpoint, &paused]() {
        frontendEndpoint = proxy.getFrontendEndpoint();
        backendEndpoint = proxy.getBackendEndpoint();
        paused = proxy.getPaused();
    });
    otherThread.join();
    REQUIRE(frontendEndpoint.find("tcp://127.0.0.1:") == static_cast<size_t>(0));
    REQUIRE(backendEndpoint.find("tcp://127.0.0.1:") == static_cast<size_t>(0));
    REQUIRE_FALSE(paused);
}

TEST_CASE_METHOD(TestProxy,
                 "Five hundred messages pass in order and the counters add up",
                 "[Proxy][testManyMessages]")
{
    // streamer where the producer runs ahead of the proxy and the worker
    const Proxy::ProxyConfiguration proxyConfiguration
        = getConfiguration(Definitions::SocketType::PULL, Definitions::SocketType::PUSH, false);
    Proxy::Proxy proxy(*context, mockClock, getName(), proxyConfiguration);
    REQUIRE(proxy.start());
    std::unique_ptr<Socket::Socket> producer = connectSocket("producer",
                                                             Definitions::SocketType::PUSH,
                                                             proxyConfiguration.frontendEndpoint);
    std::unique_ptr<Socket::Socket> worker = connectSocket("worker",
                                                           Definitions::SocketType::PULL,
                                                           proxyConfiguration.backendEndpoint);
    static constexpr size_t messageCount = 500;
    size_t receivedCount = 0;
    size_t sentCount = 0;
    REQUIRE(TestSupport::waitFor([&producer, &worker, &sentCount, &receivedCount]() {
        std::vector<zmq::message_t> frames;
        while (sentCount < messageCount
               && sendTexts(*producer, {"message " + std::to_string(sentCount)})) {
            ++sentCount;
        }
        while (worker->receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            REQUIRE(frames.at(0).to_string() == "message " + std::to_string(receivedCount));
            ++receivedCount;
        }
        return receivedCount == messageCount;
    }));
    const Proxy::ProxyStatistics proxyStatistics = getStatistics(proxy);
    REQUIRE(proxyStatistics.frontendReceivedMessageCount == static_cast<uint64_t>(messageCount));
    REQUIRE(proxyStatistics.backendSentMessageCount == static_cast<uint64_t>(messageCount));
    REQUIRE(proxyStatistics.frontendReceivedByteCount == proxyStatistics.backendSentByteCount);
}
