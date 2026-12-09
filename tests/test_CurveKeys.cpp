#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include <zmq.h>

#include <catch2/catch_all.hpp>

#include <sodium.h>

#include "../core/include/Definitions.h"
#include "../security/include/CurveKeys.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace netcom;

class TestCurveKeys
{
public:
    /*
     * Curve keys test fixture.
     */
    TestCurveKeys()
        : zeroBytes(4, 0)
        , helloBytes({0x86, 0x4F, 0xD2, 0x6F, 0xB5, 0x59, 0xF7, 0x5B})
    {
        // the tests need a libzmq with CURVE
        REQUIRE(zmq_has("curve") == 1);
    }
    ~TestCurveKeys() = default;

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

    /*
     * Wait until the socket takes a message of one frame that holds the text.
     */
    static void sendText(Socket::Socket &socket, const std::string &text)
    {
        // copy the text into one frame
        std::vector<zmq::message_t> frames;
        frames.emplace_back(text.data(), text.size());

        // send without blocking until the socket takes the message
        REQUIRE(TestSupport::waitFor([&socket, &frames]() {
            return socket.send(frames, true) == Definitions::SocketStatusType::SENT;
        }));
    }

    /*
     * Wait until the socket receives a message and get the text of its only frame.
     */
    [[nodiscard]] static std::string receiveText(Socket::Socket &socket)
    {
        // poll the socket without blocking until it delivers
        std::vector<zmq::message_t> frames;
        REQUIRE(TestSupport::waitFor([&socket, &frames]() {
            return socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        }));

        // expose the text of the frame
        REQUIRE(frames.size() == static_cast<size_t>(1));
        return frames.at(0).to_string();
    }

    // delete copy and move operators
    TestCurveKeys(const TestCurveKeys &other) = delete;
    TestCurveKeys &operator=(const TestCurveKeys &other) = delete;
    TestCurveKeys(TestCurveKeys &&other) noexcept = delete;
    TestCurveKeys &operator=(TestCurveKeys &&other) noexcept = delete;

protected:
    std::vector<uint8_t> zeroBytes;  // four zero bytes
    std::vector<uint8_t> helloBytes; // bytes of the Z85 example of ZeroMQ RFC 32
};

TEST_CASE_METHOD(TestCurveKeys,
                 "Key status type can be converted to string",
                 "[CurveKeys][fromKeyStatusType]")
{
    // check every value by its name
    REQUIRE(CurveKeys::fromKeyStatusType(CurveKeys::KeyStatusType::UNKNOWN) == "UNKNOWN");
    REQUIRE(CurveKeys::fromKeyStatusType(CurveKeys::KeyStatusType::VALID) == "VALID");
    REQUIRE(CurveKeys::fromKeyStatusType(CurveKeys::KeyStatusType::WRONG_SIZE) == "WRONG_SIZE");
    REQUIRE(CurveKeys::fromKeyStatusType(CurveKeys::KeyStatusType::WRONG_ALPHABET)
            == "WRONG_ALPHABET");
    REQUIRE(CurveKeys::fromKeyStatusType(CurveKeys::KeyStatusType::NOT_AVAILABLE)
            == "NOT_AVAILABLE");
    REQUIRE(CurveKeys::fromKeyStatusType(CurveKeys::KeyStatusType::FAILED) == "FAILED");
    REQUIRE(CurveKeys::fromKeyStatusType(CurveKeys::KeyStatusType::NOT_FOUND) == "NOT_FOUND");
    REQUIRE(CurveKeys::fromKeyStatusType(CurveKeys::KeyStatusType::WRONG_NAME) == "WRONG_NAME");
    REQUIRE(CurveKeys::fromKeyStatusType(CurveKeys::KeyStatusType::READ_FAILED) == "READ_FAILED");
    REQUIRE(CurveKeys::fromKeyStatusType(CurveKeys::KeyStatusType::WRITE_FAILED) == "WRITE_FAILED");

    // check a value outside the enum
    REQUIRE(CurveKeys::fromKeyStatusType(static_cast<CurveKeys::KeyStatusType>(0xFF)) == "UNKNOWN");
}

TEST_CASE_METHOD(TestCurveKeys,
                 "Key status type can be converted from string",
                 "[CurveKeys][toKeyStatusType]")
{
    // check every name
    REQUIRE(CurveKeys::toKeyStatusType("UNKNOWN") == CurveKeys::KeyStatusType::UNKNOWN);
    REQUIRE(CurveKeys::toKeyStatusType("VALID") == CurveKeys::KeyStatusType::VALID);
    REQUIRE(CurveKeys::toKeyStatusType("WRONG_SIZE") == CurveKeys::KeyStatusType::WRONG_SIZE);
    REQUIRE(CurveKeys::toKeyStatusType("WRONG_ALPHABET")
            == CurveKeys::KeyStatusType::WRONG_ALPHABET);
    REQUIRE(CurveKeys::toKeyStatusType("NOT_AVAILABLE") == CurveKeys::KeyStatusType::NOT_AVAILABLE);
    REQUIRE(CurveKeys::toKeyStatusType("FAILED") == CurveKeys::KeyStatusType::FAILED);
    REQUIRE(CurveKeys::toKeyStatusType("NOT_FOUND") == CurveKeys::KeyStatusType::NOT_FOUND);
    REQUIRE(CurveKeys::toKeyStatusType("WRONG_NAME") == CurveKeys::KeyStatusType::WRONG_NAME);
    REQUIRE(CurveKeys::toKeyStatusType("READ_FAILED") == CurveKeys::KeyStatusType::READ_FAILED);
    REQUIRE(CurveKeys::toKeyStatusType("WRITE_FAILED") == CurveKeys::KeyStatusType::WRITE_FAILED);

    // check texts that name no value
    REQUIRE(CurveKeys::toKeyStatusType("") == CurveKeys::KeyStatusType::UNKNOWN);
    REQUIRE(CurveKeys::toKeyStatusType("valid") == CurveKeys::KeyStatusType::UNKNOWN);
    REQUIRE(CurveKeys::toKeyStatusType("VALID ") == CurveKeys::KeyStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestCurveKeys,
                 "Z85 text of the ZMTP example is HelloWorld",
                 "[CurveKeys][testZ85Vectors]")
{
    // convert the bytes of the specification to text
    std::string text;
    REQUIRE(CurveKeys::getZ85Text(helloBytes, text) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(text == "HelloWorld");

    // convert the text back to the bytes
    std::vector<uint8_t> bytes;
    REQUIRE(CurveKeys::getZ85Bytes("HelloWorld", bytes) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(bytes == helloBytes);

    // check the smallest and the largest block
    REQUIRE(CurveKeys::getZ85Text(zeroBytes, text) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(text == "00000");
    const std::vector<uint8_t> fullBytes(4, 0xFF);
    REQUIRE(CurveKeys::getZ85Text(fullBytes, text) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(text == "%nSc0");
    REQUIRE(CurveKeys::getZ85Bytes("%nSc0", bytes) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(bytes == fullBytes);

    // check a block whose last byte counts the lowest digit
    const std::vector<uint8_t> countedBytes = {0x00, 0x01, 0x02, 0x03};
    REQUIRE(CurveKeys::getZ85Text(countedBytes, text) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(text == "009c6");
}

TEST_CASE_METHOD(TestCurveKeys,
                 "Z85 conversion of empty input gives empty output",
                 "[CurveKeys][testZ85Empty]")
{
    // empty bytes give empty text
    std::string text = "stale";
    REQUIRE(CurveKeys::getZ85Text(std::vector<uint8_t>(), text) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(text.empty());

    // empty text gives empty bytes
    std::vector<uint8_t> bytes = {1, 2, 3, 4};
    REQUIRE(CurveKeys::getZ85Bytes("", bytes) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(bytes.empty());
}

TEST_CASE_METHOD(TestCurveKeys,
                 "Z85 conversion refuses sizes that are no block multiple",
                 "[CurveKeys][testZ85WrongSize]")
{
    // sizes of the bytes must be multiples of 4 (the output stays as it was)
    std::string text = "unchanged";
    const std::vector<size_t> byteSizes = {1, 2, 3, 5, 6, 7, 33};
    std::for_each(byteSizes.cbegin(), byteSizes.cend(), [&text](const size_t byteSize) {
        CAPTURE(byteSize);
        REQUIRE(CurveKeys::getZ85Text(std::vector<uint8_t>(byteSize, 0x11), text)
                == CurveKeys::KeyStatusType::WRONG_SIZE);
    });
    REQUIRE(text == "unchanged");

    // sizes of the text must be multiples of 5 (the output stays as it was)
    std::vector<uint8_t> bytes = {9, 9, 9, 9};
    const std::vector<size_t> textSizes = {1, 4, 6, 9, 11, 39, 41};
    std::for_each(textSizes.cbegin(), textSizes.cend(), [&bytes](const size_t textSize) {
        CAPTURE(textSize);
        REQUIRE(CurveKeys::getZ85Bytes(std::string(textSize, '0'), bytes)
                == CurveKeys::KeyStatusType::WRONG_SIZE);
    });
    REQUIRE(bytes == std::vector<uint8_t>({9, 9, 9, 9}));
}

TEST_CASE_METHOD(TestCurveKeys,
                 "Z85 text with a character outside the alphabet is refused",
                 "[CurveKeys][testZ85WrongAlphabet]")
{
    // none of these characters belongs to Z85
    const std::string forbiddenCharacters = " \"',;\\_`|~\t\n\r";
    std::vector<uint8_t> bytes = {7, 7, 7, 7};
    std::for_each(forbiddenCharacters.cbegin(),
                  forbiddenCharacters.cend(),
                  [&bytes](const char forbiddenCharacter) {
                      CAPTURE(forbiddenCharacter);
                      REQUIRE(
                          CurveKeys::getZ85Bytes("0000" + std::string(1, forbiddenCharacter), bytes)
                          == CurveKeys::KeyStatusType::WRONG_ALPHABET);
                  });

    // a NUL byte inside the text does not end the text
    std::string nulText(5, '0');
    nulText.at(2) = '\0';
    REQUIRE(CurveKeys::getZ85Bytes(nulText, bytes) == CurveKeys::KeyStatusType::WRONG_ALPHABET);
    const std::string nulBlocks = std::string("00000") + std::string(1, '\0') + "0000";
    REQUIRE(CurveKeys::getZ85Bytes(nulBlocks, bytes) == CurveKeys::KeyStatusType::WRONG_ALPHABET);

    // a byte above 127 is refused
    const std::string highText("0000\xE4", 5);
    REQUIRE(CurveKeys::getZ85Bytes(highText, bytes) == CurveKeys::KeyStatusType::WRONG_ALPHABET);

    // the output stays as it was
    REQUIRE(bytes == std::vector<uint8_t>({7, 7, 7, 7}));
}

TEST_CASE_METHOD(TestCurveKeys,
                 "Z85 block above 32 bits is refused by libzmq",
                 "[CurveKeys][testZ85Overflow]")
{
    // one above the largest block and the largest text of five characters (both in the alphabet)
    std::vector<uint8_t> bytes = {3, 3, 3, 3};
    REQUIRE(CurveKeys::getZ85Bytes("%nSc1", bytes) == CurveKeys::KeyStatusType::FAILED);
    REQUIRE(CurveKeys::getZ85Bytes("#####", bytes) == CurveKeys::KeyStatusType::FAILED);

    // such a block in a key of 40 characters passes the key status but derives no public key
    const std::string overflowKey(Definitions::CURVE_KEY_TEXT_SIZE, '#');
    REQUIRE(CurveKeys::getKeyStatusType(overflowKey) == CurveKeys::KeyStatusType::VALID);
    std::string publicKey = "unchanged";
    REQUIRE(CurveKeys::getPublicKey(overflowKey, publicKey) == CurveKeys::KeyStatusType::FAILED);

    // the outputs stay as they were
    REQUIRE(bytes == std::vector<uint8_t>({3, 3, 3, 3}));
    REQUIRE(publicKey == "unchanged");
}

TEST_CASE_METHOD(TestCurveKeys,
                 "Z85 text of random bytes converts back to the same bytes",
                 "[CurveKeys][testZ85RoundTrip]")
{
    // round trip every multiple of 4 up to 64 bytes (pseudo-random content of a fixed seed)
    std::mt19937 generator(85);
    for (size_t size = 4; size <= 64; size += 4) {
        CAPTURE(size);
        std::vector<uint8_t> bytes(size);
        std::generate(bytes.begin(), bytes.end(), [&generator]() {
            return static_cast<uint8_t>(generator());
        });

        // the text has five characters per four bytes
        std::string text;
        REQUIRE(CurveKeys::getZ85Text(bytes, text) == CurveKeys::KeyStatusType::VALID);
        REQUIRE(text.size() == size / 4 * 5);

        // the bytes come back
        std::vector<uint8_t> convertedBytes;
        REQUIRE(CurveKeys::getZ85Bytes(text, convertedBytes) == CurveKeys::KeyStatusType::VALID);
        REQUIRE((convertedBytes == bytes));
    }

    // a key of 32 bytes gives a text of 40 characters
    const std::vector<uint8_t> keyBytes(Definitions::CURVE_KEY_SIZE, 0x5A);
    std::string keyText;
    REQUIRE(CurveKeys::getZ85Text(keyBytes, keyText) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(keyText.size() == Definitions::CURVE_KEY_TEXT_SIZE);
}

TEST_CASE_METHOD(TestCurveKeys, "Generated key pair has valid Z85 keys", "[CurveKeys][testGenerate]")
{
    // generate a pair
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();

    // both keys have 40 characters of the alphabet
    REQUIRE(curveKeyPair.publicKey.size() == Definitions::CURVE_KEY_TEXT_SIZE);
    REQUIRE(curveKeyPair.secretKey.size() == Definitions::CURVE_KEY_TEXT_SIZE);
    REQUIRE(CurveKeys::getKeyStatusType(curveKeyPair.publicKey) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(CurveKeys::getKeyStatusType(curveKeyPair.secretKey) == CurveKeys::KeyStatusType::VALID);

    // both keys decode to 32 bytes
    std::vector<uint8_t> keyBytes;
    REQUIRE(CurveKeys::getZ85Bytes(curveKeyPair.publicKey, keyBytes)
            == CurveKeys::KeyStatusType::VALID);
    REQUIRE(keyBytes.size() == Definitions::CURVE_KEY_SIZE);
    REQUIRE(CurveKeys::getZ85Bytes(curveKeyPair.secretKey, keyBytes)
            == CurveKeys::KeyStatusType::VALID);
    REQUIRE(keyBytes.size() == Definitions::CURVE_KEY_SIZE);

    // the keys differ from each other and between pairs
    REQUIRE_FALSE(curveKeyPair.publicKey == curveKeyPair.secretKey);
    const CurveKeyPair::CurveKeyPair anotherPair = getGeneratedPair();
    REQUIRE_FALSE(anotherPair.publicKey == curveKeyPair.publicKey);
    REQUIRE_FALSE(anotherPair.secretKey == curveKeyPair.secretKey);
}

TEST_CASE_METHOD(TestCurveKeys,
                 "Public key of a secret key is the Curve25519 base point product",
                 "[CurveKeys][testGetPublicKey]")
{
    // derive the public key of a generated secret key
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();
    std::string publicKey;
    REQUIRE(CurveKeys::getPublicKey(curveKeyPair.secretKey, publicKey)
            == CurveKeys::KeyStatusType::VALID);
    REQUIRE(publicKey == curveKeyPair.publicKey);

    // compute the same key with libsodium directly
    std::vector<uint8_t> secretBytes;
    REQUIRE(CurveKeys::getZ85Bytes(curveKeyPair.secretKey, secretBytes)
            == CurveKeys::KeyStatusType::VALID);
    REQUIRE(secretBytes.size() == static_cast<size_t>(crypto_scalarmult_SCALARBYTES));
    std::vector<uint8_t> publicBytes(crypto_scalarmult_BYTES);
    REQUIRE(crypto_scalarmult_base(publicBytes.data(), secretBytes.data()) == 0);
    std::string expectedKey;
    REQUIRE(CurveKeys::getZ85Text(publicBytes, expectedKey) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(publicKey == expectedKey);

    // deriving twice gives the same key
    std::string secondKey;
    REQUIRE(CurveKeys::getPublicKey(curveKeyPair.secretKey, secondKey)
            == CurveKeys::KeyStatusType::VALID);
    REQUIRE(secondKey == publicKey);
}

TEST_CASE_METHOD(TestCurveKeys,
                 "Public key of a bad secret key is refused",
                 "[CurveKeys][testGetPublicKeyRefusals]")
{
    // keys of the wrong size
    std::string publicKey = "unchanged";
    REQUIRE(CurveKeys::getPublicKey("", publicKey) == CurveKeys::KeyStatusType::WRONG_SIZE);
    REQUIRE(CurveKeys::getPublicKey(std::string(39, '0'), publicKey)
            == CurveKeys::KeyStatusType::WRONG_SIZE);
    REQUIRE(CurveKeys::getPublicKey(std::string(41, '0'), publicKey)
            == CurveKeys::KeyStatusType::WRONG_SIZE);

    // a trailing newline makes the key one character too long
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();
    REQUIRE(CurveKeys::getPublicKey(curveKeyPair.secretKey + "\n", publicKey)
            == CurveKeys::KeyStatusType::WRONG_SIZE);

    // a key of the right size with a character outside the alphabet
    std::string badKey = curveKeyPair.secretKey;
    badKey.at(10) = ' ';
    REQUIRE(CurveKeys::getPublicKey(badKey, publicKey) == CurveKeys::KeyStatusType::WRONG_ALPHABET);

    // the output stays as it was
    REQUIRE(publicKey == "unchanged");
}

TEST_CASE_METHOD(TestCurveKeys, "Key status checks size and alphabet", "[CurveKeys][testKeyStatus]")
{
    // a generated key is valid
    const CurveKeyPair::CurveKeyPair curveKeyPair = getGeneratedPair();
    REQUIRE(CurveKeys::getKeyStatusType(curveKeyPair.publicKey) == CurveKeys::KeyStatusType::VALID);

    // the limits of the size
    REQUIRE(CurveKeys::getKeyStatusType("") == CurveKeys::KeyStatusType::WRONG_SIZE);
    REQUIRE(CurveKeys::getKeyStatusType(curveKeyPair.publicKey.substr(1))
            == CurveKeys::KeyStatusType::WRONG_SIZE);
    REQUIRE(CurveKeys::getKeyStatusType(curveKeyPair.publicKey + "0")
            == CurveKeys::KeyStatusType::WRONG_SIZE);
    REQUIRE(CurveKeys::getKeyStatusType(curveKeyPair.publicKey + "\n")
            == CurveKeys::KeyStatusType::WRONG_SIZE);

    // a character outside the alphabet at the first, the middle and the last place
    const std::vector<size_t> places = {0, 20, Definitions::CURVE_KEY_TEXT_SIZE - 1};
    std::for_each(places.cbegin(), places.cend(), [&curveKeyPair](const size_t place) {
        CAPTURE(place);
        std::string badKey = curveKeyPair.publicKey;
        badKey.at(place) = '"';
        REQUIRE(CurveKeys::getKeyStatusType(badKey) == CurveKeys::KeyStatusType::WRONG_ALPHABET);
    });

    // the size is checked before the alphabet
    REQUIRE(CurveKeys::getKeyStatusType(std::string(41, ' '))
            == CurveKeys::KeyStatusType::WRONG_SIZE);
    REQUIRE(CurveKeys::getKeyStatusType(std::string(40, ' '))
            == CurveKeys::KeyStatusType::WRONG_ALPHABET);

    // every character of the alphabet is accepted (the first 40 and the last 40 of the 85)
    const std::string alphabet
        = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-:+=^!/*?&<>()[]{}@%$#";
    REQUIRE(CurveKeys::getKeyStatusType(alphabet.substr(0, 40)) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(CurveKeys::getKeyStatusType(alphabet.substr(45)) == CurveKeys::KeyStatusType::VALID);
}

TEST_CASE_METHOD(TestCurveKeys,
                 "Generated keys make a CURVE connection between two sockets",
                 "[CurveKeys][testCurveHandshake]")
{
    // the server holds its secret key and the client pins the public key of the server
    const CurveKeyPair::CurveKeyPair serverPair = getGeneratedPair();
    const CurveKeyPair::CurveKeyPair clientPair = getGeneratedPair();
    SocketOptions::SocketOptions serverOptions;
    serverOptions.mechanismType = Definitions::MechanismType::CURVE;
    serverOptions.curveServer = true;
    serverOptions.curveSecretKey = serverPair.secretKey;
    SocketOptions::SocketOptions clientOptions;
    clientOptions.mechanismType = Definitions::MechanismType::CURVE;
    clientOptions.curvePublicKey = clientPair.publicKey;
    clientOptions.curveSecretKey = clientPair.secretKey;
    clientOptions.curveServerKey = serverPair.publicKey;

    // open the sockets and connect them over the loopback address
    Context::Context context;
    Socket::Socket serverSocket(context, Definitions::SocketType::PAIR, "server");
    Socket::Socket clientSocket(context, Definitions::SocketType::PAIR, "client");
    REQUIRE(serverSocket.open(serverOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(clientSocket.open(clientOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket.bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    REQUIRE(clientSocket.connect(serverSocket.getLastEndpoint())
            == Definitions::SocketStatusType::CONNECTED);

    // the client talks to the server and the server answers
    sendText(clientSocket, "ping");
    REQUIRE(receiveText(serverSocket) == "ping");
    sendText(serverSocket, "pong");
    REQUIRE(receiveText(clientSocket) == "pong");

    // close the sockets before the context
    clientSocket.close();
    serverSocket.close();
}
