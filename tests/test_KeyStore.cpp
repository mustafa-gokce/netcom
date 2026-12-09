#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Utils.h"
#include "../security/include/Crypto.h"
#include "../security/include/KeyStore.h"

using namespace netcom;

class TestKeyStore
{
public:
    /*
     * Key store test fixture.
     */
    TestKeyStore()
        : keyStore(".")
        , names()
    {
        // the tests need libsodium for the unique names
        REQUIRE(Crypto::initialize());
    }
    ~TestKeyStore()
    {
        // remove every file that a test may have written (a missing file is no error)
        std::for_each(this->names.cbegin(), this->names.cend(), [this](const std::string &name) {
            [[maybe_unused]] const int publicResult = std::remove(
                this->keyStore.getPublicKeyPath(name).c_str());
            [[maybe_unused]] const int secretResult = std::remove(
                this->keyStore.getSecretKeyPath(name).c_str());
        });
    }

    /*
     * Get a key name that no other test and no earlier run uses and remove its files at the end.
     */
    [[nodiscard]] std::string getUniqueName()
    {
        // name the key after the test class with eight random bytes as hex digits
        static constexpr size_t randomSize = 8;
        const std::vector<uint8_t> randomBytes = Crypto::getRandomBytes(randomSize);
        REQUIRE(randomBytes.size() == randomSize);
        std::string name = "netcom-keystore-test_";
        std::for_each(randomBytes.cbegin(), randomBytes.cend(), [&name](const uint8_t randomByte) {
            name += Utils::getHexText(randomByte, 2);
        });
        this->names.push_back(name);

        // expose the name
        return name;
    }

    /*
     * Write a file with the given content, byte for byte.
     */
    static void writeFile(const std::string &path, const std::string &content)
    {
        // write in binary mode
        std::ofstream stream(path, std::ios::out | std::ios::binary | std::ios::trunc);
        REQUIRE(stream.is_open());
        stream << content;
        stream.close();
        REQUIRE_FALSE(stream.fail());
    }

    /*
     * Read a whole file, empty when it does not exist.
     */
    [[nodiscard]] static std::string readFile(const std::string &path)
    {
        // read in binary mode
        std::ifstream stream(path, std::ios::in | std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(stream)),
                           std::istreambuf_iterator<char>());
    }

    /*
     * Get whether a file exists.
     */
    [[nodiscard]] static bool getExists(const std::string &path)
    {
        // a file exists when it opens
        const std::ifstream stream(path, std::ios::in | std::ios::binary);
        return stream.is_open();
    }

    /*
     * Generate a key pair and require that it worked.
     */
    [[nodiscard]] static CurveKeyPair::CurveKeyPair getGeneratedPair()
    {
        // generate the pair
        CurveKeyPair::CurveKeyPair curveKeyPair;
        REQUIRE(CurveKeys::generate(curveKeyPair) == CurveKeys::KeyStatusType::VALID);

        // expose the pair
        return curveKeyPair;
    }

    // delete copy and move operators
    TestKeyStore(const TestKeyStore &other) = delete;
    TestKeyStore &operator=(const TestKeyStore &other) = delete;
    TestKeyStore(TestKeyStore &&other) noexcept = delete;
    TestKeyStore &operator=(TestKeyStore &&other) noexcept = delete;

protected:
    KeyStore::KeyStore keyStore;    // store of the working directory
    std::vector<std::string> names; // names whose files the test removes
};

TEST_CASE_METHOD(TestKeyStore, "Key pair is saved and loaded again", "[KeyStore][testSaveAndLoad]")
{
    // save a pair
    const std::string name = getUniqueName();
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();
    REQUIRE(keyStore.saveKeyPair(name, curveKeyPair) == CurveKeys::KeyStatusType::VALID);

    // the public file holds one line and the secret file holds two
    REQUIRE(readFile(keyStore.getPublicKeyPath(name)) == curveKeyPair.publicKey + "\n");
    REQUIRE(readFile(keyStore.getSecretKeyPath(name))
            == curveKeyPair.publicKey + "\n" + curveKeyPair.secretKey + "\n");

    // load the pair
    CurveKeyPair::CurveKeyPair loadedPair;
    REQUIRE(keyStore.loadKeyPair(name, loadedPair) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(loadedPair.publicKey == curveKeyPair.publicKey);
    REQUIRE(loadedPair.secretKey == curveKeyPair.secretKey);

    // load the public key alone (without its line end)
    std::string publicKey;
    REQUIRE(keyStore.loadPublicKey(name, publicKey) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(publicKey == curveKeyPair.publicKey);
    REQUIRE(publicKey.size() == Definitions::CURVE_KEY_TEXT_SIZE);
}

TEST_CASE_METHOD(TestKeyStore,
                 "Public key file never holds the secret key",
                 "[KeyStore][testPublicFileHoldsNoSecret]")
{
    // save a pair
    const std::string name = getUniqueName();
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();
    REQUIRE(keyStore.saveKeyPair(name, curveKeyPair) == CurveKeys::KeyStatusType::VALID);

    // the public file has no trace of the secret key
    REQUIRE(readFile(keyStore.getPublicKeyPath(name)).find(curveKeyPair.secretKey)
            == std::string::npos);
}

TEST_CASE_METHOD(TestKeyStore, "Save replaces existing files", "[KeyStore][testSaveReplaces]")
{
    // save two pairs under one name
    const std::string name = getUniqueName();
    const CurveKeyPair::CurveKeyPair firstPair = getGeneratedPair();
    const CurveKeyPair::CurveKeyPair secondPair = getGeneratedPair();
    REQUIRE(keyStore.saveKeyPair(name, firstPair) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(keyStore.saveKeyPair(name, secondPair) == CurveKeys::KeyStatusType::VALID);

    // the second pair wins and no bytes of the first stay
    CurveKeyPair::CurveKeyPair loadedPair;
    REQUIRE(keyStore.loadKeyPair(name, loadedPair) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(loadedPair.publicKey == secondPair.publicKey);
    REQUIRE(readFile(keyStore.getPublicKeyPath(name)) == secondPair.publicKey + "\n");
}

TEST_CASE_METHOD(TestKeyStore,
                 "Names with other characters are refused",
                 "[KeyStore][testWrongName]")
{
    // save a pair under a good name (so that a traversal would find something)
    const std::string name = getUniqueName();
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();
    REQUIRE(keyStore.saveKeyPair(name, curveKeyPair) == CurveKeys::KeyStatusType::VALID);

    // the same file under a path that leads to it is no name
    std::string publicKey;
    REQUIRE(keyStore.loadPublicKey("./" + name, publicKey) == CurveKeys::KeyStatusType::WRONG_NAME);
    REQUIRE(keyStore.loadPublicKey(name, publicKey) == CurveKeys::KeyStatusType::VALID);

    // names that could leave the directory or reach other files
    const std::vector<std::string> badNames = {
        "",
        ".",
        "..",
        "../" + name,
        "..\\" + name,
        "sub/" + name,
        "sub\\" + name,
        "/etc/passwd",
        "C:" + name,
        name + ".key",
        name + " ",
        " " + name,
        name + "\n",
        name + std::string(1, '\0') + "x",
        name + "\xC3\xA4",
        name + "*",
        name + "?",
        "~" + name,
    };
    CurveKeyPair::CurveKeyPair loadedPair;
    std::for_each(badNames.cbegin(),
                  badNames.cend(),
                  [this, &curveKeyPair, &publicKey, &loadedPair](const std::string &badName) {
                      CAPTURE(badName);
                      REQUIRE(keyStore.saveKeyPair(badName, curveKeyPair)
                              == CurveKeys::KeyStatusType::WRONG_NAME);
                      REQUIRE(keyStore.loadPublicKey(badName, publicKey)
                              == CurveKeys::KeyStatusType::WRONG_NAME);
                      REQUIRE(keyStore.loadKeyPair(badName, loadedPair)
                              == CurveKeys::KeyStatusType::WRONG_NAME);
                  });

    // the outputs stay as they were
    REQUIRE(publicKey == curveKeyPair.publicKey);
    REQUIRE(loadedPair.publicKey.empty());
    REQUIRE(loadedPair.secretKey.empty());

    // names of letters, digits, minus and underscore work
    const std::string goodName = name + "-Role_01";
    names.push_back(goodName);
    REQUIRE(keyStore.saveKeyPair(goodName, curveKeyPair) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(keyStore.loadPublicKey(goodName, publicKey) == CurveKeys::KeyStatusType::VALID);
}

TEST_CASE_METHOD(TestKeyStore,
                 "Device names of Windows are refused on every platform",
                 "[KeyStore][testDeviceName]")
{
    // the devices in any case (CON.key would be the console and no file)
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();
    const std::vector<std::string> deviceNames
        = {"CON", "con", "Prn", "AUX", "nul", "COM0", "com1", "COM9", "LPT1", "lpt9"};
    std::for_each(deviceNames.cbegin(),
                  deviceNames.cend(),
                  [this, &curveKeyPair](const std::string &deviceName) {
                      CAPTURE(deviceName);
                      std::string publicKey = "unchanged";
                      REQUIRE(keyStore.saveKeyPair(deviceName, curveKeyPair)
                              == CurveKeys::KeyStatusType::WRONG_NAME);
                      REQUIRE(keyStore.loadPublicKey(deviceName, publicKey)
                              == CurveKeys::KeyStatusType::WRONG_NAME);
                      REQUIRE(publicKey == "unchanged");
                  });

    // names that only start like a device are names
    const std::string uniqueName = getUniqueName();
    const std::string conName = "CON" + uniqueName;
    const std::string comName = "COM1" + uniqueName;
    names.push_back(conName);
    names.push_back(comName);
    REQUIRE(keyStore.saveKeyPair(conName, curveKeyPair) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(keyStore.saveKeyPair(comName, curveKeyPair) == CurveKeys::KeyStatusType::VALID);
}

TEST_CASE_METHOD(TestKeyStore, "Missing files are not found", "[KeyStore][testNotFound]")
{
    // nothing was saved under this name
    const std::string name = getUniqueName();
    std::string publicKey = "unchanged";
    CurveKeyPair::CurveKeyPair curveKeyPair;
    REQUIRE(keyStore.loadPublicKey(name, publicKey) == CurveKeys::KeyStatusType::NOT_FOUND);
    REQUIRE(keyStore.loadKeyPair(name, curveKeyPair) == CurveKeys::KeyStatusType::NOT_FOUND);
    REQUIRE(publicKey == "unchanged");
    REQUIRE(curveKeyPair.secretKey.empty());

    // a store of a directory that does not exist finds nothing either
    const KeyStore::KeyStore missingStore("netcom-keystore-test-missing-directory");
    REQUIRE(missingStore.loadPublicKey(name, publicKey) == CurveKeys::KeyStatusType::NOT_FOUND);
}

TEST_CASE_METHOD(TestKeyStore,
                 "Save into a missing directory fails to write",
                 "[KeyStore][testWriteFailed]")
{
    // the directory does not exist and the store does not create it
    const KeyStore::KeyStore missingStore("netcom-keystore-test-missing-directory");
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();
    REQUIRE(missingStore.saveKeyPair(getUniqueName(), curveKeyPair)
            == CurveKeys::KeyStatusType::WRITE_FAILED);
}

TEST_CASE_METHOD(TestKeyStore,
                 "Save refuses keys that are malformed or do not belong together",
                 "[KeyStore][testSaveRefusals]")
{
    const std::string name = getUniqueName();
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();
    const CurveKeyPair::CurveKeyPair otherPair = getGeneratedPair();

    // public key of the wrong size and of the wrong alphabet
    CurveKeyPair::CurveKeyPair badPair = curveKeyPair;
    badPair.publicKey += "0";
    REQUIRE(keyStore.saveKeyPair(name, badPair) == CurveKeys::KeyStatusType::WRONG_SIZE);
    badPair = curveKeyPair;
    badPair.publicKey.at(3) = ' ';
    REQUIRE(keyStore.saveKeyPair(name, badPair) == CurveKeys::KeyStatusType::WRONG_ALPHABET);

    // secret key of the wrong size and of the wrong alphabet
    badPair = curveKeyPair;
    badPair.secretKey.pop_back();
    REQUIRE(keyStore.saveKeyPair(name, badPair) == CurveKeys::KeyStatusType::WRONG_SIZE);
    badPair = curveKeyPair;
    badPair.secretKey.at(0) = '"';
    REQUIRE(keyStore.saveKeyPair(name, badPair) == CurveKeys::KeyStatusType::WRONG_ALPHABET);

    // keys of two different pairs
    badPair = curveKeyPair;
    badPair.publicKey = otherPair.publicKey;
    REQUIRE(keyStore.saveKeyPair(name, badPair) == CurveKeys::KeyStatusType::FAILED);

    // swapped keys
    badPair.publicKey = curveKeyPair.secretKey;
    badPair.secretKey = curveKeyPair.publicKey;
    REQUIRE(keyStore.saveKeyPair(name, badPair) == CurveKeys::KeyStatusType::FAILED);

    // no refused save left a file behind
    REQUIRE_FALSE(getExists(keyStore.getPublicKeyPath(name)));
    REQUIRE_FALSE(getExists(keyStore.getSecretKeyPath(name)));
}

TEST_CASE_METHOD(TestKeyStore,
                 "Public key file with a bad line is refused",
                 "[KeyStore][testBadPublicFile]")
{
    // prepare a good key to damage
    const std::string name = getUniqueName();
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();
    const std::string path = keyStore.getPublicKeyPath(name);
    std::string publicKey = "unchanged";

    // empty file
    writeFile(path, "");
    REQUIRE(keyStore.loadPublicKey(name, publicKey) == CurveKeys::KeyStatusType::READ_FAILED);

    // only a line end
    writeFile(path, "\n");
    REQUIRE(keyStore.loadPublicKey(name, publicKey) == CurveKeys::KeyStatusType::WRONG_SIZE);

    // key too short and too long
    writeFile(path, curveKeyPair.publicKey.substr(1) + "\n");
    REQUIRE(keyStore.loadPublicKey(name, publicKey) == CurveKeys::KeyStatusType::WRONG_SIZE);
    writeFile(path, curveKeyPair.publicKey + "0\n");
    REQUIRE(keyStore.loadPublicKey(name, publicKey) == CurveKeys::KeyStatusType::WRONG_SIZE);

    // trailing space and leading space
    writeFile(path, curveKeyPair.publicKey + " \n");
    REQUIRE(keyStore.loadPublicKey(name, publicKey) == CurveKeys::KeyStatusType::WRONG_SIZE);
    writeFile(path, " " + curveKeyPair.publicKey + "\n");
    REQUIRE(keyStore.loadPublicKey(name, publicKey) == CurveKeys::KeyStatusType::WRONG_SIZE);

    // a character outside the alphabet
    std::string badKey = curveKeyPair.publicKey;
    badKey.at(39) = ',';
    writeFile(path, badKey + "\n");
    REQUIRE(keyStore.loadPublicKey(name, publicKey) == CurveKeys::KeyStatusType::WRONG_ALPHABET);

    // a second line (even an empty one)
    writeFile(path, curveKeyPair.publicKey + "\n\n");
    REQUIRE(keyStore.loadPublicKey(name, publicKey) == CurveKeys::KeyStatusType::READ_FAILED);
    writeFile(path, curveKeyPair.publicKey + "\n" + curveKeyPair.publicKey + "\n");
    REQUIRE(keyStore.loadPublicKey(name, publicKey) == CurveKeys::KeyStatusType::READ_FAILED);

    // the output stayed as it was through all refusals
    REQUIRE(publicKey == "unchanged");
}

TEST_CASE_METHOD(TestKeyStore,
                 "Public key file with other line ends is read",
                 "[KeyStore][testLineEnds]")
{
    // a key without a final line end and with the line ends of Linux and Windows
    const std::string name = getUniqueName();
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();
    const std::string path = keyStore.getPublicKeyPath(name);
    const std::vector<std::string> lineEnds = {"", "\n", "\r\n"};
    std::for_each(lineEnds.cbegin(),
                  lineEnds.cend(),
                  [this, &name, &curveKeyPair, &path](const std::string &lineEnd) {
                      CAPTURE(lineEnd);
                      writeFile(path, curveKeyPair.publicKey + lineEnd);
                      std::string publicKey;
                      REQUIRE(keyStore.loadPublicKey(name, publicKey)
                              == CurveKeys::KeyStatusType::VALID);
                      REQUIRE(publicKey == curveKeyPair.publicKey);
                  });

    // a secret file of a Windows editor
    writeFile(keyStore.getSecretKeyPath(name),
              curveKeyPair.publicKey + "\r\n" + curveKeyPair.secretKey + "\r\n");
    CurveKeyPair::CurveKeyPair loadedPair;
    REQUIRE(keyStore.loadKeyPair(name, loadedPair) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(loadedPair.secretKey == curveKeyPair.secretKey);
}

TEST_CASE_METHOD(TestKeyStore,
                 "Secret key file with a bad content is refused",
                 "[KeyStore][testBadSecretFile]")
{
    const std::string name = getUniqueName();
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();
    const CurveKeyPair::CurveKeyPair otherPair = getGeneratedPair();
    const std::string path = keyStore.getSecretKeyPath(name);
    CurveKeyPair::CurveKeyPair loadedPair;

    // empty file, one line and three lines
    writeFile(path, "");
    REQUIRE(keyStore.loadKeyPair(name, loadedPair) == CurveKeys::KeyStatusType::READ_FAILED);
    writeFile(path, curveKeyPair.publicKey + "\n");
    REQUIRE(keyStore.loadKeyPair(name, loadedPair) == CurveKeys::KeyStatusType::READ_FAILED);
    writeFile(path,
              curveKeyPair.publicKey + "\n" + curveKeyPair.secretKey + "\n" + curveKeyPair.secretKey
                  + "\n");
    REQUIRE(keyStore.loadKeyPair(name, loadedPair) == CurveKeys::KeyStatusType::READ_FAILED);

    // keys of the wrong size and alphabet
    writeFile(path, curveKeyPair.publicKey.substr(1) + "\n" + curveKeyPair.secretKey + "\n");
    REQUIRE(keyStore.loadKeyPair(name, loadedPair) == CurveKeys::KeyStatusType::WRONG_SIZE);
    writeFile(path, curveKeyPair.publicKey + "\n" + curveKeyPair.secretKey + " \n");
    REQUIRE(keyStore.loadKeyPair(name, loadedPair) == CurveKeys::KeyStatusType::WRONG_SIZE);
    std::string badKey = curveKeyPair.secretKey;
    badKey.at(7) = '"';
    writeFile(path, curveKeyPair.publicKey + "\n" + badKey + "\n");
    REQUIRE(keyStore.loadKeyPair(name, loadedPair) == CurveKeys::KeyStatusType::WRONG_ALPHABET);

    // a public key of another pair
    writeFile(path, otherPair.publicKey + "\n" + curveKeyPair.secretKey + "\n");
    REQUIRE(keyStore.loadKeyPair(name, loadedPair) == CurveKeys::KeyStatusType::FAILED);

    // the two lines swapped
    writeFile(path, curveKeyPair.secretKey + "\n" + curveKeyPair.publicKey + "\n");
    REQUIRE(keyStore.loadKeyPair(name, loadedPair) == CurveKeys::KeyStatusType::FAILED);

    // two public keys
    writeFile(path, curveKeyPair.publicKey + "\n" + curveKeyPair.publicKey + "\n");
    REQUIRE(keyStore.loadKeyPair(name, loadedPair) == CurveKeys::KeyStatusType::FAILED);

    // the output holds no key through all refusals
    REQUIRE(loadedPair.publicKey.empty());
    REQUIRE(loadedPair.secretKey.empty());
}

TEST_CASE_METHOD(TestKeyStore,
                 "Allowed client keys load by role and stop at the first failure",
                 "[KeyStore][testLoadPublicKeys]")
{
    // save three client pairs
    const std::vector<std::string> clientNames = {getUniqueName(), getUniqueName(), getUniqueName()};
    const std::vector<CurveKeyPair::CurveKeyPair> clientPairs = {getGeneratedPair(),
                                                                 getGeneratedPair(),
                                                                 getGeneratedPair()};
    for (size_t index = 0; index < clientNames.size(); ++index) {
        REQUIRE(keyStore.saveKeyPair(clientNames.at(index), clientPairs.at(index))
                == CurveKeys::KeyStatusType::VALID);
    }

    // load them in the order of the names
    std::vector<std::string> publicKeys;
    REQUIRE(keyStore.loadPublicKeys(clientNames, publicKeys) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(publicKeys
            == std::vector<std::string>({clientPairs.at(0).publicKey,
                                         clientPairs.at(1).publicKey,
                                         clientPairs.at(2).publicKey}));

    // no names give no keys
    REQUIRE(keyStore.loadPublicKeys(std::vector<std::string>(), publicKeys)
            == CurveKeys::KeyStatusType::VALID);
    REQUIRE(publicKeys.empty());

    // a missing name fails the whole role and leaves no half loaded list
    publicKeys = {"stale"};
    std::vector<std::string> failingNames = {clientNames.at(0), getUniqueName(), clientNames.at(1)};
    REQUIRE(keyStore.loadPublicKeys(failingNames, publicKeys)
            == CurveKeys::KeyStatusType::NOT_FOUND);
    REQUIRE(publicKeys == std::vector<std::string>({"stale"}));

    // a bad name stops the load with its own status
    failingNames = {clientNames.at(0), "../x"};
    REQUIRE(keyStore.loadPublicKeys(failingNames, publicKeys)
            == CurveKeys::KeyStatusType::WRONG_NAME);

    // a damaged file stops the load with its own status
    writeFile(keyStore.getPublicKeyPath(clientNames.at(2)), "short\n");
    REQUIRE(keyStore.loadPublicKeys(clientNames, publicKeys)
            == CurveKeys::KeyStatusType::WRONG_SIZE);
    REQUIRE(publicKeys == std::vector<std::string>({"stale"}));
}

TEST_CASE_METHOD(TestKeyStore, "Paths follow the directory", "[KeyStore][testPaths]")
{
    // the store of the working directory
    REQUIRE(keyStore.getDirectory() == ".");
    REQUIRE(keyStore.getPublicKeyPath("server") == "./server.key");
    REQUIRE(keyStore.getSecretKeyPath("server") == "./server.key_secret");

    // a directory with a separator at the end gets no second one
    const KeyStore::KeyStore slashStore("keys/");
    REQUIRE(slashStore.getDirectory() == "keys/");
    REQUIRE(slashStore.getPublicKeyPath("a") == "keys/a.key");
    const KeyStore::KeyStore backslashStore("keys\\");
    REQUIRE(backslashStore.getSecretKeyPath("a") == "keys\\a.key_secret");

    // an empty directory means the working directory
    const KeyStore::KeyStore emptyStore("");
    REQUIRE(emptyStore.getDirectory().empty());
    REQUIRE(emptyStore.getPublicKeyPath("a") == "a.key");
    REQUIRE(emptyStore.getSecretKeyPath("a") == "a.key_secret");
}

TEST_CASE_METHOD(TestKeyStore,
                 "Server and client read the keys of each other from the same directory",
                 "[KeyStore][testPeers]")
{
    // the operator creates both pairs and gives each side its files
    const std::string serverName = getUniqueName();
    const std::string clientName = getUniqueName();
    const CurveKeyPair::CurveKeyPair serverPair = getGeneratedPair();
    const CurveKeyPair::CurveKeyPair clientPair = getGeneratedPair();
    REQUIRE(keyStore.saveKeyPair(serverName, serverPair) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(keyStore.saveKeyPair(clientName, clientPair) == CurveKeys::KeyStatusType::VALID);

    // the server loads its own pair and the allowed client keys
    const KeyStore::KeyStore serverStore(".");
    CurveKeyPair::CurveKeyPair serverLoaded;
    std::vector<std::string> allowedKeys;
    REQUIRE(serverStore.loadKeyPair(serverName, serverLoaded) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(serverStore.loadPublicKeys({clientName}, allowedKeys)
            == CurveKeys::KeyStatusType::VALID);

    // the client loads its own pair and pins the server public key
    const KeyStore::KeyStore clientStore(".");
    CurveKeyPair::CurveKeyPair clientLoaded;
    std::string pinnedKey;
    REQUIRE(clientStore.loadKeyPair(clientName, clientLoaded) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(clientStore.loadPublicKey(serverName, pinnedKey) == CurveKeys::KeyStatusType::VALID);

    // each side holds exactly what the other side expects
    REQUIRE(allowedKeys == std::vector<std::string>({clientLoaded.publicKey}));
    REQUIRE(pinnedKey == serverLoaded.publicKey);
}

TEST_CASE_METHOD(TestKeyStore,
                 "Threads load from one store at the same time",
                 "[KeyStore][testThreads]")
{
    // save one pair
    const std::string name = getUniqueName();
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();
    REQUIRE(keyStore.saveKeyPair(name, curveKeyPair) == CurveKeys::KeyStatusType::VALID);

    // four threads load the pair many times through the one store
    static constexpr size_t threadCount = 4;
    static constexpr size_t loadCount = 25;
    const KeyStore::KeyStore &sharedStore = keyStore;
    std::vector<size_t> successCounts(threadCount, 0);
    std::vector<std::thread> threads;
    for (size_t threadIndex = 0; threadIndex < threadCount; ++threadIndex) {
        threads.emplace_back([&sharedStore, &name, &curveKeyPair, &successCounts, threadIndex]() {
            for (size_t load = 0; load < loadCount; ++load) {
                CurveKeyPair::CurveKeyPair loadedPair;
                if (sharedStore.loadKeyPair(name, loadedPair) == CurveKeys::KeyStatusType::VALID
                    && loadedPair.secretKey == curveKeyPair.secretKey) {
                    ++successCounts.at(threadIndex);
                }
            }
        });
    }
    std::for_each(threads.begin(), threads.end(), [](std::thread &thread) { thread.join(); });

    // every load worked
    REQUIRE(successCounts == std::vector<size_t>(threadCount, loadCount));
}
