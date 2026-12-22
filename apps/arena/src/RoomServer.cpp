#include "../include/RoomServer.h"

#include <algorithm>
#include <limits>
#include <string>
#include <utility>

#include <msgpack.hpp>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Endpoint.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../message/include/MessageReader.h"
#include "../../../security/include/CurveKeyPair.h"
#include "../../../security/include/KeyStore.h"
#include "../include/ArenaSettings.h"

namespace netcom::RoomServer {

namespace {

/*
 * Get the key of a seat in the table of the seats, the room in the upper bits and the entity below.
 */
[[nodiscard]] uint64_t getSeatKey(const uint32_t roomId, const uint16_t entityId)
{
    // expose the key
    static constexpr uint64_t roomShift = 16;
    return (static_cast<uint64_t>(roomId) << roomShift) | entityId;
}

/*
 * Get the endpoint that a peer connects to: the bound TCP endpoint with the advertised address in place of its host.
 * A wildcard host is never advertised, a peer can not connect to it, the loopback address stands in for it.
 */
[[nodiscard]] std::string getAdvertisedEndpoint(const std::string &boundEndpoint,
                                                const std::string &advertisedAddress)
{
    // only a TCP endpoint has a host to replace, an empty endpoint is not bound yet
    const std::string tcpPrefix(Definitions::TCP_ENDPOINT_PREFIX);
    if (boundEndpoint.compare(0, tcpPrefix.size(), tcpPrefix) != 0) {
        return boundEndpoint;
    }

    // split the host and the port at the last colon
    const size_t colonIndex = boundEndpoint.rfind(':');
    uint16_t port = 0;
    if (colonIndex == std::string::npos || colonIndex < tcpPrefix.size()
        || !Utils::parseUint16(boundEndpoint.substr(colonIndex + 1), port)) {
        return boundEndpoint;
    }

    // the advertised address names the host, else the bound host without the brackets of IPv6
    std::string host = advertisedAddress;
    if (host.empty()) {
        host = boundEndpoint.substr(tcpPrefix.size(), colonIndex - tcpPrefix.size());
        if (host.size() > 2 && host.front() == '[' && host.back() == ']') {
            host = host.substr(1, host.size() - 2);
        }
    }

    // a wildcard host becomes the loopback address
    static constexpr std::string_view wildcardHost = "*";
    static constexpr std::string_view anyIpv4Address = "0.0.0.0";
    static constexpr std::string_view anyIpv6Address = "::";
    if (host == wildcardHost || host == anyIpv4Address || host == anyIpv6Address) {
        host = std::string(Settings::LOOPBACK_ADDRESS);
    }
    return Endpoint::getTcpEndpoint(host, port);
}

} // namespace

RoomServer::RoomServer(Context::Context &context,
                       const Clock::Clock &clock,
                       const std::string_view name,
                       const RoomSimulation::RoomNodeConfiguration &roomNodeConfiguration)
    : GenericWorker::GenericWorker(context, clock, name)
    , roomNodeConfiguration(roomNodeConfiguration)
    , pairEndpoint(Endpoint::getInprocEndpoint(std::string(name) + ".pair"))
    , commandSocket(context, Definitions::SocketType::ROUTER, std::string(name) + " command")
    , lobbySocket(context, Definitions::SocketType::DEALER, std::string(name) + " lobby")
    , pairSocket(context, Definitions::SocketType::PAIR, std::string(name) + " pair")
    , roomSimulation(context,
                     clock,
                     std::string(name) + ".simulation",
                     roomNodeConfiguration,
                     this->pairEndpoint)
    , tokenAuthority(nullptr)
    , heartbeatTracker(ArenaSettings::SESSION_TIMEOUT_MSEC)
    , sessions()
    , peerSessions()
    , seatSessions()
    , rateLimiters()
    , usedTicketNonces()
    , bannedNames()
    , serverPublicKey()
    , serverSecretKey()
    , pendingJoins()
    , nextJoinToken(1)
    , nextPurgeTime(std::chrono::milliseconds::zero())
    , reportedStatus()
    , statusReported(false)
    , reportFailing(false)
    , nextReportTime(std::chrono::milliseconds::zero())
    , commandIndex(0)
    , lobbyIndex(std::numeric_limits<size_t>::max())
    , pairIndex(0)
    , statisticsMutex()
    , boundCommandEndpoint()
    , roomServerStatistics()
{}

RoomServer::~RoomServer()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

std::string RoomServer::getCommandEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundCommandEndpoint;
}

std::string RoomServer::getSnapshotEndpoint() const
{
    // expose the endpoint of the simulation
    return this->roomSimulation.getSnapshotEndpoint();
}

std::string RoomServer::getSpectatorEndpoint() const
{
    // expose the endpoint of the simulation
    return this->roomSimulation.getSpectatorEndpoint();
}

std::string RoomServer::getServerKey() const
{
    // expose the public key under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->serverPublicKey;
}

RoomServerStatistics RoomServer::getRoomServerStatistics() const
{
    // expose a copy under the lock and the counters of the simulation
    RoomServerStatistics currentStatistics;
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        currentStatistics = this->roomServerStatistics;
    }
    currentStatistics.simulationStatistics = this->roomSimulation.getSimulationStatistics();
    return currentStatistics;
}

bool RoomServer::openSockets(Reactor::Reactor &reactor)
{
    // a new run waits for the first report of its simulation, the seats of the last run are gone with it
    this->pendingJoins.clear();
    this->unsentLeaves.clear();
    this->statusReported = false;
    this->reportFailing = false;
    this->nextReportTime = std::chrono::milliseconds::zero();

    // ticket key must have the size of an authentication key
    if (!this->roomNodeConfiguration.ticketKey.empty()) {
        if (this->roomNodeConfiguration.ticketKey.size() != ArenaSettings::TICKET_KEY_SIZE) {
            // warn the user
            const std::string warningMessage = "RoomServer " + this->getName()
                                               + " needs a ticket key of "
                                               + std::to_string(ArenaSettings::TICKET_KEY_SIZE)
                                               + " bytes";
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }
        this->tokenAuthority.reset(
            new TokenAuthority::TokenAuthority(this->getClock(),
                                               this->roomNodeConfiguration.ticketKey,
                                               ArenaSettings::TICKET_LIFETIME_MSEC));
    }

    // the command channel is CURVE with the key of the room node, or NULL that carries session ids in clear
    SocketOptions::SocketOptions commandOptions;
    commandOptions.routerMandatory = true;
    CurveKeyPair::CurveKeyPair curveKeyPair;
    if (!this->roomNodeConfiguration.keyDirectory.empty()) {
        const KeyStore::KeyStore keyStore(this->roomNodeConfiguration.keyDirectory);
        if (keyStore.loadKeyPair(std::string(ArenaDefinitions::ROOM_KEY_NAME), curveKeyPair)
            != CurveKeys::KeyStatusType::VALID) {
            // warn the user
            const std::string warningMessage = "RoomServer " + this->getName()
                                               + " can not load the key pair "
                                               + std::string(ArenaDefinitions::ROOM_KEY_NAME)
                                               + " from the key directory";
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }
        {
            const std::lock_guard<std::mutex> locker(this->statisticsMutex);
            this->serverPublicKey = curveKeyPair.publicKey;
        }
        this->serverSecretKey = curveKeyPair.secretKey;
        commandOptions.mechanismType = Definitions::MechanismType::CURVE;
        commandOptions.curveServer = true;
        commandOptions.curvePublicKey = curveKeyPair.publicKey;
        commandOptions.curveSecretKey = curveKeyPair.secretKey;
    } else {
        // warn the user once a start
        const std::string warningMessage
            = "RoomServer " + this->getName()
              + " runs without CURVE, the NULL mechanism carries the session ids in clear";
        Utils::logWarning(warningMessage);
    }

    // command ROUTER must bind
    const std::string commandEndpoint = this->roomNodeConfiguration.commandEndpoint.empty()
                                            ? Endpoint::getTcpWildcardEndpoint(
                                                  Settings::LOOPBACK_ADDRESS)
                                            : this->roomNodeConfiguration.commandEndpoint;
    const std::string startingMessage = "Starting the RoomServer on " + commandEndpoint;
    Utils::logDebug(startingMessage);
    if (this->commandSocket.open(commandOptions) != Definitions::SocketStatusType::OPENED
        || this->commandSocket.bind(commandEndpoint) != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "RoomServer " + this->getName()
                                           + " can not bind its command ROUTER to "
                                           + commandEndpoint;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }
    this->commandIndex = reactor.addSocket(this->commandSocket);

    // the DEALER to the lobby exists only for a node with a lobby, a report waits only for a live connection
    if (!this->roomNodeConfiguration.lobbyEndpoint.empty()) {
        static constexpr int lobbyQueueSize = 4;
        SocketOptions::SocketOptions lobbyOptions;
        lobbyOptions.immediate = true;
        lobbyOptions.sendHighWaterMark = lobbyQueueSize;

        // a node with keys pins the public key of a CURVE lobby that lies in its key directory
        if (!this->roomNodeConfiguration.keyDirectory.empty()) {
            const KeyStore::KeyStore keyStore(this->roomNodeConfiguration.keyDirectory);
            std::string lobbyKey;
            const CurveKeys::KeyStatusType keyStatusType
                = keyStore.loadPublicKey(std::string(ArenaDefinitions::LOBBY_KEY_NAME), lobbyKey);
            if (keyStatusType == CurveKeys::KeyStatusType::VALID) {
                lobbyOptions.mechanismType = Definitions::MechanismType::CURVE;
                lobbyOptions.curvePublicKey = curveKeyPair.publicKey;
                lobbyOptions.curveSecretKey = curveKeyPair.secretKey;
                lobbyOptions.curveServerKey = lobbyKey;
            } else if (keyStatusType == CurveKeys::KeyStatusType::NOT_FOUND) {
                // warn the user, the lobby runs without CURVE
                const std::string warningMessage = "RoomServer " + this->getName()
                                                   + " reports to the lobby without CURVE, "
                                                   + std::string(ArenaDefinitions::LOBBY_KEY_NAME)
                                                   + ".key is not in the key directory";
                Utils::logWarning(warningMessage);
            } else {
                // warn the user
                const std::string warningMessage = "RoomServer " + this->getName()
                                                   + " can not read the key of the lobby: "
                                                   + std::string(
                                                       CurveKeys::fromKeyStatusType(keyStatusType));
                Utils::logWarning(warningMessage);

                // do not proceed further
                return false;
            }
        }
        if (this->lobbySocket.open(lobbyOptions) != Definitions::SocketStatusType::OPENED
            || this->lobbySocket.connect(this->roomNodeConfiguration.lobbyEndpoint)
                   != Definitions::SocketStatusType::CONNECTED) {
            // warn the user
            const std::string warningMessage = "RoomServer " + this->getName()
                                               + " can not connect its DEALER to the lobby "
                                               + this->roomNodeConfiguration.lobbyEndpoint;
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }
        this->lobbyIndex = reactor.addSocket(this->lobbySocket);
    }

    // the PAIR must be bound before the simulation connects to it
    if (this->pairSocket.open(
            RoomSimulation::getPairOptions(this->roomNodeConfiguration.pairQueueSize))
            != Definitions::SocketStatusType::OPENED
        || this->pairSocket.bind(this->pairEndpoint) != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "RoomServer " + this->getName()
                                           + " can not bind its PAIR to " + this->pairEndpoint;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }
    this->pairIndex = reactor.addSocket(this->pairSocket);

    // start the simulation from this thread, which stops it again
    if (!this->roomSimulation.start()) {
        return false;
    }

    // expose the bound endpoint under the lock
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundCommandEndpoint = this->commandSocket.getLastEndpoint();
    }

    // notify the user
    const std::string startedMessage = "Started the RoomServer on "
                                       + this->commandSocket.getLastEndpoint();
    Utils::logDebug(startedMessage);

    // sockets opened successfully
    return true;
}

void RoomServer::closeSockets()
{
    // notify the user
    Utils::logDebug("Closing the RoomServer");

    // every session learns that the room closes
    std::vector<std::string> sessionIds;
    std::for_each(this->sessions.cbegin(),
                  this->sessions.cend(),
                  [&sessionIds](const std::pair<const std::string, Session> &entry) {
                      // keep track of the session
                      sessionIds.push_back(entry.first);
                  });
    std::for_each(sessionIds.cbegin(), sessionIds.cend(), [this](const std::string &sessionId) {
        // end the session
        this->kickSession(sessionId,
                          ArenaDefinitions::KickReasonType::ROOM_CLOSED,
                          "the room node stops");
    });
    this->pendingJoins.clear();

    // the simulation ends in the thread that started it
    this->roomSimulation.stop();

    // free the bound endpoints, then close the sockets in the thread that owns them
    RoomSimulation::unbindInprocEndpoint(this->pairSocket, this->getContext());
    RoomSimulation::unbindInprocEndpoint(this->commandSocket, this->getContext());
    this->pairSocket.close();
    this->lobbySocket.close();
    this->commandSocket.close();
    this->lobbyIndex = std::numeric_limits<size_t>::max();

    // forget the endpoint and the keys
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundCommandEndpoint.clear();
    }
    this->serverSecretKey.clear();
    this->tokenAuthority.reset(nullptr);

    // notify the user
    Utils::logDebug("Closed the RoomServer");
}

void RoomServer::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // command of the simulation
    if (socketIndex == this->pairIndex) {
        this->handleSimulationCommand(frames);
        return;
    }

    // the lobby sends nothing to a node
    if (socketIndex == this->lobbyIndex) {
        return;
    }

    // message of a player must be the routing id and one envelope
    if (frames.size() != 2) {
        // answer the peer when it has a routing id
        this->addCount(&RoomServerStatistics::malformedCount);
        if (!frames.empty()) {
            this->sendErrorResponse(std::string(static_cast<const char *>(frames.at(0).data()),
                                                frames.at(0).size()),
                                    Definitions::MessageStatusType::MALFORMED_PAYLOAD,
                                    0);
        }
        return;
    }

    // the routing id that libzmq gave names the connection, the join names the session
    const std::string routingId(static_cast<const char *>(frames.at(0).data()), frames.at(0).size());

    // envelope must decode
    Envelope::Envelope envelope;
    const Definitions::MessageStatusType messageStatusType
        = Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                 frames.at(1).size(),
                                 envelope);
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        this->addCount(&RoomServerStatistics::malformedCount);
        this->sendErrorResponse(routingId, messageStatusType, 0);
        return;
    }
    this->handlePlayerMessage(routingId, envelope);
}

void RoomServer::maintain(const std::chrono::milliseconds currentTime)
{
    // the LEAVEs that found the PAIR full go before anything new
    this->sendUnsentLeaves();

    // sessions that fell silent are lost, their players stand still
    const std::vector<std::string> silentSessionIds = this->heartbeatTracker.getExpiredPeers(
        currentTime);
    std::for_each(silentSessionIds.cbegin(),
                  silentSessionIds.cend(),
                  [this, currentTime](const std::string &sessionId) {
                      // session must be known and not lost already
                      const std::map<std::string, Session>::iterator sessionIterator
                          = this->sessions.find(sessionId);
                      if (sessionIterator == this->sessions.end()
                          || sessionIterator->second.sessionStateType
                                 == ArenaDefinitions::SessionStateType::LOST) {
                          return;
                      }

                      // the seat waits for the expiry, a dropped LOST command only keeps the snapshots flowing
                      sessionIterator->second.sessionStateType
                          = ArenaDefinitions::SessionStateType::LOST;
                      sessionIterator->second.lostTime = currentTime;
                      if (sessionIterator->second.entityId != 0) {
                          [[maybe_unused]] const bool sent = this->sendCommand(
                              ArenaDefinitions::SimulationCommandType::LOST,
                              RoomSimulation::getSeatCommandBytes(sessionIterator->second.roomId,
                                                                  sessionIterator->second.entityId));
                      }
                      this->addCount(&RoomServerStatistics::lostSessionCount);
                  });

    // lost sessions that did not come back leave and free their seats
    std::vector<std::string> expiredSessionIds;
    std::for_each(this->sessions.cbegin(),
                  this->sessions.cend(),
                  [currentTime,
                   &expiredSessionIds](const std::pair<const std::string, Session> &entry) {
                      // session must be lost for the expiry period
                      if (entry.second.sessionStateType == ArenaDefinitions::SessionStateType::LOST
                          && currentTime - entry.second.lostTime
                                 >= ArenaSettings::SESSION_EXPIRY_MSEC) {
                          expiredSessionIds.push_back(entry.first);
                      }
                  });
    std::for_each(expiredSessionIds.cbegin(),
                  expiredSessionIds.cend(),
                  [this](const std::string &sessionId) {
                      // end the session
                      this->kickSession(sessionId,
                                        ArenaDefinitions::KickReasonType::EXPIRED,
                                        "the session expired");
                      this->addCount(&RoomServerStatistics::expiredSessionCount);
                  });

    // joins that the simulation did not answer in time are refused
    this->removeStalledJoins(currentTime);

    // forget the ticket nonces and the bans that ended, once in a second
    if (currentTime >= this->nextPurgeTime) {
        this->nextPurgeTime = currentTime + ArenaSettings::STATE_PERIOD_MSEC;
        this->removeExpiredNonces(this->getClock().getWallTime());
        this->removeEndedBans(currentTime);
    }

    // report the node to the lobby, the next report is the only retry of a lost one
    if (this->lobbySocket.getOpened() && this->statusReported
        && currentTime >= this->nextReportTime) {
        this->nextReportTime = currentTime + ArenaSettings::NODE_REPORT_PERIOD_MSEC;
        this->sendNodeReport();
    }
}

void RoomServer::handlePlayerMessage(const std::string &routingId,
                                     const Envelope::Envelope &envelope)
{
    // the connection of a known session is alive and limited in its rate
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    const std::map<std::string, std::string>::const_iterator peerIterator = this->peerSessions.find(
        routingId);
    const bool known = peerIterator != this->peerSessions.cend();
    const std::string sessionId = known ? peerIterator->second : std::string();
    if (known) {
        this->heartbeatTracker.setSeen(sessionId, currentTime);
        if (!this->rateLimiters.at(sessionId)->getAllowed(currentTime)) {
            this->setRateLimited(sessionId, currentTime);
            return;
        }
    }
    const uint16_t messageType = envelope.getMessageType();

    // a lost session that sends anything else is back once the simulation knows it
    if (known
        && this->sessions.at(sessionId).sessionStateType == ArenaDefinitions::SessionStateType::LOST
        && messageType
               != ArenaDefinitions::fromArenaMessageType(
                   ArenaDefinitions::ArenaMessageType::JOIN_REQUEST)) {
        Session &session = this->sessions.at(sessionId);
        if (session.entityId == 0) {
            session.sessionStateType = ArenaDefinitions::SessionStateType::JOINING;
        } else if (this->sendCommand(ArenaDefinitions::SimulationCommandType::RESUME,
                                     RoomSimulation::getResumeCommandBytes(session.roomId,
                                                                           session.entityId,
                                                                           0))) {
            session.sessionStateType = ArenaDefinitions::SessionStateType::REJOINED;
            this->addCount(&RoomServerStatistics::resumedJoinCount);
        }
    }

    // an application heartbeat only keeps the session alive
    if (messageType == Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT)) {
        return;
    }

    // act on the message
    switch (ArenaDefinitions::toArenaMessageType(messageType)) {
    case ArenaDefinitions::ArenaMessageType::JOIN_REQUEST: {
        this->handleJoin(routingId, envelope);
        break;
    }
    case ArenaDefinitions::ArenaMessageType::INPUT:
    case ArenaDefinitions::ArenaMessageType::NACK: {
        // a connection without a session has to join again
        if (!known) {
            this->sendToPeer(routingId,
                             ArenaDefinitions::fromArenaMessageType(
                                 ArenaDefinitions::ArenaMessageType::KICK),
                             0,
                             ArenaMessages::KickMessage(ArenaDefinitions::KickReasonType::EXPIRED,
                                                        "the session is unknown, join again")
                                 .getBytes());
            break;
        }
        this->forwardToSimulation(this->sessions.at(sessionId), envelope);
        break;
    }
    case ArenaDefinitions::ArenaMessageType::LEAVE: {
        // the seat is free at once
        if (known) {
            const Session &session = this->sessions.at(sessionId);
            if (session.entityId != 0) {
                this->sendLeave(session.roomId, session.entityId);
            }
            this->removeSession(sessionId);
        }
        break;
    }
    case ArenaDefinitions::ArenaMessageType::UNKNOWN:
    default: {
        // unknown types are answered, never ignored
        this->addCount(&RoomServerStatistics::unsupportedCount);
        this->sendErrorResponse(routingId,
                                Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE,
                                envelope.getRequestId());
        break;
    }
    }
}

void RoomServer::handleJoin(const std::string &routingId, const Envelope::Envelope &envelope)
{
    // request must be valid, a session id of another size is malformed
    const ArenaMessages::JoinRequest joinRequest(envelope.getBody().data(),
                                                 envelope.getBody().size());
    if (!joinRequest.getValid()) {
        this->addCount(&RoomServerStatistics::malformedCount);
        this->sendErrorResponse(routingId,
                                Definitions::MessageStatusType::MALFORMED_PAYLOAD,
                                envelope.getRequestId());
        return;
    }

    // version must be served
    if (joinRequest.getVersion() < ArenaDefinitions::MINIMUM_ARENA_PROTOCOL_VERSION
        || joinRequest.getVersion() > ArenaDefinitions::ARENA_PROTOCOL_VERSION) {
        this->sendJoinRefusal(routingId,
                              envelope.getRequestId(),
                              ArenaDefinitions::ArenaStatusType::UNSUPPORTED_VERSION);
        return;
    }

    // name must be valid
    const std::string name = joinRequest.getName();
    if (!ArenaMessages::getNameValid(name)) {
        this->sendJoinRefusal(routingId,
                              envelope.getRequestId(),
                              ArenaDefinitions::ArenaStatusType::NAME_INVALID);
        return;
    }

    // name must not be banned
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    const std::map<std::string, std::chrono::milliseconds>::const_iterator banIterator
        = this->bannedNames.find(name);
    if (banIterator != this->bannedNames.end() && banIterator->second > currentTime) {
        this->addCount(&RoomServerStatistics::bannedJoinCount);
        this->sendJoinRefusal(routingId,
                              envelope.getRequestId(),
                              ArenaDefinitions::ArenaStatusType::BANNED);
        return;
    }

    // a known session that joins over another connection is alive and limited in its rate there too
    const std::string sessionId(joinRequest.getSessionId().cbegin(),
                                joinRequest.getSessionId().cend());
    const std::map<std::string, Session>::iterator sessionIterator = this->sessions.find(sessionId);
    if (sessionIterator != this->sessions.end()) {
        if (sessionIterator->second.routingId != routingId) {
            this->heartbeatTracker.setSeen(sessionId, currentTime);
            if (!this->rateLimiters.at(sessionId)->getAllowed(currentTime)) {
                this->setRateLimited(sessionId, currentTime);
                return;
            }
        }

        // the session resumes in its seat under its own name and moves to this connection, no new ticket is needed
        if (sessionIterator->second.name != name) {
            this->sendJoinRefusal(routingId,
                                  envelope.getRequestId(),
                                  ArenaDefinitions::ArenaStatusType::NAME_INVALID);
            return;
        }
        this->setSessionPeer(sessionId, routingId);
        this->resumeSession(sessionId, envelope);
        return;
    }

    // ticket must hold for this node, this room and this name
    TokenAuthority::Token token;
    const ArenaDefinitions::ArenaStatusType ticketStatusType
        = this->getTicketStatus(joinRequest.getTicket(), joinRequest.getRoomId(), name, token);
    if (ticketStatusType != ArenaDefinitions::ArenaStatusType::ACCEPTED) {
        this->sendJoinRefusal(routingId, envelope.getRequestId(), ticketStatusType);
        return;
    }

    // node must have a session and a pending join left
    if (this->sessions.size() >= ArenaSettings::MAXIMUM_SESSION_COUNT
        || this->pendingJoins.size() >= ArenaSettings::MAXIMUM_SESSION_COUNT) {
        this->sendJoinRefusal(routingId,
                              envelope.getRequestId(),
                              ArenaDefinitions::ArenaStatusType::NODE_FULL);
        return;
    }

    // the nonce of the ticket is used from now on, until the ticket expires
    if (!token.nonce.empty()) {
        this->usedTicketNonces[token.nonce] = token.expiryTime;
    }

    // open the session on the connection of the join and hand the join to the simulation
    Session session;
    session.sessionId = sessionId;
    session.routingId.clear();
    session.name = name;
    session.roomId = joinRequest.getRoomId();
    session.entityId = 0;
    session.sessionStateType = ArenaDefinitions::SessionStateType::JOINING;
    session.lostTime = std::chrono::milliseconds::zero();
    session.joinRequestId = envelope.getRequestId();
    session.joinToken = 0;
    session.droppedMessageCount = 0;
    session.lastDroppedTime = std::chrono::milliseconds::zero();
    this->sessions[sessionId] = session;
    this->rateLimiters[sessionId].reset(
        new RateLimiter::RateLimiter(ArenaSettings::INPUT_BURST_COUNT,
                                     ArenaSettings::INPUT_REFILL_PERIOD_MSEC));
    this->heartbeatTracker.setSeen(sessionId, currentTime);
    this->setSessionPeer(sessionId, routingId);
    this->setSessionCount();
    this->sendJoinCommand(sessionId, name, joinRequest.getRoomId(), token.nonce);
}

ArenaDefinitions::ArenaStatusType RoomServer::getTicketStatus(const std::vector<uint8_t> &ticket,
                                                              const uint32_t roomId,
                                                              const std::string &name,
                                                              TokenAuthority::Token &token)
{
    // a node without a ticket key serves open rooms
    token = TokenAuthority::Token();
    if (this->tokenAuthority == nullptr) {
        return ArenaDefinitions::ArenaStatusType::ACCEPTED;
    }

    // ticket must be there
    if (ticket.empty()) {
        this->addCount(&RoomServerStatistics::refusedTicketCount);
        return ArenaDefinitions::ArenaStatusType::TICKET_REQUIRED;
    }

    // ticket must be a token of the name
    TokenAuthority::Token readToken;
    if (!TokenAuthority::readToken(ticket.data(), ticket.size(), readToken)
        || readToken.subject != name) {
        this->addCount(&RoomServerStatistics::refusedTicketCount);
        return ArenaDefinitions::ArenaStatusType::TICKET_INVALID;
    }

    // token must be made for this node and room, bound to the bytes of the name, and alive
    const std::vector<uint8_t> binding(name.cbegin(), name.cend());
    const TokenAuthority::TokenStatusType tokenStatusType = this->tokenAuthority->verify(
        readToken,
        ArenaMessages::getTicketAudience(this->roomNodeConfiguration.nodeId, roomId),
        binding);
    if (tokenStatusType == TokenAuthority::TokenStatusType::EXPIRED) {
        this->addCount(&RoomServerStatistics::refusedTicketCount);
        return ArenaDefinitions::ArenaStatusType::TICKET_EXPIRED;
    }
    if (tokenStatusType != TokenAuthority::TokenStatusType::VALID) {
        this->addCount(&RoomServerStatistics::refusedTicketCount);
        return ArenaDefinitions::ArenaStatusType::TICKET_INVALID;
    }

    // nonce must be new
    if (this->usedTicketNonces.find(readToken.nonce) != this->usedTicketNonces.end()) {
        this->addCount(&RoomServerStatistics::reusedTicketCount);
        return ArenaDefinitions::ArenaStatusType::TICKET_REUSED;
    }

    // a full table refuses the join, forgetting a nonce would let its ticket in a second time
    const size_t maximumUsedTicketCount = this->roomNodeConfiguration.maximumUsedTicketCount;
    if (this->usedTicketNonces.size() >= maximumUsedTicketCount) {
        this->removeExpiredNonces(this->getClock().getWallTime());
        if (this->usedTicketNonces.size() >= maximumUsedTicketCount) {
            return ArenaDefinitions::ArenaStatusType::NODE_FULL;
        }
    }

    // ticket accepted successfully
    token = readToken;
    return ArenaDefinitions::ArenaStatusType::ACCEPTED;
}

void RoomServer::handleSimulationCommand(std::vector<zmq::message_t> &frames)
{
    // command is one byte and a MessagePack array
    if (frames.size() != 2 || frames.at(0).size() != 1) {
        // warn the user
        const std::string warningMessage = "RoomServer " + this->getName()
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
    case ArenaDefinitions::SimulationCommandType::JOINED: {
        this->handleJoined(frames.at(1));
        break;
    }
    case ArenaDefinitions::SimulationCommandType::SEND: {
        // the packet of a player goes to its session
        MessageReader::MessageReader messageReader;
        std::vector<msgpack::object> elements;
        uint32_t roomId = 0;
        uint16_t entityId = 0;
        uint16_t messageType = 0;
        std::vector<uint8_t> body;
        if (!RoomSimulation::readCommandFields(messageReader,
                                               frames.at(1),
                                               RoomSimulation::SEND_COMMAND_FIELD_COUNT,
                                               elements)
            || !MessageReader::readUint32(elements.at(0), roomId)
            || !MessageReader::readUint16(elements.at(1), entityId)
            || !MessageReader::readUint16(elements.at(2), messageType)
            || !MessageReader::readBinary(elements.at(3), Settings::MaximumBinarySize, body)) {
            break;
        }
        const std::map<uint64_t, std::string>::const_iterator seatIterator = this->seatSessions.find(
            getSeatKey(roomId, entityId));
        if (seatIterator != this->seatSessions.end()) {
            this->sendToSession(seatIterator->second, messageType, 0, body);
        }
        break;
    }
    case ArenaDefinitions::SimulationCommandType::KICK: {
        this->handleKick(frames.at(1));
        break;
    }
    case ArenaDefinitions::SimulationCommandType::REPORT: {
        // keep the latest load for the lobby, a report that does not read is warned about
        if (RoomSimulation::readReportCommand(frames.at(1), this->reportedStatus)) {
            this->statusReported = true;
            break;
        }
        const std::string warningMessage = "RoomServer " + this->getName()
                                           + " dropped a malformed report of the simulation";
        Utils::logWarning(warningMessage);
        break;
    }
    case ArenaDefinitions::SimulationCommandType::UNKNOWN:
    default: {
        // warn the user
        const std::string warningMessage = "RoomServer " + this->getName()
                                           + " dropped a command of an unknown type";
        Utils::logWarning(warningMessage);
        break;
    }
    }
}

void RoomServer::sendToSession(const std::string &sessionId,
                               const uint16_t messageType,
                               const uint64_t requestId,
                               const std::vector<uint8_t> &body)
{
    // session must be known, its latest join tells the connection
    const std::map<std::string, Session>::const_iterator sessionIterator = this->sessions.find(
        sessionId);
    if (sessionIterator == this->sessions.cend()) {
        this->addCount(&RoomServerStatistics::unroutableCount);
        return;
    }
    this->sendToPeer(sessionIterator->second.routingId, messageType, requestId, body);
}

void RoomServer::sendToPeer(const std::string &routingId,
                            const uint16_t messageType,
                            const uint64_t requestId,
                            const std::vector<uint8_t> &body)
{
    // a session without a connection can not be reached
    if (routingId.empty()) {
        this->addCount(&RoomServerStatistics::unroutableCount);
        return;
    }

    // message must be built
    const Envelope::Envelope envelope(messageType, requestId, this->getClock().getWallTime(), body);
    if (!envelope.getValid()) {
        return;
    }

    // send the routing id and the envelope without blocking the node
    std::vector<zmq::message_t> frames;
    frames.emplace_back(routingId.data(), routingId.size());
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    const Definitions::SocketStatusType socketStatusType = this->commandSocket.send(frames, true);

    // a connection that is gone is counted, the heartbeats find the session lost
    if (socketStatusType == Definitions::SocketStatusType::UNROUTABLE) {
        this->addCount(&RoomServerStatistics::unroutableCount);
    }

    // a full queue of a session that does not read is counted, the message is dropped
    if (socketStatusType == Definitions::SocketStatusType::WOULD_BLOCK) {
        this->addCount(&RoomServerStatistics::blockedSendCount);
    }
}

void RoomServer::kickSession(const std::string &sessionId,
                             const ArenaDefinitions::KickReasonType kickReasonType,
                             const std::string_view text)
{
    // session must be known
    const std::map<std::string, Session>::iterator sessionIterator = this->sessions.find(sessionId);
    if (sessionIterator == this->sessions.end()) {
        return;
    }

    // cheating and flooding cost the name its place for the ban period
    const Session session = sessionIterator->second;
    if (kickReasonType == ArenaDefinitions::KickReasonType::CHEATING
        || kickReasonType == ArenaDefinitions::KickReasonType::FLOODING) {
        this->setBanned(session.name, this->getClock().getTime());
    }

    // the seat is free, a seat that the simulation freed itself has no entity here any more
    if (session.entityId != 0) {
        this->sendLeave(session.roomId, session.entityId);
    }
    this->removeSession(sessionId);
    if (kickReasonType != ArenaDefinitions::KickReasonType::ROOM_CLOSED
        && kickReasonType != ArenaDefinitions::KickReasonType::EXPIRED) {
        this->addCount(&RoomServerStatistics::kickCount);
    }

    // tell the player on the connection of its latest join once the node counts the kick
    this->sendToPeer(session.routingId,
                     ArenaDefinitions::fromArenaMessageType(
                         ArenaDefinitions::ArenaMessageType::KICK),
                     0,
                     ArenaMessages::KickMessage(kickReasonType, text).getBytes());

    // notify the user without the session id
    const std::string kickedMessage = "Kicked a player from room " + std::to_string(session.roomId)
                                      + " for "
                                      + std::string(
                                          ArenaDefinitions::getKickReasonTypeText(kickReasonType));
    Utils::logDebug(kickedMessage);
}

void RoomServer::sendNodeReport()
{
    // the endpoints are the ones that players reach, never a wildcard
    ArenaMessages::NodeStatus nodeStatus = this->reportedStatus;
    nodeStatus.nodeId = this->roomNodeConfiguration.nodeId;
    nodeStatus.commandEndpoint = getAdvertisedEndpoint(this->getCommandEndpoint(),
                                                       this->roomNodeConfiguration.advertisedAddress);
    nodeStatus.snapshotEndpoint
        = getAdvertisedEndpoint(this->roomSimulation.getSnapshotEndpoint(),
                                this->roomNodeConfiguration.advertisedAddress);
    nodeStatus.spectatorEndpoint
        = getAdvertisedEndpoint(this->roomSimulation.getSpectatorEndpoint(),
                                this->roomNodeConfiguration.advertisedAddress);
    nodeStatus.serverKey = this->getServerKey();

    // a fresh node token proves the report to the lobby, it is bound to the command endpoint
    nodeStatus.token.clear();
    if (this->tokenAuthority != nullptr) {
        TokenAuthority::Token token;
        const std::vector<uint8_t> binding(nodeStatus.commandEndpoint.cbegin(),
                                           nodeStatus.commandEndpoint.cend());
        if (this->tokenAuthority->issue(ArenaMessages::getNodeSubject(nodeStatus.nodeId),
                                        ArenaDefinitions::NODE_TOKEN_AUDIENCE,
                                        binding,
                                        token)
            == TokenAuthority::TokenStatusType::VALID) {
            nodeStatus.token = TokenAuthority::getTokenBytes(token);
        }
    }

    // report must be valid and fit one envelope
    uint64_t nodeReportCount = 0;
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        nodeReportCount = this->roomServerStatistics.nodeReportCount;
    }
    const ArenaMessages::NodeReport nodeReport(nodeStatus);
    const Envelope::Envelope envelope(ArenaDefinitions::fromArenaMessageType(
                                          ArenaDefinitions::ArenaMessageType::NODE_REPORT),
                                      nodeReportCount + 1,
                                      this->getClock().getWallTime(),
                                      nodeReport.getBytes());
    if (!nodeReport.getValid() || !envelope.getValid()) {
        // warn the user
        const std::string warningMessage = "RoomServer " + this->getName()
                                           + " can not build its node report";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // send the report without blocking, a report that can not go is replaced by the next one
    std::vector<zmq::message_t> frames;
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    const Definitions::SocketStatusType socketStatusType = this->lobbySocket.send(frames, true);
    if (socketStatusType == Definitions::SocketStatusType::SENT) {
        this->addCount(&RoomServerStatistics::nodeReportCount);
        if (this->reportFailing) {
            // notify the user
            const std::string reachedMessage = "RoomServer " + this->getName()
                                               + " reaches the lobby again";
            Utils::logDebug(reachedMessage);
        }
        this->reportFailing = false;
        return;
    }

    // warn the user once until a report goes out again
    if (!this->reportFailing) {
        const std::string warningMessage = "RoomServer " + this->getName()
                                           + " can not report to the lobby: "
                                           + std::string(
                                               Definitions::fromSocketStatusType(socketStatusType))
                                           + ", the next report follows in a period";
        Utils::logWarning(warningMessage);
    }
    this->reportFailing = true;
}

void RoomServer::sendJoinRefusal(const std::string &routingId,
                                 const uint64_t requestId,
                                 const ArenaDefinitions::ArenaStatusType arenaStatusType)
{
    // answer the join with the status and nothing else, counted before it goes out
    ArenaMessages::JoinResult joinResult;
    joinResult.arenaStatusType = arenaStatusType;
    joinResult.tickPeriod = this->roomNodeConfiguration.tickPeriod;
    const ArenaMessages::JoinResponse joinResponse(joinResult);
    this->addCount(&RoomServerStatistics::refusedJoinCount);
    this->sendToPeer(routingId,
                     ArenaDefinitions::fromArenaMessageType(
                         ArenaDefinitions::ArenaMessageType::JOIN_RESPONSE),
                     requestId,
                     joinResponse.getBytes());
}

void RoomServer::sendErrorResponse(const std::string &routingId,
                                   const Definitions::MessageStatusType messageStatusType,
                                   const uint64_t requestId)
{
    // answer with the reason and the request id of the refused message
    const ControlMessages::ErrorResponse errorResponse(messageStatusType, requestId);
    this->sendToPeer(routingId,
                     Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE),
                     requestId,
                     errorResponse.getBytes());
}

bool RoomServer::sendCommand(const ArenaDefinitions::SimulationCommandType simulationCommandType,
                             const std::vector<uint8_t> &body)
{
    // message must be built
    if (body.empty()) {
        return false;
    }

    // send the command byte and the array without blocking the network thread
    const uint8_t commandByte = ArenaDefinitions::fromSimulationCommandType(simulationCommandType);
    std::vector<zmq::message_t> frames;
    frames.emplace_back(&commandByte, 1);
    frames.emplace_back(body.data(), body.size());
    const Definitions::SocketStatusType socketStatusType = this->pairSocket.send(frames, true);
    if (socketStatusType == Definitions::SocketStatusType::SENT) {
        return true;
    }

    // warn the user, the simulation is gone or does not keep up
    if (socketStatusType != Definitions::SocketStatusType::TERMINATED) {
        this->addCount(&RoomServerStatistics::droppedCommandCount);
        const std::string warningMessage = "RoomServer " + this->getName()
                                           + " dropped a command for the simulation: "
                                           + std::string(
                                               Definitions::fromSocketStatusType(socketStatusType));
        Utils::logWarning(warningMessage);
    }
    return false;
}

void RoomServer::sendLeave(const uint32_t roomId, const uint16_t entityId)
{
    // a LEAVE that does not fit waits for the next pass
    if (!this->sendCommand(ArenaDefinitions::SimulationCommandType::LEAVE,
                           RoomSimulation::getSeatCommandBytes(roomId, entityId))) {
        this->unsentLeaves.insert(std::make_pair(roomId, entityId));
    }
}

void RoomServer::sendUnsentLeaves()
{
    // the seats go in order, the first LEAVE that does not fit ends the pass
    const std::set<std::pair<uint32_t, uint16_t>>::const_iterator unsentIterator = std::find_if(
        this->unsentLeaves.cbegin(),
        this->unsentLeaves.cend(),
        [this](const std::pair<uint32_t, uint16_t> &seat) {
            // the PAIR must take the LEAVE
            return !this->sendCommand(ArenaDefinitions::SimulationCommandType::LEAVE,
                                      RoomSimulation::getSeatCommandBytes(seat.first, seat.second));
        });
    this->unsentLeaves.erase(this->unsentLeaves.cbegin(), unsentIterator);
}

void RoomServer::removeSession(const std::string &sessionId)
{
    // session must be known
    const std::map<std::string, Session>::iterator sessionIterator = this->sessions.find(sessionId);
    if (sessionIterator == this->sessions.end()) {
        return;
    }

    // forget the connection, the seat, the heartbeat and the rate limit, a pending join is answered into the void
    if (!sessionIterator->second.routingId.empty()) {
        this->peerSessions.erase(sessionIterator->second.routingId);
    }
    if (sessionIterator->second.entityId != 0) {
        this->seatSessions.erase(
            getSeatKey(sessionIterator->second.roomId, sessionIterator->second.entityId));
    }
    this->sessions.erase(sessionIterator);
    this->rateLimiters.erase(sessionId);
    this->heartbeatTracker.removePeer(sessionId);
    this->setSessionCount();
}

void RoomServer::setSessionPeer(const std::string &sessionId, const std::string &routingId)
{
    // session must not have the connection already
    Session &session = this->sessions.at(sessionId);
    if (session.routingId == routingId) {
        return;
    }

    // the old connection of the session is forgotten, a message on it finds no session any more
    if (!session.routingId.empty()) {
        this->peerSessions.erase(session.routingId);
        this->addCount(&RoomServerStatistics::movedSessionCount);
    }

    // another session of the connection loses it, its heartbeats find it lost
    const std::map<std::string, std::string>::iterator peerIterator = this->peerSessions.find(
        routingId);
    if (peerIterator != this->peerSessions.end()) {
        this->sessions.at(peerIterator->second).routingId.clear();
    }

    // the connection speaks for this session from now on
    this->peerSessions[routingId] = sessionId;
    session.routingId = routingId;
}

void RoomServer::sendJoinCommand(const std::string &sessionId,
                                 const std::string &name,
                                 const uint32_t roomId,
                                 const std::vector<uint8_t> &nonce)
{
    // the answer of the simulation finds the session by the token
    const uint64_t joinToken = this->nextJoinToken;
    ++this->nextJoinToken;
    Session &session = this->sessions.at(sessionId);
    if (this->sendCommand(ArenaDefinitions::SimulationCommandType::JOIN,
                          RoomSimulation::getJoinCommandBytes(joinToken, roomId, name))) {
        PendingJoin pendingJoin;
        pendingJoin.sessionId = sessionId;
        pendingJoin.nonce = nonce;
        pendingJoin.sentTime = this->getClock().getTime();
        this->pendingJoins[joinToken] = pendingJoin;
        session.joinToken = joinToken;
        return;
    }

    // the simulation can not take the join, the player may try again with the same ticket
    if (!nonce.empty()) {
        this->usedTicketNonces.erase(nonce);
    }
    const uint64_t joinRequestId = session.joinRequestId;
    const std::string routingId = session.routingId;
    this->removeSession(sessionId);
    this->sendJoinRefusal(routingId, joinRequestId, ArenaDefinitions::ArenaStatusType::NODE_FULL);
}

void RoomServer::resumeSession(const std::string &sessionId, const Envelope::Envelope &envelope)
{
    // the answer carries the latest request id of the player
    Session &session = this->sessions.at(sessionId);
    session.joinRequestId = envelope.getRequestId();

    // a join that the simulation did not answer yet is answered once
    if (session.entityId == 0) {
        session.sessionStateType = ArenaDefinitions::SessionStateType::JOINING;
        return;
    }

    // a rejoin that the simulation did not answer yet is answered once
    if (session.joinToken != 0) {
        session.sessionStateType = ArenaDefinitions::SessionStateType::REJOINED;
        return;
    }

    // the seat gets keyframes again and the simulation tells the tick, a failed send waits for the next join
    const uint64_t joinToken = this->nextJoinToken;
    ++this->nextJoinToken;
    if (!this->sendCommand(ArenaDefinitions::SimulationCommandType::RESUME,
                           RoomSimulation::getResumeCommandBytes(session.roomId,
                                                                 session.entityId,
                                                                 joinToken))) {
        return;
    }
    session.sessionStateType = ArenaDefinitions::SessionStateType::REJOINED;
    PendingJoin pendingJoin;
    pendingJoin.sessionId = sessionId;
    pendingJoin.sentTime = this->getClock().getTime();
    this->pendingJoins[joinToken] = pendingJoin;
    session.joinToken = joinToken;
}

void RoomServer::handleJoined(const zmq::message_t &frame)
{
    // answer is the token, the status, the seat, the tick and the seed
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    uint64_t joinToken = 0;
    uint8_t status = 0;
    uint32_t roomId = 0;
    uint16_t entityId = 0;
    ArenaMessages::JoinResult joinResult;
    if (!RoomSimulation::readCommandFields(messageReader,
                                           frame,
                                           RoomSimulation::JOINED_COMMAND_FIELD_COUNT,
                                           elements)
        || !MessageReader::readUint64(elements.at(0), joinToken)
        || !MessageReader::readUint8(elements.at(1), status)
        || !MessageReader::readUint32(elements.at(2), roomId)
        || !MessageReader::readUint16(elements.at(3), entityId)
        || !MessageReader::readUint64(elements.at(4), joinResult.tick)
        || !MessageReader::readUint64(elements.at(5), joinResult.seed)) {
        return;
    }
    joinResult.arenaStatusType = ArenaDefinitions::toArenaStatusType(status);

    // the answer ends its pending join
    const std::map<uint64_t, PendingJoin>::iterator pendingIterator = this->pendingJoins.find(
        joinToken);
    const bool pending = pendingIterator != this->pendingJoins.end();
    PendingJoin pendingJoin;
    if (pending) {
        pendingJoin = pendingIterator->second;
        this->pendingJoins.erase(pendingIterator);
    }

    // a new seat that nobody waits for any more goes back, its session left or gave up
    const std::map<std::string, Session>::iterator sessionIterator = this->sessions.find(
        pendingJoin.sessionId);
    if (!pending || sessionIterator == this->sessions.end()
        || sessionIterator->second.joinToken != joinToken) {
        if (joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED
            && this->seatSessions.find(getSeatKey(roomId, entityId)) == this->seatSessions.end()) {
            this->sendLeave(roomId, entityId);
        }
        return;
    }
    Session &session = sessionIterator->second;
    session.joinToken = 0;

    // a refused join or a rejoin of a seat that is gone frees the session and the ticket for a new try
    if (joinResult.arenaStatusType != ArenaDefinitions::ArenaStatusType::ACCEPTED
        && joinResult.arenaStatusType != ArenaDefinitions::ArenaStatusType::RESUMED) {
        if (!pendingJoin.nonce.empty()) {
            this->usedTicketNonces.erase(pendingJoin.nonce);
        }
        const uint64_t joinRequestId = session.joinRequestId;
        const std::string routingId = session.routingId;
        this->removeSession(pendingJoin.sessionId);
        this->sendJoinRefusal(routingId, joinRequestId, joinResult.arenaStatusType);
        return;
    }

    // the session plays in its seat
    session.roomId = roomId;
    session.entityId = entityId;
    if (joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::RESUMED) {
        joinResult.resumed = true;
        session.sessionStateType = ArenaDefinitions::SessionStateType::REJOINED;
        this->addCount(&RoomServerStatistics::resumedJoinCount);
    } else {
        session.sessionStateType = ArenaDefinitions::SessionStateType::PLAYING;
        this->addCount(&RoomServerStatistics::acceptedJoinCount);
    }
    this->seatSessions[getSeatKey(roomId, entityId)] = pendingJoin.sessionId;

    // answer the join with the seat and the snapshot endpoint that the player reaches
    joinResult.roomId = roomId;
    joinResult.entityId = entityId;
    joinResult.tickPeriod = this->roomNodeConfiguration.tickPeriod;
    joinResult.snapshotEndpoint
        = getAdvertisedEndpoint(this->roomSimulation.getSnapshotEndpoint(),
                                this->roomNodeConfiguration.advertisedAddress);
    const ArenaMessages::JoinResponse joinResponse(joinResult);
    this->sendToSession(pendingJoin.sessionId,
                        ArenaDefinitions::fromArenaMessageType(
                            ArenaDefinitions::ArenaMessageType::JOIN_RESPONSE),
                        session.joinRequestId,
                        joinResponse.getBytes());
}

void RoomServer::handleKick(const zmq::message_t &frame)
{
    // kick is the seat and the reason
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    uint32_t roomId = 0;
    uint16_t entityId = 0;
    uint8_t reason = 0;
    if (!RoomSimulation::readCommandFields(messageReader,
                                           frame,
                                           RoomSimulation::KICK_COMMAND_FIELD_COUNT,
                                           elements)
        || !MessageReader::readUint32(elements.at(0), roomId)
        || !MessageReader::readUint16(elements.at(1), entityId)
        || !MessageReader::readUint8(elements.at(2), reason)) {
        return;
    }

    // the simulation freed the seat itself, a kept LEAVE would hit the next player of the seat
    this->unsentLeaves.erase(std::make_pair(roomId, entityId));

    // seat must belong to a session
    const std::map<uint64_t, std::string>::iterator seatIterator = this->seatSessions.find(
        getSeatKey(roomId, entityId));
    if (seatIterator == this->seatSessions.end()) {
        return;
    }
    const std::string sessionId = seatIterator->second;
    this->seatSessions.erase(seatIterator);

    // the simulation freed the seat already, so the kick sends no LEAVE that could hit a new player
    const std::map<std::string, Session>::iterator sessionIterator = this->sessions.find(sessionId);
    if (sessionIterator == this->sessions.end()) {
        return;
    }
    sessionIterator->second.entityId = 0;
    const ArenaDefinitions::KickReasonType kickReasonType = ArenaDefinitions::toKickReasonType(
        reason);
    this->kickSession(sessionId,
                      kickReasonType,
                      kickReasonType == ArenaDefinitions::KickReasonType::CHEATING
                          ? "the room refused too many inputs"
                          : "the seat is gone, join again");
}

void RoomServer::removeStalledJoins(const std::chrono::milliseconds currentTime)
{
    // joins that the simulation did not answer within the session timeout
    std::vector<uint64_t> stalledJoinTokens;
    std::for_each(this->pendingJoins.cbegin(),
                  this->pendingJoins.cend(),
                  [currentTime,
                   &stalledJoinTokens](const std::pair<const uint64_t, PendingJoin> &entry) {
                      // join must wait for the session timeout
                      if (currentTime - entry.second.sentTime
                          >= ArenaSettings::SESSION_TIMEOUT_MSEC) {
                          stalledJoinTokens.push_back(entry.first);
                      }
                  });

    // a late answer finds no pending join and gives its new seat back
    std::for_each(stalledJoinTokens.cbegin(),
                  stalledJoinTokens.cend(),
                  [this](const uint64_t joinToken) {
                      // forget the join, the session must still wait for it
                      const PendingJoin pendingJoin = this->pendingJoins.at(joinToken);
                      this->pendingJoins.erase(joinToken);
                      const std::map<std::string, Session>::iterator sessionIterator
                          = this->sessions.find(pendingJoin.sessionId);
                      if (sessionIterator == this->sessions.end()
                          || sessionIterator->second.joinToken != joinToken) {
                          return;
                      }
                      sessionIterator->second.joinToken = 0;

                      // a rejoin keeps its seat, the player asks again
                      if (sessionIterator->second.entityId != 0) {
                          return;
                      }

                      // a join is refused, the player may try again with the same ticket
                      if (!pendingJoin.nonce.empty()) {
                          this->usedTicketNonces.erase(pendingJoin.nonce);
                      }
                      const uint64_t joinRequestId = sessionIterator->second.joinRequestId;
                      const std::string routingId = sessionIterator->second.routingId;
                      this->removeSession(pendingJoin.sessionId);
                      this->sendJoinRefusal(routingId,
                                            joinRequestId,
                                            ArenaDefinitions::ArenaStatusType::NODE_FULL);

                      // warn the user without the session id
                      const std::string warningMessage
                          = "RoomServer " + this->getName()
                            + " refused a join that its simulation did not answer";
                      Utils::logWarning(warningMessage);
                  });
}

void RoomServer::removeExpiredNonces(const std::chrono::milliseconds wallTime)
{
    // a nonce is kept until its ticket expires
    std::vector<std::vector<uint8_t>> expiredNonces;
    std::for_each(this->usedTicketNonces.cbegin(),
                  this->usedTicketNonces.cend(),
                  [wallTime, &expiredNonces](
                      const std::pair<const std::vector<uint8_t>, std::chrono::milliseconds> &entry) {
                      // ticket of the nonce must have expired
                      if (entry.second < wallTime) {
                          expiredNonces.push_back(entry.first);
                      }
                  });

    // forget the expired nonces
    std::for_each(expiredNonces.cbegin(),
                  expiredNonces.cend(),
                  [this](const std::vector<uint8_t> &expiredNonce) {
                      this->usedTicketNonces.erase(expiredNonce);
                  });
}

void RoomServer::removeEndedBans(const std::chrono::milliseconds currentTime)
{
    // a ban lasts until its end
    std::vector<std::string> endedBans;
    std::for_each(this->bannedNames.cbegin(),
                  this->bannedNames.cend(),
                  [currentTime, &endedBans](
                      const std::pair<const std::string, std::chrono::milliseconds> &entry) {
                      // ban must have ended
                      if (entry.second <= currentTime) {
                          endedBans.push_back(entry.first);
                      }
                  });

    // forget the ended bans
    std::for_each(endedBans.cbegin(), endedBans.cend(), [this](const std::string &endedBan) {
        this->bannedNames.erase(endedBan);
    });
}

void RoomServer::forwardToSimulation(Session &session, const Envelope::Envelope &envelope)
{
    // a session without a seat has nothing to send yet
    if (session.entityId == 0) {
        return;
    }

    // a NACK names the channel that lacks its keyframe
    if (envelope.getMessageType()
        != ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::INPUT)) {
        const ArenaMessages::NackMessage nackMessage(envelope.getBody().data(),
                                                     envelope.getBody().size());
        if (!nackMessage.getValid()) {
            this->addCount(&RoomServerStatistics::malformedCount);
            this->sendErrorResponse(session.routingId,
                                    Definitions::MessageStatusType::MALFORMED_PAYLOAD,
                                    envelope.getRequestId());
            return;
        }
        [[maybe_unused]] const bool sent
            = this->sendCommand(ArenaDefinitions::SimulationCommandType::NACK,
                                RoomSimulation::getNackCommandBytes(session.roomId,
                                                                    session.entityId,
                                                                    nackMessage.getChannelType(),
                                                                    nackMessage.getLastTick()));
        return;
    }

    // an input is checked by the simulation
    const ArenaMessages::InputMessage inputMessage(envelope.getBody().data(),
                                                   envelope.getBody().size());
    if (!inputMessage.getValid()) {
        this->addCount(&RoomServerStatistics::malformedCount);
        this->sendErrorResponse(session.routingId,
                                Definitions::MessageStatusType::MALFORMED_PAYLOAD,
                                envelope.getRequestId());
        return;
    }

    // the first input of a rejoined session makes it play again
    if (session.sessionStateType == ArenaDefinitions::SessionStateType::REJOINED) {
        session.sessionStateType = ArenaDefinitions::SessionStateType::PLAYING;
    }
    [[maybe_unused]] const bool sent
        = this->sendCommand(ArenaDefinitions::SimulationCommandType::INPUT,
                            RoomSimulation::getInputCommandBytes(session.roomId,
                                                                 session.entityId,
                                                                 envelope.getBytes()));
}

void RoomServer::setRateLimited(const std::string &sessionId,
                                const std::chrono::milliseconds currentTime)
{
    // a message above the rate is dropped and counted
    this->addCount(&RoomServerStatistics::rateLimitedCount);
    Session &session = this->sessions.at(sessionId);

    // drops that follow within a heartbeat period belong to one flood
    if (currentTime - session.lastDroppedTime > ArenaSettings::SESSION_HEARTBEAT_PERIOD_MSEC) {
        session.droppedMessageCount = 0;
    }
    ++session.droppedMessageCount;
    session.lastDroppedTime = currentTime;

    // a sustained flood ends the session
    if (session.droppedMessageCount >= ArenaSettings::KICK_REJECTED_INPUT_COUNT) {
        this->kickSession(sessionId,
                          ArenaDefinitions::KickReasonType::FLOODING,
                          "the session sent faster than its rate limit");
    }
}

void RoomServer::setBanned(const std::string &name, const std::chrono::milliseconds currentTime)
{
    // a full list forgets the bans that ended, then the ban that ends first
    const bool known = this->bannedNames.find(name) != this->bannedNames.end();
    if (!known && this->bannedNames.size() >= ArenaSettings::MAXIMUM_BAN_COUNT) {
        this->removeEndedBans(currentTime);
    }
    if (!known && this->bannedNames.size() >= ArenaSettings::MAXIMUM_BAN_COUNT) {
        const std::map<std::string, std::chrono::milliseconds>::iterator firstEndingIterator = std::
            min_element(this->bannedNames.begin(),
                        this->bannedNames.end(),
                        [](const std::pair<const std::string, std::chrono::milliseconds> &first,
                           const std::pair<const std::string, std::chrono::milliseconds> &second) {
                            // order the bans by their end
                            return first.second < second.second;
                        });
        this->bannedNames.erase(firstEndingIterator);
    }

    // ban the name for the ban period
    this->bannedNames[name] = currentTime + ArenaSettings::BAN_PERIOD_MSEC;
}

void RoomServer::addCount(uint64_t RoomServerStatistics::*counter)
{
    // count the event under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    ++(this->roomServerStatistics.*counter);
}

void RoomServer::setSessionCount()
{
    // expose the number of sessions under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->roomServerStatistics.sessionCount = this->sessions.size();
}

} // namespace netcom::RoomServer
