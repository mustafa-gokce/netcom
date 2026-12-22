#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>

#include <catch2/catch_all.hpp>
#include <msgpack.hpp>

#include "../core/include/Utils.h"
#include "../message/include/MessageReader.h"

using namespace netcom;

class TestApiMessagePackVersions
{
public:
    /*
     * MessagePack API versions test fixture.
     */
    TestApiMessagePackVersions() = default;
    ~TestApiMessagePackVersions() = default;

    /*
     * Get the bytes as upper case hex text.
     */
    [[nodiscard]] static std::string getHex(const std::string &bytes)
    {
        // expose the bytes as hex text
        return Utils::getHexText(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size());
    }

    /*
     * Get the bytes of hex text such as "92 01 C0".
     */
    [[nodiscard]] static std::string getBytes(const std::string &hexText)
    {
        // convert every hex pair to a byte
        std::string bytes;
        size_t position = 0;
        while (position + 1 < hexText.size()) {
            // every pair must be two hex digits
            uint32_t value = 0;
            if (!Utils::parseUint32("0x" + hexText.substr(position, 2), value)) {
                return std::string();
            }
            bytes.push_back(static_cast<char>(value));
            position += 3;
        }

        // expose the bytes
        return bytes;
    }

    /*
     * Get the result of the internal parse step of API version 2 for the bytes and the offset it leaves.
     */
    [[nodiscard]] static msgpack::v2::parse_return getVersion2Parse(const std::string &bytes,
                                                                    size_t &offset)
    {
        // run the step with a visitor that accepts everything
        msgpack::v2::null_visitor visitor;
        return msgpack::v2::detail::parse_imp(bytes.data(), bytes.size(), offset, visitor);
    }

    /*
     * Get the result of the internal parse step of API version 3 for the bytes and the offset it leaves.
     */
    [[nodiscard]] static msgpack::v3::parse_return getVersion3Parse(const std::string &bytes,
                                                                    size_t &offset)
    {
        // run the step with a visitor that accepts everything
        msgpack::v3::null_visitor visitor;
        return msgpack::v3::detail::parse_imp(bytes.data(), bytes.size(), offset, visitor);
    }

    // delete copy and move operators
    TestApiMessagePackVersions(const TestApiMessagePackVersions &other) = delete;
    TestApiMessagePackVersions &operator=(const TestApiMessagePackVersions &other) = delete;
    TestApiMessagePackVersions(TestApiMessagePackVersions &&other) noexcept = delete;
    TestApiMessagePackVersions &operator=(TestApiMessagePackVersions &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestApiMessagePackVersions,
                 "Version 1 holds the zone, buffers, packer and handle that versions 2 and 3 reuse",
                 "[ApiMessagePackVersions][testNamespaces]")
{
    // the build selects version 3 as the inline namespace
    REQUIRE(MSGPACK_DEFAULT_API_VERSION == 3);
    REQUIRE(std::is_same<msgpack::object, msgpack::v3::object>::value);

    // the zone, the buffers, the packer and the handle are the classes of version 1
    REQUIRE(std::is_same<msgpack::v3::zone, msgpack::v1::zone>::value);
    REQUIRE(std::is_same<msgpack::v3::sbuffer, msgpack::v1::sbuffer>::value);
    REQUIRE(std::is_same<msgpack::v3::packer<msgpack::sbuffer>,
                         msgpack::v1::packer<msgpack::sbuffer>>::value);
    REQUIRE(std::is_same<msgpack::v3::object_handle, msgpack::v1::object_handle>::value);

    // version 2 derives its object from the object of version 1 for its own adaptors, version 3 takes it over
    REQUIRE(std::is_base_of<msgpack::v1::object, msgpack::v2::object>::value);
    REQUIRE(std::is_same<msgpack::v3::object, msgpack::v2::object>::value);

    // version 2 adds the visitors, version 3 takes them over
    REQUIRE(std::is_same<msgpack::v3::null_visitor, msgpack::v2::null_visitor>::value);
    REQUIRE(std::is_same<msgpack::v3::detail::create_object_visitor,
                         msgpack::v2::detail::create_object_visitor>::value);

    // the result of the internal parse step grows by one value from version 1 to version 2
    REQUIRE(msgpack::v1::PARSE_SUCCESS == 2);
    REQUIRE(msgpack::v1::PARSE_EXTRA_BYTES == 1);
    REQUIRE(msgpack::v1::PARSE_CONTINUE == 0);
    REQUIRE(msgpack::v1::PARSE_PARSE_ERROR == -1);
    REQUIRE(msgpack::v2::PARSE_STOP_VISITOR == -2);
    REQUIRE(std::is_same<msgpack::v3::parse_return, msgpack::v2::parse_return>::value);
}

TEST_CASE_METHOD(TestApiMessagePackVersions,
                 "Version 3 moves the offset to where the parser stopped, versions 1 and 2 keep it",
                 "[ApiMessagePackVersions][testOffsetRule]")
{
    // an array of two elements that holds only its first one
    const std::string bytes = getBytes("92 01");

    // version 1 unpacks with its own state machine and leaves the offset at the start
    size_t version1Offset = 0;
    REQUIRE_THROWS_AS(msgpack::v1::unpack(bytes.data(), bytes.size(), version1Offset),
                      msgpack::insufficient_bytes);
    REQUIRE(version1Offset == static_cast<size_t>(0));

    // version 2 unpacks through a visitor and leaves the offset at the start too
    size_t version2Offset = 0;
    REQUIRE_THROWS_AS(msgpack::v2::unpack(bytes.data(), bytes.size(), version2Offset),
                      msgpack::insufficient_bytes);
    REQUIRE(version2Offset == static_cast<size_t>(0));

    // version 3 sets the offset to the end of what it read
    size_t version3Offset = 0;
    REQUIRE_THROWS_AS(msgpack::v3::unpack(bytes.data(), bytes.size(), version3Offset),
                      msgpack::insufficient_bytes);
    REQUIRE(version3Offset == static_cast<size_t>(2));

    // a parse error moves the offset of version 3 to the bad byte, version 2 keeps the start
    const std::string badBytes = getBytes("92 01 C1");
    size_t version2ErrorOffset = 0;
    REQUIRE(getVersion2Parse(badBytes, version2ErrorOffset) == msgpack::v2::PARSE_PARSE_ERROR);
    REQUIRE(version2ErrorOffset == static_cast<size_t>(0));
    size_t version3ErrorOffset = 0;
    REQUIRE(getVersion3Parse(badBytes, version3ErrorOffset) == msgpack::v3::PARSE_PARSE_ERROR);
    REQUIRE(version3ErrorOffset == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestApiMessagePackVersions,
                 "Parse answers a bool, the internal step behind it answers the parse results",
                 "[ApiMessagePackVersions][testParseResult]")
{
    // the public parse of both versions only says whether one whole object was read
    const std::string shortBytes = getBytes("92 01");
    msgpack::null_visitor visitor;
    size_t version2Offset = 0;
    REQUIRE_FALSE(msgpack::v2::parse(shortBytes.data(), shortBytes.size(), version2Offset, visitor));
    REQUIRE(version2Offset == static_cast<size_t>(2));
    size_t version3Offset = 0;
    REQUIRE_FALSE(msgpack::v3::parse(shortBytes.data(), shortBytes.size(), version3Offset, visitor));
    REQUIRE(version3Offset == static_cast<size_t>(2));

    // the internal step tells the four outcomes of the input apart
    size_t continueOffset = 0;
    REQUIRE(getVersion3Parse(shortBytes, continueOffset) == msgpack::PARSE_CONTINUE);
    size_t successOffset = 0;
    REQUIRE(getVersion3Parse(getBytes("92 01 02"), successOffset) == msgpack::PARSE_SUCCESS);
    REQUIRE(successOffset == static_cast<size_t>(3));
    size_t extraOffset = 0;
    REQUIRE(getVersion3Parse(getBytes("01 02"), extraOffset) == msgpack::PARSE_EXTRA_BYTES);
    REQUIRE(extraOffset == static_cast<size_t>(1));
    size_t errorOffset = 0;
    REQUIRE(getVersion3Parse(getBytes("C1"), errorOffset) == msgpack::PARSE_PARSE_ERROR);

    // a whole object with bytes after it is still a success for the public parse
    size_t publicOffset = 0;
    const std::string extraBytes = getBytes("01 02");
    REQUIRE(msgpack::parse(extraBytes.data(), extraBytes.size(), publicOffset, visitor));
    REQUIRE(publicOffset == static_cast<size_t>(1));
}

TEST_CASE_METHOD(
    TestApiMessagePackVersions,
    "The calls of old tutorials still compile and give the same values as their replacements",
    "[ApiMessagePackVersions][testLegacyCalls]")
{
    // the pointer form of pack and of the packer write the same bytes as the reference form
    msgpack::sbuffer pointerBuffer;
    msgpack::pack(&pointerBuffer, 1);
    msgpack::packer<msgpack::sbuffer> pointerPacker(&pointerBuffer);
    pointerPacker.pack(std::string("a"));
    msgpack::sbuffer referenceBuffer;
    msgpack::pack(referenceBuffer, 1);
    msgpack::pack(referenceBuffer, std::string("a"));
    REQUIRE(std::string(pointerBuffer.data(), pointerBuffer.size())
            == std::string(referenceBuffer.data(), referenceBuffer.size()));

    // the old name of the handle reads an object like the new one
    const std::string bytes = getBytes("93 01 A1 61 80");
    const msgpack::unpacked unpacked = msgpack::unpack(bytes.data(), bytes.size());
    const msgpack::object &first = unpacked.get().via.array.ptr[0];

    // operator>> and the implicit convert give the first element like as<T>
    int32_t shiftedValue = 0;
    first >> shiftedValue;
    const int32_t implicitValue = first.convert();
    REQUIRE(shiftedValue == 1);
    REQUIRE(implicitValue == 1);
    REQUIRE(first.as<int32_t>() == 1);

    // operator<< of the packer writes an object tree back as it came
    msgpack::sbuffer objectBuffer;
    msgpack::packer<msgpack::sbuffer> objectPacker(objectBuffer);
    objectPacker << unpacked.get();
    REQUIRE(getHex(std::string(objectBuffer.data(), objectBuffer.size())) == "93 01 A1 61 80");

    // the old FLOAT name is the 64-bit float, the old nil name is nil_t in version 1
    REQUIRE(msgpack::type::FLOAT == msgpack::type::FLOAT64);
    REQUIRE(std::is_same<msgpack::v1::type::nil, msgpack::type::nil_t>::value);
}

TEST_CASE_METHOD(
    TestApiMessagePackVersions,
    "A whole double is a float 64 again since 7.0.0, an older peer may send it as an integer",
    "[ApiMessagePackVersions][testWholeDoubles]")
{
    // a double with a zero fraction and a float with one pack as floats
    msgpack::sbuffer doubleBuffer;
    msgpack::pack(doubleBuffer, 2.0);
    REQUIRE(getHex(std::string(doubleBuffer.data(), doubleBuffer.size()))
            == "CB 40 00 00 00 00 00 00 00");
    msgpack::sbuffer floatBuffer;
    msgpack::pack(floatBuffer, 2.0F);
    REQUIRE(getHex(std::string(floatBuffer.data(), floatBuffer.size())) == "CA 40 00 00 00");

    // a peer on 4.1.2 up to 6.1.1 sends the same 2.0 as the integer 2
    const std::string olderBytes = getBytes("02");
    const msgpack::object_handle handle = msgpack::unpack(olderBytes.data(), olderBytes.size());
    REQUIRE(handle.get().type == msgpack::type::POSITIVE_INTEGER);

    // as<double> converts the integer, the netcom reader wants the float family and refuses it
    REQUIRE(handle.get().as<double>() == Catch::Approx(2.0));
    double readValue = 0.0;
    REQUIRE_FALSE(MessageReader::readDouble(handle.get(), readValue));
}
