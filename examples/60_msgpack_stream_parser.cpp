#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

#include <msgpack.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/CRC32.h"
#include "../core/include/Utils.h"

#if NETCOM_EXAMPLE_COUNTS_MALLOC
#include <malloc.h>

/*
 * NOTE: msgpack-c takes its buffers and zones from malloc, realloc and free, not from operator new.
 * The example follows the bytes it holds through the --wrap option of the GNU linker, as example 59 counts its calls.
 */
extern "C" {
void *__real_malloc(size_t size);
void *__real_realloc(void *memory, size_t size);
void __real_free(void *memory);
void *__wrap_malloc(size_t size);
void *__wrap_realloc(void *memory, size_t size);
void __wrap_free(void *memory);
}
#endif

class MockJsonSink final
{
public:
    /*
     * Destination of the JSON text: the standard output, or only a CRC32 and a byte count to compare two converters.
     */
    explicit MockJsonSink(const bool printing)
        : printing(printing)
        , failed(false)
        , crc(0)
        , size(0)
    {}
    ~MockJsonSink() = default;

    // delete copy constructor and copy assignment operator
    MockJsonSink(const MockJsonSink &) = delete;
    MockJsonSink &operator=(const MockJsonSink &) = delete;

    // delete move constructor and move assignment operator
    MockJsonSink(MockJsonSink &&) = delete;
    MockJsonSink &operator=(MockJsonSink &&) = delete;

public:
    /*
     * Take a piece of JSON text, a line may come in several pieces.
     */
    void write(const std::string &text)
    {
        // print the piece or fold it into the CRC32
        if (this->printing) {
            if (std::fwrite(text.data(), 1, text.size(), stdout) != text.size()) {
                this->failed = true;
            }
        }
        this->crc = netcom::CRC32::getCRC32(this->crc,
                                            reinterpret_cast<const uint8_t *>(text.data()),
                                            text.size());
        this->size += text.size();
    }

    /*
     * Get the CRC32 of the text taken so far.
     */
    [[nodiscard]] uint32_t getCRC() const
    {
        // expose the CRC32
        return this->crc;
    }

    /*
     * Get the number of bytes of text taken so far.
     */
    [[nodiscard]] uint64_t getSize() const
    {
        // expose the size
        return this->size;
    }

    /*
     * Flush the standard output and tell whether every piece of text reached it.
     */
    [[nodiscard]] bool getWritten()
    {
        // a full disk or a closed pipe fails the write or the flush
        if (this->printing && std::fflush(stdout) != 0) {
            this->failed = true;
        }
        return !this->failed;
    }

private:
    bool printing; // whether the text goes to the standard output
    bool failed;   // whether a write to the standard output failed
    uint32_t crc;  // CRC32 of the text
    uint64_t size; // bytes of the text
};

class MockJsonWriter final
{
public:
    /*
     * Writer of JSON text into a sink, shared by the visitor and the object tree walk so that both write the same text.
     * It hands its text to the sink at the flush size, so only a large str, bin or ext takes it far past that size.
     * A str is a JSON string, a bin a string of hex digits, an ext an array of its type and the hex digits of its data.
     * A NaN or an infinity is null, a map key that is not a str is written in quotes.
     */
    explicit MockJsonWriter(MockJsonSink &jsonSink)
        : jsonSink(jsonSink)
        , text()
        , itemCounts()
        , keyPending(false)
    {}
    ~MockJsonWriter() = default;

    // delete copy constructor and copy assignment operator
    MockJsonWriter(const MockJsonWriter &) = delete;
    MockJsonWriter &operator=(const MockJsonWriter &) = delete;

    // delete move constructor and move assignment operator
    MockJsonWriter(MockJsonWriter &&) = delete;
    MockJsonWriter &operator=(MockJsonWriter &&) = delete;

public:
    /*
     * Write a scalar given as JSON text, in quotes when it is a map key.
     */
    void writeScalar(const std::string &scalarText)
    {
        // a key must be a JSON string
        this->append(this->keyPending ? "\"" + scalarText + "\"" : scalarText);
        this->keyPending = false;
    }

    /*
     * Write a str value as a JSON string.
     */
    void writeString(const char *data, const size_t size)
    {
        // escape the quote, the backslash and the control characters
        static constexpr uint8_t firstPrintable = 0x20;
        std::string escaped = "\"";
        for (size_t index = 0; index < size; ++index) {
            const uint8_t character = static_cast<uint8_t>(data[index]);
            if (character == '"' || character == '\\') {
                escaped += '\\';
                escaped += static_cast<char>(character);
            } else if (character < firstPrintable) {
                escaped += "\\u00" + netcom::Utils::getHexText(character, 2);
            } else {
                escaped += static_cast<char>(character);
            }
        }
        this->append(escaped + "\"");
        this->keyPending = false;
    }

    /*
     * Write bytes as a JSON string of hex digits.
     */
    void writeBytes(const char *data, const size_t size)
    {
        // two digits per byte
        std::string digits = "\"";
        for (size_t index = 0; index < size; ++index) {
            digits += netcom::Utils::getHexText(static_cast<uint8_t>(data[index]), 2);
        }
        this->append(digits + "\"");
        this->keyPending = false;
    }

    /*
     * Write a float as JSON number with the digits that bring it back, null for a NaN or an infinity.
     */
    void writeFloat(const double value, const int digitCount)
    {
        // JSON has no NaN and no infinity
        if (!std::isfinite(value)) {
            this->writeScalar("null");
            return;
        }
        std::ostringstream stream;
        stream << std::setprecision(digitCount) << value;
        this->writeScalar(stream.str());
    }

    /*
     * Open an array or a map with its bracket.
     */
    void open(const std::string &bracket)
    {
        // a container as a key is written as it is, JSON has no such key
        this->keyPending = false;
        this->itemCounts.push_back(0);
        this->append(bracket);
    }

    /*
     * Separate an item or a map key from the previous one, the next scalar is a key when the item is a key.
     */
    void separate(const bool key)
    {
        // every item except the first one of its container gets a comma
        if (this->itemCounts.back() != 0) {
            this->append(",");
        }
        ++this->itemCounts.back();
        this->keyPending = key;
    }

    /*
     * Write the colon behind a map key.
     */
    void endKey()
    {
        // the value follows
        this->append(":");
    }

    /*
     * Close an array or a map with its bracket.
     */
    void close(const std::string &bracket)
    {
        // forget the counter of the container
        this->itemCounts.pop_back();
        this->append(bracket);
    }

    /*
     * End the line of a record when no container is open, and hand the rest of the text to the sink.
     */
    void endRecord()
    {
        // a record is complete when its outer container is closed
        if (!this->itemCounts.empty()) {
            return;
        }
        this->text += '\n';
        this->flush();
    }

    /*
     * Tell whether a record is open, its outer container not closed yet.
     */
    [[nodiscard]] bool getInsideRecord() const
    {
        // a container is open
        return !this->itemCounts.empty();
    }

    /*
     * Hand the text to the sink.
     */
    void flush()
    {
        // write and forget the text
        this->jsonSink.write(this->text);
        this->text.clear();
    }

private:
    /*
     * Append text and hand it to the sink when it passes the flush size.
     */
    void append(const std::string &part)
    {
        // hand on the text at the flush size, one large part may pass it first
        static constexpr size_t flushSize = 65536;
        this->text += part;
        if (this->text.size() >= flushSize) {
            this->flush();
        }
    }

private:
    MockJsonSink &jsonSink;         // destination of the text
    std::string text;               // text that is not handed to the sink yet
    std::vector<size_t> itemCounts; // number of items in every open container
    bool keyPending;                // whether the next scalar is a map key
};

class MockJsonVisitor final : public msgpack::null_visitor
{
public:
    /*
     * Visitor of the streaming parser that writes every value as JSON at once, without an object tree.
     * It copies every str, bin and ext into the text, so it never points into the buffer of the parser.
     */
    explicit MockJsonVisitor(MockJsonWriter &jsonWriter)
        : jsonWriter(jsonWriter)
        , errorOffset(0)
        , failed(false)
    {}
    ~MockJsonVisitor() = default;

    // delete copy constructor and copy assignment operator
    MockJsonVisitor(const MockJsonVisitor &) = delete;
    MockJsonVisitor &operator=(const MockJsonVisitor &) = delete;

    // delete move constructor and move assignment operator
    MockJsonVisitor(MockJsonVisitor &&) = delete;
    MockJsonVisitor &operator=(MockJsonVisitor &&) = delete;

public:
    /*
     * Write a nil value, the end of a record when it stands alone.
     */
    [[nodiscard]] bool visit_nil()
    {
        // write the text
        this->jsonWriter.writeScalar("null");
        this->jsonWriter.endRecord();
        return true;
    }

    /*
     * Write a boolean value.
     */
    [[nodiscard]] bool visit_boolean(const bool value)
    {
        // write the text
        this->jsonWriter.writeScalar(value ? "true" : "false");
        this->jsonWriter.endRecord();
        return true;
    }

    /*
     * Write a positive integer value.
     */
    [[nodiscard]] bool visit_positive_integer(const uint64_t value)
    {
        // write the text
        this->jsonWriter.writeScalar(std::to_string(value));
        this->jsonWriter.endRecord();
        return true;
    }

    /*
     * Write a negative integer value.
     */
    [[nodiscard]] bool visit_negative_integer(const int64_t value)
    {
        // write the text
        this->jsonWriter.writeScalar(std::to_string(value));
        this->jsonWriter.endRecord();
        return true;
    }

    /*
     * Write a float 32 value.
     */
    [[nodiscard]] bool visit_float32(const float value)
    {
        // nine digits bring a float back
        static constexpr int floatDigitCount = 9;
        this->jsonWriter.writeFloat(static_cast<double>(value), floatDigitCount);
        this->jsonWriter.endRecord();
        return true;
    }

    /*
     * Write a float 64 value.
     */
    [[nodiscard]] bool visit_float64(const double value)
    {
        // seventeen digits bring a double back
        static constexpr int doubleDigitCount = 17;
        this->jsonWriter.writeFloat(value, doubleDigitCount);
        this->jsonWriter.endRecord();
        return true;
    }

    /*
     * Write a str value.
     */
    [[nodiscard]] bool visit_str(const char *data, const uint32_t size)
    {
        // write the text
        this->jsonWriter.writeString(data, size);
        this->jsonWriter.endRecord();
        return true;
    }

    /*
     * Write a bin value.
     */
    [[nodiscard]] bool visit_bin(const char *data, const uint32_t size)
    {
        // write the text
        this->jsonWriter.writeBytes(data, size);
        this->jsonWriter.endRecord();
        return true;
    }

    /*
     * Write an ext value as its type and its data, the first byte of the data is the type.
     */
    [[nodiscard]] bool visit_ext(const char *data, const size_t size)
    {
        // write the text
        this->jsonWriter.open("[");
        this->jsonWriter.separate(false);
        this->jsonWriter.writeScalar(std::to_string(static_cast<int>(static_cast<int8_t>(data[0]))));
        this->jsonWriter.separate(false);
        this->jsonWriter.writeBytes(data + 1, size - 1);
        this->jsonWriter.close("]");
        this->jsonWriter.endRecord();
        return true;
    }

    /*
     * Open an array.
     */
    [[nodiscard]] bool start_array([[maybe_unused]] const uint32_t size)
    {
        // write the text
        this->jsonWriter.open("[");
        return true;
    }

    /*
     * Separate an array item.
     */
    [[nodiscard]] bool start_array_item()
    {
        // write the text
        this->jsonWriter.separate(false);
        return true;
    }

    /*
     * Close an array.
     */
    [[nodiscard]] bool end_array()
    {
        // write the text
        this->jsonWriter.close("]");
        this->jsonWriter.endRecord();
        return true;
    }

    /*
     * Open a map.
     */
    [[nodiscard]] bool start_map([[maybe_unused]] const uint32_t size)
    {
        // write the text
        this->jsonWriter.open("{");
        return true;
    }

    /*
     * Separate a map key.
     */
    [[nodiscard]] bool start_map_key()
    {
        // write the text
        this->jsonWriter.separate(true);
        return true;
    }

    /*
     * Write the colon behind a map key.
     */
    [[nodiscard]] bool end_map_key()
    {
        // write the text
        this->jsonWriter.endKey();
        return true;
    }

    /*
     * Close a map.
     */
    [[nodiscard]] bool end_map()
    {
        // write the text
        this->jsonWriter.close("}");
        this->jsonWriter.endRecord();
        return true;
    }

    /*
     * Keep the offset of a byte that is no MessagePack, counted in the buffer of the parser.
     */
    void parse_error([[maybe_unused]] const size_t parsedOffset, const size_t byteOffset)
    {
        // remember the failure
        this->errorOffset = byteOffset;
        this->failed = true;
    }

    /*
     * Tell whether a byte was no MessagePack.
     */
    [[nodiscard]] bool getFailed() const
    {
        // expose the flag
        return this->failed;
    }

    /*
     * Get the offset of the byte that was no MessagePack, in the buffer of the parser.
     */
    [[nodiscard]] size_t getErrorOffset() const
    {
        // expose the offset
        return this->errorOffset;
    }

private:
    MockJsonWriter &jsonWriter; // writer of the text
    size_t errorOffset;         // offset of the bad byte in the buffer of the parser
    bool failed;                // whether a byte was no MessagePack
};

class MockBufferHook final
{
public:
    /*
     * Hook of the referenced buffers, never called: the JSON visitor copies every value out of the buffer.
     */
    MockBufferHook() = default;
    ~MockBufferHook() = default;

    // delete copy constructor and copy assignment operator
    MockBufferHook(const MockBufferHook &) = delete;
    MockBufferHook &operator=(const MockBufferHook &) = delete;

    // delete move constructor and move assignment operator
    MockBufferHook(MockBufferHook &&) = delete;
    MockBufferHook &operator=(MockBufferHook &&) = delete;

public:
    /*
     * Drop the reference of a buffer, which frees it.
     */
    void operator()(char *buffer) const
    {
        // the parser hands the buffer over only to a referencing visitor
        msgpack::detail::decr_count(buffer);
    }
};

class MockJsonParser final : public msgpack::parser<MockJsonParser, MockBufferHook>
{
public:
    /*
     * Streaming parser of msgpack-c with the JSON visitor, fed in chunks of any size.
     */
    MockJsonParser(MockBufferHook &bufferHook, MockJsonWriter &jsonWriter, const size_t initialSize)
        : msgpack::parser<MockJsonParser, MockBufferHook>(bufferHook, initialSize)
        , jsonVisitor(jsonWriter)
    {}
    ~MockJsonParser() = default;

    // delete copy constructor and copy assignment operator
    MockJsonParser(const MockJsonParser &) = delete;
    MockJsonParser &operator=(const MockJsonParser &) = delete;

    // delete move constructor and move assignment operator
    MockJsonParser(MockJsonParser &&) = delete;
    MockJsonParser &operator=(MockJsonParser &&) = delete;

public:
    /*
     * Get the visitor, the parser calls it for every value.
     */
    [[nodiscard]] MockJsonVisitor &visitor()
    {
        // expose the visitor
        return this->jsonVisitor;
    }

    /*
     * Tell the parser that the visitor never points into its buffer, so it may reuse the buffer.
     */
    [[nodiscard]] bool referenced() const
    {
        // the visitor copies every value
        return this->jsonVisitor.referenced();
    }

    /*
     * Pass the flag on to the visitor, which never points into the buffer.
     */
    void set_referenced(const bool pointsIntoBuffer)
    {
        // pass the flag on to the visitor
        this->jsonVisitor.set_referenced(pointsIntoBuffer);
    }

private:
    MockJsonVisitor jsonVisitor; // visitor of every value
};

/*
 * Bytes that malloc holds for the example and msgpack-c, and their peak since the last reset.
 */
struct MockHeldBytes
{
    std::atomic<int64_t> current; // bytes held now
    std::atomic<int64_t> peak;    // largest value of current since the last reset
};

/*
 * Result of converting one recording with one converter.
 */
struct MockConversion
{
    bool complete;     // whether every byte was a complete record
    uint64_t records;  // records converted
    uint32_t crc;      // CRC32 of the JSON text
    uint64_t textSize; // bytes of the JSON text
    int64_t peakBytes; // peak of the bytes held above the bytes held at the start
};

/*
 * Get the bytes held through malloc, created at the first use.
 */
[[nodiscard]] MockHeldBytes &getHeldBytes();

/*
 * Start a new peak at the bytes held now and get them.
 */
[[nodiscard]] int64_t resetPeak();

/*
 * Get a recording of fleet batches: a stream of records [sequence, wall time, device, samples].
 * A sample is [index, sensor name, value, good].
 */
[[nodiscard]] std::string getRecording(uint32_t recordCount, uint32_t sampleCount);

/*
 * Convert a recording to JSON lines with the streaming parser, fed in chunks.
 */
[[nodiscard]] MockConversion convertWithParser(const std::string &recording,
                                               size_t chunkSize,
                                               MockJsonSink &jsonSink);

/*
 * Convert a recording to JSON lines with the unpacker of msgpack-c, an object tree per record, fed in chunks.
 */
[[nodiscard]] MockConversion convertWithUnpacker(const std::string &recording,
                                                 size_t chunkSize,
                                                 MockJsonSink &jsonSink);

/*
 * Write an object tree as JSON.
 */
void writeObject(const msgpack::object &object, MockJsonWriter &jsonWriter);

/*
 * Convert a recording file to JSON lines on the standard output and report on the standard error.
 */
[[nodiscard]] int convertFile(const std::string &path, size_t chunkSize);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

#if NETCOM_EXAMPLE_COUNTS_MALLOC
void *__wrap_malloc(const size_t size)
{
    // allocate and add the usable size
    void *memory = __real_malloc(size);
    if (memory != nullptr) {
        MockHeldBytes &heldBytes = getHeldBytes();
        const int64_t current = heldBytes.current += static_cast<int64_t>(
            malloc_usable_size(memory));
        if (current > heldBytes.peak.load()) {
            heldBytes.peak = current;
        }
    }
    return memory;
}

void *__wrap_realloc(void *memory, const size_t size)
{
    // take the old size away and add the new one
    const size_t oldSize = memory == nullptr ? 0 : malloc_usable_size(memory);
    void *newMemory = __real_realloc(memory, size);
    if (newMemory != nullptr) {
        MockHeldBytes &heldBytes = getHeldBytes();
        const int64_t current = heldBytes.current += static_cast<int64_t>(
                                                         malloc_usable_size(newMemory))
                                                     - static_cast<int64_t>(oldSize);
        if (current > heldBytes.peak.load()) {
            heldBytes.peak = current;
        }
    }
    return newMemory;
}

void __wrap_free(void *memory)
{
    // take the usable size away
    if (memory != nullptr) {
        getHeldBytes().current -= static_cast<int64_t>(malloc_usable_size(memory));
    }
    __real_free(memory);
}
#endif

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t defaultChunkSize = 4096;
    static constexpr uint64_t minimumChunkSize = 64;
    static constexpr uint64_t maximumChunkSize = 16777216;
    CommandLine::CommandLine commandLine("netcom_example_60_msgpack_stream_parser", "");
    commandLine.setArguments("[RECORDING]", 0, 1);
    commandLine.addNumberOption("--chunk",
                                "BYTES",
                                "bytes read and fed at a time, from 64",
                                defaultChunkSize,
                                minimumChunkSize,
                                maximumChunkSize);
    commandLine.addFlag(
        "--csv",
        "print samples_per_record,record_bytes,parser_peak,unpacker_peak lines for a chart");
    commandLine.addNote(
        "RECORDING is a file of MessagePack records, such as a journal of example 29 or a fleet "
        "recording: its JSON lines go to the standard output, the report to the standard error.");
    commandLine.addNote(
        "Without RECORDING the example converts generated recordings with the parser and the "
        "unpacker and checks itself.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const size_t chunkSize = static_cast<size_t>(commandLine.getNumber("--chunk"));
    const bool csv = commandLine.getFlag("--csv");

    // convert a file when one is named
    if (!commandLine.getArguments().empty()) {
        return convertFile(commandLine.getArguments()[0], chunkSize);
    }

    // the peaks need the wrap of the GNU linker on Linux
    if (!NETCOM_EXAMPLE_COUNTS_MALLOC) {
        Utils::printLine("skipped: following the bytes of malloc needs the --wrap option of the "
                         "GNU linker, which the "
                         "example uses on Linux only");
        return CommonSettings::SUCCEEDED_EXIT_CODE;
    }

    // records of growing size, the same number of each
    static constexpr uint32_t recordCount = 8;
    static constexpr uint32_t smallSampleCount = 16;
    static constexpr uint32_t mediumSampleCount = 512;
    static constexpr uint32_t largeSampleCount = 4096;
    static constexpr uint32_t hugeSampleCount = 32768;
    const std::vector<uint32_t> sampleCounts = {smallSampleCount,
                                                mediumSampleCount,
                                                largeSampleCount,
                                                hugeSampleCount};
    if (csv) {
        Utils::printLine("samples_per_record,record_bytes,parser_peak,unpacker_peak");
    }
    bool sameText = true;
    bool everyRecord = true;
    std::vector<int64_t> parserPeaks;
    std::vector<int64_t> unpackerPeaks;
    for (size_t index = 0; index < sampleCounts.size(); ++index) {
        // convert the same recording with both converters
        const std::string recording = getRecording(recordCount, sampleCounts[index]);
        MockJsonSink parserSink(false);
        const MockConversion parserConversion = convertWithParser(recording, chunkSize, parserSink);
        MockJsonSink unpackerSink(false);
        const MockConversion unpackerConversion = convertWithUnpacker(recording,
                                                                      chunkSize,
                                                                      unpackerSink);
        sameText = sameText && parserConversion.crc == unpackerConversion.crc
                   && parserConversion.textSize == unpackerConversion.textSize;
        everyRecord = everyRecord && parserConversion.complete && unpackerConversion.complete
                      && parserConversion.records == recordCount
                      && unpackerConversion.records == recordCount;
        parserPeaks.push_back(parserConversion.peakBytes);
        unpackerPeaks.push_back(unpackerConversion.peakBytes);

        // print the peaks
        const std::string recordBytes = std::to_string(recording.size() / recordCount);
        if (csv) {
            Utils::printLine(std::to_string(sampleCounts[index]) + "," + recordBytes + ","
                             + std::to_string(parserConversion.peakBytes) + ","
                             + std::to_string(unpackerConversion.peakBytes));
            continue;
        }
        Utils::printLine("records of " + std::to_string(sampleCounts[index]) + " samples ("
                         + recordBytes + " bytes each, " + std::to_string(parserConversion.textSize)
                         + " bytes of JSON): parser peak "
                         + std::to_string(parserConversion.peakBytes) + " bytes, unpacker peak "
                         + std::to_string(unpackerConversion.peakBytes) + " bytes");
    }

    // the parser holds at most two buffers of four chunks while it moves a tail, the unpacker a whole record as a tree
    static constexpr int64_t limitChunkCount = 9;
    const int64_t parserLimit = static_cast<int64_t>(chunkSize) * limitChunkCount;
    const bool parserConstant = *std::max_element(parserPeaks.cbegin(), parserPeaks.cend())
                                < parserLimit;
    const bool unpackerGrows = unpackerPeaks.back() > unpackerPeaks.front() * 2
                               && unpackerPeaks.back() > parserPeaks.back() * 2;
    if (csv) {
        return sameText && everyRecord && parserConstant && unpackerGrows
                   ? CommonSettings::SUCCEEDED_EXIT_CODE
                   : CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine(std::string(sameText ? "PASS" : "FAIL")
                     + " the parser and the unpacker write the same JSON text");
    Utils::printLine(std::string(everyRecord ? "PASS" : "FAIL")
                     + " every record of every recording is converted");
    Utils::printLine(std::string(parserConstant ? "PASS" : "FAIL") + " the parser stays below "
                     + std::to_string(parserLimit) + " bytes, nine chunks, for every record size");
    Utils::printLine(
        std::string(unpackerGrows ? "PASS" : "FAIL")
        + " the unpacker grows with the record: it holds the whole record as an object tree");
    return sameText && everyRecord && parserConstant && unpackerGrows
               ? CommonSettings::SUCCEEDED_EXIT_CODE
               : CommonSettings::FAILED_EXIT_CODE;
}

MockHeldBytes &getHeldBytes()
{
    // the counters live until the end of the program
    static MockHeldBytes heldBytes = {{0}, {0}};

    // expose the counters
    return heldBytes;
}

int64_t resetPeak()
{
    // the peak starts at the bytes held now
    MockHeldBytes &heldBytes = getHeldBytes();
    const int64_t current = heldBytes.current.load();
    heldBytes.peak = current;
    return current;
}

std::string getRecording(const uint32_t recordCount, const uint32_t sampleCount)
{
    // a record is a batch of one device
    static constexpr uint32_t recordFieldCount = 4;
    static constexpr uint32_t sampleFieldCount = 4;
    static constexpr uint64_t startTime = 1765756800000000000;
    static constexpr uint64_t recordPeriod = 1000000000;
    static constexpr double sampleStep = 0.25;
    msgpack::sbuffer buffer;
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    for (uint32_t recordIndex = 0; recordIndex < recordCount; ++recordIndex) {
        packer.pack_array(recordFieldCount);
        packer.pack(recordIndex);
        packer.pack(startTime + recordIndex * recordPeriod);
        packer.pack(std::string("site1.dev000") + std::to_string(recordIndex));
        packer.pack_array(sampleCount);
        for (uint32_t sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex) {
            packer.pack_array(sampleFieldCount);
            packer.pack(sampleIndex);
            packer.pack(std::string("temperature-") + std::to_string(sampleIndex));
            packer.pack(static_cast<double>(sampleIndex) * sampleStep);
            packer.pack(sampleIndex % 2 == 0);
        }
    }
    return std::string(buffer.data(), buffer.size());
}

MockConversion convertWithParser(const std::string &recording,
                                 const size_t chunkSize,
                                 MockJsonSink &jsonSink)
{
    // the parser starts with a buffer of four chunks
    static constexpr size_t bufferChunkCount = 4;
    MockConversion conversion = {false, 0, 0, 0, 0};
    const int64_t startBytes = resetPeak();
    {
        MockJsonWriter jsonWriter(jsonSink);
        MockBufferHook bufferHook;
        MockJsonParser jsonParser(bufferHook, jsonWriter, chunkSize * bufferChunkCount);
        size_t completeSize = 0;
        for (size_t offset = 0; offset < recording.size(); offset += chunkSize) {
            // feed the next chunk and take every record that it completes
            const size_t size = std::min(chunkSize, recording.size() - offset);
            jsonParser.reserve_buffer(size);
            std::memcpy(jsonParser.buffer(), recording.data() + offset, size);
            jsonParser.buffer_consumed(size);
            while (jsonParser.next()) {
                ++conversion.records;
                completeSize = jsonParser.parsed_size();
            }
            if (jsonParser.visitor().getFailed()) {
                break;
            }
        }
        jsonWriter.flush();
        conversion.complete = !jsonParser.visitor().getFailed() && completeSize == recording.size()
                              && !jsonWriter.getInsideRecord();
    }
    conversion.crc = jsonSink.getCRC();
    conversion.textSize = jsonSink.getSize();
    conversion.peakBytes = getHeldBytes().peak.load() - startBytes;
    return conversion;
}

MockConversion convertWithUnpacker(const std::string &recording,
                                   const size_t chunkSize,
                                   MockJsonSink &jsonSink)
{
    // the unpacker starts with the same buffer as the parser
    static constexpr size_t bufferChunkCount = 4;
    MockConversion conversion = {false, 0, 0, 0, 0};
    const int64_t startBytes = resetPeak();
    {
        MockJsonWriter jsonWriter(jsonSink);
        msgpack::unpacker unpacker(nullptr, nullptr, chunkSize * bufferChunkCount);
        msgpack::object_handle handle;
        for (size_t offset = 0; offset < recording.size(); offset += chunkSize) {
            // feed the next chunk and write the tree of every record that it completes
            const size_t size = std::min(chunkSize, recording.size() - offset);
            unpacker.reserve_buffer(size);
            std::memcpy(unpacker.buffer(), recording.data() + offset, size);
            unpacker.buffer_consumed(size);
            while (unpacker.next(handle)) {
                writeObject(handle.get(), jsonWriter);
                jsonWriter.endRecord();
                ++conversion.records;
            }
        }
        jsonWriter.flush();
        conversion.complete = unpacker.parsed_size() == 0 && unpacker.nonparsed_size() == 0;
    }
    conversion.crc = jsonSink.getCRC();
    conversion.textSize = jsonSink.getSize();
    conversion.peakBytes = getHeldBytes().peak.load() - startBytes;
    return conversion;
}

void writeObject(const msgpack::object &object, MockJsonWriter &jsonWriter)
{
    // write the node and its children
    static constexpr int floatDigitCount = 9;
    static constexpr int doubleDigitCount = 17;
    switch (object.type) {
    case msgpack::type::NIL:
        jsonWriter.writeScalar("null");
        break;
    case msgpack::type::BOOLEAN:
        jsonWriter.writeScalar(object.via.boolean ? "true" : "false");
        break;
    case msgpack::type::POSITIVE_INTEGER:
        jsonWriter.writeScalar(std::to_string(object.via.u64));
        break;
    case msgpack::type::NEGATIVE_INTEGER:
        jsonWriter.writeScalar(std::to_string(object.via.i64));
        break;
    case msgpack::type::FLOAT32:
        jsonWriter.writeFloat(static_cast<double>(static_cast<float>(object.via.f64)),
                              floatDigitCount);
        break;
    case msgpack::type::FLOAT64:
        jsonWriter.writeFloat(object.via.f64, doubleDigitCount);
        break;
    case msgpack::type::STR:
        jsonWriter.writeString(object.via.str.ptr, object.via.str.size);
        break;
    case msgpack::type::BIN:
        jsonWriter.writeBytes(object.via.bin.ptr, object.via.bin.size);
        break;
    case msgpack::type::EXT:
        jsonWriter.open("[");
        jsonWriter.separate(false);
        jsonWriter.writeScalar(std::to_string(static_cast<int>(object.via.ext.type())));
        jsonWriter.separate(false);
        jsonWriter.writeBytes(object.via.ext.data(), object.via.ext.size);
        jsonWriter.close("]");
        break;
    case msgpack::type::ARRAY:
        jsonWriter.open("[");
        for (uint32_t index = 0; index < object.via.array.size; ++index) {
            jsonWriter.separate(false);
            writeObject(object.via.array.ptr[index], jsonWriter);
        }
        jsonWriter.close("]");
        break;
    case msgpack::type::MAP:
        jsonWriter.open("{");
        for (uint32_t index = 0; index < object.via.map.size; ++index) {
            jsonWriter.separate(true);
            writeObject(object.via.map.ptr[index].key, jsonWriter);
            jsonWriter.endKey();
            writeObject(object.via.map.ptr[index].val, jsonWriter);
        }
        jsonWriter.close("}");
        break;
    default:
        jsonWriter.writeScalar("null");
        break;
    }
}

int convertFile(const std::string &path, const size_t chunkSize)
{
    using namespace netcom;

    // the file must open
    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file) {
        Utils::printErrorLine("cannot open " + path);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // feed the file chunk by chunk, the JSON lines go out as they are written
    static constexpr size_t bufferChunkCount = 4;
    MockJsonSink jsonSink(true);
    MockJsonWriter jsonWriter(jsonSink);
    MockBufferHook bufferHook;
    const int64_t startBytes = resetPeak();
    MockJsonParser jsonParser(bufferHook, jsonWriter, chunkSize * bufferChunkCount);
    uint64_t recordCount = 0;
    uint64_t fileSize = 0;
    uint64_t completeSize = 0;
    while (file && !jsonParser.visitor().getFailed()) {
        jsonParser.reserve_buffer(chunkSize);
        file.read(jsonParser.buffer(), static_cast<std::streamsize>(chunkSize));
        const size_t size = static_cast<size_t>(file.gcount());
        jsonParser.buffer_consumed(size);
        fileSize += size;
        while (jsonParser.next()) {
            ++recordCount;
            completeSize = jsonParser.parsed_size();
        }
    }
    jsonWriter.flush();
    const bool written = jsonSink.getWritten();

    // report the records, the peak and a damaged or torn tail
    const std::string peakText = NETCOM_EXAMPLE_COUNTS_MALLOC
                                     ? ", peak "
                                           + std::to_string(getHeldBytes().peak.load() - startBytes)
                                           + " bytes held through malloc"
                                     : "";
    Utils::printErrorLine("converted " + std::to_string(recordCount) + " records of "
                          + std::to_string(fileSize) + " bytes to "
                          + std::to_string(jsonSink.getSize()) + " bytes of JSON lines" + peakText);
    if (!written) {
        Utils::printErrorLine("the standard output did not take every line");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    if (jsonParser.visitor().getFailed()) {
        Utils::printErrorLine("a byte at offset " + std::to_string(jsonParser.parsed_size())
                              + " is no MessagePack");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    if (completeSize != fileSize || jsonWriter.getInsideRecord()) {
        Utils::printErrorLine(jsonWriter.getInsideRecord()
                                  ? "the file ends inside a record, its last line is not complete"
                                  : "the file ends inside a record");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
