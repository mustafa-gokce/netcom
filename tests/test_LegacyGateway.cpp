#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../apps/fleet/include/LegacyFrameDecoder.h"
#include "../apps/fleet/include/LegacyGateway.h"
#include "../message/include/Envelope.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestLegacyGateway
{
public:
    /*
     * Legacy gateway test fixture: a second STREAM socket plays the device, a subscriber and a PULL take the paths.
     */
    TestLegacyGateway()
        : mockClock(StartTime, StartWallTime)
        , context(nullptr)
        , liveEndpoint(TestSupport::getUniqueInprocEndpoint("legacygateway-live"))
        , durableEndpoint(TestSupport::getUniqueInprocEndpoint("legacygateway-durable"))
        , legacyEndpoint(TestSupport::getWildcardEndpoint())
        , liveSocket(nullptr)
        , durableSocket(nullptr)
        , deviceSocket(nullptr)
        , legacyGateway(nullptr)
        , baseStatistics()
        , newRoutingIds()
        , knownRoutingIds()
        , closedRoutingIds()
    {
        // initialize context
        this->context.reset(new Context::Context());
    }
    ~TestLegacyGateway()
    {
        // stop the gateway and close the sockets before the context
        this->legacyGateway.reset(nullptr);
        this->deviceSocket.reset(nullptr);
        this->durableSocket.reset(nullptr);
        this->liveSocket.reset(nullptr);
        this->context.reset(nullptr);
    }

    /*
     * Create a gateway on the endpoints of the test.
     */
    [[nodiscard]] std::unique_ptr<LegacyGateway::LegacyGateway> createLegacyGateway()
    {
        // expose the object under test to its owner
        return std::unique_ptr<LegacyGateway::LegacyGateway>(
            new LegacyGateway::LegacyGateway(*this->context,
                                             this->mockClock,
                                             WorkerName,
                                             this->legacyEndpoint,
                                             this->liveEndpoint,
                                             this->durableEndpoint,
                                             SocketOptions::SocketOptions()));
    }

    // delete copy and move operators
    TestLegacyGateway(const TestLegacyGateway &other) = delete;
    TestLegacyGateway &operator=(const TestLegacyGateway &other) = delete;
    TestLegacyGateway(TestLegacyGateway &&other) noexcept = delete;
    TestLegacyGateway &operator=(TestLegacyGateway &&other) noexcept = delete;

    /*
     * Bind the paths of the proxy, start the gateway and wait until its live PUB has the subscription.
     */
    void startGateway()
    {
        // the subscriber of the live path and the PULL of the durable path play the proxy
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        this->liveSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::SUB, "live"));
        REQUIRE(this->liveSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->liveSocket->bind(this->liveEndpoint) == Definitions::SocketStatusType::BOUND);
        REQUIRE(this->liveSocket->subscribe("") == Definitions::SocketStatusType::OPENED);
        this->durableSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PULL, "durable"));
        REQUIRE(this->durableSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->durableSocket->bind(this->durableEndpoint)
                == Definitions::SocketStatusType::BOUND);

        // the device socket never reconnects within a test, so a closed connection stays closed
        this->legacyGateway = this->createLegacyGateway();
        REQUIRE(this->legacyGateway->start());
        SocketOptions::SocketOptions deviceOptions = socketOptions;
        deviceOptions.reconnectPeriod = 600000ms;
        deviceOptions.reconnectMaximumPeriod = 600000ms;
        this->deviceSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::STREAM, "device"));
        REQUIRE(this->deviceSocket->open(deviceOptions) == Definitions::SocketStatusType::OPENED);

        // NOTE: a PUB drops what it sends before the subscription arrived, so a warm-up device sends until one passes
        const std::string routingId = this->connectDevice();
        uint16_t messageCounter = 0;
        uint64_t lastSequence = 0;
        REQUIRE(TestSupport::waitFor([this, &routingId, &messageCounter, &lastSequence]() {
            // one frame per refill period, so the rate of the connection is never passed
            ++messageCounter;
            this->mockClock.advanceTime(FleetSettings::LEGACY_FRAME_REFILL_PERIOD_MSEC);
            this->sendBytes(routingId,
                            getSampleBytes(9,
                                           9999,
                                           FleetDefinitions::SensorKindType::TEMPERATURE,
                                           2000,
                                           messageCounter));
            return this->readLiveSequences(lastSequence);
        }));

        // NOTE: the samples that the PUB dropped count as published, so the live path ends at the sequence of the counter
        this->closeDevice(routingId);
        uint64_t batchedCount = 0;
        REQUIRE(TestSupport::waitFor([this, &lastSequence, &batchedCount]() {
            // read the live samples and the samples of the batches until they match the counter
            this->readLiveSequences(lastSequence);
            std::vector<zmq::message_t> frames;
            while (this->durableSocket->receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                Envelope::Envelope envelope;
                REQUIRE(Envelope::readEnvelope(frames.back().data<uint8_t>(),
                                               frames.back().size(),
                                               envelope)
                        == Definitions::MessageStatusType::DECODED);
                const FleetMessages::RowBatch rowBatch(envelope.getBody().data(),
                                                       envelope.getBody().size());
                batchedCount += rowBatch.getSampleValues().size();
            }
            const LegacyGateway::GatewayStatistics statistics = this->legacyGateway
                                                                    ->getGatewayStatistics();
            return statistics.connectionCount == 0 && lastSequence == statistics.sampleCount
                   && batchedCount == statistics.sampleCount;
        }));
        this->baseStatistics = this->legacyGateway->getGatewayStatistics();
    }

    /*
     * Read every live sample that waits and keep the sequence of the last one, true when one was read.
     */
    bool readLiveSequences(uint64_t &lastSequence)
    {
        // the envelope of a sample carries the sequence of its topic
        bool received = false;
        std::vector<zmq::message_t> frames;
        while (this->liveSocket->receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            Envelope::Envelope envelope;
            REQUIRE(
                Envelope::readEnvelope(frames.back().data<uint8_t>(), frames.back().size(), envelope)
                == Definitions::MessageStatusType::DECODED);
            lastSequence = envelope.getRequestId();
            received = true;
        }

        // report whether a sample arrived
        return received;
    }

    /*
     * Connect the device socket once more and get the routing id of the new connection.
     */
    [[nodiscard]] std::string connectDevice()
    {
        // every connect is a new TCP connection with its own notification
        REQUIRE(this->deviceSocket->connect(this->legacyGateway->getLegacyEndpoint())
                == Definitions::SocketStatusType::CONNECTED);
        REQUIRE(TestSupport::waitFor([this]() {
            this->readNotifications();
            return !this->newRoutingIds.empty();
        }));
        const std::string routingId = this->newRoutingIds.front();
        this->newRoutingIds.pop_front();
        return routingId;
    }

    /*
     * Read the notifications of the device socket: a new routing id is a connection, a known one its end.
     */
    void readNotifications()
    {
        // the gateway sends no data, only the ends of the connections that it closes
        std::vector<zmq::message_t> frames;
        while (this->deviceSocket->receive(frames, true)
               == Definitions::SocketStatusType::RECEIVED) {
            REQUIRE(frames.size() == static_cast<size_t>(2));
            REQUIRE(frames.back().empty());
            const std::string routingId = frames.front().to_string();
            if (this->knownRoutingIds.insert(routingId).second) {
                this->newRoutingIds.push_back(routingId);
            } else {
                this->closedRoutingIds.insert(routingId);
            }
        }
    }

    /*
     * Send bytes on a connection of the device socket.
     */
    void sendBytes(const std::string &routingId, const std::vector<uint8_t> &bytes)
    {
        // routing id and data
        std::vector<zmq::message_t> frames;
        frames.emplace_back(routingId.data(), routingId.size());
        frames.emplace_back(bytes.data(), bytes.size());
        REQUIRE(this->deviceSocket->send(frames, false) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Close a connection of the device socket from the device side and wait until the gateway forgot it.
     */
    void closeDevice(const std::string &routingId)
    {
        // routing id and a zero-length frame
        const size_t connectionCount = this->legacyGateway->getGatewayStatistics().connectionCount;
        this->sendBytes(routingId, std::vector<uint8_t>());

        // NOTE: libzmq closes the TCP connection after the device socket handled the end of its pipe, a receive does that
        REQUIRE(TestSupport::waitFor([this, connectionCount]() {
            // read until the gateway saw the end
            this->readNotifications();
            return this->legacyGateway->getGatewayStatistics().connectionCount < connectionCount;
        }));
    }

    /*
     * Wait until the gateway closed a connection, the device socket gets its zero-length notification.
     */
    void waitForClose(const std::string &routingId)
    {
        // the notification of the closed connection, others may come first
        REQUIRE(TestSupport::waitFor([this, &routingId]() {
            this->readNotifications();
            return this->closedRoutingIds.count(routingId) > 0;
        }));
    }

    /*
     * Get the bytes of a sample frame of a device.
     */
    [[nodiscard]] static std::vector<uint8_t> getSampleBytes(
        const uint8_t siteNumber,
        const uint16_t deviceNumber,
        const FleetDefinitions::SensorKindType sensorKindType,
        const int32_t scaledValue,
        const uint16_t messageCounter)
    {
        // the sample in the payload of a sample frame
        LegacyFrameDecoder::LegacySample legacySample;
        legacySample.siteNumber = siteNumber;
        legacySample.deviceNumber = deviceNumber;
        legacySample.sensorKindType = sensorKindType;
        legacySample.scaledValue = scaledValue;
        LegacyFrameDecoder::LegacyFrame legacyFrame;
        legacyFrame.messageCounter = messageCounter;
        legacyFrame.messageType = FleetDefinitions::LEGACY_SAMPLE_MESSAGE_TYPE;
        legacyFrame.payload = LegacyFrameDecoder::getLegacySamplePayload(legacySample);
        return LegacyFrameDecoder::getLegacyFrameBytes(legacyFrame);
    }

    /*
     * Wait for the next live sample and get its topic, its envelope and its sample.
     */
    void receiveSample(std::string &topic,
                       Envelope::Envelope &envelope,
                       FleetMessages::SampleValue &sampleValue)
    {
        // topic frame and envelope frame
        std::vector<zmq::message_t> frames;
        REQUIRE(TestSupport::waitFor([this, &frames]() {
            return this->liveSocket->receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED;
        }));
        REQUIRE(frames.size() == static_cast<size_t>(2));
        topic = frames.front().to_string();
        REQUIRE(Envelope::readEnvelope(frames.back().data<uint8_t>(), frames.back().size(), envelope)
                == Definitions::MessageStatusType::DECODED);
        REQUIRE(
            envelope.getMessageType()
            == FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::SAMPLE));
        const FleetMessages::Sample sample(envelope.getBody().data(), envelope.getBody().size());
        REQUIRE(sample.getValid());
        sampleValue = sample.getSampleValue();
    }

    /*
     * Wait until the counters of the gateway hold.
     */
    [[nodiscard]] LegacyGateway::GatewayStatistics waitForStatistics(
        const std::function<bool(const LegacyGateway::GatewayStatistics &)> &condition)
    {
        // read the counters until the condition holds
        LegacyGateway::GatewayStatistics statistics;
        REQUIRE(TestSupport::waitFor([this, &condition, &statistics]() {
            statistics = this->legacyGateway->getGatewayStatistics();
            return condition(statistics);
        }));
        return statistics;
    }

protected:
    static constexpr std::string_view WorkerName = "gateway";      // name of the worker under test
    static constexpr std::chrono::milliseconds StartTime = 1000ms; // steady time of the start
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms; // wall time of the start

protected:
    MockClock::MockClock mockClock; // clock that the test moves, read by the worker thread
    std::unique_ptr<Context::Context> context; // context of the test
    const std::string liveEndpoint;            // inproc endpoint of the live socket
    const std::string durableEndpoint;         // inproc endpoint of the durable socket
    const std::string legacyEndpoint; // TCP endpoint of the STREAM socket, STREAM speaks TCP only
    std::unique_ptr<Socket::Socket> liveSocket;    // SUB of the live path
    std::unique_ptr<Socket::Socket> durableSocket; // PULL of the durable path
    std::unique_ptr<Socket::Socket> deviceSocket;  // STREAM that plays the legacy devices
    std::unique_ptr<LegacyGateway::LegacyGateway> legacyGateway; // gateway under test
    LegacyGateway::GatewayStatistics baseStatistics;             // counters after the warm-up
    std::deque<std::string> newRoutingIds; // connections of the device socket that wait to be taken
    std::set<std::string> knownRoutingIds; // every connection of the device socket
    std::set<std::string> closedRoutingIds; // connections that the gateway closed
};

TEST_CASE_METHOD(TestLegacyGateway,
                 "Frames of a legacy device become live samples and durable batches",
                 "[LegacyGateway][testTranslate]")
{
    // three frames of a device in one read
    startGateway();
    REQUIRE(legacyGateway->getLegacyEndpoint().find("tcp://127.0.0.1:") == static_cast<size_t>(0));
    const std::string routingId = connectDevice();
    std::vector<uint8_t> bytes = getSampleBytes(1,
                                                3,
                                                FleetDefinitions::SensorKindType::TEMPERATURE,
                                                2150,
                                                1);
    const std::vector<uint8_t> secondBytes
        = getSampleBytes(1, 3, FleetDefinitions::SensorKindType::HUMIDITY, 4550, 2);
    const std::vector<uint8_t> thirdBytes
        = getSampleBytes(1, 3, FleetDefinitions::SensorKindType::TEMPERATURE, 2160, 3);
    bytes.insert(bytes.end(), secondBytes.cbegin(), secondBytes.cend());
    bytes.insert(bytes.end(), thirdBytes.cbegin(), thirdBytes.cend());
    sendBytes(routingId, bytes);

    // every frame is a live sample on the topic of its sensor with the sequence of the topic
    std::string topic;
    Envelope::Envelope envelope;
    FleetMessages::SampleValue sampleValue;
    receiveSample(topic, envelope, sampleValue);
    REQUIRE(topic == "site1.dev0003.temp");
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(1));
    REQUIRE(sampleValue.value == Catch::Approx(21.5));
    receiveSample(topic, envelope, sampleValue);
    REQUIRE(topic == "site1.dev0003.hum");
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(1));
    REQUIRE(sampleValue.value == Catch::Approx(45.5));
    receiveSample(topic, envelope, sampleValue);
    REQUIRE(topic == "site1.dev0003.temp");
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(2));
    REQUIRE(sampleValue.value == Catch::Approx(21.6));

    // after the batch period the samples arrive as one batch of the device
    mockClock.advanceTime(FleetSettings::BATCH_PERIOD_MSEC);
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([this, &frames]() {
        return durableSocket->receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.size() == static_cast<size_t>(2));
    REQUIRE(frames.front().to_string() == "site1.dev0003");
    Envelope::Envelope batchEnvelope;
    REQUIRE(
        Envelope::readEnvelope(frames.back().data<uint8_t>(), frames.back().size(), batchEnvelope)
        == Definitions::MessageStatusType::DECODED);
    REQUIRE(
        batchEnvelope.getMessageType()
        == FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::ROW_BATCH));
    const FleetMessages::RowBatch rowBatch(batchEnvelope.getBody().data(),
                                           batchEnvelope.getBody().size());
    REQUIRE(rowBatch.getValid());
    REQUIRE(rowBatch.getDeviceName() == "site1.dev0003");
    REQUIRE(rowBatch.getBatchSequence() == static_cast<uint64_t>(1));
    REQUIRE(rowBatch.getSampleValues().size() == static_cast<size_t>(3));
    REQUIRE(rowBatch.getSampleValues().at(1).sensorKindType
            == FleetDefinitions::SensorKindType::HUMIDITY);

    // the counters tell the same story once the gateway published them after the send
    const LegacyGateway::GatewayStatistics statistics = waitForStatistics(
        [this](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.batchCount == baseStatistics.batchCount + 1;
        });
    REQUIRE(statistics.connectionCount == static_cast<size_t>(1));
    REQUIRE(statistics.acceptedCount == baseStatistics.acceptedCount + 1);
    REQUIRE(statistics.frameCount == baseStatistics.frameCount + 3);
    REQUIRE(statistics.sampleCount == baseStatistics.sampleCount + 3);
    REQUIRE(statistics.givenUpBatchCount == static_cast<uint64_t>(0));
    REQUIRE(statistics.invalidCount == static_cast<uint64_t>(0));

    // the end of the connection on the device side is counted without a close reason
    closeDevice(routingId);
    const LegacyGateway::GatewayStatistics closedStatistics = waitForStatistics(
        [](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.connectionCount == 0;
        });
    REQUIRE(closedStatistics.abusiveCount == static_cast<uint64_t>(0));
    REQUIRE(closedStatistics.idleCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestLegacyGateway,
                 "A frame split over two TCP reads is reassembled",
                 "[LegacyGateway][testSplitFrame]")
{
    // the first part of a frame alone gives nothing
    startGateway();
    const std::string routingId = connectDevice();
    const std::vector<uint8_t> bytes = getSampleBytes(2,
                                                      17,
                                                      FleetDefinitions::SensorKindType::VOLTAGE,
                                                      1200,
                                                      1);
    static constexpr size_t splitSize = 6;
    sendBytes(routingId, std::vector<uint8_t>(bytes.cbegin(), bytes.cbegin() + splitSize));

    // the rest completes it
    sendBytes(routingId, std::vector<uint8_t>(bytes.cbegin() + splitSize, bytes.cend()));
    std::string topic;
    Envelope::Envelope envelope;
    FleetMessages::SampleValue sampleValue;
    receiveSample(topic, envelope, sampleValue);
    REQUIRE(topic == "site2.dev0017.volt");
    REQUIRE(sampleValue.value == Catch::Approx(12.0));
    const LegacyGateway::GatewayStatistics statistics = waitForStatistics(
        [this](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.sampleCount == baseStatistics.sampleCount + 1;
        });
    REQUIRE(statistics.frameCount == baseStatistics.frameCount + 1);
    REQUIRE(statistics.skippedByteCount == baseStatistics.skippedByteCount);
}

TEST_CASE_METHOD(TestLegacyGateway,
                 "Garbage and CRC errors are counted and the next good frame still passes",
                 "[LegacyGateway][testGarbage]")
{
    // garbage, a frame with a broken CRC32, a frame of an unknown type, a sample of no sensor and a good frame
    startGateway();
    const std::string routingId = connectDevice();
    std::vector<uint8_t> bytes = {0x00, 0x01, 0x02};
    std::vector<uint8_t> brokenBytes = getSampleBytes(1,
                                                      5,
                                                      FleetDefinitions::SensorKindType::TEMPERATURE,
                                                      100,
                                                      1);
    brokenBytes.back() ^= 0xFF;
    bytes.insert(bytes.end(), brokenBytes.cbegin(), brokenBytes.cend());
    LegacyFrameDecoder::LegacyFrame otherFrame;
    otherFrame.messageType = 0x0099;
    const std::vector<uint8_t> otherBytes = LegacyFrameDecoder::getLegacyFrameBytes(otherFrame);
    bytes.insert(bytes.end(), otherBytes.cbegin(), otherBytes.cend());
    const std::vector<uint8_t> unknownBytes
        = getSampleBytes(1, 5, FleetDefinitions::SensorKindType::UNKNOWN, 100, 2);
    bytes.insert(bytes.end(), unknownBytes.cbegin(), unknownBytes.cend());
    const std::vector<uint8_t> goodBytes
        = getSampleBytes(1, 5, FleetDefinitions::SensorKindType::TEMPERATURE, 100, 3);
    bytes.insert(bytes.end(), goodBytes.cbegin(), goodBytes.cend());
    sendBytes(routingId, bytes);

    // only the good frame becomes a sample and the connection stays
    std::string topic;
    Envelope::Envelope envelope;
    FleetMessages::SampleValue sampleValue;
    receiveSample(topic, envelope, sampleValue);
    REQUIRE(topic == "site1.dev0005.temp");
    REQUIRE(sampleValue.value == Catch::Approx(1.0));
    const LegacyGateway::GatewayStatistics statistics = waitForStatistics(
        [this](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.sampleCount == baseStatistics.sampleCount + 1;
        });
    REQUIRE(statistics.crcErrorCount == baseStatistics.crcErrorCount + 1);
    REQUIRE(statistics.skippedByteCount >= baseStatistics.skippedByteCount + 3 + brokenBytes.size());
    REQUIRE(statistics.invalidCount == baseStatistics.invalidCount + 2);
    REQUIRE(statistics.connectionCount == static_cast<size_t>(1));
    REQUIRE(statistics.abusiveCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestLegacyGateway,
                 "A connection may only send the device of its first sample",
                 "[LegacyGateway][testDeviceBinding]")
{
    // the first sample binds the connection to site1.dev0011, a sample of another device closes it
    startGateway();
    const std::string routingId = connectDevice();
    std::vector<uint8_t> bytes = getSampleBytes(1,
                                                11,
                                                FleetDefinitions::SensorKindType::TEMPERATURE,
                                                2000,
                                                1);
    const std::vector<uint8_t> impostorBytes
        = getSampleBytes(1, 12, FleetDefinitions::SensorKindType::TEMPERATURE, 2000, 2);
    bytes.insert(bytes.end(), impostorBytes.cbegin(), impostorBytes.cend());
    sendBytes(routingId, bytes);
    waitForClose(routingId);

    // only the first sample passed and the close is counted
    std::string topic;
    Envelope::Envelope envelope;
    FleetMessages::SampleValue sampleValue;
    receiveSample(topic, envelope, sampleValue);
    REQUIRE(topic == "site1.dev0011.temp");
    const LegacyGateway::GatewayStatistics statistics = waitForStatistics(
        [](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.connectionCount == 0;
        });
    REQUIRE(statistics.impostorCount == baseStatistics.impostorCount + 1);
    REQUIRE(statistics.sampleCount == baseStatistics.sampleCount + 1);
    REQUIRE(statistics.abusiveCount == static_cast<uint64_t>(0));

    // the batch of the closed connection still reaches the durable path
    REQUIRE(
        waitForStatistics([this](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.batchCount == baseStatistics.batchCount + 1;
        }).givenUpBatchCount
        == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestLegacyGateway,
                 "A connection that passes its frame rate is closed and counted",
                 "[LegacyGateway][testRateLimit]")
{
    // one frame more than the burst in one read, while the clock stands still
    startGateway();
    const std::string routingId = connectDevice();
    std::vector<uint8_t> bytes;
    for (uint16_t frameIndex = 0; frameIndex <= FleetSettings::LEGACY_FRAME_BURST_COUNT;
         ++frameIndex) {
        const std::vector<uint8_t> frameBytes
            = getSampleBytes(1, 21, FleetDefinitions::SensorKindType::TEMPERATURE, 2000, frameIndex);
        bytes.insert(bytes.end(), frameBytes.cbegin(), frameBytes.cend());
    }
    sendBytes(routingId, bytes);
    waitForClose(routingId);

    // the burst passed, the frame beyond it closed the connection
    const LegacyGateway::GatewayStatistics statistics = waitForStatistics(
        [](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.connectionCount == 0;
        });
    REQUIRE(statistics.abusiveCount == baseStatistics.abusiveCount + 1);
    REQUIRE(statistics.sampleCount
            == baseStatistics.sampleCount + FleetSettings::LEGACY_FRAME_BURST_COUNT);

    // a payload length above the maximum closes a connection too
    const std::string largeRoutingId = connectDevice();
    LegacyFrameDecoder::LegacyFrame largeFrame;
    largeFrame.messageType = FleetDefinitions::LEGACY_SAMPLE_MESSAGE_TYPE;
    largeFrame.payload.assign(FleetSettings::MAXIMUM_LEGACY_PAYLOAD_SIZE + 1, 0);
    sendBytes(largeRoutingId, LegacyFrameDecoder::getLegacyFrameBytes(largeFrame));
    waitForClose(largeRoutingId);

    // NOTE: libzmq hands up to 8 KiB of one read over at once, a flood brings such a read above the buffer
    const std::string floodRoutingId = connectDevice();
    static constexpr size_t floodFactor = 8;
    const std::vector<uint8_t> floodBytes(FleetSettings::MAXIMUM_LEGACY_BUFFER_SIZE * floodFactor,
                                          0x00);
    REQUIRE(TestSupport::waitFor([this, &floodRoutingId, &floodBytes]() {
        // flood again until the gateway closed the connection, a send after the close goes nowhere
        readNotifications();
        if (closedRoutingIds.count(floodRoutingId) > 0) {
            return true;
        }
        std::vector<zmq::message_t> frames;
        frames.emplace_back(floodRoutingId.data(), floodRoutingId.size());
        frames.emplace_back(floodBytes.data(), floodBytes.size());
        [[maybe_unused]] const Definitions::SocketStatusType sendStatusType
            = deviceSocket->send(frames, true);
        return false;
    }));
    const LegacyGateway::GatewayStatistics floodStatistics = waitForStatistics(
        [this](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.abusiveCount == baseStatistics.abusiveCount + 3;
        });
    REQUIRE(floodStatistics.connectionCount == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestLegacyGateway,
                 "A connection beyond the maximum connection count is closed at once",
                 "[LegacyGateway][testConnectionLimit]")
{
    // the maximum count of connections is accepted
    startGateway();
    for (size_t connectionIndex = 0;
         connectionIndex < FleetSettings::MAXIMUM_LEGACY_CONNECTION_COUNT;
         ++connectionIndex) {
        [[maybe_unused]] const std::string routingId = connectDevice();
    }
    REQUIRE(
        waitForStatistics([](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.connectionCount
                   == FleetSettings::MAXIMUM_LEGACY_CONNECTION_COUNT;
        }).refusedCount
        == static_cast<uint64_t>(0));

    // one more is closed at once and counted, the others stay
    const std::string refusedRoutingId = connectDevice();
    waitForClose(refusedRoutingId);
    const LegacyGateway::GatewayStatistics statistics = waitForStatistics(
        [](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.refusedCount == 1;
        });
    REQUIRE(statistics.connectionCount == FleetSettings::MAXIMUM_LEGACY_CONNECTION_COUNT);
    REQUIRE(statistics.acceptedCount
            == baseStatistics.acceptedCount + FleetSettings::MAXIMUM_LEGACY_CONNECTION_COUNT);
}

TEST_CASE_METHOD(TestLegacyGateway,
                 "An idle connection is closed after the idle timeout",
                 "[LegacyGateway][testIdleTimeout]")
{
    // a device that sent one sample and a peer that sends only garbage
    startGateway();
    const std::string routingId = connectDevice();
    sendBytes(routingId,
              getSampleBytes(3, 1, FleetDefinitions::SensorKindType::TEMPERATURE, 2000, 1));
    const std::string garbageRoutingId = connectDevice();
    sendBytes(garbageRoutingId, std::vector<uint8_t>({0x01, 0x02, 0x03}));
    REQUIRE(
        waitForStatistics([this](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.sampleCount == baseStatistics.sampleCount + 1
                   && gatewayStatistics.skippedByteCount == baseStatistics.skippedByteCount + 3;
        }).connectionCount
        == static_cast<size_t>(2));

    // just before the timeout both stay
    mockClock.advanceTime(FleetSettings::LEGACY_IDLE_TIMEOUT_MSEC - 1ms);
    REQUIRE(
        waitForStatistics([this](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.batchCount == baseStatistics.batchCount + 1;
        }).connectionCount
        == static_cast<size_t>(2));

    // at the timeout both are closed, garbage does not keep a connection alive
    mockClock.advanceTime(1ms);
    waitForClose(routingId);
    waitForClose(garbageRoutingId);
    const LegacyGateway::GatewayStatistics statistics = waitForStatistics(
        [](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.connectionCount == 0;
        });
    REQUIRE(statistics.idleCount == baseStatistics.idleCount + 2);
}

TEST_CASE_METHOD(TestLegacyGateway,
                 "Legacy samples carry CLOCK_UNSYNCED and the time of the gateway",
                 "[LegacyGateway][testClockFlag]")
{
    // a sample in range and one above the range of its sensor
    startGateway();
    const std::string routingId = connectDevice();
    const std::chrono::milliseconds arrivalWallTime = mockClock.getWallTime();
    std::vector<uint8_t> bytes = getSampleBytes(4,
                                                2,
                                                FleetDefinitions::SensorKindType::TEMPERATURE,
                                                2000,
                                                1);
    const std::vector<uint8_t> hotBytes
        = getSampleBytes(4, 2, FleetDefinitions::SensorKindType::TEMPERATURE, 15000, 2);
    const std::vector<uint8_t> unencodableBytes
        = getSampleBytes(4, 2, FleetDefinitions::SensorKindType::TEMPERATURE, 40000, 3);
    bytes.insert(bytes.end(), hotBytes.cbegin(), hotBytes.cend());
    bytes.insert(bytes.end(), unencodableBytes.cbegin(), unencodableBytes.cend());
    sendBytes(routingId, bytes);

    // both get the wall time of the gateway and the flag, the hot one is out of range too
    const uint8_t unsyncedFlag = FleetDefinitions::fromQualityFlagType(
        FleetDefinitions::QualityFlagType::CLOCK_UNSYNCED);
    const uint8_t outOfRangeFlag = FleetDefinitions::fromQualityFlagType(
        FleetDefinitions::QualityFlagType::OUT_OF_RANGE);
    std::string topic;
    Envelope::Envelope envelope;
    FleetMessages::SampleValue sampleValue;
    receiveSample(topic, envelope, sampleValue);
    REQUIRE(sampleValue.sampleTime == arrivalWallTime);
    REQUIRE(envelope.getSentTime() == arrivalWallTime);
    REQUIRE(sampleValue.qualityFlags == unsyncedFlag);
    receiveSample(topic, envelope, sampleValue);
    REQUIRE(sampleValue.value == Catch::Approx(150.0));
    REQUIRE(sampleValue.qualityFlags == (unsyncedFlag | outOfRangeFlag));

    // a value that its sensor encoding can not hold is invalid and dropped
    const LegacyGateway::GatewayStatistics statistics = waitForStatistics(
        [this](const LegacyGateway::GatewayStatistics &gatewayStatistics) noexcept {
            return gatewayStatistics.invalidCount == baseStatistics.invalidCount + 1;
        });
    REQUIRE(statistics.sampleCount == baseStatistics.sampleCount + 2);
    REQUIRE(statistics.connectionCount == static_cast<size_t>(1));
}
