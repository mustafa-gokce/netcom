#ifndef NETCOM_MESSAGE_READER_H
#define NETCOM_MESSAGE_READER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <msgpack.hpp>

#include "../../core/include/Definitions.h"
#include "../include/MessageInspector.h"

namespace netcom::MessageReader {

/*
 * Read an unsigned integer of 8 bits, get false for another type or a value out of range.
 */
[[nodiscard]] bool readUint8(const msgpack::object &object, uint8_t &value);

/*
 * Read an unsigned integer of 16 bits, get false for another type or a value out of range.
 */
[[nodiscard]] bool readUint16(const msgpack::object &object, uint16_t &value);

/*
 * Read an unsigned integer of 32 bits, get false for another type or a value out of range.
 */
[[nodiscard]] bool readUint32(const msgpack::object &object, uint32_t &value);

/*
 * Read an unsigned integer of 64 bits, get false for another type.
 */
[[nodiscard]] bool readUint64(const msgpack::object &object, uint64_t &value);

/*
 * Read a signed integer of 64 bits, a positive integer up to the largest int64_t included.
 */
[[nodiscard]] bool readInt64(const msgpack::object &object, int64_t &value);

/*
 * Read a boolean, get false for another type.
 */
[[nodiscard]] bool readBool(const msgpack::object &object, bool &value);

/*
 * Read a 32-bit or 64-bit float, get false for another type and for a value that is not finite.
 */
[[nodiscard]] bool readDouble(const msgpack::object &object, double &value);

/*
 * Read a string of valid UTF-8 up to the maximum size in bytes.
 */
[[nodiscard]] bool readString(const msgpack::object &object, size_t maximumSize, std::string &value);

/*
 * Read binary bytes up to the maximum size.
 */
[[nodiscard]] bool readBinary(const msgpack::object &object,
                              size_t maximumSize,
                              std::vector<uint8_t> &value);

/*
 * Read an array of at least the field count elements, all of its elements are handed out.
 * The elements after the field count come from a newer protocol, the reader of the older one leaves them unread.
 */
[[nodiscard]] bool readArray(const msgpack::object &object,
                             size_t fieldCount,
                             std::vector<msgpack::object> &elements);

/*
 * Read the key and value pairs of a map.
 */
[[nodiscard]] bool readMap(const msgpack::object &object, std::vector<msgpack::object_kv> &pairs);

/*
 * Read the timestamp extension -1 in its 32-bit, 64-bit or 96-bit layout as a wall time in milliseconds.
 * Get false for a nanosecond count above 999999999 and for a time that does not fit in milliseconds of 64 bits.
 * The sub-millisecond part of the time is dropped.
 */
[[nodiscard]] bool readTimestamp(const msgpack::object &object, std::chrono::milliseconds &wallTime);

/*
 * Read the bytes of an extension of the given type.
 */
[[nodiscard]] bool readExtension(const msgpack::object &object,
                                 int8_t extensionType,
                                 std::vector<uint8_t> &value);

class MessageReader final
{
public:
    /*
     * The boundary of msgpack-c, the only place besides MessageStreamReader that catches its exceptions.
     * It checks the size before it touches a byte, inspects the bytes and unpacks them with the limits.
     * It copies strings, binaries and extensions into its zone, so the object outlives the received frame.
     * The zone lives as long as the reader, close() frees all of its memory but the first chunk.
     */
    MessageReader();
    explicit MessageReader(const MessageInspector::MessageLimits &messageLimits);
    ~MessageReader();

    // delete copy constructor and copy assignment operator
    MessageReader(const MessageReader &) = delete;
    MessageReader &operator=(const MessageReader &) = delete;

    // delete move constructor and move assignment operator
    MessageReader(MessageReader &&) = delete;
    MessageReader &operator=(MessageReader &&) = delete;

public:
    /*
     * Decode one object from all of the bytes, bytes after it are refused with TRAILING_BYTES.
     * The result is DECODED or the reason of the refusal, a refused message leaves the reader closed.
     */
    [[nodiscard]] Definitions::MessageStatusType open(const uint8_t *data, size_t size);

    /*
     * Forget the decoded object.
     */
    void close();

public:
    /*
     * Get the decoded object, nil before a decoded message.
     */
    [[nodiscard]] const msgpack::object &getObject() const;

    /*
     * Get whether an object is decoded.
     */
    [[nodiscard]] bool getOpened() const;

private:
    const MessageInspector::MessageLimits messageLimits; // limits of a message
    msgpack::zone objectZone;                            // memory of the unpacked object
    msgpack::object unpackedObject;                      // unpacked object in the zone
    bool opened;                                         // object is decoded
};

} // namespace netcom::MessageReader

#endif // NETCOM_MESSAGE_READER_H
