#ifndef NETCOM_CRC32_H
#define NETCOM_CRC32_H

#include <cstddef>
#include <cstdint>

namespace netcom::CRC32 {

/*
 * Get the CRC32 of the data.
 * Get the CRC32 of the data that follow the data of an earlier CRC32, as if both were one block.
 */
[[nodiscard]] uint32_t getCRC32(const uint8_t *data, size_t size);
[[nodiscard]] uint32_t getCRC32(uint32_t crc, const uint8_t *data, size_t size);

} // namespace netcom::CRC32

#endif // NETCOM_CRC32_H
