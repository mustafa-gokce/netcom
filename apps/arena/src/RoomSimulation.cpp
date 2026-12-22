#include "../include/RoomSimulation.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <utility>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Endpoint.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/Envelope.h"
#include "../../../message/include/MessageWriter.h"
#include "../../../transport/include/Poller.h"

namespace netcom::RoomSimulation {

namespace {

/*
 * Read the room id and the entity id that open the array of a seat command.
 */
[[nodiscard]] bool readSeat(const std::vector<msgpack::object> &elements,
                            uint32_t &roomId,
                            uint16_t &entityId)
{
    // expose the seat
    return MessageReader::readUint32(elements.at(0), roomId)
           && MessageReader::readUint16(elements.at(1), entityId);
}

/*
 * Get the percentile of sorted values, the value that the given percent of the values do not exceed.
 */
[[nodiscard]] uint64_t getPercentile(const std::vector<uint64_t> &sortedValues, const size_t percent)
{
    // nothing measured yet
    if (sortedValues.empty()) {
        return 0;
    }

    // pick the value at the rank of the percentile
    static constexpr size_t percentScale = 100;
    return sortedValues.at((sortedValues.size() - 1) * percent / percentScale);
}

} // namespace

SocketOptions::SocketOptions getPairOptions(const size_t queueSize)
{
    // the PAIR carries every packet of every player of the node, both ends queue the same count
    SocketOptions::SocketOptions pairOptions;
    pairOptions.sendHighWaterMark = static_cast<int>(queueSize);
    pairOptions.receiveHighWaterMark = pairOptions.sendHighWaterMark;
    return pairOptions;
}

std::vector<uint8_t> getJoinCommandBytes(const uint64_t joinToken,
                                         const uint32_t roomId,
                                         const std::string &name)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JOIN_COMMAND_FIELD_COUNT));
    messageWriter.writeUint(joinToken);
    messageWriter.writeUint(roomId);
    messageWriter.writeString(name);
    return messageWriter.getBytes();
}

std::vector<uint8_t> getInputCommandBytes(const uint32_t roomId,
                                          const uint16_t entityId,
                                          const std::vector<uint8_t> &envelopeBytes)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(INPUT_COMMAND_FIELD_COUNT));
    messageWriter.writeUint(roomId);
    messageWriter.writeUint(entityId);
    messageWriter.writeBinary(envelopeBytes.data(), envelopeBytes.size());
    return messageWriter.getBytes();
}

std::vector<uint8_t> getNackCommandBytes(const uint32_t roomId,
                                         const uint16_t entityId,
                                         const ArenaDefinitions::ChannelType channelType,
                                         const uint64_t lastTick)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(NACK_COMMAND_FIELD_COUNT));
    messageWriter.writeUint(roomId);
    messageWriter.writeUint(entityId);
    messageWriter.writeUint(ArenaDefinitions::fromChannelType(channelType));
    messageWriter.writeUint(lastTick);
    return messageWriter.getBytes();
}

std::vector<uint8_t> getSeatCommandBytes(const uint32_t roomId, const uint16_t entityId)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(SEAT_COMMAND_FIELD_COUNT));
    messageWriter.writeUint(roomId);
    messageWriter.writeUint(entityId);
    return messageWriter.getBytes();
}

std::vector<uint8_t> getResumeCommandBytes(const uint32_t roomId,
                                           const uint16_t entityId,
                                           const uint64_t joinToken)
{
    // a resume without a rejoin is the seat alone
    if (joinToken == 0) {
        return getSeatCommandBytes(roomId, entityId);
    }

    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(RESUME_COMMAND_FIELD_COUNT));
    messageWriter.writeUint(roomId);
    messageWriter.writeUint(entityId);
    messageWriter.writeUint(joinToken);
    return messageWriter.getBytes();
}

std::vector<uint8_t> getJoinedCommandBytes(const uint64_t joinToken,
                                           const ArenaDefinitions::ArenaStatusType arenaStatusType,
                                           const uint32_t roomId,
                                           const uint16_t entityId,
                                           const uint64_t tick,
                                           const uint64_t seed)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(JOINED_COMMAND_FIELD_COUNT));
    messageWriter.writeUint(joinToken);
    messageWriter.writeUint(ArenaDefinitions::fromArenaStatusType(arenaStatusType));
    messageWriter.writeUint(roomId);
    messageWriter.writeUint(entityId);
    messageWriter.writeUint(tick);
    messageWriter.writeUint(seed);
    return messageWriter.getBytes();
}

std::vector<uint8_t> getSendCommandBytes(const uint32_t roomId,
                                         const uint16_t entityId,
                                         const uint16_t messageType,
                                         const std::vector<uint8_t> &body)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(SEND_COMMAND_FIELD_COUNT));
    messageWriter.writeUint(roomId);
    messageWriter.writeUint(entityId);
    messageWriter.writeUint(messageType);
    messageWriter.writeBinary(body.data(), body.size());
    return messageWriter.getBytes();
}

std::vector<uint8_t> getKickCommandBytes(const uint32_t roomId,
                                         const uint16_t entityId,
                                         const ArenaDefinitions::KickReasonType kickReasonType)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(KICK_COMMAND_FIELD_COUNT));
    messageWriter.writeUint(roomId);
    messageWriter.writeUint(entityId);
    messageWriter.writeUint(ArenaDefinitions::fromKickReasonType(kickReasonType));
    return messageWriter.getBytes();
}

std::vector<uint8_t> getReportCommandBytes(const uint32_t capacity,
                                           const uint32_t playerCount,
                                           const uint32_t tickTimeP99,
                                           const std::vector<ArenaMessages::NodeRoom> &nodeRooms)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(REPORT_COMMAND_FIELD_COUNT));
    messageWriter.writeUint(capacity);
    messageWriter.writeUint(playerCount);
    messageWriter.writeUint(tickTimeP99);
    messageWriter.writeArray(static_cast<uint32_t>(nodeRooms.size()));
    std::for_each(nodeRooms.cbegin(),
                  nodeRooms.cend(),
                  [&messageWriter](const ArenaMessages::NodeRoom &nodeRoom) {
                      // room id and the names of its players
                      messageWriter.writeArray(ArenaDefinitions::NODE_ROOM_FIELD_COUNT);
                      messageWriter.writeUint(nodeRoom.roomId);
                      messageWriter.writeArray(static_cast<uint32_t>(nodeRoom.playerNames.size()));
                      std::for_each(nodeRoom.playerNames.cbegin(),
                                    nodeRoom.playerNames.cend(),
                                    [&messageWriter](const std::string &playerName) {
                                        // write the name
                                        messageWriter.writeString(playerName);
                                    });
                  });
    return messageWriter.getBytes();
}

bool readReportCommand(const zmq::message_t &frame, ArenaMessages::NodeStatus &nodeStatus)
{
    // report is the load and the array of the rooms
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    std::vector<msgpack::object> roomElements;
    ArenaMessages::NodeStatus readStatus;
    if (!readCommandFields(messageReader, frame, REPORT_COMMAND_FIELD_COUNT, elements)
        || !MessageReader::readUint32(elements.at(0), readStatus.capacity)
        || !MessageReader::readUint32(elements.at(1), readStatus.playerCount)
        || !MessageReader::readUint32(elements.at(2), readStatus.tickTimeP99)
        || !MessageReader::readArray(elements.at(3), 0, roomElements)) {
        return false;
    }

    // every room is its id and the names of its players
    const bool roomsRead
        = std::all_of(roomElements.cbegin(),
                      roomElements.cend(),
                      [&readStatus](const msgpack::object &roomElement) {
                          // room must be its id and an array of names
                          std::vector<msgpack::object> fields;
                          std::vector<msgpack::object> nameElements;
                          ArenaMessages::NodeRoom nodeRoom;
                          if (!MessageReader::readArray(roomElement,
                                                        ArenaDefinitions::NODE_ROOM_FIELD_COUNT,
                                                        fields)
                              || !MessageReader::readUint32(fields.at(0), nodeRoom.roomId)
                              || !MessageReader::readArray(fields.at(1), 0, nameElements)) {
                              return false;
                          }

                          // every name must be a string of a valid size
                          const bool namesRead = std::all_of(
                              nameElements.cbegin(),
                              nameElements.cend(),
                              [&nodeRoom](const msgpack::object &nameElement) {
                                  // keep track of the name
                                  std::string playerName;
                                  if (!MessageReader::readString(nameElement,
                                                                 ArenaSettings::MAXIMUM_NAME_SIZE,
                                                                 playerName)) {
                                      return false;
                                  }
                                  nodeRoom.playerNames.push_back(playerName);
                                  return true;
                              });
                          if (!namesRead) {
                              return false;
                          }
                          readStatus.nodeRooms.push_back(nodeRoom);
                          return true;
                      });
    if (!roomsRead) {
        return false;
    }

    // expose the load and the rooms, the endpoints stay as they are
    nodeStatus.capacity = readStatus.capacity;
    nodeStatus.playerCount = readStatus.playerCount;
    nodeStatus.tickTimeP99 = readStatus.tickTimeP99;
    nodeStatus.nodeRooms = readStatus.nodeRooms;
    return true;
}

bool readCommandFields(MessageReader::MessageReader &messageReader,
                       const zmq::message_t &frame,
                       const size_t fieldCount,
                       std::vector<msgpack::object> &elements)
{
    // bytes must decode
    if (messageReader.open(static_cast<const uint8_t *>(frame.data()), frame.size())
        != Definitions::MessageStatusType::DECODED) {
        return false;
    }

    // expose the array
    return MessageReader::readArray(messageReader.getObject(), fieldCount, elements);
}

void unbindInprocEndpoint(Socket::Socket &socket, const Context::Context &context)
{
    // socket must be bound to an in-process endpoint of a context that runs
    const std::string endpoint = socket.getLastEndpoint();
    if (!socket.getOpened() || !Endpoint::isInprocEndpoint(endpoint) || context.getShutDown()) {
        return;
    }

    // free the endpoint
    [[maybe_unused]] const Definitions::SocketStatusType socketStatusType = socket.unbind(endpoint);
}

RoomSimulation::RoomSimulation(Context::Context &context,
                               const Clock::Clock &clock,
                               const std::string_view name,
                               const RoomNodeConfiguration &roomNodeConfiguration,
                               const std::string &pairEndpoint)
    : GenericWorker::GenericWorker(context, clock, name)
    , roomNodeConfiguration(roomNodeConfiguration)
    , pairEndpoint(pairEndpoint)
    , pairSocket(context, Definitions::SocketType::PAIR, std::string(name) + " pair")
    , snapshotSocket(context, Definitions::SocketType::PUB, std::string(name) + " snapshot")
    , spectatorSocket(context, Definitions::SocketType::XPUB, std::string(name) + " spectator")
    , tickClock(roomNodeConfiguration.tickPeriod, ArenaSettings::MAXIMUM_CATCH_UP_TICKS)
    , rooms()
    , watchedRoomIds()
    , stepTimes()
    , roomSequences()
    , spectatorSequences()
    , nextRoomId(1)
    , openedRoomCount(0)
    , stopRequested(false)
    , pairIndex(0)
    , spectatorIndex(0)
    , nextReportTime(std::chrono::milliseconds::zero())
    , statisticsMutex()
    , boundSnapshotEndpoint()
    , boundSpectatorEndpoint()
    , simulationStatistics()
{}

RoomSimulation::~RoomSimulation()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

void RoomSimulation::stop()
{
    // the loop sees the request, the thread pipe only wakes its poll
    this->stopRequested = true;

    // stop the thread
    this->GenericWorker::stop();
}

std::string RoomSimulation::getSnapshotEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundSnapshotEndpoint;
}

std::string RoomSimulation::getSpectatorEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundSpectatorEndpoint;
}

SimulationStatistics RoomSimulation::getSimulationStatistics() const
{
    // expose a copy under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->simulationStatistics;
}

bool RoomSimulation::openSockets(Reactor::Reactor &reactor)
{
    // the loop runs until the next stop request
    this->stopRequested = false;

    // a new run starts with a clean slate
    this->nextRoomId = 1;
    this->openedRoomCount = 0;
    this->roomSequences.clear();
    this->spectatorSequences.clear();
    this->watchedRoomIds.clear();

    // PAIR must connect to the network thread
    if (this->pairSocket.open(getPairOptions(this->roomNodeConfiguration.pairQueueSize))
            != Definitions::SocketStatusType::OPENED
        || this->pairSocket.connect(this->pairEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        // warn the user
        const std::string warningMessage = "RoomSimulation " + this->getName()
                                           + " can not connect its PAIR to " + this->pairEndpoint;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }
    this->pairIndex = reactor.addSocket(this->pairSocket);

    // snapshot PUB must bind
    const std::string snapshotEndpoint = this->roomNodeConfiguration.snapshotEndpoint.empty()
                                             ? Endpoint::getTcpWildcardEndpoint(
                                                   Settings::LOOPBACK_ADDRESS)
                                             : this->roomNodeConfiguration.snapshotEndpoint;
    const std::string startingMessage = "Starting the RoomSimulation on " + snapshotEndpoint;
    Utils::logDebug(startingMessage);
    if (this->snapshotSocket.open() != Definitions::SocketStatusType::OPENED
        || this->snapshotSocket.bind(snapshotEndpoint) != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "RoomSimulation " + this->getName()
                                           + " can not bind its snapshot PUB to "
                                           + snapshotEndpoint;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // spectator XPUB must bind and report every subscription
    const std::string spectatorEndpoint = this->roomNodeConfiguration.spectatorEndpoint.empty()
                                              ? Endpoint::getTcpWildcardEndpoint(
                                                    Settings::LOOPBACK_ADDRESS)
                                              : this->roomNodeConfiguration.spectatorEndpoint;
    SocketOptions::SocketOptions spectatorOptions;
    spectatorOptions.xpubVerbose = true;
    if (this->spectatorSocket.open(spectatorOptions) != Definitions::SocketStatusType::OPENED
        || this->spectatorSocket.bind(spectatorEndpoint) != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "RoomSimulation " + this->getName()
                                           + " can not bind its spectator XPUB to "
                                           + spectatorEndpoint;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }
    this->spectatorIndex = reactor.addSocket(this->spectatorSocket);

    // expose the bound endpoints under the lock
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundSnapshotEndpoint = this->snapshotSocket.getLastEndpoint();
        this->boundSpectatorEndpoint = this->spectatorSocket.getLastEndpoint();
    }

    // start the tick clock and report the node at once
    this->tickClock.start(this->getClock().getTime());
    this->nextReportTime = std::chrono::milliseconds::zero();

    // notify the user
    const std::string startedMessage = "Started the RoomSimulation on "
                                       + this->snapshotSocket.getLastEndpoint();
    Utils::logDebug(startedMessage);

    // sockets opened successfully
    return true;
}

void RoomSimulation::closeSockets()
{
    // notify the user
    Utils::logDebug("Closing the RoomSimulation");

    // end every match, the replays get their end records
    const std::chrono::milliseconds wallTime = this->getClock().getWallTime();
    std::for_each(this->rooms.begin(),
                  this->rooms.end(),
                  [wallTime](std::pair<const uint32_t, std::unique_ptr<Room::Room>> &entry) {
                      // close the match
                      entry.second->close(wallTime);
                  });
    this->rooms.clear();

    // free the bound endpoints, then close the sockets in the thread that owns them
    unbindInprocEndpoint(this->spectatorSocket, this->getContext());
    unbindInprocEndpoint(this->snapshotSocket, this->getContext());
    this->spectatorSocket.close();
    this->snapshotSocket.close();
    this->pairSocket.close();

    // forget the endpoints and the open rooms under the lock
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundSnapshotEndpoint.clear();
        this->boundSpectatorEndpoint.clear();
        this->simulationStatistics.roomCount = 0;
        this->simulationStatistics.playerCount = 0;
        this->simulationStatistics.watchedRoomCount = 0;
    }

    // notify the user
    Utils::logDebug("Closed the RoomSimulation");
}

void RoomSimulation::runLoop(Reactor::Reactor &reactor)
{
    // run until a stop request or the stop flag of the process
    while (!this->stopRequested && Utils::getRunning()) {
        // wait until the next tick is due, a quiet reactor alone would wake only every poll period
        const std::chrono::milliseconds waitTime = std::min(this->tickClock.getTimeUntilNextTick(
                                                                this->getClock().getTime()),
                                                            Settings::POLL_PERIOD_MSEC);

        // poll must not fail, a failed poll would fail again at once
        const Poller::PollStatusType pollStatusType = reactor.runOnce(waitTime);
        if (pollStatusType == Poller::PollStatusType::FAILED
            || pollStatusType == Poller::PollStatusType::TERMINATED) {
            return;
        }
    }
}

void RoomSimulation::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // command of the network thread
    if (socketIndex == this->pairIndex) {
        this->handleCommand(frames);
        return;
    }

    // subscription of a spectator, a message of one frame
    if (socketIndex == this->spectatorIndex && frames.size() == 1) {
        this->handleSubscription(frames.at(0));
    }
}

void RoomSimulation::maintain(const std::chrono::milliseconds currentTime)
{
    // clock must run
    if (!this->tickClock.getStarted()) {
        return;
    }

    // run the due ticks of every room, the tick clock bounds the catch-up
    const std::chrono::milliseconds wallTime = this->getClock().getWallTime();
    const uint32_t dueTickCount = this->tickClock.getDueTicks(currentTime);
    for (uint32_t tickIndex = 0; tickIndex < dueTickCount; ++tickIndex) {
        this->stepRooms(wallTime);
    }

    // keep track of the periods that late wake-ups dropped
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->simulationStatistics.droppedPeriodCount = this->tickClock.getDroppedPeriodCount();
    }

    // report the load to the network thread
    if (currentTime >= this->nextReportTime) {
        this->nextReportTime = currentTime + ArenaSettings::NODE_REPORT_PERIOD_MSEC;
        this->sendReport();
    }
}

void RoomSimulation::handleCommand(std::vector<zmq::message_t> &frames)
{
    // command is one byte and a MessagePack array
    if (frames.size() != 2 || frames.at(0).size() != 1) {
        // warn the user
        const std::string warningMessage = "RoomSimulation " + this->getName()
                                           + " dropped a command of "
                                           + std::to_string(frames.size()) + " frames";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // act on the command
    const ArenaDefinitions::SimulationCommandType simulationCommandType
        = ArenaDefinitions::toSimulationCommandType(
            *static_cast<const uint8_t *>(frames.at(0).data()));
    switch (simulationCommandType) {
    case ArenaDefinitions::SimulationCommandType::JOIN: {
        this->handleJoin(frames.at(1));
        break;
    }
    case ArenaDefinitions::SimulationCommandType::INPUT: {
        this->handleInput(frames.at(1));
        break;
    }
    case ArenaDefinitions::SimulationCommandType::NACK: {
        this->handleNack(frames.at(1));
        break;
    }
    case ArenaDefinitions::SimulationCommandType::LEAVE: {
        this->handleLeave(frames.at(1));
        break;
    }
    case ArenaDefinitions::SimulationCommandType::LOST: {
        this->handleLost(frames.at(1));
        break;
    }
    case ArenaDefinitions::SimulationCommandType::RESUME: {
        this->handleResume(frames.at(1));
        break;
    }
    case ArenaDefinitions::SimulationCommandType::UNKNOWN:
    default: {
        // warn the user
        const std::string warningMessage = "RoomSimulation " + this->getName()
                                           + " dropped a command of an unknown type";
        Utils::logWarning(warningMessage);
        break;
    }
    }
}

void RoomSimulation::handleJoin(const zmq::message_t &frame)
{
    // join is the token, the room id and the name
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    uint64_t joinToken = 0;
    uint32_t roomId = 0;
    std::string name;
    if (!readCommandFields(messageReader, frame, JOIN_COMMAND_FIELD_COUNT, elements)
        || !MessageReader::readUint64(elements.at(0), joinToken)
        || !MessageReader::readUint32(elements.at(1), roomId)
        || !MessageReader::readString(elements.at(2), ArenaSettings::MAXIMUM_NAME_SIZE, name)) {
        // warn the user
        const std::string warningMessage = "RoomSimulation " + this->getName()
                                           + " dropped a malformed join";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // room must be found or opened
    Room::Room *room = this->getJoinRoom(roomId);
    if (room == nullptr) {
        this->sendJoined(joinToken, ArenaDefinitions::ArenaStatusType::NODE_FULL, roomId, 0);
        return;
    }

    // seat the player, a room without a player closes again
    uint16_t entityId = 0;
    const uint32_t joinedRoomId = room->getRoomId();
    const ArenaDefinitions::ArenaStatusType arenaStatusType
        = room->addPlayer(name, this->getClock().getWallTime(), entityId);
    this->closeRoomWhenEmpty(joinedRoomId);
    this->setCounts();

    // answer once the counts hold the seat
    this->sendJoined(joinToken, arenaStatusType, joinedRoomId, entityId);
}

void RoomSimulation::handleInput(const zmq::message_t &frame)
{
    // input is the seat and the bytes of the envelope
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    uint32_t roomId = 0;
    uint16_t entityId = 0;
    std::vector<uint8_t> envelopeBytes;
    if (!readCommandFields(messageReader, frame, INPUT_COMMAND_FIELD_COUNT, elements)
        || !readSeat(elements, roomId, entityId)
        || !MessageReader::readBinary(elements.at(2), Settings::MaximumBinarySize, envelopeBytes)) {
        return;
    }

    // envelope must hold an input
    Envelope::Envelope envelope;
    if (Envelope::readEnvelope(envelopeBytes.data(), envelopeBytes.size(), envelope)
        != Definitions::MessageStatusType::DECODED) {
        return;
    }
    const ArenaMessages::InputMessage inputMessage(envelope.getBody().data(),
                                                   envelope.getBody().size());
    if (!inputMessage.getValid()) {
        return;
    }

    // seat must exist, a session that still sends for a seat that is gone is ended
    const std::map<uint32_t, std::unique_ptr<Room::Room>>::iterator roomIterator = this->rooms.find(
        roomId);
    Room::RoomPlayer roomPlayer;
    if (roomIterator == this->rooms.end()
        || !roomIterator->second->getRoomPlayer(entityId, roomPlayer)) {
        [[maybe_unused]] const bool sent
            = this->sendCommand(ArenaDefinitions::SimulationCommandType::KICK,
                                getKickCommandBytes(roomId,
                                                    entityId,
                                                    ArenaDefinitions::KickReasonType::EXPIRED));
        return;
    }

    // the room checks the input and keeps track of an accepted one
    const ArenaDefinitions::InputVerdictType inputVerdictType
        = roomIterator->second->addInput(entityId, inputMessage);
    if (inputVerdictType == ArenaDefinitions::InputVerdictType::ACCEPTED
        || inputVerdictType == ArenaDefinitions::InputVerdictType::MOVED_LATE) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->simulationStatistics.acceptedInputCount;
        return;
    }

    // keep track of the refusal
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->simulationStatistics.refusedInputCount;
    }

    // a player with the kick count of refused inputs that no honest client sends is a cheater
    if (roomIterator->second->getRoomPlayer(entityId, roomPlayer)
        && roomPlayer.kickScore >= ArenaSettings::KICK_REJECTED_INPUT_COUNT) {
        this->kickPlayer(roomId, entityId, ArenaDefinitions::KickReasonType::CHEATING);
    }
}

void RoomSimulation::handleNack(const zmq::message_t &frame)
{
    // NACK is the seat, the channel and the last tick of the player
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    uint32_t roomId = 0;
    uint16_t entityId = 0;
    uint8_t channel = 0;
    if (!readCommandFields(messageReader, frame, NACK_COMMAND_FIELD_COUNT, elements)
        || !readSeat(elements, roomId, entityId)
        || !MessageReader::readUint8(elements.at(2), channel)) {
        return;
    }

    // room must be known, a request is one flag, so any number of NACKs costs one keyframe a tick
    const std::map<uint32_t, std::unique_ptr<Room::Room>>::iterator roomIterator = this->rooms.find(
        roomId);
    if (roomIterator == this->rooms.end()) {
        return;
    }
    roomIterator->second->requestKeyframe(entityId, ArenaDefinitions::toChannelType(channel));

    // keep track of the NACK
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    ++this->simulationStatistics.nackCount;
}

void RoomSimulation::handleLeave(const zmq::message_t &frame)
{
    // leave is the seat
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    uint32_t roomId = 0;
    uint16_t entityId = 0;
    if (!readCommandFields(messageReader, frame, SEAT_COMMAND_FIELD_COUNT, elements)
        || !readSeat(elements, roomId, entityId)) {
        return;
    }

    // free the seat, a room without a player closes
    const std::map<uint32_t, std::unique_ptr<Room::Room>>::iterator roomIterator = this->rooms.find(
        roomId);
    if (roomIterator == this->rooms.end()) {
        return;
    }
    [[maybe_unused]] const bool removed
        = roomIterator->second->removePlayer(entityId, this->getClock().getWallTime());
    this->closeRoomWhenEmpty(roomId);
    this->setCounts();
}

void RoomSimulation::handleLost(const zmq::message_t &frame)
{
    // lost is the seat
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    uint32_t roomId = 0;
    uint16_t entityId = 0;
    if (!readCommandFields(messageReader, frame, SEAT_COMMAND_FIELD_COUNT, elements)
        || !readSeat(elements, roomId, entityId)) {
        return;
    }

    // the player stands still
    const std::map<uint32_t, std::unique_ptr<Room::Room>>::iterator roomIterator = this->rooms.find(
        roomId);
    if (roomIterator != this->rooms.end()) {
        roomIterator->second->setConnected(entityId, false);
    }
}

void RoomSimulation::handleResume(const zmq::message_t &frame)
{
    // resume is the seat and, for the answer to a rejoin, the join token
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    uint32_t roomId = 0;
    uint16_t entityId = 0;
    uint64_t joinToken = 0;
    if (!readCommandFields(messageReader, frame, SEAT_COMMAND_FIELD_COUNT, elements)
        || !readSeat(elements, roomId, entityId)) {
        return;
    }
    if (elements.size() >= RESUME_COMMAND_FIELD_COUNT
        && !MessageReader::readUint64(elements.at(2), joinToken)) {
        return;
    }

    // the seat must still exist, a rejoin of a seat that is gone is refused
    const std::map<uint32_t, std::unique_ptr<Room::Room>>::iterator roomIterator = this->rooms.find(
        roomId);
    Room::RoomPlayer roomPlayer;
    if (roomIterator == this->rooms.end()
        || !roomIterator->second->getRoomPlayer(entityId, roomPlayer)) {
        if (joinToken != 0) {
            this->sendJoined(joinToken, ArenaDefinitions::ArenaStatusType::NODE_FULL, roomId, 0);
        }
        return;
    }

    // the player gets keyframes of its view and of the room topic again
    roomIterator->second->setConnected(entityId, true);
    roomIterator->second->requestKeyframe(entityId, ArenaDefinitions::ChannelType::PLAYER);
    roomIterator->second->requestKeyframe(entityId, ArenaDefinitions::ChannelType::ROOM);
    if (joinToken != 0) {
        this->sendJoined(joinToken, ArenaDefinitions::ArenaStatusType::RESUMED, roomId, entityId);
    }
}

void RoomSimulation::handleSubscription(const zmq::message_t &frame)
{
    // message is the subscription byte and the topic
    const std::string message(static_cast<const char *>(frame.data()), frame.size());
    if (message.empty()) {
        return;
    }
    static constexpr char subscribeByte = 1;
    static constexpr char unsubscribeByte = 0;
    const bool subscribed = message.at(0) == subscribeByte;
    if (!subscribed && message.at(0) != unsubscribeByte) {
        return;
    }

    // topic must be the spectator topic of a room
    const std::string topic = message.substr(1);
    uint32_t roomId = 0;
    if (!ArenaMessages::readTopicRoomId(topic, ArenaDefinitions::SPECTATOR_TOPIC_PREFIX, roomId)
        || topic != ArenaMessages::getSpectatorTopic(roomId)) {
        return;
    }

    // keep the watched rooms as a bounded set, a hostile subscriber can not grow it
    static constexpr size_t maximumWatchedRoomCount = 1024;
    if (subscribed) {
        if (this->watchedRoomIds.find(roomId) == this->watchedRoomIds.end()
            && this->watchedRoomIds.size() >= maximumWatchedRoomCount) {
            return;
        }
        this->watchedRoomIds.insert(roomId);
    } else {
        this->watchedRoomIds.erase(roomId);
    }

    // the room publishes its feed only while somebody watches
    const std::map<uint32_t, std::unique_ptr<Room::Room>>::iterator roomIterator = this->rooms.find(
        roomId);
    if (roomIterator != this->rooms.end()) {
        roomIterator->second->setWatched(subscribed);
    }
    this->setCounts();
}

void RoomSimulation::stepRooms(const std::chrono::milliseconds wallTime)
{
    // time the work of the tick with the steady clock
    const std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();

    // step every room and send its packets
    std::for_each(this->rooms.begin(),
                  this->rooms.end(),
                  [this, wallTime](std::pair<const uint32_t, std::unique_ptr<Room::Room>> &entry) {
                      // run the tick of the room
                      std::vector<Room::RoomPacket> roomPackets;
                      entry.second->step(wallTime, roomPackets);
                      std::for_each(roomPackets.cbegin(),
                                    roomPackets.cend(),
                                    [this, &entry](const Room::RoomPacket &roomPacket) {
                                        // send the packet to its channel
                                        this->sendPacket(entry.first, roomPacket);
                                    });
                  });

    // keep track of the time of the step
    const std::chrono::steady_clock::time_point endTime = std::chrono::steady_clock::now();
    this->setStepTime(static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(endTime - startTime).count()));
}

void RoomSimulation::sendPacket(const uint32_t roomId, const Room::RoomPacket &roomPacket)
{
    // count the snapshot
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        switch (ArenaDefinitions::toArenaMessageType(roomPacket.messageType)) {
        case ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME:
        case ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME: {
            ++this->simulationStatistics.keyframeCount;
            this->simulationStatistics.snapshotByteCount += roomPacket.body.size();
            break;
        }
        case ArenaDefinitions::ArenaMessageType::SPECTATOR_KEYFRAME: {
            ++this->simulationStatistics.keyframeCount;
            ++this->simulationStatistics.spectatorFrameCount;
            this->simulationStatistics.snapshotByteCount += roomPacket.body.size();
            break;
        }
        case ArenaDefinitions::ArenaMessageType::ROOM_DELTA:
        case ArenaDefinitions::ArenaMessageType::PLAYER_DELTA: {
            ++this->simulationStatistics.deltaCount;
            this->simulationStatistics.snapshotByteCount += roomPacket.body.size();
            break;
        }
        default: {
            break;
        }
        }
    }

    // a player gets its packet over the network thread, which owns the sessions
    if (roomPacket.channelType == ArenaDefinitions::ChannelType::PLAYER) {
        [[maybe_unused]] const bool sent
            = this->sendCommand(ArenaDefinitions::SimulationCommandType::SEND,
                                getSendCommandBytes(roomId,
                                                    roomPacket.entityId,
                                                    roomPacket.messageType,
                                                    roomPacket.body));
        return;
    }

    // the room topic has two frames and its sequence is the request id
    const std::chrono::milliseconds wallTime = this->getClock().getWallTime();
    std::vector<zmq::message_t> frames;
    if (roomPacket.channelType == ArenaDefinitions::ChannelType::ROOM) {
        const Envelope::Envelope envelope(roomPacket.messageType,
                                          ++this->roomSequences[roomId],
                                          wallTime,
                                          roomPacket.body);
        if (!envelope.getValid()) {
            return;
        }
        const std::string topic = ArenaMessages::getRoomTopic(roomId);
        frames.emplace_back(topic.data(), topic.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());

        // a PUB never blocks, a slow subscriber loses messages and asks for a keyframe
        [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
            = this->snapshotSocket.send(frames, true);
        return;
    }

    // the spectator topic has one frame: the topic, the byte 00 and the envelope
    if (roomPacket.channelType == ArenaDefinitions::ChannelType::SPECTATOR) {
        const Envelope::Envelope envelope(roomPacket.messageType,
                                          ++this->spectatorSequences[roomId],
                                          wallTime,
                                          roomPacket.body);
        if (!envelope.getValid()) {
            return;
        }
        const std::string topic = ArenaMessages::getSpectatorTopic(roomId);
        std::vector<uint8_t> payload(topic.cbegin(), topic.cend());
        payload.push_back(0);
        payload.insert(payload.end(), envelope.getBytes().cbegin(), envelope.getBytes().cend());
        frames.emplace_back(payload.data(), payload.size());

        // an XPUB never blocks either, a spectator keyframe replaces any one that was lost
        [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
            = this->spectatorSocket.send(frames, true);
    }
}

void RoomSimulation::sendReport()
{
    // describe the open rooms with the names of their players
    std::vector<ArenaMessages::NodeRoom> nodeRooms;
    uint32_t playerCount = 0;
    std::for_each(this->rooms.cbegin(),
                  this->rooms.cend(),
                  [&nodeRooms, &playerCount](
                      const std::pair<const uint32_t, std::unique_ptr<Room::Room>> &entry) {
                      // room id and the names of the seated players, the lost ones included
                      ArenaMessages::NodeRoom nodeRoom;
                      nodeRoom.roomId = entry.first;
                      const std::vector<Room::RoomPlayer> roomPlayers = entry.second
                                                                            ->getRoomPlayers();
                      std::transform(roomPlayers.cbegin(),
                                     roomPlayers.cend(),
                                     std::back_inserter(nodeRoom.playerNames),
                                     [](const Room::RoomPlayer &roomPlayer) {
                                         // expose the name
                                         return roomPlayer.name;
                                     });
                      playerCount += static_cast<uint32_t>(roomPlayers.size());
                      nodeRooms.push_back(nodeRoom);
                  });

    // the node can open the rooms that it has not opened yet
    const size_t openRoomCount = this->rooms.size();
    const uint32_t capacity = static_cast<uint32_t>(
        this->roomNodeConfiguration.maximumRoomCount > openRoomCount
            ? this->roomNodeConfiguration.maximumRoomCount - openRoomCount
            : 0);
    uint64_t tickTimeP99 = 0;
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        tickTimeP99 = this->simulationStatistics.tickTimeP99;
    }
    const std::vector<uint8_t> reportBytes = getReportCommandBytes(capacity,
                                                                   playerCount,
                                                                   static_cast<uint32_t>(
                                                                       tickTimeP99),
                                                                   nodeRooms);
    if (reportBytes.empty()) {
        // warn the user
        const std::string warningMessage = "RoomSimulation " + this->getName()
                                           + " can not describe its rooms, the report is skipped";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // a report that is dropped is replaced by the next one
    [[maybe_unused]] const bool sent
        = this->sendCommand(ArenaDefinitions::SimulationCommandType::REPORT, reportBytes);
}

bool RoomSimulation::sendCommand(const ArenaDefinitions::SimulationCommandType simulationCommandType,
                                 const std::vector<uint8_t> &body)
{
    // message must be built
    if (body.empty()) {
        return false;
    }

    // send the command byte and the array without blocking the tick
    const uint8_t commandByte = ArenaDefinitions::fromSimulationCommandType(simulationCommandType);
    std::vector<zmq::message_t> frames;
    frames.emplace_back(&commandByte, 1);
    frames.emplace_back(body.data(), body.size());
    const Definitions::SocketStatusType socketStatusType = this->pairSocket.send(frames, true);
    if (socketStatusType == Definitions::SocketStatusType::SENT) {
        return true;
    }

    // warn the user, the network thread is gone or does not keep up
    if (socketStatusType != Definitions::SocketStatusType::TERMINATED) {
        const std::string warningMessage = "RoomSimulation " + this->getName()
                                           + " dropped a command for the network thread: "
                                           + std::string(
                                               Definitions::fromSocketStatusType(socketStatusType));
        Utils::logWarning(warningMessage);
    }
    return false;
}

void RoomSimulation::sendJoined(const uint64_t joinToken,
                                const ArenaDefinitions::ArenaStatusType arenaStatusType,
                                const uint32_t roomId,
                                const uint16_t entityId)
{
    // the answer carries the tick and the seed of the room
    const std::map<uint32_t, std::unique_ptr<Room::Room>>::iterator roomIterator = this->rooms.find(
        roomId);
    const bool roomOpen = roomIterator != this->rooms.end();
    const uint64_t tick = roomOpen ? roomIterator->second->getTick() : 0;
    const uint64_t seed = roomOpen ? roomIterator->second->getSeed() : 0;
    if (this->sendCommand(
            ArenaDefinitions::SimulationCommandType::JOINED,
            getJoinedCommandBytes(joinToken, arenaStatusType, roomId, entityId, tick, seed))) {
        return;
    }

    // a new seat that nobody learns about would stand in the room for ever, it goes back
    if (arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED && roomOpen) {
        [[maybe_unused]] const bool removed
            = roomIterator->second->removePlayer(entityId, this->getClock().getWallTime());
        this->closeRoomWhenEmpty(roomId);
        this->setCounts();
    }
}

Room::Room *RoomSimulation::getJoinRoom(const uint32_t roomId)
{
    // a named room is joined or opened
    if (roomId != 0) {
        const std::map<uint32_t, std::unique_ptr<Room::Room>>::iterator roomIterator
            = this->rooms.find(roomId);
        if (roomIterator != this->rooms.end()) {
            return roomIterator->second.get();
        }
        return this->openRoom(roomId);
    }

    // any room with a free seat
    const std::map<uint32_t, std::unique_ptr<Room::Room>>::iterator freeRoomIterator
        = std::find_if(this->rooms.begin(),
                       this->rooms.end(),
                       [](const std::pair<const uint32_t, std::unique_ptr<Room::Room>> &entry) {
                           // room must have a free seat
                           return entry.second->getPlayerCount() < entry.second->getCapacity();
                       });
    if (freeRoomIterator != this->rooms.end()) {
        return freeRoomIterator->second.get();
    }

    // node must have space for one more room
    if (this->rooms.size() >= this->roomNodeConfiguration.maximumRoomCount) {
        return nullptr;
    }

    // open a new room under the next free id, the rooms are fewer than the ids
    while (this->rooms.find(this->nextRoomId) != this->rooms.end() || this->nextRoomId == 0) {
        ++this->nextRoomId;
    }
    return this->openRoom(this->nextRoomId);
}

Room::Room *RoomSimulation::openRoom(const uint32_t roomId)
{
    // node must have space for one more room
    if (this->rooms.size() >= this->roomNodeConfiguration.maximumRoomCount) {
        return nullptr;
    }

    // the seed of a room counts up from the seed of the node
    const uint64_t seed = this->roomNodeConfiguration.seed + this->openedRoomCount;
    ++this->openedRoomCount;
    Room::Room *room = new Room::Room(roomId, seed, this->roomNodeConfiguration.roomCapacity);
    this->rooms[roomId].reset(room);

    // record the match when the node has a directory for replays
    if (!this->roomNodeConfiguration.recordDirectory.empty()
        && !room->startRecording(this->roomNodeConfiguration.recordDirectory,
                                 this->roomNodeConfiguration.tickPeriod,
                                 this->getClock().getWallTime())) {
        // warn the user
        const std::string warningMessage = "RoomSimulation " + this->getName() + " opened room "
                                           + std::to_string(roomId) + " without a replay";
        Utils::logWarning(warningMessage);
    }

    // spectators that subscribed before the room opened get its feed
    room->setWatched(this->watchedRoomIds.find(roomId) != this->watchedRoomIds.end());

    // notify the user
    const std::string openedMessage = "Opened room " + std::to_string(roomId) + " with the seed "
                                      + std::to_string(seed);
    Utils::logDebug(openedMessage);
    return room;
}

void RoomSimulation::closeRoomWhenEmpty(const uint32_t roomId)
{
    // room must be open and without players
    const std::map<uint32_t, std::unique_ptr<Room::Room>>::iterator roomIterator = this->rooms.find(
        roomId);
    if (roomIterator == this->rooms.end() || roomIterator->second->getPlayerCount() != 0) {
        return;
    }

    // end the match and forget the topics
    roomIterator->second->close(this->getClock().getWallTime());
    this->rooms.erase(roomIterator);
    this->roomSequences.erase(roomId);
    this->spectatorSequences.erase(roomId);

    // notify the user
    const std::string closedMessage = "Closed room " + std::to_string(roomId);
    Utils::logDebug(closedMessage);
}

void RoomSimulation::kickPlayer(const uint32_t roomId,
                                const uint16_t entityId,
                                const ArenaDefinitions::KickReasonType kickReasonType)
{
    // the seat is free at once
    const std::map<uint32_t, std::unique_ptr<Room::Room>>::iterator roomIterator = this->rooms.find(
        roomId);
    if (roomIterator != this->rooms.end()) {
        [[maybe_unused]] const bool removed
            = roomIterator->second->removePlayer(entityId, this->getClock().getWallTime());
    }
    this->closeRoomWhenEmpty(roomId);

    // keep track of the kick
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->simulationStatistics.kickCount;
    }
    this->setCounts();

    // the network thread ends the session, a lost kick is repeated by the next input of the session
    [[maybe_unused]] const bool sent
        = this->sendCommand(ArenaDefinitions::SimulationCommandType::KICK,
                            getKickCommandBytes(roomId, entityId, kickReasonType));
}

void RoomSimulation::setStepTime(const uint64_t stepTime)
{
    // keep the latest step times
    static constexpr size_t stepTimeWindow = 1000;
    this->stepTimes.push_back(stepTime);
    if (this->stepTimes.size() > stepTimeWindow) {
        this->stepTimes.pop_front();
    }

    // rank the step times outside the lock
    static constexpr size_t medianPercent = 50;
    static constexpr size_t tailPercent = 99;
    std::vector<uint64_t> sortedStepTimes(this->stepTimes.cbegin(), this->stepTimes.cend());
    std::sort(sortedStepTimes.begin(), sortedStepTimes.end());
    const uint64_t tickTimeP50 = getPercentile(sortedStepTimes, medianPercent);
    const uint64_t tickTimeP99 = getPercentile(sortedStepTimes, tailPercent);
    const bool overBudget = stepTime > static_cast<uint64_t>(
                                std::chrono::duration_cast<std::chrono::microseconds>(
                                    ArenaSettings::TICK_BUDGET_MSEC)
                                    .count());

    // expose the counters under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    ++this->simulationStatistics.tickCount;
    this->simulationStatistics.tickTimeP50 = tickTimeP50;
    this->simulationStatistics.tickTimeP99 = tickTimeP99;
    if (overBudget) {
        ++this->simulationStatistics.overBudgetCount;
    }
}

void RoomSimulation::setCounts()
{
    // count the rooms, the players and the watched rooms
    uint64_t playerCount = 0;
    uint64_t watchedRoomCount = 0;
    std::for_each(this->rooms.cbegin(),
                  this->rooms.cend(),
                  [&playerCount, &watchedRoomCount](
                      const std::pair<const uint32_t, std::unique_ptr<Room::Room>> &entry) {
                      // keep track of the players and the spectators of the room
                      playerCount += entry.second->getPlayerCount();
                      if (entry.second->getWatched()) {
                          ++watchedRoomCount;
                      }
                  });

    // expose the counters under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->simulationStatistics.roomCount = this->rooms.size();
    this->simulationStatistics.playerCount = playerCount;
    this->simulationStatistics.watchedRoomCount = watchedRoomCount;
}

} // namespace netcom::RoomSimulation
