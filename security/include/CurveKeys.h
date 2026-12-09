#ifndef NETCOM_CURVE_KEYS_H
#define NETCOM_CURVE_KEYS_H

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../include/CurveKeyPair.h"

namespace netcom::CurveKeys {

/*
 * Key status type.
 */
enum class KeyStatusType : uint8_t {
    UNKNOWN = 0,        // unknown key status
    VALID = 1,          // key is valid
    WRONG_SIZE = 2,     // key text or bytes have the wrong size
    WRONG_ALPHABET = 3, // key text holds a character outside Z85
    NOT_AVAILABLE = 4,  // linked libzmq has no CURVE
    FAILED = 5,         // libzmq refused the key
    NOT_FOUND = 6,      // key file does not exist
    WRONG_NAME = 7,     // key name holds a character outside letters, digits, minus and underscore
    READ_FAILED = 8,    // key file could not be read
    WRITE_FAILED = 9,   // key file could not be written
};

/*
 * Key status type to string.
 */
std::string_view fromKeyStatusType(KeyStatusType keyStatusType);

/*
 * String to key status type.
 */
KeyStatusType toKeyStatusType(std::string_view keyStatusType);

/*
 * Generate a new key pair with zmq_curve_keypair.
 */
[[nodiscard]] KeyStatusType generate(CurveKeyPair::CurveKeyPair &curveKeyPair);

/*
 * Get the public key of a secret key with zmq_curve_public.
 */
[[nodiscard]] KeyStatusType getPublicKey(const std::string &secretKey, std::string &publicKey);

/*
 * Get the Z85 text of bytes whose size is a multiple of 4 with zmq_z85_encode, no bytes give no text.
 */
[[nodiscard]] KeyStatusType getZ85Text(const std::vector<uint8_t> &data, std::string &text);

/*
 * Get the bytes of a Z85 text whose size is a multiple of 5 with zmq_z85_decode, no text gives no bytes.
 * A character outside the alphabet gives WRONG_ALPHABET and a block above 32 bits gives FAILED.
 */
[[nodiscard]] KeyStatusType getZ85Bytes(std::string_view text, std::vector<uint8_t> &data);

/*
 * Get the status of the Z85 text of a key from its size and its alphabet.
 * A text that passes may still hold a block above 32 bits, which libzmq refuses with FAILED.
 */
[[nodiscard]] KeyStatusType getKeyStatusType(std::string_view keyText);

} // namespace netcom::CurveKeys

#endif // NETCOM_CURVE_KEYS_H
