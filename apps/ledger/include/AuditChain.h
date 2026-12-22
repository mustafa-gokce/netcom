#ifndef NETCOM_AUDIT_CHAIN_H
#define NETCOM_AUDIT_CHAIN_H

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../include/LedgerMessages.h"

namespace netcom::AuditChain {

/*
 * Chain status type.
 */
enum class ChainStatusType : uint8_t {
    UNKNOWN = 0,     // unknown chain status
    VALID = 1,       // record follows the head and its hash is right, the head moved on
    DUPLICATE = 2,   // record is older than the head, or the head itself, nothing changed
    GAP = 3,         // record is newer than the next sequence, the records between are missing
    BROKEN_HASH = 4, // record hash does not chain to the head, or a seen record changed
    MALFORMED = 5,   // record or its entry does not decode
    WRONG_SHARD = 6, // entry belongs to another shard than the chain
};

/*
 * Chain status type to string.
 */
std::string_view fromChainStatusType(ChainStatusType chainStatusType);

/*
 * String to chain status type.
 */
ChainStatusType toChainStatusType(std::string_view chainStatusType);

/*
 * Get the hash before the first record of a chain, 32 zero bytes.
 */
[[nodiscard]] std::vector<uint8_t> getGenesisHash();

/*
 * Get the hash of a record: BLAKE2b-256 of the hash of the record before followed by the entry bytes.
 */
[[nodiscard]] bool getNextHash(const std::vector<uint8_t> &previousHash,
                               const std::vector<uint8_t> &entryBytes,
                               std::vector<uint8_t> &recordHash);

class AuditChain final
{
public:
    /*
     * Verifier of the audit hash chain of one shard (added in L066).
     * Each record carries the BLAKE2b-256 of the hash before it and its entry bytes.
     * A changed, dropped or reordered record therefore breaks every hash after it.
     * The sequences of a shard count from 1 without gaps.
     * The chain starts empty or at a head that a store or a database gave.
     */
    explicit AuditChain(const std::string &shardName);
    ~AuditChain();

    // delete copy constructor and copy assignment operator
    AuditChain(const AuditChain &) = delete;
    AuditChain &operator=(const AuditChain &) = delete;

    // delete move constructor and move assignment operator
    AuditChain(AuditChain &&) = delete;
    AuditChain &operator=(AuditChain &&) = delete;

public:
    /*
     * Verify a record against the head and move the head on when it is VALID.
     * A record at the head sequence must carry the head hash, an older record is not compared and is DUPLICATE.
     */
    [[nodiscard]] ChainStatusType verify(const LedgerMessages::AuditRecord &auditRecord);

    /*
     * Seal an entry as the next record of the chain and move the head on, false when the entry does not belong here.
     */
    [[nodiscard]] bool seal(const LedgerMessages::AuditEntry &auditEntry,
                            LedgerMessages::AuditRecord &auditRecord);

    /*
     * Start again at a head, an empty chain is sequence 0 with the genesis hash.
     */
    void reset(uint64_t headSequence, const std::vector<uint8_t> &headHash);

public:
    /*
     * Get the name of the shard of the chain.
     */
    [[nodiscard]] std::string getShardName() const;

    /*
     * Get the sequence of the newest verified record, 0 for an empty chain.
     */
    [[nodiscard]] uint64_t getHeadSequence() const;

    /*
     * Get the hash of the newest verified record, the genesis hash for an empty chain.
     */
    [[nodiscard]] const std::vector<uint8_t> &getHeadHash() const;

private:
    const std::string shardName;   // shard of the chain
    uint64_t headSequence;         // sequence of the newest verified record
    std::vector<uint8_t> headHash; // hash of the newest verified record
};

} // namespace netcom::AuditChain

#endif // NETCOM_AUDIT_CHAIN_H
