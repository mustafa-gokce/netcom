#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/Alerter.h"
#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/fleet/include/FleetSettings.h"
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

class TestAlerter
{
public:
    /*
     * Alerter test fixture: an alerter fed by an XPUB on an inproc endpoint, which the test drives by hand.
     */
    TestAlerter()
        : mockClock(StartTime, StartWallTime)
        , context(nullptr)
        , feedEndpoint(TestSupport::getUniqueInprocEndpoint("alerter-feed"))
        , rulesText("threshold site1. temp above 35 45\nsilence site1. 10\n")
        , feedSocket(nullptr)
        , subscriptionMessages()
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize the feed that the alerter subscribes to
        this->feedSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::XPUB, "test-feed"));
    }
    ~TestAlerter()
    {
        // close the feed before the context
        this->feedSocket.reset(nullptr);

        // close context after every socket of the test
        this->context.reset(nullptr);
    }

    /*
     * Create an alerter of the feed and the rules of the test.
     */
    [[nodiscard]] std::unique_ptr<Alerter::Alerter> createAlerter()
    {
        // expose the object under test to its owner
        return std::unique_ptr<Alerter::Alerter>(
            new Alerter::Alerter(*this->context,
                                 this->mockClock,
                                 WorkerName,
                                 this->feedEndpoint,
                                 std::vector<std::string>({"site1."}),
                                 this->rulesText,
                                 SocketOptions::SocketOptions(),
                                 7));
    }

    /*
     * Open the feed socket on its endpoint.
     */
    void openFeed(const std::string &endpoint)
    {
        // the feed binds before the alerter connects, it passes repeated subscriptions as well
        SocketOptions::SocketOptions socketOptions;
        socketOptions.xpubVerbose = true;
        REQUIRE(this->feedSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->feedSocket->bind(endpoint) == Definitions::SocketStatusType::BOUND);
    }

    /*
     * Read the subscription messages that wait on the feed and wait until their count is reached.
     */
    [[nodiscard]] bool waitForSubscriptions(const size_t count,
                                            const std::string &lastText = std::string())
    {
        // read the messages of the XPUB, the first byte is 1 for a subscription
        return TestSupport::waitFor([this, count, &lastText]() {
            std::vector<zmq::message_t> frames;
            while (this->feedSocket->receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                const std::string text(frames.at(0).data<char>(), frames.at(0).size());
                this->subscriptionMessages.push_back(text.at(0) == '\x01' ? "+" + text.substr(1)
                                                                          : "-" + text.substr(1));
            }
            return this->subscriptionMessages.size() >= count
                   && (lastText.empty() || this->subscriptionMessages.back() == lastText);
        });
    }

    /*
     * Send a message of a topic with the sequence of the topic.
     */
    void sendMessage(const std::string &topic,
                     const uint64_t sequence,
                     const FleetDefinitions::FleetMessageType fleetMessageType,
                     const std::vector<uint8_t> &body)
    {
        // topic frame and envelope frame
        const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(fleetMessageType),
                                          sequence,
                                          StartWallTime,
                                          body);
        REQUIRE(envelope.getValid());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(topic.data(), topic.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(this->feedSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Send a temperature sample of a topic with the sequence of the topic.
     */
    void sendSample(const std::string &topic,
                    const uint64_t sequence,
                    const double value,
                    const std::chrono::milliseconds sampleTime = std::chrono::milliseconds::zero())
    {
        // the sample is the body
        FleetMessages::SampleValue sampleValue;
        sampleValue.sensorKindType = FleetDefinitions::SensorKindType::TEMPERATURE;
        sampleValue.sampleTime = sampleTime;
        sampleValue.value = value;
        const FleetMessages::Sample sample(sampleValue);
        REQUIRE(sample.getValid());
        this->sendMessage(topic,
                          sequence,
                          FleetDefinitions::FleetMessageType::SAMPLE,
                          sample.getBytes());
    }

    /*
     * Wait until the alerter checked the number of samples.
     */
    [[nodiscard]] static bool waitForSamples(Alerter::Alerter &alerter, const uint64_t sampleCount)
    {
        // read the counters of the alerter
        return TestSupport::waitFor([&alerter, sampleCount]() {
            return alerter.getAlerterStatistics().sampleCount >= sampleCount;
        });
    }

    /*
     * Wait until the alerter has the number of events and take them.
     */
    [[nodiscard]] static bool waitForEvents(Alerter::Alerter &alerter,
                                            const size_t eventCount,
                                            std::vector<AlertRules::AlertEvent> &alertEvents)
    {
        // collect the events in their order
        return TestSupport::waitFor([&alerter, eventCount, &alertEvents]() {
            const std::vector<AlertRules::AlertEvent> takenAlertEvents = alerter.takeAlertEvents();
            alertEvents.insert(alertEvents.end(),
                               takenAlertEvents.cbegin(),
                               takenAlertEvents.cend());
            return alertEvents.size() >= eventCount;
        });
    }

    // delete copy and move operators
    TestAlerter(const TestAlerter &other) = delete;
    TestAlerter &operator=(const TestAlerter &other) = delete;
    TestAlerter(TestAlerter &&other) noexcept = delete;
    TestAlerter &operator=(TestAlerter &&other) noexcept = delete;

protected:
    static constexpr std::string_view WorkerName = "alerter";      // name of the worker under test
    static constexpr std::chrono::milliseconds StartTime = 1000ms; // steady time of the start
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms; // wall time of the start

protected:
    MockClock::MockClock mockClock; // clock that the test moves, read by the worker thread
    std::unique_ptr<Context::Context> context;     // context of the test
    const std::string feedEndpoint;                // inproc endpoint of the feed socket
    std::string rulesText;                         // rules of the alerter
    std::unique_ptr<Socket::Socket> feedSocket;    // XPUB that plays the proxy
    std::vector<std::string> subscriptionMessages; // subscriptions of the feed, + or - and the prefix
};

TEST_CASE_METHOD(TestAlerter,
                 "A sample above the limits gives WARNING then ALARM events",
                 "[Alerter][testThresholdEvents]")
{
    // the alerter subscribes to the prefix of the site
    openFeed(feedEndpoint);
    const std::unique_ptr<Alerter::Alerter> alerter = createAlerter();
    REQUIRE(alerter->start());
    REQUIRE(waitForSubscriptions(1));
    REQUIRE(subscriptionMessages.at(0) == "+site1.");

    // a topic outside the subscription is never delivered
    sendSample("site2.dev0001.temp", 1, 99.0);

    // the value passes the warning limit, then the alarm limit, then falls back
    sendSample("site1.dev0001.temp", 1, 36.0, 111ms);
    sendSample("site1.dev0001.temp", 2, 46.0, 222ms);
    sendSample("site1.dev0001.temp", 3, 20.0, 333ms);
    REQUIRE(waitForSamples(*alerter, 3));
    std::vector<AlertRules::AlertEvent> alertEvents;
    REQUIRE(waitForEvents(*alerter, 3, alertEvents));
    REQUIRE(alertEvents.size() == static_cast<size_t>(3));
    REQUIRE(alertEvents.at(0).subject == "site1.dev0001.temp");
    REQUIRE(alertEvents.at(0).previousAlertStateType == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::WARNING);
    REQUIRE(alertEvents.at(0).value == Catch::Approx(36.0));
    REQUIRE(alertEvents.at(0).wallTime == 111ms);
    REQUIRE(alertEvents.at(1).previousAlertStateType == FleetDefinitions::AlertStateType::WARNING);
    REQUIRE(alertEvents.at(1).alertStateType == FleetDefinitions::AlertStateType::ALARM);
    REQUIRE(alertEvents.at(2).previousAlertStateType == FleetDefinitions::AlertStateType::ALARM);
    REQUIRE(alertEvents.at(2).alertStateType == FleetDefinitions::AlertStateType::NORMAL);

    // the counters tell the same
    const Alerter::AlerterStatistics alerterStatistics = alerter->getAlerterStatistics();
    REQUIRE(alerterStatistics.sampleCount == static_cast<uint64_t>(3));
    REQUIRE(alerterStatistics.eventCount == static_cast<uint64_t>(3));
    REQUIRE(alerterStatistics.pendingEventCount == static_cast<uint64_t>(0));
    REQUIRE(alerterStatistics.gapCount == static_cast<uint64_t>(0));
    REQUIRE(alerterStatistics.droppedEventCount == static_cast<uint64_t>(0));
    REQUIRE(alerter->takeAlertEvents().empty());
}

TEST_CASE_METHOD(TestAlerter,
                 "A dropout of a device gives an OFFLINE event",
                 "[Alerter][testSilenceEvent]")
{
    // two devices send a sample
    openFeed(feedEndpoint);
    const std::unique_ptr<Alerter::Alerter> alerter = createAlerter();
    REQUIRE(alerter->start());
    REQUIRE(waitForSubscriptions(1));
    sendSample("site1.dev0001.temp", 1, 20.0);
    sendSample("site1.dev0002.temp", 1, 20.0);
    REQUIRE(waitForSamples(*alerter, 2));

    // the second device keeps sending while the clock moves on
    mockClock.advanceTime(8s);
    sendSample("site1.dev0002.temp", 2, 21.0);
    REQUIRE(waitForSamples(*alerter, 3));

    // the first one was silent for more than 10 seconds, the second one was not
    mockClock.advanceTime(5s);
    std::vector<AlertRules::AlertEvent> alertEvents;
    REQUIRE(waitForEvents(*alerter, 1, alertEvents));
    REQUIRE(alertEvents.size() == static_cast<size_t>(1));
    REQUIRE(alertEvents.at(0).subject == "site1.dev0001");
    REQUIRE(alertEvents.at(0).previousAlertStateType == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::OFFLINE);
    REQUIRE(alertEvents.at(0).wallTime >= StartWallTime + 13s);

    // the device comes back with its next sample
    sendSample("site1.dev0001.temp", 2, 22.0);
    REQUIRE(waitForEvents(*alerter, 2, alertEvents));
    REQUIRE(alertEvents.at(1).subject == "site1.dev0001");
    REQUIRE(alertEvents.at(1).previousAlertStateType == FleetDefinitions::AlertStateType::OFFLINE);
    REQUIRE(alertEvents.at(1).alertStateType == FleetDefinitions::AlertStateType::NORMAL);
}

TEST_CASE_METHOD(TestAlerter, "A gap of the feed is counted and reported", "[Alerter][testGap]")
{
    // sequences 1 and 2 of a topic arrive
    openFeed(feedEndpoint);
    const std::unique_ptr<Alerter::Alerter> alerter = createAlerter();
    REQUIRE(alerter->start());
    REQUIRE(waitForSubscriptions(1));
    sendSample("site1.dev0001.temp", 1, 20.0);
    sendSample("site1.dev0001.temp", 2, 20.0);

    // the sequences 3 and 4 are lost
    sendSample("site1.dev0001.temp", 5, 20.0);
    REQUIRE(waitForSamples(*alerter, 3));
    REQUIRE(alerter->getAlerterStatistics().gapCount == static_cast<uint64_t>(2));

    // a duplicate is dropped and the gap of another topic adds up
    sendSample("site1.dev0001.temp", 5, 20.0);
    sendSample("site1.dev0002.temp", 1, 20.0);
    sendSample("site1.dev0002.temp", 8, 20.0);
    REQUIRE(waitForSamples(*alerter, 5));
    Alerter::AlerterStatistics alerterStatistics = alerter->getAlerterStatistics();
    REQUIRE(alerterStatistics.sampleCount == static_cast<uint64_t>(5));
    REQUIRE(alerterStatistics.gapCount == static_cast<uint64_t>(8));

    // a restarted proxy counts from 1 again, that is no gap
    sendSample("site1.dev0001.temp", 1, 20.0);
    REQUIRE(waitForSamples(*alerter, 6));
    alerterStatistics = alerter->getAlerterStatistics();
    REQUIRE(alerterStatistics.gapCount == static_cast<uint64_t>(8));
}

TEST_CASE_METHOD(TestAlerter,
                 "A silent feed is subscribed again with a bounded backoff",
                 "[Alerter][testResubscribe]")
{
    // one device is heard once, its silence ends long after every retry
    rulesText = "silence site1. 3600\n";
    openFeed(feedEndpoint);
    const std::unique_ptr<Alerter::Alerter> alerter = createAlerter();
    REQUIRE(alerter->start());
    REQUIRE(waitForSubscriptions(1));
    sendSample("site1.dev0001.temp", 1, 20.0);
    REQUIRE(waitForSamples(*alerter, 1));
    REQUIRE(alerter->getAlerterStatistics().resubscribeCount == static_cast<uint64_t>(0));

    // the clock passes the silence of the live feed, the subscription is sent again
    mockClock.advanceTime(FleetSettings::LIVE_SILENCE_MSEC);
    REQUIRE(TestSupport::waitFor(
        [&alerter]() { return alerter->getAlerterStatistics().resubscribeCount >= 1; }));
    REQUIRE(waitForSubscriptions(2, "+site1."));

    // the silence goes on and every retry follows after its backoff, which never exceeds the delay ceiling
    static constexpr uint64_t attemptCount = Settings::MAXIMUM_RETRY_COUNT + 1;
    for (uint64_t attempt = 2; attempt <= attemptCount; ++attempt) {
        mockClock.advanceTime(Settings::RETRY_MAXIMUM_DELAY_MSEC);
        REQUIRE(TestSupport::waitFor([&alerter, attempt]() {
            return alerter->getAlerterStatistics().resubscribeCount >= attempt;
        }));
    }
    REQUIRE(waitForSubscriptions(attemptCount + 1, "+site1."));

    // the retries are used up, the check that turns the silent device offline sends no subscription
    static constexpr std::chrono::milliseconds deviceSilence = 3600s;
    mockClock.advanceTime(deviceSilence);
    std::vector<AlertRules::AlertEvent> alertEvents;
    REQUIRE(waitForEvents(*alerter, 1, alertEvents));
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::OFFLINE);
    REQUIRE(alerter->getAlerterStatistics().resubscribeCount == attemptCount);

    // a heard feed starts the retries of the next silence from the first one
    sendSample("site1.dev0001.temp", 2, 20.0);
    REQUIRE(waitForSamples(*alerter, 2));
    REQUIRE(alerter->getAlerterStatistics().resubscribeCount == attemptCount);
    mockClock.advanceTime(FleetSettings::LIVE_SILENCE_MSEC);
    REQUIRE(TestSupport::waitFor([&alerter]() {
        return alerter->getAlerterStatistics().resubscribeCount >= attemptCount + 1;
    }));
}

TEST_CASE_METHOD(TestAlerter, "Rules that do not parse fail the start", "[Alerter][testBadRules]")
{
    // a rules text with a wrong line
    rulesText = "threshold site1. temp above 35 45\nthreshold site1. temp above forty 45\n";
    openFeed(feedEndpoint);
    const std::unique_ptr<Alerter::Alerter> alerter = createAlerter();
    REQUIRE_FALSE(alerter->start());
    REQUIRE_FALSE(alerter->getRunning());
    REQUIRE(alerter->getAlerterStatistics().sampleCount == static_cast<uint64_t>(0));

    // the alerter did not subscribe, its subscriber was never opened
    std::vector<zmq::message_t> frames;
    REQUIRE(feedSocket->receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);

    // an endpoint that is no endpoint fails the start as well
    rulesText = "silence site1. 10\n";
    const std::string otherName = "alerter-other";
    const std::string otherEndpoint = "not an endpoint";
    const std::unique_ptr<Alerter::Alerter> otherAlerter(
        new Alerter::Alerter(*context,
                             mockClock,
                             otherName,
                             otherEndpoint,
                             std::vector<std::string>({"site1."}),
                             rulesText,
                             SocketOptions::SocketOptions(),
                             7));
    REQUIRE_FALSE(otherAlerter->start());
}

TEST_CASE_METHOD(TestAlerter,
                 "Waiting events are bounded and the oldest are dropped and counted",
                 "[Alerter][testEventBound]")
{
    // every sample of one topic changes its state, so every sample is an event
    openFeed(feedEndpoint);
    const std::unique_ptr<Alerter::Alerter> alerter = createAlerter();
    REQUIRE(alerter->start());
    REQUIRE(waitForSubscriptions(1));
    const size_t eventCount = FleetSettings::MAXIMUM_ALERTER_PENDING_COUNT + 500;
    static constexpr size_t batchSize = 250;
    for (size_t sent = 0; sent < eventCount; sent += batchSize) {
        for (size_t index = sent; index < sent + batchSize; ++index) {
            sendSample("site1.dev0001.temp",
                       index + 1,
                       index % 2 == 0 ? 36.0 : 20.0,
                       std::chrono::milliseconds(static_cast<int64_t>(index)));
        }
        REQUIRE(waitForSamples(*alerter, sent + batchSize));
    }

    // the newest events wait, the oldest ones are counted as dropped
    const Alerter::AlerterStatistics alerterStatistics = alerter->getAlerterStatistics();
    REQUIRE(alerterStatistics.sampleCount == static_cast<uint64_t>(eventCount));
    REQUIRE(alerterStatistics.eventCount == static_cast<uint64_t>(eventCount));
    REQUIRE(alerterStatistics.pendingEventCount
            == static_cast<uint64_t>(FleetSettings::MAXIMUM_ALERTER_PENDING_COUNT));
    REQUIRE(alerterStatistics.droppedEventCount == static_cast<uint64_t>(500));
    const std::vector<AlertRules::AlertEvent> alertEvents = alerter->takeAlertEvents();
    REQUIRE(alertEvents.size() == FleetSettings::MAXIMUM_ALERTER_PENDING_COUNT);
    REQUIRE(alertEvents.front().wallTime == 500ms);
    REQUIRE(alertEvents.back().wallTime
            == std::chrono::milliseconds(static_cast<int64_t>(eventCount - 1)));
    REQUIRE(alerter->getAlerterStatistics().pendingEventCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(
    TestAlerter,
    "A message of another type, a broken body and an unknown sensor are counted and skipped",
    "[Alerter][testSkipped]")
{
    // a message of another type on a topic of the subscription
    openFeed(feedEndpoint);
    const std::unique_ptr<Alerter::Alerter> alerter = createAlerter();
    REQUIRE(alerter->start());
    REQUIRE(waitForSubscriptions(1));
    sendMessage("site1.dev0001.temp",
                1,
                FleetDefinitions::FleetMessageType::PRESENCE_UPDATE,
                std::vector<uint8_t>({0x90}));
    REQUIRE(TestSupport::waitFor(
        [&alerter]() { return alerter->getAlerterStatistics().skippedCount >= 1; }));

    // a sample whose body is no sample
    sendMessage("site1.dev0001.temp",
                2,
                FleetDefinitions::FleetMessageType::SAMPLE,
                std::vector<uint8_t>({0xC0}));
    REQUIRE(TestSupport::waitFor(
        [&alerter]() { return alerter->getAlerterStatistics().skippedCount >= 2; }));

    // frames that are no publication
    std::vector<zmq::message_t> frames;
    frames.emplace_back("site1.dev0001.temp", 18);
    REQUIRE(feedSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor(
        [&alerter]() { return alerter->getAlerterStatistics().skippedCount >= 3; }));

    // a sample of a sensor that only the silence rule watches is checked and not skipped
    FleetMessages::SampleValue sampleValue;
    sampleValue.sensorKindType = FleetDefinitions::SensorKindType::PRESSURE;
    sampleValue.value = 1000.0;
    const FleetMessages::Sample sample(sampleValue);
    sendMessage("site1.dev0001.pres",
                1,
                FleetDefinitions::FleetMessageType::SAMPLE,
                sample.getBytes());
    REQUIRE(waitForSamples(*alerter, 1));
    const Alerter::AlerterStatistics alerterStatistics = alerter->getAlerterStatistics();
    REQUIRE(alerterStatistics.skippedCount == static_cast<uint64_t>(3));
    REQUIRE(alerterStatistics.eventCount == static_cast<uint64_t>(0));

    // the alerter still takes the next sample
    sendSample("site1.dev0001.temp", 3, 50.0);
    std::vector<AlertRules::AlertEvent> alertEvents;
    REQUIRE(waitForEvents(*alerter, 1, alertEvents));
    REQUIRE(alertEvents.at(0).alertStateType == FleetDefinitions::AlertStateType::ALARM);
}

TEST_CASE_METHOD(TestAlerter,
                 "The alerter restarts with fresh rules and a new subscription",
                 "[Alerter][testRestart]")
{
    // an alarm in the first run
    openFeed(feedEndpoint);
    const std::unique_ptr<Alerter::Alerter> alerter = createAlerter();
    REQUIRE(alerter->start());
    REQUIRE(waitForSubscriptions(1));
    sendSample("site1.dev0001.temp", 1, 50.0);
    std::vector<AlertRules::AlertEvent> alertEvents;
    REQUIRE(waitForEvents(*alerter, 1, alertEvents));
    alerter->stop();
    REQUIRE_FALSE(alerter->getRunning());

    // the second run subscribes again and starts from NORMAL
    REQUIRE(alerter->start());
    REQUIRE(waitForSubscriptions(2, "+site1."));
    sendSample("site1.dev0001.temp", 2, 50.0);
    REQUIRE(waitForEvents(*alerter, 2, alertEvents));
    REQUIRE(alertEvents.at(1).previousAlertStateType == FleetDefinitions::AlertStateType::NORMAL);
    REQUIRE(alertEvents.at(1).alertStateType == FleetDefinitions::AlertStateType::ALARM);
}

TEST_CASE_METHOD(TestAlerter,
                 "A CURVE feed is read by the allowed key only and the refused key gets nothing",
                 "[Alerter][testSecurity]")
{
    // a ZAP request has more frames than the small-limit build lets a socket receive
    static constexpr size_t zapRequestFrameCount = 7;
    if (Settings::MaximumFrameCount < zapRequestFrameCount) {
        SKIP("The maximum frame count of this build is below the frames of a ZAP request");
    }

    // the keys of the proxy, the alerter and a stranger
    CurveKeyPair::CurveKeyPair proxyKeys;
    CurveKeyPair::CurveKeyPair alerterKeys;
    CurveKeyPair::CurveKeyPair strangerKeys;
    REQUIRE(CurveKeys::generate(proxyKeys) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(CurveKeys::generate(alerterKeys) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(CurveKeys::generate(strangerKeys) == CurveKeys::KeyStatusType::VALID);

    // the ZAP handler of the context allows the alerter key in the domain of the alerter
    const std::string keyName = "alerter";
    AccessPolicy::AccessPolicy accessPolicy;
    accessPolicy.addDomain(std::string(FleetSettings::ALERTER_ZAP_DOMAIN));
    accessPolicy.allowCurveKey(std::string(FleetSettings::ALERTER_ZAP_DOMAIN),
                               keyName,
                               alerterKeys.publicKey);
    ZapHandler::ZapHandler zapHandler(*context, mockClock, accessPolicy);
    REQUIRE(zapHandler.start());

    // the feed is the CURVE server in that domain
    SocketOptions::SocketOptions serverOptions;
    serverOptions.lingerTimeout = std::chrono::milliseconds::zero();
    serverOptions.mechanismType = Definitions::MechanismType::CURVE;
    serverOptions.curveServer = true;
    serverOptions.curvePublicKey = proxyKeys.publicKey;
    serverOptions.curveSecretKey = proxyKeys.secretKey;
    serverOptions.zapDomain = std::string(FleetSettings::ALERTER_ZAP_DOMAIN);
    serverOptions.xpubVerbose = true;
    REQUIRE(feedSocket->open(serverOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(feedSocket->bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    const std::string endpoint = feedSocket->getLastEndpoint();

    // the stranger is denied by ZAP and receives nothing
    SocketOptions::SocketOptions strangerOptions;
    strangerOptions.lingerTimeout = std::chrono::milliseconds::zero();
    strangerOptions.mechanismType = Definitions::MechanismType::CURVE;
    strangerOptions.curvePublicKey = strangerKeys.publicKey;
    strangerOptions.curveSecretKey = strangerKeys.secretKey;
    strangerOptions.curveServerKey = proxyKeys.publicKey;
    const std::string strangerName = "alerter-stranger";
    const std::unique_ptr<Alerter::Alerter> strangerAlerter(
        new Alerter::Alerter(*context,
                             mockClock,
                             strangerName,
                             endpoint,
                             std::vector<std::string>({"site1."}),
                             rulesText,
                             strangerOptions,
                             7));
    REQUIRE(strangerAlerter->start());
    REQUIRE(TestSupport::waitFor([&zapHandler]() { return zapHandler.getDeniedCount() >= 1; }));

    // the alerter with the allowed key connects and its subscription arrives
    SocketOptions::SocketOptions alerterOptions;
    alerterOptions.lingerTimeout = std::chrono::milliseconds::zero();
    alerterOptions.mechanismType = Definitions::MechanismType::CURVE;
    alerterOptions.curvePublicKey = alerterKeys.publicKey;
    alerterOptions.curveSecretKey = alerterKeys.secretKey;
    alerterOptions.curveServerKey = proxyKeys.publicKey;
    const std::string allowedName = "alerter-allowed";
    const std::unique_ptr<Alerter::Alerter> allowedAlerter(
        new Alerter::Alerter(*context,
                             mockClock,
                             allowedName,
                             endpoint,
                             std::vector<std::string>({"site1."}),
                             rulesText,
                             alerterOptions,
                             7));
    REQUIRE(allowedAlerter->start());
    REQUIRE(waitForSubscriptions(1));
    REQUIRE(zapHandler.getAllowedCount() >= static_cast<uint64_t>(1));

    // the sample reaches the allowed alerter only
    sendSample("site1.dev0001.temp", 1, 50.0);
    REQUIRE(waitForSamples(*allowedAlerter, 1));
    std::vector<AlertRules::AlertEvent> alertEvents;
    REQUIRE(waitForEvents(*allowedAlerter, 1, alertEvents));
    REQUIRE(strangerAlerter->getAlerterStatistics().sampleCount == static_cast<uint64_t>(0));
    REQUIRE(subscriptionMessages.size() == static_cast<size_t>(1));
}
