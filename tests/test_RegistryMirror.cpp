#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zmq.hpp>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/DeviceRegistry.h"
#include "../apps/fleet/include/FleetDefinitions.h"
#include "../apps/fleet/include/FleetMessages.h"
#include "../apps/fleet/include/FleetSettings.h"
#include "../apps/fleet/include/RegistryMirror.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestRegistryMirror
{
public:
    /*
     * Registry mirror test fixture: a registry and a mirror on inproc endpoints.
     * A test runs a real registry fed by a presence PUSH, or plays the registry by hand with an XPUB and a ROUTER.
     */
    TestRegistryMirror()
        : mockClock(StartTime, StartWallTime)
        , context(nullptr)
        , snapshotEndpoint(TestSupport::getUniqueInprocEndpoint("registrymirror-snapshot"))
        , updateEndpoint(TestSupport::getUniqueInprocEndpoint("registrymirror-update"))
        , presenceEndpoint(TestSupport::getUniqueInprocEndpoint("registrymirror-presence"))
        , prefix()
        , presenceSocket(nullptr)
        , updateSocket(nullptr)
        , snapshotSocket(nullptr)
        , subscriptionTexts()
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize the sockets that feed a real registry or play one
        this->presenceSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PUSH, "test-presence"));
        this->updateSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::XPUB, "test-updates"));
        this->snapshotSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::ROUTER, "test-snapshot"));
    }
    ~TestRegistryMirror()
    {
        // close the sockets of the test before the context
        this->presenceSocket.reset(nullptr);
        this->updateSocket.reset(nullptr);
        this->snapshotSocket.reset(nullptr);

        // close the context after every socket of the test
        this->context.reset(nullptr);
    }

    /*
     * Create a mirror of the prefix of the test.
     */
    [[nodiscard]] std::unique_ptr<RegistryMirror::RegistryMirror> createRegistryMirror()
    {
        // expose the object under test to its owner
        return std::unique_ptr<RegistryMirror::RegistryMirror>(
            new RegistryMirror::RegistryMirror(*this->context,
                                               this->mockClock,
                                               WorkerName,
                                               this->snapshotEndpoint,
                                               this->updateEndpoint,
                                               this->prefix,
                                               7));
    }

    /*
     * Create a real registry on the endpoints of the test and connect the presence PUSH to it.
     */
    [[nodiscard]] std::unique_ptr<DeviceRegistry::DeviceRegistry> createDeviceRegistry()
    {
        // the registry binds the endpoints of the mirror
        DeviceRegistry::DeviceRegistryConfiguration deviceRegistryConfiguration;
        deviceRegistryConfiguration.snapshotEndpoint = this->snapshotEndpoint;
        deviceRegistryConfiguration.updateEndpoint = this->updateEndpoint;
        deviceRegistryConfiguration.presenceEndpoint = this->presenceEndpoint;
        std::unique_ptr<DeviceRegistry::DeviceRegistry> deviceRegistry(
            new DeviceRegistry::DeviceRegistry(*this->context,
                                               this->mockClock,
                                               RegistryName,
                                               deviceRegistryConfiguration));
        REQUIRE(deviceRegistry->start());

        // the devices connect after the registry bound its endpoints
        REQUIRE(this->presenceSocket->open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->presenceSocket->connect(this->presenceEndpoint)
                == Definitions::SocketStatusType::CONNECTED);
        return deviceRegistry;
    }

    /*
     * Send the presence of a device of the real registry.
     */
    void sendPresence(const std::string &deviceName,
                      const FleetDefinitions::PresenceStateType presenceStateType)
    {
        // the presence is the body of one envelope frame
        static constexpr uint32_t sampleRate = 10;
        const FleetMessages::PresenceUpdate presenceUpdate(deviceName,
                                                           presenceStateType,
                                                           "1.0.0",
                                                           sampleRate,
                                                           FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC);
        const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                              FleetDefinitions::FleetMessageType::PRESENCE_UPDATE),
                                          1,
                                          this->mockClock.getWallTime(),
                                          presenceUpdate.getBytes());
        REQUIRE(envelope.getValid());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(this->presenceSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Bind the XPUB and the ROUTER that play the registry, the XPUB passes every subscription.
     */
    void openRegistrySockets()
    {
        // the updates bind before the mirror connects
        SocketOptions::SocketOptions socketOptions;
        socketOptions.xpubVerbose = true;
        REQUIRE(this->updateSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->updateSocket->bind(this->updateEndpoint)
                == Definitions::SocketStatusType::BOUND);

        // the snapshot pages bind as well
        REQUIRE(this->snapshotSocket->open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->snapshotSocket->bind(this->snapshotEndpoint)
                == Definitions::SocketStatusType::BOUND);
    }

    /*
     * Wait until the XPUB that plays the registry has the number of subscriptions, + and the prefix each.
     */
    [[nodiscard]] bool waitForSubscriptions(const size_t count)
    {
        // read the messages of the XPUB, the first byte is 1 for a subscription
        return TestSupport::waitFor([this, count]() {
            std::vector<zmq::message_t> frames;
            while (this->updateSocket->receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                const std::string text(frames.at(0).data<char>(), frames.at(0).size());
                this->subscriptionTexts.push_back((text.at(0) == '\x01' ? "+" : "-")
                                                  + text.substr(1));
            }
            return this->subscriptionTexts.size() >= count;
        });
    }

    /*
     * Publish a message on a topic with the sequence of the topic, as the registry does.
     */
    void publish(const std::string &topic,
                 const uint64_t topicSequence,
                 const FleetDefinitions::FleetMessageType fleetMessageType,
                 const std::vector<uint8_t> &body)
    {
        // topic frame and envelope frame
        const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(fleetMessageType),
                                          topicSequence,
                                          this->mockClock.getWallTime(),
                                          body);
        REQUIRE(envelope.getValid());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(topic.data(), topic.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(this->updateSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Publish an update of an entry on the topic of its device.
     */
    void publishUpdate(const FleetMessages::RegistryEntry &registryEntry,
                       const uint64_t topicSequence)
    {
        // the entry is the body
        const FleetMessages::RegistryUpdate registryUpdate(registryEntry);
        REQUIRE(registryUpdate.getValid());
        this->publish(registryEntry.deviceName,
                      topicSequence,
                      FleetDefinitions::FleetMessageType::REGISTRY_UPDATE,
                      registryUpdate.getBytes());
    }

    /*
     * Publish a heartbeat of the registry sequence and entry count.
     */
    void publishHeartbeat(const uint64_t sequence,
                          const uint64_t entryCount,
                          const uint64_t topicSequence)
    {
        // the heartbeat has its own topic
        const FleetMessages::RegistryHeartbeat registryHeartbeat(sequence, entryCount);
        REQUIRE(registryHeartbeat.getValid());
        this->publish(std::string(FleetSettings::REGISTRY_HEARTBEAT_TOPIC),
                      topicSequence,
                      FleetDefinitions::FleetMessageType::REGISTRY_HEARTBEAT,
                      registryHeartbeat.getBytes());
    }

    /*
     * Read a snapshot request that waits on the ROUTER, false when none waits.
     */
    [[nodiscard]] bool readPageRequest(std::vector<uint8_t> &routingId,
                                       Envelope::Envelope &envelope,
                                       std::string &afterKey)
    {
        // the request is the routing id and one envelope frame
        std::vector<zmq::message_t> frames;
        if (this->snapshotSocket->receive(frames, true) != Definitions::SocketStatusType::RECEIVED) {
            return false;
        }
        REQUIRE(frames.size() == static_cast<size_t>(2));
        routingId.assign(frames.at(0).data<uint8_t>(),
                         frames.at(0).data<uint8_t>() + frames.at(0).size());
        REQUIRE(Envelope::readEnvelope(frames.at(1).data<uint8_t>(), frames.at(1).size(), envelope)
                == Definitions::MessageStatusType::DECODED);
        REQUIRE(envelope.getMessageType()
                == FleetDefinitions::fromFleetMessageType(
                    FleetDefinitions::FleetMessageType::SNAPSHOT_REQUEST));

        // the page asks for the prefix of the mirror from the after key
        const FleetMessages::SnapshotRequest snapshotRequest(envelope.getBody().data(),
                                                             envelope.getBody().size());
        REQUIRE(snapshotRequest.getValid());
        REQUIRE(snapshotRequest.getPrefix() == this->prefix);
        REQUIRE(snapshotRequest.getMaximumCount()
                == static_cast<uint32_t>(FleetSettings::SNAPSHOT_PAGE_ENTRY_COUNT));
        afterKey = snapshotRequest.getAfterKey();
        return true;
    }

    /*
     * Wait for the next snapshot request of the mirror and answer it with a page.
     * The after key of the request must be the expected one.
     */
    void answerPage(const std::string &expectedAfterKey,
                    const uint64_t sequence,
                    const std::vector<FleetMessages::RegistryEntry> &registryEntries,
                    const bool complete)
    {
        // wait for the request
        std::vector<uint8_t> routingId;
        Envelope::Envelope requestEnvelope;
        std::string afterKey;
        REQUIRE(TestSupport::waitFor([this, &routingId, &requestEnvelope, &afterKey]() {
            return this->readPageRequest(routingId, requestEnvelope, afterKey);
        }));
        REQUIRE(afterKey == expectedAfterKey);

        // the page answers the request id of the request
        const FleetMessages::SnapshotResponse snapshotResponse(sequence, registryEntries, complete);
        REQUIRE(snapshotResponse.getValid());
        const Envelope::Envelope
            responseEnvelope(FleetDefinitions::fromFleetMessageType(
                                 FleetDefinitions::FleetMessageType::SNAPSHOT_RESPONSE),
                             requestEnvelope.getRequestId(),
                             this->mockClock.getWallTime(),
                             snapshotResponse.getBytes());
        REQUIRE(responseEnvelope.getValid());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(routingId.data(), routingId.size());
        frames.emplace_back(responseEnvelope.getBytes().data(), responseEnvelope.getBytes().size());
        REQUIRE(this->snapshotSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Move the clock by a step at a time until the condition holds, at most by the longest time in clock time.
     * The worker thread gets two poll periods of real time per step, in which the condition is checked again and again.
     * A late worker only sees a later time, it never skips a step of its own, so the condition is reached anyway.
     */
    [[nodiscard]] bool advanceUntil(const std::chrono::milliseconds step,
                                    const std::chrono::milliseconds longestTime,
                                    const std::function<bool()> &condition)
    {
        // check the condition in a bounded poll after every step
        static constexpr std::chrono::milliseconds checkPeriod = 1ms;
        std::chrono::milliseconds advancedTime = std::chrono::milliseconds::zero();
        while (advancedTime <= longestTime) {
            // the reactor of the worker polls at least once a poll period
            const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                                   + 2 * Settings::POLL_PERIOD_MSEC;
            while (std::chrono::steady_clock::now() < deadline) {
                // stop as soon as the condition holds
                if (condition()) {
                    return true;
                }
                std::this_thread::sleep_for(checkPeriod);
            }

            // move the clock by one step
            this->mockClock.advanceTime(step);
            advancedTime += step;
        }

        // condition did not hold in time
        return false;
    }

    /*
     * Get an entry of a device.
     */
    [[nodiscard]] static FleetMessages::RegistryEntry getEntry(
        const std::string &deviceName,
        const uint64_t sequence,
        const FleetDefinitions::PresenceStateType presenceStateType
        = FleetDefinitions::PresenceStateType::ONLINE)
    {
        // fill the entry
        FleetMessages::RegistryEntry registryEntry;
        registryEntry.deviceName = deviceName;
        registryEntry.sequence = sequence;
        registryEntry.presenceStateType = presenceStateType;
        registryEntry.firmwareVersion = "1.0.0";
        registryEntry.sampleRate = 10;
        registryEntry.timeToLive = FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC;
        registryEntry.lastSeenTime = StartWallTime;
        return registryEntry;
    }

    /*
     * Get the device names and sequences of the replica as text, such as "site1.dev0001@3".
     */
    [[nodiscard]] static std::vector<std::string> getReplicaTexts(
        const RegistryMirror::RegistryMirror &registryMirror)
    {
        // one text per entry in the order of the names
        const std::vector<FleetMessages::RegistryEntry> registryEntries = registryMirror
                                                                              .getRegistryEntries();
        std::vector<std::string> replicaTexts;
        std::transform(registryEntries.cbegin(),
                       registryEntries.cend(),
                       std::back_inserter(replicaTexts),
                       [](const FleetMessages::RegistryEntry &registryEntry) {
                           return registryEntry.deviceName + "@"
                                  + std::to_string(registryEntry.sequence);
                       });
        return replicaTexts;
    }

    /*
     * Wait until the counters of the mirror meet the condition.
     */
    [[nodiscard]] static bool waitForMirror(
        const RegistryMirror::RegistryMirror &registryMirror,
        const std::function<bool(const RegistryMirror::MirrorStatistics &)> &condition)
    {
        // read the counters of the mirror
        return TestSupport::waitFor([&registryMirror, &condition]() {
            return condition(registryMirror.getMirrorStatistics());
        });
    }

    // delete copy and move operators
    TestRegistryMirror(const TestRegistryMirror &other) = delete;
    TestRegistryMirror &operator=(const TestRegistryMirror &other) = delete;
    TestRegistryMirror(TestRegistryMirror &&other) noexcept = delete;
    TestRegistryMirror &operator=(TestRegistryMirror &&other) noexcept = delete;

protected:
    static constexpr std::string_view WorkerName = "mirror";       // name of the worker under test
    static constexpr std::string_view RegistryName = "registry";   // name of the real registry
    static constexpr std::chrono::milliseconds StartTime = 1000ms; // steady time of the start
    static constexpr std::chrono::milliseconds StartWallTime
        = 1700000000000ms; // wall time of the start

protected:
    MockClock::MockClock mockClock; // clock that the test moves, read by the worker thread
    std::unique_ptr<Context::Context> context;      // context of the test
    const std::string snapshotEndpoint;             // inproc endpoint of the snapshot socket
    const std::string updateEndpoint;               // inproc endpoint of the update socket
    const std::string presenceEndpoint;             // inproc endpoint of the presence socket
    std::string prefix;                             // prefix of the replica
    std::unique_ptr<Socket::Socket> presenceSocket; // PUSH that plays the devices of a real registry
    std::unique_ptr<Socket::Socket> updateSocket;   // XPUB that plays the updates of the registry
    std::unique_ptr<Socket::Socket> snapshotSocket; // ROUTER that plays the snapshot of the registry
    std::vector<std::string> subscriptionTexts; // subscriptions of the XPUB, + or - and the prefix
};

TEST_CASE_METHOD(TestRegistryMirror,
                 "A late mirror takes the snapshot at N and applies the updates after N",
                 "[RegistryMirror][testLateJoin]")
{
    // a registry of two full pages and three entries more before the mirror starts
    const std::unique_ptr<DeviceRegistry::DeviceRegistry> deviceRegistry = createDeviceRegistry();
    static constexpr size_t extraCount = 3;
    static constexpr size_t deviceCount = 2 * FleetSettings::SNAPSHOT_PAGE_ENTRY_COUNT + extraCount;
    for (size_t deviceNumber = 1; deviceNumber <= deviceCount; ++deviceNumber) {
        sendPresence(FleetDefinitions::getDeviceName(1, deviceNumber),
                     FleetDefinitions::PresenceStateType::ONLINE);
    }
    REQUIRE(TestSupport::waitFor([&deviceRegistry]() {
        return deviceRegistry->getRegistryStatistics().presenceCount >= deviceCount;
    }));

    // the late mirror takes the three pages at sequence N
    const std::unique_ptr<RegistryMirror::RegistryMirror> registryMirror = createRegistryMirror();
    REQUIRE(registryMirror->start());
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.synchronised;
                          }));
    RegistryMirror::MirrorStatistics mirrorStatistics = registryMirror->getMirrorStatistics();
    REQUIRE(mirrorStatistics.sequence == static_cast<uint64_t>(deviceCount));
    REQUIRE(mirrorStatistics.entryCount == deviceCount);
    REQUIRE(mirrorStatistics.snapshotPageCount == static_cast<uint64_t>(3));
    REQUIRE(mirrorStatistics.resyncCount == static_cast<uint64_t>(0));
    std::vector<FleetMessages::RegistryEntry> registryEntries = registryMirror->getRegistryEntries();
    REQUIRE(registryEntries.front().deviceName == FleetDefinitions::getDeviceName(1, 1));
    REQUIRE(registryEntries.back().deviceName == FleetDefinitions::getDeviceName(1, deviceCount));
    REQUIRE(registryEntries.back().sequence == static_cast<uint64_t>(deviceCount));

    // a renewal, a removal and a new device after N apply in their order
    sendPresence(FleetDefinitions::getDeviceName(1, 1), FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence(FleetDefinitions::getDeviceName(1, 2),
                 FleetDefinitions::PresenceStateType::OFFLINE);
    sendPresence(FleetDefinitions::getDeviceName(2, 1), FleetDefinitions::PresenceStateType::ONLINE);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &statistics) noexcept {
                              return statistics.sequence >= deviceCount + 3;
                          }));
    mirrorStatistics = registryMirror->getMirrorStatistics();
    REQUIRE(mirrorStatistics.appliedCount == static_cast<uint64_t>(3));
    REQUIRE(mirrorStatistics.entryCount == deviceCount);
    REQUIRE(mirrorStatistics.synchronised);
    registryEntries = registryMirror->getRegistryEntries();
    REQUIRE(registryEntries.at(0).deviceName == FleetDefinitions::getDeviceName(1, 1));
    REQUIRE(registryEntries.at(0).sequence == static_cast<uint64_t>(deviceCount + 1));
    REQUIRE(registryEntries.at(1).deviceName == FleetDefinitions::getDeviceName(1, 3));
    REQUIRE(registryEntries.back().deviceName == FleetDefinitions::getDeviceName(2, 1));
    REQUIRE(registryEntries.back().sequence == static_cast<uint64_t>(deviceCount + 3));

    // the replica holds what the registry holds
    REQUIRE(deviceRegistry->getRegistryStatistics().entryCount == mirrorStatistics.entryCount);
    REQUIRE(registryMirror->getLastRetryReportText().empty());
}

TEST_CASE_METHOD(TestRegistryMirror,
                 "Updates during the snapshot are applied after it, a stale one is dropped",
                 "[RegistryMirror][testUpdatesDuringSnapshot]")
{
    // the mirror subscribes first, the heartbeat of the new subscriber lets it ask for the first page
    openRegistrySockets();
    const std::unique_ptr<RegistryMirror::RegistryMirror> registryMirror = createRegistryMirror();
    REQUIRE(registryMirror->start());
    REQUIRE(waitForSubscriptions(1));
    REQUIRE(subscriptionTexts.at(0) == "+");
    publishHeartbeat(11, 4, 1);

    // while the snapshot runs: a newer update, a stale one, a removal and a new device
    publishUpdate(getEntry("site1.dev0001", 12), 1);
    publishUpdate(getEntry("site1.dev0002", 5), 1);
    publishUpdate(getEntry("site1.dev0003", 13, FleetDefinitions::PresenceStateType::OFFLINE), 1);
    publishUpdate(getEntry("site1.dev0005", 14), 1);

    // the two pages show the registry at sequence 11
    answerPage("", 11, {getEntry("site1.dev0001", 9), getEntry("site1.dev0002", 8)}, false);
    answerPage("site1.dev0002",
               11,
               {getEntry("site1.dev0003", 7), getEntry("site1.dev0004", 4)},
               true);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.synchronised;
                          }));

    // the kept updates newer than the pages apply, the stale one is dropped
    REQUIRE(getReplicaTexts(*registryMirror)
            == std::vector<std::string>(
                {"site1.dev0001@12", "site1.dev0002@8", "site1.dev0004@4", "site1.dev0005@14"}));
    RegistryMirror::MirrorStatistics mirrorStatistics = registryMirror->getMirrorStatistics();
    REQUIRE(mirrorStatistics.sequence == static_cast<uint64_t>(14));
    REQUIRE(mirrorStatistics.snapshotPageCount == static_cast<uint64_t>(2));
    REQUIRE(mirrorStatistics.appliedCount == static_cast<uint64_t>(3));
    REQUIRE(mirrorStatistics.staleCount == static_cast<uint64_t>(1));
    REQUIRE(mirrorStatistics.resyncCount == static_cast<uint64_t>(0));

    // a live update after the snapshot applies at once
    publishUpdate(getEntry("site1.dev0004", 15), 1);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &statistics) noexcept {
                              return statistics.sequence >= 15;
                          }));
    REQUIRE(getReplicaTexts(*registryMirror)
            == std::vector<std::string>(
                {"site1.dev0001@12", "site1.dev0002@8", "site1.dev0004@15", "site1.dev0005@14"}));
}

TEST_CASE_METHOD(TestRegistryMirror,
                 "A gap in a device topic starts a resynchronisation to the same replica",
                 "[RegistryMirror][testGapResync]")
{
    // a replica of three devices at sequence 3
    openRegistrySockets();
    const std::unique_ptr<RegistryMirror::RegistryMirror> registryMirror = createRegistryMirror();
    REQUIRE(registryMirror->start());
    REQUIRE(waitForSubscriptions(1));
    publishHeartbeat(3, 3, 1);
    answerPage("",
               3,
               {getEntry("site1.dev0001", 1),
                getEntry("site1.dev0002", 2),
                getEntry("site1.dev0003", 3)},
               true);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.synchronised;
                          }));

    // the first update of a topic applies
    publishUpdate(getEntry("site1.dev0001", 4), 1);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.appliedCount >= 1;
                          }));

    // the third update of the topic shows that the second one was lost, the mirror asks for the replica again
    publishUpdate(getEntry("site1.dev0001", 6), 3);
    answerPage("", 6, {getEntry("site1.dev0001", 6), getEntry("site1.dev0003", 3)}, true);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.synchronised
                                     && mirrorStatistics.snapshotPageCount >= 2;
                          }));

    // the replica is that of the registry, the removal of the lost update included
    REQUIRE(getReplicaTexts(*registryMirror)
            == std::vector<std::string>({"site1.dev0001@6", "site1.dev0003@3"}));
    const RegistryMirror::MirrorStatistics mirrorStatistics = registryMirror->getMirrorStatistics();
    REQUIRE(mirrorStatistics.resyncCount == static_cast<uint64_t>(1));
    REQUIRE(mirrorStatistics.sequence == static_cast<uint64_t>(6));
    REQUIRE(mirrorStatistics.entryCount == static_cast<size_t>(2));

    // the topics count anew after the resynchronisation, the next update applies
    publishUpdate(getEntry("site1.dev0003", 7), 1);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &statistics) noexcept {
                              return statistics.sequence >= 7;
                          }));
    REQUIRE(registryMirror->getMirrorStatistics().resyncCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestRegistryMirror,
                 "A heartbeat entry count unlike the replica starts a resynchronisation",
                 "[RegistryMirror][testSizeMismatch]")
{
    // a replica of two devices at sequence 2
    openRegistrySockets();
    const std::unique_ptr<RegistryMirror::RegistryMirror> registryMirror = createRegistryMirror();
    REQUIRE(registryMirror->start());
    REQUIRE(waitForSubscriptions(1));
    publishHeartbeat(2, 2, 1);
    answerPage("", 2, {getEntry("site1.dev0001", 1), getEntry("site1.dev0002", 2)}, true);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.synchronised;
                          }));

    // a heartbeat that matches the replica changes nothing, the next update still applies in step
    publishHeartbeat(2, 2, 2);
    publishUpdate(getEntry("site1.dev0003", 3), 1);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.appliedCount >= 1;
                          }));
    REQUIRE(registryMirror->getMirrorStatistics().resyncCount == static_cast<uint64_t>(0));

    // at the same sequence the registry holds two entries, the replica three: the replica is taken again
    publishHeartbeat(3, 2, 3);
    answerPage("", 3, {getEntry("site1.dev0001", 1), getEntry("site1.dev0003", 3)}, true);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.synchronised
                                     && mirrorStatistics.snapshotPageCount >= 2;
                          }));
    REQUIRE(getReplicaTexts(*registryMirror)
            == std::vector<std::string>({"site1.dev0001@1", "site1.dev0003@3"}));
    REQUIRE(registryMirror->getMirrorStatistics().resyncCount == static_cast<uint64_t>(1));

    // a heartbeat ahead of the replica shows lost updates and starts a resynchronisation as well
    publishHeartbeat(5, 2, 4);
    answerPage("", 5, {getEntry("site1.dev0001", 1), getEntry("site1.dev0004", 5)}, true);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.synchronised
                                     && mirrorStatistics.snapshotPageCount >= 3;
                          }));
    REQUIRE(getReplicaTexts(*registryMirror)
            == std::vector<std::string>({"site1.dev0001@1", "site1.dev0004@5"}));
    const RegistryMirror::MirrorStatistics mirrorStatistics = registryMirror->getMirrorStatistics();
    REQUIRE(mirrorStatistics.resyncCount == static_cast<uint64_t>(2));
    REQUIRE(mirrorStatistics.sequence == static_cast<uint64_t>(5));
}

TEST_CASE_METHOD(TestRegistryMirror,
                 "A silent registry gives a retry report and the next attempt waits",
                 "[RegistryMirror][testRegistryGone]")
{
    // the registry binds its endpoints, publishes nothing and takes the requests without an answer
    openRegistrySockets();
    const std::unique_ptr<RegistryMirror::RegistryMirror> registryMirror = createRegistryMirror();
    REQUIRE(registryMirror->start());

    // count the attempts of every request and keep the wall time at which every request was sent first
    std::vector<uint64_t> requestIds;
    std::vector<size_t> attemptCounts;
    std::vector<std::chrono::milliseconds> sentTimes;
    const auto readRequests = [this, &requestIds, &attemptCounts, &sentTimes]() {
        // take every request that waits
        std::vector<uint8_t> routingId;
        Envelope::Envelope envelope;
        std::string afterKey;
        while (readPageRequest(routingId, envelope, afterKey)) {
            if (requestIds.empty() || requestIds.back() != envelope.getRequestId()) {
                requestIds.push_back(envelope.getRequestId());
                attemptCounts.push_back(0);
                sentTimes.push_back(envelope.getSentTime());
            }
            ++attemptCounts.back();
        }
    };

    /*
     * The first page waits for the live silence, then every attempt times out until the retries are exhausted.
     * An attempt takes at most its timeout and the longest delay of the retry policy.
     */
    const std::chrono::milliseconds attemptTime = Settings::REQUEST_TIMEOUT_MSEC
                                                  + Settings::RETRY_MAXIMUM_DELAY_MSEC;
    const std::chrono::milliseconds reportTime = FleetSettings::LIVE_SILENCE_MSEC
                                                 + static_cast<int64_t>(
                                                       1 + Settings::MAXIMUM_RETRY_COUNT)
                                                       * attemptTime;
    REQUIRE(
        advanceUntil(Settings::REQUEST_TIMEOUT_MSEC, reportTime, [&readRequests, &registryMirror]() {
            readRequests();
            return !registryMirror->getLastRetryReportText().empty();
        }));
    readRequests();
    REQUIRE(requestIds.size() == static_cast<size_t>(1));
    REQUIRE(attemptCounts.at(0) == static_cast<size_t>(1 + Settings::MAXIMUM_RETRY_COUNT));
    REQUIRE(sentTimes.at(0) >= StartWallTime + FleetSettings::LIVE_SILENCE_MSEC);

    // the report tells the request, its status and its attempts
    const std::string retryReportText = registryMirror->getLastRetryReportText();
    REQUIRE(retryReportText.find("request " + std::to_string(requestIds.at(0)) + " ")
            == static_cast<size_t>(0));
    REQUIRE_FALSE(retryReportText.find("after " + std::to_string(1 + Settings::MAXIMUM_RETRY_COUNT)
                                       + " attempts")
                  == std::string::npos);
    REQUIRE_FALSE(retryReportText.find(snapshotEndpoint) == std::string::npos);
    RegistryMirror::MirrorStatistics mirrorStatistics = registryMirror->getMirrorStatistics();
    REQUIRE(mirrorStatistics.resyncCount == static_cast<uint64_t>(1));
    REQUIRE_FALSE(mirrorStatistics.synchronised);
    REQUIRE(mirrorStatistics.snapshotPageCount == static_cast<uint64_t>(0));

    // the next snapshot is a new request after the backoff and, as nothing was heard, after the live silence again
    const std::chrono::milliseconds nextRequestTime = Settings::RETRY_MAXIMUM_DELAY_MSEC
                                                      + FleetSettings::LIVE_SILENCE_MSEC
                                                      + attemptTime;
    REQUIRE(advanceUntil(Settings::REQUEST_TIMEOUT_MSEC,
                         nextRequestTime,
                         [&readRequests, &requestIds]() {
                             readRequests();
                             return requestIds.size() >= 2;
                         }));
    REQUIRE_FALSE(requestIds.at(1) == requestIds.at(0));
    const std::chrono::milliseconds exhaustedTime = static_cast<int64_t>(
                                                        1 + Settings::MAXIMUM_RETRY_COUNT)
                                                    * Settings::REQUEST_TIMEOUT_MSEC;
    REQUIRE(sentTimes.at(1) - sentTimes.at(0)
            >= exhaustedTime + Settings::RETRY_BASE_DELAY_MSEC + FleetSettings::LIVE_SILENCE_MSEC);
    mirrorStatistics = registryMirror->getMirrorStatistics();
    REQUIRE(mirrorStatistics.resyncCount == static_cast<uint64_t>(1));
    REQUIRE(mirrorStatistics.entryCount == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestRegistryMirror,
                 "A mirror of a site prefix holds that site only",
                 "[RegistryMirror][testSubtreeReplica]")
{
    // a registry of three sites, the third starts with the letters of the first
    const std::unique_ptr<DeviceRegistry::DeviceRegistry> deviceRegistry = createDeviceRegistry();
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence("site2.dev0001", FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence("site10.dev0001", FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence("site1.dev0002", FleetDefinitions::PresenceStateType::ONLINE);
    REQUIRE(TestSupport::waitFor([&deviceRegistry]() {
        return deviceRegistry->getRegistryStatistics().presenceCount >= 4;
    }));

    // the mirror of site1 takes its two devices
    prefix = "site1.";
    const std::unique_ptr<RegistryMirror::RegistryMirror> registryMirror = createRegistryMirror();
    REQUIRE(registryMirror->start());
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.synchronised;
                          }));
    REQUIRE(getReplicaTexts(*registryMirror)
            == std::vector<std::string>({"site1.dev0001@1", "site1.dev0002@4"}));

    // updates of the other sites never reach it, one of site1 applies
    sendPresence("site2.dev0002", FleetDefinitions::PresenceStateType::ONLINE);
    sendPresence("site10.dev0001", FleetDefinitions::PresenceStateType::OFFLINE);
    sendPresence("site1.dev0003", FleetDefinitions::PresenceStateType::ONLINE);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.sequence >= 7;
                          }));
    REQUIRE(getReplicaTexts(*registryMirror)
            == std::vector<std::string>({"site1.dev0001@1", "site1.dev0002@4", "site1.dev0003@7"}));

    // a new subscriber makes the registry send a heartbeat to every subscriber, which counts the whole registry
    Socket::Socket heartbeatSocket(*context, Definitions::SocketType::SUB, "test-heartbeat");
    REQUIRE(heartbeatSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(heartbeatSocket.connect(updateEndpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(heartbeatSocket.subscribe(FleetSettings::REGISTRY_HEARTBEAT_TOPIC)
            == Definitions::SocketStatusType::OPENED);
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([&heartbeatSocket, &frames]() {
        return heartbeatSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    Envelope::Envelope envelope;
    REQUIRE(Envelope::readEnvelope(frames.at(1).data<uint8_t>(), frames.at(1).size(), envelope)
            == Definitions::MessageStatusType::DECODED);
    const FleetMessages::RegistryHeartbeat registryHeartbeat(envelope.getBody().data(),
                                                             envelope.getBody().size());
    REQUIRE(registryHeartbeat.getValid());
    REQUIRE(registryHeartbeat.getEntryCount() == static_cast<uint64_t>(5));

    // the replica of the prefix does not compare that count with itself, the next update applies in step
    sendPresence("site1.dev0001", FleetDefinitions::PresenceStateType::OFFLINE);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.sequence >= 8;
                          }));
    REQUIRE(getReplicaTexts(*registryMirror)
            == std::vector<std::string>({"site1.dev0002@4", "site1.dev0003@7"}));
    const RegistryMirror::MirrorStatistics mirrorStatistics = registryMirror->getMirrorStatistics();
    REQUIRE(mirrorStatistics.synchronised);
    REQUIRE(mirrorStatistics.resyncCount == static_cast<uint64_t>(0));
    REQUIRE(mirrorStatistics.entryCount == static_cast<size_t>(2));
    REQUIRE(deviceRegistry->getRegistryStatistics().entryCount == static_cast<size_t>(4));
}

TEST_CASE_METHOD(TestRegistryMirror,
                 "An entry whose time to live passed without an update is removed by the mirror",
                 "[RegistryMirror][testLostRemoval]")
{
    // a replica of site1 with two devices, its heartbeat count is that of the whole registry
    prefix = "site1.";
    openRegistrySockets();
    const std::unique_ptr<RegistryMirror::RegistryMirror> registryMirror = createRegistryMirror();
    REQUIRE(registryMirror->start());
    REQUIRE(waitForSubscriptions(2));
    REQUIRE_FALSE(std::find(subscriptionTexts.cbegin(), subscriptionTexts.cend(), "+site1.")
                  == subscriptionTexts.cend());
    REQUIRE_FALSE(std::find(subscriptionTexts.cbegin(), subscriptionTexts.cend(), "+~registry")
                  == subscriptionTexts.cend());
    publishHeartbeat(2, 50, 1);
    answerPage("", 2, {getEntry("site1.dev0001", 1), getEntry("site1.dev0002", 2)}, true);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.synchronised;
                          }));

    // the second device renews every renew period, the removal of the first one is lost
    const std::chrono::milliseconds safetyNetTime = FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC
                                                    + FleetSettings::LIVE_SILENCE_MSEC;
    std::chrono::milliseconds advancedTime = std::chrono::milliseconds::zero();
    uint64_t renewalCount = 0;
    const auto renew = [this, &registryMirror, &advancedTime, &renewalCount](
                           const std::chrono::milliseconds step) {
        // the renewal is an update of the second device on its topic
        mockClock.advanceTime(step);
        advancedTime += step;
        ++renewalCount;
        publishUpdate(getEntry("site1.dev0002", 2 + renewalCount), renewalCount);
        REQUIRE(
            waitForMirror(*registryMirror,
                          [renewalCount](
                              const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.appliedCount >= renewalCount;
                          }));
    };
    while (advancedTime + FleetSettings::PRESENCE_RENEW_PERIOD_MSEC < safetyNetTime) {
        renew(FleetSettings::PRESENCE_RENEW_PERIOD_MSEC);
        REQUIRE(registryMirror->getMirrorStatistics().entryCount == static_cast<size_t>(2));
    }
    REQUIRE(registryMirror->getMirrorStatistics().expiredCount == static_cast<uint64_t>(0));

    // the time to live of the registry and the live silence after the snapshot remove the first device
    renew(safetyNetTime - advancedTime);
    REQUIRE(waitForMirror(*registryMirror,
                          [](const RegistryMirror::MirrorStatistics &mirrorStatistics) noexcept {
                              return mirrorStatistics.expiredCount >= 1;
                          }));
    REQUIRE(getReplicaTexts(*registryMirror)
            == std::vector<std::string>({"site1.dev0002@" + std::to_string(2 + renewalCount)}));
    const RegistryMirror::MirrorStatistics mirrorStatistics = registryMirror->getMirrorStatistics();
    REQUIRE(mirrorStatistics.expiredCount == static_cast<uint64_t>(1));
    REQUIRE(mirrorStatistics.entryCount == static_cast<size_t>(1));
    REQUIRE(mirrorStatistics.synchronised);
    REQUIRE(mirrorStatistics.resyncCount == static_cast<uint64_t>(0));
}
