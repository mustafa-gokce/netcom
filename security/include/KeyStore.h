#ifndef NETCOM_KEY_STORE_H
#define NETCOM_KEY_STORE_H

#include <string>
#include <vector>

#include "../include/CurveKeyPair.h"
#include "../include/CurveKeys.h"

namespace netcom::KeyStore {

class KeyStore final
{
public:
    /*
     * Key files of a directory given at run time, never a constant of the code.
     * The file <name>.key holds the public key, the file <name>.key_secret holds the public and the secret key.
     * A name holds only letters, digits, minus and underscore, so it can not leave the directory.
     * A device name of Windows such as CON or COM1 is refused in any case and on every platform.
     */
    explicit KeyStore(const std::string &directory);
    ~KeyStore();

    // delete copy constructor and copy assignment operator
    KeyStore(const KeyStore &) = delete;
    KeyStore &operator=(const KeyStore &) = delete;

    // delete move constructor and move assignment operator
    KeyStore(KeyStore &&) = delete;
    KeyStore &operator=(KeyStore &&) = delete;

public:
    /*
     * Write the two key files of a key pair, an existing file is replaced.
     */
    [[nodiscard]] CurveKeys::KeyStatusType saveKeyPair(
        const std::string &name, const CurveKeyPair::CurveKeyPair &curveKeyPair) const;

    /*
     * Read the public key of a name from its public key file.
     */
    [[nodiscard]] CurveKeys::KeyStatusType loadPublicKey(const std::string &name,
                                                         std::string &publicKey) const;

    /*
     * Read the key pair of a name from its secret key file and check that the keys belong together.
     */
    [[nodiscard]] CurveKeys::KeyStatusType loadKeyPair(
        const std::string &name, CurveKeyPair::CurveKeyPair &curveKeyPair) const;

    /*
     * Read the public keys of the names, the allowed client keys of a role, and stop at the first failure.
     * The output changes only when every name loaded, so a half loaded allow-list is never used.
     */
    [[nodiscard]] CurveKeys::KeyStatusType loadPublicKeys(
        const std::vector<std::string> &names, std::vector<std::string> &publicKeys) const;

public:
    /*
     * Get the directory of the key files.
     */
    [[nodiscard]] std::string getDirectory() const;

    /*
     * Get the path of the public key file of a name.
     */
    [[nodiscard]] std::string getPublicKeyPath(const std::string &name) const;

    /*
     * Get the path of the secret key file of a name.
     */
    [[nodiscard]] std::string getSecretKeyPath(const std::string &name) const;

private:
    const std::string directory; // directory of the key files
};

} // namespace netcom::KeyStore

#endif // NETCOM_KEY_STORE_H
