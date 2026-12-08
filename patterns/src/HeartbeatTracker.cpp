#include "../include/HeartbeatTracker.h"

#include <algorithm>
#include <utility>

#include "../../core/include/Settings.h"
#include "../../core/include/Utils.h"

namespace netcom::HeartbeatTracker {

HeartbeatTracker::HeartbeatTracker()
    : HeartbeatTracker(Settings::HEARTBEAT_TIMEOUT_MSEC)
{}

HeartbeatTracker::HeartbeatTracker(const std::chrono::milliseconds heartbeatTimeout)
    : heartbeatTimeout(std::max(heartbeatTimeout, std::chrono::milliseconds::zero()))
    , lastSeenTimes()
{
    // warn the user about a negative heartbeat timeout
    if (this->heartbeatTimeout != heartbeatTimeout) {
        const std::string warningMessage
            = "HeartbeatTracker takes the heartbeat timeout 0 ms in place of "
              + std::to_string(heartbeatTimeout.count()) + " ms";
        Utils::logWarning(warningMessage);
    }
}

HeartbeatTracker::~HeartbeatTracker() {}

void HeartbeatTracker::setSeen(const std::string &peerName,
                               const std::chrono::milliseconds currentTime)
{
    // a new peer starts at the time
    const std::map<std::string, std::chrono::milliseconds>::iterator &iterator
        = this->lastSeenTimes.find(peerName);
    if (iterator == this->lastSeenTimes.end()) {
        this->lastSeenTimes.emplace(peerName, currentTime);
        return;
    }

    // keep the newer time of a known peer
    iterator->second = std::max(iterator->second, currentTime);
}

void HeartbeatTracker::removePeer(const std::string &peerName)
{
    // forget the peer if it is known
    this->lastSeenTimes.erase(peerName);
}

std::vector<std::string> HeartbeatTracker::getExpiredPeers(
    const std::chrono::milliseconds currentTime)
{
    // iterate over the peers in name order
    std::vector<std::string> expiredPeers;
    std::for_each(this->lastSeenTimes.cbegin(),
                  this->lastSeenTimes.cend(),
                  [this, currentTime, &expiredPeers](
                      const std::pair<const std::string, std::chrono::milliseconds> &lastSeenTime) {
                      // peer must be silent for the heartbeat timeout
                      if (currentTime - lastSeenTime.second < this->heartbeatTimeout) {
                          return;
                      }

                      // keep track of expired peers
                      expiredPeers.push_back(lastSeenTime.first);
                  });

    // forget the expired peers
    std::for_each(expiredPeers.cbegin(),
                  expiredPeers.cend(),
                  [this](const std::string &expiredPeer) {
                      this->lastSeenTimes.erase(expiredPeer);
                  });

    // expose the expired peers
    return expiredPeers;
}

bool HeartbeatTracker::getAlive(const std::string &peerName,
                                const std::chrono::milliseconds currentTime) const
{
    // peer must be known
    const std::map<std::string, std::chrono::milliseconds>::const_iterator &iterator
        = this->lastSeenTimes.find(peerName);
    if (iterator == this->lastSeenTimes.cend()) {
        return false;
    }

    // expose whether the peer was heard from within the heartbeat timeout
    return currentTime - iterator->second < this->heartbeatTimeout;
}

size_t HeartbeatTracker::getPeerCount() const
{
    // expose the number of peers
    return this->lastSeenTimes.size();
}

std::chrono::milliseconds HeartbeatTracker::getHeartbeatTimeout() const
{
    // expose the heartbeat timeout
    return this->heartbeatTimeout;
}

} // namespace netcom::HeartbeatTracker
