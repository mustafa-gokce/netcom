#ifndef NETCOM_MESSAGE_STREAM_READER_H
#define NETCOM_MESSAGE_STREAM_READER_H

#include <cstddef>
#include <cstdint>
#include <vector>

#include "../../core/include/Definitions.h"
#include "../include/MessageInspector.h"
#include "../include/MessageJournal.h"

namespace netcom::MessageStreamReader {

class MessageStreamReader final
{
public:
    /*
     * The streaming boundary of msgpack-c: journal records from bytes that arrive in chunks of any size.
     * A record that fails its CRC32 or its layout is skipped byte by byte until the next intact record.
     * A record never spans more than the maximum message size.
     * A start that is not complete within that many bytes is skipped, so a corrupt size can not hold the reader.
     * A caller that takes the records after every chunk keeps the buffer below the maximum message size plus a chunk.
     * The bytes are read with the limits of the message and the exceptions of msgpack-c end here.
     * The reader belongs to one thread.
     */
    MessageStreamReader();
    explicit MessageStreamReader(const MessageInspector::MessageLimits &messageLimits);
    ~MessageStreamReader();

    // delete copy constructor and copy assignment operator
    MessageStreamReader(const MessageStreamReader &) = delete;
    MessageStreamReader &operator=(const MessageStreamReader &) = delete;

    // delete move constructor and move assignment operator
    MessageStreamReader(MessageStreamReader &&) = delete;
    MessageStreamReader &operator=(MessageStreamReader &&) = delete;

public:
    /*
     * Add the next chunk of bytes, a chunk after endStream starts a new stream.
     */
    void feed(const uint8_t *data, size_t size);

    /*
     * Get the next intact record, DECODED with a record or TRUNCATED when more bytes are needed.
     * The bytes that come before a record and fail the check of the layout or of the CRC32 are skipped and counted.
     * OUT_OF_MEMORY leaves the buffered bytes as they are, the same call may succeed later.
     */
    [[nodiscard]] Definitions::MessageStatusType next(MessageJournal::JournalRecord &journalRecord);

    /*
     * Tell that no more bytes follow, as at the end of a file.
     * The next calls skip and count the bytes of a record that is not complete.
     * So a torn record does not hide the intact records behind it.
     * They give TRUNCATED when nothing is left.
     */
    void endStream();

    /*
     * Forget the buffered bytes and the counters.
     */
    void clear();

public:
    /*
     * Get the number of bytes that were skipped to find intact records.
     */
    [[nodiscard]] size_t getSkippedByteCount() const;

    /*
     * Get the number of bytes that wait for the rest of their record, the bytes of a torn tail before endStream.
     */
    [[nodiscard]] size_t getBufferedSize() const;

    /*
     * Get the number of records read.
     */
    [[nodiscard]] uint64_t getRecordCount() const;

private:
    /*
     * Try to read one record at the start of the buffer.
     * Get DECODED with a record and its size, TRUNCATED when more bytes are needed.
     * Get another status when the bytes do not start an intact record.
     */
    [[nodiscard]] Definitions::MessageStatusType readRecord(
        MessageJournal::JournalRecord &journalRecord, size_t &size);

    /*
     * Skip bytes up to the next one that can start a record and count them.
     */
    void skipToRecordStart();

private:
    const MessageInspector::MessageLimits messageLimits; // limits of a record
    std::vector<uint8_t> buffer;                         // bytes that wait for the rest
    size_t bufferStart;                                  // index of the first unread byte
    bool streamEnded;                                    // no more bytes follow
    size_t skippedByteCount;                             // bytes skipped to find intact records
    uint64_t recordCount;                                // records read
};

} // namespace netcom::MessageStreamReader

#endif // NETCOM_MESSAGE_STREAM_READER_H
