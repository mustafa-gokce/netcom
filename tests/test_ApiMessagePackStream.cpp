#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>
#include <msgpack.hpp>

#include "../core/include/Utils.h"

using namespace netcom;

namespace {

/*
 * Message as hex text with the family that the first node has.
 */
struct PeekCase
{
    std::string hexText; // message as hex text
    std::string family;  // expected family of the first node
};

class EventVisitor final : public msgpack::null_visitor
{
public:
    /*
     * Visitor that records one line per callback and stops the parser after a number of callbacks.
     */
    explicit EventVisitor(const size_t stopCount)
        : stopCount(stopCount)
    {}
    ~EventVisitor() = default;

    // delete copy constructor and copy assignment operator
    EventVisitor(const EventVisitor &) = delete;
    EventVisitor &operator=(const EventVisitor &) = delete;

    // delete move constructor and move assignment operator
    EventVisitor(EventVisitor &&) = delete;
    EventVisitor &operator=(EventVisitor &&) = delete;

public:
    /*
     * Record the call of visit_nil.
     */
    [[nodiscard]] bool visit_nil()
    {
        // record the call
        return this->record("visit_nil");
    }

    /*
     * Record the call of visit_boolean.
     */
    [[nodiscard]] bool visit_boolean(const bool value)
    {
        // record the call
        return this->record(value ? "visit_boolean true" : "visit_boolean false");
    }

    /*
     * Record the call of visit_positive_integer.
     */
    [[nodiscard]] bool visit_positive_integer(const uint64_t value)
    {
        // record the call
        return this->record("visit_positive_integer " + std::to_string(value));
    }

    /*
     * Record the call of visit_negative_integer.
     */
    [[nodiscard]] bool visit_negative_integer(const int64_t value)
    {
        // record the call
        return this->record("visit_negative_integer " + std::to_string(value));
    }

    /*
     * Record the call of visit_float32.
     */
    [[nodiscard]] bool visit_float32(const float value)
    {
        // record the call
        return this->record("visit_float32 " + Utils::getDecimalText(static_cast<double>(value), 2));
    }

    /*
     * Record the call of visit_float64.
     */
    [[nodiscard]] bool visit_float64(const double value)
    {
        // record the call
        return this->record("visit_float64 " + Utils::getDecimalText(value, 2));
    }

    /*
     * Record the call of visit_str.
     */
    [[nodiscard]] bool visit_str(const char *data, const uint32_t size)
    {
        // record the call
        return this->record("visit_str " + std::string(data, size));
    }

    /*
     * Record the call of visit_bin.
     */
    [[nodiscard]] bool visit_bin(const char *data, const uint32_t size)
    {
        // record the call
        return this->record("visit_bin "
                            + Utils::getHexText(reinterpret_cast<const uint8_t *>(data), size));
    }

    /*
     * Record the call of visit_ext.
     */
    [[nodiscard]] bool visit_ext(const char *data, const size_t size)
    {
        // record the call
        return this->record("visit_ext " + std::to_string(static_cast<int>(data[0])) + " "
                            + std::to_string(size));
    }

    /*
     * Record the call of start_array.
     */
    [[nodiscard]] bool start_array(const uint32_t size)
    {
        // record the call
        return this->record("start_array " + std::to_string(size));
    }

    /*
     * Record the call of start_array_item.
     */
    [[nodiscard]] bool start_array_item()
    {
        // record the call
        return this->record("start_array_item");
    }

    /*
     * Record the call of end_array_item.
     */
    [[nodiscard]] bool end_array_item()
    {
        // record the call
        return this->record("end_array_item");
    }

    /*
     * Record the call of end_array.
     */
    [[nodiscard]] bool end_array()
    {
        // record the call
        return this->record("end_array");
    }

    /*
     * Record the call of start_map.
     */
    [[nodiscard]] bool start_map(const uint32_t size)
    {
        // record the call
        return this->record("start_map " + std::to_string(size));
    }

    /*
     * Record the call of start_map_key.
     */
    [[nodiscard]] bool start_map_key()
    {
        // record the call
        return this->record("start_map_key");
    }

    /*
     * Record the call of end_map_key.
     */
    [[nodiscard]] bool end_map_key()
    {
        // record the call
        return this->record("end_map_key");
    }

    /*
     * Record the call of start_map_value.
     */
    [[nodiscard]] bool start_map_value()
    {
        // record the call
        return this->record("start_map_value");
    }

    /*
     * Record the call of end_map_value.
     */
    [[nodiscard]] bool end_map_value()
    {
        // record the call
        return this->record("end_map_value");
    }

    /*
     * Record the call of end_map.
     */
    [[nodiscard]] bool end_map()
    {
        // record the call
        return this->record("end_map");
    }

    /*
     * Record the report parse_error of the parser.
     */
    void parse_error(const size_t parsedOffset, const size_t errorOffset)
    {
        // record the call
        [[maybe_unused]] const bool goOn = this->record(
            "parse_error " + std::to_string(parsedOffset) + " " + std::to_string(errorOffset));
    }

    /*
     * Record the report insufficient_bytes of the parser.
     */
    void insufficient_bytes(const size_t parsedOffset, const size_t errorOffset)
    {
        // record the call
        [[maybe_unused]] const bool goOn = this->record("insufficient_bytes "
                                                        + std::to_string(parsedOffset) + " "
                                                        + std::to_string(errorOffset));
    }

    /*
     * Get the recorded lines.
     */
    [[nodiscard]] std::vector<std::string> getEvents() const
    {
        // expose the events
        return this->events;
    }

private:
    /*
     * Record a line and get whether the parser may go on.
     */
    [[nodiscard]] bool record(const std::string &event)
    {
        // keep the line
        this->events.push_back(event);

        // go on until the stop count is reached
        return this->stopCount == 0 || this->events.size() < this->stopCount;
    }

private:
    const size_t stopCount;          // callbacks until the parser stops, 0 for never
    std::vector<std::string> events; // one line per callback
};

class ValidatorVisitor final : public msgpack::null_visitor
{
public:
    /*
     * Visitor that counts the nodes and the depth of a message and stops when the depth is above its limit.
     */
    explicit ValidatorVisitor(const size_t maximumDepth)
        : maximumDepth(maximumDepth)
        , depth(0)
        , deepestLevel(0)
        , nodeCount(0)
    {}
    ~ValidatorVisitor() = default;

    // delete copy constructor and copy assignment operator
    ValidatorVisitor(const ValidatorVisitor &) = delete;
    ValidatorVisitor &operator=(const ValidatorVisitor &) = delete;

    // delete move constructor and move assignment operator
    ValidatorVisitor(ValidatorVisitor &&) = delete;
    ValidatorVisitor &operator=(ValidatorVisitor &&) = delete;

public:
    /*
     * Count a nil node.
     */
    [[nodiscard]] bool visit_nil()
    {
        // count the node
        return this->countNode();
    }

    /*
     * Count a boolean node.
     */
    [[nodiscard]] bool visit_boolean([[maybe_unused]] const bool value)
    {
        // count the node
        return this->countNode();
    }

    /*
     * Count a positive integer node.
     */
    [[nodiscard]] bool visit_positive_integer([[maybe_unused]] const uint64_t value)
    {
        // count the node
        return this->countNode();
    }

    /*
     * Count a negative integer node.
     */
    [[nodiscard]] bool visit_negative_integer([[maybe_unused]] const int64_t value)
    {
        // count the node
        return this->countNode();
    }

    /*
     * Count a float 32 node.
     */
    [[nodiscard]] bool visit_float32([[maybe_unused]] const float value)
    {
        // count the node
        return this->countNode();
    }

    /*
     * Count a float 64 node.
     */
    [[nodiscard]] bool visit_float64([[maybe_unused]] const double value)
    {
        // count the node
        return this->countNode();
    }

    /*
     * Count a str node.
     */
    [[nodiscard]] bool visit_str([[maybe_unused]] const char *data,
                                 [[maybe_unused]] const uint32_t size)
    {
        // count the node
        return this->countNode();
    }

    /*
     * Count a bin node.
     */
    [[nodiscard]] bool visit_bin([[maybe_unused]] const char *data,
                                 [[maybe_unused]] const uint32_t size)
    {
        // count the node
        return this->countNode();
    }

    /*
     * Count an ext node.
     */
    [[nodiscard]] bool visit_ext([[maybe_unused]] const char *data,
                                 [[maybe_unused]] const size_t size)
    {
        // count the node
        return this->countNode();
    }

    /*
     * Count the array and enter its level.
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
        return this->leave();
    }

    /*
     * Count the map and enter its level.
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
        return this->leave();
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
     * Get the number of nodes that the parser visited, containers included.
     */
    [[nodiscard]] size_t getNodeCount() const
    {
        // expose the node count
        return this->nodeCount;
    }

private:
    /*
     * Count a node and go on.
     */
    [[nodiscard]] bool countNode()
    {
        // count the node
        ++this->nodeCount;
        return true;
    }

    /*
     * Count a container and one more level, stop when the level is above the maximum.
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

    /*
     * Leave one level.
     */
    [[nodiscard]] bool leave()
    {
        // leave the container
        --this->depth;
        return true;
    }

private:
    const size_t maximumDepth; // deepest nesting that is allowed
    size_t depth;              // current nesting
    size_t deepestLevel;       // deepest nesting reached
    size_t nodeCount;          // number of nodes visited
};

class PeekVisitor final : public msgpack::null_visitor
{
public:
    /*
     * Visitor that keeps the family of the first node and stops at its first callback, after a scalar or a header.
     */
    PeekVisitor() = default;
    ~PeekVisitor() = default;

    // delete copy constructor and copy assignment operator
    PeekVisitor(const PeekVisitor &) = delete;
    PeekVisitor &operator=(const PeekVisitor &) = delete;

    // delete move constructor and move assignment operator
    PeekVisitor(PeekVisitor &&) = delete;
    PeekVisitor &operator=(PeekVisitor &&) = delete;

public:
    /*
     * Keep nil as the family of the first node and stop.
     */
    [[nodiscard]] bool visit_nil()
    {
        // keep the family
        return this->peek("nil");
    }

    /*
     * Keep boolean as the family of the first node and stop.
     */
    [[nodiscard]] bool visit_boolean([[maybe_unused]] const bool value)
    {
        // keep the family
        return this->peek("boolean");
    }

    /*
     * Keep positive integer as the family of the first node and stop.
     */
    [[nodiscard]] bool visit_positive_integer([[maybe_unused]] const uint64_t value)
    {
        // keep the family
        return this->peek("integer");
    }

    /*
     * Keep negative integer as the family of the first node and stop.
     */
    [[nodiscard]] bool visit_negative_integer([[maybe_unused]] const int64_t value)
    {
        // keep the family
        return this->peek("integer");
    }

    /*
     * Keep float 32 as the family of the first node and stop.
     */
    [[nodiscard]] bool visit_float32([[maybe_unused]] const float value)
    {
        // keep the family
        return this->peek("float");
    }

    /*
     * Keep float 64 as the family of the first node and stop.
     */
    [[nodiscard]] bool visit_float64([[maybe_unused]] const double value)
    {
        // keep the family
        return this->peek("float");
    }

    /*
     * Keep str as the family of the first node and stop.
     */
    [[nodiscard]] bool visit_str([[maybe_unused]] const char *data,
                                 [[maybe_unused]] const uint32_t size)
    {
        // keep the family
        return this->peek("str");
    }

    /*
     * Keep bin as the family of the first node and stop.
     */
    [[nodiscard]] bool visit_bin([[maybe_unused]] const char *data,
                                 [[maybe_unused]] const uint32_t size)
    {
        // keep the family
        return this->peek("bin");
    }

    /*
     * Keep ext as the family of the first node and stop.
     */
    [[nodiscard]] bool visit_ext([[maybe_unused]] const char *data,
                                 [[maybe_unused]] const size_t size)
    {
        // keep the family
        return this->peek("ext");
    }

    /*
     * Keep array as the family of the first node and stop.
     */
    [[nodiscard]] bool start_array([[maybe_unused]] const uint32_t size)
    {
        // keep the family
        return this->peek("array");
    }

    /*
     * Keep map as the family of the first node and stop.
     */
    [[nodiscard]] bool start_map([[maybe_unused]] const uint32_t size)
    {
        // keep the family
        return this->peek("map");
    }

    /*
     * Get the family of the first node, empty when the parser saw no node.
     */
    [[nodiscard]] std::string getFamily() const
    {
        // expose the family
        return this->family;
    }

private:
    /*
     * Keep the family and stop the parser.
     */
    [[nodiscard]] bool peek(const std::string &name)
    {
        // keep the first family only
        if (this->family.empty()) {
            this->family = name;
        }
        return false;
    }

private:
    std::string family; // family of the first node
};

class JsonVisitor final : public msgpack::null_visitor
{
public:
    /*
     * Visitor that writes the message as JSON text without building an object tree.
     */
    JsonVisitor() = default;
    ~JsonVisitor() = default;

    // delete copy constructor and copy assignment operator
    JsonVisitor(const JsonVisitor &) = delete;
    JsonVisitor &operator=(const JsonVisitor &) = delete;

    // delete move constructor and move assignment operator
    JsonVisitor(JsonVisitor &&) = delete;
    JsonVisitor &operator=(JsonVisitor &&) = delete;

public:
    /*
     * Write a nil value.
     */
    [[nodiscard]] bool visit_nil()
    {
        // write the text
        return this->append("null");
    }

    /*
     * Write a boolean value.
     */
    [[nodiscard]] bool visit_boolean(const bool value)
    {
        // write the text
        return this->append(value ? "true" : "false");
    }

    /*
     * Write a positive integer value.
     */
    [[nodiscard]] bool visit_positive_integer(const uint64_t value)
    {
        // write the text
        return this->append(std::to_string(value));
    }

    /*
     * Write a negative integer value.
     */
    [[nodiscard]] bool visit_negative_integer(const int64_t value)
    {
        // write the text
        return this->append(std::to_string(value));
    }

    /*
     * Write a float 32 value.
     */
    [[nodiscard]] bool visit_float32(const float value)
    {
        // write the text
        return this->append(Utils::getDecimalText(static_cast<double>(value), 1));
    }

    /*
     * Write a float 64 value.
     */
    [[nodiscard]] bool visit_float64(const double value)
    {
        // write the text
        return this->append(Utils::getDecimalText(value, 1));
    }

    /*
     * Write a str value.
     */
    [[nodiscard]] bool visit_str(const char *data, const uint32_t size)
    {
        // write the text
        return this->append("\"" + std::string(data, size) + "\"");
    }

    /*
     * Write a bin value.
     */
    [[nodiscard]] bool visit_bin([[maybe_unused]] const char *data, const uint32_t size)
    {
        // write the text
        return this->append("\"BIN(size:" + std::to_string(size) + ")\"");
    }

    /*
     * Write an ext value.
     */
    [[nodiscard]] bool visit_ext(const char *data, const size_t size)
    {
        // write the text
        return this->append("\"EXT(type:" + std::to_string(static_cast<int>(data[0]))
                            + ",size:" + std::to_string(size - 1) + ")\"");
    }

    /*
     * Open an array.
     */
    [[nodiscard]] bool start_array([[maybe_unused]] const uint32_t size)
    {
        // open the container
        return this->open("[");
    }

    /*
     * Separate the array item from the previous one.
     */
    [[nodiscard]] bool start_array_item()
    {
        // separate the item
        return this->separate();
    }

    /*
     * Close the array.
     */
    [[nodiscard]] bool end_array()
    {
        // close the container
        return this->close("]");
    }

    /*
     * Open a map.
     */
    [[nodiscard]] bool start_map([[maybe_unused]] const uint32_t size)
    {
        // open the container
        return this->open("{");
    }

    /*
     * Separate the map key from the previous pair.
     */
    [[nodiscard]] bool start_map_key()
    {
        // separate the item
        return this->separate();
    }

    /*
     * Write the colon behind a map key.
     */
    [[nodiscard]] bool end_map_key()
    {
        // write the text
        return this->append(":");
    }

    /*
     * Close the map.
     */
    [[nodiscard]] bool end_map()
    {
        // close the container
        return this->close("}");
    }

    /*
     * Get the JSON text.
     */
    [[nodiscard]] std::string getText() const
    {
        // expose the text
        return this->text;
    }

private:
    /*
     * Append text and go on.
     */
    [[nodiscard]] bool append(const std::string &part)
    {
        // append the text
        this->text += part;
        return true;
    }

    /*
     * Open a container with a bracket and a new counter of items.
     */
    [[nodiscard]] bool open(const std::string &bracket)
    {
        // append the bracket and start counting the items
        this->itemCounts.push_back(0);
        return this->append(bracket);
    }

    /*
     * Write a comma in front of every item except the first one of its container.
     */
    [[nodiscard]] bool separate()
    {
        // count the item and separate it from the previous one
        const bool first = this->itemCounts.back() == 0;
        ++this->itemCounts.back();
        return first ? true : this->append(",");
    }

    /*
     * Close a container.
     */
    [[nodiscard]] bool close(const std::string &bracket)
    {
        // forget the counter and append the bracket
        this->itemCounts.pop_back();
        return this->append(bracket);
    }

private:
    std::string text;               // JSON text so far
    std::vector<size_t> itemCounts; // number of items in every open container
};

} // namespace

class TestApiMessagePackStream
{
public:
    /*
     * MessagePack stream API test fixture.
     */
    TestApiMessagePackStream() = default;
    ~TestApiMessagePackStream() = default;

    /*
     * Get the bytes as upper case hex text.
     */
    [[nodiscard]] static std::string getHex(const std::string &bytes)
    {
        // expose the bytes as hex text
        return Utils::getHexText(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size());
    }

    /*
     * Get whether two byte strings are equal, so that a failing test does not print thousands of bytes.
     */
    [[nodiscard]] static bool isEqual(const std::string &first, const std::string &second)
    {
        // expose the comparison
        return first == second;
    }

    /*
     * Get the bytes of hex text such as "92 01 C0".
     */
    [[nodiscard]] static std::string getBytes(const std::string &hexText)
    {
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

    /*
     * Get the lines joined with a vertical bar.
     */
    [[nodiscard]] static std::string getJoined(const std::vector<std::string> &lines)
    {
        // join the lines
        std::string joined;
        std::for_each(lines.cbegin(), lines.cend(), [&joined](const std::string &line) {
            joined += joined.empty() ? line : "|" + line;
        });

        // expose the joined text
        return joined;
    }

    /*
     * Get the bytes of an object.
     */
    [[nodiscard]] static std::string getPackedBytes(const msgpack::object &object)
    {
        // pack the object
        msgpack::sbuffer packedBuffer;
        msgpack::pack(packedBuffer, object);

        // expose the bytes
        return std::string(packedBuffer.data(), packedBuffer.size());
    }

    /*
     * Fill the messages with seven different records and get their bytes joined.
     */
    [[nodiscard]] static std::string getSampleStream(std::vector<std::string> &messages)
    {
        // pack a map, an array, a text, a binary, a pair with nil, a timestamp and a number
        msgpack::sbuffer sampleBuffer;
        std::map<std::string, int> map;
        map.emplace("alpha", 1);
        map.emplace("beta", -2);
        msgpack::pack(sampleBuffer, map);
        msgpack::pack(sampleBuffer, std::make_tuple(1, 2.5, std::string("three"), true));
        msgpack::pack(sampleBuffer, std::string(300, 't'));
        msgpack::pack(sampleBuffer, std::vector<char>(70000, 'b'));
        msgpack::pack(sampleBuffer, std::make_pair(std::string("end"), msgpack::type::nil_t()));
        msgpack::pack(sampleBuffer, std::chrono::system_clock::from_time_t(1));
        msgpack::pack(sampleBuffer, 70000);

        // cut the single messages again
        const std::string stream(sampleBuffer.data(), sampleBuffer.size());
        size_t offset = 0;
        messages.clear();
        while (offset < stream.size()) {
            const size_t start = offset;
            [[maybe_unused]] const msgpack::object_handle handle = msgpack::unpack(stream.data(),
                                                                                   stream.size(),
                                                                                   offset);
            messages.push_back(stream.substr(start, offset - start));
        }

        // expose the joined bytes
        return stream;
    }

    /*
     * Copy bytes into the buffer of the unpacker and tell it how many are there.
     */
    static void feed(msgpack::unpacker &unpacker, const char *data, const size_t size)
    {
        // reserve room, copy the bytes into it and hand them over
        unpacker.reserve_buffer(size);
        std::copy(data, data + size, unpacker.buffer());
        unpacker.buffer_consumed(size);
    }

    /*
     * Take every complete message out of the unpacker and add its bytes to the list.
     */
    static void collect(msgpack::unpacker &unpacker, std::vector<std::string> &collected)
    {
        // take messages until the unpacker needs more bytes
        msgpack::object_handle handle;
        while (unpacker.next(handle)) {
            collected.push_back(getPackedBytes(handle.get()));
        }
    }

    /*
     * Get false for every reference question of the unpacker, so that it copies every payload.
     */
    [[nodiscard]] static bool getCopy([[maybe_unused]] const msgpack::type::object_type type,
                                      [[maybe_unused]] const size_t size,
                                      [[maybe_unused]] void *userData)
    {
        // never reference the buffer
        return false;
    }

    /*
     * Count the call of a finalizer of a zone in the counter that the data points to.
     */
    static void countFinalizer(void *data)
    {
        // count one run
        size_t *counter = static_cast<size_t *>(data);
        ++(*counter);
    }

    // delete copy and move operators
    TestApiMessagePackStream(const TestApiMessagePackStream &other) = delete;
    TestApiMessagePackStream &operator=(const TestApiMessagePackStream &other) = delete;
    TestApiMessagePackStream(TestApiMessagePackStream &&other) noexcept = delete;
    TestApiMessagePackStream &operator=(TestApiMessagePackStream &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "The unpacker delivers every message once whatever the chunk size",
                 "[ApiMessagePackStream][testChunkedFeeds]")
{
    // feed the stream in chunks of 1, 2, 3, 7, 100 and 100000 bytes
    std::vector<std::string> messages;
    const std::string stream = getSampleStream(messages);
    REQUIRE(messages.size() == static_cast<size_t>(7));
    static const std::vector<size_t> chunkSizes = {1, 2, 3, 7, 100, 100000};
    std::for_each(chunkSizes.cbegin(),
                  chunkSizes.cend(),
                  [&stream, &messages](const size_t chunkSize) {
                      CAPTURE(chunkSize);
                      msgpack::unpacker unpacker;
                      std::vector<std::string> collected;
                      size_t position = 0;
                      while (position < stream.size()) {
                          const size_t size = std::min(chunkSize, stream.size() - position);
                          feed(unpacker, stream.data() + position, size);
                          collect(unpacker, collected);
                          position += size;
                      }

                      // every message arrived once, in order and with the same bytes
                      REQUIRE(collected.size() == messages.size());
                      const bool sameMessages = std::equal(collected.cbegin(),
                                                           collected.cend(),
                                                           messages.cbegin());
                      REQUIRE(sameMessages);
                  });
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "Random splits of the stream give the same messages",
                 "[ApiMessagePackStream][testRandomSplits]")
{
    // split the stream at random places with fixed seeds, a chunk is 1 to 5000 bytes
    std::vector<std::string> messages;
    const std::string stream = getSampleStream(messages);
    static const std::vector<uint32_t> seeds = {1, 2, 3, 1234, 99999};
    static constexpr size_t maximumChunkSize = 5000;
    std::for_each(seeds.cbegin(), seeds.cend(), [&stream, &messages](const uint32_t seed) {
        CAPTURE(seed);
        std::mt19937 generator(seed);
        std::uniform_int_distribution<size_t> chunkDistribution(1, maximumChunkSize);
        msgpack::unpacker unpacker;
        std::vector<std::string> collected;
        size_t position = 0;
        while (position < stream.size()) {
            const size_t size = std::min(chunkDistribution(generator), stream.size() - position);
            feed(unpacker, stream.data() + position, size);
            collect(unpacker, collected);
            position += size;
        }

        // every message arrived once, in order and with the same bytes
        REQUIRE(collected.size() == messages.size());
        const bool sameMessages = std::equal(collected.cbegin(),
                                             collected.cend(),
                                             messages.cbegin());
        REQUIRE(sameMessages);
    });
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "The buffer calls reserve room, expose it and take the bytes that were written",
                 "[ApiMessagePackStream][testBufferCalls]")
{
    // the buffer starts with the default initial size of msgpack-c, less the reference counter at its start
    static constexpr size_t initialBufferSize = MSGPACK_UNPACKER_INIT_BUFFER_SIZE;
    static constexpr size_t counterSize = COUNTER_SIZE;
    msgpack::unpacker unpacker;
    REQUIRE(unpacker.buffer_capacity() == initialBufferSize - counterSize);

    // reserve room for the bytes of one message and write them
    unpacker.reserve_buffer(4);
    REQUIRE(unpacker.buffer_capacity() >= static_cast<size_t>(4));
    const bool hasBuffer = unpacker.buffer() != nullptr;
    REQUIRE(hasBuffer);
    const size_t capacityBefore = unpacker.buffer_capacity();
    const std::string bytes = getBytes("92 01 02");
    std::copy(bytes.cbegin(), bytes.cend(), unpacker.buffer());
    unpacker.buffer_consumed(bytes.size());
    REQUIRE(unpacker.buffer_capacity() == capacityBefore - bytes.size());

    // the message is complete now
    msgpack::object_handle handle;
    REQUIRE(unpacker.next(handle));
    REQUIRE(getHex(getPackedBytes(handle.get())) == "92 01 02");

    // a small initial buffer size starts with a small buffer and still grows
    static constexpr size_t smallBufferSize = 16;
    msgpack::unpacker smallUnpacker(nullptr, nullptr, smallBufferSize);
    smallUnpacker.reserve_buffer(1);
    REQUIRE(smallUnpacker.buffer_capacity() < initialBufferSize);
    const std::string large(2 * initialBufferSize, 'x');
    smallUnpacker.reserve_buffer(large.size());
    REQUIRE(smallUnpacker.buffer_capacity() >= large.size());
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "Next returns false until the message is complete and counts the bytes",
                 "[ApiMessagePackStream][testNextAndSizes]")
{
    // feed a message that lacks its last element
    msgpack::unpacker unpacker;
    const std::string firstPart = getBytes("93 01 02");
    feed(unpacker, firstPart.data(), firstPart.size());
    msgpack::object_handle handle;
    REQUIRE_FALSE(unpacker.next(handle));
    REQUIRE(handle.get().is_nil());

    // feed the last element and the first byte of the next message
    const std::string secondPart = getBytes("03 A3");
    feed(unpacker, secondPart.data(), secondPart.size());
    bool referenced = true;
    REQUIRE(unpacker.next(handle, referenced));
    REQUIRE_FALSE(referenced);
    REQUIRE(getHex(getPackedBytes(handle.get())) == "93 01 02 03");

    // one byte of the next message waits in the buffer
    REQUIRE(unpacker.nonparsed_size() == static_cast<size_t>(1));
    REQUIRE_FALSE(unpacker.next(handle));
    const std::string thirdPart = getBytes("61 62 63");
    feed(unpacker, thirdPart.data(), thirdPart.size());
    REQUIRE(unpacker.next(handle));
    REQUIRE(handle.get().as<std::string>() == "abc");
    REQUIRE_FALSE(unpacker.next(handle));
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "Several messages in one feed come out one by one",
                 "[ApiMessagePackStream][testSeveralMessagesInOneFeed]")
{
    // feed three messages at once
    msgpack::unpacker unpacker;
    const std::string bytes = getBytes("01 A1 61 C0");
    feed(unpacker, bytes.data(), bytes.size());

    // take them one after the other
    msgpack::object_handle handle;
    REQUIRE(unpacker.next(handle));
    REQUIRE(handle.get().as<int>() == 1);
    REQUIRE(unpacker.nonparsed_size() == static_cast<size_t>(3));
    REQUIRE(unpacker.next(handle));
    REQUIRE(handle.get().as<std::string>() == "a");
    REQUIRE(unpacker.next(handle));
    REQUIRE(handle.get().is_nil());
    REQUIRE_FALSE(unpacker.next(handle));
    REQUIRE(unpacker.nonparsed_size() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "The unpacker references str, bin and ext in its buffer by default",
                 "[ApiMessagePackStream][testReferenceByDefault]")
{
    // feed a record with a str and a bin
    msgpack::unpacker unpacker;
    const std::string bytes = getBytes("92 A3 61 62 63 C4 02 01 02");
    unpacker.reserve_buffer(bytes.size());
    const char *bufferBegin = unpacker.buffer();
    const char *bufferEnd = unpacker.buffer() + unpacker.buffer_capacity();
    std::copy(bytes.cbegin(), bytes.cend(), unpacker.buffer());
    unpacker.buffer_consumed(bytes.size());
    msgpack::object_handle handle;
    bool referenced = false;
    REQUIRE(unpacker.next(handle, referenced));

    // the payloads point into the buffer, unlike the ones of unpack()
    REQUIRE(referenced);
    const char *strPointer = handle.get().via.array.ptr[0].via.str.ptr;
    const char *binPointer = handle.get().via.array.ptr[1].via.bin.ptr;
    REQUIRE((strPointer >= bufferBegin && strPointer < bufferEnd));
    REQUIRE((binPointer >= bufferBegin && binPointer < bufferEnd));

    // the handle keeps the buffer alive while the unpacker reads on and grows its buffer
    const std::string filler(200000, 'f');
    msgpack::sbuffer fillerBuffer;
    msgpack::pack(fillerBuffer, filler);
    feed(unpacker, fillerBuffer.data(), fillerBuffer.size());
    msgpack::object_handle fillerHandle;
    REQUIRE(unpacker.next(fillerHandle));
    REQUIRE(fillerHandle.get().via.str.size == filler.size());
    REQUIRE(handle.get().via.array.ptr[0].as<std::string>() == "abc");
    REQUIRE(getHex(std::string(binPointer, handle.get().via.array.ptr[1].via.bin.size)) == "01 02");
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "A reference function that answers no makes the unpacker copy",
                 "[ApiMessagePackStream][testCopyingUnpacker]")
{
    // feed a record with a str and a bin
    msgpack::unpacker unpacker(&getCopy);
    const std::string bytes = getBytes("92 A3 61 62 63 C4 02 01 02");
    unpacker.reserve_buffer(bytes.size());
    const char *bufferBegin = unpacker.buffer();
    const char *bufferEnd = unpacker.buffer() + unpacker.buffer_capacity();
    std::copy(bytes.cbegin(), bytes.cend(), unpacker.buffer());
    unpacker.buffer_consumed(bytes.size());
    msgpack::object_handle handle;
    bool referenced = true;
    REQUIRE(unpacker.next(handle, referenced));

    // the payloads live in the zone of the handle
    REQUIRE_FALSE(referenced);
    const char *strPointer = handle.get().via.array.ptr[0].via.str.ptr;
    REQUIRE((strPointer < bufferBegin || strPointer >= bufferEnd));
    REQUIRE(handle.get().via.array.ptr[0].as<std::string>() == "abc");
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "The limits of the unpacker apply to every message of the stream",
                 "[ApiMessagePackStream][testUnpackerLimits]")
{
    // an array above the limit ends in an exception at next()
    const msgpack::unpack_limit limit(2, 2, 4, 4, 4, 2);
    static constexpr size_t bufferSize = 1024;
    msgpack::unpacker unpacker(nullptr, nullptr, bufferSize, limit);
    const std::string bytes = getBytes("01 93 01 02 03");
    feed(unpacker, bytes.data(), bytes.size());
    msgpack::object_handle handle;
    REQUIRE(unpacker.next(handle));
    REQUIRE(handle.get().as<int>() == 1);
    REQUIRE_THROWS_AS(unpacker.next(handle), msgpack::array_size_overflow);

    // a string above the limit is refused when all its bytes are there
    msgpack::unpacker strUnpacker(nullptr, nullptr, bufferSize, limit);
    const std::string strBytes = getBytes("A5 61 62 63 64 65");
    feed(strUnpacker, strBytes.data(), strBytes.size());
    REQUIRE_THROWS_AS(strUnpacker.next(handle), msgpack::str_size_overflow);

    // a nesting above the limit is refused
    msgpack::unpacker depthUnpacker(nullptr, nullptr, bufferSize, limit);
    const std::string depthBytes = getBytes("91 91 91 01");
    feed(depthUnpacker, depthBytes.data(), depthBytes.size());
    REQUIRE_THROWS_AS(depthUnpacker.next(handle), msgpack::depth_size_overflow);
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "An unpacker that threw is dropped and a new one starts clean",
                 "[ApiMessagePackStream][testDiscardAfterException]")
{
    // feed the reserved byte
    msgpack::unpacker unpacker;
    const std::string garbage = getBytes("C1");
    feed(unpacker, garbage.data(), garbage.size());
    msgpack::object_handle handle;
    REQUIRE_THROWS_AS(unpacker.next(handle), msgpack::parse_error);

    // valid bytes after the error do not heal it, the unpacker throws again
    const std::string valid = getBytes("01");
    feed(unpacker, valid.data(), valid.size());
    REQUIRE_THROWS_AS(unpacker.next(handle), msgpack::unpack_error);

    // a new unpacker reads the same valid bytes
    msgpack::unpacker freshUnpacker;
    feed(freshUnpacker, valid.data(), valid.size());
    REQUIRE(freshUnpacker.next(handle));
    REQUIRE(handle.get().as<int>() == 1);
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "The unpacker can skip, remove and reset what it has not parsed",
                 "[ApiMessagePackStream][testSkipAndReset]")
{
    // feed a complete message and the start of a second one
    std::unique_ptr<msgpack::unpacker> unpacker(new msgpack::unpacker());
    const std::string bytes = getBytes("01 92 02");
    feed(*unpacker, bytes.data(), bytes.size());
    msgpack::object_handle handle;
    REQUIRE(unpacker->next(handle));
    REQUIRE(unpacker->nonparsed_size() == static_cast<size_t>(2));
    const bool hasNonparsedBuffer = unpacker->nonparsed_buffer() != nullptr;
    REQUIRE(hasNonparsedBuffer);

    // skip the byte 0x92, the next message is then the 2
    unpacker->skip_nonparsed_buffer(1);
    REQUIRE(unpacker->nonparsed_size() == static_cast<size_t>(1));
    REQUIRE(unpacker->next(handle));
    REQUIRE(handle.get().as<int>() == 2);

    // remove what is left of a message that will never be completed and start again
    const std::string partial = getBytes("93 01");
    feed(*unpacker, partial.data(), partial.size());
    REQUIRE_FALSE(unpacker->next(handle));
    unpacker->remove_nonparsed_buffer();
    unpacker->reset();
    REQUIRE(unpacker->nonparsed_size() == static_cast<size_t>(0));
    const std::string next = getBytes("A1 7A");
    feed(*unpacker, next.data(), next.size());
    REQUIRE(unpacker->next(handle));
    REQUIRE(handle.get().as<std::string>() == "z");

    // after a complete message the counters of the next message start at 0
    REQUIRE(unpacker->message_size() == static_cast<size_t>(0));
    REQUIRE(unpacker->parsed_size() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "The unpacker hands its zone over, clears it and ties a referenced buffer to it",
                 "[ApiMessagePackStream][testZoneOfTheUnpacker]")
{
    // unpack a map, the handle takes the zone that holds its objects
    msgpack::unpacker unpacker(&getCopy);
    const std::string bytes = getBytes("81 A1 61 A1 62");
    feed(unpacker, bytes.data(), bytes.size());
    msgpack::object_handle handle;
    REQUIRE(unpacker.next(handle));

    // clearing the zone of the unpacker leaves the delivered message intact
    unpacker.reset_zone();
    REQUIRE(handle.get().via.map.ptr[0].val.as<std::string>() == "b");

    // release the zone, the caller owns it and the unpacker goes on with a new one
    std::unique_ptr<msgpack::zone> releasedZone(unpacker.release_zone());
    REQUIRE_FALSE(releasedZone == nullptr);
    const std::unique_ptr<msgpack::zone> nextZone(unpacker.release_zone());
    REQUIRE_FALSE(nextZone == nullptr);
    REQUIRE_FALSE(nextZone == releasedZone);
    feed(unpacker, bytes.data(), bytes.size());
    REQUIRE(unpacker.next(handle));
    REQUIRE(handle.get().via.map.size == static_cast<uint32_t>(1));

    // the released zone runs its finalizers when its owner ends it
    size_t finalizerCount = 0;
    releasedZone->push_finalizer(&countFinalizer, &finalizerCount);
    releasedZone.reset(nullptr);
    REQUIRE(finalizerCount == static_cast<size_t>(1));

    // a referencing unpacker in the middle of a message ties its buffer to the zone
    std::unique_ptr<msgpack::unpacker> referencingUnpacker(new msgpack::unpacker());
    const std::string firstPart = getBytes("92 A3 61 62 63");
    feed(*referencingUnpacker, firstPart.data(), firstPart.size());
    REQUIRE_FALSE(referencingUnpacker->next(handle));
    REQUIRE(referencingUnpacker->flush_zone());

    // the flush has taken over the reference, so the completed message reports none
    const std::string secondPart = getBytes("05");
    feed(*referencingUnpacker, secondPart.data(), secondPart.size());
    bool referenced = true;
    REQUIRE(referencingUnpacker->next(handle, referenced));
    REQUIRE_FALSE(referenced);

    // the str points into the buffer, which the zone of the handle keeps after the unpacker ended
    const msgpack::object &text = handle.get().via.array.ptr[0];
    REQUIRE(text.type == msgpack::type::object_type::STR);
    referencingUnpacker.reset(nullptr);
    REQUIRE(std::string(text.via.str.ptr, text.via.str.size) == "abc");
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "A moved unpacker keeps its buffer between two messages",
                 "[ApiMessagePackStream][testMovedUnpacker]")
{
    // read one message with the first unpacker
    msgpack::unpacker firstUnpacker;
    const std::string firstBytes = getBytes("01");
    feed(firstUnpacker, firstBytes.data(), firstBytes.size());
    msgpack::object_handle handle;
    REQUIRE(firstUnpacker.next(handle));
    REQUIRE(handle.get().as<int>() == 1);

    // move it between two messages and read on with the new one
    msgpack::unpacker secondUnpacker(static_cast<msgpack::unpacker &&>(firstUnpacker));
    const std::string secondBytes = getBytes("92 A3 61 62 63 05");
    feed(secondUnpacker, secondBytes.data(), secondBytes.size());
    REQUIRE(secondUnpacker.next(handle));
    REQUIRE(handle.get().via.array.ptr[0].as<std::string>() == "abc");
    REQUIRE(handle.get().via.array.ptr[1].as<int>() == 5);

    // move assign a third one, again between two messages
    msgpack::unpacker thirdUnpacker;
    thirdUnpacker = static_cast<msgpack::unpacker &&>(secondUnpacker);
    const std::string thirdBytes = getBytes("07");
    feed(thirdUnpacker, thirdBytes.data(), thirdBytes.size());
    REQUIRE(thirdUnpacker.next(handle));
    REQUIRE(handle.get().as<int>() == 7);
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "A zone that is moved keeps its objects and runs its finalizers once",
                 "[ApiMessagePackStream][testMovedZone]")
{
    // unpack into a zone that has a finalizer
    size_t finalizerCount = 0;
    const std::string bytes = getBytes("91 A1 61");
    std::unique_ptr<msgpack::zone> firstZone(new msgpack::zone());
    firstZone->push_finalizer(&countFinalizer, &finalizerCount);
    const msgpack::object object = msgpack::unpack(*firstZone, bytes.data(), bytes.size());

    // move the zone and end the moved-from one, the objects and the finalizer moved along
    msgpack::zone secondZone(static_cast<msgpack::zone &&>(*firstZone));
    firstZone.reset(nullptr);
    REQUIRE(finalizerCount == static_cast<size_t>(0));
    REQUIRE(object.via.array.ptr[0].as<std::string>() == "a");

    // the zone that took over runs the finalizer once and stays usable
    REQUIRE_FALSE(secondZone.allocate_no_align(16) == nullptr);
    secondZone.clear();
    REQUIRE(finalizerCount == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "The visitor of parse is called for every node in document order",
                 "[ApiMessagePackStream][testVisitorCalls]")
{
    // parse [1, {"a": true}]
    const std::string bytes = getBytes("92 01 81 A1 61 C3");
    EventVisitor visitor(0);
    size_t offset = 0;
    REQUIRE(msgpack::parse(bytes.data(), bytes.size(), offset, visitor));
    REQUIRE(offset == bytes.size());

    // check the sequence of the callbacks
    const std::string expected = "start_array 2|start_array_item|visit_positive_integer 1|"
                                 "end_array_item|start_array_item|start_map 1|start_map_key|"
                                 "visit_str a|end_map_key|start_map_value|visit_boolean true|"
                                 "end_map_value|end_map|end_array_item|end_array";
    REQUIRE(getJoined(visitor.getEvents()) == expected);
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "The visitor sees every scalar family with its value",
                 "[ApiMessagePackStream][testVisitorScalars]")
{
    // parse a record with one value of every scalar family
    const std::string bytes = getBytes(
        "99 C0 C2 05 FF CA 40 20 00 00 CB 40 04 00 00 00 00 00 00 A2 68 69 C4 02 01 02 D4 07 AB");
    EventVisitor visitor(0);
    REQUIRE(msgpack::parse(bytes.data(), bytes.size(), visitor));

    // pick the callbacks of the scalars
    static const std::string scalarPrefix = "visit_";
    const std::vector<std::string> events = visitor.getEvents();
    std::vector<std::string> scalars;
    std::copy_if(events.cbegin(),
                 events.cend(),
                 std::back_inserter(scalars),
                 [](const std::string &event) {
                     return event.compare(0, scalarPrefix.size(), scalarPrefix) == 0;
                 });
    const std::string expected = "visit_nil|visit_boolean false|visit_positive_integer 5|"
                                 "visit_negative_integer -1|visit_float32 2.50|"
                                 "visit_float64 2.50|visit_str hi|visit_bin 01 02|"
                                 "visit_ext 7 2";
    REQUIRE(getJoined(scalars) == expected);
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "The visitor ends the parse by answering false",
                 "[ApiMessagePackStream][testVisitorAbort]")
{
    // stop after the fourth callback of [1, 2, 3]
    const std::string bytes = getBytes("93 01 02 03");
    EventVisitor visitor(4);
    size_t offset = 0;
    REQUIRE_FALSE(msgpack::parse(bytes.data(), bytes.size(), offset, visitor));

    // the parser made no further callback and reported no error
    REQUIRE(visitor.getEvents().size() == static_cast<size_t>(4));
    REQUIRE(visitor.getEvents().back() == "end_array_item");

    // a visitor that never stops sees the whole message
    EventVisitor completeVisitor(0);
    REQUIRE(msgpack::parse(bytes.data(), bytes.size(), completeVisitor));
    REQUIRE(completeVisitor.getEvents().size() > visitor.getEvents().size());
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "The parse of a bad or incomplete message reports an offset and returns false",
                 "[ApiMessagePackStream][testVisitorErrors]")
{
    // an incomplete array reports the insufficient bytes
    const std::string incomplete = getBytes("93 01 02");
    EventVisitor incompleteVisitor(0);
    size_t offset = 0;
    REQUIRE_FALSE(msgpack::parse(incomplete.data(), incomplete.size(), offset, incompleteVisitor));
    static const std::string insufficientPrefix = "insufficient_bytes";
    REQUIRE(incompleteVisitor.getEvents().back().compare(0,
                                                         insufficientPrefix.size(),
                                                         insufficientPrefix)
            == 0);

    // the reserved byte reports a parse error at its offset
    const std::string reserved = getBytes("92 01 C1");
    EventVisitor reservedVisitor(0);
    size_t reservedOffset = 0;
    REQUIRE_FALSE(msgpack::parse(reserved.data(), reserved.size(), reservedOffset, reservedVisitor));
    REQUIRE(reservedVisitor.getEvents().back() == "parse_error 1 2");

    // bytes behind the first object are no error and the offset stops in front of them
    const std::string extra = getBytes("01 02");
    EventVisitor extraVisitor(0);
    size_t extraOffset = 0;
    REQUIRE(msgpack::parse(extra.data(), extra.size(), extraOffset, extraVisitor));
    REQUIRE(extraOffset == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "A validator visitor counts nodes and refuses a nesting that is too deep",
                 "[ApiMessagePackStream][testValidatorVisitor]")
{
    // count the nodes of {"a": 1, "b": [1, 2.5, nil]}
    const std::string bytes = getBytes("82 A1 61 01 A1 62 93 01 CB 40 04 00 00 00 00 00 00 C0");
    ValidatorVisitor visitor(8);
    REQUIRE(msgpack::parse(bytes.data(), bytes.size(), visitor));
    REQUIRE(visitor.getNodeCount() == static_cast<size_t>(8));
    REQUIRE(visitor.getDeepestLevel() == static_cast<size_t>(2));

    // refuse the same message when only one level is allowed
    ValidatorVisitor strictVisitor(1);
    REQUIRE_FALSE(msgpack::parse(bytes.data(), bytes.size(), strictVisitor));
    REQUIRE(strictVisitor.getDeepestLevel() == static_cast<size_t>(2));

    // refuse a hostile nesting after a few levels without building it
    const std::string deep(100000, static_cast<char>(0x91));
    ValidatorVisitor deepVisitor(8);
    REQUIRE_FALSE(msgpack::parse(deep.data(), deep.size(), deepVisitor));
    REQUIRE(deepVisitor.getDeepestLevel() == static_cast<size_t>(9));
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "A peek visitor gets the family of a message from its first node",
                 "[ApiMessagePackStream][testPeekVisitor]")
{
    // peek at the families, the parse stops at the first node and returns false
    static const std::vector<PeekCase> peekCases = {
        {"C0", "nil"},
        {"C3", "boolean"},
        {"05", "integer"},
        {"D3 FF FF FF FF FF FF FF FF", "integer"},
        {"CB 3F F8 00 00 00 00 00 00", "float"},
        {"A1 61", "str"},
        {"C4 01 00", "bin"},
        {"D4 01 00", "ext"},
        {"92 01 02", "array"},
        {"81 01 02", "map"},
    };
    std::for_each(peekCases.cbegin(), peekCases.cend(), [](const PeekCase &peekCase) {
        CAPTURE(peekCase.hexText);
        const std::string bytes = getBytes(peekCase.hexText);
        PeekVisitor visitor;
        REQUIRE_FALSE(msgpack::parse(bytes.data(), bytes.size(), visitor));
        REQUIRE(visitor.getFamily() == peekCase.family);
    });
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "A visitor writes JSON text without an object tree",
                 "[ApiMessagePackStream][testJsonVisitor]")
{
    // dump the map of the lecture
    const std::string bytes = getBytes("82 A1 61 01 A1 62 93 01 CB 40 04 00 00 00 00 00 00 C0");
    JsonVisitor visitor;
    REQUIRE(msgpack::parse(bytes.data(), bytes.size(), visitor));
    REQUIRE(visitor.getText() == "{\"a\":1,\"b\":[1,2.5,null]}");

    // the text of the object printer is the same
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());
    std::ostringstream printed;
    printed << handle.get();
    REQUIRE(printed.str() == visitor.getText());

    // dump a bin and an ext as their size
    const std::string binaryBytes = getBytes("92 C4 02 01 02 D4 05 07");
    JsonVisitor binaryVisitor;
    REQUIRE(msgpack::parse(binaryBytes.data(), binaryBytes.size(), binaryVisitor));
    REQUIRE(binaryVisitor.getText() == "[\"BIN(size:2)\",\"EXT(type:5,size:1)\"]");
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "The 9.0.0 visit_ext takes a size_t and a pointer to the type byte",
                 "[ApiMessagePackStream][testVisitExtSignature]")
{
    // an ext of three data bytes arrives as four bytes: the type and the data
    const std::string bytes = getBytes("C7 03 09 AA BB CC");
    EventVisitor visitor(0);
    REQUIRE(msgpack::parse(bytes.data(), bytes.size(), visitor));
    REQUIRE(visitor.getEvents().size() == static_cast<size_t>(1));
    REQUIRE(visitor.getEvents().at(0) == "visit_ext 9 4");

    // the member that the base class null_visitor offers has the same type
    const bool sameSignature
        = std::is_same<decltype(&msgpack::null_visitor::visit_ext),
                       bool (msgpack::null_visitor::*)(const char *, size_t)>::value;
    REQUIRE(sameSignature);
    msgpack::null_visitor nullVisitor;
    REQUIRE(nullVisitor.visit_ext(bytes.data() + 2, static_cast<size_t>(4)));
}

TEST_CASE_METHOD(TestApiMessagePackStream,
                 "The object visitor builds an object into a zone like unpack does",
                 "[ApiMessagePackStream][testCreateObjectVisitor]")
{
    // parse into the object visitor
    const std::string bytes = getBytes("92 A3 61 62 63 C4 01 07");
    msgpack::zone zone;
    msgpack::detail::create_object_visitor visitor(nullptr, nullptr, msgpack::unpack_limit());
    visitor.set_zone(zone);
    size_t offset = 0;
    REQUIRE(msgpack::parse(bytes.data(), bytes.size(), offset, visitor));
    REQUIRE(offset == bytes.size());

    // read the object
    const msgpack::object &object = visitor.data();
    REQUIRE(object.type == msgpack::type::object_type::ARRAY);
    REQUIRE(object.via.array.ptr[0].as<std::string>() == "abc");
    REQUIRE(object.via.array.ptr[1].type == msgpack::type::object_type::BIN);
}
