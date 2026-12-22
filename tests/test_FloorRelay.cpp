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
#include "../apps/fleet/include/FloorPanel.h"
#include "../apps/fleet/include/FloorRelay.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"
#include "../security/include/Crypto.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestFloorRelay
{
public:
    /*
     * Floor relay test fixture: a manual XPUB that plays the proxy and sends every topic to every subscriber.
     * The relay sends to an epgm group of the loopback, the panels read it there, the key is new for every test.
     */
    TestFloorRelay()
        : hostClock()
        , context(nullptr)
        , upstreamEndpoint(TestSupport::getUniqueInprocEndpoint("floor-upstream"))
        , floorEndpoint(Endpoint::getMulticastEndpoint(Definitions::TransportType::EPGM,
                                                       Settings::LOOPBACK_ADDRESS,
                                                       testGroup,
                                                       testPort))
        , floorKey(Crypto::getRandomBytes(Definitions::AUTHENTICATION_KEY_SIZE))
        , upstreamSocket(nullptr)
        , sequence(0)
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
    ~TestFloorRelay()
    {
        // close the sockets before the context
        this->upstreamSocket.reset(nullptr);

        // close context after every socket of the test
        this->context.reset(nullptr);
    }

    /*
     * Create a relay of the upstream XPUB to the floor with the public prefixes.
     */
    [[nodiscard]] std::unique_ptr<FloorRelay::FloorRelay> createFloorRelay(
        const std::string_view name, const std::vector<std::string> &publicPrefixes)
    {
        // configuration of the test
        FloorRelay::FloorRelayConfiguration floorRelayConfiguration;
        floorRelayConfiguration.upstreamEndpoint = this->upstreamEndpoint;
        floorRelayConfiguration.floorEndpoint = this->floorEndpoint;
        floorRelayConfiguration.publicPrefixes = publicPrefixes;
        floorRelayConfiguration.floorKey = this->floorKey;

        // expose the object under test to its owner
        return std::unique_ptr<FloorRelay::FloorRelay>(
            new FloorRelay::FloorRelay(*this->context,
                                       this->hostClock,
                                       name,
                                       floorRelayConfiguration));
    }

    /*
     * Create a panel of every topic of the floor that checks the tags with the key of the test.
     */
    [[nodiscard]] std::unique_ptr<FloorPanel::FloorPanel> createFloorPanel(
        const std::string_view name)
    {
        // configuration of the test
        FloorPanel::FloorPanelConfiguration floorPanelConfiguration;
        floorPanelConfiguration.feedEndpoint = this->floorEndpoint;
        floorPanelConfiguration.socketOptions.rate = FleetSettings::FLOOR_RATE;
        floorPanelConfiguration.floorKey = this->floorKey;

        // expose the object under test to its owner
        return std::unique_ptr<FloorPanel::FloorPanel>(
            new FloorPanel::FloorPanel(*this->context,
                                       this->hostClock,
                                       name,
                                       floorPanelConfiguration));
    }

    /*
     * Wait until the relay subscribed upstream, then apply a subscription of everything.
     */
    [[nodiscard]] bool waitForUpstreamSubscription()
    {
        // the first byte of a subscription is 1
        const bool subscribed = TestSupport::waitFor([this]() {
            std::vector<zmq::message_t> frames;
            return this->upstreamSocket->receive(frames, true)
                       == Definitions::SocketStatusType::RECEIVED
                   && frames.at(0).to_string().at(0) == '\x01';
        });

        // the manual XPUB sends every topic to the relay, so the relay filters itself
        return subscribed
               && this->upstreamSocket->subscribe("") == Definitions::SocketStatusType::OPENED;
    }

    /*
     * Get the topic and the envelope frames of a temperature sample of a topic with the next sequence.
     */
    [[nodiscard]] std::vector<zmq::message_t> getSampleFrames(const std::string &topic)
    {
        // a sample of the next sequence
        FleetMessages::SampleValue sampleValue;
        sampleValue.sensorKindType = FleetDefinitions::SensorKindType::TEMPERATURE;
        sampleValue.sampleTime = StartWallTime;
        sampleValue.value = 21.5;
        const FleetMessages::Sample sample(sampleValue);
        REQUIRE(sample.getValid());
        ++this->sequence;
        const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                              FleetDefinitions::FleetMessageType::SAMPLE),
                                          this->sequence,
                                          StartWallTime,
                                          sample.getBytes());
        REQUIRE(envelope.getValid());

        // topic frame and envelope frame
        std::vector<zmq::message_t> frames;
        frames.emplace_back(topic.data(), topic.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        return frames;
    }

    /*
     * Publish a sample of a topic upstream.
     */
    void publishSample(const std::string &topic)
    {
        // the proxy publishes the topic and the envelope
        std::vector<zmq::message_t> frames = getSampleFrames(topic);
        REQUIRE(this->upstreamSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    // delete copy and move operators
    TestFloorRelay(const TestFloorRelay &other) = delete;
    TestFloorRelay &operator=(const TestFloorRelay &other) = delete;
    TestFloorRelay(TestFloorRelay &&other) noexcept = delete;
    TestFloorRelay &operator=(TestFloorRelay &&other) noexcept = delete;

protected:
    static constexpr std::string_view testGroup = "239.192.20.252"; // group apart from the programs
    static constexpr uint16_t testPort = 5664; // epgm port apart from the programs
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms; // wall time of the samples

protected:
    HostClock::HostClock hostClock;                 // clock of the relay and the panels
    std::unique_ptr<Context::Context> context;      // context of the test
    const std::string upstreamEndpoint;             // inproc endpoint of the upstream XPUB
    const std::string floorEndpoint;                // epgm:// endpoint of the test group
    const std::vector<uint8_t> floorKey;            // key of the record tags
    std::unique_ptr<Socket::Socket> upstreamSocket; // manual XPUB that plays the proxy
    uint64_t sequence;                              // sequence of the last sample
};

TEST_CASE_METHOD(TestFloorRelay,
                 "Record tag covers the topic, the envelope and their border under the floor key",
                 "[FloorRelay][testRecordTag]")
{
    // a tag verifies its own record
    std::vector<zmq::message_t> frames = getSampleFrames("site1.dev0001.temp");
    std::vector<uint8_t> tag;
    REQUIRE(FloorRelay::getRecordTag(frames.at(0), frames.at(1), floorKey, tag));
    REQUIRE(tag.size() == Definitions::AUTHENTICATOR_SIZE);
    const zmq::message_t tagFrame(tag.data(), tag.size());
    REQUIRE(FloorRelay::getRecordTagValid(frames.at(0), frames.at(1), floorKey, tagFrame));

    // another key, a changed envelope byte or a shorter tag fail
    const std::vector<uint8_t> otherKey = Crypto::getRandomBytes(
        Definitions::AUTHENTICATION_KEY_SIZE);
    REQUIRE_FALSE(FloorRelay::getRecordTagValid(frames.at(0), frames.at(1), otherKey, tagFrame));
    std::vector<uint8_t> changedBytes(frames.at(1).data<uint8_t>(),
                                      frames.at(1).data<uint8_t>() + frames.at(1).size());
    changedBytes.back() ^= 0x01U;
    const zmq::message_t changedFrame(changedBytes.data(), changedBytes.size());
    REQUIRE_FALSE(FloorRelay::getRecordTagValid(frames.at(0), changedFrame, floorKey, tagFrame));
    const zmq::message_t shortTagFrame(tag.data(), tag.size() - 1);
    REQUIRE_FALSE(
        FloorRelay::getRecordTagValid(frames.at(0), frames.at(1), floorKey, shortTagFrame));

    // a byte that moves from the end of the topic to the start of the envelope fails too
    const zmq::message_t shorterTopic(frames.at(0).data<uint8_t>(), frames.at(0).size() - 1);
    std::vector<uint8_t> longerBytes({frames.at(0).data<uint8_t>()[frames.at(0).size() - 1]});
    longerBytes.insert(longerBytes.end(),
                       frames.at(1).data<uint8_t>(),
                       frames.at(1).data<uint8_t>() + frames.at(1).size());
    const zmq::message_t longerEnvelope(longerBytes.data(), longerBytes.size());
    REQUIRE_FALSE(FloorRelay::getRecordTagValid(shorterTopic, longerEnvelope, floorKey, tagFrame));

    // a key that is not 32 bytes signs nothing
    std::vector<uint8_t> shortKeyTag;
    REQUIRE_FALSE(FloorRelay::getRecordTag(frames.at(0),
                                           frames.at(1),
                                           std::vector<uint8_t>(16, 0x11),
                                           shortKeyTag));
}

TEST_CASE_METHOD(TestFloorRelay,
                 "Panel shows the signed records of the relay and drops unsigned and forged ones",
                 "[FloorRelay][testUnsignedRecord]")
{
    // initialize the relay of one site and a panel
    std::unique_ptr<FloorRelay::FloorRelay> floorRelay = createFloorRelay("relay", {"site1."});
    REQUIRE(floorRelay->start());
    REQUIRE(waitForUpstreamSubscription());
    std::unique_ptr<FloorPanel::FloorPanel> floorPanel = createFloorPanel("panel");
    REQUIRE(floorPanel->start());

    // the panel hears the relay once the PGM receiver joined the stream
    REQUIRE(TestSupport::waitFor([this, &floorPanel]() {
        publishSample("site1.dev0001.temp");
        std::this_thread::sleep_for(10ms);
        return floorPanel->getFloorPanelStatistics().acceptedCount > 0;
    }));

    // a sender on the group without the key: a record without a tag and one with the tag of another key
    SocketOptions::SocketOptions forgerOptions;
    forgerOptions.rate = FleetSettings::FLOOR_RATE;
    Socket::Socket forgerSocket(*context, Definitions::SocketType::PUB, "forger");
    REQUIRE(forgerSocket.open(forgerOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(forgerSocket.connect(floorEndpoint) == Definitions::SocketStatusType::CONNECTED);
    const std::vector<uint8_t> otherKey = Crypto::getRandomBytes(
        Definitions::AUTHENTICATION_KEY_SIZE);
    REQUIRE(TestSupport::waitFor([this, &floorPanel, &forgerSocket, &otherKey]() {
        std::vector<zmq::message_t> unsignedFrames = getSampleFrames("site1.dev0002.temp");
        REQUIRE(forgerSocket.send(unsignedFrames, true) == Definitions::SocketStatusType::SENT);
        std::vector<zmq::message_t> forgedFrames = getSampleFrames("site1.dev0003.temp");
        std::vector<uint8_t> forgedTag;
        REQUIRE(
            FloorRelay::getRecordTag(forgedFrames.at(0), forgedFrames.at(1), otherKey, forgedTag));
        forgedFrames.emplace_back(forgedTag.data(), forgedTag.size());
        REQUIRE(forgerSocket.send(forgedFrames, true) == Definitions::SocketStatusType::SENT);
        std::this_thread::sleep_for(10ms);
        return floorPanel->getFloorPanelStatistics().badTagCount >= 2;
    }));

    // only the device of the relay has a row
    const std::vector<Dashboard::DashboardRow> dashboardRows = floorPanel->getDashboardRows();
    REQUIRE(dashboardRows.size() == static_cast<size_t>(1));
    REQUIRE(dashboardRows.at(0).topic == "site1.dev0001.temp");
    const FloorRelay::FloorRelayStatistics floorRelayStatistics = floorRelay
                                                                      ->getFloorRelayStatistics();
    REQUIRE(floorRelayStatistics.relayedCount == floorRelayStatistics.receivedCount);
    REQUIRE(floorRelayStatistics.droppedCount == static_cast<uint64_t>(0));

    // close
    forgerSocket.close();
    floorPanel->stop();
    floorRelay->stop();
}

TEST_CASE_METHOD(TestFloorRelay,
                 "Relay subscribes to the public prefixes and sends no other topic to the floor",
                 "[FloorRelay][testPrefixFilter]")
{
    // initialize the relay of two public sites and a panel
    std::unique_ptr<FloorRelay::FloorRelay> floorRelay = createFloorRelay("relay",
                                                                          {"site1.", "site3."});
    REQUIRE(floorRelay->start());
    REQUIRE(waitForUpstreamSubscription());
    std::unique_ptr<FloorPanel::FloorPanel> floorPanel = createFloorPanel("panel");
    REQUIRE(floorPanel->start());

    // the private site goes out from the proxy first in every round, the panel gets the public ones only
    REQUIRE(TestSupport::waitFor([this, &floorPanel]() {
        publishSample("site2.dev0001.temp");
        publishSample("site1.dev0001.temp");
        publishSample("site3.dev0001.temp");
        std::this_thread::sleep_for(10ms);
        return floorPanel->getFloorPanelStatistics().topicCount == 2;
    }));
    const std::vector<Dashboard::DashboardRow> dashboardRows = floorPanel->getDashboardRows();
    REQUIRE(dashboardRows.size() == static_cast<size_t>(2));
    REQUIRE(dashboardRows.at(0).topic == "site1.dev0001.temp");
    REQUIRE(dashboardRows.at(1).topic == "site3.dev0001.temp");

    // the SUB of the relay dropped the private site itself, every received publication went to the floor signed
    const FloorRelay::FloorRelayStatistics floorRelayStatistics = floorRelay
                                                                      ->getFloorRelayStatistics();
    REQUIRE(floorRelayStatistics.receivedCount == floorRelayStatistics.relayedCount);
    REQUIRE(floorRelayStatistics.receivedCount * 3 / 2 <= sequence);
    REQUIRE(floorPanel->getFloorPanelStatistics().badTagCount == static_cast<uint64_t>(0));

    // close
    floorPanel->stop();
    floorRelay->stop();
}
