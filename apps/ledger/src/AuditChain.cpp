#include "../include/AuditChain.h"

#include "../../../security/include/Crypto.h"
#include "../include/LedgerDefinitions.h"

namespace netcom::AuditChain {

std::string_view fromChainStatusType(const ChainStatusType chainStatusType)
{
    switch (chainStatusType) {
    case ChainStatusType::VALID: {
        return {"VALID"};
    }
    case ChainStatusType::DUPLICATE: {
        return {"DUPLICATE"};
    }
    case ChainStatusType::GAP: {
        return {"GAP"};
    }
    case ChainStatusType::BROKEN_HASH: {
        return {"BROKEN_HASH"};
    }
    case ChainStatusType::MALFORMED: {
        return {"MALFORMED"};
    }
    case ChainStatusType::WRONG_SHARD: {
        return {"WRONG_SHARD"};
    }
    case ChainStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

ChainStatusType toChainStatusType(const std::string_view chainStatusType)
{
    if (chainStatusType == std::string_view("VALID")) {
        return ChainStatusType::VALID;
    }
    if (chainStatusType == std::string_view("DUPLICATE")) {
        return ChainStatusType::DUPLICATE;
    }
    if (chainStatusType == std::string_view("GAP")) {
        return ChainStatusType::GAP;
    }
    if (chainStatusType == std::string_view("BROKEN_HASH")) {
        return ChainStatusType::BROKEN_HASH;
    }
    if (chainStatusType == std::string_view("MALFORMED")) {
        return ChainStatusType::MALFORMED;
    }
    if (chainStatusType == std::string_view("WRONG_SHARD")) {
        return ChainStatusType::WRONG_SHARD;
    }
    return ChainStatusType::UNKNOWN;
}

std::vector<uint8_t> getGenesisHash()
{
    // expose the zero bytes before the first record
    return std::vector<uint8_t>(LedgerDefinitions::HASH_SIZE, 0);
}

bool getNextHash(const std::vector<uint8_t> &previousHash,
                 const std::vector<uint8_t> &entryBytes,
                 std::vector<uint8_t> &recordHash)
{
    // previous hash must have the size of a hash
    if (previousHash.size() != LedgerDefinitions::HASH_SIZE) {
        return false;
    }

    // entry bytes must exist
    if (entryBytes.empty()) {
        return false;
    }

    // hash the previous hash followed by the entry bytes
    std::vector<uint8_t> input(previousHash);
    input.insert(input.end(), entryBytes.cbegin(), entryBytes.cend());
    std::vector<uint8_t> hash;
    if (!Crypto::getHash(input.data(), input.size(), hash)) {
        return false;
    }

    // record hash calculated successfully
    recordHash = hash;
    return true;
}

AuditChain::AuditChain(const std::string &shardName)
    : shardName(shardName)
    , headSequence(0)
    , headHash(getGenesisHash())
{}

AuditChain::~AuditChain() {}

ChainStatusType AuditChain::verify(const LedgerMessages::AuditRecord &auditRecord)
{
    // record and its hash must be valid
    if (!auditRecord.getValid()
        || auditRecord.getRecordHash().size() != LedgerDefinitions::HASH_SIZE) {
        return ChainStatusType::MALFORMED;
    }

    // entry must decode and count from sequence 1
    const std::vector<uint8_t> &entryBytes = auditRecord.getEntryBytes();
    const LedgerMessages::AuditEntry auditEntry(entryBytes.data(), entryBytes.size());
    if (!auditEntry.getValid() || auditEntry.getSequence() == 0) {
        return ChainStatusType::MALFORMED;
    }

    // entry must belong to the shard of the chain
    if (auditEntry.getShardName() != this->shardName) {
        return ChainStatusType::WRONG_SHARD;
    }

    // records between the head and the record are missing
    const uint64_t sequence = auditEntry.getSequence();
    if (sequence > this->headSequence + 1) {
        return ChainStatusType::GAP;
    }

    // record at the head must be the one that was seen, an older one changes nothing and is dropped
    if (sequence <= this->headSequence) {
        const bool sameRecord = sequence < this->headSequence
                                || Crypto::getEqual(auditRecord.getRecordHash(), this->headHash);
        return sameRecord ? ChainStatusType::DUPLICATE : ChainStatusType::BROKEN_HASH;
    }

    // hash must chain to the head
    std::vector<uint8_t> expectedHash;
    if (!getNextHash(this->headHash, entryBytes, expectedHash)
        || !Crypto::getEqual(expectedHash, auditRecord.getRecordHash())) {
        return ChainStatusType::BROKEN_HASH;
    }

    // move the head on
    this->headSequence = sequence;
    this->headHash = expectedHash;

    // record verified successfully
    return ChainStatusType::VALID;
}

bool AuditChain::seal(const LedgerMessages::AuditEntry &auditEntry,
                      LedgerMessages::AuditRecord &auditRecord)
{
    // entry must be valid and belong to the shard of the chain
    if (!auditEntry.getValid() || auditEntry.getShardName() != this->shardName) {
        return false;
    }

    // entry must be the next one of the chain
    if (auditEntry.getSequence() != this->headSequence + 1) {
        return false;
    }

    // chain the hash to the head
    std::vector<uint8_t> recordHash;
    if (!getNextHash(this->headHash, auditEntry.getBytes(), recordHash)) {
        return false;
    }

    // seal the record and move the head on
    auditRecord = LedgerMessages::AuditRecord(auditEntry.getBytes(), recordHash);
    this->headSequence = auditEntry.getSequence();
    this->headHash = recordHash;

    // entry sealed successfully
    return true;
}

void AuditChain::reset(const uint64_t headSequence, const std::vector<uint8_t> &headHash)
{
    // start at the head, an empty chain has the genesis hash
    this->headSequence = headSequence;
    this->headHash = headHash;
    if (headSequence == 0) {
        this->headHash = getGenesisHash();
    }
}

std::string AuditChain::getShardName() const
{
    // expose the shard name
    return this->shardName;
}

uint64_t AuditChain::getHeadSequence() const
{
    // expose the sequence of the head
    return this->headSequence;
}

const std::vector<uint8_t> &AuditChain::getHeadHash() const
{
    // expose the hash of the head
    return this->headHash;
}

} // namespace netcom::AuditChain
