#ifndef NETCOM_REGISTRY_MIRROR_H
#define NETCOM_REGISTRY_MIRROR_H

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
#include "../../../core/include/RetryPolicy.h"
#include "../../../core/include/RetryReport.h"
#include "../../../message/include/Envelope.h"
#include "../../../patterns/include/RequestClient.h"
#include "../../../patterns/include/RequestHandler.h"
#include "../../../patterns/include/SequenceTracker.h"
#include "../../../patterns/include/SubscriberHandler.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../include/FleetMessages.h"

namespace netcom::RegistryMirror {

/*
 * Counters of a registry mirror, readable from another thread.
 */
struct MirrorStatistics
{
    uint64_t sequence = 0;          // highest registry sequence that the replica applied
    size_t entryCount = 0;          // devices of the replica
    bool synchronised = false;      // the snapshot is complete and the updates apply
    uint64_t snapshotPageCount = 0; // snapshot pages taken
    uint64_t appliedCount = 0;      // updates applied
    uint64_t staleCount = 0;        // updates dropped because the entry was newer
    uint64_t resyncCount = 0;       // resynchronisations after a gap, a silence or a size mismatch
    uint64_t expiredCount = 0;      // entries removed by the mirror after their time to live
};

class RegistryMirror final : public GenericWorker::GenericWorker,
                             public SubscriberHandler::SubscriberHandler,
                             public RequestHandler::RequestHandler
{
public:
    /*
     * The client of the Clone pattern: a replica of the registry or of one prefix of it.
     * It subscribes to the updates first and keeps them, then takes the snapshot page by page over DEALER.
     * The first page waits for the first publication, the heartbeat that the registry sends to a new subscriber.
     * When the last page arrived it applies the kept updates and the new replica replaces the old one.
     * From then on an update applies only when its sequence is above that of its entry.
     * So the order of the pages and the updates does not matter.
     * A gap in the sequence of a device topic starts a resynchronisation: the replica is taken again.
     * A heartbeat silence or a heartbeat whose entry count differs from the replica at its sequence does as well.
     * A registry that restarted counts its sequences from 1 again, which starts a resynchronisation too.
     * Snapshot requests retry with the retry policy of the request client.
     * An exhausted request is reported and the next resynchronisation waits for the backoff.
     * The reconnect of libzmq stays on.
     * As a safety net for a lost removal, the mirror removes an entry whose time to live passed without an update.
     * The replica holds at most the maximum entry count of a registry, more means a lost removal or a broken registry.
     */
    explicit RegistryMirror(Context::Context &context,
                            const Clock::Clock &clock,
                            std::string_view name,
                            const std::string &snapshotEndpoint,
                            const std::string &updateEndpoint,
                            std::string_view prefix,
                            uint32_t seed);
    ~RegistryMirror() final;

    // delete copy constructor and copy assignment operator
    RegistryMirror(const RegistryMirror &) = delete;
    RegistryMirror &operator=(const RegistryMirror &) = delete;

    // delete move constructor and move assignment operator
    RegistryMirror(RegistryMirror &&) = delete;
    RegistryMirror &operator=(RegistryMirror &&) = delete;

public:
    /*
     * Get a copy of the entries of the replica in the order of their device names, read under a lock.
     */
    [[nodiscard]] std::vector<FleetMessages::RegistryEntry> getRegistryEntries() const;

    /*
     * Get a copy of the counters, read under a lock.
     */
    [[nodiscard]] MirrorStatistics getMirrorStatistics() const;

    /*
     * Get the text of the last retry report for the status line, empty before the first one.
     */
    [[nodiscard]] std::string getLastRetryReportText() const;

    /*
     * Keep or apply an update of the registry, or check a heartbeat.
     */
    void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope) final;

    /*
     * Start a resynchronisation after missing updates of a device.
     */
    void onReceivedGap(const std::string &topic, uint64_t firstMissing, uint64_t lastMissing) final;

    /*
     * Take a snapshot page and ask for the next one, or end the snapshot.
     */
    void onReceivedResponse(uint64_t requestId,
                            uint16_t messageType,
                            const std::vector<uint8_t> &body) final;

    /*
     * Keep the report of a snapshot request whose retries are exhausted.
     */
    void onReceivedRetryReport(const RetryReport::RetryReport &retryReport) final;

protected:
    /*
     * Open the SUB of the updates and the request client in the thread of the mirror and start the snapshot.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the sockets.
     */
    void closeSockets() final;

    /*
     * Track the sequence of an update of the SUB or hand a response to the request client.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Start a due resynchronisation, check the heartbeat silence, expire entries and maintain the client.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Forget the pages and the kept updates of an earlier snapshot and start a new one.
     * The replica stays readable until the new one replaces it.
     */
    void startResynchronisation(std::chrono::milliseconds currentTime);

    /*
     * Schedule a resynchronisation, at once after a good replica and after the backoff while snapshots fail.
     */
    void requestResynchronisation(std::chrono::milliseconds currentTime, const std::string &reason);

    /*
     * Ask for the snapshot page that follows the last key, a refused request is a failed snapshot.
     */
    void requestSnapshotPage(std::chrono::milliseconds currentTime);

    /*
     * Take one page of the snapshot and ask for the next one or end the snapshot.
     */
    void onReceivedSnapshotPage(const FleetMessages::SnapshotResponse &snapshotResponse,
                                std::chrono::milliseconds currentTime);

    /*
     * Apply the kept updates to the pages and let the new replica replace the old one.
     */
    void finishSnapshot(std::chrono::milliseconds currentTime);

    /*
     * Check a heartbeat of the registry against the replica.
     */
    void onReceivedHeartbeat(const FleetMessages::RegistryHeartbeat &registryHeartbeat,
                             std::chrono::milliseconds currentTime);

    /*
     * Apply one update to the replica when it is newer than the entry.
     */
    void applyRegistryEntry(const FleetMessages::RegistryEntry &registryEntry);

    /*
     * Set the steady expiry time of an entry of the replica, its time to live and a grace period from now.
     */
    void setExpiryTime(const std::string &deviceName, std::chrono::milliseconds expiryTime);

    /*
     * Forget the steady expiry time of an entry of the replica.
     */
    void clearExpiryTime(const std::string &deviceName);

    /*
     * Remove the entries of the replica whose time to live passed, at most a bounded number at once.
     */
    void expireEntries(std::chrono::milliseconds currentTime);

private:
    const std::string snapshotEndpoint;                          // ROUTER of the registry
    const std::string updateEndpoint;                            // XPUB of the registry
    const std::string prefix;                                    // prefix of the replica
    const uint32_t seed;                                         // seed of the request client
    Socket::Socket updateSocket;                                 // SUB of the updates
    SequenceTracker::SequenceTracker sequenceTracker;            // sequences of the update topics
    std::unique_ptr<RequestClient::RequestClient> requestClient; // DEALER of the snapshots
    RetryPolicy::RetryPolicy retryPolicy; // backoff of the resynchronisations
    size_t updateIndex;                   // reactor index of the SUB
    size_t requestIndex;                  // reactor index of the client
    std::map<std::string, FleetMessages::RegistryEntry> entries; // replica by device name
    std::map<std::string, FleetMessages::RegistryEntry>
        snapshotEntries; // entries of the pages of the snapshot in progress
    std::map<std::string, FleetMessages::RegistryEntry>
        keptUpdates; // newest update of every device that arrived during the snapshot
    std::map<std::string, std::chrono::milliseconds> expiryTimes; // steady expiry time by device name
    std::set<std::pair<std::chrono::milliseconds, std::string>>
        expiryOrder;            // entries of the replica in the order of their expiry times
    std::string lastKey;        // last device name of the pages so far
    uint64_t snapshotSequence;  // highest sequence of the pages so far
    uint64_t replicaSequence;   // highest sequence of the pages and the updates of the replica
    uint64_t liveSequence;      // highest sequence heard on the SUB, heartbeats included
    uint64_t pageRequestId;     // request id of the page in flight
    bool synchronised;          // the replica is complete and the updates apply
    bool snapshotRunning;       // a snapshot is in progress
    bool pageRequested;         // a page request is in flight
    bool subscriptionConfirmed; // a publication arrived since the subscription
    bool resyncDue;             // a resynchronisation waits for its time
    uint32_t busyCount;         // pages refused as busy in a row
    uint32_t resyncAttempt;     // snapshots started since the last complete one
    std::chrono::milliseconds snapshotStartTime; // steady time of the start of the snapshot
    std::chrono::milliseconds nextPageTime;      // steady time of the next page request
    std::chrono::milliseconds nextResyncTime;    // steady time of the next resynchronisation
    std::chrono::milliseconds lastHeardTime;     // steady time of the last update or heartbeat
    mutable std::mutex stateMutex;               // lock of the replica and the counters
    MirrorStatistics mirrorStatistics;           // counters
    std::string lastRetryReportText;             // text of the last retry report
};

} // namespace netcom::RegistryMirror

#endif // NETCOM_REGISTRY_MIRROR_H
