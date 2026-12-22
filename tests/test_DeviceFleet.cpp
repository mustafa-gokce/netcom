#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>
#include <zmq.hpp>

#include "../apps/fleet/include/DeviceFleet.h"
#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../core/include/Clock.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/RouterServer.h"
#include "../patterns/include/ServerHandler.h"
#include "../patterns/include/ShardMap.h"
#include "../security/include/Crypto.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/KeyStore.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Sample that a test subscriber received, with its topic, its envelope fields and its proxy node.
 */
struct LiveSample
{
    size_t nodeIndex = 0;     // proxy node of the subscriber
    std::string topic;        // topic of the sample
    uint16_t messageType = 0; // message type of the envelope
    uint64_t sequence = 0;    // request id of the envelope, the sequence of the topic
    std::chrono::milliseconds sentTime
        = std::chrono::milliseconds::zero(); // wall time of the envelope
    FleetMessages::SampleValue sampleValue;  // sample of the body
};

/*
 * Durable batch that a test puller received, with its envelope fields and its proxy node.
 */
struct ReceivedBatch
{
    size_t nodeIndex = 0;                                 // proxy node of the puller
    uint16_t messageType = 0;                             // message type of the envelope
    uint64_t requestId = 0;                               // request id of the envelope
    std::string deviceName;                               // device of the batch
    uint64_t batchSequence = 0;                           // batch sequence of the device
    std::vector<FleetMessages::SampleValue> sampleValues; // samples of the batch
};

/*
 * Presence update that the test registry received.
 */
struct ReceivedPresence
{
    uint64_t requestId = 0; // request id of the envelope, the presence sequence of the device
    std::chrono::milliseconds sentTime
        = std::chrono::milliseconds::zero(); // wall time of the envelope
    std::string deviceName;                  // device of the update
    FleetDefinitions::PresenceStateType presenceStateType
        = FleetDefinitions::PresenceStateType::UNKNOWN; // presence of the device
    std::string firmwareVersion;                        // firmware of the device
    uint32_t sampleRate = 0;                            // rate of the device
    std::chrono::milliseconds timeToLive
        = std::chrono::milliseconds::zero(); // time to live of the registry entry
};

/*
 * Chunk request that the mock rollout server received.
 */
struct ReceivedChunkRequest
{
    std::chrono::milliseconds receivedTime
        = std::chrono::milliseconds::zero(); // steady time of the mock clock at the arrival
    uint64_t rolloutId = 0;                  // rollout of the request
    std::string deviceName;                  // device of the request
    uint32_t chunkIndex = 0;                 // chunk that the device asks for
    uint32_t confirmedChunkCount = 0;        // chunks that the device confirmed in a row
};

class MockRolloutServer final : public ServerHandler::ServerHandler
{
public:
    /*
     * Mock rollout server in the test thread: it answers the chunk requests of the fleet with an image.
     * An IDLE status of a device of the open wave gets the manifest of the wave, another status is echoed.
     * The test may refuse the next chunk requests with BUSY or hold them from a chunk on until it answers them.
     */
    explicit MockRolloutServer(Context::Context &context,
                               const Clock::Clock &clock,
                               const std::vector<uint8_t> &image)
        : ServerHandler::ServerHandler()
        , clock(clock)
        , routerServer(context, clock, *this, "test-rollout")
        , image(image)
        , imageHash()
        , manifestBytes()
        , waveSiteName()
        , answeringIdleStatuses(false)
        , firstHeldChunkIndex(std::numeric_limits<uint32_t>::max())
        , busyAnswerCount(0)
        , chunkRequests()
        , rolloutStatuses()
        , heldRequests()
    {
        // hash of the image for the manifests
        [[maybe_unused]] const bool hashed = Crypto::getHash(this->image.data(),
                                                             this->image.size(),
                                                             this->imageHash);
    }
    ~MockRolloutServer() final = default;

    // delete copy constructor and copy assignment operator
    MockRolloutServer(const MockRolloutServer &) = delete;
    MockRolloutServer &operator=(const MockRolloutServer &) = delete;

    // delete move constructor and move assignment operator
    MockRolloutServer(MockRolloutServer &&) = delete;
    MockRolloutServer &operator=(MockRolloutServer &&) = delete;

public:
    /*
     * Answer a chunk request with its chunk, refuse it with BUSY or hold it, and record a rollout status.
     */
    [[nodiscard]] Definitions::MessageStatusType onReceivedRequest(
        const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response) final
    {
        // a chunk request is recorded, then refused, held or answered
        const Envelope::Envelope &envelope = peerRequest.envelope;
        const std::vector<uint8_t> &body = envelope.getBody();
        if (envelope.getMessageType()
            == FleetDefinitions::fromFleetMessageType(
                FleetDefinitions::FleetMessageType::CHUNK_REQUEST)) {
            const FleetMessages::ChunkRequest chunkRequest(body.data(), body.size());
            if (!chunkRequest.getValid()) {
                return chunkRequest.getMessageStatusType();
            }
            ReceivedChunkRequest receivedChunkRequest;
            receivedChunkRequest.receivedTime = this->clock.getTime();
            receivedChunkRequest.rolloutId = chunkRequest.getRolloutId();
            receivedChunkRequest.deviceName = chunkRequest.getDeviceName();
            receivedChunkRequest.chunkIndex = chunkRequest.getChunkIndex();
            receivedChunkRequest.confirmedChunkCount = chunkRequest.getConfirmedChunkCount();
            this->chunkRequests.push_back(receivedChunkRequest);
            if (this->busyAnswerCount > 0) {
                --this->busyAnswerCount;
                return Definitions::MessageStatusType::BUSY;
            }
            if (chunkRequest.getChunkIndex() >= this->firstHeldChunkIndex) {
                this->heldRequests.push_back(peerRequest);
                return Definitions::MessageStatusType::DECODED;
            }
            response = this->getChunkEnvelope(envelope.getRequestId(), chunkRequest);
            return Definitions::MessageStatusType::DECODED;
        }

        // only a rollout status remains
        if (envelope.getMessageType()
            != FleetDefinitions::fromFleetMessageType(
                FleetDefinitions::FleetMessageType::ROLLOUT_STATUS)) {
            return Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE;
        }
        const FleetMessages::RolloutStatus rolloutStatus(body.data(), body.size());
        if (!rolloutStatus.getValid()) {
            return rolloutStatus.getMessageStatusType();
        }
        this->rolloutStatuses.push_back(rolloutStatus);

        // an IDLE device of the open wave learns the manifest, another status is echoed
        const bool waveDevice = this->answeringIdleStatuses
                                && rolloutStatus.getRolloutStateType()
                                       == FleetDefinitions::RolloutStateType::IDLE
                                && FleetDefinitions::getSiteNameOfDeviceName(
                                       rolloutStatus.getDeviceName())
                                       == this->waveSiteName;
        const FleetDefinitions::FleetMessageType answerType
            = waveDevice ? FleetDefinitions::FleetMessageType::MANIFEST
                         : FleetDefinitions::FleetMessageType::ROLLOUT_STATUS;
        const Envelope::Envelope responseEnvelope(FleetDefinitions::fromFleetMessageType(answerType),
                                                  envelope.getRequestId(),
                                                  this->clock.getWallTime(),
                                                  waveDevice ? this->manifestBytes : body);
        response = responseEnvelope.getBytes();
        return Definitions::MessageStatusType::DECODED;
    }

    /*
     * Open the socket in the calling thread and bind it, get BOUND or the failure.
     */
    [[nodiscard]] Definitions::SocketStatusType open(const std::string &endpoint)
    {
        // bind the router
        return this->routerServer.open(endpoint);
    }

    /*
     * Get the socket of the server for a poller.
     */
    [[nodiscard]] Socket::Socket &getSocket()
    {
        // expose the socket
        return this->routerServer.getSocket();
    }

    /*
     * Receive and answer every waiting request without blocking, then forget the silent peers.
     */
    void receiveRequests()
    {
        // hand every request to the server
        std::vector<zmq::message_t> frames;
        while (this->routerServer.getSocket().receive(frames, true)
               == Definitions::SocketStatusType::RECEIVED) {
            [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                = this->routerServer.onReceivedMessage(frames);
        }
        this->routerServer.maintain(this->clock.getTime());
    }

    /*
     * Open the wave of a site with a rollout and a version of the image.
     * An IDLE status of a device of the site gets the manifest when the server answers the statuses.
     */
    void setWave(const uint64_t rolloutId,
                 const std::string &siteName,
                 const std::string &version,
                 const bool answeringIdleStatuses)
    {
        // manifest of the image
        const FleetMessages::Manifest manifest(rolloutId,
                                               version,
                                               this->image.size(),
                                               static_cast<uint32_t>(FleetSettings::CHUNK_SIZE),
                                               this->imageHash);
        this->manifestBytes = manifest.getBytes();
        this->waveSiteName = siteName;
        this->answeringIdleStatuses = answeringIdleStatuses;
    }

    /*
     * Get the topic and the envelope that announce the manifest of the open wave.
     */
    void getAnnouncement(std::string &topic, std::vector<uint8_t> &envelopeBytes) const
    {
        // rollout topic of the site with the manifest
        topic = FleetDefinitions::getRolloutTopic(this->waveSiteName);
        const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                              FleetDefinitions::FleetMessageType::MANIFEST),
                                          1,
                                          this->clock.getWallTime(),
                                          this->manifestBytes);
        envelopeBytes = envelope.getBytes();
    }

    /*
     * Hold the chunk requests from a chunk on until the test answers them.
     */
    void holdChunks(const uint32_t firstHeldChunkIndex)
    {
        // keep the first held chunk
        this->firstHeldChunkIndex = firstHeldChunkIndex;
    }

    /*
     * Answer the held chunk requests, which the fleet may have given up already, and hold no more.
     */
    void answerHeldRequests()
    {
        // send the chunk of every held request
        for (size_t requestIndex = 0; requestIndex < this->heldRequests.size(); ++requestIndex) {
            const netcom::ServerHandler::PeerRequest &peerRequest = this->heldRequests.at(
                requestIndex);
            const std::vector<uint8_t> &body = peerRequest.envelope.getBody();
            const FleetMessages::ChunkRequest chunkRequest(body.data(), body.size());
            [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
                = this->routerServer
                      .sendResponse(peerRequest.routingId,
                                    this->getChunkEnvelope(peerRequest.envelope.getRequestId(),
                                                           chunkRequest));
        }
        this->heldRequests.clear();
        this->firstHeldChunkIndex = std::numeric_limits<uint32_t>::max();
    }

    /*
     * Refuse the next chunk requests with BUSY.
     */
    void refuseChunkRequests(const size_t busyAnswerCount)
    {
        // keep the count of refusals
        this->busyAnswerCount = busyAnswerCount;
    }

    /*
     * Get the refusals that the server still gives.
     */
    [[nodiscard]] size_t getBusyAnswerCount() const
    {
        // expose the count
        return this->busyAnswerCount;
    }

    /*
     * Get the chunk count of the image.
     */
    [[nodiscard]] uint32_t getChunkCount() const
    {
        // every chunk is full but the last one
        return static_cast<uint32_t>((this->image.size() + FleetSettings::CHUNK_SIZE - 1)
                                     / FleetSettings::CHUNK_SIZE);
    }

    /*
     * Get the received chunk requests in the order of their arrival.
     */
    [[nodiscard]] const std::vector<ReceivedChunkRequest> &getChunkRequests() const
    {
        // expose the requests
        return this->chunkRequests;
    }

    /*
     * Get the number of requests of a device for a chunk.
     */
    [[nodiscard]] size_t getChunkRequestCount(const std::string &deviceName,
                                              const uint32_t chunkIndex) const
    {
        // count the requests of the chunk
        return static_cast<size_t>(
            std::count_if(this->chunkRequests.cbegin(),
                          this->chunkRequests.cend(),
                          [&deviceName,
                           chunkIndex](const ReceivedChunkRequest &receivedChunkRequest) {
                              return receivedChunkRequest.deviceName == deviceName
                                     && receivedChunkRequest.chunkIndex == chunkIndex;
                          }));
    }

    /*
     * Get the number of held chunk requests.
     */
    [[nodiscard]] size_t getHeldCount() const
    {
        // expose the count
        return this->heldRequests.size();
    }

    /*
     * Get the received statuses of a device in a state in the order of their arrival.
     */
    [[nodiscard]] std::vector<FleetMessages::RolloutStatus> getRolloutStatuses(
        const std::string &deviceName,
        const FleetDefinitions::RolloutStateType rolloutStateType) const
    {
        // keep the statuses of the device in the state
        std::vector<FleetMessages::RolloutStatus> deviceStatuses;
        std::copy_if(this->rolloutStatuses.cbegin(),
                     this->rolloutStatuses.cend(),
                     std::back_inserter(deviceStatuses),
                     [&deviceName,
                      rolloutStateType](const FleetMessages::RolloutStatus &rolloutStatus) {
                         return rolloutStatus.getDeviceName() == deviceName
                                && rolloutStatus.getRolloutStateType() == rolloutStateType;
                     });
        return deviceStatuses;
    }

private:
    /*
     * Get the response envelope with the chunk that a request asks for.
     */
    [[nodiscard]] std::vector<uint8_t> getChunkEnvelope(
        const uint64_t requestId, const FleetMessages::ChunkRequest &chunkRequest) const
    {
        // bytes of the chunk at its place, the last one holds the rest
        const size_t chunkStart = std::min(static_cast<size_t>(chunkRequest.getChunkIndex())
                                               * FleetSettings::CHUNK_SIZE,
                                           this->image.size());
        const size_t chunkEnd = std::min(chunkStart + FleetSettings::CHUNK_SIZE, this->image.size());
        const std::vector<uint8_t> chunkData(this->image.cbegin()
                                                 + static_cast<std::ptrdiff_t>(chunkStart),
                                             this->image.cbegin()
                                                 + static_cast<std::ptrdiff_t>(chunkEnd));
        const FleetMessages::Chunk chunk(chunkRequest.getRolloutId(),
                                         chunkRequest.getChunkIndex(),
                                         chunkData);
        const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                              FleetDefinitions::FleetMessageType::CHUNK),
                                          requestId,
                                          this->clock.getWallTime(),
                                          chunk.getBytes());
        return envelope.getBytes();
    }

private:
    const Clock::Clock &clock;               // reference for clock
    RouterServer::RouterServer routerServer; // ROUTER that the fleet fetches from
    const std::vector<uint8_t> image;        // image of the rollout
    std::vector<uint8_t> imageHash;          // hash of the image
    std::vector<uint8_t> manifestBytes;      // manifest of the open wave
    std::string waveSiteName;                // site of the open wave
    bool answeringIdleStatuses;              // an IDLE status of the wave gets the manifest
    uint32_t firstHeldChunkIndex;            // first chunk whose requests wait for the test
    size_t busyAnswerCount;                  // chunk requests that are still refused with BUSY
    std::vector<ReceivedChunkRequest> chunkRequests;              // received chunk requests
    std::vector<FleetMessages::RolloutStatus> rolloutStatuses;    // received rollout statuses
    std::vector<netcom::ServerHandler::PeerRequest> heldRequests; // chunk requests that wait
};

} // namespace

class TestDeviceFleet
{
public:
    /*
     * Device fleet test fixture: a fleet of four devices on two sites with two sensors on inproc endpoints.
     * The test binds the subscribers, pullers and servers that the fleet connects to before it starts the fleet.
     * It moves the mock clock in steps and receives for a short real time after every step.
     * So the fleet thread, which maintains after every poll period, keeps up with the steps.
     */
    TestDeviceFleet()
        : mockClock(StartTime, StartWallTime)
        , hostClock()
        , context(nullptr)
        , liveEndpoint(TestSupport::getUniqueInprocEndpoint("devicefleet-live"))
        , durableEndpoint(TestSupport::getUniqueInprocEndpoint("devicefleet-durable"))
        , presenceEndpoint(TestSupport::getUniqueInprocEndpoint("devicefleet-presence"))
        , commandEndpoint(TestSupport::getUniqueInprocEndpoint("devicefleet-command"))
        , rolloutEndpoint(TestSupport::getUniqueInprocEndpoint("devicefleet-rollout"))
        , announceEndpoint(TestSupport::getUniqueInprocEndpoint("devicefleet-announce"))
        , keyDirectory(NETCOM_TEST_FLEET_DIRECTORY)
        , deviceFleetConfiguration()
        , image()
        , liveSockets()
        , durableSockets()
        , presenceSocket()
        , announceSocket()
        , rolloutServer()
        , liveSamples()
        , receivedBatches()
        , receivedPresences()
        , announcing(false)
        , keyNames()
    {
        // initialize context
        this->context.reset(new Context::Context());

        // small fleet with the live, durable, presence and command paths, without randomness
        this->deviceFleetConfiguration.siteCount = 2;
        this->deviceFleetConfiguration.deviceCount = 4;
        this->deviceFleetConfiguration.sensorCount = 2;
        this->deviceFleetConfiguration.sampleRate = TestRate;
        this->deviceFleetConfiguration.seed = TestSeed;
        this->deviceFleetConfiguration.burstChancePerMille = 0;
        this->deviceFleetConfiguration.dropoutChancePerMille = 0;
        this->deviceFleetConfiguration.liveEndpoints = {this->liveEndpoint};
        this->deviceFleetConfiguration.durableEndpoints = {this->durableEndpoint};
        this->deviceFleetConfiguration.presenceEndpoint = this->presenceEndpoint;
        this->deviceFleetConfiguration.commandEndpoint = this->commandEndpoint;

        // image of three full chunks and a short last one
        static constexpr size_t fullChunkCount = 3;
        static constexpr size_t lastChunkSize = 10;
        this->image.resize(fullChunkCount * FleetSettings::CHUNK_SIZE + lastChunkSize);
        for (size_t byteIndex = 0; byteIndex < this->image.size(); ++byteIndex) {
            this->image.at(byteIndex) = static_cast<uint8_t>((byteIndex * 13) & 0xFF);
        }
    }
    ~TestDeviceFleet()
    {
        // remove the key files of the test, a missing file is no error
        const KeyStore::KeyStore keyStore(this->keyDirectory);
        std::for_each(this->keyNames.cbegin(),
                      this->keyNames.cend(),
                      [&keyStore](const std::string &keyName) {
                          [[maybe_unused]] const int publicResult = std::remove(
                              keyStore.getPublicKeyPath(keyName).c_str());
                          [[maybe_unused]] const int secretResult = std::remove(
                              keyStore.getSecretKeyPath(keyName).c_str());
                      });

        // close the context after every socket of the test
        this->rolloutServer.reset(nullptr);
        this->announceSocket.reset(nullptr);
        this->presenceSocket.reset(nullptr);
        this->durableSockets.clear();
        this->liveSockets.clear();
        this->context.reset(nullptr);
    }

    /*
     * Create a fleet of the configuration of the test.
     */
    [[nodiscard]] std::unique_ptr<DeviceFleet::DeviceFleet> createDeviceFleet()
    {
        // expose the object under test to its owner
        return std::unique_ptr<DeviceFleet::DeviceFleet>(
            new DeviceFleet::DeviceFleet(*this->context,
                                         this->mockClock,
                                         WorkerName,
                                         this->deviceFleetConfiguration));
    }

    // delete copy and move operators
    TestDeviceFleet(const TestDeviceFleet &other) = delete;
    TestDeviceFleet &operator=(const TestDeviceFleet &other) = delete;
    TestDeviceFleet(TestDeviceFleet &&other) noexcept = delete;
    TestDeviceFleet &operator=(TestDeviceFleet &&other) noexcept = delete;

    /*
     * Leave only the live path in the configuration.
     */
    void setLiveOnly()
    {
        // drop the other paths
        this->deviceFleetConfiguration.durableEndpoints.clear();
        this->deviceFleetConfiguration.presenceEndpoint.clear();
        this->deviceFleetConfiguration.commandEndpoint.clear();
    }

    /*
     * Bind a subscriber of every topic, which stands for the ingest of the next proxy node.
     */
    [[nodiscard]] bool bindLiveSocket(
        const std::string &endpoint,
        const SocketOptions::SocketOptions &socketOptions = SocketOptions::SocketOptions())
    {
        // subscriber of every topic
        this->liveSockets.emplace_back(
            new Socket::Socket(*this->context, Definitions::SocketType::SUB, "test-live"));
        Socket::Socket &liveSocket = *this->liveSockets.back();
        return liveSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED
               && liveSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND
               && liveSocket.subscribe("") == Definitions::SocketStatusType::OPENED;
    }

    /*
     * Bind a puller of the batches, which stands for the durable ingest of the next proxy node.
     */
    [[nodiscard]] bool bindDurableSocket(
        const std::string &endpoint,
        const SocketOptions::SocketOptions &socketOptions = SocketOptions::SocketOptions())
    {
        // puller of the batches
        this->durableSockets.emplace_back(
            new Socket::Socket(*this->context, Definitions::SocketType::PULL, "test-durable"));
        Socket::Socket &durableSocket = *this->durableSockets.back();
        return durableSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED
               && durableSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND;
    }

    /*
     * Bind the puller of the presence updates, which stands for the registry.
     */
    [[nodiscard]] bool bindPresenceSocket()
    {
        // puller of the updates
        this->presenceSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PULL, "test-presence"));
        return this->presenceSocket->open() == Definitions::SocketStatusType::OPENED
               && this->presenceSocket->bind(this->presenceEndpoint)
                      == Definitions::SocketStatusType::BOUND;
    }

    /*
     * Bind the mock rollout server and the publisher of the manifests and give their endpoints to the fleet.
     */
    [[nodiscard]] bool bindRollout()
    {
        // the fleet fetches from the server and hears the manifests from the publisher
        this->deviceFleetConfiguration.rolloutEndpoint = this->rolloutEndpoint;
        this->deviceFleetConfiguration.announceEndpoint = this->announceEndpoint;
        this->rolloutServer.reset(
            new MockRolloutServer(*this->context, this->mockClock, this->image));
        this->announceSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PUB, "test-announce"));
        return this->rolloutServer->open(this->rolloutEndpoint)
                   == Definitions::SocketStatusType::BOUND
               && this->announceSocket->open() == Definitions::SocketStatusType::OPENED
               && this->announceSocket->bind(this->announceEndpoint)
                      == Definitions::SocketStatusType::BOUND;
    }

    /*
     * Get a loopback TCP endpoint on which nothing listens, from a port that the system gave and freed.
     */
    [[nodiscard]] std::string getUnusedTcpEndpoint()
    {
        // bind on a port of the system and close the socket again
        Socket::Socket portSocket(*this->context, Definitions::SocketType::PULL, "test-port");
        REQUIRE(portSocket.open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(portSocket.bind(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);
        const std::string endpoint = portSocket.getLastEndpoint();
        portSocket.close();
        return endpoint;
    }

    /*
     * Generate a key pair and save it in the key directory under a name, its files are removed at the end.
     */
    [[nodiscard]] bool writeKeyPair(const std::string &keyName,
                                    CurveKeyPair::CurveKeyPair &curveKeyPair)
    {
        // generate and save the pair
        const KeyStore::KeyStore keyStore(this->keyDirectory);
        this->keyNames.push_back(keyName);
        return CurveKeys::generate(curveKeyPair) == CurveKeys::KeyStatusType::VALID
               && keyStore.saveKeyPair(keyName, curveKeyPair) == CurveKeys::KeyStatusType::VALID;
    }

    /*
     * Receive everything that the fleet sends for a real time window and answer the rollout requests.
     * The window paces the steps of the mock clock, so the fleet thread sees the time move in small steps.
     */
    void receiveMessages(const std::chrono::milliseconds window)
    {
        // announce the manifest of the open wave, a device ignores a manifest that it already took
        if (this->announcing) {
            std::string topic;
            std::vector<uint8_t> envelopeBytes;
            this->rolloutServer->getAnnouncement(topic, envelopeBytes);
            std::vector<zmq::message_t> frames;
            frames.emplace_back(topic.data(), topic.size());
            frames.emplace_back(envelopeBytes.data(), envelopeBytes.size());
            [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
                = this->announceSocket->send(frames, true);
        }

        // watch every socket of the test
        Poller::Poller poller;
        for (size_t nodeIndex = 0; nodeIndex < this->liveSockets.size(); ++nodeIndex) {
            [[maybe_unused]] const size_t socketIndex = poller.add(*this->liveSockets.at(nodeIndex),
                                                                   Poller::PollEventType::READABLE);
        }
        for (size_t nodeIndex = 0; nodeIndex < this->durableSockets.size(); ++nodeIndex) {
            [[maybe_unused]] const size_t socketIndex = poller.add(*this->durableSockets.at(
                                                                       nodeIndex),
                                                                   Poller::PollEventType::READABLE);
        }
        if (this->presenceSocket != nullptr) {
            [[maybe_unused]] const size_t socketIndex = poller.add(*this->presenceSocket,
                                                                   Poller::PollEventType::READABLE);
        }
        if (this->rolloutServer != nullptr) {
            [[maybe_unused]] const size_t socketIndex = poller.add(this->rolloutServer->getSocket(),
                                                                   Poller::PollEventType::READABLE);
        }

        // receive until the window ends
        const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                               + window;
        this->drainSockets();
        std::chrono::steady_clock::time_point currentTime = std::chrono::steady_clock::now();
        while (currentTime < deadline) {
            [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - currentTime));
            this->drainSockets();
            currentTime = std::chrono::steady_clock::now();
        }
    }

    /*
     * Move the mock clock in steps until the condition holds, at most for a time of the mock clock.
     * Every step receives for a short real time first, get false when the condition still fails at the end.
     */
    [[nodiscard]] bool advanceUntil(const std::chrono::milliseconds step,
                                    const std::chrono::milliseconds maximumTime,
                                    const std::function<bool()> &condition)
    {
        // step until the condition holds or the time is over
        for (std::chrono::milliseconds waitedTime = 0ms; waitedTime < maximumTime;
             waitedTime += step) {
            this->receiveMessages(ReceiveWindow);
            if (condition()) {
                return true;
            }
            this->mockClock.advanceTime(step);
        }

        // last look at the condition
        this->receiveMessages(ReceiveWindow);
        return condition();
    }

    /*
     * Move the mock clock in steps for a time of the mock clock and receive what the fleet sends.
     */
    void advanceFor(const std::chrono::milliseconds step, const std::chrono::milliseconds duration)
    {
        // a condition that never holds runs for the whole time
        [[maybe_unused]] const bool held = this->advanceUntil(step, duration, []() noexcept {
            return false;
        });
    }

    /*
     * Get the received samples of a topic in the order of their arrival.
     */
    [[nodiscard]] std::vector<LiveSample> getTopicSamples(const std::string &topic) const
    {
        // keep the samples of the topic
        std::vector<LiveSample> topicSamples;
        std::copy_if(this->liveSamples.cbegin(),
                     this->liveSamples.cend(),
                     std::back_inserter(topicSamples),
                     [&topic](const LiveSample &liveSample) { return liveSample.topic == topic; });
        return topicSamples;
    }

    /*
     * Get the topics of every sensor of the devices with the sensor kind of each.
     */
    [[nodiscard]] std::map<std::string, FleetDefinitions::SensorKindType> getDeviceTopics(
        const std::vector<std::string> &deviceNames) const
    {
        // every sensor of every device
        std::map<std::string, FleetDefinitions::SensorKindType> deviceTopics;
        for (size_t deviceIndex = 0; deviceIndex < deviceNames.size(); ++deviceIndex) {
            for (size_t sensorIndex = 0; sensorIndex < this->deviceFleetConfiguration.sensorCount;
                 ++sensorIndex) {
                const FleetDefinitions::SensorKindType sensorKindType
                    = FleetDefinitions::getSensorKindTypeOfIndex(sensorIndex);
                deviceTopics.emplace(FleetDefinitions::getTopic(deviceNames.at(deviceIndex),
                                                                sensorKindType),
                                     sensorKindType);
            }
        }
        return deviceTopics;
    }

    /*
     * Get whether every topic of the devices has at least a number of received samples.
     */
    [[nodiscard]] bool getEveryTopicHas(const std::vector<std::string> &deviceNames,
                                        const size_t sampleCount) const
    {
        // count the samples of every topic
        std::map<std::string, size_t> topicCounts;
        std::for_each(this->liveSamples.cbegin(),
                      this->liveSamples.cend(),
                      [&topicCounts](const LiveSample &liveSample) {
                          ++topicCounts[liveSample.topic];
                      });

        // every topic of the devices must have them
        const std::map<std::string, FleetDefinitions::SensorKindType> deviceTopics
            = this->getDeviceTopics(deviceNames);
        return std::all_of(
            deviceTopics.cbegin(),
            deviceTopics.cend(),
            [&topicCounts, sampleCount](
                const std::pair<const std::string, FleetDefinitions::SensorKindType> &deviceTopic) {
                const std::map<std::string, size_t>::const_iterator iterator = topicCounts.find(
                    deviceTopic.first);
                return iterator != topicCounts.cend() && iterator->second >= sampleCount;
            });
    }

    /*
     * Get the received batches of a device in the order of their arrival.
     */
    [[nodiscard]] std::vector<ReceivedBatch> getDeviceBatches(const std::string &deviceName) const
    {
        // keep the batches of the device
        std::vector<ReceivedBatch> deviceBatches;
        std::copy_if(this->receivedBatches.cbegin(),
                     this->receivedBatches.cend(),
                     std::back_inserter(deviceBatches),
                     [&deviceName](const ReceivedBatch &receivedBatch) {
                         return receivedBatch.deviceName == deviceName;
                     });
        return deviceBatches;
    }

    /*
     * Get whether every device has at least a number of received batches.
     */
    [[nodiscard]] bool getEveryDeviceHas(const std::vector<std::string> &deviceNames,
                                         const size_t batchCount) const
    {
        // every device must have them
        return std::all_of(deviceNames.cbegin(),
                           deviceNames.cend(),
                           [this, batchCount](const std::string &deviceName) {
                               return this->getDeviceBatches(deviceName).size() >= batchCount;
                           });
    }

    /*
     * Get the received presence updates of a device in the order of their arrival.
     */
    [[nodiscard]] std::vector<ReceivedPresence> getDevicePresences(const std::string &deviceName) const
    {
        // keep the updates of the device
        std::vector<ReceivedPresence> devicePresences;
        std::copy_if(this->receivedPresences.cbegin(),
                     this->receivedPresences.cend(),
                     std::back_inserter(devicePresences),
                     [&deviceName](const ReceivedPresence &receivedPresence) {
                         return receivedPresence.deviceName == deviceName;
                     });
        return devicePresences;
    }

    /*
     * Send a command to the fleet and decode its answer, get the outcome of the command.
     */
    [[nodiscard]] static Definitions::RequestStatusType sendCommand(
        DeviceFleet::DeviceCommandClient &deviceCommandClient,
        const std::string &deviceName,
        const FleetDefinitions::DeviceCommandType deviceCommandType,
        const uint32_t value,
        bool &accepted,
        uint32_t &answeredValue)
    {
        // send the command and decode the answer
        std::vector<uint8_t> responseBody;
        const Definitions::RequestStatusType requestStatusType
            = deviceCommandClient
                  .sendDeviceCommand(FleetMessages::DeviceCommandRequest(deviceName,
                                                                         deviceCommandType,
                                                                         value),
                                     responseBody);
        const FleetMessages::DeviceCommandResponse deviceCommandResponse(responseBody.data(),
                                                                         responseBody.size());
        accepted = deviceCommandResponse.getValid() && deviceCommandResponse.getAccepted();
        answeredValue = deviceCommandResponse.getValue();
        return requestStatusType;
    }

    /*
     * Get the spacings of the sample times of consecutive samples in milliseconds.
     */
    [[nodiscard]] static std::vector<int64_t> getSpacings(const std::vector<LiveSample> &topicSamples)
    {
        // difference of every sample to the one before
        std::vector<int64_t> spacings;
        for (size_t sampleIndex = 1; sampleIndex < topicSamples.size(); ++sampleIndex) {
            spacings.push_back((topicSamples.at(sampleIndex).sampleValue.sampleTime
                                - topicSamples.at(sampleIndex - 1).sampleValue.sampleTime)
                                   .count());
        }
        return spacings;
    }

    /*
     * Get the shortest jittered period of a rate in milliseconds.
     */
    [[nodiscard]] static int64_t getShortestPeriod(const uint32_t sampleRate)
    {
        // period of the rate shortened by half of the jitter
        static constexpr int64_t millisecondsPerSecond = 1000;
        static constexpr int64_t percentCount = 100;
        return millisecondsPerSecond / static_cast<int64_t>(sampleRate)
               * (percentCount - FleetSettings::JITTER_PERCENT / 2) / percentCount;
    }

    /*
     * Get the longest jittered period of a rate in milliseconds.
     */
    [[nodiscard]] static int64_t getLongestPeriod(const uint32_t sampleRate)
    {
        // period of the rate lengthened by half of the jitter
        static constexpr int64_t millisecondsPerSecond = 1000;
        static constexpr int64_t percentCount = 100;
        return millisecondsPerSecond / static_cast<int64_t>(sampleRate)
               * (percentCount + FleetSettings::JITTER_PERCENT / 2) / percentCount;
    }

private:
    /*
     * Receive the waiting messages of every socket of the test without blocking.
     */
    void drainSockets()
    {
        // samples of every proxy node
        std::vector<zmq::message_t> frames;
        for (size_t nodeIndex = 0; nodeIndex < this->liveSockets.size(); ++nodeIndex) {
            while (this->liveSockets.at(nodeIndex)->receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                this->keepSample(nodeIndex, frames);
            }
        }

        // batches of every proxy node
        for (size_t nodeIndex = 0; nodeIndex < this->durableSockets.size(); ++nodeIndex) {
            while (this->durableSockets.at(nodeIndex)->receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                this->keepBatch(nodeIndex, frames);
            }
        }

        // presence updates
        while (this->presenceSocket != nullptr
               && this->presenceSocket->receive(frames, true)
                      == Definitions::SocketStatusType::RECEIVED) {
            this->keepPresence(frames);
        }

        // rollout requests
        if (this->rolloutServer != nullptr) {
            this->rolloutServer->receiveRequests();
        }
    }

    /*
     * Keep a sample message of a topic and an envelope.
     */
    void keepSample(const size_t nodeIndex, const std::vector<zmq::message_t> &frames)
    {
        // message must be a topic and an envelope
        REQUIRE(frames.size() == static_cast<size_t>(2));
        const Envelope::Envelope envelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                          frames.at(1).size());
        REQUIRE(envelope.getValid());
        const FleetMessages::Sample sample(envelope.getBody().data(), envelope.getBody().size());
        REQUIRE(sample.getValid());

        // keep the fields
        LiveSample liveSample;
        liveSample.nodeIndex = nodeIndex;
        liveSample.topic = std::string(static_cast<const char *>(frames.at(0).data()),
                                       frames.at(0).size());
        liveSample.messageType = envelope.getMessageType();
        liveSample.sequence = envelope.getRequestId();
        liveSample.sentTime = envelope.getSentTime();
        liveSample.sampleValue = sample.getSampleValue();
        this->liveSamples.push_back(liveSample);
    }

    /*
     * Keep a batch message in either layout.
     */
    void keepBatch(const size_t nodeIndex, const std::vector<zmq::message_t> &frames)
    {
        // message must be the device name and an envelope
        REQUIRE(frames.size() == static_cast<size_t>(2));
        const std::string deviceName(static_cast<const char *>(frames.at(0).data()),
                                     frames.at(0).size());
        const Envelope::Envelope envelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                          frames.at(1).size());
        REQUIRE(envelope.getValid());
        const std::vector<uint8_t> &body = envelope.getBody();

        // keep the fields of the layout
        ReceivedBatch receivedBatch;
        receivedBatch.nodeIndex = nodeIndex;
        receivedBatch.messageType = envelope.getMessageType();
        receivedBatch.requestId = envelope.getRequestId();
        if (receivedBatch.messageType
            == FleetDefinitions::fromFleetMessageType(
                FleetDefinitions::FleetMessageType::ROW_BATCH)) {
            const FleetMessages::RowBatch rowBatch(body.data(), body.size());
            REQUIRE(rowBatch.getValid());
            receivedBatch.deviceName = rowBatch.getDeviceName();
            REQUIRE(receivedBatch.deviceName == deviceName);
            receivedBatch.batchSequence = rowBatch.getBatchSequence();
            receivedBatch.sampleValues = rowBatch.getSampleValues();
        } else {
            const FleetMessages::ColumnBatch columnBatch(body.data(), body.size());
            REQUIRE(columnBatch.getValid());
            receivedBatch.deviceName = columnBatch.getDeviceName();
            REQUIRE(receivedBatch.deviceName == deviceName);
            receivedBatch.batchSequence = columnBatch.getBatchSequence();
            receivedBatch.sampleValues = columnBatch.getSampleValues();
        }
        this->receivedBatches.push_back(receivedBatch);
    }

    /*
     * Keep a presence update message.
     */
    void keepPresence(const std::vector<zmq::message_t> &frames)
    {
        // message must be one envelope
        REQUIRE(frames.size() == static_cast<size_t>(1));
        const Envelope::Envelope envelope(static_cast<const uint8_t *>(frames.at(0).data()),
                                          frames.at(0).size());
        REQUIRE(envelope.getValid());
        REQUIRE(envelope.getMessageType()
                == FleetDefinitions::fromFleetMessageType(
                    FleetDefinitions::FleetMessageType::PRESENCE_UPDATE));
        const FleetMessages::PresenceUpdate presenceUpdate(envelope.getBody().data(),
                                                           envelope.getBody().size());
        REQUIRE(presenceUpdate.getValid());

        // keep the fields
        ReceivedPresence receivedPresence;
        receivedPresence.requestId = envelope.getRequestId();
        receivedPresence.sentTime = envelope.getSentTime();
        receivedPresence.deviceName = presenceUpdate.getDeviceName();
        receivedPresence.presenceStateType = presenceUpdate.getPresenceStateType();
        receivedPresence.firmwareVersion = presenceUpdate.getFirmwareVersion();
        receivedPresence.sampleRate = presenceUpdate.getSampleRate();
        receivedPresence.timeToLive = presenceUpdate.getTimeToLive();
        this->receivedPresences.push_back(receivedPresence);
    }

protected:
    static constexpr std::string_view WorkerName = "fleet";        // name of the worker under test
    static constexpr std::chrono::milliseconds StartTime = 1000ms; // steady time of the start
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms; // wall time of the start
    static constexpr std::chrono::milliseconds ReceiveWindow
        = 10ms; // real time that the test receives for after every step of the mock clock
    static constexpr std::chrono::milliseconds MaximumLag
        = 2000ms; // longest time of the mock clock from a due event to its maintenance in a test
    static constexpr uint32_t TestSeed = 7; // seed of the fleet
    static constexpr uint32_t TestRate = 4; // samples per second of every sensor

protected:
    MockClock::MockClock mockClock; // clock that the test moves, read by the worker thread
    HostClock::HostClock hostClock; // clock of the command client, whose wait ends in real time
    std::unique_ptr<Context::Context> context; // context of the test
    const std::string liveEndpoint;            // inproc endpoint of the live socket
    const std::string durableEndpoint;         // inproc endpoint of the durable socket
    const std::string presenceEndpoint;        // inproc endpoint of the presence socket
    const std::string commandEndpoint;         // inproc endpoint of the command socket
    const std::string rolloutEndpoint;         // inproc endpoint of the rollout server
    const std::string announceEndpoint;        // inproc endpoint of the manifest publisher
    const std::string keyDirectory;            // directory of the key files of the secured mode
    DeviceFleet::DeviceFleetConfiguration deviceFleetConfiguration; // configuration of the fleet
    std::vector<uint8_t> image;                                     // image of the rollouts
    std::vector<std::unique_ptr<Socket::Socket>> liveSockets;    // subscribers of the proxy nodes
    std::vector<std::unique_ptr<Socket::Socket>> durableSockets; // pullers of the proxy nodes
    std::unique_ptr<Socket::Socket> presenceSocket;              // puller of the registry
    std::unique_ptr<Socket::Socket> announceSocket;              // publisher of the manifests
    std::unique_ptr<MockRolloutServer> rolloutServer;            // rollout server of the test
    std::vector<LiveSample> liveSamples;                         // received samples
    std::vector<ReceivedBatch> receivedBatches;                  // received batches
    std::vector<ReceivedPresence> receivedPresences;             // received presence updates
    bool announcing;                   // the manifest of the open wave goes out before every step
    std::vector<std::string> keyNames; // key files that the test wrote
};

TEST_CASE_METHOD(TestDeviceFleet,
                 "The same seed gives the same samples and the same device names on every run",
                 "[DeviceFleet][testSeededStream]")
{
    // three runs of the live path with bursts: two with the same seed and one with another seed
    static constexpr uint64_t comparedRoundCount = 8;
    setLiveOnly();
    deviceFleetConfiguration.burstChancePerMille = 200;
    REQUIRE(bindLiveSocket(liveEndpoint));
    const std::vector<uint32_t> seeds = {TestSeed, TestSeed, TestSeed + 1};
    std::vector<std::map<std::pair<std::string, uint64_t>, FleetMessages::SampleValue>> streams;
    std::vector<std::vector<std::string>> deviceNameLists;
    for (size_t runIndex = 0; runIndex < seeds.size(); ++runIndex) {
        // run the fleet until every topic has the compared rounds and receive what is left after its stop
        deviceFleetConfiguration.seed = seeds.at(runIndex);
        liveSamples.clear();
        std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
        const std::vector<std::string> deviceNames = deviceFleet->getDeviceNames();
        REQUIRE(deviceFleet->start());
        REQUIRE(advanceUntil(50ms, Settings::TEST_WAIT_TIMEOUT_MSEC, [this, &deviceNames]() {
            return getEveryTopicHas(deviceNames, comparedRoundCount);
        }));
        deviceFleet->stop();
        receiveMessages(ReceiveWindow);

        // keep the samples of the compared rounds by topic and sequence
        std::map<std::pair<std::string, uint64_t>, FleetMessages::SampleValue> stream;
        std::for_each(liveSamples.cbegin(),
                      liveSamples.cend(),
                      [&stream](const LiveSample &liveSample) {
                          if (liveSample.sequence <= comparedRoundCount) {
                              stream[std::make_pair(liveSample.topic, liveSample.sequence)]
                                  = liveSample.sampleValue;
                          }
                      });
        streams.push_back(stream);
        deviceNameLists.push_back(deviceNames);
    }

    // check the names of the devices, the same for every seed
    REQUIRE(deviceNameLists.at(0)
            == std::vector<std::string>(
                {"site1.dev0001", "site1.dev0002", "site2.dev0001", "site2.dev0002"}));
    REQUIRE(deviceNameLists.at(1) == deviceNameLists.at(0));
    REQUIRE(deviceNameLists.at(2) == deviceNameLists.at(0));

    // check that the runs of the same seed agree in every value, flag and kind, the other seed differs
    size_t commonCount = 0;
    size_t differentCount = 0;
    const std::map<std::pair<std::string, uint64_t>, FleetMessages::SampleValue> &firstStream
        = streams.at(0);
    const std::map<std::pair<std::string, uint64_t>, FleetMessages::SampleValue> &otherStream
        = streams.at(2);
    std::for_each(streams.at(1).cbegin(),
                  streams.at(1).cend(),
                  [&firstStream, &otherStream, &commonCount, &differentCount](
                      const std::pair<const std::pair<std::string, uint64_t>,
                                      FleetMessages::SampleValue> &entry) {
                      // same seed
                      const std::map<std::pair<std::string, uint64_t>,
                                     FleetMessages::SampleValue>::const_iterator sameIterator
                          = firstStream.find(entry.first);
                      if (sameIterator != firstStream.cend()) {
                          ++commonCount;
                          REQUIRE(sameIterator->second.value
                                  == Catch::Approx(entry.second.value).epsilon(0.0));
                          REQUIRE(sameIterator->second.qualityFlags == entry.second.qualityFlags);
                          REQUIRE(sameIterator->second.sensorKindType
                                  == entry.second.sensorKindType);
                      }

                      // other seed
                      const std::map<std::pair<std::string, uint64_t>,
                                     FleetMessages::SampleValue>::const_iterator otherIterator
                          = otherStream.find(entry.first);
                      if (otherIterator != otherStream.cend()
                          && otherIterator->second.value
                                 != Catch::Approx(entry.second.value).epsilon(0.0)) {
                          ++differentCount;
                      }
                  });
    const size_t topicCount = deviceNameLists.at(0).size() * deviceFleetConfiguration.sensorCount;
    REQUIRE(commonCount >= topicCount * comparedRoundCount / 2);
    REQUIRE(differentCount > static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestDeviceFleet,
                 "Samples are stamped with the wall clock, never with the steady time",
                 "[DeviceFleet][testWallClockStamp]")
{
    // a live fleet whose wall clock lies far from its steady clock
    static constexpr std::chrono::milliseconds step = 25ms;
    static constexpr std::chrono::milliseconds wallStep = 3600 * 1000ms;
    static constexpr size_t firstRoundCount = 4;
    static constexpr size_t laterRoundCount = 6;
    setLiveOnly();
    REQUIRE(bindLiveSocket(liveEndpoint));
    std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
    const std::vector<std::string> deviceNames = deviceFleet->getDeviceNames();
    REQUIRE(deviceFleet->start());
    REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [this, &deviceNames]() {
        return getEveryTopicHas(deviceNames, firstRoundCount);
    }));

    // the wall clock steps back an hour as after a correction, the steady clock goes on
    const std::chrono::milliseconds stepWallTime = mockClock.getWallTime();
    mockClock.setWallTime(stepWallTime - wallStep);
    REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [this, &deviceNames]() {
        return getEveryTopicHas(deviceNames, firstRoundCount + laterRoundCount);
    }));
    deviceFleet->stop();

    // check every topic: stamps of the wall clock, spaced by the steady period, with one step of the wall clock
    const int64_t shortestSpacing = getShortestPeriod(TestRate) - 2 * step.count();
    const int64_t longestSpacing = getLongestPeriod(TestRate) + 2 * step.count();
    const std::map<std::string, FleetDefinitions::SensorKindType> deviceTopics = getDeviceTopics(
        deviceNames);
    std::for_each(
        deviceTopics.cbegin(),
        deviceTopics.cend(),
        [this, stepWallTime, shortestSpacing, longestSpacing](
            const std::pair<const std::string, FleetDefinitions::SensorKindType> &deviceTopic) {
            // samples of the topic before and after the step of the wall clock
            const std::vector<LiveSample> topicSamples = getTopicSamples(deviceTopic.first);
            REQUIRE(topicSamples.size() >= firstRoundCount + laterRoundCount);
            REQUIRE(topicSamples.front().sampleValue.sampleTime >= StartWallTime - 2 * step);
            REQUIRE(topicSamples.back().sampleValue.sampleTime
                    < stepWallTime - wallStep + Settings::TEST_WAIT_TIMEOUT_MSEC);
            size_t wallStepCount = 0;
            for (size_t sampleIndex = 0; sampleIndex < topicSamples.size(); ++sampleIndex) {
                // a sample goes out after its stamp within the lag of a test
                const LiveSample &liveSample = topicSamples.at(sampleIndex);
                int64_t sendDelay = (liveSample.sentTime - liveSample.sampleValue.sampleTime).count();
                if (sendDelay < 0) {
                    sendDelay += wallStep.count();
                }
                REQUIRE(sendDelay >= 0);
                REQUIRE(sendDelay <= MaximumLag.count());
                if (sampleIndex == 0) {
                    continue;
                }

                // the next round follows by its steady period with the next sequence
                const LiveSample &previousSample = topicSamples.at(sampleIndex - 1);
                REQUIRE(liveSample.sequence == previousSample.sequence + 1);
                int64_t spacing = (liveSample.sampleValue.sampleTime
                                   - previousSample.sampleValue.sampleTime)
                                      .count();
                if (spacing < 0) {
                    ++wallStepCount;
                    spacing += wallStep.count();
                }
                REQUIRE(spacing >= shortestSpacing);
                REQUIRE(spacing <= longestSpacing);
            }
            REQUIRE(wallStepCount == static_cast<size_t>(1));
        });
}

TEST_CASE_METHOD(TestDeviceFleet,
                 "A device publishes every sensor at its rate with a sequence per topic",
                 "[DeviceFleet][testLiveSamples]")
{
    // three sensors on the live path
    static constexpr std::chrono::milliseconds step = 25ms;
    static constexpr size_t roundCount = 8;
    setLiveOnly();
    deviceFleetConfiguration.sensorCount = 3;
    REQUIRE(bindLiveSocket(liveEndpoint));
    std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
    const std::vector<std::string> deviceNames = deviceFleet->getDeviceNames();
    REQUIRE(deviceFleet->start());
    REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [this, &deviceNames]() {
        return getEveryTopicHas(deviceNames, roundCount);
    }));
    deviceFleet->stop();
    REQUIRE(deviceFleet->getSampleCount() >= liveSamples.size());

    // check every sample: a topic of a device, the kind of its topic, a value in the range of the kind
    const std::map<std::string, FleetDefinitions::SensorKindType> deviceTopics = getDeviceTopics(
        deviceNames);
    const uint8_t outOfRangeFlag = FleetDefinitions::fromQualityFlagType(
        FleetDefinitions::QualityFlagType::OUT_OF_RANGE);
    const uint8_t knownFlags = static_cast<uint8_t>(
        outOfRangeFlag
        | FleetDefinitions::fromQualityFlagType(FleetDefinitions::QualityFlagType::ESTIMATED));
    std::for_each(liveSamples.cbegin(),
                  liveSamples.cend(),
                  [&deviceTopics, outOfRangeFlag, knownFlags](const LiveSample &liveSample) {
                      const std::map<std::string, FleetDefinitions::SensorKindType>::const_iterator
                          iterator
                          = deviceTopics.find(liveSample.topic);
                      REQUIRE_FALSE(iterator == deviceTopics.cend());
                      REQUIRE(liveSample.messageType
                              == FleetDefinitions::fromFleetMessageType(
                                  FleetDefinitions::FleetMessageType::SAMPLE));
                      REQUIRE(liveSample.sampleValue.sensorKindType == iterator->second);
                      const FleetDefinitions::SensorProperties sensorProperties
                          = FleetDefinitions::getSensorProperties(iterator->second);
                      REQUIRE(liveSample.sampleValue.value >= sensorProperties.minimumValue);
                      REQUIRE(liveSample.sampleValue.value <= sensorProperties.maximumValue);
                      REQUIRE((liveSample.sampleValue.qualityFlags & ~knownFlags) == 0);
                      const bool edgeValue = liveSample.sampleValue.value
                                                 <= sensorProperties.minimumValue
                                             || liveSample.sampleValue.value
                                                    >= sensorProperties.maximumValue;
                      const bool outOfRange = (liveSample.sampleValue.qualityFlags & outOfRangeFlag)
                                              > 0;
                      REQUIRE(outOfRange == edgeValue);
                  });

    // check every topic: the next sequence for every round, spaced by the jittered period of the rate
    const int64_t shortestSpacing = getShortestPeriod(TestRate) - 2 * step.count();
    const int64_t longestSpacing = getLongestPeriod(TestRate) + 2 * step.count();
    std::for_each(
        deviceTopics.cbegin(),
        deviceTopics.cend(),
        [this, shortestSpacing, longestSpacing](
            const std::pair<const std::string, FleetDefinitions::SensorKindType> &deviceTopic) {
            const std::vector<LiveSample> topicSamples = getTopicSamples(deviceTopic.first);
            REQUIRE(topicSamples.front().sequence >= static_cast<uint64_t>(1));
            for (size_t sampleIndex = 1; sampleIndex < topicSamples.size(); ++sampleIndex) {
                REQUIRE(topicSamples.at(sampleIndex).sequence
                        == topicSamples.at(sampleIndex - 1).sequence + 1);
            }
            const std::vector<int64_t> spacings = getSpacings(topicSamples);
            REQUIRE(*std::min_element(spacings.cbegin(), spacings.cend()) >= shortestSpacing);
            REQUIRE(*std::max_element(spacings.cbegin(), spacings.cend()) <= longestSpacing);
        });

    // check every device: the sensors of one round share its sequence and its stamp
    for (size_t deviceIndex = 0; deviceIndex < deviceNames.size(); ++deviceIndex) {
        // stamps of the rounds of the first sensor
        const std::vector<LiveSample> firstSamples = getTopicSamples(
            FleetDefinitions::getTopic(deviceNames.at(deviceIndex),
                                       FleetDefinitions::getSensorKindTypeOfIndex(0)));
        std::map<uint64_t, std::chrono::milliseconds> roundTimes;
        std::for_each(firstSamples.cbegin(),
                      firstSamples.cend(),
                      [&roundTimes](const LiveSample &liveSample) {
                          roundTimes.emplace(liveSample.sequence, liveSample.sampleValue.sampleTime);
                      });

        // the other sensors of the device
        size_t sharedCount = 0;
        for (size_t sensorIndex = 1; sensorIndex < deviceFleetConfiguration.sensorCount;
             ++sensorIndex) {
            const std::vector<LiveSample> sensorSamples = getTopicSamples(
                FleetDefinitions::getTopic(deviceNames.at(deviceIndex),
                                           FleetDefinitions::getSensorKindTypeOfIndex(sensorIndex)));
            std::for_each(sensorSamples.cbegin(),
                          sensorSamples.cend(),
                          [&roundTimes, &sharedCount](const LiveSample &liveSample) {
                              const std::map<uint64_t, std::chrono::milliseconds>::const_iterator
                                  iterator
                                  = roundTimes.find(liveSample.sequence);
                              if (iterator != roundTimes.cend()) {
                                  ++sharedCount;
                                  REQUIRE(iterator->second == liveSample.sampleValue.sampleTime);
                              }
                          });
        }
        REQUIRE(sharedCount >= roundCount);
    }
}

TEST_CASE_METHOD(TestDeviceFleet,
                 "A burst raises the rate of a device, a dropout silences it, both end on time",
                 "[DeviceFleet][testBurstsAndDropouts]")
{
    // fleet with every path but the durable one
    static constexpr std::chrono::milliseconds step = 25ms;
    deviceFleetConfiguration.durableEndpoints.clear();

    SECTION("a burst raises the rate tenfold for its duration")
    {
        // one sensor of one device that starts a burst in a quarter of its rounds
        static constexpr int64_t fastLimit = 125;
        setLiveOnly();
        deviceFleetConfiguration.siteCount = 1;
        deviceFleetConfiguration.deviceCount = 1;
        deviceFleetConfiguration.sensorCount = 1;
        deviceFleetConfiguration.burstChancePerMille = 1000;
        REQUIRE(bindLiveSocket(liveEndpoint));
        std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
        const std::string topic
            = FleetDefinitions::getTopic(deviceFleet->getDeviceNames().at(0),
                                         FleetDefinitions::getSensorKindTypeOfIndex(0));

        // spans of the runs of fast spacings between two slow ones
        const std::function<std::vector<int64_t>()> getBurstSpans = [this, &topic]() {
            const std::vector<int64_t> spacings = getSpacings(getTopicSamples(topic));
            std::vector<int64_t> burstSpans;
            int64_t runSpan = 0;
            bool afterSlow = false;
            for (size_t spacingIndex = 0; spacingIndex < spacings.size(); ++spacingIndex) {
                // a fast spacing grows the run, a slow one ends it
                if (spacings.at(spacingIndex) < fastLimit) {
                    runSpan += spacings.at(spacingIndex);
                    continue;
                }
                if (afterSlow && runSpan > 0) {
                    burstSpans.push_back(runSpan);
                }
                runSpan = 0;
                afterSlow = true;
            }
            return burstSpans;
        };

        // run until a whole burst passed
        REQUIRE(deviceFleet->start());
        REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [&getBurstSpans]() {
            return !getBurstSpans().empty();
        }));
        deviceFleet->stop();

        // check that every spacing has the period of the rate or of the burst rate
        static constexpr uint32_t burstRate = TestRate * FleetSettings::BURST_RATE_FACTOR;
        const std::vector<int64_t> spacings = getSpacings(getTopicSamples(topic));
        std::for_each(spacings.cbegin(), spacings.cend(), [](const int64_t spacing) {
            const uint32_t sampleRate = spacing < fastLimit ? burstRate : TestRate;
            REQUIRE(spacing >= getShortestPeriod(sampleRate) - 2 * step.count());
            REQUIRE(spacing <= getLongestPeriod(sampleRate) + 2 * step.count());
        });

        // check that a run of bursts lasts whole burst durations, each ending with its last fast round
        const std::vector<int64_t> burstSpans = getBurstSpans();
        std::for_each(burstSpans.cbegin(), burstSpans.cend(), [](const int64_t burstSpan) {
            const int64_t burstDuration = FleetSettings::BURST_DURATION_MSEC.count();
            const int64_t burstCount = (burstSpan + burstDuration / 2) / burstDuration;
            REQUIRE(burstCount >= 1);
            REQUIRE(burstSpan >= burstCount * burstDuration - 2 * step.count());
            REQUIRE(burstSpan <= burstCount * (burstDuration + getLongestPeriod(burstRate))
                                     + 2 * step.count());
        });
    }

    SECTION("a dropout silences a device until its end and refuses its commands")
    {
        // the fleet runs for a second
        static constexpr std::chrono::milliseconds dropoutDuration = 2000ms;
        REQUIRE(bindLiveSocket(liveEndpoint));
        REQUIRE(bindPresenceSocket());
        std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
        const std::vector<std::string> deviceNames = deviceFleet->getDeviceNames();
        const std::string deviceName = deviceNames.at(0);
        REQUIRE(deviceFleet->start());
        advanceFor(step, 1000ms);

        // a device drops out
        deviceFleet->requestDropout(deviceName, dropoutDuration);
        REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [&deviceFleet]() {
            return deviceFleet->getDropoutCount() == 1;
        }));
        const std::chrono::milliseconds startTime = mockClock.getTime();
        const std::chrono::milliseconds startWallTime = mockClock.getWallTime();

        // a command to the device is refused as BUSY during the dropout
        DeviceFleet::DeviceCommandClient deviceCommandClient(*context,
                                                             hostClock,
                                                             commandEndpoint,
                                                             TestSeed);
        REQUIRE(deviceCommandClient.open() == Definitions::SocketStatusType::CONNECTED);
        bool accepted = true;
        uint32_t answeredValue = 0;
        REQUIRE(sendCommand(deviceCommandClient,
                            deviceName,
                            FleetDefinitions::DeviceCommandType::GET_RATE,
                            0,
                            accepted,
                            answeredValue)
                == Definitions::RequestStatusType::REJECTED);
        REQUIRE(deviceCommandClient.getRefusedMessageStatusType()
                == Definitions::MessageStatusType::BUSY);

        // the dropout ends on time
        REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [&deviceFleet]() {
            return deviceFleet->getDropoutCount() == 0;
        }));
        const std::chrono::milliseconds endTime = mockClock.getTime();
        const std::chrono::milliseconds endWallTime = mockClock.getWallTime();
        REQUIRE(endTime - startTime <= dropoutDuration + MaximumLag);
        advanceFor(step, 1000ms);
        deviceFleet->stop();

        // check that the samples of the device pause once for the dropout, the other devices go on
        const int64_t longestSpacing = getLongestPeriod(TestRate) + 2 * step.count();
        for (size_t deviceIndex = 0; deviceIndex < deviceNames.size(); ++deviceIndex) {
            const std::vector<int64_t> spacings = getSpacings(getTopicSamples(
                FleetDefinitions::getTopic(deviceNames.at(deviceIndex),
                                           FleetDefinitions::getSensorKindTypeOfIndex(0))));
            const int64_t pauseCount = std::count_if(spacings.cbegin(),
                                                     spacings.cend(),
                                                     [longestSpacing](const int64_t spacing) {
                                                         return spacing > longestSpacing;
                                                     });
            if (deviceIndex > 0) {
                REQUIRE(pauseCount == 0);
                continue;
            }
            const int64_t longestPause = *std::max_element(spacings.cbegin(), spacings.cend());
            REQUIRE(pauseCount == 1);
            REQUIRE(longestPause >= dropoutDuration.count());
            REQUIRE(longestPause <= dropoutDuration.count() + longestSpacing + MaximumLag.count());
        }

        // check that the device renewed no presence during the dropout and said ONLINE once at its end
        const std::vector<ReceivedPresence> devicePresences = getDevicePresences(deviceName);
        const int64_t onlineCount
            = std::count_if(devicePresences.cbegin(),
                            devicePresences.cend(),
                            [startWallTime, endWallTime](const ReceivedPresence &receivedPresence) {
                                return receivedPresence.presenceStateType
                                           == FleetDefinitions::PresenceStateType::ONLINE
                                       && receivedPresence.sentTime > startWallTime
                                       && receivedPresence.sentTime <= endWallTime + MaximumLag;
                            });
        REQUIRE(onlineCount == 1);
    }

    SECTION("random dropouts silence the devices for their duration")
    {
        // every device drops out in a quarter of its rounds for longer than the test runs
        setLiveOnly();
        deviceFleetConfiguration.dropoutChancePerMille = 1000;
        REQUIRE(bindLiveSocket(liveEndpoint));
        std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
        REQUIRE(deviceFleet->start());
        REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [this, &deviceFleet]() {
            return deviceFleet->getDropoutCount() == deviceFleetConfiguration.deviceCount;
        }));

        // check that no device sends during the dropouts
        receiveMessages(ReceiveWindow);
        const size_t sampleCount = liveSamples.size();
        advanceFor(step, 1000ms);
        REQUIRE(liveSamples.size() == sampleCount);
        REQUIRE(deviceFleet->getDropoutCount() == deviceFleetConfiguration.deviceCount);
        deviceFleet->stop();
    }
}

TEST_CASE_METHOD(TestDeviceFleet,
                 "Durable batches carry their period in the layout with a growing sequence",
                 "[DeviceFleet][testDurableBatches]")
{
    // fleet with the live and durable paths
    static constexpr std::chrono::milliseconds step = 25ms;
    static constexpr size_t batchCount = 3;
    deviceFleetConfiguration.presenceEndpoint.clear();
    deviceFleetConfiguration.commandEndpoint.clear();
    REQUIRE(bindLiveSocket(liveEndpoint));
    REQUIRE(bindDurableSocket(durableEndpoint));
    FleetDefinitions::FleetMessageType fleetMessageType = FleetDefinitions::FleetMessageType::UNKNOWN;
    bool columnLayout = false;

    SECTION("row batches close at the end of their batch period")
    {
        // a few rounds per batch period
        deviceFleetConfiguration.batchLayoutType = FleetDefinitions::BatchLayoutType::ROW;
        fleetMessageType = FleetDefinitions::FleetMessageType::ROW_BATCH;
    }

    SECTION("column batches close at their maximum sample count")
    {
        // more rounds than a batch holds in a batch period
        deviceFleetConfiguration.batchLayoutType = FleetDefinitions::BatchLayoutType::COLUMN;
        deviceFleetConfiguration.sampleRate = 200;
        fleetMessageType = FleetDefinitions::FleetMessageType::COLUMN_BATCH;
        columnLayout = true;
    }

    // run until every device sent its batches
    std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
    const std::vector<std::string> deviceNames = deviceFleet->getDeviceNames();
    REQUIRE(deviceFleet->start());
    REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [this, &deviceNames]() {
        return getEveryDeviceHas(deviceNames, batchCount);
    }));
    deviceFleet->stop();
    receiveMessages(ReceiveWindow);
    REQUIRE(deviceFleet->getBatchCount() >= receivedBatches.size());
    REQUIRE(deviceFleet->getGivenUpBatchCount() == static_cast<uint64_t>(0));

    // live samples by topic and stamp, two rounds read across a step of the mock clock may share a stamp
    std::multimap<std::pair<std::string, int64_t>, FleetMessages::SampleValue> liveValues;
    std::for_each(liveSamples.cbegin(),
                  liveSamples.cend(),
                  [&liveValues](const LiveSample &liveSample) {
                      liveValues.emplace(std::make_pair(liveSample.topic,
                                                        liveSample.sampleValue.sampleTime.count()),
                                         liveSample.sampleValue);
                  });

    // check the batches of every device
    const size_t sensorCount = deviceFleetConfiguration.sensorCount;
    const size_t fullSampleCount = FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT / sensorCount
                                   * sensorCount;
    const int64_t batchPeriod = FleetSettings::BATCH_PERIOD_MSEC.count();
    const uint32_t sampleRate = deviceFleetConfiguration.sampleRate;
    size_t fullCount = 0;
    for (size_t deviceIndex = 0; deviceIndex < deviceNames.size(); ++deviceIndex) {
        const std::vector<ReceivedBatch> deviceBatches = getDeviceBatches(
            deviceNames.at(deviceIndex));
        size_t matchedCount = 0;
        size_t sampleCount = 0;
        for (size_t batchIndex = 0; batchIndex < deviceBatches.size(); ++batchIndex) {
            // a batch in the layout with the next sequence of the device from 1 as its request id
            const ReceivedBatch &receivedBatch = deviceBatches.at(batchIndex);
            REQUIRE(receivedBatch.messageType
                    == FleetDefinitions::fromFleetMessageType(fleetMessageType));
            REQUIRE(receivedBatch.batchSequence == batchIndex + 1);
            REQUIRE(receivedBatch.requestId == receivedBatch.batchSequence);

            // whole rounds of one batch period up to the maximum sample count
            const std::vector<FleetMessages::SampleValue> &sampleValues = receivedBatch.sampleValues;
            REQUIRE(sampleValues.size() >= sensorCount);
            REQUIRE(sampleValues.size() % sensorCount == static_cast<size_t>(0));
            REQUIRE(sampleValues.size() <= FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT);
            if (sampleValues.size() == fullSampleCount) {
                ++fullCount;
            }
            REQUIRE((sampleValues.back().sampleTime - sampleValues.front().sampleTime).count()
                    < batchPeriod + 2 * step.count());

            // the next batch opens with the next round, after the period of this one
            if (batchIndex + 1 < deviceBatches.size()) {
                const std::vector<FleetMessages::SampleValue> &nextValues
                    = deviceBatches.at(batchIndex + 1).sampleValues;
                const int64_t roundSpacing
                    = (nextValues.front().sampleTime - sampleValues.back().sampleTime).count();
                REQUIRE(roundSpacing >= getShortestPeriod(sampleRate) - 2 * step.count());
                REQUIRE(roundSpacing <= getLongestPeriod(sampleRate) + 2 * step.count());
                if (!columnLayout) {
                    REQUIRE((nextValues.front().sampleTime - sampleValues.front().sampleTime).count()
                            >= batchPeriod - 2 * step.count());
                }

                // a column batch is full, unless a stamp went back between the steady and wall time reads
                if (columnLayout) {
                    REQUIRE((sampleValues.size() == fullSampleCount || roundSpacing < 0));
                }
            }

            // every sample is the one of the live path, a row holds a round and a column holds a sensor
            const size_t roundCount = sampleValues.size() / sensorCount;
            for (size_t sampleIndex = 0; sampleIndex < sampleValues.size(); ++sampleIndex) {
                const FleetMessages::SampleValue &sampleValue = sampleValues.at(sampleIndex);
                const size_t sensorIndex = columnLayout ? sampleIndex / roundCount
                                                        : sampleIndex % sensorCount;
                REQUIRE(sampleValue.sensorKindType
                        == FleetDefinitions::getSensorKindTypeOfIndex(sensorIndex));
                const std::pair<std::string, int64_t> key
                    = std::make_pair(FleetDefinitions::getTopic(deviceNames.at(deviceIndex),
                                                                sampleValue.sensorKindType),
                                     sampleValue.sampleTime.count());
                const std::multimap<std::pair<std::string, int64_t>,
                                    FleetMessages::SampleValue>::const_iterator first
                    = liveValues.lower_bound(key);
                const std::multimap<std::pair<std::string, int64_t>,
                                    FleetMessages::SampleValue>::const_iterator last
                    = liveValues.upper_bound(key);
                ++sampleCount;
                if (first != last) {
                    // one of the live samples of the stamp is the sample of the batch
                    ++matchedCount;
                    const bool sameSample = std::any_of(
                        first,
                        last,
                        [&sampleValue](const std::pair<const std::pair<std::string, int64_t>,
                                                       FleetMessages::SampleValue> &liveValue) {
                            return sampleValue.value
                                       == Catch::Approx(liveValue.second.value).epsilon(1e-9)
                                   && sampleValue.qualityFlags == liveValue.second.qualityFlags;
                        });
                    REQUIRE(sameSample);
                }
            }
        }
        REQUIRE(matchedCount * 2 >= sampleCount);
    }

    // check that the column batches closed at their maximum sample count
    if (columnLayout) {
        REQUIRE(fullCount >= deviceNames.size());
    }
}

TEST_CASE_METHOD(TestDeviceFleet,
                 "A refused durable batch is retried with backoff and ends with a retry report",
                 "[DeviceFleet][testDurableRetry]")
{
    // one device on a durable endpoint where no node listens, so the PUSH refuses at once
    static constexpr std::chrono::milliseconds step = 50ms;
    const std::string unusedEndpoint = getUnusedTcpEndpoint();
    setLiveOnly();
    deviceFleetConfiguration.liveEndpoints.clear();
    deviceFleetConfiguration.durableEndpoints = {unusedEndpoint};
    deviceFleetConfiguration.siteCount = 1;
    deviceFleetConfiguration.deviceCount = 1;
    const std::string reportStart = "site1.dev0001 batch ";
    const std::string reportEnd = "endpoints: " + unusedEndpoint;

    SECTION("a batch that no node takes is given up after its retries")
    {
        // the first batch runs out of retries
        std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
        REQUIRE(deviceFleet->start());
        REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [&deviceFleet]() {
            return deviceFleet->getGivenUpBatchCount() >= 1;
        }));

        // check the report of the batch
        const std::string retryReportText = deviceFleet->getLastRetryReportText();
        REQUIRE(retryReportText.compare(0, reportStart.size(), reportStart) == 0);
        REQUIRE_FALSE(retryReportText.find(": request ") == std::string::npos);
        REQUIRE_FALSE(retryReportText.find(" EXHAUSTED after "
                                           + std::to_string(Settings::MAXIMUM_RETRY_COUNT + 1)
                                           + " attempts in ")
                      == std::string::npos);
        REQUIRE(retryReportText.size() > reportEnd.size());
        REQUIRE(retryReportText.compare(retryReportText.size() - reportEnd.size(),
                                        reportEnd.size(),
                                        reportEnd)
                == 0);
        REQUIRE(deviceFleet->getBatchCount() == static_cast<uint64_t>(0));

        // a node that comes up takes the waiting batches in their order
        REQUIRE(bindDurableSocket(unusedEndpoint));
        REQUIRE(advanceUntil(step, 3 * Settings::TEST_WAIT_TIMEOUT_MSEC, [this]() noexcept {
            return receivedBatches.size() >= 2;
        }));
        deviceFleet->stop();
        receiveMessages(ReceiveWindow);

        // check that the sequences grow and that only given up batches are missing
        for (size_t batchIndex = 0; batchIndex < receivedBatches.size(); ++batchIndex) {
            const ReceivedBatch &receivedBatch = receivedBatches.at(batchIndex);
            REQUIRE(receivedBatch.requestId == receivedBatch.batchSequence);
            if (batchIndex > 0) {
                REQUIRE(receivedBatch.batchSequence
                        > receivedBatches.at(batchIndex - 1).batchSequence);
            }
        }
        const uint64_t missingCount = receivedBatches.back().batchSequence - receivedBatches.size();
        REQUIRE(missingCount <= deviceFleet->getGivenUpBatchCount());
        REQUIRE(deviceFleet->getBatchCount() >= receivedBatches.size());
    }

    SECTION("a fleet that fell behind sends the waiting batches before it gives up a further one")
    {
        // the node takes the first batch
        deviceFleetConfiguration.durableEndpoints = {durableEndpoint};
        deviceFleetConfiguration.sampleRate = 100;
        REQUIRE(bindDurableSocket(durableEndpoint));
        std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
        REQUIRE(deviceFleet->start());
        REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [this]() noexcept {
            return !receivedBatches.empty();
        }));

        // one late round closes more batches than a device keeps waiting, a fleet 10 s late skips its missed rounds
        static constexpr size_t lateBatchCount = FleetSettings::MAXIMUM_PENDING_BATCH_COUNT + 1;
        const size_t earlierBatchCount = receivedBatches.size();
        mockClock.advanceTime(lateBatchCount * FleetSettings::BATCH_PERIOD_MSEC
                              + FleetSettings::BATCH_PERIOD_MSEC / 2);
        REQUIRE(advanceUntil(step,
                             Settings::TEST_WAIT_TIMEOUT_MSEC,
                             [this, earlierBatchCount]() noexcept {
                                 return receivedBatches.size()
                                        >= earlierBatchCount + lateBatchCount;
                             }));
        deviceFleet->stop();

        // check that every batch arrived
        REQUIRE(deviceFleet->getGivenUpBatchCount() == static_cast<uint64_t>(0));
        REQUIRE(receivedBatches.back().batchSequence == receivedBatches.size());
    }

    SECTION("a device keeps its maximum of waiting batches and gives up a further one at once")
    {
        // the batches of every sensor at the maximum rate fill the waiting batches fast
        deviceFleetConfiguration.sensorCount = FleetSettings::MAXIMUM_SENSOR_COUNT;
        deviceFleetConfiguration.sampleRate = FleetSettings::MAXIMUM_SAMPLE_RATE;
        std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
        REQUIRE(deviceFleet->start());
        const std::string cancelledText = " CANCELLED after 0 attempts in 0 ms, ";
        REQUIRE(
            advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [&deviceFleet, &cancelledText]() {
                return deviceFleet->getLastRetryReportText().find(cancelledText)
                       != std::string::npos;
            }));
        deviceFleet->stop();

        // check the report of a batch that found no room
        const std::string retryReportText = deviceFleet->getLastRetryReportText();
        REQUIRE(retryReportText.compare(0, reportStart.size(), reportStart) == 0);
        REQUIRE(deviceFleet->getGivenUpBatchCount() >= static_cast<uint64_t>(1));
        REQUIRE(deviceFleet->getBatchCount() == static_cast<uint64_t>(0));
    }
}

TEST_CASE_METHOD(TestDeviceFleet,
                 "Devices are spread over the proxy nodes by the shard of their prefix",
                 "[DeviceFleet][testShards]")
{
    // fleet of three proxy nodes with the live and durable paths
    static constexpr size_t nodeCount = 3;
    deviceFleetConfiguration.presenceEndpoint.clear();
    deviceFleetConfiguration.commandEndpoint.clear();
    deviceFleetConfiguration.liveEndpoints.clear();
    deviceFleetConfiguration.durableEndpoints.clear();
    for (size_t nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex) {
        deviceFleetConfiguration.liveEndpoints.push_back(
            TestSupport::getUniqueInprocEndpoint("devicefleet-live-node"));
        deviceFleetConfiguration.durableEndpoints.push_back(
            TestSupport::getUniqueInprocEndpoint("devicefleet-durable-node"));
    }

    SECTION("every device uses the live and durable sockets of its shard")
    {
        // thirty devices of one sensor on three sites
        static constexpr std::chrono::milliseconds step = 50ms;
        deviceFleetConfiguration.siteCount = 3;
        deviceFleetConfiguration.deviceCount = 30;
        deviceFleetConfiguration.sensorCount = 1;
        for (size_t nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex) {
            REQUIRE(bindLiveSocket(deviceFleetConfiguration.liveEndpoints.at(nodeIndex)));
            REQUIRE(bindDurableSocket(deviceFleetConfiguration.durableEndpoints.at(nodeIndex)));
        }
        std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
        const std::vector<std::string> deviceNames = deviceFleet->getDeviceNames();

        // node of every device and of its topic by the shard ring of the seed
        ShardMap::ShardMap shardMap(TestSeed, FleetSettings::SHARD_VIRTUAL_NODE_COUNT);
        std::map<std::string, size_t> shardIndexes;
        for (size_t nodeIndex = 0; nodeIndex < nodeCount; ++nodeIndex) {
            const std::string shardName = "node" + std::to_string(nodeIndex + 1);
            REQUIRE(shardMap.addShard(shardName));
            shardIndexes.emplace(shardName, nodeIndex);
        }
        std::map<std::string, size_t> deviceNodes;
        std::map<std::string, size_t> topicNodes;
        std::set<size_t> usedNodes;
        for (size_t deviceIndex = 0; deviceIndex < deviceNames.size(); ++deviceIndex) {
            std::string shardName;
            REQUIRE(shardMap.getShard(FleetDefinitions::getDevicePrefix(deviceNames.at(deviceIndex)),
                                      shardName));
            const size_t nodeIndex = shardIndexes.at(shardName);
            deviceNodes.emplace(deviceNames.at(deviceIndex), nodeIndex);
            topicNodes.emplace(FleetDefinitions::getTopic(deviceNames.at(deviceIndex),
                                                          FleetDefinitions::getSensorKindTypeOfIndex(
                                                              0)),
                               nodeIndex);
            usedNodes.insert(nodeIndex);
        }
        REQUIRE(usedNodes.size() > static_cast<size_t>(1));

        // run until every device sent a sample and a batch
        REQUIRE(deviceFleet->start());
        REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [this, &deviceNames]() {
            return getEveryTopicHas(deviceNames, 1) && getEveryDeviceHas(deviceNames, 1);
        }));
        deviceFleet->stop();

        // check that every sample and every batch came from the node of its device
        std::for_each(liveSamples.cbegin(),
                      liveSamples.cend(),
                      [&topicNodes](const LiveSample &liveSample) {
                          REQUIRE(topicNodes.at(liveSample.topic) == liveSample.nodeIndex);
                      });
        std::for_each(receivedBatches.cbegin(),
                      receivedBatches.cend(),
                      [&deviceNodes](const ReceivedBatch &receivedBatch) {
                          REQUIRE(deviceNodes.at(receivedBatch.deviceName)
                                  == receivedBatch.nodeIndex);
                      });
    }

    SECTION("a bind of the live path and lists of other lengths are refused")
    {
        // a live bind endpoint with several proxy nodes
        deviceFleetConfiguration.liveBindEndpoint = TestSupport::getUniqueInprocEndpoint(
            "devicefleet-bind");
        REQUIRE_FALSE(DeviceFleet::getConfigurationErrorText(deviceFleetConfiguration).empty());
        std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
        REQUIRE_FALSE(deviceFleet->start());
        REQUIRE(deviceFleet->getLiveEndpoint().empty());

        // durable endpoints of fewer nodes than the live ones
        deviceFleetConfiguration.liveBindEndpoint.clear();
        REQUIRE(DeviceFleet::getConfigurationErrorText(deviceFleetConfiguration).empty());
        deviceFleetConfiguration.durableEndpoints.pop_back();
        REQUIRE_FALSE(DeviceFleet::getConfigurationErrorText(deviceFleetConfiguration).empty());
    }
}

TEST_CASE_METHOD(TestDeviceFleet,
                 "Presence updates renew every device in time and say OFFLINE on stop",
                 "[DeviceFleet][testPresence]")
{
    // fleet with the presence path only, running for a few renewals
    static constexpr std::chrono::milliseconds step = 50ms;
    static constexpr size_t renewalCount = 3;
    setLiveOnly();
    deviceFleetConfiguration.liveEndpoints.clear();
    deviceFleetConfiguration.presenceEndpoint = presenceEndpoint;
    REQUIRE(bindPresenceSocket());
    std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
    const std::vector<std::string> deviceNames = deviceFleet->getDeviceNames();
    REQUIRE(deviceFleet->start());
    advanceFor(step,
               static_cast<int64_t>(renewalCount + 1) * FleetSettings::PRESENCE_RENEW_PERIOD_MSEC);
    deviceFleet->stop();
    receiveMessages(ReceiveWindow);

    // check the renewals of every device and its goodbye
    static constexpr int64_t percentCount = 100;
    const int64_t renewPeriod = FleetSettings::PRESENCE_RENEW_PERIOD_MSEC.count();
    const int64_t shortestRenewal = renewPeriod * (percentCount - FleetSettings::JITTER_PERCENT / 2)
                                        / percentCount
                                    - 2 * step.count();
    const int64_t longestRenewal = renewPeriod * (percentCount + FleetSettings::JITTER_PERCENT / 2)
                                       / percentCount
                                   + MaximumLag.count();
    for (size_t deviceIndex = 0; deviceIndex < deviceNames.size(); ++deviceIndex) {
        // updates in their order with the presence sequence of the device from 1
        const std::vector<ReceivedPresence> devicePresences = getDevicePresences(
            deviceNames.at(deviceIndex));
        REQUIRE(devicePresences.size() >= renewalCount + 1);
        REQUIRE(devicePresences.front().sentTime - StartWallTime
                <= FleetSettings::PRESENCE_RENEW_PERIOD_MSEC + MaximumLag);
        for (size_t presenceIndex = 0; presenceIndex < devicePresences.size(); ++presenceIndex) {
            // fields of the device
            const ReceivedPresence &receivedPresence = devicePresences.at(presenceIndex);
            REQUIRE(receivedPresence.requestId == presenceIndex + 1);
            REQUIRE(receivedPresence.firmwareVersion == deviceFleetConfiguration.firmwareVersion);
            REQUIRE(receivedPresence.sampleRate == TestRate);
            REQUIRE(receivedPresence.timeToLive == FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC);

            // the last update says goodbye, the ones before renew within the jittered period
            if (presenceIndex + 1 == devicePresences.size()) {
                REQUIRE(receivedPresence.presenceStateType
                        == FleetDefinitions::PresenceStateType::OFFLINE);
                continue;
            }
            REQUIRE(receivedPresence.presenceStateType
                    == FleetDefinitions::PresenceStateType::ONLINE);
            if (presenceIndex > 0) {
                const int64_t renewal = (receivedPresence.sentTime
                                         - devicePresences.at(presenceIndex - 1).sentTime)
                                            .count();
                REQUIRE(renewal >= shortestRenewal);
                REQUIRE(renewal <= longestRenewal);
            }
        }
    }
}

TEST_CASE_METHOD(TestDeviceFleet,
                 "A rate command changes the rate of one device and is acknowledged",
                 "[DeviceFleet][testRateCommand]")
{
    // fleet with the live, presence and command paths
    static constexpr std::chrono::milliseconds step = 25ms;
    static constexpr uint32_t newRate = 20;
    deviceFleetConfiguration.durableEndpoints.clear();
    REQUIRE(bindLiveSocket(liveEndpoint));
    REQUIRE(bindPresenceSocket());
    std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
    const std::vector<std::string> deviceNames = deviceFleet->getDeviceNames();
    const std::string deviceName = deviceNames.at(1);
    REQUIRE(deviceFleet->start());
    REQUIRE(deviceFleet->getCommandEndpoint() == commandEndpoint);
    advanceFor(step, 1000ms);

    // a command client of the fleet
    DeviceFleet::DeviceCommandClient deviceCommandClient(*context,
                                                         hostClock,
                                                         commandEndpoint,
                                                         TestSeed);
    REQUIRE(deviceCommandClient.open() == Definitions::SocketStatusType::CONNECTED);
    bool accepted = false;
    uint32_t answeredValue = 0;

    // check the rates inside the range, from the highest to the new one
    const std::vector<uint32_t> acceptedRates = {FleetSettings::MAXIMUM_SAMPLE_RATE, 1, newRate};
    for (size_t rateIndex = 0; rateIndex < acceptedRates.size(); ++rateIndex) {
        REQUIRE(sendCommand(deviceCommandClient,
                            deviceName,
                            FleetDefinitions::DeviceCommandType::SET_RATE,
                            acceptedRates.at(rateIndex),
                            accepted,
                            answeredValue)
                == Definitions::RequestStatusType::ANSWERED);
        REQUIRE(accepted);
        REQUIRE(answeredValue == acceptedRates.at(rateIndex));
        REQUIRE(deviceFleet->getSampleRate(deviceName) == acceptedRates.at(rateIndex));
    }

    // check that a rate outside the range is not accepted and the device keeps its rate
    const std::vector<uint32_t> refusedRates = {0, FleetSettings::MAXIMUM_SAMPLE_RATE + 1};
    for (size_t rateIndex = 0; rateIndex < refusedRates.size(); ++rateIndex) {
        REQUIRE(sendCommand(deviceCommandClient,
                            deviceName,
                            FleetDefinitions::DeviceCommandType::SET_RATE,
                            refusedRates.at(rateIndex),
                            accepted,
                            answeredValue)
                == Definitions::RequestStatusType::ANSWERED);
        REQUIRE_FALSE(accepted);
        REQUIRE(answeredValue == newRate);
    }

    // check the question for the rate
    REQUIRE(sendCommand(deviceCommandClient,
                        deviceName,
                        FleetDefinitions::DeviceCommandType::GET_RATE,
                        0,
                        accepted,
                        answeredValue)
            == Definitions::RequestStatusType::ANSWERED);
    REQUIRE(accepted);
    REQUIRE(answeredValue == newRate);
    REQUIRE(deviceFleet->getCommandCount() == acceptedRates.size() + refusedRates.size() + 1);
    REQUIRE(deviceFleet->getSampleRate(deviceNames.at(0)) == TestRate);

    // the devices run with their rates
    receiveMessages(ReceiveWindow);
    const std::string changedTopic
        = FleetDefinitions::getTopic(deviceName, FleetDefinitions::getSensorKindTypeOfIndex(0));
    const std::string otherTopic
        = FleetDefinitions::getTopic(deviceNames.at(0),
                                     FleetDefinitions::getSensorKindTypeOfIndex(0));
    const size_t changedStart = getTopicSamples(changedTopic).size();
    const size_t otherStart = getTopicSamples(otherTopic).size();
    advanceFor(step, 2000ms);
    deviceFleet->stop();
    receiveMessages(ReceiveWindow);

    // check the spacings of the samples after the command
    const std::vector<LiveSample> changedSamples = getTopicSamples(changedTopic);
    const std::vector<LiveSample> otherSamples = getTopicSamples(otherTopic);
    REQUIRE(changedSamples.size() >= changedStart + newRate);
    REQUIRE(otherSamples.size() >= otherStart + 2);
    const std::vector<int64_t> changedSpacings = getSpacings(
        std::vector<LiveSample>(changedSamples.cbegin() + static_cast<std::ptrdiff_t>(changedStart),
                                changedSamples.cend()));
    const std::vector<int64_t> otherSpacings = getSpacings(
        std::vector<LiveSample>(otherSamples.cbegin() + static_cast<std::ptrdiff_t>(otherStart),
                                otherSamples.cend()));
    REQUIRE(*std::min_element(changedSpacings.cbegin(), changedSpacings.cend())
            >= getShortestPeriod(newRate) - 2 * step.count());
    REQUIRE(*std::max_element(changedSpacings.cbegin(), changedSpacings.cend())
            <= getLongestPeriod(newRate) + 2 * step.count());
    REQUIRE(*std::min_element(otherSpacings.cbegin(), otherSpacings.cend())
            >= getShortestPeriod(TestRate) - 2 * step.count());

    // check that the registry heard the new rate
    const std::vector<ReceivedPresence> devicePresences = getDevicePresences(deviceName);
    REQUIRE(std::any_of(devicePresences.cbegin(),
                        devicePresences.cend(),
                        [](const ReceivedPresence &receivedPresence) {
                            return receivedPresence.presenceStateType
                                       == FleetDefinitions::PresenceStateType::ONLINE
                                   && receivedPresence.sampleRate == newRate;
                        }));
}

TEST_CASE_METHOD(TestDeviceFleet,
                 "A command for an unknown device is answered as not accepted",
                 "[DeviceFleet][testUnknownDeviceCommand]")
{
    // fleet with the command path only
    setLiveOnly();
    deviceFleetConfiguration.liveEndpoints.clear();
    deviceFleetConfiguration.commandEndpoint = commandEndpoint;
    std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
    REQUIRE(deviceFleet->start());
    DeviceFleet::DeviceCommandClient deviceCommandClient(*context,
                                                         hostClock,
                                                         commandEndpoint,
                                                         TestSeed);
    REQUIRE(deviceCommandClient.open() == Definitions::SocketStatusType::CONNECTED);
    bool accepted = true;
    uint32_t answeredValue = 1;

    // check that both commands for a device of another site, another number or no number are not accepted
    const std::vector<std::string> unknownNames = {"site9.dev0001", "site1.dev0003", "site1"};
    for (size_t nameIndex = 0; nameIndex < unknownNames.size(); ++nameIndex) {
        REQUIRE(sendCommand(deviceCommandClient,
                            unknownNames.at(nameIndex),
                            FleetDefinitions::DeviceCommandType::SET_RATE,
                            TestRate,
                            accepted,
                            answeredValue)
                == Definitions::RequestStatusType::ANSWERED);
        REQUIRE_FALSE(accepted);
        REQUIRE(answeredValue == static_cast<uint32_t>(0));
        REQUIRE(sendCommand(deviceCommandClient,
                            unknownNames.at(nameIndex),
                            FleetDefinitions::DeviceCommandType::GET_RATE,
                            0,
                            accepted,
                            answeredValue)
                == Definitions::RequestStatusType::ANSWERED);
        REQUIRE_FALSE(accepted);
        REQUIRE(answeredValue == static_cast<uint32_t>(0));
        REQUIRE(deviceFleet->getSampleRate(unknownNames.at(nameIndex)) == static_cast<uint32_t>(0));
    }
    REQUIRE(deviceFleet->getCommandCount() == 2 * unknownNames.size());

    // check that a command that the client can not build is refused before it is sent
    const std::string deviceName = deviceFleet->getDeviceNames().at(0);
    REQUIRE(sendCommand(deviceCommandClient,
                        deviceName,
                        FleetDefinitions::DeviceCommandType::UNKNOWN,
                        TestRate,
                        accepted,
                        answeredValue)
            == Definitions::RequestStatusType::REJECTED);
    REQUIRE(deviceCommandClient.getRefusedMessageStatusType()
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(deviceFleet->getCommandCount() == 2 * unknownNames.size());
    REQUIRE(deviceFleet->getSampleRate(deviceName) == TestRate);
    deviceFleet->stop();
}

TEST_CASE_METHOD(TestDeviceFleet,
                 "A manifest starts downloads and activated devices report the new version",
                 "[DeviceFleet][testRollout]")
{
    // fleet with the presence and rollout paths
    static constexpr std::chrono::milliseconds step = 20ms;
    static constexpr size_t busyAnswerCount = 2;
    static constexpr uint64_t firstRolloutId = 3;
    static constexpr uint64_t secondRolloutId = 4;
    const std::string newVersion = "1.1.0";
    setLiveOnly();
    deviceFleetConfiguration.liveEndpoints.clear();
    deviceFleetConfiguration.presenceEndpoint = presenceEndpoint;
    deviceFleetConfiguration.sensorCount = 1;
    REQUIRE(bindPresenceSocket());
    REQUIRE(bindRollout());
    std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
    const std::vector<std::string> deviceNames = deviceFleet->getDeviceNames();
    const std::vector<std::string> firstSiteNames(deviceNames.cbegin(), deviceNames.cbegin() + 2);
    const std::vector<std::string> secondSiteNames(deviceNames.cbegin() + 2, deviceNames.cend());

    // the devices of a site have activated a rollout and reported it
    const std::function<bool(const std::vector<std::string> &)> getActivated =
        [this, &deviceFleet](const std::vector<std::string> &siteNames) {
            return std::all_of(siteNames.cbegin(),
                               siteNames.cend(),
                               [this, &deviceFleet](const std::string &deviceName) {
                                   return deviceFleet->getRolloutStateType(deviceName)
                                              == FleetDefinitions::RolloutStateType::ACTIVATED
                                          && !rolloutServer
                                                  ->getRolloutStatuses(
                                                      deviceName,
                                                      FleetDefinitions::RolloutStateType::ACTIVATED)
                                                  .empty();
                               });
        };

    // the first site hears the manifest, the server is busy for the first chunk requests
    rolloutServer->setWave(firstRolloutId, "site1", newVersion, false);
    rolloutServer->refuseChunkRequests(busyAnswerCount);
    announcing = true;
    REQUIRE(deviceFleet->start());
    REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [&getActivated, &firstSiteNames]() {
        return getActivated(firstSiteNames);
    }));
    announcing = false;
    REQUIRE(rolloutServer->getBusyAnswerCount() == static_cast<size_t>(0));

    // the second site learns its manifest in the answer to an IDLE status
    rolloutServer->setWave(secondRolloutId, "site2", newVersion, true);
    REQUIRE(
        advanceUntil(50ms, Settings::TEST_WAIT_TIMEOUT_MSEC, [&getActivated, &secondSiteNames]() {
            return getActivated(secondSiteNames);
        }));
    deviceFleet->stop();
    receiveMessages(ReceiveWindow);

    // check every device: its new firmware, its chunk requests inside the credit window and its final status
    const uint32_t chunkCount = rolloutServer->getChunkCount();
    const std::vector<ReceivedChunkRequest> &chunkRequests = rolloutServer->getChunkRequests();
    for (size_t deviceIndex = 0; deviceIndex < deviceNames.size(); ++deviceIndex) {
        // firmware and final status
        const std::string &deviceName = deviceNames.at(deviceIndex);
        const uint64_t rolloutId = deviceIndex < firstSiteNames.size() ? firstRolloutId
                                                                       : secondRolloutId;
        REQUIRE(deviceFleet->getFirmwareVersion(deviceName) == newVersion);
        const std::vector<FleetMessages::RolloutStatus> activatedStatuses
            = rolloutServer->getRolloutStatuses(deviceName,
                                                FleetDefinitions::RolloutStateType::ACTIVATED);
        REQUIRE(activatedStatuses.size() == static_cast<size_t>(1));
        REQUIRE(activatedStatuses.front().getRolloutId() == rolloutId);
        REQUIRE(activatedStatuses.front().getVersion() == newVersion);
        REQUIRE(activatedStatuses.front().getConfirmedChunkCount() == chunkCount);
        REQUIRE(activatedStatuses.front().getResumeCount() == static_cast<uint32_t>(0));
        REQUIRE(activatedStatuses.front().getDetail().empty());

        // every chunk was asked for inside the credit window of the rollout
        for (uint32_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex) {
            REQUIRE(rolloutServer->getChunkRequestCount(deviceName, chunkIndex)
                    >= static_cast<size_t>(1));
        }
        std::for_each(chunkRequests.cbegin(),
                      chunkRequests.cend(),
                      [&deviceName, rolloutId, chunkCount](
                          const ReceivedChunkRequest &receivedChunkRequest) {
                          if (receivedChunkRequest.deviceName != deviceName) {
                              return;
                          }
                          REQUIRE(receivedChunkRequest.rolloutId == rolloutId);
                          REQUIRE(receivedChunkRequest.chunkIndex < chunkCount);
                          REQUIRE(receivedChunkRequest.chunkIndex
                                  < receivedChunkRequest.confirmedChunkCount
                                        + FleetSettings::CREDIT_WINDOW);
                      });

        // the registry heard the new firmware
        const std::vector<ReceivedPresence> devicePresences = getDevicePresences(deviceName);
        REQUIRE(std::any_of(devicePresences.cbegin(),
                            devicePresences.cend(),
                            [&newVersion](const ReceivedPresence &receivedPresence) {
                                return receivedPresence.presenceStateType
                                           == FleetDefinitions::PresenceStateType::ONLINE
                                       && receivedPresence.firmwareVersion == newVersion;
                            }));
    }
    REQUIRE(chunkRequests.size() >= deviceNames.size() * chunkCount + busyAnswerCount);
}

TEST_CASE_METHOD(TestDeviceFleet,
                 "A dropout during a download resumes from the first unconfirmed chunk",
                 "[DeviceFleet][testRolloutResume]")
{
    // one device with the rollout path, the server holds the chunks from the third one on
    static constexpr std::chrono::milliseconds step = 20ms;
    static constexpr uint32_t firstHeldChunkIndex = 2;
    static constexpr std::chrono::milliseconds dropoutDuration = 2000ms;
    static constexpr uint64_t rolloutId = 5;
    const std::string newVersion = "2.0.0";
    setLiveOnly();
    deviceFleetConfiguration.liveEndpoints.clear();
    deviceFleetConfiguration.siteCount = 1;
    deviceFleetConfiguration.deviceCount = 1;
    deviceFleetConfiguration.sensorCount = 1;
    REQUIRE(bindRollout());
    std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
    const std::string deviceName = deviceFleet->getDeviceNames().at(0);
    const uint32_t chunkCount = rolloutServer->getChunkCount();
    REQUIRE(FleetSettings::CREDIT_WINDOW >= chunkCount);
    rolloutServer->setWave(rolloutId, "site1", newVersion, false);
    rolloutServer->holdChunks(firstHeldChunkIndex);
    announcing = true;

    // the download stops with the first chunks confirmed and the others held
    REQUIRE(deviceFleet->start());
    REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [this, chunkCount]() noexcept {
        return rolloutServer->getHeldCount() == chunkCount - firstHeldChunkIndex;
    }));
    REQUIRE(deviceFleet->getRolloutStateType(deviceName)
            == FleetDefinitions::RolloutStateType::DOWNLOADING);

    // the device drops out, the late answers of the held chunks find no request
    deviceFleet->requestDropout(deviceName, dropoutDuration);
    REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [&deviceFleet]() {
        return deviceFleet->getDropoutCount() == 1;
    }));
    const std::chrono::milliseconds startTime = mockClock.getTime();
    rolloutServer->answerHeldRequests();
    REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [&deviceFleet]() {
        return deviceFleet->getDropoutCount() == 0;
    }));
    const std::chrono::milliseconds endTime = mockClock.getTime();

    // the download resumes and ends
    REQUIRE(
        advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [this, &deviceFleet, &deviceName]() {
            return deviceFleet->getRolloutStateType(deviceName)
                       == FleetDefinitions::RolloutStateType::ACTIVATED
                   && !rolloutServer
                           ->getRolloutStatuses(deviceName,
                                                FleetDefinitions::RolloutStateType::ACTIVATED)
                           .empty();
        }));
    deviceFleet->stop();

    // check that the confirmed chunks were asked for once and the held ones again after the dropout
    for (uint32_t chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex) {
        const size_t requestCount = rolloutServer->getChunkRequestCount(deviceName, chunkIndex);
        if (chunkIndex < firstHeldChunkIndex) {
            REQUIRE(requestCount == static_cast<size_t>(1));
        } else {
            REQUIRE(requestCount >= static_cast<size_t>(2));
        }
    }

    // check that nothing was asked for during the dropout and that the first request after it resumes
    const std::vector<ReceivedChunkRequest> &chunkRequests = rolloutServer->getChunkRequests();
    REQUIRE(std::none_of(chunkRequests.cbegin(),
                         chunkRequests.cend(),
                         [startTime, endTime](const ReceivedChunkRequest &receivedChunkRequest) {
                             return receivedChunkRequest.receivedTime > startTime
                                    && receivedChunkRequest.receivedTime < endTime;
                         }));
    const std::vector<ReceivedChunkRequest>::const_iterator resumeIterator
        = std::find_if(chunkRequests.cbegin(),
                       chunkRequests.cend(),
                       [endTime](const ReceivedChunkRequest &receivedChunkRequest) {
                           return receivedChunkRequest.receivedTime >= endTime;
                       });
    REQUIRE_FALSE(resumeIterator == chunkRequests.cend());
    REQUIRE(resumeIterator->chunkIndex == firstHeldChunkIndex);
    REQUIRE(resumeIterator->confirmedChunkCount == firstHeldChunkIndex);

    // check the final status with its resume
    const std::vector<FleetMessages::RolloutStatus> activatedStatuses
        = rolloutServer->getRolloutStatuses(deviceName,
                                            FleetDefinitions::RolloutStateType::ACTIVATED);
    REQUIRE(activatedStatuses.size() == static_cast<size_t>(1));
    REQUIRE(activatedStatuses.front().getRolloutId() == rolloutId);
    REQUIRE(activatedStatuses.front().getVersion() == newVersion);
    REQUIRE(activatedStatuses.front().getConfirmedChunkCount() == chunkCount);
    REQUIRE(activatedStatuses.front().getResumeCount() == static_cast<uint32_t>(1));
    REQUIRE(deviceFleet->getFirmwareVersion(deviceName) == newVersion);
}

TEST_CASE_METHOD(TestDeviceFleet,
                 "Secured mode opens one socket and key per device up to its maximum",
                 "[DeviceFleet][testSecuredMode]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // three devices of a site that no other test uses, with a key pair each and the key of the proxy
    static constexpr std::chrono::milliseconds step = 50ms;
    deviceFleetConfiguration.presenceEndpoint.clear();
    deviceFleetConfiguration.commandEndpoint.clear();
    deviceFleetConfiguration.firstSiteNumber = 900;
    deviceFleetConfiguration.siteCount = 1;
    deviceFleetConfiguration.deviceCount = 3;
    deviceFleetConfiguration.sensorCount = 1;
    deviceFleetConfiguration.keyDirectory = keyDirectory;
    CurveKeyPair::CurveKeyPair proxyKeyPair;
    REQUIRE(writeKeyPair(std::string(FleetSettings::PROXY_KEY_NAME), proxyKeyPair));
    std::unique_ptr<DeviceFleet::DeviceFleet> deviceFleet = createDeviceFleet();
    const std::vector<std::string> deviceNames = deviceFleet->getDeviceNames();
    for (size_t deviceIndex = 0; deviceIndex < deviceNames.size(); ++deviceIndex) {
        CurveKeyPair::CurveKeyPair deviceKeyPair;
        REQUIRE(
            writeKeyPair(FleetDefinitions::getKeyName(deviceNames.at(deviceIndex)), deviceKeyPair));
    }

    SECTION("every device sends over a CURVE connection with its own key")
    {
        // CURVE servers of the proxy node on loopback TCP
        SocketOptions::SocketOptions serverOptions;
        serverOptions.mechanismType = Definitions::MechanismType::CURVE;
        serverOptions.curveServer = true;
        serverOptions.curvePublicKey = proxyKeyPair.publicKey;
        serverOptions.curveSecretKey = proxyKeyPair.secretKey;
        REQUIRE(bindLiveSocket(TestSupport::getWildcardEndpoint(), serverOptions));
        REQUIRE(bindDurableSocket(TestSupport::getWildcardEndpoint(), serverOptions));
        deviceFleetConfiguration.liveEndpoints = {liveSockets.at(0)->getLastEndpoint()};
        deviceFleetConfiguration.durableEndpoints = {durableSockets.at(0)->getLastEndpoint()};
        deviceFleet = createDeviceFleet();

        // run until every device sent a sample and a batch
        REQUIRE(deviceFleet->start());
        REQUIRE(advanceUntil(step, Settings::TEST_WAIT_TIMEOUT_MSEC, [this, &deviceNames]() {
            return getEveryTopicHas(deviceNames, 1) && getEveryDeviceHas(deviceNames, 1);
        }));
        REQUIRE(deviceFleet->getLiveEndpoint().empty());
        deviceFleet->stop();
        REQUIRE(deviceFleet->getGivenUpBatchCount() == static_cast<uint64_t>(0));
    }

    SECTION("a device without its key pair stops the start")
    {
        // the secret key of the second device is missing
        const KeyStore::KeyStore keyStore(keyDirectory);
        REQUIRE(
            std::remove(
                keyStore.getSecretKeyPath(FleetDefinitions::getKeyName(deviceNames.at(1))).c_str())
            == 0);
        REQUIRE(DeviceFleet::getConfigurationErrorText(deviceFleetConfiguration).empty());
        REQUIRE_FALSE(deviceFleet->start());
    }

    SECTION("the secured mode allows its maximum devices and no live bind")
    {
        // the maximum of devices is valid, one more is not
        deviceFleetConfiguration.deviceCount = FleetSettings::MAXIMUM_SECURED_DEVICES;
        REQUIRE(DeviceFleet::getConfigurationErrorText(deviceFleetConfiguration).empty());
        deviceFleetConfiguration.deviceCount = FleetSettings::MAXIMUM_SECURED_DEVICES + 1;
        REQUIRE_FALSE(DeviceFleet::getConfigurationErrorText(deviceFleetConfiguration).empty());
        deviceFleet = createDeviceFleet();
        REQUIRE_FALSE(deviceFleet->start());

        // the plain fleet takes the same count
        deviceFleetConfiguration.keyDirectory.clear();
        REQUIRE(DeviceFleet::getConfigurationErrorText(deviceFleetConfiguration).empty());

        // a live bind is refused in the secured mode
        deviceFleetConfiguration.keyDirectory = keyDirectory;
        deviceFleetConfiguration.deviceCount = 3;
        deviceFleetConfiguration.liveBindEndpoint = TestSupport::getUniqueInprocEndpoint(
            "devicefleet-bind");
        REQUIRE_FALSE(DeviceFleet::getConfigurationErrorText(deviceFleetConfiguration).empty());
    }
}
