#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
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
#include "../message/include/Envelope.h"
#include "../patterns/include/Publisher.h"
#include "../patterns/include/Subscriber.h"
#include "../patterns/include/SubscriberHandler.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

class MockSubscriberHandler final : public SubscriberHandler::SubscriberHandler
{
public:
    /*
     * Mock subscriber handler that keeps the newest sequence of every topic and counts the missed publications.
     * Past its lag limit it gives up with a report: the Suicidal Snail, a consumer that can not keep up.
     */
    explicit MockSubscriberHandler(const uint64_t maximumLagCount)
        : SubscriberHandler::SubscriberHandler()
        , maximumLagCount(maximumLagCount)
        , publicationCount(0)
        , missingCount(0)
        , lastSequences()
        , givenUp(false)
        , report()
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
     * Keep the newest sequence of the topic, a consumer that gave up reads nothing more.
     */
    void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope) final
    {
        // consumer must still run
        if (this->givenUp) {
            return;
        }

        // keep track of the publication
        ++this->publicationCount;
        this->lastSequences[topic] = envelope.getRequestId();
    }

    /*
     * Count the missed publications and give up with a report past the lag limit.
     */
    void onReceivedGap(const std::string &topic,
                       const uint64_t firstMissing,
                       const uint64_t lastMissing) final
    {
        // consumer must still run
        if (this->givenUp) {
            return;
        }

        // keep track of the gap
        this->missingCount += lastMissing - firstMissing + 1;

        // a consumer too far behind gives up and says why
        if (this->missingCount > this->maximumLagCount) {
            this->givenUp = true;
            this->report = "gave up after " + std::to_string(this->missingCount)
                           + " missed publications, the last gap was " + topic + " "
                           + std::to_string(firstMissing) + "-" + std::to_string(lastMissing);
        }
    }

public:
    /*
     * Get the number of publications.
     */
    [[nodiscard]] uint64_t getPublicationCount() const
    {
        // expose the count
        return this->publicationCount;
    }

    /*
     * Get the number of missed publications.
     */
    [[nodiscard]] uint64_t getMissingCount() const
    {
        // expose the count
        return this->missingCount;
    }

    /*
     * Get the newest sequence of every topic, the last value table of a dashboard.
     */
    [[nodiscard]] const std::map<std::string, uint64_t> &getLastSequences() const
    {
        // expose the table
        return this->lastSequences;
    }

    /*
     * Get the newest sequence of a topic, zero for a topic without a publication.
     */
    [[nodiscard]] uint64_t getLastSequence(const std::string &topic) const
    {
        // topic must have a publication
        const std::map<std::string, uint64_t>::const_iterator lastSequence = this->lastSequences
                                                                                 .find(topic);
        if (lastSequence == this->lastSequences.cend()) {
            return 0;
        }

        // expose the sequence
        return lastSequence->second;
    }

    /*
     * Get whether the consumer gave up.
     */
    [[nodiscard]] bool getGivenUp() const
    {
        // expose the flag
        return this->givenUp;
    }

    /*
     * Get the report of a consumer that gave up.
     */
    [[nodiscard]] const std::string &getReport() const
    {
        // expose the report
        return this->report;
    }

private:
    const uint64_t maximumLagCount;                // missed publications after which it gives up
    uint64_t publicationCount;                     // publications received
    uint64_t missingCount;                         // publications missed
    std::map<std::string, uint64_t> lastSequences; // newest sequence of every topic
    bool givenUp;                                  // consumer gave up
    std::string report;                            // report of the consumer that gave up
};

} // namespace

class TestFleetBackpressure
{
public:
    /*
     * Backpressure test fixture: a proxy with a fast, a slow and a lossless subscriber.
     * An XPUB plays the device, so the test knows when the subscriptions reached it.
     */
    TestFleetBackpressure()
        : mockClock(StartTime, StartWallTime)
        , context(nullptr)
        , ingestEndpoint(TestSupport::getUniqueInprocEndpoint("fleetbackpressure-ingest"))
        , publicEndpoint(TestSupport::getUniqueInprocEndpoint("fleetbackpressure-public"))
        , alerterEndpoint(TestSupport::getUniqueInprocEndpoint("fleetbackpressure-alerter"))
        , ingestProxyConfiguration()
    {
        // initialize context
        this->context.reset(new Context::Context());

        // the proxy listens on the inproc endpoints of the test
        this->ingestProxyConfiguration.ingestEndpoint = this->ingestEndpoint;
        this->ingestProxyConfiguration.publicEndpoint = this->publicEndpoint;
        this->ingestProxyConfiguration.alerterEndpoint = this->alerterEndpoint;
    }
    ~TestFleetBackpressure()
    {
        // close the context after every socket of the test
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
     * Open an XPUB that plays a device without a send limit and wait for the subscribe of a prefix.
     */
    [[nodiscard]] bool openDevice(Socket::Socket &deviceSocket, const std::string_view prefix) const
    {
        // device must open and connect to the XSUB of the proxy
        SocketOptions::SocketOptions deviceSocketOptions;
        deviceSocketOptions.sendHighWaterMark = 0;
        if (deviceSocket.open(deviceSocketOptions) != Definitions::SocketStatusType::OPENED
            || deviceSocket.connect(this->ingestEndpoint)
                   != Definitions::SocketStatusType::CONNECTED) {
            return false;
        }

        // the subscribe message is the byte 1 and the prefix
        const std::string subscription = std::string(1, SubscribeFlag) + std::string(prefix);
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
     * Publish a sample of a topic with its sequence as the request id of the envelope.
     */
    [[nodiscard]] bool publishSample(Socket::Socket &deviceSocket,
                                     const std::string &topic,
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

        // topic frame and envelope frame without waiting
        std::vector<zmq::message_t> frames;
        frames.emplace_back(topic.data(), topic.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        return deviceSocket.send(frames, true) == Definitions::SocketStatusType::SENT;
    }

    /*
     * Open a subscriber of a prefix with a receive high water mark.
     */
    [[nodiscard]] bool openSubscriber(Subscriber::Subscriber &subscriber,
                                      const std::string &endpoint,
                                      const std::string_view prefix,
                                      const int receiveHighWaterMark) const
    {
        // subscriber must open, connect and subscribe
        SocketOptions::SocketOptions socketOptions;
        socketOptions.receiveHighWaterMark = receiveHighWaterMark;
        return subscriber.open(endpoint, socketOptions) == Definitions::SocketStatusType::CONNECTED
               && subscriber.subscribe(prefix) == Definitions::SocketStatusType::OPENED;
    }

    /*
     * Hand every waiting message of the socket of a subscriber to the subscriber.
     */
    void receivePublications(Subscriber::Subscriber &subscriber) const
    {
        // receive until the socket has no message
        std::vector<zmq::message_t> frames;
        while (subscriber.getSocket().receive(frames, true)
               == Definitions::SocketStatusType::RECEIVED) {
            [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                = subscriber.onReceivedMessage(frames);
        }
    }

    // delete copy and move operators
    TestFleetBackpressure(const TestFleetBackpressure &other) = delete;
    TestFleetBackpressure &operator=(const TestFleetBackpressure &other) = delete;
    TestFleetBackpressure(TestFleetBackpressure &&other) noexcept = delete;
    TestFleetBackpressure &operator=(TestFleetBackpressure &&other) noexcept = delete;

protected:
    static constexpr std::string_view WorkerName = "proxy";        // name of the worker under test
    static constexpr std::chrono::milliseconds StartTime = 1000ms; // steady time of the start
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms;                                   // wall time of the start
    static constexpr double SampleTemperature = 21.5;        // value of every sample of the tests
    static constexpr char SubscribeFlag = 1;                 // first byte of a subscribe message
    static constexpr std::string_view SitePrefix = "site1."; // prefix of the site of the tests
    static constexpr uint64_t MessageBurstCount = 1000;      // publications between two catch-ups
    static constexpr int SlowReceiveHighWaterMark = 100; // queue of a subscriber that does not read

protected:
    MockClock::MockClock mockClock; // clock that the test moves, read by the worker thread
    std::unique_ptr<Context::Context> context; // context of the test
    const std::string ingestEndpoint;          // inproc endpoint of the ingest socket
    const std::string publicEndpoint;          // inproc endpoint of the public socket
    const std::string alerterEndpoint;         // inproc endpoint of the alerter socket
    IngestProxy::IngestProxyConfiguration ingestProxyConfiguration; // configuration of the proxy
};

TEST_CASE_METHOD(TestFleetBackpressure,
                 "The high water marks of the consumer classes follow from rate times delay",
                 "[FleetBackpressure][testHighWaterMarkArithmetic]")
{
    // the peak rate of the fleet and the delays that every consumer class tolerates
    static constexpr uint64_t peakRate = FleetSettings::FULL_LOAD_END_RATE;
    static constexpr std::chrono::milliseconds second = 1000ms;
    static constexpr std::chrono::milliseconds dashboardDelay = 100ms;
    static constexpr std::chrono::milliseconds dashboardReadDelay = 10ms;
    static constexpr std::chrono::milliseconds alerterDelay = 1000ms;
    static constexpr std::chrono::milliseconds alerterQueueDelay = 100ms;
    static constexpr std::chrono::milliseconds recorderDelay = 10000ms;
    const auto getMessageCount = [](const uint64_t rate, const std::chrono::milliseconds delay) {
        // rate times delay is the queue that bridges the delay
        return rate * static_cast<uint64_t>(delay.count()) / static_cast<uint64_t>(second.count());
    };

    // a dashboard is lossy: 100 ms of the peak rate in the proxy and 10 ms in its own socket
    REQUIRE(getMessageCount(peakRate, dashboardDelay)
            == static_cast<uint64_t>(FleetSettings::PUBLIC_SEND_HIGH_WATER_MARK));
    REQUIRE(getMessageCount(peakRate, dashboardReadDelay)
            == static_cast<uint64_t>(FleetSettings::DASHBOARD_RECEIVE_HIGH_WATER_MARK));

    // the alerter is lossless for a pause of one second, its queue in the proxy adds 100 ms
    REQUIRE(getMessageCount(peakRate, alerterDelay)
            == static_cast<uint64_t>(FleetSettings::ALERTER_SEND_HIGH_WATER_MARK));
    REQUIRE(getMessageCount(peakRate, alerterDelay)
            == static_cast<uint64_t>(FleetSettings::ALERTER_RECEIVE_HIGH_WATER_MARK));
    REQUIRE(getMessageCount(peakRate, alerterQueueDelay)
            == static_cast<uint64_t>(FleetSettings::MAXIMUM_ALERTER_PENDING_COUNT));

    // the recorder: one batch per device and batch period, a pause of ten seconds
    const uint64_t batchRate = static_cast<uint64_t>(FleetSettings::DEFAULT_DEVICE_COUNT)
                               * static_cast<uint64_t>(second.count())
                               / static_cast<uint64_t>(FleetSettings::BATCH_PERIOD_MSEC.count());
    REQUIRE(getMessageCount(batchRate, recorderDelay)
            == static_cast<uint64_t>(FleetSettings::DURABLE_HIGH_WATER_MARK));
    REQUIRE(getMessageCount(batchRate, recorderDelay)
            == static_cast<uint64_t>(FleetSettings::RECORDER_RECEIVE_HIGH_WATER_MARK));

    // a dashboard that missed more than the queue of the proxy gives up
    REQUIRE(FleetSettings::MAXIMUM_SUBSCRIBER_LAG_COUNT
            == static_cast<uint64_t>(FleetSettings::PUBLIC_SEND_HIGH_WATER_MARK));
}

TEST_CASE_METHOD(TestFleetBackpressure,
                 "A slow subscriber never slows a fast one",
                 "[FleetBackpressure][testSlowNeverSlowsFast]")
{
    // a fast dashboard, a slow one that does not read and the lossless alerter
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy = createIngestProxy();
    REQUIRE(ingestProxy->start());
    MockSubscriberHandler fastHandler(FleetSettings::MAXIMUM_SUBSCRIBER_LAG_COUNT);
    MockSubscriberHandler slowHandler(FleetSettings::MAXIMUM_SUBSCRIBER_LAG_COUNT);
    MockSubscriberHandler alerterHandler(FleetSettings::MAXIMUM_SUBSCRIBER_LAG_COUNT);
    Subscriber::Subscriber fastSubscriber(*context, fastHandler, "fast", false);
    Subscriber::Subscriber slowSubscriber(*context, slowHandler, "slow", false);
    Subscriber::Subscriber alerterSubscriber(*context, alerterHandler, "alerter", false);
    REQUIRE(openSubscriber(fastSubscriber,
                           publicEndpoint,
                           SitePrefix,
                           FleetSettings::DASHBOARD_RECEIVE_HIGH_WATER_MARK));
    REQUIRE(openSubscriber(slowSubscriber, publicEndpoint, SitePrefix, SlowReceiveHighWaterMark));
    REQUIRE(openSubscriber(alerterSubscriber,
                           alerterEndpoint,
                           SitePrefix,
                           FleetSettings::ALERTER_RECEIVE_HIGH_WATER_MARK));
    Socket::Socket deviceSocket(*context, Definitions::SocketType::XPUB, "device");
    REQUIRE(openDevice(deviceSocket, SitePrefix));
    REQUIRE(TestSupport::waitFor([&ingestProxy]() {
        // the proxy holds the prefix for the public and the alerter XPUB
        return ingestProxy->getIngestStatistics().subscriptionCount == 2;
    }));

    // more than the queue of the slow dashboard, the fast one reads after every burst
    const std::string topic = "site1.dev0001.temp";
    static constexpr uint64_t publicationCount = static_cast<uint64_t>(
                                                     FleetSettings::PUBLIC_SEND_HIGH_WATER_MARK)
                                                 + static_cast<uint64_t>(SlowReceiveHighWaterMark)
                                                 + 2 * MessageBurstCount;
    for (uint64_t sequence = 1; sequence <= publicationCount; ++sequence) {
        REQUIRE(publishSample(deviceSocket, topic, sequence));
        if (sequence % MessageBurstCount == 0 || sequence == publicationCount) {
            REQUIRE(TestSupport::waitFor([this, &fastSubscriber, &fastHandler, &topic, &sequence]() {
                // the fast dashboard caught up with the burst
                receivePublications(fastSubscriber);
                return fastHandler.getLastSequence(topic) == sequence;
            }));
        }
    }

    // the fast dashboard got everything, the slow one lost what its queue could not hold
    REQUIRE(fastHandler.getPublicationCount() == publicationCount);
    REQUIRE(fastHandler.getMissingCount() == static_cast<uint64_t>(0));
    receivePublications(slowSubscriber);
    REQUIRE(publishSample(deviceSocket, topic, publicationCount + 1));
    REQUIRE(TestSupport::waitFor([this, &slowSubscriber, &slowHandler, &topic]() {
        // the last publication shows the gap of the slow dashboard
        receivePublications(slowSubscriber);
        return slowHandler.getLastSequence(topic) == publicationCount + 1;
    }));
    WARN("the slow dashboard missed " << slowHandler.getMissingCount() << " publications");
    REQUIRE(slowHandler.getMissingCount() > static_cast<uint64_t>(0));
    REQUIRE(slowHandler.getPublicationCount() + slowHandler.getMissingCount()
            == publicationCount + 1);

    // the lossless alerter got everything although it read only at the end
    REQUIRE(TestSupport::waitFor([this, &alerterSubscriber, &alerterHandler, &topic]() {
        // the alerter caught up
        receivePublications(alerterSubscriber);
        return alerterHandler.getLastSequence(topic) == publicationCount + 1;
    }));
    REQUIRE(alerterHandler.getPublicationCount() == publicationCount + 1);
    REQUIRE(alerterHandler.getMissingCount() == static_cast<uint64_t>(0));
    REQUIRE(ingestProxy->getIngestStatistics().alerterDroppedCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestFleetBackpressure,
                 "A subscriber counts gaps and gives up past its lag limit with a report",
                 "[FleetBackpressure][testSuicidalSnail]")
{
    // a snail with a small queue that does not read while the device publishes
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy = createIngestProxy();
    REQUIRE(ingestProxy->start());
    MockSubscriberHandler snailHandler(FleetSettings::MAXIMUM_SUBSCRIBER_LAG_COUNT);
    Subscriber::Subscriber snailSubscriber(*context, snailHandler, "snail", false);
    REQUIRE(openSubscriber(snailSubscriber, publicEndpoint, SitePrefix, SlowReceiveHighWaterMark));
    Socket::Socket deviceSocket(*context, Definitions::SocketType::XPUB, "device");
    REQUIRE(openDevice(deviceSocket, SitePrefix));

    // more than the queues hold plus the lag limit
    const std::string topic = "site1.dev0001.temp";
    static constexpr uint64_t publicationCount = static_cast<uint64_t>(
                                                     FleetSettings::PUBLIC_SEND_HIGH_WATER_MARK)
                                                 + static_cast<uint64_t>(SlowReceiveHighWaterMark)
                                                 + FleetSettings::MAXIMUM_SUBSCRIBER_LAG_COUNT
                                                 + MessageBurstCount;
    for (uint64_t sequence = 1; sequence <= publicationCount; ++sequence) {
        REQUIRE(publishSample(deviceSocket, topic, sequence));
    }
    REQUIRE(TestSupport::waitFor([&ingestProxy]() {
        // the proxy read every publication
        return ingestProxy->getIngestStatistics().ingestCount == publicationCount;
    }));

    // the snail reads its queue and is still within the limit
    receivePublications(snailSubscriber);
    REQUIRE_FALSE(snailHandler.getGivenUp());
    const uint64_t queuedCount = snailHandler.getPublicationCount();
    CAPTURE(queuedCount);
    REQUIRE(queuedCount < publicationCount);

    // the next publication shows the gap, the snail gives up and says why
    REQUIRE(publishSample(deviceSocket, topic, publicationCount + 1));
    REQUIRE(TestSupport::waitFor([this, &snailSubscriber, &snailHandler]() {
        // the snail gave up
        receivePublications(snailSubscriber);
        return snailHandler.getGivenUp();
    }));
    WARN(snailHandler.getReport());
    REQUIRE(snailHandler.getMissingCount() > FleetSettings::MAXIMUM_SUBSCRIBER_LAG_COUNT);
    REQUIRE(snailHandler.getMissingCount() == publicationCount - queuedCount);
    REQUIRE(snailHandler.getReport()
            == "gave up after " + std::to_string(publicationCount - queuedCount)
                   + " missed publications, the last gap was " + topic + " "
                   + std::to_string(queuedCount + 1) + "-" + std::to_string(publicationCount));

    // the snail leaves, the publications go on without it
    snailSubscriber.close();
    REQUIRE(publishSample(deviceSocket, topic, publicationCount + 2));
    REQUIRE(snailHandler.getPublicationCount() == queuedCount);
}

TEST_CASE_METHOD(TestFleetBackpressure,
                 "Conflate keeps the newest single-frame message of one topic",
                 "[FleetBackpressure][testConflatedOneTopic]")
{
    // a conflated publisher of one topic and a conflated dashboard, the proxy wants two frames
    static constexpr uint64_t updateCount = 100;
    MockSubscriberHandler dashboardHandler(FleetSettings::MAXIMUM_SUBSCRIBER_LAG_COUNT);
    Publisher::Publisher publisher(*context, mockClock, "device", Definitions::SocketType::PUB, true);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("fleetbackpressure-conflate");
    REQUIRE(publisher.open(endpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, dashboardHandler, "dashboard", true);
    SocketOptions::SocketOptions subscriberOptions;
    subscriberOptions.conflate = true;
    REQUIRE(subscriber.open(endpoint, subscriberOptions)
            == Definitions::SocketStatusType::CONNECTED);
    const std::string topic = "site1.dev0001.temp";
    REQUIRE(subscriber.subscribe(topic) == Definitions::SocketStatusType::OPENED);

    // publish until one update got through, a PUB drops what comes before the subscription
    FleetMessages::SampleValue sampleValue;
    sampleValue.sensorKindType = FleetDefinitions::SensorKindType::TEMPERATURE;
    sampleValue.sampleTime = mockClock.getWallTime();
    const uint16_t messageType = FleetDefinitions::fromFleetMessageType(
        FleetDefinitions::FleetMessageType::SAMPLE);
    REQUIRE(TestSupport::waitFor(
        [this, &publisher, &subscriber, &dashboardHandler, &topic, &sampleValue, &messageType]() {
            // one update per check
            [[maybe_unused]] const Definitions::SocketStatusType publishStatusType
                = publisher.publish(topic,
                                    messageType,
                                    FleetMessages::Sample(sampleValue).getBytes());
            receivePublications(subscriber);
            return dashboardHandler.getPublicationCount() > 0;
        }));
    const uint64_t routeCount = dashboardHandler.getPublicationCount();

    // many updates before the dashboard reads leave the newest one only
    for (uint64_t updateIndex = 0; updateIndex < updateCount; ++updateIndex) {
        sampleValue.value = static_cast<double>(updateIndex);
        REQUIRE(publisher.publish(topic, messageType, FleetMessages::Sample(sampleValue).getBytes())
                == Definitions::SocketStatusType::SENT);
    }
    const uint64_t newestSequence = publisher.getSequence(topic);
    REQUIRE(TestSupport::waitFor([this, &subscriber, &dashboardHandler, &topic, &newestSequence]() {
        // the newest update arrives
        receivePublications(subscriber);
        return dashboardHandler.getLastSequence(topic) == newestSequence;
    }));
    REQUIRE(dashboardHandler.getPublicationCount() == routeCount + 1);
    REQUIRE(dashboardHandler.getMissingCount() >= updateCount - 1);
}

TEST_CASE_METHOD(TestFleetBackpressure,
                 "A last value table keeps the newest value of many topics with a bounded queue",
                 "[FleetBackpressure][testLastValueTable]")
{
    // a dashboard with the bounded queue of its class keeps the newest sequence of every topic
    static constexpr size_t deviceCount = 50;
    static constexpr uint64_t roundCount = 400;
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy = createIngestProxy();
    REQUIRE(ingestProxy->start());
    MockSubscriberHandler dashboardHandler(roundCount * deviceCount);
    Subscriber::Subscriber dashboardSubscriber(*context, dashboardHandler, "dashboard", false);
    REQUIRE(openSubscriber(dashboardSubscriber,
                           publicEndpoint,
                           SitePrefix,
                           FleetSettings::DASHBOARD_RECEIVE_HIGH_WATER_MARK));
    Socket::Socket deviceSocket(*context, Definitions::SocketType::XPUB, "device");
    REQUIRE(openDevice(deviceSocket, SitePrefix));
    std::vector<std::string> topics;
    for (size_t deviceIndex = 0; deviceIndex < deviceCount; ++deviceIndex) {
        topics.push_back(
            FleetDefinitions::getTopic(FleetDefinitions::getDeviceName(1, deviceIndex + 1),
                                       FleetDefinitions::SensorKindType::TEMPERATURE));
    }

    // rounds of every topic while the dashboard does not read, more than its queues hold
    for (uint64_t sequence = 1; sequence <= roundCount; ++sequence) {
        std::for_each(topics.cbegin(),
                      topics.cend(),
                      [this, &deviceSocket, &sequence](const std::string &topic) {
                          // one update of the topic
                          REQUIRE(publishSample(deviceSocket, topic, sequence));
                      });
    }
    REQUIRE(TestSupport::waitFor([&ingestProxy]() {
        // the proxy read every update
        return ingestProxy->getIngestStatistics().ingestCount == roundCount * deviceCount;
    }));

    // the dashboard reads what its queue kept, then one more round brings every topic up to date
    receivePublications(dashboardSubscriber);
    std::for_each(topics.cbegin(), topics.cend(), [this, &deviceSocket](const std::string &topic) {
        // the newest update of the topic
        REQUIRE(publishSample(deviceSocket, topic, roundCount + 1));
    });
    REQUIRE(TestSupport::waitFor([this, &dashboardSubscriber, &dashboardHandler, &topics]() {
        // the table has the newest update of every topic
        receivePublications(dashboardSubscriber);
        return std::all_of(topics.cbegin(),
                           topics.cend(),
                           [&dashboardHandler](const std::string &topic) {
                               // the topic is up to date
                               return dashboardHandler.getLastSequence(topic) == roundCount + 1;
                           });
    }));

    // the table holds one entry per topic, the queue dropped the rest as gaps
    WARN("the dashboard missed " << dashboardHandler.getMissingCount() << " updates");
    REQUIRE(dashboardHandler.getLastSequences().size() == deviceCount);
    REQUIRE(dashboardHandler.getMissingCount() > static_cast<uint64_t>(0));
    REQUIRE(dashboardHandler.getPublicationCount() + dashboardHandler.getMissingCount()
            == (roundCount + 1) * deviceCount);
}

TEST_CASE_METHOD(TestFleetBackpressure,
                 "Immediate keeps a PUSH from queueing to a peer that is not connected",
                 "[FleetBackpressure][testImmediate]")
{
    // a TCP port that nothing listens on: the end of its own context closes the listener for sure
    std::string endpoint;
    {
        Context::Context portContext;
        Socket::Socket portSocket(portContext, Definitions::SocketType::PULL, "port");
        REQUIRE(portSocket.open(SocketOptions::SocketOptions())
                == Definitions::SocketStatusType::OPENED);
        REQUIRE(portSocket.bind(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);
        endpoint = portSocket.getLastEndpoint();
        portSocket.close();
    }

    // a lazy PUSH queues for the missing peer, an immediate one refuses
    Socket::Socket lazySocket(*context, Definitions::SocketType::PUSH, "lazy");
    Socket::Socket immediateSocket(*context, Definitions::SocketType::PUSH, "immediate");
    SocketOptions::SocketOptions immediateSocketOptions;
    immediateSocketOptions.immediate = true;
    REQUIRE(lazySocket.open(SocketOptions::SocketOptions())
            == Definitions::SocketStatusType::OPENED);
    REQUIRE(lazySocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(immediateSocket.open(immediateSocketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(immediateSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    std::vector<zmq::message_t> lazyFrames;
    lazyFrames.emplace_back(std::string("lazy"));
    REQUIRE(lazySocket.send(lazyFrames, true) == Definitions::SocketStatusType::SENT);
    std::vector<zmq::message_t> immediateFrames;
    immediateFrames.emplace_back(std::string("immediate"));
    REQUIRE(immediateSocket.send(immediateFrames, true)
            == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(immediateFrames.at(0).to_string() == "immediate");

    // the peer appears on the port: the queued message arrives and the immediate PUSH can send
    Socket::Socket peerSocket(*context, Definitions::SocketType::PULL, "peer");
    REQUIRE(peerSocket.open(SocketOptions::SocketOptions())
            == Definitions::SocketStatusType::OPENED);
    REQUIRE(peerSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(TestSupport::waitFor([&immediateSocket, &immediateFrames]() {
        // the immediate PUSH sends once its connection is complete
        return immediateSocket.send(immediateFrames, true) == Definitions::SocketStatusType::SENT;
    }));
    std::vector<std::string> texts;
    const bool received = TestSupport::waitFor([&peerSocket, &texts]() {
        // the peer receives both messages
        std::vector<zmq::message_t> frames;
        while (peerSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            texts.push_back(frames.at(0).to_string());
        }
        return texts.size() == static_cast<size_t>(2);
    });
    CAPTURE(texts);
    REQUIRE(received);
    std::sort(texts.begin(), texts.end());
    REQUIRE(texts == std::vector<std::string>({"immediate", "lazy"}));
}
