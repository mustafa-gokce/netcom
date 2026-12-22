#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>
#include <msgpack.hpp>

#include "../apps/ledger/include/FluentForward.h"
#include "../apps/ledger/include/LedgerMessages.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../core/include/Definitions.h"
#include "../message/include/Compression.h"
#include "../message/include/MessageReader.h"
#include "../security/include/Crypto.h"
#include "../tests/TestSupport.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestFluentForward
{
public:
    /*
     * Fluent forward test fixture: the two audit records of tests/test_data/fluent and the forms of them.
     * The golden files come from tools/fluent_forward_server.py, which shares no code with msgpack-c.
     */
    TestFluentForward()
        : auditEvents()
    {
        // the events of the two chained records of the golden files
        const std::array<std::string, 2> recordFiles = {"fluent/audit_record_1.msgpack",
                                                        "fluent/audit_record_2.msgpack"};
        std::for_each(recordFiles.cbegin(),
                      recordFiles.cend(),
                      [this](const std::string &recordFile) {
                          const std::vector<uint8_t> bytes = TestSupport::readTestDataFile(
                              recordFile);
                          const LedgerMessages::AuditRecord auditRecord(bytes.data(), bytes.size());
                          FluentForward::AuditEvent auditEvent;
                          if (FluentForward::getAuditEvent(auditRecord, auditEvent)) {
                              this->auditEvents.push_back(auditEvent);
                          }
                      });
    }

    ~TestFluentForward() = default;

    /*
     * Get the binary of the entries of a packed message, inflated when the message is the compressed one.
     */
    [[nodiscard]] static std::vector<uint8_t> getEntries(const std::vector<uint8_t> &bytes,
                                                         const bool compressed)
    {
        // the second field of the message
        MessageReader::MessageReader messageReader;
        std::vector<msgpack::object> fields;
        std::vector<uint8_t> entries;
        static constexpr size_t fieldCount = 3;
        static constexpr size_t maximumSize = 1048576;
        if (messageReader.open(bytes.data(), bytes.size()) != Definitions::MessageStatusType::DECODED
            || !MessageReader::readArray(messageReader.getObject(), fieldCount, fields)
            || !MessageReader::readBinary(fields.at(1), maximumSize, entries)) {
            return {};
        }
        const std::string packed(entries.cbegin(), entries.cend());
        std::string inflated;
        if (compressed
            && Compression::inflate(Compression::CompressionFormatType::GZIP,
                                    packed,
                                    maximumSize,
                                    inflated)
                   != Definitions::MessageStatusType::DECODED) {
            return {};
        }
        return compressed ? std::vector<uint8_t>(inflated.cbegin(), inflated.cend()) : entries;
    }

protected:
    std::vector<FluentForward::AuditEvent> auditEvents; // events of the golden records
};

TEST_CASE_METHOD(TestFluentForward,
                 "Forward mode type can be converted to and from string",
                 "[FluentForward][fromForwardModeType][toForwardModeType]")
{
    // every mode by its name
    REQUIRE(FluentForward::fromForwardModeType(FluentForward::ForwardModeType::MESSAGE)
            == "message");
    REQUIRE(FluentForward::fromForwardModeType(FluentForward::ForwardModeType::FORWARD)
            == "forward");
    REQUIRE(FluentForward::fromForwardModeType(FluentForward::ForwardModeType::PACKED_FORWARD)
            == "packed");
    REQUIRE(FluentForward::fromForwardModeType(
                FluentForward::ForwardModeType::COMPRESSED_PACKED_FORWARD)
            == "compressed");
    REQUIRE(FluentForward::fromForwardModeType(FluentForward::ForwardModeType::UNKNOWN).empty());
    REQUIRE(FluentForward::toForwardModeType("packed")
            == FluentForward::ForwardModeType::PACKED_FORWARD);
    REQUIRE(FluentForward::toForwardModeType("compressed")
            == FluentForward::ForwardModeType::COMPRESSED_PACKED_FORWARD);
    REQUIRE(FluentForward::toForwardModeType("gzip") == FluentForward::ForwardModeType::UNKNOWN);
}

TEST_CASE_METHOD(TestFluentForward,
                 "EventTime holds seconds and nanoseconds as big-endian numbers",
                 "[FluentForward][getEventTimeBytes]")
{
    // a time with milliseconds
    const std::array<uint8_t, FluentForward::EVENT_TIME_SIZE> expectedBytes
        = {0x65, 0x53, 0xF1, 0x00, 0x07, 0x54, 0xD4, 0xC0};
    REQUIRE(FluentForward::getEventTimeBytes(1700000000123ms) == expectedBytes);

    // times outside the 32 bits of the seconds give the nearest one that fits
    const std::array<uint8_t, FluentForward::EVENT_TIME_SIZE> zeroBytes = {};
    REQUIRE(FluentForward::getEventTimeBytes(-1500ms) == zeroBytes);
    const std::array<uint8_t, FluentForward::EVENT_TIME_SIZE> lastBytes
        = {0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00};
    REQUIRE(FluentForward::getEventTimeBytes(std::chrono::milliseconds(0x4FFFFFFFFFF)) == lastBytes);
}

TEST_CASE_METHOD(TestFluentForward,
                 "Audit records become chained events",
                 "[FluentForward][getAuditEvent]")
{
    // both records decode with their shard, sequence and time
    REQUIRE(auditEvents.size() == static_cast<size_t>(2));
    REQUIRE(auditEvents.at(0).shardName == "shard-0");
    REQUIRE(auditEvents.at(0).sequence == static_cast<uint64_t>(1));
    REQUIRE(auditEvents.at(1).sequence == static_cast<uint64_t>(2));
    REQUIRE(auditEvents.at(1).eventTime == 1700000000123ms);

    // the hash of the receiver is the hash of the ledger: the hash before and the entry bytes
    std::vector<uint8_t> chained(Definitions::HASH_SIZE, 0);
    chained.insert(chained.end(),
                   auditEvents.at(0).entryBytes.cbegin(),
                   auditEvents.at(0).entryBytes.cend());
    std::vector<uint8_t> hash;
    REQUIRE(Crypto::getHash(chained.data(), chained.size(), hash));
    REQUIRE(hash == auditEvents.at(0).recordHash);

    // a record whose entry does not decode is refused
    const LedgerMessages::AuditRecord damagedRecord(std::vector<uint8_t>{0xC1},
                                                    auditEvents.at(0).recordHash);
    FluentForward::AuditEvent auditEvent;
    REQUIRE_FALSE(FluentForward::getAuditEvent(damagedRecord, auditEvent));
}

TEST_CASE_METHOD(TestFluentForward,
                 "Message, Forward and PackedForward give the golden bytes",
                 "[FluentForward][getForwardBytes]")
{
    // a Message carries the first event alone
    REQUIRE(auditEvents.size() == static_cast<size_t>(2));
    const std::vector<FluentForward::AuditEvent> firstEvent = {auditEvents.front()};
    std::vector<uint8_t> bytes;
    REQUIRE(FluentForward::getForwardBytes(FluentForward::ForwardModeType::MESSAGE,
                                           LedgerSettings::FORWARD_TAG,
                                           firstEvent,
                                           FluentForward::getChunkId(firstEvent),
                                           bytes)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(bytes == TestSupport::readTestDataFile("fluent/message.msgpack"));

    // the other forms carry both events
    const std::string chunkId = FluentForward::getChunkId(auditEvents);
    REQUIRE(FluentForward::getForwardBytes(FluentForward::ForwardModeType::FORWARD,
                                           LedgerSettings::FORWARD_TAG,
                                           auditEvents,
                                           chunkId,
                                           bytes)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(bytes == TestSupport::readTestDataFile("fluent/forward.msgpack"));
    REQUIRE(FluentForward::getForwardBytes(FluentForward::ForwardModeType::PACKED_FORWARD,
                                           LedgerSettings::FORWARD_TAG,
                                           auditEvents,
                                           chunkId,
                                           bytes)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(bytes == TestSupport::readTestDataFile("fluent/packed_forward.msgpack"));

    // the packed entries are the entries one after the other
    std::vector<uint8_t> firstEntry;
    std::vector<uint8_t> secondEntry;
    REQUIRE(FluentForward::getEntryBytes(auditEvents.at(0), firstEntry)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(FluentForward::getEntryBytes(auditEvents.at(1), secondEntry)
            == Definitions::MessageStatusType::DECODED);
    firstEntry.insert(firstEntry.end(), secondEntry.cbegin(), secondEntry.cend());
    REQUIRE(getEntries(bytes, false) == firstEntry);
}

TEST_CASE_METHOD(TestFluentForward,
                 "CompressedPackedForward holds the packed entries as a gzip member",
                 "[FluentForward][getForwardBytes]")
{
    // the gzip header differs between zlib builds, so the inflated entries and the option are compared
    REQUIRE(auditEvents.size() == static_cast<size_t>(2));
    std::vector<uint8_t> bytes;
    REQUIRE(FluentForward::getForwardBytes(FluentForward::ForwardModeType::COMPRESSED_PACKED_FORWARD,
                                           LedgerSettings::FORWARD_TAG,
                                           auditEvents,
                                           FluentForward::getChunkId(auditEvents),
                                           bytes)
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> goldenBytes = TestSupport::readTestDataFile(
        "fluent/compressed_packed_forward.msgpack");
    const std::vector<uint8_t> entries = getEntries(bytes, true);
    REQUIRE_FALSE(entries.empty());
    REQUIRE(entries == getEntries(goldenBytes, true));
    REQUIRE(entries
            == getEntries(TestSupport::readTestDataFile("fluent/packed_forward.msgpack"), false));

    // the option map with size, chunk and compressed ends both messages
    static constexpr size_t optionSize = 1 + 5 + 1 + 6 + 2 + 32 + 11 + 5;
    REQUIRE(bytes.size() > optionSize);
    REQUIRE(std::vector<uint8_t>(bytes.end() - optionSize, bytes.end())
            == std::vector<uint8_t>(goldenBytes.end() - optionSize, goldenBytes.end()));
}

TEST_CASE_METHOD(TestFluentForward,
                 "Forward bytes refuse a wrong number of events",
                 "[FluentForward][getForwardBytes]")
{
    // a Message takes one event, every form at least one
    std::vector<uint8_t> bytes = {1};
    REQUIRE(FluentForward::getForwardBytes(FluentForward::ForwardModeType::MESSAGE,
                                           LedgerSettings::FORWARD_TAG,
                                           auditEvents,
                                           "A",
                                           bytes)
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(bytes.empty());
    REQUIRE(FluentForward::getForwardBytes(FluentForward::ForwardModeType::FORWARD,
                                           LedgerSettings::FORWARD_TAG,
                                           std::vector<FluentForward::AuditEvent>(),
                                           "A",
                                           bytes)
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(FluentForward::getForwardBytes(FluentForward::ForwardModeType::UNKNOWN,
                                           LedgerSettings::FORWARD_TAG,
                                           auditEvents,
                                           "A",
                                           bytes)
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
}

TEST_CASE_METHOD(TestFluentForward,
                 "Chunk id comes from the record hashes",
                 "[FluentForward][getChunkId]")
{
    // the id of the golden ack, the same events give the same id
    REQUIRE(auditEvents.size() == static_cast<size_t>(2));
    const std::string chunkId = FluentForward::getChunkId(auditEvents);
    REQUIRE(chunkId.size() == 2 * FluentForward::CHUNK_ID_SIZE);
    REQUIRE(chunkId == FluentForward::getChunkId(auditEvents));
    const std::vector<uint8_t> ackBytes = TestSupport::readTestDataFile("fluent/ack.msgpack");
    size_t ackSize = 0;
    std::string ackChunkId;
    REQUIRE(FluentForward::readAck(ackBytes.data(), ackBytes.size(), ackSize, ackChunkId)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(ackChunkId == chunkId);

    // other events give another id
    const std::vector<FluentForward::AuditEvent> swappedEvents = {auditEvents.at(1),
                                                                  auditEvents.at(0)};
    REQUIRE_FALSE(FluentForward::getChunkId(swappedEvents) == chunkId);
}

TEST_CASE_METHOD(TestFluentForward,
                 "Acks are read one at a time from a byte stream",
                 "[FluentForward][readAck]")
{
    // two acks back to back give the first one with its size
    const std::vector<uint8_t> ackBytes = TestSupport::readTestDataFile("fluent/ack.msgpack");
    std::vector<uint8_t> stream = ackBytes;
    stream.insert(stream.end(), ackBytes.cbegin(), ackBytes.cend());
    size_t ackSize = 0;
    std::string chunkId;
    REQUIRE(FluentForward::readAck(stream.data(), stream.size(), ackSize, chunkId)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(ackSize == ackBytes.size());

    // an ack whose bytes did not all arrive waits
    REQUIRE(FluentForward::readAck(stream.data(), ackBytes.size() - 1, ackSize, chunkId)
            == Definitions::MessageStatusType::TRUNCATED);

    // bytes that are no ack are refused
    const std::vector<uint8_t> arrayBytes = {0x91, 0x01};
    REQUIRE(FluentForward::readAck(arrayBytes.data(), arrayBytes.size(), ackSize, chunkId)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    const std::vector<uint8_t> otherKeyBytes = {0x81, 0xA3, 'a', 'c', 'x', 0xA1, 'A'};
    REQUIRE(FluentForward::readAck(otherKeyBytes.data(), otherKeyBytes.size(), ackSize, chunkId)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    const std::vector<uint8_t> numberAckBytes = {0x81, 0xA3, 'a', 'c', 'k', 0x01};
    REQUIRE(FluentForward::readAck(numberAckBytes.data(), numberAckBytes.size(), ackSize, chunkId)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    const std::vector<uint8_t> unusedBytes = {0xC1};
    REQUIRE_FALSE(FluentForward::readAck(unusedBytes.data(), unusedBytes.size(), ackSize, chunkId)
                  == Definitions::MessageStatusType::DECODED);
}
