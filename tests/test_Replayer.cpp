#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/fleet/include/RecordingIndex.h"
#include "../apps/fleet/include/ReplayHandler.h"
#include "../apps/fleet/include/Replayer.h"
#include "../core/include/Settings.h"
#include "../message/include/MessageJournal.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

class MockReplayHandler final : public ReplayHandler::ReplayHandler
{
public:
    /*
     * Replay handler double that keeps every record and every skip.
     */
    MockReplayHandler()
        : ReplayHandler::ReplayHandler()
        , journalRecords()
        , skippedFileNames()
        , skippedOffsets()
        , skippedByteCounts()
    {}
    ~MockReplayHandler() final = default;

    // delete copy and move operators
    MockReplayHandler(const MockReplayHandler &other) = delete;
    MockReplayHandler &operator=(const MockReplayHandler &other) = delete;
    MockReplayHandler(MockReplayHandler &&other) noexcept = delete;
    MockReplayHandler &operator=(MockReplayHandler &&other) noexcept = delete;

    /*
     * Keep a record.
     */
    void onReplayedRecord(const MessageJournal::JournalRecord &journalRecord) final
    {
        // keep the record
        this->journalRecords.push_back(journalRecord);
    }

    /*
     * Keep a skip.
     */
    void onSkippedBytes(const std::string &fileName, uint64_t offset, uint64_t byteCount) final
    {
        // keep the skip
        this->skippedFileNames.push_back(fileName);
        this->skippedOffsets.push_back(offset);
        this->skippedByteCounts.push_back(byteCount);
    }

public:
    std::vector<MessageJournal::JournalRecord> journalRecords; // records in their order
    std::vector<std::string> skippedFileNames;                 // file of every skip
    std::vector<uint64_t> skippedOffsets;                      // offset of every skip
    std::vector<uint64_t> skippedByteCounts;                   // bytes of every skip
};

} // namespace

class TestReplayer
{
public:
    /*
     * Replayer test fixture: recordings written with MessageJournal in the directory that CMake creates.
     */
    TestReplayer()
        : directory(NETCOM_TEST_FLEET_DIRECTORY)
        , mockReplayHandler()
    {
        // start without the files of an earlier run
        this->removeRecording();
    }
    ~TestReplayer()
    {
        // leave the directory as it was
        this->removeRecording();
    }

    /*
     * Remove the index, its temporary file and the journal files that a test can name.
     */
    void removeRecording() const
    {
        // iterate over the file numbers that the tests use
        const RecordingIndex::RecordingIndex recordingIndex(this->directory);
        for (size_t fileNumber = 1; fileNumber <= MaximumFileNumber; ++fileNumber) {
            std::string digits = std::to_string(fileNumber);
            digits.insert(0, FileNumberDigitCount - digits.size(), '0');
            const std::string fileName = "fleet-" + digits + ".journal";
            [[maybe_unused]] const int removeResult = std::remove(
                recordingIndex.getPath(fileName).c_str());
        }
        [[maybe_unused]] const int indexResult = std::remove(
            recordingIndex.getPath("fleet.index").c_str());
        [[maybe_unused]] const int temporaryResult = std::remove(
            recordingIndex.getPath("fleet.index.tmp").c_str());
    }

    /*
     * Get the record with the number n, its time is the base time plus 100 ms per number.
     */
    [[nodiscard]] MessageJournal::JournalRecord getRecord(const uint64_t sequence,
                                                          const size_t number,
                                                          const size_t payloadSize) const
    {
        // the payload names the number
        MessageJournal::JournalRecord journalRecord;
        journalRecord.sequence = sequence;
        journalRecord.wallTime = BaseWallTime
                                 + std::chrono::milliseconds(100 * static_cast<int64_t>(number));
        journalRecord.recordType = RecordType;
        journalRecord.payload.assign(payloadSize, static_cast<uint8_t>(number));
        return journalRecord;
    }

    /*
     * Write the files of a recording with the numbers of the records of each, and the index that names them.
     */
    void writeRecording(const std::vector<size_t> &recordCounts, const size_t payloadSize = 16) const
    {
        // one journal file and one index line per file
        RecordingIndex::RecordingIndex recordingIndex(this->directory);
        REQUIRE(recordingIndex.load());
        size_t number = 0;
        for (size_t fileIndex = 0; fileIndex < recordCounts.size(); ++fileIndex) {
            const std::string fileName = recordingIndex.addFile();
            MessageJournal::MessageJournal messageJournal(recordingIndex.getPath(fileName), false);
            REQUIRE(messageJournal.open());
            for (size_t record = 0; record < recordCounts.at(fileIndex); ++record) {
                const MessageJournal::JournalRecord journalRecord
                    = this->getRecord(messageJournal.getNextSequence(), number, payloadSize);
                REQUIRE(messageJournal.append(journalRecord.recordType,
                                              journalRecord.wallTime,
                                              journalRecord.payload));
                recordingIndex.addRecord(journalRecord.wallTime);
                ++number;
            }
            messageJournal.close();
        }
        REQUIRE(recordingIndex.save());
    }

    /*
     * Get the bytes of a file of the directory.
     */
    [[nodiscard]] std::vector<char> readBytes(const std::string &fileName) const
    {
        // read the whole file
        const RecordingIndex::RecordingIndex recordingIndex(this->directory);
        std::ifstream stream(recordingIndex.getPath(fileName), std::ios::in | std::ios::binary);
        REQUIRE(stream.is_open());
        return std::vector<char>((std::istreambuf_iterator<char>(stream)),
                                 std::istreambuf_iterator<char>());
    }

    /*
     * Replace the bytes of a file of the directory.
     */
    void writeBytes(const std::string &fileName, const std::vector<char> &bytes) const
    {
        // write the whole file
        const RecordingIndex::RecordingIndex recordingIndex(this->directory);
        std::ofstream stream(recordingIndex.getPath(fileName),
                             std::ios::out | std::ios::binary | std::ios::trunc);
        stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        stream.close();
        REQUIRE(stream.good());
    }

    /*
     * Get the size of the bytes of a record with the sequence, the number and the payload size.
     */
    [[nodiscard]] size_t getRecordSize(const uint64_t sequence,
                                       const size_t number,
                                       const size_t payloadSize) const
    {
        // expose the bytes of the encoded record
        return MessageJournal::getJournalRecordBytes(this->getRecord(sequence, number, payloadSize))
            .size();
    }

    // delete copy and move operators
    TestReplayer(const TestReplayer &other) = delete;
    TestReplayer &operator=(const TestReplayer &other) = delete;
    TestReplayer(TestReplayer &&other) noexcept = delete;
    TestReplayer &operator=(TestReplayer &&other) noexcept = delete;

protected:
    static constexpr size_t MaximumFileNumber = 16; // highest journal file number that a test uses
    static constexpr size_t FileNumberDigitCount = 6; // digits of a journal file number
    static constexpr uint16_t RecordType = 0x0303;    // record type of the test records
    static constexpr std::chrono::milliseconds BaseWallTime
        = 1700000000000ms; // wall time of the first record

protected:
    const std::string directory;         // directory of the recording, it exists
    MockReplayHandler mockReplayHandler; // handler that keeps the records
};

TEST_CASE_METHOD(TestReplayer,
                 "Every record of every file comes back in its order",
                 "[Replayer][testReplayAll]")
{
    // three files of three, two and four records
    writeRecording({3, 2, 4});
    Replayer::Replayer replayer(directory, mockReplayHandler);
    REQUIRE(replayer.open());
    REQUIRE(replayer.getFileCount() == static_cast<size_t>(3));

    // replay without pacing, the recording ends in the call
    REQUIRE_FALSE(replayer.replay(0ms, 0));
    REQUIRE(replayer.getRecordCount() == static_cast<uint64_t>(9));
    REQUIRE(mockReplayHandler.journalRecords.size() == static_cast<size_t>(9));
    for (size_t number = 0; number < mockReplayHandler.journalRecords.size(); ++number) {
        CAPTURE(number);
        const MessageJournal::JournalRecord &journalRecord = mockReplayHandler.journalRecords.at(
            number);
        REQUIRE(journalRecord.payload == std::vector<uint8_t>(16, static_cast<uint8_t>(number)));
        REQUIRE(journalRecord.wallTime
                == BaseWallTime + std::chrono::milliseconds(100 * static_cast<int64_t>(number)));
        REQUIRE(journalRecord.recordType == RecordType);
    }
    REQUIRE(replayer.getSkippedByteCount() == static_cast<uint64_t>(0));
    REQUIRE(replayer.getSkipCount() == static_cast<uint64_t>(0));
    REQUIRE(mockReplayHandler.skippedFileNames.empty());

    // a call after the end stays at the end
    REQUIRE_FALSE(replayer.replay(10s, 0));
    REQUIRE(replayer.getRecordCount() == static_cast<uint64_t>(9));
}

TEST_CASE_METHOD(TestReplayer,
                 "Records come at their original pace divided by the speed",
                 "[Replayer][testPacing]")
{
    // five records 100 ms apart
    writeRecording({3, 2});
    Replayer::Replayer replayer(directory, mockReplayHandler);
    REQUIRE(replayer.open());

    // the first call sets the start and hands out the first record
    REQUIRE(replayer.replay(5000ms, 1));
    REQUIRE(mockReplayHandler.journalRecords.size() == static_cast<size_t>(1));

    // the next record falls due 100 ms later, not before
    REQUIRE(replayer.replay(5099ms, 1));
    REQUIRE(mockReplayHandler.journalRecords.size() == static_cast<size_t>(1));
    REQUIRE(replayer.replay(5100ms, 1));
    REQUIRE(mockReplayHandler.journalRecords.size() == static_cast<size_t>(2));

    // a late call hands out every record that is due
    REQUIRE(replayer.replay(5300ms, 1));
    REQUIRE(mockReplayHandler.journalRecords.size() == static_cast<size_t>(4));

    // the speed may change between the calls, the last record falls due at 200 ms with speed 2
    REQUIRE_FALSE(replayer.replay(5300ms, 2));
    REQUIRE(mockReplayHandler.journalRecords.size() == static_cast<size_t>(5));

    // a speed of 4 divides the 100 ms by four
    MockReplayHandler fastHandler;
    Replayer::Replayer fastReplayer(directory, fastHandler);
    REQUIRE(fastReplayer.open());
    REQUIRE(fastReplayer.replay(1000ms, 4));
    REQUIRE(fastHandler.journalRecords.size() == static_cast<size_t>(1));
    REQUIRE(fastReplayer.replay(1024ms, 4));
    REQUIRE(fastHandler.journalRecords.size() == static_cast<size_t>(1));
    REQUIRE(fastReplayer.replay(1025ms, 4));
    REQUIRE(fastHandler.journalRecords.size() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestReplayer,
                 "Speed 0 replays as fast as the records can be read",
                 "[Replayer][testFastReplay]")
{
    // a hundred records 100 ms apart would take ten seconds at the original pace
    writeRecording({50, 50});
    Replayer::Replayer replayer(directory, mockReplayHandler);
    REQUIRE(replayer.open());
    REQUIRE(replayer.replay(0ms, 1));
    REQUIRE(mockReplayHandler.journalRecords.size() == static_cast<size_t>(1));

    // speed 0 hands out the rest at the same time
    REQUIRE_FALSE(replayer.replay(0ms, 0));
    REQUIRE(mockReplayHandler.journalRecords.size() == static_cast<size_t>(100));
    REQUIRE(replayer.getRecordCount() == static_cast<uint64_t>(100));
}

TEST_CASE_METHOD(TestReplayer,
                 "Records larger than a read chunk cross the chunk boundaries",
                 "[Replayer][testLargeRecords]")
{
    // the journal refuses a record above the maximum message size, which the small-limit build keeps small
    static constexpr size_t largePayloadSize = 40000;
    if (Settings::MaximumMessageSize < largePayloadSize) {
        SKIP("The maximum message size of this build is below the large records");
    }

    // three large records come back whole
    writeRecording({3}, largePayloadSize);
    Replayer::Replayer replayer(directory, mockReplayHandler);
    REQUIRE(replayer.open());
    REQUIRE_FALSE(replayer.replay(0ms, 0));
    REQUIRE(mockReplayHandler.journalRecords.size() == static_cast<size_t>(3));
    REQUIRE(mockReplayHandler.journalRecords.at(2).payload
            == std::vector<uint8_t>(largePayloadSize, static_cast<uint8_t>(2)));
}

TEST_CASE_METHOD(TestReplayer,
                 "One corrupt byte skips one record, reports its offset and the replay resumes",
                 "[Replayer][testCorruptRecord]")
{
    // five records in one file
    writeRecording({5});
    const std::string fileName = "fleet-000001.journal";
    size_t damagedOffset = 0;
    for (size_t number = 0; number < 2; ++number) {
        damagedOffset += getRecordSize(number + 1, number, 16);
    }
    const size_t damagedSize = getRecordSize(3, 2, 16);

    // flip one byte inside the payload of the third record
    std::vector<char> bytes = readBytes(fileName);
    const size_t damagedIndex = damagedOffset + damagedSize / 2;
    bytes.at(damagedIndex) = static_cast<char>(bytes.at(damagedIndex) ^ 0x55);
    writeBytes(fileName, bytes);

    // the replay goes on after the damaged record
    Replayer::Replayer replayer(directory, mockReplayHandler);
    REQUIRE(replayer.open());
    REQUIRE_FALSE(replayer.replay(0ms, 0));
    REQUIRE(mockReplayHandler.journalRecords.size() == static_cast<size_t>(4));
    REQUIRE(mockReplayHandler.journalRecords.at(1).payload
            == std::vector<uint8_t>(16, static_cast<uint8_t>(1)));
    REQUIRE(mockReplayHandler.journalRecords.at(2).payload
            == std::vector<uint8_t>(16, static_cast<uint8_t>(3)));

    // the skip names the file, the offset of the damaged record and its bytes
    REQUIRE(mockReplayHandler.skippedFileNames == std::vector<std::string>({fileName}));
    REQUIRE(mockReplayHandler.skippedOffsets == std::vector<uint64_t>({damagedOffset}));
    REQUIRE(mockReplayHandler.skippedByteCounts == std::vector<uint64_t>({damagedSize}));
    REQUIRE(replayer.getSkipCount() == static_cast<uint64_t>(1));
    REQUIRE(replayer.getSkippedByteCount() == static_cast<uint64_t>(damagedSize));
}

TEST_CASE_METHOD(TestReplayer,
                 "A torn tail at the end of a file is skipped and the next file is read",
                 "[Replayer][testTornTail]")
{
    // two files of three records, the first one ends in the half of a fourth record
    writeRecording({3, 3});
    const std::string fileName = "fleet-000001.journal";
    std::vector<char> bytes = readBytes(fileName);
    const size_t intactSize = bytes.size();
    const std::vector<uint8_t> tornBytes = MessageJournal::getJournalRecordBytes(
        getRecord(4, 3, 16));
    const size_t tornSize = tornBytes.size() / 2;
    bytes.insert(bytes.end(),
                 tornBytes.begin(),
                 tornBytes.begin() + static_cast<std::ptrdiff_t>(tornSize));
    writeBytes(fileName, bytes);

    // the six intact records come back and the tail is reported
    Replayer::Replayer replayer(directory, mockReplayHandler);
    REQUIRE(replayer.open());
    REQUIRE_FALSE(replayer.replay(0ms, 0));
    REQUIRE(mockReplayHandler.journalRecords.size() == static_cast<size_t>(6));
    REQUIRE(mockReplayHandler.skippedFileNames == std::vector<std::string>({fileName}));
    REQUIRE(mockReplayHandler.skippedOffsets == std::vector<uint64_t>({intactSize}));
    REQUIRE(mockReplayHandler.skippedByteCounts == std::vector<uint64_t>({tornSize}));
    REQUIRE(replayer.getSkippedByteCount() == static_cast<uint64_t>(tornSize));
    REQUIRE(replayer.getSkipCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestReplayer,
                 "A file of the index that is missing is reported and skipped",
                 "[Replayer][testMissingFile]")
{
    // the index names three files and the second one does not exist
    writeRecording({2, 2, 2});
    REQUIRE(std::remove((directory + "/fleet-000002.journal").c_str()) == 0);

    // the records of the other files come back
    Replayer::Replayer replayer(directory, mockReplayHandler);
    REQUIRE(replayer.open());
    REQUIRE_FALSE(replayer.replay(0ms, 0));
    REQUIRE(mockReplayHandler.journalRecords.size() == static_cast<size_t>(4));
    REQUIRE(mockReplayHandler.skippedFileNames
            == std::vector<std::string>({"fleet-000002.journal"}));
    REQUIRE(mockReplayHandler.skippedOffsets == std::vector<uint64_t>({0}));
    REQUIRE(mockReplayHandler.skippedByteCounts == std::vector<uint64_t>({0}));
    REQUIRE(replayer.getSkipCount() == static_cast<uint64_t>(1));
    REQUIRE(replayer.getSkippedByteCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestReplayer,
                 "A directory without an index or with a corrupt one cannot be replayed",
                 "[Replayer][testOpenFails]")
{
    // nothing is named in an empty directory
    Replayer::Replayer replayer(directory, mockReplayHandler);
    REQUIRE_FALSE(replayer.open());
    REQUIRE_FALSE(replayer.replay(0ms, 0));
    REQUIRE(replayer.getFileCount() == static_cast<size_t>(0));
    REQUIRE(mockReplayHandler.journalRecords.empty());

    // a corrupt index is refused
    {
        std::ofstream stream(directory + "/fleet.index", std::ios::out | std::ios::binary);
        stream << "not an index\n";
    }
    Replayer::Replayer corruptReplayer(directory, mockReplayHandler);
    REQUIRE_FALSE(corruptReplayer.open());

    // an index of files without records replays nothing and ends
    REQUIRE(std::remove((directory + "/fleet.index").c_str()) == 0);
    writeRecording({0});
    Replayer::Replayer emptyReplayer(directory, mockReplayHandler);
    REQUIRE(emptyReplayer.open());
    REQUIRE_FALSE(emptyReplayer.replay(0ms, 1));
    REQUIRE(emptyReplayer.getRecordCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestReplayer,
                 "The replayer reads only the files of the index",
                 "[Replayer][testOnlyIndexedFiles]")
{
    // a journal file that the index does not name is no part of the recording
    writeRecording({2});
    {
        MessageJournal::MessageJournal strayJournal(directory + "/fleet-000002.journal", false);
        REQUIRE(strayJournal.open());
        REQUIRE(strayJournal.append(RecordType, BaseWallTime, std::vector<uint8_t>(4, 9)));
        strayJournal.close();
    }
    Replayer::Replayer replayer(directory, mockReplayHandler);
    REQUIRE(replayer.open());
    REQUIRE_FALSE(replayer.replay(0ms, 0));
    REQUIRE(mockReplayHandler.journalRecords.size() == static_cast<size_t>(2));
}
