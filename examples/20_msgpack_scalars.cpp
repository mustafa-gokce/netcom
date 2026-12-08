#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>

#include <msgpack.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Utils.h"

/*
 * Print the label and the bytes of the buffer as hex, compare them with the expected bytes and empty the buffer.
 */
void printPacked(const std::string &label,
                 msgpack::sbuffer &buffer,
                 const std::string &expectedHex,
                 size_t &mismatchCount);

/*
 * Print the label, the bytes and the integer that they decode to, and compare it with the expected value.
 */
void printDecoded(const std::string &label,
                  const std::string &bytes,
                  int64_t expectedValue,
                  size_t &mismatchCount);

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
    CommandLine::CommandLine commandLine("netcom_example_20_msgpack_scalars", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // pack every value into one buffer, print its bytes and compare them with the specification
    size_t mismatchCount = 0;
    msgpack::sbuffer buffer;

    // nil and the two booleans are one byte each
    msgpack::pack(buffer, msgpack::type::nil_t());
    printPacked("nil", buffer, "C0", mismatchCount);
    msgpack::pack(buffer, false);
    printPacked("false", buffer, "C2", mismatchCount);
    msgpack::pack(buffer, true);
    printPacked("true", buffer, "C3", mismatchCount);

    // small integers are their own byte, 0 to 127 as positive fixint and -1 to -32 as negative fixint
    msgpack::pack(buffer, 0);
    printPacked("0", buffer, "00", mismatchCount);
    msgpack::pack(buffer, 5);
    printPacked("5", buffer, "05", mismatchCount);
    msgpack::pack(buffer, 127);
    printPacked("127", buffer, "7F", mismatchCount);
    msgpack::pack(buffer, -1);
    printPacked("-1", buffer, "FF", mismatchCount);
    msgpack::pack(buffer, -32);
    printPacked("-32", buffer, "E0", mismatchCount);

    // positive integers take the shortest unsigned form
    msgpack::pack(buffer, 128);
    printPacked("128", buffer, "CC 80", mismatchCount);
    msgpack::pack(buffer, 255);
    printPacked("255", buffer, "CC FF", mismatchCount);
    msgpack::pack(buffer, 256);
    printPacked("256", buffer, "CD 01 00", mismatchCount);
    msgpack::pack(buffer, 65535);
    printPacked("65535", buffer, "CD FF FF", mismatchCount);
    msgpack::pack(buffer, 65536);
    printPacked("65536", buffer, "CE 00 01 00 00", mismatchCount);
    msgpack::pack(buffer, static_cast<uint64_t>(4294967295));
    printPacked("4294967295", buffer, "CE FF FF FF FF", mismatchCount);
    msgpack::pack(buffer, static_cast<uint64_t>(4294967296));
    printPacked("4294967296", buffer, "CF 00 00 00 01 00 00 00 00", mismatchCount);
    msgpack::pack(buffer, std::numeric_limits<uint64_t>::max());
    printPacked("2^64-1", buffer, "CF FF FF FF FF FF FF FF FF", mismatchCount);

    // negative integers below -32 take the shortest signed form
    msgpack::pack(buffer, -33);
    printPacked("-33", buffer, "D0 DF", mismatchCount);
    msgpack::pack(buffer, -128);
    printPacked("-128", buffer, "D0 80", mismatchCount);
    msgpack::pack(buffer, -129);
    printPacked("-129", buffer, "D1 FF 7F", mismatchCount);
    msgpack::pack(buffer, -32769);
    printPacked("-32769", buffer, "D2 FF FF 7F FF", mismatchCount);
    msgpack::pack(buffer, std::numeric_limits<int64_t>::min());
    printPacked("-2^63", buffer, "D3 80 00 00 00 00 00 00 00", mismatchCount);

    // a decoder accepts every width, another encoder may write 5 in a wider form
    printDecoded("5 as fixint", std::string("\x05", 1), 5, mismatchCount);
    printDecoded("5 as uint 8", std::string("\xCC\x05", 2), 5, mismatchCount);
    printDecoded("5 as int 64",
                 std::string("\xD3\x00\x00\x00\x00\x00\x00\x00\x05", 9),
                 5,
                 mismatchCount);

    // a float is four bytes and a double is eight bytes
    msgpack::pack(buffer, 2.5F);
    printPacked("2.5F", buffer, "CA 40 20 00 00", mismatchCount);
    msgpack::pack(buffer, 1.5);
    printPacked("1.5", buffer, "CB 3F F8 00 00 00 00 00 00", mismatchCount);
    msgpack::pack(buffer, 0.1);
    printPacked("0.1", buffer, "CB 3F B9 99 99 99 99 99 9A", mismatchCount);
    msgpack::pack(buffer, std::numeric_limits<double>::infinity());
    printPacked("infinity", buffer, "CB 7F F0 00 00 00 00 00 00", mismatchCount);
    msgpack::pack(buffer, std::numeric_limits<double>::quiet_NaN());
    printPacked("NaN", buffer, "CB 7F F8 00 00 00 00 00 00", mismatchCount);
    msgpack::pack(buffer, -0.0);
    printPacked("-0.0", buffer, "CB 80 00 00 00 00 00 00 00", mismatchCount);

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
                 size_t &mismatchCount)
{
    using namespace netcom;

    // print the label and the bytes of the buffer as upper case hex text
    const std::string hexText = Utils::getHexText(reinterpret_cast<const uint8_t *>(buffer.data()),
                                                  buffer.size());
    Utils::printLine(getPaddedLabel(label) + hexText);

    // count a difference to the bytes of the specification
    if (hexText != expectedHex) {
        // warn the user
        const std::string warningMessage = "Bytes of " + label + " differ, expected " + expectedHex;
        Utils::logWarning(warningMessage);
        ++mismatchCount;
    }

    // empty the buffer for the next value
    buffer.clear();
}

void printDecoded(const std::string &label,
                  const std::string &bytes,
                  const int64_t expectedValue,
                  size_t &mismatchCount)
{
    using namespace netcom;

    // decode the bytes and print them with the value
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());
    const int64_t value = handle.get().as<int64_t>();
    Utils::printLine(
        getPaddedLabel(label)
        + Utils::getHexText(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size()) + " -> "
        + std::to_string(value));

    // count a difference to the expected value
    if (value != expectedValue) {
        // warn the user
        const std::string warningMessage = "Value of " + label + " differs, expected "
                                           + std::to_string(expectedValue);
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
