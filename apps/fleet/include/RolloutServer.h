#ifndef NETCOM_ROLLOUT_SERVER_H
#define NETCOM_ROLLOUT_SERVER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../patterns/include/ServerHandler.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetMessages.h"
#include "../include/FleetSettings.h"
#include "../include/RolloutPlan.h"

namespace netcom::RolloutServer {

/*
 * Choices of a rollout.
 */
struct RolloutConfiguration
{
    std::string rolloutEndpoint;  // ROUTER that the devices fetch from
    std::string announceEndpoint; // ingest XSUB of the proxy for the manifests, empty for none
    uint64_t rolloutId = 1;       // id of the rollout
    std::string version;          // firmware version of the image
    std::string planText;         // waves of the plan
    uint32_t haltPercent = FleetSettings::DEFAULT_HALT_PERCENT; // failed percent of a wave that halts
    size_t maximumConcurrentTransfers
        = FleetSettings::MAXIMUM_CONCURRENT_TRANSFERS;  // devices that download at once
    size_t creditWindow = FleetSettings::CREDIT_WINDOW; // chunks of a device in flight
    std::chrono::milliseconds transferIdleTimeout
        = FleetSettings::TRANSFER_IDLE_TIMEOUT_MSEC; // silence that frees a transfer slot
    std::chrono::milliseconds waveTimeout = FleetSettings::
        WAVE_TIMEOUT_MSEC; // time after which the silent devices of a wave count as failed
    SocketOptions::SocketOptions rolloutSocketOptions; // CURVE server and ZAP domain of the ROUTER
};

/*
 * Report of one wave.
 */
struct WaveReport
{
    std::string name;        // name of the wave
    size_t deviceCount = 0;  // devices of the wave that reported
    size_t updatedCount = 0; // devices that activated the image
    size_t resumedCount = 0; // updated devices that resumed at least once
    size_t failedCount = 0;  // devices that failed or stayed silent
    uint64_t byteCount = 0;  // chunk bytes sent to the wave
    std::chrono::milliseconds duration = std::chrono::milliseconds::zero(); // time of the wave
    bool halted = false;   // the wave halted the rollout
    bool complete = false; // every device of the wave ended
};

/*
 * Counters of the rollout server, readable from another thread.
 */
struct RolloutStatistics
{
    size_t transferCount = 0;   // transfers that hold a slot
    uint64_t chunkCount = 0;    // chunks sent
    uint64_t byteCount = 0;     // chunk bytes sent
    uint64_t busyCount = 0;     // chunk requests refused with BUSY for want of a slot
    uint64_t creditCount = 0;   // chunk requests refused beyond the credit window
    uint64_t staleCount = 0;    // requests of another rollout or of a closed wave
    uint64_t releasedCount = 0; // slots freed after the idle timeout
    uint64_t manifestCount = 0; // manifests sent in answers and announcements
};

class RolloutServer final : public GenericWorker::GenericWorker, public ServerHandler::ServerHandler
{
public:
    /*
     * The rollout server in the FileMQ shape: a manifest announced on the live path, every transfer over ROUTER.
     * Waves open in the order of the plan.
     * A device of an open wave that reports IDLE gets the manifest, so a device that missed the announcement joins.
     * A transfer holds one of the bounded slots from its first chunk request to its ACTIVATED or FAILED status.
     * A request without a free slot gets BUSY and the device retries with its backoff.
     * A slot silent for the idle timeout is freed, so a vanished device never holds the fleet.
     * A chunk request carries the confirmed count of its device, the credit grant.
     * A chunk outside the credit window after it is refused and counted.
     * A request below the highest chunk served is a resume.
     * A wave ends when every device of its sites that reported has ended.
     * It waits two status periods after it opened, so every device that runs has reported once.
     * At the wave timeout it ends as well, and its silent devices count as failed.
     * When its failed devices pass the halt percent the rollout halts and the next waves never open.
     * A device that already runs the version of the image counts as updated.
     * With ZAP the User-Id of a request must be the device that it names.
     * The ROUTER answers every request at once without the per-peer limit of RouterServer.
     * One devices process shares one DEALER, the slots and the credit window bound the work instead.
     */
    explicit RolloutServer(Context::Context &context,
                           const Clock::Clock &clock,
                           std::string_view name,
                           const RolloutConfiguration &rolloutConfiguration,
                           const std::vector<uint8_t> &image);
    ~RolloutServer() final;

    // delete copy constructor and copy assignment operator
    RolloutServer(const RolloutServer &) = delete;
    RolloutServer &operator=(const RolloutServer &) = delete;

    // delete move constructor and move assignment operator
    RolloutServer(RolloutServer &&) = delete;
    RolloutServer &operator=(RolloutServer &&) = delete;

public:
    /*
     * Get a copy of the reports of the waves that opened, read under a lock.
     */
    [[nodiscard]] std::vector<WaveReport> getWaveReports() const;

    /*
     * Get a copy of the counters, read under a lock.
     */
    [[nodiscard]] RolloutStatistics getRolloutStatistics() const;

    /*
     * Get whether every wave ended without a halt.
     */
    [[nodiscard]] bool getComplete() const;

    /*
     * Get whether a wave halted the rollout.
     */
    [[nodiscard]] bool getHalted() const;

    /*
     * Get the bound endpoint of the ROUTER.
     */
    [[nodiscard]] std::string getRolloutEndpoint() const;

    /*
     * Answer a rollout status or a chunk request of a device.
     */
    [[nodiscard]] Definitions::MessageStatusType onReceivedRequest(
        const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response) final;

protected:
    /*
     * Hash the image, check the plan, bind the ROUTER and connect the announcement PUB in the thread of the server.
     * A plan that does not parse or an image that does not fit a manifest fails the start.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the sockets.
     */
    void closeSockets() final;

    /*
     * Hand a request to the server.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Free idle slots, end and open waves, apply the halt rule and announce the manifest of the open wave.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Answer a rollout status with the manifest when its device may start, or with the view of the server.
     */
    [[nodiscard]] Definitions::MessageStatusType handleRolloutStatus(
        const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response);

    /*
     * Answer a chunk request inside the credit window of a device with a slot, or refuse it.
     */
    [[nodiscard]] Definitions::MessageStatusType handleChunkRequest(
        const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response);

    /*
     * Get whether the ZAP User-Id of a request may speak for a device, any peer may without ZAP.
     */
    [[nodiscard]] bool getUserIdAllowed(const std::string &userId, const std::string &deviceName);

    /*
     * Get the wave of the site of a device, false for a device outside the plan.
     */
    [[nodiscard]] bool getDeviceWaveIndex(const std::string &deviceName, size_t &waveIndex) const;

    /*
     * Get the state of a device that the server answers with, HALTED for a wave that never opens.
     */
    [[nodiscard]] FleetDefinitions::RolloutStateType getServerStateType(
        const std::string &deviceName, size_t waveIndex) const;

    /*
     * Get the response envelope of a message with the request id of its request.
     */
    [[nodiscard]] std::vector<uint8_t> getResponse(
        FleetDefinitions::FleetMessageType fleetMessageType,
        uint64_t requestId,
        const std::vector<uint8_t> &body) const;

    /*
     * Send a response envelope or an error response to a peer, never waiting.
     */
    void sendResponse(const std::vector<uint8_t> &routingId,
                      bool delimited,
                      Definitions::MessageStatusType messageStatusType,
                      uint64_t requestId,
                      const std::vector<uint8_t> &response);

    /*
     * Open a wave: its report starts and its manifest is announced at once.
     */
    void openWave(size_t waveIndex, std::chrono::milliseconds currentTime);

    /*
     * End the open wave, count its silent devices as failed after a timeout and apply the halt rule.
     */
    void endWave(bool timedOut, std::chrono::milliseconds currentTime);

    /*
     * Count the devices of the open wave into its report, get whether every one of them ended.
     */
    [[nodiscard]] bool countOpenWave(std::chrono::milliseconds currentTime);

    /*
     * Publish the manifest on the rollout topic of every site of the open wave.
     */
    void announceManifest();

    /*
     * Free the slots that were silent for the idle timeout.
     */
    void releaseIdleSlots(std::chrono::milliseconds currentTime);

private:
    const RolloutConfiguration rolloutConfiguration;   // choices of the rollout
    const std::vector<uint8_t> image;                  // image of the rollout
    RolloutPlan::RolloutPlan rolloutPlan;              // waves and the halt rule
    std::unique_ptr<FleetMessages::Manifest> manifest; // manifest of the image
    Socket::Socket routerSocket;                       // ROUTER of the transfers
    Socket::Socket announceSocket;                     // PUB of the manifests
    size_t routerIndex;                                // reactor index of the ROUTER
    size_t openWaveIndex;                    // wave that is open, or the first that never opens
    bool waveOpen;                           // a wave is open, false after a halt or the last wave
    std::chrono::milliseconds waveStartTime; // steady time at which the wave opened
    std::chrono::milliseconds nextAnnounceTime; // steady time of the next announcement
    std::map<std::string, FleetDefinitions::RolloutStateType>
        deviceStates; // last state of every device of the plan that reported
    std::map<std::string, std::chrono::milliseconds>
        transferSlots; // last request time of every slot holder
    std::map<std::string, uint32_t>
        servedChunkCounts;                // one past the highest chunk served to every device
    std::set<std::string> resumedDevices; // devices that resumed after a dropout
    std::map<std::string, uint64_t>
        announceSequences;               // sequence of the last announcement of every topic
    mutable std::mutex reportMutex;      // lock of the reports, the counters and the flags
    std::vector<WaveReport> waveReports; // reports of the waves that opened
    RolloutStatistics rolloutStatistics; // counters
    bool complete;                       // every wave ended
    bool halted;                         // a wave halted the rollout
    std::string boundRolloutEndpoint;    // bound endpoint of the ROUTER
};

} // namespace netcom::RolloutServer

#endif // NETCOM_ROLLOUT_SERVER_H
