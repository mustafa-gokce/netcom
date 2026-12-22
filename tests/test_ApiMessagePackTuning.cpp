#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>

#include <catch2/catch_all.hpp>
#include <msgpack.hpp>

#include "../core/include/Utils.h"

using namespace netcom;

class TestApiMessagePackTuning
{
public:
    /*
     * MessagePack portability and tuning test fixture.
     */
    TestApiMessagePackTuning()
        : buffer()
    {}
    ~TestApiMessagePackTuning() = default;

    /*
     * Get the hex text of the bytes packed into the buffer of the fixture and clear the buffer.
     */
    [[nodiscard]] std::string takePackedHex()
    {
        // read the bytes, then start the next value on an empty buffer
        const std::string hexText = Utils::getHexText(reinterpret_cast<const uint8_t *>(
                                                          this->buffer.data()),
                                                      this->buffer.size());
        this->buffer.clear();
        return hexText;
    }

    // delete copy and move operators
    TestApiMessagePackTuning(const TestApiMessagePackTuning &other) = delete;
    TestApiMessagePackTuning &operator=(const TestApiMessagePackTuning &other) = delete;
    TestApiMessagePackTuning(TestApiMessagePackTuning &&other) noexcept = delete;
    TestApiMessagePackTuning &operator=(TestApiMessagePackTuning &&other) noexcept = delete;

protected:
    static constexpr size_t SmallSize = 64;     // bytes of the small buffers and chunks
    static constexpr size_t ReferenceSize = 16; // bytes from which a vrefbuffer references a write
    static constexpr size_t MinimumReferenceSize = 10; // smallest reference size of a vrefbuffer
    static constexpr size_t ReserveSize = 100000; // bytes that the unpacker is asked to reserve
    static constexpr size_t TreeZoneSize = 73;    // zone bytes of [1, "a", {}] with 64-bit pointers
    msgpack::sbuffer buffer;                      // buffer that every check packs into
};

TEST_CASE_METHOD(TestApiMessagePackTuning,
                 "A plain char packs as the integer it holds, so its bytes follow the sign of char",
                 "[ApiMessagePackTuning][testCharSign]")
{
    // the byte 0xFF in a plain char is -1 where char is signed and 255 where it is not
    msgpack::pack(buffer, static_cast<char>(static_cast<uint8_t>(0xFF)));
    const std::string expectedHex = std::numeric_limits<char>::is_signed ? "FF" : "CC FF";
    REQUIRE(takePackedHex() == expectedHex);

    // int8_t and uint8_t give the same bytes in every build
    msgpack::pack(buffer, int8_t(-1));
    REQUIRE(takePackedHex() == "FF");
    msgpack::pack(buffer, uint8_t(0xFF));
    REQUIRE(takePackedHex() == "CC FF");
}

TEST_CASE_METHOD(TestApiMessagePackTuning,
                 "The byte order macros name the host order, the wire is big-endian on every host",
                 "[ApiMessagePackTuning][testByteOrder]")
{
    // exactly one of the two macros is set
    REQUIRE(MSGPACK_ENDIAN_LITTLE_BYTE + MSGPACK_ENDIAN_BIG_BYTE == 1);

    // a 16-bit and a 32-bit value go out with their high byte first
    msgpack::pack(buffer, uint16_t(0x0102));
    REQUIRE(takePackedHex() == "CD 01 02");
    msgpack::pack(buffer, uint32_t(0x01020304));
    REQUIRE(takePackedHex() == "CE 01 02 03 04");
}

TEST_CASE_METHOD(TestApiMessagePackTuning,
                 "The tuning macros hold the defaults that the constructors take",
                 "[ApiMessagePackTuning][testDefaultSizes]")
{
    // the macros of the buffers, the zone and the unpacker
    REQUIRE(MSGPACK_ZONE_CHUNK_SIZE == 8192);
    REQUIRE(MSGPACK_ZONE_ALIGN == sizeof(void *));
    REQUIRE(MSGPACK_SBUFFER_INIT_SIZE == 8192);
    REQUIRE(MSGPACK_VREFBUFFER_REF_SIZE == 32);
    REQUIRE(MSGPACK_VREFBUFFER_CHUNK_SIZE == 8192);
    REQUIRE(MSGPACK_UNPACKER_RESERVE_SIZE == 32768);
    REQUIRE(MSGPACK_EMBED_STACK_SIZE == 32);
}

TEST_CASE_METHOD(TestApiMessagePackTuning,
                 "The sizes of the zone, the buffers and the unpacker change at run time",
                 "[ApiMessagePackTuning][testRunTimeSizes]")
{
    // a zone of small chunks still serves a larger allocation
    msgpack::zone smallZone(SmallSize);
    REQUIRE_FALSE(smallZone.allocate_align(SmallSize * 4) == nullptr);

    // a small sbuffer grows on demand
    msgpack::sbuffer smallBuffer(SmallSize);
    const std::string text(SmallSize * 2, 'x');
    msgpack::pack(smallBuffer, text);
    REQUIRE(smallBuffer.size() == text.size() + 2);

    // a vrefbuffer references a write from its reference size on and copies a smaller one
    msgpack::vrefbuffer smallReferences(ReferenceSize, SmallSize);
    const std::string shortText(ReferenceSize - 1, 'a');
    const std::string longText(ReferenceSize, 'b');
    smallReferences.write(shortText.data(), shortText.size());
    smallReferences.write(longText.data(), longText.size());
    REQUIRE(smallReferences.vector_size() == static_cast<size_t>(2));
    REQUIRE(smallReferences.vector()[1].iov_base == longText.data());

    // the reference size is at least 10, one more than a packed 64-bit number
    msgpack::vrefbuffer tinyReferences(1, SmallSize);
    const std::string nineBytes(MinimumReferenceSize - 1, 'c');
    tinyReferences.write(nineBytes.data(), nineBytes.size());
    tinyReferences.write(nineBytes.data(), nineBytes.size());
    REQUIRE(tinyReferences.vector_size() == static_cast<size_t>(1));

    // the unpacker keeps the counter of the references, COUNTER_SIZE bytes, at the front of its initial buffer
    msgpack::unpacker unpacker(nullptr, nullptr, SmallSize);
    REQUIRE(unpacker.buffer_capacity() == SmallSize - COUNTER_SIZE);

    // it reserves what it is asked for
    unpacker.reserve_buffer(ReserveSize);
    REQUIRE(unpacker.buffer_capacity() >= ReserveSize);
}

TEST_CASE_METHOD(
    TestApiMessagePackTuning,
    "The zone bytes of an object tree come from aligned_zone_size, the handle operators reach it",
    "[ApiMessagePackTuning][testZoneAccounting]")
{
    // [1, "a", {}] needs 73 bytes of zone with 64-bit pointers
    const std::string bytes("\x93\x01\xA1\x61\x80", 5);
    const msgpack::object_handle handle = msgpack::unpack(bytes.data(), bytes.size());
    if (sizeof(void *) == sizeof(uint64_t)) {
        REQUIRE(msgpack::aligned_zone_size(handle.get()) == TreeZoneSize);
    }

    // a copy into a zone of that size equals the original
    msgpack::zone exactZone(msgpack::aligned_zone_size(handle.get()));
    const msgpack::object copy(handle.get(), exactZone);
    REQUIRE(copy == handle.get());

    // the handle operators give the object of the handle
    REQUIRE(handle->type == msgpack::type::ARRAY);
    REQUIRE((*handle).via.array.size == static_cast<uint32_t>(3));

    // the assert hook of msgpack-c is the assert of the C library when MSGPACK_NO_BOOST is defined, as in netcom
    MSGPACK_ASSERT(handle->via.array.size == 3);
}
