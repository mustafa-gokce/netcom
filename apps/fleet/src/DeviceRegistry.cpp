#include "../include/DeviceRegistry.h"

#include <algorithm>
#include <limits>
#include <utility>

#include "../../../core/include/Endpoint.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/Envelope.h"
#include "../include/FleetDefinitions.h"

namespace netcom::DeviceRegistry {

namespace {

/*
 * Get the steady time at which a time to live that starts now passes, the latest time when the sum does not fit.
 */
[[nodiscard]] std::chrono::milliseconds getExpiryTime(const std::chrono::milliseconds currentTime,
                                                      const std::chrono::milliseconds timeToLive)
{
    // the sum must fit the count of milliseconds
    const std::chrono::milliseconds latestTime = std::chrono::milliseconds::max();
    if (timeToLive > latestTime - currentTime) {
        return latestTime;
    }

    // expose the expiry time
    return currentTime + timeToLive;
}

/*
 * Get whether a device name belongs to the subtree of a prefix.
 */
[[nodiscard]] bool getPrefixMatched(const std::string &deviceName, const std::string &prefix)
{
    // the name must start with every byte of the prefix
    return deviceName.compare(0, prefix.size(), prefix) == 0;
}

/*
 * Get the envelope of a snapshot page with the request id of the client, empty when the page does not fit a frame.
 */
[[nodiscard]] std::vector<uint8_t> getPageBytes(
    const uint64_t sequence,
    const std::vector<FleetMessages::RegistryEntry> &registryEntries,
    const bool complete,
    const uint64_t requestId,
    const std::chrono::milliseconds wallTime)
{
    // page must build
    const FleetMessages::SnapshotResponse snapshotResponse(sequence, registryEntries, complete);
    if (!snapshotResponse.getValid()) {
        return std::vector<uint8_t>();
    }

    // envelope must fit its limits
    const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                          FleetDefinitions::FleetMessageType::SNAPSHOT_RESPONSE),
                                      requestId,
                                      wallTime,
                                      snapshotResponse.getBytes());
    if (!envelope.getValid()) {
        return std::vector<uint8_t>();
    }

    // expose the envelope
    return envelope.getBytes();
}

} // namespace

DeviceRegistry::DeviceRegistry(Context::Context &context,
                               const Clock::Clock &clock,
                               const std::string_view name,
                               const DeviceRegistryConfiguration &deviceRegistryConfiguration)
    : GenericWorker::GenericWorker(context, clock, name)
    , ServerHandler::ServerHandler()
    , deviceRegistryConfiguration(deviceRegistryConfiguration)
    , snapshotServer()
    , updatePublisher()
    , presenceSocket(context, Definitions::SocketType::PULL, std::string(name) + ".presence")
    , snapshotIndex(0)
    , updateIndex(0)
    , presenceIndex(0)
    , entries()
    , expiryTimes()
    , expiryOrder()
    , sequence(0)
    , nextHeartbeatTime(std::chrono::milliseconds::zero())
    , nextRefusalLogTime(std::chrono::milliseconds::zero())
    , statisticsMutex()
    , registryStatistics()
    , boundSnapshotEndpoint()
    , boundUpdateEndpoint()
    , boundPresenceEndpoint()
{}

DeviceRegistry::~DeviceRegistry()
{
    // stop the thread while the members still exist
    this->stop();
}

RegistryStatistics DeviceRegistry::getRegistryStatistics() const
{
    // expose a copy of the counters
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->registryStatistics;
}

std::string DeviceRegistry::getSnapshotEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundSnapshotEndpoint;
}

std::string DeviceRegistry::getUpdateEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundUpdateEndpoint;
}

std::string DeviceRegistry::getPresenceEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundPresenceEndpoint;
}

Definitions::MessageStatusType DeviceRegistry::onReceivedRequest(
    const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response)
{
    // request must be a snapshot request, the registry serves nothing else
    const uint16_t snapshotRequestType = FleetDefinitions::fromFleetMessageType(
        FleetDefinitions::FleetMessageType::SNAPSHOT_REQUEST);
    if (peerRequest.envelope.getMessageType() != snapshotRequestType) {
        return Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE;
    }

    // body must decode
    const FleetMessages::SnapshotRequest snapshotRequest(peerRequest.envelope.getBody().data(),
                                                         peerRequest.envelope.getBody().size());
    if (!snapshotRequest.getValid()) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    /*
     * The page starts at the first name of the prefix that follows the after key.
     * An after key below the prefix starts the page at the prefix itself.
     */
    const std::string prefix = snapshotRequest.getPrefix();
    const std::string afterKey = snapshotRequest.getAfterKey();
    std::map<std::string, FleetMessages::RegistryEntry>::const_iterator iterator
        = this->entries.lower_bound(prefix);
    if (!afterKey.empty() && afterKey >= prefix) {
        iterator = this->entries.upper_bound(afterKey);
    }

    // collect at most a page of entries of the prefix, whatever the client asked for
    const size_t maximumCount = std::clamp(static_cast<size_t>(snapshotRequest.getMaximumCount()),
                                           static_cast<size_t>(1),
                                           FleetSettings::SNAPSHOT_PAGE_ENTRY_COUNT);
    std::vector<FleetMessages::RegistryEntry> pageEntries;
    while (iterator != this->entries.cend() && pageEntries.size() < maximumCount
           && getPrefixMatched(iterator->first, prefix)) {
        pageEntries.push_back(iterator->second);
        ++iterator;
    }
    bool complete = iterator == this->entries.cend() || !getPrefixMatched(iterator->first, prefix);

    /*
     * The page must fit one frame, a page of long names and versions is cut until it fits.
     * NOTE: device names are short, so a full page fits as a rule, the cut guards the longest firmware versions.
     */
    const uint64_t requestId = peerRequest.envelope.getRequestId();
    const std::chrono::milliseconds wallTime = this->getClock().getWallTime();
    std::vector<uint8_t> pageBytes = getPageBytes(this->sequence,
                                                  pageEntries,
                                                  complete,
                                                  requestId,
                                                  wallTime);
    while (pageBytes.empty() && pageEntries.size() > 1) {
        pageEntries.resize(pageEntries.size() / 2);
        complete = false;
        pageBytes = getPageBytes(this->sequence, pageEntries, complete, requestId, wallTime);
    }
    if (pageBytes.empty()) {
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }
    response = pageBytes;

    // keep track of the answered page
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->registryStatistics.snapshotCount;
    }

    // page answered successfully
    return Definitions::MessageStatusType::DECODED;
}

bool DeviceRegistry::openSockets(Reactor::Reactor &reactor)
{
    // notify the user
    const std::string startingDebugMessage = "Starting the DeviceRegistry on "
                                             + this->deviceRegistryConfiguration.snapshotEndpoint;
    Utils::logDebug(startingDebugMessage);

    // the ROUTER of the snapshots must bind
    this->snapshotServer.reset(new RouterServer::RouterServer(this->getContext(),
                                                              this->getClock(),
                                                              *this,
                                                              this->getName() + ".snapshot"));
    if (this->snapshotServer->open(this->deviceRegistryConfiguration.snapshotEndpoint)
        != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    /*
     * The XPUB of the updates must bind with verbose subscriptions, so each new subscriber is seen.
     * Its queue holds the renewals of a full registry for a while, a subscriber that falls further behind sees a gap.
     */
    SocketOptions::SocketOptions updateOptions;
    updateOptions.xpubVerbose = true;
    updateOptions.sendHighWaterMark = FleetSettings::PUBLIC_SEND_HIGH_WATER_MARK;
    this->updatePublisher.reset(new Publisher::Publisher(this->getContext(),
                                                         this->getClock(),
                                                         this->getName() + ".updates",
                                                         Definitions::SocketType::XPUB,
                                                         false));
    if (this->updatePublisher->open(this->deviceRegistryConfiguration.updateEndpoint, updateOptions)
        != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // the PULL of the presence updates must bind
    if (this->presenceSocket.open() != Definitions::SocketStatusType::OPENED
        || this->presenceSocket.bind(this->deviceRegistryConfiguration.presenceEndpoint)
               != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // keep the endpoints with the ports of the system
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundSnapshotEndpoint = this->snapshotServer->getEndpoint();
        this->boundUpdateEndpoint = this->updatePublisher->getEndpoint();
        this->boundPresenceEndpoint = this->presenceSocket.getLastEndpoint();
    }

    // watch the three sockets, the first heartbeat goes out at once
    this->snapshotIndex = reactor.addSocket(this->snapshotServer->getSocket());
    this->updateIndex = reactor.addSocket(this->updatePublisher->getSocket());
    this->presenceIndex = reactor.addSocket(this->presenceSocket);
    this->nextHeartbeatTime = std::chrono::milliseconds::zero();

    // notify the user
    const std::string startedDebugMessage = "Started the DeviceRegistry on "
                                            + this->deviceRegistryConfiguration.snapshotEndpoint;
    Utils::logDebug(startedDebugMessage);

    // sockets opened successfully
    return true;
}

void DeviceRegistry::closeSockets()
{
    /*
     * Unbind the in-process endpoints before the close, so a restarted registry binds them again at once.
     * NOTE: libzmq frees an in-process endpoint only a moment after the close of its socket.
     * The snapshot server unbinds its own endpoint in its close.
     */
    const bool shutDown = this->getContext().getShutDown();
    const auto unbindInproc = [shutDown](Socket::Socket &socket) {
        if (socket.getOpened() && !shutDown
            && Endpoint::isInprocEndpoint(socket.getLastEndpoint())) {
            [[maybe_unused]] const Definitions::SocketStatusType unbindStatusType = socket.unbind(
                socket.getLastEndpoint());
        }
    };

    // close the sockets in the thread that owns them
    if (this->snapshotServer != nullptr) {
        this->snapshotServer->close();
        this->snapshotServer.reset(nullptr);
    }
    if (this->updatePublisher != nullptr) {
        unbindInproc(this->updatePublisher->getSocket());
        this->updatePublisher->close();
        this->updatePublisher.reset(nullptr);
    }
    unbindInproc(this->presenceSocket);
    this->presenceSocket.close();

    // a registry keeps no state across a restart, the devices renew their entries within their time to live
    this->entries.clear();
    this->expiryTimes.clear();
    this->expiryOrder.clear();
    this->sequence = 0;

    // forget the endpoints and the counters of the entries under the lock
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundSnapshotEndpoint.clear();
        this->boundUpdateEndpoint.clear();
        this->boundPresenceEndpoint.clear();
        this->registryStatistics.sequence = 0;
        this->registryStatistics.entryCount = 0;
    }

    // notify the user
    const std::string closedDebugMessage = "Closed the DeviceRegistry on "
                                           + this->deviceRegistryConfiguration.snapshotEndpoint;
    Utils::logDebug(closedDebugMessage);
}

void DeviceRegistry::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // apply a presence update of a device
    if (socketIndex == this->presenceIndex) {
        this->onReceivedPresence(frames, this->getClock().getTime());
        return;
    }

    // hand a snapshot request to the server, which answers it through this handler
    if (socketIndex == this->snapshotIndex && this->snapshotServer != nullptr) {
        [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
            = this->snapshotServer->onReceivedMessage(frames);
        return;
    }

    // message must come from the XPUB
    if (socketIndex != this->updateIndex || this->updatePublisher == nullptr) {
        return;
    }

    // count the subscription, a new subscriber gets a heartbeat with the next maintain
    this->updatePublisher->onReceivedMessage(frames);
    static constexpr uint8_t subscribeFlag = 1;
    if (frames.size() == 1 && !frames.at(0).empty()
        && *frames.at(0).data<uint8_t>() == subscribeFlag) {
        this->nextHeartbeatTime = std::chrono::milliseconds::zero();
    }
}

void DeviceRegistry::maintain(const std::chrono::milliseconds currentTime)
{
    // sockets must be open
    if (this->updatePublisher == nullptr || this->snapshotServer == nullptr) {
        return;
    }

    // remove the entries whose time to live passed
    this->expireEntries(currentTime);

    // send the heartbeat when its time came or a subscriber joined
    if (currentTime >= this->nextHeartbeatTime) {
        this->publishHeartbeat();
        this->nextHeartbeatTime = currentTime + FleetSettings::REGISTRY_HEARTBEAT_PERIOD_MSEC;
    }

    // forget the peers of the snapshot server that left
    this->snapshotServer->maintain(currentTime);
}

void DeviceRegistry::applyPresenceUpdate(const FleetMessages::PresenceUpdate &presenceUpdate,
                                         const std::chrono::milliseconds currentTime)
{
    // find the entry of the device
    const std::string deviceName = presenceUpdate.getDeviceName();
    const std::map<std::string, FleetMessages::RegistryEntry>::iterator &iterator
        = this->entries.find(deviceName);

    // an OFFLINE device leaves at once, an unknown one changes nothing
    if (presenceUpdate.getPresenceStateType() == FleetDefinitions::PresenceStateType::OFFLINE) {
        if (iterator == this->entries.end()) {
            return;
        }
        FleetMessages::RegistryEntry removedEntry = iterator->second;
        this->entries.erase(iterator);
        this->clearExpiryTime(deviceName);
        removedEntry.presenceStateType = FleetDefinitions::PresenceStateType::OFFLINE;
        removedEntry.lastSeenTime = this->getClock().getWallTime();
        this->publishEntry(removedEntry);
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->registryStatistics.removedCount;
        return;
    }

    /*
     * A new device at the maximum entry count is refused, an existing one is never dropped for it.
     * The maximum never passes that of FleetSettings, which bounds the replicas of the mirrors as well.
     */
    const size_t maximumEntryCount = std::min(this->deviceRegistryConfiguration.maximumEntryCount,
                                              FleetSettings::MAXIMUM_REGISTRY_ENTRY_COUNT);
    if (iterator == this->entries.end() && this->entries.size() >= maximumEntryCount) {
        {
            const std::lock_guard<std::mutex> locker(this->statisticsMutex);
            ++this->registryStatistics.refusedCount;
        }

        // the warning is limited to one a second, a flood of new devices gives one line
        if (currentTime < this->nextRefusalLogTime) {
            return;
        }
        static constexpr std::chrono::milliseconds refusalLogPeriod = std::chrono::milliseconds(
            1000);
        this->nextRefusalLogTime = currentTime + refusalLogPeriod;

        // warn the user
        const std::string warningMessage = "Registry " + this->getName() + " holds "
                                           + std::to_string(this->entries.size())
                                           + " entries, its maximum, and refused the new device "
                                           + deviceName;
        Utils::logWarning(warningMessage);
        return;
    }

    // create or renew the entry with the fields of the device
    FleetMessages::RegistryEntry &registryEntry = this->entries[deviceName];
    registryEntry.deviceName = deviceName;
    registryEntry.presenceStateType = FleetDefinitions::PresenceStateType::ONLINE;
    registryEntry.firmwareVersion = presenceUpdate.getFirmwareVersion();
    registryEntry.sampleRate = presenceUpdate.getSampleRate();
    registryEntry.timeToLive = presenceUpdate.getTimeToLive();
    registryEntry.lastSeenTime = this->getClock().getWallTime();
    this->setExpiryTime(deviceName, getExpiryTime(currentTime, registryEntry.timeToLive));
    this->publishEntry(registryEntry);
}

void DeviceRegistry::publishEntry(FleetMessages::RegistryEntry &registryEntry)
{
    // every change gets the next sequence, which travels in the body
    ++this->sequence;
    registryEntry.sequence = this->sequence;
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->registryStatistics.sequence = this->sequence;
        this->registryStatistics.entryCount = this->entries.size();
    }

    // the update must build, the envelope request id becomes the sequence of the topic of the device
    const FleetMessages::RegistryUpdate registryUpdate(registryEntry);
    if (!registryUpdate.getValid()) {
        // warn the user
        const std::string warningMessage = "Registry " + this->getName()
                                           + " can not build the update of "
                                           + registryEntry.deviceName;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }
    [[maybe_unused]] const Definitions::SocketStatusType publishStatusType
        = this->updatePublisher->publish(registryEntry.deviceName,
                                         FleetDefinitions::fromFleetMessageType(
                                             FleetDefinitions::FleetMessageType::REGISTRY_UPDATE),
                                         registryUpdate.getBytes());
}

void DeviceRegistry::onReceivedPresence(const std::vector<zmq::message_t> &frames,
                                        const std::chrono::milliseconds currentTime)
{
    // message must be one envelope frame of a presence update
    Envelope::Envelope envelope;
    if (frames.size() != 1
        || Envelope::readEnvelope(frames.at(0).data<uint8_t>(), frames.at(0).size(), envelope)
               != Definitions::MessageStatusType::DECODED
        || envelope.getMessageType()
               != FleetDefinitions::fromFleetMessageType(
                   FleetDefinitions::FleetMessageType::PRESENCE_UPDATE)) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->registryStatistics.malformedCount;
        return;
    }

    /*
     * Body must decode to a device name and a presence that a device may send.
     * EXPIRED is the word of the registry, a device says ONLINE with a time to live or OFFLINE.
     */
    const FleetMessages::PresenceUpdate presenceUpdate(envelope.getBody().data(),
                                                       envelope.getBody().size());
    const FleetDefinitions::PresenceStateType presenceStateType = presenceUpdate
                                                                      .getPresenceStateType();
    const bool online = presenceStateType == FleetDefinitions::PresenceStateType::ONLINE
                        && presenceUpdate.getTimeToLive() > std::chrono::milliseconds::zero();
    const bool offline = presenceStateType == FleetDefinitions::PresenceStateType::OFFLINE;
    if (!presenceUpdate.getValid()
        || !FleetDefinitions::getDeviceNameValid(presenceUpdate.getDeviceName())
        || (!online && !offline)) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->registryStatistics.malformedCount;
        return;
    }

    // count the presence update and apply it
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->registryStatistics.presenceCount;
    }
    this->applyPresenceUpdate(presenceUpdate, currentTime);
}

void DeviceRegistry::setExpiryTime(const std::string &deviceName,
                                   const std::chrono::milliseconds expiryTime)
{
    // move the entry in the expiry order, a renewal takes the place of the old time
    this->clearExpiryTime(deviceName);
    this->expiryTimes.emplace(deviceName, expiryTime);
    this->expiryOrder.emplace(expiryTime, deviceName);
}

void DeviceRegistry::clearExpiryTime(const std::string &deviceName)
{
    // entry must have an expiry time
    const std::map<std::string, std::chrono::milliseconds>::iterator &iterator
        = this->expiryTimes.find(deviceName);
    if (iterator == this->expiryTimes.end()) {
        return;
    }

    // forget it in both places
    this->expiryOrder.erase(std::make_pair(iterator->second, deviceName));
    this->expiryTimes.erase(iterator);
}

void DeviceRegistry::expireEntries(const std::chrono::milliseconds currentTime)
{
    /*
     * Take the entries from the front of the expiry order, so a maintain never scans the whole registry.
     * The removals of one maintain are bounded, a mass expiry is spread over the next polls.
     */
    static constexpr size_t maximumExpiryCount = 4096;
    size_t expiredCount = 0;
    while (!this->expiryOrder.empty() && expiredCount < maximumExpiryCount
           && this->expiryOrder.cbegin()->first <= currentTime) {
        // forget the expiry time of the entry
        const std::string deviceName = this->expiryOrder.cbegin()->second;
        this->expiryOrder.erase(this->expiryOrder.cbegin());
        this->expiryTimes.erase(deviceName);
        ++expiredCount;

        // remove the entry and publish the removal as EXPIRED with the time it was seen last
        const std::map<std::string, FleetMessages::RegistryEntry>::iterator &iterator
            = this->entries.find(deviceName);
        if (iterator == this->entries.end()) {
            continue;
        }
        FleetMessages::RegistryEntry expiredEntry = iterator->second;
        this->entries.erase(iterator);
        expiredEntry.presenceStateType = FleetDefinitions::PresenceStateType::EXPIRED;
        this->publishEntry(expiredEntry);
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->registryStatistics.expiredCount;
    }
}

void DeviceRegistry::publishHeartbeat()
{
    // the heartbeat carries the sequence and the entry count, a whole replica compares both
    const FleetMessages::RegistryHeartbeat registryHeartbeat(this->sequence, this->entries.size());
    [[maybe_unused]] const Definitions::SocketStatusType publishStatusType
        = this->updatePublisher->publish(std::string(FleetSettings::REGISTRY_HEARTBEAT_TOPIC),
                                         FleetDefinitions::fromFleetMessageType(
                                             FleetDefinitions::FleetMessageType::REGISTRY_HEARTBEAT),
                                         registryHeartbeat.getBytes());
}

} // namespace netcom::DeviceRegistry
