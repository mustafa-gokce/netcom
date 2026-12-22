#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <tuple>
#include <vector>

#include <catch2/catch_all.hpp>
#include <msgpack.hpp>

#include "../core/include/Utils.h"
#include "../message/include/MessageReader.h"

using namespace netcom;

class TestApiMessagePackStrict
{
public:
    /*
     * MessagePack strict decoding test fixture.
     */
    TestApiMessagePackStrict() = default;
    ~TestApiMessagePackStrict() = default;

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
     * Get the handle of the object that hex text holds.
     */
    [[nodiscard]] static msgpack::object_handle getHandle(const std::string &hexText)
    {
        // unpack the bytes of the text
        const std::string bytes = getBytes(hexText);
        return msgpack::unpack(bytes.data(), bytes.size());
    }

    // delete copy and move operators
    TestApiMessagePackStrict(const TestApiMessagePackStrict &other) = delete;
    TestApiMessagePackStrict &operator=(const TestApiMessagePackStrict &other) = delete;
    TestApiMessagePackStrict(TestApiMessagePackStrict &&other) noexcept = delete;
    TestApiMessagePackStrict &operator=(TestApiMessagePackStrict &&other) noexcept = delete;

protected:
    static constexpr size_t PairSize = 2;     // elements of the C array that the arity cases fill
    static constexpr size_t ReadingCount = 3; // fields of a reading of three values
};

TEST_CASE_METHOD(
    TestApiMessagePackStrict,
    "A tuple takes a short array with defaults and a long array without its tail, silently",
    "[ApiMessagePackStrict][testTupleArity]")
{
    // a short array fills the missing element of a new tuple with its default
    const msgpack::object_handle shortHandle = getHandle("92 01 02");
    const std::tuple<int32_t, int32_t, int32_t> padded
        = shortHandle.get().as<std::tuple<int32_t, int32_t, int32_t>>();
    REQUIRE(padded == std::make_tuple(1, 2, 0));

    // converting into an existing tuple keeps the old value of the missing element
    std::tuple<int32_t, int32_t, int32_t> existing = std::make_tuple(7, 7, 7);
    shortHandle.get().convert(existing);
    REQUIRE(existing == std::make_tuple(1, 2, 7));

    // the tuple of msgpack behaves the same
    const msgpack::type::tuple<int32_t, int32_t, int32_t> messagePackTuple
        = shortHandle.get().as<msgpack::type::tuple<int32_t, int32_t, int32_t>>();
    REQUIRE(messagePackTuple.get<2>() == 0);

    // a long array loses its tail
    const msgpack::object_handle longHandle = getHandle("93 01 02 03");
    const std::tuple<int32_t, int32_t> cut = longHandle.get().as<std::tuple<int32_t, int32_t>>();
    REQUIRE(cut == std::make_tuple(1, 2));
}

TEST_CASE_METHOD(TestApiMessagePackStrict,
                 "A short str into a std::array of char keeps the old tail, a long one is refused",
                 "[ApiMessagePackStrict][testStaleTail]")
{
    // "ab" overwrites the first two bytes of "wxyz"
    std::array<char, 4> text = {{'w', 'x', 'y', 'z'}};
    getHandle("A2 61 62").get().convert(text);
    REQUIRE(std::string(text.data(), text.size()) == "abyz");

    // a bin behaves the same for a std::array of uint8_t
    std::array<uint8_t, 4> key = {{9, 9, 9, 9}};
    getHandle("C4 02 01 02").get().convert(key);
    REQUIRE(key == std::array<uint8_t, 4>{{1, 2, 9, 9}});

    // five bytes do not fit into four
    REQUIRE_THROWS_AS(getHandle("A5 61 62 63 64 65").get().convert(text), msgpack::type_error);
}

TEST_CASE_METHOD(
    TestApiMessagePackStrict,
    "An empty array converts into a C array and leaves its elements, a longer one is refused",
    "[ApiMessagePackStrict][testCArrays]")
{
    // the empty array changes nothing
    int32_t pair[PairSize] = {7, 8};
    getHandle("90").get().convert(pair);
    REQUIRE(pair[0] == 7);
    REQUIRE(pair[1] == 8);

    // a short array fills the front only
    getHandle("91 01").get().convert(pair);
    REQUIRE(pair[0] == 1);
    REQUIRE(pair[1] == 8);

    // three elements do not fit into two
    REQUIRE_THROWS_AS(getHandle("93 01 02 03").get().convert(pair), msgpack::type_error);
}

TEST_CASE_METHOD(
    TestApiMessagePackStrict,
    "The size_equal_only wrapper refuses every array or map whose size differs from the target",
    "[ApiMessagePackStrict][testSizeEqualOnly]")
{
    // a tuple of three refuses two elements and takes three
    std::tuple<int32_t, int32_t, int32_t> reading = std::make_tuple(0, 0, 0);
    msgpack::type::size_equal_only<std::tuple<int32_t, int32_t, int32_t>> strictReading
        = msgpack::type::make_size_equal_only(reading);
    REQUIRE_THROWS_AS(getHandle("92 01 02").get().convert(strictReading), msgpack::type_error);
    getHandle("93 01 02 03").get().convert(strictReading);
    REQUIRE(reading == std::make_tuple(1, 2, 3));

    // a vector compares with its current size: an empty vector refuses everything but an empty array
    std::vector<int32_t> values;
    msgpack::type::size_equal_only<std::vector<int32_t>> strictValues
        = msgpack::type::make_size_equal_only(values);
    REQUIRE_THROWS_AS(getHandle("92 01 02").get().convert(strictValues), msgpack::type_error);
    values.resize(PairSize);
    getHandle("92 01 02").get().convert(strictValues);
    REQUIRE(values == std::vector<int32_t>{1, 2});

    // a C array compares with its extent
    int32_t pair[PairSize] = {0, 0};
    msgpack::type::size_equal_only<int32_t[PairSize]> strictPair
        = msgpack::type::make_size_equal_only(pair);
    REQUIRE_THROWS_AS(getHandle("90").get().convert(strictPair), msgpack::type_error);

    // a str is neither an array nor a map, so a std::array of char is refused even at its own size
    std::array<char, 4> text = {{'w', 'x', 'y', 'z'}};
    msgpack::type::size_equal_only<std::array<char, 4>> strictText
        = msgpack::type::make_size_equal_only(text);
    REQUIRE_THROWS_AS(getHandle("A4 61 62 63 64").get().convert(strictText), msgpack::type_error);
}

TEST_CASE_METHOD(
    TestApiMessagePackStrict,
    "The pack side takes 32-bit sizes and the adaptors refuse a container above 0xFFFFFFFF",
    "[ApiMessagePackStrict][testPackSizeLimit]")
{
    // the adaptors check every size with checked_get_container_size, ext sizes keep one value for the type byte
    REQUIRE(msgpack::checked_get_container_size(size_t(0xFFFFFFFF)) == UINT32_MAX);
    if (sizeof(size_t) > sizeof(uint32_t)) {
        // only a 64-bit size_t holds a size above the 32-bit range of the format
        const uint64_t oversize = uint64_t(0xFFFFFFFF) + 1;
        REQUIRE_THROWS_AS(msgpack::checked_get_container_size(static_cast<size_t>(oversize)),
                          msgpack::container_size_overflow);
        REQUIRE(std::string(msgpack::container_size_overflow("container size overflow").what())
                == "container size overflow");

        // pack_str takes a uint32_t: a size cast down at the call writes the header of a wrong length
        const uint32_t narrowedSize = static_cast<uint32_t>(static_cast<size_t>(oversize + 1));
        msgpack::sbuffer buffer;
        msgpack::packer<msgpack::sbuffer> packer(buffer);
        packer.pack_str(narrowedSize);
        REQUIRE(getHex(std::string(buffer.data(), buffer.size())) == "A1");
    }

    // pack_bin, pack_array and pack_map take a uint32_t too: the largest size has a 32-bit header
    msgpack::sbuffer headerBuffer;
    msgpack::packer<msgpack::sbuffer> headerPacker(headerBuffer);
    headerPacker.pack_array(UINT32_MAX);
    REQUIRE(getHex(std::string(headerBuffer.data(), headerBuffer.size())) == "DD FF FF FF FF");
}

TEST_CASE_METHOD(TestApiMessagePackStrict,
                 "A ledger amount read through a tuple takes a currency of 0 from an older client",
                 "[ApiMessagePackStrict][testMissingField]")
{
    // an older client sends [amount] without the currency field
    const msgpack::object_handle handle = getHandle("91 CD 05 DC");
    const std::tuple<int64_t, int32_t> amount = handle.get().as<std::tuple<int64_t, int32_t>>();
    REQUIRE(std::get<0>(amount) == 1500);
    REQUIRE(std::get<1>(amount) == 0);

    // the netcom reader asks for the field count and refuses the short array
    std::vector<msgpack::object> elements;
    REQUIRE_FALSE(MessageReader::readArray(handle.get(), PairSize, elements));

    // a longer array from a newer client is read, its extra field stays unread
    const msgpack::object_handle newerHandle = getHandle("93 CD 05 DC 01 C3");
    REQUIRE(MessageReader::readArray(newerHandle.get(), PairSize, elements));
    REQUIRE(elements.size() == ReadingCount);
}
