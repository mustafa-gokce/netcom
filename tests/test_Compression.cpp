#include <cstddef>
#include <cstdint>
#include <string>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Utils.h"
#include "../message/include/Compression.h"

using namespace netcom;

class TestCompression
{
public:
    /*
     * Compression test fixture with a repetitive telemetry text.
     */
    TestCompression()
        : plainText()
    {
        // the same sample line again and again, as a batch of one sensor
        for (size_t index = 0; index < this->LineCount; ++index) {
            this->plainText += "site1.dev0042 temperature 21.5 good\n";
        }
    }
    ~TestCompression() = default;

    // delete copy and move operators
    TestCompression(const TestCompression &other) = delete;
    TestCompression &operator=(const TestCompression &other) = delete;
    TestCompression(TestCompression &&other) noexcept = delete;
    TestCompression &operator=(TestCompression &&other) noexcept = delete;

    /*
     * Get the hex text of the first bytes of a text.
     */
    [[nodiscard]] static std::string getHeadHex(const std::string &text, const size_t size)
    {
        // the bytes as hex
        return Utils::getHexText(reinterpret_cast<const uint8_t *>(text.data()), size);
    }

protected:
    static constexpr size_t LineCount = 1000;    // lines of the plain text
    static constexpr size_t LargeSize = 1048576; // maximum size well above the plain text
    static constexpr size_t BombSize = 16777216; // bytes of zeros behind the inflate bomb
    static constexpr size_t BombLimit = 1048576; // maximum size that the bomb passes
    static constexpr size_t GzipChecksumOffset
        = 8;               // the CRC32 of a gzip member starts 8 bytes before its end
    std::string plainText; // text that every round trip compresses
};

TEST_CASE_METHOD(TestCompression,
                 "Both formats bring the text back, zlib starts with 78 DA and gzip with 1F 8B 08",
                 "[Compression][testRoundTrip]")
{
    // the zlib stream of the best compression
    std::string zlibBytes;
    REQUIRE(Compression::deflate(Compression::CompressionFormatType::ZLIB, plainText, zlibBytes)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(getHeadHex(zlibBytes, 2) == "78 DA");
    REQUIRE(zlibBytes.size() < plainText.size() / 100);
    std::string zlibText;
    REQUIRE(Compression::inflate(Compression::CompressionFormatType::ZLIB,
                                 zlibBytes,
                                 LargeSize,
                                 zlibText)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(zlibText == plainText);

    // the gzip member, deflate method 8
    std::string gzipBytes;
    REQUIRE(Compression::deflate(Compression::CompressionFormatType::GZIP, plainText, gzipBytes)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(getHeadHex(gzipBytes, 3) == "1F 8B 08");
    std::string gzipText;
    REQUIRE(Compression::inflate(Compression::CompressionFormatType::GZIP,
                                 gzipBytes,
                                 LargeSize,
                                 gzipText)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(gzipText == plainText);

    // an empty input is a stream too
    std::string emptyBytes;
    REQUIRE(Compression::deflate(Compression::CompressionFormatType::ZLIB, "", emptyBytes)
            == Definitions::MessageStatusType::DECODED);
    std::string emptyText = "stale";
    REQUIRE(Compression::inflate(Compression::CompressionFormatType::ZLIB,
                                 emptyBytes,
                                 LargeSize,
                                 emptyText)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(emptyText.empty());
}

TEST_CASE_METHOD(TestCompression,
                 "The maximum size refuses a stream before it passes, an inflate bomb included",
                 "[Compression][testMaximumSize]")
{
    // the text fits at its own size and not one byte below
    std::string zlibBytes;
    REQUIRE(Compression::deflate(Compression::CompressionFormatType::ZLIB, plainText, zlibBytes)
            == Definitions::MessageStatusType::DECODED);
    std::string text;
    REQUIRE(Compression::inflate(Compression::CompressionFormatType::ZLIB,
                                 zlibBytes,
                                 plainText.size(),
                                 text)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(Compression::inflate(Compression::CompressionFormatType::ZLIB,
                                 zlibBytes,
                                 plainText.size() - 1,
                                 text)
            == Definitions::MessageStatusType::TOO_LARGE);
    REQUIRE(text.empty());

    // 16 MiB of zeros shrink about a thousand times and are refused at 1 MiB
    std::string bombBytes;
    REQUIRE(Compression::deflate(Compression::CompressionFormatType::GZIP,
                                 std::string(BombSize, '\0'),
                                 bombBytes)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(bombBytes.size() < BombSize / 1000);
    std::string bombText;
    REQUIRE(Compression::inflate(Compression::CompressionFormatType::GZIP,
                                 bombBytes,
                                 BombLimit,
                                 bombText)
            == Definitions::MessageStatusType::TOO_LARGE);
    REQUIRE(bombText.empty());
}

TEST_CASE_METHOD(TestCompression,
                 "A damaged, short, longer or foreign stream gets its status and no bytes",
                 "[Compression][testDamagedStreams]")
{
    // a gzip member of the text
    std::string gzipBytes;
    REQUIRE(Compression::deflate(Compression::CompressionFormatType::GZIP, plainText, gzipBytes)
            == Definitions::MessageStatusType::DECODED);
    std::string text;

    // a wrong CRC32 in the trailer
    std::string damagedBytes = gzipBytes;
    damagedBytes[damagedBytes.size() - GzipChecksumOffset] ^= 1;
    REQUIRE(
        Compression::inflate(Compression::CompressionFormatType::GZIP, damagedBytes, LargeSize, text)
        == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(text.empty());

    // a member without its last byte
    REQUIRE(Compression::inflate(Compression::CompressionFormatType::GZIP,
                                 gzipBytes.substr(0, gzipBytes.size() - 1),
                                 LargeSize,
                                 text)
            == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(Compression::inflate(Compression::CompressionFormatType::GZIP, "", LargeSize, text)
            == Definitions::MessageStatusType::TRUNCATED);

    // a byte behind the member
    REQUIRE(Compression::inflate(Compression::CompressionFormatType::GZIP,
                                 gzipBytes + "x",
                                 LargeSize,
                                 text)
            == Definitions::MessageStatusType::TRAILING_BYTES);
    REQUIRE(text.empty());

    // a gzip member is no zlib stream, and an unknown format does nothing
    REQUIRE(
        Compression::inflate(Compression::CompressionFormatType::ZLIB, gzipBytes, LargeSize, text)
        == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(
        Compression::inflate(Compression::CompressionFormatType::UNKNOWN, gzipBytes, LargeSize, text)
        == Definitions::MessageStatusType::UNKNOWN);
    std::string unknownBytes;
    REQUIRE(
        Compression::deflate(Compression::CompressionFormatType::UNKNOWN, plainText, unknownBytes)
        == Definitions::MessageStatusType::UNKNOWN);
    REQUIRE(unknownBytes.empty());
}

TEST_CASE_METHOD(TestCompression,
                 "The format names convert both ways",
                 "[Compression][testFormatNames]")
{
    // every known format and the unknown one
    REQUIRE(Compression::fromCompressionFormatType(Compression::CompressionFormatType::ZLIB)
            == "ZLIB");
    REQUIRE(Compression::fromCompressionFormatType(Compression::CompressionFormatType::GZIP)
            == "GZIP");
    REQUIRE(Compression::fromCompressionFormatType(Compression::CompressionFormatType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(Compression::toCompressionFormatType("ZLIB")
            == Compression::CompressionFormatType::ZLIB);
    REQUIRE(Compression::toCompressionFormatType("GZIP")
            == Compression::CompressionFormatType::GZIP);
    REQUIRE(Compression::toCompressionFormatType("gzip")
            == Compression::CompressionFormatType::UNKNOWN);
}
