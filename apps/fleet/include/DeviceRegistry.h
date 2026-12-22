#ifndef NETCOM_DEVICE_REGISTRY_H
#define NETCOM_DEVICE_REGISTRY_H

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
#include "../../../patterns/include/Publisher.h"
#include "../../../patterns/include/RouterServer.h"
#include "../../../patterns/include/ServerHandler.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../include/FleetMessages.h"
#include "../include/FleetSettings.h"

namespace netcom::DeviceRegistry {

/*
 * Endpoints and limits of the device registry.
 */
struct DeviceRegistryConfiguration
{
    std::string snapshotEndpoint; // ROUTER of the snapshot pages
    std::string updateEndpoint;   // XPUB of the registry updates
    std::string presenceEndpoint; // PULL of the presence updates of the devices
    size_t maximumEntryCount
        = FleetSettings::MAXIMUM_REGISTRY_ENTRY_COUNT; // most devices of the registry, at most the default
};

/*
 * Counters of the device registry, readable from another thread.
 */
struct RegistryStatistics
{
    uint64_t sequence = 0;       // registry sequence of the last change
    size_t entryCount = 0;       // devices of the registry
    uint64_t presenceCount = 0;  // presence updates received
    uint64_t removedCount = 0;   // entries removed by an OFFLINE update
    uint64_t expiredCount = 0;   // entries removed after their time to live
    uint64_t refusedCount = 0;   // new devices refused at the maximum entry count
    uint64_t malformedCount = 0; // presence updates that could not be decoded
    uint64_t snapshotCount = 0;  // snapshot pages answered
};

class DeviceRegistry final : public GenericWorker::GenericWorker,
                             public ServerHandler::ServerHandler
{
public:
    /*
     * The server of the Clone pattern for the device registry: one sequence numbers every change.
     * Devices send presence updates over PUSH to its PULL, and every change gets the next sequence.
     * A change goes out over XPUB on the topic of the device name, so a subscriber of a site prefix gets its subtree.
     * A client takes pages of the snapshot over ROUTER, each with the sequence at which it was taken.
     * The client then applies the updates whose sequence is above that of its entry.
     * An entry that is not renewed within its time to live is removed and the removal is published as EXPIRED.
     * A heartbeat with the sequence and the entry count goes out every heartbeat period and after a new subscription.
     * A mirror that waits for its first heartbeat knows that its subscription is in place before it takes the snapshot.
     * A new device at the maximum entry count is refused and counted, never an existing one dropped.
     */
    explicit DeviceRegistry(Context::Context &context,
                            const Clock::Clock &clock,
                            std::string_view name,
                            const DeviceRegistryConfiguration &deviceRegistryConfiguration);
    ~DeviceRegistry() final;

    // delete copy constructor and copy assignment operator
    DeviceRegistry(const DeviceRegistry &) = delete;
    DeviceRegistry &operator=(const DeviceRegistry &) = delete;

    // delete move constructor and move assignment operator
    DeviceRegistry(DeviceRegistry &&) = delete;
    DeviceRegistry &operator=(DeviceRegistry &&) = delete;

public:
    /*
     * Get a copy of the counters, read under a lock.
     */
    [[nodiscard]] RegistryStatistics getRegistryStatistics() const;

    /*
     * Get the bound endpoint of the snapshot ROUTER.
     */
    [[nodiscard]] std::string getSnapshotEndpoint() const;

    /*
     * Get the bound endpoint of the update XPUB.
     */
    [[nodiscard]] std::string getUpdateEndpoint() const;

    /*
     * Get the bound endpoint of the presence PULL.
     */
    [[nodiscard]] std::string getPresenceEndpoint() const;

    /*
     * Answer a snapshot request with one page of the entries of its prefix after its key.
     */
    [[nodiscard]] Definitions::MessageStatusType onReceivedRequest(
        const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response) final;

protected:
    /*
     * Open the ROUTER, the XPUB and the PULL in the thread of the registry.
     * The XPUB is verbose, so every new subscription reaches the registry and gets a heartbeat at once.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the sockets.
     */
    void closeSockets() final;

    /*
     * Apply a presence update of the PULL, hand a snapshot request to the server or note a new subscription.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Expire the entries whose time to live passed, send the heartbeat and maintain the server.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Apply one presence update: create, renew or remove the entry and publish the change.
     */
    void applyPresenceUpdate(const FleetMessages::PresenceUpdate &presenceUpdate,
                             std::chrono::milliseconds currentTime);

    /*
     * Give a changed entry the next sequence and publish it on the topic of its device.
     */
    void publishEntry(FleetMessages::RegistryEntry &registryEntry);

    /*
     * Decode one message of the PULL and apply it, a message that is no valid presence update is counted.
     */
    void onReceivedPresence(const std::vector<zmq::message_t> &frames,
                            std::chrono::milliseconds currentTime);

    /*
     * Set the steady expiry time of an entry, both in the table by name and in the expiry order.
     */
    void setExpiryTime(const std::string &deviceName, std::chrono::milliseconds expiryTime);

    /*
     * Forget the steady expiry time of an entry.
     */
    void clearExpiryTime(const std::string &deviceName);

    /*
     * Remove the entries whose time to live passed in the order of their expiry, at most a bounded number at once.
     */
    void expireEntries(std::chrono::milliseconds currentTime);

    /*
     * Publish the heartbeat with the sequence and the entry count.
     */
    void publishHeartbeat();

private:
    const DeviceRegistryConfiguration deviceRegistryConfiguration; // endpoints and limits
    std::unique_ptr<RouterServer::RouterServer> snapshotServer;    // ROUTER of the snapshots
    std::unique_ptr<Publisher::Publisher> updatePublisher;         // XPUB of the updates
    Socket::Socket presenceSocket;                                 // PULL of the devices
    size_t snapshotIndex;                                          // reactor index of the ROUTER
    size_t updateIndex;                                            // reactor index of the XPUB
    size_t presenceIndex;                                          // reactor index of the PULL
    std::map<std::string, FleetMessages::RegistryEntry> entries;   // entries by device name
    std::map<std::string, std::chrono::milliseconds> expiryTimes; // steady expiry time by device name
    std::set<std::pair<std::chrono::milliseconds, std::string>>
        expiryOrder;                              // entries in the order of their expiry times
    uint64_t sequence;                            // registry sequence of the last change
    std::chrono::milliseconds nextHeartbeatTime;  // steady time of the next heartbeat
    std::chrono::milliseconds nextRefusalLogTime; // steady time of the next warning of a refusal
    mutable std::mutex statisticsMutex;           // lock of the counters and endpoints
    RegistryStatistics registryStatistics;        // counters
    std::string boundSnapshotEndpoint;            // bound endpoint of the ROUTER
    std::string boundUpdateEndpoint;              // bound endpoint of the XPUB
    std::string boundPresenceEndpoint;            // bound endpoint of the PULL
};

} // namespace netcom::DeviceRegistry

#endif // NETCOM_DEVICE_REGISTRY_H
