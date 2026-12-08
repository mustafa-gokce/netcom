#include "../include/CRC32.h"

#include <algorithm>
#include <array>

#include "../include/Definitions.h"

namespace netcom::CRC32 {

namespace {

/*
 * Get the lookup table of the reflected polynomial, one entry for every byte value.
 */
[[nodiscard]] std::array<uint32_t, Definitions::CRC32_TABLE_SIZE> getLookupTable()
{
    // shift every byte value through the register bit by bit
    static constexpr int bitsPerByte = 8;
    std::array<uint32_t, Definitions::CRC32_TABLE_SIZE> lookupTable
        = std::array<uint32_t, Definitions::CRC32_TABLE_SIZE>();
    for (size_t byteValue = 0; byteValue < lookupTable.size(); ++byteValue) {
        uint32_t crcRegister = static_cast<uint32_t>(byteValue);
        for (int bit = 0; bit < bitsPerByte; ++bit) {
            const uint32_t polynomialMask = ~((crcRegister & 1) - 1);
            crcRegister = (crcRegister >> 1) ^ (Definitions::CRC32_POLYNOMIAL & polynomialMask);
        }
        lookupTable.at(byteValue) = crcRegister;
    }

    // expose the lookup table
    return lookupTable;
}

/*
 * Get the CRC32 register after the bytes of the data, one table lookup per byte.
 */
[[nodiscard]] uint32_t getRegister(const uint32_t crcRegister,
                                   const uint8_t *data,
                                   const size_t size)
{
    // build the lookup table on the first call
    static const std::array<uint32_t, Definitions::CRC32_TABLE_SIZE> lookupTable = getLookupTable();

    // iterate over the bytes
    static constexpr uint32_t byteMask = 0xFF;
    static constexpr int bitsPerByte = 8;
    uint32_t nextRegister = crcRegister;
    std::for_each(data, data + size, [&nextRegister](const uint8_t byte) {
        // fold the byte into the register
        const uint32_t tableIndex = (nextRegister ^ byte) & byteMask;
        nextRegister = lookupTable.at(tableIndex) ^ (nextRegister >> bitsPerByte);
    });

    // expose the register
    return nextRegister;
}

} // namespace

uint32_t getCRC32(const uint8_t *data, const size_t size)
{
    // data must exist
    if (data == nullptr) {
        return Definitions::CRC32_INITIAL_VALUE ^ Definitions::CRC32_FINAL_XOR_VALUE;
    }

    // expose the register of the data after the final XOR
    return getRegister(Definitions::CRC32_INITIAL_VALUE, data, size)
           ^ Definitions::CRC32_FINAL_XOR_VALUE;
}

uint32_t getCRC32(const uint32_t crc, const uint8_t *data, const size_t size)
{
    // data must exist
    if (data == nullptr) {
        return crc;
    }

    // expose the register of the data after the final XOR, the earlier CRC32 without it
    return getRegister(crc ^ Definitions::CRC32_FINAL_XOR_VALUE, data, size)
           ^ Definitions::CRC32_FINAL_XOR_VALUE;
}

} // namespace netcom::CRC32
