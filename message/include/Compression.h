#ifndef NETCOM_COMPRESSION_H
#define NETCOM_COMPRESSION_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "../../core/include/Definitions.h"

namespace netcom::Compression {

/*
 * Compression format type.
 */
enum class CompressionFormatType : uint8_t {
    UNKNOWN = 0, // unknown compression format
    ZLIB = 1,    // zlib stream of RFC 1950, the format of msgpack::zbuffer
    GZIP
    = 2, // gzip member of RFC 1952, the format of the compressed entries of the Forward protocol of Fluentd
};

/*
 * Compression format type to string.
 */
std::string_view fromCompressionFormatType(CompressionFormatType compressionFormatType);

/*
 * String to compression format type.
 */
CompressionFormatType toCompressionFormatType(std::string_view compressionFormatType);

/*
 * Compress the input at the best compression of zlib into the output, in the zlib or the gzip format.
 * Get DECODED when the output holds the whole stream.
 * Get TOO_LARGE when the bound of zlib for the stream is 4 GiB - 1 bytes or more, as for every input of that size.
 * Get OUT_OF_MEMORY when zlib has no memory and UNKNOWN for an unknown format; the output is empty then.
 */
[[nodiscard]] Definitions::MessageStatusType deflate(CompressionFormatType compressionFormatType,
                                                     std::string_view input,
                                                     std::string &output);

/*
 * Decompress one zlib stream or one gzip member into the output, which never grows past the maximum size.
 * Get DECODED for a whole stream that fits, TOO_LARGE for an input of 4 GiB - 1 bytes or more.
 * Get TOO_LARGE as soon as the stream would pass the maximum size, so an inflate bomb never allocates its size.
 * Get TRUNCATED for a stream that ends early and TRAILING_BYTES for bytes behind it.
 * Get MALFORMED_PAYLOAD for bytes that are no stream of the format or fail its checksum.
 * Get OUT_OF_MEMORY when zlib has no memory and UNKNOWN for an unknown format.
 * The output is empty unless the status is DECODED.
 */
[[nodiscard]] Definitions::MessageStatusType inflate(CompressionFormatType compressionFormatType,
                                                     std::string_view input,
                                                     size_t maximumSize,
                                                     std::string &output);

} // namespace netcom::Compression

#endif // NETCOM_COMPRESSION_H
