#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>
#include <msgpack.hpp>

namespace {

class KeptBuffers final
{
public:
    /*
     * Hook of the referenced buffers: the parser hands it a buffer that a visitor still points into.
     * The hook keeps one reference of each buffer until the test releases them.
     */
    KeptBuffers() = default;
    ~KeptBuffers() = default;

    // delete copy constructor and copy assignment operator
    KeptBuffers(const KeptBuffers &) = delete;
    KeptBuffers &operator=(const KeptBuffers &) = delete;

    // delete move constructor and move assignment operator
    KeptBuffers(KeptBuffers &&) = delete;
    KeptBuffers &operator=(KeptBuffers &&) = delete;

public:
    /*
     * Keep a buffer that the parser leaves behind.
     */
    void operator()(char *buffer)
    {
        // the reference of the parser passes to the hook
        this->buffers.push_back(buffer);
    }

    /*
     * Get the number of buffers kept.
     */
    [[nodiscard]] size_t getCount() const
    {
        // expose the count
        return this->buffers.size();
    }

    /*
     * Drop the reference of every buffer kept, the last reference frees a buffer.
     */
    void release()
    {
        // give up each reference
        for (size_t index = 0; index < this->buffers.size(); ++index) {
            msgpack::detail::decr_count(this->buffers[index]);
        }
        this->buffers.clear();
    }

private:
    std::vector<char *> buffers; // buffers that a visitor may still point into
};

class TextVisitor final : public msgpack::null_visitor
{
public:
    /*
     * Visitor that writes the values as compact text and may keep views of its str values in the buffer.
     */
    explicit TextVisitor(const bool keepViews)
        : keepViews(keepViews)
        , referencedFlag(false)
        , text()
        , views()
    {}
    ~TextVisitor() = default;

    // delete copy constructor and copy assignment operator
    TextVisitor(const TextVisitor &) = delete;
    TextVisitor &operator=(const TextVisitor &) = delete;

    // delete move constructor and move assignment operator
    TextVisitor(TextVisitor &&) = delete;
    TextVisitor &operator=(TextVisitor &&) = delete;

public:
    /*
     * Write a nil value.
     */
    [[nodiscard]] bool visit_nil()
    {
        // write the text
        this->text += "null ";
        return true;
    }

    /*
     * Write a boolean value.
     */
    [[nodiscard]] bool visit_boolean(const bool value)
    {
        // write the text
        this->text += value ? "true " : "false ";
        return true;
    }

    /*
     * Write a positive integer value, 99 stops the parser.
     */
    [[nodiscard]] bool visit_positive_integer(const uint64_t value)
    {
        // write the text and stop at the stop value
        static constexpr uint64_t stopValue = 99;
        this->text += std::to_string(value) + " ";
        return value != stopValue;
    }

    /*
     * Write a str value and keep a view of its bytes when the visitor keeps views.
     */
    [[nodiscard]] bool visit_str(const char *data, const uint32_t size)
    {
        // write the text
        this->text += std::string(data, size) + " ";

        // a kept view points into the buffer of the parser, which therefore must not be reused
        if (this->keepViews) {
            this->views.emplace_back(data, size);
            this->set_referenced(true);
        }
        return true;
    }

    /*
     * Open an array.
     */
    [[nodiscard]] bool start_array(const uint32_t size)
    {
        // write the text
        this->text += "[" + std::to_string(size) + " ";
        return true;
    }

    /*
     * Close an array.
     */
    [[nodiscard]] bool end_array()
    {
        // write the text
        this->text += "] ";
        return true;
    }

    /*
     * Record a parse error.
     */
    void parse_error(const size_t parsedOffset, const size_t errorOffset)
    {
        // write the offsets
        this->text += "parse_error(" + std::to_string(parsedOffset) + ","
                      + std::to_string(errorOffset) + ") ";
    }

    /*
     * Record that the bytes ended inside a value.
     */
    void insufficient_bytes(const size_t parsedOffset, const size_t errorOffset)
    {
        // write the offsets
        this->text += "insufficient_bytes(" + std::to_string(parsedOffset) + ","
                      + std::to_string(errorOffset) + ") ";
    }

    /*
     * Tell whether the visitor points into the buffer of the parser.
     */
    [[nodiscard]] bool referenced() const
    {
        // expose the flag
        return this->referencedFlag;
    }

    /*
     * Set whether the visitor points into the buffer of the parser, the parser clears it after a hand-over.
     */
    void set_referenced(const bool referenced)
    {
        // keep the flag
        this->referencedFlag = referenced;
    }

    /*
     * Get the text written so far and start a new one.
     */
    [[nodiscard]] std::string takeText()
    {
        // hand out the text without its last space
        std::string takenText = this->text.empty() ? ""
                                                   : this->text.substr(0, this->text.size() - 1);
        this->text.clear();
        return takenText;
    }

    /*
     * Get the views kept so far.
     */
    [[nodiscard]] const std::vector<std::string_view> &getViews() const
    {
        // expose the views
        return this->views;
    }

private:
    bool keepViews;                      // whether the visitor keeps views of its str values
    bool referencedFlag;                 // whether a kept view points into the buffer of the parser
    std::string text;                    // text written so far
    std::vector<std::string_view> views; // views of the str values in the buffer of the parser
};

class TextParser final : public msgpack::parser<TextParser, KeptBuffers>
{
public:
    /*
     * Streaming parser of msgpack-c with the text visitor, fed by hand in chunks.
     */
    TextParser(KeptBuffers &keptBuffers, const size_t initialSize, const bool keepViews)
        : msgpack::parser<TextParser, KeptBuffers>(keptBuffers, initialSize)
        , textVisitor(keepViews)
    {}
    ~TextParser() = default;

    // delete copy constructor and copy assignment operator
    TextParser(const TextParser &) = delete;
    TextParser &operator=(const TextParser &) = delete;

    // delete move constructor and move assignment operator
    TextParser(TextParser &&) = delete;
    TextParser &operator=(TextParser &&) = delete;

public:
    /*
     * Get the visitor, the parser calls it for every value.
     */
    [[nodiscard]] TextVisitor &visitor()
    {
        // expose the visitor
        return this->textVisitor;
    }

    /*
     * Tell whether the visitor points into the buffer, the parser asks before it reuses or replaces the buffer.
     */
    [[nodiscard]] bool referenced() const
    {
        // ask the visitor
        return this->textVisitor.referenced();
    }

    /*
     * Set the flag of the visitor, the parser clears it after it handed the buffer to the hook.
     */
    void set_referenced(const bool referenced)
    {
        // tell the visitor
        this->textVisitor.set_referenced(referenced);
    }

    /*
     * Copy bytes into the buffer of the parser.
     */
    void feed(const std::string &bytes)
    {
        // make room, copy and hand the bytes over
        this->reserve_buffer(bytes.size());
        std::memcpy(this->buffer(), bytes.data(), bytes.size());
        this->buffer_consumed(bytes.size());
    }

private:
    TextVisitor textVisitor; // visitor of every value
};

} // namespace

class TestApiMessagePackParser
{
public:
    /*
     * MessagePack streaming parser test fixture.
     */
    TestApiMessagePackParser()
        : keptBuffers()
    {}
    ~TestApiMessagePackParser()
    {
        // drop the buffers that a test left with the hook
        this->keptBuffers.release();
    }

    // delete copy and move operators
    TestApiMessagePackParser(const TestApiMessagePackParser &other) = delete;
    TestApiMessagePackParser &operator=(const TestApiMessagePackParser &other) = delete;
    TestApiMessagePackParser(TestApiMessagePackParser &&other) noexcept = delete;
    TestApiMessagePackParser &operator=(TestApiMessagePackParser &&other) noexcept = delete;

protected:
    static constexpr size_t SmallSize = 16; // initial buffer bytes that force the parser to grow
    static constexpr size_t LargeSize = 4096; // initial buffer bytes that hold every message of a test
    KeptBuffers keptBuffers; // hook of the buffers that a referencing visitor still points into
};

TEST_CASE_METHOD(TestApiMessagePackParser,
                 "The parser visits a message fed one byte at a time once its last byte arrives",
                 "[ApiMessagePackParser][testChunkedFeed]")
{
    // [1, "ab", nil] and [true, false] in one stream
    TextParser textParser(keptBuffers, LargeSize, false);
    const std::string bytes = std::string("\x93\x01\xA2\x61\x62\xC0\x92\xC3\xC2", 9);

    // the first message completes with its sixth byte
    size_t completeCount = 0;
    std::vector<size_t> completeOffsets;
    for (size_t index = 0; index < bytes.size(); ++index) {
        textParser.feed(bytes.substr(index, 1));
        while (textParser.next()) {
            ++completeCount;
            completeOffsets.push_back(index + 1);
        }
    }
    REQUIRE(completeCount == static_cast<size_t>(2));
    REQUIRE(completeOffsets[0] == static_cast<size_t>(6));
    REQUIRE(completeOffsets[1] == bytes.size());

    // the parser keeps its state between the chunks, so every value is visited once
    REQUIRE(textParser.visitor().takeText() == "[3 1 ab null ] [2 true false ]");
    REQUIRE(textParser.parsed_size() == bytes.size());
    REQUIRE(textParser.nonparsed_size() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(
    TestApiMessagePackParser,
    "A referencing visitor makes the parser hand its old buffer to the hook instead of reusing it",
    "[ApiMessagePackParser][testReferenced]")
{
    // a str of 12 bytes grows the buffer of 16 bytes to 32, a str of 20 bytes behind it does not fit any more
    const std::string first
        = std::string("\x91\xAC\x66\x69\x72\x73\x74\x2D\x73\x74\x72\x69\x6E\x67", 14);
    const std::string second = std::string(
        "\x91\xB4\x73\x65\x63\x6F\x6E\x64\x2D\x76\x61\x6C\x75\x65\x2D\x69\x73\x2D\x6C\x6F\x6E\x67",
        22);

    // a visitor that keeps views marks itself and the parser hands the buffer to the hook when it grows
    TextParser keepingParser(keptBuffers, SmallSize, true);
    keepingParser.feed(first);
    REQUIRE(keepingParser.next());
    REQUIRE(keepingParser.referenced());
    keepingParser.feed(second);
    REQUIRE(keepingParser.next());
    REQUIRE(keptBuffers.getCount() == static_cast<size_t>(1));

    // the views of both values still read their bytes
    REQUIRE(keepingParser.visitor().getViews().size() == static_cast<size_t>(2));
    REQUIRE(keepingParser.visitor().getViews()[0] == "first-string");
    REQUIRE(keepingParser.visitor().getViews()[1] == "second-value-is-long");

    // a visitor that copies leaves referenced() false and the parser rewinds its buffer without the hook
    KeptBuffers unusedBuffers;
    TextParser copyingParser(unusedBuffers, SmallSize, false);
    copyingParser.feed(first);
    REQUIRE(copyingParser.next());
    REQUIRE_FALSE(copyingParser.referenced());
    copyingParser.feed(second);
    REQUIRE(copyingParser.next());
    REQUIRE(unusedBuffers.getCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(
    TestApiMessagePackParser,
    "The parser reports a bad byte to the visitor and waits for the rest of a short message",
    "[ApiMessagePackParser][testErrors]")
{
    // the reserved byte C1 inside an array, the offsets count the 4 bytes of the reference counter of the buffer
    TextParser badParser(keptBuffers, LargeSize, false);
    badParser.feed(std::string("\x92\x01\xC1", 3));
    REQUIRE_FALSE(badParser.next());
    REQUIRE(badParser.visitor().takeText() == "[2 1 parse_error(5,6)");

    // an array that announces two items and holds one waits for more bytes without a callback
    TextParser shortParser(keptBuffers, LargeSize, false);
    shortParser.feed(std::string("\x92\x01", 2));
    REQUIRE_FALSE(shortParser.next());
    REQUIRE(shortParser.visitor().takeText() == "[2 1");

    // its last item completes it
    shortParser.feed(std::string("\x02", 1));
    REQUIRE(shortParser.next());
    REQUIRE(shortParser.visitor().takeText() == "2 ]");
}

TEST_CASE_METHOD(TestApiMessagePackParser,
                 "A visitor that returns false stops the parser inside the message",
                 "[ApiMessagePackParser][testStopVisitor]")
{
    // the integer 99 stops the visitor
    TextParser stoppedParser(keptBuffers, LargeSize, false);
    stoppedParser.feed(std::string("\x93\x01\x63\x02", 4));
    REQUIRE_FALSE(stoppedParser.next());
    REQUIRE(stoppedParser.visitor().takeText() == "[3 1 99");
    REQUIRE(stoppedParser.parsed_size() == static_cast<size_t>(3));
}
