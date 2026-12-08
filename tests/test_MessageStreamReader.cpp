#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/CRC32.h"
#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/MessageInspector.h"
#include "../message/include/MessageJournal.h"
#include "../message/include/MessageStreamReader.h"
#include "../message/include/MessageWriter.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestMessageStreamReader
{
public:
    /*
     * Message stream reader test fixture.
     */
    TestMessageStreamReader()
        : smallLimits()
    {
        // limits of the small-limit build, a record of the largest payload fits into the message size
        this->smallLimits.maximumMessageSize = 1024;
        this->smallLimits.maximumArraySize = 16;
        this->smallLimits.maximumMapSize = 8;
        this->smallLimits.maximumStringSize = 128;
        this->smallLimits.maximumBinarySize = 768;
        this->smallLimits.maximumExtensionSize = 16;
        this->smallLimits.maximumNestingDepth = 4;
    }
    ~TestMessageStreamReader() = default;

    /*
     * Get the record of the index, its payload is the bytes of an array with the index.
     */
    [[nodiscard]] static MessageJournal::JournalRecord getRecord(const uint64_t index)
    {
        // pack the payload as a small array
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeArray(2);
        messageWriter.writeUint(index);
        messageWriter.writeString("record");

        // fill the record
        MessageJournal::JournalRecord journalRecord;
        journalRecord.sequence = index + 1;
        journalRecord.wallTime = 1700000000000ms + std::chrono::milliseconds(index);
        journalRecord.recordType = static_cast<uint16_t>(1 + index % 3);
        journalRecord.payload = messageWriter.getBytes();
        return journalRecord;
    }

    /*
     * Get the bytes of the records from the first index up to the count, one record after the other.
     */
    [[nodiscard]] static std::vector<uint8_t> getStreamBytes(const uint64_t count)
    {
        // append the bytes of every record
        std::vector<uint8_t> bytes;
        for (uint64_t index = 0; index < count; ++index) {
            const std::vector<uint8_t> recordBytes = MessageJournal::getJournalRecordBytes(
                getRecord(index));
            bytes.insert(bytes.end(), recordBytes.cbegin(), recordBytes.cend());
        }
        return bytes;
    }

    /*
     * Get a record with a payload of the size, filled with a running byte.
     */
    [[nodiscard]] static MessageJournal::JournalRecord getRecordWithPayload(const size_t size)
    {
        // fill the payload
        MessageJournal::JournalRecord journalRecord = getRecord(0);
        journalRecord.payload.resize(size);
        for (size_t index = 0; index < size; ++index) {
            journalRecord.payload.at(index) = static_cast<uint8_t>(index % 251);
        }
        return journalRecord;
    }

    /*
     * Get the bytes of a record from packed fields, the CRC32 is of the fields after the array header.
     */
    [[nodiscard]] static std::vector<uint8_t> getRecordFromFields(
        const std::vector<uint8_t> &fieldBytes)
    {
        // array header, fields and the CRC32 in its smallest format
        std::vector<uint8_t> bytes = {0x95};
        bytes.insert(bytes.end(), fieldBytes.cbegin(), fieldBytes.cend());
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeUint(CRC32::getCRC32(fieldBytes.data(), fieldBytes.size()));
        const std::vector<uint8_t> crcBytes = messageWriter.getBytes();
        bytes.insert(bytes.end(), crcBytes.cbegin(), crcBytes.cend());
        return bytes;
    }

    /*
     * Get the bytes of a record with a payload of the size, written without the binary limit of the build.
     */
    [[nodiscard]] static std::vector<uint8_t> getUnlimitedRecordBytes(const size_t payloadSize)
    {
        // pack the four fields with limits far above the build values
        MessageInspector::MessageLimits unlimitedLimits;
        unlimitedLimits.maximumMessageSize = std::numeric_limits<uint32_t>::max();
        unlimitedLimits.maximumBinarySize = std::numeric_limits<uint32_t>::max();
        const MessageJournal::JournalRecord journalRecord = getRecordWithPayload(payloadSize);
        MessageWriter::MessageWriter messageWriter(unlimitedLimits);
        messageWriter.writeUint(journalRecord.sequence);
        messageWriter.writeInt(journalRecord.wallTime.count());
        messageWriter.writeUint(journalRecord.recordType);
        messageWriter.writeBinary(journalRecord.payload.data(), journalRecord.payload.size());

        // add the array header and the CRC32
        return getRecordFromFields(messageWriter.getBytes());
    }

    /*
     * Feed the bytes in chunks of the size.
     */
    static void feedInChunks(MessageStreamReader::MessageStreamReader &messageStreamReader,
                             const std::vector<uint8_t> &bytes,
                             const size_t chunkSize)
    {
        // hand the chunks over in order
        size_t position = 0;
        while (position < bytes.size()) {
            const size_t size = std::min(chunkSize, bytes.size() - position);
            messageStreamReader.feed(bytes.data() + position, size);
            position += size;
        }
    }

    /*
     * Take every record that is ready and get the status that ended the taking.
     */
    [[nodiscard]] static Definitions::MessageStatusType takeRecords(
        MessageStreamReader::MessageStreamReader &messageStreamReader,
        std::vector<MessageJournal::JournalRecord> &journalRecords)
    {
        // take records until one is missing
        MessageJournal::JournalRecord journalRecord;
        Definitions::MessageStatusType messageStatusType = messageStreamReader.next(journalRecord);
        while (messageStatusType == Definitions::MessageStatusType::DECODED) {
            journalRecords.push_back(journalRecord);
            messageStatusType = messageStreamReader.next(journalRecord);
        }
        return messageStatusType;
    }

    /*
     * Get a text that holds every field of a record.
     */
    [[nodiscard]] static std::string getRecordText(const MessageJournal::JournalRecord &record)
    {
        // join the fields
        std::string text = std::to_string(record.sequence) + "/"
                           + std::to_string(record.wallTime.count()) + "/"
                           + std::to_string(record.recordType) + "/";
        text.append(record.payload.cbegin(), record.payload.cend());
        return text;
    }

    /*
     * Get the texts of the records.
     */
    [[nodiscard]] static std::vector<std::string> getRecordTexts(
        const std::vector<MessageJournal::JournalRecord> &journalRecords)
    {
        // convert every record
        std::vector<std::string> texts;
        std::transform(journalRecords.cbegin(),
                       journalRecords.cend(),
                       std::back_inserter(texts),
                       [](const MessageJournal::JournalRecord &record) {
                           return getRecordText(record);
                       });
        return texts;
    }

    // delete copy and move operators
    TestMessageStreamReader(const TestMessageStreamReader &other) = delete;
    TestMessageStreamReader &operator=(const TestMessageStreamReader &other) = delete;
    TestMessageStreamReader(TestMessageStreamReader &&other) noexcept = delete;
    TestMessageStreamReader &operator=(TestMessageStreamReader &&other) noexcept = delete;

protected:
    MessageInspector::MessageLimits smallLimits; // limits of the small-limit build
};

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader without bytes has nothing",
                 "[MessageStreamReader][testEmpty]")
{
    // an empty reader needs bytes
    MessageStreamReader::MessageStreamReader messageStreamReader;
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(0));
    REQUIRE(messageStreamReader.getRecordCount() == static_cast<uint64_t>(0));

    // a chunk without bytes changes nothing
    messageStreamReader.feed(nullptr, 0);
    const uint8_t byte = 0x95;
    messageStreamReader.feed(&byte, 0);
    messageStreamReader.feed(nullptr, 5);
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));

    // the record is untouched when no record comes
    journalRecord.sequence = 77;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(journalRecord.sequence == static_cast<uint64_t>(77));
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader reads one record fed in one piece",
                 "[MessageStreamReader][testOneRecord]")
{
    // feed the bytes of a record
    const MessageJournal::JournalRecord expected = getRecord(4);
    const std::vector<uint8_t> bytes = MessageJournal::getJournalRecordBytes(expected);
    MessageStreamReader::MessageStreamReader messageStreamReader;
    messageStreamReader.feed(bytes.data(), bytes.size());
    REQUIRE(messageStreamReader.getBufferedSize() == bytes.size());

    // the record comes out with every field
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
    REQUIRE(journalRecord.sequence == expected.sequence);
    REQUIRE(journalRecord.wallTime == expected.wallTime);
    REQUIRE(journalRecord.recordType == expected.recordType);
    REQUIRE(journalRecord.payload == expected.payload);
    REQUIRE(messageStreamReader.getRecordCount() == static_cast<uint64_t>(1));
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(0));

    // nothing is left
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader reads the golden record of the protocol",
                 "[MessageStreamReader][testGoldenRecord]")
{
    // record made by the Python reference: sequence 1, time 1700000000000, type 3, payload C0
    const std::vector<uint8_t> bytes = {0x95, 0x01, 0xCF, 0x00, 0x00, 0x01, 0x8B, 0xCF, 0xE5, 0x68,
                                        0x00, 0x03, 0xC4, 0x01, 0xC0, 0xCE, 0x6D, 0x34, 0x3F, 0x0B};
    MessageStreamReader::MessageStreamReader messageStreamReader;
    messageStreamReader.feed(bytes.data(), bytes.size());
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
    REQUIRE(journalRecord.sequence == static_cast<uint64_t>(1));
    REQUIRE(journalRecord.wallTime == 1700000000000ms);
    REQUIRE(journalRecord.recordType == 3);
    REQUIRE(journalRecord.payload == std::vector<uint8_t>{0xC0});

    // the writer of the library makes the same bytes
    REQUIRE(MessageJournal::getJournalRecordBytes(journalRecord) == bytes);
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader gets every record from 1-byte feeds",
                 "[MessageStreamReader][testOneByteFeeds]")
{
    // feed three records byte by byte
    static constexpr uint64_t recordCount = 3;
    std::vector<size_t> recordEnds;
    std::vector<uint8_t> bytes;
    for (uint64_t index = 0; index < recordCount; ++index) {
        const std::vector<uint8_t> recordBytes = MessageJournal::getJournalRecordBytes(
            getRecord(index));
        bytes.insert(bytes.end(), recordBytes.cbegin(), recordBytes.cend());
        recordEnds.push_back(bytes.size());
    }
    MessageStreamReader::MessageStreamReader messageStreamReader;
    std::vector<size_t> completedAt;
    for (size_t position = 0; position < bytes.size(); ++position) {
        messageStreamReader.feed(bytes.data() + position, 1);
        MessageJournal::JournalRecord journalRecord;
        while (messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED) {
            REQUIRE(journalRecord.sequence == completedAt.size() + 1);
            completedAt.push_back(position + 1);
        }
    }

    // every record completes with its last byte and not before
    REQUIRE(completedAt == recordEnds);
    REQUIRE(messageStreamReader.getRecordCount() == recordCount);
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(0));
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader gives the same records for every chunk size",
                 "[MessageStreamReader][testChunkSizes]")
{
    // read the stream in one piece as the reference
    static constexpr uint64_t recordCount = 40;
    const std::vector<uint8_t> bytes = getStreamBytes(recordCount);
    std::vector<MessageJournal::JournalRecord> expected;
    {
        MessageStreamReader::MessageStreamReader messageStreamReader;
        messageStreamReader.feed(bytes.data(), bytes.size());
        REQUIRE(takeRecords(messageStreamReader, expected)
                == Definitions::MessageStatusType::TRUNCATED);
    }
    REQUIRE(expected.size() == recordCount);

    // read it again with chunks of every size from 1 byte to more than a record
    static constexpr size_t maximumChunkSize = 70;
    for (size_t chunkSize = 1; chunkSize <= maximumChunkSize; ++chunkSize) {
        MessageStreamReader::MessageStreamReader messageStreamReader;
        std::vector<MessageJournal::JournalRecord> journalRecords;
        size_t position = 0;
        while (position < bytes.size()) {
            const size_t size = std::min(chunkSize, bytes.size() - position);
            messageStreamReader.feed(bytes.data() + position, size);
            position += size;
            REQUIRE(takeRecords(messageStreamReader, journalRecords)
                    == Definitions::MessageStatusType::TRUNCATED);
        }
        CAPTURE(chunkSize);
        REQUIRE(getRecordTexts(journalRecords) == getRecordTexts(expected));
        REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(0));
        REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
    }
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader gives the same records for seeded random splits",
                 "[MessageStreamReader][testRandomSplits]")
{
    // stream of records with garbage bytes between them, read in one piece as the reference
    static constexpr uint64_t recordCount = 25;
    static constexpr uint32_t noiseSeed = 20261207;
    static constexpr size_t maximumNoiseSize = 6;
    std::vector<uint8_t> bytes;
    std::mt19937 generator(noiseSeed);
    std::uniform_int_distribution<size_t> noiseSizeDistribution(0, maximumNoiseSize);
    std::uniform_int_distribution<uint32_t> byteDistribution(0, 255);
    for (uint64_t index = 0; index < recordCount; ++index) {
        const std::vector<uint8_t> recordBytes = MessageJournal::getJournalRecordBytes(
            getRecord(index));
        bytes.insert(bytes.end(), recordBytes.cbegin(), recordBytes.cend());
        const size_t noiseSize = noiseSizeDistribution(generator);
        for (size_t noiseIndex = 0; noiseIndex < noiseSize; ++noiseIndex) {
            bytes.push_back(static_cast<uint8_t>(byteDistribution(generator)));
        }
    }
    std::vector<MessageJournal::JournalRecord> expected;
    size_t expectedSkippedByteCount = 0;
    {
        MessageStreamReader::MessageStreamReader messageStreamReader;
        messageStreamReader.feed(bytes.data(), bytes.size());
        REQUIRE(takeRecords(messageStreamReader, expected)
                == Definitions::MessageStatusType::TRUNCATED);
        messageStreamReader.endStream();
        REQUIRE(takeRecords(messageStreamReader, expected)
                == Definitions::MessageStatusType::TRUNCATED);
        expectedSkippedByteCount = messageStreamReader.getSkippedByteCount();
    }
    REQUIRE(expected.size() >= recordCount);

    // split the stream at random places, one seed per round
    static constexpr uint32_t splitSeedCount = 60;
    static constexpr size_t maximumSplitSize = 90;
    for (uint32_t seed = 1; seed <= splitSeedCount; ++seed) {
        std::mt19937 splitGenerator(seed);
        std::uniform_int_distribution<size_t> sizeDistribution(1, maximumSplitSize);
        MessageStreamReader::MessageStreamReader messageStreamReader;
        std::vector<MessageJournal::JournalRecord> journalRecords;
        size_t position = 0;
        while (position < bytes.size()) {
            // feed the next piece and take what is ready
            const size_t size = std::min(sizeDistribution(splitGenerator), bytes.size() - position);
            messageStreamReader.feed(bytes.data() + position, size);
            position += size;
            REQUIRE(takeRecords(messageStreamReader, journalRecords)
                    == Definitions::MessageStatusType::TRUNCATED);
        }
        messageStreamReader.endStream();
        REQUIRE(takeRecords(messageStreamReader, journalRecords)
                == Definitions::MessageStatusType::TRUNCATED);

        // the records and the skipped bytes do not depend on the split
        CAPTURE(seed);
        REQUIRE(getRecordTexts(journalRecords) == getRecordTexts(expected));
        REQUIRE(messageStreamReader.getSkippedByteCount() == expectedSkippedByteCount);
        REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
    }
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader reports a torn tail and skips it at the end",
                 "[MessageStreamReader][testTornTail]")
{
    // two records and the first bytes of a third
    const std::vector<uint8_t> thirdBytes = MessageJournal::getJournalRecordBytes(getRecord(2));
    std::vector<uint8_t> bytes = getStreamBytes(2);
    static constexpr size_t tornSize = 7;
    bytes.insert(bytes.end(),
                 thirdBytes.cbegin(),
                 thirdBytes.cbegin() + static_cast<std::ptrdiff_t>(tornSize));
    MessageStreamReader::MessageStreamReader messageStreamReader;
    messageStreamReader.feed(bytes.data(), bytes.size());

    // the two records come out, the torn tail waits for its rest
    std::vector<MessageJournal::JournalRecord> journalRecords;
    REQUIRE(takeRecords(messageStreamReader, journalRecords)
            == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(journalRecords.size() == static_cast<size_t>(2));
    REQUIRE(messageStreamReader.getBufferedSize() == tornSize);
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(0));

    // the rest of the record completes it
    SECTION("the rest arrives")
    {
        messageStreamReader.feed(thirdBytes.data() + tornSize, thirdBytes.size() - tornSize);
        REQUIRE(takeRecords(messageStreamReader, journalRecords)
                == Definitions::MessageStatusType::TRUNCATED);
        REQUIRE(journalRecords.size() == static_cast<size_t>(3));
        REQUIRE(journalRecords.back().sequence == static_cast<uint64_t>(3));
        REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
    }

    // the end of the stream skips the torn tail and counts it
    SECTION("the stream ends")
    {
        messageStreamReader.endStream();
        REQUIRE(takeRecords(messageStreamReader, journalRecords)
                == Definitions::MessageStatusType::TRUNCATED);
        REQUIRE(journalRecords.size() == static_cast<size_t>(2));
        REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
        REQUIRE(messageStreamReader.getSkippedByteCount() == tornSize);
    }
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader finds the records behind a torn record at the end",
                 "[MessageStreamReader][testRecordsBehindTornTail]")
{
    // a record that claims a payload of 200 bytes but ends after 3 bytes, then two intact records
    std::vector<uint8_t> bytes = {0x95, 0x05, 0x00, 0x01, 0xC4, 0xC8, 0x01, 0x02, 0x03};
    const std::vector<uint8_t> intactBytes = getStreamBytes(2);
    bytes.insert(bytes.end(), intactBytes.cbegin(), intactBytes.cend());
    MessageStreamReader::MessageStreamReader messageStreamReader;
    messageStreamReader.feed(bytes.data(), bytes.size());

    // the torn record waits for its payload and holds the records behind it
    std::vector<MessageJournal::JournalRecord> journalRecords;
    REQUIRE(takeRecords(messageStreamReader, journalRecords)
            == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(journalRecords.empty());
    REQUIRE(messageStreamReader.getBufferedSize() == bytes.size());

    // the end of the stream lets the reader skip the torn record and find both records
    messageStreamReader.endStream();
    REQUIRE(takeRecords(messageStreamReader, journalRecords)
            == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(journalRecords.size() == static_cast<size_t>(2));
    REQUIRE(journalRecords.front().sequence == static_cast<uint64_t>(1));
    REQUIRE(journalRecords.back().sequence == static_cast<uint64_t>(2));
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(9));
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader skips a corrupt record and finds the next one",
                 "[MessageStreamReader][testCorruptRecord]")
{
    // three records, the second one is damaged at the given place
    const std::vector<uint8_t> first = MessageJournal::getJournalRecordBytes(getRecord(0));
    const std::vector<uint8_t> second = MessageJournal::getJournalRecordBytes(getRecord(1));
    const std::vector<uint8_t> third = MessageJournal::getJournalRecordBytes(getRecord(2));
    const std::vector<size_t> damagedIndexes
        = {0, 1, 3, second.size() / 2, second.size() - 5, second.size() - 1};
    std::for_each(damagedIndexes.cbegin(),
                  damagedIndexes.cend(),
                  [&first, &second, &third](const size_t damagedIndex) {
                      CAPTURE(damagedIndex);
                      std::vector<uint8_t> damaged = second;
                      damaged.at(damagedIndex) = static_cast<uint8_t>(damaged.at(damagedIndex)
                                                                      ^ 0x01);
                      std::vector<uint8_t> bytes = first;
                      bytes.insert(bytes.end(), damaged.cbegin(), damaged.cend());
                      bytes.insert(bytes.end(), third.cbegin(), third.cend());

                      // the intact records come out and the damaged record is skipped as a whole
                      MessageStreamReader::MessageStreamReader messageStreamReader;
                      messageStreamReader.feed(bytes.data(), bytes.size());
                      std::vector<MessageJournal::JournalRecord> journalRecords;
                      REQUIRE(takeRecords(messageStreamReader, journalRecords)
                              == Definitions::MessageStatusType::TRUNCATED);
                      REQUIRE(journalRecords.size() == static_cast<size_t>(2));
                      REQUIRE(journalRecords.front().sequence == static_cast<uint64_t>(1));
                      REQUIRE(journalRecords.back().sequence == static_cast<uint64_t>(3));
                      REQUIRE(messageStreamReader.getSkippedByteCount() == second.size());
                      REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
                  });
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader skips every single damaged byte of a record",
                 "[MessageStreamReader][testEveryDamagedByte]")
{
    // damage each byte of the middle record in turn, no damaged record may pass as intact
    const std::vector<uint8_t> first = MessageJournal::getJournalRecordBytes(getRecord(0));
    const std::vector<uint8_t> second = MessageJournal::getJournalRecordBytes(getRecord(1));
    const std::vector<uint8_t> third = MessageJournal::getJournalRecordBytes(getRecord(2));
    for (size_t index = 0; index < second.size(); ++index) {
        // flip one bit of the byte and read the three records to the end
        std::vector<uint8_t> damaged = second;
        damaged.at(index) = static_cast<uint8_t>(damaged.at(index) ^ 0x40);
        std::vector<uint8_t> bytes = first;
        bytes.insert(bytes.end(), damaged.cbegin(), damaged.cend());
        bytes.insert(bytes.end(), third.cbegin(), third.cend());
        MessageStreamReader::MessageStreamReader messageStreamReader;
        messageStreamReader.feed(bytes.data(), bytes.size());
        std::vector<MessageJournal::JournalRecord> journalRecords;
        REQUIRE(takeRecords(messageStreamReader, journalRecords)
                == Definitions::MessageStatusType::TRUNCATED);
        messageStreamReader.endStream();
        REQUIRE(takeRecords(messageStreamReader, journalRecords)
                == Definitions::MessageStatusType::TRUNCATED);

        // the first and the last record come out, every byte of the damaged one is skipped
        CAPTURE(index);
        REQUIRE(journalRecords.size() == static_cast<size_t>(2));
        REQUIRE(journalRecords.front().sequence == static_cast<uint64_t>(1));
        REQUIRE(journalRecords.back().sequence == static_cast<uint64_t>(3));
        REQUIRE(messageStreamReader.getSkippedByteCount() == second.size());
        REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
    }
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader skips garbage between records and counts it",
                 "[MessageStreamReader][testGarbage]")
{
    // garbage with every kind of byte, array headers of records included
    const std::vector<uint8_t> garbage = {0x00, 0x95, 0xC1, 0xFF, 0x95, 0x95, 0x01, 0x95, 0xDD, 0x80};
    std::vector<uint8_t> bytes = garbage;
    const std::vector<uint8_t> first = MessageJournal::getJournalRecordBytes(getRecord(0));
    bytes.insert(bytes.end(), first.cbegin(), first.cend());
    bytes.insert(bytes.end(), garbage.cbegin(), garbage.cend());
    const std::vector<uint8_t> second = MessageJournal::getJournalRecordBytes(getRecord(1));
    bytes.insert(bytes.end(), second.cbegin(), second.cend());

    // both records come out
    MessageStreamReader::MessageStreamReader messageStreamReader;
    messageStreamReader.feed(bytes.data(), bytes.size());
    std::vector<MessageJournal::JournalRecord> journalRecords;
    REQUIRE(takeRecords(messageStreamReader, journalRecords)
            == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(journalRecords.size() == static_cast<size_t>(2));
    REQUIRE(messageStreamReader.getSkippedByteCount() == 2 * garbage.size());
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader skips input that holds no record",
                 "[MessageStreamReader][testNoRecord]")
{
    // bytes without a record header are skipped at once
    MessageStreamReader::MessageStreamReader messageStreamReader;
    const std::vector<uint8_t> noise(1000, 0x42);
    messageStreamReader.feed(noise.data(), noise.size());
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageStreamReader.getSkippedByteCount() == noise.size());
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));

    // a stream of array headers is skipped byte by byte after the end
    const std::vector<uint8_t> headers(300, 0x95);
    messageStreamReader.feed(headers.data(), headers.size());
    messageStreamReader.endStream();
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageStreamReader.getSkippedByteCount() == noise.size() + headers.size());
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
    REQUIRE(messageStreamReader.getRecordCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader refuses a record with a wrong layout",
                 "[MessageStreamReader][testLayout]")
{
    // fields in wire order of the record
    const std::vector<uint8_t> sequence = {0x01};
    const std::vector<uint8_t> wallTime = {0xCF, 0x00, 0x00, 0x01, 0x8B, 0xCF, 0xE5, 0x68, 0x00};
    const std::vector<uint8_t> recordType = {0x03};
    const std::vector<uint8_t> payload = {0xC4, 0x01, 0xC0};
    const auto joinFields = [](const std::vector<std::vector<uint8_t>> &fields) {
        std::vector<uint8_t> bytes;
        std::for_each(fields.cbegin(), fields.cend(), [&bytes](const std::vector<uint8_t> &field) {
            bytes.insert(bytes.end(), field.cbegin(), field.cend());
        });
        return bytes;
    };

    // the intact record is the control of the test
    {
        MessageStreamReader::MessageStreamReader messageStreamReader;
        const std::vector<uint8_t> intact = getRecordFromFields(
            joinFields({sequence, wallTime, recordType, payload}));
        messageStreamReader.feed(intact.data(), intact.size());
        MessageJournal::JournalRecord journalRecord;
        REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
    }

    // each damaged record has a valid CRC32, so only the layout refuses it
    const std::vector<std::pair<std::string, std::vector<uint8_t>>> damagedRecords = {
        {"sequence is a string", joinFields({{0xA1, 0x61}, wallTime, recordType, payload})},
        {"sequence is nil", joinFields({{0xC0}, wallTime, recordType, payload})},
        {"sequence is negative", joinFields({{0xFF}, wallTime, recordType, payload})},
        {"wall time is a float",
         joinFields({sequence, {0xCB, 0, 0, 0, 0, 0, 0, 0, 0}, recordType, payload})},
        {"wall time is above int64",
         joinFields({sequence,
                     {0xCF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
                     recordType,
                     payload})},
        {"record type is above uint16",
         joinFields({sequence, wallTime, {0xCE, 0, 1, 0, 0}, payload})},
        {"record type is a string", joinFields({sequence, wallTime, {0xA1, 0x61}, payload})},
        {"payload is a string", joinFields({sequence, wallTime, recordType, {0xA1, 0x61}})},
        {"payload is an array", joinFields({sequence, wallTime, recordType, {0x90}})},
        {"payload is nil", joinFields({sequence, wallTime, recordType, {0xC0}})},
    };
    std::for_each(damagedRecords.cbegin(),
                  damagedRecords.cend(),
                  [](const std::pair<std::string, std::vector<uint8_t>> &damagedRecord) {
                      CAPTURE(damagedRecord.first);
                      const std::vector<uint8_t> bytes = getRecordFromFields(damagedRecord.second);
                      MessageStreamReader::MessageStreamReader messageStreamReader;
                      messageStreamReader.feed(bytes.data(), bytes.size());
                      messageStreamReader.endStream();
                      MessageJournal::JournalRecord journalRecord;
                      REQUIRE(messageStreamReader.next(journalRecord)
                              == Definitions::MessageStatusType::TRUNCATED);
                      REQUIRE(messageStreamReader.getRecordCount() == static_cast<uint64_t>(0));
                      REQUIRE(messageStreamReader.getSkippedByteCount() == bytes.size());
                  });
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader refuses arrays of another size",
                 "[MessageStreamReader][testFieldCount]")
{
    // fields of the control record and a field that a newer writer would append
    const std::vector<uint8_t> fields = {0x01, 0x00, 0x03, 0xC4, 0x01, 0xC0};
    const std::vector<uint8_t> intact = getRecordFromFields(fields);

    // a record with six fields, a seventh and an array of four are refused
    const std::vector<uint8_t> headerBytes = {0x96, 0x94};
    std::for_each(headerBytes.cbegin(), headerBytes.cend(), [&intact](const uint8_t headerByte) {
        std::vector<uint8_t> bytes = intact;
        bytes.at(0) = headerByte;
        if (headerByte == 0x96) {
            bytes.push_back(0xC0);
        }
        CAPTURE(static_cast<uint32_t>(headerByte));
        MessageStreamReader::MessageStreamReader messageStreamReader;
        messageStreamReader.feed(bytes.data(), bytes.size());
        messageStreamReader.endStream();
        MessageJournal::JournalRecord journalRecord;
        REQUIRE(messageStreamReader.next(journalRecord)
                == Definitions::MessageStatusType::TRUNCATED);
        REQUIRE(messageStreamReader.getRecordCount() == static_cast<uint64_t>(0));
    });

    // the control record with five fields is read
    MessageStreamReader::MessageStreamReader messageStreamReader;
    messageStreamReader.feed(intact.data(), intact.size());
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
    REQUIRE(journalRecord.wallTime == 0ms);
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader reads integers of every width",
                 "[MessageStreamReader][testIntegerWidths]")
{
    // the writer packs the smallest format, another writer may use a wider one with a CRC32 over its bytes
    const std::vector<uint8_t> fields = {0xCF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09,
                                         0xD3, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE,
                                         0xCD, 0x00, 0x02, 0xC5, 0x00, 0x01, 0x7F};
    const std::vector<uint8_t> bytes = getRecordFromFields(fields);
    MessageStreamReader::MessageStreamReader messageStreamReader;
    messageStreamReader.feed(bytes.data(), bytes.size());
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
    REQUIRE(journalRecord.sequence == static_cast<uint64_t>(9));
    REQUIRE(journalRecord.wallTime == -2ms);
    REQUIRE(journalRecord.recordType == 2);
    REQUIRE(journalRecord.payload == std::vector<uint8_t>{0x7F});
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader refuses a CRC32 that is not in its smallest format",
                 "[MessageStreamReader][testWideCRC]")
{
    // the same fields with the CRC32 in nine bytes where five are the smallest format
    const std::vector<uint8_t> fields = {0x01, 0x00, 0x03, 0xC4, 0x01, 0xC0};
    const uint32_t crc32 = CRC32::getCRC32(fields.data(), fields.size());
    std::vector<uint8_t> bytes = {0x95};
    bytes.insert(bytes.end(), fields.cbegin(), fields.cend());
    const std::vector<uint8_t> wide = {0xCF,
                                       0x00,
                                       0x00,
                                       0x00,
                                       0x00,
                                       static_cast<uint8_t>(crc32 >> 24),
                                       static_cast<uint8_t>(crc32 >> 16),
                                       static_cast<uint8_t>(crc32 >> 8),
                                       static_cast<uint8_t>(crc32)};
    bytes.insert(bytes.end(), wide.cbegin(), wide.cend());
    MessageStreamReader::MessageStreamReader messageStreamReader;
    messageStreamReader.feed(bytes.data(), bytes.size());
    messageStreamReader.endStream();
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageStreamReader.getRecordCount() == static_cast<uint64_t>(0));
    REQUIRE(messageStreamReader.getSkippedByteCount() == bytes.size());
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader refuses a record above the binary limit",
                 "[MessageStreamReader][testBinaryLimit]")
{
    // limits of the small build: the largest payload is 768 bytes, the record of 769 bytes still fits the message size
    const std::vector<uint8_t> largestBytes = getUnlimitedRecordBytes(smallLimits.maximumBinarySize);
    const std::vector<uint8_t> tooLargeBytes = getUnlimitedRecordBytes(smallLimits.maximumBinarySize
                                                                       + 1);
    REQUIRE(tooLargeBytes.size() <= smallLimits.maximumMessageSize);

    // the record at the limit is read, the one above it is skipped as a whole
    MessageStreamReader::MessageStreamReader messageStreamReader(smallLimits);
    messageStreamReader.feed(tooLargeBytes.data(), tooLargeBytes.size());
    messageStreamReader.feed(largestBytes.data(), largestBytes.size());
    std::vector<MessageJournal::JournalRecord> journalRecords;
    REQUIRE(takeRecords(messageStreamReader, journalRecords)
            == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(journalRecords.size() == static_cast<size_t>(1));
    REQUIRE(journalRecords.front().payload.size() == smallLimits.maximumBinarySize);
    REQUIRE(messageStreamReader.getSkippedByteCount() == tooLargeBytes.size());

    // the default reader has the limit of the build values
    const std::vector<uint8_t> buildLargestBytes = getUnlimitedRecordBytes(
        Settings::MaximumBinarySize);
    const std::vector<uint8_t> buildTooLargeBytes = getUnlimitedRecordBytes(
        Settings::MaximumBinarySize + 1);
    REQUIRE(buildTooLargeBytes.size() <= Settings::MaximumMessageSize);
    MessageStreamReader::MessageStreamReader defaultReader;
    defaultReader.feed(buildTooLargeBytes.data(), buildTooLargeBytes.size());
    defaultReader.feed(buildLargestBytes.data(), buildLargestBytes.size());
    std::vector<MessageJournal::JournalRecord> defaultRecords;
    REQUIRE(takeRecords(defaultReader, defaultRecords) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(defaultRecords.size() == static_cast<size_t>(1));
    REQUIRE(defaultRecords.front().payload.size() == Settings::MaximumBinarySize);
    REQUIRE(defaultReader.getSkippedByteCount() == buildTooLargeBytes.size());
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader reads the largest record of the build",
                 "[MessageStreamReader][testLargestRecord]")
{
    // payload of the largest binary size, in 1000-byte chunks
    const MessageJournal::JournalRecord largest = getRecordWithPayload(Settings::MaximumBinarySize);
    const std::vector<uint8_t> bytes = MessageJournal::getJournalRecordBytes(largest);
    REQUIRE_FALSE(bytes.empty());
    REQUIRE(bytes.size() <= Settings::MaximumMessageSize);
    MessageStreamReader::MessageStreamReader messageStreamReader;
    feedInChunks(messageStreamReader, bytes, 1000);
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
    REQUIRE(journalRecord.payload == largest.payload);
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader does not wait for a record above the buffer cap",
                 "[MessageStreamReader][testBufferCap]")
{
    // a false start within every limit: two binaries of the largest size need more than the message size
    const std::vector<uint8_t> falseStart = {0x95, 0x01, 0xC5, 0x03, 0x00};
    const std::vector<uint8_t> secondBinary = {0xC5, 0x03, 0x00};
    REQUIRE(smallLimits.maximumBinarySize == static_cast<size_t>(0x0300));
    REQUIRE(2 * smallLimits.maximumBinarySize > smallLimits.maximumMessageSize);
    MessageStreamReader::MessageStreamReader messageStreamReader(smallLimits);
    messageStreamReader.feed(falseStart.data(), falseStart.size());
    std::vector<MessageJournal::JournalRecord> journalRecords;
    REQUIRE(takeRecords(messageStreamReader, journalRecords)
            == Definitions::MessageStatusType::TRUNCATED);

    // the first binary, the header of the second one and filler without a record header, in chunks of 100 bytes
    std::vector<uint8_t> filler(smallLimits.maximumBinarySize, 0x33);
    filler.insert(filler.end(), secondBinary.cbegin(), secondBinary.cend());
    filler.insert(filler.end(), smallLimits.maximumMessageSize, 0x33);
    static constexpr size_t chunkSize = 100;
    size_t largestBufferedSize = 0;
    bool startGivenUp = false;
    size_t position = 0;
    while (position < filler.size()) {
        // feed a chunk and note the largest buffer and the moment the false start is given up
        const size_t size = std::min(chunkSize, filler.size() - position);
        messageStreamReader.feed(filler.data() + position, size);
        position += size;
        REQUIRE(takeRecords(messageStreamReader, journalRecords)
                == Definitions::MessageStatusType::TRUNCATED);
        largestBufferedSize = std::max(largestBufferedSize, messageStreamReader.getBufferedSize());
        if (!startGivenUp && messageStreamReader.getSkippedByteCount() > 0) {
            startGivenUp = true;
            const size_t fedSize = falseStart.size() + position;
            CAPTURE(fedSize);
            REQUIRE(fedSize >= smallLimits.maximumMessageSize);
            REQUIRE(fedSize < smallLimits.maximumMessageSize + chunkSize);
        }
    }

    // the false start held the reader for no more than the maximum message size
    REQUIRE(startGivenUp);
    REQUIRE(journalRecords.empty());
    REQUIRE(largestBufferedSize < smallLimits.maximumMessageSize);
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
    REQUIRE(messageStreamReader.getSkippedByteCount() == falseStart.size() + filler.size());

    // the reader is free for the next intact record
    const std::vector<uint8_t> intact = MessageJournal::getJournalRecordBytes(getRecord(5));
    messageStreamReader.feed(intact.data(), intact.size());
    REQUIRE(takeRecords(messageStreamReader, journalRecords)
            == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(journalRecords.size() == static_cast<size_t>(1));
    REQUIRE(journalRecords.front().sequence == static_cast<uint64_t>(6));
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader skips a complete record whose CRC32 is wrong",
                 "[MessageStreamReader][testWrongCRC]")
{
    // the header of a payload of 700 bytes, the payload and a CRC32 of one byte that is not the CRC32 of the fields
    MessageStreamReader::MessageStreamReader messageStreamReader(smallLimits);
    const std::vector<uint8_t> head = {0x95, 0x01, 0x00, 0x01, 0xC5, 0x02, 0xBC};
    const std::vector<uint8_t> payload(700, 0x11);
    messageStreamReader.feed(head.data(), head.size());
    messageStreamReader.feed(payload.data(), payload.size());
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(0));
    REQUIRE(messageStreamReader.getBufferedSize() == head.size() + payload.size());

    // the last byte completes the record, the record fails its CRC32 and is skipped as a whole
    const uint8_t wrongCrc = 0x01;
    messageStreamReader.feed(&wrongCrc, 1);
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageStreamReader.getRecordCount() == static_cast<uint64_t>(0));
    REQUIRE(messageStreamReader.getSkippedByteCount() == head.size() + payload.size() + 1);
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader gives up a record that can not fit into the message size",
                 "[MessageStreamReader][testRecordAboveCap]")
{
    // limits that allow a binary above the message size: the record can never complete
    MessageInspector::MessageLimits limits = smallLimits;
    limits.maximumBinarySize = 2000;
    MessageStreamReader::MessageStreamReader messageStreamReader(limits);
    const std::vector<uint8_t> head = {0x95, 0x01, 0x00, 0x01, 0xC5, 0x05, 0xDC};
    const std::vector<uint8_t> filler(1000, 0x11);
    messageStreamReader.feed(head.data(), head.size());
    messageStreamReader.feed(filler.data(), filler.size());

    // the record waits while it can still fit
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(0));
    REQUIRE(messageStreamReader.getBufferedSize() == head.size() + filler.size());

    // the bytes pass the maximum message size, the record is given up and the reader is free again
    messageStreamReader.feed(filler.data(), filler.size());
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageStreamReader.getSkippedByteCount() == head.size() + 2 * filler.size());
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
    const std::vector<uint8_t> intact = MessageJournal::getJournalRecordBytes(getRecord(0));
    messageStreamReader.feed(intact.data(), intact.size());
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader survives hostile starts of records",
                 "[MessageStreamReader][testHostileStarts]")
{
    // every start is a record header followed by a bomb of MessagePack
    const std::vector<std::vector<uint8_t>> bombs = {
        {0x95, 0xDD, 0xFF, 0xFF, 0xFF, 0xFF},
        {0x95, 0xDF, 0xFF, 0xFF, 0xFF, 0xFF},
        {0x95, 0x01, 0x00, 0x01, 0xC6, 0xFF, 0xFF, 0xFF, 0xFF},
        {0x95, 0x01, 0x00, 0x01, 0xC4, 0xFF},
        {0x95, 0xC1},
        {0x95, 0x95, 0x95, 0x95, 0x95, 0x95, 0x95, 0x95, 0x95, 0x95, 0x95},
        {0x95, 0x01, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91, 0x91},
        {0x95, 0x01, 0xC9, 0xFF, 0xFF, 0xFF, 0xFF, 0x01},
    };
    std::for_each(bombs.cbegin(), bombs.cend(), [](const std::vector<uint8_t> &bomb) {
        // a bomb, then an intact record
        std::vector<uint8_t> bytes = bomb;
        const std::vector<uint8_t> intact = MessageJournal::getJournalRecordBytes(getRecord(0));
        bytes.insert(bytes.end(), intact.cbegin(), intact.cend());
        MessageStreamReader::MessageStreamReader messageStreamReader;
        messageStreamReader.feed(bytes.data(), bytes.size());
        std::vector<MessageJournal::JournalRecord> journalRecords;
        REQUIRE(takeRecords(messageStreamReader, journalRecords)
                == Definitions::MessageStatusType::TRUNCATED);
        messageStreamReader.endStream();
        REQUIRE(takeRecords(messageStreamReader, journalRecords)
                == Definitions::MessageStatusType::TRUNCATED);

        // the record behind the bomb is found
        CAPTURE(bomb.size());
        REQUIRE(journalRecords.size() == static_cast<size_t>(1));
        REQUIRE(messageStreamReader.getSkippedByteCount() == bomb.size());
    });
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader finds a record that a damaged record holds in its payload",
                 "[MessageStreamReader][testRecordInPayload]")
{
    // payload of an outer record is the bytes of an intact inner record
    MessageJournal::JournalRecord outer = getRecord(0);
    const MessageJournal::JournalRecord inner = getRecord(9);
    outer.payload = MessageJournal::getJournalRecordBytes(inner);
    std::vector<uint8_t> bytes = MessageJournal::getJournalRecordBytes(outer);

    // the outer record is read as it is, the inner one stays in its payload
    {
        MessageStreamReader::MessageStreamReader messageStreamReader;
        messageStreamReader.feed(bytes.data(), bytes.size());
        std::vector<MessageJournal::JournalRecord> journalRecords;
        REQUIRE(takeRecords(messageStreamReader, journalRecords)
                == Definitions::MessageStatusType::TRUNCATED);
        REQUIRE(journalRecords.size() == static_cast<size_t>(1));
        REQUIRE(journalRecords.front().sequence == outer.sequence);
    }

    // the outer record is damaged: the resynchronisation takes the inner record for a record of the stream
    bytes.at(2) = static_cast<uint8_t>(bytes.at(2) ^ 0x01);
    MessageStreamReader::MessageStreamReader messageStreamReader;
    messageStreamReader.feed(bytes.data(), bytes.size());
    std::vector<MessageJournal::JournalRecord> journalRecords;
    REQUIRE(takeRecords(messageStreamReader, journalRecords)
            == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(journalRecords.size() == static_cast<size_t>(1));
    REQUIRE(journalRecords.front().sequence == inner.sequence);
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader clear forgets bytes and counters",
                 "[MessageStreamReader][testClear]")
{
    // read one record, skip a byte and keep a torn record
    const std::vector<uint8_t> intact = MessageJournal::getJournalRecordBytes(getRecord(0));
    std::vector<uint8_t> bytes = {0x00};
    bytes.insert(bytes.end(), intact.cbegin(), intact.cend());
    bytes.insert(bytes.end(), intact.cbegin(), intact.cbegin() + 4);
    MessageStreamReader::MessageStreamReader messageStreamReader;
    messageStreamReader.feed(bytes.data(), bytes.size());
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(1));
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(4));
    REQUIRE(messageStreamReader.getRecordCount() == static_cast<uint64_t>(1));

    // clear forgets all of it, the end of the stream too
    messageStreamReader.endStream();
    messageStreamReader.clear();
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(0));
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(0));
    REQUIRE(messageStreamReader.getRecordCount() == static_cast<uint64_t>(0));

    // the reader waits for bytes again and reads a record that arrives in two pieces
    messageStreamReader.feed(intact.data(), 4);
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(0));
    messageStreamReader.feed(intact.data() + 4, intact.size() - 4);
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader starts a new stream with bytes after the end",
                 "[MessageStreamReader][testFeedAfterEnd]")
{
    // end the stream with a torn record
    const std::vector<uint8_t> intact = MessageJournal::getJournalRecordBytes(getRecord(0));
    MessageStreamReader::MessageStreamReader messageStreamReader;
    messageStreamReader.feed(intact.data(), 5);
    messageStreamReader.endStream();
    MessageJournal::JournalRecord journalRecord;
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(5));

    // new bytes wait for their rest again
    messageStreamReader.feed(intact.data(), 5);
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageStreamReader.getBufferedSize() == static_cast<size_t>(5));
    messageStreamReader.feed(intact.data() + 5, intact.size() - 5);
    REQUIRE(messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(5));
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader reads many records from 1-byte feeds",
                 "[MessageStreamReader][testManyRecords]")
{
    // 1500 records, one byte at a time
    static constexpr uint64_t recordCount = 1500;
    const std::vector<uint8_t> bytes = getStreamBytes(recordCount);
    MessageStreamReader::MessageStreamReader messageStreamReader;
    uint64_t taken = 0;
    std::for_each(bytes.cbegin(), bytes.cend(), [&messageStreamReader, &taken](const uint8_t byte) {
        messageStreamReader.feed(&byte, 1);
        MessageJournal::JournalRecord journalRecord;
        while (messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED) {
            ++taken;
            REQUIRE(journalRecord.sequence == taken);
        }
    });
    REQUIRE(taken == recordCount);
    REQUIRE(messageStreamReader.getRecordCount() == recordCount);
    REQUIRE(messageStreamReader.getSkippedByteCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestMessageStreamReader,
                 "Message stream reader keeps records that arrive as network packets",
                 "[MessageStreamReader][testPeerPackets]")
{
    // a sender writes records and a receiver gets them in packets of random size, the sender keeps going
    static constexpr uint32_t packetSeed = 7;
    static constexpr size_t maximumPacketSize = 40;
    static constexpr uint64_t recordCount = 100;
    MessageStreamReader::MessageStreamReader messageStreamReader;
    std::mt19937 generator(packetSeed);
    std::uniform_int_distribution<size_t> sizeDistribution(1, maximumPacketSize);
    std::vector<MessageJournal::JournalRecord> received;
    std::vector<uint8_t> pending;
    for (uint64_t index = 0; index < recordCount; ++index) {
        // the sender queues a record
        const std::vector<uint8_t> recordBytes = MessageJournal::getJournalRecordBytes(
            getRecord(index));
        pending.insert(pending.end(), recordBytes.cbegin(), recordBytes.cend());

        // the network delivers a packet
        const size_t size = std::min(sizeDistribution(generator), pending.size());
        messageStreamReader.feed(pending.data(), size);
        pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(size));
        REQUIRE(takeRecords(messageStreamReader, received)
                == Definitions::MessageStatusType::TRUNCATED);
    }

    // the rest of the queue arrives and every record is there in order
    messageStreamReader.feed(pending.data(), pending.size());
    REQUIRE(takeRecords(messageStreamReader, received) == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(received.size() == recordCount);
    for (uint64_t index = 0; index < recordCount; ++index) {
        CAPTURE(index);
        REQUIRE(received.at(index).sequence == index + 1);
        REQUIRE(received.at(index).payload == getRecord(index).payload);
    }
}
