#include "../include/Compression.h"

#include <limits>

#include <zlib.h>

namespace netcom::Compression {

namespace {

/*
 * Get the window bits of zlib for a format: the largest window, plus 16 for the gzip header and trailer.
 * Get 0 for an unknown format.
 */
int getWindowBits(const CompressionFormatType compressionFormatType)
{
    // a window of 32 KiB, the offset 16 selects the gzip format in deflateInit2 and inflateInit2
    static constexpr int largestWindowBits = 15;
    static constexpr int gzipOffset = 16;
    switch (compressionFormatType) {
    case CompressionFormatType::ZLIB: {
        return largestWindowBits;
    }
    case CompressionFormatType::GZIP: {
        return largestWindowBits + gzipOffset;
    }
    case CompressionFormatType::UNKNOWN:
    default: {
        return 0;
    }
    }
}

/*
 * Get the status of a zlib result that is no success.
 */
Definitions::MessageStatusType getFailureStatus(const int result)
{
    // only a lack of memory has a status of its own
    if (result == Z_MEM_ERROR) {
        return Definitions::MessageStatusType::OUT_OF_MEMORY;
    }
    return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
}

} // namespace

std::string_view fromCompressionFormatType(const CompressionFormatType compressionFormatType)
{
    switch (compressionFormatType) {
    case CompressionFormatType::ZLIB: {
        return {"ZLIB"};
    }
    case CompressionFormatType::GZIP: {
        return {"GZIP"};
    }
    case CompressionFormatType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

CompressionFormatType toCompressionFormatType(const std::string_view compressionFormatType)
{
    if (compressionFormatType == std::string_view("ZLIB")) {
        return CompressionFormatType::ZLIB;
    }
    if (compressionFormatType == std::string_view("GZIP")) {
        return CompressionFormatType::GZIP;
    }
    return CompressionFormatType::UNKNOWN;
}

Definitions::MessageStatusType deflate(const CompressionFormatType compressionFormatType,
                                       const std::string_view input,
                                       std::string &output)
{
    // the format must be known
    output.clear();
    const int windowBits = getWindowBits(compressionFormatType);
    if (windowBits == 0) {
        return Definitions::MessageStatusType::UNKNOWN;
    }

    // zlib counts the bytes of one call in an unsigned int
    if (input.size() >= std::numeric_limits<uInt>::max()) {
        return Definitions::MessageStatusType::TOO_LARGE;
    }

    // start a stream at the best compression with the default memory of zlib
    static constexpr int memoryLevel = 8;
    z_stream stream = {};
    const int startResult = deflateInit2(&stream,
                                         Z_BEST_COMPRESSION,
                                         Z_DEFLATED,
                                         windowBits,
                                         memoryLevel,
                                         Z_DEFAULT_STRATEGY);
    if (startResult != Z_OK) {
        return getFailureStatus(startResult);
    }

    // the bound of zlib holds the whole stream, a single call finishes it when an unsigned int can count the bound
    const uLong boundSize = deflateBound(&stream, static_cast<uLong>(input.size()));
    if (boundSize >= std::numeric_limits<uInt>::max()) {
        deflateEnd(&stream);
        return Definitions::MessageStatusType::TOO_LARGE;
    }
    output.resize(boundSize);
    stream.next_in = reinterpret_cast<const Bytef *>(input.data());
    stream.avail_in = static_cast<uInt>(input.size());
    stream.next_out = reinterpret_cast<Bytef *>(&output[0]);
    stream.avail_out = static_cast<uInt>(output.size());
    const int result = ::deflate(&stream, Z_FINISH);
    const size_t outputSize = static_cast<size_t>(stream.total_out);
    deflateEnd(&stream);
    if (result != Z_STREAM_END) {
        output.clear();
        return getFailureStatus(result);
    }

    // keep the bytes of the stream
    output.resize(outputSize);
    return Definitions::MessageStatusType::DECODED;
}

Definitions::MessageStatusType inflate(const CompressionFormatType compressionFormatType,
                                       const std::string_view input,
                                       const size_t maximumSize,
                                       std::string &output)
{
    // the format must be known
    output.clear();
    const int windowBits = getWindowBits(compressionFormatType);
    if (windowBits == 0) {
        return Definitions::MessageStatusType::UNKNOWN;
    }

    // zlib counts the bytes of one call in an unsigned int
    if (input.size() >= std::numeric_limits<uInt>::max()) {
        return Definitions::MessageStatusType::TOO_LARGE;
    }

    // start a stream for the format alone, without the automatic detection of zlib
    z_stream stream = {};
    const int startResult = inflateInit2(&stream, windowBits);
    if (startResult != Z_OK) {
        return getFailureStatus(startResult);
    }

    // inflate chunk by chunk, the output takes a chunk only when it stays within the maximum size
    static constexpr size_t chunkSize = 16384;
    std::string chunk(chunkSize, '\0');
    stream.next_in = reinterpret_cast<const Bytef *>(input.data());
    stream.avail_in = static_cast<uInt>(input.size());
    Definitions::MessageStatusType messageStatusType = Definitions::MessageStatusType::UNKNOWN;
    while (messageStatusType == Definitions::MessageStatusType::UNKNOWN) {
        // inflate into the chunk
        stream.next_out = reinterpret_cast<Bytef *>(&chunk[0]);
        stream.avail_out = static_cast<uInt>(chunk.size());
        const int result = ::inflate(&stream, Z_NO_FLUSH);
        const size_t producedSize = chunk.size() - stream.avail_out;

        // a stream that would pass the maximum size is refused before its bytes are kept
        if (producedSize > maximumSize - output.size()) {
            messageStatusType = Definitions::MessageStatusType::TOO_LARGE;
            continue;
        }
        output.append(chunk, 0, producedSize);

        // the end of the stream must be the end of the input
        if (result == Z_STREAM_END) {
            messageStatusType = stream.avail_in == 0
                                    ? Definitions::MessageStatusType::DECODED
                                    : Definitions::MessageStatusType::TRAILING_BYTES;
            continue;
        }

        // without progress the input ended inside the stream
        if (result == Z_BUF_ERROR
            || (result == Z_OK && stream.avail_in == 0 && producedSize < chunk.size())) {
            messageStatusType = Definitions::MessageStatusType::TRUNCATED;
            continue;
        }
        if (result != Z_OK) {
            messageStatusType = getFailureStatus(result);
        }
    }
    inflateEnd(&stream);

    // only a decoded stream leaves bytes
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        output.clear();
    }
    return messageStatusType;
}

} // namespace netcom::Compression
