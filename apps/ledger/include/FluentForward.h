#ifndef NETCOM_FLUENT_FORWARD_H
#define NETCOM_FLUENT_FORWARD_H

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../../../core/include/Definitions.h"
#include "../include/LedgerMessages.h"

namespace netcom::FluentForward {

constexpr int8_t EVENT_TIME_EXTENSION_TYPE
    = 0;                              // extension type of the EventTime of the Forward protocol
constexpr size_t EVENT_TIME_SIZE = 8; // bytes of an EventTime: seconds and nanoseconds, big-endian
constexpr size_t CHUNK_ID_SIZE = 16;  // bytes of the hash prefix that names a chunk
constexpr size_t MAXIMUM_CHUNK_ID_LENGTH
    = 64; // characters of the longest chunk id of an acknowledgement
constexpr size_t MAXIMUM_TAG_LENGTH = 256;      // characters of the longest tag
constexpr size_t FIELD_COUNT_OF_MESSAGE = 4;    // tag, time, record and option of a Message
constexpr size_t FIELD_COUNT_OF_FORWARD = 3;    // tag, entries and option of the other modes
constexpr size_t FIELD_COUNT_OF_ENTRY = 2;      // time and record of an entry
constexpr size_t FIELD_COUNT_OF_RECORD = 4;     // shard, sequence, entry and hash of a record
constexpr std::string_view CHUNK_KEY = "chunk"; // option key of the chunk id
constexpr std::string_view SIZE_KEY = "size";   // option key of the event count
constexpr std::string_view COMPRESSED_KEY = "compressed"; // option key of the compression
constexpr std::string_view GZIP_VALUE = "gzip";           // compression of the compressed mode
constexpr std::string_view ACK_KEY = "ack";               // key of an acknowledgement

/*
 * Forward mode type, the four message forms of the Forward protocol v1 of Fluentd.
 */
enum class ForwardModeType : uint8_t {
    UNKNOWN = 0,        // unknown forward mode
    MESSAGE = 1,        // [tag, time, record, option], one event per message
    FORWARD = 2,        // [tag, [[time, record], ...], option]
    PACKED_FORWARD = 3, // [tag, the entries one after the other as bin, option]
    COMPRESSED_PACKED_FORWARD
    = 4, // [tag, a gzip member of those entries as bin, option with compressed gzip]
};

/*
 * Forward mode type to string.
 */
std::string_view fromForwardModeType(ForwardModeType forwardModeType);

/*
 * String to forward mode type.
 */
ForwardModeType toForwardModeType(std::string_view forwardModeType);

/*
 * Audit record as one Fluentd event: the record {shard, sequence, entry, hash} at the time of its entry.
 */
struct AuditEvent
{
    std::string shardName; // shard of the record
    uint64_t sequence = 0; // sequence of the record in the chain of its shard
    std::chrono::milliseconds eventTime
        = std::chrono::milliseconds::zero(); // wall time of the entry in milliseconds since 1970
    std::vector<uint8_t> entryBytes;         // MessagePack bytes of the audit entry
    std::vector<uint8_t> recordHash;         // hash that chains the record to the one before
};

/*
 * Get the event of a sealed audit record, false when its entry can not be read.
 */
[[nodiscard]] bool getAuditEvent(const LedgerMessages::AuditRecord &auditRecord,
                                 AuditEvent &auditEvent);

/*
 * Get the eight bytes of an EventTime: the whole seconds and the nanoseconds as big-endian 32-bit numbers.
 * A time before 1970 or after 2106 does not fit and gives the nearest second that does.
 */
[[nodiscard]] std::array<uint8_t, EVENT_TIME_SIZE> getEventTimeBytes(
    std::chrono::milliseconds wallTime);

/*
 * Get the chunk id of events: the hex digits of the first 16 bytes of the hash of their record hashes.
 * The same events give the same id, so a resent chunk keeps its id and a receiver can drop a second copy.
 */
[[nodiscard]] std::string getChunkId(const std::vector<AuditEvent> &auditEvents);

/*
 * Get the bytes of one entry [time, record] as the packed forms carry it.
 */
[[nodiscard]] Definitions::MessageStatusType getEntryBytes(const AuditEvent &auditEvent,
                                                           std::vector<uint8_t> &bytes);

/*
 * Get the message of a forward mode with the events, its option names the chunk so Fluentd answers with an ack.
 * The option of every mode but MESSAGE holds the event count as size, the compressed one holds compressed gzip.
 * MESSAGE takes exactly one event, the other modes one or more.
 * Get DECODED with the bytes, LIMIT_EXCEEDED for a wrong event count and the status of the writer otherwise.
 */
[[nodiscard]] Definitions::MessageStatusType getForwardBytes(
    ForwardModeType forwardModeType,
    std::string_view tag,
    const std::vector<AuditEvent> &auditEvents,
    const std::string &chunkId,
    std::vector<uint8_t> &bytes);

/*
 * Read the first acknowledgement of a byte stream, the map {"ack": chunk id} that Fluentd answers a chunk with.
 * Get DECODED with its size and its chunk id, TRUNCATED when its bytes did not all arrive yet.
 * Get another status for bytes that are no acknowledgement, the stream can not be read on then.
 */
[[nodiscard]] Definitions::MessageStatusType readAck(const uint8_t *data,
                                                     size_t size,
                                                     size_t &ackSize,
                                                     std::string &chunkId);

} // namespace netcom::FluentForward

#endif // NETCOM_FLUENT_FORWARD_H
