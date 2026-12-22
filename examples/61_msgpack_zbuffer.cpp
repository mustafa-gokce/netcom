#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <msgpack.hpp>
#include <msgpack/zbuffer.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/Utils.h"
#include "../message/include/Compression.h"

/*
 * Get the hex text of the first bytes of a text.
 */
[[nodiscard]] std::string getHeadHex(const std::string &text, size_t size);

/*
 * Print a check line with PASS or FAIL and get whether it passed.
 */
[[nodiscard]] bool printCheck(bool passed, const std::string &text);

/*
 * Get the plain bytes of a sensor sample [index, sensor, value, good], four sensors take turns.
 */
[[nodiscard]] std::string getSampleBytes(uint32_t index);

/*
 * Get the plain bytes of a batch, an array of samples.
 */
[[nodiscard]] std::string getBatchBytes(uint32_t sampleCount);

/*
 * Write plain bytes into a zbuffer at the best compression, flush it and get the bytes of the zlib stream.
 */
[[nodiscard]] std::string getCompressedBytes(const std::string &plainBytes);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_61_msgpack_zbuffer", "");
    commandLine.addFlag("--csv", "print case,plain_bytes,compressed_bytes lines for a chart");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const bool csv = commandLine.getFlag("--csv");

    // one sample, a batch of 100 and a journal of 1000 strings
    static constexpr uint32_t batchSize = 100;
    static constexpr size_t journalSize = 1000;
    const std::string samplePlain = getSampleBytes(0);
    const std::string sampleCompressed = getCompressedBytes(samplePlain);
    const std::string batchPlain = getBatchBytes(batchSize);
    const std::string batchCompressed = getCompressedBytes(batchPlain);
    const std::vector<std::string> journal(journalSize, "temperature");
    msgpack::sbuffer journalBuffer;
    msgpack::pack(journalBuffer, journal);
    const std::string journalPlain(journalBuffer.data(), journalBuffer.size());
    msgpack::zbuffer compressedBuffer(Z_BEST_COMPRESSION);
    msgpack::pack(compressedBuffer, journal);
    compressedBuffer.flush();
    const std::string journalCompressed(compressedBuffer.data(), compressedBuffer.size());

    // the ratios as CSV for the chart
    if (csv) {
        Utils::printLine("case,plain_bytes,compressed_bytes");
        Utils::printLine("one sample," + std::to_string(samplePlain.size()) + ","
                         + std::to_string(sampleCompressed.size()));
        Utils::printLine("batch of 100," + std::to_string(batchPlain.size()) + ","
                         + std::to_string(batchCompressed.size()));
        Utils::printLine("journal of 1000," + std::to_string(journalPlain.size()) + ","
                         + std::to_string(journalCompressed.size()));
        return CommonSettings::SUCCEEDED_EXIT_CODE;
    }

    // a single sample does not pay for the header and the trailer of the stream, a batch does
    bool passed = true;
    passed &= printCheck(sampleCompressed.size() > samplePlain.size(),
                         "one sample grows from " + std::to_string(samplePlain.size()) + " to "
                             + std::to_string(sampleCompressed.size()) + " bytes");
    passed &= printCheck(batchCompressed.size() * 4 < batchPlain.size(),
                         "a batch of 100 shrinks from " + std::to_string(batchPlain.size()) + " to "
                             + std::to_string(batchCompressed.size()) + " bytes");
    passed &= printCheck(journalCompressed.size() * 100 < journalPlain.size(),
                         "the journal of 1000 strings shrinks from "
                             + std::to_string(journalPlain.size()) + " to "
                             + std::to_string(journalCompressed.size()) + " bytes, a zlib stream "
                             + getHeadHex(journalCompressed, 2));

    // the zlib stream inflates to the plain bytes, and a zbuffer reset writes the same stream again
    std::string journalInflated;
    const Definitions::MessageStatusType inflateStatus
        = Compression::inflate(Compression::CompressionFormatType::ZLIB,
                               journalCompressed,
                               journalPlain.size(),
                               journalInflated);
    passed &= printCheck(inflateStatus == Definitions::MessageStatusType::DECODED
                             && journalInflated == journalPlain,
                         "inflating the zlib stream gives the "
                             + std::to_string(journalInflated.size()) + " plain bytes back");
    compressedBuffer.reset();
    msgpack::pack(compressedBuffer, journal);
    compressedBuffer.flush();
    passed &= printCheck(std::string(compressedBuffer.data(), compressedBuffer.size())
                             == journalCompressed,
                         "after reset the zbuffer writes the same stream again");

    // the gzip member that a Fluentd peer reads has another header and a CRC32 trailer
    std::string journalGzip;
    const Definitions::MessageStatusType gzipStatus
        = Compression::deflate(Compression::CompressionFormatType::GZIP, journalPlain, journalGzip);
    passed &= printCheck(gzipStatus == Definitions::MessageStatusType::DECODED
                             && getHeadHex(journalGzip, 3) == "1F 8B 08",
                         "the gzip member of the journal has " + std::to_string(journalGzip.size())
                             + " bytes and starts " + getHeadHex(journalGzip, 3));

    // deflate shrinks zeros about a thousand times at most, a bomb of 64 MiB is refused at a cap of 1 MiB
    static constexpr size_t bombSize = 67108864;
    static constexpr size_t bombCap = 1048576;
    std::string bombBytes;
    const Definitions::MessageStatusType bombStatus
        = Compression::deflate(Compression::CompressionFormatType::GZIP,
                               std::string(bombSize, '\0'),
                               bombBytes);
    std::string bombText;
    const Definitions::MessageStatusType refusedStatus
        = Compression::inflate(Compression::CompressionFormatType::GZIP,
                               bombBytes,
                               bombCap,
                               bombText);
    passed &= printCheck(
        bombStatus == Definitions::MessageStatusType::DECODED
            && refusedStatus == Definitions::MessageStatusType::TOO_LARGE && bombText.empty(),
        "an inflate bomb of " + std::to_string(bombBytes.size())
            + " bytes that grows to 64 MiB is refused with TOO_LARGE at the cap of 1 MiB");

    // the result of every check
    Utils::printLine(passed ? "every check passed" : "a check failed");
    return passed ? CommonSettings::SUCCEEDED_EXIT_CODE : CommonSettings::FAILED_EXIT_CODE;
}

std::string getHeadHex(const std::string &text, const size_t size)
{
    // the bytes as hex
    return netcom::Utils::getHexText(reinterpret_cast<const uint8_t *>(text.data()), size);
}

bool printCheck(const bool passed, const std::string &text)
{
    // one line per check
    netcom::Utils::printLine(std::string(passed ? "PASS " : "FAIL ") + text);
    return passed;
}

std::string getSampleBytes(const uint32_t index)
{
    // four sensors take turns
    static constexpr uint32_t sensorCount = 4;
    static constexpr double sampleStep = 0.25;
    msgpack::sbuffer buffer;
    msgpack::pack(buffer,
                  msgpack::type::tuple<uint32_t, std::string, double, bool>(index,
                                                                            "temperature-"
                                                                                + std::to_string(
                                                                                    index
                                                                                    % sensorCount),
                                                                            index * sampleStep,
                                                                            true));
    return std::string(buffer.data(), buffer.size());
}

std::string getBatchBytes(const uint32_t sampleCount)
{
    // the array header and the samples one after another
    msgpack::sbuffer buffer;
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_array(sampleCount);
    std::string bytes(buffer.data(), buffer.size());
    for (uint32_t index = 0; index < sampleCount; ++index) {
        bytes += getSampleBytes(index);
    }
    return bytes;
}

std::string getCompressedBytes(const std::string &plainBytes)
{
    // the zbuffer takes plain bytes as any stream of the packer does
    msgpack::zbuffer compressedBuffer(Z_BEST_COMPRESSION);
    compressedBuffer.write(plainBytes.data(), plainBytes.size());
    compressedBuffer.flush();
    return std::string(compressedBuffer.data(), compressedBuffer.size());
}
