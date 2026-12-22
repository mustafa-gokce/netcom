#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include <msgpack.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/MessageInspector.h"
#include "../message/include/MessageReader.h"
#include "../message/include/MessageWriter.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestMessageWriter
{
public:
    /*
     * Message writer test fixture.
     */
    TestMessageWriter()
        : messageWriter()
        , generousLimits()
    {
        // initialize limits that allow every header format
        this->generousLimits.maximumMessageSize = 300000;
        this->generousLimits.maximumArraySize = 100000;
        this->generousLimits.maximumMapSize = 100000;
        this->generousLimits.maximumStringSize = 100000;
        this->generousLimits.maximumBinarySize = 100000;
        this->generousLimits.maximumExtensionSize = 1000;
    }
    ~TestMessageWriter() = default;

    /*
     * Get the written bytes of a writer as upper case hex text.
     */
    [[nodiscard]] static std::string getHexText(const MessageWriter::MessageWriter &writer)
    {
        // expose the bytes as text
        return Utils::getHexText(writer.getData(), writer.getSize());
    }

    /*
     * Get the first written bytes of a writer as upper case hex text.
     */
    [[nodiscard]] static std::string getHexPrefix(const MessageWriter::MessageWriter &writer,
                                                  const size_t size)
    {
        // expose the first bytes as text
        return Utils::getHexText(writer.getData(), size);
    }

    /*
     * Get the hex text of a timestamp that a writer with the limits of the build wrote.
     */
    [[nodiscard]] static std::string getTimestampHexText(const std::chrono::milliseconds wallTime)
    {
        // write the timestamp
        MessageWriter::MessageWriter writer;
        writer.writeTimestamp(wallTime);
        return getHexText(writer);
    }

    // delete copy and move operators
    TestMessageWriter(const TestMessageWriter &other) = delete;
    TestMessageWriter &operator=(const TestMessageWriter &other) = delete;
    TestMessageWriter(TestMessageWriter &&other) noexcept = delete;
    TestMessageWriter &operator=(TestMessageWriter &&other) noexcept = delete;

protected:
    MessageWriter::MessageWriter messageWriter;     // writer with the limits of the build
    MessageInspector::MessageLimits generousLimits; // limits that allow every header format
};

TEST_CASE_METHOD(TestMessageWriter,
                 "New writer is valid and empty",
                 "[MessageWriter][testNewWriter]")
{
    // check the state of a writer without fields
    REQUIRE(messageWriter.getValid());
    REQUIRE(messageWriter.getSize() == static_cast<size_t>(0));
    REQUIRE(messageWriter.getBytes().empty());
    REQUIRE_FALSE(messageWriter.getData() == nullptr);
}

TEST_CASE_METHOD(TestMessageWriter, "Nil and booleans take one byte", "[MessageWriter][writeNil]")
{
    // write nil and both booleans
    messageWriter.writeNil();
    messageWriter.writeBool(false);
    messageWriter.writeBool(true);

    // check the bytes
    REQUIRE(messageWriter.getValid());
    REQUIRE(getHexText(messageWriter) == "C0 C2 C3");
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Unsigned integer is written in its smallest format",
                 "[MessageWriter][writeUint]")
{
    // check every boundary of the formats
    const std::vector<std::pair<uint64_t, std::string>> cases = {
        {0, "00"},
        {1, "01"},
        {127, "7F"},
        {128, "CC 80"},
        {255, "CC FF"},
        {256, "CD 01 00"},
        {65535, "CD FF FF"},
        {65536, "CE 00 01 00 00"},
        {4294967295, "CE FF FF FF FF"},
        {4294967296, "CF 00 00 00 01 00 00 00 00"},
        {std::numeric_limits<uint64_t>::max(), "CF FF FF FF FF FF FF FF FF"},
    };
    std::for_each(cases.cbegin(),
                  cases.cend(),
                  [](const std::pair<uint64_t, std::string> &testCase) {
                      MessageWriter::MessageWriter writer;
                      writer.writeUint(testCase.first);
                      REQUIRE(writer.getValid());
                      REQUIRE(getHexText(writer) == testCase.second);
                  });
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Signed integer is written in its smallest format",
                 "[MessageWriter][writeInt]")
{
    // check every boundary of the formats
    const std::vector<std::pair<int64_t, std::string>> cases = {
        {0, "00"},
        {127, "7F"},
        {128, "CC 80"},
        {255, "CC FF"},
        {256, "CD 01 00"},
        {65536, "CE 00 01 00 00"},
        {4294967296, "CF 00 00 00 01 00 00 00 00"},
        {std::numeric_limits<int64_t>::max(), "CF 7F FF FF FF FF FF FF FF"},
        {-1, "FF"},
        {-32, "E0"},
        {-33, "D0 DF"},
        {-128, "D0 80"},
        {-129, "D1 FF 7F"},
        {-32768, "D1 80 00"},
        {-32769, "D2 FF FF 7F FF"},
        {-2147483648, "D2 80 00 00 00"},
        {-2147483649, "D3 FF FF FF FF 7F FF FF FF"},
        {std::numeric_limits<int64_t>::min(), "D3 80 00 00 00 00 00 00 00"},
    };
    std::for_each(cases.cbegin(), cases.cend(), [](const std::pair<int64_t, std::string> &testCase) {
        MessageWriter::MessageWriter writer;
        writer.writeInt(testCase.first);
        REQUIRE(writer.getValid());
        REQUIRE(getHexText(writer) == testCase.second);
    });
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Integers equal the smallest format of msgpack-c",
                 "[MessageWriter][writeInt]")
{
    // write the same values with the packer of msgpack-c
    const std::vector<int64_t> values = {0,
                                         1,
                                         31,
                                         32,
                                         126,
                                         127,
                                         128,
                                         254,
                                         255,
                                         256,
                                         32767,
                                         32768,
                                         65535,
                                         65536,
                                         2147483647,
                                         2147483648,
                                         4294967295,
                                         4294967296,
                                         -1,
                                         -31,
                                         -32,
                                         -33,
                                         -127,
                                         -128,
                                         -129,
                                         -32767,
                                         -32768,
                                         -32769,
                                         -2147483647,
                                         -2147483648,
                                         -2147483649,
                                         std::numeric_limits<int64_t>::max(),
                                         std::numeric_limits<int64_t>::min()};
    std::for_each(values.cbegin(), values.cend(), [](const int64_t value) {
        // compare the bytes of both writers
        msgpack::sbuffer buffer;
        msgpack::packer<msgpack::sbuffer> packer(buffer);
        packer.pack_int64(value);
        MessageWriter::MessageWriter writer;
        writer.writeInt(value);
        REQUIRE(writer.getSize() == buffer.size());
        REQUIRE(std::equal(writer.getData(),
                           writer.getData() + writer.getSize(),
                           reinterpret_cast<const uint8_t *>(buffer.data())));

        // a value that is not negative also reads as unsigned
        if (value >= 0) {
            MessageWriter::MessageWriter unsignedWriter;
            unsignedWriter.writeUint(static_cast<uint64_t>(value));
            REQUIRE(getHexText(unsignedWriter) == getHexText(writer));
        }
    });
}

TEST_CASE_METHOD(TestMessageWriter, "Double is written in 64 bits", "[MessageWriter][writeDouble]")
{
    // write four finite values
    messageWriter.writeDouble(1.5);
    messageWriter.writeDouble(-0.0);
    messageWriter.writeDouble(std::numeric_limits<double>::max());
    messageWriter.writeDouble(std::numeric_limits<double>::denorm_min());

    // check the bytes
    REQUIRE(messageWriter.getValid());
    REQUIRE(getHexText(messageWriter)
            == "CB 3F F8 00 00 00 00 00 00 "
               "CB 80 00 00 00 00 00 00 00 "
               "CB 7F EF FF FF FF FF FF FF "
               "CB 00 00 00 00 00 00 00 01");
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Double that is not finite makes the writer invalid",
                 "[MessageWriter][writeDouble][testInvalid]")
{
    // write each value that is not a finite number on its own writer
    const std::vector<double> values = {std::numeric_limits<double>::quiet_NaN(),
                                        std::numeric_limits<double>::signaling_NaN(),
                                        std::numeric_limits<double>::infinity(),
                                        -std::numeric_limits<double>::infinity()};
    std::for_each(values.cbegin(), values.cend(), [](const double value) {
        MessageWriter::MessageWriter writer;
        writer.writeDouble(value);
        REQUIRE_FALSE(writer.getValid());
        REQUIRE(writer.getBytes().empty());
    });
}

TEST_CASE_METHOD(TestMessageWriter,
                 "String is written with the smallest header",
                 "[MessageWriter][writeString]")
{
    // write the empty string and a short one
    messageWriter.writeString("");
    messageWriter.writeString("ab");
    REQUIRE(getHexText(messageWriter) == "A0 A2 61 62");

    // check the boundaries of the formats with limits that allow them
    MessageWriter::MessageWriter writer(generousLimits);
    writer.writeString(std::string(31, 'x'));
    REQUIRE(getHexPrefix(writer, 1) == "BF");
    REQUIRE(writer.getSize() == static_cast<size_t>(32));
    writer.clear();
    writer.writeString(std::string(32, 'x'));
    REQUIRE(getHexPrefix(writer, 2) == "D9 20");
    REQUIRE(writer.getSize() == static_cast<size_t>(34));
    writer.clear();
    writer.writeString(std::string(255, 'x'));
    REQUIRE(getHexPrefix(writer, 2) == "D9 FF");
    writer.clear();
    writer.writeString(std::string(256, 'x'));
    REQUIRE(getHexPrefix(writer, 3) == "DA 01 00");
    REQUIRE(writer.getSize() == static_cast<size_t>(259));
    writer.clear();
    writer.writeString(std::string(65535, 'x'));
    REQUIRE(getHexPrefix(writer, 3) == "DA FF FF");
    writer.clear();
    writer.writeString(std::string(65536, 'x'));
    REQUIRE(getHexPrefix(writer, 5) == "DB 00 01 00 00");
    REQUIRE(writer.getSize() == static_cast<size_t>(65541));
    REQUIRE(writer.getValid());
}

TEST_CASE_METHOD(TestMessageWriter,
                 "String keeps its bytes as they are",
                 "[MessageWriter][writeString]")
{
    // write a string with a zero byte and a string that is not UTF-8
    const std::string withZero("a\0b", 3);
    messageWriter.writeString(withZero);
    messageWriter.writeString("\xC3\xA9");
    messageWriter.writeString("\xFF");

    // check that the writer neither stops at the zero nor checks the text
    REQUIRE(messageWriter.getValid());
    REQUIRE(getHexText(messageWriter) == "A3 61 00 62 A2 C3 A9 A1 FF");
}

TEST_CASE_METHOD(TestMessageWriter,
                 "String above the maximum size makes the writer invalid",
                 "[MessageWriter][writeString][testStringLimit]")
{
    // write the longest string
    messageWriter.writeString(std::string(Settings::MaximumStringSize, 'a'));
    REQUIRE(messageWriter.getValid());

    // write one byte more on another writer
    MessageWriter::MessageWriter writer;
    writer.writeString(std::string(Settings::MaximumStringSize + 1, 'a'));
    REQUIRE_FALSE(writer.getValid());
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Binary is written with the smallest header",
                 "[MessageWriter][writeBinary]")
{
    // write the empty binary and a short one
    const std::vector<uint8_t> bytes = {0x01, 0x02};
    messageWriter.writeBinary(bytes.data(), 0);
    messageWriter.writeBinary(bytes.data(), bytes.size());
    messageWriter.writeBinary(nullptr, 0);
    REQUIRE(getHexText(messageWriter) == "C4 00 C4 02 01 02 C4 00");

    // check the boundaries of the formats with limits that allow them
    MessageWriter::MessageWriter writer(generousLimits);
    const std::vector<uint8_t> large(65536, 0x07);
    writer.writeBinary(large.data(), 255);
    REQUIRE(getHexPrefix(writer, 2) == "C4 FF");
    writer.clear();
    writer.writeBinary(large.data(), 256);
    REQUIRE(getHexPrefix(writer, 3) == "C5 01 00");
    REQUIRE(writer.getSize() == static_cast<size_t>(259));
    writer.clear();
    writer.writeBinary(large.data(), 65535);
    REQUIRE(getHexPrefix(writer, 3) == "C5 FF FF");
    writer.clear();
    writer.writeBinary(large.data(), 65536);
    REQUIRE(getHexPrefix(writer, 5) == "C6 00 01 00 00");
    REQUIRE(writer.getSize() == static_cast<size_t>(65541));
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Binary above the maximum size or without bytes makes the writer invalid",
                 "[MessageWriter][writeBinary][testBinaryLimit]")
{
    // write the longest binary
    const std::vector<uint8_t> bytes(Settings::MaximumBinarySize + 1, 0x01);
    messageWriter.writeBinary(bytes.data(), Settings::MaximumBinarySize);
    REQUIRE(messageWriter.getValid());

    // write one byte more
    MessageWriter::MessageWriter aboveLimit;
    aboveLimit.writeBinary(bytes.data(), bytes.size());
    REQUIRE_FALSE(aboveLimit.getValid());

    // write bytes that do not exist
    MessageWriter::MessageWriter missing;
    missing.writeBinary(nullptr, 1);
    REQUIRE_FALSE(missing.getValid());
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Array header is written with the smallest format",
                 "[MessageWriter][writeArray]")
{
    // write the headers of small arrays
    messageWriter.writeArray(0);
    messageWriter.writeArray(1);
    messageWriter.writeArray(15);
    REQUIRE(getHexText(messageWriter) == "90 91 9F");

    // check the boundaries of the formats with limits that allow them
    MessageWriter::MessageWriter writer(generousLimits);
    writer.writeArray(16);
    REQUIRE(getHexText(writer) == "DC 00 10");
    writer.clear();
    writer.writeArray(65535);
    REQUIRE(getHexText(writer) == "DC FF FF");
    writer.clear();
    writer.writeArray(65536);
    REQUIRE(getHexText(writer) == "DD 00 01 00 00");
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Map header is written with the smallest format",
                 "[MessageWriter][writeMap]")
{
    // write the headers of small maps with limits that allow them
    MessageWriter::MessageWriter writer(generousLimits);
    writer.writeMap(0);
    writer.writeMap(1);
    writer.writeMap(15);
    REQUIRE(getHexText(writer) == "80 81 8F");

    // check the boundaries of the formats
    writer.clear();
    writer.writeMap(16);
    REQUIRE(getHexText(writer) == "DE 00 10");
    writer.clear();
    writer.writeMap(65535);
    REQUIRE(getHexText(writer) == "DE FF FF");
    writer.clear();
    writer.writeMap(65536);
    REQUIRE(getHexText(writer) == "DF 00 01 00 00");
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Array and map above their maximum count make the writer invalid",
                 "[MessageWriter][writeArray][writeMap][testCountLimit]")
{
    // write the largest array and map headers
    messageWriter.writeArray(static_cast<uint32_t>(Settings::MaximumArraySize));
    messageWriter.writeMap(static_cast<uint32_t>(Settings::MaximumMapSize));
    REQUIRE(messageWriter.getValid());

    // write one element more of each
    MessageWriter::MessageWriter arrayWriter;
    arrayWriter.writeArray(static_cast<uint32_t>(Settings::MaximumArraySize + 1));
    REQUIRE_FALSE(arrayWriter.getValid());
    MessageWriter::MessageWriter mapWriter;
    mapWriter.writeMap(static_cast<uint32_t>(Settings::MaximumMapSize + 1));
    REQUIRE_FALSE(mapWriter.getValid());

    // write the largest count that the format holds
    MessageWriter::MessageWriter hugeWriter;
    hugeWriter.writeArray(std::numeric_limits<uint32_t>::max());
    REQUIRE_FALSE(hugeWriter.getValid());
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Extension is written with the smallest header",
                 "[MessageWriter][writeExtension]")
{
    // write the fixed sizes of the fixext formats
    const std::vector<uint8_t> bytes(300, 0x11);
    const std::vector<std::pair<size_t, std::string>> cases = {
        {1, "D4 05 11"},
        {2, "D5 05 11 11"},
        {4, "D6 05 11 11 11 11"},
        {8, "D7 05 11 11 11 11 11 11 11 11"},
        {16, "D8 05 11 11 11 11 11 11 11 11 11 11 11 11 11 11 11 11"},
        {0, "C7 00 05"},
        {3, "C7 03 05 11 11 11"},
        {5, "C7 05 05 11 11 11 11 11"},
        {17, "C7 11 05 11 11 11 11 11 11 11 11 11 11 11 11 11 11 11 11 11"},
    };
    std::for_each(cases.cbegin(),
                  cases.cend(),
                  [&bytes, this](const std::pair<size_t, std::string> &testCase) {
                      MessageWriter::MessageWriter writer(generousLimits);
                      writer.writeExtension(5, bytes.data(), testCase.first);
                      REQUIRE(writer.getValid());
                      REQUIRE(getHexText(writer) == testCase.second);
                  });

    // check the formats with a longer size
    MessageWriter::MessageWriter writer(generousLimits);
    writer.writeExtension(5, bytes.data(), 255);
    REQUIRE(getHexPrefix(writer, 3) == "C7 FF 05");
    writer.clear();
    writer.writeExtension(5, bytes.data(), 256);
    REQUIRE(getHexPrefix(writer, 4) == "C8 01 00 05");
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Extension takes the application types from 0 to 127",
                 "[MessageWriter][writeExtension][testExtensionType]")
{
    // write the lowest and the highest application type
    const std::vector<uint8_t> bytes = {0xAA};
    messageWriter.writeExtension(0, bytes.data(), bytes.size());
    messageWriter.writeExtension(127, bytes.data(), bytes.size());
    REQUIRE(messageWriter.getValid());
    REQUIRE(getHexText(messageWriter) == "D4 00 AA D4 7F AA");

    // write the types that MessagePack keeps for itself
    const std::vector<int8_t> reservedTypes = {-1, -2, -127, -128};
    std::for_each(reservedTypes.cbegin(), reservedTypes.cend(), [&bytes](const int8_t type) {
        MessageWriter::MessageWriter writer;
        writer.writeExtension(type, bytes.data(), bytes.size());
        REQUIRE_FALSE(writer.getValid());
        REQUIRE(writer.getBytes().empty());
    });
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Extension above the maximum size or without bytes makes the writer invalid",
                 "[MessageWriter][writeExtension][testExtensionLimit]")
{
    // write the longest extension
    const std::vector<uint8_t> bytes(Settings::MaximumExtensionSize + 1, 0x22);
    messageWriter.writeExtension(1, bytes.data(), Settings::MaximumExtensionSize);
    REQUIRE(messageWriter.getValid());

    // write one byte more
    MessageWriter::MessageWriter aboveLimit;
    aboveLimit.writeExtension(1, bytes.data(), bytes.size());
    REQUIRE_FALSE(aboveLimit.getValid());

    // write bytes that do not exist
    MessageWriter::MessageWriter missing;
    missing.writeExtension(1, nullptr, 1);
    REQUIRE_FALSE(missing.getValid());

    // write an empty extension without bytes
    MessageWriter::MessageWriter empty;
    empty.writeExtension(1, nullptr, 0);
    REQUIRE(empty.getValid());
    REQUIRE(getHexText(empty) == "C7 00 01");
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Decoded object is written whole in its smallest formats within the limits",
                 "[MessageWriter][writeObject]")
{
    // an array 16 header and a uint 8 come back as a fixarray and a positive fixint
    MessageReader::MessageReader messageReader;
    const std::vector<uint8_t> wideBytes = {0xDC, 0x00, 0x02, 0xCC, 0x01, 0xA1, 0x61};
    REQUIRE(messageReader.open(wideBytes.data(), wideBytes.size())
            == Definitions::MessageStatusType::DECODED);
    messageWriter.writeArray(2);
    messageWriter.writeUint(7);
    messageWriter.writeObject(messageReader.getObject());
    REQUIRE(messageWriter.getValid());
    REQUIRE(getHexText(messageWriter) == "92 07 92 01 A1 61");

    // an array that a reader of larger limits took is above the array limit of the writer
    MessageWriter::MessageWriter generousWriter(generousLimits);
    generousWriter.writeArray(static_cast<uint32_t>(Settings::MaximumArraySize + 1));
    for (size_t index = 0; index <= Settings::MaximumArraySize; ++index) {
        generousWriter.writeNil();
    }
    MessageReader::MessageReader generousReader(generousLimits);
    REQUIRE(generousReader.open(generousWriter.getData(), generousWriter.getSize())
            == Definitions::MessageStatusType::DECODED);
    MessageWriter::MessageWriter aboveLimit;
    aboveLimit.writeObject(generousReader.getObject());
    REQUIRE_FALSE(aboveLimit.getValid());
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Timestamp is written in its smallest layout",
                 "[MessageWriter][writeTimestamp]")
{
    // timestamp 32 holds whole seconds up to 2106
    REQUIRE(getTimestampHexText(0ms) == "D6 FF 00 00 00 00");
    REQUIRE(getTimestampHexText(1000ms) == "D6 FF 00 00 00 01");
    REQUIRE(getTimestampHexText(1700000000000ms) == "D6 FF 65 53 F1 00");
    REQUIRE(getTimestampHexText(4294967295000ms) == "D6 FF FF FF FF FF");

    // timestamp 64 holds milliseconds and seconds up to 2514
    REQUIRE(getTimestampHexText(1ms) == "D7 FF 00 3D 09 00 00 00 00 00");
    REQUIRE(getTimestampHexText(1700000000123ms) == "D7 FF 1D 53 53 00 65 53 F1 00");
    REQUIRE(getTimestampHexText(4294967296000ms) == "D7 FF 00 00 00 01 00 00 00 00");
    REQUIRE(getTimestampHexText(17179869183999ms) == "D7 FF EE 2E 1F 03 FF FF FF FF");

    // timestamp 96 holds the times before 1970 and after 2514
    REQUIRE(getTimestampHexText(17179869184000ms) == "C7 0C FF 00 00 00 00 00 00 00 04 00 00 00 00");
    REQUIRE(getTimestampHexText(-1ms) == "C7 0C FF 3B 8B 87 C0 FF FF FF FF FF FF FF FF");
    REQUIRE(getTimestampHexText(-1000ms) == "C7 0C FF 00 00 00 00 FF FF FF FF FF FF FF FF");
    REQUIRE(getTimestampHexText(-1001ms) == "C7 0C FF 3B 8B 87 C0 FF FF FF FF FF FF FF FE");
    REQUIRE(getTimestampHexText(std::chrono::milliseconds::max())
            == "C7 0C FF 30 19 D7 C0 00 20 C4 9B A5 E3 53 F7");
    REQUIRE(getTimestampHexText(std::chrono::milliseconds::min())
            == "C7 0C FF 0B 71 B0 00 FF DF 3B 64 5A 1C AC 08");
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Timestamp reads back as the time that was written",
                 "[MessageWriter][writeTimestamp][testTimestampRoundTrip]")
{
    // write times around every change of layout
    const std::vector<int64_t> times = {0,
                                        1,
                                        999,
                                        1000,
                                        1001,
                                        1700000000123,
                                        4294967295000,
                                        4294967295999,
                                        4294967296000,
                                        17179869183999,
                                        17179869184000,
                                        -1,
                                        -999,
                                        -1000,
                                        -1001,
                                        -4294967296000,
                                        std::numeric_limits<int64_t>::max(),
                                        std::numeric_limits<int64_t>::min()};
    std::for_each(times.cbegin(), times.cend(), [](const int64_t time) {
        MessageWriter::MessageWriter writer;
        writer.writeTimestamp(std::chrono::milliseconds(time));
        REQUIRE(writer.getValid());

        // read the time back
        MessageReader::MessageReader reader;
        REQUIRE(reader.open(writer.getData(), writer.getSize())
                == Definitions::MessageStatusType::DECODED);
        std::chrono::milliseconds wallTime = std::chrono::milliseconds::zero();
        REQUIRE(MessageReader::readTimestamp(reader.getObject(), wallTime));
        REQUIRE(wallTime.count() == time);
    });
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Timestamp equals the layout that msgpack-c writes",
                 "[MessageWriter][writeTimestamp]")
{
    // write a time with a whole second and a time with milliseconds
    const std::vector<std::chrono::system_clock::time_point> timePoints = {
        std::chrono::system_clock::time_point(std::chrono::seconds(1700000000)),
        std::chrono::system_clock::time_point(std::chrono::milliseconds(1700000000123)),
    };
    std::for_each(timePoints.cbegin(),
                  timePoints.cend(),
                  [](const std::chrono::system_clock::time_point &timePoint) {
                      msgpack::sbuffer buffer;
                      msgpack::packer<msgpack::sbuffer> packer(buffer);
                      packer.pack(timePoint);
                      MessageWriter::MessageWriter writer;
                      writer.writeTimestamp(std::chrono::duration_cast<std::chrono::milliseconds>(
                          timePoint.time_since_epoch()));
                      REQUIRE(writer.getSize() == buffer.size());
                      REQUIRE(std::equal(writer.getData(),
                                         writer.getData() + writer.getSize(),
                                         reinterpret_cast<const uint8_t *>(buffer.data())));
                  });
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Fields are written in wire order",
                 "[MessageWriter][testWireOrder]")
{
    // write an array of a counter, a name and a pair map
    messageWriter.writeArray(3);
    messageWriter.writeUint(300);
    messageWriter.writeString("ab");
    messageWriter.writeMap(1);
    messageWriter.writeString("k");
    messageWriter.writeNil();
    REQUIRE(messageWriter.getValid());
    REQUIRE(getHexText(messageWriter) == "93 CD 01 2C A2 61 62 81 A1 6B C0");
    REQUIRE(messageWriter.getSize() == static_cast<size_t>(11));

    // check that the inspector reads the bytes as one message
    MessageInspector::MessageInspector inspector;
    REQUIRE(inspector.inspect(messageWriter.getData(), messageWriter.getSize())
            == Definitions::MessageStatusType::DECODED);
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Message that fills the maximum size is valid and one byte more is not",
                 "[MessageWriter][testMessageSizeLimit]")
{
    // fill the message to the last byte
    for (size_t index = 0; index < Settings::MaximumMessageSize; ++index) {
        messageWriter.writeNil();
    }
    REQUIRE(messageWriter.getValid());
    REQUIRE(messageWriter.getSize() == Settings::MaximumMessageSize);

    // write one byte more
    messageWriter.writeNil();
    REQUIRE_FALSE(messageWriter.getValid());
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Field that crosses the maximum message size makes the writer invalid",
                 "[MessageWriter][testMessageSizeLimit]")
{
    // leave room for three bytes and write an integer of three bytes
    MessageWriter::MessageWriter fitting;
    for (size_t index = 0; index < Settings::MaximumMessageSize - 3; ++index) {
        fitting.writeNil();
    }
    fitting.writeUint(0xFFFF);
    REQUIRE(fitting.getValid());
    REQUIRE(fitting.getSize() == Settings::MaximumMessageSize);

    // write an integer of five bytes into the same room
    MessageWriter::MessageWriter crossing;
    for (size_t index = 0; index < Settings::MaximumMessageSize - 3; ++index) {
        crossing.writeNil();
    }
    crossing.writeUint(0x10000);
    REQUIRE_FALSE(crossing.getValid());

    // write a string of four bytes into room for three and one of two bytes into room for two
    MessageWriter::MessageWriter stringCrossing;
    for (size_t index = 0; index < Settings::MaximumMessageSize - 3; ++index) {
        stringCrossing.writeNil();
    }
    stringCrossing.writeString("abc");
    REQUIRE_FALSE(stringCrossing.getValid());
    MessageWriter::MessageWriter stringFitting;
    for (size_t index = 0; index < Settings::MaximumMessageSize - 2; ++index) {
        stringFitting.writeNil();
    }
    stringFitting.writeString("a");
    REQUIRE(stringFitting.getValid());
    REQUIRE(stringFitting.getSize() == Settings::MaximumMessageSize);

    // write a header of three bytes into room for one byte
    static constexpr uint32_t headerElementCount = 16;
    MessageInspector::MessageLimits headerLimits;
    headerLimits.maximumMessageSize = 2;
    headerLimits.maximumArraySize = headerElementCount;
    MessageWriter::MessageWriter headerCrossing(headerLimits);
    headerCrossing.writeNil();
    headerCrossing.writeArray(headerElementCount);
    REQUIRE_FALSE(headerCrossing.getValid());
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Writer of own limits refuses what the limits refuse",
                 "[MessageWriter][testMessageLimits]")
{
    // write with small limits
    MessageInspector::MessageLimits smallLimits;
    smallLimits.maximumMessageSize = 10;
    smallLimits.maximumArraySize = 2;
    smallLimits.maximumMapSize = 1;
    smallLimits.maximumStringSize = 3;
    smallLimits.maximumBinarySize = 3;
    smallLimits.maximumExtensionSize = 3;
    const std::vector<uint8_t> bytes = {1, 2, 3, 4};
    MessageWriter::MessageWriter arrayWriter(smallLimits);
    arrayWriter.writeArray(3);
    REQUIRE_FALSE(arrayWriter.getValid());
    MessageWriter::MessageWriter mapWriter(smallLimits);
    mapWriter.writeMap(2);
    REQUIRE_FALSE(mapWriter.getValid());
    MessageWriter::MessageWriter stringWriter(smallLimits);
    stringWriter.writeString("abcd");
    REQUIRE_FALSE(stringWriter.getValid());
    MessageWriter::MessageWriter binaryWriter(smallLimits);
    binaryWriter.writeBinary(bytes.data(), bytes.size());
    REQUIRE_FALSE(binaryWriter.getValid());
    MessageWriter::MessageWriter extensionWriter(smallLimits);
    extensionWriter.writeExtension(1, bytes.data(), bytes.size());
    REQUIRE_FALSE(extensionWriter.getValid());
    MessageWriter::MessageWriter sizeWriter(smallLimits);
    sizeWriter.writeBinary(bytes.data(), 3);
    sizeWriter.writeBinary(bytes.data(), 3);
    REQUIRE(sizeWriter.getValid());
    sizeWriter.writeNil();
    REQUIRE_FALSE(sizeWriter.getValid());

    // write what the limits allow
    MessageWriter::MessageWriter allowedWriter(smallLimits);
    allowedWriter.writeArray(2);
    allowedWriter.writeString("abc");
    allowedWriter.writeBinary(bytes.data(), 3);
    REQUIRE(allowedWriter.getValid());
    REQUIRE(allowedWriter.getSize() == static_cast<size_t>(10));
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Invalid writer stays invalid until it is cleared",
                 "[MessageWriter][clear][testSticky]")
{
    // write a good field, a bad field and a good field
    messageWriter.writeUint(1);
    messageWriter.writeDouble(std::numeric_limits<double>::quiet_NaN());
    messageWriter.writeUint(2);

    // check that the writer holds nothing that can be sent
    REQUIRE_FALSE(messageWriter.getValid());
    REQUIRE(messageWriter.getBytes().empty());
    REQUIRE(messageWriter.getSize() == static_cast<size_t>(0));
    REQUIRE(messageWriter.getData() == nullptr);

    // check that every write is ignored
    messageWriter.writeNil();
    messageWriter.writeBool(true);
    messageWriter.writeInt(-1);
    messageWriter.writeString("a");
    messageWriter.writeArray(1);
    messageWriter.writeMap(1);
    messageWriter.writeTimestamp(1ms);
    REQUIRE_FALSE(messageWriter.getValid());
    REQUIRE(messageWriter.getBytes().empty());

    // clear the writer and write again
    messageWriter.clear();
    REQUIRE(messageWriter.getValid());
    REQUIRE(messageWriter.getSize() == static_cast<size_t>(0));
    messageWriter.writeUint(7);
    REQUIRE(getHexText(messageWriter) == "07");
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Cleared writer forgets its bytes and writes again from the start",
                 "[MessageWriter][clear]")
{
    // write, clear and write something else
    messageWriter.writeString("first message");
    messageWriter.clear();
    REQUIRE(messageWriter.getValid());
    REQUIRE(messageWriter.getBytes().empty());
    messageWriter.writeBool(true);
    REQUIRE(getHexText(messageWriter) == "C3");

    // clear a writer that is empty
    MessageWriter::MessageWriter emptyWriter;
    emptyWriter.clear();
    REQUIRE(emptyWriter.getValid());
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Written bytes are a copy and a view of the same bytes",
                 "[MessageWriter][getBytes][getData][getSize]")
{
    // write two fields
    messageWriter.writeUint(1);
    messageWriter.writeUint(2);

    // compare the copy with the view
    std::vector<uint8_t> bytes = messageWriter.getBytes();
    REQUIRE(bytes.size() == messageWriter.getSize());
    REQUIRE(std::equal(bytes.cbegin(), bytes.cend(), messageWriter.getData()));

    // change the copy and check that the writer is unchanged
    bytes.at(0) = 0x55;
    REQUIRE(getHexText(messageWriter) == "01 02");
}

TEST_CASE_METHOD(TestMessageWriter,
                 "Every written message is accepted by the inspector",
                 "[MessageWriter][testInspectorAccepts]")
{
    // write messages of growing size
    static constexpr size_t largestStringSize = 40;
    static constexpr size_t binaryGrowth = 7;
    static constexpr int64_t integerGrowth = -1000;
    MessageInspector::MessageInspector inspector;
    const std::vector<uint8_t> bytes(Settings::MaximumBinarySize, 0x09);
    for (size_t size = 0; size <= largestStringSize; ++size) {
        CAPTURE(size);
        MessageWriter::MessageWriter writer;
        writer.writeArray(3);
        writer.writeString(std::string(size, 'a'));
        writer.writeBinary(bytes.data(), size * binaryGrowth);
        writer.writeInt(static_cast<int64_t>(size) * integerGrowth);
        REQUIRE(writer.getValid());
        REQUIRE(inspector.inspect(writer.getData(), writer.getSize())
                == Definitions::MessageStatusType::DECODED);
    }
}
