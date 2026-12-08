#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <catch2/catch_all.hpp>
#include <msgpack.hpp>

#include "../core/include/Utils.h"

using namespace netcom;

/*
 * Unsigned integer with the bytes of its shortest form and the golden file that holds them.
 */
struct UnsignedCase
{
    uint64_t value = 0;      // value to pack
    std::string expectedHex; // expected bytes as hex text
    std::string goldenName;  // name of the golden file
};

/*
 * Signed integer with the bytes of its shortest form and the golden file that holds them.
 */
struct SignedCase
{
    int64_t value = 0;       // value to pack
    std::string expectedHex; // expected bytes as hex text
    std::string goldenName;  // name of the golden file
};

/*
 * Length of a str, bin, array or map with the bytes of its header and the golden file that holds it.
 */
struct LengthCase
{
    size_t length = 0;      // number of bytes or elements
    std::string headerHex;  // expected header as hex text
    std::string goldenName; // name of the golden file
};

/*
 * Extension of an application type with the bytes of its header and the golden file that holds it.
 */
struct ExtensionCase
{
    int8_t type = 0;        // extension type
    size_t length = 0;      // number of data bytes
    std::string headerHex;  // expected header as hex text
    std::string goldenName; // name of the golden file
};

/*
 * Timestamp with the bytes of its layout and the golden file that holds them.
 */
struct TimestampCase
{
    int64_t seconds = 0;     // seconds since 1970
    int64_t nanoseconds = 0; // nanoseconds after the seconds
    std::string expectedHex; // expected bytes as hex text
    std::string goldenName;  // name of the golden file
};

class TestApiMessagePackFormat
{
public:
    /*
     * MessagePack format API test fixture.
     */
    TestApiMessagePackFormat() = default;
    ~TestApiMessagePackFormat() = default;

    /*
     * Get the bytes as upper case hex text.
     */
    [[nodiscard]] static std::string getHex(const std::string &bytes)
    {
        // expose the bytes as hex text
        return Utils::getHexText(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size());
    }

    /*
     * Get whether two byte strings are equal, so that a failing test does not print thousands of bytes.
     */
    [[nodiscard]] static bool isEqual(const std::string &first, const std::string &second)
    {
        // expose the comparison
        return first == second;
    }

    /*
     * Get the words of a text that are separated by spaces.
     */
    [[nodiscard]] static std::vector<std::string> getNames(const std::string &text)
    {
        // read the text word by word
        std::vector<std::string> names;
        std::istringstream textAsStream(text);
        std::string name;
        while (textAsStream >> name) {
            names.push_back(name);
        }

        // expose the names
        return names;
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
     * Get the bits of a double, so that NaN and the negative zero can be compared.
     */
    [[nodiscard]] static uint64_t getBits(const double value)
    {
        // copy the bits of the value
        uint64_t bits = 0;
        static_assert(sizeof(bits) == sizeof(value), "A double must have 64 bits");
        std::memcpy(&bits, &value, sizeof(bits));

        // expose the bits
        return bits;
    }

    /*
     * Get the bits of a float.
     */
    [[nodiscard]] static uint32_t getBits(const float value)
    {
        // copy the bits of the value
        uint32_t bits = 0;
        static_assert(sizeof(bits) == sizeof(value), "A float must have 32 bits");
        std::memcpy(&bits, &value, sizeof(bits));

        // expose the bits
        return bits;
    }

    /*
     * Get the packed bytes as hex text and forget them.
     */
    [[nodiscard]] std::string takePackedHex()
    {
        // get the hex text of the packed bytes
        const std::string hexText = getHex(std::string(this->buffer.data(), this->buffer.size()));

        // forget the packed bytes
        this->buffer.clear();

        // expose the hex text
        return hexText;
    }

    /*
     * Get the packed bytes and forget them.
     */
    [[nodiscard]] std::string takePackedBytes()
    {
        // get the packed bytes
        const std::string bytes(this->buffer.data(), this->buffer.size());

        // forget the packed bytes
        this->buffer.clear();

        // expose the bytes
        return bytes;
    }

    /*
     * Read a file into a string.
     * Get false when the file can not be opened.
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

        // file read successfully
        return true;
    }

    /*
     * Read a golden file that tools/msgpack_reference.py wrote.
     * Get an empty string when the file is in neither place.
     */
    [[nodiscard]] static std::string readGoldenFile(const std::string &name)
    {
        // try the directory below the current one, CMake's copy when the tests run in the build directory
        std::string content;
        if (readFile("tests/test_data/format/" + name + ".msgpack", content)) {
            return content;
        }

        // try the source tree next to this file
        const std::string sourcePath = __FILE__;
        const std::string sourceDirectory = sourcePath.substr(0, sourcePath.find_last_of("/\\") + 1);
        if (readFile(sourceDirectory + "test_data/format/" + name + ".msgpack", content)) {
            return content;
        }

        // golden file is missing
        return std::string();
    }

    /*
     * Unpack the bytes of a golden file.
     */
    [[nodiscard]] static msgpack::object_handle unpackGoldenFile(const std::string &name)
    {
        // unpack the bytes, the object copies what it needs
        const std::string bytes = readGoldenFile(name);
        return msgpack::unpack(bytes.data(), bytes.size());
    }

    /*
     * Unpack hex text such as "92 01 C0".
     */
    [[nodiscard]] static msgpack::object_handle unpackHex(const std::string &hexText)
    {
        // unpack the bytes, the object copies what it needs
        const std::string bytes = getBytes(hexText);
        return msgpack::unpack(bytes.data(), bytes.size());
    }

    /*
     * Get the object type that the specification gives to a first byte, 0xC1 has none.
     */
    [[nodiscard]] static msgpack::type::object_type getExpectedType(const uint32_t firstByte)
    {
        // positive fixint, fixmap, fixarray and fixstr
        if (firstByte <= 0x7F) {
            return msgpack::type::object_type::POSITIVE_INTEGER;
        } else if (firstByte <= 0x8F) {
            return msgpack::type::object_type::MAP;
        } else if (firstByte <= 0x9F) {
            return msgpack::type::object_type::ARRAY;
        } else if (firstByte <= 0xBF) {
            return msgpack::type::object_type::STR;
        }

        // nil, booleans, bin, ext and floats
        if (firstByte == 0xC0) {
            return msgpack::type::object_type::NIL;
        } else if (firstByte == 0xC2 || firstByte == 0xC3) {
            return msgpack::type::object_type::BOOLEAN;
        } else if (firstByte <= 0xC6) {
            return msgpack::type::object_type::BIN;
        } else if (firstByte <= 0xC9) {
            return msgpack::type::object_type::EXT;
        } else if (firstByte == 0xCA) {
            return msgpack::type::object_type::FLOAT32;
        } else if (firstByte == 0xCB) {
            return msgpack::type::object_type::FLOAT64;
        }

        // uint 8 to 64 and int 8 to 64 (a zero payload is not negative)
        if (firstByte <= 0xD3) {
            return msgpack::type::object_type::POSITIVE_INTEGER;
        }

        // fixext, str, array and map with sizes
        if (firstByte <= 0xD8) {
            return msgpack::type::object_type::EXT;
        } else if (firstByte <= 0xDB) {
            return msgpack::type::object_type::STR;
        } else if (firstByte <= 0xDD) {
            return msgpack::type::object_type::ARRAY;
        } else if (firstByte <= 0xDF) {
            return msgpack::type::object_type::MAP;
        }

        // negative fixint
        return msgpack::type::object_type::NEGATIVE_INTEGER;
    }

    // delete copy and move operators
    TestApiMessagePackFormat(const TestApiMessagePackFormat &other) = delete;
    TestApiMessagePackFormat &operator=(const TestApiMessagePackFormat &other) = delete;
    TestApiMessagePackFormat(TestApiMessagePackFormat &&other) noexcept = delete;
    TestApiMessagePackFormat &operator=(TestApiMessagePackFormat &&other) noexcept = delete;

protected:
    msgpack::sbuffer buffer; // bytes packed by the current case
};

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "The first byte alone tells the family of every object",
                 "[ApiMessagePackFormat][testFirstByteMap]")
{
    // give every first byte 40 zero bytes, enough for the longest header and payload
    static constexpr uint32_t firstByteCount = 256;
    static constexpr size_t followingByteCount = 40;
    size_t objectCount = 0;
    for (uint32_t firstByte = 0; firstByte < firstByteCount; ++firstByte) {
        CAPTURE(firstByte);
        std::string input(followingByteCount + 1, '\0');
        input.at(0) = static_cast<char>(firstByte);

        // byte 0xC1 is never used and must be refused
        if (firstByte == 0xC1) {
            REQUIRE_THROWS_AS(msgpack::unpack(input.data(), input.size()), msgpack::parse_error);
            continue;
        }

        // every other byte must start an object of the type of its family
        const msgpack::object_handle handle = msgpack::unpack(input.data(), input.size());
        REQUIRE(handle.get().type == getExpectedType(firstByte));
        ++objectCount;
    }

    // check that 255 first bytes are valid
    REQUIRE(objectCount == static_cast<size_t>(255));
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Nil and the booleans are one byte each",
                 "[ApiMessagePackFormat][testNilAndBooleans]")
{
    // pack nil and the booleans through the packer
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_nil();
    REQUIRE(takePackedHex() == "C0");
    packer.pack_false();
    REQUIRE(takePackedHex() == "C2");
    packer.pack_true();
    REQUIRE(takePackedHex() == "C3");

    // pack the same values through pack()
    msgpack::pack(buffer, msgpack::type::nil_t());
    REQUIRE(takePackedHex() == "C0");
    msgpack::pack(buffer, false);
    REQUIRE(takePackedHex() == "C2");
    msgpack::pack(buffer, true);
    REQUIRE(takePackedHex() == "C3");

    // read the golden files
    REQUIRE(getHex(readGoldenFile("nil")) == "C0");
    REQUIRE(getHex(readGoldenFile("bool_false")) == "C2");
    REQUIRE(getHex(readGoldenFile("bool_true")) == "C3");

    // unpack the golden files
    const msgpack::object_handle nilHandle = unpackGoldenFile("nil");
    REQUIRE(nilHandle.get().type == msgpack::type::object_type::NIL);
    REQUIRE(nilHandle.get().is_nil());
    const msgpack::object_handle falseHandle = unpackGoldenFile("bool_false");
    REQUIRE(falseHandle.get().type == msgpack::type::object_type::BOOLEAN);
    REQUIRE_FALSE(falseHandle.get().via.boolean);
    const msgpack::object_handle trueHandle = unpackGoldenFile("bool_true");
    REQUIRE(trueHandle.get().type == msgpack::type::object_type::BOOLEAN);
    REQUIRE(trueHandle.get().via.boolean);
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Unsigned integers use the shortest form at every boundary",
                 "[ApiMessagePackFormat][testUnsignedIntegers]")
{
    // list the boundaries of fixint, uint 8, uint 16, uint 32 and uint 64
    static const std::vector<UnsignedCase> unsignedCases = {
        {0, "00", "int_fixint_0"},
        {127, "7F", "int_fixint_127"},
        {128, "CC 80", "int_uint8_128"},
        {255, "CC FF", "int_uint8_255"},
        {256, "CD 01 00", "int_uint16_256"},
        {65535, "CD FF FF", "int_uint16_65535"},
        {65536, "CE 00 01 00 00", "int_uint32_65536"},
        {4294967295, "CE FF FF FF FF", "int_uint32_4294967295"},
        {4294967296, "CF 00 00 00 01 00 00 00 00", "int_uint64_4294967296"},
        {std::numeric_limits<uint64_t>::max(), "CF FF FF FF FF FF FF FF FF", "int_uint64_max"},
    };
    std::for_each(unsignedCases.cbegin(),
                  unsignedCases.cend(),
                  [this](const UnsignedCase &unsignedCase) {
                      CAPTURE(unsignedCase.value, unsignedCase.expectedHex);

                      // pack the value through the packer and through pack()
                      msgpack::packer<msgpack::sbuffer> packer(buffer);
                      packer.pack_uint64(unsignedCase.value);
                      REQUIRE(takePackedHex() == unsignedCase.expectedHex);
                      msgpack::pack(buffer, unsignedCase.value);
                      REQUIRE(takePackedHex() == unsignedCase.expectedHex);

                      // check that the golden file has the same bytes
                      REQUIRE(getHex(readGoldenFile(unsignedCase.goldenName))
                              == unsignedCase.expectedHex);

                      // unpack the golden file
                      const msgpack::object_handle handle = unpackGoldenFile(
                          unsignedCase.goldenName);
                      REQUIRE(handle.get().type == msgpack::type::object_type::POSITIVE_INTEGER);
                      REQUIRE(handle.get().via.u64 == unsignedCase.value);
                  });
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Signed integers use the shortest form at every boundary",
                 "[ApiMessagePackFormat][testSignedIntegers]")
{
    // list the boundaries of the negative fixint, int 8, int 16, int 32 and int 64
    static const std::vector<SignedCase> signedCases = {
        {-1, "FF", "int_fixint_minus_1"},
        {-32, "E0", "int_fixint_minus_32"},
        {-33, "D0 DF", "int_int8_minus_33"},
        {-128, "D0 80", "int_int8_minus_128"},
        {-129, "D1 FF 7F", "int_int16_minus_129"},
        {-32768, "D1 80 00", "int_int16_minus_32768"},
        {-32769, "D2 FF FF 7F FF", "int_int32_minus_32769"},
        {-2147483648, "D2 80 00 00 00", "int_int32_minus_2147483648"},
        {-2147483649, "D3 FF FF FF FF 7F FF FF FF", "int_int64_minus_2147483649"},
        {std::numeric_limits<int64_t>::min(), "D3 80 00 00 00 00 00 00 00", "int_int64_min"},
    };
    std::for_each(signedCases.cbegin(), signedCases.cend(), [this](const SignedCase &signedCase) {
        CAPTURE(signedCase.value, signedCase.expectedHex);

        // pack the value through the packer and through pack()
        msgpack::packer<msgpack::sbuffer> packer(buffer);
        packer.pack_int64(signedCase.value);
        REQUIRE(takePackedHex() == signedCase.expectedHex);
        msgpack::pack(buffer, signedCase.value);
        REQUIRE(takePackedHex() == signedCase.expectedHex);

        // check that the golden file has the same bytes
        REQUIRE(getHex(readGoldenFile(signedCase.goldenName)) == signedCase.expectedHex);

        // unpack the golden file
        const msgpack::object_handle handle = unpackGoldenFile(signedCase.goldenName);
        REQUIRE(handle.get().type == msgpack::type::object_type::NEGATIVE_INTEGER);
        REQUIRE(handle.get().via.i64 == signedCase.value);
    });
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "A non-negative number packs as unsigned however it was declared",
                 "[ApiMessagePackFormat][testSignednessIsNotPartOfTheValue]")
{
    // pack the same value 300 as signed and as unsigned types
    msgpack::pack(buffer, static_cast<int16_t>(300));
    REQUIRE(takePackedHex() == "CD 01 2C");
    msgpack::pack(buffer, static_cast<uint16_t>(300));
    REQUIRE(takePackedHex() == "CD 01 2C");
    msgpack::pack(buffer, static_cast<int64_t>(300));
    REQUIRE(takePackedHex() == "CD 01 2C");

    // pack 200, which does not fit into int 8, and -33 for comparison
    msgpack::pack(buffer, static_cast<int32_t>(200));
    REQUIRE(takePackedHex() == "CC C8");
    msgpack::pack(buffer, static_cast<int32_t>(-33));
    REQUIRE(takePackedHex() == "D0 DF");

    // unpack a signed form of a positive number
    const msgpack::object_handle handle = unpackHex("D3 00 00 00 00 00 00 01 2C");
    REQUIRE(handle.get().type == msgpack::type::object_type::POSITIVE_INTEGER);
    REQUIRE(handle.get().via.u64 == static_cast<uint64_t>(300));
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "The number 5 arrives in every width and a decoder accepts all of them",
                 "[ApiMessagePackFormat][testEveryWidthOfFive]")
{
    // list the nine forms of 5, the eight wide ones with their golden files
    static const std::vector<std::vector<std::string>> widthForms = {
        {"05", ""},
        {"CC 05", "int_wide_5_uint8"},
        {"CD 00 05", "int_wide_5_uint16"},
        {"CE 00 00 00 05", "int_wide_5_uint32"},
        {"CF 00 00 00 00 00 00 00 05", "int_wide_5_uint64"},
        {"D0 05", "int_wide_5_int8"},
        {"D1 00 05", "int_wide_5_int16"},
        {"D2 00 00 00 05", "int_wide_5_int32"},
        {"D3 00 00 00 00 00 00 00 05", "int_wide_5_int64"},
    };
    std::for_each(widthForms.cbegin(), widthForms.cend(), [](const std::vector<std::string> &form) {
        CAPTURE(form.at(0));

        // unpack the inline bytes as a positive integer 5
        const msgpack::object_handle handle = unpackHex(form.at(0));
        REQUIRE(handle.get().type == msgpack::type::object_type::POSITIVE_INTEGER);
        REQUIRE(handle.get().via.u64 == static_cast<uint64_t>(5));

        // convert the integer to the 8-bit and the 64-bit types, signed and unsigned
        REQUIRE(handle.get().as<uint8_t>() == static_cast<uint8_t>(5));
        REQUIRE(handle.get().as<int8_t>() == static_cast<int8_t>(5));
        REQUIRE(handle.get().as<uint64_t>() == static_cast<uint64_t>(5));
        REQUIRE(handle.get().as<int64_t>() == static_cast<int64_t>(5));

        // unpack the golden file of the form
        if (form.at(1).empty()) {
            return;
        }
        const std::string golden = readGoldenFile(form.at(1));
        REQUIRE(getHex(golden) == form.at(0));
        const msgpack::object_handle goldenHandle = unpackGoldenFile(form.at(1));
        REQUIRE(goldenHandle.get().via.u64 == static_cast<uint64_t>(5));
    });
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Floats keep their IEEE bits in float 32 and float 64",
                 "[ApiMessagePackFormat][testFloats]")
{
    // pack a float as float 32 and a double as float 64
    msgpack::pack(buffer, 2.5F);
    REQUIRE(takePackedHex() == "CA 40 20 00 00");
    msgpack::pack(buffer, 1.5);
    REQUIRE(takePackedHex() == "CB 3F F8 00 00 00 00 00 00");
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_float(2.5F);
    REQUIRE(takePackedHex() == "CA 40 20 00 00");
    packer.pack_double(0.1);
    REQUIRE(takePackedHex() == "CB 3F B9 99 99 99 99 99 9A");

    // check that the golden files have the same bytes
    REQUIRE(getHex(readGoldenFile("float32_2_5")) == "CA 40 20 00 00");
    REQUIRE(getHex(readGoldenFile("float64_1_5")) == "CB 3F F8 00 00 00 00 00 00");
    REQUIRE(getHex(readGoldenFile("float64_0_1")) == "CB 3F B9 99 99 99 99 99 9A");

    // unpack float 32, which keeps its own object type
    const msgpack::object_handle float32Handle = unpackGoldenFile("float32_2_5");
    REQUIRE(float32Handle.get().type == msgpack::type::object_type::FLOAT32);
    REQUIRE(float32Handle.get().via.f64 == Catch::Approx(2.5));

    // unpack float 64
    const msgpack::object_handle float64Handle = unpackGoldenFile("float64_1_5");
    REQUIRE(float64Handle.get().type == msgpack::type::object_type::FLOAT64);
    REQUIRE(float64Handle.get().via.f64 == Catch::Approx(1.5));

    // check that the legacy name FLOAT is the same type as FLOAT64
    REQUIRE(msgpack::type::object_type::FLOAT == msgpack::type::object_type::FLOAT64);
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "NaN, infinities and the negative zero survive by their bits",
                 "[ApiMessagePackFormat][testFloatSpecialValues]")
{
    // pack the special float 64 values and compare their bits with the golden files
    static const std::vector<std::vector<std::string>> doubleForms = {
        {"float64_nan", "CB 7F F8 00 00 00 00 00 00"},
        {"float64_infinity", "CB 7F F0 00 00 00 00 00 00"},
        {"float64_minus_infinity", "CB FF F0 00 00 00 00 00 00"},
        {"float64_minus_zero", "CB 80 00 00 00 00 00 00 00"},
        {"float64_maximum", "CB 7F EF FF FF FF FF FF FF"},
    };
    std::for_each(doubleForms.cbegin(),
                  doubleForms.cend(),
                  [this](const std::vector<std::string> &form) {
                      CAPTURE(form.at(0));

                      // unpack the golden file
                      REQUIRE(getHex(readGoldenFile(form.at(0))) == form.at(1));
                      const msgpack::object_handle handle = unpackGoldenFile(form.at(0));
                      REQUIRE(handle.get().type == msgpack::type::object_type::FLOAT64);

                      // pack the unpacked value again, its bits must be the same
                      msgpack::pack(buffer, handle.get().via.f64);
                      REQUIRE(takePackedHex() == form.at(1));
                  });

    // check NaN and minus zero by their bits, as == is false for a NaN and true for minus zero and zero
    const msgpack::object_handle nanHandle = unpackGoldenFile("float64_nan");
    REQUIRE(std::isnan(nanHandle.get().via.f64));
    REQUIRE(getBits(nanHandle.get().via.f64) == static_cast<uint64_t>(0x7FF8000000000000));
    const msgpack::object_handle zeroHandle = unpackGoldenFile("float64_minus_zero");
    REQUIRE(getBits(zeroHandle.get().via.f64) == static_cast<uint64_t>(0x8000000000000000));

    // check the float 32 special values
    const msgpack::object_handle float32NanHandle = unpackGoldenFile("float32_nan");
    REQUIRE(float32NanHandle.get().type == msgpack::type::object_type::FLOAT32);
    REQUIRE(std::isnan(float32NanHandle.get().via.f64));
    msgpack::pack(buffer, static_cast<float>(float32NanHandle.get().via.f64));
    REQUIRE(takePackedHex() == "CA 7F C0 00 00");
    const msgpack::object_handle float32InfinityHandle = unpackGoldenFile("float32_infinity");
    REQUIRE(std::isinf(float32InfinityHandle.get().via.f64));
    REQUIRE(getBits(static_cast<float>(float32InfinityHandle.get().via.f64))
            == static_cast<uint32_t>(0x7F800000));
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "A float and an integer of the same number are different objects",
                 "[ApiMessagePackFormat][testFloatAndIntegerAreDifferent]")
{
    // pack 1.0 and 1
    msgpack::pack(buffer, 1.0);
    REQUIRE(takePackedHex() == "CB 3F F0 00 00 00 00 00 00");
    msgpack::pack(buffer, 1);
    REQUIRE(takePackedHex() == "01");
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Strings use fixstr, str 8, str 16 and str 32 by their length",
                 "[ApiMessagePackFormat][testStrings]")
{
    // list the lengths around every boundary
    static const std::vector<LengthCase> lengthCases = {
        {0, "A0", "str_empty"},
        {1, "A1", "str_fixstr_1"},
        {31, "BF", "str_fixstr_31"},
        {32, "D9 20", "str_str8_32"},
        {255, "D9 FF", "str_str8_255"},
        {256, "DA 01 00", "str_str16_256"},
        {65535, "DA FF FF", "str_str16_65535"},
        {65536, "DB 00 01 00 00", "str_str32_65536"},
    };
    std::for_each(lengthCases.cbegin(), lengthCases.cend(), [this](const LengthCase &lengthCase) {
        CAPTURE(lengthCase.length, lengthCase.headerHex);

        // pack a string of that length, the header is followed by the characters
        const std::string text(lengthCase.length, 'a');
        msgpack::pack(buffer, text);
        const std::string packedBytes = takePackedBytes();
        REQUIRE(isEqual(packedBytes, getBytes(lengthCase.headerHex) + text));

        // check that the golden file has the same bytes
        REQUIRE(isEqual(readGoldenFile(lengthCase.goldenName), packedBytes));

        // unpack the golden file
        const msgpack::object_handle handle = unpackGoldenFile(lengthCase.goldenName);
        REQUIRE(handle.get().type == msgpack::type::object_type::STR);
        REQUIRE(handle.get().via.str.size == lengthCase.length);
        REQUIRE(isEqual(handle.get().as<std::string>(), text));
    });
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "A decoder accepts a str header that is wider than needed",
                 "[ApiMessagePackFormat][testWideStringHeaders]")
{
    // check that str 16 and str 32 hold the three bytes abc
    REQUIRE(getHex(readGoldenFile("str_wide_str16_3")) == "DA 00 03 61 62 63");
    REQUIRE(getHex(readGoldenFile("str_wide_str32_3")) == "DB 00 00 00 03 61 62 63");
    const msgpack::object_handle str16Handle = unpackGoldenFile("str_wide_str16_3");
    REQUIRE(str16Handle.get().as<std::string>() == "abc");
    const msgpack::object_handle str32Handle = unpackGoldenFile("str_wide_str32_3");
    REQUIRE(str32Handle.get().as<std::string>() == "abc");

    // pack the same text, which takes the shortest header
    msgpack::pack(buffer, std::string("abc"));
    REQUIRE(takePackedHex() == "A3 61 62 63");
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "A str holds UTF-8 text and msgpack-c does not validate it",
                 "[ApiMessagePackFormat][testStringUtf8Rule]")
{
    // pack text with two, three and four byte characters
    const std::string text = "h\xC3\xA9llo \xE2\x82\xAC \xF0\x9F\x98\x80";
    msgpack::pack(buffer, text);
    REQUIRE(takePackedHex() == "AF 68 C3 A9 6C 6C 6F 20 E2 82 AC 20 F0 9F 98 80");
    REQUIRE(getHex(readGoldenFile("str_utf8")) == "AF 68 C3 A9 6C 6C 6F 20 E2 82 AC 20 F0 9F 98 80");

    // the length counts bytes, not characters
    const msgpack::object_handle utf8Handle = unpackGoldenFile("str_utf8");
    REQUIRE(utf8Handle.get().via.str.size == static_cast<uint32_t>(15));
    REQUIRE(isEqual(utf8Handle.get().as<std::string>(), text));

    // unpack text that is not UTF-8: the library accepts it as a str, the reader validates it
    const msgpack::object_handle invalidHandle = unpackGoldenFile("invalid_utf8_str");
    REQUIRE(invalidHandle.get().type == msgpack::type::object_type::STR);
    REQUIRE(getHex(invalidHandle.get().as<std::string>()) == "FF FE");
    const msgpack::object_handle overlongHandle = unpackGoldenFile("invalid_utf8_overlong");
    REQUIRE(overlongHandle.get().type == msgpack::type::object_type::STR);
    REQUIRE(getHex(overlongHandle.get().as<std::string>()) == "C0 80");
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Binary data uses bin 8, bin 16 and bin 32 by its length",
                 "[ApiMessagePackFormat][testBinaries]")
{
    // list the lengths around every boundary
    static const std::vector<LengthCase> lengthCases = {
        {0, "C4 00", "bin_empty"},
        {1, "C4 01", "bin_bin8_1"},
        {255, "C4 FF", "bin_bin8_255"},
        {256, "C5 01 00", "bin_bin16_256"},
        {65535, "C5 FF FF", "bin_bin16_65535"},
        {65536, "C6 00 01 00 00", "bin_bin32_65536"},
    };
    std::for_each(lengthCases.cbegin(), lengthCases.cend(), [this](const LengthCase &lengthCase) {
        CAPTURE(lengthCase.length, lengthCase.headerHex);

        // read the golden file, the bytes after the header are the payload
        const std::string golden = readGoldenFile(lengthCase.goldenName);
        const std::string header = getBytes(lengthCase.headerHex);
        REQUIRE(golden.size() == header.size() + lengthCase.length);
        REQUIRE(getHex(golden.substr(0, header.size())) == lengthCase.headerHex);

        // pack the payload as std::vector<char>, which becomes bin
        const std::vector<char> payload(golden.cbegin() + static_cast<std::ptrdiff_t>(header.size()),
                                        golden.cend());
        msgpack::pack(buffer, payload);
        REQUIRE(isEqual(takePackedBytes(), golden));

        // unpack the golden file
        const msgpack::object_handle handle = unpackGoldenFile(lengthCase.goldenName);
        REQUIRE(handle.get().type == msgpack::type::object_type::BIN);
        REQUIRE(handle.get().via.bin.size == lengthCase.length);
        const std::vector<char> unpackedPayload = handle.get().as<std::vector<char>>();
        REQUIRE(isEqual(std::string(unpackedPayload.cbegin(), unpackedPayload.cend()),
                        golden.substr(header.size())));
    });
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Byte vectors become bin and other integer vectors become arrays",
                 "[ApiMessagePackFormat][testBinVersusArray]")
{
    // pack the byte vectors and the string
    msgpack::pack(buffer, std::vector<uint8_t>{1, 2});
    REQUIRE(takePackedHex() == "C4 02 01 02");
    msgpack::pack(buffer, std::vector<char>{1, 2});
    REQUIRE(takePackedHex() == "C4 02 01 02");
    msgpack::pack(buffer, std::string("\x01\x02"));
    REQUIRE(takePackedHex() == "A2 01 02");

    // pack integer vectors that are no bytes
    msgpack::pack(buffer, std::vector<int8_t>{1, 2});
    REQUIRE(takePackedHex() == "92 01 02");
    msgpack::pack(buffer, std::vector<int>{1, 2});
    REQUIRE(takePackedHex() == "92 01 02");
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Extensions use fixext for 1, 2, 4, 8 and 16 bytes and ext 8, 16 and 32 otherwise",
                 "[ApiMessagePackFormat][testExtensions]")
{
    // list the lengths around every boundary
    static const std::vector<ExtensionCase> extensionCases = {
        {1, 1, "D4 01", "ext_fixext1"},
        {2, 2, "D5 02", "ext_fixext2"},
        {3, 4, "D6 03", "ext_fixext4"},
        {4, 8, "D7 04", "ext_fixext8"},
        {5, 16, "D8 05", "ext_fixext16"},
        {6, 0, "C7 00 06", "ext_ext8_empty"},
        {7, 3, "C7 03 07", "ext_ext8_3"},
        {-2, 255, "C7 FF FE", "ext_ext8_255"},
        {8, 256, "C8 01 00 08", "ext_ext16_256"},
        {9, 65536, "C9 00 01 00 00 09", "ext_ext32_65536"},
        {127, 1, "D4 7F", "ext_type_127"},
        {-128, 1, "D4 80", "ext_type_minus_128"},
    };
    std::for_each(extensionCases.cbegin(),
                  extensionCases.cend(),
                  [this](const ExtensionCase &extensionCase) {
                      CAPTURE(extensionCase.type, extensionCase.length, extensionCase.headerHex);

                      // read the golden file, the bytes after the header are the payload
                      const std::string golden = readGoldenFile(extensionCase.goldenName);
                      const std::string header = getBytes(extensionCase.headerHex);
                      REQUIRE(golden.size() == header.size() + extensionCase.length);
                      REQUIRE(getHex(golden.substr(0, header.size())) == extensionCase.headerHex);

                      // pack the same extension header and body through the packer
                      const std::string payload = golden.substr(header.size());
                      msgpack::packer<msgpack::sbuffer> packer(buffer);
                      packer.pack_ext(extensionCase.length, extensionCase.type);
                      packer.pack_ext_body(payload.data(), static_cast<uint32_t>(payload.size()));
                      REQUIRE(isEqual(takePackedBytes(), golden));

                      // unpack the golden file
                      const msgpack::object_handle handle = unpackGoldenFile(
                          extensionCase.goldenName);
                      REQUIRE(handle.get().type == msgpack::type::object_type::EXT);
                      REQUIRE(handle.get().via.ext.type() == extensionCase.type);
                      REQUIRE(handle.get().via.ext.size == extensionCase.length);
                      REQUIRE(isEqual(std::string(handle.get().via.ext.data(),
                                                  handle.get().via.ext.size),
                                      payload));
                  });
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Timestamps use the 32, 64 and 96 bit layouts of extension type minus 1",
                 "[ApiMessagePackFormat][testTimestamps]")
{
    // list one case per layout and the boundaries between them
    static const std::vector<TimestampCase> timestampCases = {
        {0, 0, "D6 FF 00 00 00 00", "timestamp_32_zero"},
        {4294967295, 0, "D6 FF FF FF FF FF", "timestamp_32_maximum"},
        {0, 1, "D7 FF 00 00 00 04 00 00 00 00", "timestamp_64_one_nanosecond"},
        {4294967296, 0, "D7 FF 00 00 00 01 00 00 00 00", "timestamp_64_seconds_2_32"},
        {17179869183, 999999999, "D7 FF EE 6B 27 FF FF FF FF FF", "timestamp_64_maximum"},
        {17179869184, 0, "C7 0C FF 00 00 00 00 00 00 00 04 00 00 00 00", "timestamp_96_seconds_2_34"},
        {-1, 500000000, "C7 0C FF 1D CD 65 00 FF FF FF FF FF FF FF FF", "timestamp_96_before_1970"},
    };
    std::for_each(
        timestampCases.cbegin(), timestampCases.cend(), [this](const TimestampCase &timestampCase) {
            CAPTURE(timestampCase.seconds, timestampCase.nanoseconds, timestampCase.expectedHex);

            // pack the time as a timespec, which takes the shortest layout
            timespec time;
            time.tv_sec = static_cast<time_t>(timestampCase.seconds);
            time.tv_nsec = static_cast<decltype(time.tv_nsec)>(timestampCase.nanoseconds);
            msgpack::pack(buffer, time);
            REQUIRE(takePackedHex() == timestampCase.expectedHex);

            // check that the golden file has the same bytes
            REQUIRE(getHex(readGoldenFile(timestampCase.goldenName)) == timestampCase.expectedHex);

            // unpack the golden file as extension -1 and as a timespec
            const msgpack::object_handle handle = unpackGoldenFile(timestampCase.goldenName);
            REQUIRE(handle.get().type == msgpack::type::object_type::EXT);
            REQUIRE(handle.get().via.ext.type() == static_cast<int8_t>(-1));
            const timespec unpackedTime = handle.get().as<timespec>();
            REQUIRE(static_cast<int64_t>(unpackedTime.tv_sec) == timestampCase.seconds);
            REQUIRE(static_cast<int64_t>(unpackedTime.tv_nsec) == timestampCase.nanoseconds);
        });
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Timestamps at the largest and smallest second need the 96 bit layout",
                 "[ApiMessagePackFormat][testTimestampLimits]")
{
    // unpack the largest and smallest 96 bit timestamps
    const msgpack::object_handle maximumHandle = unpackGoldenFile("timestamp_96_maximum");
    REQUIRE(maximumHandle.get().via.ext.size == static_cast<uint32_t>(12));
    const timespec maximumTime = maximumHandle.get().as<timespec>();
    REQUIRE(static_cast<int64_t>(maximumTime.tv_sec) == std::numeric_limits<int64_t>::max());
    REQUIRE(static_cast<int64_t>(maximumTime.tv_nsec) == static_cast<int64_t>(999999999));
    const msgpack::object_handle minimumHandle = unpackGoldenFile("timestamp_96_minimum");
    const timespec minimumTime = minimumHandle.get().as<timespec>();
    REQUIRE(static_cast<int64_t>(minimumTime.tv_sec) == std::numeric_limits<int64_t>::min());
    REQUIRE(static_cast<int64_t>(minimumTime.tv_nsec) == static_cast<int64_t>(0));

    // pack them again
    msgpack::pack(buffer, maximumTime);
    REQUIRE(isEqual(takePackedBytes(), readGoldenFile("timestamp_96_maximum")));
    msgpack::pack(buffer, minimumTime);
    REQUIRE(isEqual(takePackedBytes(), readGoldenFile("timestamp_96_minimum")));

    // the 64 bit layout splits 30 bits of nanoseconds and 34 bits of seconds
    const msgpack::object_handle mixedHandle = unpackGoldenFile(
        "timestamp_64_32bit_seconds_and_nanoseconds");
    const timespec mixedTime = mixedHandle.get().as<timespec>();
    REQUIRE(static_cast<int64_t>(mixedTime.tv_sec) == static_cast<int64_t>(1700000000));
    REQUIRE(static_cast<int64_t>(mixedTime.tv_nsec) == static_cast<int64_t>(123456789));
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "A system clock time point packs as a timestamp",
                 "[ApiMessagePackFormat][testTimePoint]")
{
    // pack the first second of 2020, which fits the 32 bit layout
    const std::chrono::system_clock::time_point newYear(std::chrono::seconds(1577836800));
    msgpack::pack(buffer, newYear);
    REQUIRE(takePackedHex() == "D6 FF 5E 0B E1 00");

    // pack a time with nanoseconds, which needs the 64 bit layout
    const std::chrono::system_clock::time_point withNanoseconds(std::chrono::seconds(1577836800)
                                                                + std::chrono::nanoseconds(1));
    msgpack::pack(buffer, withNanoseconds);
    REQUIRE(takePackedHex() == "D7 FF 00 00 00 04 5E 0B E1 00");
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "A decoder must reject a timestamp of another length or with too many nanoseconds",
                 "[ApiMessagePackFormat][testInvalidTimestamps]")
{
    // an extension of length 5 is no timestamp
    const msgpack::object_handle lengthHandle = unpackGoldenFile("invalid_timestamp_length_5");
    REQUIRE(lengthHandle.get().type == msgpack::type::object_type::EXT);
    REQUIRE_THROWS_AS(lengthHandle.get().as<timespec>(), msgpack::type_error);

    // msgpack-c does not check the nanoseconds, the netcom reader does
    const msgpack::object_handle nanosecondHandle = unpackGoldenFile(
        "invalid_timestamp_nanoseconds");
    REQUIRE(nanosecondHandle.get().type == msgpack::type::object_type::EXT);
    const timespec invalidTime = nanosecondHandle.get().as<timespec>();
    REQUIRE(static_cast<int64_t>(invalidTime.tv_nsec) == static_cast<int64_t>(1000000000));

    // an extension of another type is no timestamp
    const msgpack::object_handle typeHandle = unpackHex("D6 01 00 00 00 00");
    REQUIRE_THROWS_AS(typeHandle.get().as<timespec>(), msgpack::type_error);
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Arrays use fixarray, array 16 and array 32 by their element count",
                 "[ApiMessagePackFormat][testArrays]")
{
    // list the counts around every boundary
    static const std::vector<LengthCase> lengthCases = {
        {0, "90", "array_empty"},
        {1, "91", "array_fix_1"},
        {15, "9F", "array_fix_15"},
        {16, "DC 00 10", "array_array16_16"},
        {65535, "DC FF FF", "array_array16_65535"},
        {65536, "DD 00 01 00 00", "array_array32_65536"},
    };
    std::for_each(lengthCases.cbegin(), lengthCases.cend(), [this](const LengthCase &lengthCase) {
        CAPTURE(lengthCase.length, lengthCase.headerHex);

        // write only the header
        msgpack::packer<msgpack::sbuffer> packer(buffer);
        packer.pack_array(static_cast<uint32_t>(lengthCase.length));
        REQUIRE(takePackedHex() == lengthCase.headerHex);

        // read the golden file and unpack it
        const std::string golden = readGoldenFile(lengthCase.goldenName);
        REQUIRE(getHex(golden.substr(0, getBytes(lengthCase.headerHex).size()))
                == lengthCase.headerHex);
        const msgpack::object_handle handle = unpackGoldenFile(lengthCase.goldenName);
        REQUIRE(handle.get().type == msgpack::type::object_type::ARRAY);
        REQUIRE(handle.get().via.array.size == lengthCase.length);
    });

    // unpack arrays of different element types
    const msgpack::object_handle mixedHandle = unpackGoldenFile("array_mixed");
    REQUIRE(mixedHandle.get().via.array.size == static_cast<uint32_t>(10));
    REQUIRE(mixedHandle.get().via.array.ptr[0].type == msgpack::type::object_type::POSITIVE_INTEGER);
    REQUIRE(mixedHandle.get().via.array.ptr[1].type == msgpack::type::object_type::NEGATIVE_INTEGER);
    REQUIRE(mixedHandle.get().via.array.ptr[2].type == msgpack::type::object_type::FLOAT64);
    REQUIRE(mixedHandle.get().via.array.ptr[3].type == msgpack::type::object_type::STR);
    REQUIRE(mixedHandle.get().via.array.ptr[4].type == msgpack::type::object_type::BIN);
    REQUIRE(mixedHandle.get().via.array.ptr[5].type == msgpack::type::object_type::NIL);
    REQUIRE(mixedHandle.get().via.array.ptr[6].type == msgpack::type::object_type::BOOLEAN);
    REQUIRE(mixedHandle.get().via.array.ptr[8].type == msgpack::type::object_type::ARRAY);
    REQUIRE(mixedHandle.get().via.array.ptr[9].type == msgpack::type::object_type::MAP);

    // unpack nested arrays
    const msgpack::object_handle nestedHandle = unpackGoldenFile("array_nested");
    REQUIRE(nestedHandle.get().via.array.size == static_cast<uint32_t>(3));
    REQUIRE(nestedHandle.get().via.array.ptr[0].via.array.size == static_cast<uint32_t>(0));
    REQUIRE(nestedHandle.get().via.array.ptr[1].via.array.ptr[0].via.array.size
            == static_cast<uint32_t>(0));
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Maps use fixmap, map 16 and map 32 by their pair count",
                 "[ApiMessagePackFormat][testMaps]")
{
    // list the counts around every boundary
    static const std::vector<LengthCase> lengthCases = {
        {0, "80", "map_empty"},
        {1, "81", "map_fix_1"},
        {15, "8F", "map_fix_15"},
        {16, "DE 00 10", "map_map16_16"},
        {65535, "DE FF FF", "map_map16_65535"},
        {65536, "DF 00 01 00 00", "map_map32_65536"},
    };
    std::for_each(lengthCases.cbegin(), lengthCases.cend(), [this](const LengthCase &lengthCase) {
        CAPTURE(lengthCase.length, lengthCase.headerHex);

        // write only the header
        msgpack::packer<msgpack::sbuffer> packer(buffer);
        packer.pack_map(static_cast<uint32_t>(lengthCase.length));
        REQUIRE(takePackedHex() == lengthCase.headerHex);

        // read the golden file and unpack it
        const std::string golden = readGoldenFile(lengthCase.goldenName);
        REQUIRE(getHex(golden.substr(0, getBytes(lengthCase.headerHex).size()))
                == lengthCase.headerHex);
        const msgpack::object_handle handle = unpackGoldenFile(lengthCase.goldenName);
        REQUIRE(handle.get().type == msgpack::type::object_type::MAP);
        REQUIRE(handle.get().via.map.size == lengthCase.length);
    });

    // check the map of the lecture, the bytes are the worked example of the first-byte table
    REQUIRE(getHex(readGoldenFile("map_mixed"))
            == "82 A1 61 01 A1 62 93 01 CB 40 04 00 00 00 00 00 00 C0");
    const msgpack::object_handle mixedHandle = unpackGoldenFile("map_mixed");
    REQUIRE(mixedHandle.get().via.map.size == static_cast<uint32_t>(2));
    REQUIRE(mixedHandle.get().via.map.ptr[1].val.via.array.size == static_cast<uint32_t>(3));
    REQUIRE(mixedHandle.get().via.map.ptr[1].val.via.array.ptr[2].is_nil());
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Map keys may have any type and keep their order and duplicates",
                 "[ApiMessagePackFormat][testMapKeys]")
{
    // unpack a map with integer keys, a decoder must not assume text keys
    const msgpack::object_handle integerHandle = unpackGoldenFile("map_integer_keys");
    REQUIRE(integerHandle.get().via.map.size == static_cast<uint32_t>(3));
    REQUIRE(integerHandle.get().via.map.ptr[0].key.type
            == msgpack::type::object_type::POSITIVE_INTEGER);
    REQUIRE(integerHandle.get().via.map.ptr[2].key.type
            == msgpack::type::object_type::NEGATIVE_INTEGER);
    REQUIRE(integerHandle.get().via.map.ptr[2].val.as<std::string>() == "minus one");

    // unpack a map with a duplicate key, both pairs stay in the object in wire order
    const msgpack::object_handle duplicateHandle = unpackGoldenFile("map_duplicate_keys");
    REQUIRE(duplicateHandle.get().via.map.size == static_cast<uint32_t>(2));
    REQUIRE(duplicateHandle.get().via.map.ptr[0].key.as<std::string>() == "a");
    REQUIRE(duplicateHandle.get().via.map.ptr[1].key.as<std::string>() == "a");
    REQUIRE(duplicateHandle.get().via.map.ptr[0].val.as<int>() == 1);
    REQUIRE(duplicateHandle.get().via.map.ptr[1].val.as<int>() == 2);

    // converting such a map to std::map keeps the last value
    const std::map<std::string, int> converted = duplicateHandle.get()
                                                     .as<std::map<std::string, int>>();
    REQUIRE(converted.size() == static_cast<size_t>(1));
    REQUIRE(converted.at("a") == 2);

    // unpack nested maps
    const msgpack::object_handle nestedHandle = unpackGoldenFile("map_nested");
    REQUIRE(
        nestedHandle.get().via.map.ptr[0].val.via.map.ptr[0].val.via.map.ptr[0].val.via.array.size
        == static_cast<uint32_t>(3));
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "A std::map has a fixed byte order and a std::unordered_map has none",
                 "[ApiMessagePackFormat][testMapOrder]")
{
    // pack a std::map, its keys come out sorted
    const std::map<std::string, int> sortedMap = {{"b", 2}, {"a", 1}};
    msgpack::pack(buffer, sortedMap);
    REQUIRE(takePackedHex() == "82 A1 61 01 A1 62 02");

    // pack the same content twice with different bucket counts
    std::unordered_map<std::string, int> firstMap;
    firstMap.reserve(2);
    std::unordered_map<std::string, int> secondMap;
    secondMap.reserve(1000);
    static const std::vector<std::string> keys
        = {"alpha", "beta", "gamma", "delta", "epsilon", "zeta"};
    int value = 0;
    std::for_each(keys.cbegin(),
                  keys.cend(),
                  [&firstMap, &secondMap, &value](const std::string &key) {
                      firstMap.emplace(key, value);
                      secondMap.emplace(key, value);
                      ++value;
                  });
    msgpack::pack(buffer, firstMap);
    const std::string firstBytes = takePackedBytes();
    msgpack::pack(buffer, secondMap);
    const std::string secondBytes = takePackedBytes();

    // both have the same size and decode to the same content, but their bytes may differ
    CAPTURE(getHex(firstBytes), getHex(secondBytes));
    REQUIRE(firstBytes.size() == secondBytes.size());
    const msgpack::object_handle firstHandle = msgpack::unpack(firstBytes.data(), firstBytes.size());
    const msgpack::object_handle secondHandle = msgpack::unpack(secondBytes.data(),
                                                                secondBytes.size());
    const std::map<std::string, int> firstContent = firstHandle.get()
                                                        .as<std::map<std::string, int>>();
    const std::map<std::string, int> secondContent = secondHandle.get()
                                                         .as<std::map<std::string, int>>();
    REQUIRE(firstContent == secondContent);
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Byte 0xC1 and every truncated message are refused",
                 "[ApiMessagePackFormat][testReservedByteAndTruncation]")
{
    // the reserved byte is a parse error
    const std::string reserved = readGoldenFile("invalid_0xc1");
    REQUIRE(getHex(reserved) == "C1");
    REQUIRE_THROWS_AS(msgpack::unpack(reserved.data(), reserved.size()), msgpack::parse_error);

    // the reserved byte inside an array is a parse error too
    const std::string insideArray = getBytes("92 01 C1");
    REQUIRE_THROWS_AS(msgpack::unpack(insideArray.data(), insideArray.size()), msgpack::parse_error);

    // an empty input is an incomplete message
    const std::string empty = readGoldenFile("invalid_empty");
    REQUIRE(empty.empty());
    REQUIRE_THROWS_AS(msgpack::unpack(empty.data(), empty.size()), msgpack::insufficient_bytes);

    // every truncated golden file lacks bytes
    static const std::vector<std::string> truncatedNames = getNames(
        "invalid_truncated_array invalid_truncated_ext invalid_truncated_map "
        "invalid_truncated_str8 invalid_truncated_uint32");
    std::for_each(truncatedNames.cbegin(), truncatedNames.cend(), [](const std::string &name) {
        CAPTURE(name);
        const std::string bytes = readGoldenFile(name);
        REQUIRE_FALSE(bytes.empty());
        REQUIRE_THROWS_AS(msgpack::unpack(bytes.data(), bytes.size()), msgpack::insufficient_bytes);
    });
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Every proper prefix of a valid message is incomplete",
                 "[ApiMessagePackFormat][testTruncationAtEveryOffset]")
{
    // cut a map, an array, a timestamp and a text at every offset
    static const std::vector<std::string> names = getNames(
        "map_mixed array_mixed timestamp_96_before_1970 str_utf8 map_nested");
    std::for_each(names.cbegin(), names.cend(), [this](const std::string &name) {
        const std::string bytes = readGoldenFile(name);
        REQUIRE_FALSE(bytes.empty());
        for (size_t length = 0; length < bytes.size(); ++length) {
            CAPTURE(name, length);
            REQUIRE_THROWS_AS(msgpack::unpack(bytes.data(), length), msgpack::insufficient_bytes);
        }

        // the whole message is complete and packs to the same bytes
        const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());
        msgpack::pack(buffer, handle.get());
        REQUIRE(isEqual(takePackedBytes(), bytes));
    });
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Bytes after the first object are not part of it",
                 "[ApiMessagePackFormat][testTrailingBytes]")
{
    // unpack two nil objects from one input, the offset says where the first ends
    const std::string bytes = readGoldenFile("invalid_trailing_bytes");
    REQUIRE(getHex(bytes) == "C0 C0");
    size_t offset = 0;
    const msgpack::object_handle firstHandle = msgpack::unpack(bytes.data(), bytes.size(), offset);
    REQUIRE(firstHandle.get().is_nil());
    REQUIRE(offset == static_cast<size_t>(1));
    REQUIRE(offset < bytes.size());

    // continue behind the first object
    const msgpack::object_handle secondHandle = msgpack::unpack(bytes.data(), bytes.size(), offset);
    REQUIRE(secondHandle.get().is_nil());
    REQUIRE(offset == bytes.size());

    // without an offset the second object is ignored silently
    const msgpack::object_handle ignoredHandle = msgpack::unpack(bytes.data(), bytes.size());
    REQUIRE(ignoredHandle.get().is_nil());
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "Every golden file in the shortest form unpacks and packs again to the same bytes",
                 "[ApiMessagePackFormat][testGoldenFilesRoundTrip]")
{
    // list every golden file that is written in the shortest form
    static const std::vector<std::string> names = getNames(
        "array_array16_16 array_array16_65535 array_array32_65536 array_empty "
        "array_fix_15 array_fix_1 array_mixed array_nested bin_bin16_256 bin_bin16_65535 "
        "bin_bin32_65536 bin_bin8_1 bin_bin8_255 bin_empty bool_false bool_true "
        "ext_ext16_256 ext_ext32_65536 ext_ext8_255 ext_ext8_3 ext_ext8_empty "
        "ext_fixext16 ext_fixext1 ext_fixext2 ext_fixext4 ext_fixext8 ext_type_127 "
        "ext_type_minus_128 float32_2_5 float32_infinity float32_nan float64_0_1 "
        "float64_1_5 float64_infinity float64_maximum float64_minus_infinity "
        "float64_minus_zero float64_nan int_fixint_0 int_fixint_127 int_fixint_minus_1 "
        "int_fixint_minus_32 int_int16_minus_129 int_int16_minus_32768 "
        "int_int32_minus_2147483648 int_int32_minus_32769 int_int64_min "
        "int_int64_minus_2147483649 int_int8_minus_128 int_int8_minus_33 int_uint16_256 "
        "int_uint16_65535 int_uint32_4294967295 int_uint32_65536 int_uint64_4294967296 "
        "int_uint64_max int_uint8_128 int_uint8_255 map_compact_schema map_duplicate_keys "
        "map_empty map_fix_15 map_fix_1 map_integer_keys map_map16_16 map_map16_65535 "
        "map_map32_65536 map_mixed map_nested nil str_empty str_fixstr_1 str_fixstr_31 "
        "str_str16_256 str_str16_65535 str_str32_65536 str_str8_255 str_str8_32 str_utf8 "
        "timestamp_32_maximum timestamp_32_zero "
        "timestamp_64_32bit_seconds_and_nanoseconds timestamp_64_maximum "
        "timestamp_64_one_nanosecond timestamp_64_seconds_2_32 timestamp_96_before_1970 "
        "timestamp_96_maximum timestamp_96_minimum timestamp_96_seconds_2_34");
    std::for_each(names.cbegin(), names.cend(), [this](const std::string &name) {
        CAPTURE(name);

        // unpack the file and pack the object again
        const std::string bytes = readGoldenFile(name);
        REQUIRE_FALSE(bytes.empty());
        const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());
        msgpack::pack(buffer, handle.get());
        REQUIRE(isEqual(takePackedBytes(), bytes));
    });
}

TEST_CASE_METHOD(TestApiMessagePackFormat,
                 "A decoder accepts the wider forms but the packer never writes them",
                 "[ApiMessagePackFormat][testWideFormsAreNotWritten]")
{
    // unpack the wide forms and pack their values again
    static const std::vector<std::string> names = getNames(
        "int_wide_5_uint8 int_wide_5_uint16 int_wide_5_uint32 int_wide_5_uint64 "
        "int_wide_5_int8 int_wide_5_int16 int_wide_5_int32 int_wide_5_int64 "
        "str_wide_str16_3 str_wide_str32_3");
    std::for_each(names.cbegin(), names.cend(), [this](const std::string &name) {
        CAPTURE(name);
        const std::string bytes = readGoldenFile(name);
        REQUIRE_FALSE(bytes.empty());
        const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());
        msgpack::pack(buffer, handle.get());
        const std::string packedBytes = takePackedBytes();
        REQUIRE(packedBytes.size() < bytes.size());
    });
}
