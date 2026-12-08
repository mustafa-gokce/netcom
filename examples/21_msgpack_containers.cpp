#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include <msgpack.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Utils.h"

/*
 * Print the label, the first bytes and the size of the buffer, compare them with the specification and clear it.
 */
void printPacked(const std::string &label,
                 msgpack::sbuffer &buffer,
                 const std::string &expectedHex,
                 size_t expectedSize,
                 size_t &mismatchCount);

/*
 * Print whether the parser refuses the bytes, and count a mismatch when it accepts them.
 */
void printRefused(const std::string &label, const std::string &bytes, size_t &mismatchCount);

/*
 * Get the label padded with spaces to the width of the label column.
 */
[[nodiscard]] std::string getPaddedLabel(const std::string &label);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_21_msgpack_containers", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // pack every value into one buffer, print its first bytes and compare them with the specification
    size_t mismatchCount = 0;
    msgpack::sbuffer buffer;

    // a string has its length in the first byte up to 31 bytes and in a header of 2, 3 or 5 bytes above
    msgpack::pack(buffer, std::string());
    printPacked("str \"\"", buffer, "A0", 1, mismatchCount);
    msgpack::pack(buffer, std::string("a"));
    printPacked("str \"a\"", buffer, "A1 61", 2, mismatchCount);
    msgpack::pack(buffer, std::string(31, 'x'));
    printPacked("str of 31 bytes", buffer, "BF 78 78", 32, mismatchCount);
    msgpack::pack(buffer, std::string(32, 'x'));
    printPacked("str of 32 bytes", buffer, "D9 20 78", 34, mismatchCount);
    msgpack::pack(buffer, std::string(255, 'x'));
    printPacked("str of 255 bytes", buffer, "D9 FF 78", 257, mismatchCount);
    msgpack::pack(buffer, std::string(256, 'x'));
    printPacked("str of 256 bytes", buffer, "DA 01 00 78", 259, mismatchCount);
    msgpack::pack(buffer, std::string(65536, 'x'));
    printPacked("str of 65536 bytes", buffer, "DB 00 01 00 00 78", 65541, mismatchCount);
    msgpack::pack(buffer, std::string("\xC3\xA4"));
    printPacked("str a-umlaut (UTF-8)", buffer, "A2 C3 A4", 3, mismatchCount);

    // a binary has no fix form, the smallest header is two bytes
    msgpack::pack(buffer, std::vector<char>());
    printPacked("bin empty", buffer, "C4 00", 2, mismatchCount);
    msgpack::pack(buffer, std::vector<char>(3, 1));
    printPacked("bin of 3 bytes", buffer, "C4 03 01 01 01", 5, mismatchCount);
    msgpack::pack(buffer, std::vector<char>(255, 1));
    printPacked("bin of 255 bytes", buffer, "C4 FF 01", 257, mismatchCount);
    msgpack::pack(buffer, std::vector<char>(256, 1));
    printPacked("bin of 256 bytes", buffer, "C5 01 00 01", 259, mismatchCount);
    msgpack::pack(buffer, std::vector<char>(65536, 1));
    printPacked("bin of 65536 bytes", buffer, "C6 00 01 00 00 01", 65541, mismatchCount);

    // an extension is a type byte and a payload, the sizes 1, 2, 4, 8 and 16 have their own header
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_ext(1, 5);
    packer.pack_ext_body("A", 1);
    printPacked("ext 5, 1 byte", buffer, "D4 05 41", 3, mismatchCount);
    packer.pack_ext(3, 5);
    packer.pack_ext_body("ABC", 3);
    printPacked("ext 5, 3 bytes", buffer, "C7 03 05 41 42 43", 6, mismatchCount);
    packer.pack_ext(16, -1);
    packer.pack_ext_body("0123456789ABCDEF", 16);
    printPacked("ext -1, 16 bytes", buffer, "D8 FF 30 31", 18, mismatchCount);

    // a timestamp is the extension -1, its layout depends on the value
    timespec time = timespec();
    time.tv_sec = 1;
    time.tv_nsec = 0;
    msgpack::pack(buffer, time);
    printPacked("timestamp 1 s", buffer, "D6 FF 00 00 00 01", 6, mismatchCount);
    time.tv_nsec = 1;
    msgpack::pack(buffer, time);
    printPacked("timestamp 1 s 1 ns", buffer, "D7 FF 00 00 00 04 00 00 00 01", 10, mismatchCount);
    time.tv_sec = -1;
    time.tv_nsec = 0;
    msgpack::pack(buffer, time);
    printPacked("timestamp -1 s", buffer, "C7 0C FF 00 00 00 00 FF FF FF FF FF", 15, mismatchCount);

    // an array has its count in the first byte up to 15 elements and in a header of 3 or 5 bytes above
    msgpack::pack(buffer, std::vector<int32_t>());
    printPacked("array empty", buffer, "90", 1, mismatchCount);
    msgpack::pack(buffer, std::make_tuple(1, 2.5, std::string("x")));
    printPacked("array [1, 2.5, \"x\"]",
                buffer,
                "93 01 CB 40 04 00 00 00 00 00 00 A1",
                13,
                mismatchCount);
    msgpack::pack(buffer, std::vector<int32_t>(15, 7));
    printPacked("array of 15", buffer, "9F 07 07", 16, mismatchCount);
    msgpack::pack(buffer, std::vector<int32_t>(16, 7));
    printPacked("array of 16", buffer, "DC 00 10 07 07", 19, mismatchCount);

    // a map is the count of pairs and then key, value, key, value, std::map writes the keys in order
    std::map<std::string, int32_t> map;
    map.emplace("b", 2);
    map.emplace("a", 1);
    msgpack::pack(buffer, map);
    printPacked("map {a:1, b:2}", buffer, "82 A1 61 01 A1 62 02", 7, mismatchCount);
    static constexpr uint32_t largePairCount = 16;
    std::map<uint32_t, uint32_t> largeMap;
    for (uint32_t key = 0; key < largePairCount; ++key) {
        largeMap.emplace(key, key);
    }
    msgpack::pack(buffer, largeMap);
    printPacked("map of 16 pairs", buffer, "DE 00 10 00 00 01 01", 35, mismatchCount);

    // never used byte 0xC1 and a truncated array are no values, the parser refuses them
    printRefused("byte C1", std::string("\xC1", 1), mismatchCount);
    printRefused("truncated 92 01", std::string("\x92\x01", 2), mismatchCount);

    // every value must have the bytes of the specification
    if (mismatchCount != 0) {
        Utils::logWarning("Some values differ from the specification");
        return 1;
    }

    // report that every value matched
    Utils::printLine("every value has the bytes of the specification");

    // example finished successfully
    return 0;
}

void printPacked(const std::string &label,
                 msgpack::sbuffer &buffer,
                 const std::string &expectedHex,
                 const size_t expectedSize,
                 size_t &mismatchCount)
{
    using namespace netcom;

    // print the first bytes only, a long value would fill the screen
    static constexpr size_t shownSize = 12;
    const size_t byteCount = std::min(buffer.size(), shownSize);
    const std::string hexText = Utils::getHexText(reinterpret_cast<const uint8_t *>(buffer.data()),
                                                  byteCount);
    const std::string more = buffer.size() > shownSize ? " ..." : "";
    Utils::printLine(getPaddedLabel(label) + hexText + more + "  size "
                     + std::to_string(buffer.size()));

    // count a difference to the specification
    if (hexText.compare(0, expectedHex.size(), expectedHex) != 0 || buffer.size() != expectedSize) {
        // warn the user
        const std::string warningMessage = "Bytes of " + label + " differ, expected " + expectedHex
                                           + " and " + std::to_string(expectedSize) + " bytes";
        Utils::logWarning(warningMessage);
        ++mismatchCount;
    }

    // empty the buffer for the next value
    buffer.clear();
}

void printRefused(const std::string &label, const std::string &bytes, size_t &mismatchCount)
{
    using namespace netcom;

    // parse the bytes without building an object
    msgpack::null_visitor visitor;
    const bool refused = !msgpack::parse(bytes.data(), bytes.size(), visitor);
    Utils::printLine(getPaddedLabel(label) + (refused ? "refused" : "accepted"));

    // count a value that the parser accepted
    if (!refused) {
        // warn the user
        const std::string warningMessage = "The parser accepted " + label;
        Utils::logWarning(warningMessage);
        ++mismatchCount;
    }
}

std::string getPaddedLabel(const std::string &label)
{
    // expose the label with the spaces that fill its column
    static constexpr size_t labelWidth = 22;
    return label + std::string(labelWidth - std::min(label.size(), labelWidth), ' ');
}
