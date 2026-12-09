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

bool hashPassword(const std::string_view password, std::string &passwordHash)
{
    // libsodium must be initialized
    if (!initialize()) {
        return false;
    }

    // hash into a buffer for the text with its terminating NUL byte
    static constexpr char emptyPassword = '\0';
    std::string buffer(crypto_pwhash_STRBYTES, '\0');
    const char *passwordData = password.empty() ? &emptyPassword : password.data();
    if (crypto_pwhash_str(&buffer[0],
                          passwordData,
                          password.size(),
                          crypto_pwhash_OPSLIMIT_INTERACTIVE,
                          crypto_pwhash_MEMLIMIT_INTERACTIVE)
        != 0) {
        return false;
    }

    // set the hash text up to its terminating NUL byte
    passwordHash = std::string(buffer.c_str());

    // password hashed successfully
    return true;
}

bool getPasswordValid(const std::string &passwordHash, const std::string_view password)
{
    // libsodium must be initialized
    if (!initialize()) {
        return false;
    }

    // hash text must be set and shorter than the buffer of crypto_pwhash_str
    if (passwordHash.empty() || passwordHash.size() >= crypto_pwhash_STRBYTES) {
        return false;
    }

    // verify the password against the hash text
    static constexpr char emptyPassword = '\0';
    const char *passwordData = password.empty() ? &emptyPassword : password.data();
    return crypto_pwhash_str_verify(passwordHash.c_str(), passwordData, password.size()) == 0;
}

bool getEqual(const std::vector<uint8_t> &first, const std::vector<uint8_t> &second)
{
    // libsodium must be initialized
    if (!initialize()) {
        return false;
    }

    // sequences must have the same size
    if (first.size() != second.size()) {
        return false;
    }

    // empty sequences are equal
    if (first.empty()) {
        return true;
    }

    // compare in a time that does not depend on the bytes
    return sodium_memcmp(first.data(), second.data(), first.size()) == 0;
}

} // namespace netcom::Crypto
