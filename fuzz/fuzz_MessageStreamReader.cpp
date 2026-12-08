#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <vector>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/MessageJournal.h"
#include "../message/include/MessageStreamReader.h"

/*
 * Fuzz entry point of the message stream reader.
 */
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/*
 * Take every record that is ready, check it and add it to the records.
 */
void takeRecords(netcom::MessageStreamReader::MessageStreamReader &messageStreamReader,
                 std::vector<netcom::MessageJournal::JournalRecord> &journalRecords);

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // input must hold the chunk size selector
    if (size == 0) {
        return 0;
    }

    // take the largest chunk size and the seed of the chunk sizes from the first byte
    static constexpr size_t maximumChunkSize = 64;
    const size_t largestChunkSize = static_cast<size_t>(data[0]) % maximumChunkSize + 1;
    std::mt19937 generator(data[0]);
    std::uniform_int_distribution<size_t> chunkSizeDistribution(1, largestChunkSize);
    const uint8_t *streamData = data + 1;
    const size_t streamSize = size - 1;

    // hand the stream to the reader in chunks of random size and take the records after every chunk
    MessageStreamReader::MessageStreamReader chunkedReader;
    std::vector<MessageJournal::JournalRecord> chunkedRecords;
    size_t position = 0;
    while (position < streamSize) {
        // hand the next chunk to the reader
        const size_t receivedSize = std::min(chunkSizeDistribution(generator),
                                             streamSize - position);
        chunkedReader.feed(streamData + position, receivedSize);
        position += receivedSize;
        takeRecords(chunkedReader, chunkedRecords);

        // the reader waits with less than a record of the largest size
        if (chunkedReader.getBufferedSize() >= Settings::MaximumMessageSize) {
            std::abort();
        }
    }

    // the end of the stream skips a torn tail and leaves nothing behind
    chunkedReader.endStream();
    takeRecords(chunkedReader, chunkedRecords);
    if (chunkedReader.getBufferedSize() != 0) {
        std::abort();
    }

    // the skipped bytes are bytes of the stream and every record is counted once
    if (chunkedReader.getSkippedByteCount() > streamSize
        || chunkedReader.getRecordCount() != chunkedRecords.size()) {
        std::abort();
    }

    // the records do not depend on the chunking: one chunk gives the same records and the same skipped bytes
    MessageStreamReader::MessageStreamReader wholeReader;
    std::vector<MessageJournal::JournalRecord> wholeRecords;
    wholeReader.feed(streamData, streamSize);
    takeRecords(wholeReader, wholeRecords);
    wholeReader.endStream();
    takeRecords(wholeReader, wholeRecords);
    if (wholeRecords.size() != chunkedRecords.size()
        || wholeReader.getSkippedByteCount() != chunkedReader.getSkippedByteCount()
        || !std::equal(wholeRecords.cbegin(),
                       wholeRecords.cend(),
                       chunkedRecords.cbegin(),
                       [](const MessageJournal::JournalRecord &wholeRecord,
                          const MessageJournal::JournalRecord &chunkedRecord) {
                           return wholeRecord.sequence == chunkedRecord.sequence
                                  && wholeRecord.wallTime == chunkedRecord.wallTime
                                  && wholeRecord.recordType == chunkedRecord.recordType
                                  && wholeRecord.payload == chunkedRecord.payload;
                       })) {
        std::abort();
    }

    // input processed successfully
    return 0;
}

void takeRecords(netcom::MessageStreamReader::MessageStreamReader &messageStreamReader,
                 std::vector<netcom::MessageJournal::JournalRecord> &journalRecords)
{
    using namespace netcom;

    // take records until one is missing
    MessageJournal::JournalRecord journalRecord;
    while (messageStreamReader.next(journalRecord) == Definitions::MessageStatusType::DECODED) {
        // payload must respect the maximum binary size
        if (journalRecord.payload.size() > Settings::MaximumBinarySize) {
            std::abort();
        }

        // the record written again must be read again as the same record
        const std::vector<uint8_t> bytes = MessageJournal::getJournalRecordBytes(journalRecord);
        if (bytes.empty()) {
            std::abort();
        }
        MessageStreamReader::MessageStreamReader checkReader;
        checkReader.feed(bytes.data(), bytes.size());
        MessageJournal::JournalRecord checkedRecord;
        if (checkReader.next(checkedRecord) != Definitions::MessageStatusType::DECODED
            || checkedRecord.sequence != journalRecord.sequence
            || checkedRecord.wallTime != journalRecord.wallTime
            || checkedRecord.recordType != journalRecord.recordType
            || checkedRecord.payload != journalRecord.payload) {
            std::abort();
        }
        journalRecords.push_back(journalRecord);
    }
}
