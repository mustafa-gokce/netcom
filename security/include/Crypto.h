#ifndef NETCOM_CRYPTO_H
#define NETCOM_CRYPTO_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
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

/*
 * Hash a password with crypto_pwhash_str and the interactive limits into a text that holds its own salt.
 */
[[nodiscard]] bool hashPassword(std::string_view password, std::string &passwordHash);

/*
 * Get whether a password matches its hash, in a time that does not depend on the password.
 */
[[nodiscard]] bool getPasswordValid(const std::string &passwordHash, std::string_view password);

/*
 * Get whether two byte sequences are equal, in a time that does not depend on their bytes.
 */
[[nodiscard]] bool getEqual(const std::vector<uint8_t> &first, const std::vector<uint8_t> &second);

} // namespace netcom::Crypto

#endif // NETCOM_CRYPTO_H
