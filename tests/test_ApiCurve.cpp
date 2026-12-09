#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

namespace {

/*
 * One monitor event: the event id and its value.
 */
struct SocketEvent
{
    uint16_t id = 0;    // event id, one of the ZMQ_EVENT_ constants
    uint32_t value = 0; // errno, descriptor or protocol error of the event
};

/*
 * Public and secret key of one peer as strings of 40 characters in the Z85 encoding.
 */
struct KeyPair
{
    std::string publicKey; // public key
    std::string secretKey; // secret key
};

} // namespace

class TestApiCurve
{
public:
    /*
     * ZeroMQ CURVE API test fixture.
     */
    TestApiCurve()
    {
        // initialize context
        this->context.reset(new zmq::context_t(Settings::IO_THREAD_COUNT));
    }
    ~TestApiCurve()
    {
        // close context
        this->context.reset(nullptr);
    }

    /*
     * Get the position of the first event of one id in a list, the size of the list when there is none.
     */
    [[nodiscard]] static size_t getEventIndex(const std::vector<SocketEvent> &events,
                                              const int eventId)
    {
        // look for the first event with the id
        const std::vector<SocketEvent>::const_iterator found
            = std::find_if(events.cbegin(),
                           events.cend(),
                           [eventId](const SocketEvent &socketEvent) {
                               return socketEvent.id == eventId;
                           });
        return static_cast<size_t>(std::distance(events.cbegin(), found));
    }

    /*
     * Open a socket that drops its unsent messages at once on close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const int socketType) const
    {
        // open the socket
        zmq::socket_t socket(*this->context, socketType);

        // never wait for unsent messages on close
        socket.set(zmq::sockopt::linger, 0);

        // expose the socket
        return socket;
    }

    /*
     * Generate a new pair of keys.
     */
    [[nodiscard]] static bool generateKeyPair(KeyPair &keyPair)
    {
        // let libzmq generate the keys into buffers of 40 characters and the terminating zero
        static constexpr size_t keyLength = 40;
        std::vector<char> publicKey(keyLength + 1);
        std::vector<char> secretKey(keyLength + 1);
        if (zmq_curve_keypair(publicKey.data(), secretKey.data()) != 0) {
            return false;
        }

        // keep the characters
        keyPair.publicKey = std::string(publicKey.data(), keyLength);
        keyPair.secretKey = std::string(secretKey.data(), keyLength);
        return true;
    }

    /*
     * Make a socket a CURVE server.
     */
    static void configureServer(zmq::socket_t &socket, const KeyPair &serverKeys)
    {
        // the server needs its secret key, the public key is not needed
        socket.set(zmq::sockopt::curve_server, true);
        socket.set(zmq::sockopt::curve_secretkey, serverKeys.secretKey);
    }

    /*
     * Make a socket a CURVE client of a server.
     */
    static void configureClient(zmq::socket_t &socket,
                                const KeyPair &clientKeys,
                                const std::string &serverPublicKey)
    {
        // the client needs its own keys and the public key of the server
        socket.set(zmq::sockopt::curve_serverkey, serverPublicKey);
        socket.set(zmq::sockopt::curve_publickey, clientKeys.publicKey);
        socket.set(zmq::sockopt::curve_secretkey, clientKeys.secretKey);
    }

    /*
     * Bind a socket to the loopback address and get the endpoint with the port the system picked.
     */
    [[nodiscard]] static std::string bindWildcard(zmq::socket_t &socket)
    {
        // bind to the wildcard port
        socket.bind(TestSupport::getWildcardEndpoint());

        // expose the endpoint that the system picked
        return socket.get(zmq::sockopt::last_endpoint);
    }

    /*
     * Start the monitor of a socket for every event and connect a PAIR socket that reads the events.
     */
    [[nodiscard]] bool startMonitor(zmq::socket_t &socket, zmq::socket_t &monitorSocket) const
    {
        // start the monitor on an in-process endpoint of its own
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("curve-monitor");
        if (zmq_socket_monitor(socket.handle(), endpoint.c_str(), ZMQ_EVENT_ALL) != 0) {
            return false;
        }

        // connect the socket that reads the events
        monitorSocket = this->openSocket(ZMQ_PAIR);
        monitorSocket.connect(endpoint);
        return true;
    }

    /*
     * Stop the monitor of a socket while the socket that reads its events is still open.
     * A monitored socket that sends events to a closed reader blocks its I/O thread.
     */
    [[nodiscard]] static bool stopMonitor(zmq::socket_t &socket)
    {
        // stop the monitor
        return zmq_socket_monitor(socket.handle(), nullptr, 0) == 0;
    }

    /*
     * Move every event that waits at the monitor socket to the list.
     */
    static void collectEvents(zmq::socket_t &monitorSocket, std::vector<SocketEvent> &events)
    {
        // read events until none waits
        static constexpr size_t eventFrameSize = sizeof(uint16_t) + sizeof(uint32_t);
        while (true) {
            // read the frame with the event id and the value
            zmq::message_t eventFrame;
            const zmq::recv_result_t eventResult = monitorSocket.recv(eventFrame,
                                                                      zmq::recv_flags::dontwait);
            if (!eventResult.has_value() || eventFrame.size() != eventFrameSize) {
                return;
            }

            // read the frame with the endpoint
            zmq::message_t endpointFrame;
            const zmq::recv_result_t endpointResult = monitorSocket.recv(endpointFrame,
                                                                         zmq::recv_flags::none);
            if (!endpointResult.has_value()) {
                return;
            }

            // decode the numbers of the event frame, which are in the byte order of this machine
            SocketEvent socketEvent;
            std::memcpy(&socketEvent.id, eventFrame.data(), sizeof(socketEvent.id));
            std::memcpy(&socketEvent.value,
                        static_cast<const uint8_t *>(eventFrame.data()) + sizeof(socketEvent.id),
                        sizeof(socketEvent.value));
            events.push_back(socketEvent);
        }
    }

    /*
     * Wait until the monitor shows an event of one id.
     * Get false when it does not show in time.
     */
    [[nodiscard]] static bool waitForEvent(zmq::socket_t &monitorSocket,
                                           std::vector<SocketEvent> &events,
                                           const int eventId)
    {
        // collect events until the id arrived
        return TestSupport::waitFor([&monitorSocket, &events, eventId]() {
            collectEvents(monitorSocket, events);
            return getEventIndex(events, eventId) < events.size();
        });
    }

    /*
     * Send the texts as the frames of one multipart message.
     */
    [[nodiscard]] static bool sendTexts(zmq::socket_t &socket, const std::vector<std::string> &texts)
    {
        // send every frame, the last one without the more flag
        for (size_t index = 0; index < texts.size(); ++index) {
            const zmq::send_flags flags = index + 1 < texts.size() ? zmq::send_flags::sndmore
                                                                   : zmq::send_flags::none;
            if (!socket.send(zmq::buffer(texts.at(index)), flags).has_value()) {
                return false;
            }
        }

        // all frames are sent
        return true;
    }

    /*
     * Wait for one multipart message and get the texts of its frames.
     * Get false when no message arrives in time.
     */
    [[nodiscard]] static bool receiveTexts(zmq::socket_t &socket, std::vector<std::string> &texts)
    {
        // wait for the first frame
        zmq::message_t frame;
        if (!TestSupport::waitFor([&socket, &frame]() {
                return socket.recv(frame, zmq::recv_flags::dontwait).has_value();
            })) {
            return false;
        }

        // take the frames of the message, they arrive together
        texts.clear();
        texts.push_back(frame.to_string());
        while (frame.more()) {
            if (!socket.recv(frame, zmq::recv_flags::none).has_value()) {
                return false;
            }
            texts.push_back(frame.to_string());
        }

        // the whole message is taken
        return true;
    }

    /*
     * Get the mechanism of a socket, 0 for NULL, 1 for PLAIN, 2 for CURVE.
     */
    [[nodiscard]] static int getMechanism(zmq::socket_t &socket)
    {
        // read the option with the C API, the value is -1 when the call fails
        int mechanism = -1;
        size_t size = sizeof(mechanism);
        if (zmq_getsockopt(socket.handle(), ZMQ_MECHANISM, &mechanism, &size) != 0) {
            return -1;
        }
        return mechanism;
    }

    // delete copy and move operators
    TestApiCurve(const TestApiCurve &other) = delete;
    TestApiCurve &operator=(const TestApiCurve &other) = delete;
    TestApiCurve(TestApiCurve &&other) noexcept = delete;
    TestApiCurve &operator=(TestApiCurve &&other) noexcept = delete;

protected:
    std::unique_ptr<zmq::context_t> context; // context of every socket of a test
};

TEST_CASE_METHOD(TestApiCurve,
                 "A generated key pair has two different keys of 40 Z85 characters",
                 "[ApiCurve][testKeyPair]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // generate two pairs
    KeyPair first;
    KeyPair second;
    REQUIRE(generateKeyPair(first));
    REQUIRE(generateKeyPair(second));

    // every key has 40 characters, the public and the secret key differ and no two pairs are equal
    static constexpr size_t keyLength = 40;
    REQUIRE(first.publicKey.size() == keyLength);
    REQUIRE(first.secretKey.size() == keyLength);
    REQUIRE_FALSE(first.publicKey == first.secretKey);
    REQUIRE_FALSE(first.publicKey == second.publicKey);
    REQUIRE_FALSE(first.secretKey == second.secretKey);
}

TEST_CASE_METHOD(TestApiCurve,
                 "The public key follows from the secret key",
                 "[ApiCurve][testCurvePublic]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // derive the public key of a generated pair
    KeyPair keyPair;
    REQUIRE(generateKeyPair(keyPair));
    static constexpr size_t keyLength = 40;
    std::vector<char> derived(keyLength + 1);
    REQUIRE(zmq_curve_public(derived.data(), keyPair.secretKey.c_str()) == 0);
    REQUIRE(std::string(derived.data(), keyLength) == keyPair.publicKey);

    // a secret key of the wrong length is refused
    REQUIRE(zmq_curve_public(derived.data(), "tooShort") == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestApiCurve,
                 "The Z85 functions encode four bytes to five characters and back",
                 "[ApiCurve][testZ85]")
{
    // encode the example of the Z85 specification, every four bytes become five characters
    static constexpr size_t groupByteCount = 4;
    static constexpr size_t groupCharacterCount = 5;
    const std::vector<uint8_t> bytes = {0x86, 0x4F, 0xD2, 0x6F, 0xB5, 0x59, 0xF7, 0x5B};
    const std::string encoded = "HelloWorld";
    std::vector<char> text(bytes.size() / groupByteCount * groupCharacterCount + 1);
    REQUIRE_FALSE(zmq_z85_encode(text.data(), bytes.data(), bytes.size()) == nullptr);
    REQUIRE(std::string(text.data()) == encoded);

    // decode it again
    std::vector<uint8_t> restored(bytes.size());
    REQUIRE_FALSE(zmq_z85_decode(restored.data(), encoded.c_str()) == nullptr);
    REQUIRE(restored == bytes);

    // a byte count that is no multiple of four is refused
    REQUIRE(zmq_z85_encode(text.data(), bytes.data(), bytes.size() - 1) == nullptr);
    REQUIRE(zmq_errno() == EINVAL);

    // a text of one group decodes and a text that is no multiple of five is refused
    const std::string firstGroup = encoded.substr(0, groupCharacterCount);
    REQUIRE_FALSE(zmq_z85_decode(restored.data(), firstGroup.c_str()) == nullptr);
    const std::string cutText = encoded.substr(0, encoded.size() - 1);
    REQUIRE(zmq_z85_decode(restored.data(), cutText.c_str()) == nullptr);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestApiCurve,
                 "The CURVE options are stored and the mechanism follows the server option",
                 "[ApiCurve][testOptions]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // a new socket uses the NULL mechanism and is no server
    zmq::socket_t socket = openSocket(ZMQ_DEALER);
    REQUIRE(getMechanism(socket) == ZMQ_NULL);
    REQUIRE_FALSE(socket.get(zmq::sockopt::curve_server));

    // the server option switches the mechanism to CURVE
    socket.set(zmq::sockopt::curve_server, true);
    REQUIRE(socket.get(zmq::sockopt::curve_server));
    REQUIRE(getMechanism(socket) == ZMQ_CURVE);

    // set the keys in the Z85 form
    KeyPair keyPair;
    REQUIRE(generateKeyPair(keyPair));
    socket.set(zmq::sockopt::curve_publickey, keyPair.publicKey);
    socket.set(zmq::sockopt::curve_secretkey, keyPair.secretKey);

    // the Z85 form comes back with 40 characters
    REQUIRE(socket.get(zmq::sockopt::curve_publickey) == keyPair.publicKey);
    REQUIRE(socket.get(zmq::sockopt::curve_secretkey) == keyPair.secretKey);

    // a buffer of 32 bytes gets the binary form, which decodes from the Z85 form
    static constexpr size_t binaryKeyLength = 32;
    std::vector<uint8_t> binary(binaryKeyLength);
    size_t size = binary.size();
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_CURVE_PUBLICKEY, binary.data(), &size) == 0);
    REQUIRE(size == binaryKeyLength);
    std::vector<uint8_t> expected(binaryKeyLength);
    REQUIRE_FALSE(zmq_z85_decode(expected.data(), keyPair.publicKey.c_str()) == nullptr);

    // NOTE: the keys compare as numbers, Catch2 v3.7.1 can abort on a raw 0xFF in a wrapped line
    REQUIRE(std::vector<uint32_t>(binary.begin(), binary.end())
            == std::vector<uint32_t>(expected.begin(), expected.end()));
}

TEST_CASE_METHOD(
    TestApiCurve,
    "A binary key of 32 bytes is accepted as well and a key of another length is refused",
    "[ApiCurve][testKeyForms]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // set the server key in the binary form
    KeyPair keyPair;
    REQUIRE(generateKeyPair(keyPair));
    static constexpr size_t binaryKeyLength = 32;
    std::vector<uint8_t> binary(binaryKeyLength);
    REQUIRE_FALSE(zmq_z85_decode(binary.data(), keyPair.publicKey.c_str()) == nullptr);
    zmq::socket_t socket = openSocket(ZMQ_DEALER);
    REQUIRE(zmq_setsockopt(socket.handle(), ZMQ_CURVE_SERVERKEY, binary.data(), binary.size()) == 0);
    REQUIRE(socket.get(zmq::sockopt::curve_serverkey) == keyPair.publicKey);

    // a byte less of the binary form and a character less of the Z85 form are refused with the invalid argument error
    REQUIRE(zmq_setsockopt(socket.handle(), ZMQ_CURVE_SERVERKEY, binary.data(), binary.size() - 1)
            == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_setsockopt(socket.handle(),
                           ZMQ_CURVE_SERVERKEY,
                           keyPair.publicKey.c_str(),
                           keyPair.publicKey.size() - 1)
            == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // a Z85 key with a trailing newline has 41 characters and is refused as well
    const std::string withNewline = keyPair.publicKey + "\n";
    REQUIRE(
        zmq_setsockopt(socket.handle(), ZMQ_CURVE_SERVERKEY, withNewline.c_str(), withNewline.size())
        == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestApiCurve,
                 "A client with the right server key exchanges messages with a server",
                 "[ApiCurve][testHandshake]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // bind a CURVE server
    KeyPair serverKeys;
    KeyPair clientKeys;
    REQUIRE(generateKeyPair(serverKeys));
    REQUIRE(generateKeyPair(clientKeys));
    zmq::socket_t server = openSocket(ZMQ_ROUTER);
    configureServer(server, serverKeys);
    zmq::socket_t serverMonitor;
    REQUIRE(startMonitor(server, serverMonitor));
    const std::string endpoint = bindWildcard(server);

    // connect a client with the public key of the server
    zmq::socket_t client = openSocket(ZMQ_DEALER);
    configureClient(client, clientKeys, serverKeys.publicKey);
    client.set(zmq::sockopt::routing_id, "client-1");
    client.connect(endpoint);

    // a request reaches the server and the reply comes back
    std::vector<std::string> texts;
    REQUIRE(sendTexts(client, {"request", "second frame"}));
    REQUIRE(receiveTexts(server, texts));
    REQUIRE(texts == std::vector<std::string>({"client-1", "request", "second frame"}));
    REQUIRE(sendTexts(server, {"client-1", "reply"}));
    REQUIRE(receiveTexts(client, texts));
    REQUIRE(texts == std::vector<std::string>({"reply"}));

    // the server saw a successful handshake and no failure
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvent(serverMonitor, events, ZMQ_EVENT_HANDSHAKE_SUCCEEDED));
    REQUIRE(getEventIndex(events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL) == events.size());
    REQUIRE(getEventIndex(events, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH) == events.size());

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(server));
}

TEST_CASE_METHOD(TestApiCurve,
                 "A large message crosses the encrypted connection unchanged",
                 "[ApiCurve][testLargeMessage]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // connect a client to a server
    KeyPair serverKeys;
    KeyPair clientKeys;
    REQUIRE(generateKeyPair(serverKeys));
    REQUIRE(generateKeyPair(clientKeys));
    zmq::socket_t server = openSocket(ZMQ_PULL);
    configureServer(server, serverKeys);
    const std::string endpoint = bindWildcard(server);
    zmq::socket_t client = openSocket(ZMQ_PUSH);
    configureClient(client, clientKeys, serverKeys.publicKey);
    client.connect(endpoint);

    // send 300 KB made of the letters of the alphabet over and over
    static constexpr size_t payloadSize = 300000;
    static constexpr size_t letterCount = 26;
    std::string payload(payloadSize, '\0');
    for (size_t index = 0; index < payload.size(); ++index) {
        payload.at(index) = static_cast<char>('a' + index % letterCount);
    }
    REQUIRE(sendTexts(client, {payload}));

    // the same bytes arrive
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(server, texts));
    REQUIRE(texts.size() == static_cast<size_t>(1));
    REQUIRE(texts.front() == payload);
}

TEST_CASE_METHOD(TestApiCurve,
                 "A client with a wrong server key fails with a cryptographic protocol error",
                 "[ApiCurve][testWrongServerKey]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // bind a CURVE server
    KeyPair serverKeys;
    KeyPair otherKeys;
    KeyPair clientKeys;
    REQUIRE(generateKeyPair(serverKeys));
    REQUIRE(generateKeyPair(otherKeys));
    REQUIRE(generateKeyPair(clientKeys));
    zmq::socket_t server = openSocket(ZMQ_ROUTER);
    configureServer(server, serverKeys);
    zmq::socket_t serverMonitor;
    REQUIRE(startMonitor(server, serverMonitor));
    const std::string endpoint = bindWildcard(server);

    // connect a client that expects another public key
    zmq::socket_t client = openSocket(ZMQ_DEALER);
    configureClient(client, clientKeys, otherKeys.publicKey);
    zmq::socket_t clientMonitor;
    REQUIRE(startMonitor(client, clientMonitor));
    client.connect(endpoint);
    REQUIRE(sendTexts(client, {"never delivered"}));

    // the server cannot open the hello box, it reports the cryptographic error and no handshake succeeds
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvent(serverMonitor, events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL));
    REQUIRE(events.at(getEventIndex(events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL)).value
            == static_cast<uint32_t>(ZMQ_PROTOCOL_ERROR_ZMTP_CRYPTOGRAPHIC));
    REQUIRE(getEventIndex(events, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) == events.size());

    // the client only sees the server close the connection in the middle of the handshake
    std::vector<SocketEvent> clientEvents;
    REQUIRE(waitForEvent(clientMonitor, clientEvents, ZMQ_EVENT_HANDSHAKE_FAILED_NO_DETAIL));
    REQUIRE(getEventIndex(clientEvents, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) == clientEvents.size());

    // the message is not delivered
    zmq::message_t frame;
    REQUIRE_FALSE(server.recv(frame, zmq::recv_flags::dontwait).has_value());

    // stop the monitors before their readers close
    REQUIRE(stopMonitor(client));
    REQUIRE(stopMonitor(server));
}

TEST_CASE_METHOD(TestApiCurve,
                 "A client whose public key does not belong to its secret key is refused",
                 "[ApiCurve][testMismatchedClientKeys]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // make the swapped keys of one pair and the mixed keys of two pairs
    KeyPair serverKeys;
    KeyPair firstKeys;
    KeyPair secondKeys;
    REQUIRE(generateKeyPair(serverKeys));
    REQUIRE(generateKeyPair(firstKeys));
    REQUIRE(generateKeyPair(secondKeys));
    KeyPair swappedKeys;
    swappedKeys.publicKey = firstKeys.secretKey;
    swappedKeys.secretKey = firstKeys.publicKey;
    KeyPair mixedKeys;
    mixedKeys.publicKey = firstKeys.publicKey;
    mixedKeys.secretKey = secondKeys.secretKey;
    const std::vector<KeyPair> wrongKeys = {swappedKeys, mixedKeys};

    // try both with fresh sockets
    std::for_each(wrongKeys.cbegin(), wrongKeys.cend(), [this, &serverKeys](const KeyPair &keyPair) {
        // bind a CURVE server
        zmq::socket_t server = openSocket(ZMQ_ROUTER);
        configureServer(server, serverKeys);
        zmq::socket_t serverMonitor;
        REQUIRE(startMonitor(server, serverMonitor));
        const std::string endpoint = bindWildcard(server);

        // connect the client with the wrong keys
        zmq::socket_t client = openSocket(ZMQ_DEALER);
        configureClient(client, keyPair, serverKeys.publicKey);
        client.connect(endpoint);

        // the server cannot open the vouch of the client, it reports the cryptographic error
        std::vector<SocketEvent> events;
        REQUIRE(waitForEvent(serverMonitor, events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL));
        REQUIRE(events.at(getEventIndex(events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL)).value
                == static_cast<uint32_t>(ZMQ_PROTOCOL_ERROR_ZMTP_CRYPTOGRAPHIC));
        REQUIRE(getEventIndex(events, ZMQ_EVENT_HANDSHAKE_SUCCEEDED) == events.size());

        // stop the monitor before its reader closes
        REQUIRE(stopMonitor(server));
    });
}

TEST_CASE_METHOD(TestApiCurve,
                 "A client without CURVE fails against a CURVE server with a mechanism mismatch",
                 "[ApiCurve][testNullClient]")
{
    // skip when libzmq has no CURVE
    if (zmq_has("curve") == 0) {
        SKIP("This build of libzmq has no CURVE");
    }

    // bind a CURVE server
    KeyPair serverKeys;
    REQUIRE(generateKeyPair(serverKeys));
    zmq::socket_t server = openSocket(ZMQ_ROUTER);
    configureServer(server, serverKeys);
    zmq::socket_t serverMonitor;
    REQUIRE(startMonitor(server, serverMonitor));
    const std::string endpoint = bindWildcard(server);

    // connect a client that has no keys
    zmq::socket_t client = openSocket(ZMQ_DEALER);
    client.connect(endpoint);
    REQUIRE(sendTexts(client, {"in the clear"}));

    // the server reports the mismatch and receives nothing
    std::vector<SocketEvent> events;
    REQUIRE(waitForEvent(serverMonitor, events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL));
    REQUIRE(events.at(getEventIndex(events, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL)).value
            == static_cast<uint32_t>(ZMQ_PROTOCOL_ERROR_ZMTP_MECHANISM_MISMATCH));
    zmq::message_t frame;
    REQUIRE_FALSE(server.recv(frame, zmq::recv_flags::dontwait).has_value());

    // stop the monitor before its reader closes
    REQUIRE(stopMonitor(server));
}
