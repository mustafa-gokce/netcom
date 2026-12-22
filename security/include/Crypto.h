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

/*
 * Get the BLAKE2b hash of the data, 32 bytes long, with crypto_generichash (added in L065).
 */
[[nodiscard]] bool getHash(const uint8_t *data, size_t size, std::vector<uint8_t> &hash);

/*
 * Get the HMAC-SHA-512-256 authenticator of the data under a key of 32 bytes with crypto_auth (added in L065).
 */
[[nodiscard]] bool getAuthenticator(const uint8_t *data,
                                    size_t size,
                                    const std::vector<uint8_t> &key,
                                    std::vector<uint8_t> &authenticator);

/*
 * Get whether an authenticator belongs to the data and the key with crypto_auth_verify (added in L065).
 */
[[nodiscard]] bool getAuthenticatorValid(const uint8_t *data,
                                         size_t size,
                                         const std::vector<uint8_t> &key,
                                         const std::vector<uint8_t> &authenticator);

} // namespace netcom::Crypto

#endif // NETCOM_CRYPTO_H
