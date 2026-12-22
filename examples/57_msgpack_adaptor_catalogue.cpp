#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <string>
#include <unordered_set>
#include <variant>
#include <vector>

#define MSGPACK_USE_STD_VARIANT_ADAPTOR
#include <msgpack.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Utils.h"

/*
 * Get the bytes of the buffer as upper case hex text and clear the buffer.
 */
[[nodiscard]] std::string takePackedHex(msgpack::sbuffer &buffer);

/*
 * Print a PASS or FAIL line with the adaptor, its bytes and count a failure.
 */
void printCheck(const std::string &adaptor,
                const std::string &hexText,
                const std::string &expectedHexText,
                size_t &mismatchCount);

/*
 * Pack the C arrays, the char pointer and the std::array of the byte types.
 */
void runArrayStep(size_t &mismatchCount);

/*
 * Pack one std::byte, a vector of int8_t and a vector of bool.
 */
void runScalarStep(size_t &mismatchCount);

/*
 * Pack the helper types of msgpack::type and the structs of the base macros.
 */
void runHelperStep(size_t &mismatchCount);

/*
 * Pack the types whose bytes or sizes depend on the platform, and walk an object with range-for.
 */
void runPlatformStep(size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockLegacyHeader
{
    // the first field of a legacy device record, packed as the first element of the array
    int32_t a = 1;
    MSGPACK_DEFINE_ARRAY(a)
};

struct MockLegacyRecord : MockLegacyHeader
{
    // a record that packs its header with MSGPACK_BASE_ARRAY before its own field
    int32_t b = 2;
    MSGPACK_DEFINE_ARRAY(MSGPACK_BASE_ARRAY(MockLegacyHeader), b)
};

} // namespace

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_57_msgpack_adaptor_catalogue", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // every group of adaptors once
    size_t mismatchCount = 0;
    runArrayStep(mismatchCount);
    runScalarStep(mismatchCount);
    runHelperStep(mismatchCount);
    runPlatformStep(mismatchCount);

    // the wire of netcom keeps to fixed width integers, str, bin and its own codecs
    Utils::printLine("netcom's wire uses none of them: "
                     "the bytes of a wstring depend on the platform, "
                     "the define classes and the base macros "
                     "tie the bytes to a struct, "
                     "and its codecs are written by hand");

    // report the result
    if (mismatchCount != 0) {
        Utils::printLine("at least one adaptor gave other bytes");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("every adaptor gave its bytes");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

std::string takePackedHex(msgpack::sbuffer &buffer)
{
    using namespace netcom;

    // read the bytes, then start the next value on an empty buffer
    const std::string hexText = Utils::getHexText(reinterpret_cast<const uint8_t *>(buffer.data()),
                                                  buffer.size());
    buffer.clear();
    return hexText;
}

void printCheck(const std::string &adaptor,
                const std::string &hexText,
                const std::string &expectedHexText,
                size_t &mismatchCount)
{
    using namespace netcom;

    // print the line with the adaptor padded to its column
    static constexpr size_t adaptorWidth = 40;
    const std::string padding(adaptorWidth - std::min(adaptor.size(), adaptorWidth), ' ');
    const bool correct = hexText == expectedHexText;
    Utils::printLine(std::string(correct ? "PASS " : "FAIL ") + adaptor + padding + hexText);

    // count a failure
    if (!correct) {
        ++mismatchCount;
    }
}

void runArrayStep(size_t &mismatchCount)
{
    // an int array is an array, a char array a str up to the first NUL, an unsigned char array a bin
    static constexpr size_t integerCount = 3;
    static constexpr size_t nameSize = 4;
    static constexpr size_t shortNameSize = 8;
    static constexpr size_t keySize = 2;
    static constexpr size_t byteCount = 3;
    msgpack::sbuffer buffer;
    const int32_t integers[integerCount] = {1, 2, 3};
    msgpack::pack(buffer, integers);
    printCheck("int32_t[3] {1, 2, 3}", takePackedHex(buffer), "93 01 02 03", mismatchCount);
    const char name[nameSize] = "abc";
    msgpack::pack(buffer, name);
    printCheck("char[4] \"abc\"", takePackedHex(buffer), "A3 61 62 63", mismatchCount);
    const char shortName[shortNameSize] = "ab";
    msgpack::pack(buffer, shortName);
    printCheck("char[8] \"ab\"", takePackedHex(buffer), "A2 61 62", mismatchCount);
    const uint8_t key[keySize] = {1, 2};
    msgpack::pack(buffer, key);
    printCheck("uint8_t[2] {1, 2}", takePackedHex(buffer), "C4 02 01 02", mismatchCount);
    const std::byte bytes[byteCount] = {std::byte(1), std::byte(2), std::byte(255)};
    msgpack::pack(buffer, bytes);
    printCheck("std::byte[3] {1, 2, 255}", takePackedHex(buffer), "C4 03 01 02 FF", mismatchCount);

    // a char pointer is a str, the std::array of a byte type a bin
    const char *pointer = "hi";
    msgpack::pack(buffer, pointer);
    printCheck("const char * \"hi\"", takePackedHex(buffer), "A2 68 69", mismatchCount);
    const std::array<char, 2> characters = {{'a', 'b'}};
    msgpack::pack(buffer, characters);
    printCheck("std::array<char, 2> {a, b}", takePackedHex(buffer), "C4 02 61 62", mismatchCount);
    const std::array<uint8_t, 2> unsignedCharacters = {{5, 6}};
    msgpack::pack(buffer, unsignedCharacters);
    printCheck("std::array<uint8_t, 2> {5, 6}", takePackedHex(buffer), "C4 02 05 06", mismatchCount);
    const std::array<std::byte, 2> byteArray = {{std::byte(7), std::byte(8)}};
    msgpack::pack(buffer, byteArray);
    printCheck("std::array<std::byte, 2> {7, 8}",
               takePackedHex(buffer),
               "C4 02 07 08",
               mismatchCount);
}

void runScalarStep(size_t &mismatchCount)
{
    // one std::byte is an integer, a vector of int8_t an array, a vector of bool one byte per bool
    msgpack::sbuffer buffer;
    msgpack::pack(buffer, std::byte(200));
    printCheck("std::byte 200", takePackedHex(buffer), "CC C8", mismatchCount);
    const std::vector<int8_t> signedBytes = {1, -1};
    msgpack::pack(buffer, signedBytes);
    printCheck("std::vector<int8_t> {1, -1}", takePackedHex(buffer), "92 01 FF", mismatchCount);
    const std::vector<bool> flags = {true, false};
    msgpack::pack(buffer, flags);
    printCheck("std::vector<bool> {true, false}", takePackedHex(buffer), "92 C3 C2", mismatchCount);
}

void runHelperStep(size_t &mismatchCount)
{
    // an assoc_vector packs in insertion order
    msgpack::sbuffer buffer;
    msgpack::type::assoc_vector<std::string, int32_t> pairs;
    pairs.push_back(std::make_pair(std::string("b"), 2));
    pairs.push_back(std::make_pair(std::string("a"), 1));
    msgpack::pack(buffer, pairs);
    printCheck("assoc_vector b 2, a 1",
               takePackedHex(buffer),
               "82 A1 62 02 A1 61 01",
               mismatchCount);

    // the reference types pack what they point to
    const std::vector<int32_t> referenced = {1, 2};
    msgpack::pack(buffer, msgpack::type::make_array_ref(referenced));
    printCheck("array_ref of {1, 2}", takePackedHex(buffer), "92 01 02", mismatchCount);
    static constexpr uint32_t extensionSize = 3;
    const char extension[extensionSize] = {5, 'a', 'b'};
    msgpack::pack(buffer, msgpack::type::ext_ref(extension, extensionSize));
    printCheck("ext_ref type 5 \"ab\"", takePackedHex(buffer), "D5 05 61 62", mismatchCount);
    msgpack::pack(buffer, msgpack::type::raw_ref("ab", 2));
    printCheck("raw_ref \"ab\"", takePackedHex(buffer), "C4 02 61 62", mismatchCount);
    msgpack::pack(buffer, msgpack::type::v4raw_ref("ab", 2));
    printCheck("v4raw_ref \"ab\"", takePackedHex(buffer), "A2 61 62", mismatchCount);

    // the tuple of msgpack and the classes behind the define macros
    msgpack::pack(buffer, msgpack::type::make_tuple(1, std::string("a")));
    printCheck("type::make_tuple(1, \"a\")", takePackedHex(buffer), "92 01 A1 61", mismatchCount);
    int32_t first = 1;
    std::string second = "a";
    msgpack::pack(buffer, msgpack::type::make_define_array(first, second));
    printCheck("make_define_array(1, \"a\")", takePackedHex(buffer), "92 01 A1 61", mismatchCount);
    std::string firstKey = "x";
    std::string secondKey = "y";
    int32_t secondValue = 2;
    msgpack::pack(buffer, msgpack::type::make_define_map(firstKey, first, secondKey, secondValue));
    printCheck("make_define_map(\"x\", 1, \"y\", 2)",
               takePackedHex(buffer),
               "82 A1 78 01 A1 79 02",
               mismatchCount);

    // a record packs its header as the first element with MSGPACK_BASE_ARRAY
    msgpack::pack(buffer, MockLegacyRecord());
    printCheck("MSGPACK_BASE_ARRAY header {1}, b 2",
               takePackedHex(buffer),
               "92 91 01 02",
               mismatchCount);
}

void runPlatformStep(size_t &mismatchCount)
{
    using namespace netcom;

    // a wstring is an array of integers of the width of wchar_t
    msgpack::sbuffer buffer;
    msgpack::pack(buffer, std::wstring(L"ab"));
    printCheck("std::wstring L\"ab\"", takePackedHex(buffer), "92 61 62", mismatchCount);
    msgpack::pack(buffer, std::wstring(L"\U0001F600"));
    const std::string emojiHex = sizeof(wchar_t) == 4 ? "91 CE 00 01 F6 00"
                                                      : "92 CD D8 3D CD DE 00";
    printCheck("std::wstring U+1F600, wchar_t of " + std::to_string(sizeof(wchar_t)),
               takePackedHex(buffer),
               emojiHex,
               mismatchCount);

    // an unordered_multiset, a timespec and the nil alternative of a variant
    msgpack::pack(buffer, std::unordered_multiset<int32_t>{7});
    printCheck("std::unordered_multiset {7}", takePackedHex(buffer), "91 07", mismatchCount);
    timespec time = {};
    time.tv_sec = 1577836800;
    msgpack::pack(buffer, time);
    printCheck("timespec {1577836800, 0}",
               takePackedHex(buffer),
               "D6 FF 5E 0B E1 00",
               mismatchCount);
    const std::variant<msgpack::type::nil_t, int32_t> empty = msgpack::type::nil_t();
    msgpack::pack(buffer, empty);
    printCheck("std::variant<nil_t, int32_t> nil", takePackedHex(buffer), "92 00 C0", mismatchCount);

    // range-for walks the elements of an array object through msgpack::begin and end
    const std::string bytes("\x93\x01\x02\x03", 4);
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());
    uint64_t sum = 0;
    size_t otherCount = 0;
    for (const msgpack::object &element : handle.get().via.array) {
        if (element.type == msgpack::type::POSITIVE_INTEGER) {
            sum += element.via.u64;
        } else {
            ++otherCount;
        }
    }
    printCheck("range-for over [1, 2, 3], sum others",
               std::to_string(sum) + " " + std::to_string(otherCount),
               "6 0",
               mismatchCount);
}
