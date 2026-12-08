#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include <msgpack.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/MessageInspector.h"
#include "../message/include/MessageReader.h"
#include "../message/include/MessageWriter.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestMessageReader
{
public:
    /*
     * Message reader test fixture.
     */
    TestMessageReader()
        : messageReader()
    {}
    ~TestMessageReader() = default;

    /*
     * Open the bytes on the reader of the fixture and get the object, the bytes must decode.
     */
    [[nodiscard]] const msgpack::object &getObjectOf(const std::vector<uint8_t> &bytes)
    {
        // open the bytes
        REQUIRE(this->messageReader.open(bytes.data(), bytes.size())
                == Definitions::MessageStatusType::DECODED);
        return this->messageReader.getObject();
    }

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
     * Get a message of a counter, a name, a binary and a time, written by the writer of the library.
     */
    [[nodiscard]] static std::vector<uint8_t> getRecordBytes()
    {
        // write the fields
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeArray(6);
        messageWriter.writeUint(300);
        messageWriter.writeString("h\xC3\xA9llo");
        const std::vector<uint8_t> binary = {0x01, 0x02, 0x03};
        messageWriter.writeBinary(binary.data(), binary.size());
        messageWriter.writeTimestamp(1700000000123ms);
        messageWriter.writeDouble(2.5);
        messageWriter.writeMap(1);
        messageWriter.writeString("k");
        messageWriter.writeInt(-7);
        REQUIRE(messageWriter.getValid());
        return messageWriter.getBytes();
    }

    // delete copy and move operators
    TestMessageReader(const TestMessageReader &other) = delete;
    TestMessageReader &operator=(const TestMessageReader &other) = delete;
    TestMessageReader(TestMessageReader &&other) noexcept = delete;
    TestMessageReader &operator=(TestMessageReader &&other) noexcept = delete;

protected:
    MessageReader::MessageReader messageReader; // reader with the limits of the build
};

TEST_CASE_METHOD(TestMessageReader, "New reader holds no object", "[MessageReader][testNewReader]")
{
    // check the state before the first message
    REQUIRE_FALSE(messageReader.getOpened());
    REQUIRE(messageReader.getObject().is_nil());
}

TEST_CASE_METHOD(TestMessageReader,
                 "Message that is decoded gives its object",
                 "[MessageReader][open]")
{
    // open a counter
    const std::vector<uint8_t> bytes = {0xCD, 0x01, 0x2C};
    REQUIRE(messageReader.open(bytes.data(), bytes.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageReader.getOpened());
    REQUIRE(messageReader.getObject().type == msgpack::type::object_type::POSITIVE_INTEGER);
    REQUIRE(messageReader.getObject().via.u64 == static_cast<uint64_t>(300));
}

TEST_CASE_METHOD(TestMessageReader, "Reader closes and opens again", "[MessageReader][close]")
{
    // open a message and close it
    const std::vector<uint8_t> first = {0xC3};
    REQUIRE(messageReader.open(first.data(), first.size())
            == Definitions::MessageStatusType::DECODED);
    messageReader.close();
    REQUIRE_FALSE(messageReader.getOpened());
    REQUIRE(messageReader.getObject().is_nil());

    // close a reader that is closed
    messageReader.close();
    REQUIRE_FALSE(messageReader.getOpened());

    // open another message
    const std::vector<uint8_t> second = {0x07};
    REQUIRE(messageReader.open(second.data(), second.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageReader.getObject().via.u64 == static_cast<uint64_t>(7));
    const std::vector<uint8_t> third = {0xC2};
    REQUIRE(messageReader.open(third.data(), third.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageReader.getObject().type == msgpack::type::object_type::BOOLEAN);
}

TEST_CASE_METHOD(TestMessageReader,
                 "Refused message leaves the reader closed",
                 "[MessageReader][open]")
{
    // open a message and then one that is refused
    const std::vector<uint8_t> good = {0x07};
    REQUIRE(messageReader.open(good.data(), good.size()) == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> bad = {0x92, 0x01};
    REQUIRE(messageReader.open(bad.data(), bad.size()) == Definitions::MessageStatusType::TRUNCATED);

    // check that nothing of the first message is left
    REQUIRE_FALSE(messageReader.getOpened());
    REQUIRE(messageReader.getObject().is_nil());
}

TEST_CASE_METHOD(TestMessageReader,
                 "Size is checked before a byte is touched",
                 "[MessageReader][open][testTooLarge]")
{
    // open a size that no memory backs
    REQUIRE(messageReader.open(nullptr, Settings::MaximumMessageSize + 1)
            == Definitions::MessageStatusType::TOO_LARGE);
    REQUIRE(messageReader.open(nullptr, std::numeric_limits<size_t>::max())
            == Definitions::MessageStatusType::TOO_LARGE);
    REQUIRE_FALSE(messageReader.getOpened());

    // open zeros above the size
    const std::vector<uint8_t> tooLarge(Settings::MaximumMessageSize + 1, 0x00);
    REQUIRE(messageReader.open(tooLarge.data(), tooLarge.size())
            == Definitions::MessageStatusType::TOO_LARGE);
}

TEST_CASE_METHOD(TestMessageReader,
                 "Missing bytes are truncated or malformed",
                 "[MessageReader][open][testTruncated]")
{
    // open no bytes
    const std::vector<uint8_t> empty;
    REQUIRE(messageReader.open(empty.data(), empty.size())
            == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(messageReader.open(nullptr, 0) == Definitions::MessageStatusType::TRUNCATED);

    // open a size without bytes
    REQUIRE(messageReader.open(nullptr, 1) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestMessageReader,
                 "Byte that MessagePack never uses is malformed",
                 "[MessageReader][open][testMalformed]")
{
    // open the unused byte alone and inside an array
    const std::vector<uint8_t> alone = {0xC1};
    REQUIRE(messageReader.open(alone.data(), alone.size())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    const std::vector<uint8_t> inside = {0x92, 0x01, 0xC1};
    REQUIRE(messageReader.open(inside.data(), inside.size())
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE_FALSE(messageReader.getOpened());
}

TEST_CASE_METHOD(TestMessageReader,
                 "Bytes after the object are refused",
                 "[MessageReader][open][testTrailingBytes]")
{
    // open an object with a byte after it
    const std::vector<uint8_t> scalar = {0x01, 0x02};
    REQUIRE(messageReader.open(scalar.data(), scalar.size())
            == Definitions::MessageStatusType::TRAILING_BYTES);
    REQUIRE_FALSE(messageReader.getOpened());
    REQUIRE(messageReader.getObject().is_nil());

    // open two messages in a row
    const std::vector<uint8_t> twoMessages = {0x91, 0xC0, 0x91, 0xC0};
    REQUIRE(messageReader.open(twoMessages.data(), twoMessages.size())
            == Definitions::MessageStatusType::TRAILING_BYTES);

    // open a message that ends with a zero byte
    std::vector<uint8_t> padded = getStringBytes(3);
    padded.push_back(0x00);
    REQUIRE(messageReader.open(padded.data(), padded.size())
            == Definitions::MessageStatusType::TRAILING_BYTES);
}

TEST_CASE_METHOD(TestMessageReader,
                 "Bombs are refused before any object is allocated",
                 "[MessageReader][open][testBombs]")
{
    // open the five bytes that declare four billion elements
    const std::vector<uint8_t> arrayBomb = {0xDD, 0xFF, 0xFF, 0xFF, 0xFF};
    REQUIRE(messageReader.open(arrayBomb.data(), arrayBomb.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<uint8_t> mapBomb = {0xDF, 0xFF, 0xFF, 0xFF, 0xFF};
    REQUIRE(messageReader.open(mapBomb.data(), mapBomb.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // open the array of the largest count that 16 bits hold
    const std::vector<uint8_t> array16Bomb = {0xDC, 0xFF, 0xFF};
    REQUIRE(messageReader.open(array16Bomb.data(), array16Bomb.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // open the string and the binary that declare bytes which do not come
    const std::vector<uint8_t> stringBomb = {0xDB, 0xFF, 0xFF, 0xFF, 0xFF};
    REQUIRE(messageReader.open(stringBomb.data(), stringBomb.size())
            == Definitions::MessageStatusType::TRUNCATED);
    const std::vector<uint8_t> binaryBomb = {0xC6, 0xFF, 0xFF, 0xFF, 0xFF};
    REQUIRE(messageReader.open(binaryBomb.data(), binaryBomb.size())
            == Definitions::MessageStatusType::TRUNCATED);

    // open the depth bomb that fills a whole message
    const std::vector<uint8_t> depthBomb = getNestedArrayBytes(Settings::MaximumMessageSize - 1);
    REQUIRE(messageReader.open(depthBomb.data(), depthBomb.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // open arrays that declare more elements than the message holds bytes
    const std::vector<uint8_t> flood = {0x9F, 0x9F, 0x9F, 0x9F, 0xC0};
    REQUIRE(messageReader.open(flood.data(), flood.size())
            == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE_FALSE(messageReader.getOpened());
}

TEST_CASE_METHOD(TestMessageReader,
                 "Every container and object limit is exact",
                 "[MessageReader][open][testLimits]")
{
    // open the largest array and one element more
    const std::vector<uint8_t> arrayAtLimit = getNilArrayBytes(
        static_cast<uint32_t>(Settings::MaximumArraySize));
    REQUIRE(messageReader.open(arrayAtLimit.data(), arrayAtLimit.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageReader.getObject().via.array.size == Settings::MaximumArraySize);
    const std::vector<uint8_t> arrayAboveLimit = getNilArrayBytes(
        static_cast<uint32_t>(Settings::MaximumArraySize + 1));
    REQUIRE(messageReader.open(arrayAboveLimit.data(), arrayAboveLimit.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // open the largest map and one pair more
    const std::vector<uint8_t> mapAtLimit = getNilMapBytes(
        static_cast<uint32_t>(Settings::MaximumMapSize));
    REQUIRE(messageReader.open(mapAtLimit.data(), mapAtLimit.size())
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> mapAboveLimit = getNilMapBytes(
        static_cast<uint32_t>(Settings::MaximumMapSize + 1));
    REQUIRE(messageReader.open(mapAboveLimit.data(), mapAboveLimit.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // open the longest string and one byte more
    const std::vector<uint8_t> stringAtLimit = getStringBytes(
        static_cast<uint32_t>(Settings::MaximumStringSize));
    REQUIRE(messageReader.open(stringAtLimit.data(), stringAtLimit.size())
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> stringAboveLimit = getStringBytes(
        static_cast<uint32_t>(Settings::MaximumStringSize + 1));
    REQUIRE(messageReader.open(stringAboveLimit.data(), stringAboveLimit.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // open the longest binary and one byte more
    const std::vector<uint8_t> binaryAtLimit = getBinaryBytes(
        static_cast<uint32_t>(Settings::MaximumBinarySize));
    REQUIRE(messageReader.open(binaryAtLimit.data(), binaryAtLimit.size())
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> binaryAboveLimit = getBinaryBytes(
        static_cast<uint32_t>(Settings::MaximumBinarySize + 1));
    REQUIRE(messageReader.open(binaryAboveLimit.data(), binaryAboveLimit.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // open the longest extension and one byte more (the type byte does not count)
    const std::vector<uint8_t> extensionAtLimit = getExtensionBytes(
        static_cast<uint32_t>(Settings::MaximumExtensionSize));
    REQUIRE(messageReader.open(extensionAtLimit.data(), extensionAtLimit.size())
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(messageReader.getObject().via.ext.size == Settings::MaximumExtensionSize);
    const std::vector<uint8_t> extensionAboveLimit = getExtensionBytes(
        static_cast<uint32_t>(Settings::MaximumExtensionSize + 1));
    REQUIRE(messageReader.open(extensionAboveLimit.data(), extensionAboveLimit.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // open the deepest nesting and one level more
    const std::vector<uint8_t> depthAtLimit = getNestedArrayBytes(Settings::MaximumNestingDepth);
    REQUIRE(messageReader.open(depthAtLimit.data(), depthAtLimit.size())
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> depthAboveLimit = getNestedArrayBytes(Settings::MaximumNestingDepth
                                                                     + 1);
    REQUIRE(messageReader.open(depthAboveLimit.data(), depthAboveLimit.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);

    // open a message of the largest size whose object ends before its last byte
    std::vector<uint8_t> sizeAtLimit = getNilArrayBytes(
        static_cast<uint32_t>(Settings::MaximumArraySize));
    sizeAtLimit.resize(Settings::MaximumMessageSize, 0xC0);
    REQUIRE(messageReader.open(sizeAtLimit.data(), sizeAtLimit.size())
            == Definitions::MessageStatusType::TRAILING_BYTES);
}

TEST_CASE_METHOD(TestMessageReader,
                 "Own limits replace the limits of the build",
                 "[MessageReader][open][testMessageLimits]")
{
    // open with small limits
    MessageInspector::MessageLimits smallLimits;
    smallLimits.maximumMessageSize = 64;
    smallLimits.maximumArraySize = 3;
    smallLimits.maximumMapSize = 1;
    smallLimits.maximumStringSize = 4;
    smallLimits.maximumBinarySize = 5;
    smallLimits.maximumExtensionSize = 2;
    smallLimits.maximumNestingDepth = 2;
    MessageReader::MessageReader smallReader(smallLimits);
    const std::vector<uint8_t> threeElements = {0x93, 0x01, 0x02, 0x03};
    REQUIRE(smallReader.open(threeElements.data(), threeElements.size())
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> fourElements = {0x94, 0x01, 0x02, 0x03, 0x04};
    REQUIRE(smallReader.open(fourElements.data(), fourElements.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<uint8_t> longString = getStringBytes(5);
    REQUIRE(smallReader.open(longString.data(), longString.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<uint8_t> extension = getExtensionBytes(2);
    REQUIRE(smallReader.open(extension.data(), extension.size())
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> longExtension = getExtensionBytes(3);
    REQUIRE(smallReader.open(longExtension.data(), longExtension.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<uint8_t> deep = getNestedArrayBytes(3);
    REQUIRE(smallReader.open(deep.data(), deep.size())
            == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    const std::vector<uint8_t> deepEnough = getNestedArrayBytes(2);
    REQUIRE(smallReader.open(deepEnough.data(), deepEnough.size())
            == Definitions::MessageStatusType::DECODED);
    const std::vector<uint8_t> tooLarge(65, 0x00);
    REQUIRE(smallReader.open(tooLarge.data(), tooLarge.size())
            == Definitions::MessageStatusType::TOO_LARGE);
}

TEST_CASE_METHOD(TestMessageReader,
                 "Message is truncated at every offset",
                 "[MessageReader][open][testTruncation]")
{
    // open every shorter prefix of a message with every kind of field
    const std::vector<uint8_t> bytes = getRecordBytes();
    REQUIRE(messageReader.open(bytes.data(), bytes.size())
            == Definitions::MessageStatusType::DECODED);
    for (size_t size = 0; size < bytes.size(); ++size) {
        CAPTURE(size);
        REQUIRE(messageReader.open(bytes.data(), size) == Definitions::MessageStatusType::TRUNCATED);
        REQUIRE_FALSE(messageReader.getOpened());
    }

    // open every shorter prefix of the deepest message
    const std::vector<uint8_t> nested = getNestedArrayBytes(Settings::MaximumNestingDepth);
    for (size_t size = 0; size < nested.size(); ++size) {
        CAPTURE(size);
        REQUIRE(messageReader.open(nested.data(), size)
                == Definitions::MessageStatusType::TRUNCATED);
    }
}

TEST_CASE_METHOD(TestMessageReader,
                 "Object stays valid after the received bytes are gone",
                 "[MessageReader][open][testCopy]")
{
    // open a message and overwrite and free the bytes that it came from
    std::vector<uint8_t> bytes = getRecordBytes();
    REQUIRE(messageReader.open(bytes.data(), bytes.size())
            == Definitions::MessageStatusType::DECODED);
    std::fill(bytes.begin(), bytes.end(), 0xFF);
    bytes.clear();
    bytes.shrink_to_fit();

    // read the fields
    std::vector<msgpack::object> elements;
    REQUIRE(MessageReader::readArray(messageReader.getObject(), 6, elements));
    std::string name;
    REQUIRE(MessageReader::readString(elements.at(1), Settings::MaximumStringSize, name));
    REQUIRE(name == "h\xC3\xA9llo");
    std::vector<uint8_t> binary;
    REQUIRE(MessageReader::readBinary(elements.at(2), Settings::MaximumBinarySize, binary));
    REQUIRE(binary == std::vector<uint8_t>({0x01, 0x02, 0x03}));
    std::chrono::milliseconds wallTime = std::chrono::milliseconds::zero();
    REQUIRE(MessageReader::readTimestamp(elements.at(3), wallTime));
    REQUIRE(wallTime == 1700000000123ms);
}

TEST_CASE_METHOD(TestMessageReader,
                 "Unsigned integers are read within their width",
                 "[MessageReader][readUint8][readUint16][readUint32][readUint64]")
{
    // read zero and the largest value of every width
    const std::vector<uint8_t> zero = {0x00};
    uint8_t value8 = 9;
    uint16_t value16 = 9;
    uint32_t value32 = 9;
    uint64_t value64 = 9;
    const msgpack::object &zeroObject = getObjectOf(zero);
    REQUIRE(MessageReader::readUint8(zeroObject, value8));
    REQUIRE(MessageReader::readUint16(zeroObject, value16));
    REQUIRE(MessageReader::readUint32(zeroObject, value32));
    REQUIRE(MessageReader::readUint64(zeroObject, value64));
    REQUIRE(value8 == 0);
    REQUIRE(value16 == 0);
    REQUIRE(value32 == static_cast<uint32_t>(0));
    REQUIRE(value64 == static_cast<uint64_t>(0));

    // read a value that fits in 8 bits
    const std::vector<uint8_t> byteValue = {0xCC, 0xFF};
    const msgpack::object &byteObject = getObjectOf(byteValue);
    REQUIRE(MessageReader::readUint8(byteObject, value8));
    REQUIRE(value8 == 255);

    // read a value that needs 16 bits
    const std::vector<uint8_t> wordValue = {0xCD, 0x01, 0x00};
    const msgpack::object &wordObject = getObjectOf(wordValue);
    value8 = 9;
    REQUIRE_FALSE(MessageReader::readUint8(wordObject, value8));
    REQUIRE(value8 == 9);
    REQUIRE(MessageReader::readUint16(wordObject, value16));
    REQUIRE(value16 == 256);

    // read the largest 16-bit value and one more
    const std::vector<uint8_t> largestWord = {0xCD, 0xFF, 0xFF};
    const msgpack::object &largestWordObject = getObjectOf(largestWord);
    REQUIRE(MessageReader::readUint16(largestWordObject, value16));
    REQUIRE(value16 == 65535);
    const std::vector<uint8_t> doubleWord = {0xCE, 0x00, 0x01, 0x00, 0x00};
    const msgpack::object &doubleWordObject = getObjectOf(doubleWord);
    value16 = 9;
    REQUIRE_FALSE(MessageReader::readUint16(doubleWordObject, value16));
    REQUIRE(value16 == 9);
    REQUIRE(MessageReader::readUint32(doubleWordObject, value32));
    REQUIRE(value32 == static_cast<uint32_t>(65536));

    // read the largest 32-bit value and one more
    const std::vector<uint8_t> largestDoubleWord = {0xCE, 0xFF, 0xFF, 0xFF, 0xFF};
    const msgpack::object &largestDoubleWordObject = getObjectOf(largestDoubleWord);
    REQUIRE(MessageReader::readUint32(largestDoubleWordObject, value32));
    REQUIRE(value32 == std::numeric_limits<uint32_t>::max());
    const std::vector<uint8_t> quadWord = {0xCF, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00};
    const msgpack::object &quadWordObject = getObjectOf(quadWord);
    value32 = 9;
    REQUIRE_FALSE(MessageReader::readUint32(quadWordObject, value32));
    REQUIRE(value32 == static_cast<uint32_t>(9));
    REQUIRE(MessageReader::readUint64(quadWordObject, value64));
    REQUIRE(value64 == static_cast<uint64_t>(4294967296));

    // read the largest 64-bit value
    const std::vector<uint8_t> largest = {0xCF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    const msgpack::object &largestObject = getObjectOf(largest);
    REQUIRE(MessageReader::readUint64(largestObject, value64));
    REQUIRE(value64 == std::numeric_limits<uint64_t>::max());
}

TEST_CASE_METHOD(TestMessageReader,
                 "Unsigned integer is refused for another type",
                 "[MessageReader][readUint8][readUint16][readUint32][readUint64]")
{
    // read a negative integer, a float, a string, a boolean, nil and an array
    const std::vector<std::vector<uint8_t>> messages = {
        {0xFF},
        {0xD0, 0x80},
        {0xCA, 0x3F, 0x80, 0x00, 0x00},
        {0xA1, 0x31},
        {0xC3},
        {0xC0},
        {0x90},
        {0xC4, 0x01, 0x01},
    };
    std::for_each(messages.cbegin(), messages.cend(), [this](const std::vector<uint8_t> &bytes) {
        const msgpack::object &object = getObjectOf(bytes);
        uint8_t value8 = 9;
        uint16_t value16 = 9;
        uint32_t value32 = 9;
        uint64_t value64 = 9;
        REQUIRE_FALSE(MessageReader::readUint8(object, value8));
        REQUIRE_FALSE(MessageReader::readUint16(object, value16));
        REQUIRE_FALSE(MessageReader::readUint32(object, value32));
        REQUIRE_FALSE(MessageReader::readUint64(object, value64));
        REQUIRE(value8 == 9);
        REQUIRE(value16 == 9);
        REQUIRE(value32 == static_cast<uint32_t>(9));
        REQUIRE(value64 == static_cast<uint64_t>(9));
    });
}

TEST_CASE_METHOD(TestMessageReader,
                 "Signed integer is read from either sign",
                 "[MessageReader][readInt64]")
{
    // read values around zero and the extremes
    const std::vector<std::pair<std::vector<uint8_t>, int64_t>> cases = {
        {{0x00}, 0},
        {{0x7F}, 127},
        {{0xFF}, -1},
        {{0xE0}, -32},
        {{0xD0, 0x80}, -128},
        {{0xD0, 0x05}, 5},
        {{0xD1, 0x80, 0x00}, -32768},
        {{0xD2, 0x80, 0x00, 0x00, 0x00}, -2147483648},
        {{0xCF, 0x7F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
         std::numeric_limits<int64_t>::max()},
        {{0xD3, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
         std::numeric_limits<int64_t>::min()},
    };
    std::for_each(cases.cbegin(),
                  cases.cend(),
                  [this](const std::pair<std::vector<uint8_t>, int64_t> &testCase) {
                      int64_t value = 9;
                      REQUIRE(MessageReader::readInt64(getObjectOf(testCase.first), value));
                      REQUIRE(value == testCase.second);
                  });
}

TEST_CASE_METHOD(TestMessageReader,
                 "Signed integer is refused above its range and for another type",
                 "[MessageReader][readInt64]")
{
    // read a positive integer above the largest signed value
    int64_t value = 9;
    const std::vector<uint8_t> aboveRange = {0xCF, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    REQUIRE_FALSE(MessageReader::readInt64(getObjectOf(aboveRange), value));
    const std::vector<uint8_t> largest = {0xCF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    REQUIRE_FALSE(MessageReader::readInt64(getObjectOf(largest), value));

    // read other types
    const std::vector<uint8_t> floatBytes = {0xCB, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    REQUIRE_FALSE(MessageReader::readInt64(getObjectOf(floatBytes), value));
    const std::vector<uint8_t> text = {0xA1, 0x31};
    REQUIRE_FALSE(MessageReader::readInt64(getObjectOf(text), value));
    const std::vector<uint8_t> nil = {0xC0};
    REQUIRE_FALSE(MessageReader::readInt64(getObjectOf(nil), value));
    REQUIRE(value == 9);
}

TEST_CASE_METHOD(TestMessageReader, "Boolean is read", "[MessageReader][readBool]")
{
    // read both values
    bool value = false;
    const std::vector<uint8_t> trueBytes = {0xC3};
    REQUIRE(MessageReader::readBool(getObjectOf(trueBytes), value));
    REQUIRE(value);
    const std::vector<uint8_t> falseBytes = {0xC2};
    REQUIRE(MessageReader::readBool(getObjectOf(falseBytes), value));
    REQUIRE_FALSE(value);

    // read an integer, nil and a string
    value = true;
    const std::vector<uint8_t> one = {0x01};
    REQUIRE_FALSE(MessageReader::readBool(getObjectOf(one), value));
    const std::vector<uint8_t> nil = {0xC0};
    REQUIRE_FALSE(MessageReader::readBool(getObjectOf(nil), value));
    const std::vector<uint8_t> text = {0xA4, 0x74, 0x72, 0x75, 0x65};
    REQUIRE_FALSE(MessageReader::readBool(getObjectOf(text), value));
    REQUIRE(value);
}

TEST_CASE_METHOD(TestMessageReader, "Float is read in 32 and 64 bits", "[MessageReader][readDouble]")
{
    // read a 64-bit value and a 32-bit value
    double value = 0.0;
    const std::vector<uint8_t> doubleBytes = {0xCB, 0x3F, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    REQUIRE(MessageReader::readDouble(getObjectOf(doubleBytes), value));
    REQUIRE(value == Catch::Approx(1.5));
    const std::vector<uint8_t> floatBytes = {0xCA, 0xC0, 0x20, 0x00, 0x00};
    REQUIRE(MessageReader::readDouble(getObjectOf(floatBytes), value));
    REQUIRE(value == Catch::Approx(-2.5));

    // read the extremes that are finite
    const std::vector<uint8_t> largest = {0xCB, 0x7F, 0xEF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    REQUIRE(MessageReader::readDouble(getObjectOf(largest), value));
    REQUIRE(value > 1.0e308);
    const std::vector<uint8_t> smallest = {0xCB, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01};
    REQUIRE(MessageReader::readDouble(getObjectOf(smallest), value));
    REQUIRE(value > 0.0);
    REQUIRE(value < 1.0e-300);
}

TEST_CASE_METHOD(TestMessageReader,
                 "Float that is not finite is refused",
                 "[MessageReader][readDouble][testNotFinite]")
{
    // read the not-a-number and the infinities of both widths
    const std::vector<std::vector<uint8_t>> messages = {
        {0xCB, 0x7F, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0xCB, 0xFF, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0xCB, 0x7F, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0xCB, 0xFF, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0xCB, 0x7F, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01},
        {0xCA, 0x7F, 0xC0, 0x00, 0x00},
        {0xCA, 0x7F, 0x80, 0x00, 0x00},
        {0xCA, 0xFF, 0x80, 0x00, 0x00},
    };
    std::for_each(messages.cbegin(), messages.cend(), [this](const std::vector<uint8_t> &bytes) {
        double value = 0.5;
        REQUIRE_FALSE(MessageReader::readDouble(getObjectOf(bytes), value));
        REQUIRE(value == Catch::Approx(0.5));
    });
}

TEST_CASE_METHOD(TestMessageReader,
                 "Float is refused for an integer and another type",
                 "[MessageReader][readDouble]")
{
    // read an integer in each sign, a string and nil
    double value = 0.5;
    const std::vector<uint8_t> positive = {0x01};
    REQUIRE_FALSE(MessageReader::readDouble(getObjectOf(positive), value));
    const std::vector<uint8_t> negative = {0xFF};
    REQUIRE_FALSE(MessageReader::readDouble(getObjectOf(negative), value));
    const std::vector<uint8_t> text = {0xA1, 0x31};
    REQUIRE_FALSE(MessageReader::readDouble(getObjectOf(text), value));
    const std::vector<uint8_t> nil = {0xC0};
    REQUIRE_FALSE(MessageReader::readDouble(getObjectOf(nil), value));
}

TEST_CASE_METHOD(TestMessageReader, "String is read", "[MessageReader][readString]")
{
    // read an empty string and a short one
    std::string value = "stale";
    const std::vector<uint8_t> empty = {0xA0};
    REQUIRE(MessageReader::readString(getObjectOf(empty), Settings::MaximumStringSize, value));
    REQUIRE(value.empty());
    const std::vector<uint8_t> text = {0xA3, 0x61, 0x62, 0x63};
    REQUIRE(MessageReader::readString(getObjectOf(text), Settings::MaximumStringSize, value));
    REQUIRE(value == "abc");

    // read a string with a zero byte
    const std::vector<uint8_t> withZero = {0xA3, 0x61, 0x00, 0x62};
    REQUIRE(MessageReader::readString(getObjectOf(withZero), Settings::MaximumStringSize, value));
    REQUIRE(value == std::string("a\0b", 3));
}

TEST_CASE_METHOD(TestMessageReader,
                 "String is refused above the maximum size of the caller",
                 "[MessageReader][readString]")
{
    // read a string of three bytes with a maximum of three and of two
    std::string value = "stale";
    const std::vector<uint8_t> text = {0xA3, 0x61, 0x62, 0x63};
    const msgpack::object &object = getObjectOf(text);
    REQUIRE(MessageReader::readString(object, 3, value));
    REQUIRE(value == "abc");
    value = "stale";
    REQUIRE_FALSE(MessageReader::readString(object, 2, value));
    REQUIRE(value == "stale");

    // read an empty string with a maximum of zero
    const std::vector<uint8_t> empty = {0xA0};
    REQUIRE(MessageReader::readString(getObjectOf(empty), 0, value));
}

TEST_CASE_METHOD(TestMessageReader,
                 "String is refused for another type",
                 "[MessageReader][readString]")
{
    // read a binary, an integer and nil
    std::string value = "stale";
    const std::vector<uint8_t> binary = {0xC4, 0x01, 0x61};
    REQUIRE_FALSE(
        MessageReader::readString(getObjectOf(binary), Settings::MaximumStringSize, value));
    const std::vector<uint8_t> integer = {0x61};
    REQUIRE_FALSE(
        MessageReader::readString(getObjectOf(integer), Settings::MaximumStringSize, value));
    const std::vector<uint8_t> nil = {0xC0};
    REQUIRE_FALSE(MessageReader::readString(getObjectOf(nil), Settings::MaximumStringSize, value));
    REQUIRE(value == "stale");
}

TEST_CASE_METHOD(TestMessageReader,
                 "String of well formed UTF-8 is read",
                 "[MessageReader][readString][testUtf8]")
{
    // read every length of a sequence and the code points at the edges of the ranges
    const std::vector<std::vector<uint8_t>> texts = {
        {0x7F},
        {0xC2, 0x80},
        {0xDF, 0xBF},
        {0xC3, 0xA9},
        {0xE0, 0xA0, 0x80},
        {0xE2, 0x82, 0xAC},
        {0xED, 0x9F, 0xBF},
        {0xEE, 0x80, 0x80},
        {0xEF, 0xBF, 0xBF},
        {0xF0, 0x90, 0x80, 0x80},
        {0xF0, 0x9F, 0x98, 0x80},
        {0xF4, 0x8F, 0xBF, 0xBF},
        {0x61, 0xC3, 0xA9, 0xE2, 0x82, 0xAC, 0xF0, 0x9F, 0x98, 0x80, 0x7A},
        {0x00},
    };
    std::for_each(texts.cbegin(), texts.cend(), [this](const std::vector<uint8_t> &text) {
        std::vector<uint8_t> bytes = {static_cast<uint8_t>(0xA0 + text.size())};
        bytes.insert(bytes.end(), text.cbegin(), text.cend());
        std::string value;
        REQUIRE(MessageReader::readString(getObjectOf(bytes), Settings::MaximumStringSize, value));
        REQUIRE(value.size() == text.size());
    });
}

TEST_CASE_METHOD(TestMessageReader,
                 "String of malformed UTF-8 is refused",
                 "[MessageReader][readString][testUtf8]")
{
    // read the byte sequences that UTF-8 forbids
    const std::vector<std::vector<uint8_t>> texts = {
        {0x80},
        {0xBF},
        {0xC0, 0x80},
        {0xC1, 0xBF},
        {0xC2},
        {0xC3, 0x28},
        {0xE0, 0x80, 0x80},
        {0xE0, 0x9F, 0xBF},
        {0xE2, 0x82},
        {0xE2, 0x28, 0xA1},
        {0xED, 0xA0, 0x80},
        {0xED, 0xBF, 0xBF},
        {0xF0, 0x80, 0x80, 0x80},
        {0xF0, 0x8F, 0xBF, 0xBF},
        {0xF0, 0x9F, 0x98},
        {0xF4, 0x90, 0x80, 0x80},
        {0xF5, 0x80, 0x80, 0x80},
        {0xF8, 0x88, 0x80, 0x80, 0x80},
        {0xFE},
        {0xFF},
        {0x61, 0x62, 0xC3},
        {0xC3, 0xA9, 0x80},
    };
    std::for_each(texts.cbegin(), texts.cend(), [this](const std::vector<uint8_t> &text) {
        std::vector<uint8_t> bytes = {static_cast<uint8_t>(0xA0 + text.size())};
        bytes.insert(bytes.end(), text.cbegin(), text.cend());
        std::string value = "stale";
        REQUIRE_FALSE(
            MessageReader::readString(getObjectOf(bytes), Settings::MaximumStringSize, value));
        REQUIRE(value == "stale");
    });
}

TEST_CASE_METHOD(TestMessageReader, "Binary is read", "[MessageReader][readBinary]")
{
    // read an empty binary and a short one
    std::vector<uint8_t> value = {0x09};
    const std::vector<uint8_t> empty = {0xC4, 0x00};
    REQUIRE(MessageReader::readBinary(getObjectOf(empty), Settings::MaximumBinarySize, value));
    REQUIRE(value.empty());
    const std::vector<uint8_t> bytes = {0xC4, 0x03, 0x00, 0xFF, 0x7F};
    REQUIRE(MessageReader::readBinary(getObjectOf(bytes), Settings::MaximumBinarySize, value));
    REQUIRE(value == std::vector<uint8_t>({0x00, 0xFF, 0x7F}));

    // read the maximum size of the caller
    const msgpack::object &object = getObjectOf(bytes);
    REQUIRE(MessageReader::readBinary(object, 3, value));
    value = {0x09};
    REQUIRE_FALSE(MessageReader::readBinary(object, 2, value));
    REQUIRE(value == std::vector<uint8_t>({0x09}));
}

TEST_CASE_METHOD(TestMessageReader,
                 "Binary is refused for a string and other types",
                 "[MessageReader][readBinary]")
{
    // read a string, an array of integers and nil
    std::vector<uint8_t> value = {0x09};
    const std::vector<uint8_t> text = {0xA1, 0x61};
    REQUIRE_FALSE(MessageReader::readBinary(getObjectOf(text), Settings::MaximumBinarySize, value));
    const std::vector<uint8_t> array = {0x91, 0x01};
    REQUIRE_FALSE(MessageReader::readBinary(getObjectOf(array), Settings::MaximumBinarySize, value));
    const std::vector<uint8_t> nil = {0xC0};
    REQUIRE_FALSE(MessageReader::readBinary(getObjectOf(nil), Settings::MaximumBinarySize, value));
    REQUIRE(value == std::vector<uint8_t>({0x09}));
}

TEST_CASE_METHOD(TestMessageReader, "Array is read with its elements", "[MessageReader][readArray]")
{
    // read an array of three elements with three fields
    std::vector<msgpack::object> elements;
    const std::vector<uint8_t> bytes = {0x93, 0x01, 0xA1, 0x61, 0xC0};
    const msgpack::object &object = getObjectOf(bytes);
    REQUIRE(MessageReader::readArray(object, 3, elements));
    REQUIRE(elements.size() == static_cast<size_t>(3));
    REQUIRE(elements.at(0).type == msgpack::type::object_type::POSITIVE_INTEGER);
    REQUIRE(elements.at(1).type == msgpack::type::object_type::STR);
    REQUIRE(elements.at(2).is_nil());

    // read it with fewer fields (the later elements of a newer protocol stay readable)
    REQUIRE(MessageReader::readArray(object, 2, elements));
    REQUIRE(elements.size() == static_cast<size_t>(3));
    REQUIRE(MessageReader::readArray(object, 0, elements));
    REQUIRE(elements.size() == static_cast<size_t>(3));

    // read it with more fields
    elements.clear();
    REQUIRE_FALSE(MessageReader::readArray(object, 4, elements));
    REQUIRE(elements.empty());
}

TEST_CASE_METHOD(TestMessageReader,
                 "Empty array is read and a map is not an array",
                 "[MessageReader][readArray]")
{
    // read an empty array for no fields and for one field
    std::vector<msgpack::object> elements;
    elements.push_back(msgpack::object());
    const std::vector<uint8_t> empty = {0x90};
    REQUIRE(MessageReader::readArray(getObjectOf(empty), 0, elements));
    REQUIRE(elements.empty());
    REQUIRE_FALSE(MessageReader::readArray(getObjectOf(empty), 1, elements));

    // read a map, a binary and an integer
    const std::vector<uint8_t> map = {0x81, 0x01, 0x02};
    REQUIRE_FALSE(MessageReader::readArray(getObjectOf(map), 0, elements));
    const std::vector<uint8_t> binary = {0xC4, 0x01, 0x01};
    REQUIRE_FALSE(MessageReader::readArray(getObjectOf(binary), 0, elements));
    const std::vector<uint8_t> integer = {0x01};
    REQUIRE_FALSE(MessageReader::readArray(getObjectOf(integer), 0, elements));
}

TEST_CASE_METHOD(TestMessageReader, "Map is read with its pairs", "[MessageReader][readMap]")
{
    // read a map of two pairs
    std::vector<msgpack::object_kv> pairs;
    const std::vector<uint8_t> bytes = {0x82, 0xA1, 0x61, 0x01, 0x02, 0xC3};
    REQUIRE(MessageReader::readMap(getObjectOf(bytes), pairs));
    REQUIRE(pairs.size() == static_cast<size_t>(2));
    REQUIRE(pairs.at(0).key.type == msgpack::type::object_type::STR);
    REQUIRE(pairs.at(0).val.via.u64 == static_cast<uint64_t>(1));
    REQUIRE(pairs.at(1).key.via.u64 == static_cast<uint64_t>(2));
    REQUIRE(pairs.at(1).val.via.boolean);

    // read an empty map
    const std::vector<uint8_t> empty = {0x80};
    REQUIRE(MessageReader::readMap(getObjectOf(empty), pairs));
    REQUIRE(pairs.empty());

    // read an array, nil and a string
    const std::vector<uint8_t> array = {0x92, 0x01, 0x02};
    REQUIRE_FALSE(MessageReader::readMap(getObjectOf(array), pairs));
    const std::vector<uint8_t> nil = {0xC0};
    REQUIRE_FALSE(MessageReader::readMap(getObjectOf(nil), pairs));
    const std::vector<uint8_t> text = {0xA1, 0x61};
    REQUIRE_FALSE(MessageReader::readMap(getObjectOf(text), pairs));
}

TEST_CASE_METHOD(TestMessageReader,
                 "Timestamp is read in the three layouts",
                 "[MessageReader][readTimestamp]")
{
    // read the layouts of 32 bits, 64 bits and 96 bits
    const std::vector<std::pair<std::vector<uint8_t>, std::chrono::milliseconds>> cases = {
        {{0xD6, 0xFF, 0x00, 0x00, 0x00, 0x00}, 0ms},
        {{0xD6, 0xFF, 0x00, 0x00, 0x03, 0xE8}, 1000000ms},
        {{0xD6, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}, 4294967295000ms},
        {{0xD7, 0xFF, 0x77, 0x35, 0x94, 0x00, 0x00, 0x00, 0x00, 0x01}, 1500ms},
        {{0xD7, 0xFF, 0x00, 0x7A, 0x11, 0xFC, 0x00, 0x00, 0x00, 0x01}, 1001ms},
        {{0xD7, 0xFF, 0xEE, 0x6B, 0x27, 0xFC, 0x00, 0x00, 0x00, 0x00}, 999ms},
        {{0xC7, 0x0C, 0xFF, 0x1D, 0xCD, 0x65, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE},
         -1500ms},
        {{0xC7, 0x0C, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
         -1000ms},
        {{0xC7, 0x0C, 0xFF, 0x30, 0x19, 0xD7, 0xC0, 0x00, 0x20, 0xC4, 0x9B, 0xA5, 0xE3, 0x53, 0xF7},
         std::chrono::milliseconds::max()},
        {{0xC7, 0x0C, 0xFF, 0x0B, 0x71, 0xB0, 0x00, 0xFF, 0xDF, 0x3B, 0x64, 0x5A, 0x1C, 0xAC, 0x08},
         std::chrono::milliseconds::min()},
    };
    std::for_each(cases.cbegin(),
                  cases.cend(),
                  [this](
                      const std::pair<std::vector<uint8_t>, std::chrono::milliseconds> &testCase) {
                      std::chrono::milliseconds wallTime = std::chrono::milliseconds::zero();
                      REQUIRE(MessageReader::readTimestamp(getObjectOf(testCase.first), wallTime));
                      REQUIRE(wallTime == testCase.second);
                  });
}

TEST_CASE_METHOD(TestMessageReader,
                 "Timestamp is refused for a wrong extension, size or value",
                 "[MessageReader][readTimestamp][testTimestampRefused]")
{
    // read timestamps that are not valid
    const std::vector<std::vector<uint8_t>> messages = {
        {0xD6, 0x01, 0x00, 0x00, 0x00, 0x00},
        {0xD5, 0xFF, 0x00, 0x00},
        {0xD4, 0xFF, 0x00},
        {0xD8,
         0xFF,
         0x00,
         0x00,
         0x00,
         0x00,
         0x00,
         0x00,
         0x00,
         0x00,
         0x00,
         0x00,
         0x00,
         0x00,
         0x00,
         0x00,
         0x00,
         0x00},
        {0xC7, 0x05, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0xC7, 0x00, 0xFF},
        {0xD7, 0xFF, 0xEE, 0x6B, 0x28, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0xC7, 0x0C, 0xFF, 0x3B, 0x9A, 0xCA, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0xC7, 0x0C, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x7F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
        {0xC7, 0x0C, 0xFF, 0x30, 0x29, 0x1A, 0x00, 0x00, 0x20, 0xC4, 0x9B, 0xA5, 0xE3, 0x53, 0xF7},
        {0xC7, 0x0C, 0xFF, 0x0B, 0x62, 0x6D, 0xC0, 0xFF, 0xDF, 0x3B, 0x64, 0x5A, 0x1C, 0xAC, 0x08},
        {0xC7, 0x0C, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
        {0xCE, 0x00, 0x00, 0x00, 0x01},
        {0xC0},
    };
    std::for_each(messages.cbegin(), messages.cend(), [this](const std::vector<uint8_t> &bytes) {
        std::chrono::milliseconds wallTime = 77ms;
        REQUIRE_FALSE(MessageReader::readTimestamp(getObjectOf(bytes), wallTime));
        REQUIRE(wallTime == 77ms);
    });
}

TEST_CASE_METHOD(TestMessageReader,
                 "Timestamp reads a time that the writer of the library wrote",
                 "[MessageReader][readTimestamp]")
{
    // write times of every layout in one array and read them back
    const std::vector<int64_t> times
        = {0, 1, 1700000000000, 1700000000123, 4294967296000, -1, -86400000};
    MessageWriter::MessageWriter writer;
    writer.writeArray(static_cast<uint32_t>(times.size()));
    std::for_each(times.cbegin(), times.cend(), [&writer](const int64_t time) {
        writer.writeTimestamp(std::chrono::milliseconds(time));
    });
    const std::vector<uint8_t> bytes = writer.getBytes();
    std::vector<msgpack::object> elements;
    REQUIRE(MessageReader::readArray(getObjectOf(bytes), times.size(), elements));
    for (size_t index = 0; index < times.size(); ++index) {
        CAPTURE(index);
        std::chrono::milliseconds wallTime = std::chrono::milliseconds::zero();
        REQUIRE(MessageReader::readTimestamp(elements.at(index), wallTime));
        REQUIRE(wallTime.count() == times.at(index));
    }
}

TEST_CASE_METHOD(TestMessageReader,
                 "Extension is read for its type",
                 "[MessageReader][readExtension]")
{
    // read an extension of the type 5 with two bytes
    std::vector<uint8_t> value = {0x09};
    const std::vector<uint8_t> bytes = {0xD5, 0x05, 0xAA, 0xBB};
    const msgpack::object &object = getObjectOf(bytes);
    REQUIRE(MessageReader::readExtension(object, 5, value));
    REQUIRE(value == std::vector<uint8_t>({0xAA, 0xBB}));

    // read it for another type
    value = {0x09};
    REQUIRE_FALSE(MessageReader::readExtension(object, 6, value));
    REQUIRE_FALSE(MessageReader::readExtension(object, -1, value));
    REQUIRE_FALSE(MessageReader::readExtension(object, 0, value));
    REQUIRE(value == std::vector<uint8_t>({0x09}));

    // read an empty extension of the highest type
    const std::vector<uint8_t> empty = {0xC7, 0x00, 0x7F};
    REQUIRE(MessageReader::readExtension(getObjectOf(empty), 127, value));
    REQUIRE(value.empty());

    // read a negative type of the caller (the timestamp)
    const std::vector<uint8_t> timestamp = {0xD6, 0xFF, 0x00, 0x00, 0x00, 0x01};
    REQUIRE(MessageReader::readExtension(getObjectOf(timestamp), -1, value));
    REQUIRE(value == std::vector<uint8_t>({0x00, 0x00, 0x00, 0x01}));
}

TEST_CASE_METHOD(TestMessageReader,
                 "Extension is refused for another type of object",
                 "[MessageReader][readExtension]")
{
    // read a binary, a string and nil
    std::vector<uint8_t> value = {0x09};
    const std::vector<uint8_t> binary = {0xC4, 0x01, 0x01};
    REQUIRE_FALSE(MessageReader::readExtension(getObjectOf(binary), 1, value));
    const std::vector<uint8_t> text = {0xA1, 0x61};
    REQUIRE_FALSE(MessageReader::readExtension(getObjectOf(text), 1, value));
    const std::vector<uint8_t> nil = {0xC0};
    REQUIRE_FALSE(MessageReader::readExtension(getObjectOf(nil), 1, value));
}

TEST_CASE_METHOD(TestMessageReader,
                 "Fields that the writer wrote are read back equal",
                 "[MessageReader][testRoundTrip]")
{
    // read the message of the fixture helper field by field
    const std::vector<uint8_t> bytes = getRecordBytes();
    std::vector<msgpack::object> elements;
    REQUIRE(MessageReader::readArray(getObjectOf(bytes), 6, elements));
    uint16_t counter = 0;
    REQUIRE(MessageReader::readUint16(elements.at(0), counter));
    REQUIRE(counter == 300);
    std::string name;
    REQUIRE(MessageReader::readString(elements.at(1), Settings::MaximumStringSize, name));
    REQUIRE(name == "h\xC3\xA9llo");
    double value = 0.0;
    REQUIRE(MessageReader::readDouble(elements.at(4), value));
    REQUIRE(value == Catch::Approx(2.5));
    std::vector<msgpack::object_kv> pairs;
    REQUIRE(MessageReader::readMap(elements.at(5), pairs));
    REQUIRE(pairs.size() == static_cast<size_t>(1));
    int64_t negative = 0;
    REQUIRE(MessageReader::readInt64(pairs.at(0).val, negative));
    REQUIRE(negative == -7);
}

TEST_CASE_METHOD(TestMessageReader,
                 "Reader and inspector agree on every refusal",
                 "[MessageReader][open][testInspectorAgrees]")
{
    // mutate the bytes of valid messages with a fixed seed
    std::mt19937 generator(7122026);
    std::vector<std::vector<uint8_t>> seeds;
    seeds.push_back(getRecordBytes());
    seeds.push_back(getNestedArrayBytes(Settings::MaximumNestingDepth));
    seeds.push_back(getStringBytes(30));
    seeds.push_back(getExtensionBytes(Settings::MaximumExtensionSize));
    MessageInspector::MessageInspector inspector;
    static constexpr size_t roundCount = 4000;
    static constexpr size_t maximumChangeCount = 4;
    static constexpr size_t resizePeriod = 7;
    static constexpr size_t maximumGrowth = 4;
    size_t decodedCount = 0;
    for (size_t round = 0; round < roundCount; ++round) {
        // change up to four bytes and now and then cut or extend the message
        CAPTURE(round);
        std::vector<uint8_t> bytes = seeds.at(round % seeds.size());
        const size_t changeCount = 1 + generator() % maximumChangeCount;
        for (size_t change = 0; change < changeCount; ++change) {
            bytes.at(generator() % bytes.size()) = static_cast<uint8_t>(generator() % 256);
        }
        if (round % resizePeriod == 0) {
            bytes.resize(generator() % (bytes.size() + maximumGrowth), 0xC0);
        }

        // check that the reader gives the answer of the inspector
        const Definitions::MessageStatusType inspected = inspector.inspect(bytes.data(),
                                                                           bytes.size());
        const Definitions::MessageStatusType opened = messageReader.open(bytes.data(), bytes.size());
        REQUIRE(opened == inspected);
        REQUIRE(messageReader.getOpened() == (opened == Definitions::MessageStatusType::DECODED));

        // message must be decoded to be packed again
        if (opened != Definitions::MessageStatusType::DECODED) {
            continue;
        }

        // pack the object again and decode that again
        ++decodedCount;
        msgpack::sbuffer buffer;
        msgpack::pack(buffer, messageReader.getObject());
        REQUIRE(buffer.size() <= bytes.size());
        MessageReader::MessageReader secondReader;
        REQUIRE(secondReader.open(reinterpret_cast<const uint8_t *>(buffer.data()), buffer.size())
                == Definitions::MessageStatusType::DECODED);
        msgpack::sbuffer secondBuffer;
        msgpack::pack(secondBuffer, secondReader.getObject());
        REQUIRE(std::string(secondBuffer.data(), secondBuffer.size())
                == std::string(buffer.data(), buffer.size()));
    }

    // check that mutations kept messages that decode
    REQUIRE(decodedCount > static_cast<size_t>(100));
}

TEST_CASE_METHOD(TestMessageReader,
                 "Readers of different threads decode at the same time",
                 "[MessageReader][testThreads]")
{
    // decode the same message on four threads (each one has its own reader)
    static constexpr size_t threadCount = 4;
    static constexpr size_t roundCount = 200;
    const std::vector<uint8_t> bytes = getRecordBytes();
    std::atomic<size_t> successCount(0);
    std::vector<std::thread> threads;
    for (size_t index = 0; index < threadCount; ++index) {
        threads.emplace_back([&bytes, &successCount]() {
            MessageReader::MessageReader reader;
            for (size_t round = 0; round < roundCount; ++round) {
                // decode and read a field
                std::vector<msgpack::object> elements;
                std::string name;
                if (reader.open(bytes.data(), bytes.size())
                        == Definitions::MessageStatusType::DECODED
                    && MessageReader::readArray(reader.getObject(), 6, elements)
                    && MessageReader::readString(elements.at(1), Settings::MaximumStringSize, name)
                    && name == "h\xC3\xA9llo") {
                    ++successCount;
                }
            }
        });
    }

    // wait for every thread
    std::for_each(threads.begin(), threads.end(), [](std::thread &thread) { thread.join(); });

    // check that every decode succeeded
    REQUIRE(successCount.load() == threadCount * roundCount);
}
