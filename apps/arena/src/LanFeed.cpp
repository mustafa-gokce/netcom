#include "../include/LanFeed.h"

#include <algorithm>
#include <string>
#include <utility>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/ArenaDefinitions.h"
#include "../include/ArenaMessages.h"
#include "../include/ArenaSettings.h"

namespace netcom::LanFeed {

LanFeed::LanFeed(Context::Context &context,
                 const Clock::Clock &clock,
                 const std::string_view name,
                 const LanFeedConfiguration &lanFeedConfiguration)
    : GenericWorker::GenericWorker(context, clock, name)
    , lanFeedConfiguration(lanFeedConfiguration)
    , upstreamSocket(context, Definitions::SocketType::SUB, std::string(name) + ".upstream")
    , radioSocket(context, Definitions::SocketType::RADIO, std::string(name) + ".radio")
    , recoverySocket(context, Definitions::SocketType::ROUTER, std::string(name) + ".recovery")
    , roomStates()
    , upstreamIndex(0)
    , recoveryIndex(0)
    , statisticsMutex()
    , lanFeedStatistics()
    , boundRecoveryEndpoint()
{}

LanFeed::~LanFeed()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

LanFeedStatistics LanFeed::getLanFeedStatistics() const
{
    // expose a copy of the counters
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->lanFeedStatistics;
}

std::string LanFeed::getRecoveryEndpoint() const
{
    // expose the endpoint
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundRecoveryEndpoint;
}

bool LanFeed::openSockets(Reactor::Reactor &reactor)
{
    // notify the user
    const std::string startingDebugMessage = "Starting the LanFeed on "
                                             + this->lanFeedConfiguration.feedEndpoint;
    Utils::logDebug(startingDebugMessage);

    // the subscriber takes the room topics only, a filtered player view never reaches the feed
    if (this->upstreamSocket.open(SocketOptions::SocketOptions())
            != Definitions::SocketStatusType::OPENED
        || this->upstreamSocket.connect(this->lanFeedConfiguration.upstreamEndpoint)
               != Definitions::SocketStatusType::CONNECTED
        || this->upstreamSocket.subscribe(ArenaDefinitions::ROOM_TOPIC_PREFIX)
               != Definitions::SocketStatusType::OPENED) {
        return false;
    }

    // the RADIO connects to the group, the DISH of every screen binds it
    SocketOptions::SocketOptions radioSocketOptions;
    radioSocketOptions.multicastHops = this->lanFeedConfiguration.multicastHops;
    if (this->radioSocket.open(radioSocketOptions) != Definitions::SocketStatusType::OPENED
        || this->radioSocket.connect(this->lanFeedConfiguration.feedEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // the recovery ROUTER reads a room topic and nothing larger
    SocketOptions::SocketOptions recoverySocketOptions;
    recoverySocketOptions.maximumMessageSize = ArenaSettings::MAXIMUM_RECOVERY_REQUEST_SIZE;
    if (this->recoverySocket.open(recoverySocketOptions) != Definitions::SocketStatusType::OPENED
        || this->recoverySocket.bind(this->lanFeedConfiguration.recoveryEndpoint)
               != Definitions::SocketStatusType::BOUND) {
        return false;
    }
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundRecoveryEndpoint = this->recoverySocket.getLastEndpoint();
    }

    // watch the subscriber and the ROUTER, the RADIO only sends
    this->upstreamIndex = reactor.addSocket(this->upstreamSocket);
    this->recoveryIndex = reactor.addSocket(this->recoverySocket);

    // notify the user
    const std::string startedDebugMessage = "Started the LanFeed on "
                                            + this->lanFeedConfiguration.feedEndpoint;
    Utils::logDebug(startedDebugMessage);

    // sockets opened successfully
    return true;
}

void LanFeed::closeSockets()
{
    // close the sockets in the thread that owns them
    this->recoverySocket.close();
    this->radioSocket.close();
    this->upstreamSocket.close();
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundRecoveryEndpoint.clear();
    }

    // notify the user
    const std::string closedDebugMessage = "Closed the LanFeed on "
                                           + this->lanFeedConfiguration.feedEndpoint;
    Utils::logDebug(closedDebugMessage);
}

void LanFeed::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // a publication of the room node
    if (socketIndex == this->upstreamIndex) {
        this->sendPublication(frames);
        return;
    }

    // a recovery request of a viewer
    if (socketIndex == this->recoveryIndex) {
        this->answerRecovery(frames);
    }
}

void LanFeed::maintain([[maybe_unused]] const std::chrono::milliseconds currentTime) {}

void LanFeed::keepState(const std::string &topic, const Envelope::Envelope &envelope)
{
    // a new room takes the place of the room that is silent the longest when the rooms are full
    std::map<std::string, RoomFeedState>::iterator roomIterator = this->roomStates.find(topic);
    if (roomIterator == this->roomStates.end()) {
        if (this->roomStates.size() >= ArenaSettings::MAXIMUM_ROOM_COUNT) {
            const std::map<std::string, RoomFeedState>::iterator silentIterator
                = std::min_element(this->roomStates.begin(),
                                   this->roomStates.end(),
                                   [](const std::pair<const std::string, RoomFeedState> &first,
                                      const std::pair<const std::string, RoomFeedState> &second) {
                                       return first.second.updateTime < second.second.updateTime;
                                   });
            this->roomStates.erase(silentIterator);
        }
        roomIterator = this->roomStates.emplace(topic, RoomFeedState()).first;
    }
    RoomFeedState &roomFeedState = roomIterator->second;
    roomFeedState.updateTime = this->getClock().getTime();

    // a keyframe starts a new base, a delta counts against it only, a roster stands alone
    const std::vector<uint8_t> &body = envelope.getBody();
    switch (ArenaDefinitions::toArenaMessageType(envelope.getMessageType())) {
    case ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME: {
        const ArenaMessages::KeyframeMessage keyframeMessage(body.data(), body.size());
        if (keyframeMessage.getValid()) {
            roomFeedState.keyframeBytes = envelope.getBytes();
            roomFeedState.deltaBytes.clear();
            roomFeedState.keyframeTick = keyframeMessage.getTick();
            roomFeedState.tick = keyframeMessage.getTick();
        }
        break;
    }
    case ArenaDefinitions::ArenaMessageType::ROOM_DELTA: {
        const ArenaMessages::DeltaMessage deltaMessage(body.data(), body.size());
        if (deltaMessage.getValid() && !roomFeedState.keyframeBytes.empty()
            && deltaMessage.getBaseTick() == roomFeedState.keyframeTick) {
            roomFeedState.deltaBytes = envelope.getBytes();
            roomFeedState.tick = deltaMessage.getTick();
        }
        break;
    }
    case ArenaDefinitions::ArenaMessageType::ROSTER: {
        roomFeedState.rosterBytes = envelope.getBytes();
        break;
    }
    default: {
        break;
    }
    }

    // count the rooms and the newest kept tick, a restarted room node starts its ticks again
    const std::map<std::string, RoomFeedState>::const_iterator newestIterator
        = std::max_element(this->roomStates.cbegin(),
                           this->roomStates.cend(),
                           [](const std::pair<const std::string, RoomFeedState> &first,
                              const std::pair<const std::string, RoomFeedState> &second) {
                               return first.second.tick < second.second.tick;
                           });
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->lanFeedStatistics.roomCount = this->roomStates.size();
    this->lanFeedStatistics.newestTick = newestIterator->second.tick;
}

void LanFeed::sendPublication(std::vector<zmq::message_t> &frames)
{
    // count the publication
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->lanFeedStatistics.receivedCount;
    }

    // publication must be the topic of a room and an envelope
    uint32_t roomId = 0;
    const std::string topic = frames.size() == 2 ? frames.at(0).to_string() : std::string();
    if (!ArenaMessages::readTopicRoomId(topic, ArenaDefinitions::ROOM_TOPIC_PREFIX, roomId)
        || topic != ArenaMessages::getRoomTopic(roomId)) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->lanFeedStatistics.malformedCount;
        return;
    }
    const Envelope::Envelope envelope(frames.at(1).data<uint8_t>(), frames.at(1).size());
    if (!envelope.getValid()) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->lanFeedStatistics.malformedCount;
        return;
    }

    // keep the state for the recoveries, also of a datagram that the network will lose
    this->keepState(topic, envelope);

    // datagram must fit the payload of ArenaSettings, a larger one is never sent
    if (!ArenaMessages::getDatagramSizeAllowed(topic.size(), frames.at(1).size())) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->lanFeedStatistics.oversizeCount;
        return;
    }

    // the group of the datagram is the room topic, set through the C API that reports an error as a result
    std::vector<zmq::message_t> datagramFrames;
    datagramFrames.emplace_back();
    datagramFrames.back().swap(frames.at(1));
    const bool sent = zmq_msg_set_group(datagramFrames.at(0).handle(), topic.c_str()) == 0
                      && this->radioSocket.send(datagramFrames, true)
                             == Definitions::SocketStatusType::SENT;
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    if (sent) {
        ++this->lanFeedStatistics.sentCount;
    } else {
        ++this->lanFeedStatistics.droppedCount;
    }
}

void LanFeed::answerRecovery(std::vector<zmq::message_t> &frames)
{
    // request must be the routing id of a viewer and the topic of a room
    uint32_t roomId = 0;
    const std::string topic = frames.size() == 2 ? frames.at(1).to_string() : std::string();
    if (!ArenaMessages::readTopicRoomId(topic, ArenaDefinitions::ROOM_TOPIC_PREFIX, roomId)
        || topic != ArenaMessages::getRoomTopic(roomId)) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->lanFeedStatistics.refusedRequestCount;
        return;
    }

    // the answer is the topic and the kept envelopes in the order of their use, the topic alone for an unknown room
    std::vector<zmq::message_t> answerFrames;
    answerFrames.emplace_back();
    answerFrames.back().swap(frames.at(0));
    answerFrames.emplace_back(topic.data(), topic.size());
    const std::map<std::string, RoomFeedState>::const_iterator roomIterator = this->roomStates.find(
        topic);
    const bool knownRoom = roomIterator != this->roomStates.cend();
    if (knownRoom) {
        const RoomFeedState &roomFeedState = roomIterator->second;
        for (const std::vector<uint8_t> *envelopeBytes :
             {&roomFeedState.keyframeBytes, &roomFeedState.deltaBytes, &roomFeedState.rosterBytes}) {
            if (!envelopeBytes->empty()) {
                answerFrames.emplace_back(envelopeBytes->data(), envelopeBytes->size());
            }
        }
    }

    // a ROUTER drops the answer of a viewer that left, the viewer asks again after its timeout
    [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
        = this->recoverySocket.send(answerFrames, true);
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    if (knownRoom) {
        ++this->lanFeedStatistics.recoveryCount;
    } else {
        ++this->lanFeedStatistics.unknownRoomCount;
    }
}

} // namespace netcom::LanFeed
