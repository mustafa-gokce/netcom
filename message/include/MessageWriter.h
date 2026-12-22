#ifndef NETCOM_MESSAGE_WRITER_H
#define NETCOM_MESSAGE_WRITER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include <msgpack.hpp>

#include "../include/MessageInspector.h"

namespace netcom::MessageWriter {

class MessageWriter final
{
public:
    /*
     * Writer of the fields of a message in wire order into its own buffer.
     * A field above a limit or an extension type that MessagePack reserves makes the writer invalid until clear.
     * The writer never shortens a value, the caller checks getValid before it sends the bytes.
     */
    MessageWriter();
    explicit MessageWriter(const MessageInspector::MessageLimits &messageLimits);
    ~MessageWriter();

    // delete copy constructor and copy assignment operator
    MessageWriter(const MessageWriter &) = delete;
    MessageWriter &operator=(const MessageWriter &) = delete;

    // delete move constructor and move assignment operator
    MessageWriter(MessageWriter &&) = delete;
    MessageWriter &operator=(MessageWriter &&) = delete;

public:
    /*
     * Write the header of an array, its elements follow as the next fields.
     */
    void writeArray(uint32_t size);

    /*
     * Write the header of a map, its keys and values follow in turn as the next fields.
     */
    void writeMap(uint32_t size);

    /*
     * Write nil.
     */
    void writeNil();

    /*
     * Write a boolean.
     */
    void writeBool(bool value);

    /*
     * Write an unsigned integer in its smallest format.
     */
    void writeUint(uint64_t value);

    /*
     * Write a signed integer in its smallest format, a positive one as an unsigned integer.
     */
    void writeInt(int64_t value);

    /*
     * Write a 64-bit float, a value that is not finite makes the writer invalid.
     */
    void writeDouble(double value);

    /*
     * Write a string of UTF-8 bytes.
     */
    void writeString(std::string_view value);

    /*
     * Write binary bytes.
     */
    void writeBinary(const uint8_t *data, size_t size);

    /*
     * Write a wall time as the timestamp extension -1 in its smallest layout.
     */
    void writeTimestamp(std::chrono::milliseconds wallTime);

    /*
     * Write an extension of an application type from 0 to 127, the negative types belong to MessagePack.
     */
    void writeExtension(int8_t extensionType, const uint8_t *data, size_t size);

    /*
     * Write a decoded object whole in its smallest formats, such as the params that a router passes on.
     * Its bytes are inspected with the limits of the writer before they join the written bytes.
     */
    void writeObject(const msgpack::object &object);

    /*
     * Forget every written field and make the writer valid again.
     */
    void clear();

public:
    /*
     * Get whether every written field was within the limits.
     */
    [[nodiscard]] bool getValid() const;

    /*
     * Get a copy of the written bytes, empty for an invalid writer.
     */
    [[nodiscard]] std::vector<uint8_t> getBytes() const;

    /*
     * Get the first written byte, nullptr for an invalid writer.
     */
    [[nodiscard]] const uint8_t *getData() const;

    /*
     * Get the number of written bytes, zero for an invalid writer.
     */
    [[nodiscard]] size_t getSize() const;

private:
    /*
     * Get whether the written bytes and the size of the next bytes fit into the maximum message size.
     * Get false for a size that a MessagePack header can not hold.
     * Make the writer invalid when they do not fit, so a huge value is refused before a byte of it is copied.
     */
    [[nodiscard]] bool getSizeAllowed(size_t size);

private:
    const MessageInspector::MessageLimits messageLimits; // limits of a message
    msgpack::sbuffer buffer;                             // written bytes
    msgpack::packer<msgpack::sbuffer> packer;            // packer into the buffer
    bool valid;                                          // every field was within the limits
};

} // namespace netcom::MessageWriter

#endif // NETCOM_MESSAGE_WRITER_H
