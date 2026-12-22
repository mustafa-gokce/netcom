#include "../include/LedgerWorker.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <limits>

#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../security/include/Crypto.h"
#include "../include/AccountBook.h"
#include "../include/LedgerMessages.h"
#include "../include/LedgerSettings.h"

namespace netcom::LedgerWorker {

namespace {

/*
 * Get whether a request type posts an entry.
 */
[[nodiscard]] bool getWriteType(const LedgerDefinitions::LedgerMessageType ledgerMessageType)
{
    // every request of the writing kind
    switch (ledgerMessageType) {
    case LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST:
    case LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST:
    case LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST:
    case LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST:
    case LedgerDefinitions::LedgerMessageType::HOLD_REQUEST:
    case LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST:
    case LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST:
    case LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST: {
        return true;
    }
    case LedgerDefinitions::LedgerMessageType::UNKNOWN:
    default: {
        return false;
    }
    }
}

/*
 * Get the role that a request type needs.
 */
[[nodiscard]] LedgerDefinitions::LedgerRoleType getRequiredRoleType(
    const LedgerDefinitions::LedgerMessageType ledgerMessageType)
{
    // the clearing service sends the steps of a saga, an auditor reads the outbox
    switch (ledgerMessageType) {
    case LedgerDefinitions::LedgerMessageType::HOLD_REQUEST:
    case LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST:
    case LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST:
    case LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST: {
        return LedgerDefinitions::LedgerRoleType::CLEARING;
    }
    case LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST: {
        return LedgerDefinitions::LedgerRoleType::AUDITOR;
    }
    case LedgerDefinitions::LedgerMessageType::UNKNOWN:
    default: {
        return LedgerDefinitions::LedgerRoleType::CLIENT;
    }
    }
}

/*
 * Get whether a request type carries a session token.
 */
[[nodiscard]] bool getSessionType(const LedgerDefinitions::LedgerMessageType ledgerMessageType)
{
    // a login has none, the clearing service and the auditor are known by their keys
    return getRequiredRoleType(ledgerMessageType) == LedgerDefinitions::LedgerRoleType::CLIENT
           && ledgerMessageType != LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST;
}

/*
 * Read the body of an envelope into the request, other statuses than DECODED refuse the envelope.
 */
[[nodiscard]] Definitions::MessageStatusType readLedgerRequest(const Envelope::Envelope &envelope,
                                                               LedgerRequest &ledgerRequest)
{
    // the ledger range holds the request types that this worker answers
    const uint8_t *data = envelope.getBody().data();
    const size_t size = envelope.getBody().size();
    const LedgerDefinitions::LedgerMessageType ledgerMessageType
        = LedgerDefinitions::toLedgerMessageType(envelope.getMessageType());
    LedgerRequest request;
    request.ledgerMessageType = ledgerMessageType;
    bool valid = false;
    switch (ledgerMessageType) {
    case LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST: {
        const LedgerMessages::LoginRequest message(data, size);
        valid = message.getValid();
        request.userName = message.getUserName();
        request.password = message.getPassword();
        break;
    }
    case LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST: {
        const LedgerMessages::OpenAccountRequest message(data, size);
        valid = message.getValid();
        request.requestKey = message.getRequestKey();
        request.contentBytes = message.getContentBytes();
        request.token = message.getToken();
        request.accountName = message.getAccountName();
        request.amount = message.getOpeningAmount();
        break;
    }
    case LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST: {
        const LedgerMessages::DepositRequest message(data, size);
        valid = message.getValid();
        request.requestKey = message.getRequestKey();
        request.contentBytes = message.getContentBytes();
        request.token = message.getToken();
        request.accountName = message.getAccountName();
        request.amount = message.getAmount();
        break;
    }
    case LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST: {
        const LedgerMessages::WithdrawRequest message(data, size);
        valid = message.getValid();
        request.requestKey = message.getRequestKey();
        request.contentBytes = message.getContentBytes();
        request.token = message.getToken();
        request.accountName = message.getAccountName();
        request.amount = message.getAmount();
        break;
    }
    case LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST: {
        const LedgerMessages::TransferRequest message(data, size);
        valid = message.getValid();
        request.requestKey = message.getRequestKey();
        request.contentBytes = message.getContentBytes();
        request.token = message.getToken();
        request.accountName = message.getFromAccountName();
        request.targetAccountName = message.getToAccountName();
        request.amount = message.getAmount();
        break;
    }
    case LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST: {
        const LedgerMessages::BalanceRequest message(data, size);
        valid = message.getValid();
        request.token = message.getToken();
        request.accountName = message.getAccountName();
        break;
    }
    case LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST: {
        const LedgerMessages::StatementRequest message(data, size);
        valid = message.getValid();
        request.token = message.getToken();
        request.accountName = message.getAccountName();
        request.afterEntryId = message.getAfterEntryId();
        request.maximumLineCount = message.getMaximumLineCount();
        break;
    }
    case LedgerDefinitions::LedgerMessageType::HOLD_REQUEST: {
        const LedgerMessages::HoldRequest message(data, size);
        valid = message.getValid();
        request.requestKey = message.getRequestKey();
        request.contentBytes = message.getBytes();
        request.holdKey = message.getHoldKey();
        request.accountName = message.getAccountName();
        request.amount = message.getAmount();
        request.ownerName = message.getOwnerName();
        break;
    }
    case LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST: {
        const LedgerMessages::CreditRequest message(data, size);
        valid = message.getValid();
        request.requestKey = message.getRequestKey();
        request.contentBytes = message.getBytes();
        request.holdKey = message.getHoldKey();
        request.accountName = message.getAccountName();
        request.amount = message.getAmount();
        break;
    }
    case LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST: {
        const LedgerMessages::SettleRequest message(data, size);
        valid = message.getValid();
        request.requestKey = message.getRequestKey();
        request.contentBytes = message.getBytes();
        request.holdKey = message.getHoldKey();
        break;
    }
    case LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST: {
        const LedgerMessages::ReverseRequest message(data, size);
        valid = message.getValid();
        request.requestKey = message.getRequestKey();
        request.contentBytes = message.getBytes();
        request.holdKey = message.getHoldKey();
        break;
    }
    case LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST: {
        const LedgerMessages::AuditRangeRequest message(data, size);
        valid = message.getValid();
        request.firstSequence = message.getFirstSequence();
        request.lastSequence = message.getLastSequence();
        break;
    }
    case LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE:
    case LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE:
    case LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE:
    case LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE:
    case LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE:
    case LedgerDefinitions::LedgerMessageType::AUDIT_RECORD:
    case LedgerDefinitions::LedgerMessageType::AUDIT_HEAD:
    case LedgerDefinitions::LedgerMessageType::UNKNOWN:
    default: {
        // a response, a publication, a reserved type or a type of another range is no request
        return Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE;
    }
    }

    // body must have been a message of its type
    if (!valid) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // set the request
    ledgerRequest = request;

    // request read successfully
    return Definitions::MessageStatusType::DECODED;
}

/*
 * Get the currency of the zero amounts of a refusal, the currency of the request or the default one.
 */
[[nodiscard]] Money::Money getRefusalMoney(const LedgerRequest &ledgerRequest)
{
    // a request without an amount, or with an unknown currency, answers in the default currency
    if (ledgerRequest.amount.getValid()) {
        return Money::Money(0, ledgerRequest.amount.getCurrencyCode());
    }
    return Money::Money(0, LedgerSettings::DEFAULT_CURRENCY_CODE);
}

/*
 * Fill the response of a refusal in the response type of the request.
 */
void setRefusal(const LedgerRequest &ledgerRequest,
                const LedgerDefinitions::LedgerStatusType ledgerStatusType,
                LedgerResponse &ledgerResponse)
{
    // every request type has its response type
    const Money::Money zeroMoney = getRefusalMoney(ledgerRequest);
    ledgerResponse.ledgerStatusType = ledgerStatusType;
    if (getWriteType(ledgerRequest.ledgerMessageType)) {
        ledgerResponse.messageType = LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE);
        ledgerResponse.body = LedgerMessages::EntryResponse(ledgerStatusType, 0, zeroMoney)
                                  .getBytes();
    } else if (ledgerRequest.ledgerMessageType
               == LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST) {
        ledgerResponse.messageType = LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE);
        ledgerResponse.body
            = LedgerMessages::BalanceResponse(ledgerStatusType, zeroMoney, zeroMoney).getBytes();
    } else if (ledgerRequest.ledgerMessageType
               == LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST) {
        ledgerResponse.messageType = LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE);
        ledgerResponse.body
            = LedgerMessages::StatementResponse(ledgerStatusType,
                                                std::vector<AccountBook::StatementLine>(),
                                                false)
                  .getBytes();
    } else if (ledgerRequest.ledgerMessageType
               == LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST) {
        ledgerResponse.messageType = LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE);
        ledgerResponse.body
            = LedgerMessages::AuditRangeResponse(ledgerStatusType,
                                                 std::vector<LedgerMessages::AuditRecord>(),
                                                 0)
                  .getBytes();
    } else {
        ledgerResponse.messageType = LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE);
        ledgerResponse.body = LedgerMessages::LoginResponse(ledgerStatusType,
                                                            std::vector<uint8_t>(),
                                                            std::chrono::milliseconds::zero())
                                  .getBytes();
    }
}

/*
 * Get the largest count up to a maximum for which a response still fits the message size.
 */
[[nodiscard]] size_t getFittingCount(const size_t maximumCount,
                                     const std::function<bool(size_t)> &fits)
{
    // the size grows with the count, so a bisection finds the border
    size_t lowCount = 0;
    size_t highCount = maximumCount;
    while (lowCount < highCount) {
        const size_t middleCount = lowCount + (highCount - lowCount + 1) / 2;
        if (fits(middleCount)) {
            lowCount = middleCount;
        } else {
            highCount = middleCount - 1;
        }
    }

    // expose the count
    return lowCount;
}

/*
 * Get whether a body fits into an envelope of the message size.
 * The widest request id and the widest sent time are assumed, so the real envelope is never larger.
 */
[[nodiscard]] bool getEnvelopeFitting(const uint16_t messageType,
                                      const bool bodyBuilt,
                                      const std::vector<uint8_t> &body)
{
    // a body above the message size is not built and has no bytes, an empty envelope would fit
    if (!bodyBuilt) {
        return false;
    }

    // an envelope that can not be built is above the limit
    const Envelope::Envelope envelope(messageType,
                                      std::numeric_limits<uint64_t>::max(),
                                      std::chrono::milliseconds::max(),
                                      body);
    return envelope.getValid();
}

/*
 * Get whether the sent time of a request lies within the replay window around the wall time of the server.
 * The sent time is any 64-bit value of a peer, so the window is compared without a subtraction that could overflow.
 */
[[nodiscard]] bool getSentTimeFresh(const std::chrono::milliseconds currentWallTime,
                                    const std::chrono::milliseconds sentTime)
{
    // the borders of the window are inside it, a wall time near the limits of the range keeps its side open
    const bool lowestInRange = currentWallTime >= std::chrono::milliseconds::min()
                                                      + LedgerSettings::REPLAY_WINDOW_MSEC;
    const bool highestInRange = currentWallTime <= std::chrono::milliseconds::max()
                                                       - LedgerSettings::REPLAY_WINDOW_MSEC;
    const std::chrono::milliseconds lowestTime = lowestInRange
                                                     ? currentWallTime
                                                           - LedgerSettings::REPLAY_WINDOW_MSEC
                                                     : std::chrono::milliseconds::min();
    const std::chrono::milliseconds highestTime = highestInRange
                                                      ? currentWallTime
                                                            + LedgerSettings::REPLAY_WINDOW_MSEC
                                                      : std::chrono::milliseconds::max();
    return sentTime >= lowestTime && sentTime <= highestTime;
}

} // namespace

LedgerWorker::LedgerWorker(const Clock::Clock &clock, const LedgerWorkerOptions &ledgerWorkerOptions)
    : clock(clock)
    , ledgerWorkerOptions(ledgerWorkerOptions)
    , sessionTable()
    , shardMap(LedgerSettings::SHARD_MAP_SEED, LedgerSettings::SHARD_VIRTUAL_NODE_COUNT)
    , dummyPasswordHash()
    , opened(false)
    , poolMutex()
    , poolCondition()
    , databases()
    , freeDatabases()
    , idempotencyTables()
    , requestCount(0)
    , postedCount(0)
    , replayedCount(0)
    , staleCount(0)
    , unauthorisedCount(0)
    , malformedCount(0)
    , storageFull(false)
    , maintenanceMutex()
    , lastMaintenanceTime(clock.getTime())
    , lastProbeTime(clock.getTime())
{
    // the ring holds this shard and the shards below the shard count
    [[maybe_unused]] const bool ownAdded = this->shardMap.addShard(
        this->ledgerWorkerOptions.shardName);
    for (size_t shardIndex = 0; shardIndex < this->ledgerWorkerOptions.shardCount; ++shardIndex) {
        [[maybe_unused]] const bool shardAdded = this->shardMap.addShard(
            std::string(LedgerSettings::SHARD_NAME_PREFIX) + std::to_string(shardIndex));
    }
}

LedgerWorker::~LedgerWorker()
{
    // invoke clean up procedure
    this->close();
}

bool LedgerWorker::open()
{
    // a worker is opened once
    if (this->opened) {
        return true;
    }

    // there must be a connection for every thread
    if (this->ledgerWorkerOptions.connectionCount == 0) {
        Utils::logWarning("LedgerWorker needs at least one database connection");
        return false;
    }

    // libsodium must work for the hashes and the tokens
    if (!Crypto::initialize()) {
        Utils::logWarning("LedgerWorker can not initialize libsodium");
        return false;
    }

    // a secured worker needs its session key and a hash for the unknown users
    if (this->ledgerWorkerOptions.secured) {
        if (this->ledgerWorkerOptions.sessionKey.size() != LedgerDefinitions::SESSION_KEY_SIZE) {
            Utils::logWarning("LedgerWorker needs a session key of 32 bytes");
            return false;
        }
        this->sessionTable.reset(
            new SessionTable::SessionTable(this->clock,
                                           this->ledgerWorkerOptions.sessionKey,
                                           LedgerSettings::SESSION_LIFETIME_MSEC));
        const std::vector<uint8_t> dummyBytes = Crypto::getRandomBytes(
            LedgerSettings::MINIMUM_PASSWORD_LENGTH * 2);
        if (!Crypto::hashPassword(Utils::getHexText(dummyBytes.data(), dummyBytes.size()),
                                  this->dummyPasswordHash)) {
            Utils::logWarning("LedgerWorker can not hash the dummy password");
            return false;
        }
    }

    // open the connections one after the other, the first one creates the schema
    for (size_t connectionIndex = 0; connectionIndex < this->ledgerWorkerOptions.connectionCount;
         ++connectionIndex) {
        this->databases.emplace_back(
            new LedgerDatabase::LedgerDatabase(this->ledgerWorkerOptions.databasePath,
                                               this->ledgerWorkerOptions.shardName,
                                               this->ledgerWorkerOptions.synchronousType,
                                               this->ledgerWorkerOptions.maximumPageCount));
        LedgerDatabase::LedgerDatabase &ledgerDatabase = *this->databases.back();
        if (ledgerDatabase.open() != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            // warn the user
            const std::string warningMessage = "LedgerWorker can not open the database "
                                               + this->ledgerWorkerOptions.databasePath;
            Utils::logWarning(warningMessage);
            this->close();
            return false;
        }
        this->idempotencyTables[&ledgerDatabase].reset(
            new IdempotencyTable::IdempotencyTable(ledgerDatabase,
                                                   LedgerSettings::IDEMPOTENCY_RETENTION_MSEC));
        this->freeDatabases.push_back(&ledgerDatabase);
    }
    this->opened = true;

    // worker opened successfully
    return true;
}

void LedgerWorker::close()
{
    // the stored responses refer to their connections, so they go first
    this->opened = false;
    this->idempotencyTables.clear();
    const std::lock_guard<std::mutex> locker(this->poolMutex);
    this->freeDatabases.clear();
    std::for_each(this->databases.begin(),
                  this->databases.end(),
                  [](const std::unique_ptr<LedgerDatabase::LedgerDatabase> &ledgerDatabase) {
                      ledgerDatabase->close();
                  });
    this->databases.clear();
}

Definitions::MessageStatusType LedgerWorker::onReceivedRequest(
    const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response)
{
    // keep track of the requests
    ++this->requestCount;

    // a closed worker can not answer
    if (!this->opened) {
        return Definitions::MessageStatusType::BUSY;
    }

    // body must decode into a request of a known type
    LedgerRequest ledgerRequest;
    const Definitions::MessageStatusType messageStatusType = readLedgerRequest(peerRequest.envelope,
                                                                               ledgerRequest);
    if (messageStatusType == Definitions::MessageStatusType::MALFORMED_PAYLOAD) {
        ++this->malformedCount;
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        return messageStatusType;
    }

    // sent time must be inside the replay window of the wall clock, a stale request is never stored
    LedgerResponse ledgerResponse;
    if (!getSentTimeFresh(this->clock.getWallTime(), peerRequest.envelope.getSentTime())) {
        ++this->staleCount;
        setRefusal(ledgerRequest,
                   LedgerDefinitions::LedgerStatusType::STALE_REQUEST,
                   ledgerResponse);
    } else if (ledgerRequest.ledgerMessageType
               == LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST) {
        this->handleLogin(peerRequest.userId, ledgerRequest, ledgerResponse);
    } else if (getWriteType(ledgerRequest.ledgerMessageType)) {
        this->handleWrite(peerRequest.userId, ledgerRequest, ledgerResponse);
    } else if (ledgerRequest.ledgerMessageType
               == LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST) {
        this->handleAuditRange(peerRequest.userId, ledgerRequest, ledgerResponse);
    } else {
        this->handleRead(peerRequest.userId, ledgerRequest, ledgerResponse);
    }

    // a refusal that has no body yet is filled in the response type of the request
    if (ledgerResponse.body.empty()) {
        setRefusal(ledgerRequest, ledgerResponse.ledgerStatusType, ledgerResponse);
    }

    // answer with the request id of the request
    const Envelope::Envelope envelope(ledgerResponse.messageType,
                                      peerRequest.envelope.getRequestId(),
                                      this->clock.getWallTime(),
                                      ledgerResponse.body);
    if (!envelope.getValid()) {
        return envelope.getMessageStatusType();
    }
    response = envelope.getBytes();

    // request answered successfully
    return Definitions::MessageStatusType::DECODED;
}

void LedgerWorker::maintain()
{
    // a closed worker has nothing to maintain
    if (!this->opened) {
        return;
    }

    // decide under the lock which jobs are due
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    bool probeDue = false;
    bool pruneDue = false;
    {
        const std::lock_guard<std::mutex> locker(this->maintenanceMutex);
        if (this->storageFull
            && currentTime - this->lastProbeTime >= LedgerSettings::STORAGE_PROBE_PERIOD_MSEC) {
            probeDue = true;
            this->lastProbeTime = currentTime;
        }
        if (currentTime - this->lastMaintenanceTime >= LedgerSettings::MAINTENANCE_PERIOD_MSEC) {
            pruneDue = true;
            this->lastMaintenanceTime = currentTime;
        }
    }

    // a full database learns here that it takes writes again
    if (probeDue) {
        LedgerDatabase::LedgerDatabase &ledgerDatabase = this->acquireDatabase();
        const LedgerDatabase::DatabaseStatusType databaseStatusType = ledgerDatabase.probeWrite();
        this->releaseDatabase(ledgerDatabase);
        if (databaseStatusType == LedgerDatabase::DatabaseStatusType::SUCCEEDED
            && this->storageFull.exchange(false)) {
            // notify the user
            Utils::logDebug("LedgerWorker takes writes again");
        }
    }

    // old stored responses and old failed logins go
    if (pruneDue) {
        if (this->sessionTable != nullptr) {
            this->sessionTable->prune();
        }
        LedgerDatabase::LedgerDatabase &ledgerDatabase = this->acquireDatabase();
        uint64_t prunedCount = 0;
        const bool pruned = this->idempotencyTables.at(&ledgerDatabase)
                                ->prune(this->clock.getWallTime(), prunedCount);
        this->releaseDatabase(ledgerDatabase);
        if (pruned && prunedCount > 0) {
            // notify the user
            const std::string debugMessage = "LedgerWorker pruned " + std::to_string(prunedCount)
                                             + " stored responses";
            Utils::logDebug(debugMessage);
        }
    }
}

std::string LedgerWorker::getShardName() const
{
    // expose the name
    return this->ledgerWorkerOptions.shardName;
}

uint64_t LedgerWorker::getRequestCount() const
{
    // expose the counter
    return this->requestCount;
}

uint64_t LedgerWorker::getPostedCount() const
{
    // expose the counter
    return this->postedCount;
}

uint64_t LedgerWorker::getReplayedCount() const
{
    // expose the counter
    return this->replayedCount;
}

uint64_t LedgerWorker::getStaleCount() const
{
    // expose the counter
    return this->staleCount;
}

uint64_t LedgerWorker::getUnauthorisedCount() const
{
    // expose the counter
    return this->unauthorisedCount;
}

uint64_t LedgerWorker::getMalformedCount() const
{
    // expose the counter
    return this->malformedCount;
}

bool LedgerWorker::getStorageFull() const
{
    // expose the flag
    return this->storageFull;
}

LedgerDefinitions::LedgerRoleType LedgerWorker::getRoleType(const std::string &userId) const
{
    // a user id that the allow-list does not name has no role
    const std::map<std::string, LedgerDefinitions::LedgerRoleType>::const_iterator iterator
        = this->ledgerWorkerOptions.roles.find(userId);
    if (iterator == this->ledgerWorkerOptions.roles.cend()) {
        return LedgerDefinitions::LedgerRoleType::UNKNOWN;
    }

    // expose the role
    return iterator->second;
}

LedgerDefinitions::LedgerStatusType LedgerWorker::authorise(const std::string &userId,
                                                            const LedgerRequest &ledgerRequest,
                                                            const bool checkSession,
                                                            std::string &sessionUserName)
{
    // the lab mode allows everything
    if (!this->ledgerWorkerOptions.secured) {
        return LedgerDefinitions::LedgerStatusType::ACCEPTED;
    }

    // role of the ZAP user id must be the role that the request needs
    if (this->getRoleType(userId) != getRequiredRoleType(ledgerRequest.ledgerMessageType)) {
        ++this->unauthorisedCount;
        return LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED;
    }

    // a request without a session needs nothing more
    if (!checkSession || !getSessionType(ledgerRequest.ledgerMessageType)) {
        return LedgerDefinitions::LedgerStatusType::ACCEPTED;
    }

    // token must belong to this connection and must be alive
    const std::vector<uint8_t> binding(userId.cbegin(), userId.cend());
    const LedgerDefinitions::LedgerStatusType ledgerStatusType
        = this->sessionTable->verify(ledgerRequest.token, binding, sessionUserName);
    if (ledgerStatusType != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        ++this->unauthorisedCount;
    }

    // expose the status
    return ledgerStatusType;
}

void LedgerWorker::handleLogin(const std::string &userId,
                               const LedgerRequest &ledgerRequest,
                               LedgerResponse &ledgerResponse)
{
    // the role must fit
    std::string sessionUserName;
    ledgerResponse.ledgerStatusType = this->authorise(userId, ledgerRequest, false, sessionUserName);
    if (ledgerResponse.ledgerStatusType != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return;
    }

    // the lab mode has no sessions, its clients log in without a token
    ledgerResponse.messageType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE);
    if (!this->ledgerWorkerOptions.secured) {
        ledgerResponse.body
            = LedgerMessages::LoginResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                            std::vector<uint8_t>(),
                                            std::chrono::milliseconds::zero())
                  .getBytes();
        return;
    }

    // a locked user is refused before any hash is computed
    ledgerResponse.ledgerStatusType = this->sessionTable->checkLogin(ledgerRequest.userName);
    if (ledgerResponse.ledgerStatusType != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return;
    }

    // the stored hash is read on a connection that goes back before the hash is computed
    const bool nameFits = !ledgerRequest.userName.empty()
                          && ledgerRequest.userName.size()
                                 <= LedgerSettings::MAXIMUM_USER_NAME_LENGTH;
    std::string passwordHash;
    bool userFound = false;
    if (nameFits) {
        LedgerDatabase::LedgerDatabase &ledgerDatabase = this->acquireDatabase();
        const LedgerDatabase::DatabaseStatusType databaseStatusType
            = ledgerDatabase.getPasswordHash(ledgerRequest.userName, passwordHash);
        this->releaseDatabase(ledgerDatabase);
        userFound = databaseStatusType == LedgerDatabase::DatabaseStatusType::SUCCEEDED;
        if (!userFound && databaseStatusType != LedgerDatabase::DatabaseStatusType::NOT_FOUND) {
            ledgerResponse.ledgerStatusType = this->getFailedStatus(databaseStatusType);
            return;
        }
    }

    // an unknown user is verified against a dummy hash, so the time does not tell who exists
    const bool passwordFits = ledgerRequest.password.size()
                              <= LedgerSettings::MAXIMUM_PASSWORD_LENGTH;
    const bool hashMatches = Crypto::getPasswordValid(userFound ? passwordHash
                                                                : this->dummyPasswordHash,
                                                      passwordFits ? ledgerRequest.password
                                                                   : std::string());
    const bool passwordValid = userFound && passwordFits && hashMatches;

    // a name that is too long is refused without a place in the lockout table
    if (!nameFits) {
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_CREDENTIALS;
        return;
    }

    // the token is bound to the ZAP user id of the connection
    std::vector<uint8_t> token;
    std::chrono::milliseconds expiryTime = std::chrono::milliseconds::zero();
    const std::vector<uint8_t> binding(userId.cbegin(), userId.cend());
    ledgerResponse.ledgerStatusType = this->sessionTable->completeLogin(ledgerRequest.userName,
                                                                        passwordValid,
                                                                        binding,
                                                                        token,
                                                                        expiryTime);
    if (ledgerResponse.ledgerStatusType == LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        ledgerResponse.body = LedgerMessages::LoginResponse(ledgerResponse.ledgerStatusType,
                                                            token,
                                                            expiryTime)
                                  .getBytes();
    }
}

void LedgerWorker::handleWrite(const std::string &userId,
                               const LedgerRequest &ledgerRequest,
                               LedgerResponse &ledgerResponse)
{
    // the role must fit
    std::string sessionUserName;
    ledgerResponse.ledgerStatusType = this->authorise(userId, ledgerRequest, false, sessionUserName);
    if (ledgerResponse.ledgerStatusType != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return;
    }

    // a full database takes no write, SQLite is not touched
    if (this->storageFull) {
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::STORAGE_FULL;
        return;
    }

    // take a connection and open the write transaction
    LedgerDatabase::LedgerDatabase &ledgerDatabase = this->acquireDatabase();
    IdempotencyTable::IdempotencyTable &idempotencyTable = *this->idempotencyTables.at(
        &ledgerDatabase);
    const LedgerDatabase::DatabaseStatusType beginStatusType = ledgerDatabase.beginTransaction();
    if (beginStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        ledgerResponse.ledgerStatusType = this->getFailedStatus(beginStatusType);
        this->releaseDatabase(ledgerDatabase);
        return;
    }

    // everything else runs inside the transaction
    const bool commit = this->runWrite(ledgerDatabase,
                                       idempotencyTable,
                                       userId,
                                       ledgerRequest,
                                       ledgerResponse);
    if (commit) {
        const LedgerDatabase::DatabaseStatusType commitStatusType = ledgerDatabase
                                                                        .commitTransaction();
        if (commitStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            // nothing of the transaction stays
            ledgerDatabase.rollbackTransaction();
            ledgerResponse.body.clear();
            ledgerResponse.ledgerStatusType = this->getFailedStatus(commitStatusType);
        } else if (ledgerResponse.ledgerStatusType
                   == LedgerDefinitions::LedgerStatusType::ACCEPTED) {
            ++this->postedCount;
        }
    } else {
        ledgerDatabase.rollbackTransaction();
    }
    this->releaseDatabase(ledgerDatabase);
}

bool LedgerWorker::runWrite(LedgerDatabase::LedgerDatabase &ledgerDatabase,
                            IdempotencyTable::IdempotencyTable &idempotencyTable,
                            const std::string &userId,
                            const LedgerRequest &ledgerRequest,
                            LedgerResponse &ledgerResponse)
{
    // the response of every write is an entry response
    const bool secured = this->ledgerWorkerOptions.secured;
    const std::string scope = secured ? userId : std::string(LedgerDefinitions::INSECURE_SCOPE);
    const uint16_t entryMessageType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE);
    ledgerResponse.messageType = entryMessageType;

    // the same request key with the same content gets the stored response
    std::vector<uint8_t> fingerprint;
    if (!IdempotencyTable::getRequestFingerprint(LedgerDefinitions::fromLedgerMessageType(
                                                     ledgerRequest.ledgerMessageType),
                                                 ledgerRequest.contentBytes,
                                                 fingerprint)) {
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::STORAGE_FAILED;
        return false;
    }
    uint16_t storedMessageType = 0;
    std::vector<uint8_t> storedBody;
    uint64_t storedEntryId = 0;
    const IdempotencyTable::IdempotencyStatusType idempotencyStatusType = idempotencyTable.check(
        scope, ledgerRequest.requestKey, fingerprint, storedMessageType, storedBody, storedEntryId);
    AccountBook::AccountBook accountBook;
    const Money::Money zeroMoney = getRefusalMoney(ledgerRequest);
    if (idempotencyStatusType == IdempotencyTable::IdempotencyStatusType::REPLAYED) {
        ++this->replayedCount;
        ledgerResponse.messageType = storedMessageType;
        ledgerResponse.body = storedBody;
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::ACCEPTED;
        return false;
    }
    if (idempotencyStatusType == IdempotencyTable::IdempotencyStatusType::CONFLICT) {
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST;
        return false;
    }
    if (idempotencyStatusType == IdempotencyTable::IdempotencyStatusType::APPLIED) {
        // a restored database has the entry without its response, the balance is the one of now
        const LedgerDatabase::DatabaseStatusType loadStatusType
            = ledgerDatabase.loadAccounts(std::vector<std::string>({ledgerRequest.accountName}),
                                          accountBook);
        AccountBook::AccountState accountState;
        if (loadStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            ledgerResponse.ledgerStatusType = this->getFailedStatus(loadStatusType);
            return false;
        }
        const Money::Money balance = accountBook.getAccountState(ledgerRequest.accountName,
                                                                 accountState)
                                         ? Money::Money(accountState.balance,
                                                        accountState.currencyCode)
                                         : zeroMoney;
        ++this->replayedCount;
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::ACCEPTED;
        ledgerResponse.body
            = LedgerMessages::EntryResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                            storedEntryId,
                                            balance)
                  .getBytes();
        return false;
    }
    if (idempotencyStatusType != IdempotencyTable::IdempotencyStatusType::NEW) {
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::STORAGE_FAILED;
        return false;
    }

    // session must be alive and belong to this connection
    std::string sessionUserName;
    ledgerResponse.ledgerStatusType = this->authorise(userId, ledgerRequest, true, sessionUserName);
    if (ledgerResponse.ledgerStatusType != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return false;
    }

    // accounts of the request must live on this shard
    const bool placed = this->getShardOwned(ledgerRequest.accountName)
                        && this->getShardOwned(ledgerRequest.targetAccountName);
    if (!placed) {
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::WRONG_SHARD;
        return false;
    }

    // load the accounts that the operation touches
    const std::string currencyCode = ledgerRequest.amount.getCurrencyCode();
    std::vector<std::string> accountNames;
    accountNames.push_back(ledgerRequest.accountName);
    if (!ledgerRequest.targetAccountName.empty()) {
        accountNames.push_back(ledgerRequest.targetAccountName);
    }
    if (ledgerRequest.amount.getValid()) {
        accountNames.push_back(AccountBook::getExternalAccountName(currencyCode));
        accountNames.push_back(AccountBook::getClearingAccountName(currencyCode));
    }
    const bool holdType = ledgerRequest.ledgerMessageType
                              == LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST
                          || ledgerRequest.ledgerMessageType
                                 == LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST;
    LedgerDatabase::DatabaseStatusType loadStatusType = LedgerDatabase::DatabaseStatusType::SUCCEEDED;
    if (holdType) {
        loadStatusType = ledgerDatabase.loadHold(ledgerRequest.holdKey, accountBook);
        AccountBook::HoldState holdState;
        if (loadStatusType == LedgerDatabase::DatabaseStatusType::SUCCEEDED
            && accountBook.getHoldState(ledgerRequest.holdKey, holdState)) {
            loadStatusType = ledgerDatabase.loadAccounts(std::vector<std::string>(
                                                             {AccountBook::getClearingAccountName(
                                                                 holdState.currencyCode)}),
                                                         accountBook);
        } else if (loadStatusType == LedgerDatabase::DatabaseStatusType::NOT_FOUND) {
            loadStatusType = LedgerDatabase::DatabaseStatusType::SUCCEEDED;
        }
    } else {
        loadStatusType = ledgerDatabase.loadAccounts(accountNames, accountBook);
    }
    if (loadStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        ledgerResponse.ledgerStatusType = this->getFailedStatus(loadStatusType);
        return false;
    }

    // a client acts on its own accounts, a hold names the owner that the clearing service authenticated
    AccountBook::AccountState sourceState;
    const bool sourceExists = accountBook.getAccountState(ledgerRequest.accountName, sourceState);
    const bool ownerNamed = ledgerRequest.ledgerMessageType
                            == LedgerDefinitions::LedgerMessageType::HOLD_REQUEST;
    const bool ownerChecked = secured && sourceExists
                              && (getSessionType(ledgerRequest.ledgerMessageType) || ownerNamed)
                              && ledgerRequest.ledgerMessageType
                                     != LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST;
    const std::string expectedOwner = ownerNamed ? ledgerRequest.ownerName : sessionUserName;
    if (ownerChecked && sourceState.ownerName != expectedOwner) {
        ++this->unauthorisedCount;
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED;
        return false;
    }

    // the book applies the operation
    AccountBook::BookEntry bookEntry;
    LedgerDefinitions::LedgerStatusType ledgerStatusType
        = LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
    const std::string ownerName = secured ? sessionUserName : std::string();
    switch (ledgerRequest.ledgerMessageType) {
    case LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST: {
        ledgerStatusType = accountBook.openAccount(ledgerRequest.accountName,
                                                   ownerName,
                                                   ledgerRequest.amount,
                                                   bookEntry);
        break;
    }
    case LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST: {
        ledgerStatusType = accountBook.deposit(ledgerRequest.accountName,
                                               ledgerRequest.amount,
                                               bookEntry);
        break;
    }
    case LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST: {
        ledgerStatusType = accountBook.withdraw(ledgerRequest.accountName,
                                                ledgerRequest.amount,
                                                bookEntry);
        break;
    }
    case LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST: {
        ledgerStatusType = accountBook.transfer(ledgerRequest.accountName,
                                                ledgerRequest.targetAccountName,
                                                ledgerRequest.amount,
                                                bookEntry);
        break;
    }
    case LedgerDefinitions::LedgerMessageType::HOLD_REQUEST: {
        ledgerStatusType = accountBook.hold(ledgerRequest.holdKey,
                                            ledgerRequest.accountName,
                                            ledgerRequest.amount,
                                            bookEntry);
        break;
    }
    case LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST: {
        ledgerStatusType = accountBook.credit(ledgerRequest.holdKey,
                                              ledgerRequest.accountName,
                                              ledgerRequest.amount,
                                              bookEntry);
        break;
    }
    case LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST: {
        ledgerStatusType = accountBook.settle(ledgerRequest.holdKey, bookEntry);
        break;
    }
    case LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST: {
        ledgerStatusType = accountBook.release(ledgerRequest.holdKey, bookEntry);
        break;
    }
    case LedgerDefinitions::LedgerMessageType::UNKNOWN:
    default: {
        break;
    }
    }

    // an accepted operation is stored with its entry, its audit record and its response
    const std::chrono::milliseconds wallTime = this->clock.getWallTime();
    if (ledgerStatusType == LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        uint64_t entryId = 0;
        const std::string entryOwner
            = ledgerRequest.ledgerMessageType
                      == LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST
                  ? ownerName
                  : std::string();
        const LedgerDatabase::DatabaseStatusType storeStatusType = ledgerDatabase.storeEntry(
            bookEntry, accountBook, scope, ledgerRequest.requestKey, entryOwner, wallTime, entryId);
        if (storeStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
            ledgerResponse.ledgerStatusType = this->getFailedStatus(storeStatusType);
            return false;
        }
        AccountBook::AccountState entryState;
        const Money::Money balance = accountBook.getAccountState(bookEntry.accountName, entryState)
                                         ? Money::Money(entryState.balance, entryState.currencyCode)
                                         : zeroMoney;
        ledgerResponse.body
            = LedgerMessages::EntryResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                            entryId,
                                            balance)
                  .getBytes();
    } else {
        // a refusal of the book is a final answer too
        setRefusal(ledgerRequest, ledgerStatusType, ledgerResponse);
    }
    ledgerResponse.ledgerStatusType = ledgerStatusType;

    // the final response goes straight to the database in the transaction, whose status names a full disk
    LedgerDatabase::IdempotencyRecord idempotencyRecord;
    idempotencyRecord.scope = scope;
    idempotencyRecord.requestKey = ledgerRequest.requestKey;
    idempotencyRecord.fingerprint = fingerprint;
    idempotencyRecord.messageType = entryMessageType;
    idempotencyRecord.responseBody = ledgerResponse.body;
    idempotencyRecord.wallTime = wallTime;
    const LedgerDatabase::DatabaseStatusType rememberStatusType
        = ledgerDatabase.storeIdempotencyRecord(idempotencyRecord);
    if (rememberStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        ledgerResponse.body.clear();
        ledgerResponse.ledgerStatusType = this->getFailedStatus(rememberStatusType);
        return false;
    }

    // transaction must be committed
    return true;
}

void LedgerWorker::handleRead(const std::string &userId,
                              const LedgerRequest &ledgerRequest,
                              LedgerResponse &ledgerResponse)
{
    // role and session must fit
    std::string sessionUserName;
    ledgerResponse.ledgerStatusType = this->authorise(userId, ledgerRequest, true, sessionUserName);
    if (ledgerResponse.ledgerStatusType != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return;
    }

    // account must have a valid name and live on this shard
    if (!AccountBook::getAccountNameValid(ledgerRequest.accountName)) {
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME;
        return;
    }
    if (!this->getShardOwned(ledgerRequest.accountName)) {
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::WRONG_SHARD;
        return;
    }

    // read the account without a write transaction, WAL readers do not block the writer
    LedgerDatabase::LedgerDatabase &ledgerDatabase = this->acquireDatabase();
    AccountBook::AccountState accountState;
    const LedgerDatabase::DatabaseStatusType stateStatusType
        = ledgerDatabase.getAccountState(ledgerRequest.accountName, accountState);
    std::vector<AccountBook::StatementLine> statementLines;
    bool more = false;
    const bool statement = ledgerRequest.ledgerMessageType
                           == LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST;
    size_t lineCount = std::min(static_cast<size_t>(ledgerRequest.maximumLineCount),
                                LedgerSettings::MAXIMUM_STATEMENT_LINE_COUNT);
    lineCount = std::min(lineCount == 0 ? LedgerSettings::MAXIMUM_STATEMENT_LINE_COUNT : lineCount,
                         Settings::MaximumArraySize);
    LedgerDatabase::DatabaseStatusType linesStatusType
        = LedgerDatabase::DatabaseStatusType::SUCCEEDED;
    if (stateStatusType == LedgerDatabase::DatabaseStatusType::SUCCEEDED && statement) {
        linesStatusType = ledgerDatabase.getStatementLines(ledgerRequest.accountName,
                                                           ledgerRequest.afterEntryId,
                                                           lineCount,
                                                           statementLines,
                                                           more);
    }
    this->releaseDatabase(ledgerDatabase);

    // a missing account and a failed read are answered
    if (stateStatusType == LedgerDatabase::DatabaseStatusType::NOT_FOUND) {
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT;
        return;
    }
    if (stateStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        ledgerResponse.ledgerStatusType = this->getFailedStatus(stateStatusType);
        return;
    }
    if (linesStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        ledgerResponse.ledgerStatusType = this->getFailedStatus(linesStatusType);
        return;
    }

    // the owner of the account is the only reader
    if (this->ledgerWorkerOptions.secured && accountState.ownerName != sessionUserName) {
        ++this->unauthorisedCount;
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED;
        return;
    }

    // fill the response
    ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::ACCEPTED;
    if (!statement) {
        ledgerResponse.messageType = LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE);
        ledgerResponse.body
            = LedgerMessages::BalanceResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                              Money::Money(accountState.balance,
                                                           accountState.currencyCode),
                                              Money::Money(accountState.heldAmount,
                                                           accountState.currencyCode))
                  .getBytes();
        return;
    }

    // a page that does not fit the message size is cut and says that more lines follow
    ledgerResponse.messageType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE);
    const uint16_t messageType = ledgerResponse.messageType;
    const size_t fittingCount = getFittingCount(
        statementLines.size(), [&statementLines, &more, messageType](const size_t count) {
            const std::vector<AccountBook::StatementLine> page(statementLines.cbegin(),
                                                               statementLines.cbegin()
                                                                   + static_cast<std::ptrdiff_t>(
                                                                       count));
            const bool pageMore = more || count < statementLines.size();
            const LedgerMessages::StatementResponse
                pageResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED, page, pageMore);
            return getEnvelopeFitting(messageType, pageResponse.getValid(), pageResponse.getBytes());
        });
    more = more || fittingCount < statementLines.size();
    statementLines.resize(fittingCount);
    ledgerResponse.body
        = LedgerMessages::StatementResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                            statementLines,
                                            more)
              .getBytes();
}

void LedgerWorker::handleAuditRange(const std::string &userId,
                                    const LedgerRequest &ledgerRequest,
                                    LedgerResponse &ledgerResponse)
{
    // only an auditor reads the outbox
    std::string sessionUserName;
    ledgerResponse.ledgerStatusType = this->authorise(userId, ledgerRequest, false, sessionUserName);
    if (ledgerResponse.ledgerStatusType != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return;
    }

    // range must start at the first record and must not be empty
    if (ledgerRequest.firstSequence == 0
        || ledgerRequest.lastSequence < ledgerRequest.firstSequence) {
        ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
        return;
    }

    // the range is cut to the limits of the records of one answer
    const uint64_t requestedCount = ledgerRequest.lastSequence - ledgerRequest.firstSequence + 1;
    const size_t maximumCount = std::min(LedgerSettings::MAXIMUM_AUDIT_RANGE_COUNT,
                                         Settings::MaximumArraySize);
    const size_t recordCount = static_cast<size_t>(
        std::min(requestedCount, static_cast<uint64_t>(maximumCount)));

    // read the records before the head, so a commit in between can only raise the head above the records
    LedgerDatabase::LedgerDatabase &ledgerDatabase = this->acquireDatabase();
    std::vector<LedgerMessages::AuditRecord> auditRecords;
    uint64_t headSequence = 0;
    LedgerDatabase::DatabaseStatusType databaseStatusType
        = ledgerDatabase.getAuditRecords(ledgerRequest.firstSequence, recordCount, auditRecords);
    if (databaseStatusType == LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        std::vector<uint8_t> headHash;
        databaseStatusType = ledgerDatabase.getAuditHead(headSequence, headHash);
    }
    this->releaseDatabase(ledgerDatabase);
    if (databaseStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        ledgerResponse.ledgerStatusType = this->getFailedStatus(databaseStatusType);
        return;
    }

    // the records are cut until the answer fits the message size
    ledgerResponse.messageType = LedgerDefinitions::fromLedgerMessageType(
        LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE);
    const uint16_t messageType = ledgerResponse.messageType;
    const size_t fittingCount = getFittingCount(
        auditRecords.size(), [&auditRecords, messageType, headSequence](const size_t count) {
            const std::vector<LedgerMessages::AuditRecord> page(auditRecords.cbegin(),
                                                                auditRecords.cbegin()
                                                                    + static_cast<std::ptrdiff_t>(
                                                                        count));
            const LedgerMessages::AuditRangeResponse
                pageResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED, page, headSequence);
            return getEnvelopeFitting(messageType, pageResponse.getValid(), pageResponse.getBytes());
        });
    auditRecords.erase(auditRecords.begin() + static_cast<std::ptrdiff_t>(fittingCount),
                       auditRecords.end());
    ledgerResponse.ledgerStatusType = LedgerDefinitions::LedgerStatusType::ACCEPTED;
    ledgerResponse.body
        = LedgerMessages::AuditRangeResponse(LedgerDefinitions::LedgerStatusType::ACCEPTED,
                                             auditRecords,
                                             headSequence)
              .getBytes();
}

LedgerDefinitions::LedgerStatusType LedgerWorker::getFailedStatus(
    const LedgerDatabase::DatabaseStatusType databaseStatusType)
{
    // a full database turns the worker read-only until a probe succeeds
    if (databaseStatusType == LedgerDatabase::DatabaseStatusType::FULL) {
        if (!this->storageFull.exchange(true)) {
            // warn the user
            Utils::logWarning("LedgerWorker is read-only, the database is full");
        }
        const std::lock_guard<std::mutex> locker(this->maintenanceMutex);
        this->lastProbeTime = this->clock.getTime();
    }

    // expose the status
    return LedgerDatabase::getLedgerStatusType(databaseStatusType);
}

bool LedgerWorker::getShardOwned(const std::string &accountName) const
{
    // only customer accounts are placed on a shard
    if (accountName.empty() || !AccountBook::getAccountNameValid(accountName)) {
        return true;
    }

    // an empty ring places everything here
    std::string shardName;
    if (!this->shardMap.getShard(accountName, shardName)) {
        return true;
    }

    // expose whether the ring names this shard
    return shardName == this->ledgerWorkerOptions.shardName;
}

LedgerDatabase::LedgerDatabase &LedgerWorker::acquireDatabase()
{
    // wait for a free connection, the lock is never held while SQLite works
    std::unique_lock<std::mutex> locker(this->poolMutex);
    this->poolCondition.wait(locker, [this]() { return !this->freeDatabases.empty(); });
    LedgerDatabase::LedgerDatabase &ledgerDatabase = *this->freeDatabases.back();
    this->freeDatabases.pop_back();

    // expose the connection
    return ledgerDatabase;
}

void LedgerWorker::releaseDatabase(LedgerDatabase::LedgerDatabase &ledgerDatabase)
{
    // a connection goes back outside a transaction, a rollback that failed after a failed commit is tried again
    ledgerDatabase.rollbackTransaction();

    // give the connection back
    {
        const std::lock_guard<std::mutex> locker(this->poolMutex);
        this->freeDatabases.push_back(&ledgerDatabase);
    }

    // wake one waiting thread
    this->poolCondition.notify_one();
}

} // namespace netcom::LedgerWorker
