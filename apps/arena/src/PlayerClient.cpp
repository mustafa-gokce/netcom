#include "../include/PlayerClient.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <limits>
#include <string>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../security/include/Crypto.h"
#include "../../../security/include/CurveKeys.h"
#include "../../../security/include/KeyStore.h"
#include "../include/ArenaSettings.h"

namespace netcom::PlayerClient {

namespace {

/*
 * Get the entity of a state of the wire with its positions in world units.
 */
[[nodiscard]] World::Entity getEntityWithState(const ArenaMessages::EntityState &entityState)
{
    // take over what the wire carries
    World::Entity entity;
    entity.entityId = entityState.entityId;
    entity.entityKindType = entityState.entityKindType;
    entity.positionX = ArenaMessages::getPosition(entityState.positionX);
    entity.positionY = ArenaMessages::getPosition(entityState.positionY);
    entity.directionType = entityState.directionType;
    entity.health = static_cast<int32_t>(entityState.health);
    entity.entityFlags = entityState.entityFlags;

    // expose the entity
    return entity;
}

/*
 * Get the distance of two entities as the larger of the distances on both axes in world units.
 */
[[nodiscard]] int32_t getDistance(const World::Entity &first, const World::Entity &second)
{
    // expose the larger distance of the two axes
    return std::max(std::abs(first.positionX - second.positionX),
                    std::abs(first.positionY - second.positionY));
}

/*
 * Get the state of an entity, false when the id is not in the states.
 */
[[nodiscard]] bool getStateWithId(const std::vector<ArenaMessages::EntityState> &entityStates,
                                  const uint16_t entityId,
                                  ArenaMessages::EntityState &entityState)
{
    // state must exist
    const std::vector<ArenaMessages::EntityState>::const_iterator stateIterator
        = std::find_if(entityStates.cbegin(),
                       entityStates.cend(),
                       [entityId](const ArenaMessages::EntityState &candidateState) {
                           return candidateState.entityId == entityId;
                       });
    if (stateIterator == entityStates.cend()) {
        return false;
    }

    // expose the state
    entityState = *stateIterator;
    return true;
}

/*
 * Apply the changes of a delta to the states of its keyframe, a gone entity is removed and a new one added.
 */
void applyChanges(std::vector<ArenaMessages::EntityState> &entityStates,
                  const std::vector<ArenaMessages::EntityChange> &entityChanges)
{
    std::for_each(entityChanges.cbegin(),
                  entityChanges.cend(),
                  [&entityStates](const ArenaMessages::EntityChange &entityChange) {
                      // a gone entity leaves the states
                      const uint16_t entityId = entityChange.entityId;
                      const std::vector<ArenaMessages::EntityState>::iterator stateIterator
                          = std::find_if(entityStates.begin(),
                                         entityStates.end(),
                                         [entityId](
                                             const ArenaMessages::EntityState &candidateState) {
                                             return candidateState.entityId == entityId;
                                         });
                      if ((entityChange.changeMask & ArenaDefinitions::CHANGE_REMOVED) != 0) {
                          if (stateIterator != entityStates.end()) {
                              entityStates.erase(stateIterator);
                          }
                          return;
                      }

                      // a new entity starts empty
                      ArenaMessages::EntityState entityState;
                      entityState.entityId = entityId;
                      if (stateIterator != entityStates.end()) {
                          entityState = *stateIterator;
                      }

                      // take over the fields that the mask names
                      if ((entityChange.changeMask & ArenaDefinitions::CHANGE_KIND) != 0) {
                          entityState.entityKindType = entityChange.entityState.entityKindType;
                      }
                      if ((entityChange.changeMask & ArenaDefinitions::CHANGE_POSITION) != 0) {
                          entityState.positionX = entityChange.entityState.positionX;
                          entityState.positionY = entityChange.entityState.positionY;
                      }
                      if ((entityChange.changeMask & ArenaDefinitions::CHANGE_FACING) != 0) {
                          entityState.directionType = entityChange.entityState.directionType;
                      }
                      if ((entityChange.changeMask & ArenaDefinitions::CHANGE_HEALTH) != 0) {
                          entityState.health = entityChange.entityState.health;
                      }
                      if ((entityChange.changeMask & ArenaDefinitions::CHANGE_FLAGS) != 0) {
                          entityState.entityFlags = entityChange.entityState.entityFlags;
                      }

                      // keep the changed entity at its place, the states stay in rising id order
                      if (stateIterator != entityStates.end()) {
                          *stateIterator = entityState;
                          return;
                      }
                      const std::vector<ArenaMessages::EntityState>::iterator insertIterator
                          = std::find_if(entityStates.begin(),
                                         entityStates.end(),
                                         [entityId](
                                             const ArenaMessages::EntityState &candidateState) {
                                             return candidateState.entityId > entityId;
                                         });
                      entityStates.insert(insertIterator, entityState);
                  });
}

/*
 * Get a position between two quantised positions, the numerator over the denominator of the way.
 */
[[nodiscard]] uint16_t getMixedPosition(const uint16_t from,
                                        const uint16_t to,
                                        const int64_t numerator,
                                        const int64_t denominator)
{
    // move the way in 64 bit so a long span does not overflow
    const int64_t distance = static_cast<int64_t>(to) - static_cast<int64_t>(from);
    const int64_t mixed = static_cast<int64_t>(from) + distance * numerator / denominator;

    // keep the position inside the range of the wire
    return static_cast<uint16_t>(
        std::clamp<int64_t>(mixed, 0, std::numeric_limits<uint16_t>::max()));
}

/*
 * Get the states between two snapshots, the numerator over the denominator of the way from the first to the second.
 */
[[nodiscard]] std::vector<ArenaMessages::EntityState> getMixedStates(const TimedSnapshot &from,
                                                                     const TimedSnapshot &to,
                                                                     const int64_t numerator,
                                                                     const int64_t denominator)
{
    // an entity of the first snapshot moves towards its place in the second one
    std::vector<ArenaMessages::EntityState> mixedStates;
    std::for_each(from.entityStates.cbegin(),
                  from.entityStates.cend(),
                  [&mixedStates, &to, numerator, denominator](
                      const ArenaMessages::EntityState &fromState) {
                      // an entity that is gone in the second snapshot stays until then
                      ArenaMessages::EntityState toState;
                      ArenaMessages::EntityState mixedState = fromState;
                      if (getStateWithId(to.entityStates, fromState.entityId, toState)) {
                          mixedState.positionX = getMixedPosition(fromState.positionX,
                                                                  toState.positionX,
                                                                  numerator,
                                                                  denominator);
                          mixedState.positionY = getMixedPosition(fromState.positionY,
                                                                  toState.positionY,
                                                                  numerator,
                                                                  denominator);

                          // the discrete fields switch in the middle of the way
                          if (numerator * 2 >= denominator) {
                              mixedState.directionType = toState.directionType;
                              mixedState.health = toState.health;
                              mixedState.entityFlags = toState.entityFlags;
                          }
                      }
                      mixedStates.push_back(mixedState);
                  });

    // expose the states
    return mixedStates;
}

/*
 * Get the states after the newest snapshot, moved on with the speed of the last two snapshots.
 */
[[nodiscard]] std::vector<ArenaMessages::EntityState> getExtrapolatedStates(
    const TimedSnapshot &previous,
    const TimedSnapshot &newest,
    const int64_t elapsedTime,
    const int64_t spanTime)
{
    // an entity that was in both snapshots keeps its speed, the others stay
    std::vector<ArenaMessages::EntityState> extrapolatedStates;
    std::for_each(newest.entityStates.cbegin(),
                  newest.entityStates.cend(),
                  [&extrapolatedStates, &previous, elapsedTime, spanTime](
                      const ArenaMessages::EntityState &newestState) {
                      ArenaMessages::EntityState previousState;
                      ArenaMessages::EntityState extrapolatedState = newestState;
                      if (getStateWithId(previous.entityStates,
                                         newestState.entityId,
                                         previousState)) {
                          // the way beyond the newest position is the speed times the elapsed time
                          extrapolatedState.positionX = getMixedPosition(previousState.positionX,
                                                                         newestState.positionX,
                                                                         spanTime + elapsedTime,
                                                                         spanTime);
                          extrapolatedState.positionY = getMixedPosition(previousState.positionY,
                                                                         newestState.positionY,
                                                                         spanTime + elapsedTime,
                                                                         spanTime);
                      }
                      extrapolatedStates.push_back(extrapolatedState);
                  });

    // expose the states
    return extrapolatedStates;
}

/*
 * Get the input flag of a key, zero for a key that does nothing.
 */
[[nodiscard]] uint8_t getInputFlagWithKey(const TerminalSequence::KeyType keyType,
                                          const char character)
{
    // arrows move
    if (keyType == TerminalSequence::KeyType::UP) {
        return ArenaDefinitions::INPUT_UP;
    }
    if (keyType == TerminalSequence::KeyType::DOWN) {
        return ArenaDefinitions::INPUT_DOWN;
    }
    if (keyType == TerminalSequence::KeyType::LEFT) {
        return ArenaDefinitions::INPUT_LEFT;
    }
    if (keyType == TerminalSequence::KeyType::RIGHT) {
        return ArenaDefinitions::INPUT_RIGHT;
    }

    // letters move and fire
    if (keyType != TerminalSequence::KeyType::CHARACTER) {
        return 0;
    }
    switch (std::tolower(static_cast<int>(static_cast<uint8_t>(character)))) {
    case 'w': {
        return ArenaDefinitions::INPUT_UP;
    }
    case 's': {
        return ArenaDefinitions::INPUT_DOWN;
    }
    case 'a': {
        return ArenaDefinitions::INPUT_LEFT;
    }
    case 'd': {
        return ArenaDefinitions::INPUT_RIGHT;
    }
    case 'f':
    case ' ': {
        return ArenaDefinitions::INPUT_FIRE;
    }
    default: {
        return 0;
    }
    }
}

/*
 * Get the text in lower case.
 */
[[nodiscard]] std::string getLowerText(const std::string_view text)
{
    // lower every letter
    std::string lowerText(text);
    std::transform(lowerText.begin(), lowerText.end(), lowerText.begin(), [](const char character) {
        return static_cast<char>(std::tolower(static_cast<int>(static_cast<uint8_t>(character))));
    });

    // expose the text
    return lowerText;
}

} // namespace

PlayerClient::PlayerClient(Context::Context &context,
                           const Clock::Clock &clock,
                           const std::string_view name,
                           const PlayerConfiguration &playerConfiguration)
    : context(context)
    , clock(clock)
    , name(name)
    , playerConfiguration(playerConfiguration)
    , reactor(*this, clock)
    , sessionSocket(context, Definitions::SocketType::DEALER, name)
    , snapshotSocket(context, Definitions::SocketType::SUB, name)
    , lobbyClient(nullptr)
    , terminal()
    , arenaView()
    , world(0)
    , retryPolicy(playerConfiguration.seed)
    , traceStream()
    , sessionId()
    , matchResult()
    , joinResult()
    , roomKeyframeStates()
    , playerKeyframeStates()
    , roomKeyframeTick(0)
    , playerKeyframeTick(0)
    , timedSnapshots()
    , publicStates()
    , pendingInputs()
    , predictedEntity()
    , inputFlags(0)
    , nextSequence(1)
    , lastInputTick(0)
    , attempt(0)
    , firstAttemptTime(std::chrono::milliseconds::zero())
    , nextAttemptTime(std::chrono::milliseconds::zero())
    , lastReceivedTime(std::chrono::milliseconds::zero())
    , lastSentTime(std::chrono::milliseconds::zero())
    , nextRenderTime(std::chrono::milliseconds::zero())
    , joinTime(std::chrono::milliseconds::zero())
    , lobbyRequestId(0)
    , secondByteCount(0)
    , secondStartTime(std::chrono::milliseconds::zero())
    , retryReportSet(false)
    , retryReport()
    , playerStatistics()
    , sessionIndex(0)
    , snapshotIndex(0)
    , lobbyIndex(0)
    , commandEndpoint()
    , snapshotEndpoint()
    , serverKey()
    , ticket()
    , clientKeyPair()
    , awaitingAnswer(false)
    , quitRequested(false)
    , joinRequestId(0)
    , heartbeatCounter(0)
    , attemptEndpoints()
    , pendingSentTimes()
    , nackTimes()
    , keyExpiryTimes()
    , roomKeyframeHeld(false)
    , playerKeyframeHeld(false)
    , joined(false)
    , connectedSnapshotEndpoint()
    , subscribedRoomId(0)
    , messageText()
    , rosterText()
    , socketsWatched(false)
    , lobbyFirst(false)
{
    // the client waits for its start
    this->playerStatistics.clientStateType = ArenaDefinitions::ClientStateType::IDLE;
}

PlayerClient::~PlayerClient()
{
    // invoke clean up procedure
    this->close();
}

bool PlayerClient::start()
{
    // client must not be started yet
    if (this->playerStatistics.clientStateType != ArenaDefinitions::ClientStateType::IDLE) {
        Utils::logWarning("Client " + this->name + " is started already");
        return false;
    }

    // a start that fails leaves the client closed and idle, so it can start again
    if (!this->openClient()) {
        this->close();
        this->playerStatistics.clientStateType = ArenaDefinitions::ClientStateType::IDLE;
        return false;
    }
    return true;
}

bool PlayerClient::openClient()
{
    // name must be one that the room accepts
    if (!ArenaMessages::getNameValid(this->name)) {
        Utils::logWarning("Client " + this->name + " has a name that the arena does not accept");
        return false;
    }

    // client needs a room or a lobby to play in
    if (this->playerConfiguration.roomEndpoint.empty()
        && this->playerConfiguration.lobbyEndpoint.empty()) {
        Utils::logWarning("Client " + this->name + " has neither a room nor a lobby");
        return false;
    }

    // session id must come from the random source, it is never logged
    this->sessionId = Crypto::getRandomBytes(ArenaSettings::SESSION_ID_SIZE);
    if (this->sessionId.size() != ArenaSettings::SESSION_ID_SIZE) {
        Utils::logWarning("Client " + this->name + " can not create a session id");
        return false;
    }

    // interactive client needs a terminal
    if (this->playerConfiguration.interactive) {
        if (!this->terminal.open()) {
            Utils::logWarning("Client " + this->name + " can not open the terminal");
            return false;
        }
        size_t rowCount = 0;
        size_t columnCount = 0;
        [[maybe_unused]] const bool sizeKnown = this->terminal.getSize(rowCount, columnCount);
        this->arenaView.setSize(rowCount, columnCount);
        [[maybe_unused]] const bool cleared = this->terminal.write(
            TerminalSequence::getHideCursorText() + TerminalSequence::getClearScreenText());
    }

    // trace file gets its header
    if (!this->playerConfiguration.tracePath.empty()) {
        this->traceStream.open(this->playerConfiguration.tracePath, std::ios::out | std::ios::trunc);
        if (!this->traceStream.is_open()) {
            Utils::logWarning("Client " + this->name + " can not open the trace file "
                              + this->playerConfiguration.tracePath);
            return false;
        }
        this->traceStream << "time_ms,kind,entity,tick,x,y\n";
    }

    // watch the sockets once, the session socket opens with the join and the lobby client with the match
    if (!this->socketsWatched) {
        this->sessionIndex = this->reactor.addSocket(this->sessionSocket);
        this->snapshotIndex = this->reactor.addSocket(this->snapshotSocket);
        if (!this->playerConfiguration.lobbyEndpoint.empty()) {
            this->lobbyClient.reset(
                new RequestClient::RequestClient(this->context,
                                                 this->clock,
                                                 *this,
                                                 this->name,
                                                 std::vector<std::string>(
                                                     {this->playerConfiguration.lobbyEndpoint}),
                                                 this->playerConfiguration.seed));
            this->lobbyIndex = this->reactor.addSocket(this->lobbyClient->getSocket());
        }
        this->socketsWatched = true;
    }
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    this->attempt = 0;
    this->lobbyFirst = false;
    this->playerStatistics.roomId = this->playerConfiguration.roomId;
    this->lastReceivedTime = currentTime;
    this->lastSentTime = currentTime;
    this->secondStartTime = currentTime;
    this->nextRenderTime = currentTime;

    // join the room directly
    if (!this->playerConfiguration.roomEndpoint.empty()) {
        // the key of the room is pinned from the key directory
        this->commandEndpoint = this->playerConfiguration.roomEndpoint;
        if (!this->playerConfiguration.keyDirectory.empty()) {
            const KeyStore::KeyStore keyStore(this->playerConfiguration.keyDirectory);
            const CurveKeys::KeyStatusType keyStatusType
                = keyStore.loadPublicKey(std::string(ArenaDefinitions::ROOM_KEY_NAME),
                                         this->serverKey);
            if (keyStatusType != CurveKeys::KeyStatusType::VALID) {
                Utils::logWarning("Client " + this->name + " can not read the key of the room: "
                                  + std::string(CurveKeys::fromKeyStatusType(keyStatusType)));
                return false;
            }
        }

        // first attempt of the join
        this->playerStatistics.clientStateType = ArenaDefinitions::ClientStateType::JOINING;
        this->startAttempt(currentTime);
        return this->awaitingAnswer;
    }

    // ask the lobby for a room, the key of the lobby is pinned from the key directory
    std::string lobbyKey;
    if (!this->playerConfiguration.keyDirectory.empty()) {
        const KeyStore::KeyStore keyStore(this->playerConfiguration.keyDirectory);
        const CurveKeys::KeyStatusType keyStatusType
            = keyStore.loadPublicKey(std::string(ArenaDefinitions::LOBBY_KEY_NAME), lobbyKey);
        if (keyStatusType != CurveKeys::KeyStatusType::VALID) {
            Utils::logWarning("Client " + this->name + " can not read the key of the lobby: "
                              + std::string(CurveKeys::fromKeyStatusType(keyStatusType)));
            return false;
        }
    }
    SocketOptions::SocketOptions socketOptions;
    if (!lobbyKey.empty()) {
        // the lobby needs a pair of this session as well
        const CurveKeys::KeyStatusType generateStatusType = CurveKeys::generate(this->clientKeyPair);
        if (generateStatusType != CurveKeys::KeyStatusType::VALID) {
            Utils::logWarning("Client " + this->name + " can not create its CURVE keys");
            return false;
        }
        socketOptions.mechanismType = Definitions::MechanismType::CURVE;
        socketOptions.curvePublicKey = this->clientKeyPair.publicKey;
        socketOptions.curveSecretKey = this->clientKeyPair.secretKey;
        socketOptions.curveServerKey = lobbyKey;
    }
    if (this->lobbyClient->open(socketOptions) != Definitions::SocketStatusType::CONNECTED) {
        Utils::logWarning("Client " + this->name + " can not connect to the lobby");
        return false;
    }

    // the request of the match has its own bounded retries
    this->playerStatistics.clientStateType = ArenaDefinitions::ClientStateType::MATCHING;
    const ArenaMessages::MatchRequest matchRequest(ArenaDefinitions::ARENA_PROTOCOL_VERSION,
                                                   this->name,
                                                   0);
    const Definitions::RequestStatusType requestStatusType
        = this->lobbyClient->sendRequest(ArenaDefinitions::fromArenaMessageType(
                                             ArenaDefinitions::ArenaMessageType::MATCH_REQUEST),
                                         matchRequest.getBytes(),
                                         this->lobbyRequestId);
    if (requestStatusType == Definitions::RequestStatusType::REJECTED) {
        Utils::logWarning("Client " + this->name + " can not send the match request");
        this->lobbyRequestId = 0;
        return false;
    }

    // client waits for the lobby
    return true;
}

Poller::PollStatusType PlayerClient::runOnce(const std::chrono::milliseconds timeout)
{
    // expose the result of one turn of the reactor
    return this->reactor.runOnce(timeout);
}

void PlayerClient::setInputFlags(const uint8_t newInputFlags)
{
    // hold the flags until they change
    this->inputFlags = static_cast<uint8_t>(newInputFlags & ArenaDefinitions::INPUT_FLAG_MASK);
}

bool PlayerClient::sendInputForTick(const uint64_t tick, const uint8_t tickInputFlags)
{
    // client must play
    if (this->playerStatistics.clientStateType != ArenaDefinitions::ClientStateType::PLAYING) {
        return false;
    }

    // the room checks the flags, a cheat sends them as they are
    return this->sendInput(tick, tickInputFlags, false);
}

void PlayerClient::leave()
{
    // client must still play or try to
    if (!this->getActive()) {
        return;
    }

    // tell the room, a client that lost the room has nobody to tell
    if (this->playerStatistics.clientStateType == ArenaDefinitions::ClientStateType::PLAYING) {
        const ArenaMessages::LeaveMessage leaveMessage;
        [[maybe_unused]] const bool sent
            = this->sendEnvelope(ArenaDefinitions::fromArenaMessageType(
                                     ArenaDefinitions::ArenaMessageType::LEAVE),
                                 leaveMessage.getBytes());
    }

    // forget the request of the lobby, the answer would start a join
    if (this->lobbyClient != nullptr && this->lobbyRequestId != 0) {
        [[maybe_unused]] const bool cancelled = this->lobbyClient->cancelRequest(
            this->lobbyRequestId);
        this->lobbyRequestId = 0;
    }
    this->finish(ArenaDefinitions::ClientStateType::LEFT, "left the room");
}

void PlayerClient::close()
{
    // a client that still plays or tries to ends, so maintain() never opens a socket again
    if (this->getActive()) {
        this->finish(ArenaDefinitions::ClientStateType::LEFT, "closed");
    }

    // close the sockets, the lobby client reports its pending request as cancelled
    this->sessionSocket.close();
    this->snapshotSocket.close();
    if (this->lobbyClient != nullptr) {
        this->lobbyClient->close();
    }

    // close the trace
    if (this->traceStream.is_open()) {
        this->traceStream.close();
    }

    // give the terminal its modes back, on every exit path
    if (this->terminal.getOpened()) {
        this->terminal.close();
    }
}

ArenaDefinitions::ClientStateType PlayerClient::getClientStateType() const
{
    // expose the state
    return this->playerStatistics.clientStateType;
}

bool PlayerClient::getActive() const
{
    // expose whether the client plays or tries to
    return this->playerStatistics.clientStateType == ArenaDefinitions::ClientStateType::MATCHING
           || this->playerStatistics.clientStateType == ArenaDefinitions::ClientStateType::JOINING
           || this->playerStatistics.clientStateType == ArenaDefinitions::ClientStateType::PLAYING
           || this->playerStatistics.clientStateType
                  == ArenaDefinitions::ClientStateType::REJOINING;
}

PlayerStatistics PlayerClient::getPlayerStatistics() const
{
    // expose the counters
    return this->playerStatistics;
}

bool PlayerClient::getRetryReport(RetryReport::RetryReport &latestRetryReport) const
{
    // report must exist
    if (!this->retryReportSet) {
        return false;
    }

    // expose the report
    latestRetryReport = this->retryReport;
    return true;
}

uint64_t PlayerClient::getEstimatedTick(const std::chrono::milliseconds currentTime) const
{
    // client without a seat has no tick
    if (!this->joined) {
        return 0;
    }

    // the room runs on from the tick of its answer
    const int64_t period = this->joinResult.tickPeriod.count();
    const int64_t roomTime = this->getRoomTime(currentTime);

    // expose the tick that the room time falls into
    return static_cast<uint64_t>(std::max<int64_t>(roomTime, 0) / period);
}

bool PlayerClient::getOwnEntity(World::Entity &entity) const
{
    // client must have seen its own player
    if (!this->joined || this->predictedEntity.entityId == 0) {
        return false;
    }

    // expose the own player
    entity = this->predictedEntity;
    return true;
}

std::vector<ArenaMessages::EntityState> PlayerClient::getRenderedStates(
    const std::chrono::milliseconds currentTime) const
{
    // the view of the player is the newest snapshot or the mix of the two around the render time
    std::vector<ArenaMessages::EntityState> renderedStates;
    if (!this->timedSnapshots.empty()) {
        renderedStates = this->timedSnapshots.back().entityStates;
    }
    if (this->playerConfiguration.interpolation && this->timedSnapshots.size() > 1 && this->joined) {
        // render time lies the interpolation delay in the past
        const int64_t period = this->joinResult.tickPeriod.count();
        const int64_t renderTime = this->getRoomTime(currentTime)
                                   - ArenaSettings::INTERPOLATION_DELAY_MSEC.count();
        const TimedSnapshot &oldest = this->timedSnapshots.front();
        const TimedSnapshot &newest = this->timedSnapshots.back();
        const int64_t oldestTime = static_cast<int64_t>(oldest.tick) * period;
        const int64_t newestTime = static_cast<int64_t>(newest.tick) * period;
        if (renderTime <= oldestTime) {
            // too early for any other snapshot
            renderedStates = oldest.entityStates;
        } else if (renderTime >= newestTime) {
            // never extrapolate more than one tick
            const TimedSnapshot &previous = this->timedSnapshots.at(this->timedSnapshots.size() - 2);
            const int64_t spanTime = static_cast<int64_t>(newest.tick - previous.tick) * period;
            const int64_t elapsedTime = std::min(renderTime - newestTime, period);
            renderedStates = getExtrapolatedStates(previous, newest, elapsedTime, spanTime);
        } else {
            // find the two snapshots around the render time
            size_t upperIndex = 1;
            while (upperIndex + 1 < this->timedSnapshots.size()
                   && static_cast<int64_t>(this->timedSnapshots.at(upperIndex).tick) * period
                          <= renderTime) {
                ++upperIndex;
            }
            const TimedSnapshot &lower = this->timedSnapshots.at(upperIndex - 1);
            const TimedSnapshot &upper = this->timedSnapshots.at(upperIndex);
            const int64_t lowerTime = static_cast<int64_t>(lower.tick) * period;
            const int64_t upperTime = static_cast<int64_t>(upper.tick) * period;
            renderedStates = getMixedStates(lower,
                                            upper,
                                            renderTime - lowerTime,
                                            upperTime - lowerTime);
        }
    }

    // the own player is drawn where the client puts it
    if (this->predictedEntity.entityId != 0 && this->joined) {
        const ArenaMessages::EntityState ownState = World::World::getEntityState(
            this->predictedEntity);
        const std::vector<ArenaMessages::EntityState>::iterator ownIterator
            = std::find_if(renderedStates.begin(),
                           renderedStates.end(),
                           [this](const ArenaMessages::EntityState &candidateState) {
                               return candidateState.entityId == this->predictedEntity.entityId;
                           });
        if (ownIterator != renderedStates.end()) {
            *ownIterator = ownState;
        } else {
            renderedStates.push_back(ownState);
        }
    }

    // the public pickups come from the room channel
    std::for_each(this->publicStates.cbegin(),
                  this->publicStates.cend(),
                  [&renderedStates](const ArenaMessages::EntityState &publicState) {
                      // only pickups, everything else comes with the view of the player
                      ArenaMessages::EntityState foundState;
                      if (publicState.entityKindType == ArenaDefinitions::EntityKindType::PICKUP
                          && !getStateWithId(renderedStates, publicState.entityId, foundState)) {
                          renderedStates.push_back(publicState);
                      }
                  });

    // expose the states in rising id order
    std::sort(renderedStates.begin(),
              renderedStates.end(),
              [](const ArenaMessages::EntityState &first, const ArenaMessages::EntityState &second) {
                  return first.entityId < second.entityId;
              });
    return renderedStates;
}

std::vector<std::string> PlayerClient::getFrameLines() const
{
    // draw the states of the clock now
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    const std::vector<ArenaMessages::EntityState> renderedStates = this->getRenderedStates(
        currentTime);

    // expose the lines
    return this->arenaView.getFrameLines(this->world,
                                         renderedStates,
                                         this->playerStatistics.entityId,
                                         this->getOverlay(currentTime));
}

void PlayerClient::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // count the bytes of the frames
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    std::for_each(frames.cbegin(), frames.cend(), [this](const zmq::message_t &frame) {
        this->playerStatistics.receivedByteCount += frame.size();
        this->secondByteCount += frame.size();
    });

    // the lobby answers its requests
    if (this->lobbyClient != nullptr && socketIndex == this->lobbyIndex) {
        [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
            = this->lobbyClient->onReceivedMessage(frames);
        return;
    }

    // the session carries one envelope in a frame
    if (socketIndex == this->sessionIndex && frames.size() == 1) {
        const uint8_t *data = frames.at(0).data<uint8_t>();
        const std::vector<uint8_t> bytes(data, data + frames.at(0).size());
        this->handleSessionMessage(bytes, currentTime);
        return;
    }

    // the room topic carries the topic and an envelope
    if (socketIndex == this->snapshotIndex && frames.size() == 2) {
        const uint8_t *data = frames.at(1).data<uint8_t>();
        const std::vector<uint8_t> bytes(data, data + frames.at(1).size());
        this->handleRoomMessage(bytes, currentTime);
        return;
    }

    // warn about a message that has no place
    Utils::logWarning("Client " + this->name + " dropped a message of "
                      + std::to_string(frames.size()) + " frames");
}

void PlayerClient::maintain(const std::chrono::milliseconds currentTime)
{
    // the requests of the lobby have their deadlines
    if (this->lobbyClient != nullptr) {
        this->lobbyClient->maintain(currentTime);
    }

    // the received bytes of each second
    if (currentTime - this->secondStartTime >= ArenaSettings::BYTE_RATE_PERIOD_MSEC) {
        this->playerStatistics.bytesPerSecond = this->secondByteCount;
        this->secondByteCount = 0;
        this->secondStartTime = currentTime;
    }

    // an attempt that stays unanswered ends, a pause between two attempts ends too
    const bool attempting = this->playerStatistics.clientStateType
                                == ArenaDefinitions::ClientStateType::JOINING
                            || this->playerStatistics.clientStateType
                                   == ArenaDefinitions::ClientStateType::REJOINING;
    if (attempting && this->lobbyRequestId == 0 && currentTime >= this->nextAttemptTime) {
        if (this->awaitingAnswer) {
            this->failAttempt(currentTime);
        } else {
            this->startAttempt(currentTime);
        }
    }

    // only a client that plays has keys and a room that can fall silent
    if (this->playerStatistics.clientStateType == ArenaDefinitions::ClientStateType::PLAYING) {
        // keys of an interactive client
        if (this->playerConfiguration.interactive) {
            this->readKeys(currentTime);
        }

        // room that stays silent is lost
        if (currentTime - this->lastReceivedTime >= ArenaSettings::SESSION_TIMEOUT_MSEC) {
            this->rejoin(currentTime);
        }
    }

    // inputs of the tick and the heartbeat of an idle session
    if (this->playerStatistics.clientStateType == ArenaDefinitions::ClientStateType::PLAYING) {
        // one input for each tick that the client estimates, never beyond the lead window of the newest snapshot
        if (this->playerConfiguration.automaticInput) {
            const uint64_t targetTick = std::min(this->getEstimatedTick(currentTime) + 1,
                                                 this->playerStatistics.serverTick
                                                     + ArenaSettings::MAXIMUM_INPUT_LEAD_TICKS);
            if (targetTick > this->lastInputTick
                && this->sendInput(targetTick, this->inputFlags, true)) {
                this->lastInputTick = targetTick;
            }
        }

        // a session without input keeps itself alive
        if (currentTime - this->lastSentTime >= ArenaSettings::SESSION_HEARTBEAT_PERIOD_MSEC) {
            ++this->heartbeatCounter;
            const ControlMessages::HeartbeatMessage heartbeatMessage(this->name,
                                                                     this->heartbeatCounter);
            if (this->sendEnvelope(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                                   heartbeatMessage.getBytes())) {
                this->lastSentTime = currentTime;
            }
        }
    }

    // a player who pressed the key to leave goes
    if (this->quitRequested) {
        this->quitRequested = false;
        this->leave();
    }

    // draw the frame of a terminal or a trace
    const bool drawing = this->joined
                         && (this->playerConfiguration.interactive || this->traceStream.is_open())
                         && (this->playerStatistics.clientStateType
                                 == ArenaDefinitions::ClientStateType::PLAYING
                             || this->playerStatistics.clientStateType
                                    == ArenaDefinitions::ClientStateType::REJOINING);
    if (drawing && currentTime >= this->nextRenderTime) {
        this->render(currentTime);
    }
}

void PlayerClient::onReceivedResponse(const uint64_t requestId,
                                      const uint16_t messageType,
                                      const std::vector<uint8_t> &body)
{
    // answer must be for the pending match request
    if (this->lobbyRequestId == 0 || requestId != this->lobbyRequestId) {
        Utils::logDebug("Client " + this->name + " dropped an answer of the lobby to no request");
        return;
    }
    this->lobbyRequestId = 0;
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    const bool retrying = this->playerStatistics.clientStateType
                          != ArenaDefinitions::ClientStateType::MATCHING;

    // an error response ends the first request, the request of a join attempt is tried again
    if (messageType
        != ArenaDefinitions::fromArenaMessageType(
            ArenaDefinitions::ArenaMessageType::MATCH_RESPONSE)) {
        if (retrying) {
            this->failAttempt(currentTime);
            return;
        }
        this->finish(ArenaDefinitions::ClientStateType::REFUSED,
                     "refused: the lobby answered with an error");
        return;
    }

    // answer must be readable
    const ArenaMessages::MatchResponse matchResponse(body.data(), body.size());
    if (!matchResponse.getValid()) {
        if (retrying) {
            this->failAttempt(currentTime);
            return;
        }
        this->finish(ArenaDefinitions::ClientStateType::REFUSED,
                     "refused: the lobby answer is malformed");
        return;
    }

    // the lobby may have no room for the player
    this->matchResult = matchResponse.getMatchResult();
    this->playerStatistics.arenaStatusType = this->matchResult.arenaStatusType;
    if (this->matchResult.arenaStatusType != ArenaDefinitions::ArenaStatusType::ACCEPTED) {
        if (retrying) {
            this->failAttempt(currentTime);
            return;
        }
        this->finish(ArenaDefinitions::ClientStateType::REFUSED,
                     "refused by the lobby: "
                         + std::string(ArenaDefinitions::getArenaStatusTypeText(
                             this->matchResult.arenaStatusType)));
        return;
    }

    // join the room of the answer with its ticket, the key of the room is pinned from the answer
    this->commandEndpoint = this->matchResult.commandEndpoint;
    this->snapshotEndpoint = this->matchResult.snapshotEndpoint;
    this->serverKey = this->matchResult.serverKey;
    this->ticket = this->matchResult.ticket;
    this->playerStatistics.roomId = this->matchResult.roomId;
    if (!retrying) {
        this->playerStatistics.clientStateType = ArenaDefinitions::ClientStateType::JOINING;
        this->attempt = 0;
        this->startAttempt(currentTime);
        return;
    }

    // the join belongs to the attempt of the match request
    this->attemptEndpoints.push_back(this->commandEndpoint);
    this->awaitingAnswer = true;
    this->nextAttemptTime = currentTime + Settings::REQUEST_TIMEOUT_MSEC;
    if (!this->joinRoom(currentTime)) {
        this->failAttempt(currentTime);
    }
}

void PlayerClient::onReceivedRetryReport(const RetryReport::RetryReport &retryReport)
{
    // a request that this client cancelled is no give-up
    if (retryReport.lastRequestStatusType == Definitions::RequestStatusType::CANCELLED
        || !this->getActive()) {
        return;
    }

    // keep the report and give up, the lobby request has its own bounded retries
    this->lobbyRequestId = 0;
    this->retryReport = retryReport;
    this->retryReportSet = true;
    this->finish(ArenaDefinitions::ClientStateType::GAVE_UP,
                 "gave up: " + RetryReport::getRetryReportText(retryReport));
}

bool PlayerClient::joinRoom(const std::chrono::milliseconds currentTime)
{
    // a new socket leaves the messages of the old connection behind
    this->sessionSocket.close();

    // the join carries the session id, a small queue keeps stale inputs from piling up
    static constexpr int sessionSendHighWaterMark = 8;
    SocketOptions::SocketOptions socketOptions;
    socketOptions.sendHighWaterMark = sessionSendHighWaterMark;
    if (!this->setSecurityOptions(socketOptions)) {
        return false;
    }
    if (this->sessionSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || this->sessionSocket.connect(this->commandEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        Utils::logWarning("Client " + this->name + " can not connect to " + this->commandEndpoint);
        return false;
    }

    // ask for the seat
    return this->sendJoin(currentTime);
}

void PlayerClient::handleSessionMessage(const std::vector<uint8_t> &bytes,
                                        const std::chrono::milliseconds currentTime)
{
    // envelope must be valid
    const Envelope::Envelope envelope(bytes.data(), bytes.size());
    if (!envelope.getValid()) {
        Utils::logWarning("Client " + this->name + " dropped a malformed message of the room");
        return;
    }
    this->lastReceivedTime = currentTime;

    // the room tells the join, the player view and a kick
    const uint16_t messageType = envelope.getMessageType();
    const std::vector<uint8_t> &body = envelope.getBody();
    const bool joining = this->playerStatistics.clientStateType
                             == ArenaDefinitions::ClientStateType::JOINING
                         || this->playerStatistics.clientStateType
                                == ArenaDefinitions::ClientStateType::REJOINING;
    switch (ArenaDefinitions::toArenaMessageType(messageType)) {
    case ArenaDefinitions::ArenaMessageType::JOIN_RESPONSE: {
        // answer counts while the client waits for one
        const ArenaMessages::JoinResponse joinResponse(body.data(), body.size());
        if (joining && joinResponse.getValid()) {
            this->handleJoinResponse(joinResponse.getJoinResult(), currentTime);
        }
        break;
    }
    case ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME:
    case ArenaDefinitions::ArenaMessageType::PLAYER_DELTA: {
        // only a client that plays has a view
        if (this->playerStatistics.clientStateType == ArenaDefinitions::ClientStateType::PLAYING) {
            this->handleSnapshot(ArenaDefinitions::ChannelType::PLAYER, envelope, currentTime);
        }
        break;
    }
    case ArenaDefinitions::ArenaMessageType::KICK: {
        // the room ends the session, the reason is the one of the room
        const ArenaMessages::KickMessage kickMessage(body.data(), body.size());
        if (kickMessage.getValid() && this->getActive()) {
            this->playerStatistics.kickReasonType = kickMessage.getKickReasonType();

            // a room that closes sends its players to the lobby, which places them in a new room
            const bool playing = this->playerStatistics.clientStateType
                                 == ArenaDefinitions::ClientStateType::PLAYING;
            if (kickMessage.getKickReasonType() == ArenaDefinitions::KickReasonType::ROOM_CLOSED
                && this->lobbyClient != nullptr && playing) {
                this->lobbyFirst = true;
                this->rejoin(currentTime);
                break;
            }

            // a session that the room does not know on this connection joins again with its session id
            if (kickMessage.getKickReasonType() == ArenaDefinitions::KickReasonType::EXPIRED
                && playing) {
                this->rejoin(currentTime);
                break;
            }
            this->finish(ArenaDefinitions::ClientStateType::KICKED,
                         "kicked: "
                             + std::string(ArenaDefinitions::getKickReasonTypeText(
                                 kickMessage.getKickReasonType()))
                             + " " + kickMessage.getText());
        }
        break;
    }
    case ArenaDefinitions::ArenaMessageType::UNKNOWN:
    default: {
        // a heartbeat or an error response only keeps the session alive
        Utils::logDebug("Client " + this->name + " ignored a message of type "
                        + std::to_string(messageType));
        break;
    }
    }
}

void PlayerClient::handleRoomMessage(const std::vector<uint8_t> &bytes,
                                     const std::chrono::milliseconds currentTime)
{
    // envelope must be valid
    const Envelope::Envelope envelope(bytes.data(), bytes.size());
    if (!envelope.getValid()) {
        Utils::logWarning("Client " + this->name + " dropped a malformed message of the room topic");
        return;
    }

    // only a client that plays follows the room topic, the silence of the session is judged on the session alone
    if (this->playerStatistics.clientStateType != ArenaDefinitions::ClientStateType::PLAYING) {
        return;
    }

    // the topic carries the public state and the roster
    const std::vector<uint8_t> &body = envelope.getBody();
    switch (ArenaDefinitions::toArenaMessageType(envelope.getMessageType())) {
    case ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME:
    case ArenaDefinitions::ArenaMessageType::ROOM_DELTA: {
        this->handleSnapshot(ArenaDefinitions::ChannelType::ROOM, envelope, currentTime);
        break;
    }
    case ArenaDefinitions::ArenaMessageType::ROSTER: {
        // names mark the players on the map
        const ArenaMessages::RosterMessage rosterMessage(body.data(), body.size());
        if (rosterMessage.getValid()) {
            std::string text;
            std::for_each(rosterMessage.getRosterEntries().cbegin(),
                          rosterMessage.getRosterEntries().cend(),
                          [this, &text](const ArenaMessages::RosterEntry &rosterEntry) {
                              this->arenaView.setPlayerName(rosterEntry.entityId, rosterEntry.name);
                              text += (text.empty() ? "" : ", ") + rosterEntry.name + " "
                                      + std::to_string(rosterEntry.score);
                          });
            this->rosterText = text;
        }
        break;
    }
    case ArenaDefinitions::ArenaMessageType::UNKNOWN:
    default: {
        Utils::logDebug("Client " + this->name + " ignored a message of the room topic");
        break;
    }
    }
}

void PlayerClient::reconcile(const World::Entity &acknowledgedEntity,
                             const uint64_t acknowledgedSequence)
{
    // drop the inputs that the room applied, the time of the last one gives the round trip
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    while (!this->pendingInputs.empty()
           && this->pendingInputs.front().sequence <= acknowledgedSequence) {
        this->playerStatistics.roundTripTime = currentTime - this->pendingSentTimes.front();
        this->pendingInputs.pop_front();
        this->pendingSentTimes.pop_front();
    }
    this->playerStatistics.acknowledgedSequence
        = std::max(this->playerStatistics.acknowledgedSequence, acknowledgedSequence);

    // a view without the own player has nothing to reconcile
    if (acknowledgedEntity.entityId == 0) {
        return;
    }

    // without prediction the player is where the room put it
    if (!this->playerConfiguration.prediction) {
        this->predictedEntity = acknowledgedEntity;
        return;
    }

    // replay the pending inputs on the acknowledged player
    World::Entity replayedEntity = acknowledgedEntity;
    std::for_each(this->pendingInputs.cbegin(),
                  this->pendingInputs.cend(),
                  [this, &replayedEntity](const InputQueue::QueuedInput &queuedInput) {
                      replayedEntity = this->world.getMovedPlayer(replayedEntity,
                                                                  queuedInput.inputFlags);
                  });

    // the first state is taken as it is
    if (this->predictedEntity.entityId == 0) {
        this->predictedEntity = replayedEntity;
        return;
    }

    // a small error stays unseen, a large one is a correction that moves the player
    const int32_t distance = getDistance(this->predictedEntity, replayedEntity);
    if (distance > ArenaSettings::RECONCILIATION_TOLERANCE) {
        ++this->playerStatistics.correctionCount;
        this->playerStatistics.correctionDistance = distance;
        this->predictedEntity = replayedEntity;
        return;
    }
    this->predictedEntity.directionType = replayedEntity.directionType;
    this->predictedEntity.health = replayedEntity.health;
    this->predictedEntity.entityFlags = replayedEntity.entityFlags;
}

void PlayerClient::rejoin(const std::chrono::milliseconds currentTime)
{
    // the room stayed silent, the session id stays and resumes the seat
    this->playerStatistics.clientStateType = ArenaDefinitions::ClientStateType::REJOINING;
    this->attempt = 0;
    this->attemptEndpoints.clear();
    this->firstAttemptTime = currentTime;
    this->startAttempt(currentTime);
}

void PlayerClient::readKeys(const std::chrono::milliseconds currentTime)
{
    // every waiting key counts as pressed now
    TerminalSequence::KeyType keyType = TerminalSequence::KeyType::UNKNOWN;
    char character = 0;
    while (this->terminal.readKey(keyType, character)) {
        // q leaves
        if (keyType == TerminalSequence::KeyType::CHARACTER
            && std::tolower(static_cast<int>(static_cast<uint8_t>(character))) == 'q') {
            this->quitRequested = true;
            continue;
        }

        // a held key lasts until the hold time after its last press
        const uint8_t keyFlag = getInputFlagWithKey(keyType, character);
        if (keyFlag != 0) {
            this->keyExpiryTimes[keyFlag] = currentTime + ArenaSettings::KEY_HOLD_MSEC;
        }
    }

    // the flags of the keys that are still held
    uint8_t heldFlags = 0;
    std::map<uint8_t, std::chrono::milliseconds>::iterator keyIterator = this->keyExpiryTimes.begin();
    while (keyIterator != this->keyExpiryTimes.end()) {
        if (keyIterator->second > currentTime) {
            heldFlags = static_cast<uint8_t>(heldFlags | keyIterator->first);
            ++keyIterator;
        } else {
            keyIterator = this->keyExpiryTimes.erase(keyIterator);
        }
    }
    this->inputFlags = heldFlags;
}

void PlayerClient::render(const std::chrono::milliseconds currentTime)
{
    // the next frame is due after the render period
    this->nextRenderTime = currentTime + ArenaSettings::RENDER_PERIOD_MSEC;
    const std::vector<ArenaMessages::EntityState> renderedStates = this->getRenderedStates(
        currentTime);
    const uint64_t estimatedTick = this->getEstimatedTick(currentTime);

    // trace the predicted own player and every drawn entity
    if (this->traceStream.is_open()) {
        World::Entity ownEntity;
        if (this->getOwnEntity(ownEntity)) {
            this->writeTrace(currentTime,
                             "predicted",
                             ownEntity.entityId,
                             estimatedTick,
                             World::World::getEntityState(ownEntity));
        }
        std::for_each(renderedStates.cbegin(),
                      renderedStates.cend(),
                      [this, currentTime, estimatedTick](
                          const ArenaMessages::EntityState &entityState) {
                          this->writeTrace(currentTime,
                                           "rendered",
                                           entityState.entityId,
                                           estimatedTick,
                                           entityState);
                      });
    }

    // draw on the terminal of an interactive client, a changed size is read again
    if (this->playerConfiguration.interactive && this->terminal.getOpened()) {
        size_t rowCount = 0;
        size_t columnCount = 0;
        [[maybe_unused]] const bool sizeKnown = this->terminal.getSize(rowCount, columnCount);
        this->arenaView.setSize(rowCount, columnCount);
        [[maybe_unused]] const bool written = this->terminal.write(
            this->arenaView.getFrameText(this->world,
                                         renderedStates,
                                         this->playerStatistics.entityId,
                                         this->getOverlay(currentTime)));
    }
}

void PlayerClient::handleJoinResponse(const ArenaMessages::JoinResult &joinResult,
                                      const std::chrono::milliseconds currentTime)
{
    // the answer tells whether the room gave a seat
    this->playerStatistics.arenaStatusType = joinResult.arenaStatusType;
    const bool seated = (joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED
                         || joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::RESUMED)
                        && joinResult.entityId != 0;
    if (!seated) {
        // a room that was busy is asked again after the delay of the retry policy
        if (joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::RATE_LIMITED) {
            this->failAttempt(currentTime);
            return;
        }

        // a client with a lobby asks it for a new ticket and room for these statuses
        const bool replaceable
            = this->lobbyClient != nullptr
              && (joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ROOM_FULL
                  || joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::NODE_FULL
                  || joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::TICKET_REQUIRED
                  || joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::TICKET_INVALID
                  || joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::TICKET_EXPIRED
                  || joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::TICKET_REUSED);
        if (replaceable) {
            this->lobbyFirst = true;
            this->failAttempt(currentTime);
            return;
        }
        this->finish(ArenaDefinitions::ClientStateType::REFUSED,
                     "refused: "
                         + std::string(
                             ArenaDefinitions::getArenaStatusTypeText(joinResult.arenaStatusType)));
        return;
    }

    // a seat in another room or on another node starts the room state again
    const bool sameSeat = this->joined && joinResult.resumed
                          && joinResult.roomId == this->playerStatistics.roomId
                          && joinResult.entityId == this->playerStatistics.entityId;
    if (!sameSeat) {
        this->pendingInputs.clear();
        this->pendingSentTimes.clear();
        this->timedSnapshots.clear();
        this->publicStates.clear();
        this->roomKeyframeHeld = false;
        this->playerKeyframeHeld = false;
        this->predictedEntity = World::Entity();
    }
    const bool rejoined = this->playerStatistics.clientStateType
                          == ArenaDefinitions::ClientStateType::REJOINING;

    // the walls and the prediction rule come from the seed of the room
    this->joinResult = joinResult;
    if (this->joinResult.tickPeriod <= std::chrono::milliseconds::zero()) {
        this->joinResult.tickPeriod = ArenaSettings::TICK_PERIOD_MSEC;
    }
    this->world = World::World(joinResult.seed);
    this->joined = true;
    this->joinTime = currentTime;
    this->lastInputTick = 0;
    this->lastReceivedTime = currentTime;
    this->lastSentTime = currentTime;
    this->attempt = 0;
    this->awaitingAnswer = false;
    this->playerStatistics.roomId = joinResult.roomId;
    this->playerStatistics.entityId = joinResult.entityId;
    this->playerStatistics.serverTick = joinResult.tick;
    this->playerStatistics.clientStateType = ArenaDefinitions::ClientStateType::PLAYING;
    if (rejoined) {
        ++this->playerStatistics.rejoinCount;
    }
    this->messageText.clear();

    // follow the room topic of the room node, a new room needs a new subscription
    std::string endpoint = joinResult.snapshotEndpoint;
    if (endpoint.empty()) {
        endpoint = this->snapshotEndpoint;
    }
    this->snapshotEndpoint = endpoint;
    const bool subscribed = !this->connectedSnapshotEndpoint.empty()
                            && this->connectedSnapshotEndpoint == endpoint
                            && this->subscribedRoomId == joinResult.roomId;
    if (!subscribed && !endpoint.empty()) {
        // the subscription is made before the connect, so the first keyframe of the topic is not missed
        this->snapshotSocket.close();
        this->connectedSnapshotEndpoint.clear();
        if (this->snapshotSocket.open() != Definitions::SocketStatusType::OPENED
            || this->snapshotSocket.subscribe(ArenaMessages::getRoomTopic(joinResult.roomId))
                   != Definitions::SocketStatusType::OPENED
            || this->snapshotSocket.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
            Utils::logWarning("Client " + this->name + " can not follow the room topic of "
                              + endpoint);
        } else {
            this->connectedSnapshotEndpoint = endpoint;
            this->subscribedRoomId = joinResult.roomId;
        }
    }
}

void PlayerClient::handleSnapshot(const ArenaDefinitions::ChannelType channelType,
                                  const Envelope::Envelope &envelope,
                                  const std::chrono::milliseconds currentTime)
{
    // the channel decides which keyframe the snapshot builds on
    const bool playerChannel = channelType == ArenaDefinitions::ChannelType::PLAYER;
    std::vector<ArenaMessages::EntityState> &keyframeStates = playerChannel
                                                                  ? this->playerKeyframeStates
                                                                  : this->roomKeyframeStates;
    uint64_t &keyframeTick = playerChannel ? this->playerKeyframeTick : this->roomKeyframeTick;
    bool &keyframeHeld = playerChannel ? this->playerKeyframeHeld : this->roomKeyframeHeld;
    const std::vector<uint8_t> &body = envelope.getBody();
    const ArenaDefinitions::ArenaMessageType arenaMessageType = ArenaDefinitions::toArenaMessageType(
        envelope.getMessageType());

    // a keyframe replaces the base of the next deltas
    uint64_t tick = 0;
    uint64_t acknowledgedSequence = 0;
    std::vector<ArenaMessages::EntityState> entityStates;
    if (arenaMessageType == ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME
        || arenaMessageType == ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME) {
        const ArenaMessages::KeyframeMessage keyframeMessage(body.data(), body.size());
        if (!keyframeMessage.getValid()) {
            Utils::logWarning("Client " + this->name + " dropped a malformed keyframe");
            return;
        }
        tick = keyframeMessage.getTick();
        acknowledgedSequence = keyframeMessage.getAcknowledgedSequence();
        entityStates = keyframeMessage.getEntityStates();
        keyframeStates = entityStates;
        keyframeTick = tick;
        keyframeHeld = true;
        ++this->playerStatistics.keyframeCount;
    } else {
        // a delta is against the latest keyframe, a missing keyframe is asked for
        const ArenaMessages::DeltaMessage deltaMessage(body.data(), body.size());
        if (!deltaMessage.getValid()) {
            Utils::logWarning("Client " + this->name + " dropped a malformed delta");
            return;
        }
        if (!keyframeHeld || deltaMessage.getBaseTick() != keyframeTick) {
            this->sendNack(channelType, currentTime);
            return;
        }
        tick = deltaMessage.getTick();
        acknowledgedSequence = deltaMessage.getAcknowledgedSequence();
        entityStates = keyframeStates;
        applyChanges(entityStates, deltaMessage.getEntityChanges());
        ++this->playerStatistics.deltaCount;
    }

    // the room channel holds the public state
    if (!playerChannel) {
        this->publicStates = entityStates;
        return;
    }

    // the clock estimate follows the earliest arrivals of the ticks
    const int64_t period = this->joinResult.tickPeriod.count();
    const int64_t tickOffset = (static_cast<int64_t>(tick)
                                - static_cast<int64_t>(this->joinResult.tick))
                               * period;
    const int64_t sampleTime = currentTime.count() - tickOffset;
    static constexpr int64_t driftDivisor = 32;
    if (sampleTime < this->joinTime.count()) {
        this->joinTime = std::chrono::milliseconds(sampleTime);
    } else {
        this->joinTime += std::chrono::milliseconds((sampleTime - this->joinTime.count())
                                                    / driftDivisor);
    }
    const bool newest = tick >= this->playerStatistics.serverTick;
    this->playerStatistics.serverTick = std::max(this->playerStatistics.serverTick, tick);

    // keep the snapshot for the interpolation, an old or repeated tick is not kept
    if (this->timedSnapshots.empty() || tick > this->timedSnapshots.back().tick) {
        TimedSnapshot timedSnapshot;
        timedSnapshot.tick = tick;
        timedSnapshot.receivedTime = currentTime;
        timedSnapshot.entityStates = entityStates;
        this->timedSnapshots.push_back(timedSnapshot);
        while (this->timedSnapshots.size() > ArenaSettings::SNAPSHOT_BUFFER_SIZE) {
            this->timedSnapshots.pop_front();
        }

        // trace the true position of the tick and the position at its arrival
        if (this->traceStream.is_open()) {
            const std::chrono::milliseconds trueTime = this->joinTime
                                                       + std::chrono::milliseconds(tickOffset);
            std::for_each(entityStates.cbegin(),
                          entityStates.cend(),
                          [this, currentTime, trueTime, tick](
                              const ArenaMessages::EntityState &entityState) {
                              this->writeTrace(trueTime,
                                               "true",
                                               entityState.entityId,
                                               tick,
                                               entityState);
                              this->writeTrace(currentTime,
                                               "received",
                                               entityState.entityId,
                                               tick,
                                               entityState);
                          });
        }
    }

    // reconcile the own player with the acknowledged state, a late snapshot would pull it back
    if (!newest) {
        return;
    }
    ArenaMessages::EntityState ownState;
    if (getStateWithId(entityStates, this->playerStatistics.entityId, ownState)) {
        this->reconcile(getEntityWithState(ownState), acknowledgedSequence);
    } else {
        this->reconcile(World::Entity(), acknowledgedSequence);
    }
}

void PlayerClient::startAttempt(const std::chrono::milliseconds currentTime)
{
    // keep track of the attempt
    ++this->attempt;
    if (this->attempt == 1) {
        this->firstAttemptTime = currentTime;
        this->attemptEndpoints.clear();
    }
    this->lastSentTime = currentTime;
    this->awaitingAnswer = true;
    this->nextAttemptTime = currentTime + Settings::REQUEST_TIMEOUT_MSEC;

    // a client with a lobby asks it from its second attempt on, or at once when its room is gone
    const bool throughLobby = this->lobbyClient != nullptr
                              && (this->lobbyFirst || this->attempt > 1);
    if (throughLobby) {
        this->lobbyFirst = false;
        this->attemptEndpoints.push_back(this->playerConfiguration.lobbyEndpoint);
        const ArenaMessages::MatchRequest matchRequest(ArenaDefinitions::ARENA_PROTOCOL_VERSION,
                                                       this->name,
                                                       this->playerStatistics.roomId);
        const Definitions::RequestStatusType requestStatusType
            = this->lobbyClient->sendRequest(ArenaDefinitions::fromArenaMessageType(
                                                 ArenaDefinitions::ArenaMessageType::MATCH_REQUEST),
                                             matchRequest.getBytes(),
                                             this->lobbyRequestId);
        if (requestStatusType == Definitions::RequestStatusType::REJECTED) {
            this->lobbyRequestId = 0;
            this->failAttempt(currentTime);
        }
        return;
    }

    // join the room that the client knows
    this->attemptEndpoints.push_back(this->commandEndpoint);
    if (!this->joinRoom(currentTime)) {
        this->failAttempt(currentTime);
    }
}

void PlayerClient::failAttempt(const std::chrono::milliseconds currentTime)
{
    // the attempt is over, the policy decides whether another one follows
    this->awaitingAnswer = false;
    const uint32_t failedIndex = this->attempt == 0 ? 0 : this->attempt - 1;
    if (!this->retryPolicy.getExhausted(failedIndex)) {
        this->nextAttemptTime = currentTime + this->retryPolicy.getDelay(failedIndex);
        return;
    }

    // every attempt failed, the report tells how
    this->retryReport = RetryReport::RetryReport();
    this->retryReport.requestId = this->joinRequestId;
    this->retryReport.attemptCount = this->attempt;
    this->retryReport.waitedTime = currentTime - this->firstAttemptTime;
    this->retryReport.firstAttemptTime = this->firstAttemptTime;
    this->retryReport.lastAttemptTime = this->lastSentTime;
    this->retryReport.lastRequestStatusType = Definitions::RequestStatusType::EXHAUSTED;
    this->retryReport.endpoints = this->attemptEndpoints;
    this->retryReportSet = true;
    Utils::logWarning("Client " + this->name
                      + " gave up: " + RetryReport::getRetryReportText(this->retryReport));
    this->finish(ArenaDefinitions::ClientStateType::GAVE_UP,
                 "gave up: " + RetryReport::getRetryReportText(this->retryReport));
}

void PlayerClient::finish(const ArenaDefinitions::ClientStateType clientStateType,
                          const std::string_view text)
{
    // keep the state and the text for the overlay and the exit message
    this->playerStatistics.clientStateType = clientStateType;
    this->messageText = std::string(text);
    this->awaitingAnswer = false;
    Utils::logDebug("Client " + this->name + " ended: " + this->messageText);

    // draw the last frame with the text
    if (this->playerConfiguration.interactive && this->terminal.getOpened() && this->joined) {
        this->render(this->clock.getTime());
    }
}

bool PlayerClient::sendJoin(const std::chrono::milliseconds currentTime)
{
    // the join carries the ticket of the lobby, empty for an open room, and the session id
    ++this->joinRequestId;
    const ArenaMessages::JoinRequest joinRequest(ArenaDefinitions::ARENA_PROTOCOL_VERSION,
                                                 this->playerStatistics.roomId,
                                                 this->name,
                                                 this->ticket,
                                                 this->sessionId);
    const Envelope::Envelope envelope(ArenaDefinitions::fromArenaMessageType(
                                          ArenaDefinitions::ArenaMessageType::JOIN_REQUEST),
                                      this->joinRequestId,
                                      this->clock.getWallTime(),
                                      joinRequest.getBytes());
    if (!envelope.getValid()) {
        return false;
    }

    // the send does not wait
    std::vector<zmq::message_t> frames;
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    if (this->sessionSocket.send(frames, true) != Definitions::SocketStatusType::SENT) {
        return false;
    }

    // keep track of the send
    this->lastSentTime = currentTime;
    return true;
}

bool PlayerClient::sendInput(const uint64_t tick, const uint8_t tickInputFlags, const bool predicted)
{
    // the room knows the input by its sequence
    const ArenaMessages::InputMessage inputMessage(this->nextSequence, tick, tickInputFlags);
    if (!this->sendEnvelope(ArenaDefinitions::fromArenaMessageType(
                                ArenaDefinitions::ArenaMessageType::INPUT),
                            inputMessage.getBytes())) {
        return false;
    }

    // keep the input until the room acknowledges it
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    InputQueue::QueuedInput queuedInput;
    queuedInput.sequence = this->nextSequence;
    queuedInput.tick = tick;
    queuedInput.inputFlags = tickInputFlags;
    this->pendingInputs.push_back(queuedInput);
    this->pendingSentTimes.push_back(currentTime);
    while (this->pendingInputs.size() > ArenaSettings::PREDICTION_BUFFER_SIZE) {
        this->pendingInputs.pop_front();
        this->pendingSentTimes.pop_front();
    }
    ++this->nextSequence;
    ++this->playerStatistics.sentInputCount;
    this->lastSentTime = currentTime;

    // the own player moves at once
    if (predicted && this->playerConfiguration.prediction && this->predictedEntity.entityId != 0) {
        this->predictedEntity = this->world.getMovedPlayer(this->predictedEntity, tickInputFlags);
    }
    return true;
}

void PlayerClient::sendNack(const ArenaDefinitions::ChannelType channelType,
                            const std::chrono::milliseconds currentTime)
{
    // one NACK for each channel in a keyframe interval
    const std::chrono::milliseconds keyframeInterval = ArenaSettings::TICK_PERIOD_MSEC
                                                       * ArenaSettings::KEYFRAME_INTERVAL_TICKS;
    const uint8_t channelKey = ArenaDefinitions::fromChannelType(channelType);
    const std::map<uint8_t, std::chrono::milliseconds>::const_iterator nackIterator
        = this->nackTimes.find(channelKey);
    if (nackIterator != this->nackTimes.cend()
        && currentTime - nackIterator->second < keyframeInterval) {
        return;
    }

    // tell the room which tick the player holds
    const bool playerChannel = channelType == ArenaDefinitions::ChannelType::PLAYER;
    const bool keyframeHeld = playerChannel ? this->playerKeyframeHeld : this->roomKeyframeHeld;
    const uint64_t keyframeTick = playerChannel ? this->playerKeyframeTick : this->roomKeyframeTick;
    const ArenaMessages::NackMessage nackMessage(channelType, keyframeHeld ? keyframeTick : 0);
    if (!this->sendEnvelope(ArenaDefinitions::fromArenaMessageType(
                                ArenaDefinitions::ArenaMessageType::NACK),
                            nackMessage.getBytes())) {
        return;
    }

    // keep track of the NACK
    this->nackTimes[channelKey] = currentTime;
    ++this->playerStatistics.nackCount;
}

bool PlayerClient::sendEnvelope(const uint16_t messageType, const std::vector<uint8_t> &body)
{
    // envelope must be valid
    const Envelope::Envelope envelope(messageType, 0, this->clock.getWallTime(), body);
    if (!envelope.getValid()) {
        return false;
    }

    // the send does not wait, a full queue drops the message
    std::vector<zmq::message_t> frames;
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    return this->sessionSocket.send(frames, true) == Definitions::SocketStatusType::SENT;
}

bool PlayerClient::setSecurityOptions(SocketOptions::SocketOptions &socketOptions) const
{
    // without a key of the room the session runs on the NULL mechanism
    if (this->serverKey.empty()) {
        return true;
    }

    // the client needs a pair of its own, made for each join
    CurveKeyPair::CurveKeyPair curveKeyPair;
    if (CurveKeys::generate(curveKeyPair) != CurveKeys::KeyStatusType::VALID) {
        Utils::logWarning("Client " + this->name + " can not create its CURVE keys");
        return false;
    }
    socketOptions.mechanismType = Definitions::MechanismType::CURVE;
    socketOptions.curvePublicKey = curveKeyPair.publicKey;
    socketOptions.curveSecretKey = curveKeyPair.secretKey;
    socketOptions.curveServerKey = this->serverKey;
    return true;
}

void PlayerClient::writeTrace(const std::chrono::milliseconds time,
                              const std::string_view kind,
                              const uint16_t entityId,
                              const uint64_t tick,
                              const ArenaMessages::EntityState &entityState)
{
    // trace must be open
    if (!this->traceStream.is_open()) {
        return;
    }

    // one line with the positions in world units
    this->traceStream << time.count() << "," << kind << "," << entityId << "," << tick << ","
                      << ArenaMessages::getPosition(entityState.positionX) << ","
                      << ArenaMessages::getPosition(entityState.positionY) << "\n";
}

int64_t PlayerClient::getRoomTime(const std::chrono::milliseconds currentTime) const
{
    // the room time of the answer runs on with the clock of the client
    const int64_t answerTime = static_cast<int64_t>(this->joinResult.tick)
                               * this->joinResult.tickPeriod.count();
    return answerTime + (currentTime - this->joinTime).count();
}

ArenaView::Overlay PlayerClient::getOverlay(const std::chrono::milliseconds currentTime) const
{
    // the status line names the state, the room and the tick
    ArenaView::Overlay overlay;
    overlay.statusText = getLowerText(ArenaDefinitions::fromClientStateType(
                             this->playerStatistics.clientStateType))
                         + " room " + std::to_string(this->playerStatistics.roomId) + " tick "
                         + std::to_string(this->getEstimatedTick(currentTime));

    // the network line names what the debug overlay shows
    overlay.networkText = "rtt " + std::to_string(this->playerStatistics.roundTripTime.count())
                          + " ms, nacks " + std::to_string(this->playerStatistics.nackCount) + ", "
                          + std::to_string(this->playerStatistics.bytesPerSecond)
                          + " B/s, corrections "
                          + std::to_string(this->playerStatistics.correctionCount);

    // a client that lost its room or gave up shows its report
    if (this->retryReportSet) {
        overlay.retryText = "report: " + RetryReport::getRetryReportText(this->retryReport);
    } else if (this->playerStatistics.clientStateType
               == ArenaDefinitions::ClientStateType::REJOINING) {
        overlay.retryText = "rejoin attempt " + std::to_string(this->attempt) + " of "
                            + std::to_string(this->retryPolicy.getMaximumRetryCount() + 1);
    }
    overlay.rosterText = this->rosterText;
    overlay.messageText = this->messageText;
    return overlay;
}

} // namespace netcom::PlayerClient
