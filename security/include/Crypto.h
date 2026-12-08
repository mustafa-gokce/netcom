#ifndef NETCOM_CRYPTO_H
#define NETCOM_CRYPTO_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace netcom::Crypto {

/*
 * Initialize libsodium once, every other function calls it first and fails when it fails.
 */
[[nodiscard]] bool initialize();

/*
 * Get random bytes of the system generator, empty when libsodium could not be initialized.
 */
[[nodiscard]] std::vector<uint8_t> getRandomBytes(size_t size);

} // namespace netcom::Crypto

#endif // NETCOM_CRYPTO_H
