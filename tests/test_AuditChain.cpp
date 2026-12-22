#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/AccountBook.h"
#include "../apps/ledger/include/AuditChain.h"
#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/LedgerMessages.h"
#include "../security/include/Crypto.h"

using namespace netcom;

class TestAuditChain
{
public:
    /*
     * Audit chain test fixture.
     */
    TestAuditChain()
        : sealer("shard-0")
        , verifier("shard-0")
    {}
    ~TestAuditChain() = default;

    /*
     * Get the audit entry of a deposit with a sequence and an amount.
     */
    [[nodiscard]] static LedgerMessages::AuditEntry getEntry(const std::string &shardName,
                                                             const uint64_t sequence,
                                                             const int64_t amount)
    {
        // a deposit to alice from the external account
        AccountBook::BookEntry bookEntry;
        bookEntry.entryKindType = LedgerDefinitions::EntryKindType::DEPOSIT;
        bookEntry.accountName = "alice";
        bookEntry.currencyCode = "EUR";
        bookEntry.amount = amount;
        AccountBook::Posting debit;
        debit.accountName = "@external:EUR";
        debit.amount = -amount;
        AccountBook::Posting credit;
        credit.accountName = "alice";
        credit.amount = amount;
        bookEntry.postings = {debit, credit};

        // the entry id follows the sequence, the request key carries it in every byte
        return LedgerMessages::AuditEntry(shardName,
                                          sequence,
                                          sequence,
                                          bookEntry,
                                          std::chrono::milliseconds(
                                              1000 + static_cast<int64_t>(sequence)),
                                          std::string("client"),
                                          std::vector<uint8_t>(LedgerDefinitions::REQUEST_KEY_SIZE,
                                                               static_cast<uint8_t>(sequence)),
                                          "");
    }

    /*
     * Seal a number of deposits with the sealing chain of the fixture and get the records.
     */
    [[nodiscard]] std::vector<LedgerMessages::AuditRecord> sealRecords(const size_t count)
    {
        // seal deposits of rising amounts from sequence one on
        std::vector<LedgerMessages::AuditRecord> records;
        const std::vector<uint8_t> emptyBytes;
        for (size_t index = 0; index < count; ++index) {
            LedgerMessages::AuditRecord record(emptyBytes, emptyBytes);
            REQUIRE(sealer.seal(getEntry("shard-0", index + 1, static_cast<int64_t>(index) + 10),
                                record));
            records.push_back(record);
        }
        return records;
    }

    // delete copy and move operators
    TestAuditChain(const TestAuditChain &other) = delete;
    TestAuditChain &operator=(const TestAuditChain &other) = delete;
    TestAuditChain(TestAuditChain &&other) noexcept = delete;
    TestAuditChain &operator=(TestAuditChain &&other) noexcept = delete;

protected:
    AuditChain::AuditChain sealer;   // chain of the writer
    AuditChain::AuditChain verifier; // chain of a reader
};

TEST_CASE_METHOD(TestAuditChain,
                 "Chain status type can be converted to string",
                 "[AuditChain][fromChainStatusType]")
{
    // check every value by its name
    REQUIRE(AuditChain::fromChainStatusType(AuditChain::ChainStatusType::UNKNOWN) == "UNKNOWN");
    REQUIRE(AuditChain::fromChainStatusType(AuditChain::ChainStatusType::VALID) == "VALID");
    REQUIRE(AuditChain::fromChainStatusType(AuditChain::ChainStatusType::DUPLICATE) == "DUPLICATE");
    REQUIRE(AuditChain::fromChainStatusType(AuditChain::ChainStatusType::GAP) == "GAP");
    REQUIRE(AuditChain::fromChainStatusType(AuditChain::ChainStatusType::BROKEN_HASH)
            == "BROKEN_HASH");
    REQUIRE(AuditChain::fromChainStatusType(AuditChain::ChainStatusType::MALFORMED) == "MALFORMED");
    REQUIRE(AuditChain::fromChainStatusType(AuditChain::ChainStatusType::WRONG_SHARD)
            == "WRONG_SHARD");

    // check a value outside the enum
    REQUIRE(AuditChain::fromChainStatusType(static_cast<AuditChain::ChainStatusType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestAuditChain,
                 "Chain status type can be converted from string",
                 "[AuditChain][toChainStatusType]")
{
    // check every name
    REQUIRE(AuditChain::toChainStatusType("UNKNOWN") == AuditChain::ChainStatusType::UNKNOWN);
    REQUIRE(AuditChain::toChainStatusType("VALID") == AuditChain::ChainStatusType::VALID);
    REQUIRE(AuditChain::toChainStatusType("DUPLICATE") == AuditChain::ChainStatusType::DUPLICATE);
    REQUIRE(AuditChain::toChainStatusType("GAP") == AuditChain::ChainStatusType::GAP);
    REQUIRE(AuditChain::toChainStatusType("BROKEN_HASH")
            == AuditChain::ChainStatusType::BROKEN_HASH);
    REQUIRE(AuditChain::toChainStatusType("MALFORMED") == AuditChain::ChainStatusType::MALFORMED);
    REQUIRE(AuditChain::toChainStatusType("WRONG_SHARD")
            == AuditChain::ChainStatusType::WRONG_SHARD);

    // check texts that name no value
    REQUIRE(AuditChain::toChainStatusType("LOREM_IPSUM") == AuditChain::ChainStatusType::UNKNOWN);
    REQUIRE(AuditChain::toChainStatusType("valid") == AuditChain::ChainStatusType::UNKNOWN);
    REQUIRE(AuditChain::toChainStatusType("VALID ") == AuditChain::ChainStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestAuditChain,
                 "The genesis hash is 32 zero bytes and an empty chain starts there",
                 "[AuditChain][testGenesis]")
{
    // genesis hash
    const std::vector<uint8_t> genesisHash = AuditChain::getGenesisHash();
    REQUIRE(genesisHash == std::vector<uint8_t>(32, 0));

    // empty chain
    REQUIRE(sealer.getShardName() == "shard-0");
    REQUIRE(sealer.getHeadSequence() == static_cast<uint64_t>(0));
    REQUIRE(sealer.getHeadHash() == genesisHash);
}

TEST_CASE_METHOD(TestAuditChain,
                 "The next hash is BLAKE2b-256 of the previous hash and the entry bytes",
                 "[AuditChain][testNextHash]")
{
    // expected hash is computed by hand
    const std::vector<uint8_t> previousHash(32, 0x07);
    const std::vector<uint8_t> entryBytes = {1, 2, 3};
    std::vector<uint8_t> input = previousHash;
    input.insert(input.end(), entryBytes.cbegin(), entryBytes.cend());
    std::vector<uint8_t> expected;
    REQUIRE(Crypto::getHash(input.data(), input.size(), expected));
    std::vector<uint8_t> recordHash;
    REQUIRE(AuditChain::getNextHash(previousHash, entryBytes, recordHash));
    REQUIRE(recordHash == expected);
    REQUIRE(recordHash.size() == LedgerDefinitions::HASH_SIZE);

    // changing one input changes the hash
    std::vector<uint8_t> otherHash;
    REQUIRE(AuditChain::getNextHash(std::vector<uint8_t>(32, 0x08), entryBytes, otherHash));
    REQUIRE_FALSE(otherHash == recordHash);
    REQUIRE(AuditChain::getNextHash(previousHash, std::vector<uint8_t>({1, 2, 4}), otherHash));
    REQUIRE_FALSE(otherHash == recordHash);

    // a previous hash of a wrong size and empty entry bytes are refused and leave the result alone
    std::vector<uint8_t> untouched = {5};
    REQUIRE_FALSE(AuditChain::getNextHash(std::vector<uint8_t>(31, 0), entryBytes, untouched));
    REQUIRE_FALSE(AuditChain::getNextHash(std::vector<uint8_t>(), entryBytes, untouched));
    REQUIRE_FALSE(AuditChain::getNextHash(previousHash, std::vector<uint8_t>(), untouched));
    REQUIRE(untouched == std::vector<uint8_t>({5}));
}

TEST_CASE_METHOD(TestAuditChain,
                 "Sealed records chain to each other and verify in order",
                 "[AuditChain][testSealVerify]")
{
    // seal five records
    const std::vector<LedgerMessages::AuditRecord> records = sealRecords(5);
    REQUIRE(sealer.getHeadSequence() == static_cast<uint64_t>(5));
    REQUIRE(sealer.getHeadHash() == records.back().getRecordHash());

    // each record hashes the one before it and its entry bytes
    std::vector<uint8_t> previousHash = AuditChain::getGenesisHash();
    for (size_t index = 0; index < records.size(); ++index) {
        std::vector<uint8_t> expected;
        REQUIRE(AuditChain::getNextHash(previousHash, records.at(index).getEntryBytes(), expected));
        REQUIRE(records.at(index).getRecordHash() == expected);
        previousHash = expected;
    }

    // a reader verifies the same records and ends at the same head
    for (size_t index = 0; index < records.size(); ++index) {
        CAPTURE(index);
        REQUIRE(verifier.verify(records.at(index)) == AuditChain::ChainStatusType::VALID);
        REQUIRE(verifier.getHeadSequence() == static_cast<uint64_t>(index + 1));
    }
    REQUIRE(verifier.getHeadHash() == sealer.getHeadHash());
}

TEST_CASE_METHOD(TestAuditChain,
                 "Sealing refuses an entry that does not belong to the chain",
                 "[AuditChain][testSealRefused]")
{
    // wrong shard, repeated sequence, skipped sequence, sequence zero
    const std::vector<LedgerMessages::AuditRecord> records = sealRecords(2);
    LedgerMessages::AuditRecord record(std::vector<uint8_t>({1}), std::vector<uint8_t>({2}));
    REQUIRE_FALSE(sealer.seal(getEntry("shard-1", 3, 10), record));
    REQUIRE_FALSE(sealer.seal(getEntry("shard-0", 2, 10), record));
    REQUIRE_FALSE(sealer.seal(getEntry("shard-0", 4, 10), record));
    REQUIRE_FALSE(sealer.seal(getEntry("shard-0", 0, 10), record));

    // an entry that did not decode is refused
    const LedgerMessages::AuditEntry broken(std::vector<uint8_t>({0xC1}).data(), 1);
    REQUIRE_FALSE(broken.getValid());
    REQUIRE_FALSE(sealer.seal(broken, record));

    // refusals changed neither the chain nor the record
    REQUIRE(sealer.getHeadSequence() == static_cast<uint64_t>(2));
    REQUIRE(sealer.getHeadHash() == records.back().getRecordHash());
    REQUIRE(record.getEntryBytes() == std::vector<uint8_t>({1}));
    REQUIRE(record.getRecordHash() == std::vector<uint8_t>({2}));
    REQUIRE(sealer.seal(getEntry("shard-0", 3, 10), record));
}

TEST_CASE_METHOD(TestAuditChain,
                 "A record that was seen again is a duplicate and moves nothing",
                 "[AuditChain][testDuplicate]")
{
    // three records verified
    const std::vector<LedgerMessages::AuditRecord> records = sealRecords(3);
    for (size_t index = 0; index < records.size(); ++index) {
        REQUIRE(verifier.verify(records.at(index)) == AuditChain::ChainStatusType::VALID);
    }

    // the head again and an older record are duplicates
    REQUIRE(verifier.verify(records.at(2)) == AuditChain::ChainStatusType::DUPLICATE);
    REQUIRE(verifier.verify(records.at(0)) == AuditChain::ChainStatusType::DUPLICATE);
    REQUIRE(verifier.verify(records.at(1)) == AuditChain::ChainStatusType::DUPLICATE);
    REQUIRE(verifier.getHeadSequence() == static_cast<uint64_t>(3));
    REQUIRE(verifier.getHeadHash() == records.at(2).getRecordHash());
}

TEST_CASE_METHOD(TestAuditChain, "A dropped or reordered record is a gap", "[AuditChain][testGap]")
{
    // record three comes before record two
    const std::vector<LedgerMessages::AuditRecord> records = sealRecords(4);
    REQUIRE(verifier.verify(records.at(0)) == AuditChain::ChainStatusType::VALID);
    REQUIRE(verifier.verify(records.at(2)) == AuditChain::ChainStatusType::GAP);
    REQUIRE(verifier.verify(records.at(3)) == AuditChain::ChainStatusType::GAP);
    REQUIRE(verifier.getHeadSequence() == static_cast<uint64_t>(1));

    // the missing record fills the gap and the later ones follow
    REQUIRE(verifier.verify(records.at(1)) == AuditChain::ChainStatusType::VALID);
    REQUIRE(verifier.verify(records.at(2)) == AuditChain::ChainStatusType::VALID);
    REQUIRE(verifier.verify(records.at(3)) == AuditChain::ChainStatusType::VALID);
}

TEST_CASE_METHOD(TestAuditChain,
                 "A changed record breaks its own hash and every hash after it",
                 "[AuditChain][testBrokenHash]")
{
    // record two with another amount but the hash of the original
    const std::vector<uint8_t> emptyBytes;
    const std::vector<LedgerMessages::AuditRecord> records = sealRecords(4);
    REQUIRE(verifier.verify(records.at(0)) == AuditChain::ChainStatusType::VALID);
    const LedgerMessages::AuditRecord forged(getEntry("shard-0", 2, 99).getBytes(),
                                             records.at(1).getRecordHash());
    REQUIRE(verifier.verify(forged) == AuditChain::ChainStatusType::BROKEN_HASH);
    REQUIRE(verifier.getHeadSequence() == static_cast<uint64_t>(1));

    // a hash that differs in its first byte or in its last byte is broken as well
    std::vector<uint8_t> firstByteChanged = records.at(1).getRecordHash();
    firstByteChanged.front() = static_cast<uint8_t>(firstByteChanged.front() ^ 0x01);
    std::vector<uint8_t> lastByteChanged = records.at(1).getRecordHash();
    lastByteChanged.back() = static_cast<uint8_t>(lastByteChanged.back() ^ 0x80);
    REQUIRE(verifier.verify(
                LedgerMessages::AuditRecord(records.at(1).getEntryBytes(), firstByteChanged))
            == AuditChain::ChainStatusType::BROKEN_HASH);
    REQUIRE(
        verifier.verify(LedgerMessages::AuditRecord(records.at(1).getEntryBytes(), lastByteChanged))
        == AuditChain::ChainStatusType::BROKEN_HASH);

    // a record that chains to another predecessor is broken
    LedgerMessages::AuditRecord otherChain(emptyBytes, emptyBytes);
    AuditChain::AuditChain other("shard-0");
    other.reset(1, std::vector<uint8_t>(32, 0x5A));
    REQUIRE(other.seal(getEntry("shard-0", 2, 11), otherChain));
    REQUIRE(verifier.verify(otherChain) == AuditChain::ChainStatusType::BROKEN_HASH);

    // the real records still follow, the failed ones moved nothing
    REQUIRE(verifier.verify(records.at(1)) == AuditChain::ChainStatusType::VALID);
    REQUIRE(verifier.verify(records.at(2)) == AuditChain::ChainStatusType::VALID);

    // a seen record that comes back changed is broken, not a duplicate
    const LedgerMessages::AuditRecord changedHead(records.at(2).getEntryBytes(),
                                                  records.at(1).getRecordHash());
    REQUIRE(verifier.verify(changedHead) == AuditChain::ChainStatusType::BROKEN_HASH);
    REQUIRE(verifier.getHeadSequence() == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestAuditChain,
                 "A tampered record in a long chain is found at its place",
                 "[AuditChain][testTamperedRecord]")
{
    // chain of 300 records, record 150 is replaced
    static constexpr size_t recordCount = 300;
    static constexpr size_t tamperedIndex = 149;
    std::vector<LedgerMessages::AuditRecord> records = sealRecords(recordCount);
    records[tamperedIndex]
        = LedgerMessages::AuditRecord(getEntry("shard-0", tamperedIndex + 1, 1).getBytes(),
                                      records.at(tamperedIndex).getRecordHash());

    // every record before verifies, the tampered one breaks and the ones after it cannot follow
    size_t validCount = 0;
    size_t brokenIndex = recordCount;
    for (size_t index = 0; index < records.size(); ++index) {
        const AuditChain::ChainStatusType status = verifier.verify(records.at(index));
        if (status == AuditChain::ChainStatusType::VALID) {
            ++validCount;
        } else if (brokenIndex == recordCount) {
            brokenIndex = index;
            REQUIRE(status == AuditChain::ChainStatusType::BROKEN_HASH);
        } else {
            REQUIRE(status == AuditChain::ChainStatusType::GAP);
        }
    }
    REQUIRE(validCount == tamperedIndex);
    REQUIRE(brokenIndex == tamperedIndex);
    REQUIRE(verifier.getHeadSequence() == static_cast<uint64_t>(tamperedIndex));
}

TEST_CASE_METHOD(TestAuditChain,
                 "Records of another shard or without a decodable entry are refused",
                 "[AuditChain][testMalformed]")
{
    // record of shard one on the chain of shard zero
    const std::vector<uint8_t> emptyBytes;
    AuditChain::AuditChain otherSealer("shard-1");
    LedgerMessages::AuditRecord otherRecord(emptyBytes, emptyBytes);
    REQUIRE(otherSealer.seal(getEntry("shard-1", 1, 10), otherRecord));
    REQUIRE(verifier.verify(otherRecord) == AuditChain::ChainStatusType::WRONG_SHARD);
    AuditChain::AuditChain otherVerifier("shard-1");
    REQUIRE(otherVerifier.verify(otherRecord) == AuditChain::ChainStatusType::VALID);

    // bytes that are no entry, an empty entry and a hash of a wrong size are malformed
    const std::vector<LedgerMessages::AuditRecord> records = sealRecords(1);
    const std::vector<uint8_t> hash = records.at(0).getRecordHash();
    REQUIRE(verifier.verify(LedgerMessages::AuditRecord(std::vector<uint8_t>({0xC1, 0x00}), hash))
            == AuditChain::ChainStatusType::MALFORMED);
    REQUIRE(verifier.verify(LedgerMessages::AuditRecord(std::vector<uint8_t>(), hash))
            == AuditChain::ChainStatusType::MALFORMED);
    REQUIRE(verifier.verify(LedgerMessages::AuditRecord(records.at(0).getEntryBytes(),
                                                        std::vector<uint8_t>(31, 0)))
            == AuditChain::ChainStatusType::MALFORMED);
    REQUIRE(verifier.verify(
                LedgerMessages::AuditRecord(records.at(0).getEntryBytes(), std::vector<uint8_t>()))
            == AuditChain::ChainStatusType::MALFORMED);

    // the entry bytes of the entry with the first byte changed
    std::vector<uint8_t> damaged = records.at(0).getEntryBytes();
    damaged.front() = static_cast<uint8_t>(damaged.front() ^ 0xFF);
    REQUIRE(verifier.verify(LedgerMessages::AuditRecord(damaged, hash))
            == AuditChain::ChainStatusType::MALFORMED);

    // sequence zero does not exist
    LedgerMessages::AuditRecord zeroRecord(getEntry("shard-0", 0, 10).getBytes(), hash);
    REQUIRE(verifier.verify(zeroRecord) == AuditChain::ChainStatusType::MALFORMED);

    // nothing moved and the good record still verifies
    REQUIRE(verifier.getHeadSequence() == static_cast<uint64_t>(0));
    REQUIRE(verifier.verify(records.at(0)) == AuditChain::ChainStatusType::VALID);
}

TEST_CASE_METHOD(TestAuditChain,
                 "A chain starts again at a head from a store or a database",
                 "[AuditChain][testReset]")
{
    // six records, a reader that resumes after record four
    const std::vector<LedgerMessages::AuditRecord> records = sealRecords(6);
    verifier.reset(4, records.at(3).getRecordHash());
    REQUIRE(verifier.getHeadSequence() == static_cast<uint64_t>(4));
    REQUIRE(verifier.getHeadHash() == records.at(3).getRecordHash());
    REQUIRE(verifier.verify(records.at(2)) == AuditChain::ChainStatusType::DUPLICATE);
    REQUIRE(verifier.verify(records.at(5)) == AuditChain::ChainStatusType::GAP);
    REQUIRE(verifier.verify(records.at(4)) == AuditChain::ChainStatusType::VALID);
    REQUIRE(verifier.verify(records.at(5)) == AuditChain::ChainStatusType::VALID);

    // a reset to sequence zero is the empty chain whatever hash is given
    verifier.reset(0, std::vector<uint8_t>(32, 0x77));
    REQUIRE(verifier.getHeadSequence() == static_cast<uint64_t>(0));
    REQUIRE(verifier.getHeadHash() == AuditChain::getGenesisHash());
    REQUIRE(verifier.verify(records.at(0)) == AuditChain::ChainStatusType::VALID);

    // a wrong head hash breaks the next record
    verifier.reset(1, std::vector<uint8_t>(32, 0x77));
    REQUIRE(verifier.verify(records.at(1)) == AuditChain::ChainStatusType::BROKEN_HASH);
}
