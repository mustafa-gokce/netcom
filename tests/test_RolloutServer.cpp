#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../apps/fleet/include/RolloutServer.h"
#include "../core/include/Definitions.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../security/include/Crypto.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestRolloutServer
{
public:
    /*
     * Rollout server test fixture: a server on inproc endpoints and DEALER sockets that play the devices.
     */
    TestRolloutServer()
        : mockClock(StartTime, StartWallTime)
        , context(nullptr)
        , rolloutEndpoint(TestSupport::getUniqueInprocEndpoint("rolloutserver-rollout"))
        , announceEndpoint(TestSupport::getUniqueInprocEndpoint("rolloutserver-announce"))
        , rolloutConfiguration()
        , image()
        , deviceSocket(nullptr)
        , rolloutServer(nullptr)
        , requestId(0)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // a rollout of a canary and two waves without announcements, the test that needs them sets the endpoint
        this->rolloutConfiguration.rolloutEndpoint = this->rolloutEndpoint;
        this->rolloutConfiguration.rolloutId = RolloutId;
        this->rolloutConfiguration.version = std::string(NewVersion);
        this->rolloutConfiguration.planText = "canary:site1,waves:site2..site3";

        // an image of whole chunks and a short last one, every byte tells its place
        static constexpr size_t wholeChunkCount = 6;
        static constexpr size_t lastChunkSize = 100;
        this->image.resize(wholeChunkCount * FleetSettings::CHUNK_SIZE + lastChunkSize);
        for (size_t byteIndex = 0; byteIndex < this->image.size(); ++byteIndex) {
            this->image.at(byteIndex) = static_cast<uint8_t>(byteIndex % 251);
        }
    }
    ~TestRolloutServer()
    {
        // stop the server and close the device socket before the context
        this->rolloutServer.reset(nullptr);
        this->deviceSocket.reset(nullptr);
        this->context.reset(nullptr);
    }

    /*
     * Create a rollout server of the configuration and the image of the test.
     */
    [[nodiscard]] std::unique_ptr<RolloutServer::RolloutServer> createRolloutServer()
    {
        // expose the object under test to its owner
        return std::unique_ptr<RolloutServer::RolloutServer>(
            new RolloutServer::RolloutServer(*this->context,
                                             this->mockClock,
                                             WorkerName,
                                             this->rolloutConfiguration,
                                             this->image));
    }

    // delete copy and move operators
    TestRolloutServer(const TestRolloutServer &other) = delete;
    TestRolloutServer &operator=(const TestRolloutServer &other) = delete;
    TestRolloutServer(TestRolloutServer &&other) noexcept = delete;
    TestRolloutServer &operator=(TestRolloutServer &&other) noexcept = delete;

    /*
     * Start the server and connect the DEALER that every device of a test shares, like a devices process.
     */
    void startServer()
    {
        // the server binds the ROUTER in its thread
        this->rolloutServer = this->createRolloutServer();
        REQUIRE(this->rolloutServer->start());
        REQUIRE(this->rolloutServer->getRolloutEndpoint() == this->rolloutEndpoint);
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        this->deviceSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::DEALER, "devices"));
        REQUIRE(this->deviceSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->deviceSocket->connect(this->rolloutEndpoint)
                == Definitions::SocketStatusType::CONNECTED);
    }

    /*
     * Send a request envelope and get the envelope of its response.
     */
    [[nodiscard]] Envelope::Envelope request(
        const FleetDefinitions::FleetMessageType fleetMessageType, const std::vector<uint8_t> &body)
    {
        // one envelope frame on the DEALER
        ++this->requestId;
        const Envelope::Envelope requestEnvelope(FleetDefinitions::fromFleetMessageType(
                                                     fleetMessageType),
                                                 this->requestId,
                                                 this->mockClock.getWallTime(),
                                                 body);
        REQUIRE(requestEnvelope.getValid());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(requestEnvelope.getBytes().data(), requestEnvelope.getBytes().size());
        REQUIRE(this->deviceSocket->send(frames, false) == Definitions::SocketStatusType::SENT);

        // the response carries the request id of its request
        REQUIRE(TestSupport::waitFor([this, &frames]() {
            return this->deviceSocket->receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED;
        }));
        REQUIRE(frames.size() == static_cast<size_t>(1));
        Envelope::Envelope responseEnvelope;
        REQUIRE(Envelope::readEnvelope(frames.front().data<uint8_t>(),
                                       frames.front().size(),
                                       responseEnvelope)
                == Definitions::MessageStatusType::DECODED);
        REQUIRE(responseEnvelope.getRequestId() == this->requestId);
        return responseEnvelope;
    }

    /*
     * Send the status of a device and get the envelope of the response.
     */
    [[nodiscard]] Envelope::Envelope sendStatus(
        const std::string &deviceName,
        const uint64_t statusRolloutId,
        const FleetDefinitions::RolloutStateType rolloutStateType,
        const std::string_view version,
        const uint32_t resumeCount)
    {
        // status of the device
        const FleetMessages::RolloutStatus rolloutStatus(statusRolloutId,
                                                         deviceName,
                                                         rolloutStateType,
                                                         version,
                                                         0,
                                                         resumeCount,
                                                         std::string());
        return this->request(FleetDefinitions::FleetMessageType::ROLLOUT_STATUS,
                             rolloutStatus.getBytes());
    }

    /*
     * Send the IDLE status of a device that runs the old firmware and get the envelope of the response.
     */
    [[nodiscard]] Envelope::Envelope sendIdle(const std::string &deviceName)
    {
        // a device without a rollout reports rollout 0
        return this->sendStatus(deviceName,
                                0,
                                FleetDefinitions::RolloutStateType::IDLE,
                                OldVersion,
                                0);
    }

    /*
     * Send the end of the download of a device and get the state that the server answers with.
     */
    [[nodiscard]] FleetDefinitions::RolloutStateType sendEnd(
        const std::string &deviceName,
        const FleetDefinitions::RolloutStateType rolloutStateType,
        const uint32_t resumeCount)
    {
        // the final status of the rollout
        const Envelope::Envelope envelope
            = this->sendStatus(deviceName,
                               RolloutId,
                               rolloutStateType,
                               rolloutStateType == FleetDefinitions::RolloutStateType::ACTIVATED
                                   ? NewVersion
                                   : OldVersion,
                               resumeCount);
        return getState(envelope);
    }

    /*
     * Ask for a chunk and get the envelope of the response.
     */
    [[nodiscard]] Envelope::Envelope requestChunk(const std::string &deviceName,
                                                  const uint32_t chunkIndex,
                                                  const uint32_t confirmedChunkCount)
    {
        // request of the rollout of the test
        const FleetMessages::ChunkRequest chunkRequest(RolloutId,
                                                       deviceName,
                                                       chunkIndex,
                                                       confirmedChunkCount);
        return this->request(FleetDefinitions::FleetMessageType::CHUNK_REQUEST,
                             chunkRequest.getBytes());
    }

    /*
     * Get whether an envelope is a message of a fleet type.
     */
    [[nodiscard]] static bool getType(const Envelope::Envelope &envelope,
                                      const FleetDefinitions::FleetMessageType fleetMessageType)
    {
        // compare the message type
        return envelope.getMessageType()
               == FleetDefinitions::fromFleetMessageType(fleetMessageType);
    }

    /*
     * Get the refusal of an error response, UNKNOWN for another message.
     */
    [[nodiscard]] static Definitions::MessageStatusType getRefusal(const Envelope::Envelope &envelope)
    {
        // envelope must be an error response
        if (envelope.getMessageType()
            != Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE)) {
            return Definitions::MessageStatusType::UNKNOWN;
        }
        const ControlMessages::ErrorResponse errorResponse(envelope.getBody().data(),
                                                           envelope.getBody().size());
        REQUIRE(errorResponse.getValid());
        return errorResponse.getRefusedMessageStatusType();
    }

    /*
     * Get the state of a status response, UNKNOWN for another message.
     */
    [[nodiscard]] static FleetDefinitions::RolloutStateType getState(
        const Envelope::Envelope &envelope)
    {
        // envelope must be a status
        if (!getType(envelope, FleetDefinitions::FleetMessageType::ROLLOUT_STATUS)) {
            return FleetDefinitions::RolloutStateType::UNKNOWN;
        }
        const FleetMessages::RolloutStatus rolloutStatus(envelope.getBody().data(),
                                                         envelope.getBody().size());
        REQUIRE(rolloutStatus.getValid());
        return rolloutStatus.getRolloutStateType();
    }

    /*
     * Get whether a response is the chunk of an index with the bytes of the image.
     */
    [[nodiscard]] bool getChunkValid(const Envelope::Envelope &envelope,
                                     const uint32_t chunkIndex) const
    {
        // envelope must be a chunk of the rollout
        if (!getType(envelope, FleetDefinitions::FleetMessageType::CHUNK)) {
            return false;
        }
        const FleetMessages::Chunk chunk(envelope.getBody().data(), envelope.getBody().size());
        if (!chunk.getValid() || chunk.getRolloutId() != RolloutId
            || chunk.getChunkIndex() != chunkIndex) {
            return false;
        }

        // bytes must be the bytes of the image at the place of the chunk
        const size_t chunkStart = static_cast<size_t>(chunkIndex) * FleetSettings::CHUNK_SIZE;
        const size_t chunkEnd = std::min(chunkStart + FleetSettings::CHUNK_SIZE, this->image.size());
        return chunk.getChunkData()
               == std::vector<uint8_t>(this->image.cbegin()
                                           + static_cast<std::ptrdiff_t>(chunkStart),
                                       this->image.cbegin() + static_cast<std::ptrdiff_t>(chunkEnd));
    }

    /*
     * Get the chunk count of the image.
     */
    [[nodiscard]] uint32_t getChunkCount() const
    {
        // whole chunks and the short last one
        return static_cast<uint32_t>((this->image.size() + FleetSettings::CHUNK_SIZE - 1)
                                     / FleetSettings::CHUNK_SIZE);
    }

    /*
     * Fetch every chunk of the image for a device in the order of its credit window and activate it.
     */
    void downloadImage(const std::string &deviceName)
    {
        // every chunk inside the window after the chunks before it
        for (uint32_t chunkIndex = 0; chunkIndex < this->getChunkCount(); ++chunkIndex) {
            REQUIRE(this->getChunkValid(this->requestChunk(deviceName, chunkIndex, chunkIndex),
                                        chunkIndex));
        }
        REQUIRE(this->sendEnd(deviceName, FleetDefinitions::RolloutStateType::ACTIVATED, 0)
                == FleetDefinitions::RolloutStateType::ACTIVATED);
    }

    /*
     * Move the clock and wait until the open wave was counted at the new time.
     */
    void advanceWaveTime(const std::chrono::milliseconds step)
    {
        // the report of the open wave follows the clock at every maintenance
        this->mockClock.advanceTime(step);
        const std::chrono::milliseconds currentTime = this->mockClock.getTime();
        const size_t waveCount = this->rolloutServer->getWaveReports().size();
        REQUIRE(TestSupport::waitFor([this, currentTime, waveCount]() {
            // a wave that ended or opened was counted at the new time as well
            const std::vector<RolloutServer::WaveReport> waveReports = this->rolloutServer
                                                                           ->getWaveReports();
            return waveReports.size() != waveCount || this->rolloutServer->getHalted()
                   || this->rolloutServer->getComplete()
                   || StartTime + this->getWaveTimes(waveReports) == currentTime;
        }));
    }

    /*
     * Get the time from the start to the last counted time of the open wave.
     */
    [[nodiscard]] static std::chrono::milliseconds getWaveTimes(
        const std::vector<RolloutServer::WaveReport> &waveReports)
    {
        // the waves follow each other without a gap
        std::chrono::milliseconds waveTimes = std::chrono::milliseconds::zero();
        std::for_each(waveReports.cbegin(),
                      waveReports.cend(),
                      [&waveTimes](const RolloutServer::WaveReport &waveReport) {
                          // add the time of the wave
                          waveTimes += waveReport.duration;
                      });
        return waveTimes;
    }

protected:
    static constexpr std::string_view WorkerName = "rollout";      // name of the worker under test
    static constexpr std::chrono::milliseconds StartTime = 1000ms; // steady time of the start
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms;                                // wall time of the start
    static constexpr uint64_t RolloutId = 7;              // id of the rollout of the tests
    static constexpr std::string_view OldVersion = "2.0"; // firmware of the devices
    static constexpr std::string_view NewVersion = "2.1"; // firmware of the image

protected:
    MockClock::MockClock mockClock; // clock that the test moves, read by the worker thread
    std::unique_ptr<Context::Context> context; // context of the test
    const std::string rolloutEndpoint;         // inproc endpoint of the rollout socket
    const std::string announceEndpoint;        // inproc endpoint of the announce socket
    RolloutServer::RolloutConfiguration rolloutConfiguration;    // choices of the rollout
    std::vector<uint8_t> image;                                  // image of the rollout
    std::unique_ptr<Socket::Socket> deviceSocket;                // DEALER of the devices
    std::unique_ptr<RolloutServer::RolloutServer> rolloutServer; // server under test
    uint64_t requestId;                                          // id of the last request
};

TEST_CASE_METHOD(TestRolloutServer,
                 "An IDLE device of an open wave gets the manifest, one of a closed wave does not",
                 "[RolloutServer][testManifestByStatus]")
{
    // a plan that does not parse and an empty image fail the start
    rolloutConfiguration.planText = "canary:site1,waves:site3..site2";
    REQUIRE_FALSE(createRolloutServer()->start());
    rolloutConfiguration.planText = "canary:site1,waves:site2..site3";
    const std::vector<uint8_t> imageOfTest = image;
    image.clear();
    REQUIRE_FALSE(createRolloutServer()->start());
    image = imageOfTest;

    // a peer with ZAP may only speak for the device of its User-Id
    rolloutServer = createRolloutServer();
    ServerHandler::PeerRequest peerRequest;
    const std::string otherDeviceName = "site1.dev0002";
    const FleetMessages::RolloutStatus otherStatus(0,
                                                   otherDeviceName,
                                                   FleetDefinitions::RolloutStateType::IDLE,
                                                   OldVersion,
                                                   0,
                                                   0,
                                                   std::string());
    peerRequest.envelope = Envelope::Envelope(FleetDefinitions::fromFleetMessageType(
                                                  FleetDefinitions::FleetMessageType::ROLLOUT_STATUS),
                                              1,
                                              StartWallTime,
                                              otherStatus.getBytes());
    peerRequest.userId = "site1.dev0001";
    std::vector<uint8_t> response;
    REQUIRE(rolloutServer->onReceivedRequest(peerRequest, response)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(response.empty());

    // a device of the canary gets the manifest of the image
    startServer();
    const Envelope::Envelope manifestEnvelope = sendIdle("site1.dev0001");
    REQUIRE(getType(manifestEnvelope, FleetDefinitions::FleetMessageType::MANIFEST));
    const FleetMessages::Manifest manifest(manifestEnvelope.getBody().data(),
                                           manifestEnvelope.getBody().size());
    REQUIRE(manifest.getValid());
    REQUIRE(manifest.getRolloutId() == RolloutId);
    REQUIRE(manifest.getVersion() == NewVersion);
    REQUIRE(manifest.getImageSize() == image.size());
    REQUIRE(manifest.getChunkSize() == FleetSettings::CHUNK_SIZE);
    REQUIRE(manifest.getChunkCount() == getChunkCount());
    std::vector<uint8_t> hash;
    REQUIRE(Crypto::getHash(image.data(), image.size(), hash));
    REQUIRE(manifest.getHash() == hash);

    // a device of a later wave and one outside the plan wait as IDLE, one that runs the image is updated
    REQUIRE(getState(sendIdle("site2.dev0001")) == FleetDefinitions::RolloutStateType::IDLE);
    REQUIRE(getState(sendIdle("site9.dev0001")) == FleetDefinitions::RolloutStateType::IDLE);
    REQUIRE(
        getState(
            sendStatus("site1.dev0002", 0, FleetDefinitions::RolloutStateType::IDLE, NewVersion, 0))
        == FleetDefinitions::RolloutStateType::ACTIVATED);

    // a status of another rollout is stale, a status that does not decode is refused
    REQUIRE(getState(sendStatus("site1.dev0003",
                                RolloutId + 1,
                                FleetDefinitions::RolloutStateType::DOWNLOADING,
                                OldVersion,
                                0))
            == FleetDefinitions::RolloutStateType::IDLE);
    REQUIRE(getRefusal(request(FleetDefinitions::FleetMessageType::ROLLOUT_STATUS,
                               std::vector<uint8_t>({0xC1})))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    const RolloutServer::RolloutStatistics statistics = rolloutServer->getRolloutStatistics();
    REQUIRE(statistics.manifestCount == static_cast<uint64_t>(1));
    REQUIRE(statistics.staleCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestRolloutServer,
                 "The manifest of the open wave is announced on the live path",
                 "[RolloutServer][testAnnouncement]")
{
    // the subscriber plays the proxy, the PUB of the server connects to it
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
    std::unique_ptr<Socket::Socket> announceSocket(
        new Socket::Socket(*context, Definitions::SocketType::SUB, "proxy"));
    REQUIRE(announceSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(announceSocket->bind(announceEndpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(announceSocket->subscribe(FleetSettings::ROLLOUT_TOPIC_PREFIX)
            == Definitions::SocketStatusType::OPENED);
    rolloutConfiguration.announceEndpoint = announceEndpoint;
    startServer();

    // NOTE: a PUB drops what it sends before the subscription arrived, so the clock moves only after a dropped one
    std::vector<zmq::message_t> frames;
    uint64_t sentCount = 0;
    REQUIRE(TestSupport::waitFor([this, &announceSocket, &frames, &sentCount]() {
        // the next period announces again
        if (announceSocket->receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            return true;
        }
        const uint64_t manifestCount = rolloutServer->getRolloutStatistics().manifestCount;
        if (manifestCount > sentCount) {
            sentCount = manifestCount;
            mockClock.advanceTime(FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC);
        }
        return false;
    }));

    // the announcement is the manifest on the topic of the canary site
    const auto readAnnouncement = [&frames](std::string &topic, uint64_t &sequence) {
        // topic frame and envelope frame
        REQUIRE(frames.size() == static_cast<size_t>(2));
        topic = frames.front().to_string();
        Envelope::Envelope envelope;
        REQUIRE(Envelope::readEnvelope(frames.back().data<uint8_t>(), frames.back().size(), envelope)
                == Definitions::MessageStatusType::DECODED);
        REQUIRE(getType(envelope, FleetDefinitions::FleetMessageType::MANIFEST));
        const FleetMessages::Manifest manifest(envelope.getBody().data(), envelope.getBody().size());
        REQUIRE(manifest.getValid());
        REQUIRE(manifest.getRolloutId() == RolloutId);
        sequence = envelope.getRequestId();
    };
    std::string topic;
    uint64_t sequence = 0;
    readAnnouncement(topic, sequence);
    REQUIRE(topic == "rollout.site1");

    // the next period announces again with the next sequence of the topic
    const uint64_t firstSequence = sequence;
    mockClock.advanceTime(FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC);
    REQUIRE(TestSupport::waitFor([&announceSocket, &frames]() {
        return announceSocket->receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    readAnnouncement(topic, sequence);
    REQUIRE(topic == "rollout.site1");
    REQUIRE(sequence == firstSequence + 1);

    // when the canary ended, the next wave is announced on its own topic from its first sequence
    REQUIRE(getType(sendIdle("site1.dev0001"), FleetDefinitions::FleetMessageType::MANIFEST));
    REQUIRE(sendEnd("site1.dev0001", FleetDefinitions::RolloutStateType::ACTIVATED, 0)
            == FleetDefinitions::RolloutStateType::ACTIVATED);
    mockClock.advanceTime(2 * FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC);
    REQUIRE(TestSupport::waitFor([&announceSocket, &frames, &readAnnouncement, &topic, &sequence]() {
        // an announcement of the canary may come first
        if (announceSocket->receive(frames, true) != Definitions::SocketStatusType::RECEIVED) {
            return false;
        }
        readAnnouncement(topic, sequence);
        return topic == "rollout.site2";
    }));
    REQUIRE(sequence == static_cast<uint64_t>(1));

    // close the subscriber before the context
    rolloutServer.reset(nullptr);
    announceSocket.reset(nullptr);
}

TEST_CASE_METHOD(TestRolloutServer,
                 "Chunks inside the credit window are served, one beyond it is refused",
                 "[RolloutServer][testCredit]")
{
    // the window after no confirmed chunk holds the first chunks
    startServer();
    REQUIRE(getType(sendIdle("site1.dev0001"), FleetDefinitions::FleetMessageType::MANIFEST));
    const uint32_t creditWindow = static_cast<uint32_t>(FleetSettings::CREDIT_WINDOW);
    for (uint32_t chunkIndex = 0; chunkIndex < creditWindow; ++chunkIndex) {
        REQUIRE(getChunkValid(requestChunk("site1.dev0001", chunkIndex, 0), chunkIndex));
    }

    // the chunk after the window is refused and counted
    REQUIRE(getRefusal(requestChunk("site1.dev0001", creditWindow, 0))
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(rolloutServer->getRolloutStatistics().creditCount == static_cast<uint64_t>(1));

    // a confirmed chunk moves the window, a chunk before it is refused
    REQUIRE(getChunkValid(requestChunk("site1.dev0001", creditWindow, 1), creditWindow));
    REQUIRE(getRefusal(requestChunk("site1.dev0001", 0, 1))
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // the window ends at the last chunk, which is short
    const uint32_t lastChunkIndex = getChunkCount() - 1;
    REQUIRE(getChunkValid(requestChunk("site1.dev0001", lastChunkIndex, lastChunkIndex),
                          lastChunkIndex));
    REQUIRE(getRefusal(requestChunk("site1.dev0001", lastChunkIndex + 1, lastChunkIndex))
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // a request of another rollout gets the view of the server and is counted as stale
    const FleetMessages::ChunkRequest otherRequest(RolloutId + 1, "site1.dev0001", 0, 0);
    REQUIRE(getState(
                request(FleetDefinitions::FleetMessageType::CHUNK_REQUEST, otherRequest.getBytes()))
            == FleetDefinitions::RolloutStateType::DOWNLOADING);
    const RolloutServer::RolloutStatistics statistics = rolloutServer->getRolloutStatistics();
    REQUIRE(statistics.creditCount == static_cast<uint64_t>(3));
    REQUIRE(statistics.staleCount == static_cast<uint64_t>(1));
    REQUIRE(statistics.chunkCount == creditWindow + 2);
    REQUIRE(statistics.transferCount == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRolloutServer,
                 "Transfers beyond the concurrency bound get BUSY until a slot frees",
                 "[RolloutServer][testConcurrencyBound]")
{
    // two slots, a device that took the announced manifest asks without a status first
    rolloutConfiguration.maximumConcurrentTransfers = 2;
    startServer();
    REQUIRE(getChunkValid(requestChunk("site1.dev0001", 0, 0), 0));
    REQUIRE(getChunkValid(requestChunk("site1.dev0002", 0, 0), 0));

    // the third transfer waits
    REQUIRE(getRefusal(requestChunk("site1.dev0003", 0, 0)) == Definitions::MessageStatusType::BUSY);
    REQUIRE(getRefusal(requestChunk("site1.dev0003", 0, 0)) == Definitions::MessageStatusType::BUSY);
    RolloutServer::RolloutStatistics statistics = rolloutServer->getRolloutStatistics();
    REQUIRE(statistics.busyCount == static_cast<uint64_t>(2));
    REQUIRE(statistics.transferCount == static_cast<size_t>(2));

    // a holder keeps its slot for its next chunk
    REQUIRE(getChunkValid(requestChunk("site1.dev0002", 1, 1), 1));

    // an end frees a slot for the waiting transfer
    REQUIRE(sendEnd("site1.dev0001", FleetDefinitions::RolloutStateType::FAILED, 0)
            == FleetDefinitions::RolloutStateType::FAILED);
    REQUIRE(getChunkValid(requestChunk("site1.dev0003", 0, 0), 0));
    statistics = rolloutServer->getRolloutStatistics();
    REQUIRE(statistics.busyCount == static_cast<uint64_t>(2));
    REQUIRE(statistics.transferCount == static_cast<size_t>(2));

    // a device that ended gets the view of the server for a late chunk request
    REQUIRE(getState(requestChunk("site1.dev0001", 1, 1))
            == FleetDefinitions::RolloutStateType::FAILED);
}

TEST_CASE_METHOD(TestRolloutServer,
                 "A slot silent for the idle timeout is freed",
                 "[RolloutServer][testIdleSlot]")
{
    // one slot, taken by a device that then vanishes
    rolloutConfiguration.maximumConcurrentTransfers = 1;
    startServer();
    REQUIRE(getChunkValid(requestChunk("site1.dev0001", 0, 0), 0));
    REQUIRE(getRefusal(requestChunk("site1.dev0002", 0, 0)) == Definitions::MessageStatusType::BUSY);

    // just before the timeout the slot is held
    mockClock.advanceTime(FleetSettings::TRANSFER_IDLE_TIMEOUT_MSEC - 1ms);
    REQUIRE(getRefusal(requestChunk("site1.dev0002", 0, 0)) == Definitions::MessageStatusType::BUSY);
    REQUIRE(rolloutServer->getRolloutStatistics().releasedCount == static_cast<uint64_t>(0));

    // at the timeout it is freed and counted
    mockClock.advanceTime(1ms);
    REQUIRE(TestSupport::waitFor([this]() {
        const RolloutServer::RolloutStatistics statistics = rolloutServer->getRolloutStatistics();
        return statistics.releasedCount == 1 && statistics.transferCount == 0;
    }));

    // the waiting device takes it, the vanished one waits when it comes back
    REQUIRE(getChunkValid(requestChunk("site1.dev0002", 0, 0), 0));
    REQUIRE(getRefusal(requestChunk("site1.dev0001", 1, 1)) == Definitions::MessageStatusType::BUSY);
    REQUIRE(rolloutServer->getRolloutStatistics().transferCount == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRolloutServer,
                 "A request below the highest chunk served counts the device as resumed",
                 "[RolloutServer][testResumeCounted]")
{
    // a device that lost two chunks and asks for them again
    startServer();
    REQUIRE(getType(sendIdle("site1.dev0001"), FleetDefinitions::FleetMessageType::MANIFEST));
    REQUIRE(getChunkValid(requestChunk("site1.dev0001", 0, 0), 0));
    REQUIRE(getChunkValid(requestChunk("site1.dev0001", 1, 0), 1));
    REQUIRE(getChunkValid(requestChunk("site1.dev0001", 2, 0), 2));
    REQUIRE(getChunkValid(requestChunk("site1.dev0001", 1, 1), 1));
    for (uint32_t chunkIndex = 2; chunkIndex < getChunkCount(); ++chunkIndex) {
        REQUIRE(getChunkValid(requestChunk("site1.dev0001", chunkIndex, chunkIndex), chunkIndex));
    }
    REQUIRE(sendEnd("site1.dev0001", FleetDefinitions::RolloutStateType::ACTIVATED, 0)
            == FleetDefinitions::RolloutStateType::ACTIVATED);

    // a device that reports its own resumes counts too, one without any does not
    REQUIRE(getType(sendIdle("site1.dev0002"), FleetDefinitions::FleetMessageType::MANIFEST));
    REQUIRE(sendEnd("site1.dev0002", FleetDefinitions::RolloutStateType::ACTIVATED, 2)
            == FleetDefinitions::RolloutStateType::ACTIVATED);
    REQUIRE(getType(sendIdle("site1.dev0003"), FleetDefinitions::FleetMessageType::MANIFEST));
    downloadImage("site1.dev0003");

    // the canary ends after its settle time with two of three updated devices resumed
    advanceWaveTime(2 * FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC);
    const std::vector<RolloutServer::WaveReport> waveReports = rolloutServer->getWaveReports();
    REQUIRE(waveReports.size() == static_cast<size_t>(2));
    REQUIRE(waveReports.front().deviceCount == static_cast<size_t>(3));
    REQUIRE(waveReports.front().updatedCount == static_cast<size_t>(3));
    REQUIRE(waveReports.front().resumedCount == static_cast<size_t>(2));
    REQUIRE(waveReports.front().failedCount == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestRolloutServer,
                 "Waves open in the order of the plan when the one before ends",
                 "[RolloutServer][testWaves]")
{
    // only the canary is open
    startServer();
    REQUIRE(getType(sendIdle("site1.dev0001"), FleetDefinitions::FleetMessageType::MANIFEST));
    REQUIRE(getState(sendIdle("site2.dev0001")) == FleetDefinitions::RolloutStateType::IDLE);
    REQUIRE(getState(sendIdle("site3.dev0001")) == FleetDefinitions::RolloutStateType::IDLE);
    downloadImage("site1.dev0001");

    // the canary stays open for its settle time, so every running device reported once
    advanceWaveTime(FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC);
    REQUIRE(rolloutServer->getWaveReports().size() == static_cast<size_t>(1));
    advanceWaveTime(FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC);
    REQUIRE(rolloutServer->getWaveReports().size() == static_cast<size_t>(2));

    // the first wave of the waves part is open, the canary and the last wave are not
    REQUIRE(getType(sendIdle("site2.dev0001"), FleetDefinitions::FleetMessageType::MANIFEST));
    REQUIRE(getState(sendIdle("site3.dev0001")) == FleetDefinitions::RolloutStateType::IDLE);
    REQUIRE(getState(sendIdle("site1.dev0002")) == FleetDefinitions::RolloutStateType::IDLE);
    REQUIRE(getState(requestChunk("site1.dev0001", 0, 0))
            == FleetDefinitions::RolloutStateType::ACTIVATED);
    downloadImage("site2.dev0001");
    advanceWaveTime(2 * FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC);
    REQUIRE(rolloutServer->getWaveReports().size() == static_cast<size_t>(3));

    // the last wave ends the rollout
    REQUIRE(getType(sendIdle("site3.dev0001"), FleetDefinitions::FleetMessageType::MANIFEST));
    downloadImage("site3.dev0001");
    advanceWaveTime(2 * FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC);
    REQUIRE(TestSupport::waitFor([this]() { return rolloutServer->getComplete(); }));
    REQUIRE_FALSE(rolloutServer->getHalted());
    const std::vector<RolloutServer::WaveReport> waveReports = rolloutServer->getWaveReports();
    REQUIRE(waveReports.size() == static_cast<size_t>(3));
    REQUIRE(waveReports.at(0).name == "canary");
    REQUIRE(waveReports.at(1).name == "wave 1");
    REQUIRE(waveReports.at(2).name == "wave 2");
    REQUIRE(std::all_of(waveReports.cbegin(),
                        waveReports.cend(),
                        [](const RolloutServer::WaveReport &waveReport) {
                            // every wave ended with its device updated
                            return waveReport.complete && !waveReport.halted
                                   && waveReport.deviceCount == 1 && waveReport.updatedCount == 1;
                        }));
}

TEST_CASE_METHOD(TestRolloutServer,
                 "A wave past the halt percent halts the rollout, the next waves never open",
                 "[RolloutServer][testHalt]")
{
    // a canary with half of its devices failed stays on the limit and passes
    rolloutConfiguration.haltPercent = 50;
    startServer();
    REQUIRE(getType(sendIdle("site1.dev0001"), FleetDefinitions::FleetMessageType::MANIFEST));
    REQUIRE(getType(sendIdle("site1.dev0002"), FleetDefinitions::FleetMessageType::MANIFEST));
    downloadImage("site1.dev0001");
    REQUIRE(sendEnd("site1.dev0002", FleetDefinitions::RolloutStateType::FAILED, 0)
            == FleetDefinitions::RolloutStateType::FAILED);
    advanceWaveTime(2 * FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC);
    REQUIRE(rolloutServer->getWaveReports().size() == static_cast<size_t>(2));
    REQUIRE_FALSE(rolloutServer->getHalted());

    // a wave with two of three devices failed passes the limit
    REQUIRE(getType(sendIdle("site2.dev0001"), FleetDefinitions::FleetMessageType::MANIFEST));
    REQUIRE(getType(sendIdle("site2.dev0002"), FleetDefinitions::FleetMessageType::MANIFEST));
    REQUIRE(getType(sendIdle("site2.dev0003"), FleetDefinitions::FleetMessageType::MANIFEST));
    downloadImage("site2.dev0001");
    REQUIRE(sendEnd("site2.dev0002", FleetDefinitions::RolloutStateType::FAILED, 0)
            == FleetDefinitions::RolloutStateType::FAILED);
    REQUIRE(sendEnd("site2.dev0003", FleetDefinitions::RolloutStateType::FAILED, 0)
            == FleetDefinitions::RolloutStateType::FAILED);
    advanceWaveTime(2 * FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC);
    REQUIRE(TestSupport::waitFor([this]() { return rolloutServer->getHalted(); }));
    REQUIRE_FALSE(rolloutServer->getComplete());

    // the halted wave is reported and the last wave never opens
    const std::vector<RolloutServer::WaveReport> waveReports = rolloutServer->getWaveReports();
    REQUIRE(waveReports.size() == static_cast<size_t>(2));
    REQUIRE_FALSE(waveReports.at(0).halted);
    REQUIRE(waveReports.at(0).failedCount == static_cast<size_t>(1));
    REQUIRE(waveReports.at(1).halted);
    REQUIRE(waveReports.at(1).deviceCount == static_cast<size_t>(3));
    REQUIRE(waveReports.at(1).failedCount == static_cast<size_t>(2));
    REQUIRE(getState(sendIdle("site3.dev0001")) == FleetDefinitions::RolloutStateType::HALTED);
    REQUIRE(getState(requestChunk("site3.dev0001", 0, 0))
            == FleetDefinitions::RolloutStateType::HALTED);
    mockClock.advanceTime(FleetSettings::WAVE_TIMEOUT_MSEC);
    REQUIRE(getState(sendIdle("site3.dev0002")) == FleetDefinitions::RolloutStateType::HALTED);
    REQUIRE(rolloutServer->getWaveReports().size() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestRolloutServer,
                 "Silent devices of a wave count as failed at the wave timeout",
                 "[RolloutServer][testWaveTimeout]")
{
    // a device that went silent after the manifest, one silent in its download and one updated
    static constexpr std::chrono::milliseconds waveTimeout = 60 * 1000ms;
    rolloutConfiguration.waveTimeout = waveTimeout;
    rolloutConfiguration.haltPercent = 100;
    rolloutConfiguration.transferIdleTimeout = 2 * waveTimeout;
    startServer();
    REQUIRE(getType(sendIdle("site1.dev0001"), FleetDefinitions::FleetMessageType::MANIFEST));
    REQUIRE(getType(sendIdle("site1.dev0002"), FleetDefinitions::FleetMessageType::MANIFEST));
    REQUIRE(getChunkValid(requestChunk("site1.dev0002", 0, 0), 0));
    REQUIRE(getType(sendIdle("site1.dev0003"), FleetDefinitions::FleetMessageType::MANIFEST));
    downloadImage("site1.dev0003");
    REQUIRE(rolloutServer->getRolloutStatistics().transferCount == static_cast<size_t>(1));

    // just before the timeout the wave waits for them
    advanceWaveTime(waveTimeout - 1ms);
    REQUIRE(rolloutServer->getWaveReports().size() == static_cast<size_t>(1));

    // at the timeout both count as failed, the slot goes and the next wave opens
    advanceWaveTime(1ms);
    const std::vector<RolloutServer::WaveReport> waveReports = rolloutServer->getWaveReports();
    REQUIRE(waveReports.size() == static_cast<size_t>(2));
    REQUIRE_FALSE(waveReports.front().complete);
    REQUIRE_FALSE(waveReports.front().halted);
    REQUIRE(waveReports.front().deviceCount == static_cast<size_t>(3));
    REQUIRE(waveReports.front().updatedCount == static_cast<size_t>(1));
    REQUIRE(waveReports.front().failedCount == static_cast<size_t>(2));
    REQUIRE(waveReports.front().duration == waveTimeout);
    REQUIRE(rolloutServer->getRolloutStatistics().transferCount == static_cast<size_t>(0));

    // a silent device that comes back learns that it failed
    REQUIRE(getState(requestChunk("site1.dev0002", 1, 1))
            == FleetDefinitions::RolloutStateType::FAILED);
}

TEST_CASE_METHOD(TestRolloutServer,
                 "The wave reports count updated, resumed and failed devices, bytes and time",
                 "[RolloutServer][testWaveReports]")
{
    // the canary opens with its report at once
    startServer();
    std::vector<RolloutServer::WaveReport> waveReports = rolloutServer->getWaveReports();
    REQUIRE(waveReports.size() == static_cast<size_t>(1));
    REQUIRE(waveReports.front().name == "canary");
    REQUIRE(waveReports.front().deviceCount == static_cast<size_t>(0));

    // a device updates three seconds after the start and another fails at once
    static constexpr std::chrono::milliseconds downloadTime = 3000ms;
    advanceWaveTime(downloadTime);
    REQUIRE(getType(sendIdle("site1.dev0001"), FleetDefinitions::FleetMessageType::MANIFEST));
    downloadImage("site1.dev0001");
    REQUIRE(getType(sendIdle("site1.dev0002"), FleetDefinitions::FleetMessageType::MANIFEST));
    REQUIRE(getChunkValid(requestChunk("site1.dev0002", 0, 0), 0));
    REQUIRE(sendEnd("site1.dev0002", FleetDefinitions::RolloutStateType::FAILED, 0)
            == FleetDefinitions::RolloutStateType::FAILED);

    // the open wave counts while it runs
    advanceWaveTime(1000ms);
    waveReports = rolloutServer->getWaveReports();
    REQUIRE(waveReports.size() == static_cast<size_t>(1));
    REQUIRE(waveReports.front().deviceCount == static_cast<size_t>(2));
    REQUIRE(waveReports.front().updatedCount == static_cast<size_t>(1));
    REQUIRE(waveReports.front().failedCount == static_cast<size_t>(1));
    REQUIRE(waveReports.front().byteCount == image.size() + FleetSettings::CHUNK_SIZE);
    REQUIRE(waveReports.front().duration == downloadTime + 1000ms);
    REQUIRE_FALSE(waveReports.front().complete);

    // the ended canary keeps its counts, halted by its half of failed devices
    advanceWaveTime(2 * FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC - downloadTime - 1000ms);
    REQUIRE(TestSupport::waitFor([this]() { return rolloutServer->getHalted(); }));
    waveReports = rolloutServer->getWaveReports();
    REQUIRE(waveReports.size() == static_cast<size_t>(1));
    REQUIRE(waveReports.front().complete);
    REQUIRE(waveReports.front().halted);
    REQUIRE(waveReports.front().resumedCount == static_cast<size_t>(0));
    REQUIRE(waveReports.front().duration == 2 * FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC);
    const RolloutServer::RolloutStatistics statistics = rolloutServer->getRolloutStatistics();
    REQUIRE(statistics.chunkCount == getChunkCount() + 1);
    REQUIRE(statistics.byteCount == image.size() + FleetSettings::CHUNK_SIZE);
    REQUIRE(statistics.transferCount == static_cast<size_t>(0));

    // the reports stay readable after the stop
    rolloutServer->stop();
    REQUIRE(rolloutServer->getWaveReports().size() == static_cast<size_t>(1));
    REQUIRE(rolloutServer->getRolloutEndpoint().empty());
}
