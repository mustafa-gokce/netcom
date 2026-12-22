#include "../include/RegistryMirror.h"

#include <algorithm>
#include <utility>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/ControlMessages.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetSettings.h"

namespace netcom::RegistryMirror {

namespace {

/*
 * Get whether an entry is the removal of a device.
 */
[[nodiscard]] bool getRemoval(const FleetMessages::RegistryEntry &registryEntry)
{
    // OFFLINE and EXPIRED remove the entry
    return registryEntry.presenceStateType == FleetDefinitions::PresenceStateType::OFFLINE
           || registryEntry.presenceStateType == FleetDefinitions::PresenceStateType::EXPIRED;
}

/*
 * Get the steady time at which the safety net of the mirror removes an entry that is not renewed.
 * The registry removes it after its time to live, the mirror waits the live silence of FleetSettings longer.
 */
[[nodiscard]] std::chrono::milliseconds getExpiryTime(const std::chrono::milliseconds currentTime,
                                                      const std::chrono::milliseconds timeToLive)
{
    // the sum must fit the count of milliseconds
    const std::chrono::milliseconds latestTime = std::chrono::milliseconds::max();
    const std::chrono::milliseconds waitTime = timeToLive > latestTime
                                                                - FleetSettings::LIVE_SILENCE_MSEC
                                                   ? latestTime
                                                   : timeToLive + FleetSettings::LIVE_SILENCE_MSEC;
    if (waitTime > latestTime - currentTime) {
        return latestTime;
    }

    // expose the expiry time
    return currentTime + waitTime;
}

} // namespace

RegistryMirror::RegistryMirror(Context::Context &context,
                               const Clock::Clock &clock,
                               const std::string_view name,
                               const std::string &snapshotEndpoint,
                               const std::string &updateEndpoint,
                               const std::string_view prefix,
                               const uint32_t seed)
    : GenericWorker::GenericWorker(context, clock, name)
    , SubscriberHandler::SubscriberHandler()
    , RequestHandler::RequestHandler()
    , snapshotEndpoint(snapshotEndpoint)
    , updateEndpoint(updateEndpoint)
    , prefix(prefix)
    , seed(seed)
    , updateSocket(context, Definitions::SocketType::SUB, std::string(name) + ".updates")
    , sequenceTracker()
    , requestClient()
    , retryPolicy(seed)
    , updateIndex(0)
    , requestIndex(0)
    , entries()
    , snapshotEntries()
    , keptUpdates()
    , expiryTimes()
    , expiryOrder()
    , lastKey()
    , snapshotSequence(0)
    , replicaSequence(0)
    , liveSequence(0)
    , pageRequestId(0)
    , synchronised(false)
    , snapshotRunning(false)
    , pageRequested(false)
    , subscriptionConfirmed(false)
    , resyncDue(false)
    , busyCount(0)
    , resyncAttempt(0)
    , snapshotStartTime(std::chrono::milliseconds::zero())
    , nextPageTime(std::chrono::milliseconds::zero())
    , nextResyncTime(std::chrono::milliseconds::zero())
    , lastHeardTime(std::chrono::milliseconds::zero())
    , stateMutex()
    , mirrorStatistics()
    , lastRetryReportText()
{}

RegistryMirror::~RegistryMirror()
{
    // stop the thread while the members still exist
    this->stop();
}

std::vector<FleetMessages::RegistryEntry> RegistryMirror::getRegistryEntries() const
{
    // copy the replica under the lock, the map keeps the order of the device names
    const std::lock_guard<std::mutex> locker(this->stateMutex);
    std::vector<FleetMessages::RegistryEntry> registryEntries;
    registryEntries.reserve(this->entries.size());
    std::transform(this->entries.cbegin(),
                   this->entries.cend(),
                   std::back_inserter(registryEntries),
                   [](const std::pair<const std::string, FleetMessages::RegistryEntry> &entry) {
                       return entry.second;
                   });
    return registryEntries;
}

MirrorStatistics RegistryMirror::getMirrorStatistics() const
{
    // expose a copy of the counters
    const std::lock_guard<std::mutex> locker(this->stateMutex);
    return this->mirrorStatistics;
}

std::string RegistryMirror::getLastRetryReportText() const
{
    // expose the text under the lock
    const std::lock_guard<std::mutex> locker(this->stateMutex);
    return this->lastRetryReportText;
}

void RegistryMirror::onReceivedPublication(const std::string &topic,
                                           const Envelope::Envelope &envelope)
{
    // the first publication shows that the subscription is in place
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    this->subscriptionConfirmed = true;

    // check a heartbeat of the registry
    const uint16_t messageType = envelope.getMessageType();
    if (messageType
        == FleetDefinitions::fromFleetMessageType(
            FleetDefinitions::FleetMessageType::REGISTRY_HEARTBEAT)) {
        // heartbeat must come on its topic and decode
        const FleetMessages::RegistryHeartbeat registryHeartbeat(envelope.getBody().data(),
                                                                 envelope.getBody().size());
        if (topic == FleetSettings::REGISTRY_HEARTBEAT_TOPIC && registryHeartbeat.getValid()) {
            this->onReceivedHeartbeat(registryHeartbeat, currentTime);
        }
        return;
    }

    // message must be an update
    if (messageType
        != FleetDefinitions::fromFleetMessageType(
            FleetDefinitions::FleetMessageType::REGISTRY_UPDATE)) {
        return;
    }

    // update must decode and belong to the device of its topic inside the prefix
    const FleetMessages::RegistryUpdate registryUpdate(envelope.getBody().data(),
                                                       envelope.getBody().size());
    const FleetMessages::RegistryEntry &registryEntry = registryUpdate.getRegistryEntry();
    if (!registryUpdate.getValid() || registryEntry.deviceName != topic
        || registryEntry.deviceName.compare(0, this->prefix.size(), this->prefix) != 0) {
        return;
    }
    this->liveSequence = std::max(this->liveSequence, registryEntry.sequence);

    // a replica in place applies the update
    if (this->synchronised) {
        this->applyRegistryEntry(registryEntry);
        return;
    }

    // a snapshot in progress keeps the newest update of every device for its end
    if (!this->snapshotRunning) {
        return;
    }
    FleetMessages::RegistryEntry &keptEntry = this->keptUpdates[registryEntry.deviceName];
    if (registryEntry.sequence > keptEntry.sequence) {
        keptEntry = registryEntry;
    }

    // the kept updates are bounded, a registry that churns faster than the snapshot is taken again later
    static constexpr size_t maximumKeptCount = 2 * FleetSettings::MAXIMUM_REGISTRY_ENTRY_COUNT;
    if (this->keptUpdates.size() > maximumKeptCount) {
        this->requestResynchronisation(currentTime,
                                       "kept " + std::to_string(this->keptUpdates.size())
                                           + " updates during the snapshot");
    }
}

void RegistryMirror::onReceivedGap(const std::string &topic,
                                   const uint64_t firstMissing,
                                   const uint64_t lastMissing)
{
    // a missed update may be the newest one of its device, so the replica is taken again
    this->requestResynchronisation(this->getClock().getTime(),
                                   "missed the updates " + std::to_string(firstMissing) + " to "
                                       + std::to_string(lastMissing) + " of " + topic);
}

void RegistryMirror::onReceivedResponse(const uint64_t requestId,
                                        const uint16_t messageType,
                                        const std::vector<uint8_t> &body)
{
    // response must answer the page in flight, an answer to a cancelled request is late
    if (!this->snapshotRunning || !this->pageRequested || requestId != this->pageRequestId) {
        return;
    }
    this->pageRequested = false;
    const std::chrono::milliseconds currentTime = this->getClock().getTime();

    // a busy registry is asked for the same page again after its refill, a bounded number of times
    if (messageType == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE)) {
        const ControlMessages::ErrorResponse errorResponse(body.data(), body.size());
        const bool busy = errorResponse.getValid()
                          && errorResponse.getRefusedMessageStatusType()
                                 == Definitions::MessageStatusType::BUSY;
        if (busy && this->busyCount < Settings::MAXIMUM_RETRY_COUNT) {
            ++this->busyCount;
            this->nextPageTime = currentTime + Settings::PEER_REFILL_PERIOD_MSEC * this->busyCount;
            return;
        }

        // any other refusal fails the snapshot
        const std::string reason = errorResponse.getValid()
                                       ? std::string(Definitions::getMessageStatusTypeText(
                                             errorResponse.getRefusedMessageStatusType()))
                                       : std::string("an error response that does not decode");
        this->requestResynchronisation(currentTime, "the snapshot was refused: " + reason);
        return;
    }

    // response must be a page that decodes
    const FleetMessages::SnapshotResponse snapshotResponse(body.data(), body.size());
    if (messageType
            != FleetDefinitions::fromFleetMessageType(
                FleetDefinitions::FleetMessageType::SNAPSHOT_RESPONSE)
        || !snapshotResponse.getValid()) {
        this->requestResynchronisation(currentTime, "the snapshot page does not decode");
        return;
    }

    // take the page
    this->busyCount = 0;
    this->onReceivedSnapshotPage(snapshotResponse, currentTime);
}

void RegistryMirror::onReceivedRetryReport(const RetryReport::RetryReport &retryReport)
{
    // a request that the closing client gave up is no failure of the registry
    if (retryReport.lastRequestStatusType == Definitions::RequestStatusType::CANCELLED) {
        return;
    }

    // keep the report for the status line
    {
        const std::lock_guard<std::mutex> locker(this->stateMutex);
        this->lastRetryReportText = RetryReport::getRetryReportText(retryReport);
    }

    // report must belong to the page in flight
    if (!this->snapshotRunning || !this->pageRequested
        || retryReport.requestId != this->pageRequestId) {
        return;
    }
    this->pageRequested = false;

    // the next snapshot waits for the backoff
    this->requestResynchronisation(this->getClock().getTime(),
                                   "the snapshot request got no answer after "
                                       + std::to_string(retryReport.attemptCount) + " attempts");
}

bool RegistryMirror::openSockets(Reactor::Reactor &reactor)
{
    // notify the user
    const std::string startingDebugMessage = "Starting the RegistryMirror on "
                                             + this->snapshotEndpoint + " and "
                                             + this->updateEndpoint;
    Utils::logDebug(startingDebugMessage);

    // the SUB of the updates must connect and subscribe before the first page is asked for
    if (this->updateSocket.open() != Definitions::SocketStatusType::OPENED
        || this->updateSocket.connect(this->updateEndpoint)
               != Definitions::SocketStatusType::CONNECTED
        || this->updateSocket.subscribe(this->prefix) != Definitions::SocketStatusType::OPENED) {
        return false;
    }

    // a mirror of a prefix needs the heartbeat topic too, the empty prefix has it already
    if (!this->prefix.empty()
        && this->updateSocket.subscribe(FleetSettings::REGISTRY_HEARTBEAT_TOPIC)
               != Definitions::SocketStatusType::OPENED) {
        return false;
    }

    // the request client of the snapshot pages must connect
    this->requestClient.reset(new RequestClient::RequestClient(this->getContext(),
                                                               this->getClock(),
                                                               *this,
                                                               this->getName() + ".snapshot",
                                                               {this->snapshotEndpoint},
                                                               this->seed));
    if (this->requestClient->open() != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // watch both sockets
    this->updateIndex = reactor.addSocket(this->updateSocket);
    this->requestIndex = reactor.addSocket(this->requestClient->getSocket());

    // the first snapshot starts with a new subscription, the silence counts from now
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    this->lastHeardTime = currentTime;
    this->subscriptionConfirmed = false;
    this->resyncAttempt = 0;
    this->startResynchronisation(currentTime);

    // notify the user
    const std::string startedDebugMessage = "Started the RegistryMirror on "
                                            + this->snapshotEndpoint + " and "
                                            + this->updateEndpoint;
    Utils::logDebug(startedDebugMessage);

    // sockets opened successfully
    return true;
}

void RegistryMirror::closeSockets()
{
    // close the sockets in the thread that owns them, the cancelled request is not reported as a failure
    this->snapshotRunning = false;
    this->pageRequested = false;
    if (this->requestClient != nullptr) {
        this->requestClient->close();
        this->requestClient.reset(nullptr);
    }
    this->updateSocket.close();

    // forget the state of the snapshot and of the sequences, a restart takes the replica again
    this->sequenceTracker.clear();
    this->snapshotEntries.clear();
    this->keptUpdates.clear();
    this->expiryTimes.clear();
    this->expiryOrder.clear();
    this->synchronised = false;
    this->resyncDue = false;
    {
        const std::lock_guard<std::mutex> locker(this->stateMutex);
        this->entries.clear();
        this->mirrorStatistics.entryCount = 0;
        this->mirrorStatistics.synchronised = false;
    }

    // notify the user
    const std::string closedDebugMessage = "Closed the RegistryMirror on " + this->snapshotEndpoint
                                           + " and " + this->updateEndpoint;
    Utils::logDebug(closedDebugMessage);
}

void RegistryMirror::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // hand a response to the request client
    if (socketIndex == this->requestIndex && this->requestClient != nullptr) {
        [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
            = this->requestClient->onReceivedMessage(frames);
        return;
    }

    // message must come from the SUB
    if (socketIndex != this->updateIndex) {
        return;
    }
    this->lastHeardTime = this->getClock().getTime();

    // publication must be a topic frame and an envelope frame with a topic sequence from 1
    Envelope::Envelope envelope;
    if (frames.size() != 2
        || Envelope::readEnvelope(frames.at(1).data<uint8_t>(), frames.at(1).size(), envelope)
               != Definitions::MessageStatusType::DECODED
        || envelope.getRequestId() == 0) {
        return;
    }

    /*
     * Track the sequence of the topic here and not in a Subscriber, because a restarted registry needs a clear tracker.
     * Its topics count from 1 again, which a tracker that remembers the old run would drop as duplicates.
     */
    const std::string topic(frames.at(0).data<char>(), frames.at(0).size());
    SequenceTracker::SequenceGap sequenceGap;
    const SequenceTracker::SequenceStatusType sequenceStatusType
        = this->sequenceTracker.track(topic, envelope.getRequestId(), sequenceGap);

    // drop a duplicate
    if (sequenceStatusType == SequenceTracker::SequenceStatusType::DUPLICATE
        || sequenceStatusType == SequenceTracker::SequenceStatusType::UNKNOWN) {
        return;
    }

    // a topic that counts from 1 again belongs to a restarted registry
    if (sequenceStatusType == SequenceTracker::SequenceStatusType::RESTARTED) {
        this->requestResynchronisation(this->lastHeardTime,
                                       "the registry restarted, " + topic + " counts from 1");
    }

    // notify listeners about the missing publications
    if (sequenceStatusType == SequenceTracker::SequenceStatusType::GAP) {
        this->onReceivedGap(topic, sequenceGap.firstMissing, sequenceGap.lastMissing);
    }

    // keep, apply or check the publication
    this->onReceivedPublication(topic, envelope);
}

void RegistryMirror::maintain(const std::chrono::milliseconds currentTime)
{
    // client must be open
    if (this->requestClient == nullptr) {
        return;
    }

    // time out and retry the page in flight
    this->requestClient->maintain(currentTime);

    // remove the entries whose time to live passed without an update
    this->expireEntries(currentTime);

    /*
     * A silent registry is lost, the replica is taken again once it answers.
     * A snapshot in progress ends with its pages or with a retry report, so the silence is checked in step only.
     */
    if (this->synchronised
        && currentTime - this->lastHeardTime >= FleetSettings::LIVE_SILENCE_MSEC) {
        this->subscriptionConfirmed = false;
        this->lastHeardTime = currentTime;
        this->requestResynchronisation(currentTime,
                                       "heard nothing from the registry for "
                                           + std::to_string(FleetSettings::LIVE_SILENCE_MSEC.count())
                                           + " ms");
    }

    // a due resynchronisation starts once its backoff is over
    if (this->resyncDue && currentTime >= this->nextResyncTime) {
        this->startResynchronisation(currentTime);
    }

    /*
     * The first page waits for the first publication, so the updates after the page are not lost to a slow joiner.
     * A registry that sends nothing gets the request after the live silence, which fails with a retry report.
     */
    const bool subscriptionReady = this->subscriptionConfirmed
                                   || currentTime - this->snapshotStartTime
                                          >= FleetSettings::LIVE_SILENCE_MSEC;
    if (this->snapshotRunning && !this->pageRequested && subscriptionReady
        && currentTime >= this->nextPageTime) {
        this->requestSnapshotPage(currentTime);
    }
}

void RegistryMirror::startResynchronisation(const std::chrono::milliseconds currentTime)
{
    // forget a page in flight of the earlier snapshot
    if (this->pageRequested) {
        [[maybe_unused]] const bool cancelled = this->requestClient->cancelRequest(
            this->pageRequestId);
        this->pageRequested = false;
    }

    // forget the pages, the kept updates and the sequences of the topics
    this->sequenceTracker.clear();
    this->snapshotEntries.clear();
    this->keptUpdates.clear();
    this->lastKey.clear();
    this->snapshotSequence = 0;
    this->liveSequence = 0;
    this->busyCount = 0;

    // the snapshot starts, the replica stays readable but is no longer in step
    this->synchronised = false;
    this->snapshotRunning = true;
    this->resyncDue = false;
    this->snapshotStartTime = currentTime;
    this->nextPageTime = currentTime;
    ++this->resyncAttempt;
    {
        const std::lock_guard<std::mutex> locker(this->stateMutex);
        this->mirrorStatistics.synchronised = false;
    }
}

void RegistryMirror::requestResynchronisation(const std::chrono::milliseconds currentTime,
                                              const std::string &reason)
{
    // a resynchronisation that waits already is enough
    if (this->resyncDue) {
        return;
    }

    /*
     * A good replica is taken again at once, a failing snapshot waits for the backoff of the retry policy.
     * Beyond the last retry the delay stays at the longest one, a mirror never gives up its registry.
     */
    std::chrono::milliseconds delay = std::chrono::milliseconds::zero();
    if (this->resyncAttempt > 0) {
        const uint32_t attempt = std::min(this->resyncAttempt - 1,
                                          this->retryPolicy.getMaximumRetryCount());
        delay = std::max(this->retryPolicy.getDelay(attempt), this->retryPolicy.getBaseDelay());
    }
    this->resyncDue = true;
    this->nextResyncTime = currentTime + delay;

    // forget the page in flight, its answer is no longer waited for
    this->snapshotRunning = false;
    if (this->pageRequested) {
        [[maybe_unused]] const bool cancelled = this->requestClient->cancelRequest(
            this->pageRequestId);
        this->pageRequested = false;
    }
    this->synchronised = false;
    {
        const std::lock_guard<std::mutex> locker(this->stateMutex);
        ++this->mirrorStatistics.resyncCount;
        this->mirrorStatistics.synchronised = false;
    }

    // warn the user
    const std::string warningMessage = "Mirror " + this->getName() + " takes the replica again in "
                                       + std::to_string(delay.count()) + " ms: " + reason;
    Utils::logWarning(warningMessage);
}

void RegistryMirror::requestSnapshotPage(const std::chrono::milliseconds currentTime)
{
    // request must build and leave
    const FleetMessages::SnapshotRequest
        snapshotRequest(this->prefix,
                        this->lastKey,
                        static_cast<uint32_t>(FleetSettings::SNAPSHOT_PAGE_ENTRY_COUNT));
    uint64_t requestId = 0;
    const Definitions::RequestStatusType requestStatusType
        = snapshotRequest.getValid()
              ? this->requestClient
                    ->sendRequest(FleetDefinitions::fromFleetMessageType(
                                      FleetDefinitions::FleetMessageType::SNAPSHOT_REQUEST),
                                  snapshotRequest.getBytes(),
                                  requestId)
              : Definitions::RequestStatusType::REJECTED;
    if (requestStatusType == Definitions::RequestStatusType::REJECTED) {
        this->requestResynchronisation(currentTime, "the snapshot request can not be sent");
        return;
    }

    // the page is in flight
    this->pageRequestId = requestId;
    this->pageRequested = true;
}

void RegistryMirror::onReceivedSnapshotPage(const FleetMessages::SnapshotResponse &snapshotResponse,
                                            const std::chrono::milliseconds currentTime)
{
    // keep the entries of the prefix that follow the last key, a registry keeps the order of the names
    const std::vector<FleetMessages::RegistryEntry> &pageEntries = snapshotResponse
                                                                       .getRegistryEntries();
    std::for_each(pageEntries.cbegin(),
                  pageEntries.cend(),
                  [this](const FleetMessages::RegistryEntry &registryEntry) {
                      // entry must belong to the prefix, follow the last key and be no removal
                      if (registryEntry.deviceName.compare(0, this->prefix.size(), this->prefix) != 0
                          || registryEntry.deviceName <= this->lastKey
                          || getRemoval(registryEntry)) {
                          return;
                      }
                      this->snapshotEntries[registryEntry.deviceName] = registryEntry;
                  });
    this->snapshotSequence = std::max(this->snapshotSequence, snapshotResponse.getSequence());
    {
        const std::lock_guard<std::mutex> locker(this->stateMutex);
        ++this->mirrorStatistics.snapshotPageCount;
    }

    // a registry holds at most the maximum entry count, a snapshot beyond it is broken and taken again later
    if (this->snapshotEntries.size() > FleetSettings::MAXIMUM_REGISTRY_ENTRY_COUNT) {
        this->requestResynchronisation(currentTime,
                                       "the snapshot holds more than "
                                           + std::to_string(
                                               FleetSettings::MAXIMUM_REGISTRY_ENTRY_COUNT)
                                           + " entries");
        return;
    }

    // the last page ends the snapshot
    if (snapshotResponse.getComplete()) {
        this->finishSnapshot(currentTime);
        return;
    }

    // a page that is not the last must move the key on, or the snapshot would never end
    if (pageEntries.empty() || pageEntries.back().deviceName <= this->lastKey) {
        this->requestResynchronisation(currentTime, "the snapshot page does not move on");
        return;
    }

    // ask for the next page at once
    this->lastKey = pageEntries.back().deviceName;
    this->requestSnapshotPage(currentTime);
}

void RegistryMirror::finishSnapshot(const std::chrono::milliseconds currentTime)
{
    // apply the kept updates that are newer than the pages
    this->replicaSequence = this->snapshotSequence;
    uint64_t appliedCount = 0;
    uint64_t staleCount = 0;
    std::for_each(this->keptUpdates.cbegin(),
                  this->keptUpdates.cend(),
                  [this, &appliedCount, &staleCount](
                      const std::pair<const std::string, FleetMessages::RegistryEntry> &keptUpdate) {
                      // the replica knows every update up to the highest sequence
                      const FleetMessages::RegistryEntry &registryEntry = keptUpdate.second;
                      this->replicaSequence = std::max(this->replicaSequence,
                                                       registryEntry.sequence);

                      // update must be newer than the entry of the pages
                      const std::map<std::string, FleetMessages::RegistryEntry>::const_iterator
                          &iterator
                          = this->snapshotEntries.find(registryEntry.deviceName);
                      if (iterator != this->snapshotEntries.cend()
                          && registryEntry.sequence <= iterator->second.sequence) {
                          ++staleCount;
                          return;
                      }

                      // a removal drops the entry, any other update takes its place
                      ++appliedCount;
                      if (getRemoval(registryEntry)) {
                          this->snapshotEntries.erase(registryEntry.deviceName);
                          return;
                      }
                      this->snapshotEntries[registryEntry.deviceName] = registryEntry;
                  });
    this->keptUpdates.clear();

    // the new replica must stay within the maximum entry count of a registry
    if (this->snapshotEntries.size() > FleetSettings::MAXIMUM_REGISTRY_ENTRY_COUNT) {
        this->requestResynchronisation(currentTime,
                                       "the replica would hold more than "
                                           + std::to_string(
                                               FleetSettings::MAXIMUM_REGISTRY_ENTRY_COUNT)
                                           + " entries");
        return;
    }

    // every entry of the new replica expires from now unless it is renewed
    this->expiryTimes.clear();
    this->expiryOrder.clear();
    std::for_each(this->snapshotEntries.cbegin(),
                  this->snapshotEntries.cend(),
                  [this, currentTime](
                      const std::pair<const std::string, FleetMessages::RegistryEntry> &entry) {
                      this->setExpiryTime(entry.first,
                                          getExpiryTime(currentTime, entry.second.timeToLive));
                  });

    // the new replica replaces the old one
    {
        const std::lock_guard<std::mutex> locker(this->stateMutex);
        this->entries.swap(this->snapshotEntries);
        this->mirrorStatistics.appliedCount += appliedCount;
        this->mirrorStatistics.staleCount += staleCount;
        this->mirrorStatistics.sequence = this->replicaSequence;
        this->mirrorStatistics.entryCount = this->entries.size();
        this->mirrorStatistics.synchronised = true;
    }
    this->snapshotEntries.clear();
    this->synchronised = true;
    this->snapshotRunning = false;
    this->resyncAttempt = 0;

    // notify the user
    const std::string snapshotMessage = "Mirror " + this->getName() + " took the snapshot of "
                                        + std::to_string(this->entries.size())
                                        + " entries at sequence "
                                        + std::to_string(this->snapshotSequence)
                                        + ", the replica is at sequence "
                                        + std::to_string(this->replicaSequence);
    Utils::logDebug(snapshotMessage);
}

void RegistryMirror::onReceivedHeartbeat(const FleetMessages::RegistryHeartbeat &registryHeartbeat,
                                         const std::chrono::milliseconds currentTime)
{
    // a sequence below one heard before belongs to a restarted registry
    const uint64_t heartbeatSequence = registryHeartbeat.getSequence();
    if (heartbeatSequence < this->liveSequence) {
        this->requestResynchronisation(currentTime,
                                       "the registry restarted at sequence "
                                           + std::to_string(heartbeatSequence) + " after "
                                           + std::to_string(this->liveSequence));
        this->liveSequence = heartbeatSequence;
        return;
    }
    this->liveSequence = heartbeatSequence;

    /*
     * Only a whole replica in step can compare itself with the registry.
     * A heartbeat below the replica sequence left before the last page was taken, it says nothing.
     */
    if (!this->synchronised || !this->prefix.empty() || heartbeatSequence < this->replicaSequence) {
        return;
    }

    // a sequence above the replica means that the last updates were lost
    if (heartbeatSequence > this->replicaSequence) {
        this->requestResynchronisation(currentTime,
                                       "the registry is at sequence "
                                           + std::to_string(heartbeatSequence) + ", the replica at "
                                           + std::to_string(this->replicaSequence));
        return;
    }

    // replica at the same sequence must hold as many entries
    const uint64_t entryCount = this->entries.size();
    if (registryHeartbeat.getEntryCount() != entryCount) {
        this->requestResynchronisation(currentTime,
                                       "the registry holds "
                                           + std::to_string(registryHeartbeat.getEntryCount())
                                           + " entries at sequence "
                                           + std::to_string(heartbeatSequence) + ", the replica "
                                           + std::to_string(entryCount));
    }
}

void RegistryMirror::applyRegistryEntry(const FleetMessages::RegistryEntry &registryEntry)
{
    // the replica knows every update up to the highest sequence
    this->replicaSequence = std::max(this->replicaSequence, registryEntry.sequence);

    // update must be newer than the entry
    const std::map<std::string, FleetMessages::RegistryEntry>::const_iterator &iterator
        = this->entries.find(registryEntry.deviceName);
    if (iterator != this->entries.cend() && registryEntry.sequence <= iterator->second.sequence) {
        const std::lock_guard<std::mutex> locker(this->stateMutex);
        ++this->mirrorStatistics.staleCount;
        return;
    }

    /*
     * A new device at the maximum entry count means that the replica missed a removal, so it is taken again.
     * The replica never grows beyond the registry it mirrors.
     */
    const bool removal = getRemoval(registryEntry);
    if (!removal && iterator == this->entries.cend()
        && this->entries.size() >= FleetSettings::MAXIMUM_REGISTRY_ENTRY_COUNT) {
        this->requestResynchronisation(this->getClock().getTime(),
                                       "a new device would pass the maximum of "
                                           + std::to_string(
                                               FleetSettings::MAXIMUM_REGISTRY_ENTRY_COUNT)
                                           + " entries");
        return;
    }

    // a removal drops the entry, any other update takes its place and renews its expiry
    if (removal) {
        this->clearExpiryTime(registryEntry.deviceName);
    } else {
        this->setExpiryTime(registryEntry.deviceName,
                            getExpiryTime(this->getClock().getTime(), registryEntry.timeToLive));
    }

    // change the replica and the counters under the lock
    const std::lock_guard<std::mutex> locker(this->stateMutex);
    if (removal) {
        this->entries.erase(registryEntry.deviceName);
    } else {
        this->entries[registryEntry.deviceName] = registryEntry;
    }
    ++this->mirrorStatistics.appliedCount;
    this->mirrorStatistics.sequence = this->replicaSequence;
    this->mirrorStatistics.entryCount = this->entries.size();
}

void RegistryMirror::setExpiryTime(const std::string &deviceName,
                                   const std::chrono::milliseconds expiryTime)
{
    // move the entry in the expiry order, a renewal takes the place of the old time
    this->clearExpiryTime(deviceName);
    this->expiryTimes.emplace(deviceName, expiryTime);
    this->expiryOrder.emplace(expiryTime, deviceName);
}

void RegistryMirror::clearExpiryTime(const std::string &deviceName)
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

void RegistryMirror::expireEntries(const std::chrono::milliseconds currentTime)
{
    /*
     * Take the entries from the front of the expiry order, so a maintain never scans the whole replica.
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

        // remove the entry, the registry should have published its removal already
        const std::lock_guard<std::mutex> locker(this->stateMutex);
        this->entries.erase(deviceName);
        ++this->mirrorStatistics.expiredCount;
        this->mirrorStatistics.entryCount = this->entries.size();
    }

    // warn the user
    if (expiredCount > 0) {
        const std::string warningMessage = "Mirror " + this->getName() + " removed "
                                           + std::to_string(expiredCount)
                                           + " entries whose removal it never heard";
        Utils::logWarning(warningMessage);
    }
}

} // namespace netcom::RegistryMirror
