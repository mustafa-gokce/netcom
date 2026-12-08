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
     * Read a golden file.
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
