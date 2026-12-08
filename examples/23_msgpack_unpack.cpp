#include <cstddef>
#include <cstdint>
#include <new>
#include <sstream>
#include <string>

#include <msgpack.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Utils.h"

// NOTE: GCC names the address and the thread sanitizer in macros, Clang answers through __has_feature
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define NETCOM_EXAMPLE_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define NETCOM_EXAMPLE_SANITIZED 1
#else
#define NETCOM_EXAMPLE_SANITIZED 0
#endif
#else
#define NETCOM_EXAMPLE_SANITIZED 0
#endif

/*
 * Get the bytes of hex text such as "92 01 C0".
 */
[[nodiscard]] std::string getBytes(const std::string &hexText);

/*
 * Get the name of the exception that unpacking the bytes throws, "none" when it does not throw.
 */
[[nodiscard]] std::string getExceptionName(const std::string &bytes,
                                           const msgpack::unpack_limit &limit);

/*
 * Get the value of an object as a 32 bit integer, or the name of the exception that the conversion throws.
 */
[[nodiscard]] std::string getConversionName(const msgpack::object &object);

/*
 * Print a line of a step and count a mismatch with a warning when the result is wrong.
 */
void printResult(const std::string &line, bool correct, size_t &mismatchCount);

/*
 * Print the label and the object through the stream operator of msgpack.
 */
void printObject(const std::string &label, const msgpack::object &object);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_23_msgpack_unpack", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // an object_handle owns the zone, the object points into it and the bytes of the input may go away
    size_t mismatchCount = 0;
    Utils::printLine("== object_handle and object");
    msgpack::object_handle handle;
    {
        const std::string input = getBytes("93 01 A3 61 62 63 C4 02 01 02");
        handle = msgpack::unpack(input.data(), input.size());
    }
    const msgpack::object &root = handle.get();
    printObject("object after the input died", root);
    printResult("type ARRAY, size " + std::to_string(root.via.array.size),
                root.type == msgpack::type::object_type::ARRAY && root.via.array.size == 3,
                mismatchCount);

    // walk the elements by their type, the payload of a str is a pointer and a size, not a terminated string
    const msgpack::object &number = root.via.array.ptr[0];
    const msgpack::object &text = root.via.array.ptr[1];
    const msgpack::object &binary = root.via.array.ptr[2];
    printResult("[0] positive integer " + std::to_string(number.via.u64),
                number.type == msgpack::type::object_type::POSITIVE_INTEGER && number.via.u64 == 1,
                mismatchCount);
    printResult("[1] str of " + std::to_string(text.via.str.size) + " bytes "
                    + std::string(text.via.str.ptr, text.via.str.size),
                text.type == msgpack::type::object_type::STR && text.via.str.size == 3,
                mismatchCount);
    printResult("[2] bin of " + std::to_string(binary.via.bin.size) + " bytes",
                binary.type == msgpack::type::object_type::BIN && binary.via.bin.size == 2,
                mismatchCount);

    // as<T> copies a value into a C++ type, and a wrong type throws type_error
    Utils::printLine("== as<T> and the type_error");
    const std::string textValue = text.as<std::string>();
    printResult("[1].as<std::string>() " + textValue, textValue == "abc", mismatchCount);
    const std::string textConversion = getConversionName(text);
    printResult("[1].as<int32_t>() gives " + textConversion,
                textConversion == "type_error",
                mismatchCount);
    const std::string numberConversion = getConversionName(number);
    printResult("[0].as<int32_t>() gives " + numberConversion,
                numberConversion == "1",
                mismatchCount);

    // convert fills a value that exists already instead of returning a new one
    std::string converted;
    text.convert(converted);
    printResult("[1].convert() " + converted, converted == "abc", mismatchCount);

    // a zone that the caller owns holds the objects, they live as long as the zone does
    Utils::printLine("== zone");
    msgpack::zone zone;
    const std::string zoneInput = getBytes("92 A1 78 A1 79");
    const msgpack::object zoneObject = msgpack::unpack(zone, zoneInput.data(), zoneInput.size());
    printObject("object in the own zone", zoneObject);
    const char *strPointer = zoneObject.via.array.ptr[0].via.str.ptr;
    printResult("copy by default, the str points not into the input",
                strPointer < zoneInput.data() || strPointer >= zoneInput.data() + zoneInput.size(),
                mismatchCount);

    // trailing bytes are ignored unless an offset is asked for
    Utils::printLine("== trailing bytes");
    const std::string twoMessages = getBytes("01 02");
    const msgpack::object_handle firstHandle = msgpack::unpack(twoMessages.data(),
                                                               twoMessages.size());
    const int32_t firstValue = firstHandle.get().as<int32_t>();
    printResult("without an offset the first message is " + std::to_string(firstValue)
                    + " and the second is ignored",
                firstValue == 1,
                mismatchCount);
    size_t offset = 0;
    const msgpack::object_handle offsetHandle = msgpack::unpack(twoMessages.data(),
                                                                twoMessages.size(),
                                                                offset);
    printResult("with an offset it stops at " + std::to_string(offset) + " of "
                    + std::to_string(twoMessages.size()) + ", a reader refuses the rest",
                offset == 1 && offsetHandle.get().as<int32_t>() == 1,
                mismatchCount);

    // every kind of bad input has its own exception, a limit of 4 for str, bin and ext counts the type byte of ext
    Utils::printLine("== exceptions");
    const msgpack::unpack_limit noLimit;
    const msgpack::unpack_limit smallLimit(2, 2, 4, 4, 4, 3);
    const std::string reservedName = getExceptionName(getBytes("C1"), noLimit);
    printResult("C1 reserved byte: " + reservedName, reservedName == "parse_error", mismatchCount);
    const std::string truncatedName = getExceptionName(getBytes("92 01"), noLimit);
    printResult("92 01 truncated array: " + truncatedName,
                truncatedName == "insufficient_bytes",
                mismatchCount);
    const std::string arrayName = getExceptionName(getBytes("93 01 02 03"), smallLimit);
    printResult("93 01 02 03 with array limit 2: " + arrayName,
                arrayName == "array_size_overflow",
                mismatchCount);
    const std::string mapName = getExceptionName(getBytes("83 01 01 02 02 03 03"), smallLimit);
    printResult("83 .. with map limit 2: " + mapName, mapName == "map_size_overflow", mismatchCount);
    const std::string strName = getExceptionName(getBytes("A5 61 62 63 64 65"), smallLimit);
    printResult("A5 .. with str limit 4: " + strName, strName == "str_size_overflow", mismatchCount);
    const std::string binName = getExceptionName(getBytes("C4 05 01 02 03 04 05"), smallLimit);
    printResult("C4 05 .. with bin limit 4: " + binName,
                binName == "bin_size_overflow",
                mismatchCount);
    const std::string extName = getExceptionName(getBytes("D6 01 AA BB CC DD"), smallLimit);
    printResult("D6 01 .. 4 bytes with ext limit 4: " + extName,
                extName == "ext_size_overflow",
                mismatchCount);
    const std::string depthName = getExceptionName(getBytes("91 91 91 91 01"), smallLimit);
    printResult("91 91 91 91 with depth limit 3: " + depthName,
                depthName == "depth_size_overflow",
                mismatchCount);

    // a header can announce four billion elements, the limit refuses it before the elements are allocated
    Utils::printLine("== declared sizes");
    const std::string hugeBytes = getBytes("DD FF FF FF FF");
    const std::string limitedName = getExceptionName(hugeBytes, smallLimit);
    printResult("DD FF FF FF FF with limits: " + limitedName,
                limitedName == "array_size_overflow",
                mismatchCount);

    // without limits the zone is asked for about 103 GB, the address and thread sanitizer end the program, no throw
    if constexpr (NETCOM_EXAMPLE_SANITIZED == 1) {
        Utils::printLine("DD FF FF FF FF without limits: skipped under a sanitizer");
    } else {
        const std::string unlimitedName = getExceptionName(hugeBytes, noLimit);
        printResult("DD FF FF FF FF without limits: " + unlimitedName,
                    unlimitedName == "bad_alloc",
                    mismatchCount);
    }

    // the library itself never lets an exception out
    Utils::printLine("netcom catches these exceptions only in MessageReader and "
                     "MessageStreamReader and returns a status");

    // every input must end as described
    if (mismatchCount != 0) {
        Utils::logWarning("Some inputs ended otherwise");
        return 1;
    }

    // report that every input matched
    Utils::printLine("every input ended as described");

    // example finished successfully
    return 0;
}

std::string getBytes(const std::string &hexText)
{
    using namespace netcom;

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

std::string getExceptionName(const std::string &bytes, const msgpack::unpack_limit &limit)
{
    // unpack the bytes with the limit, only the exception matters
    try {
        [[maybe_unused]] const msgpack::object_handle handle = msgpack::unpack(bytes.data(),
                                                                               bytes.size(),
                                                                               nullptr,
                                                                               nullptr,
                                                                               limit);
    }

    // array is above the limit
    catch ([[maybe_unused]] const msgpack::array_size_overflow &error) {
        return "array_size_overflow";
    }

    // map is above the limit
    catch ([[maybe_unused]] const msgpack::map_size_overflow &error) {
        return "map_size_overflow";
    }

    // str is above the limit
    catch ([[maybe_unused]] const msgpack::str_size_overflow &error) {
        return "str_size_overflow";
    }

    // bin is above the limit
    catch ([[maybe_unused]] const msgpack::bin_size_overflow &error) {
        return "bin_size_overflow";
    }

    // ext with its type byte is above the limit
    catch ([[maybe_unused]] const msgpack::ext_size_overflow &error) {
        return "ext_size_overflow";
    }

    // nesting is deeper than the limit
    catch ([[maybe_unused]] const msgpack::depth_size_overflow &error) {
        return "depth_size_overflow";
    }

    // bytes end inside an object
    catch ([[maybe_unused]] const msgpack::insufficient_bytes &error) {
        return "insufficient_bytes";
    }

    // bytes are not MessagePack
    catch ([[maybe_unused]] const msgpack::parse_error &error) {
        return "parse_error";
    }

    // memory for the object is not available
    catch ([[maybe_unused]] const std::bad_alloc &error) {
        return "bad_alloc";
    }

    // no exception
    return "none";
}

std::string getConversionName(const msgpack::object &object)
{
    // convert to a 32 bit integer, which a str does not allow
    try {
        return std::to_string(object.as<int32_t>());
    }

    // object is of another type
    catch ([[maybe_unused]] const msgpack::type_error &error) {
        return "type_error";
    }
}

void printResult(const std::string &line, const bool correct, size_t &mismatchCount)
{
    using namespace netcom;

    // print the line
    Utils::printLine(line);

    // count a wrong result with a warning
    if (!correct) {
        Utils::logWarning("The line above differs from the expected result");
        ++mismatchCount;
    }
}

void printObject(const std::string &label, const msgpack::object &object)
{
    using namespace netcom;

    // print the object through the stream operator of msgpack
    std::ostringstream text;
    text << object;
    Utils::printLine(label + " " + text.str());
}
