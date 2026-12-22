#include "../include/Lobby.h"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <utility>

#include "../../../core/include/Endpoint.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../security/include/CurveKeyPair.h"
#include "../../../security/include/CurveKeys.h"
#include "../../../security/include/KeyStore.h"
#include "../include/ArenaDefinitions.h"

namespace netcom::Lobby {

namespace {

/*
 * Get the bytes of a frame.
 */
[[nodiscard]] std::string getFrameText(const zmq::message_t &frame)
{
    // expose a copy of the bytes
    return std::string(static_cast<const char *>(frame.data()), frame.size());
}

/*
 * Get the bytes of a text.
 */
[[nodiscard]] std::vector<uint8_t> getTextBytes(const std::string &text)
{
    // expose a copy of the bytes
    return std::vector<uint8_t>(text.cbegin(), text.cend());
}

} // namespace

Lobby::Lobby(Context::Context &context,
             const Clock::Clock &clock,
             const std::string_view name,
             const LobbyConfiguration &lobbyConfiguration)
    : GenericWorker::GenericWorker(context, clock, name)
    , lobbyConfiguration(lobbyConfiguration)
    , commandEndpoint(Endpoint::getInprocEndpoint(std::string(name) + ".spectators"))
    , routerSocket(context, Definitions::SocketType::ROUTER, name)
    , commandSocket(context, Definitions::SocketType::PAIR, name)
    , spectatorProxy(nullptr)
    , tokenAuthority(nullptr)
    , heartbeatTracker(ArenaSettings::NODE_TIMEOUT_MSEC)
    , workerSelector(WorkerSelector::SelectionStrategyType::LEAST_LOADED, lobbyConfiguration.seed)
    , nodeEntries()
    , roomEntries()
    , reservations()
    , peerLimits()
    , serverPublicKey()
    , wantedSpectatorEndpoints()
    , announcedSpectatorEndpoints()
    , workStatistics()
    , boundSpectatorEndpoint()
    , nextRoomId(1)
    , routerIndex(0)
    , statisticsMutex()
    , boundEndpoint()
    , lobbyStatistics()
{}

Lobby::~Lobby()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

std::string Lobby::getEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundEndpoint;
}

std::string Lobby::getSpectatorEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundSpectatorEndpoint;
}

std::string Lobby::getServerKey() const
{
    // expose the public key under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->serverPublicKey;
}

LobbyStatistics Lobby::getLobbyStatistics() const
{
    // expose a copy under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->lobbyStatistics;
}

bool Lobby::openSockets(Reactor::Reactor &reactor)
{
    // notify the user
    const std::string startingDebugMessage = "Starting the Lobby on "
                                             + this->lobbyConfiguration.endpoint;
    Utils::logDebug(startingDebugMessage);

    // a ticket key must have the size of the authentication key, no key places open rooms
    if (!this->lobbyConfiguration.ticketKey.empty()) {
        if (this->lobbyConfiguration.ticketKey.size() != ArenaSettings::TICKET_KEY_SIZE) {
            // warn the user
            const std::string warningMessage = "Lobby " + this->getName()
                                               + " needs a ticket key of "
                                               + std::to_string(ArenaSettings::TICKET_KEY_SIZE)
                                               + " bytes";
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }
        this->tokenAuthority.reset(
            new TokenAuthority::TokenAuthority(this->getClock(),
                                               this->lobbyConfiguration.ticketKey,
                                               ArenaSettings::TICKET_LIFETIME_MSEC));
    } else {
        // warn the user
        const std::string warningMessage
            = "Lobby " + this->getName()
              + " has no ticket key, it accepts node reports without a "
                "node token and places open rooms";
        Utils::logWarning(warningMessage);
    }

    // the lobby is the CURVE server of its players and nodes, anybody may connect
    SocketOptions::SocketOptions routerOptions;
    routerOptions.routerMandatory = true;
    std::string publicKey;
    if (!this->lobbyConfiguration.keyDirectory.empty()) {
        const KeyStore::KeyStore keyStore(this->lobbyConfiguration.keyDirectory);
        CurveKeyPair::CurveKeyPair curveKeyPair;
        const CurveKeys::KeyStatusType keyStatusType
            = keyStore.loadKeyPair(std::string(ArenaDefinitions::LOBBY_KEY_NAME), curveKeyPair);
        if (keyStatusType != CurveKeys::KeyStatusType::VALID) {
            // warn the user
            const std::string warningMessage = "Lobby " + this->getName()
                                               + " can not load its key pair: "
                                               + std::string(
                                                   CurveKeys::fromKeyStatusType(keyStatusType));
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }
        routerOptions.mechanismType = Definitions::MechanismType::CURVE;
        routerOptions.curveServer = true;
        routerOptions.curvePublicKey = curveKeyPair.publicKey;
        routerOptions.curveSecretKey = curveKeyPair.secretKey;
        publicKey = curveKeyPair.publicKey;
    }

    // bind the ROUTER of the players and the nodes
    if (this->routerSocket.open(routerOptions) != Definitions::SocketStatusType::OPENED
        || this->routerSocket.bind(this->lobbyConfiguration.endpoint)
               != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "Lobby " + this->getName()
                                           + " can not bind its ROUTER to "
                                           + this->lobbyConfiguration.endpoint;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }
    this->routerIndex = reactor.addSocket(this->routerSocket);

    // start the spectator proxy from this thread, so this thread owns its thread pipe
    std::string spectatorEndpoint;
    if (!this->lobbyConfiguration.spectatorEndpoint.empty()) {
        if (this->commandSocket.open() != Definitions::SocketStatusType::OPENED
            || this->commandSocket.bind(this->commandEndpoint)
                   != Definitions::SocketStatusType::BOUND) {
            return false;
        }
        this->spectatorProxy.reset(
            new SpectatorProxy::SpectatorProxy(this->getContext(),
                                               this->getClock(),
                                               this->getName() + ".proxy",
                                               this->lobbyConfiguration.spectatorEndpoint,
                                               this->commandEndpoint));
        if (!this->spectatorProxy->start()) {
            this->spectatorProxy.reset(nullptr);
            return false;
        }
        spectatorEndpoint = this->spectatorProxy->getSpectatorEndpoint();
    }

    // expose the bound endpoints and the public key under the lock
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundEndpoint = this->routerSocket.getLastEndpoint();
        this->boundSpectatorEndpoint = spectatorEndpoint;
        this->serverPublicKey = publicKey;
    }
    this->publishStatistics();

    // notify the user
    const std::string startedDebugMessage = "Started the Lobby on "
                                            + this->routerSocket.getLastEndpoint();
    Utils::logDebug(startedDebugMessage);

    // sockets opened successfully
    return true;
}

void Lobby::closeSockets()
{
    // notify the user
    Utils::logDebug("Closing the Lobby");

    // stop the proxy in the thread that started it
    if (this->spectatorProxy != nullptr) {
        this->spectatorProxy->stop();
        this->spectatorProxy.reset(nullptr);
    }

    // free the in-process endpoint before the socket closes, so a restart finds it free
    if (this->commandSocket.getOpened() && !this->getContext().getShutDown()) {
        [[maybe_unused]] const Definitions::SocketStatusType unbindStatusType
            = this->commandSocket.unbind(this->commandEndpoint);
    }
    this->commandSocket.close();
    this->routerSocket.close();

    // forget the state of this run, a restart begins empty and a worker index is never used again
    std::for_each(this->nodeEntries.cbegin(),
                  this->nodeEntries.cend(),
                  [this](const std::pair<const uint32_t, NodeEntry> &nodeEntry) {
                      this->workerSelector.removeWorker(nodeEntry.second.workerIndex);
                      this->heartbeatTracker.removePeer(std::to_string(nodeEntry.first));
                  });
    this->nodeEntries.clear();
    this->roomEntries.clear();
    this->reservations.clear();
    this->peerLimits.clear();
    this->wantedSpectatorEndpoints.clear();
    this->announcedSpectatorEndpoints.clear();
    this->tokenAuthority.reset(nullptr);

    // forget the endpoints, the counters stay for a last read
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundEndpoint.clear();
        this->boundSpectatorEndpoint.clear();
    }

    // notify the user
    Utils::logDebug("Closed the Lobby");
}

void Lobby::onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                              std::vector<zmq::message_t> &frames)
{
    // message must start with the routing id of the peer
    if (frames.empty()) {
        ++this->workStatistics.malformedCount;
        this->publishStatistics();
        return;
    }
    const std::string peerId = getFrameText(frames.at(0));

    // peer must not send faster than its bucket refills, a flood is dropped without an answer
    if (!this->getPeerAllowed(peerId, this->getClock().getTime())) {
        ++this->workStatistics.rateLimitedCount;
        this->publishStatistics();
        return;
    }

    // message must be the routing id and one envelope
    if (frames.size() != 2) {
        ++this->workStatistics.malformedCount;
        this->publishStatistics();
        return;
    }

    // envelope must decode
    Envelope::Envelope envelope;
    const Definitions::MessageStatusType messageStatusType
        = Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                 frames.at(1).size(),
                                 envelope);
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        ++this->workStatistics.malformedCount;
        this->sendErrorResponse(peerId, messageStatusType, 0);
        this->publishStatistics();
        return;
    }

    // handle the message by its type
    const uint16_t messageType = envelope.getMessageType();
    if (messageType
        == ArenaDefinitions::fromArenaMessageType(
            ArenaDefinitions::ArenaMessageType::MATCH_REQUEST)) {
        this->handleMatchRequest(peerId, envelope);
    } else if (messageType
               == ArenaDefinitions::fromArenaMessageType(
                   ArenaDefinitions::ArenaMessageType::NODE_REPORT)) {
        this->handleNodeReport(peerId, envelope);
    } else {
        ++this->workStatistics.unsupportedCount;
        this->sendErrorResponse(peerId,
                                Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE,
                                envelope.getRequestId());
    }
    this->publishStatistics();
}

void Lobby::maintain(const std::chrono::milliseconds currentTime)
{
    // a node that fell silent is dead, its players get new rooms once
    const std::vector<std::string> expiredNodes = this->heartbeatTracker.getExpiredPeers(
        currentTime);
    std::for_each(expiredNodes.cbegin(),
                  expiredNodes.cend(),
                  [this, currentTime](const std::string &expiredNode) {
                      uint32_t nodeId = 0;
                      if (Utils::parseUint32(expiredNode, nodeId)) {
                          this->replaceNode(nodeId, currentTime);
                      }
                  });

    // a reservation that nobody claimed is given up
    std::map<std::string, Reservation>::iterator reservationIterator = this->reservations.begin();
    while (reservationIterator != this->reservations.end()) {
        if (currentTime >= reservationIterator->second.expiryTime) {
            reservationIterator = this->reservations.erase(reservationIterator);
        } else {
            ++reservationIterator;
        }
    }

    // a ticket that nobody used frees its seat, a room that nobody reached frees its credit
    std::vector<uint32_t> emptyRoomIds;
    std::for_each(this->roomEntries.begin(),
                  this->roomEntries.end(),
                  [&emptyRoomIds, currentTime](std::pair<const uint32_t, RoomEntry> &roomPair) {
                      RoomEntry &roomEntry = roomPair.second;
                      roomEntry.pendingSeats
                          .erase(std::remove_if(roomEntry.pendingSeats.begin(),
                                                roomEntry.pendingSeats.end(),
                                                [currentTime](const PendingSeat &pendingSeat) {
                                                    return currentTime >= pendingSeat.expiryTime;
                                                }),
                                 roomEntry.pendingSeats.end());
                      roomEntry.pendingCount = roomEntry.pendingSeats.size();
                      if (!roomEntry.reported && roomEntry.pendingSeats.empty()
                          && currentTime - roomEntry.placedTime
                                 >= ArenaSettings::TICKET_LIFETIME_MSEC) {
                          emptyRoomIds.push_back(roomEntry.roomId);
                      }
                  });
    std::for_each(emptyRoomIds.cbegin(), emptyRoomIds.cend(), [this](const uint32_t roomId) {
        this->removeRoom(roomId);
    });

    // a peer that was silent for the deactivation period loses its rate limit
    this->removeIdlePeers(currentTime);

    // keep the proxy in step with the nodes
    this->syncSpectators();
    this->publishStatistics();
}

bool Lobby::getPeerAllowed(const std::string &peerId, const std::chrono::milliseconds currentTime)
{
    // a known peer is checked against its bucket
    std::map<std::string, PeerLimit>::iterator peerLimitIterator = this->peerLimits.find(peerId);
    if (peerLimitIterator == this->peerLimits.end()) {
        // the table is bounded, a new peer that finds it full of active peers is refused
        static constexpr size_t peerLimitCount = 4096;
        if (this->peerLimits.size() >= peerLimitCount) {
            this->removeIdlePeers(currentTime);
        }
        if (this->peerLimits.size() >= peerLimitCount) {
            return false;
        }
        peerLimitIterator = this->peerLimits.emplace(peerId, PeerLimit()).first;
        peerLimitIterator->second.rateLimiter.reset(
            new RateLimiter::RateLimiter(Settings::MAXIMUM_PEER_BURST_COUNT,
                                         Settings::PEER_REFILL_PERIOD_MSEC));
    }

    // every message keeps the peer active, a dropped one too
    peerLimitIterator->second.seenTime = currentTime;
    return peerLimitIterator->second.rateLimiter->getAllowed(currentTime);
}

void Lobby::removeIdlePeers(const std::chrono::milliseconds currentTime)
{
    // a peer that was silent for the deactivation period starts with a full bucket again
    std::map<std::string, PeerLimit>::iterator peerLimitIterator = this->peerLimits.begin();
    while (peerLimitIterator != this->peerLimits.end()) {
        if (currentTime - peerLimitIterator->second.seenTime
            >= Settings::PEER_DEACTIVATION_PERIOD_MSEC) {
            peerLimitIterator = this->peerLimits.erase(peerLimitIterator);
        } else {
            ++peerLimitIterator;
        }
    }
}

void Lobby::handleMatchRequest(const std::string &peerId, const Envelope::Envelope &envelope)
{
    // request must decode
    const uint64_t requestId = envelope.getRequestId();
    const ArenaMessages::MatchRequest matchRequest(envelope.getBody().data(),
                                                   envelope.getBody().size());
    if (!matchRequest.getValid()) {
        ++this->workStatistics.malformedCount;
        this->sendErrorResponse(peerId, matchRequest.getMessageStatusType(), requestId);
        return;
    }

    // every refusal is a match response with its status
    ArenaMessages::MatchResult matchResult;
    if (matchRequest.getVersion() < ArenaDefinitions::MINIMUM_ARENA_PROTOCOL_VERSION
        || matchRequest.getVersion() > ArenaDefinitions::ARENA_PROTOCOL_VERSION) {
        ++this->workStatistics.refusedMatchCount;
        matchResult.arenaStatusType = ArenaDefinitions::ArenaStatusType::UNSUPPORTED_VERSION;
        this->sendMatchResponse(peerId, requestId, matchResult);
        return;
    }
    const std::string playerName = matchRequest.getName();
    if (!ArenaMessages::getNameValid(playerName)) {
        ++this->workStatistics.refusedMatchCount;
        matchResult.arenaStatusType = ArenaDefinitions::ArenaStatusType::NAME_INVALID;
        this->sendMatchResponse(peerId, requestId, matchResult);
        return;
    }

    // a player of a dead node claims its reservation, one that expired or lost its room starts afresh
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    uint32_t roomId = 0;
    bool replaced = false;
    const std::map<std::string, Reservation>::iterator reservationIterator = this->reservations.find(
        playerName);
    if (reservationIterator != this->reservations.end()) {
        const uint32_t reservedRoomId = reservationIterator->second.roomId;
        this->reservations.erase(reservationIterator);
        if (this->roomEntries.find(reservedRoomId) != this->roomEntries.end()) {
            roomId = reservedRoomId;
            replaced = true;
        }
    }

    // a player that asks again gets its room again, a retry never takes a second seat
    if (roomId == 0) {
        [[maybe_unused]] const bool known = this->getRoomOfName(playerName, roomId);
    }

    // fill the open rooms first, then place a new room on the least loaded node
    if (roomId == 0 && !this->getRoomWithSeat(roomId)) {
        ++this->workStatistics.refusedMatchCount;
        ++this->workStatistics.noNodeCount;
        matchResult.arenaStatusType = ArenaDefinitions::ArenaStatusType::NO_NODE;
        this->sendMatchResponse(peerId, requestId, matchResult);
        return;
    }

    // the answer carries the endpoints of the node and a ticket for this name, node and room
    if (!this->getMatchResult(roomId, playerName, replaced, matchResult)) {
        ++this->workStatistics.refusedMatchCount;
        this->sendErrorResponse(peerId, Definitions::MessageStatusType::BUSY, requestId);
        return;
    }

    // the seat waits for the join until the ticket expires
    this->setPendingSeat(roomId, playerName, currentTime + ArenaSettings::TICKET_LIFETIME_MSEC);
    ++this->workStatistics.matchCount;
    this->sendMatchResponse(peerId, requestId, matchResult);
}

void Lobby::handleNodeReport(const std::string &peerId, const Envelope::Envelope &envelope)
{
    // report must decode and name a node with a command endpoint
    const ArenaMessages::NodeReport nodeReport(envelope.getBody().data(), envelope.getBody().size());
    if (!nodeReport.getValid() || nodeReport.getNodeStatus().nodeId == 0
        || nodeReport.getNodeStatus().commandEndpoint.empty()) {
        ++this->workStatistics.malformedCount;
        return;
    }
    ArenaMessages::NodeStatus nodeStatus = nodeReport.getNodeStatus();
    const uint32_t nodeId = nodeStatus.nodeId;

    // with a ticket key the report must carry the node token, bound to the command endpoint
    if (this->tokenAuthority != nullptr) {
        TokenAuthority::Token token;
        bool accepted = TokenAuthority::readToken(nodeStatus.token.data(),
                                                  nodeStatus.token.size(),
                                                  token);
        if (accepted) {
            accepted = token.subject == ArenaMessages::getNodeSubject(nodeId)
                       && this->tokenAuthority->verify(token,
                                                       ArenaDefinitions::NODE_TOKEN_AUDIENCE,
                                                       getTextBytes(nodeStatus.commandEndpoint))
                              == TokenAuthority::TokenStatusType::VALID;
        }
        if (!accepted) {
            // keep track of the refusals
            ++this->workStatistics.refusedReportCount;

            // warn the user
            const std::string warningMessage = "Lobby " + this->getName()
                                               + " refused a report of node "
                                               + std::to_string(nodeId)
                                               + " without a valid node token";
            Utils::logWarning(warningMessage);

            // do not proceed further
            return;
        }
    }
    nodeStatus.token.clear();

    // a new node gets a worker, the table of nodes is bounded
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    std::map<uint32_t, NodeEntry>::iterator nodeIterator = this->nodeEntries.find(nodeId);
    const bool newNode = nodeIterator == this->nodeEntries.end();
    if (newNode) {
        if (this->nodeEntries.size() >= ArenaSettings::MAXIMUM_NODE_COUNT) {
            // keep track of the refusals
            ++this->workStatistics.refusedReportCount;

            // warn the user
            const std::string warningMessage = "Lobby " + this->getName() + " refused node "
                                               + std::to_string(nodeId) + ", it knows "
                                               + std::to_string(this->nodeEntries.size())
                                               + " nodes already";
            Utils::logWarning(warningMessage);

            // do not proceed further
            return;
        }
        NodeEntry newEntry;
        newEntry.workerIndex = this->workerSelector.addWorker();
        nodeIterator = this->nodeEntries.emplace(nodeId, newEntry).first;

        // notify the user
        const std::string debugMessage = "Lobby " + this->getName() + " knows node "
                                         + std::to_string(nodeId);
        Utils::logDebug(debugMessage);
    }

    // a node that moved its spectator feed is reconnected
    if (!newNode
        && nodeIterator->second.nodeStatus.spectatorEndpoint != nodeStatus.spectatorEndpoint) {
        this->wantedSpectatorEndpoints.erase(nodeIterator->second.nodeStatus.spectatorEndpoint);
    }
    nodeIterator->second.peerId = peerId;
    nodeIterator->second.nodeStatus = nodeStatus;
    if (!nodeStatus.spectatorEndpoint.empty()) {
        this->wantedSpectatorEndpoints.insert(nodeStatus.spectatorEndpoint);
    }
    this->heartbeatTracker.setSeen(std::to_string(nodeId), currentTime);

    // rooms and credit follow the report
    this->applyNodeRooms(nodeId, currentTime);
    this->syncSpectators();
}

bool Lobby::getRoomWithSeat(uint32_t &roomId)
{
    // fill the oldest open room first, a room of a living node with a free seat
    const std::map<uint32_t, RoomEntry>::const_iterator openRoomIterator
        = std::find_if(this->roomEntries.cbegin(),
                       this->roomEntries.cend(),
                       [this](const std::pair<const uint32_t, RoomEntry> &roomPair) {
                           return this->nodeEntries.find(roomPair.second.nodeId)
                                      != this->nodeEntries.end()
                                  && getUsedSeatCount(roomPair.second)
                                         < this->lobbyConfiguration.roomPlayerCount;
                       });
    if (openRoomIterator != this->roomEntries.cend()) {
        roomId = openRoomIterator->first;
        return true;
    }

    // no room has a seat, a new room goes to the least loaded node
    return this->placeRoom(roomId, this->getClock().getTime());
}

bool Lobby::getMatchResult(const uint32_t roomId,
                           const std::string &playerName,
                           const bool replaced,
                           ArenaMessages::MatchResult &matchResult)
{
    // room and node must be known
    const std::map<uint32_t, RoomEntry>::const_iterator roomIterator = this->roomEntries.find(
        roomId);
    if (roomIterator == this->roomEntries.cend()) {
        return false;
    }
    const std::map<uint32_t, NodeEntry>::const_iterator nodeIterator = this->nodeEntries.find(
        roomIterator->second.nodeId);
    if (nodeIterator == this->nodeEntries.cend()) {
        return false;
    }

    // the answer names the room and the node
    const ArenaMessages::NodeStatus &nodeStatus = nodeIterator->second.nodeStatus;
    matchResult.arenaStatusType = ArenaDefinitions::ArenaStatusType::ACCEPTED;
    matchResult.roomId = roomId;
    matchResult.nodeId = nodeIterator->first;
    matchResult.commandEndpoint = nodeStatus.commandEndpoint;
    matchResult.snapshotEndpoint = nodeStatus.snapshotEndpoint;
    matchResult.serverKey = nodeStatus.serverKey;
    matchResult.replaced = replaced;
    matchResult.ticket.clear();

    // the ticket holds for this name, this node and this room only
    if (this->tokenAuthority != nullptr) {
        TokenAuthority::Token token;
        const TokenAuthority::TokenStatusType tokenStatusType
            = this->tokenAuthority->issue(playerName,
                                          ArenaMessages::getTicketAudience(nodeIterator->first,
                                                                           roomId),
                                          getTextBytes(playerName),
                                          token);
        if (tokenStatusType != TokenAuthority::TokenStatusType::VALID) {
            return false;
        }
        matchResult.ticket = TokenAuthority::getTokenBytes(token);
        if (matchResult.ticket.empty()) {
            return false;
        }
        ++this->workStatistics.ticketCount;
    }
    return true;
}

void Lobby::replaceNode(const uint32_t nodeId, const std::chrono::milliseconds currentTime)
{
    // a node dies once
    const std::map<uint32_t, NodeEntry>::iterator nodeIterator = this->nodeEntries.find(nodeId);
    if (nodeIterator == this->nodeEntries.end()) {
        return;
    }

    // warn the user
    const std::string warningMessage = "Lobby " + this->getName() + " lost node "
                                       + std::to_string(nodeId);
    Utils::logWarning(warningMessage);

    // forget the node, its worker leaves the selector for good
    this->workerSelector.removeWorker(nodeIterator->second.workerIndex);
    this->heartbeatTracker.removePeer(std::to_string(nodeId));
    this->wantedSpectatorEndpoints.erase(nodeIterator->second.nodeStatus.spectatorEndpoint);
    this->nodeEntries.erase(nodeIterator);
    ++this->workStatistics.deadNodeCount;

    // take the rooms of the node
    std::vector<RoomEntry> deadRooms;
    std::for_each(this->roomEntries.cbegin(),
                  this->roomEntries.cend(),
                  [&deadRooms, nodeId](const std::pair<const uint32_t, RoomEntry> &roomPair) {
                      if (roomPair.second.nodeId == nodeId) {
                          deadRooms.push_back(roomPair.second);
                      }
                  });
    std::for_each(deadRooms.cbegin(), deadRooms.cend(), [this](const RoomEntry &deadRoom) {
        this->roomEntries.erase(deadRoom.roomId);
    });

    // a reservation in a room of this node was a re-placement already, it is not made twice
    std::map<std::string, Reservation>::iterator reservationIterator = this->reservations.begin();
    while (reservationIterator != this->reservations.end()) {
        if (this->roomEntries.find(reservationIterator->second.roomId) == this->roomEntries.end()) {
            reservationIterator = this->reservations.erase(reservationIterator);
        } else {
            ++reservationIterator;
        }
    }

    // every room with players gets a new room on a living node and a reservation for each player
    std::for_each(deadRooms.cbegin(),
                  deadRooms.cend(),
                  [this, currentTime](const RoomEntry &deadRoom) {
                      this->replaceRoom(deadRoom, currentTime);
                  });

    // tell the proxy to drop the feed of the dead node
    this->syncSpectators();
}

void Lobby::replaceRoom(const RoomEntry &deadRoom, const std::chrono::milliseconds currentTime)
{
    // an empty room is not placed again
    if (deadRoom.playerNames.empty()) {
        return;
    }

    // the least loaded living node takes the room, without one the players must ask again
    uint32_t newRoomId = 0;
    if (!this->placeRoom(newRoomId, currentTime)) {
        // keep track of the players that lost their seat
        this->workStatistics.unplacedPlayerCount += deadRoom.playerNames.size();

        // warn the user
        const std::string warningMessage = "Lobby " + this->getName()
                                           + " found no node with space for the "
                                           + std::to_string(deadRoom.playerNames.size())
                                           + " players of room " + std::to_string(deadRoom.roomId);
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // each player keeps a seat until the reservation timeout, the table is bounded
    static constexpr size_t reservationLimit = 4096;
    size_t reservedCount = 0;
    std::for_each(deadRoom.playerNames.cbegin(),
                  deadRoom.playerNames.cend(),
                  [this, &reservedCount, newRoomId, currentTime](const std::string &playerName) {
                      if (this->reservations.size() >= reservationLimit) {
                          ++this->workStatistics.unplacedPlayerCount;
                          return;
                      }
                      Reservation newReservation;
                      newReservation.name = playerName;
                      newReservation.roomId = newRoomId;
                      newReservation.expiryTime = currentTime
                                                  + ArenaSettings::RESERVATION_TIMEOUT_MSEC;
                      this->reservations[playerName] = newReservation;
                      this->setPendingSeat(newRoomId, playerName, newReservation.expiryTime);
                      ++reservedCount;
                  });
    this->workStatistics.replacedPlayerCount += reservedCount;

    // warn the user with the line that the operator and the load test look for
    const uint32_t newNodeId = this->roomEntries.at(newRoomId).nodeId;
    const std::string warningMessage = "re-placed " + std::to_string(reservedCount)
                                       + " players of room " + std::to_string(deadRoom.roomId)
                                       + " on node " + std::to_string(newNodeId)
                                       + " (match state lost)";
    Utils::logWarning(warningMessage);
}

bool Lobby::placeRoom(uint32_t &roomId, const std::chrono::milliseconds currentTime)
{
    // the least loaded node with a free room takes it
    size_t workerIndex = 0;
    if (!this->workerSelector.select(this->nextRoomId, workerIndex)) {
        return false;
    }
    const std::map<uint32_t, NodeEntry>::const_iterator workerNodeIterator
        = std::find_if(this->nodeEntries.cbegin(),
                       this->nodeEntries.cend(),
                       [workerIndex](const std::pair<const uint32_t, NodeEntry> &nodePair) {
                           return nodePair.second.workerIndex == workerIndex;
                       });
    if (workerNodeIterator == this->nodeEntries.cend()) {
        // a worker without a node is a bug, its credit goes back
        this->workerSelector.setCompleted(workerIndex);

        // warn the user
        const std::string warningMessage = "Lobby " + this->getName() + " has no node of worker "
                                           + std::to_string(workerIndex);
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // room ids are unique for the lobby, zero and the ids of rooms that nodes opened are skipped
    while (this->nextRoomId == 0
           || this->roomEntries.find(this->nextRoomId) != this->roomEntries.end()) {
        ++this->nextRoomId;
    }
    RoomEntry roomEntry;
    roomEntry.roomId = this->nextRoomId;
    ++this->nextRoomId;
    roomEntry.nodeId = workerNodeIterator->first;
    roomEntry.selected = true;
    roomEntry.placedTime = currentTime;
    roomId = roomEntry.roomId;
    this->roomEntries[roomId] = roomEntry;
    return true;
}

size_t Lobby::getUsedSeatCount(const RoomEntry &roomEntry)
{
    // a seat that waits for a player that the node reports already counts once
    const size_t waitingCount = static_cast<size_t>(
        std::count_if(roomEntry.pendingSeats.cbegin(),
                      roomEntry.pendingSeats.cend(),
                      [&roomEntry](const PendingSeat &pendingSeat) {
                          return std::find(roomEntry.playerNames.cbegin(),
                                           roomEntry.playerNames.cend(),
                                           pendingSeat.name)
                                 == roomEntry.playerNames.cend();
                      }));
    return roomEntry.playerNames.size() + waitingCount;
}

bool Lobby::getRoomOfName(const std::string &playerName, uint32_t &roomId) const
{
    // the room must be on a living node
    const std::map<uint32_t, RoomEntry>::const_iterator namedRoomIterator = std::find_if(
        this->roomEntries.cbegin(),
        this->roomEntries.cend(),
        [this, &playerName](const std::pair<const uint32_t, RoomEntry> &roomPair) {
            const RoomEntry &roomEntry = roomPair.second;
            if (this->nodeEntries.find(roomEntry.nodeId) == this->nodeEntries.end()) {
                return false;
            }
            const bool seated = std::find(roomEntry.playerNames.cbegin(),
                                          roomEntry.playerNames.cend(),
                                          playerName)
                                != roomEntry.playerNames.cend();
            const bool waiting = std::any_of(roomEntry.pendingSeats.cbegin(),
                                             roomEntry.pendingSeats.cend(),
                                             [&playerName](const PendingSeat &pendingSeat) {
                                                 return pendingSeat.name == playerName;
                                             });
            return seated || waiting;
        });
    if (namedRoomIterator == this->roomEntries.cend()) {
        return false;
    }
    roomId = namedRoomIterator->first;
    return true;
}

void Lobby::setPendingSeat(const uint32_t roomId,
                           const std::string &playerName,
                           const std::chrono::milliseconds expiryTime)
{
    // room must be known
    const std::map<uint32_t, RoomEntry>::iterator roomIterator = this->roomEntries.find(roomId);
    if (roomIterator == this->roomEntries.end()) {
        return;
    }

    // a repeated request only moves the expiry
    std::vector<PendingSeat> &pendingSeats = roomIterator->second.pendingSeats;
    const std::vector<PendingSeat>::iterator knownSeatIterator
        = std::find_if(pendingSeats.begin(),
                       pendingSeats.end(),
                       [&playerName](const PendingSeat &pendingSeat) {
                           return pendingSeat.name == playerName;
                       });
    if (knownSeatIterator != pendingSeats.end()) {
        knownSeatIterator->expiryTime = expiryTime;
        return;
    }

    // a new seat waits for its player
    PendingSeat newSeat;
    newSeat.name = playerName;
    newSeat.expiryTime = expiryTime;
    pendingSeats.push_back(newSeat);
    roomIterator->second.pendingCount = pendingSeats.size();
}

void Lobby::applyNodeRooms(const uint32_t nodeId,
                           [[maybe_unused]] const std::chrono::milliseconds currentTime)
{
    // node must be known
    const std::map<uint32_t, NodeEntry>::const_iterator nodeIterator = this->nodeEntries.find(
        nodeId);
    if (nodeIterator == this->nodeEntries.cend()) {
        return;
    }
    const ArenaMessages::NodeStatus &nodeStatus = nodeIterator->second.nodeStatus;

    // take the reported rooms over, a room that the node opened itself joins the table
    std::set<uint32_t> reportedRoomIds;
    std::for_each(nodeStatus.nodeRooms.cbegin(),
                  nodeStatus.nodeRooms.cend(),
                  [this, nodeId, &reportedRoomIds](const ArenaMessages::NodeRoom &nodeRoom) {
                      if (nodeRoom.roomId == 0 || !reportedRoomIds.insert(nodeRoom.roomId).second) {
                          return;
                      }
                      std::map<uint32_t, RoomEntry>::iterator roomIterator = this->roomEntries.find(
                          nodeRoom.roomId);
                      if (roomIterator == this->roomEntries.end()) {
                          RoomEntry newRoom;
                          newRoom.roomId = nodeRoom.roomId;
                          newRoom.nodeId = nodeId;
                          roomIterator = this->roomEntries.emplace(nodeRoom.roomId, newRoom).first;
                      } else if (roomIterator->second.nodeId != nodeId) {
                          // a room id belongs to one node, the report of another node does not move it
                          reportedRoomIds.erase(nodeRoom.roomId);
                          return;
                      }
                      roomIterator->second.reported = true;
                      roomIterator->second.playerNames = nodeRoom.playerNames;

                      // a player that the node reports no longer waits for its ticket
                      std::vector<PendingSeat> &pendingSeats = roomIterator->second.pendingSeats;
                      pendingSeats
                          .erase(std::remove_if(pendingSeats.begin(),
                                                pendingSeats.end(),
                                                [&nodeRoom](const PendingSeat &pendingSeat) {
                                                    return std::find(nodeRoom.playerNames.cbegin(),
                                                                     nodeRoom.playerNames.cend(),
                                                                     pendingSeat.name)
                                                           != nodeRoom.playerNames.cend();
                                                }),
                                 pendingSeats.end());
                      roomIterator->second.pendingCount = pendingSeats.size();
                  });

    // a room that the node reported once and reports no more is closed, its credit comes back
    std::vector<uint32_t> closedRoomIds;
    size_t unreportedCount = 0;
    std::for_each(this->roomEntries.cbegin(),
                  this->roomEntries.cend(),
                  [nodeId, &reportedRoomIds, &closedRoomIds, &unreportedCount](
                      const std::pair<const uint32_t, RoomEntry> &roomPair) {
                      const RoomEntry &roomEntry = roomPair.second;
                      if (roomEntry.nodeId != nodeId) {
                          return;
                      }
                      if (roomEntry.reported
                          && reportedRoomIds.find(roomPair.first) == reportedRoomIds.end()) {
                          closedRoomIds.push_back(roomPair.first);
                      } else if (roomEntry.selected && !roomEntry.reported) {
                          ++unreportedCount;
                      }
                  });
    std::for_each(closedRoomIds.cbegin(), closedRoomIds.cend(), [this](const uint32_t roomId) {
        this->removeRoom(roomId);
    });

    /*
     * NOTE: Only an increase of the free capacity adds credit, the selector can not take credit back.
     * The free capacity is the reported one less the placed rooms that the node has not opened yet.
     * With a ticket key every room is placed by the lobby, so the free capacity never falls below the credit.
     * Without a key a room that a player opens on the node by itself leaves one credit too many until it closes.
     */
    const size_t reportedCapacity = std::min(static_cast<size_t>(nodeStatus.capacity),
                                             ArenaSettings::MAXIMUM_ROOM_COUNT);
    const size_t freeCapacity = reportedCapacity > unreportedCount
                                    ? reportedCapacity - unreportedCount
                                    : 0;
    const size_t workerIndex = nodeIterator->second.workerIndex;
    const WorkerSelector::WorkerLoad workerLoad = this->workerSelector.getWorkerLoad(workerIndex);
    if (freeCapacity > workerLoad.credit) {
        this->workerSelector.addCredit(workerIndex,
                                       static_cast<uint32_t>(freeCapacity - workerLoad.credit));
    }
}

void Lobby::removeRoom(const uint32_t roomId)
{
    // room must be known
    const std::map<uint32_t, RoomEntry>::iterator roomIterator = this->roomEntries.find(roomId);
    if (roomIterator == this->roomEntries.end()) {
        return;
    }

    // a room that took credit gives it back, if its node still lives
    const std::map<uint32_t, NodeEntry>::const_iterator nodeIterator = this->nodeEntries.find(
        roomIterator->second.nodeId);
    if (roomIterator->second.selected && nodeIterator != this->nodeEntries.cend()) {
        this->workerSelector.setCompleted(nodeIterator->second.workerIndex);
    }
    this->roomEntries.erase(roomIterator);
}

void Lobby::syncSpectators()
{
    // without a proxy there is nothing to tell
    if (this->spectatorProxy == nullptr) {
        return;
    }

    // drop the feeds of dead nodes first
    const std::set<std::string> announced = this->announcedSpectatorEndpoints;
    std::for_each(announced.cbegin(), announced.cend(), [this](const std::string &endpoint) {
        if (this->wantedSpectatorEndpoints.find(endpoint) == this->wantedSpectatorEndpoints.end()) {
            std::vector<zmq::message_t> frames;
            const uint8_t command = SpectatorProxy::DISCONNECT_COMMAND;
            frames.emplace_back(&command, 1);
            frames.emplace_back(endpoint.data(), endpoint.size());
            if (this->commandSocket.send(frames, true) == Definitions::SocketStatusType::SENT) {
                this->announcedSpectatorEndpoints.erase(endpoint);
            }
        }
    });

    // connect the feeds of new nodes, a command that could not be sent is tried again
    std::for_each(this->wantedSpectatorEndpoints.cbegin(),
                  this->wantedSpectatorEndpoints.cend(),
                  [this](const std::string &endpoint) {
                      if (this->announcedSpectatorEndpoints.find(endpoint)
                          == this->announcedSpectatorEndpoints.end()) {
                          std::vector<zmq::message_t> frames;
                          const uint8_t command = SpectatorProxy::CONNECT_COMMAND;
                          frames.emplace_back(&command, 1);
                          frames.emplace_back(endpoint.data(), endpoint.size());
                          if (this->commandSocket.send(frames, true)
                              == Definitions::SocketStatusType::SENT) {
                              this->announcedSpectatorEndpoints.insert(endpoint);
                          }
                      }
                  });
}

void Lobby::publishStatistics()
{
    // count the tables
    this->workStatistics.nodeCount = this->nodeEntries.size();
    this->workStatistics.roomCount = this->roomEntries.size();
    uint64_t playerCount = 0;
    std::for_each(this->nodeEntries.cbegin(),
                  this->nodeEntries.cend(),
                  [&playerCount](const std::pair<const uint32_t, NodeEntry> &nodePair) {
                      playerCount += nodePair.second.nodeStatus.playerCount;
                  });
    this->workStatistics.playerCount = playerCount;
    this->workStatistics.reservationCount = this->reservations.size();
    if (this->spectatorProxy != nullptr) {
        this->workStatistics.spectatorStatistics = this->spectatorProxy->getSpectatorStatistics();
    }

    // expose a copy under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->lobbyStatistics = this->workStatistics;
}

void Lobby::sendMatchResponse(const std::string &peerId,
                              const uint64_t requestId,
                              const ArenaMessages::MatchResult &matchResult)
{
    // send the answer
    const ArenaMessages::MatchResponse matchResponse(matchResult);
    if (!matchResponse.getValid()) {
        this->sendErrorResponse(peerId, matchResponse.getMessageStatusType(), requestId);
        return;
    }
    this->sendToPeer(peerId,
                     ArenaDefinitions::fromArenaMessageType(
                         ArenaDefinitions::ArenaMessageType::MATCH_RESPONSE),
                     requestId,
                     matchResponse.getBytes());
}

void Lobby::sendErrorResponse(const std::string &peerId,
                              const Definitions::MessageStatusType messageStatusType,
                              const uint64_t requestId)
{
    // send the refusal
    const ControlMessages::ErrorResponse errorResponse(messageStatusType, requestId);
    this->sendToPeer(peerId,
                     Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE),
                     requestId,
                     errorResponse.getBytes());
}

void Lobby::sendToPeer(const std::string &peerId,
                       const uint16_t messageType,
                       const uint64_t requestId,
                       const std::vector<uint8_t> &body)
{
    // envelope must be valid
    const Envelope::Envelope envelope(messageType, requestId, this->getClock().getWallTime(), body);
    if (!envelope.getValid()) {
        // warn the user
        const std::string warningMessage = "Lobby " + this->getName() + " can not build an answer";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // the counters include the answer before it goes out, a peer that reads them after the answer sees it counted
    this->publishStatistics();

    // send without waiting, a slow peer must not block the others
    std::vector<zmq::message_t> frames;
    frames.emplace_back(peerId.data(), peerId.size());
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    const Definitions::SocketStatusType socketStatusType = this->routerSocket.send(frames, true);
    if (socketStatusType == Definitions::SocketStatusType::UNROUTABLE
        || socketStatusType == Definitions::SocketStatusType::WOULD_BLOCK) {
        // notify the user
        const std::string debugMessage = "Lobby " + this->getName()
                                         + " dropped an answer, the peer is gone or slow";
        Utils::logDebug(debugMessage);
    }
}

} // namespace netcom::Lobby
