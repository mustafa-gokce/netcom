#ifndef NETCOM_IDEMPOTENCY_TABLE_H
#define NETCOM_IDEMPOTENCY_TABLE_H

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../include/LedgerDatabase.h"

namespace netcom::IdempotencyTable {

/*
 * Idempotency status type.
 */
enum class IdempotencyStatusType : uint8_t {
    UNKNOWN = 0,  // unknown idempotency status
    NEW = 1,      // request was not seen, it runs and its response is remembered
    REPLAYED = 2, // request was seen with the same content, its stored response is the answer
    CONFLICT = 3, // request key was seen with other content, the answer is DUPLICATE_REQUEST
    APPLIED = 4,  // request posted an entry, its stored response expired or a restore lost it
    FAILED = 5,   // database failed, the request is answered with a transient status
};

/*
 * Idempotency status type to string.
 */
std::string_view fromIdempotencyStatusType(IdempotencyStatusType idempotencyStatusType);

/*
 * String to idempotency status type.
 */
IdempotencyStatusType toIdempotencyStatusType(std::string_view idempotencyStatusType);

/*
 * Get the fingerprint of a request: BLAKE2b-256 of the message type (two bytes, big-endian) and the content bytes.
 * The content leaves the session token out, so a retry after a new login is still the same request.
 */
[[nodiscard]] bool getRequestFingerprint(uint16_t messageType,
                                         const std::vector<uint8_t> &contentBytes,
                                         std::vector<uint8_t> &fingerprint);

class IdempotencyTable final
{
public:
    /*
     * Stored responses of the mutating requests, keyed by scope and request key (added in L063).
     * The scope is the ZAP user id of the client, so two clients never share a key space.
     * Every check and remember runs inside the transaction of the request, so entry and response commit together.
     * Only final answers are remembered: business refusals are, transient ones such as BUSY or STORAGE_FULL are not.
     * Stored responses older than the retention are pruned; the retention is longer than the replay window.
     */
    explicit IdempotencyTable(LedgerDatabase::LedgerDatabase &ledgerDatabase,
                              std::chrono::milliseconds retention);
    ~IdempotencyTable();

    // delete copy constructor and copy assignment operator
    IdempotencyTable(const IdempotencyTable &) = delete;
    IdempotencyTable &operator=(const IdempotencyTable &) = delete;

    // delete move constructor and move assignment operator
    IdempotencyTable(IdempotencyTable &&) = delete;
    IdempotencyTable &operator=(IdempotencyTable &&) = delete;

public:
    /*
     * Check a request against the stored responses and get the stored response of a REPLAYED request.
     * An entry that a restore brought back without its response gives APPLIED with its entry id.
     */
    [[nodiscard]] IdempotencyStatusType check(const std::string &scope,
                                              const std::vector<uint8_t> &requestKey,
                                              const std::vector<uint8_t> &fingerprint,
                                              uint16_t &messageType,
                                              std::vector<uint8_t> &responseBody,
                                              uint64_t &entryId);

    /*
     * Remember the final response of a request inside the open transaction.
     */
    [[nodiscard]] bool remember(const std::string &scope,
                                const std::vector<uint8_t> &requestKey,
                                const std::vector<uint8_t> &fingerprint,
                                uint16_t messageType,
                                const std::vector<uint8_t> &responseBody,
                                std::chrono::milliseconds wallTime);

    /*
     * Delete the stored responses older than the retention and get their number.
     */
    [[nodiscard]] bool prune(std::chrono::milliseconds currentWallTime, uint64_t &prunedCount);

public:
    /*
     * Get the retention of a stored response.
     */
    [[nodiscard]] std::chrono::milliseconds getRetention() const;

    /*
     * Get the number of requests that were answered from a stored response.
     */
    [[nodiscard]] uint64_t getReplayedCount() const;

    /*
     * Get the number of requests whose key was used before with other content.
     */
    [[nodiscard]] uint64_t getConflictCount() const;

private:
    LedgerDatabase::LedgerDatabase &ledgerDatabase; // reference for ledger database
    const std::chrono::milliseconds retention;      // retention of a stored response
    uint64_t replayedCount;                         // requests answered from a stored response
    uint64_t conflictCount;                         // requests with a reused key and other content
};

} // namespace netcom::IdempotencyTable

#endif // NETCOM_IDEMPOTENCY_TABLE_H
