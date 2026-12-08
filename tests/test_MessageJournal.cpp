#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/CRC32.h"
#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"
#include "../message/include/MessageJournal.h"
#include "../message/include/MessageWriter.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestMessageJournal
{
public:
    /*
     * Message journal test fixture.
     */
    TestMessageJournal()
        : path("netcom_test_message_journal.journal")
        , otherPath("netcom_test_message_journal_other.journal")
    {
        // start without files of an earlier run
        this->removeFiles();
    }
    ~TestMessageJournal()
    {
        // remove the files of the test
        this->removeFiles();
    }

    /*
     * Remove the journal files of the fixture.
     */
    void removeFiles() const
    {
        // a file that does not exist is not an error here
        [[maybe_unused]] const int firstResult = std::remove(this->path.c_str());
        [[maybe_unused]] const int secondResult = std::remove(this->otherPath.c_str());
    }

    /*
     * Get the bytes of a file, empty when it does not exist.
     */
    [[nodiscard]] static std::vector<uint8_t> readBytes(const std::string &path)
    {
        // read in binary mode
        std::ifstream file(path, std::ios::in | std::ios::binary);
        return std::vector<uint8_t>(std::istreambuf_iterator<char>(file),
                                    std::istreambuf_iterator<char>());
    }

    /*
     * Write bytes to a file, the old content goes.
     */
    static void writeBytes(const std::string &path, const std::vector<uint8_t> &bytes)
    {
        // write in binary mode
        std::ofstream file(path, std::ios::out | std::ios::trunc | std::ios::binary);
        file.write(reinterpret_cast<const char *>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    }

    /*
     * Append bytes to a file.
     */
    static void appendBytes(const std::string &path, const std::vector<uint8_t> &bytes)
    {
        // append in binary mode
        std::ofstream file(path, std::ios::out | std::ios::app | std::ios::binary);
        file.write(reinterpret_cast<const char *>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    }

    /*
     * Get a payload of the bytes of a small array with the number.
     */
    [[nodiscard]] static std::vector<uint8_t> getPayload(const uint64_t number)
    {
        // pack [number, "journal"]
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeArray(2);
        messageWriter.writeUint(number);
        messageWriter.writeString("journal");
        return messageWriter.getBytes();
    }

    /*
     * Append records to the journal, the type and the wall time follow the number.
     */
    static void appendRecords(MessageJournal::MessageJournal &messageJournal,
                              const uint64_t first,
                              const uint64_t count)
    {
        // append one record per number
        for (uint64_t number = first; number < first + count; ++number) {
            REQUIRE(messageJournal.append(static_cast<uint16_t>(number % 5),
                                          1700000000000ms + std::chrono::milliseconds(number),
                                          getPayload(number)));
        }
    }

    // delete copy and move operators
    TestMessageJournal(const TestMessageJournal &other) = delete;
    TestMessageJournal &operator=(const TestMessageJournal &other) = delete;
    TestMessageJournal(TestMessageJournal &&other) noexcept = delete;
    TestMessageJournal &operator=(TestMessageJournal &&other) noexcept = delete;

protected:
    const std::string path;      // journal file of a test
    const std::string otherPath; // second journal file of a test
};

TEST_CASE_METHOD(TestMessageJournal,
                 "Journal record has no content by default",
                 "[MessageJournal][testDefaultRecord]")
{
    // check the empty record
    const MessageJournal::JournalRecord journalRecord;
    REQUIRE(journalRecord.sequence == static_cast<uint64_t>(0));
    REQUIRE(journalRecord.wallTime == 0ms);
    REQUIRE(journalRecord.recordType == 0);
    REQUIRE(journalRecord.payload.empty());
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Journal record bytes are the five fields with the CRC32 of the first four",
                 "[MessageJournal][testRecordBytes]")
{
    // record of the Python reference: sequence 1, time 1700000000000, type 3, payload C0
    MessageJournal::JournalRecord journalRecord;
    journalRecord.sequence = 1;
    journalRecord.wallTime = 1700000000000ms;
    journalRecord.recordType = 3;
    journalRecord.payload = {0xC0};
    const std::vector<uint8_t> golden = {0x95, 0x01, 0xCF, 0x00, 0x00, 0x01, 0x8B,
                                         0xCF, 0xE5, 0x68, 0x00, 0x03, 0xC4, 0x01,
                                         0xC0, 0xCE, 0x6D, 0x34, 0x3F, 0x0B};
    REQUIRE(MessageJournal::getJournalRecordBytes(journalRecord) == golden);

    // the CRC32 covers the bytes between the array header and the CRC32 field
    REQUIRE(CRC32::getCRC32(golden.data() + 1, golden.size() - 6)
            == static_cast<uint32_t>(0x6D343F0B));
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Journal record bytes use the smallest format of every field",
                 "[MessageJournal][testRecordBytesFormats]")
{
    // sequence 300, time before 1970, type 65535 and no payload
    MessageJournal::JournalRecord journalRecord;
    journalRecord.sequence = 300;
    journalRecord.wallTime = -1ms;
    journalRecord.recordType = 65535;
    const std::vector<uint8_t> golden
        = {0x95, 0xCD, 0x01, 0x2C, 0xFF, 0xCD, 0xFF, 0xFF, 0xC4, 0x00, 0xCE, 0x51, 0x7C, 0x04, 0x37};
    REQUIRE(MessageJournal::getJournalRecordBytes(journalRecord) == golden);

    // the largest sequence takes nine bytes
    journalRecord.sequence = std::numeric_limits<uint64_t>::max();
    journalRecord.wallTime = 0ms;
    journalRecord.recordType = 0;
    const std::vector<uint8_t> largest = {0x95,
                                          0xCF,
                                          0xFF,
                                          0xFF,
                                          0xFF,
                                          0xFF,
                                          0xFF,
                                          0xFF,
                                          0xFF,
                                          0xFF,
                                          0x00,
                                          0x00,
                                          0xC4,
                                          0x00,
                                          0xCE,
                                          0x84,
                                          0x82,
                                          0x2C,
                                          0x47};
    REQUIRE(MessageJournal::getJournalRecordBytes(journalRecord) == largest);
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Journal record bytes are empty for a payload above the maximum binary size",
                 "[MessageJournal][testRecordBytesLimit]")
{
    // payload at the limit fits
    MessageJournal::JournalRecord journalRecord;
    journalRecord.sequence = 1;
    journalRecord.payload.assign(Settings::MaximumBinarySize, 0x5A);
    const std::vector<uint8_t> bytes = MessageJournal::getJournalRecordBytes(journalRecord);
    REQUIRE_FALSE(bytes.empty());
    REQUIRE(bytes.size() <= Settings::MaximumMessageSize);

    // one byte more does not
    journalRecord.payload.push_back(0x5A);
    REQUIRE(MessageJournal::getJournalRecordBytes(journalRecord).empty());
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal starts with sequence 1 and creates its file",
                 "[MessageJournal][testOpen]")
{
    // a journal is closed until it is opened
    MessageJournal::MessageJournal messageJournal(path, true);
    REQUIRE_FALSE(messageJournal.getOpened());
    REQUIRE(messageJournal.getPath() == path);
    REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(1));

    // opening creates an empty file
    REQUIRE(messageJournal.open());
    REQUIRE(messageJournal.getOpened());
    REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(1));
    REQUIRE(readBytes(path).empty());
    std::ifstream file(path, std::ios::in | std::ios::binary);
    REQUIRE(file.is_open());

    // opening again changes nothing
    REQUIRE(messageJournal.open());
    REQUIRE(messageJournal.getOpened());
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal does not open a file in a directory that does not exist",
                 "[MessageJournal][testOpenFails]")
{
    // the directory is not there
    MessageJournal::MessageJournal messageJournal("netcom_no_such_directory/test.journal", true);
    REQUIRE_FALSE(messageJournal.open());
    REQUIRE_FALSE(messageJournal.getOpened());

    // nothing can be done with a journal that is not open
    REQUIRE_FALSE(messageJournal.append(1, 0ms, std::vector<uint8_t>{0xC0}));
    REQUIRE_FALSE(messageJournal.flush());
    REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(1));
    messageJournal.close();
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal refuses records before it is opened and after it is closed",
                 "[MessageJournal][testClosed]")
{
    // a journal that was never opened
    MessageJournal::MessageJournal messageJournal(path, true);
    REQUIRE_FALSE(messageJournal.append(1, 0ms, getPayload(1)));
    REQUIRE_FALSE(messageJournal.flush());

    // a journal that was closed
    REQUIRE(messageJournal.open());
    REQUIRE(messageJournal.append(1, 0ms, getPayload(1)));
    messageJournal.close();
    REQUIRE_FALSE(messageJournal.getOpened());
    REQUIRE_FALSE(messageJournal.append(1, 0ms, getPayload(2)));
    REQUIRE_FALSE(messageJournal.flush());
    REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(2));

    // closing twice is harmless
    messageJournal.close();
    REQUIRE_FALSE(messageJournal.getOpened());
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal appends records with the next sequence",
                 "[MessageJournal][testAppend]")
{
    // append five records
    MessageJournal::MessageJournal messageJournal(path, true);
    REQUIRE(messageJournal.open());
    appendRecords(messageJournal, 0, 5);
    REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(6));
    messageJournal.close();

    // the file holds the five records in order
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 99;
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.size() == static_cast<size_t>(5));
    REQUIRE(skippedByteCount == static_cast<size_t>(0));
    for (uint64_t index = 0; index < 5; ++index) {
        REQUIRE(journalRecords.at(index).sequence == index + 1);
        REQUIRE(journalRecords.at(index).recordType == index % 5);
        REQUIRE(journalRecords.at(index).wallTime
                == 1700000000000ms + std::chrono::milliseconds(index));
        REQUIRE(journalRecords.at(index).payload == getPayload(index));
    }

    // the file bytes are the record bytes one after the other
    std::vector<uint8_t> expected;
    std::for_each(journalRecords.cbegin(),
                  journalRecords.cend(),
                  [&expected](const MessageJournal::JournalRecord &journalRecord) {
                      const std::vector<uint8_t> bytes = MessageJournal::getJournalRecordBytes(
                          journalRecord);
                      expected.insert(expected.end(), bytes.cbegin(), bytes.cend());
                  });
    REQUIRE(readBytes(path) == expected);
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal keeps wall time, record type and payload bytes as they are",
                 "[MessageJournal][testFieldValues]")
{
    // values that stress the encoding: negative time, largest type, bytes that text mode would change
    const std::vector<uint8_t> payload = {0x00, 0x0A, 0x0D, 0x1A, 0x0D, 0x0A, 0xFF, 0x95, 0x00};
    MessageJournal::MessageJournal messageJournal(path, true);
    REQUIRE(messageJournal.open());
    REQUIRE(messageJournal.append(65535, -86400000ms, payload));
    REQUIRE(messageJournal.append(0, 0ms, std::vector<uint8_t>()));
    REQUIRE(messageJournal.append(1, std::chrono::milliseconds::max(), payload));
    messageJournal.close();

    // the records come back unchanged
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(skippedByteCount == static_cast<size_t>(0));
    REQUIRE(journalRecords.size() == static_cast<size_t>(3));
    REQUIRE(journalRecords.at(0).recordType == 65535);
    REQUIRE(journalRecords.at(0).wallTime == -86400000ms);
    REQUIRE(journalRecords.at(0).payload == payload);
    REQUIRE(journalRecords.at(1).payload.empty());
    REQUIRE(journalRecords.at(2).wallTime == std::chrono::milliseconds::max());
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal refuses a payload above the maximum binary size",
                 "[MessageJournal][testAppendTooLarge]")
{
    // a payload of the largest size is written
    MessageJournal::MessageJournal messageJournal(path, true);
    REQUIRE(messageJournal.open());
    REQUIRE(messageJournal.append(1, 0ms, std::vector<uint8_t>(Settings::MaximumBinarySize, 0x11)));

    // one byte more is refused and does not use a sequence
    REQUIRE_FALSE(
        messageJournal.append(1, 0ms, std::vector<uint8_t>(Settings::MaximumBinarySize + 1, 0x11)));
    REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(2));
    REQUIRE(messageJournal.append(1, 0ms, getPayload(2)));
    messageJournal.close();

    // the file holds the two records that were accepted
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.size() == static_cast<size_t>(2));
    REQUIRE(journalRecords.at(0).payload.size() == Settings::MaximumBinarySize);
    REQUIRE(journalRecords.at(1).sequence == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal flushes every record when it is told to",
                 "[MessageJournal][testFlushEveryRecord]")
{
    // every record is in the file at once, before the journal is closed
    MessageJournal::MessageJournal messageJournal(path, true);
    REQUIRE(messageJournal.open());
    for (uint64_t number = 0; number < 3; ++number) {
        REQUIRE(messageJournal.append(1, 0ms, getPayload(number)));
        std::vector<MessageJournal::JournalRecord> journalRecords;
        size_t skippedByteCount = 0;
        REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
        REQUIRE(journalRecords.size() == number + 1);
        REQUIRE(skippedByteCount == static_cast<size_t>(0));
    }
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal hands over its records on flush, on close and on destruction",
                 "[MessageJournal][testFlush]")
{
    // flush by hand
    {
        MessageJournal::MessageJournal messageJournal(path, false);
        REQUIRE(messageJournal.open());
        appendRecords(messageJournal, 0, 3);
        REQUIRE(messageJournal.flush());
        const std::vector<uint8_t> bytes = readBytes(path);
        REQUIRE_FALSE(bytes.empty());
        std::vector<MessageJournal::JournalRecord> journalRecords;
        size_t skippedByteCount = 0;
        REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
        REQUIRE(journalRecords.size() == static_cast<size_t>(3));

        // flush on close, the journal goes out of scope without it
        appendRecords(messageJournal, 3, 2);
    }

    // the destructor flushed the last two records
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.size() == static_cast<size_t>(5));
    REQUIRE(skippedByteCount == static_cast<size_t>(0));

    // close flushes too
    MessageJournal::MessageJournal messageJournal(path, false);
    REQUIRE(messageJournal.open());
    appendRecords(messageJournal, 5, 1);
    messageJournal.close();
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.size() == static_cast<size_t>(6));
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal continues the sequence of an existing file",
                 "[MessageJournal][testReopen]")
{
    // write three records and close
    {
        MessageJournal::MessageJournal messageJournal(path, true);
        REQUIRE(messageJournal.open());
        appendRecords(messageJournal, 0, 3);
    }

    // the next journal continues after the last record
    MessageJournal::MessageJournal messageJournal(path, true);
    REQUIRE(messageJournal.open());
    REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(4));
    appendRecords(messageJournal, 3, 2);
    messageJournal.close();

    // a journal that opens after a close of the same object continues too
    REQUIRE(messageJournal.open());
    REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(6));
    appendRecords(messageJournal, 5, 1);
    messageJournal.close();

    // the sequence has no gap
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.size() == static_cast<size_t>(6));
    for (uint64_t index = 0; index < 6; ++index) {
        REQUIRE(journalRecords.at(index).sequence == index + 1);
    }
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal continues after a torn tail and reads on after it",
                 "[MessageJournal][testTornTailThenAppend]")
{
    // three records and the first bytes of a fourth that a crash left
    {
        MessageJournal::MessageJournal messageJournal(path, true);
        REQUIRE(messageJournal.open());
        appendRecords(messageJournal, 0, 3);
    }
    MessageJournal::JournalRecord fourth;
    fourth.sequence = 4;
    fourth.payload = getPayload(3);
    const std::vector<uint8_t> fourthBytes = MessageJournal::getJournalRecordBytes(fourth);
    static constexpr size_t tornSize = 9;
    appendBytes(path,
                std::vector<uint8_t>(fourthBytes.cbegin(),
                                     fourthBytes.cbegin() + static_cast<std::ptrdiff_t>(tornSize)));

    // the reader sees three records and a torn tail
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.size() == static_cast<size_t>(3));
    REQUIRE(skippedByteCount == tornSize);

    // the journal continues after the last intact record, behind the torn bytes
    MessageJournal::MessageJournal messageJournal(path, true);
    REQUIRE(messageJournal.open());
    REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(4));
    appendRecords(messageJournal, 3, 2);
    messageJournal.close();

    // the reader skips the torn bytes and finds the new records
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.size() == static_cast<size_t>(5));
    REQUIRE(skippedByteCount == tornSize);
    REQUIRE(journalRecords.at(3).sequence == static_cast<uint64_t>(4));
    REQUIRE(journalRecords.at(4).sequence == static_cast<uint64_t>(5));
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal finds the records that follow a torn tail that wants more bytes",
                 "[MessageJournal][testTornTailWithLongPayload]")
{
    // the torn record claims the largest payload of the build, the records after it are shorter than that
    {
        MessageJournal::MessageJournal messageJournal(path, true);
        REQUIRE(messageJournal.open());
        appendRecords(messageJournal, 0, 2);
    }
    static constexpr size_t tornSize = 100;
    MessageJournal::JournalRecord torn;
    torn.sequence = 3;
    torn.payload.assign(Settings::MaximumBinarySize, 0x44);
    const std::vector<uint8_t> tornBytes = MessageJournal::getJournalRecordBytes(torn);
    REQUIRE(tornBytes.size() > tornSize);
    appendBytes(path,
                std::vector<uint8_t>(tornBytes.cbegin(),
                                     tornBytes.cbegin() + static_cast<std::ptrdiff_t>(tornSize)));
    {
        MessageJournal::MessageJournal messageJournal(path, true);
        REQUIRE(messageJournal.open());
        REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(3));
        appendRecords(messageJournal, 2, 3);
    }

    // the torn record is skipped and the three records behind it are read
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.size() == static_cast<size_t>(5));
    REQUIRE(skippedByteCount == tornSize);
    REQUIRE(journalRecords.back().sequence == static_cast<uint64_t>(5));
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal skips a corrupt record and continues after the last intact one",
                 "[MessageJournal][testCorruptRecord]")
{
    // three records, a bit of the second one flips
    {
        MessageJournal::MessageJournal messageJournal(path, true);
        REQUIRE(messageJournal.open());
        appendRecords(messageJournal, 0, 3);
    }
    std::vector<uint8_t> bytes = readBytes(path);
    const auto getRecordSize = [](const uint64_t number) {
        MessageJournal::JournalRecord journalRecord;
        journalRecord.sequence = number + 1;
        journalRecord.wallTime = 1700000000000ms + std::chrono::milliseconds(number);
        journalRecord.recordType = static_cast<uint16_t>(number % 5);
        journalRecord.payload = getPayload(number);
        return MessageJournal::getJournalRecordBytes(journalRecord).size();
    };
    const size_t firstSize = getRecordSize(0);
    const size_t secondSize = getRecordSize(1);
    REQUIRE(bytes.size() == firstSize + secondSize + getRecordSize(2));
    bytes.at(firstSize + secondSize / 2) = static_cast<uint8_t>(bytes.at(firstSize + secondSize / 2)
                                                                ^ 0x08);
    writeBytes(path, bytes);

    // the other two records are read and the corrupt one is counted
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.size() == static_cast<size_t>(2));
    REQUIRE(journalRecords.at(0).sequence == static_cast<uint64_t>(1));
    REQUIRE(journalRecords.at(1).sequence == static_cast<uint64_t>(3));
    REQUIRE(skippedByteCount == secondSize);

    // a new journal continues after the last intact record
    MessageJournal::MessageJournal messageJournal(path, true);
    REQUIRE(messageJournal.open());
    REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(4));
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal reads files without records",
                 "[MessageJournal][testReadWithoutRecords]")
{
    // a file that does not exist
    std::vector<MessageJournal::JournalRecord> journalRecords(3);
    size_t skippedByteCount = 99;
    REQUIRE_FALSE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.empty());
    REQUIRE(skippedByteCount == static_cast<size_t>(0));

    // an empty file
    writeBytes(path, std::vector<uint8_t>());
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.empty());
    REQUIRE(skippedByteCount == static_cast<size_t>(0));

    // a file of text
    const std::string text = "this is a text file, not a journal\n";
    writeBytes(path, std::vector<uint8_t>(text.cbegin(), text.cend()));
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.empty());
    REQUIRE(skippedByteCount == text.size());

    // a journal that opens on such a file starts with sequence 1
    MessageJournal::MessageJournal messageJournal(path, true);
    REQUIRE(messageJournal.open());
    REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal reads a journal of many records across the read chunks",
                 "[MessageJournal][testManyRecords]")
{
    // 3000 records are about 100 KB, many times the read chunk of the reader
    static constexpr uint64_t recordCount = 3000;
    {
        MessageJournal::MessageJournal messageJournal(path, false);
        REQUIRE(messageJournal.open());
        appendRecords(messageJournal, 0, recordCount);
    }
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.size() == recordCount);
    REQUIRE(skippedByteCount == static_cast<size_t>(0));
    for (uint64_t index = 0; index < recordCount; ++index) {
        REQUIRE(journalRecords.at(index).sequence == index + 1);
    }

    // torn tail of seven bytes: 2999 records and a report
    std::vector<uint8_t> bytes = readBytes(path);
    bytes.resize(bytes.size() - 7);
    writeBytes(path, bytes);
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.size() == recordCount - 1);
    MessageJournal::JournalRecord last;
    last.sequence = recordCount;
    last.wallTime = 1700000000000ms + std::chrono::milliseconds(recordCount - 1);
    last.recordType = static_cast<uint16_t>((recordCount - 1) % 5);
    last.payload = getPayload(recordCount - 1);
    REQUIRE(skippedByteCount == MessageJournal::getJournalRecordBytes(last).size() - 7);
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal is full after the largest sequence",
                 "[MessageJournal][testSequenceFull]")
{
    // a file whose last record has the largest sequence
    MessageJournal::JournalRecord journalRecord;
    journalRecord.sequence = std::numeric_limits<uint64_t>::max();
    journalRecord.payload = getPayload(1);
    writeBytes(path, MessageJournal::getJournalRecordBytes(journalRecord));

    // no sequence follows, the journal opens and refuses its records
    MessageJournal::MessageJournal messageJournal(path, true);
    REQUIRE(messageJournal.open());
    REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(0));
    REQUIRE_FALSE(messageJournal.append(1, 0ms, getPayload(2)));
    messageJournal.close();
    REQUIRE(readBytes(path) == MessageJournal::getJournalRecordBytes(journalRecord));

    // the record before the largest one still has a successor
    journalRecord.sequence = std::numeric_limits<uint64_t>::max() - 1;
    writeBytes(path, MessageJournal::getJournalRecordBytes(journalRecord));
    MessageJournal::MessageJournal lastJournal(path, true);
    REQUIRE(lastJournal.open());
    REQUIRE(lastJournal.getNextSequence() == std::numeric_limits<uint64_t>::max());
    REQUIRE(lastJournal.append(1, 0ms, getPayload(3)));
    REQUIRE(lastJournal.getNextSequence() == static_cast<uint64_t>(0));
    REQUIRE_FALSE(lastJournal.append(1, 0ms, getPayload(4)));
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal takes the sequence after the last record of the file",
                 "[MessageJournal][testSequenceFromLastRecord]")
{
    // a file that was written by something else and has a gap in its sequence
    MessageJournal::JournalRecord journalRecord;
    journalRecord.payload = getPayload(1);
    std::vector<uint8_t> bytes;
    const std::vector<uint64_t> sequences = {7, 9, 20};
    std::for_each(sequences.cbegin(),
                  sequences.cend(),
                  [&journalRecord, &bytes](const uint64_t sequence) {
                      journalRecord.sequence = sequence;
                      const std::vector<uint8_t> recordBytes = MessageJournal::getJournalRecordBytes(
                          journalRecord);
                      bytes.insert(bytes.end(), recordBytes.cbegin(), recordBytes.cend());
                  });
    writeBytes(path, bytes);

    // the next record follows the last one
    MessageJournal::MessageJournal messageJournal(path, true);
    REQUIRE(messageJournal.open());
    REQUIRE(messageJournal.getNextSequence() == static_cast<uint64_t>(21));
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal carries envelopes between a writer and a reader",
                 "[MessageJournal][testEnvelopePayload]")
{
    // a writer journals the bytes of the envelopes that it sends
    {
        MessageJournal::MessageJournal messageJournal(path, true);
        REQUIRE(messageJournal.open());
        for (uint64_t requestId = 1; requestId <= 4; ++requestId) {
            const Envelope::Envelope envelope(0x0102,
                                              requestId,
                                              1700000000000ms,
                                              getPayload(requestId));
            REQUIRE(envelope.getValid());
            REQUIRE(messageJournal.append(static_cast<uint16_t>(envelope.getMessageType()),
                                          envelope.getSentTime(),
                                          envelope.getBytes()));
        }
    }

    // a reader replays them: the envelope in every payload is the one that was sent
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
    REQUIRE(journalRecords.size() == static_cast<size_t>(4));
    for (uint64_t index = 0; index < 4; ++index) {
        const Envelope::Envelope envelope(journalRecords.at(index).payload.data(),
                                          journalRecords.at(index).payload.size());
        REQUIRE(envelope.getValid());
        REQUIRE(envelope.getRequestId() == index + 1);
        REQUIRE(envelope.getMessageType() == journalRecords.at(index).recordType);
        REQUIRE(envelope.getSentTime() == journalRecords.at(index).wallTime);
        REQUIRE(envelope.getBody() == getPayload(index + 1));
    }
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journal can be read while it is written",
                 "[MessageJournal][testReadWhileWriting]")
{
    // the reader sees every flushed record, the writer goes on
    MessageJournal::MessageJournal messageJournal(path, true);
    REQUIRE(messageJournal.open());
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t skippedByteCount = 0;
    for (uint64_t round = 1; round <= 4; ++round) {
        appendRecords(messageJournal, (round - 1) * 10, 10);
        REQUIRE(MessageJournal::readJournalRecords(path, journalRecords, skippedByteCount));
        REQUIRE(journalRecords.size() == round * 10);
        REQUIRE(skippedByteCount == static_cast<size_t>(0));
    }
}

TEST_CASE_METHOD(TestMessageJournal,
                 "Message journals of two threads write their own files",
                 "[MessageJournal][testThreads]")
{
    // every journal belongs to the thread that uses it, two threads use two journals
    static constexpr uint64_t recordCount = 200;
    const auto writeJournal = [](const std::string &journalPath, const uint16_t recordType) {
        // journal must open, the check of the file finds a failure (REQUIRE belongs to the main thread)
        MessageJournal::MessageJournal messageJournal(journalPath, false);
        if (!messageJournal.open()) {
            return;
        }

        // append the records, the first failure ends the thread
        for (uint64_t number = 0; number < recordCount; ++number) {
            if (!messageJournal.append(recordType, 0ms, getPayload(number))) {
                return;
            }
        }
    };
    std::thread firstThread(writeJournal, path, static_cast<uint16_t>(1));
    std::thread secondThread(writeJournal, otherPath, static_cast<uint16_t>(2));
    firstThread.join();
    secondThread.join();

    // each file holds the records of its own thread
    const std::vector<std::string> journalPaths = {path, otherPath};
    std::for_each(journalPaths.cbegin(), journalPaths.cend(), [this](const std::string &journalPath) {
        std::vector<MessageJournal::JournalRecord> journalRecords;
        size_t skippedByteCount = 0;
        REQUIRE(MessageJournal::readJournalRecords(journalPath, journalRecords, skippedByteCount));
        REQUIRE(journalRecords.size() == recordCount);
        REQUIRE(skippedByteCount == static_cast<size_t>(0));
        REQUIRE(journalRecords.front().recordType == (journalPath == path ? 1 : 2));
    });
}
