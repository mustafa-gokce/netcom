#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Definitions.h"
#include "../core/include/Utils.h"
#include "../message/include/MessageJournal.h"
#include "../message/include/MessageStreamReader.h"
#include "../message/include/MessageWriter.h"

/*
 * Parse the arguments outside the options, none for the demo, "write FILE COUNT" or "read FILE".
 * The mode is empty for the demo, "write" or "read".
 * Get false with the reason when the arguments are wrong.
 */
[[nodiscard]] bool parseArguments(const std::vector<std::string> &arguments,
                                  std::string &mode,
                                  std::string &path,
                                  uint32_t &recordCount,
                                  std::string &reason);

/*
 * Get the record of a number as the journal writes it: sequence number + 1, the event type, a fixed wall time.
 * The payload is the bytes of the array [number, "event"], the fixed time makes the file the same on every run.
 */
[[nodiscard]] netcom::MessageJournal::JournalRecord getEventRecord(uint64_t number);

/*
 * Append records to the file, flushed after every record, and get false when one could not be written.
 */
[[nodiscard]] bool writeRecords(const std::string &path, uint32_t recordCount);

/*
 * Get the bytes of a file, empty when it can not be opened.
 */
[[nodiscard]] std::vector<uint8_t> readFileBytes(const std::string &path);

/*
 * Feed the bytes to a stream reader in chunks and take the intact records.
 * The torn tail is the size of the unfinished record at the end of the bytes.
 * The skipped bytes belong to no intact record, the torn tail included.
 */
void readRecords(const std::vector<uint8_t> &bytes,
                 size_t chunkSize,
                 std::vector<netcom::MessageJournal::JournalRecord> &journalRecords,
                 size_t &tornTailSize,
                 size_t &skippedByteCount);

/*
 * Get the number of places where a record does not follow its predecessor.
 */
[[nodiscard]] size_t getSequenceGapCount(
    const std::vector<netcom::MessageJournal::JournalRecord> &journalRecords);

/*
 * Print the lines that describe what a journal holds.
 */
void printReport(const std::vector<netcom::MessageJournal::JournalRecord> &journalRecords,
                 size_t tornTailSize,
                 size_t skippedByteCount);

/*
 * Print a line of a step and count a mismatch with a warning when the result is wrong.
 */
void printResult(const std::string &line, bool correct, size_t &mismatchCount);

/*
 * Run the demo: write, tear the tail, continue, corrupt a record and read it again in 1-byte chunks.
 * Get the number of lines that were not as expected.
 */
[[nodiscard]] size_t runDemo();

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_29_message_journal", "");
    commandLine.setArguments("[write FILE COUNT | read FILE]", 0, 3);
    commandLine.addNote("write FILE COUNT appends that many records to the file.");
    commandLine.addNote("read FILE reads the records of the file and reports a torn tail.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // command line must be empty, "write FILE COUNT" or "read FILE"
    std::string mode;
    std::string path;
    uint32_t recordCount = 0;
    std::string reason;
    if (!parseArguments(commandLine.getArguments(), mode, path, recordCount, reason)) {
        return commandLine.refuse(reason);
    }

    // write the records of the file
    if (mode == "write") {
        // every record must be written
        if (!writeRecords(path, recordCount)) {
            Utils::logWarning("The journal file can not be written");
            return 1;
        }

        // report the records
        Utils::printLine("wrote " + std::to_string(recordCount) + " records to " + path);
        return 0;
    }

    // read the records of the file
    if (mode == "read") {
        // file must hold bytes
        const std::vector<uint8_t> bytes = readFileBytes(path);
        if (bytes.empty()) {
            Utils::logWarning("The journal file is empty or can not be read");
            return 1;
        }

        // read the records in the chunks of a file reader and report them
        static constexpr size_t readChunkSize = 4096;
        std::vector<MessageJournal::JournalRecord> journalRecords;
        size_t tornTailSize = 0;
        size_t skippedByteCount = 0;
        readRecords(bytes, readChunkSize, journalRecords, tornTailSize, skippedByteCount);
        printReport(journalRecords, tornTailSize, skippedByteCount);
        return 0;
    }

    // run the demo, every line must be as expected
    const size_t mismatchCount = runDemo();
    if (mismatchCount != 0) {
        Utils::logWarning("Some lines are wrong");
        return 1;
    }

    // report that every line matched
    Utils::printLine("every line was as expected");

    // example finished successfully
    return 0;
}

bool parseArguments(const std::vector<std::string> &arguments,
                    std::string &mode,
                    std::string &path,
                    uint32_t &recordCount,
                    std::string &reason)
{
    using namespace netcom;

    // no argument runs the demo
    if (arguments.empty()) {
        return true;
    }

    // "read FILE"
    static constexpr size_t readArgumentCount = 2;
    static constexpr size_t writeArgumentCount = 3;
    if (arguments.size() == readArgumentCount && arguments.front() == "read"
        && !arguments.back().empty()) {
        mode = "read";
        path = arguments.back();
        return true;
    }

    // "write FILE COUNT" with a positive count
    if (arguments.size() != writeArgumentCount || arguments.front() != "write"
        || arguments.at(1).empty()) {
        reason = "expected no argument, write FILE COUNT or read FILE";
        return false;
    }
    if (!Utils::parseUint32(arguments.back(), recordCount) || recordCount == 0) {
        reason = "the COUNT of write must be a positive number, got " + arguments.back();
        return false;
    }

    // arguments parsed successfully
    mode = "write";
    path = arguments.at(1);
    return true;
}

netcom::MessageJournal::JournalRecord getEventRecord(const uint64_t number)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // pack [number, "event"] as the payload
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(2);
    messageWriter.writeUint(number);
    messageWriter.writeString("event");

    // fill the record, the wall time follows the number from a fixed start
    static constexpr uint16_t eventRecordType = 1;
    const std::chrono::milliseconds firstWallTime = 1700000000000ms;
    MessageJournal::JournalRecord journalRecord;
    journalRecord.sequence = number + 1;
    journalRecord.wallTime = firstWallTime + std::chrono::milliseconds(number);
    journalRecord.recordType = eventRecordType;
    journalRecord.payload = messageWriter.getBytes();
    return journalRecord;
}

bool writeRecords(const std::string &path, const uint32_t recordCount)
{
    using namespace netcom;

    // journal must open, it continues after the records that the file holds
    MessageJournal::MessageJournal messageJournal(path, true);
    if (!messageJournal.open()) {
        return false;
    }

    // append the records, the journal gives each one its sequence
    for (uint32_t number = 0; number < recordCount; ++number) {
        const MessageJournal::JournalRecord journalRecord = getEventRecord(number);
        if (!messageJournal.append(journalRecord.recordType,
                                   journalRecord.wallTime,
                                   journalRecord.payload)) {
            return false;
        }
    }

    // records written successfully, the close flushes the file
    messageJournal.close();
    return true;
}

std::vector<uint8_t> readFileBytes(const std::string &path)
{
    // read the file in binary mode, the text mode of Windows changes bytes
    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return std::vector<uint8_t>();
    }

    // take every byte
    static constexpr size_t chunkSize = 4096;
    std::vector<uint8_t> bytes;
    std::array<char, chunkSize> chunk = {};
    while (file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()))
           || file.gcount() > 0) {
        bytes.insert(bytes.end(),
                     chunk.cbegin(),
                     chunk.cbegin() + static_cast<std::ptrdiff_t>(file.gcount()));
    }
    return bytes;
}

void readRecords(const std::vector<uint8_t> &bytes,
                 const size_t chunkSize,
                 std::vector<netcom::MessageJournal::JournalRecord> &journalRecords,
                 size_t &tornTailSize,
                 size_t &skippedByteCount)
{
    using namespace netcom;

    // feed the bytes in chunks and take every record that is ready
    journalRecords.clear();
    MessageStreamReader::MessageStreamReader messageStreamReader;
    MessageJournal::JournalRecord journalRecord;
    size_t position = 0;
    while (position < bytes.size()) {
        const size_t size = std::min(chunkSize, bytes.size() - position);
        messageStreamReader.feed(bytes.data() + position, size);
        position += size;
        while (messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED) {
            journalRecords.push_back(journalRecord);
        }
    }

    // the bytes that wait now are a torn tail: the writer stopped inside a record
    tornTailSize = messageStreamReader.getBufferedSize();

    // the end of the file lets the reader skip the torn tail and find the records behind it
    messageStreamReader.endStream();
    while (messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED) {
        journalRecords.push_back(journalRecord);
    }
    skippedByteCount = messageStreamReader.getSkippedByteCount();
}

size_t getSequenceGapCount(const std::vector<netcom::MessageJournal::JournalRecord> &journalRecords)
{
    // a sequence that does not follow its predecessor shows a lost record
    size_t sequenceGapCount = 0;
    for (size_t index = 1; index < journalRecords.size(); ++index) {
        if (journalRecords[index].sequence != journalRecords[index - 1].sequence + 1) {
            ++sequenceGapCount;
        }
    }
    return sequenceGapCount;
}

void printReport(const std::vector<netcom::MessageJournal::JournalRecord> &journalRecords,
                 const size_t tornTailSize,
                 const size_t skippedByteCount)
{
    using namespace netcom;

    // print what the file holds
    Utils::printLine(std::to_string(journalRecords.size()) + " records");
    if (!journalRecords.empty()) {
        Utils::printLine("first sequence " + std::to_string(journalRecords.front().sequence)
                         + ", last sequence " + std::to_string(journalRecords.back().sequence));
    }
    const size_t sequenceGapCount = getSequenceGapCount(journalRecords);
    if (sequenceGapCount != 0) {
        Utils::printLine("sequence gaps " + std::to_string(sequenceGapCount));
    }
    if (tornTailSize != 0) {
        Utils::printLine("torn tail " + std::to_string(tornTailSize) + " bytes");
    }
    Utils::printLine("skipped bytes " + std::to_string(skippedByteCount));
}

void printResult(const std::string &line, const bool correct, size_t &mismatchCount)
{
    using namespace netcom;

    // print the line
    Utils::printLine(line);

    // count a wrong result with a warning
    if (!correct) {
        Utils::logWarning("The line above differs from the expected result");
        ++mismatchCount;
    }
}

size_t runDemo()
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // start without the file of an earlier run
    const std::string path = "netcom_example_29_message_journal.journal";
    [[maybe_unused]] const int removedBefore = std::remove(path.c_str());

    // write five records, every record is flushed when it is appended
    static constexpr uint32_t writtenRecordCount = 5;
    static constexpr size_t readChunkSize = 4096;
    size_t mismatchCount = 0;
    Utils::printLine("== write");
    printResult("wrote " + std::to_string(writtenRecordCount) + " records",
                writeRecords(path, writtenRecordCount),
                mismatchCount);

    // read them back
    std::vector<uint8_t> bytes = readFileBytes(path);
    std::vector<MessageJournal::JournalRecord> journalRecords;
    size_t tornTailSize = 0;
    size_t skippedByteCount = 0;
    readRecords(bytes, readChunkSize, journalRecords, tornTailSize, skippedByteCount);
    printResult(std::to_string(journalRecords.size()) + " records, skipped bytes "
                    + std::to_string(skippedByteCount),
                journalRecords.size() == writtenRecordCount && skippedByteCount == 0,
                mismatchCount);

    // a crash in the middle of the sixth record leaves its first 7 bytes in the file
    static constexpr size_t tornSize = 7;
    Utils::printLine("== torn tail");
    const MessageJournal::JournalRecord sixth = getEventRecord(writtenRecordCount);
    const std::vector<uint8_t> sixthBytes = MessageJournal::getJournalRecordBytes(sixth);
    {
        std::ofstream file(path, std::ios::out | std::ios::app | std::ios::binary);
        file.write(reinterpret_cast<const char *>(sixthBytes.data()),
                   static_cast<std::streamsize>(tornSize));
    }

    // the reader finds the five records and the torn tail
    bytes = readFileBytes(path);
    readRecords(bytes, readChunkSize, journalRecords, tornTailSize, skippedByteCount);
    printResult(std::to_string(journalRecords.size()) + " records, torn tail "
                    + std::to_string(tornTailSize) + " bytes",
                journalRecords.size() == writtenRecordCount && tornTailSize == tornSize,
                mismatchCount);

    // the journal opens on the same file and continues with the sequence after the last intact record
    static constexpr uint32_t appendedRecordCount = 2;
    Utils::printLine("== continue");
    MessageJournal::MessageJournal messageJournal(path, true);
    const bool opened = messageJournal.open();
    printResult("next sequence " + std::to_string(messageJournal.getNextSequence()),
                opened && messageJournal.getNextSequence() == sixth.sequence,
                mismatchCount);
    bool appended = true;
    for (uint32_t number = writtenRecordCount; number < writtenRecordCount + appendedRecordCount;
         ++number) {
        const MessageJournal::JournalRecord journalRecord = getEventRecord(number);
        appended = appended
                   && messageJournal.append(journalRecord.recordType,
                                            journalRecord.wallTime,
                                            journalRecord.payload);
    }
    messageJournal.close();
    printResult("appended " + std::to_string(appendedRecordCount) + " records",
                appended,
                mismatchCount);

    // the reader skips the torn bytes and finds every record without a gap
    bytes = readFileBytes(path);
    readRecords(bytes, readChunkSize, journalRecords, tornTailSize, skippedByteCount);
    printResult(std::to_string(journalRecords.size()) + " records, skipped bytes "
                    + std::to_string(skippedByteCount),
                journalRecords.size() == writtenRecordCount + appendedRecordCount
                    && skippedByteCount == tornSize && getSequenceGapCount(journalRecords) == 0,
                mismatchCount);
    Utils::printLine("the torn bytes stay in the file and are skipped, they form no intact record");

    // one bit of the third record flips, its CRC32 no longer holds (every record of the demo has the same size)
    Utils::printLine("== corrupt record");
    const size_t recordSize = sixthBytes.size();
    const size_t flippedIndex = 2 * recordSize + recordSize / 2;
    bytes.at(flippedIndex) = static_cast<uint8_t>(bytes.at(flippedIndex) ^ 0x01);
    readRecords(bytes, readChunkSize, journalRecords, tornTailSize, skippedByteCount);
    const size_t gapCount = getSequenceGapCount(journalRecords);
    printResult(std::to_string(journalRecords.size()) + " records, skipped bytes "
                    + std::to_string(skippedByteCount) + ", sequence gaps "
                    + std::to_string(gapCount),
                journalRecords.size() == writtenRecordCount + appendedRecordCount - 1
                    && skippedByteCount == recordSize + tornSize && gapCount == 1,
                mismatchCount);

    // the same bytes in chunks of one byte give the same result
    Utils::printLine("== 1-byte chunks");
    std::vector<MessageJournal::JournalRecord> slowRecords;
    size_t slowTornTailSize = 0;
    size_t slowSkippedByteCount = 0;
    readRecords(bytes, 1, slowRecords, slowTornTailSize, slowSkippedByteCount);
    const size_t slowGapCount = getSequenceGapCount(slowRecords);
    printResult(std::to_string(slowRecords.size()) + " records, skipped bytes "
                    + std::to_string(slowSkippedByteCount) + ", sequence gaps "
                    + std::to_string(slowGapCount),
                slowRecords.size() == journalRecords.size()
                    && slowSkippedByteCount == skippedByteCount && slowGapCount == gapCount,
                mismatchCount);

    // remove the file of the demo
    [[maybe_unused]] const int removedAfter = std::remove(path.c_str());

    // expose the result
    return mismatchCount;
}
