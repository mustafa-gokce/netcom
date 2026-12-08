#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include <msgpack.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/MessageInspector.h"
#include "../message/include/MessageReader.h"
#include "../message/include/MessageWriter.h"

using namespace netcom;

class TestMessageInspector
{
public:
    /*
     * Message inspector test fixture.
     */
    TestMessageInspector()
        : messageInspector()
        , messageLimits()
    {}
    ~TestMessageInspector() = default;

    /*
     * Get the bytes that a packer wrote.
     */
    [[nodiscard]] static std::vector<uint8_t> getBytes(const msgpack::sbuffer &buffer)
    {
        // expose a copy of the bytes
        const uint8_t *data = reinterpret_cast<const uint8_t *>(buffer.data());
        return std::vector<uint8_t>(data, data + buffer.size());
    }

    /*
     * Get a message of nested arrays, each of them holds the next one and the last one holds nil.
     */
    [[nodiscard]] static std::vector<uint8_t> getNestedArrayBytes(const size_t depth)
    {
        // wrap nil in the arrays
        std::vector<uint8_t> bytes(depth, 0x91);
        bytes.push_back(0xC0);
        return bytes;
    }

    /*
     * Get a message of nested maps, each of them holds the next one as the value of a nil key.
     */
    [[nodiscard]] static std::vector<uint8_t> getNestedMapBytes(const size_t depth)
    {
        // wrap nil in the maps
        std::vector<uint8_t> bytes;
        for (size_t index = 0; index < depth; ++index) {
            bytes.push_back(0x81);
            bytes.push_back(0xC0);
        }
        bytes.push_back(0xC0);
        return bytes;
    }

    /*
     * Get an array of nil elements.
     */
    [[nodiscard]] static std::vector<uint8_t> getNilArrayBytes(const uint32_t count)
    {
        // write the header and the elements
        msgpack::sbuffer buffer;
        msgpack::packer<msgpack::sbuffer> packer(buffer);
        packer.pack_array(count);
        std::vector<uint8_t> bytes = getBytes(buffer);
        bytes.insert(bytes.end(), count, 0xC0);
        return bytes;
    }

    /*
     * Get a map of nil keys and nil values.
     */
    [[nodiscard]] static std::vector<uint8_t> getNilMapBytes(const uint32_t count)
    {
        // write the header and the pairs
        msgpack::sbuffer buffer;
        msgpack::packer<msgpack::sbuffer> packer(buffer);
        packer.pack_map(count);
        std::vector<uint8_t> bytes = getBytes(buffer);
        bytes.insert(bytes.end(), 2 * static_cast<size_t>(count), 0xC0);
        return bytes;
    }

    /*
     * Get a string of the size.
     */
    [[nodiscard]] static std::vector<uint8_t> getStringBytes(const uint32_t size)
    {
        // write the header and the characters
        msgpack::sbuffer buffer;
        msgpack::packer<msgpack::sbuffer> packer(buffer);
        packer.pack_str(size);
        std::vector<uint8_t> bytes = getBytes(buffer);
        bytes.insert(bytes.end(), size, 0x61);
        return bytes;
    }

    /*
     * Get a binary of the size.
     */
    [[nodiscard]] static std::vector<uint8_t> getBinaryBytes(const uint32_t size)
    {
        // write the header and the bytes
        msgpack::sbuffer buffer;
        msgpack::packer<msgpack::sbuffer> packer(buffer);
        packer.pack_bin(size);
        std::vector<uint8_t> bytes = getBytes(buffer);
        bytes.insert(bytes.end(), size, 0x42);
        return bytes;
    }

    /*
     * Get an extension of the size.
     */
    [[nodiscard]] static std::vector<uint8_t> getExtensionBytes(const uint32_t size)
    {
        // write the header and the bytes
        msgpack::sbuffer buffer;
        msgpack::packer<msgpack::sbuffer> packer(buffer);
        packer.pack_ext(size, 5);
        std::vector<uint8_t> bytes = getBytes(buffer);
        bytes.insert(bytes.end(), size, 0x43);
        return bytes;
    }

    /*
     * Get a message with most kinds of object in it.
     */
    [[nodiscard]] static std::vector<uint8_t> getRichBytes()
    {
        // write an array of nine fields
        msgpack::sbuffer buffer;
        msgpack::packer<msgpack::sbuffer> packer(buffer);
        packer.pack_array(9);
        packer.pack_uint32(300);
        packer.pack_int32(-300);
        packer.pack_str(6);
        packer.pack_str_body("h\xC3\xA9llo", 6);
        packer.pack_map(2);
        packer.pack_str(1);
        packer.pack_str_body("k", 1);
        packer.pack_array(3);
        packer.pack_uint8(1);
        packer.pack_uint8(2);
        packer.pack_uint8(3);
        packer.pack_str(1);
        packer.pack_str_body("f", 1);
        packer.pack_double(1.5);
        packer.pack_bin(3);
        packer.pack_bin_body("\x01\x02\x03", 3);
        packer.pack_ext(2, 5);
        packer.pack_ext_body("\x01\x02", 2);
        packer.pack_ext(4, -1);
        packer.pack_ext_body("\x00\x00\x00\x01", 4);
        packer.pack_float(0.25F);
        packer.pack_true();
        return getBytes(buffer);
    }

    /*
     * Get the first object type of the bytes decoded by msgpack-c.
     */
    [[nodiscard]] static msgpack::type::object_type getDecodedType(const std::vector<uint8_t> &bytes)
    {
        // decode the first object and ignore the bytes after it
        size_t offset = 0;
        const msgpack::object_handle objectHandle
            = msgpack::unpack(reinterpret_cast<const char *>(bytes.data()), bytes.size(), offset);
        return objectHandle.get().type;
    }

    // delete copy and move operators
    TestMessageInspector(const TestMessageInspector &other) = delete;
    TestMessageInspector &operator=(const TestMessageInspector &other) = delete;
    TestMessageInspector(TestMessageInspector &&other) noexcept = delete;
    TestMessageInspector &operator=(TestMessageInspector &&other) noexcept = delete;

protected:
    MessageInspector::MessageInspector messageInspector; // inspector with the limits of the build
    MessageInspector::MessageLimits messageLimits;       // limits of the build
};

TEST_CASE_METHOD(TestMessageInspector,
                 "Message limits default to the build values",
                 "[MessageInspector][testMessageLimits]")
{
    // check every limit against Settings
    REQUIRE(messageLimits.maximumMessageSize == Settings::MaximumMessageSize);
    REQUIRE(messageLimits.maximumArraySize == Settings::MaximumArraySize);
    REQUIRE(messageLimits.maximumMapSize == Settings::MaximumMapSize);
    REQUIRE(messageLimits.maximumStringSize == Settings::MaximumStringSize);
    REQUIRE(messageLimits.maximumBinarySize == Settings::MaximumBinarySize);
    REQUIRE(messageLimits.maximumExtensionSize == Settings::MaximumExtensionSize);
    REQUIRE(messageLimits.maximumNestingDepth == Settings::MaximumNestingDepth);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Type of the first object comes from the first byte",
                 "[MessageInspector][peekType]")
{
    // check the first and the last byte of every format family
    const std::vector<std::pair<uint8_t, msgpack::type::object_type>> byteTypes = {
        {0x00, msgpack::type::object_type::POSITIVE_INTEGER},
        {0x7F, msgpack::type::object_type::POSITIVE_INTEGER},
        {0x80, msgpack::type::object_type::MAP},
        {0x8F, msgpack::type::object_type::MAP},
        {0x90, msgpack::type::object_type::ARRAY},
        {0x9F, msgpack::type::object_type::ARRAY},
        {0xA0, msgpack::type::object_type::STR},
        {0xBF, msgpack::type::object_type::STR},
        {0xC0, msgpack::type::object_type::NIL},
        {0xC2, msgpack::type::object_type::BOOLEAN},
        {0xC3, msgpack::type::object_type::BOOLEAN},
        {0xC4, msgpack::type::object_type::BIN},
        {0xC6, msgpack::type::object_type::BIN},
        {0xC7, msgpack::type::object_type::EXT},
        {0xC9, msgpack::type::object_type::EXT},
        {0xCA, msgpack::type::object_type::FLOAT32},
        {0xCB, msgpack::type::object_type::FLOAT64},
        {0xCC, msgpack::type::object_type::POSITIVE_INTEGER},
        {0xCF, msgpack::type::object_type::POSITIVE_INTEGER},
        {0xD4, msgpack::type::object_type::EXT},
        {0xD8, msgpack::type::object_type::EXT},
        {0xD9, msgpack::type::object_type::STR},
        {0xDB, msgpack::type::object_type::STR},
        {0xDC, msgpack::type::object_type::ARRAY},
        {0xDD, msgpack::type::object_type::ARRAY},
        {0xDE, msgpack::type::object_type::MAP},
        {0xDF, msgpack::type::object_type::MAP},
        {0xE0, msgpack::type::object_type::NEGATIVE_INTEGER},
        {0xFF, msgpack::type::object_type::NEGATIVE_INTEGER},
    };
    std::for_each(byteTypes.cbegin(),
                  byteTypes.cend(),
                  [](const std::pair<uint8_t, msgpack::type::object_type> &byteType) {
                      msgpack::type::object_type objectType = msgpack::type::object_type::NIL;
                      REQUIRE(MessageInspector::peekType(&byteType.first, 1, objectType));
                      REQUIRE(objectType == byteType.second);
                  });
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Type of a signed integer format comes from the sign of the value",
                 "[MessageInspector][peekType]")
{
    // check the four widths with a positive and a negative value
    msgpack::type::object_type objectType = msgpack::type::object_type::NIL;
    for (uint8_t formatByte = 0xD0; formatByte <= 0xD3; ++formatByte) {
        const std::vector<uint8_t> positiveBytes
            = {formatByte, 0x7F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
        REQUIRE(MessageInspector::peekType(positiveBytes.data(), positiveBytes.size(), objectType));
        REQUIRE(objectType == msgpack::type::object_type::POSITIVE_INTEGER);
        const std::vector<uint8_t> negativeBytes
            = {formatByte, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
        REQUIRE(MessageInspector::peekType(negativeBytes.data(), negativeBytes.size(), objectType));
        REQUIRE(objectType == msgpack::type::object_type::NEGATIVE_INTEGER);

        // the sign is not there in a lone format byte
        REQUIRE_FALSE(MessageInspector::peekType(&formatByte, 1, objectType));
    }
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Type of the first object is refused for no bytes and the unused byte",
                 "[MessageInspector][peekType]")
{
    // check no bytes
    msgpack::type::object_type objectType = msgpack::type::object_type::NIL;
    const uint8_t firstByte = 0x01;
    REQUIRE_FALSE(MessageInspector::peekType(nullptr, 0, objectType));
    REQUIRE_FALSE(MessageInspector::peekType(&firstByte, 0, objectType));
    REQUIRE_FALSE(MessageInspector::peekType(nullptr, 1, objectType));

    // check the byte that MessagePack never uses
    const uint8_t unusedByte = 0xC1;
    REQUIRE_FALSE(MessageInspector::peekType(&unusedByte, 1, objectType));

    // check that a refusal leaves the type alone
    REQUIRE(objectType == msgpack::type::object_type::NIL);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Type of the first object equals the type that msgpack-c decodes",
                 "[MessageInspector][peekType]")
{
    // decode every first byte that MessagePack uses (zeros follow it)
    static constexpr size_t paddingSize = 40;
    for (size_t firstByte = 0; firstByte <= 0xFF; ++firstByte) {
        // byte must be one that MessagePack uses
        CAPTURE(firstByte);
        if (firstByte == 0xC1) {
            continue;
        }

        // compare the peeked type with the decoded one
        std::vector<uint8_t> bytes(paddingSize, 0x00);
        bytes.at(0) = static_cast<uint8_t>(firstByte);
        msgpack::type::object_type objectType = msgpack::type::object_type::NIL;
        REQUIRE(MessageInspector::peekType(bytes.data(), bytes.size(), objectType));
        REQUIRE(objectType == getDecodedType(bytes));
    }
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Scalars are inspected as one node",
                 "[MessageInspector][inspect]")
{
    // check the bytes of every scalar kind
    const std::vector<std::vector<uint8_t>> messages = {
        {0xC0},
        {0xC2},
        {0xC3},
        {0x00},
        {0x7F},
        {0xE0},
        {0xCC, 0xFF},
        {0xCD, 0x01, 0x00},
        {0xCE, 0x00, 0x01, 0x00, 0x00},
        {0xCF, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00},
        {0xD0, 0x80},
        {0xD1, 0x80, 0x00},
        {0xD2, 0x80, 0x00, 0x00, 0x00},
        {0xD3, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0xCA, 0x3F, 0xC0, 0x00, 0x00},
        {0xCB, 0x3F, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0xA0},
        {0xA3, 0x61, 0x62, 0x63},
        {0xC4, 0x00},
        {0xC4, 0x02, 0x01, 0x02},
        {0xC7, 0x00, 0x05},
        {0xD6, 0xFF, 0x00, 0x00, 0x00, 0x01},
    };
    std::for_each(messages.cbegin(), messages.cend(), [this](const std::vector<uint8_t> &bytes) {
        REQUIRE(messageInspector.inspect(bytes.data(), bytes.size())
                == Definitions::MessageStatusType::DECODED);
        REQUIRE(messageInspector.getNodeCount() == static_cast<size_t>(1));
        REQUIRE(messageInspector.getNestingDepth() == static_cast<size_t>(0));
        REQUIRE(messageInspector.getParsedSize() == bytes.size());
    });
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Containers are inspected with their nodes and nesting",
                 "[MessageInspector][inspect]")
{
    // check an empty array and an empty map
    const std::vector<uint8_t> emptyArray = {0x90};
    REQUIRE(messageInspector.inspect(emptyArray.data(), emptyArray.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageInspector.getNodeCount() == static_cast<size_t>(1));
    REQUIRE(messageInspector.getNestingDepth() == static_cast<size_t>(1));
    const std::vector<uint8_t> emptyMap = {0x80};
    REQUIRE(messageInspector.inspect(emptyMap.data(), emptyMap.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageInspector.getNodeCount() == static_cast<size_t>(1));
    REQUIRE(messageInspector.getNestingDepth() == static_cast<size_t>(1));

    // check an array of three scalars
    const std::vector<uint8_t> flatArray = {0x93, 0x01, 0x02, 0x03};
    REQUIRE(messageInspector.inspect(flatArray.data(), flatArray.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageInspector.getNodeCount() == static_cast<size_t>(4));
    REQUIRE(messageInspector.getNestingDepth() == static_cast<size_t>(1));

    // check a map of two pairs that holds an array
    const std::vector<uint8_t> nestedMap = {0x82, 0x01, 0x92, 0x02, 0x03, 0x04, 0x05};
    REQUIRE(messageInspector.inspect(nestedMap.data(), nestedMap.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageInspector.getNodeCount() == static_cast<size_t>(7));
    REQUIRE(messageInspector.getNestingDepth() == static_cast<size_t>(2));

    // check that arrays side by side do not add up their nesting
    const std::vector<uint8_t> siblings = {0x93, 0x91, 0x01, 0x91, 0x02, 0x91, 0x03};
    REQUIRE(messageInspector.inspect(siblings.data(), siblings.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageInspector.getNestingDepth() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Rich message is inspected as decoded",
                 "[MessageInspector][inspect]")
{
    // inspect the message with most kinds of object
    const std::vector<uint8_t> bytes = getRichBytes();
    REQUIRE(messageInspector.inspect(bytes.data(), bytes.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageInspector.getNodeCount() == static_cast<size_t>(17));
    REQUIRE(messageInspector.getNestingDepth() == static_cast<size_t>(3));
    REQUIRE(messageInspector.getParsedSize() == bytes.size());
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Inspector forgets the last message when it inspects the next one",
                 "[MessageInspector][inspect]")
{
    // inspect a deep message and a refused one
    const std::vector<uint8_t> nested = getNestedArrayBytes(3);
    REQUIRE(messageInspector.inspect(nested.data(), nested.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageInspector.getNestingDepth() == static_cast<size_t>(3));
    const std::vector<uint8_t> trailing = {0x01, 0x02};
    REQUIRE(messageInspector.inspect(trailing.data(), trailing.size())
            == Definitions::MessageStatusType::TRAILING_BYTES);
    REQUIRE(messageInspector.getNestingDepth() == static_cast<size_t>(0));
    REQUIRE(messageInspector.getParsedSize() == static_cast<size_t>(1));

    // inspect a flat message after the refusals
    const std::vector<uint8_t> flat = {0x92, 0x01, 0x02};
    REQUIRE(messageInspector.inspect(flat.data(), flat.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageInspector.getNodeCount() == static_cast<size_t>(3));
    REQUIRE(messageInspector.getNestingDepth() == static_cast<size_t>(1));

    // inspect after a refusal in the middle of nesting
    const std::vector<uint8_t> refused = getNestedArrayBytes(Settings::MaximumNestingDepth + 1);
    REQUIRE(messageInspector.inspect(refused.data(), refused.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(messageInspector.inspect(flat.data(), flat.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageInspector.getNestingDepth() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Message above the maximum size is refused before a byte is read",
                 "[MessageInspector][inspect][testTooLarge]")
{
    // inspect a size that no memory backs
    REQUIRE(messageInspector.inspect(nullptr, Settings::MaximumMessageSize + 1)
            == Definitions::MessageStatusType::TOO_LARGE);
    REQUIRE(messageInspector.inspect(nullptr, std::numeric_limits<size_t>::max())
            == Definitions::MessageStatusType::TOO_LARGE);

    // inspect zeros of the size above the maximum
    const std::vector<uint8_t> tooLarge(Settings::MaximumMessageSize + 1, 0x00);
    REQUIRE(messageInspector.inspect(tooLarge.data(), tooLarge.size())
            == Definitions::MessageStatusType::TOO_LARGE);

    // inspect a message of exactly the maximum size (it passes the size check)
    std::vector<uint8_t> atLimit = getBinaryBytes(
        static_cast<uint32_t>(Settings::MaximumBinarySize));
    atLimit.resize(Settings::MaximumMessageSize, 0xC0);
    REQUIRE(messageInspector.inspect(atLimit.data(), atLimit.size())
            == Definitions::MessageStatusType::TRAILING_BYTES);
}

TEST_CASE_METHOD(TestMessageInspector, "Missing bytes are refused", "[MessageInspector][inspect]")
{
    // inspect no bytes
    const std::vector<uint8_t> empty;
    REQUIRE(messageInspector.inspect(empty.data(), empty.size())
            == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageInspector.inspect(nullptr, 0) == Definitions::MessageStatusType::TRUNCATED);

    // inspect a size without bytes
    REQUIRE(messageInspector.inspect(nullptr, 1)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Byte that MessagePack never uses is malformed",
                 "[MessageInspector][inspect]")
{
    // inspect the unused byte alone, inside an array and after an object
    const std::vector<uint8_t> alone = {0xC1};
    REQUIRE(messageInspector.inspect(alone.data(), alone.size())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    const std::vector<uint8_t> inside = {0x92, 0x01, 0xC1};
    REQUIRE(messageInspector.inspect(inside.data(), inside.size())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    const std::vector<uint8_t> after = {0x01, 0xC1};
    REQUIRE(messageInspector.inspect(after.data(), after.size())
            == Definitions::MessageStatusType::TRAILING_BYTES);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Bytes after the first object are refused",
                 "[MessageInspector][inspect][testTrailingBytes]")
{
    // inspect a scalar and an array with a byte after them
    const std::vector<uint8_t> scalar = {0x01, 0x02};
    REQUIRE(messageInspector.inspect(scalar.data(), scalar.size())
            == Definitions::MessageStatusType::TRAILING_BYTES);
    REQUIRE(messageInspector.getParsedSize() == static_cast<size_t>(1));
    const std::vector<uint8_t> array = {0x92, 0x01, 0x02, 0x03};
    REQUIRE(messageInspector.inspect(array.data(), array.size())
            == Definitions::MessageStatusType::TRAILING_BYTES);
    REQUIRE(messageInspector.getParsedSize() == static_cast<size_t>(3));

    // inspect two messages in a row
    const std::vector<uint8_t> twoMessages = {0x91, 0xC0, 0x91, 0xC0};
    REQUIRE(messageInspector.inspect(twoMessages.data(), twoMessages.size())
            == Definitions::MessageStatusType::TRAILING_BYTES);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Allocation bomb is refused before any object is allocated",
                 "[MessageInspector][inspect][testAllocationBomb]")
{
    // inspect the five bytes that declare four billion elements
    const std::vector<uint8_t> arrayBomb = {0xDD, 0xFF, 0xFF, 0xFF, 0xFF};
    REQUIRE(messageInspector.inspect(arrayBomb.data(), arrayBomb.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // inspect the same for a map
    const std::vector<uint8_t> mapBomb = {0xDF, 0xFF, 0xFF, 0xFF, 0xFF};
    REQUIRE(messageInspector.inspect(mapBomb.data(), mapBomb.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // inspect an array and a map of 16 bits at the largest count
    const std::vector<uint8_t> array16Bomb = {0xDC, 0xFF, 0xFF};
    REQUIRE(messageInspector.inspect(array16Bomb.data(), array16Bomb.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<uint8_t> map16Bomb = {0xDE, 0xFF, 0xFF};
    REQUIRE(messageInspector.inspect(map16Bomb.data(), map16Bomb.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // inspect the bomb inside an array
    const std::vector<uint8_t> insideBomb = {0x91, 0xDD, 0xFF, 0xFF, 0xFF, 0xFF};
    REQUIRE(messageInspector.inspect(insideBomb.data(), insideBomb.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // inspect strings, binaries and extensions that declare four billion bytes (no bytes follow)
    const std::vector<uint8_t> stringBomb = {0xDB, 0xFF, 0xFF, 0xFF, 0xFF};
    REQUIRE(messageInspector.inspect(stringBomb.data(), stringBomb.size())
            == Definitions::MessageStatusType::TRUNCATED);
    const std::vector<uint8_t> binaryBomb = {0xC6, 0xFF, 0xFF, 0xFF, 0xFF};
    REQUIRE(messageInspector.inspect(binaryBomb.data(), binaryBomb.size())
            == Definitions::MessageStatusType::TRUNCATED);
    const std::vector<uint8_t> extensionBomb = {0xC9, 0xFF, 0xFF, 0xFF, 0xFF, 0x05};
    REQUIRE(messageInspector.inspect(extensionBomb.data(), extensionBomb.size())
            == Definitions::MessageStatusType::TRUNCATED);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Array is refused above the maximum element count",
                 "[MessageInspector][inspect][testArrayLimit]")
{
    // inspect an array with the most elements
    const std::vector<uint8_t> atLimit = getNilArrayBytes(
        static_cast<uint32_t>(Settings::MaximumArraySize));
    REQUIRE(messageInspector.inspect(atLimit.data(), atLimit.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageInspector.getNodeCount() == Settings::MaximumArraySize + 1);

    // inspect an array with one element more (the header alone is enough)
    const std::vector<uint8_t> aboveLimit = getNilArrayBytes(
        static_cast<uint32_t>(Settings::MaximumArraySize + 1));
    REQUIRE(messageInspector.inspect(aboveLimit.data(), aboveLimit.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(messageInspector.inspect(aboveLimit.data(), 3)
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Map is refused above the maximum pair count",
                 "[MessageInspector][inspect][testMapLimit]")
{
    // inspect a map with the most pairs
    const std::vector<uint8_t> atLimit = getNilMapBytes(
        static_cast<uint32_t>(Settings::MaximumMapSize));
    REQUIRE(messageInspector.inspect(atLimit.data(), atLimit.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageInspector.getNodeCount() == 2 * Settings::MaximumMapSize + 1);

    // inspect a map with one pair more
    const std::vector<uint8_t> aboveLimit = getNilMapBytes(
        static_cast<uint32_t>(Settings::MaximumMapSize + 1));
    REQUIRE(messageInspector.inspect(aboveLimit.data(), aboveLimit.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "String is refused above the maximum size",
                 "[MessageInspector][inspect][testStringLimit]")
{
    // inspect the longest string and one byte more
    const std::vector<uint8_t> atLimit = getStringBytes(
        static_cast<uint32_t>(Settings::MaximumStringSize));
    REQUIRE(messageInspector.inspect(atLimit.data(), atLimit.size())
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> aboveLimit = getStringBytes(
        static_cast<uint32_t>(Settings::MaximumStringSize + 1));
    REQUIRE(messageInspector.inspect(aboveLimit.data(), aboveLimit.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // inspect the string inside an array
    std::vector<uint8_t> inside = {0x91};
    inside.insert(inside.end(), aboveLimit.cbegin(), aboveLimit.cend());
    REQUIRE(messageInspector.inspect(inside.data(), inside.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Binary is refused above the maximum size",
                 "[MessageInspector][inspect][testBinaryLimit]")
{
    // inspect the longest binary and one byte more
    const std::vector<uint8_t> atLimit = getBinaryBytes(
        static_cast<uint32_t>(Settings::MaximumBinarySize));
    REQUIRE(messageInspector.inspect(atLimit.data(), atLimit.size())
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> aboveLimit = getBinaryBytes(
        static_cast<uint32_t>(Settings::MaximumBinarySize + 1));
    REQUIRE(messageInspector.inspect(aboveLimit.data(), aboveLimit.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Extension is refused above the maximum size",
                 "[MessageInspector][inspect][testExtensionLimit]")
{
    // inspect the longest extension and one byte more
    const std::vector<uint8_t> atLimit = getExtensionBytes(
        static_cast<uint32_t>(Settings::MaximumExtensionSize));
    REQUIRE(messageInspector.inspect(atLimit.data(), atLimit.size())
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> aboveLimit = getExtensionBytes(
        static_cast<uint32_t>(Settings::MaximumExtensionSize + 1));
    REQUIRE(messageInspector.inspect(aboveLimit.data(), aboveLimit.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // inspect an empty extension
    const std::vector<uint8_t> empty = getExtensionBytes(0);
    REQUIRE(messageInspector.inspect(empty.data(), empty.size())
            == Definitions::MessageStatusType::DECODED);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Nesting is refused above the maximum depth",
                 "[MessageInspector][inspect][testDepthBomb]")
{
    // inspect arrays and maps nested as deep as allowed
    const std::vector<uint8_t> arrayAtLimit = getNestedArrayBytes(Settings::MaximumNestingDepth);
    REQUIRE(messageInspector.inspect(arrayAtLimit.data(), arrayAtLimit.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageInspector.getNestingDepth() == Settings::MaximumNestingDepth);
    const std::vector<uint8_t> mapAtLimit = getNestedMapBytes(Settings::MaximumNestingDepth);
    REQUIRE(messageInspector.inspect(mapAtLimit.data(), mapAtLimit.size())
            == Definitions::MessageStatusType::DECODED);

    // inspect one level more
    const std::vector<uint8_t> arrayAboveLimit = getNestedArrayBytes(Settings::MaximumNestingDepth
                                                                     + 1);
    REQUIRE(messageInspector.inspect(arrayAboveLimit.data(), arrayAboveLimit.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<uint8_t> mapAboveLimit = getNestedMapBytes(Settings::MaximumNestingDepth + 1);
    REQUIRE(messageInspector.inspect(mapAboveLimit.data(), mapAboveLimit.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // inspect a bomb that fills a whole message with array headers
    const std::vector<uint8_t> bomb = getNestedArrayBytes(Settings::MaximumMessageSize - 1);
    REQUIRE(messageInspector.inspect(bomb.data(), bomb.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Containers that declare more nodes than the message has bytes are truncated",
                 "[MessageInspector][inspect][testNodeFlood]")
{
    // inspect an array that declares its largest count with the header alone
    const uint32_t largestCount = static_cast<uint32_t>(Settings::MaximumArraySize);
    const std::vector<uint8_t> header = {0xDC,
                                         static_cast<uint8_t>(largestCount >> 8),
                                         static_cast<uint8_t>(largestCount & 0xFF)};
    REQUIRE(messageInspector.inspect(header.data(), header.size())
            == Definitions::MessageStatusType::TRUNCATED);

    // inspect arrays that each declare the largest count (nested as deep as allowed)
    std::vector<uint8_t> flood;
    for (size_t index = 0; index < Settings::MaximumNestingDepth; ++index) {
        flood.insert(flood.end(), header.cbegin(), header.cend());
    }
    REQUIRE(messageInspector.inspect(flood.data(), flood.size())
            == Definitions::MessageStatusType::TRUNCATED);

    // inspect an array of two that has one element
    const std::vector<uint8_t> oneMissing = {0x92, 0xC0};
    REQUIRE(messageInspector.inspect(oneMissing.data(), oneMissing.size())
            == Definitions::MessageStatusType::TRUNCATED);

    // inspect a map of one pair that has a key only
    const std::vector<uint8_t> valueMissing = {0x81, 0xC0};
    REQUIRE(messageInspector.inspect(valueMissing.data(), valueMissing.size())
            == Definitions::MessageStatusType::TRUNCATED);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Inspector leaves text and float values to the readers",
                 "[MessageInspector][inspect]")
{
    // inspect a string that is not UTF-8 and a float that is not a number
    const std::vector<uint8_t> badText = {0xA2, 0xC3, 0x28};
    REQUIRE(messageInspector.inspect(badText.data(), badText.size())
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> notANumber = {0xCB, 0x7F, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    REQUIRE(messageInspector.inspect(notANumber.data(), notANumber.size())
            == Definitions::MessageStatusType::DECODED);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Message is truncated at every offset",
                 "[MessageInspector][inspect][testTruncation]")
{
    // inspect every shorter prefix of a message with most kinds of object
    const std::vector<uint8_t> bytes = getRichBytes();
    REQUIRE(messageInspector.inspect(bytes.data(), bytes.size())
            == Definitions::MessageStatusType::DECODED);
    for (size_t size = 0; size < bytes.size(); ++size) {
        CAPTURE(size);
        REQUIRE(messageInspector.inspect(bytes.data(), size)
                == Definitions::MessageStatusType::TRUNCATED);
    }

    // inspect every shorter prefix of the deepest array and the widest map
    const std::vector<uint8_t> nested = getNestedArrayBytes(Settings::MaximumNestingDepth);
    for (size_t size = 0; size < nested.size(); ++size) {
        CAPTURE(size);
        REQUIRE(messageInspector.inspect(nested.data(), size)
                == Definitions::MessageStatusType::TRUNCATED);
    }
    const std::vector<uint8_t> wide = getNilMapBytes(
        static_cast<uint32_t>(Settings::MaximumMapSize));
    for (size_t size = 0; size < wide.size(); ++size) {
        CAPTURE(size);
        REQUIRE(messageInspector.inspect(wide.data(), size)
                == Definitions::MessageStatusType::TRUNCATED);
    }
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Message is truncated at every offset inside a scalar",
                 "[MessageInspector][inspect][testTruncation]")
{
    // inspect the prefixes of every scalar with a payload
    const std::vector<std::vector<uint8_t>> messages = {
        {0xCD, 0x01, 0x00},
        {0xCF, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00},
        {0xD3, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0xCB, 0x3F, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0xA3, 0x61, 0x62, 0x63},
        {0xD9, 0x02, 0x61, 0x62},
        {0xC5, 0x00, 0x02, 0x01, 0x02},
        {0xC8, 0x00, 0x02, 0x05, 0x01, 0x02},
        {0xD8,
         0x05,
         0x01,
         0x02,
         0x03,
         0x04,
         0x05,
         0x06,
         0x07,
         0x08,
         0x09,
         0x0A,
         0x0B,
         0x0C,
         0x0D,
         0x0E,
         0x0F,
         0x10},
    };
    std::for_each(messages.cbegin(), messages.cend(), [this](const std::vector<uint8_t> &bytes) {
        CAPTURE(bytes);
        for (size_t size = 0; size < bytes.size(); ++size) {
            CAPTURE(size);
            REQUIRE(messageInspector.inspect(bytes.data(), size)
                    == Definitions::MessageStatusType::TRUNCATED);
        }
        REQUIRE(messageInspector.inspect(bytes.data(), bytes.size())
                == Definitions::MessageStatusType::DECODED);
    });
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Own limits replace the limits of the build",
                 "[MessageInspector][testMessageLimits]")
{
    // inspect with small limits
    MessageInspector::MessageLimits smallLimits;
    smallLimits.maximumMessageSize = 64;
    smallLimits.maximumArraySize = 3;
    smallLimits.maximumMapSize = 1;
    smallLimits.maximumStringSize = 4;
    smallLimits.maximumBinarySize = 5;
    smallLimits.maximumExtensionSize = 2;
    smallLimits.maximumNestingDepth = 2;
    MessageInspector::MessageInspector smallInspector(smallLimits);
    const std::vector<uint8_t> threeElements = {0x93, 0x01, 0x02, 0x03};
    REQUIRE(smallInspector.inspect(threeElements.data(), threeElements.size())
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> fourElements = {0x94, 0x01, 0x02, 0x03, 0x04};
    REQUIRE(smallInspector.inspect(fourElements.data(), fourElements.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<uint8_t> twoPairs = {0x82, 0x01, 0x02, 0x03, 0x04};
    REQUIRE(smallInspector.inspect(twoPairs.data(), twoPairs.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<uint8_t> longString = getStringBytes(5);
    REQUIRE(smallInspector.inspect(longString.data(), longString.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<uint8_t> longBinary = getBinaryBytes(6);
    REQUIRE(smallInspector.inspect(longBinary.data(), longBinary.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<uint8_t> longExtension = getExtensionBytes(3);
    REQUIRE(smallInspector.inspect(longExtension.data(), longExtension.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<uint8_t> deep = getNestedArrayBytes(3);
    REQUIRE(smallInspector.inspect(deep.data(), deep.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<uint8_t> tooLarge(65, 0x00);
    REQUIRE(smallInspector.inspect(tooLarge.data(), tooLarge.size())
            == Definitions::MessageStatusType::TOO_LARGE);

    // inspect with larger limits than the build
    MessageInspector::MessageLimits largeLimits;
    largeLimits.maximumNestingDepth = Settings::MaximumNestingDepth + 10;
    MessageInspector::MessageInspector largeInspector(largeLimits);
    const std::vector<uint8_t> deeper = getNestedArrayBytes(Settings::MaximumNestingDepth + 10);
    REQUIRE(largeInspector.inspect(deeper.data(), deeper.size())
            == Definitions::MessageStatusType::DECODED);
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Message that the inspector accepts decodes within the limits",
                 "[MessageInspector][inspect][testRandomBytes]")
{
    // mutate the bytes of valid messages with a fixed seed
    std::mt19937 generator(20261207);
    std::vector<std::vector<uint8_t>> seeds;
    seeds.push_back(getRichBytes());
    seeds.push_back(getNestedArrayBytes(Settings::MaximumNestingDepth));
    seeds.push_back(getNestedMapBytes(Settings::MaximumNestingDepth - 1));
    seeds.push_back(getStringBytes(40));
    seeds.push_back(getExtensionBytes(Settings::MaximumExtensionSize));
    const msgpack::unpack_limit unpackLimit(Settings::MaximumArraySize,
                                            Settings::MaximumMapSize,
                                            Settings::MaximumStringSize,
                                            Settings::MaximumBinarySize,
                                            Settings::MaximumExtensionSize + 1,
                                            Settings::MaximumNestingDepth);
    static constexpr size_t roundCount = 4000;
    static constexpr size_t maximumChangeCount = 3;
    size_t decodedCount = 0;
    size_t refusedCount = 0;
    for (size_t round = 0; round < roundCount; ++round) {
        // change one to three bytes of a seed
        CAPTURE(round);
        std::vector<uint8_t> bytes = seeds.at(round % seeds.size());
        const size_t changeCount = 1 + generator() % maximumChangeCount;
        for (size_t change = 0; change < changeCount; ++change) {
            bytes.at(generator() % bytes.size()) = static_cast<uint8_t>(generator() % 256);
        }

        // decode what the inspector accepts (a thrown exception fails the test)
        if (messageInspector.inspect(bytes.data(), bytes.size())
            == Definitions::MessageStatusType::DECODED) {
            size_t offset = 0;
            [[maybe_unused]] const msgpack::object_handle objectHandle
                = msgpack::unpack(reinterpret_cast<const char *>(bytes.data()),
                                  bytes.size(),
                                  offset,
                                  nullptr,
                                  nullptr,
                                  unpackLimit);
            REQUIRE(offset == bytes.size());
            REQUIRE(messageInspector.getParsedSize() == bytes.size());
            REQUIRE(messageInspector.getNestingDepth() <= Settings::MaximumNestingDepth);
            REQUIRE(messageInspector.getNodeCount() <= bytes.size());
            ++decodedCount;
        } else {
            ++refusedCount;
        }
    }

    // check that both outcomes happened
    REQUIRE(decodedCount > static_cast<size_t>(100));
    REQUIRE(refusedCount > static_cast<size_t>(100));
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Inspector accepts every value that the writer writes",
                 "[MessageInspector][inspect][testWriterRoundTrip]")
{
    // write one value of every kind in an array
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(11);
    messageWriter.writeNil();
    messageWriter.writeBool(true);
    messageWriter.writeUint(std::numeric_limits<uint64_t>::max());
    messageWriter.writeInt(std::numeric_limits<int64_t>::min());
    messageWriter.writeDouble(-0.5);
    messageWriter.writeString("text");
    const std::vector<uint8_t> binary = {1, 2, 3};
    messageWriter.writeBinary(binary.data(), binary.size());
    messageWriter.writeTimestamp(std::chrono::milliseconds(1700000000123));
    messageWriter.writeExtension(1, binary.data(), binary.size());
    messageWriter.writeMap(1);
    messageWriter.writeString("key");
    messageWriter.writeArray(0);
    messageWriter.writeInt(-1);
    REQUIRE(messageWriter.getValid());

    // inspect the bytes and read them back
    const std::vector<uint8_t> bytes = messageWriter.getBytes();
    REQUIRE(messageInspector.inspect(bytes.data(), bytes.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageInspector.getNodeCount() == static_cast<size_t>(14));
    MessageReader::MessageReader messageReader;
    REQUIRE(messageReader.open(bytes.data(), bytes.size())
            == Definitions::MessageStatusType::DECODED);
    std::vector<msgpack::object> elements;
    REQUIRE(MessageReader::readArray(messageReader.getObject(), 11, elements));
    uint64_t largest = 0;
    REQUIRE(MessageReader::readUint64(elements.at(2), largest));
    REQUIRE(largest == std::numeric_limits<uint64_t>::max());
    int64_t smallest = 0;
    REQUIRE(MessageReader::readInt64(elements.at(3), smallest));
    REQUIRE(smallest == std::numeric_limits<int64_t>::min());
    std::chrono::milliseconds wallTime = std::chrono::milliseconds::zero();
    REQUIRE(MessageReader::readTimestamp(elements.at(7), wallTime));
    REQUIRE(wallTime == std::chrono::milliseconds(1700000000123));
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Message text has one line per node indented by depth",
                 "[MessageInspector][getMessageText]")
{
    // get the text of an array with a nested map
    const std::vector<uint8_t> bytes
        = {0x95, 0x01, 0xFE, 0xA2, 0x68, 0x69, 0xC4, 0x02, 0x01, 0x02, 0x81, 0xC0, 0xC3};
    std::string text = "stale";
    REQUIRE(MessageInspector::getMessageText(bytes.data(), bytes.size(), text)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(text
            == "array 5\n"
               "  uint 1\n"
               "  int -2\n"
               "  str 2 \"hi\"\n"
               "  bin 2 01 02\n"
               "  map 1\n"
               "    nil\n"
               "    bool true\n");
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Message text names every kind of node",
                 "[MessageInspector][getMessageText]")
{
    // get the text of the message with most kinds of object
    const std::vector<uint8_t> bytes = getRichBytes();
    std::string text;
    REQUIRE(MessageInspector::getMessageText(bytes.data(), bytes.size(), text)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(text
            == "array 9\n"
               "  uint 300\n"
               "  int -300\n"
               "  str 6 \"h\\xC3\\xA9llo\"\n"
               "  map 2\n"
               "    str 1 \"k\"\n"
               "    array 3\n"
               "      uint 1\n"
               "      uint 2\n"
               "      uint 3\n"
               "    str 1 \"f\"\n"
               "    float64 1.5\n"
               "  bin 3 01 02 03\n"
               "  ext 5 2 01 02\n"
               "  ext -1 4 00 00 00 01\n"
               "  float32 0.25\n"
               "  bool true\n");
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Message text of a long string and a long binary is cut",
                 "[MessageInspector][getMessageText]")
{
    // get the text of a string and a binary above the shown size
    const std::vector<uint8_t> stringBytes = getStringBytes(100);
    std::string text;
    REQUIRE(MessageInspector::getMessageText(stringBytes.data(), stringBytes.size(), text)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(text == "str 100 \"" + std::string(64, 'a') + "...\"\n");
    const std::vector<uint8_t> binaryBytes = getBinaryBytes(20);
    REQUIRE(MessageInspector::getMessageText(binaryBytes.data(), binaryBytes.size(), text)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(text == "bin 20 42 42 42 42 42 42 42 42 42 42 42 42 42 42 42 42 ...\n");

    // get the text of a string with a quote, a backslash and a control byte
    const std::vector<uint8_t> escaped = {0xA4, 0x22, 0x5C, 0x0A, 0x7F};
    REQUIRE(MessageInspector::getMessageText(escaped.data(), escaped.size(), text)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(text == "str 4 \"\\\"\\\\\\x0A\\x7F\"\n");
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Message text is empty for a message that is not decoded",
                 "[MessageInspector][getMessageText]")
{
    // get the text of refused messages
    std::string text = "stale";
    const std::vector<uint8_t> trailing = {0x01, 0x02};
    REQUIRE(MessageInspector::getMessageText(trailing.data(), trailing.size(), text)
            == Definitions::MessageStatusType::TRAILING_BYTES);
    REQUIRE(text.empty());
    text = "stale";
    const std::vector<uint8_t> truncated = {0x92, 0x01};
    REQUIRE(MessageInspector::getMessageText(truncated.data(), truncated.size(), text)
            == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(text.empty());
    text = "stale";
    const std::vector<uint8_t> bomb = {0xDD, 0xFF, 0xFF, 0xFF, 0xFF};
    REQUIRE(MessageInspector::getMessageText(bomb.data(), bomb.size(), text)
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(text.empty());
    text = "stale";
    REQUIRE(MessageInspector::getMessageText(nullptr, 0, text)
            == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(text.empty());
    text = "stale";
    REQUIRE(MessageInspector::getMessageText(nullptr, Settings::MaximumMessageSize + 1, text)
            == Definitions::MessageStatusType::TOO_LARGE);
    REQUIRE(text.empty());
}

TEST_CASE_METHOD(TestMessageInspector,
                 "Message text of special floats and wide integers is exact",
                 "[MessageInspector][getMessageText]")
{
    // get the text of an array with the extremes
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(4);
    messageWriter.writeUint(std::numeric_limits<uint64_t>::max());
    messageWriter.writeInt(std::numeric_limits<int64_t>::min());
    messageWriter.writeDouble(0.1);
    messageWriter.writeDouble(-0.0);
    const std::vector<uint8_t> bytes = messageWriter.getBytes();
    std::string text;
    REQUIRE(MessageInspector::getMessageText(bytes.data(), bytes.size(), text)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(text
            == "array 4\n"
               "  uint 18446744073709551615\n"
               "  int -9223372036854775808\n"
               "  float64 0.10000000000000001\n"
               "  float64 -0\n");
}
