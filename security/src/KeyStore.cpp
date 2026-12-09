#include "../include/KeyStore.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <fstream>
#include <string_view>

#include <sodium.h>

namespace netcom::KeyStore {

namespace {

/*
 * Get whether a name is a device of Windows in any case, where CON.key is the console and no file.
 */
[[nodiscard]] bool getWindowsDevice(const std::string &name)
{
    // compare in capital letters because Windows ignores the case
    std::string capitalName = name;
    std::transform(capitalName.cbegin(),
                   capitalName.cend(),
                   capitalName.begin(),
                   [](const char character) {
                       return static_cast<char>(std::toupper(static_cast<uint8_t>(character)));
                   });

    // the four devices of a fixed name
    static constexpr std::array<std::string_view, 4> fixedDevices = {"CON", "PRN", "AUX", "NUL"};
    const std::string_view capitalView(capitalName);
    if (std::find(fixedDevices.cbegin(), fixedDevices.cend(), capitalView) != fixedDevices.cend()) {
        return true;
    }

    // the serial and parallel ports of one digit
    static constexpr size_t portNameSize = 4;
    const std::string_view portPrefix = capitalView.substr(0, 3);
    return capitalName.size() == portNameSize && (portPrefix == "COM" || portPrefix == "LPT")
           && std::isdigit(static_cast<uint8_t>(capitalName.back())) != 0;
}

/*
 * Get whether a key name holds only letters, digits, minus and underscore and so stays in the directory.
 */
[[nodiscard]] bool getNameValid(const std::string &name)
{
    // name must not be empty because it would give a file called ".key"
    if (name.empty()) {
        return false;
    }

    // every character must be allowed so that no dot or separator gets through
    static constexpr std::string_view allowedCharacters
        = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    const bool allowed = std::all_of(name.cbegin(), name.cend(), [](const char character) {
        return allowedCharacters.find(character) != std::string_view::npos;
    });
    if (!allowed) {
        return false;
    }

    // name must be no device of Windows so that a key directory works on every platform
    return !getWindowsDevice(name);
}

/*
 * Wipe the lines that held a secret key.
 */
void wipeLines(std::vector<std::string> &lines)
{
    // overwrite the whole buffer of every line before it is freed
    std::for_each(lines.begin(), lines.end(), [](std::string &line) {
        line.resize(line.capacity());
        sodium_memzero(&line[0], line.size());
    });
    lines.clear();
}

/*
 * Read the lines of a key file into empty lines and drop the carriage return of a Windows line end.
 * A key file has two lines at most, so the reading stops after a third one.
 */
[[nodiscard]] CurveKeys::KeyStatusType readLines(const std::string &path,
                                                 std::vector<std::string> &lines)
{
    // open the file in binary mode so that no platform changes the bytes
    errno = 0;
    std::ifstream stream(path, std::ios::in | std::ios::binary);
    if (!stream.is_open()) {
        return errno == ENOENT ? CurveKeys::KeyStatusType::NOT_FOUND
                               : CurveKeys::KeyStatusType::READ_FAILED;
    }

    // read up to one line more than a key file holds
    static constexpr size_t maximumLineCount = 3;
    std::string line;
    while (lines.size() < maximumLineCount && std::getline(stream, line)) {
        // drop the carriage return of a Windows line end
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        // keep the line
        lines.push_back(line);
    }

    // wipe the whole read buffer and not only its last line
    line.resize(line.capacity());
    sodium_memzero(&line[0], line.size());

    // a read error is no end of the file
    if (stream.bad()) {
        return CurveKeys::KeyStatusType::READ_FAILED;
    }

    // file read successfully
    return CurveKeys::KeyStatusType::VALID;
}

/*
 * Write the lines of a key file, each one ends with a line feed.
 */
[[nodiscard]] CurveKeys::KeyStatusType writeLines(const std::string &path,
                                                  const std::vector<std::string> &lines)
{
    // open the file in binary mode so that every platform writes the same line feeds
    std::ofstream stream(path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!stream.is_open()) {
        return CurveKeys::KeyStatusType::WRITE_FAILED;
    }

    // write every line with its line feed
    std::for_each(lines.cbegin(), lines.cend(), [&stream](const std::string &line) {
        stream << line << '\n';
    });

    // every buffered byte must reach the file
    stream.close();
    if (stream.fail()) {
        return CurveKeys::KeyStatusType::WRITE_FAILED;
    }

    // file written successfully
    return CurveKeys::KeyStatusType::VALID;
}

} // namespace

KeyStore::KeyStore(const std::string &directory)
    : directory(directory)
{}

KeyStore::~KeyStore() {}

CurveKeys::KeyStatusType KeyStore::saveKeyPair(const std::string &name,
                                               const CurveKeyPair::CurveKeyPair &curveKeyPair) const
{
    // name must not leave the directory
    if (!getNameValid(name)) {
        return CurveKeys::KeyStatusType::WRONG_NAME;
    }

    // public key must have the size and the alphabet of a key
    const CurveKeys::KeyStatusType publicKeyStatus = CurveKeys::getKeyStatusType(
        curveKeyPair.publicKey);
    if (publicKeyStatus != CurveKeys::KeyStatusType::VALID) {
        return publicKeyStatus;
    }

    // secret key must have the size and the alphabet of a key
    const CurveKeys::KeyStatusType secretKeyStatus = CurveKeys::getKeyStatusType(
        curveKeyPair.secretKey);
    if (secretKeyStatus != CurveKeys::KeyStatusType::VALID) {
        return secretKeyStatus;
    }

    // public key must belong to the secret key
    std::string derivedKey;
    const CurveKeys::KeyStatusType derivedStatus = CurveKeys::getPublicKey(curveKeyPair.secretKey,
                                                                           derivedKey);
    if (derivedStatus != CurveKeys::KeyStatusType::VALID) {
        return derivedStatus;
    }
    if (derivedKey != curveKeyPair.publicKey) {
        return CurveKeys::KeyStatusType::FAILED;
    }

    // write the public file
    const CurveKeys::KeyStatusType publicWriteStatus = writeLines(this->getPublicKeyPath(name),
                                                                  {curveKeyPair.publicKey});
    if (publicWriteStatus != CurveKeys::KeyStatusType::VALID) {
        return publicWriteStatus;
    }

    // write the secret file
    std::vector<std::string> secretLines = {curveKeyPair.publicKey, curveKeyPair.secretKey};
    const CurveKeys::KeyStatusType secretWriteStatus = writeLines(this->getSecretKeyPath(name),
                                                                  secretLines);
    wipeLines(secretLines);
    if (secretWriteStatus != CurveKeys::KeyStatusType::VALID) {
        return secretWriteStatus;
    }

    // key pair saved successfully
    return CurveKeys::KeyStatusType::VALID;
}

CurveKeys::KeyStatusType KeyStore::loadPublicKey(const std::string &name,
                                                 std::string &publicKey) const
{
    // name must not leave the directory
    if (!getNameValid(name)) {
        return CurveKeys::KeyStatusType::WRONG_NAME;
    }

    // file must be readable
    std::vector<std::string> lines;
    const CurveKeys::KeyStatusType readStatus = readLines(this->getPublicKeyPath(name), lines);
    if (readStatus != CurveKeys::KeyStatusType::VALID) {
        return readStatus;
    }

    // file must hold exactly one line
    if (lines.size() != 1) {
        return CurveKeys::KeyStatusType::READ_FAILED;
    }

    // key must have the size and the alphabet of a key
    const CurveKeys::KeyStatusType keyStatus = CurveKeys::getKeyStatusType(lines.front());
    if (keyStatus != CurveKeys::KeyStatusType::VALID) {
        return keyStatus;
    }

    // set the public key
    publicKey = lines.front();

    // key loaded successfully
    return CurveKeys::KeyStatusType::VALID;
}

CurveKeys::KeyStatusType KeyStore::loadKeyPair(const std::string &name,
                                               CurveKeyPair::CurveKeyPair &curveKeyPair) const
{
    // name must not leave the directory
    if (!getNameValid(name)) {
        return CurveKeys::KeyStatusType::WRONG_NAME;
    }

    // file must be readable
    std::vector<std::string> lines;
    const CurveKeys::KeyStatusType readStatus = readLines(this->getSecretKeyPath(name), lines);
    if (readStatus != CurveKeys::KeyStatusType::VALID) {
        wipeLines(lines);
        return readStatus;
    }

    // file must hold exactly the public line and the secret line
    static constexpr size_t keyLineCount = 2;
    if (lines.size() != keyLineCount) {
        wipeLines(lines);
        return CurveKeys::KeyStatusType::READ_FAILED;
    }

    // public key must have the size and the alphabet of a key
    const CurveKeys::KeyStatusType publicKeyStatus = CurveKeys::getKeyStatusType(lines.at(0));
    if (publicKeyStatus != CurveKeys::KeyStatusType::VALID) {
        wipeLines(lines);
        return publicKeyStatus;
    }

    // secret key must have the size and the alphabet of a key
    const CurveKeys::KeyStatusType secretKeyStatus = CurveKeys::getKeyStatusType(lines.at(1));
    if (secretKeyStatus != CurveKeys::KeyStatusType::VALID) {
        wipeLines(lines);
        return secretKeyStatus;
    }

    // public key must belong to the secret key
    std::string derivedKey;
    const CurveKeys::KeyStatusType derivedStatus = CurveKeys::getPublicKey(lines.at(1), derivedKey);
    if (derivedStatus != CurveKeys::KeyStatusType::VALID) {
        wipeLines(lines);
        return derivedStatus;
    }
    if (derivedKey != lines.at(0)) {
        wipeLines(lines);
        return CurveKeys::KeyStatusType::FAILED;
    }

    // set the key pair
    curveKeyPair.publicKey = lines.at(0);
    curveKeyPair.secretKey = lines.at(1);

    // wipe the read copy of the secret key
    wipeLines(lines);

    // key pair loaded successfully
    return CurveKeys::KeyStatusType::VALID;
}

CurveKeys::KeyStatusType KeyStore::loadPublicKeys(const std::vector<std::string> &names,
                                                  std::vector<std::string> &publicKeys) const
{
    // every name must load and the first failure stops the reading
    std::vector<std::string> loadedKeys;
    CurveKeys::KeyStatusType keyStatus = CurveKeys::KeyStatusType::VALID;
    const bool loaded = std::all_of(names.cbegin(),
                                    names.cend(),
                                    [this, &loadedKeys, &keyStatus](const std::string &name) {
                                        // load the key of the name
                                        std::string publicKey;
                                        keyStatus = this->loadPublicKey(name, publicKey);
                                        loadedKeys.push_back(publicKey);
                                        return keyStatus == CurveKeys::KeyStatusType::VALID;
                                    });
    if (!loaded) {
        return keyStatus;
    }

    // set the public keys
    publicKeys = loadedKeys;

    // keys loaded successfully
    return CurveKeys::KeyStatusType::VALID;
}

std::string KeyStore::getDirectory() const
{
    // expose the directory
    return this->directory;
}

std::string KeyStore::getPublicKeyPath(const std::string &name) const
{
    // an empty directory is the working directory
    if (this->directory.empty()) {
        return name + ".key";
    }

    // expose the path with one separator between the directory and the file
    const char lastCharacter = this->directory.back();
    const bool separated = lastCharacter == '/' || lastCharacter == '\\';
    return this->directory + (separated ? "" : "/") + name + ".key";
}

std::string KeyStore::getSecretKeyPath(const std::string &name) const
{
    // expose the path of the secret key file
    return this->getPublicKeyPath(name) + "_secret";
}

} // namespace netcom::KeyStore
