#include "../include/ClearingService.h"

#include <algorithm>
#include <utility>

#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../message/include/Envelope.h"
#include "../../../security/include/AccessPolicy.h"
#include "../../../security/include/Crypto.h"
#include "../../../security/include/CurveKeyPair.h"
#include "../../../security/include/KeyStore.h"
#include "../include/LedgerAccess.h"
#include "../include/LedgerClient.h"
#include "../include/LedgerMessages.h"
#include "../include/LedgerSettings.h"

namespace netcom::ClearingService {

namespace {

/*
 * Get the key of an idempotency record, the scope and the request key of the client.
 */
[[nodiscard]] std::string getSagaKey(const std::string &scope,
                                     const std::vector<uint8_t> &requestKey)
{
    // a zero byte separates the scope from the key, a scope holds none
    std::string sagaKey = scope;
    sagaKey.push_back('\0');
    sagaKey.append(requestKey.cbegin(), requestKey.cend());
    return sagaKey;
}

/*
 * Get the fingerprint of a transfer request, the hash of its message type and its content without the token.
 */
[[nodiscard]] std::vector<uint8_t> getFingerprint(const uint16_t messageType,
                                                  const std::vector<uint8_t> &contentBytes)
{
    // hash the type in two bytes and the content
    static constexpr uint16_t byteMask = 0xFF;
    static constexpr uint16_t byteShift = 8;
    std::vector<uint8_t> hashInput;
    hashInput.push_back(static_cast<uint8_t>(messageType >> byteShift));
    hashInput.push_back(static_cast<uint8_t>(messageType & byteMask));
    hashInput.insert(hashInput.end(), contentBytes.cbegin(), contentBytes.cend());
    std::vector<uint8_t> fingerprint;
    if (!Crypto::getHash(hashInput.data(), hashInput.size(), fingerprint)) {
        return {};
    }
    return fingerprint;
}

/*
 * Read the answer of a shard to a saga step, false for an answer that is no ledger answer.
 */
[[nodiscard]] bool readStepAnswer(const ResponseCollector::ReceivedResponse &receivedResponse,
                                  LedgerDefinitions::LedgerStatusType &ledgerStatusType,
                                  uint64_t &entryId,
                                  Money::Money &balance)
{
    // an entry response carries the status, the entry and the balance
    const uint8_t *data = receivedResponse.body.data();
    const size_t size = receivedResponse.body.size();
    if (receivedResponse.messageType
        == LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE)) {
        const LedgerMessages::EntryResponse entryResponse(data, size);
        if (!entryResponse.getValid()) {
            return false;
        }
        ledgerStatusType = entryResponse.getLedgerStatusType();
        entryId = entryResponse.getEntryId();
        balance = entryResponse.getBalance();
        return true;
    }

    // a busy shard answers with an error response, which only asks for a later retry
    if (receivedResponse.messageType
        == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE)) {
        const ControlMessages::ErrorResponse errorResponse(data, size);
        if (!errorResponse.getValid()) {
            return false;
        }
        ledgerStatusType = LedgerDefinitions::LedgerStatusType::BUSY;
        entryId = 0;
        balance = Money::Money();
        return true;
    }

    // any other message type is no answer of a shard
    return false;
}

/*
 * Get the index of the shard of an account from the ring, false when the ring has no such shard.
 */
[[nodiscard]] bool getShardIndexWithName(const ShardMap::ShardMap &shardMap,
                                         const size_t shardCount,
                                         const std::string &accountName,
                                         size_t &shardIndex)
{
    // the ring gives the name of the shard
    std::string shardName;
    if (!shardMap.getShard(accountName, shardName)) {
        return false;
    }

    // the name holds the prefix and the index
    size_t index = 0;
    while (index < shardCount) {
        if (LedgerClient::getShardName(index) == shardName) {
            shardIndex = index;
            return true;
        }
        ++index;
    }
    return false;
}

} // namespace

ClearingService::ClearingService(Context::Context &context,
                                 const Clock::Clock &clock,
                                 const ClearingServiceOptions &clearingServiceOptions)
    : GenericWorker::GenericWorker(context, clock, "clearing")
    , clearingServiceOptions(clearingServiceOptions)
    , shardMap(LedgerSettings::SHARD_MAP_SEED, LedgerSettings::SHARD_VIRTUAL_NODE_COUNT)
    , sessionTable()
    , zapHandler()
    , routerServer()
    , shardCollectors()
    , shardClients()
    , sagaJournal()
    , openSagas()
    , endedSagas()
    , sagaIds()
    , waitingRequests()
    , stepSagaIds()
    , sagaTimers()
    , roles()
    , routerSocketIndex(0)
    , lastPruneTime(std::chrono::milliseconds::zero())
    , nextSagaId(0)
    , endpointMutex()
    , boundEndpoint()
    , openSagaCount(0)
    , resumedCount(0)
    , settledCount(0)
    , failedCount(0)
    , stuckCount(0)
{}

ClearingService::~ClearingService()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

Definitions::MessageStatusType ClearingService::onReceivedRequest(
    const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response)
{
    // request must be a transfer, the clearing service serves nothing else
    const uint16_t transferMessageType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST);
    if (peerRequest.envelope.getMessageType() != transferMessageType) {
        return Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE;
    }
    const LedgerMessages::TransferRequest transferRequest(peerRequest.envelope.getBody().data(),
                                                          peerRequest.envelope.getBody().size());
    if (!transferRequest.getValid()) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }
    const uint64_t requestId = peerRequest.envelope.getRequestId();
    const Money::Money zeroMoney(0, transferRequest.getAmount().getCurrencyCode());

    // sent time must be inside the replay window, a replayed old request is refused before anything else
    const std::chrono::milliseconds wallTime = this->getClock().getWallTime();
    const std::chrono::milliseconds age = wallTime - peerRequest.envelope.getSentTime();
    if (age > LedgerSettings::REPLAY_WINDOW_MSEC || -age > LedgerSettings::REPLAY_WINDOW_MSEC) {
        response = this->getAnswerBytes(requestId,
                                        LedgerDefinitions::LedgerStatusType::STALE_REQUEST,
                                        0,
                                        zeroMoney);
        return Definitions::MessageStatusType::DECODED;
    }

    // a secured service takes the scope from ZAP and the owner from the session, never from the message
    std::string scope(LedgerDefinitions::INSECURE_SCOPE);
    std::string ownerName;
    if (this->clearingServiceOptions.secured) {
        // peer must be a client of the allow-list
        scope = peerRequest.userId;
        if (scope.empty()) {
            response = this->getAnswerBytes(requestId,
                                            LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED,
                                            0,
                                            zeroMoney);
            return Definitions::MessageStatusType::DECODED;
        }
        const std::map<std::string, LedgerDefinitions::LedgerRoleType>::const_iterator roleIterator
            = this->roles.find(scope);
        if (roleIterator == this->roles.cend()
            || roleIterator->second != LedgerDefinitions::LedgerRoleType::CLIENT) {
            response = this->getAnswerBytes(requestId,
                                            LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED,
                                            0,
                                            zeroMoney);
            return Definitions::MessageStatusType::DECODED;
        }

        // session token must be valid and bound to the connection
        const std::vector<uint8_t> binding(scope.cbegin(), scope.cend());
        const LedgerDefinitions::LedgerStatusType sessionStatusType
            = this->sessionTable->verify(transferRequest.getToken(), binding, ownerName);
        if (sessionStatusType != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
            response = this->getAnswerBytes(requestId, sessionStatusType, 0, zeroMoney);
            return Definitions::MessageStatusType::DECODED;
        }
    }

    // request must name two different accounts and an amount in range
    const std::string fromAccountName = transferRequest.getFromAccountName();
    const std::string toAccountName = transferRequest.getToAccountName();
    const Money::Money &amount = transferRequest.getAmount();
    LedgerDefinitions::LedgerStatusType refusalStatusType
        = LedgerDefinitions::LedgerStatusType::ACCEPTED;
    if (fromAccountName.empty() || toAccountName.empty()
        || fromAccountName.size() > LedgerSettings::MAXIMUM_ACCOUNT_NAME_LENGTH
        || toAccountName.size() > LedgerSettings::MAXIMUM_ACCOUNT_NAME_LENGTH) {
        refusalStatusType = LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME;
    } else if (fromAccountName == toAccountName) {
        refusalStatusType = LedgerDefinitions::LedgerStatusType::SAME_ACCOUNT;
    } else if (amount.getAmount() <= 0 || amount.getAmount() > LedgerSettings::MAXIMUM_AMOUNT) {
        refusalStatusType = LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT;
    } else if (ownerName.size() > LedgerSettings::MAXIMUM_USER_NAME_LENGTH
               || scope.size() > Settings::MaximumStringSize) {
        refusalStatusType = LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED;
    }
    if (refusalStatusType != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        response = this->getAnswerBytes(requestId, refusalStatusType, 0, zeroMoney);
        return Definitions::MessageStatusType::DECODED;
    }

    // request must have a fingerprint to compare with
    const std::vector<uint8_t> fingerprint = getFingerprint(transferMessageType,
                                                            transferRequest.getContentBytes());
    if (fingerprint.empty()) {
        return Definitions::MessageStatusType::BUSY;
    }

    // an ended saga answers a retry with its logged outcome, another fingerprint is a reused key
    const std::string sagaKey = getSagaKey(scope, transferRequest.getRequestKey());
    const std::map<std::string, ClearingSaga::SagaRecord>::const_iterator endedIterator
        = this->endedSagas.find(sagaKey);
    if (endedIterator != this->endedSagas.cend()) {
        const ClearingSaga::SagaRecord &endedRecord = endedIterator->second;
        if (endedRecord.fingerprint != fingerprint) {
            response = this->getAnswerBytes(requestId,
                                            LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST,
                                            0,
                                            zeroMoney);
            return Definitions::MessageStatusType::DECODED;
        }
        response = this->getAnswerBytes(requestId,
                                        endedRecord.ledgerStatusType,
                                        endedRecord.entryId,
                                        endedRecord.balance);
        return Definitions::MessageStatusType::DECODED;
    }

    // an open saga takes the retry as one more client that waits for the end
    const std::map<std::string, uint64_t>::const_iterator openIterator = this->sagaIds.find(sagaKey);
    if (openIterator != this->sagaIds.cend()) {
        const uint64_t openSagaId = openIterator->second;
        if (this->openSagas.at(openSagaId)->getSagaRecord().fingerprint != fingerprint) {
            response = this->getAnswerBytes(requestId,
                                            LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST,
                                            0,
                                            zeroMoney);
            return Definitions::MessageStatusType::DECODED;
        }

        // a saga keeps the newest waiting requests only, the oldest one is told to retry later
        std::vector<WaitingRequest> &sagaWaitingRequests = this->waitingRequests[openSagaId];
        if (sagaWaitingRequests.size() >= Settings::MaximumPendingRequests) {
            const WaitingRequest &oldestRequest = sagaWaitingRequests.front();
            [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
                = this->routerServer
                      ->sendResponse(oldestRequest.routingId,
                                     this->getAnswerBytes(oldestRequest.requestId,
                                                          LedgerDefinitions::LedgerStatusType::BUSY,
                                                          0,
                                                          zeroMoney));
            sagaWaitingRequests.erase(sagaWaitingRequests.begin());
        }

        // the answer comes with the end of the saga
        WaitingRequest waitingRequest;
        waitingRequest.routingId = peerRequest.routingId;
        waitingRequest.requestId = requestId;
        sagaWaitingRequests.push_back(waitingRequest);
        return Definitions::MessageStatusType::DECODED;
    }

    // too many open sagas make a new transfer wait for a later retry
    if (this->openSagas.size() >= LedgerSettings::MAXIMUM_OPEN_SAGA_COUNT) {
        response = this->getAnswerBytes(requestId,
                                        LedgerDefinitions::LedgerStatusType::BUSY,
                                        0,
                                        zeroMoney);
        return Definitions::MessageStatusType::DECODED;
    }

    // both accounts must belong to a shard of the ring
    size_t fromShardIndex = 0;
    size_t toShardIndex = 0;
    const size_t shardCount = this->shardClients.size();
    if (!getShardIndexWithName(this->shardMap, shardCount, fromAccountName, fromShardIndex)
        || !getShardIndexWithName(this->shardMap, shardCount, toAccountName, toShardIndex)) {
        response = this->getAnswerBytes(requestId,
                                        LedgerDefinitions::LedgerStatusType::WRONG_SHARD,
                                        0,
                                        zeroMoney);
        return Definitions::MessageStatusType::DECODED;
    }

    // a new saga starts with a random hold key
    ClearingSaga::SagaRecord sagaRecord;
    sagaRecord.sagaId = this->nextSagaId;
    ++this->nextSagaId;
    sagaRecord.holdKey = Crypto::getRandomBytes(LedgerDefinitions::HOLD_KEY_SIZE);
    if (sagaRecord.holdKey.size() != LedgerDefinitions::HOLD_KEY_SIZE) {
        response = this->getAnswerBytes(requestId,
                                        LedgerDefinitions::LedgerStatusType::STORAGE_FAILED,
                                        0,
                                        zeroMoney);
        return Definitions::MessageStatusType::DECODED;
    }
    sagaRecord.scope = scope;
    sagaRecord.requestKey = transferRequest.getRequestKey();
    sagaRecord.fingerprint = fingerprint;
    sagaRecord.ownerName = ownerName;
    sagaRecord.fromAccountName = fromAccountName;
    sagaRecord.fromShardIndex = fromShardIndex;
    sagaRecord.toAccountName = toAccountName;
    sagaRecord.toShardIndex = toShardIndex;
    sagaRecord.amount = amount;
    sagaRecord.sagaStateType = ClearingSaga::SagaStateType::STARTED;
    sagaRecord.ledgerStatusType = LedgerDefinitions::LedgerStatusType::UNKNOWN;
    sagaRecord.balance = zeroMoney;
    sagaRecord.wallTime = wallTime;

    // the start is in the saga log before anything is sent, a crash after the send finds it there
    if (!this->logSagaRecord(sagaRecord)) {
        response = this->getAnswerBytes(requestId,
                                        LedgerDefinitions::LedgerStatusType::STORAGE_FAILED,
                                        0,
                                        zeroMoney);
        return Definitions::MessageStatusType::DECODED;
    }

    // keep track of the saga and of the client that waits for its end
    const uint64_t sagaId = sagaRecord.sagaId;
    this->openSagas[sagaId].reset(new ClearingSaga::ClearingSaga(sagaRecord));
    this->sagaIds[sagaKey] = sagaId;
    WaitingRequest waitingRequest;
    waitingRequest.routingId = peerRequest.routingId;
    waitingRequest.requestId = requestId;
    this->waitingRequests[sagaId].push_back(waitingRequest);
    SagaTimer sagaTimer;
    sagaTimer.nextSendTime = this->getClock().getTime();
    this->sagaTimers[sagaId] = sagaTimer;
    this->openSagaCount = this->openSagas.size();

    // the hold goes out at once, the client is not answered before the saga ends
    this->sendStep(sagaId);
    return Definitions::MessageStatusType::DECODED;
}

std::string ClearingService::getEndpoint() const
{
    // expose the bound endpoint
    const std::lock_guard<std::mutex> locker(this->endpointMutex);
    return this->boundEndpoint;
}

uint64_t ClearingService::getOpenSagaCount() const
{
    // expose the number of open sagas
    return this->openSagaCount;
}

uint64_t ClearingService::getResumedCount() const
{
    // expose the number of resumed sagas
    return this->resumedCount;
}

uint64_t ClearingService::getSettledCount() const
{
    // expose the number of settled sagas
    return this->settledCount;
}

uint64_t ClearingService::getFailedCount() const
{
    // expose the number of reversed and failed sagas
    return this->failedCount;
}

uint64_t ClearingService::getStuckCount() const
{
    // expose the number of stuck sagas
    return this->stuckCount;
}

bool ClearingService::openSockets(Reactor::Reactor &reactor)
{
    // service must have a shard to talk to
    const size_t shardCount = this->clearingServiceOptions.shardEndpoints.size();
    if (shardCount == 0) {
        // warn the user
        Utils::logWarning("Clearing service has no shard endpoint to connect to");

        // do not proceed further
        return false;
    }
    if (shardCount > LedgerSettings::MAXIMUM_SHARD_COUNT) {
        // warn the user
        const std::string warningMessage = "Clearing service has " + std::to_string(shardCount)
                                           + " shards, the port table allows "
                                           + std::to_string(LedgerSettings::MAXIMUM_SHARD_COUNT);
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // the ring of the shards is the one of the clients
    size_t shardIndex = 0;
    while (shardIndex < shardCount) {
        [[maybe_unused]] const bool added = this->shardMap.addShard(
            LedgerClient::getShardName(shardIndex));
        ++shardIndex;
    }
    this->stepSagaIds.assign(shardCount, std::map<uint64_t, uint64_t>());

    // a secured service starts its ZAP handler before its first bind
    SocketOptions::SocketOptions routerOptions;
    SocketOptions::SocketOptions shardOptions;
    if (this->clearingServiceOptions.secured && !this->openSecurity(routerOptions, shardOptions)) {
        return false;
    }

    // the saga log is read before the first request, so the open sagas resume
    if (!this->replaySagaLog()) {
        return false;
    }

    // notify the user
    const std::string startingDebugMessage = "Starting the ClearingService on "
                                             + this->clearingServiceOptions.endpoint;
    Utils::logDebug(startingDebugMessage);

    // router server of the clients, its final answers leave before the socket closes
    this->routerServer.reset(new RouterServer::RouterServer(this->getContext(),
                                                            this->getClock(),
                                                            *this,
                                                            "clearing-router"));
    if (this->routerServer->open(this->clearingServiceOptions.endpoint, routerOptions)
        != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "Clearing service can not bind "
                                           + this->clearingServiceOptions.endpoint;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }
    {
        const std::lock_guard<std::mutex> locker(this->endpointMutex);
        this->boundEndpoint = this->routerServer->getEndpoint();
    }
    this->routerSocketIndex = reactor.addSocket(this->routerServer->getSocket());

    // request client of every shard in this thread, the answers come back to the reactor
    shardIndex = 0;
    while (shardIndex < shardCount) {
        this->shardCollectors.push_back(std::unique_ptr<ResponseCollector::ResponseCollector>(
            new ResponseCollector::ResponseCollector()));
        this->shardClients.push_back(std::unique_ptr<RequestClient::RequestClient>(
            new RequestClient::RequestClient(this->getContext(),
                                             this->getClock(),
                                             *this->shardCollectors.back(),
                                             "clearing-" + LedgerClient::getShardName(shardIndex),
                                             this->clearingServiceOptions.shardEndpoints.at(
                                                 shardIndex),
                                             this->clearingServiceOptions.seed
                                                 + static_cast<uint32_t>(shardIndex))));
        if (this->shardClients.back()->open(shardOptions)
            != Definitions::SocketStatusType::CONNECTED) {
            // warn the user
            const std::string warningMessage = "Clearing service can not open its client of "
                                               + LedgerClient::getShardName(shardIndex);
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }
        [[maybe_unused]] const size_t clientSocketIndex = reactor.addSocket(
            this->shardClients.back()->getSocket());
        ++shardIndex;
    }

    // notify the user
    const std::string startedDebugMessage = "Started the ClearingService on "
                                            + this->routerServer->getEndpoint();
    Utils::logDebug(startedDebugMessage);

    // sockets opened successfully
    return true;
}

void ClearingService::closeSockets()
{
    // notify the user
    Utils::logDebug("Closing the ClearingService");

    // the router server lingers, so the final answers leave before the socket closes
    if (this->routerServer != nullptr) {
        this->routerServer->close();
    }
    std::for_each(this->shardClients.begin(),
                  this->shardClients.end(),
                  [](std::unique_ptr<RequestClient::RequestClient> &shardClient) {
                      shardClient->close();
                  });
    this->shardClients.clear();
    this->shardCollectors.clear();
    this->routerServer.reset(nullptr);

    // the saga log and the ZAP handler end in the thread that opened them
    if (this->sagaJournal != nullptr) {
        this->sagaJournal->close();
    }
    this->sagaJournal.reset(nullptr);
    if (this->zapHandler != nullptr) {
        this->zapHandler->stop();
    }
    this->zapHandler.reset(nullptr);
    this->sessionTable.reset(nullptr);

    // forget the runtime state of the sagas, the log keeps them
    this->openSagas.clear();
    this->sagaIds.clear();
    this->waitingRequests.clear();
    this->sagaTimers.clear();
    this->openSagaCount = 0;

    // notify the user
    Utils::logDebug("Closed the ClearingService");
}

void ClearingService::onReceivedMessage(const size_t socketIndex,
                                        std::vector<zmq::message_t> &frames)
{
    // the router socket carries the client requests
    if (this->routerServer != nullptr && socketIndex == this->routerSocketIndex) {
        [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
            = this->routerServer->onReceivedMessage(frames);
        return;
    }

    // a shard socket carries the answers of the saga steps
    if (socketIndex <= this->routerSocketIndex) {
        return;
    }
    const size_t shardIndex = socketIndex - this->routerSocketIndex - 1;
    if (shardIndex >= this->shardClients.size()) {
        return;
    }
    [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
        = this->shardClients.at(shardIndex)->onReceivedMessage(frames);
    this->processShardAnswers(shardIndex);
}

void ClearingService::maintain(const std::chrono::milliseconds currentTime)
{
    // the router server forgets silent peers
    if (this->routerServer != nullptr) {
        this->routerServer->maintain(currentTime);
    }

    // the request clients send again what timed out, the sagas react to the reports
    size_t shardIndex = 0;
    while (shardIndex < this->shardClients.size()) {
        this->shardClients.at(shardIndex)->maintain(currentTime);
        this->processShardAnswers(shardIndex);
        ++shardIndex;
    }

    // find the sagas whose next step is due, the map changes while they are served
    std::vector<uint64_t> dueSagaIds;
    std::for_each(this->sagaTimers.cbegin(),
                  this->sagaTimers.cend(),
                  [currentTime, &dueSagaIds](const std::pair<const uint64_t, SagaTimer> &entry) {
                      if (!entry.second.inFlight && entry.second.nextSendTime <= currentTime) {
                          dueSagaIds.push_back(entry.first);
                      }
                  });
    std::for_each(dueSagaIds.cbegin(), dueSagaIds.cend(), [this](const uint64_t sagaId) {
        // saga may have ended while an earlier one was served
        const std::map<uint64_t, SagaTimer>::iterator timerIterator = this->sagaTimers.find(sagaId);
        if (timerIterator == this->sagaTimers.end()) {
            return;
        }

        // a state change that is not in the log yet goes there before any step
        SagaTimer &sagaTimer = timerIterator->second;
        const ClearingSaga::ClearingSaga &saga = *this->openSagas.at(sagaId);
        if (sagaTimer.unlogged) {
            if (!this->logSagaRecord(saga.getSagaRecord())) {
                sagaTimer.nextSendTime = this->getClock().getTime()
                                         + LedgerSettings::SAGA_RETRY_PERIOD_MSEC;
                return;
            }
            sagaTimer.unlogged = false;
        }
        if (saga.getEnded()) {
            this->finishSaga(sagaId);
            return;
        }
        this->sendStep(sagaId);
    });

    // the retention of the idempotency records bounds the ended sagas
    if (currentTime - this->lastPruneTime >= LedgerSettings::MAINTENANCE_PERIOD_MSEC) {
        this->lastPruneTime = currentTime;
        this->pruneEndedSagas();
    }
}

bool ClearingService::openSecurity(SocketOptions::SocketOptions &routerOptions,
                                   SocketOptions::SocketOptions &shardOptions)
{
    // keys, allow-list and session key come from the key directory, every one of them must load
    const KeyStore::KeyStore keyStore(this->clearingServiceOptions.keyDirectory);
    CurveKeyPair::CurveKeyPair curveKeyPair;
    std::string serverPublicKey;
    std::vector<LedgerAccess::AccessEntry> accessEntries;
    AccessPolicy::AccessPolicy accessPolicy;
    std::vector<uint8_t> sessionKey;
    const CurveKeys::KeyStatusType keyPairStatusType
        = keyStore.loadKeyPair(this->clearingServiceOptions.keyName, curveKeyPair);
    const CurveKeys::KeyStatusType serverKeyStatusType
        = keyStore.loadPublicKey(this->clearingServiceOptions.serverKeyName, serverPublicKey);
    if (keyPairStatusType != CurveKeys::KeyStatusType::VALID
        || serverKeyStatusType != CurveKeys::KeyStatusType::VALID
        || !LedgerAccess::readAccessList(LedgerAccess::getAccessListPath(
                                             this->clearingServiceOptions.keyDirectory),
                                         accessEntries)
        || !LedgerAccess::getAccessPolicy(keyStore, accessEntries, accessPolicy, this->roles)
        || !LedgerAccess::readSessionKey(LedgerAccess::getSessionKeyPath(
                                             this->clearingServiceOptions.keyDirectory),
                                         sessionKey)) {
        // warn the user
        const std::string warningMessage = "Clearing service can not load its keys from "
                                           + this->clearingServiceOptions.keyDirectory
                                           + ", it refuses to start half open";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // sessions of the clients are checked with the key that every shard shares
    this->sessionTable.reset(new SessionTable::SessionTable(this->getClock(),
                                                            sessionKey,
                                                            LedgerSettings::SESSION_LIFETIME_MSEC));

    // the ZAP handler binds the one ZAP endpoint of the context, it runs before the first secured bind
    this->zapHandler.reset(
        new ZapHandler::ZapHandler(this->getContext(), this->getClock(), accessPolicy));
    if (!this->zapHandler->start()) {
        // warn the user
        Utils::logWarning("Clearing service can not start its ZAP handler");

        // do not proceed further
        return false;
    }

    // the router is the CURVE server of the clients in the ledger domain
    routerOptions.mechanismType = Definitions::MechanismType::CURVE;
    routerOptions.curveServer = true;
    routerOptions.curvePublicKey = curveKeyPair.publicKey;
    routerOptions.curveSecretKey = curveKeyPair.secretKey;
    routerOptions.zapDomain = std::string(LedgerSettings::LEDGER_ZAP_DOMAIN);

    // the steps go to the shards as the CURVE client of their server key
    shardOptions.mechanismType = Definitions::MechanismType::CURVE;
    shardOptions.curvePublicKey = curveKeyPair.publicKey;
    shardOptions.curveSecretKey = curveKeyPair.secretKey;
    shardOptions.curveServerKey = serverPublicKey;

    // security opened successfully
    return true;
}

bool ClearingService::replaySagaLog()
{
    // the journal creates a missing file, so the first start reads an empty log
    this->sagaJournal.reset(
        new MessageJournal::MessageJournal(this->clearingServiceOptions.journalPath, true));
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    if (!this->sagaJournal->open()
        || !MessageJournal::readJournalRecords(this->clearingServiceOptions.journalPath,
                                               journalRecords,
                                               skippedByteCount)) {
        // warn the user
        const std::string warningMessage = "Clearing service can not open the saga log "
                                           + this->clearingServiceOptions.journalPath;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }
    if (skippedByteCount > 0) {
        // warn the user
        const std::string warningMessage = "Clearing service skipped "
                                           + std::to_string(skippedByteCount)
                                           + " bytes of the saga log, a torn tail or a bad record";
        Utils::logWarning(warningMessage);
    }

    // the last record of a saga is its state
    std::map<uint64_t, ClearingSaga::SagaRecord> lastRecords;
    uint64_t highestSagaId = 0;
    std::for_each(journalRecords.cbegin(),
                  journalRecords.cend(),
                  [&lastRecords,
                   &highestSagaId](const MessageJournal::JournalRecord &journalRecord) {
                      // only saga states belong to this log
                      if (journalRecord.recordType
                          != LedgerDefinitions::fromLedgerRecordType(
                              LedgerDefinitions::LedgerRecordType::SAGA_STATE)) {
                          return;
                      }
                      ClearingSaga::SagaRecord sagaRecord;
                      if (!ClearingSaga::readSagaRecord(journalRecord.payload.data(),
                                                        journalRecord.payload.size(),
                                                        sagaRecord)) {
                          // warn the user
                          const std::string warningMessage
                              = "Clearing service skipped the unreadable saga record "
                                + std::to_string(journalRecord.sequence);
                          Utils::logWarning(warningMessage);
                          return;
                      }
                      lastRecords[sagaRecord.sagaId] = sagaRecord;
                      highestSagaId = std::max(highestSagaId, sagaRecord.sagaId);
                  });
    this->nextSagaId = highestSagaId + 1;

    // ended sagas answer the retries of their clients, open ones resume at their logged state
    const std::chrono::milliseconds wallTime = this->getClock().getWallTime();
    std::for_each(lastRecords.cbegin(),
                  lastRecords.cend(),
                  [this,
                   wallTime](const std::pair<const uint64_t, ClearingSaga::SagaRecord> &entry) {
                      const ClearingSaga::SagaRecord &sagaRecord = entry.second;
                      const std::string sagaKey = getSagaKey(sagaRecord.scope,
                                                             sagaRecord.requestKey);
                      const ClearingSaga::ClearingSaga saga(sagaRecord);
                      if (saga.getEnded()) {
                          // an old outcome is forgotten like a stored response of a shard
                          if (wallTime - sagaRecord.wallTime
                              <= LedgerSettings::IDEMPOTENCY_RETENTION_MSEC) {
                              this->endedSagas[sagaKey] = sagaRecord;
                          }
                          return;
                      }

                      // the saga resumes, its step goes out as soon as the sockets are open
                      this->openSagas[sagaRecord.sagaId].reset(
                          new ClearingSaga::ClearingSaga(sagaRecord));
                      this->sagaIds[sagaKey] = sagaRecord.sagaId;
                      SagaTimer sagaTimer;
                      sagaTimer.resumed = true;
                      this->sagaTimers[sagaRecord.sagaId] = sagaTimer;
                      ++this->resumedCount;
                      const std::string resumedLine = "resumed saga "
                                                      + std::to_string(sagaRecord.sagaId) + ": "
                                                      + std::string(ClearingSaga::fromSagaStateType(
                                                          sagaRecord.sagaStateType));
                      Utils::printLine(resumedLine);
                  });
    this->openSagaCount = this->openSagas.size();

    // log read successfully
    return true;
}

bool ClearingService::logSagaRecord(const ClearingSaga::SagaRecord &sagaRecord)
{
    // log must be open and the record must read back, a record that the next start refuses loses its saga
    const std::vector<uint8_t> sagaRecordBytes = ClearingSaga::getSagaRecordBytes(sagaRecord);
    ClearingSaga::SagaRecord readRecord;
    if (this->sagaJournal == nullptr || sagaRecordBytes.empty()
        || !ClearingSaga::readSagaRecord(sagaRecordBytes.data(),
                                         sagaRecordBytes.size(),
                                         readRecord)) {
        // warn the user
        const std::string warningMessage = "Clearing service can not encode the saga "
                                           + std::to_string(sagaRecord.sagaId)
                                           + " as a record that reads back";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // record must be written and handed to the system before the next step goes out
    if (!this->sagaJournal->append(LedgerDefinitions::fromLedgerRecordType(
                                       LedgerDefinitions::LedgerRecordType::SAGA_STATE),
                                   this->getClock().getWallTime(),
                                   sagaRecordBytes)
        || !this->sagaJournal->flush()) {
        // warn the user
        const std::string warningMessage = "Clearing service can not write the saga "
                                           + std::to_string(sagaRecord.sagaId)
                                           + " to its log, no step goes out before it can";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // record logged successfully
    return true;
}

void ClearingService::sendStep(const uint64_t sagaId)
{
    // saga must be open and have a step
    const std::map<uint64_t, std::unique_ptr<ClearingSaga::ClearingSaga>>::const_iterator sagaIterator
        = this->openSagas.find(sagaId);
    if (sagaIterator == this->openSagas.cend()) {
        return;
    }
    ClearingSaga::ClearingSaga &saga = *sagaIterator->second;
    SagaTimer &sagaTimer = this->sagaTimers.at(sagaId);
    const ClearingSaga::SagaStepType sagaStepType = saga.getNextStepType();
    if (sagaStepType == ClearingSaga::SagaStepType::NONE
        || sagaStepType == ClearingSaga::SagaStepType::UNKNOWN) {
        return;
    }

    // a step is sent from the logged state only
    if (sagaTimer.unlogged) {
        return;
    }

    // the credit goes to the shard of the target, every other step to the shard of the source
    const ClearingSaga::SagaRecord &sagaRecord = saga.getSagaRecord();
    const size_t shardIndex = sagaStepType == ClearingSaga::SagaStepType::CREDIT
                                  ? sagaRecord.toShardIndex
                                  : sagaRecord.fromShardIndex;
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    if (shardIndex >= this->shardClients.size()) {
        // warn the user
        const std::string warningMessage = "Saga " + std::to_string(sagaId) + " names the shard "
                                           + std::to_string(shardIndex)
                                           + " that this service does not have";
        Utils::logWarning(warningMessage);

        // count the attempt and wait for the operator
        [[maybe_unused]] const uint32_t attemptCount = saga.onSentStep();
        this->planNextAttempt(sagaId, true);
        return;
    }

    // a request client with a full queue is asked again at the next tick, this is no attempt
    RequestClient::RequestClient &requestClient = *this->shardClients.at(shardIndex);
    if (requestClient.getPendingCount() >= Settings::MaximumPendingRequests) {
        sagaTimer.nextSendTime = currentTime + Settings::POLL_PERIOD_MSEC;
        return;
    }

    // every step has a request key of its own, derived from the hold key, so a resend is applied once
    const std::vector<uint8_t> stepRequestKey = ClearingSaga::getStepRequestKey(sagaRecord.holdKey,
                                                                                sagaStepType);
    uint16_t messageType = 0;
    std::vector<uint8_t> body;
    bool built = false;
    if (sagaStepType == ClearingSaga::SagaStepType::HOLD) {
        const LedgerMessages::HoldRequest holdRequest(stepRequestKey,
                                                      sagaRecord.holdKey,
                                                      sagaRecord.fromAccountName,
                                                      sagaRecord.amount,
                                                      sagaRecord.ownerName);
        messageType = LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::HOLD_REQUEST);
        body = holdRequest.getBytes();
        built = holdRequest.getValid();
    } else if (sagaStepType == ClearingSaga::SagaStepType::CREDIT) {
        const LedgerMessages::CreditRequest creditRequest(stepRequestKey,
                                                          sagaRecord.holdKey,
                                                          sagaRecord.toAccountName,
                                                          sagaRecord.amount);
        messageType = LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST);
        body = creditRequest.getBytes();
        built = creditRequest.getValid();
    } else if (sagaStepType == ClearingSaga::SagaStepType::SETTLE) {
        const LedgerMessages::SettleRequest settleRequest(stepRequestKey, sagaRecord.holdKey);
        messageType = LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST);
        body = settleRequest.getBytes();
        built = settleRequest.getValid();
    } else {
        const LedgerMessages::ReverseRequest reverseRequest(stepRequestKey, sagaRecord.holdKey);
        messageType = LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST);
        body = reverseRequest.getBytes();
        built = reverseRequest.getValid();
    }

    // step must be a request that the shard decodes, a saga that can not build it is stuck for good
    uint64_t requestId = 0;
    const bool sent = built && !stepRequestKey.empty()
                      && requestClient.sendRequest(messageType, body, requestId)
                             == Definitions::RequestStatusType::UNKNOWN;
    const uint32_t attemptCount = saga.onSentStep();
    if (!sent) {
        // warn the user
        const std::string warningMessage = "Saga " + std::to_string(sagaId) + " can not send its "
                                           + std::string(
                                               ClearingSaga::fromSagaStepType(sagaStepType))
                                           + " step, attempt " + std::to_string(attemptCount);
        Utils::logWarning(warningMessage);
        this->planNextAttempt(sagaId, !built);
        return;
    }

    // the answer finds its saga by the request id of the shard client
    this->stepSagaIds.at(shardIndex)[requestId] = sagaId;
    sagaTimer.inFlight = true;
}

void ClearingService::processShardAnswers(const size_t shardIndex)
{
    // take what the shard client received
    std::vector<ResponseCollector::ReceivedResponse> receivedResponses;
    std::vector<RetryReport::RetryReport> retryReports;
    this->shardCollectors.at(shardIndex)->takeResponses(receivedResponses);
    this->shardCollectors.at(shardIndex)->takeRetryReports(retryReports);

    // an answer belongs to the saga that sent the request
    std::for_each(receivedResponses.cbegin(),
                  receivedResponses.cend(),
                  [this, shardIndex](const ResponseCollector::ReceivedResponse &receivedResponse) {
                      std::map<uint64_t, uint64_t> &sagaIdsOfShard = this->stepSagaIds.at(
                          shardIndex);
                      const std::map<uint64_t, uint64_t>::iterator idIterator = sagaIdsOfShard.find(
                          receivedResponse.requestId);
                      if (idIterator == sagaIdsOfShard.end()) {
                          return;
                      }
                      const uint64_t sagaId = idIterator->second;
                      sagaIdsOfShard.erase(idIterator);
                      const std::map<uint64_t, SagaTimer>::iterator timerIterator
                          = this->sagaTimers.find(sagaId);
                      if (timerIterator == this->sagaTimers.end()) {
                          return;
                      }
                      timerIterator->second.inFlight = false;

                      // an answer that is no ledger answer counts like a transient one
                      LedgerDefinitions::LedgerStatusType ledgerStatusType
                          = LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN;
                      uint64_t entryId = 0;
                      Money::Money balance;
                      if (!readStepAnswer(receivedResponse, ledgerStatusType, entryId, balance)) {
                          ledgerStatusType = LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN;
                      }
                      this->onReceivedStepAnswer(sagaId, ledgerStatusType, entryId, balance);
                  });

    // a request without an answer is an attempt that failed, the step goes out again later
    std::for_each(retryReports.cbegin(),
                  retryReports.cend(),
                  [this, shardIndex](const RetryReport::RetryReport &retryReport) {
                      std::map<uint64_t, uint64_t> &sagaIdsOfShard = this->stepSagaIds.at(
                          shardIndex);
                      const std::map<uint64_t, uint64_t>::iterator idIterator = sagaIdsOfShard.find(
                          retryReport.requestId);
                      if (idIterator == sagaIdsOfShard.end()) {
                          return;
                      }
                      const uint64_t sagaId = idIterator->second;
                      sagaIdsOfShard.erase(idIterator);
                      const std::map<uint64_t, SagaTimer>::iterator timerIterator
                          = this->sagaTimers.find(sagaId);
                      if (timerIterator == this->sagaTimers.end()) {
                          return;
                      }
                      timerIterator->second.inFlight = false;
                      this->planNextAttempt(sagaId, false);
                  });
}

void ClearingService::onReceivedStepAnswer(const uint64_t sagaId,
                                           const LedgerDefinitions::LedgerStatusType ledgerStatusType,
                                           const uint64_t entryId,
                                           const Money::Money &balance)
{
    // saga must be open
    const std::map<uint64_t, std::unique_ptr<ClearingSaga::ClearingSaga>>::const_iterator sagaIterator
        = this->openSagas.find(sagaId);
    if (sagaIterator == this->openSagas.cend()) {
        return;
    }
    ClearingSaga::ClearingSaga &saga = *sagaIterator->second;
    SagaTimer &sagaTimer = this->sagaTimers.at(sagaId);

    // the machine decides, a transient answer and a stuck refusal keep the state
    const ClearingSaga::SagaStepType sagaStepType = saga.getNextStepType();
    const bool changed = saga.onReceivedStepResult(sagaStepType,
                                                   ledgerStatusType,
                                                   entryId,
                                                   balance,
                                                   this->getClock().getWallTime());
    if (!changed) {
        const bool refused = !LedgerDefinitions::getStatusTransient(ledgerStatusType)
                             && ledgerStatusType != LedgerDefinitions::LedgerStatusType::UNKNOWN
                             && (sagaStepType == ClearingSaga::SagaStepType::SETTLE
                                 || sagaStepType == ClearingSaga::SagaStepType::REVERSE);
        this->planNextAttempt(sagaId, refused);
        return;
    }

    // every state change is logged before the next step goes out
    sagaTimer.stuckReported = false;
    sagaTimer.unlogged = !this->logSagaRecord(saga.getSagaRecord());
    if (sagaTimer.unlogged) {
        sagaTimer.nextSendTime = this->getClock().getTime()
                                 + LedgerSettings::SAGA_RETRY_PERIOD_MSEC;
        return;
    }

    // an ended saga answers its clients, any other goes on with its next step
    if (saga.getEnded()) {
        this->finishSaga(sagaId);
        return;
    }
    sagaTimer.nextSendTime = this->getClock().getTime();
    this->sendStep(sagaId);
}

void ClearingService::planNextAttempt(const uint64_t sagaId, const bool refused)
{
    // saga must be open
    const std::map<uint64_t, std::unique_ptr<ClearingSaga::ClearingSaga>>::const_iterator sagaIterator
        = this->openSagas.find(sagaId);
    if (sagaIterator == this->openSagas.cend()) {
        return;
    }
    const ClearingSaga::ClearingSaga &saga = *sagaIterator->second;
    SagaTimer &sagaTimer = this->sagaTimers.at(sagaId);

    // a step that used its attempts or was refused for good is stuck, one warning and one count
    const uint32_t attemptCount = saga.getAttemptCount();
    if ((refused || attemptCount >= LedgerSettings::SAGA_MAXIMUM_STEP_ATTEMPTS)
        && !sagaTimer.stuckReported) {
        // warn the user
        const std::string warningMessage
            = "Saga " + std::to_string(sagaId) + " is stuck at its "
              + std::string(ClearingSaga::fromSagaStepType(saga.getNextStepType())) + " step after "
              + std::to_string(attemptCount)
              + " attempts, it is never dropped and goes on at the maximum period";
        Utils::logWarning(warningMessage);
        sagaTimer.stuckReported = true;
        ++this->stuckCount;
    }

    // wait with the backoff of the attempts, a stuck saga waits the maximum period
    const std::chrono::milliseconds delay = refused ? LedgerSettings::SAGA_MAXIMUM_RETRY_PERIOD_MSEC
                                                    : getStepDelay(attemptCount);
    sagaTimer.nextSendTime = this->getClock().getTime() + delay;
}

void ClearingService::finishSaga(const uint64_t sagaId)
{
    // saga must be open
    const std::map<uint64_t, std::unique_ptr<ClearingSaga::ClearingSaga>>::const_iterator sagaIterator
        = this->openSagas.find(sagaId);
    if (sagaIterator == this->openSagas.cend()) {
        return;
    }

    // count the outcome
    const ClearingSaga::SagaRecord sagaRecord = sagaIterator->second->getSagaRecord();
    if (sagaRecord.sagaStateType == ClearingSaga::SagaStateType::SETTLED) {
        ++this->settledCount;
    } else {
        ++this->failedCount;
    }

    // notify the user
    const std::string debugMessage = "Saga " + std::to_string(sagaId) + " ended as "
                                     + std::string(
                                         ClearingSaga::fromSagaStateType(sagaRecord.sagaStateType));
    Utils::logDebug(debugMessage);

    // a saga of the log prints its end like its resume, so the operator sees how it ended
    if (this->sagaTimers.at(sagaId).resumed) {
        const std::string resumedLine = "resumed saga " + std::to_string(sagaId) + ": "
                                        + std::string(ClearingSaga::fromSagaStateType(
                                            sagaRecord.sagaStateType));
        Utils::printLine(resumedLine);
    }

    // a retry after the end gets the logged outcome
    this->endedSagas[getSagaKey(sagaRecord.scope, sagaRecord.requestKey)] = sagaRecord;
    this->sagaIds.erase(getSagaKey(sagaRecord.scope, sagaRecord.requestKey));

    // the clients that wait get their answer, then the runtime state of the saga goes
    this->answerWaitingRequests(sagaId, sagaRecord);
    this->waitingRequests.erase(sagaId);
    this->sagaTimers.erase(sagaId);
    this->openSagas.erase(sagaId);
    this->openSagaCount = this->openSagas.size();
}

void ClearingService::answerWaitingRequests(const uint64_t sagaId,
                                            const ClearingSaga::SagaRecord &sagaRecord)
{
    // clients must wait for the saga
    const std::map<uint64_t, std::vector<WaitingRequest>>::const_iterator waitingIterator
        = this->waitingRequests.find(sagaId);
    if (waitingIterator == this->waitingRequests.cend() || this->routerServer == nullptr) {
        return;
    }

    // answer every request with the id that the client sent, a client that left is counted as unroutable
    std::for_each(waitingIterator->second.cbegin(),
                  waitingIterator->second.cend(),
                  [this, &sagaRecord](const WaitingRequest &waitingRequest) {
                      const std::vector<uint8_t> answerBytes
                          = this->getAnswerBytes(waitingRequest.requestId,
                                                 sagaRecord.ledgerStatusType,
                                                 sagaRecord.entryId,
                                                 sagaRecord.balance);
                      [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
                          = this->routerServer->sendResponse(waitingRequest.routingId, answerBytes);
                  });
}

std::vector<uint8_t> ClearingService::getAnswerBytes(
    const uint64_t requestId,
    const LedgerDefinitions::LedgerStatusType ledgerStatusType,
    const uint64_t entryId,
    const Money::Money &balance) const
{
    // the answer of a transfer is an entry response in an envelope with the request id of the client
    const LedgerMessages::EntryResponse entryResponse(ledgerStatusType, entryId, balance);
    const Envelope::Envelope envelope(LedgerDefinitions::fromLedgerMessageType(
                                          LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE),
                                      requestId,
                                      this->getClock().getWallTime(),
                                      entryResponse.getBytes());
    return envelope.getBytes();
}

std::chrono::milliseconds ClearingService::getStepDelay(const uint32_t attemptCount)
{
    // the first wait is the retry period, every further attempt doubles it up to the maximum period
    std::chrono::milliseconds delay = LedgerSettings::SAGA_RETRY_PERIOD_MSEC;
    uint32_t attempt = 1;
    while (attempt < attemptCount && delay < LedgerSettings::SAGA_MAXIMUM_RETRY_PERIOD_MSEC) {
        delay *= 2;
        ++attempt;
    }

    // expose the delay, not above the maximum period
    return std::min(delay, LedgerSettings::SAGA_MAXIMUM_RETRY_PERIOD_MSEC);
}

void ClearingService::pruneEndedSagas()
{
    // an outcome is kept as long as a shard keeps the stored responses of the steps
    const std::chrono::milliseconds wallTime = this->getClock().getWallTime();
    std::map<std::string, ClearingSaga::SagaRecord>::iterator iterator = this->endedSagas.begin();
    while (iterator != this->endedSagas.end()) {
        if (wallTime - iterator->second.wallTime > LedgerSettings::IDEMPOTENCY_RETENTION_MSEC) {
            iterator = this->endedSagas.erase(iterator);
        } else {
            ++iterator;
        }
    }
}

} // namespace netcom::ClearingService
