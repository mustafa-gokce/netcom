#ifndef NETCOM_DEVICE_FLEET_H
#define NETCOM_DEVICE_FLEET_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../core/include/Definitions.h"
#include "../../../core/include/RetryPolicy.h"
#include "../../../core/include/RetryReport.h"
#include "../../../patterns/include/RequestClient.h"
#include "../../../patterns/include/RequestHandler.h"
#include "../../../patterns/include/RouterServer.h"
#include "../../../patterns/include/ServerHandler.h"
#include "../../../patterns/include/ShardMap.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/FirmwareDownloader.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetMessages.h"
#include "../include/FleetSettings.h"

namespace netcom::DeviceFleet {

/*
 * Configuration of a simulated fleet: its devices, its sensors, its randomness and the endpoints of its paths.
 */
struct DeviceFleetConfiguration
{
    size_t firstSiteNumber = 1;                           // number of the first site
    size_t siteCount = FleetSettings::DEFAULT_SITE_COUNT; // sites that the devices spread over
    size_t firstDeviceNumber = 1;                         // number of the first device of a site
    size_t deviceCount = FleetSettings::DEFAULT_DEVICE_COUNT; // devices of the process
    size_t sensorCount = FleetSettings::DEFAULT_SENSOR_COUNT; // sensors of every device
    uint32_t sampleRate = FleetSettings::DEFAULT_SAMPLE_RATE; // samples per second of every sensor
    uint32_t seed = 1; // seed of the jitter, bursts and dropouts
    uint32_t burstChancePerMille
        = FleetSettings::BURST_CHANCE_PER_MILLE; // chance of a burst per device and second
    uint32_t dropoutChancePerMille
        = FleetSettings::DROPOUT_CHANCE_PER_MILLE; // chance of a dropout per device and second
    std::vector<std::string>
        liveEndpoints; // ingest XSUB of every proxy node that a live PUB connects to, a device uses one by shard
    std::string
        liveBindEndpoint; // endpoint that the live PUB binds as well, only with one proxy node, empty for none
    std::vector<std::string>
        durableEndpoints;         // durable PULL of every proxy node, empty for no durable path
    std::string presenceEndpoint; // presence PULL of the registry, empty for none
    std::string commandEndpoint;  // endpoint that the command ROUTER binds, empty for none
    std::string rolloutEndpoint;  // ROUTER of the rollout server, empty for none
    std::string announceEndpoint; // public XPUB of the proxy for the manifests, empty for none
    FleetDefinitions::BatchLayoutType batchLayoutType
        = FleetDefinitions::BatchLayoutType::COLUMN; // layout of the durable batches
    FleetDefinitions::NumberType numberType = FleetDefinitions::NumberType::
        UNKNOWN; // number type of the columns, UNKNOWN for that of each sensor
    std::string firmwareVersion = "1.0.0"; // firmware version that every device starts with
    std::string keyDirectory; // key files of every device for the secured mode, empty for plain sockets
    std::string serverPublicKey; // Z85 public key of the proxy for the secured mode
};

/*
 * Get the reason why a configuration can not run, empty for a valid configuration.
 * The counts must lie inside the fleet settings and every device name must exist.
 * Every proxy node needs a live and a durable endpoint where the paths exist, a bind endpoint allows one node only.
 * A forced integer number type must hold the range of every sensor, the secured mode allows the maximum secured devices.
 */
[[nodiscard]] std::string getConfigurationErrorText(
    const DeviceFleetConfiguration &deviceFleetConfiguration);

/*
 * State of one simulated device.
 */
struct SimulatedDevice
{
    std::string deviceName;  // name of the device, the prefix of its topics
    size_t shardIndex = 0;   // index of the proxy node of the device
    uint32_t sampleRate = 0; // samples per second of every sensor, changed by a command
    std::chrono::milliseconds nextSampleTime
        = std::chrono::milliseconds::zero(); // steady time of the next sample round
    std::chrono::milliseconds burstEndTime
        = std::chrono::milliseconds::zero(); // steady time at which a burst ends
    std::chrono::milliseconds dropoutEndTime
        = std::chrono::milliseconds::zero(); // steady time at which a dropout ends
    std::chrono::milliseconds nextBatchTime
        = std::chrono::milliseconds::zero(); // steady time of the next durable batch
    std::chrono::milliseconds nextPresenceTime
        = std::chrono::milliseconds::zero();              // steady time of the next presence update
    std::vector<FleetMessages::SampleValue> batchSamples; // samples that wait for the next batch
    uint64_t batchSequence = 0;  // sequence of the last batch of the device
    std::string firmwareVersion; // firmware version that the device runs
    std::vector<int64_t>
        sensorSteps; // value of every sensor in steps of its resolution, so the walk is exact
    std::vector<uint64_t> topicSequences; // sequence of the last sample of every sensor topic
    uint64_t presenceSequence = 0;        // sequence of the last presence update of the device
    size_t pendingBatchCount = 0;         // batches of the device that wait for the durable path
    std::chrono::milliseconds nextStatusTime
        = std::chrono::milliseconds::zero(); // steady time of the next IDLE rollout status
};

/*
 * Durable batch that waits for the PUSH socket of its proxy node.
 */
struct PendingBatch
{
    std::string deviceName;             // name of the device of the batch
    size_t deviceIndex = 0;             // index of the device of the batch
    uint64_t batchSequence = 0;         // batch sequence of the device
    std::vector<uint8_t> envelopeBytes; // envelope of the batch
    uint32_t attemptCount = 0;          // sends that the socket refused
    std::chrono::milliseconds firstAttemptTime
        = std::chrono::milliseconds::zero(); // steady time of the first send
    std::chrono::milliseconds nextAttemptTime
        = std::chrono::milliseconds::zero(); // steady time of the next send
};

/*
 * Rollout state of a device that received a manifest, kept between rollouts.
 */
struct DeviceRollout
{
    std::unique_ptr<FirmwareDownloader::FirmwareDownloader>
        firmwareDownloader; // download of the device, it knows the last rollout of the device
    std::vector<uint32_t>
        unsentChunkIndexes; // chunks in flight for the downloader that wait for room in the client
    std::set<uint64_t> requestIds; // rollout requests of the device in flight
    uint32_t busyAttemptCount = 0; // BUSY answers since the last chunk
    std::chrono::milliseconds nextRequestTime
        = std::chrono::milliseconds::zero(); // steady time before which the device waits after BUSY
    bool finalStatusSent = false;            // ACTIVATED or FAILED status went out
};

/*
 * Rollout request of a device in flight.
 */
struct RolloutRequest
{
    size_t deviceIndex = 0;  // index of the device of the request
    uint32_t chunkIndex = 0; // chunk of a chunk request
    FleetDefinitions::FleetMessageType fleetMessageType
        = FleetDefinitions::FleetMessageType::UNKNOWN; // CHUNK_REQUEST or ROLLOUT_STATUS
    bool finalStatus = false;                          // status reports the end of a download
    std::chrono::milliseconds sentTime
        = std::chrono::milliseconds::zero(); // steady time of the first send
};

class DeviceFleet final : public GenericWorker::GenericWorker,
                          public ServerHandler::ServerHandler,
                          public RequestHandler::RequestHandler
{
public:
    /*
     * Thousands of simulated devices in one thread: devices are topics on one PUB and one PUSH per proxy node.
     * Every device samples its sensors at its rate with seeded jitter, bursts and dropouts.
     * So the same seed gives the same stream on every run and platform.
     * Samples go on the live path at once, stamped with the wall clock, and on the durable path in batches.
     * A durable batch is the device name frame and the envelope frame, as every sender of the durable path sends it.
     * A durable batch that the PUSH refuses waits for the retry policy, sent with dontwait and never blocking.
     * A batch whose retries are exhausted is given up, counted and reported with a retry report.
     * A device renews its presence with the registry and says OFFLINE when the fleet stops.
     * The command ROUTER changes the rate of a device, the rollout path fetches firmware images over DEALER.
     * In the secured mode every device has its own PUB and CURVE key, up to the maximum secured devices.
     */
    explicit DeviceFleet(Context::Context &context,
                         const Clock::Clock &clock,
                         std::string_view name,
                         const DeviceFleetConfiguration &deviceFleetConfiguration);
    ~DeviceFleet() final;

    // delete copy constructor and copy assignment operator
    DeviceFleet(const DeviceFleet &) = delete;
    DeviceFleet &operator=(const DeviceFleet &) = delete;

    // delete move constructor and move assignment operator
    DeviceFleet(DeviceFleet &&) = delete;
    DeviceFleet &operator=(DeviceFleet &&) = delete;

public:
    /*
     * Start a dropout of a device for a duration from another thread, the fleet applies it in its thread.
     * A device in a dropout sends nothing, its rollout transfer stops and resumes after the dropout.
     */
    void requestDropout(const std::string &deviceName, std::chrono::milliseconds duration);

    /*
     * Get the names of the devices in the order of their sites and numbers.
     */
    [[nodiscard]] std::vector<std::string> getDeviceNames() const;

    /*
     * Get the samples per second of a device, 0 for an unknown device, read under a lock.
     */
    [[nodiscard]] uint32_t getSampleRate(const std::string &deviceName) const;

    /*
     * Get the firmware version that a device runs, empty for an unknown device, read under a lock.
     */
    [[nodiscard]] std::string getFirmwareVersion(const std::string &deviceName) const;

    /*
     * Get the rollout state of a device, UNKNOWN for an unknown device, read under a lock.
     */
    [[nodiscard]] FleetDefinitions::RolloutStateType getRolloutStateType(
        const std::string &deviceName) const;

    /*
     * Get the number of samples published on the live path.
     */
    [[nodiscard]] uint64_t getSampleCount() const;

    /*
     * Get the number of durable batches that a proxy node took.
     */
    [[nodiscard]] uint64_t getBatchCount() const;

    /*
     * Get the number of durable batches that were given up after their retries.
     */
    [[nodiscard]] uint64_t getGivenUpBatchCount() const;

    /*
     * Get the number of commands that the devices answered.
     */
    [[nodiscard]] uint64_t getCommandCount() const;

    /*
     * Get the number of devices in a dropout.
     */
    [[nodiscard]] size_t getDropoutCount() const;

    /*
     * Get the text of the last retry report, empty before the first one.
     */
    [[nodiscard]] std::string getLastRetryReportText() const;

    /*
     * Get the bound endpoint of the command channel, empty without one.
     */
    [[nodiscard]] std::string getCommandEndpoint() const;

    /*
     * Get the bound endpoint of the live PUB, empty without a bind endpoint.
     */
    [[nodiscard]] std::string getLiveEndpoint() const;

    /*
     * Listen for a command of the command channel and answer it with the state of the device.
     */
    [[nodiscard]] Definitions::MessageStatusType onReceivedRequest(
        const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response) final;

    /*
     * Listen for a manifest or a chunk of the rollout server and hand it to the downloader of its device.
     */
    void onReceivedResponse(uint64_t requestId,
                            uint16_t messageType,
                            const std::vector<uint8_t> &body) final;

    /*
     * Listen for a rollout request whose retries are exhausted and fail the download of its device.
     */
    void onReceivedRetryReport(const RetryReport::RetryReport &retryReport) final;

protected:
    /*
     * Open the live, durable, presence, command and rollout sockets in the thread of the fleet.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Say OFFLINE for every device and close the sockets.
     */
    void closeSockets() final;

    /*
     * Hand a message of the command channel, the rollout client or the manifest subscriber to its owner.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Sample every device that is due, send the due batches and presence updates and retry the refused batches.
     * Start and end bursts and dropouts and drive the rollout downloads.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Check the configuration and create its devices with their shards, their sensors and their maps.
     * An invalid configuration creates no device and keeps the reason for the start.
     */
    void createDevices();

    /*
     * Open the live PUB and the durable PUSH of every proxy node, or of every device in the secured mode.
     */
    [[nodiscard]] bool openDataSockets();

    /*
     * Open the presence PUSH, the command ROUTER, the rollout DEALER and the manifest SUB that are configured.
     */
    [[nodiscard]] bool openControlSockets(Reactor::Reactor &reactor);

    /*
     * Get the CURVE client options of a device from its key file and the public key of the proxy.
     */
    [[nodiscard]] bool getSecuredSocketOptions(const std::string &deviceName,
                                               const std::string &serverPublicKey,
                                               SocketOptions::SocketOptions &socketOptions) const;

    /*
     * Get the sample period of a device at a time, with its burst and a seeded jitter of the period.
     */
    [[nodiscard]] std::chrono::milliseconds getSamplePeriod(const SimulatedDevice &simulatedDevice,
                                                            std::chrono::milliseconds dueTime);

    /*
     * Get a time spread evenly over a period after a start, so that the devices do not act at once.
     */
    [[nodiscard]] std::chrono::milliseconds getSpreadTime(std::chrono::milliseconds startTime,
                                                          std::chrono::milliseconds period);

    /*
     * Publish one sample round of a device on the live path and keep the samples for its batch.
     * A round of a device whose dropout passed ends the dropout first.
     */
    void sampleDevice(size_t deviceIndex,
                      std::chrono::milliseconds dueTime,
                      std::chrono::milliseconds currentTime,
                      std::chrono::milliseconds currentWallTime);

    /*
     * Publish one sample on the live PUB of its device with the sequence of its topic.
     */
    void sendSample(size_t deviceIndex,
                    size_t sensorIndex,
                    const FleetMessages::SampleValue &sampleValue,
                    std::chrono::milliseconds currentTime);

    /*
     * Build the batch of a device in its layout and queue it for its proxy node.
     * A device with the maximum pending batches gives the new batch up at once.
     */
    void queueBatch(size_t deviceIndex, std::chrono::milliseconds currentTime);

    /*
     * Send the queued batches whose time came, a refused send waits for the retry policy.
     */
    void sendPendingBatches(std::chrono::milliseconds currentTime);

    /*
     * Count a batch as given up, keep its retry report and warn at most once a second.
     */
    void giveUpBatch(const PendingBatch &pendingBatch,
                     Definitions::RequestStatusType requestStatusType,
                     std::chrono::milliseconds currentTime);

    /*
     * Send the presence update of a device.
     */
    void sendPresence(size_t deviceIndex,
                      FleetDefinitions::PresenceStateType presenceStateType,
                      std::chrono::milliseconds currentTime);

    /*
     * Send the presence updates whose time came and set the next renewal of each device.
     */
    void sendDuePresence(std::chrono::milliseconds currentTime);

    /*
     * Start the dropouts that another thread asked for.
     */
    void updateBurstsAndDropouts(std::chrono::milliseconds currentTime);

    /*
     * Silence a device until the end of a dropout and stop its rollout transfer.
     */
    void startDropout(size_t deviceIndex,
                      std::chrono::milliseconds startTime,
                      std::chrono::milliseconds duration);

    /*
     * Bring a device back after its dropout with a presence update and its schedules.
     */
    void endDropout(size_t deviceIndex, std::chrono::milliseconds currentTime);

    /*
     * Hand a manifest of the announcement SUB to every device of its site.
     */
    void onReceivedAnnouncement(std::vector<zmq::message_t> &frames,
                                std::chrono::milliseconds currentTime);

    /*
     * Start the download of a device from a manifest, a manifest of an older or the same rollout is ignored.
     */
    void takeManifest(size_t deviceIndex,
                      const FleetMessages::Manifest &manifest,
                      std::chrono::milliseconds currentTime);

    /*
     * Send the chunk requests and the final statuses that the downloaders want, within the room of the client.
     */
    void driveDownloads(std::chrono::milliseconds currentTime);

    /*
     * Send the chunk requests or the final status of one device that is not in a dropout or a backoff.
     */
    void driveDownload(size_t deviceIndex, std::chrono::milliseconds currentTime);

    /*
     * Send the request of one chunk with the confirmed count of the device, get false when the client refused it.
     */
    [[nodiscard]] bool sendChunkRequest(size_t deviceIndex,
                                        uint32_t chunkIndex,
                                        std::chrono::milliseconds currentTime);

    /*
     * Send a rollout request of a device and remember it, get false when the client refused it.
     */
    [[nodiscard]] bool sendRolloutRequest(size_t deviceIndex,
                                          const RolloutRequest &rolloutRequest,
                                          const std::vector<uint8_t> &body);

    /*
     * Send the IDLE statuses whose time came, so that a device that missed an announcement still takes part.
     */
    void sendDueStatuses(std::chrono::milliseconds currentTime);

    /*
     * Forget the IDLE statuses that stayed unanswered, the next status replaces them without a retry.
     */
    void cancelLateStatuses(std::chrono::milliseconds currentTime);

    /*
     * Listen for a refusal of the rollout server: BUSY waits for the backoff, another refusal fails the download.
     */
    void onReceivedRolloutRefusal(const RolloutRequest &rolloutRequest,
                                  const std::vector<uint8_t> &body,
                                  std::chrono::milliseconds currentTime);

    /*
     * Fail the download of a device with a detail and forget its requests.
     */
    void failDownload(size_t deviceIndex,
                      const std::string &detail,
                      std::chrono::milliseconds currentTime);

    /*
     * Forget the rollout requests of a device in flight, their late answers are dropped.
     */
    void cancelRolloutRequests(size_t deviceIndex);

    /*
     * Copy the rollout state and the firmware of a device for the other threads, an activation renews its presence.
     */
    void updateRolloutState(size_t deviceIndex, std::chrono::milliseconds currentTime);

    /*
     * Warn about a refused send at most once a second with the number of the refusals in between.
     */
    void warnRefusedSend(const std::string &warningMessage, std::chrono::milliseconds currentTime);

private:
    const DeviceFleetConfiguration deviceFleetConfiguration; // devices, randomness and endpoints
    std::mt19937 generator; // generator of the samples, the jitter, the bursts and the dropouts
    std::mt19937 spreadGenerator;                  // generator of the presence and status spread
    std::vector<SimulatedDevice> simulatedDevices; // devices in the order of their names
    std::map<std::string, size_t>
        deviceIndexes; // index of every device by name, fixed after the constructor
    std::map<std::string, std::pair<size_t, size_t>>
        siteDeviceRanges;               // first index and count of the devices of every site
    ShardMap::ShardMap shardMap;        // proxy node of every device prefix
    size_t nodeCount;                   // proxy nodes of the live and durable paths
    std::string configurationErrorText; // reason of an invalid configuration, empty when valid
    std::set<std::pair<std::chrono::milliseconds, size_t>>
        sampleTimes; // next sample round of every device by time
    std::set<std::pair<std::chrono::milliseconds, size_t>>
        presenceTimes; // next presence renewal of every device by time
    std::set<std::pair<std::chrono::milliseconds, size_t>>
        statusTimes; // next IDLE rollout status of every device by time
    std::vector<std::unique_ptr<Socket::Socket>>
        liveSockets; // one PUB per proxy node, or one per device in the secured mode
    std::vector<std::unique_ptr<Socket::Socket>>
        durableSockets; // one PUSH per proxy node, or one per device in the secured mode
    std::vector<std::deque<PendingBatch>> pendingBatches; // batches that wait, per durable socket
    std::unique_ptr<Socket::Socket> presenceSocket;       // PUSH to the registry
    std::unique_ptr<RouterServer::RouterServer> commandServer;   // ROUTER of the command channel
    std::unique_ptr<RequestClient::RequestClient> rolloutClient; // DEALER to the rollout server
    std::unique_ptr<Socket::Socket> announceSocket; // SUB of the manifests of the sites
    std::map<size_t, DeviceRollout>
        deviceRollouts;                    // rollout state of every device that took a manifest
    std::set<size_t> activeRolloutIndexes; // devices whose download runs or must report its end
    std::map<uint64_t, RolloutRequest> rolloutRequests; // device of every rollout request in flight
    RetryPolicy::RetryPolicy retryPolicy;               // backoff of the refused batches
    RetryPolicy::RetryPolicy rolloutRetryPolicy; // backoff of a device that the server keeps BUSY
    size_t commandIndex;                         // reactor index of the command channel
    size_t rolloutIndex;                         // reactor index of the rollout client
    size_t announceIndex;                        // reactor index of the manifest subscriber
    std::chrono::milliseconds lastBatchWarningTime; // steady time of the last given up warning
    uint64_t suppressedBatchWarningCount;           // given up batches since that warning
    std::chrono::milliseconds lastSendWarningTime;  // steady time of the last refused send warning
    uint64_t suppressedSendWarningCount;            // refused sends since that warning
    mutable std::mutex stateMutex;                  // lock of the state that other threads read
    std::vector<std::pair<size_t, std::chrono::milliseconds>>
        requestedDropouts;                     // device index and duration of the asked dropouts
    std::vector<uint32_t> sampleRates;         // rate of every device for other threads
    std::vector<std::string> firmwareVersions; // firmware of every device for other threads
    std::vector<FleetDefinitions::RolloutStateType>
        rolloutStateTypes;                   // rollout state of every device for other threads
    std::string lastRetryReportText;         // text of the last retry report
    std::string boundCommandEndpoint;        // bound endpoint of the command channel
    std::string boundLiveEndpoint;           // bound endpoint of the live PUB in the bind mode
    std::atomic<uint64_t> sampleCount;       // samples published
    std::atomic<uint64_t> batchCount;        // batches that a node took
    std::atomic<uint64_t> givenUpBatchCount; // batches given up after their retries
    std::atomic<uint64_t> commandCount;      // commands answered
    std::atomic<size_t> dropoutCount;        // devices in a dropout
};

class DeviceCommandClient final : public RequestHandler::RequestHandler
{
public:
    /*
     * Client of the command channel of a running fleet, used by the control command of netcom_fleet_devices.
     * It sends one device command over a RequestClient and waits for its outcome in the calling thread.
     * An unanswered command goes out again with the same request id, bounded by the retry policy of Settings.
     * The wait ends with the answer, the refusal of the fleet, the retry report or a stop of the process.
     */
    explicit DeviceCommandClient(Context::Context &context,
                                 const Clock::Clock &clock,
                                 const std::string &commandEndpoint,
                                 uint32_t seed);
    ~DeviceCommandClient() final;

    // delete copy constructor and copy assignment operator
    DeviceCommandClient(const DeviceCommandClient &) = delete;
    DeviceCommandClient &operator=(const DeviceCommandClient &) = delete;

    // delete move constructor and move assignment operator
    DeviceCommandClient(DeviceCommandClient &&) = delete;
    DeviceCommandClient &operator=(DeviceCommandClient &&) = delete;

public:
    /*
     * Open the socket in the calling thread and connect it to the command endpoint, get CONNECTED or the failure.
     */
    [[nodiscard]] Definitions::SocketStatusType open();

    /*
     * Send a device command and wait for its outcome.
     * Get ANSWERED with the body of the response, REJECTED for a refusal and EXHAUSTED after the retries.
     * A stop of the process ends the wait with CANCELLED.
     */
    [[nodiscard]] Definitions::RequestStatusType sendDeviceCommand(
        const FleetMessages::DeviceCommandRequest &deviceCommandRequest,
        std::vector<uint8_t> &commandResponseBody);

    /*
     * Close the socket.
     */
    void close();

    /*
     * Get the status with which the fleet refused the last command, UNKNOWN without a refusal.
     */
    [[nodiscard]] Definitions::MessageStatusType getRefusedMessageStatusType() const;

    /*
     * Get the text of the retry report of the last command, empty without one.
     */
    [[nodiscard]] std::string getRetryReportText() const;

    /*
     * Listen for the answer of the fleet or its refusal.
     */
    void onReceivedResponse(uint64_t receivedRequestId,
                            uint16_t messageType,
                            const std::vector<uint8_t> &body) final;

    /*
     * Listen for the report of a command whose retries are exhausted.
     */
    void onReceivedRetryReport(const RetryReport::RetryReport &retryReport) final;

private:
    const Clock::Clock &clock;                        // reference for clock
    RequestClient::RequestClient requestClient;       // DEALER to the command channel
    uint64_t requestId;                               // request id of the command in flight
    Definitions::RequestStatusType requestStatusType; // outcome of the command, UNKNOWN while it waits
    std::vector<uint8_t> responseBody;                // body of the answer
    Definitions::MessageStatusType refusedMessageStatusType; // status of a refusal of the fleet
    std::string retryReportText;                             // text of the retry report
};

} // namespace netcom::DeviceFleet

#endif // NETCOM_DEVICE_FLEET_H
