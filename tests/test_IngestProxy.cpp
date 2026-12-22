#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../apps/fleet/include/IngestProxy.h"
#include "../apps/fleet/include/TopicAccessTable.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"
#include "../security/include/AccessPolicy.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/ZapHandler.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestIngestProxy
{
public:
    /*
     * Ingest proxy test fixture: a proxy on inproc endpoints, sockets for the devices and the consumers.
     * The ACL tests run on TCP with CURVE and a ZAP handler, an inproc connection has no User-Id.
     */
    TestIngestProxy()
        : mockClock(StartTime, StartWallTime)
        , context(nullptr)
        , ingestEndpoint(TestSupport::getUniqueInprocEndpoint("ingestproxy-ingest"))
        , publicEndpoint(TestSupport::getUniqueInprocEndpoint("ingestproxy-public"))
        , alerterEndpoint(TestSupport::getUniqueInprocEndpoint("ingestproxy-alerter"))
        , ingestProxyConfiguration()
        , proxyKeys()
        , accessPolicy()
        , zapHandler(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // the proxy listens on the inproc endpoints of the test
        this->ingestProxyConfiguration.ingestEndpoint = this->ingestEndpoint;
        this->ingestProxyConfiguration.publicEndpoint = this->publicEndpoint;
        this->ingestProxyConfiguration.alerterEndpoint = this->alerterEndpoint;
    }
    ~TestIngestProxy()
    {
        // close the ZAP handler and then the context after every socket of the test
        this->zapHandler.reset(nullptr);
        this->context.reset(nullptr);
    }

    /*
     * Create a proxy of the configuration of the test.
     */
    [[nodiscard]] std::unique_ptr<IngestProxy::IngestProxy> createIngestProxy()
    {
        // expose the object under test to its owner
        return std::unique_ptr<IngestProxy::IngestProxy>(
            new IngestProxy::IngestProxy(*this->context,
                                         this->mockClock,
                                         WorkerName,
                                         this->ingestProxyConfiguration));
    }

    /*
     * Start the ZAP handler with the policy of the test and move the proxy onto TCP as a CURVE server.
     * The devices connect in the device domain, the consumers in the live domain.
     */
    [[nodiscard]] bool startSecurity()
    {
        // ZAP must answer before the proxy binds
        this->zapHandler.reset(
            new ZapHandler::ZapHandler(*this->context, this->mockClock, this->accessPolicy));
        if (!this->zapHandler->start()) {
            return false;
        }

        // CURVE servers of their domains on ports of the system
        this->ingestProxyConfiguration.ingestEndpoint = TestSupport::getWildcardEndpoint();
        this->ingestProxyConfiguration.publicEndpoint = TestSupport::getWildcardEndpoint();
        this->ingestProxyConfiguration.alerterEndpoint.clear();
        this->ingestProxyConfiguration.ingestSocketOptions = this->getCurveServerOptions(
            std::string(FleetSettings::DEVICES_ZAP_DOMAIN));
        this->ingestProxyConfiguration.publicSocketOptions = this->getCurveServerOptions(
            std::string(FleetSettings::LIVE_ZAP_DOMAIN));

        // security started successfully
        return true;
    }

    /*
     * Generate a key pair and allow it in a domain under a key name, which becomes the User-Id of its connection.
     */
    [[nodiscard]] bool allowKey(const std::string &domain,
                                const std::string &keyName,
                                CurveKeyPair::CurveKeyPair &curveKeyPair)
    {
        // key pair must be generated
        if (CurveKeys::generate(curveKeyPair) != CurveKeys::KeyStatusType::VALID) {
            return false;
        }

        // the policy names the key
        this->accessPolicy.allowCurveKey(domain, keyName, curveKeyPair.publicKey);

        // key allowed successfully
        return true;
    }

    /*
     * Get the options of a CURVE server of the proxy in a domain.
     */
    [[nodiscard]] SocketOptions::SocketOptions getCurveServerOptions(const std::string &domain) const
    {
        // the server holds its secret key and asks ZAP in its domain
        SocketOptions::SocketOptions socketOptions;
        socketOptions.mechanismType = Definitions::MechanismType::CURVE;
        socketOptions.curveServer = true;
        socketOptions.curvePublicKey = this->proxyKeys.publicKey;
        socketOptions.curveSecretKey = this->proxyKeys.secretKey;
        socketOptions.zapDomain = domain;
        return socketOptions;
    }

    /*
     * Get the options of a CURVE client that pins the key of the proxy.
     */
    [[nodiscard]] SocketOptions::SocketOptions getCurveClientOptions(
        const CurveKeyPair::CurveKeyPair &clientKeys) const
    {
        // the client proves its key, the proxy proves its own
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        socketOptions.mechanismType = Definitions::MechanismType::CURVE;
        socketOptions.curvePublicKey = clientKeys.publicKey;
        socketOptions.curveSecretKey = clientKeys.secretKey;
        socketOptions.curveServerKey = this->proxyKeys.publicKey;
        return socketOptions;
    }

    /*
     * Open a peer socket and connect it, a SUB subscribes to its prefix before it connects.
     */
    [[nodiscard]] bool openPeer(Socket::Socket &peerSocket,
                                const std::string &endpoint,
                                const SocketOptions::SocketOptions &socketOptions,
                                const std::string &prefix)
    {
        // socket must open with its options
        if (peerSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED) {
            return false;
        }

        // a subscriber subscribes first
        if (peerSocket.getSocketType() == Definitions::SocketType::SUB
            && peerSocket.subscribe(prefix) != Definitions::SocketStatusType::OPENED) {
            return false;
        }

        // peer connected successfully
        return peerSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED;
    }

    /*
     * Get the frames of a sample of a device: the topic and the envelope with the sequence as its request id.
     */
    [[nodiscard]] std::vector<zmq::message_t> getSampleFrames(const std::string &topic,
                                                              const uint64_t sequence) const
    {
        // the sample of the wall time of the test
        FleetMessages::SampleValue sampleValue;
        sampleValue.sensorKindType = FleetDefinitions::SensorKindType::TEMPERATURE;
        sampleValue.sampleTime = this->mockClock.getWallTime();
        sampleValue.value = SampleTemperature;
        const FleetMessages::Sample sample(sampleValue);
        const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                              FleetDefinitions::FleetMessageType::SAMPLE),
                                          sequence,
                                          this->mockClock.getWallTime(),
                                          sample.getBytes());

        // topic frame and envelope frame
        std::vector<zmq::message_t> frames;
        frames.emplace_back(topic.data(), topic.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        return frames;
    }

    /*
     * Publish a sample of a topic with its sequence, a PUB without a matching subscription drops it.
     */
    [[nodiscard]] bool publishSample(Socket::Socket &deviceSocket,
                                     const std::string &topic,
                                     const uint64_t sequence) const
    {
        // send the sample without waiting
        std::vector<zmq::message_t> frames = this->getSampleFrames(topic, sequence);
        return deviceSocket.send(frames, true) == Definitions::SocketStatusType::SENT;
    }

    /*
     * Receive the waiting publications of a consumer and keep their topics and sequences.
     */
    void receiveSamples(Socket::Socket &consumerSocket,
                        std::vector<std::string> &topics,
                        std::vector<uint64_t> &sequences) const
    {
        // receive until the socket has no message
        std::vector<zmq::message_t> frames;
        while (consumerSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            // publication must be a topic and an envelope
            Envelope::Envelope envelope;
            if (frames.size() != 2
                || Envelope::readEnvelope(frames.at(1).data<uint8_t>(),
                                          frames.at(1).size(),
                                          envelope)
                       != Definitions::MessageStatusType::DECODED) {
                continue;
            }

            // keep the topic and the sequence
            topics.push_back(frames.at(0).to_string());
            sequences.push_back(envelope.getRequestId());
        }
    }

    /*
     * Publish samples of a topic until the consumer receives one, then the subscription has reached the device.
     * The sequence of the topic grows with every sample, the consumer is empty afterwards.
     */
    [[nodiscard]] bool waitForRoute(Socket::Socket &deviceSocket,
                                    Socket::Socket &consumerSocket,
                                    const std::string &topic,
                                    uint64_t &sequence) const
    {
        // one sample per check until one arrives
        std::vector<std::string> topics;
        std::vector<uint64_t> sequences;
        const bool routed = TestSupport::waitFor(
            [this, &deviceSocket, &consumerSocket, &topic, &sequence, &topics, &sequences]() {
                // publish the next sample and receive what arrived
                ++sequence;
                [[maybe_unused]] const bool published = this->publishSample(deviceSocket,
                                                                            topic,
                                                                            sequence);
                this->receiveSamples(consumerSocket, topics, sequences);
                return std::find(topics.cbegin(), topics.cend(), topic) != topics.cend();
            });

        // the last samples of the route must arrive too, so the consumer starts empty
        const uint64_t lastSequence = sequence;
        return routed
               && TestSupport::waitFor(
                   [this, &consumerSocket, &topics, &sequences, &lastSequence]() {
                       // receive until the last sample of the route arrived
                       this->receiveSamples(consumerSocket, topics, sequences);
                       return std::find(sequences.cbegin(), sequences.cend(), lastSequence)
                              != sequences.cend();
                   });
    }

    /*
     * Wait until an XPUB that plays a device received the subscribe of a prefix from the proxy.
     * From then on the device reaches the proxy with every publication of the prefix.
     */
    [[nodiscard]] bool waitForDeviceSubscription(Socket::Socket &deviceSocket,
                                                 const std::string &prefix) const
    {
        // the subscribe message is the byte 1 and the prefix
        const std::string subscription = std::string(1, SubscribeFlag) + prefix;
        std::vector<zmq::message_t> frames;
        return TestSupport::waitFor([&deviceSocket, &subscription, &frames]() {
            // receive until the subscribe of the prefix arrives
            while (deviceSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
                if (frames.at(0).to_string() == subscription) {
                    return true;
                }
            }
            return false;
        });
    }

    /*
     * Wait in real time until the condition holds and move the mock clock by the clock step at every check.
     * The retry delays of the proxy follow the mock clock, the reconnects of the peers follow the real time.
     */
    [[nodiscard]] bool waitForReopen(const std::function<bool()> &condition)
    {
        // check the condition every millisecond and move the clock of the retries
        return TestSupport::waitFor([this, &condition]() {
            // one step of the retry clock per check
            this->mockClock.advanceTime(ClockStep);
            return condition();
        });
    }

    // delete copy and move operators
    TestIngestProxy(const TestIngestProxy &other) = delete;
    TestIngestProxy &operator=(const TestIngestProxy &other) = delete;
    TestIngestProxy(TestIngestProxy &&other) noexcept = delete;
    TestIngestProxy &operator=(TestIngestProxy &&other) noexcept = delete;

protected:
    static constexpr std::string_view WorkerName = "proxy";        // name of the worker under test
    static constexpr std::chrono::milliseconds StartTime = 1000ms; // steady time of the start
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms;                            // wall time of the start
    static constexpr double SampleTemperature = 21.5; // value of every sample of the tests
    static constexpr size_t MessageBurstCount = 1000; // publications of a device between two waits
    static constexpr char SubscribeFlag = 1;          // first byte of a subscribe message
    static constexpr std::chrono::milliseconds ClockStep
        = 10ms; // step of the mock clock while the proxy binds its public XPUB again

protected:
    MockClock::MockClock mockClock; // clock that the test moves, read by the worker thread
    std::unique_ptr<Context::Context> context; // context of the test
    const std::string ingestEndpoint;          // inproc endpoint of the ingest socket
    const std::string publicEndpoint;          // inproc endpoint of the public socket
    const std::string alerterEndpoint;         // inproc endpoint of the alerter socket
    IngestProxy::IngestProxyConfiguration ingestProxyConfiguration; // configuration of the proxy
    CurveKeyPair::CurveKeyPair proxyKeys;               // key pair of the proxy in the ACL tests
    AccessPolicy::AccessPolicy accessPolicy;            // ZAP policy of the ACL tests
    std::unique_ptr<ZapHandler::ZapHandler> zapHandler; // ZAP handler of the ACL tests
};

TEST_CASE_METHOD(TestIngestProxy,
                 "Publications go from the XSUB to every matching subscriber of the XPUB",
                 "[IngestProxy][testForward]")
{
    // the proxy binds the endpoints of the configuration
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy = createIngestProxy();
    REQUIRE(ingestProxy->start());
    REQUIRE(ingestProxy->getIngestEndpoint() == ingestEndpoint);
    REQUIRE(ingestProxy->getPublicEndpoint() == publicEndpoint);
    REQUIRE(ingestProxy->getAlerterEndpoint() == alerterEndpoint);

    // a device that sees the subscriptions of the proxy and a consumer of each of two sites
    Socket::Socket deviceSocket(*context, Definitions::SocketType::XPUB, "device");
    Socket::Socket firstConsumerSocket(*context, Definitions::SocketType::SUB, "consumer-site1");
    Socket::Socket secondConsumerSocket(*context, Definitions::SocketType::SUB, "consumer-site2");
    REQUIRE(openPeer(deviceSocket, ingestEndpoint, SocketOptions::SocketOptions(), ""));
    REQUIRE(openPeer(firstConsumerSocket, publicEndpoint, SocketOptions::SocketOptions(), "site1."));
    REQUIRE(waitForDeviceSubscription(deviceSocket, "site1."));
    REQUIRE(
        openPeer(secondConsumerSocket, publicEndpoint, SocketOptions::SocketOptions(), "site2."));
    REQUIRE(waitForDeviceSubscription(deviceSocket, "site2."));
    const std::string firstTopic = "site1.dev0001.temp";
    const std::string secondTopic = "site2.dev0001.temp";
    uint64_t firstSequence = 0;
    uint64_t secondSequence = 0;

    // a publication of the first site arrives byte for byte at its consumer only
    ++firstSequence;
    REQUIRE(publishSample(deviceSocket, firstTopic, firstSequence));
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([&firstConsumerSocket, &frames]() {
        // consumer must receive the publication
        return firstConsumerSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    const std::vector<zmq::message_t> sentFrames = getSampleFrames(firstTopic, firstSequence);
    REQUIRE(frames.size() == sentFrames.size());
    REQUIRE(frames.at(0) == sentFrames.at(0));
    REQUIRE(frames.at(1) == sentFrames.at(1));

    // three publications of each site, every consumer receives its own site in order
    static constexpr uint64_t publicationCount = 3;
    for (uint64_t publicationIndex = 0; publicationIndex < publicationCount; ++publicationIndex) {
        ++firstSequence;
        ++secondSequence;
        REQUIRE(publishSample(deviceSocket, firstTopic, firstSequence));
        REQUIRE(publishSample(deviceSocket, secondTopic, secondSequence));
    }
    std::vector<std::string> firstTopics;
    std::vector<uint64_t> firstSequences;
    std::vector<std::string> secondTopics;
    std::vector<uint64_t> secondSequences;
    REQUIRE(TestSupport::waitFor([this,
                                  &firstConsumerSocket,
                                  &secondConsumerSocket,
                                  &firstTopics,
                                  &firstSequences,
                                  &secondTopics,
                                  &secondSequences]() {
        // receive both consumers until each has the publications of its site
        receiveSamples(firstConsumerSocket, firstTopics, firstSequences);
        receiveSamples(secondConsumerSocket, secondTopics, secondSequences);
        return firstSequences.size() >= publicationCount
               && secondSequences.size() >= publicationCount;
    }));
    REQUIRE(firstSequences
            == std::vector<uint64_t>({firstSequence - 2, firstSequence - 1, firstSequence}));
    REQUIRE(std::all_of(firstTopics.cbegin(),
                        firstTopics.cend(),
                        [&firstTopic](const std::string &topic) { return topic == firstTopic; }));
    REQUIRE(secondSequences
            == std::vector<uint64_t>({secondSequence - 2, secondSequence - 1, secondSequence}));
    REQUIRE(std::all_of(secondTopics.cbegin(),
                        secondTopics.cend(),
                        [&secondTopic](const std::string &topic) { return topic == secondTopic; }));

    // every publication of the device was forwarded, none was refused
    REQUIRE(TestSupport::waitFor([&ingestProxy, &firstSequence, &secondSequence]() {
        // counters reach every sample of the test
        return ingestProxy->getIngestStatistics().forwardedCount == firstSequence + secondSequence;
    }));
    const IngestProxy::IngestStatistics ingestStatistics = ingestProxy->getIngestStatistics();
    REQUIRE(ingestStatistics.ingestCount == ingestStatistics.forwardedCount);
    REQUIRE(ingestStatistics.malformedCount == static_cast<uint64_t>(0));
    REQUIRE(ingestStatistics.forgedCount == static_cast<uint64_t>(0));
    REQUIRE(ingestStatistics.alerterSentCount == static_cast<uint64_t>(0));
    REQUIRE(ingestStatistics.subscriptionCount == static_cast<uint64_t>(2));

    // a stopped proxy forgets its endpoints and keeps its last counters
    ingestProxy->stop();
    REQUIRE(ingestProxy->getIngestEndpoint().empty());
    REQUIRE(ingestProxy->getIngestStatistics().forwardedCount == ingestStatistics.forwardedCount);
}

TEST_CASE_METHOD(TestIngestProxy,
                 "Subscriptions flow upstream and one leaving consumer never cancels another",
                 "[IngestProxy][testSubscriptionCounting]")
{
    // an XPUB plays the device, so it reads every subscription that the proxy forwards
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy = createIngestProxy();
    REQUIRE(ingestProxy->start());
    Socket::Socket deviceSocket(*context, Definitions::SocketType::XPUB, "device");
    SocketOptions::SocketOptions deviceSocketOptions;
    deviceSocketOptions.xpubVerbose = true;
    REQUIRE(openPeer(deviceSocket, ingestEndpoint, deviceSocketOptions, ""));

    // two dashboards on the public XPUB and the alerter on its own XPUB, all of the first site
    Socket::Socket firstDashboardSocket(*context, Definitions::SocketType::SUB, "dashboard-1");
    Socket::Socket secondDashboardSocket(*context, Definitions::SocketType::SUB, "dashboard-2");
    Socket::Socket alerterSocket(*context, Definitions::SocketType::SUB, "alerter");
    REQUIRE(
        openPeer(firstDashboardSocket, publicEndpoint, SocketOptions::SocketOptions(), "site1."));
    REQUIRE(
        openPeer(secondDashboardSocket, publicEndpoint, SocketOptions::SocketOptions(), "site1."));
    REQUIRE(openPeer(alerterSocket, alerterEndpoint, SocketOptions::SocketOptions(), "site1."));

    // the proxy sees one subscribe per XPUB and forwards the prefix to the device once
    std::vector<std::string> deviceSubscriptions;
    const auto receiveSubscriptions = [&deviceSocket, &deviceSubscriptions]() {
        // keep every subscription message that reached the device
        std::vector<zmq::message_t> frames;
        while (deviceSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            deviceSubscriptions.push_back(frames.at(0).to_string());
        }
    };
    REQUIRE(TestSupport::waitFor([&ingestProxy]() {
        // both XPUBs reported their subscription
        return ingestProxy->getIngestStatistics().subscriptionCount == 2;
    }));
    REQUIRE(TestSupport::waitFor([&receiveSubscriptions, &deviceSubscriptions]() {
        // the forwarded subscription reached the device
        receiveSubscriptions();
        return !deviceSubscriptions.empty();
    }));
    receiveSubscriptions();
    REQUIRE(deviceSubscriptions == std::vector<std::string>({std::string("\x01site1.")}));

    // the dashboards leave the public XPUB, the alerter still holds the prefix
    REQUIRE(firstDashboardSocket.unsubscribe("site1.") == Definitions::SocketStatusType::OPENED);
    secondDashboardSocket.close();
    REQUIRE(TestSupport::waitFor([&ingestProxy]() {
        // the public XPUB reported its last unsubscribe
        return ingestProxy->getIngestStatistics().unsubscriptionCount == 1;
    }));
    receiveSubscriptions();
    REQUIRE(deviceSubscriptions.size() == static_cast<size_t>(1));

    // a publication of the device still reaches the alerter
    std::vector<zmq::message_t> frames = getSampleFrames("site1.dev0001.temp", 1);
    REQUIRE(deviceSocket.send(frames, true) == Definitions::SocketStatusType::SENT);
    std::vector<std::string> alerterTopics;
    std::vector<uint64_t> alerterSequences;
    REQUIRE(TestSupport::waitFor([this, &alerterSocket, &alerterTopics, &alerterSequences]() {
        // the alerter receives the publication
        receiveSamples(alerterSocket, alerterTopics, alerterSequences);
        return !alerterSequences.empty();
    }));

    // the last consumer of the prefix leaves, then the proxy cancels it at the device
    alerterSocket.close();
    REQUIRE(TestSupport::waitFor([&receiveSubscriptions, &deviceSubscriptions]() {
        // the cancel reached the device
        receiveSubscriptions();
        return deviceSubscriptions.size() == static_cast<size_t>(2);
    }));
    REQUIRE(deviceSubscriptions.back() == std::string(1, '\0') + "site1.");
    const IngestProxy::IngestStatistics ingestStatistics = ingestProxy->getIngestStatistics();
    REQUIRE(ingestStatistics.subscriptionCount == static_cast<uint64_t>(2));
    REQUIRE(ingestStatistics.unsubscriptionCount == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestIngestProxy,
                 "Messages and bytes are counted per prefix up to the maximum prefix count",
                 "[IngestProxy][testPrefixCounters]")
{
    // prefixes of two levels: the site and the device
    static constexpr size_t prefixDepth = 2;
    static constexpr size_t extraPrefixCount = 6;
    ingestProxyConfiguration.prefixDepth = prefixDepth;
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy = createIngestProxy();
    REQUIRE(ingestProxy->start());
    Socket::Socket deviceSocket(*context, Definitions::SocketType::XPUB, "device");
    Socket::Socket consumerSocket(*context, Definitions::SocketType::SUB, "consumer");
    REQUIRE(openPeer(deviceSocket, ingestEndpoint, SocketOptions::SocketOptions(), ""));
    REQUIRE(openPeer(consumerSocket, publicEndpoint, SocketOptions::SocketOptions(), ""));
    REQUIRE(waitForDeviceSubscription(deviceSocket, ""));

    // every byte of every frame of the first device counts under its device prefix
    static constexpr uint64_t firstPublicationCount = 3;
    const std::string firstTopic
        = FleetDefinitions::getTopic(FleetDefinitions::getDeviceName(1, 1),
                                     FleetDefinitions::SensorKindType::TEMPERATURE);
    uint64_t firstSequence = 0;
    while (firstSequence < firstPublicationCount) {
        ++firstSequence;
        REQUIRE(publishSample(deviceSocket, firstTopic, firstSequence));
    }
    REQUIRE(TestSupport::waitFor([&ingestProxy, &firstSequence]() {
        // counters reach the samples of the route
        return ingestProxy->getIngestStatistics().ingestCount == firstSequence;
    }));
    uint64_t firstByteCount = 0;
    for (uint64_t sequence = 1; sequence <= firstSequence; ++sequence) {
        const std::vector<zmq::message_t> frames = getSampleFrames(firstTopic, sequence);
        firstByteCount += frames.at(0).size() + frames.at(1).size();
    }
    std::map<std::string, IngestProxy::PrefixCounter> prefixCounters = ingestProxy
                                                                           ->getPrefixCounters();
    REQUIRE(prefixCounters.size() == static_cast<size_t>(1));
    REQUIRE(prefixCounters.begin()->first == "site1.dev0001.");
    REQUIRE(prefixCounters.begin()->second.messageCount == firstSequence);
    REQUIRE(prefixCounters.begin()->second.byteCount == firstByteCount);
    REQUIRE(ingestProxy->getIngestStatistics().ingestByteCount == firstByteCount);

    // one sample of more devices than the proxy counts, sent in bursts the queues hold
    static constexpr size_t deviceCount = FleetSettings::MAXIMUM_PREFIX_COUNTER_COUNT
                                          + extraPrefixCount;
    for (size_t deviceIndex = 1; deviceIndex < deviceCount; ++deviceIndex) {
        const std::string deviceName = FleetDefinitions::getDeviceName(deviceIndex / 1000 + 1,
                                                                       deviceIndex % 1000 + 1);
        REQUIRE(publishSample(deviceSocket,
                              FleetDefinitions::getTopic(deviceName,
                                                         FleetDefinitions::SensorKindType::VOLTAGE),
                              1));
        if (deviceIndex % MessageBurstCount == 0) {
            REQUIRE(TestSupport::waitFor([&ingestProxy, &firstSequence, &deviceIndex]() {
                // the proxy read the burst
                return ingestProxy->getIngestStatistics().ingestCount
                       == firstSequence + deviceIndex;
            }));
        }
    }
    REQUIRE(TestSupport::waitFor([&ingestProxy, &firstSequence]() {
        // the proxy read every sample
        return ingestProxy->getIngestStatistics().ingestCount == firstSequence + deviceCount - 1;
    }));

    // the counted prefixes stop at the maximum, the other messages are counted together
    const IngestProxy::IngestStatistics ingestStatistics = ingestProxy->getIngestStatistics();
    prefixCounters = ingestProxy->getPrefixCounters();
    REQUIRE(ingestStatistics.prefixCount == FleetSettings::MAXIMUM_PREFIX_COUNTER_COUNT);
    REQUIRE(prefixCounters.size() == FleetSettings::MAXIMUM_PREFIX_COUNTER_COUNT);
    REQUIRE(ingestStatistics.otherPrefixCount == extraPrefixCount);
    REQUIRE(prefixCounters.at("site1.dev0001.").messageCount == firstSequence);

    // a counted prefix goes on counting while new ones do not
    ++firstSequence;
    REQUIRE(publishSample(deviceSocket, firstTopic, firstSequence));
    REQUIRE(publishSample(deviceSocket, "site9.dev0999.temp", 1));
    REQUIRE(TestSupport::waitFor([&ingestProxy, &firstSequence]() {
        // the first device counts one more sample
        return ingestProxy->getPrefixCounters().at("site1.dev0001.").messageCount == firstSequence;
    }));
    REQUIRE(TestSupport::waitFor([&ingestProxy]() {
        // the new prefix counts with the others
        return ingestProxy->getIngestStatistics().otherPrefixCount == extraPrefixCount + 1;
    }));
}

TEST_CASE_METHOD(TestIngestProxy,
                 "A slow public subscriber drops at its high water mark, the fast one does not",
                 "[IngestProxy][testPublicDrops]")
{
    // a fast dashboard reads at once, a slow one holds a small queue and reads only at the end
    static constexpr int slowReceiveHighWaterMark = 100;
    const uint64_t publicationCount = FleetSettings::PUBLIC_SEND_HIGH_WATER_MARK
                                      + slowReceiveHighWaterMark + 2 * MessageBurstCount;
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy = createIngestProxy();
    REQUIRE(ingestProxy->start());
    Socket::Socket deviceSocket(*context, Definitions::SocketType::XPUB, "device");
    Socket::Socket fastSocket(*context, Definitions::SocketType::SUB, "fast");
    Socket::Socket slowSocket(*context, Definitions::SocketType::SUB, "slow");
    SocketOptions::SocketOptions slowSocketOptions;
    slowSocketOptions.receiveHighWaterMark = slowReceiveHighWaterMark;
    REQUIRE(openPeer(deviceSocket, ingestEndpoint, SocketOptions::SocketOptions(), ""));
    REQUIRE(openPeer(fastSocket, publicEndpoint, SocketOptions::SocketOptions(), "site1."));
    REQUIRE(openPeer(slowSocket, publicEndpoint, slowSocketOptions, "site1."));
    REQUIRE(waitForDeviceSubscription(deviceSocket, "site1."));
    const std::string topic = "site1.dev0001.temp";
    uint64_t sequence = 0;
    REQUIRE(TestSupport::waitFor([&ingestProxy]() {
        // the public XPUB reported the prefix once for both dashboards
        return ingestProxy->getIngestStatistics().subscriptionCount == 1;
    }));

    // publish in bursts, the fast dashboard reads every burst before the next one
    const uint64_t firstSequence = sequence + 1;
    std::vector<std::string> fastTopics;
    std::vector<uint64_t> fastSequences;
    while (sequence < firstSequence + publicationCount - 1) {
        ++sequence;
        REQUIRE(publishSample(deviceSocket, topic, sequence));
        if (sequence % MessageBurstCount == 0) {
            REQUIRE(
                TestSupport::waitFor([this, &fastSocket, &fastTopics, &fastSequences, &sequence]() {
                    // the fast dashboard caught up
                    receiveSamples(fastSocket, fastTopics, fastSequences);
                    return !fastSequences.empty() && fastSequences.back() == sequence;
                }));
        }
    }
    REQUIRE(TestSupport::waitFor([this, &fastSocket, &fastTopics, &fastSequences, &sequence]() {
        // the fast dashboard has the last publication
        receiveSamples(fastSocket, fastTopics, fastSequences);
        return !fastSequences.empty() && fastSequences.back() == sequence;
    }));

    // the fast dashboard got every publication in order
    std::vector<uint64_t> expectedSequences;
    for (uint64_t expectedSequence = firstSequence; expectedSequence <= sequence;
         ++expectedSequence) {
        expectedSequences.push_back(expectedSequence);
    }
    std::vector<uint64_t>::const_iterator firstFastSequence = std::find(fastSequences.cbegin(),
                                                                        fastSequences.cend(),
                                                                        firstSequence);
    REQUIRE_FALSE(firstFastSequence == fastSequences.cend());
    REQUIRE(std::vector<uint64_t>(firstFastSequence, fastSequences.cend()) == expectedSequences);

    // the slow dashboard held its queue and lost the rest, one more publication shows the gap
    std::vector<std::string> slowTopics;
    std::vector<uint64_t> slowSequences;
    receiveSamples(slowSocket, slowTopics, slowSequences);
    ++sequence;
    REQUIRE(publishSample(deviceSocket, topic, sequence));
    REQUIRE(TestSupport::waitFor([this, &slowSocket, &slowTopics, &slowSequences, &sequence]() {
        // the slow dashboard receives the last publication
        receiveSamples(slowSocket, slowTopics, slowSequences);
        return !slowSequences.empty() && slowSequences.back() == sequence;
    }));
    const std::vector<uint64_t>::const_iterator firstSlowSequence
        = std::find_if(slowSequences.cbegin(),
                       slowSequences.cend(),
                       [&firstSequence](const uint64_t slowSequence) {
                           return slowSequence >= firstSequence;
                       });
    const uint64_t slowReceivedCount = static_cast<uint64_t>(slowSequences.cend()
                                                             - firstSlowSequence);
    CAPTURE(slowReceivedCount);
    REQUIRE(slowReceivedCount < publicationCount);
    REQUIRE(std::is_sorted(slowSequences.cbegin(), slowSequences.cend()));
    REQUIRE(std::adjacent_find(slowSequences.cbegin(), slowSequences.cend())
            == slowSequences.cend());
}

TEST_CASE_METHOD(TestIngestProxy,
                 "The alerter XPUB keeps refused sends in its queue and sends them later",
                 "[IngestProxy][testAlerterNodrop]")
{
    // an alerter that does not read lets its XPUB refuse, the queue of the proxy takes the rest
    static constexpr int alerterReceiveHighWaterMark = 1;
    static constexpr uint64_t queuedCount = FleetSettings::MAXIMUM_ALERTER_PENDING_COUNT / 2;
    static constexpr uint64_t publicationCount = static_cast<uint64_t>(
                                                     FleetSettings::ALERTER_SEND_HIGH_WATER_MARK)
                                                 + alerterReceiveHighWaterMark + queuedCount;
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy = createIngestProxy();
    REQUIRE(ingestProxy->start());
    Socket::Socket deviceSocket(*context, Definitions::SocketType::XPUB, "device");
    Socket::Socket alerterSocket(*context, Definitions::SocketType::SUB, "alerter");
    SocketOptions::SocketOptions deviceSocketOptions;
    deviceSocketOptions.sendHighWaterMark = 0;
    SocketOptions::SocketOptions alerterSocketOptions;
    alerterSocketOptions.receiveHighWaterMark = alerterReceiveHighWaterMark;
    REQUIRE(openPeer(deviceSocket, ingestEndpoint, deviceSocketOptions, ""));
    REQUIRE(openPeer(alerterSocket, alerterEndpoint, alerterSocketOptions, "site1."));
    REQUIRE(waitForDeviceSubscription(deviceSocket, "site1."));
    const std::string topic = "site1.dev0001.temp";
    uint64_t sequence = 0;

    // publish more than the XPUB holds without a reader
    static constexpr uint64_t lastSequence = publicationCount;
    while (sequence < lastSequence) {
        ++sequence;
        REQUIRE(publishSample(deviceSocket, topic, sequence));
    }
    REQUIRE(TestSupport::waitFor([&ingestProxy]() {
        // the proxy read every publication
        return ingestProxy->getIngestStatistics().ingestCount == lastSequence;
    }));
    const IngestProxy::IngestStatistics blockedStatistics = ingestProxy->getIngestStatistics();
    CAPTURE(blockedStatistics.alerterPendingCount);
    REQUIRE(blockedStatistics.alerterPendingCount > static_cast<uint64_t>(0));
    REQUIRE(blockedStatistics.alerterDroppedCount == static_cast<uint64_t>(0));

    // the alerter reads every publication in its order, the queue empties
    std::vector<std::string> alerterTopics;
    std::vector<uint64_t> alerterSequences;
    REQUIRE(TestSupport::waitFor([this, &alerterSocket, &alerterTopics, &alerterSequences]() {
        // the alerter caught up with the last publication
        receiveSamples(alerterSocket, alerterTopics, alerterSequences);
        return !alerterSequences.empty() && alerterSequences.back() == lastSequence;
    }));
    REQUIRE(alerterSequences.size() == publicationCount);
    REQUIRE(alerterSequences.front() == static_cast<uint64_t>(1));
    REQUIRE(std::adjacent_find(alerterSequences.cbegin(),
                               alerterSequences.cend(),
                               [](const uint64_t sequence, const uint64_t nextSequence) {
                                   // every sequence must follow its predecessor
                                   return nextSequence != sequence + 1;
                               })
            == alerterSequences.cend());
    REQUIRE(TestSupport::waitFor([&ingestProxy]() {
        // the queue is empty again
        return ingestProxy->getIngestStatistics().alerterPendingCount == 0;
    }));
    const IngestProxy::IngestStatistics ingestStatistics = ingestProxy->getIngestStatistics();
    REQUIRE(ingestStatistics.alerterDroppedCount == static_cast<uint64_t>(0));
    REQUIRE(ingestStatistics.alerterSentCount == lastSequence);
}

TEST_CASE_METHOD(TestIngestProxy,
                 "A full alerter queue drops and counts",
                 "[IngestProxy][testAlerterQueueFull]")
{
    // publish more than the XPUB and the full queue hold together
    static constexpr int alerterReceiveHighWaterMark = 1;
    static constexpr uint64_t overflowCount = 1000;
    static constexpr uint64_t publicationCount = static_cast<uint64_t>(
                                                     FleetSettings::ALERTER_SEND_HIGH_WATER_MARK)
                                                 + alerterReceiveHighWaterMark
                                                 + FleetSettings::MAXIMUM_ALERTER_PENDING_COUNT
                                                 + overflowCount;
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy = createIngestProxy();
    REQUIRE(ingestProxy->start());
    Socket::Socket deviceSocket(*context, Definitions::SocketType::XPUB, "device");
    Socket::Socket alerterSocket(*context, Definitions::SocketType::SUB, "alerter");
    SocketOptions::SocketOptions deviceSocketOptions;
    deviceSocketOptions.sendHighWaterMark = 0;
    SocketOptions::SocketOptions alerterSocketOptions;
    alerterSocketOptions.receiveHighWaterMark = alerterReceiveHighWaterMark;
    REQUIRE(openPeer(deviceSocket, ingestEndpoint, deviceSocketOptions, ""));
    REQUIRE(openPeer(alerterSocket, alerterEndpoint, alerterSocketOptions, "site1."));
    REQUIRE(waitForDeviceSubscription(deviceSocket, "site1."));
    const std::string topic = "site1.dev0001.temp";
    uint64_t sequence = 0;
    static constexpr uint64_t lastSequence = publicationCount;
    while (sequence < lastSequence) {
        ++sequence;
        REQUIRE(publishSample(deviceSocket, topic, sequence));
    }
    REQUIRE(TestSupport::waitFor([&ingestProxy]() {
        // the proxy read every publication
        return ingestProxy->getIngestStatistics().ingestCount == lastSequence;
    }));

    // the queue is full and the newest publications were dropped and counted
    const IngestProxy::IngestStatistics fullStatistics = ingestProxy->getIngestStatistics();
    CAPTURE(fullStatistics.alerterDroppedCount);
    REQUIRE(fullStatistics.alerterPendingCount == FleetSettings::MAXIMUM_ALERTER_PENDING_COUNT);
    REQUIRE(fullStatistics.alerterDroppedCount > static_cast<uint64_t>(0));

    // the alerter reads what was kept: the oldest publications in order, the dropped ones are a gap
    std::vector<std::string> alerterTopics;
    std::vector<uint64_t> alerterSequences;
    REQUIRE(TestSupport::waitFor(
        [this, &ingestProxy, &alerterSocket, &alerterTopics, &alerterSequences, &fullStatistics]() {
            // the alerter caught up and the queue is empty
            receiveSamples(alerterSocket, alerterTopics, alerterSequences);
            return ingestProxy->getIngestStatistics().alerterPendingCount == 0
                   && alerterSequences.size() + fullStatistics.alerterDroppedCount == lastSequence;
        }));
    REQUIRE(alerterSequences.front() == static_cast<uint64_t>(1));
    REQUIRE(alerterSequences.back() == lastSequence - fullStatistics.alerterDroppedCount);
    REQUIRE(std::adjacent_find(alerterSequences.cbegin(),
                               alerterSequences.cend(),
                               [](const uint64_t sequence, const uint64_t nextSequence) {
                                   // every kept sequence must follow its predecessor
                                   return nextSequence != sequence + 1;
                               })
            == alerterSequences.cend());
    const IngestProxy::IngestStatistics ingestStatistics = ingestProxy->getIngestStatistics();
    REQUIRE(ingestStatistics.alerterDroppedCount == fullStatistics.alerterDroppedCount);
    REQUIRE(ingestStatistics.alerterSentCount + ingestStatistics.alerterDroppedCount
            == lastSequence);
}

TEST_CASE_METHOD(TestIngestProxy,
                 "A publish outside the prefix of its User-Id is dropped and counted",
                 "[IngestProxy][testForgedTopic]")
{
    // a ZAP request has more frames than the small-limit build lets a socket receive
    static constexpr size_t zapRequestFrameCount = 7;
    if (Settings::MaximumFrameCount < zapRequestFrameCount) {
        SKIP("The maximum frame count of this build is below the frames of a ZAP request");
    }

    // a device of the first site and a dashboard of that site, each with its own key
    REQUIRE(CurveKeys::generate(proxyKeys) == CurveKeys::KeyStatusType::VALID);
    CurveKeyPair::CurveKeyPair deviceKeys;
    CurveKeyPair::CurveKeyPair dashboardKeys;
    REQUIRE(allowKey(std::string(FleetSettings::DEVICES_ZAP_DOMAIN), "site1.dev0001", deviceKeys));
    REQUIRE(allowKey(std::string(FleetSettings::LIVE_ZAP_DOMAIN), "dashboard-a", dashboardKeys));
    REQUIRE(startSecurity());
    std::shared_ptr<TopicAccessTable::TopicAccessTable> topicAccessTable(
        new TopicAccessTable::TopicAccessTable());
    topicAccessTable->allowPublish("site1.dev0001", "site1.dev0001.");
    topicAccessTable->allowSubscribe("dashboard-a", "site1.");
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy = createIngestProxy();
    ingestProxy->setTopicAccessTable(topicAccessTable);
    REQUIRE(ingestProxy->start());
    Socket::Socket deviceSocket(*context, Definitions::SocketType::PUB, "device");
    Socket::Socket dashboardSocket(*context, Definitions::SocketType::SUB, "dashboard");
    REQUIRE(openPeer(deviceSocket,
                     ingestProxy->getIngestEndpoint(),
                     getCurveClientOptions(deviceKeys),
                     ""));
    REQUIRE(openPeer(dashboardSocket,
                     ingestProxy->getPublicEndpoint(),
                     getCurveClientOptions(dashboardKeys),
                     "site1."));
    const std::string ownTopic = "site1.dev0001.temp";
    uint64_t ownSequence = 0;
    REQUIRE(waitForRoute(deviceSocket, dashboardSocket, ownTopic, ownSequence));

    // the topic of another device and of another site under the same key
    REQUIRE(publishSample(deviceSocket, "site1.dev0002.temp", 1));
    REQUIRE(publishSample(deviceSocket, "site1.dev0002.temp", 2));
    ++ownSequence;
    REQUIRE(publishSample(deviceSocket, ownTopic, ownSequence));

    // the dashboard gets the own topic only, the forged ones are counted
    std::vector<std::string> topics;
    std::vector<uint64_t> sequences;
    REQUIRE(TestSupport::waitFor([this, &dashboardSocket, &topics, &sequences, &ownSequence]() {
        // the last own sample arrived after the forged ones
        receiveSamples(dashboardSocket, topics, sequences);
        return !sequences.empty() && sequences.back() == ownSequence;
    }));
    REQUIRE(topics == std::vector<std::string>({ownTopic}));
    REQUIRE(TestSupport::waitFor([&ingestProxy]() {
        // the counters reach the forged samples
        return ingestProxy->getIngestStatistics().forgedCount == 2;
    }));
    const IngestProxy::IngestStatistics ingestStatistics = ingestProxy->getIngestStatistics();
    REQUIRE(ingestStatistics.ingestCount == ingestStatistics.forwardedCount + 2);
    REQUIRE(ingestProxy->getPrefixCounters().count("site1.") == static_cast<size_t>(1));
    REQUIRE(ingestProxy->getPrefixCounters().at("site1.").messageCount
            == ingestStatistics.forwardedCount);
}

TEST_CASE_METHOD(TestIngestProxy,
                 "A subscription outside its User-Id prefixes is not applied, not forwarded",
                 "[IngestProxy][testForeignSubscription]")
{
    // a ZAP request has more frames than the small-limit build lets a socket receive
    static constexpr size_t zapRequestFrameCount = 7;
    if (Settings::MaximumFrameCount < zapRequestFrameCount) {
        SKIP("The maximum frame count of this build is below the frames of a ZAP request");
    }

    // a gateway of both sites, a dashboard of each site
    REQUIRE(CurveKeys::generate(proxyKeys) == CurveKeys::KeyStatusType::VALID);
    CurveKeyPair::CurveKeyPair gatewayKeys;
    CurveKeyPair::CurveKeyPair firstDashboardKeys;
    CurveKeyPair::CurveKeyPair secondDashboardKeys;
    REQUIRE(allowKey(std::string(FleetSettings::DEVICES_ZAP_DOMAIN), "gateway-1", gatewayKeys));
    REQUIRE(
        allowKey(std::string(FleetSettings::LIVE_ZAP_DOMAIN), "dashboard-a", firstDashboardKeys));
    REQUIRE(
        allowKey(std::string(FleetSettings::LIVE_ZAP_DOMAIN), "dashboard-b", secondDashboardKeys));
    REQUIRE(startSecurity());
    std::shared_ptr<TopicAccessTable::TopicAccessTable> topicAccessTable(
        new TopicAccessTable::TopicAccessTable());
    topicAccessTable->allowPublish("gateway-1", "site1.");
    topicAccessTable->allowPublish("gateway-1", "site2.");
    topicAccessTable->allowSubscribe("dashboard-a", "site1.");
    topicAccessTable->allowSubscribe("dashboard-b", "site2.");
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy = createIngestProxy();
    ingestProxy->setTopicAccessTable(topicAccessTable);
    REQUIRE(ingestProxy->start());

    // the gateway is an XPUB, so it reads every subscription that the proxy forwards
    Socket::Socket gatewaySocket(*context, Definitions::SocketType::XPUB, "gateway");
    SocketOptions::SocketOptions gatewaySocketOptions = getCurveClientOptions(gatewayKeys);
    gatewaySocketOptions.xpubVerbose = true;
    REQUIRE(openPeer(gatewaySocket, ingestProxy->getIngestEndpoint(), gatewaySocketOptions, ""));
    std::vector<std::string> gatewaySubscriptions;
    const auto receiveSubscriptions = [&gatewaySocket, &gatewaySubscriptions]() {
        // keep every subscription message that reached the gateway
        std::vector<zmq::message_t> frames;
        while (gatewaySocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            gatewaySubscriptions.push_back(frames.at(0).to_string());
        }
    };
    const auto publish = [this, &gatewaySocket](const std::string &topic, const uint64_t sequence) {
        // the XPUB of the gateway sends a sample to the subscribed XSUB
        std::vector<zmq::message_t> frames = getSampleFrames(topic, sequence);
        return gatewaySocket.send(frames, true) == Definitions::SocketStatusType::SENT;
    };

    // the first dashboard subscribes to its own site and to the foreign one
    Socket::Socket firstDashboardSocket(*context, Definitions::SocketType::SUB, "dashboard-a");
    REQUIRE(openPeer(firstDashboardSocket,
                     ingestProxy->getPublicEndpoint(),
                     getCurveClientOptions(firstDashboardKeys),
                     "site1."));
    REQUIRE(firstDashboardSocket.subscribe("site2.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(TestSupport::waitFor([&ingestProxy]() {
        // the proxy read both subscriptions and refused the foreign one
        const IngestProxy::IngestStatistics ingestStatistics = ingestProxy->getIngestStatistics();
        return ingestStatistics.subscriptionCount == 2
               && ingestStatistics.refusedSubscriptionCount == 1;
    }));
    REQUIRE(TestSupport::waitFor([&receiveSubscriptions, &gatewaySubscriptions]() {
        // the own site reached the gateway
        receiveSubscriptions();
        return !gatewaySubscriptions.empty();
    }));
    REQUIRE(gatewaySubscriptions == std::vector<std::string>({std::string("\x01site1.")}));

    // the second dashboard subscribes to the second site, the proxy forwards it
    Socket::Socket secondDashboardSocket(*context, Definitions::SocketType::SUB, "dashboard-b");
    REQUIRE(openPeer(secondDashboardSocket,
                     ingestProxy->getPublicEndpoint(),
                     getCurveClientOptions(secondDashboardKeys),
                     "site2."));
    REQUIRE(TestSupport::waitFor([&receiveSubscriptions, &gatewaySubscriptions]() {
        // the second site reached the gateway
        receiveSubscriptions();
        return gatewaySubscriptions.size() == static_cast<size_t>(2);
    }));
    REQUIRE(gatewaySubscriptions.back() == "\x01site2.");

    // a sample of each site reaches the dashboard of that site only
    REQUIRE(publish("site2.dev0001.temp", 1));
    REQUIRE(publish("site1.dev0001.temp", 1));
    std::vector<std::string> firstTopics;
    std::vector<uint64_t> firstSequences;
    std::vector<std::string> secondTopics;
    std::vector<uint64_t> secondSequences;
    REQUIRE(TestSupport::waitFor([this,
                                  &firstDashboardSocket,
                                  &secondDashboardSocket,
                                  &firstTopics,
                                  &firstSequences,
                                  &secondTopics,
                                  &secondSequences]() {
        // both dashboards received their sample
        receiveSamples(firstDashboardSocket, firstTopics, firstSequences);
        receiveSamples(secondDashboardSocket, secondTopics, secondSequences);
        return !firstTopics.empty() && !secondTopics.empty();
    }));
    REQUIRE(firstTopics == std::vector<std::string>({"site1.dev0001.temp"}));
    REQUIRE(secondTopics == std::vector<std::string>({"site2.dev0001.temp"}));

    /*
     * The first dashboard leaves: libzmq 4.3.5 sends one unsubscribe without metadata per subscription of the peer.
     * The refused subscription goes too, it must not cancel the second site that the second dashboard holds.
     */
    firstDashboardSocket.close();
    REQUIRE(TestSupport::waitFor([&ingestProxy]() {
        // both subscriptions of the closed dashboard came back as unsubscribes
        return ingestProxy->getIngestStatistics().unsubscriptionCount == 2;
    }));
    REQUIRE(TestSupport::waitFor([&receiveSubscriptions, &gatewaySubscriptions]() {
        // the first site was cancelled at the gateway
        receiveSubscriptions();
        return gatewaySubscriptions.size() == static_cast<size_t>(3);
    }));
    REQUIRE(gatewaySubscriptions.back() == std::string(1, '\0') + "site1.");
    REQUIRE(publish("site2.dev0001.temp", 2));
    REQUIRE(TestSupport::waitFor([this, &secondDashboardSocket, &secondTopics, &secondSequences]() {
        // the second dashboard still receives its site
        receiveSamples(secondDashboardSocket, secondTopics, secondSequences);
        return secondSequences.size() == static_cast<size_t>(2);
    }));
    receiveSubscriptions();
    REQUIRE(gatewaySubscriptions.size() == static_cast<size_t>(3));
}

TEST_CASE_METHOD(TestIngestProxy,
                 "A revoked device loses its rights on its open connection with the next table",
                 "[IngestProxy][testRevokedConnection]")
{
    // a ZAP request has more frames than the small-limit build lets a socket receive
    static constexpr size_t zapRequestFrameCount = 7;
    if (Settings::MaximumFrameCount < zapRequestFrameCount) {
        SKIP("The maximum frame count of this build is below the frames of a ZAP request");
    }

    // a device and a dashboard of the first site
    REQUIRE(CurveKeys::generate(proxyKeys) == CurveKeys::KeyStatusType::VALID);
    CurveKeyPair::CurveKeyPair deviceKeys;
    CurveKeyPair::CurveKeyPair dashboardKeys;
    REQUIRE(allowKey(std::string(FleetSettings::DEVICES_ZAP_DOMAIN), "site1.dev0001", deviceKeys));
    REQUIRE(allowKey(std::string(FleetSettings::LIVE_ZAP_DOMAIN), "dashboard-a", dashboardKeys));
    REQUIRE(startSecurity());
    std::shared_ptr<TopicAccessTable::TopicAccessTable> topicAccessTable(
        new TopicAccessTable::TopicAccessTable());
    topicAccessTable->allowPublish("site1.dev0001", "site1.dev0001.");
    topicAccessTable->allowSubscribe("dashboard-a", "site1.");
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy = createIngestProxy();
    ingestProxy->setTopicAccessTable(topicAccessTable);
    REQUIRE(ingestProxy->start());
    Socket::Socket deviceSocket(*context, Definitions::SocketType::XPUB, "device");
    Socket::Socket dashboardSocket(*context, Definitions::SocketType::SUB, "dashboard");
    REQUIRE(openPeer(deviceSocket,
                     ingestProxy->getIngestEndpoint(),
                     getCurveClientOptions(deviceKeys),
                     ""));
    REQUIRE(openPeer(dashboardSocket,
                     ingestProxy->getPublicEndpoint(),
                     getCurveClientOptions(dashboardKeys),
                     "site1."));
    const std::string topic = "site1.dev0001.temp";
    uint64_t sequence = 0;
    REQUIRE(waitForRoute(deviceSocket, dashboardSocket, topic, sequence));

    // a table without the device revokes its publish right on the open connection at once
    std::shared_ptr<TopicAccessTable::TopicAccessTable> revokedTable(
        new TopicAccessTable::TopicAccessTable());
    revokedTable->allowSubscribe("dashboard-a", "site1.");
    ingestProxy->setTopicAccessTable(revokedTable);
    REQUIRE(TestSupport::waitFor([this, &deviceSocket, &ingestProxy, &topic, &sequence]() {
        // the proxy took the table at its next maintain, the next samples are forged
        ++sequence;
        [[maybe_unused]] const bool published = publishSample(deviceSocket, topic, sequence);
        return ingestProxy->getIngestStatistics().forgedCount > 0;
    }));

    // a table without the dashboard withdraws its applied subscription: the XPUB opens again
    const std::string publicEndpoint = ingestProxy->getPublicEndpoint();
    std::shared_ptr<TopicAccessTable::TopicAccessTable> closedTable(
        new TopicAccessTable::TopicAccessTable());
    closedTable->allowPublish("site1.dev0001", "site1.dev0001.");
    ingestProxy->setTopicAccessTable(closedTable);
    std::vector<std::string> topics;
    std::vector<uint64_t> sequences;
    REQUIRE(waitForReopen([this, &ingestProxy, &dashboardSocket, &topics, &sequences]() {
        // a reading dashboard connects again and sends its subscription, which the new table refuses
        receiveSamples(dashboardSocket, topics, sequences);
        return ingestProxy->getIngestStatistics().refusedSubscriptionCount > 0;
    }));
    REQUIRE(ingestProxy->getPublicEndpoint() == publicEndpoint);

    // the reopen released the site at the device, the refused subscription went no further
    const std::string subscribeMessage = std::string(1, SubscribeFlag) + "site1.";
    const std::string unsubscribeMessage = std::string(1, '\0') + "site1.";
    std::vector<std::string> deviceMessages;
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([&deviceSocket, &frames, &deviceMessages, &unsubscribeMessage]() {
        // receive the subscription messages until the unsubscribe arrives
        while (deviceSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            deviceMessages.push_back(frames.at(0).to_string());
        }
        return !deviceMessages.empty() && deviceMessages.back() == unsubscribeMessage;
    }));

    // the first table gives the dashboard its site back after the next reopen
    const uint64_t restoredSequence = sequence;
    ingestProxy->setTopicAccessTable(topicAccessTable);
    REQUIRE(waitForReopen([this,
                           &deviceSocket,
                           &dashboardSocket,
                           &topic,
                           &sequence,
                           &topics,
                           &sequences,
                           &restoredSequence]() {
        // a sample arrives again
        ++sequence;
        [[maybe_unused]] const bool published = publishSample(deviceSocket, topic, sequence);
        receiveSamples(dashboardSocket, topics, sequences);
        return !sequences.empty() && sequences.back() > restoredSequence;
    }));

    // the device heard the site once more and never the refused subscription
    while (deviceSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
        deviceMessages.push_back(frames.at(0).to_string());
    }
    REQUIRE(deviceMessages
            == std::vector<std::string>({subscribeMessage, unsubscribeMessage, subscribeMessage}));
}

TEST_CASE_METHOD(TestIngestProxy,
                 "A message that is not a topic and an envelope is counted and dropped",
                 "[IngestProxy][testMalformed]")
{
    // a device that sends anything and a dashboard of every topic
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy = createIngestProxy();
    REQUIRE(ingestProxy->start());
    Socket::Socket deviceSocket(*context, Definitions::SocketType::XPUB, "device");
    Socket::Socket dashboardSocket(*context, Definitions::SocketType::SUB, "dashboard");
    REQUIRE(openPeer(deviceSocket, ingestEndpoint, SocketOptions::SocketOptions(), ""));
    REQUIRE(openPeer(dashboardSocket, publicEndpoint, SocketOptions::SocketOptions(), ""));
    REQUIRE(waitForDeviceSubscription(deviceSocket, ""));
    const std::string topic = "site1.dev0001.temp";
    uint64_t sequence = 0;

    // one frame, three frames, a topic above its size, bytes that are no envelope and an old version
    const std::vector<zmq::message_t> sampleFrames = getSampleFrames(topic, sequence + 1);
    std::vector<std::vector<zmq::message_t>> malformedMessages;
    malformedMessages.emplace_back();
    malformedMessages.back().emplace_back(topic.data(), topic.size());
    malformedMessages.emplace_back(getSampleFrames(topic, sequence + 1));
    malformedMessages.back().emplace_back(std::string("extra"));
    malformedMessages.emplace_back(
        getSampleFrames(std::string(FleetDefinitions::MAXIMUM_TOPIC_SIZE + 1, 's'), sequence + 1));
    malformedMessages.emplace_back();
    malformedMessages.back().emplace_back(topic.data(), topic.size());
    malformedMessages.back().emplace_back(std::string("not an envelope"));
    malformedMessages.emplace_back();
    malformedMessages.back().emplace_back(topic.data(), topic.size());
    malformedMessages.back().emplace_back(sampleFrames.at(1).data(), sampleFrames.at(1).size());
    *(malformedMessages.back().back().data<uint8_t>() + 1) = 0;
    std::for_each(malformedMessages.begin(),
                  malformedMessages.end(),
                  [&deviceSocket](std::vector<zmq::message_t> &frames) {
                      // send the malformed message
                      REQUIRE(deviceSocket.send(frames, true)
                              == Definitions::SocketStatusType::SENT);
                  });

    // a subscription message upstream that is neither a subscribe nor an unsubscribe
    Socket::Socket xsubSocket(*context, Definitions::SocketType::XSUB, "xsub");
    REQUIRE(openPeer(xsubSocket, publicEndpoint, SocketOptions::SocketOptions(), ""));
    std::vector<zmq::message_t> commandFrames;
    commandFrames.emplace_back(std::string("\x02site1."));
    REQUIRE(xsubSocket.send(commandFrames, true) == Definitions::SocketStatusType::SENT);

    // a valid sample after them is the only one the dashboard gets
    ++sequence;
    REQUIRE(publishSample(deviceSocket, topic, sequence));
    std::vector<std::string> topics;
    std::vector<uint64_t> sequences;
    REQUIRE(TestSupport::waitFor([this, &dashboardSocket, &topics, &sequences, &sequence]() {
        // the valid sample arrived
        receiveSamples(dashboardSocket, topics, sequences);
        return !sequences.empty() && sequences.back() == sequence;
    }));
    REQUIRE(sequences == std::vector<uint64_t>({sequence}));
    REQUIRE(TestSupport::waitFor([&ingestProxy, &malformedMessages]() {
        // every malformed message is counted, the subscription message too
        return ingestProxy->getIngestStatistics().malformedCount == malformedMessages.size() + 1;
    }));
    const IngestProxy::IngestStatistics ingestStatistics = ingestProxy->getIngestStatistics();
    REQUIRE(ingestStatistics.ingestCount
            == ingestStatistics.forwardedCount + malformedMessages.size());
    REQUIRE(ingestProxy->getPrefixCounters().at("site1.").messageCount
            == ingestStatistics.forwardedCount);
}
