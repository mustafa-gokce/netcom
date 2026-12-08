#include <algorithm>
#include <array>
#include <chrono>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <forward_list>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#define MSGPACK_USE_STD_VARIANT_ADAPTOR
#include <msgpack.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Utils.h"

/*
 * Get the bytes of the buffer as upper case hex text.
 */
[[nodiscard]] std::string getPackedHex(const msgpack::sbuffer &buffer);

/*
 * Print a PASS or FAIL line with the group, the bytes of one sample and count a failure.
 */
void printCheck(const std::string &group,
                bool correct,
                const std::string &hexText,
                size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_26_msgpack_std_adaptors", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // a string is a str
    size_t mismatchCount = 0;
    msgpack::sbuffer buffer;
    const std::string stringValue = "abc";
    msgpack::pack(buffer, stringValue);
    msgpack::object_handle handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::string",
               getPackedHex(buffer) == "A3 61 62 63"
                   && handle.get().as<std::string>() == stringValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // sequences are arrays: vector, array, list, forward_list and deque
    const std::vector<int32_t> vectorValue = {1, 2, 3};
    msgpack::pack(buffer, vectorValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::vector<int32_t>",
               getPackedHex(buffer) == "93 01 02 03"
                   && handle.get().as<std::vector<int32_t>>() == vectorValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    const std::array<int32_t, 2> arrayValue = {{4, 5}};
    msgpack::pack(buffer, arrayValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::array<int32_t, 2>",
               getPackedHex(buffer) == "92 04 05"
                   && handle.get().as<std::array<int32_t, 2>>() == arrayValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    const std::list<std::string> listValue = {"a", "b"};
    msgpack::pack(buffer, listValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::list<std::string>",
               getPackedHex(buffer) == "92 A1 61 A1 62"
                   && handle.get().as<std::list<std::string>>() == listValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    const std::forward_list<int32_t> forwardListValue = {6, 7};
    msgpack::pack(buffer, forwardListValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::forward_list<int32_t>",
               getPackedHex(buffer) == "92 06 07"
                   && handle.get().as<std::forward_list<int32_t>>() == forwardListValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    const std::deque<int32_t> dequeValue = {7, 8};
    msgpack::pack(buffer, dequeValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::deque<int32_t>",
               getPackedHex(buffer) == "92 07 08"
                   && handle.get().as<std::deque<int32_t>>() == dequeValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // maps and sets keep the order of the container, the bytes of a std::map are sorted by key
    std::map<std::string, int32_t> mapValue;
    mapValue.emplace("b", 2);
    mapValue.emplace("a", 1);
    msgpack::pack(buffer, mapValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::map<string, int32_t>",
               getPackedHex(buffer) == "82 A1 61 01 A1 62 02"
                   && (handle.get().as<std::map<std::string, int32_t>>() == mapValue),
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    std::multimap<int32_t, int32_t> multimapValue;
    multimapValue.emplace(1, 1);
    multimapValue.emplace(1, 2);
    msgpack::pack(buffer, multimapValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::multimap<int32_t, int32_t>",
               getPackedHex(buffer) == "82 01 01 01 02"
                   && (handle.get().as<std::multimap<int32_t, int32_t>>() == multimapValue),
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    const std::set<int32_t> setValue = {3, 1};
    msgpack::pack(buffer, setValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::set<int32_t>",
               getPackedHex(buffer) == "92 01 03"
                   && handle.get().as<std::set<int32_t>>() == setValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    const std::multiset<int32_t> multisetValue = {2, 1, 1};
    msgpack::pack(buffer, multisetValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::multiset<int32_t>",
               getPackedHex(buffer) == "93 01 01 02"
                   && handle.get().as<std::multiset<int32_t>>() == multisetValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // pair, tuple and complex are arrays of their members
    const std::pair<int32_t, std::string> pairValue(1, "a");
    msgpack::pack(buffer, pairValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::pair<int32_t, string>",
               getPackedHex(buffer) == "92 01 A1 61"
                   && (handle.get().as<std::pair<int32_t, std::string>>() == pairValue),
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    const std::tuple<int32_t, double, bool> tupleValue(1, 2.5, true);
    msgpack::pack(buffer, tupleValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::tuple<int32_t, double, bool>",
               getPackedHex(buffer) == "93 01 CB 40 04 00 00 00 00 00 00 C3"
                   && (handle.get().as<std::tuple<int32_t, double, bool>>() == tupleValue),
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    const std::complex<float> complexValue(1.5F, -2.0F);
    msgpack::pack(buffer, complexValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::complex<float>",
               getPackedHex(buffer) == "92 CA 3F C0 00 00 CA C0 00 00 00"
                   && handle.get().as<std::complex<float>>() == complexValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // an optional is nil or its value, the two cases are told apart by nil alone
    const std::optional<int32_t> emptyOptional;
    msgpack::pack(buffer, emptyOptional);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    const bool emptyBack = !handle.get().as<std::optional<int32_t>>().has_value();
    printCheck("std::optional empty",
               getPackedHex(buffer) == "C0" && emptyBack,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    const std::optional<int32_t> filledOptional = 5;
    msgpack::pack(buffer, filledOptional);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::optional<int32_t> 5",
               getPackedHex(buffer) == "05"
                   && handle.get().as<std::optional<int32_t>>() == filledOptional,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // a smart pointer is nil or the pointee, a reference_wrapper is the referenced value
    const std::unique_ptr<int32_t> uniqueValue(new int32_t(9));
    msgpack::pack(buffer, uniqueValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    const std::shared_ptr<int32_t> sharedBack = handle.get().as<std::shared_ptr<int32_t>>();
    printCheck("std::unique_ptr<int32_t> 9",
               getPackedHex(buffer) == "09" && sharedBack != nullptr && *sharedBack == 9,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    const std::shared_ptr<int32_t> nullPointer;
    msgpack::pack(buffer, nullPointer);
    printCheck("std::shared_ptr null",
               getPackedHex(buffer) == "C0",
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    const int32_t referencedValue = 9;
    msgpack::pack(buffer, std::cref(referencedValue));
    printCheck("std::reference_wrapper 9",
               getPackedHex(buffer) == "09",
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // a string_view is a str and a view into the zone of the handle, so the handle must outlive it
    const std::string_view viewValue("abc");
    msgpack::pack(buffer, viewValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::string_view",
               getPackedHex(buffer) == "A3 61 62 63"
                   && handle.get().as<std::string_view>() == viewValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // byte vectors are bin, unlike vector<int32_t>
    const std::vector<char> bytesValue = {1, 2};
    msgpack::pack(buffer, bytesValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::vector<char>",
               getPackedHex(buffer) == "C4 02 01 02"
                   && handle.get().as<std::vector<char>>() == bytesValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    const std::vector<uint8_t> octetsValue = {3, 4};
    msgpack::pack(buffer, octetsValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::vector<uint8_t>",
               getPackedHex(buffer) == "C4 02 03 04"
                   && handle.get().as<std::vector<uint8_t>>() == octetsValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    const std::vector<std::byte> byteValue = {std::byte(5), std::byte(6)};
    msgpack::pack(buffer, byteValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::vector<std::byte>",
               getPackedHex(buffer) == "C4 02 05 06"
                   && handle.get().as<std::vector<std::byte>>() == byteValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // a time point is the timestamp extension -1
    const std::chrono::system_clock::time_point timePoint = std::chrono::system_clock::from_time_t(
        1);
    msgpack::pack(buffer, timePoint);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("system_clock::time_point",
               getPackedHex(buffer) == "D6 FF 00 00 00 01"
                   && handle.get().as<std::chrono::system_clock::time_point>() == timePoint,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // an ext object carries an application type and bytes
    const msgpack::type::ext extValue(3, "xy", 2);
    msgpack::pack(buffer, extValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    const msgpack::type::ext extBack = handle.get().as<msgpack::type::ext>();
    printCheck("msgpack::type::ext",
               getPackedHex(buffer) == "D5 03 78 79" && extBack.type() == 3 && extBack.size() == 2,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // a variant is the array [index, value], the adaptor is opt-in with MSGPACK_USE_STD_VARIANT_ADAPTOR
    const std::variant<int32_t, std::string> variantValue = std::string("a");
    msgpack::pack(buffer, variantValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::variant<int32_t, string>",
               getPackedHex(buffer) == "92 01 A1 61"
                   && (handle.get().as<std::variant<int32_t, std::string>>() == variantValue),
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // unordered containers of one entry have stable bytes
    std::unordered_set<int32_t> unorderedSetValue;
    unorderedSetValue.emplace(7);
    msgpack::pack(buffer, unorderedSetValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::unordered_set one entry",
               getPackedHex(buffer) == "91 07"
                   && handle.get().as<std::unordered_set<int32_t>>() == unorderedSetValue,
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();
    std::unordered_multimap<int32_t, int32_t> unorderedMultimapValue;
    unorderedMultimapValue.emplace(1, 2);
    msgpack::pack(buffer, unorderedMultimapValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::unordered_multimap one",
               getPackedHex(buffer) == "81 01 02"
                   && (handle.get().as<std::unordered_multimap<int32_t, int32_t>>()
                       == unorderedMultimapValue),
               getPackedHex(buffer),
               mismatchCount);
    buffer.clear();

    // an unordered map round trips, but the order of two or more entries depends on the library
    std::unordered_map<std::string, int32_t> unorderedValue;
    unorderedValue.emplace("a", 1);
    unorderedValue.emplace("b", 2);
    msgpack::pack(buffer, unorderedValue);
    handle = msgpack::unpack(buffer.data(), buffer.size());
    printCheck("std::unordered_map",
               buffer.size() == 7
                   && (handle.get().as<std::unordered_map<std::string, int32_t>>()
                       == unorderedValue),
               "bytes depend on the library",
               mismatchCount);
    buffer.clear();

    // the library keeps the wire the same on every platform
    Utils::printLine(
        "netcom sends no unordered container, no wchar_t and no long: their bytes or sizes "
        "differ between libraries and platforms");

    // every adaptor group must match
    if (mismatchCount != 0) {
        Utils::logWarning("Some adaptor groups differ");
        return 1;
    }

    // report that every group matched
    Utils::printLine("every adaptor group matched");

    // example finished successfully
    return 0;
}

std::string getPackedHex(const msgpack::sbuffer &buffer)
{
    using namespace netcom;

    // expose the bytes as hex text
    return Utils::getHexText(reinterpret_cast<const uint8_t *>(buffer.data()), buffer.size());
}

void printCheck(const std::string &group,
                const bool correct,
                const std::string &hexText,
                size_t &mismatchCount)
{
    using namespace netcom;

    // print the line with the group padded to its column
    static constexpr size_t groupWidth = 34;
    const std::string padding(groupWidth - std::min(group.size(), groupWidth), ' ');
    Utils::printLine(std::string(correct ? "PASS " : "FAIL ") + group + padding + hexText);

    // count a failure
    if (!correct) {
        ++mismatchCount;
    }
}
