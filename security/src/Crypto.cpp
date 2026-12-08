#include "../include/Crypto.h"

#include <sodium.h>

namespace netcom::Crypto {

bool initialize()
{
    // initialize once where 0 and 1 mean success and -1 means failure
    static const bool initialized = sodium_init() >= 0;

    // expose whether libsodium works
    return initialized;
}

std::vector<uint8_t> getRandomBytes(const size_t size)
{
    // libsodium must be initialized
    if (!initialize()) {
        return std::vector<uint8_t>();
    }

    // fill the bytes from the system generator
    std::vector<uint8_t> randomBytes(size);
    if (size > 0) {
        randombytes_buf(randomBytes.data(), size);
    }

    // expose the random bytes
    return randomBytes;
}

} // namespace netcom::Crypto
