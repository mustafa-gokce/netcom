#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <tuple>
#include <vector>

#include <msgpack.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Utils.h"
#include "../message/include/MessageReader.h"

/*
 * Print a check as a PASS or a FAIL line and count a failure.
 */
void printCheck(const std::string &text, bool correct, size_t &mismatchCount);

/*
 * Get the handle of the object that the bytes hold.
 */
[[nodiscard]] msgpack::object_handle getHandle(const std::string &bytes);

/*
 * Convert arrays of the wrong size into tuples, a std::array of char and a C array, the relaxed way.
 */
void runRelaxedStep(size_t &mismatchCount);

/*
 * Convert the same arrays with an own adaptor that records a wrong size instead of throwing.
 */
void runStrictStep(size_t &mismatchCount);

/*
 * Read an amount of the ledger from an older client, through a tuple and through the netcom reader.
 */
void runLedgerStep(size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockStrictReading
{
    // a reading of exactly three values, complete only when the array had three elements
    int32_t first = 0;
    int32_t second = 0;
    int32_t third = 0;
    bool complete = false;
};

} // namespace

namespace msgpack {
MSGPACK_API_VERSION_NAMESPACE(v1)
{
    namespace adaptor {

    template<>
    struct convert<MockStrictReading>
    {
        /*
         * Read a reading from an array of exactly three unsigned integers, mark it incomplete otherwise.
         */
        const msgpack::object &operator()(const msgpack::object &object,
                                          MockStrictReading &reading) const
        {
            // object must be an array of the field count
            static constexpr uint32_t fieldCount = 3;
            reading.complete = false;
            if (object.type != msgpack::type::ARRAY || object.via.array.size != fieldCount) {
                return object;
            }

            // every field must be an unsigned integer that fits 31 bits
            const msgpack::object *fields = object.via.array.ptr;
            const bool fieldsFit = std::all_of(fields,
                                               fields + fieldCount,
                                               [](const msgpack::object &field) {
                                                   return field.type
                                                              == msgpack::type::POSITIVE_INTEGER
                                                          && field.via.u64 <= INT32_MAX;
                                               });
            if (!fieldsFit) {
                return object;
            }

            // keep the three values
            reading.first = static_cast<int32_t>(fields[0].via.u64);
            reading.second = static_cast<int32_t>(fields[1].via.u64);
            reading.third = static_cast<int32_t>(fields[2].via.u64);
            reading.complete = true;
            return object;
        }
    };

    } // namespace adaptor
}
} // namespace msgpack

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_58_msgpack_strict", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // every step once
    size_t mismatchCount = 0;
    runRelaxedStep(mismatchCount);
    runStrictStep(mismatchCount);
    runLedgerStep(mismatchCount);

    // the refusals that throw are cases of the test
    Utils::printLine(
        "size_equal_only, the type_error of a long array or str and container_size_overflow are "
        "checked by netcom_test [ApiMessagePackStrict]");

    // report the result
    if (mismatchCount != 0) {
        Utils::printLine("at least one conversion did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("every conversion behaved as expected");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

void printCheck(const std::string &text, const bool correct, size_t &mismatchCount)
{
    using namespace netcom;

    // print the line
    Utils::printLine(std::string(correct ? "PASS " : "FAIL ") + text);

    // count a failure
    if (!correct) {
        ++mismatchCount;
    }
}

msgpack::object_handle getHandle(const std::string &bytes)
{
    // unpack the one object of the bytes
    return msgpack::unpack(bytes.data(), bytes.size());
}

void runRelaxedStep(size_t &mismatchCount)
{
    // [1, 2] into a tuple of three gives a default third element
    const msgpack::object_handle shortHandle = getHandle(std::string("\x92\x01\x02", 3));
    const std::tuple<int32_t, int32_t, int32_t> padded
        = shortHandle.get().as<std::tuple<int32_t, int32_t, int32_t>>();
    printCheck("[1, 2] as std::tuple<int32_t, int32_t, int32_t> gives ("
                   + std::to_string(std::get<0>(padded)) + ", " + std::to_string(std::get<1>(padded))
                   + ", " + std::to_string(std::get<2>(padded)) + ")",
               padded == std::make_tuple(1, 2, 0),
               mismatchCount);

    // [1, 2, 3] into a tuple of two drops the third element
    const msgpack::object_handle longHandle = getHandle(std::string("\x93\x01\x02\x03", 4));
    const std::tuple<int32_t, int32_t> cut = longHandle.get().as<std::tuple<int32_t, int32_t>>();
    printCheck("[1, 2, 3] as std::tuple<int32_t, int32_t> gives (" + std::to_string(std::get<0>(cut))
                   + ", " + std::to_string(std::get<1>(cut)) + ")",
               cut == std::make_tuple(1, 2),
               mismatchCount);

    // "ab" into a std::array<char, 4> that holds "wxyz" keeps the stale tail
    std::array<char, 4> text = {{'w', 'x', 'y', 'z'}};
    getHandle(std::string("\xA2\x61\x62", 3)).get().convert(text);
    const std::string textValue(text.data(), text.size());
    printCheck("\"ab\" into std::array<char, 4> \"wxyz\" gives \"" + textValue + "\"",
               textValue == "abyz",
               mismatchCount);

    // an empty array converts into a C array of two and changes nothing
    static constexpr size_t pairSize = 2;
    int32_t pair[pairSize] = {7, 8};
    getHandle(std::string("\x90", 1)).get().convert(pair);
    printCheck("[] into int32_t[2] {7, 8} leaves {" + std::to_string(pair[0]) + ", "
                   + std::to_string(pair[1]) + "}",
               pair[0] == 7 && pair[1] == 8,
               mismatchCount);
}

void runStrictStep(size_t &mismatchCount)
{
    // the own adaptor completes the reading for three elements only
    MockStrictReading reading;
    getHandle(std::string("\x93\x01\x02\x03", 4)).get().convert(reading);
    printCheck("[1, 2, 3] into the strict reading: complete " + std::to_string(reading.first) + ", "
                   + std::to_string(reading.second) + ", " + std::to_string(reading.third),
               reading.complete && reading.third == 3,
               mismatchCount);
    getHandle(std::string("\x92\x01\x02", 3)).get().convert(reading);
    printCheck("[1, 2] into the strict reading: incomplete", !reading.complete, mismatchCount);
    getHandle(std::string("\x94\x01\x02\x03\x04", 5)).get().convert(reading);
    printCheck("[1, 2, 3, 4] into the strict reading: incomplete", !reading.complete, mismatchCount);
}

void runLedgerStep(size_t &mismatchCount)
{
    using namespace netcom;

    // an older client sends [1500] without the currency field
    const msgpack::object_handle handle = getHandle(std::string("\x91\xCD\x05\xDC", 4));
    const std::tuple<int64_t, int32_t> amount = handle.get().as<std::tuple<int64_t, int32_t>>();
    printCheck("[1500] as the tuple (amount, currency) gives currency "
                   + std::to_string(std::get<1>(amount)) + ": a wrong currency, silently",
               std::get<0>(amount) == 1500 && std::get<1>(amount) == 0,
               mismatchCount);

    // the netcom reader asks for both fields and refuses the short array
    static constexpr size_t amountFieldCount = 2;
    std::vector<msgpack::object> elements;
    const bool read = MessageReader::readArray(handle.get(), amountFieldCount, elements);
    printCheck("MessageReader::readArray with 2 fields refuses [1500]", !read, mismatchCount);
}
