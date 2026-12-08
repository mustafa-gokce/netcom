#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include <msgpack.hpp>
#include <msgpack/fbuffer.hpp>
#include <zmq.hpp>
#include <zmq_addon.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"

class CountingStream final
{
public:
    /*
     * Custom stream that counts the bytes and the write calls of a packer, the smallest type that a packer accepts.
     */
    CountingStream()
        : callCount(0)
        , byteCount(0)
    {}
    ~CountingStream() = default;

    // delete copy constructor and copy assignment operator
    CountingStream(const CountingStream &) = delete;
    CountingStream &operator=(const CountingStream &) = delete;

    // delete move constructor and move assignment operator
    CountingStream(CountingStream &&) = delete;
    CountingStream &operator=(CountingStream &&) = delete;

public:
    /*
     * Count one write call of the packer.
     */
    void write([[maybe_unused]] const char *data, const size_t size)
    {
        // count the call and its bytes
        ++this->callCount;
        this->byteCount += size;
    }

    /*
     * Get the number of write calls.
     */
    [[nodiscard]] size_t getCallCount() const
    {
        // expose the number of calls
        return this->callCount;
    }

    /*
     * Get the number of bytes written.
     */
    [[nodiscard]] size_t getByteCount() const
    {
        // expose the number of bytes
        return this->byteCount;
    }

private:
    size_t callCount; // number of write calls
    size_t byteCount; // number of bytes written
};

/*
 * Print the label and the bytes of the buffer as hex, compare them with the expected bytes and clear the buffer.
 */
void printPacked(const std::string &label,
                 msgpack::sbuffer &buffer,
                 const std::string &expectedHex,
                 size_t &mismatchCount);

/*
 * Count a mismatch with a warning when the result of a step is wrong.
 */
void checkResult(const std::string &warning, bool correct, size_t &mismatchCount);

/*
 * Get a record of a title and the payload as a bin that refers to the bytes of the payload.
 */
[[nodiscard]] std::tuple<std::string, msgpack::type::raw_ref> getRecord(const std::string &payload);

/*
 * Get the path of the packed file, next to the program or in the working directory.
 */
[[nodiscard]] std::string getFilePath(const std::string &programPath);

/*
 * Pack the record into the file through an fbuffer and print its name.
 * Get false when the file cannot be written.
 */
[[nodiscard]] bool writeFile(const std::string &path, const std::string &payload);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_22_msgpack_pack", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // pack with the packer into an sbuffer, one call per line, the buffer is reused after clear()
    size_t mismatchCount = 0;
    msgpack::sbuffer buffer;
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    Utils::printLine("== packer calls");
    packer.pack_nil();
    printPacked("pack_nil", buffer, "C0", mismatchCount);
    packer.pack_true();
    printPacked("pack_true", buffer, "C3", mismatchCount);
    packer.pack_false();
    printPacked("pack_false", buffer, "C2", mismatchCount);

    // the native signed types, the name states the type and the packer still takes the shortest form
    packer.pack_char('a');
    printPacked("pack_char 'a'", buffer, "61", mismatchCount);
    packer.pack_signed_char(static_cast<int8_t>(-5));
    printPacked("pack_signed_char -5", buffer, "FB", mismatchCount);
    packer.pack_short(static_cast<int16_t>(-129));
    printPacked("pack_short -129", buffer, "D1 FF 7F", mismatchCount);
    packer.pack_int(-5);
    printPacked("pack_int -5", buffer, "FB", mismatchCount);
    packer.pack_long(-33);
    printPacked("pack_long -33", buffer, "D0 DF", mismatchCount);
    packer.pack_long_long(-2147483649);
    printPacked("pack_long_long -2147483649", buffer, "D3 FF FF FF FF 7F FF FF FF", mismatchCount);

    // the native unsigned types and the wide character, long is 32 bits on Windows
    packer.pack_unsigned_char(static_cast<uint8_t>(200));
    printPacked("pack_unsigned_char 200", buffer, "CC C8", mismatchCount);
    packer.pack_unsigned_short(static_cast<uint16_t>(300));
    printPacked("pack_unsigned_short 300", buffer, "CD 01 2C", mismatchCount);
    packer.pack_unsigned_int(300);
    printPacked("pack_unsigned_int 300", buffer, "CD 01 2C", mismatchCount);
    packer.pack_unsigned_long(65536);
    printPacked("pack_unsigned_long 65536", buffer, "CE 00 01 00 00", mismatchCount);
    packer.pack_unsigned_long_long(std::numeric_limits<uint64_t>::max());
    printPacked("pack_unsigned_long_long max", buffer, "CF FF FF FF FF FF FF FF FF", mismatchCount);
    packer.pack_wchar(L'A');
    printPacked("pack_wchar 'A'", buffer, "41", mismatchCount);

    // the fixed width types in the shortest form
    packer.pack_int8(100);
    printPacked("pack_int8 100", buffer, "64", mismatchCount);
    packer.pack_int16(-200);
    printPacked("pack_int16 -200", buffer, "D1 FF 38", mismatchCount);
    packer.pack_int32(-40000);
    printPacked("pack_int32 -40000", buffer, "D2 FF FF 63 C0", mismatchCount);
    packer.pack_int64(-1);
    printPacked("pack_int64 -1", buffer, "FF", mismatchCount);
    packer.pack_uint8(200);
    printPacked("pack_uint8 200", buffer, "CC C8", mismatchCount);
    packer.pack_uint16(65535);
    printPacked("pack_uint16 65535", buffer, "CD FF FF", mismatchCount);
    packer.pack_uint32(65536);
    printPacked("pack_uint32 65536", buffer, "CE 00 01 00 00", mismatchCount);
    packer.pack_uint64(4294967296);
    printPacked("pack_uint64 4294967296", buffer, "CF 00 00 00 01 00 00 00 00", mismatchCount);
    packer.pack_float(1.5F);
    printPacked("pack_float 1.5", buffer, "CA 3F C0 00 00", mismatchCount);
    packer.pack_double(1.5);
    printPacked("pack_double 1.5", buffer, "CB 3F F8 00 00 00 00 00 00", mismatchCount);

    // the pack_fix calls and the fix types keep their width on the wire
    Utils::printLine("== fixed width on the wire");
    packer.pack_fix_uint8(5);
    printPacked("pack_fix_uint8 5", buffer, "CC 05", mismatchCount);
    packer.pack_fix_uint16(5);
    printPacked("pack_fix_uint16 5", buffer, "CD 00 05", mismatchCount);
    packer.pack_fix_uint32(5);
    printPacked("pack_fix_uint32 5", buffer, "CE 00 00 00 05", mismatchCount);
    packer.pack_fix_uint64(5);
    printPacked("pack_fix_uint64 5", buffer, "CF 00 00 00 00 00 00 00 05", mismatchCount);
    packer.pack_fix_int8(-1);
    printPacked("pack_fix_int8 -1", buffer, "D0 FF", mismatchCount);
    packer.pack_fix_int16(-1);
    printPacked("pack_fix_int16 -1", buffer, "D1 FF FF", mismatchCount);
    packer.pack_fix_int32(-1);
    printPacked("pack_fix_int32 -1", buffer, "D2 FF FF FF FF", mismatchCount);
    packer.pack_fix_int64(-1);
    printPacked("pack_fix_int64 -1", buffer, "D3 FF FF FF FF FF FF FF FF", mismatchCount);
    packer.pack(msgpack::type::fix_uint32(5));
    printPacked("fix_uint32 5", buffer, "CE 00 00 00 05", mismatchCount);
    packer.pack(msgpack::type::fix_int16(-1));
    printPacked("fix_int16 -1", buffer, "D1 FF FF", mismatchCount);

    // a header announces a string, a binary or an extension and its body follows in a second call
    Utils::printLine("== header then body");
    packer.pack_str(3);
    packer.pack_str_body("abc", 3);
    printPacked("pack_str 3, body", buffer, "A3 61 62 63", mismatchCount);
    packer.pack_bin(2);
    packer.pack_bin_body("\x01\x02", 2);
    printPacked("pack_bin 2, body", buffer, "C4 02 01 02", mismatchCount);
    packer.pack_ext(2, 7);
    packer.pack_ext_body("\x0A\x0B", 2);
    printPacked("pack_ext 2 type 7, body", buffer, "D5 07 0A 0B", mismatchCount);
    packer.pack_v4raw(3);
    packer.pack_v4raw_body("abc", 3);
    printPacked("pack_v4raw 3, body", buffer, "A3 61 62 63", mismatchCount);

    // an array header announces the number of elements, the caller must write exactly that many
    packer.pack_array(2);
    packer.pack_int(1);
    packer.pack_str(1);
    packer.pack_str_body("x", 1);
    printPacked("pack_array 2, two values", buffer, "92 01 A1 78", mismatchCount);
    packer.pack_map(1);
    packer.pack_str(1);
    packer.pack_str_body("k", 1);
    packer.pack_true();
    printPacked("pack_map 1, a pair", buffer, "81 A1 6B C3", mismatchCount);

    // a count that is too high swallows the next message
    Utils::printLine("== wrong array count");
    packer.pack_array(3);
    packer.pack_int(1);
    packer.pack_int(2);
    packer.pack_int(9);
    const std::string swallowed(buffer.data(), buffer.size());
    buffer.clear();
    const msgpack::object_handle swallowedHandle = msgpack::unpack(swallowed.data(),
                                                                   swallowed.size());
    std::ostringstream swallowedText;
    swallowedText << swallowedHandle.get();
    Utils::printLine("array of 3 with 2 values, then 9: " + swallowedText.str());
    checkResult("The next message was not swallowed",
                swallowedText.str() == "[1,2,9]",
                mismatchCount);

    // pack a record with a large payload into the sbuffer, one contiguous block
    Utils::printLine("== the buffer family");
    const std::string payload(200, 'q');
    const std::tuple<std::string, msgpack::type::raw_ref> recordValue = getRecord(payload);
    msgpack::pack(buffer, recordValue);
    const std::string record(buffer.data(), buffer.size());
    Utils::printLine("sbuffer size " + std::to_string(record.size()) + ", one contiguous block");
    buffer.clear();

    // the vrefbuffer references large payloads and copies small writes, so it ends in few chunks
    msgpack::vrefbuffer vectorBuffer;
    msgpack::pack(vectorBuffer, recordValue);
    const msgpack::iovec *chunks = vectorBuffer.vector();
    const size_t chunkCount = vectorBuffer.vector_size();
    Utils::printLine("vrefbuffer chunks " + std::to_string(chunkCount));

    // the fbuffer writes to a file, the screen gets hex text because standard output is text on Windows
    const std::string programPath = argc > 0 && argv[0] != nullptr ? argv[0] : "";
    const bool written = writeFile(getFilePath(programPath), payload);
    checkResult("The file could not be written", written, mismatchCount);

    // the custom stream only counts, any class with a write(const char *, size_t) member is a stream
    CountingStream countingStream;
    msgpack::pack(countingStream, recordValue);
    Utils::printLine("custom stream calls " + std::to_string(countingStream.getCallCount())
                     + ", bytes " + std::to_string(countingStream.getByteCount()));
    checkResult("The custom stream missed bytes",
                countingStream.getByteCount() == record.size(),
                mismatchCount);

    // connect two pair sockets in the process, the receiver waits no longer than a request
    Utils::printLine("== multipart send");
    zmq::context_t context;
    zmq::socket_t sender(context, zmq::socket_type::pair);
    zmq::socket_t receiver(context, zmq::socket_type::pair);
    sender.set(zmq::sockopt::linger, 0);
    receiver.set(zmq::sockopt::linger, 0);
    receiver.set(zmq::sockopt::rcvtimeo, static_cast<int>(Settings::REQUEST_TIMEOUT_MSEC.count()));
    const std::string endpoint = Endpoint::getInprocEndpoint("example-22");
    receiver.bind(endpoint);
    sender.connect(endpoint);

    // send every chunk of the vrefbuffer as one frame of a multipart message, without joining the chunks
    for (size_t index = 0; index < chunkCount; ++index) {
        const zmq::send_flags flags = index + 1 < chunkCount ? zmq::send_flags::sndmore
                                                             : zmq::send_flags::none;
        const zmq::send_result_t sentSize = sender.send(zmq::const_buffer(chunks[index].iov_base,
                                                                          chunks[index].iov_len),
                                                        flags);
        checkResult("A frame was not sent", sentSize.has_value(), mismatchCount);
    }

    // receive the frames, join them and compare them with the sbuffer bytes
    std::vector<zmq::message_t> frames;
    const zmq::recv_result_t received = zmq::recv_multipart(receiver,
                                                            std::back_inserter(frames),
                                                            zmq::recv_flags::none);
    checkResult("No message arrived", received.has_value(), mismatchCount);
    std::string joined;
    std::for_each(frames.cbegin(), frames.cend(), [&joined](const zmq::message_t &frame) {
        joined.append(frame.data<char>(), frame.size());
    });
    Utils::printLine("multipart frames " + std::to_string(frames.size()) + ", bytes "
                     + std::to_string(joined.size()));
    checkResult("The joined frames differ from the sbuffer bytes", joined == record, mismatchCount);

    // print the first bytes of the record as hex
    static constexpr size_t shownSize = 12;
    Utils::printLine("record "
                     + Utils::getHexText(reinterpret_cast<const uint8_t *>(joined.data()),
                                         std::min(joined.size(), shownSize))
                     + " ...");

    // the library packs into one buffer
    Utils::printLine(
        "netcom packs with MessageWriter into an sbuffer, the library has no stream class of "
        "its own");

    // every pack call must have written the expected bytes
    if (mismatchCount != 0) {
        Utils::logWarning("Some pack calls wrote other bytes");
        return 1;
    }

    // report that every call matched
    Utils::printLine("every pack call wrote the expected bytes");

    // example finished successfully
    return 0;
}

void printPacked(const std::string &label,
                 msgpack::sbuffer &buffer,
                 const std::string &expectedHex,
                 size_t &mismatchCount)
{
    using namespace netcom;

    // print the label padded to its column and the bytes of the buffer as upper case hex text
    static constexpr size_t labelWidth = 29;
    const std::string hexText = Utils::getHexText(reinterpret_cast<const uint8_t *>(buffer.data()),
                                                  buffer.size());
    Utils::printLine(label + std::string(labelWidth - std::min(label.size(), labelWidth), ' ')
                     + hexText);
    const std::string warningMessage = "Bytes of " + label + " differ, expected " + expectedHex;
    checkResult(warningMessage, hexText == expectedHex, mismatchCount);

    // clear the buffer for the next call
    buffer.clear();
}

void checkResult(const std::string &warning, const bool correct, size_t &mismatchCount)
{
    using namespace netcom;

    // a correct result needs no warning
    if (correct) {
        return;
    }

    // warn and count the mismatch
    Utils::logWarning(warning);
    ++mismatchCount;
}

std::tuple<std::string, msgpack::type::raw_ref> getRecord(const std::string &payload)
{
    // expose the title and a bin that points at the payload without a copy
    return std::make_tuple(std::string("title"),
                           msgpack::type::raw_ref(payload.data(),
                                                  static_cast<uint32_t>(payload.size())));
}

std::string getFilePath(const std::string &programPath)
{
    // a program path without a directory means the working directory
    static const std::string fileName = "pack.msgpack";
    const size_t separator = programPath.find_last_of("/\\");
    if (separator == std::string::npos) {
        return fileName;
    }

    // expose the file name in the directory of the program
    return programPath.substr(0, separator + 1) + fileName;
}

bool writeFile(const std::string &path, const std::string &payload)
{
    using namespace netcom;

    // file must open in binary mode, so that Windows keeps the byte 0x0A as it is
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return false;
    }

    // write through an fbuffer and close the file
    msgpack::fbuffer fileBuffer(file);
    msgpack::pack(fileBuffer, getRecord(payload));
    const bool closed = std::fclose(file) == 0;

    // print the name of the file
    Utils::printLine("wrote " + path);
    return closed;
}
