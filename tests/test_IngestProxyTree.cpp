#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../apps/fleet/include/IngestProxy.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/ShardMap.h"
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
     * Mock subscriber handler that records the sequence of every publication per topic and every gap.
     */
    MockSubscriberHandler()
        : SubscriberHandler::SubscriberHandler()
        , sequences()
        , gaps()
        , publicationCount(0)
        , missingCount(0)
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
     * Record the sequence of the publication.
     */
    void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope) final
    {
        // keep track of the publication
        this->sequences[topic].push_back(envelope.getRequestId());
        ++this->publicationCount;
    }

    /*
     * Record the gap as a text of the topic and both ends.
     */
    void onReceivedGap(const std::string &topic,
                       const uint64_t firstMissing,
                       const uint64_t lastMissing) final
    {
        // keep track of the gap
        this->gaps.push_back(topic + " " + std::to_string(firstMissing) + "-"
                             + std::to_string(lastMissing));
        this->missingCount += lastMissing - firstMissing + 1;
    }

public:
    /*
     * Get the sequences of a topic in their order of arrival.
     */
    [[nodiscard]] std::vector<uint64_t> getSequences(const std::string &topic) const
    {
        // topic must have a publication
        const std::map<std::string, std::vector<uint64_t>>::const_iterator topicSequences
            = this->sequences.find(topic);
        if (topicSequences == this->sequences.cend()) {
            return {};
        }

        // expose the sequences
        return topicSequences->second;
    }

    /*
     * Get the newest sequence of a topic, zero for a topic without a publication.
     */
    [[nodiscard]] uint64_t getLastSequence(const std::string &topic) const
    {
        // topic must have a publication
        const std::vector<uint64_t> topicSequences = this->getSequences(topic);
        if (topicSequences.empty()) {
            return 0;
        }

        // expose the newest sequence
        return topicSequences.back();
    }

    /*
     * Get the topics with a publication.
     */
    [[nodiscard]] std::set<std::string> getTopics() const
    {
        // collect the keys
        std::set<std::string> topics;
        std::transform(this->sequences.cbegin(),
                       this->sequences.cend(),
                       std::inserter(topics, topics.end()),
                       [](const std::pair<const std::string, std::vector<uint64_t>> &topicSequences) {
                           // the topic of the entry
                           return topicSequences.first;
                       });
        return topics;
    }

    /*
     * Get the recorded gaps.
     */
    [[nodiscard]] const std::vector<std::string> &getGaps() const
    {
        // expose the gaps
        return this->gaps;
    }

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

private:
    std::map<std::string, std::vector<uint64_t>> sequences; // sequences of every topic
    std::vector<std::string> gaps;                          // texts of the gaps
    uint64_t publicationCount;                              // publications received
    uint64_t missingCount;                                  // publications missed
};

} // namespace

class TestIngestProxyTree
{
public:
    /*
     * Proxy tree test fixture: two regional proxies feeding a central one over inproc endpoints.
     * A regional proxy connects its upstream XPUB to the XSUB of the central proxy.
     * XPUB sockets play the devices, so the test knows when a subscription reached them.
     */
    TestIngestProxyTree()
        : mockClock(StartTime, StartWallTime)
        , context(nullptr)
        , centralIngestEndpoint(
              TestSupport::getUniqueInprocEndpoint("ingestproxytree-centralingest"))
        , centralPublicEndpoint(
              TestSupport::getUniqueInprocEndpoint("ingestproxytree-centralpublic"))
        , ingestProxyConfiguration()
    {
        // initialize context
        this->context.reset(new Context::Context());

        // the central proxy listens on the inproc endpoints of the test
        this->ingestProxyConfiguration.ingestEndpoint = this->centralIngestEndpoint;
        this->ingestProxyConfiguration.publicEndpoint = this->centralPublicEndpoint;
    }
    ~TestIngestProxyTree()
    {
        // close the context after every socket of the test
        this->context.reset(nullptr);
    }

    /*
     * Create the central proxy of the configuration of the test.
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
     * Create a regional proxy that feeds the central proxy, its public endpoint is a new inproc one.
     */
    [[nodiscard]] std::unique_ptr<IngestProxy::IngestProxy> createRegionalProxy(
        const std::string_view regionName,
        const std::string &ingestEndpoint,
        const size_t prefixDepth)
    {
        // the regional proxy connects its upstream XPUB to the central XSUB
        IngestProxy::IngestProxyConfiguration regionalConfiguration;
        regionalConfiguration.ingestEndpoint = ingestEndpoint;
        regionalConfiguration.publicEndpoint = TestSupport::getUniqueInprocEndpoint(
            "ingestproxytree-" + std::string(regionName) + "public");
        regionalConfiguration.upstreamEndpoint = this->centralIngestEndpoint;
        regionalConfiguration.prefixDepth = prefixDepth;
        return std::unique_ptr<IngestProxy::IngestProxy>(
            new IngestProxy::IngestProxy(*this->context,
                                         this->mockClock,
                                         regionName,
                                         regionalConfiguration));
    }

    /*
     * Open an XPUB that plays a device and connect it to the XSUB of a proxy.
     */
    [[nodiscard]] bool openDevice(Socket::Socket &deviceSocket,
                                  const std::string &endpoint,
                                  const int sendHighWaterMark) const
    {
        // device must open and connect
        SocketOptions::SocketOptions deviceSocketOptions;
        deviceSocketOptions.sendHighWaterMark = sendHighWaterMark;
        return deviceSocket.open(deviceSocketOptions) == Definitions::SocketStatusType::OPENED
               && deviceSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED;
    }

    /*
     * Receive the subscription messages that reached a device, a subscribe is "+prefix" and an unsubscribe "-prefix".
     */
    void receiveSubscriptions(Socket::Socket &deviceSocket,
                              std::vector<std::string> &subscriptions) const
    {
        // receive until the device has no message
        std::vector<zmq::message_t> frames;
        while (deviceSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            // message must be a flag byte and a prefix
            const std::string subscription = frames.at(0).to_string();
            if (subscription.empty()) {
                continue;
            }

            // keep the subscription as a readable text
            subscriptions.push_back((subscription.at(0) == SubscribeFlag ? "+" : "-")
                                    + subscription.substr(1));
        }
    }

    /*
     * Wait until a subscription message reached a device.
     */
    [[nodiscard]] bool waitForSubscription(Socket::Socket &deviceSocket,
                                           const std::string &subscription) const
    {
        // receive until the subscription arrives
        std::vector<std::string> subscriptions;
        return TestSupport::waitFor([this, &deviceSocket, &subscription, &subscriptions]() {
            // the subscription is among the received ones
            receiveSubscriptions(deviceSocket, subscriptions);
            return std::find(subscriptions.cbegin(), subscriptions.cend(), subscription)
                   != subscriptions.cend();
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

    /*
     * Get the messages that the published prefix counters of a proxy counted.
     */
    [[nodiscard]] static uint64_t getCountedMessageCount(const IngestProxy::IngestProxy &ingestProxy)
    {
        // add the message counts of every prefix
        const std::map<std::string, IngestProxy::PrefixCounter> prefixCounters
            = ingestProxy.getPrefixCounters();
        return std::accumulate(prefixCounters.cbegin(),
                               prefixCounters.cend(),
                               static_cast<uint64_t>(0),
                               [](const uint64_t count,
                                  const std::pair<const std::string, IngestProxy::PrefixCounter>
                                      &prefixCounter) {
                                   // count of the prefix
                                   return count + prefixCounter.second.messageCount;
                               });
    }

    // delete copy and move operators
    TestIngestProxyTree(const TestIngestProxyTree &other) = delete;
    TestIngestProxyTree &operator=(const TestIngestProxyTree &other) = delete;
    TestIngestProxyTree(TestIngestProxyTree &&other) noexcept = delete;
    TestIngestProxyTree &operator=(TestIngestProxyTree &&other) noexcept = delete;

protected:
    static constexpr std::string_view WorkerName = "central";      // name of the worker under test
    static constexpr std::chrono::milliseconds StartTime = 1000ms; // steady time of the start
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms;                              // wall time of the start
    static constexpr double SampleTemperature = 21.5;   // value of every sample of the tests
    static constexpr char SubscribeFlag = 1;            // first byte of a subscribe message
    static constexpr size_t DevicePrefixDepth = 2;      // topic levels of the prefix of a device
    static constexpr int DeviceSendHighWaterMark = 100; // queued publications of a device
    static constexpr std::string_view NorthRegion = "north"; // name of the first region
    static constexpr std::string_view SouthRegion = "south"; // name of the second region
    static constexpr std::string_view WestRegion = "west";   // name of the region that joins late

protected:
    MockClock::MockClock mockClock; // clock that the test moves, read by the worker thread
    std::unique_ptr<Context::Context> context; // context of the test
    const std::string centralIngestEndpoint;   // inproc endpoint of the centralIngest socket
    const std::string centralPublicEndpoint;   // inproc endpoint of the centralPublic socket
    IngestProxy::IngestProxyConfiguration
        ingestProxyConfiguration; // configuration of the central proxy
};

TEST_CASE_METHOD(TestIngestProxyTree,
                 "A subscriber of the central proxy gets the publications of both regions",
                 "[IngestProxyTree][testTwoTiers]")
{
    // the central proxy and two regions that feed it
    std::unique_ptr<IngestProxy::IngestProxy> centralProxy = createIngestProxy();
    REQUIRE(centralProxy->start());
    std::unique_ptr<IngestProxy::IngestProxy> northProxy
        = createRegionalProxy(NorthRegion,
                              TestSupport::getUniqueInprocEndpoint("ingestproxytree-northingest"),
                              FleetSettings::DEFAULT_PREFIX_DEPTH);
    std::unique_ptr<IngestProxy::IngestProxy> southProxy
        = createRegionalProxy(SouthRegion,
                              TestSupport::getUniqueInprocEndpoint("ingestproxytree-southingest"),
                              FleetSettings::DEFAULT_PREFIX_DEPTH);
    REQUIRE(northProxy->start());
    REQUIRE(southProxy->start());

    // a dashboard of everything on the central proxy, its subscription reaches a device of every region
    MockSubscriberHandler dashboardHandler;
    Subscriber::Subscriber dashboardSubscriber(*context, dashboardHandler, "dashboard", false);
    REQUIRE(dashboardSubscriber.open(centralPublicEndpoint)
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(dashboardSubscriber.subscribe("") == Definitions::SocketStatusType::OPENED);
    Socket::Socket northDevice(*context, Definitions::SocketType::XPUB, "northdevice");
    Socket::Socket southDevice(*context, Definitions::SocketType::XPUB, "southdevice");
    REQUIRE(openDevice(northDevice, northProxy->getIngestEndpoint(), DeviceSendHighWaterMark));
    REQUIRE(openDevice(southDevice, southProxy->getIngestEndpoint(), DeviceSendHighWaterMark));
    REQUIRE(waitForSubscription(northDevice, "+"));
    REQUIRE(waitForSubscription(southDevice, "+"));

    // both devices publish, the dashboard gets every publication in the order of its topic
    static constexpr uint64_t publicationCount = 3;
    const std::string northTopic
        = FleetDefinitions::getTopic(FleetDefinitions::getDeviceName(1, 1),
                                     FleetDefinitions::SensorKindType::TEMPERATURE);
    const std::string southTopic
        = FleetDefinitions::getTopic(FleetDefinitions::getDeviceName(2, 1),
                                     FleetDefinitions::SensorKindType::TEMPERATURE);
    for (uint64_t sequence = 1; sequence <= publicationCount; ++sequence) {
        REQUIRE(publishSample(northDevice, northTopic, sequence));
        REQUIRE(publishSample(southDevice, southTopic, sequence));
    }
    REQUIRE(TestSupport::waitFor([this, &dashboardSubscriber, &dashboardHandler]() {
        // every publication of both regions arrived
        receivePublications(dashboardSubscriber);
        return dashboardHandler.getPublicationCount() == 2 * publicationCount;
    }));
    REQUIRE(dashboardHandler.getSequences(northTopic) == std::vector<uint64_t>({1, 2, 3}));
    REQUIRE(dashboardHandler.getSequences(southTopic) == std::vector<uint64_t>({1, 2, 3}));
    REQUIRE(dashboardHandler.getGaps().empty());

    // every region sent its own publications up, the central proxy got them all
    REQUIRE(TestSupport::waitFor([&northProxy, &southProxy, &centralProxy]() {
        // the counters reach every publication
        return northProxy->getIngestStatistics().upstreamSentCount == publicationCount
               && southProxy->getIngestStatistics().upstreamSentCount == publicationCount
               && centralProxy->getIngestStatistics().forwardedCount == 2 * publicationCount;
    }));
    const IngestProxy::IngestStatistics centralStatistics = centralProxy->getIngestStatistics();
    REQUIRE(centralStatistics.ingestCount == 2 * publicationCount);
    REQUIRE(centralStatistics.malformedCount == static_cast<uint64_t>(0));
    REQUIRE(centralStatistics.subscriptionCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestIngestProxyTree,
                 "A subscription travels from the central proxy down to the regional XSUB",
                 "[IngestProxyTree][testSubscriptionDownTheTree]")
{
    // the central proxy, a region with a device and a local dashboard
    std::unique_ptr<IngestProxy::IngestProxy> centralProxy = createIngestProxy();
    REQUIRE(centralProxy->start());
    std::unique_ptr<IngestProxy::IngestProxy> northProxy
        = createRegionalProxy(NorthRegion,
                              TestSupport::getUniqueInprocEndpoint("ingestproxytree-northingest"),
                              FleetSettings::DEFAULT_PREFIX_DEPTH);
    REQUIRE(northProxy->start());
    Socket::Socket northDevice(*context, Definitions::SocketType::XPUB, "northdevice");
    REQUIRE(openDevice(northDevice, northProxy->getIngestEndpoint(), DeviceSendHighWaterMark));
    const std::string sitePrefix = FleetDefinitions::getSiteName(1) + ".";

    // a central dashboard subscribes, the subscription goes down through both proxies to the device
    MockSubscriberHandler centralHandler;
    Subscriber::Subscriber centralSubscriber(*context, centralHandler, "central", false);
    REQUIRE(centralSubscriber.open(centralPublicEndpoint)
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(centralSubscriber.subscribe(sitePrefix) == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscription(northDevice, "+" + sitePrefix));
    REQUIRE(TestSupport::waitFor([&centralProxy, &northProxy]() {
        // both proxies counted the subscription once
        return centralProxy->getIngestStatistics().subscriptionCount == 1
               && northProxy->getIngestStatistics().subscriptionCount == 1;
    }));

    // a local dashboard of the same prefix adds a hold in the region, the device hears nothing new
    MockSubscriberHandler localHandler;
    Subscriber::Subscriber localSubscriber(*context, localHandler, "local", false);
    REQUIRE(localSubscriber.open(northProxy->getPublicEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(localSubscriber.subscribe(sitePrefix) == Definitions::SocketStatusType::OPENED);
    REQUIRE(TestSupport::waitFor([&northProxy]() {
        // the region counts the second hold
        return northProxy->getIngestStatistics().subscriptionCount == 2;
    }));
    std::vector<std::string> subscriptions;
    receiveSubscriptions(northDevice, subscriptions);
    REQUIRE(subscriptions.empty());

    // the central dashboard leaves, the region keeps the prefix for its local dashboard
    REQUIRE(centralSubscriber.unsubscribe(sitePrefix) == Definitions::SocketStatusType::OPENED);
    REQUIRE(TestSupport::waitFor([&northProxy]() {
        // the unsubscribe came down from the central proxy
        return northProxy->getIngestStatistics().unsubscriptionCount == 1;
    }));
    receiveSubscriptions(northDevice, subscriptions);
    REQUIRE(subscriptions.empty());

    // a publication reaches the local dashboard only, nothing goes up any more
    const std::string topic
        = FleetDefinitions::getTopic(FleetDefinitions::getDeviceName(1, 1),
                                     FleetDefinitions::SensorKindType::TEMPERATURE);
    REQUIRE(publishSample(northDevice, topic, 1));
    REQUIRE(TestSupport::waitFor([this, &localSubscriber, &localHandler]() {
        // the local dashboard got the publication
        receivePublications(localSubscriber);
        return localHandler.getPublicationCount() == 1;
    }));
    REQUIRE(northProxy->getIngestStatistics().upstreamSentCount == static_cast<uint64_t>(0));
    receivePublications(centralSubscriber);
    REQUIRE(centralHandler.getPublicationCount() == static_cast<uint64_t>(0));

    // the local dashboard leaves as the last one, the device hears the unsubscribe
    REQUIRE(localSubscriber.unsubscribe(sitePrefix) == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscription(northDevice, "-" + sitePrefix));
}

TEST_CASE_METHOD(TestIngestProxyTree,
                 "Topics are sharded over the regional proxies by prefix and stay there",
                 "[IngestProxyTree][testTopicShards]")
{
    // a ring of two regions, every device goes to the region of its prefix
    static constexpr uint32_t shardSeed = 7;
    static constexpr size_t siteCount = 4;
    static constexpr size_t siteDeviceCount = 5;
    ShardMap::ShardMap shardMap(shardSeed, FleetSettings::SHARD_VIRTUAL_NODE_COUNT);
    REQUIRE(shardMap.addShard(std::string(NorthRegion)));
    REQUIRE(shardMap.addShard(std::string(SouthRegion)));
    std::map<std::string, std::string> deviceShards;
    for (size_t siteNumber = 1; siteNumber <= siteCount; ++siteNumber) {
        for (size_t deviceNumber = 1; deviceNumber <= siteDeviceCount; ++deviceNumber) {
            const std::string deviceName = FleetDefinitions::getDeviceName(siteNumber, deviceNumber);
            std::string shardName;
            REQUIRE(shardMap.getShard(FleetDefinitions::getDevicePrefix(deviceName), shardName));
            deviceShards.emplace(deviceName, shardName);
        }
    }
    std::set<std::string> northPrefixes;
    std::set<std::string> southPrefixes;
    for (std::map<std::string, std::string>::const_iterator deviceShard = deviceShards.cbegin();
         deviceShard != deviceShards.cend();
         ++deviceShard) {
        std::set<std::string> &prefixes = deviceShard->second == NorthRegion ? northPrefixes
                                                                             : southPrefixes;
        prefixes.insert(FleetDefinitions::getDevicePrefix(deviceShard->first));
    }
    CAPTURE(northPrefixes, southPrefixes);
    REQUIRE_FALSE(northPrefixes.empty());
    REQUIRE_FALSE(southPrefixes.empty());

    // the central proxy, both regions with a counter per device and a dashboard of everything
    std::unique_ptr<IngestProxy::IngestProxy> centralProxy = createIngestProxy();
    REQUIRE(centralProxy->start());
    std::unique_ptr<IngestProxy::IngestProxy> northProxy
        = createRegionalProxy(NorthRegion,
                              TestSupport::getUniqueInprocEndpoint("ingestproxytree-northingest"),
                              DevicePrefixDepth);
    std::unique_ptr<IngestProxy::IngestProxy> southProxy
        = createRegionalProxy(SouthRegion,
                              TestSupport::getUniqueInprocEndpoint("ingestproxytree-southingest"),
                              DevicePrefixDepth);
    REQUIRE(northProxy->start());
    REQUIRE(southProxy->start());
    MockSubscriberHandler dashboardHandler;
    Subscriber::Subscriber dashboardSubscriber(*context, dashboardHandler, "dashboard", false);
    REQUIRE(dashboardSubscriber.open(centralPublicEndpoint)
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(dashboardSubscriber.subscribe("") == Definitions::SocketStatusType::OPENED);

    // every device connects to its region and publishes twice
    std::vector<std::unique_ptr<Socket::Socket>> deviceSockets;
    std::set<std::string> topics;
    for (std::map<std::string, std::string>::const_iterator deviceShard = deviceShards.cbegin();
         deviceShard != deviceShards.cend();
         ++deviceShard) {
        deviceSockets.emplace_back(
            new Socket::Socket(*context, Definitions::SocketType::XPUB, deviceShard->first));
        const std::string endpoint = deviceShard->second == NorthRegion
                                         ? northProxy->getIngestEndpoint()
                                         : southProxy->getIngestEndpoint();
        REQUIRE(openDevice(*deviceSockets.back(), endpoint, DeviceSendHighWaterMark));
        REQUIRE(waitForSubscription(*deviceSockets.back(), "+"));
        const std::string topic
            = FleetDefinitions::getTopic(deviceShard->first,
                                         FleetDefinitions::SensorKindType::TEMPERATURE);
        topics.insert(topic);
        REQUIRE(publishSample(*deviceSockets.back(), topic, 1));
        REQUIRE(publishSample(*deviceSockets.back(), topic, 2));
    }

    // the dashboard of the central proxy gets every topic of both regions in order
    REQUIRE(TestSupport::waitFor([this, &dashboardSubscriber, &dashboardHandler, &deviceShards]() {
        // every publication arrived
        receivePublications(dashboardSubscriber);
        return dashboardHandler.getPublicationCount() == 2 * deviceShards.size();
    }));
    REQUIRE(dashboardHandler.getTopics() == topics);
    REQUIRE(dashboardHandler.getGaps().empty());

    // every region counted the devices of its shard and no other, after it published the counters of its last poll
    REQUIRE(TestSupport::waitFor([&northProxy, &southProxy, &deviceShards]() {
        // the counters of both regions reach every publication
        return getCountedMessageCount(*northProxy) + getCountedMessageCount(*southProxy)
               == 2 * deviceShards.size();
    }));
    const std::map<std::string, IngestProxy::PrefixCounter> northCounters
        = northProxy->getPrefixCounters();
    const std::map<std::string, IngestProxy::PrefixCounter> southCounters
        = southProxy->getPrefixCounters();
    std::set<std::string> northCounted;
    std::set<std::string> southCounted;
    for (std::map<std::string, IngestProxy::PrefixCounter>::const_iterator prefixCounter
         = northCounters.cbegin();
         prefixCounter != northCounters.cend();
         ++prefixCounter) {
        northCounted.insert(prefixCounter->first);
        REQUIRE(prefixCounter->second.messageCount == static_cast<uint64_t>(2));
    }
    for (std::map<std::string, IngestProxy::PrefixCounter>::const_iterator prefixCounter
         = southCounters.cbegin();
         prefixCounter != southCounters.cend();
         ++prefixCounter) {
        southCounted.insert(prefixCounter->first);
        REQUIRE(prefixCounter->second.messageCount == static_cast<uint64_t>(2));
    }
    REQUIRE(northCounted == northPrefixes);
    REQUIRE(southCounted == southPrefixes);

    // a third region takes some devices, every other device stays where it was
    REQUIRE(shardMap.addShard(std::string(WestRegion)));
    size_t movedCount = 0;
    for (std::map<std::string, std::string>::const_iterator deviceShard = deviceShards.cbegin();
         deviceShard != deviceShards.cend();
         ++deviceShard) {
        std::string shardName;
        REQUIRE(shardMap.getShard(FleetDefinitions::getDevicePrefix(deviceShard->first), shardName));
        if (shardName != deviceShard->second) {
            REQUIRE(shardName == WestRegion);
            ++movedCount;
        }
    }
    CAPTURE(movedCount);
    REQUIRE(movedCount < deviceShards.size());
}

TEST_CASE_METHOD(TestIngestProxyTree,
                 "A regional proxy restart is a gap for the subscribers of the central proxy",
                 "[IngestProxyTree][testRegionalRestart]")
{
    // the central proxy with a dashboard, a region on TCP so its device reconnects after a restart
    std::unique_ptr<IngestProxy::IngestProxy> centralProxy = createIngestProxy();
    REQUIRE(centralProxy->start());
    const std::string sitePrefix = FleetDefinitions::getSiteName(1) + ".";
    MockSubscriberHandler dashboardHandler;
    Subscriber::Subscriber dashboardSubscriber(*context, dashboardHandler, "dashboard", false);
    REQUIRE(dashboardSubscriber.open(centralPublicEndpoint)
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(dashboardSubscriber.subscribe(sitePrefix) == Definitions::SocketStatusType::OPENED);
    std::unique_ptr<IngestProxy::IngestProxy> northProxy
        = createRegionalProxy(NorthRegion,
                              TestSupport::getWildcardEndpoint(),
                              FleetSettings::DEFAULT_PREFIX_DEPTH);
    REQUIRE(northProxy->start());
    const std::string northEndpoint = northProxy->getIngestEndpoint();
    Socket::Socket northDevice(*context, Definitions::SocketType::XPUB, "northdevice");
    REQUIRE(openDevice(northDevice, northEndpoint, DeviceSendHighWaterMark));
    REQUIRE(waitForSubscription(northDevice, "+" + sitePrefix));

    // the first publications arrive
    const std::string topic
        = FleetDefinitions::getTopic(FleetDefinitions::getDeviceName(1, 1),
                                     FleetDefinitions::SensorKindType::TEMPERATURE);
    static constexpr uint64_t firstCount = 3;
    uint64_t sequence = 0;
    while (sequence < firstCount) {
        ++sequence;
        REQUIRE(publishSample(northDevice, topic, sequence));
    }
    REQUIRE(TestSupport::waitFor([this, &dashboardSubscriber, &dashboardHandler, &topic]() {
        // the dashboard got the first publications
        receivePublications(dashboardSubscriber);
        return dashboardHandler.getLastSequence(topic) == firstCount;
    }));

    // the region goes down, the device goes on with more than its queue holds
    northProxy.reset(nullptr);
    static constexpr uint64_t downCount = 3 * static_cast<uint64_t>(DeviceSendHighWaterMark);
    while (sequence < firstCount + downCount) {
        ++sequence;
        REQUIRE(publishSample(northDevice, topic, sequence));
    }

    // the region comes back on its port, the device reconnects and the central proxy subscribes again
    northProxy = createRegionalProxy(NorthRegion,
                                     northEndpoint,
                                     FleetSettings::DEFAULT_PREFIX_DEPTH);
    REQUIRE(TestSupport::waitFor([&northProxy]() {
        // the system frees the port of the closed listener a moment later
        return northProxy->start();
    }));
    REQUIRE(TestSupport::waitFor(
        [this, &northDevice, &topic, &sequence, &dashboardSubscriber, &dashboardHandler]() {
            // publish until a publication after the restart reaches the dashboard
            ++sequence;
            [[maybe_unused]] const bool published = publishSample(northDevice, topic, sequence);
            receivePublications(dashboardSubscriber);
            return dashboardHandler.getLastSequence(topic) > firstCount + downCount;
        }));
    ++sequence;
    REQUIRE(publishSample(northDevice, topic, sequence));
    REQUIRE(
        TestSupport::waitFor([this, &dashboardSubscriber, &dashboardHandler, &topic, &sequence]() {
            // the last publication arrived
            receivePublications(dashboardSubscriber);
            return dashboardHandler.getLastSequence(topic) == sequence;
        }));

    // the dashboard saw the restart as a gap, every sequence is either received or missing
    CAPTURE(dashboardHandler.getGaps());
    WARN("the dashboard missed " << dashboardHandler.getMissingCount() << " of " << sequence
                                 << " publications");
    REQUIRE_FALSE(dashboardHandler.getGaps().empty());
    REQUIRE(dashboardHandler.getMissingCount()
            >= downCount - static_cast<uint64_t>(DeviceSendHighWaterMark));
    REQUIRE(dashboardHandler.getPublicationCount() + dashboardHandler.getMissingCount() == sequence);
    const std::vector<uint64_t> sequences = dashboardHandler.getSequences(topic);
    REQUIRE(std::is_sorted(sequences.cbegin(), sequences.cend()));
}
