#include "../include/MessageJournal.h"

#include <array>

#include "../../core/include/CRC32.h"
#include "../../core/include/Definitions.h"
#include "../include/MessageStreamReader.h"
#include "../include/MessageWriter.h"

namespace netcom::MessageJournal {

namespace {

/*
 * Read the intact records of a journal file in chunks and keep every record or only the last one.
 * Get false when the file can not be opened or read and when memory for a record is not available.
 */
[[nodiscard]] bool readJournalFile(const std::string &path,
                                   const bool everyRecordKept,
                                   std::vector<JournalRecord> &journalRecords,
                                   size_t &skippedByteCount)
{
    // start with nothing
    journalRecords.clear();
    skippedByteCount = 0;

    // file must be opened as binary, the text mode of Windows changes bytes
    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return false;
    }

    // hand the file to the stream reader in chunks and take the intact records after every chunk
    static constexpr size_t chunkSize = 4096;
    std::array<char, chunkSize> chunk = {};
    MessageStreamReader::MessageStreamReader messageStreamReader;
    JournalRecord journalRecord;
    bool fileContinues = true;
    while (fileContinues) {
        // a short chunk ends the file, the end lets the reader skip a torn tail and find the records behind it
        file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        messageStreamReader.feed(reinterpret_cast<const uint8_t *>(chunk.data()),
                                 static_cast<size_t>(file.gcount()));
        fileContinues = file.good();
        if (!fileContinues) {
            messageStreamReader.endStream();
        }

        // take every record that is ready, only the last one when not every record is kept
        Definitions::MessageStatusType messageStatusType = messageStreamReader.next(journalRecord);
        while (messageStatusType == Definitions::MessageStatusType::DECODED) {
            if (everyRecordKept || journalRecords.empty()) {
                journalRecords.push_back(journalRecord);
            } else {
                journalRecords.back() = journalRecord;
            }
            messageStatusType = messageStreamReader.next(journalRecord);
        }

        // memory must be available for every record
        if (messageStatusType == Definitions::MessageStatusType::OUT_OF_MEMORY) {
            return false;
        }
    }

    // file must be read up to its end
    skippedByteCount = messageStreamReader.getSkippedByteCount();
    if (file.bad()) {
        return false;
    }

    // file read successfully
    return true;
}

} // namespace

std::vector<uint8_t> getJournalRecordBytes(const JournalRecord &journalRecord)
{
    // write the array header and the first four fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(Definitions::JOURNAL_RECORD_FIELD_COUNT));
    messageWriter.writeUint(journalRecord.sequence);
    messageWriter.writeInt(journalRecord.wallTime.count());
    messageWriter.writeUint(journalRecord.recordType);
    messageWriter.writeBinary(journalRecord.payload.data(), journalRecord.payload.size());

    // the fields must be within the limits
    if (!messageWriter.getValid()) {
        return std::vector<uint8_t>();
    }

    // the CRC32 covers the packed fields after the array header
    const uint32_t crc32 = CRC32::getCRC32(messageWriter.getData() + 1, messageWriter.getSize() - 1);
    messageWriter.writeUint(crc32);
    if (!messageWriter.getValid()) {
        return std::vector<uint8_t>();
    }

    // expose the bytes
    return messageWriter.getBytes();
}

bool readJournalRecords(const std::string &path,
                        std::vector<JournalRecord> &journalRecords,
                        size_t &skippedByteCount)
{
    // keep every record of the file
    return readJournalFile(path, true, journalRecords, skippedByteCount);
}

MessageJournal::MessageJournal(const std::string &path, const bool flushEveryRecord)
    : path(path)
    , flushEveryRecord(flushEveryRecord)
    , stream()
    , nextSequence(1)
{}

MessageJournal::~MessageJournal()
{
    // flush and close the file
    this->close();
}

bool MessageJournal::open()
{
    // an open journal stays as it is
    if (this->stream.is_open()) {
        return true;
    }

    // file must open for appending as binary, the text mode of Windows changes bytes
    this->stream.clear();
    this->stream.open(this->path, std::ios::out | std::ios::app | std::ios::binary);
    if (!this->stream.is_open()) {
        return false;
    }

    // file must be readable, a sequence that started again would repeat the numbers of its records
    std::vector<JournalRecord> lastRecords;
    size_t skippedByteCount = 0;
    if (!readJournalFile(this->path, false, lastRecords, skippedByteCount)) {
        this->stream.close();
        return false;
    }

    // continue after the last intact record, the sequence after the largest one wraps to zero for a full journal
    this->nextSequence = lastRecords.empty() ? 1 : lastRecords.back().sequence + 1;

    // journal opened successfully
    return true;
}

bool MessageJournal::append(const uint16_t recordType,
                            const std::chrono::milliseconds wallTime,
                            const std::vector<uint8_t> &payload)
{
    // file must be open and the sequence must not be used up
    if (!this->stream.is_open() || this->nextSequence == 0) {
        return false;
    }

    // build the bytes of the record
    JournalRecord journalRecord;
    journalRecord.sequence = this->nextSequence;
    journalRecord.wallTime = wallTime;
    journalRecord.recordType = recordType;
    journalRecord.payload = payload;
    const std::vector<uint8_t> bytes = getJournalRecordBytes(journalRecord);
    if (bytes.empty()) {
        return false;
    }

    // write the record in one piece
    this->stream.write(reinterpret_cast<const char *>(bytes.data()),
                       static_cast<std::streamsize>(bytes.size()));
    if (this->flushEveryRecord) {
        this->stream.flush();
    }
    if (!this->stream.good()) {
        return false;
    }

    // the next record follows
    ++this->nextSequence;
    return true;
}

bool MessageJournal::flush()
{
    // file must be open
    if (!this->stream.is_open()) {
        return false;
    }

    // hand the records to the system
    this->stream.flush();
    return this->stream.good();
}

void MessageJournal::close()
{
    // nothing to close
    if (!this->stream.is_open()) {
        return;
    }

    // flush and close the file
    this->stream.flush();
    this->stream.close();
}

bool MessageJournal::getOpened() const
{
    // expose whether the file is open
    return this->stream.is_open();
}

std::string MessageJournal::getPath() const
{
    // expose the path
    return this->path;
}

uint64_t MessageJournal::getNextSequence() const
{
    // expose the sequence of the next record
    return this->nextSequence;
}

} // namespace netcom::MessageJournal
