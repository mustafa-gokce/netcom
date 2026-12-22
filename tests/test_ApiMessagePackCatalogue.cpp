#include <array>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <iterator>
#include <map>
#include <numeric>
#include <scoped_allocator>
#include <string>
#include <tuple>
#include <unordered_set>
#include <variant>
#include <vector>

#include <catch2/catch_all.hpp>

#define MSGPACK_USE_STD_VARIANT_ADAPTOR
#define MSGPACK_USE_DEFINE_MAP
#include <msgpack.hpp>

#include "../core/include/Utils.h"

using namespace netcom;

/*
 * Base of a struct that packs its base as the first element of an array.
 */
struct CatalogueArrayBase
{
    int32_t a = 1; // field of the base
    MSGPACK_DEFINE_ARRAY(a)
};

/*
 * Struct that packs its base with MSGPACK_BASE_ARRAY before its own field.
 */
struct CatalogueArrayRecord : CatalogueArrayBase
{
    int32_t b = 2; // own field
    MSGPACK_DEFINE_ARRAY(MSGPACK_BASE_ARRAY(CatalogueArrayBase), b)
};

/*
 * Base of a struct that packs its base as the value of the key "Base".
 */
struct Base
{
    int32_t a = 1; // field of the base
    MSGPACK_DEFINE_MAP(a)
};

/*
 * Struct that packs its base with MSGPACK_BASE_MAP before its own field.
 */
struct CatalogueMapRecord : Base
{
    int32_t b = 2; // own field
    MSGPACK_DEFINE_MAP(MSGPACK_BASE_MAP(Base), b)
};

/*
 * Struct whose MSGPACK_DEFINE packs a map, because MSGPACK_USE_DEFINE_MAP is defined above the include.
 */
struct CatalogueDefinedRecord
{
    int32_t a = 1; // only field
    MSGPACK_DEFINE(a)
};

class TestApiMessagePackCatalogue
{
public:
    /*
     * MessagePack adaptor catalogue test fixture.
     */
    TestApiMessagePackCatalogue()
        : buffer()
    {}
    ~TestApiMessagePackCatalogue() = default;

    /*
     * Read the bytes of a file, get false when the file can not be opened.
     */
    [[nodiscard]] static bool readFile(const std::string &path, std::string &content)
    {
        // file must be opened
        std::ifstream file(path, std::ios::in | std::ios::binary);
        if (!file.is_open()) {
            return false;
        }

        // read all bytes
        content.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        return true;
    }

    /*
     * Read a golden file of tests/test_data/catalogue that tools/msgpack_reference.py --catalogue wrote.
     * Get empty bytes when the file is in neither place.
     */
    [[nodiscard]] static std::string readGoldenFile(const std::string &name)
    {
        // try the directory below the current directory, CMake's copy when the tests run in the build directory
        std::string content;
        if (readFile("tests/test_data/catalogue/" + name + ".msgpack", content)) {
            return content;
        }

        // try the source tree next to this file
        const std::string sourcePath = __FILE__;
        const std::string sourceDirectory = sourcePath.substr(0, sourcePath.find_last_of("/\\") + 1);
        if (readFile(sourceDirectory + "test_data/catalogue/" + name + ".msgpack", content)) {
            return content;
        }

        // golden file is missing
        return std::string();
    }

    /*
     * Get the bytes as upper case hex text, so that a failing comparison prints readable bytes.
     */
    [[nodiscard]] static std::string getHex(const std::string &bytes)
    {
        // expose the bytes as hex text
        return Utils::getHexText(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size());
    }

    /*
     * Get the hex text of the bytes packed into the buffer of the fixture and clear the buffer.
     */
    [[nodiscard]] std::string takePackedHex()
    {
        // read the bytes, then start the next value on an empty buffer
        const std::string hexText = getHex(std::string(this->buffer.data(), this->buffer.size()));
        this->buffer.clear();
        return hexText;
    }

    /*
     * Get the hex text of the golden file of the name.
     */
    [[nodiscard]] static std::string getGoldenHex(const std::string &name)
    {
        // expose the bytes of the file as hex text
        return getHex(readGoldenFile(name));
    }

    // delete copy and move operators
    TestApiMessagePackCatalogue(const TestApiMessagePackCatalogue &other) = delete;
    TestApiMessagePackCatalogue &operator=(const TestApiMessagePackCatalogue &other) = delete;
    TestApiMessagePackCatalogue(TestApiMessagePackCatalogue &&other) noexcept = delete;
    TestApiMessagePackCatalogue &operator=(TestApiMessagePackCatalogue &&other) noexcept = delete;

protected:
    static constexpr size_t IntegerCount = 3;    // elements of the int array
    static constexpr size_t TextSize = 4;        // bytes of "abc" with its NUL
    static constexpr size_t ShortTextSize = 8;   // bytes of the array that holds "ab"
    static constexpr size_t KeySize = 2;         // bytes of the key
    static constexpr size_t ByteCount = 3;       // elements of the std::byte array
    static constexpr uint32_t ExtensionSize = 3; // type byte and two data bytes of the ext_ref
    msgpack::sbuffer buffer;                     // buffer that every check packs into
};

TEST_CASE_METHOD(
    TestApiMessagePackCatalogue,
    "C arrays pack as arrays, char arrays as a str up to the first NUL, byte arrays as bin",
    "[ApiMessagePackCatalogue][testCArrays]")
{
    // an int array is an array of its elements
    const int32_t integers[IntegerCount] = {1, 2, 3};
    msgpack::pack(buffer, integers);
    REQUIRE(takePackedHex() == getGoldenHex("carray_int"));

    // a char array is a str up to its first NUL, not of its size
    const char text[TextSize] = "abc";
    msgpack::pack(buffer, text);
    REQUIRE(takePackedHex() == getGoldenHex("carray_char"));
    const char shortText[ShortTextSize] = "ab";
    msgpack::pack(buffer, shortText);
    REQUIRE(takePackedHex() == getGoldenHex("carray_char_short"));

    // an unsigned char array and a std::byte array are bin of all their bytes
    const uint8_t key[KeySize] = {1, 2};
    msgpack::pack(buffer, key);
    REQUIRE(takePackedHex() == getGoldenHex("carray_unsigned_char"));
    const std::byte bytes[ByteCount] = {std::byte(1), std::byte(2), std::byte(255)};
    msgpack::pack(buffer, bytes);
    REQUIRE(takePackedHex() == getGoldenHex("carray_byte"));

    // a str converts back into a char array of a larger size
    const std::string packedText = readGoldenFile("carray_char_short");
    const msgpack::object_handle handle = msgpack::unpack(packedText.data(), packedText.size());
    char readText[ShortTextSize] = {};
    handle.get().convert(readText);
    REQUIRE(std::string(readText) == "ab");
}

TEST_CASE_METHOD(
    TestApiMessagePackCatalogue,
    "A char pointer packs a str, a std::array of char, unsigned char or std::byte a bin",
    "[ApiMessagePackCatalogue][testCharArrays]")
{
    // a pointer to text is a str of its length
    const char *pointer = "hi";
    msgpack::pack(buffer, pointer);
    REQUIRE(takePackedHex() == getGoldenHex("char_pointer"));

    // the std::array of the three byte types is bin, unlike a std::array<int32_t, N>
    const std::array<char, 2> characters = {{'a', 'b'}};
    msgpack::pack(buffer, characters);
    REQUIRE(takePackedHex() == getGoldenHex("array_char"));
    const std::array<uint8_t, 2> unsignedCharacters = {{5, 6}};
    msgpack::pack(buffer, unsignedCharacters);
    REQUIRE(takePackedHex() == getGoldenHex("array_unsigned_char"));
    const std::array<std::byte, 2> bytes = {{std::byte(7), std::byte(8)}};
    msgpack::pack(buffer, bytes);
    REQUIRE(takePackedHex() == getGoldenHex("array_byte"));
}

TEST_CASE_METHOD(
    TestApiMessagePackCatalogue,
    "One std::byte is an integer, a vector of int8_t an array, a vector of bool one byte per bool",
    "[ApiMessagePackCatalogue][testScalarsAndVectors]")
{
    // a single std::byte is the integer it holds
    msgpack::pack(buffer, std::byte(200));
    REQUIRE(takePackedHex() == getGoldenHex("byte"));

    // a vector of signed bytes is an array, unlike a vector of char
    const std::vector<int8_t> signedBytes = {1, -1};
    msgpack::pack(buffer, signedBytes);
    REQUIRE(takePackedHex() == getGoldenHex("vector_int8"));

    // a vector of bool packs a whole byte per bool, a bitset belongs in a bin
    const std::vector<bool> flags = {true, false};
    msgpack::pack(buffer, flags);
    REQUIRE(takePackedHex() == getGoldenHex("vector_bool"));
}

TEST_CASE_METHOD(TestApiMessagePackCatalogue,
                 "The helper types of msgpack::type pack references, tuples and sorted vectors",
                 "[ApiMessagePackCatalogue][testHelperTypes]")
{
    // an assoc_vector packs in insertion order and is sorted by its convert
    msgpack::type::assoc_vector<std::string, int32_t> pairs;
    pairs.push_back(std::make_pair(std::string("b"), 2));
    pairs.push_back(std::make_pair(std::string("a"), 1));
    msgpack::pack(buffer, pairs);
    REQUIRE(takePackedHex() == getGoldenHex("assoc_vector"));
    const std::string pairBytes = readGoldenFile("assoc_vector");
    const msgpack::object_handle pairHandle = msgpack::unpack(pairBytes.data(), pairBytes.size());
    const msgpack::type::assoc_vector<std::string, int32_t> sortedPairs
        = pairHandle.get().as<msgpack::type::assoc_vector<std::string, int32_t>>();
    REQUIRE(sortedPairs.front().first == "a");

    // an array_ref packs the vector it refers to and converts into it
    std::vector<int32_t> referenced = {1, 2};
    msgpack::pack(buffer, msgpack::type::make_array_ref(referenced));
    REQUIRE(takePackedHex() == getGoldenHex("array_ref"));
    const std::string longerBytes("\x93\x01\x02\x03", 4);
    const msgpack::object_handle longerHandle = msgpack::unpack(longerBytes.data(),
                                                                longerBytes.size());
    msgpack::type::array_ref<std::vector<int32_t>> reference = msgpack::type::make_array_ref(
        referenced);
    longerHandle.get().convert(reference);
    REQUIRE(referenced.size() == static_cast<size_t>(3));

    // an ext_ref views the type byte and the data of an ext in the zone of its handle
    const char extension[ExtensionSize] = {5, 'a', 'b'};
    msgpack::pack(buffer, msgpack::type::ext_ref(extension, ExtensionSize));
    REQUIRE(takePackedHex() == getGoldenHex("ext_ref"));
    const std::string extensionBytes = readGoldenFile("ext_ref");
    const msgpack::object_handle extensionHandle = msgpack::unpack(extensionBytes.data(),
                                                                   extensionBytes.size());
    const msgpack::type::ext_ref view = extensionHandle.get().as<msgpack::type::ext_ref>();
    REQUIRE(view.type() == 5);
    REQUIRE(view.size() == static_cast<uint32_t>(2));
    REQUIRE(std::string(view.data(), view.size()) == "ab");

    // a raw_ref is a bin, a v4raw_ref the old raw that a reader sees as a str
    msgpack::pack(buffer, msgpack::type::raw_ref("ab", 2));
    REQUIRE(takePackedHex() == getGoldenHex("raw_ref"));
    msgpack::pack(buffer, msgpack::type::v4raw_ref("ab", 2));
    REQUIRE(takePackedHex() == getGoldenHex("v4raw_ref"));

    // a type::tuple and make_tuple are arrays like std::tuple
    const msgpack::type::tuple<int32_t, std::string> tuple(1, "a");
    msgpack::pack(buffer, tuple);
    REQUIRE(takePackedHex() == getGoldenHex("type_tuple"));
    msgpack::pack(buffer, msgpack::type::make_tuple(1, std::string("a")));
    REQUIRE(takePackedHex() == getGoldenHex("type_tuple"));

    // define_array and define_map are the classes behind the MSGPACK_DEFINE macros
    int32_t first = 1;
    std::string second = "a";
    msgpack::pack(buffer, msgpack::type::make_define_array(first, second));
    REQUIRE(takePackedHex() == getGoldenHex("define_array"));
    std::string firstKey = "x";
    std::string secondKey = "y";
    int32_t secondValue = 2;
    msgpack::pack(buffer, msgpack::type::make_define_map(firstKey, first, secondKey, secondValue));
    REQUIRE(takePackedHex() == getGoldenHex("define_map"));
}

TEST_CASE_METHOD(
    TestApiMessagePackCatalogue,
    "MSGPACK_BASE_ARRAY and MSGPACK_BASE_MAP nest the base, MSGPACK_USE_DEFINE_MAP makes a map",
    "[ApiMessagePackCatalogue][testBaseMacros]")
{
    // the base is the first element of the array or the value of its type name
    msgpack::pack(buffer, CatalogueArrayRecord());
    REQUIRE(takePackedHex() == getGoldenHex("base_array"));
    msgpack::pack(buffer, CatalogueMapRecord());
    REQUIRE(takePackedHex() == getGoldenHex("base_map"));

    // MSGPACK_DEFINE of this file packs a map of the field names
    msgpack::pack(buffer, CatalogueDefinedRecord());
    REQUIRE(takePackedHex() == "81 A1 61 01");
}

TEST_CASE_METHOD(
    TestApiMessagePackCatalogue,
    "A std::wstring packs an array of integers of the width of wchar_t on the platform",
    "[ApiMessagePackCatalogue][testWideStrings]")
{
    // characters below 128 give the same bytes on every platform
    msgpack::pack(buffer, std::wstring(L"ab"));
    REQUIRE(takePackedHex() == getGoldenHex("wstring_ab"));

    // U+1F600 is one wchar_t of 4 bytes on Linux and two UTF-16 halves of 2 bytes on Windows
    const std::string goldenName = sizeof(wchar_t) == 4 ? "wstring_emoji_wchar4"
                                                        : "wstring_emoji_wchar2";
    msgpack::pack(buffer, std::wstring(L"\U0001F600"));
    REQUIRE(takePackedHex() == getGoldenHex(goldenName));
}

TEST_CASE_METHOD(
    TestApiMessagePackCatalogue,
    "Adaptors exist for unordered_multiset, timespec, a variant with nil_t and own allocators",
    "[ApiMessagePackCatalogue][testPlatformShaped]")
{
    // an unordered_multiset of one element and a timespec as the timestamp extension
    msgpack::pack(buffer, std::unordered_multiset<int32_t>{7});
    REQUIRE(takePackedHex() == getGoldenHex("unordered_multiset"));
    timespec time = {};
    time.tv_sec = 1577836800;
    msgpack::pack(buffer, time);
    REQUIRE(takePackedHex() == getGoldenHex("timespec"));

    // nil_t is the empty alternative of a variant, std::monostate has no adaptor
    const std::variant<msgpack::type::nil_t, int32_t> empty = msgpack::type::nil_t();
    msgpack::pack(buffer, empty);
    REQUIRE(takePackedHex() == getGoldenHex("variant_nil"));

    // a container with another allocator packs and converts like the default one
    using ScopedVector = std::vector<int32_t, std::scoped_allocator_adaptor<std::allocator<int32_t>>>;
    const ScopedVector scoped = {1, 2};
    msgpack::pack(buffer, scoped);
    REQUIRE(takePackedHex() == getGoldenHex("array_ref"));
    const std::string scopedBytes = readGoldenFile("array_ref");
    const msgpack::object_handle scopedHandle = msgpack::unpack(scopedBytes.data(),
                                                                scopedBytes.size());
    REQUIRE(scopedHandle.get().as<ScopedVector>() == scoped);
}

TEST_CASE_METHOD(TestApiMessagePackCatalogue,
                 "An object walks with msgpack::begin and end, a scalar object needs no zone",
                 "[ApiMessagePackCatalogue][testObjectWalk]")
{
    // the elements of an array add up through the iterators of the object
    const std::string bytes = readGoldenFile("carray_int");
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());
    const msgpack::object_array &array = handle.get().via.array;
    const int64_t sum = std::accumulate(msgpack::begin(array),
                                        msgpack::end(array),
                                        int64_t(0),
                                        [](const int64_t total, const msgpack::object &element) {
                                            return total + element.as<int64_t>();
                                        });
    REQUIRE(sum == 6);

    // the pairs of a map walk the same way
    const std::string mapBytes = readGoldenFile("define_map");
    const msgpack::object_handle mapHandle = msgpack::unpack(mapBytes.data(), mapBytes.size());
    const msgpack::object_map &map = mapHandle.get().via.map;
    REQUIRE(std::distance(msgpack::begin(map), msgpack::end(map)) == 2);

    // adaptor::object fills a scalar object without a zone
    const msgpack::object scalar(int32_t(5));
    REQUIRE(scalar.type == msgpack::type::POSITIVE_INTEGER);
    REQUIRE(scalar.via.u64 == static_cast<uint64_t>(5));
}
