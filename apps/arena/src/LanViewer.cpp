#include "../include/LanViewer.h"

#include <algorithm>
#include <string>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/ArenaDefinitions.h"
#include "../include/ArenaSettings.h"
#include "../include/SnapshotBuilder.h"

namespace netcom::LanViewer {

LanViewer::LanViewer(Context::Context &context,
                     const Clock::Clock &clock,
                     const std::string_view name,
                     const LanViewerConfiguration &lanViewerConfiguration)
    : GenericWorker::GenericWorker(context, clock, name)
    , lanViewerConfiguration(lanViewerConfiguration)
    , topic(ArenaMessages::getRoomTopic(lanViewerConfiguration.roomId))
    , dishSocket(context, Definitions::SocketType::DISH, std::string(name) + ".dish")
    , recoverySocket(context, Definitions::SocketType::DEALER, std::string(name) + ".recovery")
    , sequenceTracker()
    , keyframeStates()
    , keyframeTick(0)
    , keyframeHeld(false)
    , shownTick(0)
    , rosterTick(0)
    , recoveryNeeded(true)
    , recoveryPending(false)
    , silenceRecovered(false)
    , newestSentTime(std::chrono::milliseconds::zero())
    , lastDatagramTime(std::chrono::milliseconds::zero())
    , requestTime(std::chrono::milliseconds::zero())
    , dishIndex(0)
    , recoveryIndex(0)
    , statisticsMutex()
    , lanViewerStatistics()
{}

LanViewer::~LanViewer()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

LanViewerStatistics LanViewer::getLanViewerStatistics() const
{
    // expose a copy of the counters
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->lanViewerStatistics;
}

bool LanViewer::openSockets(Reactor::Reactor &reactor)
{
    // notify the user
    const std::string startingDebugMessage = "Starting the LanViewer of " + this->topic + " on "
                                             + this->lanViewerConfiguration.feedEndpoint;
    Utils::logDebug(startingDebugMessage);

    // the DISH joins the group of the room through the C API, then binds the port of the group
    if (this->dishSocket.open(SocketOptions::SocketOptions())
        != Definitions::SocketStatusType::OPENED) {
        return false;
    }
    if (zmq_join(this->dishSocket.getHandle(), this->topic.c_str()) != 0) {
        // warn the user
        const std::string warningMessage = "The LanViewer can not join the group " + this->topic
                                           + ": " + zmq_strerror(zmq_errno());
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }
    if (this->dishSocket.bind(this->lanViewerConfiguration.feedEndpoint)
        != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // a request waits only on a connection, so a feed that is down gets no backlog of requests
    SocketOptions::SocketOptions recoverySocketOptions;
    recoverySocketOptions.immediate = true;
    recoverySocketOptions.lingerTimeout = std::chrono::milliseconds::zero();
    if (this->recoverySocket.open(recoverySocketOptions) != Definitions::SocketStatusType::OPENED
        || this->recoverySocket.connect(this->lanViewerConfiguration.recoveryEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // watch the DISH and the DEALER
    this->dishIndex = reactor.addSocket(this->dishSocket);
    this->recoveryIndex = reactor.addSocket(this->recoverySocket);

    // sockets opened successfully
    return true;
}

void LanViewer::closeSockets()
{
    // close the sockets in the thread that owns them
    this->recoverySocket.close();
    this->dishSocket.close();

    // notify the user
    const std::string closedDebugMessage = "Closed the LanViewer of " + this->topic;
    Utils::logDebug(closedDebugMessage);
}

void LanViewer::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // a datagram of the group
    if (socketIndex == this->dishIndex) {
        this->readDatagram(frames);
        return;
    }

    // an answer of the recovery ROUTER
    if (socketIndex == this->recoveryIndex) {
        this->readAnswer(frames);
    }
}

void LanViewer::maintain(const std::chrono::milliseconds currentTime)
{
    // a silence can hide the loss of the last datagrams before it, so the viewer recovers once per silence
    if (!this->silenceRecovered
        && currentTime - this->lastDatagramTime >= ArenaSettings::FEED_SILENCE_MSEC) {
        this->recoveryNeeded = true;
        this->silenceRecovered = true;
    }

    // a request without an answer in time is given up and asked again, the feed may have restarted
    if (this->recoveryPending
        && currentTime - this->requestTime >= ArenaSettings::RECOVERY_TIMEOUT_MSEC) {
        this->recoveryPending = false;
        this->recoveryNeeded = true;
    }

    // ask for the state when it is needed and no request waits
    if (this->recoveryNeeded && !this->recoveryPending) {
        this->requestRecovery(currentTime);
    }
}

void LanViewer::readDatagram(const std::vector<zmq::message_t> &frames)
{
    // count the datagram, a new one ends a silence
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->lanViewerStatistics.receivedCount;
    }
    this->lastDatagramTime = this->getClock().getTime();
    this->silenceRecovered = false;

    // datagram must be one envelope
    const Envelope::Envelope envelope = frames.size() == 1
                                            ? Envelope::Envelope(frames.at(0).data<uint8_t>(),
                                                                 frames.at(0).size())
                                            : Envelope::Envelope();
    if (!envelope.getValid()) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->lanViewerStatistics.malformedCount;
        return;
    }

    // the tracker knows a restarted room by its sequence 1, when that datagram is lost the later sent time shows it
    SequenceTracker::SequenceGap sequenceGap;
    SequenceTracker::SequenceStatusType sequenceStatusType
        = this->sequenceTracker.track(this->topic, envelope.getRequestId(), sequenceGap);
    if (sequenceStatusType == SequenceTracker::SequenceStatusType::DUPLICATE
        && envelope.getSentTime() > this->newestSentTime) {
        this->sequenceTracker.clear();
        [[maybe_unused]] const SequenceTracker::SequenceStatusType firstStatusType
            = this->sequenceTracker.track(this->topic, envelope.getRequestId(), sequenceGap);
        sequenceStatusType = SequenceTracker::SequenceStatusType::RESTARTED;
    }

    // a gap or a restarted room needs the state of the feed, a duplicate is dropped
    switch (sequenceStatusType) {
    case SequenceTracker::SequenceStatusType::GAP: {
        this->recoveryNeeded = true;
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->lanViewerStatistics.gapCount;
        this->lanViewerStatistics.missingCount += sequenceGap.lastMissing - sequenceGap.firstMissing
                                                  + 1;
        break;
    }
    case SequenceTracker::SequenceStatusType::DUPLICATE: {
        return;
    }
    case SequenceTracker::SequenceStatusType::RESTARTED: {
        this->recoveryNeeded = true;
        this->keyframeHeld = false;
        this->shownTick = 0;
        this->rosterTick = 0;
        break;
    }
    default: {
        break;
    }
    }
    this->newestSentTime = envelope.getSentTime();

    // show the state of the datagram
    if (!this->applyEnvelope(envelope)) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->lanViewerStatistics.malformedCount;
    }
}

void LanViewer::readAnswer(const std::vector<zmq::message_t> &frames)
{
    // answer must be of the room of the viewer, the topic alone means that the feed holds no state yet
    this->recoveryPending = false;
    if (frames.empty() || frames.at(0).to_string() != this->topic) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->lanViewerStatistics.malformedCount;
        return;
    }
    if (frames.size() == 1) {
        return;
    }

    // show the envelopes in their order: keyframe, delta, roster
    const bool applied
        = std::all_of(frames.cbegin() + 1, frames.cend(), [this](const zmq::message_t &frame) {
              const Envelope::Envelope envelope(frame.data<uint8_t>(), frame.size());
              return envelope.getValid() && this->applyEnvelope(envelope);
          });
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    if (applied) {
        ++this->lanViewerStatistics.recoveryCount;
    } else {
        ++this->lanViewerStatistics.malformedCount;
    }
}

bool LanViewer::applyEnvelope(const Envelope::Envelope &envelope)
{
    // the body decodes by the message type, another type of the room topic is left to newer viewers
    const std::vector<uint8_t> &body = envelope.getBody();
    switch (ArenaDefinitions::toArenaMessageType(envelope.getMessageType())) {
    case ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME: {
        // a keyframe replaces the base of the next deltas unless the same or a newer one is held
        const ArenaMessages::KeyframeMessage keyframeMessage(body.data(), body.size());
        if (!keyframeMessage.getValid()) {
            return false;
        }
        if (this->keyframeHeld && keyframeMessage.getTick() <= this->keyframeTick) {
            return true;
        }
        this->keyframeStates = keyframeMessage.getEntityStates();
        this->keyframeTick = keyframeMessage.getTick();
        this->keyframeHeld = true;
        this->showStates(keyframeMessage.getTick(), keyframeMessage.getEntityStates());
        return true;
    }
    case ArenaDefinitions::ArenaMessageType::ROOM_DELTA: {
        // a delta of a newer base means a lost keyframe, one of an older base is out of date
        const ArenaMessages::DeltaMessage deltaMessage(body.data(), body.size());
        if (!deltaMessage.getValid()) {
            return false;
        }
        if (!this->keyframeHeld || deltaMessage.getBaseTick() > this->keyframeTick) {
            this->recoveryNeeded = true;
            const std::lock_guard<std::mutex> locker(this->statisticsMutex);
            ++this->lanViewerStatistics.staleCount;
            return true;
        }
        if (deltaMessage.getBaseTick() < this->keyframeTick
            || deltaMessage.getTick() <= this->shownTick) {
            return true;
        }
        std::vector<ArenaMessages::EntityState> entityStates;
        if (!SnapshotBuilder::applyEntityChanges(this->keyframeStates,
                                                 deltaMessage.getEntityChanges(),
                                                 entityStates)) {
            return false;
        }
        this->showStates(deltaMessage.getTick(), entityStates);
        return true;
    }
    case ArenaDefinitions::ArenaMessageType::ROSTER: {
        // the newest roster gives the names and the scores
        const ArenaMessages::RosterMessage rosterMessage(body.data(), body.size());
        if (!rosterMessage.getValid()) {
            return false;
        }
        if (rosterMessage.getTick() < this->rosterTick) {
            return true;
        }
        this->rosterTick = rosterMessage.getTick();
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->lanViewerStatistics.rosterEntries = rosterMessage.getRosterEntries();
        return true;
    }
    default: {
        return true;
    }
    }
}

void LanViewer::showStates(const uint64_t tick,
                           const std::vector<ArenaMessages::EntityState> &entityStates)
{
    // count the pickups that can be taken
    const size_t pickupCount = static_cast<size_t>(
        std::count_if(entityStates.cbegin(),
                      entityStates.cend(),
                      [](const ArenaMessages::EntityState &entityState) {
                          return entityState.entityKindType
                                     == ArenaDefinitions::EntityKindType::PICKUP
                                 && (entityState.entityFlags & ArenaDefinitions::ENTITY_ALIVE) != 0;
                      }));

    // show the tick
    this->shownTick = tick;
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->lanViewerStatistics.shownTick = tick;
    this->lanViewerStatistics.pickupCount = pickupCount;
}

void LanViewer::requestRecovery(const std::chrono::milliseconds currentTime)
{
    // the request is the room topic, a DEALER without a connection keeps it for the next maintain
    std::vector<zmq::message_t> frames;
    frames.emplace_back(this->topic.data(), this->topic.size());
    if (this->recoverySocket.send(frames, true) != Definitions::SocketStatusType::SENT) {
        return;
    }

    // count the request
    this->recoveryNeeded = false;
    this->recoveryPending = true;
    this->requestTime = currentTime;
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    ++this->lanViewerStatistics.requestCount;
}

} // namespace netcom::LanViewer
