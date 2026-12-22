#ifndef NETCOM_CLEARING_SAGA_H
#define NETCOM_CLEARING_SAGA_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../include/LedgerDefinitions.h"
#include "../include/Money.h"

namespace netcom::ClearingSaga {

/*
 * Saga state type.
 */
enum class SagaStateType : uint8_t {
    UNKNOWN = 0,   // unknown saga state
    STARTED = 1,   // transfer accepted, the hold on the source shard is next
    HELD = 2,      // money of the source account is held, the credit on the target shard is next
    CREDITED = 3,  // target account is credited, the settlement on the source shard is next
    SETTLED = 4,   // held money moved to the clearing account, the transfer is done
    REVERSING = 5, // credit was refused, the release of the hold is next
    REVERSED = 6,  // hold is released, the transfer failed without moving money
    FAILED = 7,    // hold was refused, the transfer failed without moving money
};

/*
 * Saga state type to string.
 */
std::string_view fromSagaStateType(SagaStateType sagaStateType);

/*
 * String to saga state type.
 */
SagaStateType toSagaStateType(std::string_view sagaStateType);

/*
 * Saga step type.
 */
enum class SagaStepType : uint8_t {
    UNKNOWN = 0, // unknown saga step
    NONE = 1,    // saga ended, nothing is sent
    HOLD = 2,    // hold request to the source shard
    CREDIT = 3,  // credit request to the target shard
    SETTLE = 4,  // settle request to the source shard
    REVERSE = 5, // reverse request to the source shard
};

/*
 * Saga step type to string.
 */
std::string_view fromSagaStepType(SagaStepType sagaStepType);

/*
 * String to saga step type.
 */
SagaStepType toSagaStepType(std::string_view sagaStepType);

/*
 * Everything that the saga log keeps of a cross-shard transfer, one journal record per state change.
 */
struct SagaRecord
{
    uint64_t sagaId = 0;          // id of the saga in the log of the clearing service
    std::vector<uint8_t> holdKey; // key of the hold on the source shard, unique per saga
    std::string scope; // ZAP user id of the client, the idempotency scope of the transfer
    std::vector<uint8_t> requestKey;  // idempotency key of the transfer request of the client
    std::vector<uint8_t> fingerprint; // fingerprint of the transfer request of the client
    std::string ownerName;            // user that the session token of the client named
    std::string fromAccountName;      // source account
    size_t fromShardIndex = 0;        // shard of the source account
    std::string toAccountName;        // target account
    size_t toShardIndex = 0;          // shard of the target account
    Money::Money amount;              // amount of the transfer
    SagaStateType sagaStateType = SagaStateType::UNKNOWN; // state of the saga
    LedgerDefinitions::LedgerStatusType ledgerStatusType
        = LedgerDefinitions::LedgerStatusType::UNKNOWN; // outcome that the client gets, set at the end
    uint64_t entryId = 0; // id of the settle entry on the source shard
    Money::Money balance; // balance of the source account after the settlement
    std::chrono::milliseconds wallTime
        = std::chrono::milliseconds::zero(); // wall time of the last state change
};

/*
 * Get the bytes of a saga record, the payload of a SAGA_STATE journal record.
 */
[[nodiscard]] std::vector<uint8_t> getSagaRecordBytes(const SagaRecord &sagaRecord);

/*
 * Read a saga record from the payload of a SAGA_STATE journal record, false for malformed bytes.
 */
[[nodiscard]] bool readSagaRecord(const uint8_t *data, size_t size, SagaRecord &sagaRecord);

/*
 * Get the request key of a step of a saga: the first 16 bytes of BLAKE2b-256 of the hold key and the step.
 * The key is the same after a restart, so a step that is sent again is applied once by its shard.
 */
[[nodiscard]] std::vector<uint8_t> getStepRequestKey(const std::vector<uint8_t> &holdKey,
                                                     SagaStepType sagaStepType);

class ClearingSaga final
{
public:
    /*
     * State machine of one cross-shard transfer (added in L068): hold, credit, settle, or reverse after a refusal.
     * The money of the source is held before anything is credited, so no state change can create or lose money:
     * a refused hold fails the transfer, a refused credit releases the hold, a settlement always follows a credit.
     * Transient answers (BUSY, STORAGE_FULL, STORAGE_FAILED, OUTCOME_UNKNOWN) keep the state; the step is sent again.
     * The machine is pure: the clearing service logs every state change before it sends the next step.
     */
    explicit ClearingSaga(const SagaRecord &sagaRecord);
    ~ClearingSaga();

    // delete copy constructor and copy assignment operator
    ClearingSaga(const ClearingSaga &) = delete;
    ClearingSaga &operator=(const ClearingSaga &) = delete;

    // delete move constructor and move assignment operator
    ClearingSaga(ClearingSaga &&) = delete;
    ClearingSaga &operator=(ClearingSaga &&) = delete;

public:
    /*
     * Get the step that the saga sends next, NONE when it ended.
     */
    [[nodiscard]] SagaStepType getNextStepType() const;

    /*
     * Take the answer of a step and get whether the state changed, so the new record must be logged.
     * An answer of another step than the next one is ignored.
     */
    [[nodiscard]] bool onReceivedStepResult(SagaStepType sagaStepType,
                                            LedgerDefinitions::LedgerStatusType ledgerStatusType,
                                            uint64_t entryId,
                                            const Money::Money &balance,
                                            std::chrono::milliseconds wallTime);

    /*
     * Count one more attempt of the next step and get the attempts of the step so far.
     */
    [[nodiscard]] uint32_t onSentStep();

public:
    /*
     * Get the record of the saga.
     */
    [[nodiscard]] const SagaRecord &getSagaRecord() const;

    /*
     * Get whether the saga ended as SETTLED, REVERSED or FAILED.
     */
    [[nodiscard]] bool getEnded() const;

    /*
     * Get the attempts of the next step so far.
     */
    [[nodiscard]] uint32_t getAttemptCount() const;

private:
    SagaRecord sagaRecord; // record of the saga
    uint32_t attemptCount; // attempts of the next step
};

} // namespace netcom::ClearingSaga

#endif // NETCOM_CLEARING_SAGA_H
