#include <cstddef>
#include <cstdint>
#include <string>

#include <msgpack.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Utils.h"
#include "../message/include/MessageReader.h"

/*
 * Get the bytes of the buffer as upper case hex text.
 */
[[nodiscard]] std::string getPackedHex(const msgpack::sbuffer &buffer);

/*
 * Print a check as a PASS or a FAIL line and count a failure.
 */
void printCheck(const std::string &text, bool correct, size_t &mismatchCount);

/*
 * Parse an array that lacks its second element with the parse of version 2 and of version 3.
 */
void runOffsetStep(size_t &mismatchCount);

/*
 * Pack whole doubles and read the integer that an older peer sends for them.
 */
void runDoubleStep(size_t &mismatchCount);

/*
 * Run a page of old tutorial code beside its version 3 port.
 */
void runTutorialStep(size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_56_msgpack_versions", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // name the pinned release and the API version of the build
    size_t mismatchCount = 0;
    printCheck("msgpack-c " + std::string(msgpack_version()) + " with API version "
                   + std::to_string(MSGPACK_DEFAULT_API_VERSION),
               std::string(msgpack_version()) == "9.0.0" && MSGPACK_DEFAULT_API_VERSION == 3,
               mismatchCount);

    // every step once
    runOffsetStep(mismatchCount);
    runDoubleStep(mismatchCount);
    runTutorialStep(mismatchCount);

    // the throwing calls are cases of the test
    Utils::printLine(
        "the offsets that unpack of versions 1, 2 and 3 leave when it throws are checked by "
        "netcom_test [ApiMessagePackVersions]");

    // report the result
    if (mismatchCount != 0) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("every step behaved as expected");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

std::string getPackedHex(const msgpack::sbuffer &buffer)
{
    using namespace netcom;

    // expose the bytes as hex text
    return Utils::getHexText(reinterpret_cast<const uint8_t *>(buffer.data()), buffer.size());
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

void runOffsetStep(size_t &mismatchCount)
{
    // the array 92 01 announces two elements and holds one
    const std::string bytes("\x92\x01", 2);
    msgpack::null_visitor visitor;

    // the parse of version 2 answers false and moves the offset to where the bytes ran out
    size_t version2Offset = 0;
    const bool version2Parsed = msgpack::v2::parse(bytes.data(),
                                                   bytes.size(),
                                                   version2Offset,
                                                   visitor);
    printCheck("v2 parse of 92 01: " + std::string(version2Parsed ? "true" : "false") + ", offset "
                   + std::to_string(version2Offset),
               !version2Parsed && version2Offset == 2,
               mismatchCount);

    // version 3 takes the parse of version 2 over
    size_t version3Offset = 0;
    const bool version3Parsed = msgpack::v3::parse(bytes.data(),
                                                   bytes.size(),
                                                   version3Offset,
                                                   visitor);
    printCheck("v3 parse of 92 01: " + std::string(version3Parsed ? "true" : "false") + ", offset "
                   + std::to_string(version3Offset),
               !version3Parsed && version3Offset == 2,
               mismatchCount);
}

void runDoubleStep(size_t &mismatchCount)
{
    using namespace netcom;

    // a whole double is a float 64 and a float a float 32 since 7.0.0
    msgpack::sbuffer doubleBuffer;
    msgpack::pack(doubleBuffer, 2.0);
    printCheck("pack(2.0)  = " + getPackedHex(doubleBuffer),
               getPackedHex(doubleBuffer) == "CB 40 00 00 00 00 00 00 00",
               mismatchCount);
    msgpack::sbuffer floatBuffer;
    msgpack::pack(floatBuffer, 2.0F);
    printCheck("pack(2.0f) = " + getPackedHex(floatBuffer),
               getPackedHex(floatBuffer) == "CA 40 00 00 00",
               mismatchCount);

    // a peer on 4.1.2 up to 6.1.1 sends 2.0 as the integer 02
    const std::string olderBytes("\x02", 1);
    const msgpack::object_handle handle = msgpack::unpack(olderBytes.data(), olderBytes.size());
    double readValue = 0.0;
    const bool readAsDouble = MessageReader::readDouble(handle.get(), readValue);
    printCheck("02 from a 4.1.2 to 6.1.1 peer: as<double>() gives "
                   + std::to_string(static_cast<int32_t>(handle.get().as<double>()))
                   + ", MessageReader::readDouble refuses it",
               handle.get().type == msgpack::type::POSITIVE_INTEGER && !readAsDouble,
               mismatchCount);
}

void runTutorialStep(size_t &mismatchCount)
{
    // the old tutorial packs through pointers, the port passes the buffer by reference
    msgpack::sbuffer oldBuffer;
    msgpack::pack(&oldBuffer, 1);
    msgpack::packer<msgpack::sbuffer> oldPacker(&oldBuffer);
    oldPacker.pack(std::string("a"));
    oldPacker.pack_map(0);
    msgpack::sbuffer newBuffer;
    msgpack::packer<msgpack::sbuffer> newPacker(newBuffer);
    newPacker.pack(1);
    newPacker.pack(std::string("a"));
    newPacker.pack_map(0);
    printCheck("pack(&buffer) and packer(&buffer) give the bytes of the reference forms: "
                   + getPackedHex(newBuffer),
               getPackedHex(oldBuffer) == getPackedHex(newBuffer),
               mismatchCount);

    // the old tutorial reads [1, "a", {}] into msgpack::unpacked, the port into msgpack::object_handle
    const std::string bytes("\x93\x01\xA1\x61\x80", 5);
    const msgpack::unpacked unpacked = msgpack::unpack(bytes.data(), bytes.size());
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());

    // operator>> and the implicit convert give what as<int32_t> gives
    int32_t shiftedValue = 0;
    unpacked.get().via.array.ptr[0] >> shiftedValue;
    const int32_t implicitValue = unpacked.get().via.array.ptr[0].convert();
    const int32_t portedValue = handle.get().via.array.ptr[0].as<int32_t>();
    printCheck("operator>> gives " + std::to_string(shiftedValue) + ", convert() gives "
                   + std::to_string(implicitValue) + ", as<int32_t>() gives "
                   + std::to_string(portedValue),
               shiftedValue == 1 && implicitValue == 1 && portedValue == 1,
               mismatchCount);

    // operator<< of the packer packs an object tree again, msgpack::pack does the same
    msgpack::sbuffer shiftedBuffer;
    msgpack::packer<msgpack::sbuffer> shiftedPacker(shiftedBuffer);
    shiftedPacker << unpacked.get();
    msgpack::sbuffer portedBuffer;
    msgpack::pack(portedBuffer, handle.get());
    printCheck("packer << object gives " + getPackedHex(shiftedBuffer),
               getPackedHex(shiftedBuffer) == getPackedHex(portedBuffer)
                   && getPackedHex(shiftedBuffer) == "93 01 A1 61 80",
               mismatchCount);

    // the old FLOAT name is the 64-bit float, a port names FLOAT32 or FLOAT64
    printCheck("type::FLOAT is type::FLOAT64 (" + std::to_string(msgpack::type::FLOAT)
                   + "), FLOAT32 is " + std::to_string(msgpack::type::FLOAT32),
               msgpack::type::FLOAT == msgpack::type::FLOAT64,
               mismatchCount);
}
