#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include <msgpack.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Utils.h"

class DepthVisitor final : public msgpack::null_visitor
{
public:
    /*
     * Visitor that counts the nodes and the nesting of a message and stops the parser above a maximum depth.
     */
    explicit DepthVisitor(const size_t maximumDepth)
        : maximumDepth(maximumDepth)
        , depth(0)
        , deepestLevel(0)
        , nodeCount(0)
    {}
    ~DepthVisitor() = default;

    // delete copy constructor and copy assignment operator
    DepthVisitor(const DepthVisitor &) = delete;
    DepthVisitor &operator=(const DepthVisitor &) = delete;

    // delete move constructor and move assignment operator
    DepthVisitor(DepthVisitor &&) = delete;
    DepthVisitor &operator=(DepthVisitor &&) = delete;

public:
    /*
     * Count a nil node.
     */
    [[nodiscard]] bool visit_nil()
    {
        // count the node and go on
        this->countNode();
        return true;
    }

    /*
     * Count a boolean node.
     */
    [[nodiscard]] bool visit_boolean([[maybe_unused]] const bool value)
    {
        // count the node and go on
        this->countNode();
        return true;
    }

    /*
     * Count a positive integer node.
     */
    [[nodiscard]] bool visit_positive_integer([[maybe_unused]] const uint64_t value)
    {
        // count the node and go on
        this->countNode();
        return true;
    }

    /*
     * Count a negative integer node.
     */
    [[nodiscard]] bool visit_negative_integer([[maybe_unused]] const int64_t value)
    {
        // count the node and go on
        this->countNode();
        return true;
    }

    /*
     * Count a float 32 node.
     */
    [[nodiscard]] bool visit_float32([[maybe_unused]] const float value)
    {
        // count the node and go on
        this->countNode();
        return true;
    }

    /*
     * Count a float 64 node.
     */
    [[nodiscard]] bool visit_float64([[maybe_unused]] const double value)
    {
        // count the node and go on
        this->countNode();
        return true;
    }

    /*
     * Count a str node.
     */
    [[nodiscard]] bool visit_str([[maybe_unused]] const char *data,
                                 [[maybe_unused]] const uint32_t size)
    {
        // count the node and go on
        this->countNode();
        return true;
    }

    /*
     * Count a bin node.
     */
    [[nodiscard]] bool visit_bin([[maybe_unused]] const char *data,
                                 [[maybe_unused]] const uint32_t size)
    {
        // count the node and go on
        this->countNode();
        return true;
    }

    /*
     * Count an ext node, the data starts with the type byte, which the size counts, a size_t since msgpack-c 9.0.0.
     */
    [[nodiscard]] bool visit_ext([[maybe_unused]] const char *data,
                                 [[maybe_unused]] const size_t size)
    {
        // count the node and go on
        this->countNode();
        return true;
    }

    /*
     * Count an array node and enter its level.
     */
    [[nodiscard]] bool start_array([[maybe_unused]] const uint32_t size)
    {
        // enter the level
        return this->enter();
    }

    /*
     * Leave the level of the array.
     */
    [[nodiscard]] bool end_array()
    {
        // leave the level
        --this->depth;
        return true;
    }

    /*
     * Count a map node and enter its level.
     */
    [[nodiscard]] bool start_map([[maybe_unused]] const uint32_t size)
    {
        // enter the level
        return this->enter();
    }

    /*
     * Leave the level of the map.
     */
    [[nodiscard]] bool end_map()
    {
        // leave the level
        --this->depth;
        return true;
    }

    /*
     * Get the deepest nesting that the parser reached.
     */
    [[nodiscard]] size_t getDeepestLevel() const
    {
        // expose the deepest level
        return this->deepestLevel;
    }

    /*
     * Get the number of nodes that the parser visited.
     */
    [[nodiscard]] size_t getNodeCount() const
    {
        // expose the node count
        return this->nodeCount;
    }

private:
    /*
     * Count a node.
     */
    void countNode()
    {
        // count the node
        ++this->nodeCount;
    }

    /*
     * Count a container, enter one more level and stop above the maximum.
     */
    [[nodiscard]] bool enter()
    {
        // count the container and the level
        ++this->nodeCount;
        ++this->depth;
        this->deepestLevel = std::max(this->deepestLevel, this->depth);

        // go on while the depth is allowed
        return this->depth <= this->maximumDepth;
    }

private:
    const size_t maximumDepth; // deepest nesting that is allowed
    size_t depth;              // current nesting
    size_t deepestLevel;       // deepest nesting reached
    size_t nodeCount;          // number of nodes visited
};

/*
 * Parse the arguments outside the options, none or "split BYTES" with a positive number of bytes.
 * Get false with the reason when the arguments are wrong.
 */
[[nodiscard]] bool parseArguments(const std::vector<std::string> &arguments,
                                  size_t &chunkSize,
                                  std::string &reason);

/*
 * Feed the unpacker with the bytes of the stream in chunks and print every message that completes.
 */
[[nodiscard]] size_t feedChunks(msgpack::unpacker &unpacker,
                                const std::string &stream,
                                size_t chunkSize);

/*
 * Get the number of messages that the unpacker takes from the bytes and the name of the exception that ends them.
 */
[[nodiscard]] std::string getStreamResult(const std::string &bytes);

/*
 * Get the bytes of hex text such as "92 01 C0".
 */
[[nodiscard]] std::string getBytes(const std::string &hexText);

/*
 * Print a line of a step and count a mismatch with a warning when the result is wrong.
 */
void printResult(const std::string &line, bool correct, size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_24_msgpack_stream_visitor", "");
    commandLine.setArguments("[split BYTES]", 0, 2);
    commandLine.addNote("split BYTES feeds the stream to the unpacker in chunks of that size.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // command line must be empty or "split BYTES"
    size_t chunkSize = 0;
    std::string reason;
    if (!parseArguments(commandLine.getArguments(), chunkSize, reason)) {
        return commandLine.refuse(reason);
    }

    // pack three messages into one stream
    size_t mismatchCount = 0;
    msgpack::sbuffer packed;
    std::map<std::string, int32_t> map;
    map.emplace("a", 1);
    map.emplace("b", 2);
    msgpack::pack(packed, map);
    msgpack::pack(packed, std::make_tuple(1, std::string("two"), true));
    msgpack::pack(packed, std::string(40, 'z'));
    const std::string stream(packed.data(), packed.size());

    // feed the stream in chunks, the messages come out once each and in order whatever the chunk size
    Utils::printLine("== stream of " + std::to_string(stream.size()) + " bytes in chunks of "
                     + std::to_string(chunkSize));
    msgpack::unpacker unpacker;
    const size_t messageCount = feedChunks(unpacker, stream, chunkSize);
    printResult("messages " + std::to_string(messageCount), messageCount == 3, mismatchCount);

    // the reserved byte ends the stream, the unpacker throws and is not used again
    Utils::printLine("== a bad byte");
    const std::string streamResult = getStreamResult(getBytes("01 C1"));
    printResult("unpacker throws " + streamResult,
                streamResult == "parse_error after 1 message",
                mismatchCount);

    // a visitor sees the nodes without building an object
    Utils::printLine("== visitor");
    static constexpr size_t allowedDepth = 8;
    const std::string document = getBytes("92 01 81 A1 61 C3");
    DepthVisitor visitor(allowedDepth);
    const bool parsed = msgpack::parse(document.data(), document.size(), visitor);
    printResult("nodes " + std::to_string(visitor.getNodeCount()) + ", deepest level "
                    + std::to_string(visitor.getDeepestLevel()),
                parsed && visitor.getNodeCount() == 5 && visitor.getDeepestLevel() == 2,
                mismatchCount);

    // a visitor sees seven scalar values in one array: nil, -1, float 32, float 64, bin, ext and str
    const std::string families = getBytes(
        "97 C0 FF CA 40 20 00 00 CB 3F F8 00 00 00 00 00 00 C4 01 00 D4 05 07 A1 61");
    DepthVisitor familyVisitor(allowedDepth);
    const bool familiesParsed = msgpack::parse(families.data(), families.size(), familyVisitor);
    printResult("seven scalars: nodes " + std::to_string(familyVisitor.getNodeCount()),
                familiesParsed && familyVisitor.getNodeCount() == 8,
                mismatchCount);

    // a visitor ends the parse by answering false
    static constexpr size_t strictDepth = 1;
    DepthVisitor strictVisitor(strictDepth);
    const bool refused = !msgpack::parse(document.data(), document.size(), strictVisitor);
    printResult("allowed depth " + std::to_string(strictDepth)
                    + (refused ? " stops" : " does not stop") + " the parse at level "
                    + std::to_string(strictVisitor.getDeepestLevel()),
                refused && strictVisitor.getDeepestLevel() == 2,
                mismatchCount);

    // the library reads a stream with its own reader
    Utils::printLine("netcom catches the exception only in MessageReader and MessageStreamReader "
                     "and returns a status");

    // every message must have arrived once
    if (mismatchCount != 0) {
        Utils::logWarning("Some messages are wrong");
        return 1;
    }

    // report that every message matched
    Utils::printLine("every message arrived once");

    // example finished successfully
    return 0;
}

bool parseArguments(const std::vector<std::string> &arguments,
                    size_t &chunkSize,
                    std::string &reason)
{
    using namespace netcom;

    // no argument feeds 7 bytes at a time
    static constexpr size_t defaultChunkSize = 7;
    if (arguments.empty()) {
        chunkSize = defaultChunkSize;
        return true;
    }

    // the only arguments are "split BYTES"
    static constexpr size_t splitArgumentCount = 2;
    if (arguments.size() != splitArgumentCount || arguments.front() != "split") {
        reason = "expected no argument or split BYTES";
        return false;
    }

    // the number of bytes must be positive
    uint32_t value = 0;
    if (!Utils::parseUint32(arguments.back(), value) || value == 0) {
        reason = "the BYTES of split must be a positive number, got " + arguments.back();
        return false;
    }

    // arguments parsed successfully
    chunkSize = value;
    return true;
}

size_t feedChunks(msgpack::unpacker &unpacker, const std::string &stream, const size_t chunkSize)
{
    using namespace netcom;

    // hand the bytes over chunk by chunk
    size_t messageCount = 0;
    size_t position = 0;
    while (position < stream.size()) {
        const size_t size = std::min(chunkSize, stream.size() - position);
        unpacker.reserve_buffer(size);
        std::copy(stream.cbegin() + static_cast<std::ptrdiff_t>(position),
                  stream.cbegin() + static_cast<std::ptrdiff_t>(position + size),
                  unpacker.buffer());
        unpacker.buffer_consumed(size);
        position += size;

        // take every message that is complete now
        msgpack::object_handle handle;
        while (unpacker.next(handle)) {
            std::ostringstream text;
            text << handle.get();
            ++messageCount;
            Utils::printLine("  after " + std::to_string(position) + " bytes: message "
                             + std::to_string(messageCount) + " " + text.str());
        }
    }

    // expose the number of messages
    return messageCount;
}

std::string getStreamResult(const std::string &bytes)
{
    // feed all bytes at once
    msgpack::unpacker unpacker;
    unpacker.reserve_buffer(bytes.size());
    std::copy(bytes.cbegin(), bytes.cend(), unpacker.buffer());
    unpacker.buffer_consumed(bytes.size());

    // take the messages until the unpacker needs more bytes or throws
    size_t messageCount = 0;
    try {
        msgpack::object_handle handle;
        while (unpacker.next(handle)) {
            ++messageCount;
        }
    }

    // bytes are not MessagePack
    catch ([[maybe_unused]] const msgpack::parse_error &error) {
        return "parse_error after " + std::to_string(messageCount) + " message";
    }

    // no exception
    return "no exception after " + std::to_string(messageCount) + " message";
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
