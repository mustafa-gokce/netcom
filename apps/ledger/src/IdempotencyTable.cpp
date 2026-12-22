#include "../include/IdempotencyTable.h"

#include "../../../core/include/Utils.h"
#include "../../../security/include/Crypto.h"
#include "../include/LedgerDefinitions.h"
#include "../include/LedgerMessages.h"

namespace netcom::IdempotencyTable {

std::string_view fromIdempotencyStatusType(const IdempotencyStatusType idempotencyStatusType)
{
    switch (idempotencyStatusType) {
    case IdempotencyStatusType::NEW: {
        return {"NEW"};
    }
    case IdempotencyStatusType::REPLAYED: {
        return {"REPLAYED"};
    }
    case IdempotencyStatusType::CONFLICT: {
        return {"CONFLICT"};
    }
    case IdempotencyStatusType::APPLIED: {
        return {"APPLIED"};
    }
    case IdempotencyStatusType::FAILED: {
        return {"FAILED"};
    }
    case IdempotencyStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

IdempotencyStatusType toIdempotencyStatusType(const std::string_view idempotencyStatusType)
{
    if (idempotencyStatusType == std::string_view("NEW")) {
        return IdempotencyStatusType::NEW;
    }
    if (idempotencyStatusType == std::string_view("REPLAYED")) {
        return IdempotencyStatusType::REPLAYED;
    }
    if (idempotencyStatusType == std::string_view("CONFLICT")) {
        return IdempotencyStatusType::CONFLICT;
    }
    if (idempotencyStatusType == std::string_view("APPLIED")) {
        return IdempotencyStatusType::APPLIED;
    }
    if (idempotencyStatusType == std::string_view("FAILED")) {
        return IdempotencyStatusType::FAILED;
    }
    return IdempotencyStatusType::UNKNOWN;
}

bool getRequestFingerprint(const uint16_t messageType,
                           const std::vector<uint8_t> &contentBytes,
                           std::vector<uint8_t> &fingerprint)
{
    // hash the message type, two bytes big-endian, followed by the content
    static constexpr uint16_t byteMask = 0xFF;
    static constexpr uint16_t byteBits = 8;
    std::vector<uint8_t> input;
    input.reserve(sizeof(messageType) + contentBytes.size());
    input.push_back(static_cast<uint8_t>(messageType >> byteBits));
    input.push_back(static_cast<uint8_t>(messageType & byteMask));
    input.insert(input.end(), contentBytes.cbegin(), contentBytes.cend());
    std::vector<uint8_t> hash;
    if (!Crypto::getHash(input.data(), input.size(), hash)) {
        return false;
    }

    // fingerprint calculated successfully
    fingerprint = hash;
    return true;
}

IdempotencyTable::IdempotencyTable(LedgerDatabase::LedgerDatabase &ledgerDatabase,
                                   const std::chrono::milliseconds retention)
    : ledgerDatabase(ledgerDatabase)
    , retention(retention)
    , replayedCount(0)
    , conflictCount(0)
{}

IdempotencyTable::~IdempotencyTable() {}

IdempotencyStatusType IdempotencyTable::check(const std::string &scope,
                                              const std::vector<uint8_t> &requestKey,
                                              const std::vector<uint8_t> &fingerprint,
                                              uint16_t &messageType,
                                              std::vector<uint8_t> &responseBody,
                                              uint64_t &entryId)
{
    // scope must be named, request key and fingerprint must have the sizes of the protocol
    if (scope.empty() || requestKey.size() != LedgerDefinitions::REQUEST_KEY_SIZE
        || fingerprint.size() != LedgerDefinitions::HASH_SIZE) {
        Utils::logWarning("IdempotencyTable refuses an empty scope or a key of a wrong size");
        return IdempotencyStatusType::FAILED;
    }

    // look the request up under the scope of its client, so no other client reaches its record
    LedgerDatabase::IdempotencyRecord idempotencyRecord;
    const LedgerDatabase::DatabaseStatusType recordStatusType
        = this->ledgerDatabase.getIdempotencyRecord(scope, requestKey, idempotencyRecord);
    if (recordStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED
        && recordStatusType != LedgerDatabase::DatabaseStatusType::NOT_FOUND) {
        return IdempotencyStatusType::FAILED;
    }

    // look for the entry of the request
    uint64_t foundEntryId = 0;
    const LedgerDatabase::DatabaseStatusType entryStatusType
        = this->ledgerDatabase.getEntryIdWithRequestKey(scope, requestKey, foundEntryId);
    if (entryStatusType != LedgerDatabase::DatabaseStatusType::SUCCEEDED
        && entryStatusType != LedgerDatabase::DatabaseStatusType::NOT_FOUND) {
        return IdempotencyStatusType::FAILED;
    }

    // request without a stored response is new, or applied when a restore brought back its entry
    if (recordStatusType == LedgerDatabase::DatabaseStatusType::NOT_FOUND) {
        if (entryStatusType == LedgerDatabase::DatabaseStatusType::NOT_FOUND) {
            return IdempotencyStatusType::NEW;
        }
        messageType = 0;
        responseBody.clear();
        entryId = foundEntryId;
        return IdempotencyStatusType::APPLIED;
    }

    // other content under the same key is a conflict
    if (!Crypto::getEqual(idempotencyRecord.fingerprint, fingerprint)) {
        ++this->conflictCount;
        return IdempotencyStatusType::CONFLICT;
    }

    // same content gets the stored response
    ++this->replayedCount;
    messageType = idempotencyRecord.messageType;
    responseBody = idempotencyRecord.responseBody;
    entryId = foundEntryId;
    return IdempotencyStatusType::REPLAYED;
}

bool IdempotencyTable::remember(const std::string &scope,
                                const std::vector<uint8_t> &requestKey,
                                const std::vector<uint8_t> &fingerprint,
                                const uint16_t messageType,
                                const std::vector<uint8_t> &responseBody,
                                const std::chrono::milliseconds wallTime)
{
    // scope must be named, request key and fingerprint must have the sizes of the protocol
    if (scope.empty() || requestKey.size() != LedgerDefinitions::REQUEST_KEY_SIZE
        || fingerprint.size() != LedgerDefinitions::HASH_SIZE) {
        Utils::logWarning("IdempotencyTable refuses an empty scope or a key of a wrong size");
        return false;
    }

    // an entry response must decode, a transient one is not final and its retry must run again
    if (messageType
        == LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE)) {
        const LedgerMessages::EntryResponse entryResponse(responseBody.data(), responseBody.size());
        if (!entryResponse.getValid()) {
            Utils::logWarning("IdempotencyTable refuses an entry response that does not decode");
            return false;
        }
        if (LedgerDefinitions::getStatusTransient(entryResponse.getLedgerStatusType())) {
            return true;
        }
    }

    // store the response inside the open transaction of the request
    LedgerDatabase::IdempotencyRecord idempotencyRecord;
    idempotencyRecord.scope = scope;
    idempotencyRecord.requestKey = requestKey;
    idempotencyRecord.fingerprint = fingerprint;
    idempotencyRecord.messageType = messageType;
    idempotencyRecord.responseBody = responseBody;
    idempotencyRecord.wallTime = wallTime;
    if (this->ledgerDatabase.storeIdempotencyRecord(idempotencyRecord)
        != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        return false;
    }

    // response remembered successfully
    return true;
}

bool IdempotencyTable::prune(const std::chrono::milliseconds currentWallTime, uint64_t &prunedCount)
{
    // delete the responses that are older than the retention
    uint64_t deletedCount = 0;
    if (this->ledgerDatabase.deleteIdempotencyRecords(currentWallTime - this->retention,
                                                      deletedCount)
        != LedgerDatabase::DatabaseStatusType::SUCCEEDED) {
        return false;
    }

    // expose the number of pruned responses
    prunedCount = deletedCount;
    return true;
}

std::chrono::milliseconds IdempotencyTable::getRetention() const
{
    // expose the retention
    return this->retention;
}

uint64_t IdempotencyTable::getReplayedCount() const
{
    // expose the counter
    return this->replayedCount;
}

uint64_t IdempotencyTable::getConflictCount() const
{
    // expose the counter
    return this->conflictCount;
}

} // namespace netcom::IdempotencyTable
