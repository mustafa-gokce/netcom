#include "../include/CurveKeys.h"

#include <algorithm>

#include <zmq.h>

#include <sodium.h>

#include "../../core/include/Definitions.h"

namespace netcom::CurveKeys {

namespace {

/*
 * Get whether every character of a text belongs to the Z85 alphabet of ZeroMQ RFC 32.
 */
[[nodiscard]] bool getZ85Alphabetic(const std::string_view text)
{
    // every character must be one of the 85 characters of the alphabet
    static constexpr std::string_view z85Alphabet
        = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-:+=^!/*?&<>()[]{}@%$#";
    return std::all_of(text.cbegin(), text.cend(), [](const char character) {
        return z85Alphabet.find(character) != std::string_view::npos;
    });
}

} // namespace

std::string_view fromKeyStatusType(const KeyStatusType keyStatusType)
{
    switch (keyStatusType) {
    case KeyStatusType::VALID: {
        return {"VALID"};
    }
    case KeyStatusType::WRONG_SIZE: {
        return {"WRONG_SIZE"};
    }
    case KeyStatusType::WRONG_ALPHABET: {
        return {"WRONG_ALPHABET"};
    }
    case KeyStatusType::NOT_AVAILABLE: {
        return {"NOT_AVAILABLE"};
    }
    case KeyStatusType::FAILED: {
        return {"FAILED"};
    }
    case KeyStatusType::NOT_FOUND: {
        return {"NOT_FOUND"};
    }
    case KeyStatusType::WRONG_NAME: {
        return {"WRONG_NAME"};
    }
    case KeyStatusType::READ_FAILED: {
        return {"READ_FAILED"};
    }
    case KeyStatusType::WRITE_FAILED: {
        return {"WRITE_FAILED"};
    }
    case KeyStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

KeyStatusType toKeyStatusType(const std::string_view keyStatusType)
{
    if (keyStatusType == std::string_view("VALID")) {
        return KeyStatusType::VALID;
    }
    if (keyStatusType == std::string_view("WRONG_SIZE")) {
        return KeyStatusType::WRONG_SIZE;
    }
    if (keyStatusType == std::string_view("WRONG_ALPHABET")) {
        return KeyStatusType::WRONG_ALPHABET;
    }
    if (keyStatusType == std::string_view("NOT_AVAILABLE")) {
        return KeyStatusType::NOT_AVAILABLE;
    }
    if (keyStatusType == std::string_view("FAILED")) {
        return KeyStatusType::FAILED;
    }
    if (keyStatusType == std::string_view("NOT_FOUND")) {
        return KeyStatusType::NOT_FOUND;
    }
    if (keyStatusType == std::string_view("WRONG_NAME")) {
        return KeyStatusType::WRONG_NAME;
    }
    if (keyStatusType == std::string_view("READ_FAILED")) {
        return KeyStatusType::READ_FAILED;
    }
    if (keyStatusType == std::string_view("WRITE_FAILED")) {
        return KeyStatusType::WRITE_FAILED;
    }
    return KeyStatusType::UNKNOWN;
}

KeyStatusType generate(CurveKeyPair::CurveKeyPair &curveKeyPair)
{
    // refuse a libzmq without CURVE
    if (zmq_has("curve") == 0) {
        return KeyStatusType::NOT_AVAILABLE;
    }

    // generate the pair into buffers with room for the terminating NUL byte
    std::string publicKey(Definitions::CURVE_KEY_TEXT_SIZE + 1, '\0');
    std::string secretKey(Definitions::CURVE_KEY_TEXT_SIZE + 1, '\0');
    if (zmq_curve_keypair(&publicKey[0], &secretKey[0]) == -1) {
        sodium_memzero(&secretKey[0], secretKey.size());
        return KeyStatusType::FAILED;
    }

    // drop the NUL bytes
    publicKey.resize(Definitions::CURVE_KEY_TEXT_SIZE);
    secretKey.resize(Definitions::CURVE_KEY_TEXT_SIZE);

    // set the key pair
    curveKeyPair.publicKey = publicKey;
    curveKeyPair.secretKey = secretKey;

    // wipe the temporary copy of the secret key
    sodium_memzero(&secretKey[0], secretKey.size());

    // key pair generated successfully
    return KeyStatusType::VALID;
}

KeyStatusType getPublicKey(const std::string &secretKey, std::string &publicKey)
{
    // refuse a libzmq without CURVE
    if (zmq_has("curve") == 0) {
        return KeyStatusType::NOT_AVAILABLE;
    }

    // refuse a secret key of the wrong size or alphabet
    const KeyStatusType secretKeyStatus = getKeyStatusType(secretKey);
    if (secretKeyStatus != KeyStatusType::VALID) {
        return secretKeyStatus;
    }

    // derive the public key into a buffer with room for the terminating NUL byte
    std::string derivedKey(Definitions::CURVE_KEY_TEXT_SIZE + 1, '\0');
    if (zmq_curve_public(&derivedKey[0], secretKey.c_str()) == -1) {
        return KeyStatusType::FAILED;
    }

    // set the public key without the NUL byte
    derivedKey.resize(Definitions::CURVE_KEY_TEXT_SIZE);
    publicKey = derivedKey;

    // public key derived successfully
    return KeyStatusType::VALID;
}

KeyStatusType getZ85Text(const std::vector<uint8_t> &data, std::string &text)
{
    // refuse a size that is no multiple of 4
    static constexpr size_t binaryBlockSize = 4;
    static constexpr size_t textBlockSize = 5;
    if (data.size() % binaryBlockSize != 0) {
        return KeyStatusType::WRONG_SIZE;
    }

    // no bytes give no text
    if (data.empty()) {
        text.clear();
        return KeyStatusType::VALID;
    }

    // convert into a buffer with room for the terminating NUL byte
    const size_t textSize = data.size() / binaryBlockSize * textBlockSize;
    std::string buffer(textSize + 1, '\0');
    if (zmq_z85_encode(&buffer[0], data.data(), data.size()) == nullptr) {
        return KeyStatusType::FAILED;
    }

    // set the text without the NUL byte
    buffer.resize(textSize);
    text = buffer;

    // bytes converted successfully
    return KeyStatusType::VALID;
}

KeyStatusType getZ85Bytes(const std::string_view text, std::vector<uint8_t> &data)
{
    // refuse a size that is no multiple of 5
    static constexpr size_t binaryBlockSize = 4;
    static constexpr size_t textBlockSize = 5;
    if (text.size() % textBlockSize != 0) {
        return KeyStatusType::WRONG_SIZE;
    }

    // no text gives no bytes
    if (text.empty()) {
        data.clear();
        return KeyStatusType::VALID;
    }

    // refuse a NUL byte and every other character outside the alphabet
    if (!getZ85Alphabetic(text)) {
        return KeyStatusType::WRONG_ALPHABET;
    }

    // convert from a copy that ends with a NUL byte
    const std::string textCopy(text);
    std::vector<uint8_t> buffer(text.size() / textBlockSize * binaryBlockSize);
    if (zmq_z85_decode(buffer.data(), textCopy.c_str()) == nullptr) {
        return KeyStatusType::FAILED;
    }

    // set the bytes
    data = buffer;

    // text converted successfully
    return KeyStatusType::VALID;
}

KeyStatusType getKeyStatusType(const std::string_view keyText)
{
    // key text has 40 characters
    if (keyText.size() != Definitions::CURVE_KEY_TEXT_SIZE) {
        return KeyStatusType::WRONG_SIZE;
    }

    // every character belongs to the alphabet
    if (!getZ85Alphabetic(keyText)) {
        return KeyStatusType::WRONG_ALPHABET;
    }

    // key text is well formed
    return KeyStatusType::VALID;
}

} // namespace netcom::CurveKeys
