#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/DeviceRegistry.h"
#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestDeviceRegistry
{
public:
    /*
     * Device registry test fixture: a registry on inproc endpoints, a presence PUSH, an update SUB and a snapshot DEALER.
     * The test drives the plain sockets itself, so every frame that the registry sends is visible.
     */
    TestDeviceRegistry()
        : mockClock(StartTime, StartWallTime)
        , context(nullptr)
        , snapshotEndpoint(TestSupport::getUniqueInprocEndpoint("deviceregistry-snapshot"))
        , updateEndpoint(TestSupport::getUniqueInprocEndpoint("deviceregistry-update"))
        , presenceEndpoint(TestSupport::getUniqueInprocEndpoint("deviceregistry-presence"))
        , deviceRegistryConfiguration()
        , presenceSocket(nullptr)
        , updateSocket(nullptr)
        , snapshotSocket(nullptr)
        , nextRequestId(1)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // the registry binds the endpoints of the test
        this->deviceRegistryConfiguration.snapshotEndpoint = this->snapshotEndpoint;
        this->deviceRegistryConfiguration.updateEndpoint = this->updateEndpoint;
        this->deviceRegistryConfiguration.presenceEndpoint = this->presenceEndpoint;

        // initialize the sockets that play the devices, a subscriber and a snapshot client
        this->presenceSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PUSH, "test-presence"));
        this->updateSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::SUB, "test-updates"));
        this->snapshotSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::DEALER, "test-snapshot"));
    }
    ~TestDeviceRegistry()
    {
        // close the sockets of the test before the context
        this->presenceSocket.reset(nullptr);
        this->updateSocket.reset(nullptr);
        this->snapshotSocket.reset(nullptr);

        // close the context after every socket of the test
        this->context.reset(nullptr);
    }

    /*
     * Create a registry of the configuration of the test.
     */
    [[nodiscard]] std::unique_ptr<DeviceRegistry::DeviceRegistry> createDeviceRegistry()
    {
        // expose the object under test to its owner
        return std::unique_ptr<DeviceRegistry::DeviceRegistry>(
            new DeviceRegistry::DeviceRegistry(*this->context,
                                               this->mockClock,
                                               WorkerName,
                                               this->deviceRegistryConfiguration));
    }

    /*
     * Connect the presence PUSH, the update SUB with its prefixes and the snapshot DEALER to a started registry.
     * The SUB takes the heartbeat topic too and waits for the heartbeat that the registry sends to a new subscriber.
     */
    void connectSockets(const std::vector<std::string> &prefixes)
    {
        // the devices and the snapshot client connect
        REQUIRE(this->presenceSocket->open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->presenceSocket->connect(this->presenceEndpoint)
                == Definitions::SocketStatusType::CONNECTED);
        REQUIRE(this->snapshotSocket->open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->snapshotSocket->connect(this->snapshotEndpoint)
                == Definitions::SocketStatusType::CONNECTED);

        // the subscriber takes its prefixes and then the heartbeat topic
        REQUIRE(this->updateSocket->open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->updateSocket->connect(this->updateEndpoint)
                == Definitions::SocketStatusType::CONNECTED);
        std::for_each(prefixes.cbegin(), prefixes.cend(), [this](const std::string &prefix) {
            REQUIRE(this->updateSocket->subscribe(prefix) == Definitions::SocketStatusType::OPENED);
        });
        REQUIRE(this->updateSocket->subscribe(FleetSettings::REGISTRY_HEARTBEAT_TOPIC)
                == Definitions::SocketStatusType::OPENED);

        // the heartbeat of the new subscriber shows that every subscription is in place
        std::string topic;
        Envelope::Envelope envelope;
        receivePublication(topic, envelope);
        REQUIRE(topic == FleetSettings::REGISTRY_HEARTBEAT_TOPIC);
    }

    /*
     * Send the presence of a device in an envelope over the PUSH.
     */
    void sendPresence(
        const std::string &deviceName,
        const FleetDefinitions::PresenceStateType presenceStateType,
        const std::string &firmwareVersion = "1.0.0",
        const std::chrono::milliseconds timeToLive = FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC)
    {
        // the presence is the body of the envelope
        static constexpr uint32_t sampleRate = 10;
        const FleetMessages::PresenceUpdate presenceUpdate(deviceName,
                                                           presenceStateType,
                                                           firmwareVersion,
                                                           sampleRate,
                                                           timeToLive);
        REQUIRE(presenceUpdate.getValid());
        sendEnvelope(FleetDefinitions::FleetMessageType::PRESENCE_UPDATE, presenceUpdate.getBytes());
    }

    /*
     * Send an envelope of a message type with a body over the PUSH.
     */
    void sendEnvelope(const FleetDefinitions::FleetMessageType fleetMessageType,
                      const std::vector<uint8_t> &body)
    {
        // one frame of the envelope
        const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(fleetMessageType),
                                          1,
                                          this->mockClock.getWallTime(),
                                          body);
        REQUIRE(envelope.getValid());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(this->presenceSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Wait for the next publication of the SUB and read its topic and its envelope.
     */
    void receivePublication(std::string &topic, Envelope::Envelope &envelope)
    {
        // the publication is a topic frame and an envelope frame
        std::vector<zmq::message_t> frames;
        REQUIRE(TestSupport::waitFor([this, &frames]() {
            return this->updateSocket->receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED;
        }));
        REQUIRE(frames.size() == static_cast<size_t>(2));
        topic = frames.at(0).to_string();
        REQUIRE(Envelope::readEnvelope(frames.at(1).data<uint8_t>(), frames.at(1).size(), envelope)
                == Definitions::MessageStatusType::DECODED);
    }

    /*
     * Wait for the next update, skip the heartbeats before it, and read its entry and the sequence of its topic.
     */
    [[nodiscard]] FleetMessages::RegistryEntry receiveUpdate(uint64_t &topicSequence)
    {
        // a heartbeat may come before the update whenever the clock moved
        std::string topic;
        Envelope::Envelope envelope;
        receivePublication(topic, envelope);
        while (topic == FleetSettings::REGISTRY_HEARTBEAT_TOPIC) {
            receivePublication(topic, envelope);
        }

        // the update is on the topic of its device
        REQUIRE(envelope.getMessageType()
                == FleetDefinitions::fromFleetMessageType(
                    FleetDefinitions::FleetMessageType::REGISTRY_UPDATE));
        const FleetMessages::RegistryUpdate registryUpdate(envelope.getBody().data(),
                                                           envelope.getBody().size());
        REQUIRE(registryUpdate.getValid());
        REQUIRE(registryUpdate.getRegistryEntry().deviceName == topic);
        topicSequence = envelope.getRequestId();
        return registryUpdate.getRegistryEntry();
    }

    /*
     * Wait for the heartbeat that the registry sent at the wall time of the clock or later, and read it.
     * Older heartbeats are skipped, an update before it fails the test: the registry checked its entries before it.
     */
    [[nodiscard]] FleetMessages::RegistryHeartbeat receiveHeartbeat(uint64_t &topicSequence)
    {
        // skip the heartbeats of earlier times
        const std::chrono::milliseconds wallTime = this->mockClock.getWallTime();
        std::string topic;
        Envelope::Envelope envelope;
        receivePublication(topic, envelope);
        while (topic == FleetSettings::REGISTRY_HEARTBEAT_TOPIC
               && envelope.getSentTime() < wallTime) {
            receivePublication(topic, envelope);
        }

        // the heartbeat is on its own topic
        REQUIRE(topic == FleetSettings::REGISTRY_HEARTBEAT_TOPIC);
        REQUIRE(envelope.getMessageType()
                == FleetDefinitions::fromFleetMessageType(
                    FleetDefinitions::FleetMessageType::REGISTRY_HEARTBEAT));
        const FleetMessages::RegistryHeartbeat registryHeartbeat(envelope.getBody().data(),
                                                                 envelope.getBody().size());
        REQUIRE(registryHeartbeat.getValid());
        topicSequence = envelope.getRequestId();
        return registryHeartbeat;
    }

    /*
     * Send a request over the DEALER and wait for its answer.
     */
    [[nodiscard]] Envelope::Envelope ask(const uint16_t messageType,
                                         const std::vector<uint8_t> &body)
    {
        // the request is one envelope frame with the next request id
        const uint64_t requestId = this->nextRequestId;
        ++this->nextRequestId;
        const Envelope::Envelope requestEnvelope(messageType,
                                                 requestId,
                                                 this->mockClock.getWallTime(),
                                                 body);
        REQUIRE(requestEnvelope.getValid());
        std::vector<zmq::message_t> requestFrames;
        requestFrames.emplace_back(requestEnvelope.getBytes().data(),
                                   requestEnvelope.getBytes().size());
        REQUIRE(this->snapshotSocket->send(requestFrames, true)
                == Definitions::SocketStatusType::SENT);

        // the answer carries the request id
        std::vector<zmq::message_t> answerFrames;
        REQUIRE(TestSupport::waitFor([this, &answerFrames]() {
            return this->snapshotSocket->receive(answerFrames, true)
                   == Definitions::SocketStatusType::RECEIVED;
        }));
        REQUIRE(answerFrames.size() == static_cast<size_t>(1));
        Envelope::Envelope answerEnvelope;
        REQUIRE(Envelope::readEnvelope(answerFrames.at(0).data<uint8_t>(),
                                       answerFrames.at(0).size(),
                                       answerEnvelope)
                == Definitions::MessageStatusType::DECODED);
        REQUIRE(answerEnvelope.getRequestId() == requestId);
        return answerEnvelope;
    }

    /*
     * Ask for a snapshot page and read it.
     */
    [[nodiscard]] FleetMessages::SnapshotResponse requestPage(const std::string &prefix,
                                                              const std::string &afterKey,
                                                              const uint32_t maximumCount)
    {
        // the page answers a snapshot request
        const FleetMessages::SnapshotRequest snapshotRequest(prefix, afterKey, maximumCount);
        REQUIRE(snapshotRequest.getValid());
        const Envelope::Envelope answerEnvelope
            = ask(FleetDefinitions::fromFleetMessageType(
                      FleetDefinitions::FleetMessageType::SNAPSHOT_REQUEST),
                  snapshotRequest.getBytes());
        REQUIRE(answerEnvelope.getMessageType()
                == FleetDefinitions::fromFleetMessageType(
                    FleetDefinitions::FleetMessageType::SNAPSHOT_RESPONSE));
        const FleetMessages::SnapshotResponse snapshotResponse(answerEnvelope.getBody().data(),
                                                               answerEnvelope.getBody().size());
        REQUIRE(snapshotResponse.getValid());
        return snapshotResponse;
    }

    /*
     * Wait until the registry counted the number of presence updates and malformed messages.
     */
    [[nodiscard]] static bool waitForPresence(const DeviceRegistry::DeviceRegistry &deviceRegistry,
                                              const uint64_t presenceCount,
                                              const uint64_t malformedCount)
    {
        // read the counters of the registry
        return TestSupport::waitFor([&deviceRegistry, presenceCount, malformedCount]() {
            const DeviceRegistry::RegistryStatistics registryStatistics
                = deviceRegistry.getRegistryStatistics();
            return registryStatistics.presenceCount >= presenceCount
                   && registryStatistics.malformedCount >= malformedCount;
        });
    }

    // delete copy and move operators
    TestDeviceRegistry(const TestDeviceRegistry &other) = delete;
    TestDeviceRegistry &operator=(const TestDeviceRegistry &other) = delete;
    TestDeviceRegistry(TestDeviceRegistry &&other) noexcept = delete;
    TestDeviceRegistry &operator=(TestDeviceRegistry &&other) noexcept = delete;

protected:
    static constexpr std::string_view WorkerName = "registry";     // name of the worker under test
    static constexpr std::chrono::milliseconds StartTime = 1000ms; // steady time of the start
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms; // wall time of the start

protected:
    MockClock::MockClock mockClock; // clock that the test moves, read by the worker thread
    std::unique_ptr<Context::Context> context; // context of the test
    const std::string snapshotEndpoint;        // inproc endpoint of the snapshot socket
    const std::string updateEndpoint;          // inproc endpoint of the update socket
    const std::string presenceEndpoint;        // inproc endpoint of the presence socket
    DeviceRegistry::DeviceRegistryConfiguration
        deviceRegistryConfiguration;                // configuration of the registry
    std::unique_ptr<Socket::Socket> presenceSocket; // PUSH that plays the devices
    std::unique_ptr<Socket::Socket> updateSocket;   // SUB of the updates and the heartbeats
    std::unique_ptr<Socket::Socket> snapshotSocket; // DEALER of the snapshot requests
    uint64_t nextRequestId;                         // request id of the next snapshot request
};

TEST_CASE_METHOD(TestDeviceRegistry,
                 "A presence update creates an entry with the next sequence and publishes it",
                 "[DeviceRegistry][testCreate]")
{
    // the registry runs and the test subscribes to every device
    const std::unique_ptr<DeviceRegistry::DeviceRegistry> deviceRegistry = createDeviceRegistry();
    REQUIRE(deviceRegistry->start());
    REQUIRE(deviceRegistry->getSnapshotEndpoint() == snapshotEndpoint);
    REQUIRE(deviceRegistry->getUpdateEndpoint() == updateEndpoint);
    REQUIRE(deviceRegistry->getPresenceEndpoint() == presenceEndpoint);
    connectSockets({""});

    // the first device gets sequence 1, its topic sequence 1 and the wall time of now
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::ONLINE, "2.1.0");
    uint64_t topicSequence = 0;
    const FleetMessages::RegistryEntry firstEntry = receiveUpdate(topicSequence);
    REQUIRE(firstEntry.deviceName == "site1.dev0001");
    REQUIRE(firstEntry.sequence == static_cast<uint64_t>(1));
    REQUIRE(firstEntry.presenceStateType == FleetDefinitions::PresenceStateType::ONLINE);
    REQUIRE(firstEntry.firmwareVersion == "2.1.0");
    REQUIRE(firstEntry.sampleRate == static_cast<uint32_t>(10));
    REQUIRE(firstEntry.timeToLive == FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC);
    REQUIRE(firstEntry.lastSeenTime == StartWallTime);
    REQUIRE(topicSequence == static_cast<uint64_t>(1));

    // the next device gets the next registry sequence, its own topic starts at 1
    sendPresence("site2.dev0007", FleetDefinitions::PresenceStateType::ONLINE);
    const FleetMessages::RegistryEntry secondEntry = receiveUpdate(topicSequence);
    REQUIRE(secondEntry.deviceName == "site2.dev0007");
    REQUIRE(secondEntry.sequence == static_cast<uint64_t>(2));
    REQUIRE(topicSequence == static_cast<uint64_t>(1));

    // the counters follow
    const DeviceRegistry::RegistryStatistics registryStatistics = deviceRegistry
                                                                      ->getRegistryStatistics();
    REQUIRE(registryStatistics.sequence == static_cast<uint64_t>(2));
    REQUIRE(registryStatistics.entryCount == static_cast<size_t>(2));
    REQUIRE(registryStatistics.presenceCount == static_cast<uint64_t>(2));
    REQUIRE(registryStatistics.malformedCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestDeviceRegistry,
                 "A renewal keeps the entry and publishes the new last seen time",
                 "[DeviceRegistry][testRenew]")
{
    // a device is created
    const std::unique_ptr<DeviceRegistry::DeviceRegistry> deviceRegistry = createDeviceRegistry();
    REQUIRE(deviceRegistry->start());
    connectSockets({""});
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::ONLINE);
    uint64_t topicSequence = 0;
    REQUIRE(receiveUpdate(topicSequence).sequence == static_cast<uint64_t>(1));

    // the renewal after the renew period changes the version and the last seen time, the entry stays one
    mockClock.advanceTime(FleetSettings::PRESENCE_RENEW_PERIOD_MSEC);
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::ONLINE, "1.0.1");
    const FleetMessages::RegistryEntry renewedEntry = receiveUpdate(topicSequence);
    REQUIRE(renewedEntry.sequence == static_cast<uint64_t>(2));
    REQUIRE(renewedEntry.firmwareVersion == "1.0.1");
    REQUIRE(renewedEntry.lastSeenTime == StartWallTime + FleetSettings::PRESENCE_RENEW_PERIOD_MSEC);
    REQUIRE(topicSequence == static_cast<uint64_t>(2));
    REQUIRE(deviceRegistry->getRegistryStatistics().entryCount == static_cast<size_t>(1));

    // the time to live counts from the renewal: just before it ends the entry is still there
    mockClock.advanceTime(FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC - 1ms);
    uint64_t heartbeatSequence = 0;
    const FleetMessages::RegistryHeartbeat registryHeartbeat = receiveHeartbeat(heartbeatSequence);
    REQUIRE(registryHeartbeat.getSequence() == static_cast<uint64_t>(2));
    REQUIRE(registryHeartbeat.getEntryCount() == static_cast<uint64_t>(1));
    REQUIRE(deviceRegistry->getRegistryStatistics().expiredCount == static_cast<uint64_t>(0));

    // at the end of the time to live of the renewal the entry expires
    mockClock.advanceTime(1ms);
    const FleetMessages::RegistryEntry expiredEntry = receiveUpdate(topicSequence);
    REQUIRE(expiredEntry.presenceStateType == FleetDefinitions::PresenceStateType::EXPIRED);
    REQUIRE(expiredEntry.lastSeenTime == StartWallTime + FleetSettings::PRESENCE_RENEW_PERIOD_MSEC);
}

TEST_CASE_METHOD(TestDeviceRegistry,
                 "An entry not renewed in its time to live expires and is published as EXPIRED",
                 "[DeviceRegistry][testExpiry]")
{
    // two devices, the second one with a longer time to live
    const std::unique_ptr<DeviceRegistry::DeviceRegistry> deviceRegistry = createDeviceRegistry();
    REQUIRE(deviceRegistry->start());
    connectSockets({""});
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence("site1.dev0002",
                 FleetDefinitions::PresenceStateType::ONLINE,
                 "1.0.0",
                 FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC * 2);
    uint64_t topicSequence = 0;
    REQUIRE(receiveUpdate(topicSequence).deviceName == "site1.dev0001");
    REQUIRE(receiveUpdate(topicSequence).deviceName == "site1.dev0002");

    // just before the time to live the entry is there, the heartbeat shows that the registry checked
    mockClock.advanceTime(FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC - 1ms);
    uint64_t heartbeatSequence = 0;
    REQUIRE(receiveHeartbeat(heartbeatSequence).getEntryCount() == static_cast<uint64_t>(2));

    // at the time to live the entry is removed and published as EXPIRED with the time it was seen last
    mockClock.advanceTime(1ms);
    const FleetMessages::RegistryEntry expiredEntry = receiveUpdate(topicSequence);
    REQUIRE(expiredEntry.deviceName == "site1.dev0001");
    REQUIRE(expiredEntry.presenceStateType == FleetDefinitions::PresenceStateType::EXPIRED);
    REQUIRE(expiredEntry.sequence == static_cast<uint64_t>(3));
    REQUIRE(expiredEntry.lastSeenTime == StartWallTime);
    REQUIRE(topicSequence == static_cast<uint64_t>(2));
    const DeviceRegistry::RegistryStatistics registryStatistics = deviceRegistry
                                                                      ->getRegistryStatistics();
    REQUIRE(registryStatistics.expiredCount == static_cast<uint64_t>(1));
    REQUIRE(registryStatistics.entryCount == static_cast<size_t>(1));

    // the snapshot holds the other device only
    const FleetMessages::SnapshotResponse snapshotResponse = requestPage("", "", 10);
    REQUIRE(snapshotResponse.getRegistryEntries().size() == static_cast<size_t>(1));
    REQUIRE(snapshotResponse.getRegistryEntries().at(0).deviceName == "site1.dev0002");
    REQUIRE(snapshotResponse.getSequence() == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestDeviceRegistry,
                 "OFFLINE removes the entry at once",
                 "[DeviceRegistry][testOffline]")
{
    // two devices
    const std::unique_ptr<DeviceRegistry::DeviceRegistry> deviceRegistry = createDeviceRegistry();
    REQUIRE(deviceRegistry->start());
    connectSockets({""});
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence("site1.dev0002", FleetDefinitions::PresenceStateType::ONLINE);
    uint64_t topicSequence = 0;
    REQUIRE(receiveUpdate(topicSequence).sequence == static_cast<uint64_t>(1));
    REQUIRE(receiveUpdate(topicSequence).sequence == static_cast<uint64_t>(2));

    // OFFLINE removes the first one at once and publishes the removal on its topic
    mockClock.advanceTime(FleetSettings::PRESENCE_RENEW_PERIOD_MSEC);
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::OFFLINE);
    FleetMessages::RegistryEntry removedEntry = receiveUpdate(topicSequence);
    REQUIRE(removedEntry.deviceName == "site1.dev0001");
    REQUIRE(removedEntry.presenceStateType == FleetDefinitions::PresenceStateType::OFFLINE);
    REQUIRE(removedEntry.sequence == static_cast<uint64_t>(3));
    REQUIRE(removedEntry.lastSeenTime == StartWallTime + FleetSettings::PRESENCE_RENEW_PERIOD_MSEC);
    REQUIRE(topicSequence == static_cast<uint64_t>(2));

    // OFFLINE of an unknown device publishes nothing, the next update is that of another device
    sendPresence("site1.dev0003", FleetDefinitions::PresenceStateType::OFFLINE);
    sendPresence("site1.dev0004", FleetDefinitions::PresenceStateType::ONLINE);
    const FleetMessages::RegistryEntry nextEntry = receiveUpdate(topicSequence);
    REQUIRE(nextEntry.deviceName == "site1.dev0004");
    REQUIRE(nextEntry.sequence == static_cast<uint64_t>(4));
    DeviceRegistry::RegistryStatistics registryStatistics = deviceRegistry->getRegistryStatistics();
    REQUIRE(registryStatistics.removedCount == static_cast<uint64_t>(1));
    REQUIRE(registryStatistics.entryCount == static_cast<size_t>(2));
    REQUIRE(registryStatistics.presenceCount == static_cast<uint64_t>(5));

    // the removed entry never expires, the second one expires at its time to live
    mockClock.advanceTime(FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC
                          - FleetSettings::PRESENCE_RENEW_PERIOD_MSEC);
    removedEntry = receiveUpdate(topicSequence);
    REQUIRE(removedEntry.deviceName == "site1.dev0002");
    REQUIRE(removedEntry.presenceStateType == FleetDefinitions::PresenceStateType::EXPIRED);
    uint64_t heartbeatSequence = 0;
    REQUIRE(receiveHeartbeat(heartbeatSequence).getEntryCount() == static_cast<uint64_t>(1));
    registryStatistics = deviceRegistry->getRegistryStatistics();
    REQUIRE(registryStatistics.expiredCount == static_cast<uint64_t>(1));
    REQUIRE(registryStatistics.removedCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestDeviceRegistry,
                 "Snapshot pages follow the device names, carry the sequence and end with complete",
                 "[DeviceRegistry][testSnapshotPages]")
{
    // two full pages and three entries more, sent in reverse order
    const std::unique_ptr<DeviceRegistry::DeviceRegistry> deviceRegistry = createDeviceRegistry();
    REQUIRE(deviceRegistry->start());
    connectSockets(std::vector<std::string>());
    static constexpr size_t extraCount = 3;
    static constexpr size_t deviceCount = FleetSettings::SNAPSHOT_PAGE_ENTRY_COUNT * 2 + extraCount;
    for (size_t deviceNumber = deviceCount; deviceNumber >= 1; --deviceNumber) {
        sendPresence(FleetDefinitions::getDeviceName(1, deviceNumber),
                     FleetDefinitions::PresenceStateType::ONLINE);
    }
    REQUIRE(waitForPresence(*deviceRegistry, deviceCount, 0));

    // a client that asks for more than a page gets a full page in the order of the names
    static constexpr uint32_t largeCount = static_cast<uint32_t>(
        FleetSettings::SNAPSHOT_PAGE_ENTRY_COUNT * 4);
    std::vector<std::string> deviceNames;
    std::vector<bool> completes;
    std::vector<uint64_t> sequences;
    const auto takePage = [this, &deviceNames, &completes, &sequences]() {
        // the page follows the last name so far
        const std::string afterKey = deviceNames.empty() ? std::string() : deviceNames.back();
        const FleetMessages::SnapshotResponse snapshotResponse = requestPage("",
                                                                             afterKey,
                                                                             largeCount);
        const std::vector<FleetMessages::RegistryEntry> &registryEntries
            = snapshotResponse.getRegistryEntries();
        REQUIRE(registryEntries.size() <= FleetSettings::SNAPSHOT_PAGE_ENTRY_COUNT);
        std::transform(registryEntries.cbegin(),
                       registryEntries.cend(),
                       std::back_inserter(deviceNames),
                       [](const FleetMessages::RegistryEntry &registryEntry) {
                           return registryEntry.deviceName;
                       });
        completes.push_back(snapshotResponse.getComplete());
        sequences.push_back(snapshotResponse.getSequence());
    };
    takePage();
    takePage();
    takePage();
    REQUIRE(completes == std::vector<bool>({false, false, true}));
    REQUIRE(sequences == std::vector<uint64_t>(3, static_cast<uint64_t>(deviceCount)));
    REQUIRE(deviceNames.size() == deviceCount);
    REQUIRE(std::is_sorted(deviceNames.cbegin(), deviceNames.cend()));
    REQUIRE(std::adjacent_find(deviceNames.cbegin(), deviceNames.cend()) == deviceNames.cend());
    REQUIRE(deviceNames.front() == FleetDefinitions::getDeviceName(1, 1));

    // the page holds at most the maximum count of the client and starts after the key
    const FleetMessages::SnapshotResponse smallResponse = requestPage("", deviceNames.at(0), 2);
    REQUIRE(smallResponse.getRegistryEntries().size() == static_cast<size_t>(2));
    REQUIRE(smallResponse.getRegistryEntries().at(0).deviceName == deviceNames.at(1));
    REQUIRE_FALSE(smallResponse.getComplete());

    // a prefix without entries gives an empty complete page, the sequence follows a later change
    const FleetMessages::SnapshotResponse emptyResponse = requestPage("site2.", "", largeCount);
    REQUIRE(emptyResponse.getRegistryEntries().empty());
    REQUIRE(emptyResponse.getComplete());
    sendPresence(FleetDefinitions::getDeviceName(1, 1), FleetDefinitions::PresenceStateType::ONLINE);
    REQUIRE(waitForPresence(*deviceRegistry, deviceCount + 1, 0));
    REQUIRE(requestPage("", "", 1).getSequence() == static_cast<uint64_t>(deviceCount + 1));

    // another message type is refused with an error response
    const Envelope::Envelope refusal = ask(FleetDefinitions::fromFleetMessageType(
                                               FleetDefinitions::FleetMessageType::PRESENCE_UPDATE),
                                           std::vector<uint8_t>({0x90}));
    REQUIRE(refusal.getMessageType()
            == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE));
    const ControlMessages::ErrorResponse errorResponse(refusal.getBody().data(),
                                                       refusal.getBody().size());
    REQUIRE(errorResponse.getValid());
    REQUIRE(errorResponse.getRefusedMessageStatusType()
            == Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
    REQUIRE(deviceRegistry->getRegistryStatistics().snapshotCount == static_cast<uint64_t>(6));
}

TEST_CASE_METHOD(TestDeviceRegistry,
                 "A subscriber of a site prefix gets the updates of that site only",
                 "[DeviceRegistry][testSubtree]")
{
    // the subscriber takes site1. only
    const std::unique_ptr<DeviceRegistry::DeviceRegistry> deviceRegistry = createDeviceRegistry();
    REQUIRE(deviceRegistry->start());
    connectSockets({"site1."});

    // devices of two sites, a site with more digits starts with the same letters
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence("site2.dev0001", FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence("site10.dev0001", FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence("site1.dev0002", FleetDefinitions::PresenceStateType::ONLINE);

    // the updates of site1 arrive with the registry sequence, the others are filtered by the publisher
    uint64_t topicSequence = 0;
    const FleetMessages::RegistryEntry firstEntry = receiveUpdate(topicSequence);
    REQUIRE(firstEntry.deviceName == "site1.dev0001");
    REQUIRE(firstEntry.sequence == static_cast<uint64_t>(1));
    const FleetMessages::RegistryEntry secondEntry = receiveUpdate(topicSequence);
    REQUIRE(secondEntry.deviceName == "site1.dev0002");
    REQUIRE(secondEntry.sequence == static_cast<uint64_t>(4));
    REQUIRE(topicSequence == static_cast<uint64_t>(1));

    // the snapshot of the subtree holds site1 only
    const FleetMessages::SnapshotResponse snapshotResponse = requestPage("site1.", "", 10);
    REQUIRE(snapshotResponse.getComplete());
    REQUIRE(snapshotResponse.getSequence() == static_cast<uint64_t>(4));
    REQUIRE(snapshotResponse.getRegistryEntries().size() == static_cast<size_t>(2));
    REQUIRE(snapshotResponse.getRegistryEntries().at(0).deviceName == "site1.dev0001");
    REQUIRE(snapshotResponse.getRegistryEntries().at(1).deviceName == "site1.dev0002");
    REQUIRE(deviceRegistry->getRegistryStatistics().entryCount == static_cast<size_t>(4));
}

TEST_CASE_METHOD(TestDeviceRegistry,
                 "A heartbeat with the sequence and the entry count goes out while nothing changes",
                 "[DeviceRegistry][testHeartbeat]")
{
    // the heartbeat of the new subscriber came already, a device changes the registry
    const std::unique_ptr<DeviceRegistry::DeviceRegistry> deviceRegistry = createDeviceRegistry();
    REQUIRE(deviceRegistry->start());
    connectSockets({""});
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::ONLINE);
    uint64_t topicSequence = 0;
    REQUIRE(receiveUpdate(topicSequence).sequence == static_cast<uint64_t>(1));

    // every heartbeat period a heartbeat carries the sequence and the entry count on its topic
    std::vector<uint64_t> heartbeatSequences;
    const auto takeHeartbeat = [this, &heartbeatSequences]() {
        // one heartbeat period later
        mockClock.advanceTime(FleetSettings::REGISTRY_HEARTBEAT_PERIOD_MSEC);
        uint64_t heartbeatSequence = 0;
        const FleetMessages::RegistryHeartbeat registryHeartbeat = receiveHeartbeat(
            heartbeatSequence);
        REQUIRE(registryHeartbeat.getSequence() == static_cast<uint64_t>(1));
        REQUIRE(registryHeartbeat.getEntryCount() == static_cast<uint64_t>(1));
        heartbeatSequences.push_back(heartbeatSequence);
    };
    takeHeartbeat();
    takeHeartbeat();
    takeHeartbeat();

    // the heartbeats are one topic with consecutive sequences, so a subscriber sees a missed one
    REQUIRE(heartbeatSequences.at(1) == heartbeatSequences.at(0) + 1);
    REQUIRE(heartbeatSequences.at(2) == heartbeatSequences.at(1) + 1);

    // a removal shows in the next heartbeat
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::OFFLINE);
    REQUIRE(receiveUpdate(topicSequence).sequence == static_cast<uint64_t>(2));
    mockClock.advanceTime(FleetSettings::REGISTRY_HEARTBEAT_PERIOD_MSEC);
    uint64_t heartbeatSequence = 0;
    const FleetMessages::RegistryHeartbeat lastHeartbeat = receiveHeartbeat(heartbeatSequence);
    REQUIRE(lastHeartbeat.getSequence() == static_cast<uint64_t>(2));
    REQUIRE(lastHeartbeat.getEntryCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestDeviceRegistry,
                 "A new device at the maximum entry count is refused and counted",
                 "[DeviceRegistry][testMaximumEntries]")
{
    // a registry of two entries holds two devices
    deviceRegistryConfiguration.maximumEntryCount = 2;
    const std::unique_ptr<DeviceRegistry::DeviceRegistry> deviceRegistry = createDeviceRegistry();
    REQUIRE(deviceRegistry->start());
    connectSockets({""});
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence("site1.dev0002", FleetDefinitions::PresenceStateType::ONLINE);
    uint64_t topicSequence = 0;
    REQUIRE(receiveUpdate(topicSequence).sequence == static_cast<uint64_t>(1));
    REQUIRE(receiveUpdate(topicSequence).sequence == static_cast<uint64_t>(2));

    // the third device is refused without an update, an existing one still renews
    sendPresence("site1.dev0003", FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::ONLINE);
    FleetMessages::RegistryEntry registryEntry = receiveUpdate(topicSequence);
    REQUIRE(registryEntry.deviceName == "site1.dev0001");
    REQUIRE(registryEntry.sequence == static_cast<uint64_t>(3));
    DeviceRegistry::RegistryStatistics registryStatistics = deviceRegistry->getRegistryStatistics();
    REQUIRE(registryStatistics.refusedCount == static_cast<uint64_t>(1));
    REQUIRE(registryStatistics.entryCount == static_cast<size_t>(2));

    // a device that leaves makes room for the refused one
    sendPresence("site1.dev0002", FleetDefinitions::PresenceStateType::OFFLINE);
    sendPresence("site1.dev0003", FleetDefinitions::PresenceStateType::ONLINE);
    REQUIRE(receiveUpdate(topicSequence).deviceName == "site1.dev0002");
    registryEntry = receiveUpdate(topicSequence);
    REQUIRE(registryEntry.deviceName == "site1.dev0003");
    REQUIRE(registryEntry.sequence == static_cast<uint64_t>(5));
    registryStatistics = deviceRegistry->getRegistryStatistics();
    REQUIRE(registryStatistics.refusedCount == static_cast<uint64_t>(1));
    REQUIRE(registryStatistics.entryCount == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestDeviceRegistry,
                 "A malformed presence update is counted and changes nothing",
                 "[DeviceRegistry][testMalformedPresence]")
{
    // the registry runs
    const std::unique_ptr<DeviceRegistry::DeviceRegistry> deviceRegistry = createDeviceRegistry();
    REQUIRE(deviceRegistry->start());
    connectSockets({""});

    // bytes that are no envelope, and two frames
    std::vector<zmq::message_t> garbageFrames;
    garbageFrames.emplace_back("garbage", 7);
    REQUIRE(presenceSocket->send(garbageFrames, true) == Definitions::SocketStatusType::SENT);
    std::vector<zmq::message_t> twoFrames;
    twoFrames.emplace_back("a", 1);
    twoFrames.emplace_back("b", 1);
    REQUIRE(presenceSocket->send(twoFrames, true) == Definitions::SocketStatusType::SENT);

    // an envelope of another message type and a body that does not decode
    const FleetMessages::PresenceUpdate presenceUpdate("site1.dev0001",
                                                       FleetDefinitions::PresenceStateType::ONLINE,
                                                       "1.0.0",
                                                       10,
                                                       FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC);
    sendEnvelope(FleetDefinitions::FleetMessageType::SAMPLE, presenceUpdate.getBytes());
    sendEnvelope(FleetDefinitions::FleetMessageType::PRESENCE_UPDATE,
                 std::vector<uint8_t>({0x91, 0x01}));

    // a name that is no device name, the heartbeat topic included, EXPIRED from a device and no time to live
    sendPresence("~registry", FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence("site1", FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::EXPIRED);
    sendPresence("site1.dev0001",
                 FleetDefinitions::PresenceStateType::ONLINE,
                 "1.0.0",
                 std::chrono::milliseconds::zero());
    static constexpr uint64_t malformedCount = 8;
    REQUIRE(waitForPresence(*deviceRegistry, 0, malformedCount));

    // nothing changed, the next valid update gets sequence 1
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::ONLINE);
    uint64_t topicSequence = 0;
    const FleetMessages::RegistryEntry registryEntry = receiveUpdate(topicSequence);
    REQUIRE(registryEntry.deviceName == "site1.dev0001");
    REQUIRE(registryEntry.sequence == static_cast<uint64_t>(1));
    const DeviceRegistry::RegistryStatistics registryStatistics = deviceRegistry
                                                                      ->getRegistryStatistics();
    REQUIRE(registryStatistics.malformedCount == malformedCount);
    REQUIRE(registryStatistics.presenceCount == static_cast<uint64_t>(1));
    REQUIRE(registryStatistics.entryCount == static_cast<size_t>(1));
}
