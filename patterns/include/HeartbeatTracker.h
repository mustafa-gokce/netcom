#ifndef NETCOM_HEARTBEAT_TRACKER_H
#define NETCOM_HEARTBEAT_TRACKER_H

#include <chrono>
#include <cstddef>
#include <map>
#include <string>
#include <vector>

#include "../../core/include/Settings.h"

namespace netcom::HeartbeatTracker {

class HeartbeatTracker final
{
public:
    /*
     * Pure liveness of peers by the time they were last heard from, the Paranoid Pirate check.
     * It sits next to the ZMTP heartbeats, which keep the connection honest but not the peer table.
     * A negative heartbeat timeout becomes zero.
     */
    HeartbeatTracker();
    explicit HeartbeatTracker(std::chrono::milliseconds heartbeatTimeout);
    ~HeartbeatTracker();

    // delete copy constructor and copy assignment operator
    HeartbeatTracker(const HeartbeatTracker &) = delete;
    HeartbeatTracker &operator=(const HeartbeatTracker &) = delete;

    // delete move constructor and move assignment operator
    HeartbeatTracker(HeartbeatTracker &&) = delete;
    HeartbeatTracker &operator=(HeartbeatTracker &&) = delete;

public:
    /*
     * Note that a peer was heard from, a heartbeat or any other message.
     */
    void setSeen(const std::string &peerName, std::chrono::milliseconds currentTime);

    /*
     * Forget a peer.
     */
    void removePeer(const std::string &peerName);

    /*
     * Get the peers that were silent for the heartbeat timeout and forget them.
     */
    [[nodiscard]] std::vector<std::string> getExpiredPeers(std::chrono::milliseconds currentTime);

public:
    /*
     * Get whether a known peer was heard from within the heartbeat timeout.
     */
    [[nodiscard]] bool getAlive(const std::string &peerName,
                                std::chrono::milliseconds currentTime) const;

    /*
     * Get the number of known peers.
     */
    [[nodiscard]] size_t getPeerCount() const;

    /*
     * Get the heartbeat timeout.
     */
    [[nodiscard]] std::chrono::milliseconds getHeartbeatTimeout() const;

private:
    const std::chrono::milliseconds heartbeatTimeout;               // silence that expires a peer
    std::map<std::string, std::chrono::milliseconds> lastSeenTimes; // last heard time by peer
};

} // namespace netcom::HeartbeatTracker

#endif // NETCOM_HEARTBEAT_TRACKER_H
