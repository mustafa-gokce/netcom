#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/DurableIngest.h"
#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/fleet/include/FleetSettings.h"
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

class TestDurableIngest
{
public:
    /*
     * Durable ingest test fixture: the ingest between a device PUSH and a recorder PULL on inproc endpoints.
     * The ACL test runs on TCP with CURVE and a ZAP handler, an inproc connection has no User-Id.
     */
    TestDurableIngest()
        : mockClock(StartTime, StartWallTime)
        , context(nullptr)
        , inputEndpoint(TestSupport::getUniqueInprocEndpoint("durableingest-input"))
        , outputEndpoint(TestSupport::getUniqueInprocEndpoint("durableingest-output"))
        , inputSocketOptions()
        , ingestKeys()
        , accessPolicy()
        , zapHandler(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());
    }
    ~TestDurableIngest()
    {
        // close the ZAP handler and then the context after every socket of the test
        this->zapHandler.reset(nullptr);
        this->context.reset(nullptr);
    }

    /*
     * Create a durable ingest on the endpoints of the test.
     */
    [[nodiscard]] std::unique_ptr<DurableIngest::DurableIngest> createDurableIngest()
    {
        // expose the object under test to its owner
        return std::unique_ptr<DurableIngest::DurableIngest>(
            new DurableIngest::DurableIngest(*this->context,
                                             this->mockClock,
                                             WorkerName,
                                             this->inputEndpoint,
                                             this->outputEndpoint,
                                             this->inputSocketOptions,
                                             SocketOptions::SocketOptions()));
    }

    /*
     * Open a peer socket with its options and connect it.
     */
    [[nodiscard]] bool openPeer(Socket::Socket &peerSocket,
                                const std::string &endpoint,
                                const SocketOptions::SocketOptions &socketOptions) const
    {
        // socket must open and connect
        return peerSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED
               && peerSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED;
    }

    /*
     * Get the frames of a batch of a device: its name and a ROW_BATCH envelope with the batch sequence as request id.
     */
    [[nodiscard]] std::vector<zmq::message_t> getBatchFrames(const std::string &deviceName,
                                                             const uint64_t batchSequence) const
    {
        // one sample of the wall time of the test
        FleetMessages::SampleValue sampleValue;
        sampleValue.sensorKindType = FleetDefinitions::SensorKindType::TEMPERATURE;
        sampleValue.sampleTime = this->mockClock.getWallTime();
        sampleValue.value = SampleTemperature;
        const FleetMessages::RowBatch
            rowBatch(deviceName,
                     batchSequence,
                     std::vector<FleetMessages::SampleValue>(BatchSampleCount, sampleValue));
        const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                              FleetDefinitions::FleetMessageType::ROW_BATCH),
                                          batchSequence,
                                          this->mockClock.getWallTime(),
                                          rowBatch.getBytes());

        // device frame and envelope frame
        std::vector<zmq::message_t> frames;
        frames.emplace_back(deviceName.data(), deviceName.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        return frames;
    }

    /*
     * Push a batch of a device without waiting and get the status of the send.
     */
    [[nodiscard]] Definitions::SocketStatusType pushBatch(Socket::Socket &deviceSocket,
                                                          const std::string &deviceName,
                                                          const uint64_t batchSequence) const
    {
        // send the batch without waiting
        std::vector<zmq::message_t> frames = this->getBatchFrames(deviceName, batchSequence);
        return deviceSocket.send(frames, true);
    }

    /*
     * Receive the waiting batches of a recorder and keep their devices and sequences.
     */
    void receiveBatches(Socket::Socket &recorderSocket,
                        std::vector<std::string> &deviceNames,
                        std::vector<uint64_t> &batchSequences) const
    {
        // receive until the socket has no message
        std::vector<zmq::message_t> frames;
        while (recorderSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            // batch must be a device and an envelope
            Envelope::Envelope envelope;
            if (frames.size() != 2
                || Envelope::readEnvelope(frames.at(1).data<uint8_t>(),
                                          frames.at(1).size(),
                                          envelope)
                       != Definitions::MessageStatusType::DECODED) {
                continue;
            }

            // keep the device and the sequence
            deviceNames.push_back(frames.at(0).to_string());
            batchSequences.push_back(envelope.getRequestId());
        }
    }

    // delete copy and move operators
    TestDurableIngest(const TestDurableIngest &other) = delete;
    TestDurableIngest &operator=(const TestDurableIngest &other) = delete;
    TestDurableIngest(TestDurableIngest &&other) noexcept = delete;
    TestDurableIngest &operator=(TestDurableIngest &&other) noexcept = delete;

protected:
    static constexpr std::string_view WorkerName = "durable";      // name of the worker under test
    static constexpr std::chrono::milliseconds StartTime = 1000ms; // steady time of the start
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms;                            // wall time of the start
    static constexpr double SampleTemperature = 21.5; // value of every sample of the tests
    static constexpr size_t BatchSampleCount = 4;     // samples of every batch of the tests

protected:
    MockClock::MockClock mockClock; // clock that the test moves, read by the worker thread
    std::unique_ptr<Context::Context> context; // context of the test
    std::string inputEndpoint;  // endpoint of the input socket, inproc but in the ACL test
    std::string outputEndpoint; // endpoint of the output socket, inproc but in the ACL test
    SocketOptions::SocketOptions inputSocketOptions;    // options of the input socket
    CurveKeyPair::CurveKeyPair ingestKeys;              // key pair of the ingest in the ACL test
    AccessPolicy::AccessPolicy accessPolicy;            // ZAP policy of the ACL test
    std::unique_ptr<ZapHandler::ZapHandler> zapHandler; // ZAP handler of the ACL test
};

TEST_CASE_METHOD(TestDurableIngest,
                 "Batches go from the devices to a recorder in their order",
                 "[DurableIngest][testForward]")
{
    // the ingest binds the endpoints of the test, a device and a recorder connect
    std::unique_ptr<DurableIngest::DurableIngest> durableIngest = createDurableIngest();
    REQUIRE(durableIngest->start());
    REQUIRE(durableIngest->getInputEndpoint() == inputEndpoint);
    REQUIRE(durableIngest->getOutputEndpoint() == outputEndpoint);
    Socket::Socket deviceSocket(*context, Definitions::SocketType::PUSH, "device");
    Socket::Socket recorderSocket(*context, Definitions::SocketType::PULL, "recorder");
    REQUIRE(openPeer(deviceSocket, inputEndpoint, SocketOptions::SocketOptions()));
    REQUIRE(openPeer(recorderSocket, outputEndpoint, SocketOptions::SocketOptions()));

    // batches of two devices in turn
    static constexpr uint64_t batchCount = 5;
    const std::string firstDevice = FleetDefinitions::getDeviceName(1, 1);
    const std::string secondDevice = FleetDefinitions::getDeviceName(2, 1);
    for (uint64_t batchSequence = 1; batchSequence <= batchCount; ++batchSequence) {
        REQUIRE(pushBatch(deviceSocket, firstDevice, batchSequence)
                == Definitions::SocketStatusType::SENT);
        REQUIRE(pushBatch(deviceSocket, secondDevice, batchSequence)
                == Definitions::SocketStatusType::SENT);
    }

    // the recorder gets every batch byte for byte in the order of the device
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([&recorderSocket, &frames]() {
        // the first batch arrives
        return recorderSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    const std::vector<zmq::message_t> sentFrames = getBatchFrames(firstDevice, 1);
    REQUIRE(frames.size() == sentFrames.size());
    REQUIRE(frames.at(0) == sentFrames.at(0));
    REQUIRE(frames.at(1) == sentFrames.at(1));
    std::vector<std::string> deviceNames;
    std::vector<uint64_t> batchSequences;
    REQUIRE(TestSupport::waitFor([this, &recorderSocket, &deviceNames, &batchSequences]() {
        // the other batches arrive
        receiveBatches(recorderSocket, deviceNames, batchSequences);
        return batchSequences.size() == static_cast<size_t>(2 * batchCount - 1);
    }));
    std::vector<std::string> expectedDeviceNames;
    std::vector<uint64_t> expectedSequences;
    for (uint64_t batchSequence = 1; batchSequence <= batchCount; ++batchSequence) {
        if (batchSequence > 1) {
            expectedDeviceNames.push_back(firstDevice);
            expectedSequences.push_back(batchSequence);
        }
        expectedDeviceNames.push_back(secondDevice);
        expectedSequences.push_back(batchSequence);
    }
    REQUIRE(deviceNames == expectedDeviceNames);
    REQUIRE(batchSequences == expectedSequences);

    // every batch was received and sent, none waited
    REQUIRE(TestSupport::waitFor([&durableIngest]() {
        // the counters reach every batch
        return durableIngest->getDurableStatistics().sentCount == 2 * batchCount;
    }));
    const DurableIngest::DurableStatistics durableStatistics = durableIngest->getDurableStatistics();
    REQUIRE(durableStatistics.receivedCount == 2 * batchCount);
    REQUIRE(durableStatistics.forgedCount == static_cast<uint64_t>(0));
    REQUIRE(durableStatistics.malformedCount == static_cast<uint64_t>(0));
    REQUIRE_FALSE(durableIngest->getBlocked());
}

TEST_CASE_METHOD(TestDurableIngest,
                 "Without a recorder the ingest stops reading and the device sends are refused",
                 "[DurableIngest][testBlocksInsteadOfDropping]")
{
    // a device with a small queue and no recorder
    static constexpr int deviceSendHighWaterMark = 10;
    static constexpr uint64_t maximumBatchCount = 100000;
    std::unique_ptr<DurableIngest::DurableIngest> durableIngest = createDurableIngest();
    REQUIRE(durableIngest->start());
    Socket::Socket deviceSocket(*context, Definitions::SocketType::PUSH, "device");
    SocketOptions::SocketOptions deviceSocketOptions;
    deviceSocketOptions.sendHighWaterMark = deviceSendHighWaterMark;
    REQUIRE(openPeer(deviceSocket, inputEndpoint, deviceSocketOptions));

    // the ingest holds the first batch and reads no more, the queues fill and refuse the device
    const std::string deviceName = FleetDefinitions::getDeviceName(1, 1);
    uint64_t batchSequence = 0;
    REQUIRE(TestSupport::waitFor([this, &deviceSocket, &deviceName, &batchSequence]() {
        // push until the device is refused
        while (batchSequence < maximumBatchCount) {
            if (pushBatch(deviceSocket, deviceName, batchSequence + 1)
                != Definitions::SocketStatusType::SENT) {
                return true;
            }
            ++batchSequence;
        }
        return false;
    }));
    CAPTURE(batchSequence);
    REQUIRE(TestSupport::waitFor([&durableIngest]() {
        // the ingest waits for a recorder
        return durableIngest->getBlocked();
    }));
    REQUIRE(pushBatch(deviceSocket, deviceName, batchSequence + 1)
            == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(TestSupport::waitFor([&durableIngest]() {
        // the counters show the wait
        return durableIngest->getDurableStatistics().blockedCount == 1;
    }));
    const DurableIngest::DurableStatistics blockedStatistics = durableIngest->getDurableStatistics();
    REQUIRE(blockedStatistics.receivedCount == static_cast<uint64_t>(1));
    REQUIRE(blockedStatistics.sentCount == static_cast<uint64_t>(0));

    // a recorder gets every batch that the device could send, none was dropped
    Socket::Socket recorderSocket(*context, Definitions::SocketType::PULL, "recorder");
    REQUIRE(openPeer(recorderSocket, outputEndpoint, SocketOptions::SocketOptions()));
    std::vector<std::string> deviceNames;
    std::vector<uint64_t> batchSequences;
    REQUIRE(TestSupport::waitFor(
        [this, &recorderSocket, &deviceNames, &batchSequences, &batchSequence]() {
            // the recorder caught up with the last batch
            receiveBatches(recorderSocket, deviceNames, batchSequences);
            return batchSequences.size() == batchSequence;
        }));
    REQUIRE(batchSequences.front() == static_cast<uint64_t>(1));
    REQUIRE(std::adjacent_find(batchSequences.cbegin(),
                               batchSequences.cend(),
                               [](const uint64_t sequence, const uint64_t nextSequence) {
                                   // every batch must follow its predecessor
                                   return nextSequence != sequence + 1;
                               })
            == batchSequences.cend());
    REQUIRE(TestSupport::waitFor([&durableIngest]() {
        // the ingest reads the device again
        return !durableIngest->getBlocked();
    }));
    REQUIRE(durableIngest->getDurableStatistics().blockedCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestDurableIngest,
                 "A recorder that connects late gets every batch that waited",
                 "[DurableIngest][testLateRecorder]")
{
    // batches of a device while no recorder runs
    static constexpr uint64_t batchCount = 5;
    std::unique_ptr<DurableIngest::DurableIngest> durableIngest = createDurableIngest();
    REQUIRE(durableIngest->start());
    Socket::Socket deviceSocket(*context, Definitions::SocketType::PUSH, "device");
    REQUIRE(openPeer(deviceSocket, inputEndpoint, SocketOptions::SocketOptions()));
    const std::string deviceName = FleetDefinitions::getDeviceName(3, 7);
    for (uint64_t batchSequence = 1; batchSequence <= batchCount; ++batchSequence) {
        REQUIRE(pushBatch(deviceSocket, deviceName, batchSequence)
                == Definitions::SocketStatusType::SENT);
    }
    REQUIRE(TestSupport::waitFor([&durableIngest]() {
        // the ingest holds the first batch, a bound PUSH has no queue for a recorder that is missing
        return durableIngest->getBlocked();
    }));

    // the late recorder gets all of them in their order
    Socket::Socket recorderSocket(*context, Definitions::SocketType::PULL, "recorder");
    REQUIRE(openPeer(recorderSocket, outputEndpoint, SocketOptions::SocketOptions()));
    std::vector<std::string> deviceNames;
    std::vector<uint64_t> batchSequences;
    REQUIRE(TestSupport::waitFor([this, &recorderSocket, &deviceNames, &batchSequences]() {
        // the recorder has every batch
        receiveBatches(recorderSocket, deviceNames, batchSequences);
        return batchSequences.size() == static_cast<size_t>(batchCount);
    }));
    REQUIRE(batchSequences == std::vector<uint64_t>({1, 2, 3, 4, 5}));
    REQUIRE(deviceNames == std::vector<std::string>(batchCount, deviceName));
    REQUIRE(TestSupport::waitFor([&durableIngest]() {
        // the counters reach every batch
        return durableIngest->getDurableStatistics().sentCount == batchCount;
    }));
    REQUIRE(durableIngest->getDurableStatistics().receivedCount == batchCount);
    REQUIRE_FALSE(durableIngest->getBlocked());
}

TEST_CASE_METHOD(TestDurableIngest,
                 "A batch of a device outside the prefixes of its User-Id is dropped and counted",
                 "[DurableIngest][testForgedDevice]")
{
    // a ZAP request has more frames than the small-limit build lets a socket receive
    static constexpr size_t zapRequestFrameCount = 7;
    if (Settings::MaximumFrameCount < zapRequestFrameCount) {
        SKIP("The maximum frame count of this build is below the frames of a ZAP request");
    }

    // a device key in the device domain, the ingest is a CURVE server on TCP
    REQUIRE(CurveKeys::generate(ingestKeys) == CurveKeys::KeyStatusType::VALID);
    CurveKeyPair::CurveKeyPair deviceKeys;
    REQUIRE(CurveKeys::generate(deviceKeys) == CurveKeys::KeyStatusType::VALID);
    const std::string ownDevice = FleetDefinitions::getDeviceName(1, 1);
    accessPolicy.allowCurveKey(std::string(FleetSettings::DEVICES_ZAP_DOMAIN),
                               ownDevice,
                               deviceKeys.publicKey);
    zapHandler.reset(new ZapHandler::ZapHandler(*context, mockClock, accessPolicy));
    REQUIRE(zapHandler->start());
    inputEndpoint = TestSupport::getWildcardEndpoint();
    inputSocketOptions.mechanismType = Definitions::MechanismType::CURVE;
    inputSocketOptions.curveServer = true;
    inputSocketOptions.curvePublicKey = ingestKeys.publicKey;
    inputSocketOptions.curveSecretKey = ingestKeys.secretKey;
    inputSocketOptions.zapDomain = std::string(FleetSettings::DEVICES_ZAP_DOMAIN);
    std::shared_ptr<TopicAccessTable::TopicAccessTable> topicAccessTable(
        new TopicAccessTable::TopicAccessTable());
    topicAccessTable->allowPublish(ownDevice, FleetDefinitions::getDevicePrefix(ownDevice));
    std::unique_ptr<DurableIngest::DurableIngest> durableIngest = createDurableIngest();
    durableIngest->setTopicAccessTable(topicAccessTable);
    REQUIRE(durableIngest->start());

    // the device and a recorder connect
    Socket::Socket deviceSocket(*context, Definitions::SocketType::PUSH, "device");
    Socket::Socket recorderSocket(*context, Definitions::SocketType::PULL, "recorder");
    SocketOptions::SocketOptions deviceSocketOptions;
    deviceSocketOptions.mechanismType = Definitions::MechanismType::CURVE;
    deviceSocketOptions.curvePublicKey = deviceKeys.publicKey;
    deviceSocketOptions.curveSecretKey = deviceKeys.secretKey;
    deviceSocketOptions.curveServerKey = ingestKeys.publicKey;
    REQUIRE(openPeer(deviceSocket, durableIngest->getInputEndpoint(), deviceSocketOptions));
    REQUIRE(openPeer(recorderSocket, outputEndpoint, SocketOptions::SocketOptions()));

    // a batch of another device, a device name that is none and the own batch
    REQUIRE(pushBatch(deviceSocket, "site1.dev0002", 1) == Definitions::SocketStatusType::SENT);
    REQUIRE(pushBatch(deviceSocket, "dev0001", 1) == Definitions::SocketStatusType::SENT);
    REQUIRE(pushBatch(deviceSocket, ownDevice, 1) == Definitions::SocketStatusType::SENT);

    // the recorder gets the own batch only, the others are counted
    std::vector<std::string> deviceNames;
    std::vector<uint64_t> batchSequences;
    REQUIRE(TestSupport::waitFor([this, &recorderSocket, &deviceNames, &batchSequences]() {
        // the own batch arrives
        receiveBatches(recorderSocket, deviceNames, batchSequences);
        return !deviceNames.empty();
    }));
    REQUIRE(deviceNames == std::vector<std::string>({ownDevice}));
    REQUIRE(TestSupport::waitFor([&durableIngest]() {
        // the counters reach every batch
        return durableIngest->getDurableStatistics().receivedCount == 3;
    }));
    DurableIngest::DurableStatistics durableStatistics = durableIngest->getDurableStatistics();
    REQUIRE(durableStatistics.forgedCount == static_cast<uint64_t>(1));
    REQUIRE(durableStatistics.malformedCount == static_cast<uint64_t>(1));
    REQUIRE(durableStatistics.sentCount == static_cast<uint64_t>(1));

    // a table without the device revokes it on its open connection
    durableIngest->setTopicAccessTable(std::shared_ptr<TopicAccessTable::TopicAccessTable>(
        new TopicAccessTable::TopicAccessTable()));
    uint64_t batchSequence = 1;
    REQUIRE(
        TestSupport::waitFor([this, &durableIngest, &deviceSocket, &ownDevice, &batchSequence]() {
            // the next batches are forged once the ingest took the table
            ++batchSequence;
            [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
                = pushBatch(deviceSocket, ownDevice, batchSequence);
            return durableIngest->getDurableStatistics().forgedCount > 1;
        }));
    durableStatistics = durableIngest->getDurableStatistics();
    receiveBatches(recorderSocket, deviceNames, batchSequences);
    REQUIRE(deviceNames.size() == static_cast<size_t>(durableStatistics.sentCount));
}

TEST_CASE_METHOD(TestDurableIngest,
                 "Stop ends the loop while a batch waits",
                 "[DurableIngest][testStopWhileBlocked]")
{
    // the ingest waits for a recorder with a batch
    std::unique_ptr<DurableIngest::DurableIngest> durableIngest = createDurableIngest();
    REQUIRE(durableIngest->start());
    Socket::Socket deviceSocket(*context, Definitions::SocketType::PUSH, "device");
    REQUIRE(openPeer(deviceSocket, inputEndpoint, SocketOptions::SocketOptions()));
    const std::string deviceName = FleetDefinitions::getDeviceName(1, 1);
    REQUIRE(pushBatch(deviceSocket, deviceName, 1) == Definitions::SocketStatusType::SENT);
    REQUIRE(pushBatch(deviceSocket, deviceName, 2) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor([&durableIngest]() {
        // the ingest holds the first batch
        return durableIngest->getBlocked();
    }));

    // stop returns within a few poll periods although the batch still waits
    static constexpr size_t stopPollPeriodCount = 10;
    const std::chrono::steady_clock::time_point stopStartTime = std::chrono::steady_clock::now();
    durableIngest->stop();
    const std::chrono::milliseconds stopTime = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - stopStartTime);
    WARN("stop took " << stopTime.count() << " ms");
    REQUIRE(stopTime < Settings::POLL_PERIOD_MSEC * stopPollPeriodCount);
    REQUIRE_FALSE(durableIngest->getRunning());
    REQUIRE_FALSE(durableIngest->getBlocked());
    REQUIRE(durableIngest->getInputEndpoint().empty());
    REQUIRE(durableIngest->getDurableStatistics().blockedCount == static_cast<uint64_t>(1));

    // the ingest starts again on the same endpoints
    REQUIRE(durableIngest->start());
    REQUIRE(durableIngest->getInputEndpoint() == inputEndpoint);
    REQUIRE(durableIngest->getDurableStatistics().blockedCount == static_cast<uint64_t>(0));
    durableIngest->stop();
}

TEST_CASE_METHOD(TestDurableIngest,
                 "A durable socket has no heartbeats and the TCP keepalive on",
                 "[DurableIngest][testDurableSocketOptions]")
{
    // options of a program with its own queue size
    static constexpr int sendHighWaterMark = 77;
    SocketOptions::SocketOptions socketOptions;
    socketOptions.sendHighWaterMark = sendHighWaterMark;
    REQUIRE(socketOptions.heartbeatPeriod > 0ms);
    REQUIRE_FALSE(socketOptions.tcpKeepalive);

    // the durable options turn the heartbeats off and the keepalive on, the rest stays
    const SocketOptions::SocketOptions durableSocketOptions = DurableIngest::getDurableSocketOptions(
        socketOptions);
    REQUIRE(durableSocketOptions.heartbeatPeriod == 0ms);
    REQUIRE(durableSocketOptions.tcpKeepalive);
    REQUIRE(durableSocketOptions.sendHighWaterMark == sendHighWaterMark);
    REQUIRE(durableSocketOptions.receiveHighWaterMark == socketOptions.receiveHighWaterMark);
    REQUIRE(durableSocketOptions.tcpKeepaliveIdlePeriod == socketOptions.tcpKeepaliveIdlePeriod);

    // a socket opens with them and the ingest forwards a batch between such sockets
    std::unique_ptr<DurableIngest::DurableIngest> durableIngest = createDurableIngest();
    REQUIRE(durableIngest->start());
    Socket::Socket deviceSocket(*context, Definitions::SocketType::PUSH, "device");
    Socket::Socket recorderSocket(*context, Definitions::SocketType::PULL, "recorder");
    REQUIRE(openPeer(deviceSocket, inputEndpoint, durableSocketOptions));
    REQUIRE(openPeer(recorderSocket, outputEndpoint, durableSocketOptions));
    const std::string deviceName = FleetDefinitions::getDeviceName(1, 1);
    REQUIRE(pushBatch(deviceSocket, deviceName, 1) == Definitions::SocketStatusType::SENT);
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([&recorderSocket, &frames]() {
        // the batch arrives
        return recorderSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.size() == static_cast<size_t>(2));
    REQUIRE(frames.at(0).to_string() == deviceName);
}
