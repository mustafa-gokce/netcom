#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>
#include <msgpack.hpp>
#include <msgpack/zbuffer.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Utils.h"
#include "../message/include/Compression.h"

using namespace netcom;

class TestApiMessagePackCompression
{
public:
    /*
     * MessagePack zbuffer test fixture with a journal of 1000 strings.
     */
    TestApiMessagePackCompression()
        : journal(JournalSize, "temperature")
    {}
    ~TestApiMessagePackCompression() = default;

    // delete copy and move operators
    TestApiMessagePackCompression(const TestApiMessagePackCompression &other) = delete;
    TestApiMessagePackCompression &operator=(const TestApiMessagePackCompression &other) = delete;
    TestApiMessagePackCompression(TestApiMessagePackCompression &&other) noexcept = delete;
    TestApiMessagePackCompression &operator=(TestApiMessagePackCompression &&other) noexcept = delete;

    /*
     * Get the hex text of the first two bytes of a buffer.
     */
    [[nodiscard]] static std::string getHeadHex(const char *data)
    {
        // the header of a zlib stream
        return Utils::getHexText(reinterpret_cast<const uint8_t *>(data), 2);
    }

protected:
    static constexpr size_t JournalSize = 1000; // strings of the journal
    static constexpr size_t PlainSize = 12003;  // bytes of the packed journal
    static constexpr size_t CompressedSize
        = 66; // bytes of the journal in a zbuffer at the best compression
    static constexpr size_t MaximumSize = 65536; // maximum size of the inflated journal
    std::vector<std::string> journal;            // journal that every check packs
};

TEST_CASE_METHOD(
    TestApiMessagePackCompression,
    "A zbuffer at the best compression shrinks the journal from 12003 to 66 bytes of a zlib stream",
    "[ApiMessagePackCompression][testJournal]")
{
    // the plain bytes
    msgpack::sbuffer plainBuffer;
    msgpack::pack(plainBuffer, journal);
    REQUIRE(plainBuffer.size() == PlainSize);

    // the zlib stream ends with flush
    msgpack::zbuffer compressedBuffer(Z_BEST_COMPRESSION);
    msgpack::pack(compressedBuffer, journal);
    REQUIRE(compressedBuffer.flush() == compressedBuffer.data());
    REQUIRE(compressedBuffer.size() == CompressedSize);
    REQUIRE(getHeadHex(compressedBuffer.data()) == "78 DA");

    // inflating the zlib stream gives the plain bytes, inflating it as gzip fails
    const std::string compressedBytes(compressedBuffer.data(), compressedBuffer.size());
    std::string plainBytes;
    REQUIRE(Compression::inflate(Compression::CompressionFormatType::ZLIB,
                                 compressedBytes,
                                 MaximumSize,
                                 plainBytes)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(plainBytes == std::string(plainBuffer.data(), plainBuffer.size()));
    REQUIRE(Compression::inflate(Compression::CompressionFormatType::GZIP,
                                 compressedBytes,
                                 MaximumSize,
                                 plainBytes)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestApiMessagePackCompression,
                 "A single sample grows in a zbuffer, a batch of 100 shrinks",
                 "[ApiMessagePackCompression][testRatios]")
{
    // one sample [index, sensor, value, good] and a batch of 100 of them
    static constexpr uint32_t batchSize = 100;
    static constexpr double sampleStep = 0.25;
    msgpack::sbuffer samplePlain;
    msgpack::zbuffer sampleCompressed(Z_BEST_COMPRESSION);
    msgpack::sbuffer batchPlain;
    msgpack::zbuffer batchCompressed(Z_BEST_COMPRESSION);
    msgpack::packer<msgpack::sbuffer> batchPlainPacker(batchPlain);
    msgpack::packer<msgpack::zbuffer> batchCompressedPacker(batchCompressed);
    batchPlainPacker.pack_array(batchSize);
    batchCompressedPacker.pack_array(batchSize);
    for (uint32_t index = 0; index < batchSize; ++index) {
        const msgpack::type::tuple<uint32_t, std::string, double, bool>
            sample(index, "temperature-" + std::to_string(index % 4), index * sampleStep, true);
        if (index == 0) {
            msgpack::pack(samplePlain, sample);
            msgpack::pack(sampleCompressed, sample);
        }
        batchPlainPacker.pack(sample);
        batchCompressedPacker.pack(sample);
    }
    sampleCompressed.flush();
    batchCompressed.flush();

    // the stream header and trailer cost more than one sample saves
    REQUIRE(samplePlain.size() == static_cast<size_t>(26));
    REQUIRE(sampleCompressed.size() == static_cast<size_t>(29));
    REQUIRE(batchPlain.size() == static_cast<size_t>(2603));
    REQUIRE(batchCompressed.size() == static_cast<size_t>(513));
}

TEST_CASE_METHOD(TestApiMessagePackCompression,
                 "The zbuffer refuses a write after flush and releases its buffer to the caller",
                 "[ApiMessagePackCompression][testLifecycle]")
{
    // the default level writes the header 78 9C
    msgpack::zbuffer defaultBuffer;
    msgpack::pack(defaultBuffer, journal);
    defaultBuffer.flush();
    REQUIRE(getHeadHex(defaultBuffer.data()) == "78 9C");

    // a write after flush finds the stream ended, the zbuffer throws std::bad_alloc
    REQUIRE_THROWS_AS(msgpack::pack(defaultBuffer, journal), std::bad_alloc);

    // the released buffer belongs to the caller, who frees it with free
    char *released = defaultBuffer.release_buffer();
    REQUIRE_FALSE(released == nullptr);
    REQUIRE(defaultBuffer.data() == nullptr);
    REQUIRE(defaultBuffer.size() == static_cast<size_t>(0));
    std::free(released);

    // the defaults of the zbuffer
    REQUIRE(MSGPACK_ZBUFFER_INIT_SIZE == 8192);
    REQUIRE(MSGPACK_ZBUFFER_RESERVE_SIZE == 512);
}
