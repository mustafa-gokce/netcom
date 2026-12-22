#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zmq.hpp>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../apps/fleet/include/WebRelay.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestWebRelay
{
public:
    /*
     * Web relay test fixture: a manual XPUB that plays the proxy and sends every topic to every subscriber.
     * SUB sockets on ws:// play the browsers with the ZWS2.0/NULL subprotocol of a libzmq client.
     */
    TestWebRelay()
        : hostClock()
        , context(nullptr)
        , upstreamEndpoint(TestSupport::getUniqueInprocEndpoint("web-upstream"))
        , upstreamSocket(nullptr)
        , subscriptionTexts()
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize the XPUB that plays the proxy, it applies a subscription of everything itself
        this->upstreamSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::XPUB, "test-upstream"));
        SocketOptions::SocketOptions socketOptions;
        socketOptions.xpubManual = true;
        REQUIRE(this->upstreamSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->upstreamSocket->bind(this->upstreamEndpoint)
                == Definitions::SocketStatusType::BOUND);
    }
    ~TestWebRelay()
    {
        // close the sockets before the context
        this->upstreamSocket.reset(nullptr);

        // close context after every socket of the test
        this->context.reset(nullptr);
    }

    /*
     * Create a relay of the upstream XPUB on a WebSocket wildcard port with the prefixes and the bounds.
     */
    [[nodiscard]] std::unique_ptr<WebRelay::WebRelay> createWebRelay(
        const std::vector<std::string> &publicPrefixes,
        const size_t maximumFrameSize,
        const size_t maximumConnectionCount)
    {
        // configuration of the test
        WebRelay::WebRelayConfiguration webRelayConfiguration;
        webRelayConfiguration.upstreamEndpoint = this->upstreamEndpoint;
        webRelayConfiguration.webEndpoint = std::string(Definitions::WS_ENDPOINT_PREFIX)
                                            + std::string(Settings::LOOPBACK_ADDRESS) + ":"
                                            + std::string(Definitions::WILDCARD_PORT)
                                            + std::string(Settings::FLEET_WEB_PATH);
        webRelayConfiguration.publicPrefixes = publicPrefixes;
        webRelayConfiguration.maximumFrameSize = maximumFrameSize;
        webRelayConfiguration.maximumConnectionCount = maximumConnectionCount;

        // expose the object under test to its owner
        return std::unique_ptr<WebRelay::WebRelay>(
            new WebRelay::WebRelay(*this->context, this->hostClock, "web", webRelayConfiguration));
    }

    /*
     * Wait until the relay subscribed upstream with the number of prefixes, and apply a subscription of everything.
     */
    [[nodiscard]] bool waitForUpstreamSubscriptions(const size_t count)
    {
        // read the subscription messages, the first byte is 1 for a subscription
        const bool subscribed = TestSupport::waitFor([this, count]() {
            std::vector<zmq::message_t> frames;
            while (this->upstreamSocket->receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                const std::string text = frames.at(0).to_string();
                this->subscriptionTexts.push_back(text.at(0) == '\x01' ? "+" + text.substr(1)
                                                                       : "-" + text.substr(1));
            }
            return this->subscriptionTexts.size() >= count;
        });

        // the manual XPUB sends every topic to the relay, so the relay filters itself
        return subscribed
               && this->upstreamSocket->subscribe("") == Definitions::SocketStatusType::OPENED;
    }

    /*
     * Open a SUB of every topic on the WebSocket endpoint of the relay.
     */
    [[nodiscard]] std::unique_ptr<Socket::Socket> openBrowser(const std::string &webEndpoint,
                                                              std::string_view name)
    {
        // a SUB of libzmq over ws:// stands in for a browser
        std::unique_ptr<Socket::Socket> browserSocket(
            new Socket::Socket(*this->context, Definitions::SocketType::SUB, name));
        REQUIRE(browserSocket->open(SocketOptions::SocketOptions())
                == Definitions::SocketStatusType::OPENED);
        REQUIRE(browserSocket->connect(webEndpoint) == Definitions::SocketStatusType::CONNECTED);
        REQUIRE(browserSocket->subscribe("") == Definitions::SocketStatusType::OPENED);
        return browserSocket;
    }

    /*
     * Publish a temperature sample of a topic upstream with a body of the extra size, sent again at every call.
     */
    void publishSample(const std::string &topic, const uint64_t sequence, const size_t extraSize)
    {
        // a sample with padding bytes after it, the relay never decodes the body
        FleetMessages::SampleValue sampleValue;
        sampleValue.sensorKindType = FleetDefinitions::SensorKindType::TEMPERATURE;
        sampleValue.sampleTime = StartWallTime;
        sampleValue.value = 21.5;
        const FleetMessages::Sample sample(sampleValue);
        REQUIRE(sample.getValid());
        std::vector<uint8_t> body = sample.getBytes();
        body.resize(body.size() + extraSize, 0);
        const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                              FleetDefinitions::FleetMessageType::SAMPLE),
                                          sequence,
                                          StartWallTime,
                                          body);
        REQUIRE(envelope.getValid());

        // topic frame and envelope frame
        std::vector<zmq::message_t> frames;
        frames.emplace_back(topic.data(), topic.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(this->upstreamSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Read the topics that wait on a browser.
     */
    [[nodiscard]] static std::vector<std::string> readTopics(Socket::Socket &browserSocket)
    {
        // the first frame of a publication is its topic
        std::vector<std::string> topics;
        std::vector<zmq::message_t> frames;
        while (browserSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            topics.push_back(frames.at(0).to_string());
        }
        return topics;
    }

    // delete copy and move operators
    TestWebRelay(const TestWebRelay &other) = delete;
    TestWebRelay &operator=(const TestWebRelay &other) = delete;
    TestWebRelay(TestWebRelay &&other) noexcept = delete;
    TestWebRelay &operator=(TestWebRelay &&other) noexcept = delete;

protected:
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms; // wall time of the samples

protected:
    HostClock::HostClock hostClock;                 // clock of the relay
    std::unique_ptr<Context::Context> context;      // context of the test
    const std::string upstreamEndpoint;             // inproc endpoint of the upstream XPUB
    std::unique_ptr<Socket::Socket> upstreamSocket; // manual XPUB that plays the proxy
    std::vector<std::string> subscriptionTexts;     // subscriptions upstream, + or - and the prefix
};

TEST_CASE_METHOD(TestWebRelay,
                 "Relay subscribes to the public prefixes and relays no other topic",
                 "[WebRelay][testPrefixes]")
{
    // initialize the relay of two public sites
    std::unique_ptr<WebRelay::WebRelay> webRelay
        = createWebRelay({"site1.", "site3."},
                         FleetSettings::WEB_MAXIMUM_FRAME_SIZE,
                         FleetSettings::WEB_MAXIMUM_CONNECTION_COUNT);
    REQUIRE(webRelay->start());
    REQUIRE(Endpoint::isWebSocketEndpoint(webRelay->getWebEndpoint()));

    // the relay asks the proxy for the public prefixes and nothing else
    REQUIRE(waitForUpstreamSubscriptions(2));
    REQUIRE(subscriptionTexts == std::vector<std::string>({"+site1.", "+site3."}));

    // a browser of every topic gets the public one only
    std::unique_ptr<Socket::Socket> browserSocket = openBrowser(webRelay->getWebEndpoint(),
                                                                "browser");
    std::vector<std::string> topics;
    uint64_t sequence = 0;
    REQUIRE(TestSupport::waitFor([this, &browserSocket, &topics, &sequence]() {
        ++sequence;
        publishSample("site2.dev0001.temp", sequence, 0);
        publishSample("site1.dev0001.temp", sequence, 0);
        const std::vector<std::string> newTopics = readTopics(*browserSocket);
        topics.insert(topics.end(), newTopics.cbegin(), newTopics.cend());
        return !topics.empty();
    }));
    REQUIRE(std::all_of(topics.cbegin(), topics.cend(), [](const std::string &topic) {
        return topic == "site1.dev0001.temp";
    }));

    // the SUB of the relay dropped every private topic itself, so the relay received the public ones only
    REQUIRE(TestSupport::waitFor([&webRelay, &sequence]() {
        return webRelay->getWebRelayStatistics().relayedCount == sequence;
    }));
    const WebRelay::WebRelayStatistics webRelayStatistics = webRelay->getWebRelayStatistics();
    REQUIRE(webRelayStatistics.receivedCount == sequence);
    REQUIRE(webRelayStatistics.oversizeCount == static_cast<uint64_t>(0));
    REQUIRE(webRelayStatistics.droppedCount == static_cast<uint64_t>(0));
    REQUIRE(webRelayStatistics.subscriptionCount >= static_cast<uint64_t>(1));
    REQUIRE(webRelayStatistics.connectionCount == static_cast<uint64_t>(1));

    // close
    browserSocket->close();
    webRelay->stop();
}

TEST_CASE_METHOD(TestWebRelay,
                 "Relay counts a publication above the frame size cap and does not relay it",
                 "[WebRelay][testFrameCap]")
{
    // initialize the relay with a cap that a sample fits and a padded sample does not
    static constexpr size_t maximumFrameSize = 128;
    std::unique_ptr<WebRelay::WebRelay> webRelay
        = createWebRelay({"site1."}, maximumFrameSize, FleetSettings::WEB_MAXIMUM_CONNECTION_COUNT);
    REQUIRE(webRelay->start());
    REQUIRE(waitForUpstreamSubscriptions(1));

    // the browser gets the small sample, the large one of another device never arrives
    std::unique_ptr<Socket::Socket> browserSocket = openBrowser(webRelay->getWebEndpoint(),
                                                                "browser");
    std::vector<std::string> topics;
    uint64_t sequence = 0;
    REQUIRE(TestSupport::waitFor([this, &browserSocket, &topics, &sequence]() {
        ++sequence;
        publishSample("site1.dev0002.temp", sequence, maximumFrameSize);
        publishSample("site1.dev0001.temp", sequence, 0);
        const std::vector<std::string> newTopics = readTopics(*browserSocket);
        topics.insert(topics.end(), newTopics.cbegin(), newTopics.cend());
        return !topics.empty();
    }));
    REQUIRE(std::all_of(topics.cbegin(), topics.cend(), [](const std::string &topic) {
        return topic == "site1.dev0001.temp";
    }));

    // every large sample was counted, every small one relayed
    REQUIRE(TestSupport::waitFor([&webRelay, &sequence]() {
        return webRelay->getWebRelayStatistics().relayedCount == sequence;
    }));
    const WebRelay::WebRelayStatistics webRelayStatistics = webRelay->getWebRelayStatistics();
    REQUIRE(webRelayStatistics.oversizeCount == sequence);
    REQUIRE(webRelayStatistics.receivedCount == 2 * sequence);

    // close
    browserSocket->close();
    webRelay->stop();
}

TEST_CASE_METHOD(TestWebRelay,
                 "Relay shuts down a connection above the limit and keeps serving the others",
                 "[WebRelay][testConnectionLimit]")
{
    // the relay shuts no connection down on Windows
    if (NETCOM_TEST_EXPECTED_CONNECTION_LIMIT == 0) {
        SKIP("libzmq 4.3.5 aborts on Windows when it uses a socket that was shut down");
    }

    // initialize the relay of one browser
    std::unique_ptr<WebRelay::WebRelay> webRelay
        = createWebRelay({"site1."}, FleetSettings::WEB_MAXIMUM_FRAME_SIZE, 1);
    REQUIRE(webRelay->start());
    REQUIRE(waitForUpstreamSubscriptions(1));

    // the first browser gets the samples
    std::unique_ptr<Socket::Socket> firstBrowserSocket = openBrowser(webRelay->getWebEndpoint(),
                                                                     "first-browser");
    uint64_t sequence = 0;
    REQUIRE(TestSupport::waitFor([this, &firstBrowserSocket, &sequence]() {
        ++sequence;
        publishSample("site1.dev0001.temp", sequence, 0);
        return !readTopics(*firstBrowserSocket).empty();
    }));

    // the second browser is shut down at every attempt and gets nothing
    std::unique_ptr<Socket::Socket> secondBrowserSocket = openBrowser(webRelay->getWebEndpoint(),
                                                                      "second-browser");
    REQUIRE(TestSupport::waitFor(
        [&webRelay]() { return webRelay->getWebRelayStatistics().refusedCount >= 2; }));
    size_t firstCount = 0;
    size_t secondCount = 0;
    for (size_t round = 0; round < 10; ++round) {
        ++sequence;
        publishSample("site1.dev0001.temp", sequence, 0);
        std::this_thread::sleep_for(Settings::POLL_PERIOD_MSEC);
        firstCount += readTopics(*firstBrowserSocket).size();
        secondCount += readTopics(*secondBrowserSocket).size();
    }
    REQUIRE(firstCount > static_cast<size_t>(0));
    REQUIRE(secondCount == static_cast<size_t>(0));

    // the first browser holds the one place, the refused ones gave theirs back
    REQUIRE(TestSupport::waitFor(
        [&webRelay]() { return webRelay->getWebRelayStatistics().connectionCount <= 2; }));
    const WebRelay::WebRelayStatistics webRelayStatistics = webRelay->getWebRelayStatistics();
    REQUIRE(webRelayStatistics.acceptedCount >= webRelayStatistics.refusedCount + 1);

    // close
    secondBrowserSocket->close();
    firstBrowserSocket->close();
    webRelay->stop();
}

TEST_CASE_METHOD(TestWebRelay,
                 "Message of a browser above the subscription size ends its connection",
                 "[WebRelay][testSubscriptionSize]")
{
    // initialize the relay
    std::unique_ptr<WebRelay::WebRelay> webRelay
        = createWebRelay({"site1."},
                         FleetSettings::WEB_MAXIMUM_FRAME_SIZE,
                         FleetSettings::WEB_MAXIMUM_CONNECTION_COUNT);
    REQUIRE(webRelay->start());
    REQUIRE(waitForUpstreamSubscriptions(1));

    // a prefix that makes the subscription one byte longer than the limit, with its leading byte
    std::unique_ptr<Socket::Socket> browserSocket(
        new Socket::Socket(*context, Definitions::SocketType::SUB, "browser"));
    REQUIRE(browserSocket->open(SocketOptions::SocketOptions())
            == Definitions::SocketStatusType::OPENED);
    REQUIRE(browserSocket->connect(webRelay->getWebEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(browserSocket->subscribe(std::string(FleetSettings::WEB_MAXIMUM_SUBSCRIPTION_SIZE, 's'))
            == Definitions::SocketStatusType::OPENED);

    // libzmq ends the connection at the message, the relay never reads the subscription
    REQUIRE(TestSupport::waitFor([&webRelay]() {
        const WebRelay::WebRelayStatistics webRelayStatistics = webRelay->getWebRelayStatistics();
        return webRelayStatistics.connectionCount < webRelayStatistics.acceptedCount;
    }));
    REQUIRE(webRelay->getWebRelayStatistics().subscriptionCount == static_cast<uint64_t>(0));

    // close
    browserSocket->close();
    webRelay->stop();
}

TEST_CASE_METHOD(TestWebRelay,
                 "Relay without a public prefix does not start",
                 "[WebRelay][testConfiguration]")
{
    // no prefix, no frame size and no connection each fail the start
    std::unique_ptr<WebRelay::WebRelay> webRelay
        = createWebRelay({},
                         FleetSettings::WEB_MAXIMUM_FRAME_SIZE,
                         FleetSettings::WEB_MAXIMUM_CONNECTION_COUNT);
    REQUIRE_FALSE(webRelay->start());
    REQUIRE(webRelay->getWebEndpoint().empty());
    webRelay = createWebRelay({"site1."}, 0, FleetSettings::WEB_MAXIMUM_CONNECTION_COUNT);
    REQUIRE_FALSE(webRelay->start());
    webRelay = createWebRelay({"site1."}, FleetSettings::WEB_MAXIMUM_FRAME_SIZE, 0);
    REQUIRE_FALSE(webRelay->start());
}
