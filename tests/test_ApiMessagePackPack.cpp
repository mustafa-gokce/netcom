#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>
#include <msgpack.hpp>
#include <msgpack/fbuffer.hpp>
#include <zmq.hpp>
#include <zmq_addon.hpp>

#include "../core/include/Utils.h"
#include "../tests/TestSupport.h"

using namespace netcom;

namespace {

class RecordingStream final
{
public:
    /*
     * Stream that keeps every written chunk, the smallest type that a packer accepts.
     */
    RecordingStream() = default;
    ~RecordingStream() = default;

    // delete copy constructor and copy assignment operator
    RecordingStream(const RecordingStream &) = delete;
    RecordingStream &operator=(const RecordingStream &) = delete;

    // delete move constructor and move assignment operator
    RecordingStream(RecordingStream &&) = delete;
    RecordingStream &operator=(RecordingStream &&) = delete;

public:
    /*
     * Write the bytes behind the previous ones and remember the size of the call.
     */
    void write(const char *data, const size_t size)
    {
        // keep the bytes and the size of the call
        this->bytes.append(data, size);
        this->chunkSizes.push_back(size);
    }

    /*
     * Get all bytes written so far.
     */
    [[nodiscard]] std::string getBytes() const
    {
        // expose the bytes
        return this->bytes;
    }

    /*
     * Get the size of every write call.
     */
    [[nodiscard]] std::vector<size_t> getChunkSizes() const
    {
        // expose the chunk sizes
        return this->chunkSizes;
    }

private:
    std::string bytes;              // written bytes
    std::vector<size_t> chunkSizes; // size of every write call
};

} // namespace

class TestApiMessagePackPack
{
public:
    /*
     * MessagePack pack API test fixture.
     */
    TestApiMessagePackPack() = default;
    ~TestApiMessagePackPack() = default;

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
     * Get the packed bytes as hex text and forget them.
     */
    [[nodiscard]] std::string takePackedHex()
    {
        // get the hex text of the packed bytes
        const std::string hexText = getHex(std::string(this->buffer.data(), this->buffer.size()));

        // forget the packed bytes
        this->buffer.clear();

        // expose the hex text
        return hexText;
    }

    /*
     * Get the packed bytes and forget them.
     */
    [[nodiscard]] std::string takePackedBytes()
    {
        // get the packed bytes
        const std::string bytes(this->buffer.data(), this->buffer.size());

        // forget the packed bytes
        this->buffer.clear();

        // expose the bytes
        return bytes;
    }

    /*
     * Get the bytes that a vrefbuffer holds in its vector, one chunk after the other.
     */
    [[nodiscard]] static std::string getBytes(const msgpack::vrefbuffer &vectorBuffer)
    {
        // join the chunks
        std::string bytes;
        const msgpack::iovec *chunks = vectorBuffer.vector();
        std::for_each(chunks,
                      chunks + vectorBuffer.vector_size(),
                      [&bytes](const msgpack::iovec &chunk) {
                          bytes.append(static_cast<const char *>(chunk.iov_base), chunk.iov_len);
                      });

        // expose the bytes
        return bytes;
    }

    /*
     * Free a buffer that a zmq::message_t owns, called by ZeroMQ when the last reference ends.
     */
    static void freeBuffer(void *data, [[maybe_unused]] void *hint)
    {
        // release the memory that sbuffer::release() handed out
        std::free(data);
    }

    // delete copy and move operators
    TestApiMessagePackPack(const TestApiMessagePackPack &other) = delete;
    TestApiMessagePackPack &operator=(const TestApiMessagePackPack &other) = delete;
    TestApiMessagePackPack(TestApiMessagePackPack &&other) noexcept = delete;
    TestApiMessagePackPack &operator=(TestApiMessagePackPack &&other) noexcept = delete;

protected:
    msgpack::sbuffer buffer; // bytes packed by the current case
};

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "Pack writes any adaptable value into any stream with a write function",
                 "[ApiMessagePackPack][testPackFunction]")
{
    // pack into an sbuffer
    msgpack::pack(buffer, 300);
    REQUIRE(takePackedHex() == "CD 01 2C");

    // pack into a standard string stream
    std::ostringstream stream;
    msgpack::pack(stream, std::string("ab"));
    REQUIRE(getHex(stream.str()) == "A2 61 62");

    // pack into a recording stream
    RecordingStream recordingStream;
    msgpack::pack(recordingStream, true);
    REQUIRE(getHex(recordingStream.getBytes()) == "C3");
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "Pack knows the standard types and picks the wire family of each",
                 "[ApiMessagePackPack][testPackStandardTypes]")
{
    // pack text and byte views
    msgpack::pack(buffer, std::string_view("abc"));
    REQUIRE(takePackedHex() == "A3 61 62 63");
    msgpack::pack(buffer, "abc");
    REQUIRE(takePackedHex() == "A3 61 62 63");

    // pack a tuple, a pair and an array
    msgpack::pack(buffer, std::make_tuple(1, 2.5F, std::string("a")));
    REQUIRE(takePackedHex() == "93 01 CA 40 20 00 00 A1 61");
    msgpack::pack(buffer, std::make_pair(1, std::string("a")));
    REQUIRE(takePackedHex() == "92 01 A1 61");
    msgpack::pack(buffer, std::array<int, 2>{{1, 2}});
    REQUIRE(takePackedHex() == "92 01 02");

    // pack a map and an optional
    msgpack::pack(buffer, std::map<std::string, int>{{"a", 1}});
    REQUIRE(takePackedHex() == "81 A1 61 01");
    msgpack::pack(buffer, std::optional<int>());
    REQUIRE(takePackedHex() == "C0");
    msgpack::pack(buffer, std::optional<int>(7));
    REQUIRE(takePackedHex() == "07");
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "The packer writes nil and both booleans",
                 "[ApiMessagePackPack][testPackerNilAndBooleans]")
{
    // pack every call that takes no argument
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_nil();
    packer.pack_true();
    packer.pack_false();
    REQUIRE(takePackedHex() == "C0 C3 C2");

    // pack the same values through pack() of the packer
    packer.pack(msgpack::type::nil_t());
    packer.pack(true);
    packer.pack(false);
    REQUIRE(takePackedHex() == "C0 C3 C2");
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "The packer writes the native integer types by value in the shortest form",
                 "[ApiMessagePackPack][testPackerNativeIntegers]")
{
    // pack the signed and the unsigned native types
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_char('a');
    REQUIRE(takePackedHex() == "61");
    packer.pack_signed_char(static_cast<signed char>(-5));
    REQUIRE(takePackedHex() == "FB");
    packer.pack_short(static_cast<int16_t>(-129));
    REQUIRE(takePackedHex() == "D1 FF 7F");
    packer.pack_int(300);
    REQUIRE(takePackedHex() == "CD 01 2C");
    packer.pack_long(-33);
    REQUIRE(takePackedHex() == "D0 DF");
    packer.pack_long_long(-2147483649);
    REQUIRE(takePackedHex() == "D3 FF FF FF FF 7F FF FF FF");
    packer.pack_unsigned_char(static_cast<uint8_t>(200));
    REQUIRE(takePackedHex() == "CC C8");
    packer.pack_unsigned_short(static_cast<uint16_t>(65535));
    REQUIRE(takePackedHex() == "CD FF FF");
    packer.pack_unsigned_int(65536);
    REQUIRE(takePackedHex() == "CE 00 01 00 00");
    packer.pack_unsigned_long(4294967295);
    REQUIRE(takePackedHex() == "CE FF FF FF FF");
    packer.pack_unsigned_long_long(std::numeric_limits<uint64_t>::max());
    REQUIRE(takePackedHex() == "CF FF FF FF FF FF FF FF FF");

    // pack a wide character, which becomes an integer of its value
    packer.pack_wchar(L'A');
    REQUIRE(takePackedHex() == "41");

    // long is 32 bits on MinGW and 64 bits on Linux, the bytes of a value that fits both are the same
    msgpack::pack(buffer, static_cast<std::time_t>(300));
    REQUIRE(takePackedHex() == "CD 01 2C");
    msgpack::pack(buffer, static_cast<std::intmax_t>(300));
    REQUIRE(takePackedHex() == "CD 01 2C");
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "The packer writes the fixed-width integers in the shortest form",
                 "[ApiMessagePackPack][testPackerFixedWidthIntegers]")
{
    // pack the unsigned widths with a value that fits fixint
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_uint8(5);
    packer.pack_uint16(5);
    packer.pack_uint32(5);
    packer.pack_uint64(5);
    REQUIRE(takePackedHex() == "05 05 05 05");

    // pack the signed widths with a value that fits fixint
    packer.pack_int8(-5);
    packer.pack_int16(-5);
    packer.pack_int32(-5);
    packer.pack_int64(-5);
    REQUIRE(takePackedHex() == "FB FB FB FB");

    // pack values that need the next wider form
    packer.pack_uint8(200);
    packer.pack_uint16(65535);
    packer.pack_uint32(4294967295);
    packer.pack_uint64(4294967296);
    REQUIRE(takePackedHex() == "CC C8 CD FF FF CE FF FF FF FF CF 00 00 00 01 00 00 00 00");
    packer.pack_int8(-128);
    packer.pack_int16(-32768);
    packer.pack_int32(-2147483647 - 1);
    packer.pack_int64(std::numeric_limits<int64_t>::min());
    REQUIRE(takePackedHex() == "D0 80 D1 80 00 D2 80 00 00 00 D3 80 00 00 00 00 00 00 00");
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "The fix calls and the fix types keep the width when a stable size matters",
                 "[ApiMessagePackPack][testPackerFixWidth]")
{
    // pack the value 5 in every fixed width through the packer
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_fix_uint8(5);
    REQUIRE(takePackedHex() == "CC 05");
    packer.pack_fix_uint16(5);
    REQUIRE(takePackedHex() == "CD 00 05");
    packer.pack_fix_uint32(5);
    REQUIRE(takePackedHex() == "CE 00 00 00 05");
    packer.pack_fix_uint64(5);
    REQUIRE(takePackedHex() == "CF 00 00 00 00 00 00 00 05");
    packer.pack_fix_int8(5);
    REQUIRE(takePackedHex() == "D0 05");
    packer.pack_fix_int16(5);
    REQUIRE(takePackedHex() == "D1 00 05");
    packer.pack_fix_int32(5);
    REQUIRE(takePackedHex() == "D2 00 00 00 05");
    packer.pack_fix_int64(5);
    REQUIRE(takePackedHex() == "D3 00 00 00 00 00 00 00 05");

    // pack the same widths through the fix types of pack()
    msgpack::pack(buffer, msgpack::type::fix_uint8(5));
    REQUIRE(takePackedHex() == "CC 05");
    msgpack::pack(buffer, msgpack::type::fix_uint16(5));
    REQUIRE(takePackedHex() == "CD 00 05");
    msgpack::pack(buffer, msgpack::type::fix_uint32(5));
    REQUIRE(takePackedHex() == "CE 00 00 00 05");
    msgpack::pack(buffer, msgpack::type::fix_uint64(5));
    REQUIRE(takePackedHex() == "CF 00 00 00 00 00 00 00 05");
    msgpack::pack(buffer, msgpack::type::fix_int8(5));
    REQUIRE(takePackedHex() == "D0 05");
    msgpack::pack(buffer, msgpack::type::fix_int16(5));
    REQUIRE(takePackedHex() == "D1 00 05");
    msgpack::pack(buffer, msgpack::type::fix_int32(5));
    REQUIRE(takePackedHex() == "D2 00 00 00 05");
    msgpack::pack(buffer, msgpack::type::fix_int64(5));
    REQUIRE(takePackedHex() == "D3 00 00 00 00 00 00 00 05");
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "The packer writes float 32 and float 64",
                 "[ApiMessagePackPack][testPackerFloats]")
{
    // pack a float and a double
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_float(2.5F);
    REQUIRE(takePackedHex() == "CA 40 20 00 00");
    packer.pack_double(2.5);
    REQUIRE(takePackedHex() == "CB 40 04 00 00 00 00 00 00");

    // pack() chooses the width by the type of the argument
    msgpack::pack(buffer, 1.0F);
    REQUIRE(takePackedHex() == "CA 3F 80 00 00");
    msgpack::pack(buffer, 1.0);
    REQUIRE(takePackedHex() == "CB 3F F0 00 00 00 00 00 00");
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "The packer writes str, bin and ext as a header followed by a body",
                 "[ApiMessagePackPack][testPackerHeaderAndBody]")
{
    // pack a str in one piece
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_str(3);
    packer.pack_str_body("abc", 3);
    REQUIRE(takePackedHex() == "A3 61 62 63");

    // pack a str whose body arrives in two pieces
    packer.pack_str(5);
    packer.pack_str_body("ab", 2);
    packer.pack_str_body("cde", 3);
    REQUIRE(takePackedHex() == "A5 61 62 63 64 65");

    // pack a bin and an ext in the same way
    packer.pack_bin(2);
    packer.pack_bin_body("\x01\x02", 2);
    REQUIRE(takePackedHex() == "C4 02 01 02");
    packer.pack_ext(4, 7);
    packer.pack_ext_body("\x01\x02\x03\x04", 4);
    REQUIRE(takePackedHex() == "D6 07 01 02 03 04");

    // the header alone chooses the family of the length
    packer.pack_str(31);
    REQUIRE(takePackedHex() == "BF");
    packer.pack_str(32);
    REQUIRE(takePackedHex() == "D9 20");
    packer.pack_str(256);
    REQUIRE(takePackedHex() == "DA 01 00");
    packer.pack_str(65536);
    REQUIRE(takePackedHex() == "DB 00 01 00 00");
    packer.pack_bin(255);
    REQUIRE(takePackedHex() == "C4 FF");
    packer.pack_bin(256);
    REQUIRE(takePackedHex() == "C5 01 00");
    packer.pack_bin(65536);
    REQUIRE(takePackedHex() == "C6 00 01 00 00");
    packer.pack_ext(0, 1);
    REQUIRE(takePackedHex() == "C7 00 01");
    packer.pack_ext(16, 1);
    REQUIRE(takePackedHex() == "D8 01");
    packer.pack_ext(17, -1);
    REQUIRE(takePackedHex() == "C7 11 FF");
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "The legacy raw calls have no str 8 form",
                 "[ApiMessagePackPack][testPackerV4Raw]")
{
    // pack raw of 31 and 40 bytes, 40 bytes use raw 16 where str has str 8
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_v4raw(31);
    REQUIRE(takePackedHex() == "BF");
    packer.pack_v4raw(40);
    REQUIRE(takePackedHex() == "DA 00 28");
    packer.pack_str(40);
    REQUIRE(takePackedHex() == "D9 28");

    // pack the body of a raw
    packer.pack_v4raw(2);
    packer.pack_v4raw_body("ab", 2);
    REQUIRE(takePackedHex() == "A2 61 62");
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "The packer writes only the header of an array or a map",
                 "[ApiMessagePackPack][testPackerArrayAndMap]")
{
    // pack the headers at the boundaries of fixarray, array 16 and array 32
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_array(0);
    packer.pack_array(15);
    packer.pack_array(16);
    packer.pack_array(65535);
    packer.pack_array(65536);
    REQUIRE(takePackedHex() == "90 9F DC 00 10 DC FF FF DD 00 01 00 00");

    // pack the headers at the boundaries of fixmap, map 16 and map 32
    packer.pack_map(0);
    packer.pack_map(15);
    packer.pack_map(16);
    packer.pack_map(65535);
    packer.pack_map(65536);
    REQUIRE(takePackedHex() == "80 8F DE 00 10 DE FF FF DF 00 01 00 00");

    // pack the map {"a": 1, "b": [1, 2.5, nil]} of the first-byte table by hand
    packer.pack_map(2);
    packer.pack("a");
    packer.pack(1);
    packer.pack("b");
    packer.pack_array(3);
    packer.pack(1);
    packer.pack(2.5);
    packer.pack_nil();
    REQUIRE(takePackedHex() == "82 A1 61 01 A1 62 93 01 CB 40 04 00 00 00 00 00 00 C0");
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "An array that holds fewer items than declared swallows the next message",
                 "[ApiMessagePackPack][testPackerCountMismatch]")
{
    // declare three items, write two and then write a second message
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_array(3);
    packer.pack(1);
    packer.pack(2);
    packer.pack_nil();
    REQUIRE(takePackedHex() == "93 01 02 C0");

    // the same bytes read as one message: the second message became the third item
    const std::string bytes = "\x93\x01\x02\xC0";
    size_t offset = 0;
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size(), offset);
    REQUIRE(handle.get().via.array.size == static_cast<uint32_t>(3));
    REQUIRE(handle.get().via.array.ptr[2].is_nil());
    REQUIRE(offset == bytes.size());

    // declare two items, write three: the third one is left behind as a message of its own
    packer.pack_array(2);
    packer.pack(1);
    packer.pack(2);
    packer.pack(3);
    const std::string leftoverBytes = takePackedBytes();
    size_t leftoverOffset = 0;
    const msgpack::object_handle leftoverHandle = msgpack::unpack(leftoverBytes.data(),
                                                                  leftoverBytes.size(),
                                                                  leftoverOffset);
    REQUIRE(leftoverHandle.get().via.array.size == static_cast<uint32_t>(2));
    REQUIRE(leftoverOffset < leftoverBytes.size());
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "Several messages in one buffer unpack one after the other",
                 "[ApiMessagePackPack][testPackerSeveralMessages]")
{
    // pack three messages into the same buffer
    msgpack::pack(buffer, 1);
    msgpack::pack(buffer, std::string("two"));
    msgpack::pack(buffer, std::vector<int>{3, 3, 3});
    REQUIRE(getHex(std::string(buffer.data(), buffer.size())) == "01 A3 74 77 6F 93 03 03 03");

    // unpack them with the offset that every call advances
    size_t offset = 0;
    const msgpack::object_handle first = msgpack::unpack(buffer.data(), buffer.size(), offset);
    REQUIRE(first.get().as<int>() == 1);
    const msgpack::object_handle second = msgpack::unpack(buffer.data(), buffer.size(), offset);
    REQUIRE(second.get().as<std::string>() == "two");
    const msgpack::object_handle third = msgpack::unpack(buffer.data(), buffer.size(), offset);
    REQUIRE(third.get().as<std::vector<int>>() == std::vector<int>{3, 3, 3});
    REQUIRE(offset == buffer.size());
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "The sbuffer keeps its bytes until it is cleared or released",
                 "[ApiMessagePackPack][testSbuffer]")
{
    // write bytes directly
    msgpack::sbuffer ownBuffer;
    REQUIRE(ownBuffer.size() == static_cast<size_t>(0));
    ownBuffer.write("\x01\x02", 2);
    ownBuffer.write("\x03", 1);
    REQUIRE(ownBuffer.size() == static_cast<size_t>(3));
    REQUIRE(getHex(std::string(ownBuffer.data(), ownBuffer.size())) == "01 02 03");

    // clear it and reuse it
    ownBuffer.clear();
    REQUIRE(ownBuffer.size() == static_cast<size_t>(0));
    msgpack::pack(ownBuffer, 7);
    REQUIRE(getHex(std::string(ownBuffer.data(), ownBuffer.size())) == "07");

    // release the memory, the caller frees it and the buffer is empty again
    char *released = ownBuffer.release();
    const bool hasReleasedData = released != nullptr;
    REQUIRE(hasReleasedData);
    REQUIRE(static_cast<uint8_t>(released[0]) == static_cast<uint8_t>(7));
    std::free(released);
    REQUIRE(ownBuffer.size() == static_cast<size_t>(0));
    REQUIRE(ownBuffer.data() == nullptr);

    // a buffer with a tiny initial size grows on demand
    msgpack::sbuffer smallBuffer(1);
    const std::string text(1000, 'x');
    msgpack::pack(smallBuffer, text);
    REQUIRE(smallBuffer.size() == static_cast<size_t>(1003));

    // a buffer can not be copied, only moved
    REQUIRE_FALSE(std::is_copy_constructible<msgpack::sbuffer>::value);
    REQUIRE(std::is_move_constructible<msgpack::sbuffer>::value);
}

TEST_CASE_METHOD(
    TestApiMessagePackPack,
    "An sbuffer grows past its initial size and keeps every byte behind a fresh pointer",
    "[ApiMessagePackPack][testSbufferGrowth]")
{
    // write one byte into a tiny buffer
    msgpack::sbuffer tinyBuffer(1);
    tinyBuffer.write("\x01", 1);
    const bool hasData = tinyBuffer.data() != nullptr;
    REQUIRE(hasData);

    // write far more than fits, the buffer reallocates and a pointer taken before is not used again
    const std::string filler(100000, 'f');
    tinyBuffer.write(filler.data(), filler.size());
    REQUIRE(tinyBuffer.size() == filler.size() + 1);

    // read the bytes through a fresh pointer
    const std::string bytes(tinyBuffer.data(), tinyBuffer.size());
    REQUIRE(static_cast<uint8_t>(bytes.at(0)) == static_cast<uint8_t>(1));
    REQUIRE(isEqual(bytes.substr(1), filler));
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "The vrefbuffer copies small writes and references large ones",
                 "[ApiMessagePackPack][testVrefbuffer]")
{
    // pack a small header and a large bin body with the default reference size of 32 bytes
    msgpack::vrefbuffer vectorBuffer;
    const std::string payload(100, 'p');
    msgpack::packer<msgpack::vrefbuffer> packer(vectorBuffer);
    packer.pack_array(2);
    packer.pack(7);
    packer.pack_bin(static_cast<uint32_t>(payload.size()));
    packer.pack_bin_body(payload.data(), static_cast<uint32_t>(payload.size()));

    // the header bytes are joined into one chunk and the payload stays where it was
    REQUIRE(vectorBuffer.vector_size() == static_cast<size_t>(2));
    const msgpack::iovec *chunks = vectorBuffer.vector();
    REQUIRE(chunks[0].iov_len == static_cast<size_t>(4));
    REQUIRE(chunks[1].iov_base == static_cast<const void *>(payload.data()));
    REQUIRE(chunks[1].iov_len == payload.size());

    // the chunks together are the same message that an sbuffer holds
    msgpack::pack(buffer, std::make_tuple(7, std::vector<char>(payload.cbegin(), payload.cend())));
    REQUIRE(isEqual(getBytes(vectorBuffer), takePackedBytes()));

    // clear the buffer and use it again
    vectorBuffer.clear();
    REQUIRE(vectorBuffer.vector_size() == static_cast<size_t>(0));
    packer.pack(1);
    REQUIRE(getHex(getBytes(vectorBuffer)) == "01");
}

TEST_CASE_METHOD(
    TestApiMessagePackPack,
    "The vrefbuffer takes chunks by reference or by copy and moves them to another one",
    "[ApiMessagePackPack][testVrefbufferAppendAndMigrate]")
{
    // append a chunk by reference and a chunk by copy
    msgpack::vrefbuffer vectorBuffer(8, 64);
    const std::string referenced = "referenced";
    vectorBuffer.append_ref(referenced.data(), referenced.size());
    std::string copied = "copied";
    vectorBuffer.append_copy(copied.data(), copied.size());
    copied.assign("CHANGED");
    REQUIRE(vectorBuffer.vector_size() == static_cast<size_t>(2));
    REQUIRE(vectorBuffer.vector()[0].iov_base == static_cast<const void *>(referenced.data()));
    REQUIRE(isEqual(getBytes(vectorBuffer), "referencedcopied"));

    // a small write is copied and a write above the reference size is referenced
    vectorBuffer.write("tiny", 4);
    const std::string large = "a-large-chunk";
    vectorBuffer.write(large.data(), large.size());
    REQUIRE(vectorBuffer.vector()[vectorBuffer.vector_size() - 1].iov_base
            == static_cast<const void *>(large.data()));

    // migrate gives all chunks to another buffer and empties the first one
    msgpack::vrefbuffer target;
    vectorBuffer.migrate(&target);
    REQUIRE(vectorBuffer.vector_size() == static_cast<size_t>(0));
    REQUIRE(isEqual(getBytes(target), "referencedcopiedtinya-large-chunk"));
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "A vrefbuffer travels as a multipart message without joining its chunks",
                 "[ApiMessagePackPack][testVrefbufferMultipart]")
{
    // pack a record with a large payload into a vrefbuffer
    msgpack::vrefbuffer vectorBuffer;
    const std::string payload(200, 'q');
    msgpack::packer<msgpack::vrefbuffer> packer(vectorBuffer);
    packer.pack_array(2);
    packer.pack_str(5);
    packer.pack_str_body("title", 5);
    packer.pack_bin(static_cast<uint32_t>(payload.size()));
    packer.pack_bin_body(payload.data(), static_cast<uint32_t>(payload.size()));

    // connect two pair sockets in process
    zmq::context_t context;
    zmq::socket_t sender(context, zmq::socket_type::pair);
    zmq::socket_t receiver(context, zmq::socket_type::pair);
    sender.set(zmq::sockopt::linger, 0);
    receiver.set(zmq::sockopt::linger, 0);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("ApiMessagePackPack");
    receiver.bind(endpoint);
    sender.connect(endpoint);

    // send every chunk as one frame
    const msgpack::iovec *chunks = vectorBuffer.vector();
    const size_t chunkCount = vectorBuffer.vector_size();
    REQUIRE(chunkCount == static_cast<size_t>(2));
    for (size_t index = 0; index < chunkCount; ++index) {
        const zmq::send_flags flags = index + 1 < chunkCount ? zmq::send_flags::sndmore
                                                             : zmq::send_flags::none;
        const zmq::send_result_t sentSize = sender.send(zmq::const_buffer(chunks[index].iov_base,
                                                                          chunks[index].iov_len),
                                                        flags);
        REQUIRE(sentSize.has_value());
    }

    // receive the frames of the other side
    std::vector<zmq::message_t> frames;
    const bool received = TestSupport::waitFor([&receiver, &frames]() {
        // receive all frames of the message when they are there
        const zmq::recv_result_t result = zmq::recv_multipart(receiver,
                                                              std::back_inserter(frames),
                                                              zmq::recv_flags::dontwait);
        return result.has_value();
    });
    REQUIRE(received);
    REQUIRE(frames.size() == chunkCount);
    REQUIRE(frames.at(1).size() == payload.size());

    // join the frames and unpack the record
    std::string joined;
    std::for_each(frames.cbegin(), frames.cend(), [&joined](const zmq::message_t &frame) {
        joined.append(frame.data<char>(), frame.size());
    });
    const msgpack::object_handle handle = msgpack::unpack(joined.data(), joined.size());
    REQUIRE(handle.get().via.array.size == static_cast<uint32_t>(2));
    REQUIRE(handle.get().via.array.ptr[0].as<std::string>() == "title");
    REQUIRE(isEqual(handle.get().via.array.ptr[1].as<std::string>(), payload));
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "A message that was packed into an sbuffer is sent by copy or by ownership",
                 "[ApiMessagePackPack][testPackIntoMessage]")
{
    // pack a record
    msgpack::pack(buffer, std::make_tuple(1, std::string("abc")));
    const std::string expectedBytes(buffer.data(), buffer.size());

    // copy the bytes into a message
    const zmq::message_t copiedMessage(buffer.data(), buffer.size());
    REQUIRE(copiedMessage.size() == expectedBytes.size());
    REQUIRE(isEqual(std::string(copiedMessage.data<char>(), copiedMessage.size()), expectedBytes));

    // give the memory of the buffer to a message, which frees it with the function
    const size_t releasedSize = buffer.size();
    char *releasedData = buffer.release();
    const zmq::message_t ownedMessage(releasedData,
                                      releasedSize,
                                      &TestApiMessagePackPack::freeBuffer);
    REQUIRE(ownedMessage.size() == releasedSize);
    REQUIRE(isEqual(std::string(ownedMessage.data<char>(), ownedMessage.size()), expectedBytes));
    REQUIRE(buffer.size() == static_cast<size_t>(0));

    // unpack from the message without another copy of the bytes
    const msgpack::object_handle handle = msgpack::unpack(ownedMessage.data<char>(),
                                                          ownedMessage.size());
    REQUIRE(handle.get().via.array.ptr[1].as<std::string>() == "abc");
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "The fbuffer writes to a file that is opened in binary mode",
                 "[ApiMessagePackPack][testFbuffer]")
{
    // open a named file for binary output, the bytes 0x0A and 0x0D0A must stay as they are
    static const std::string path = "netcom_pack_test.msgpack";
    std::FILE *file = std::fopen(path.c_str(), "wb");
    REQUIRE_FALSE(file == nullptr);
    msgpack::fbuffer fileBuffer(file);
    msgpack::packer<msgpack::fbuffer> packer(fileBuffer);
    packer.pack_array(3);
    packer.pack(10);
    packer.pack(13);
    packer.pack_bin(2);
    packer.pack_bin_body("\x0D\x0A", 2);
    REQUIRE(fileBuffer.file() == file);
    REQUIRE(std::fclose(file) == 0);

    // read the file back as bytes
    std::ifstream input(path, std::ios::in | std::ios::binary);
    REQUIRE(input.is_open());
    const std::string content((std::istreambuf_iterator<char>(input)),
                              std::istreambuf_iterator<char>());
    input.close();
    REQUIRE(getHex(content) == "93 0A 0D C4 02 0D 0A");

    // remove the file
    REQUIRE(std::remove(path.c_str()) == 0);
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "A custom stream needs only a write function and sees header and body apart",
                 "[ApiMessagePackPack][testCustomStream]")
{
    // pack a bin with a header call and a body call
    RecordingStream stream;
    msgpack::packer<RecordingStream> packer(stream);
    packer.pack_bin(3);
    packer.pack_bin_body("\x01\x02\x03", 3);
    REQUIRE(getHex(stream.getBytes()) == "C4 03 01 02 03");

    // the packer wrote the header in one call and the body in another
    REQUIRE(stream.getChunkSizes().size() >= static_cast<size_t>(2));
    REQUIRE(stream.getChunkSizes().back() == static_cast<size_t>(3));
}

TEST_CASE_METHOD(TestApiMessagePackPack,
                 "An unpacked object packs again and an object of a value packs like the value",
                 "[ApiMessagePackPack][testPackObject]")
{
    // unpack a map and pack the object
    static constexpr size_t byteCount = 18;
    const std::string
        bytes("\x82\xA1\x61\x01\xA1\x62\x93\x01\xCB\x40\x04\x00\x00\x00\x00\x00\x00\xC0", byteCount);
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());
    msgpack::pack(buffer, handle.get());
    REQUIRE(isEqual(takePackedBytes(), bytes));

    // build an object of a value in a zone and pack it
    msgpack::zone zone;
    const msgpack::object object(std::vector<int>{1, 2, 3}, zone);
    msgpack::pack(buffer, object);
    REQUIRE(takePackedHex() == "93 01 02 03");
    REQUIRE(object.type == msgpack::type::object_type::ARRAY);
}
