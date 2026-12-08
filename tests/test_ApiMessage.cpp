#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;
using namespace zmq::literals;

class TestApiMessage
{
public:
    /*
     * ZeroMQ message API test fixture.
     */
    TestApiMessage()
    {
        // initialize context
        this->context.reset(new zmq::context_t());
    }
    ~TestApiMessage()
    {
        // close the sockets of the C API that a failed check left open
        std::for_each(this->socketHandles.cbegin(), this->socketHandles.cend(), [](void *socket) {
            zmq_close(socket);
        });

        // close context (every socket of a test is closed before)
        this->context.reset(nullptr);
    }

    /*
     * Open a socket of the type that drops unsent messages at close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const zmq::socket_type socketType)
    {
        // open the socket with a linger of zero
        zmq::socket_t socket(*this->context, socketType);
        socket.set(zmq::sockopt::linger, 0);

        // expose the socket
        return socket;
    }

    /*
     * Open a socket of the C API that drops unsent messages at close.
     * Get nullptr when the socket cannot be opened.
     */
    void *openRawSocket(const int socketType)
    {
        // open the socket
        void *socket = zmq_socket(this->context->handle(), socketType);
        if (socket == nullptr) {
            return nullptr;
        }

        // drop unsent messages at close
        const int linger = 0;
        if (zmq_setsockopt(socket, ZMQ_LINGER, &linger, sizeof(linger)) == -1) {
            zmq_close(socket);
            return nullptr;
        }

        // expose the socket and remember it for the destructor
        this->socketHandles.push_back(socket);
        return socket;
    }

    /*
     * Close a socket of the C API.
     * Get false when the socket does not close.
     */
    [[nodiscard]] bool closeRawSocket(void *socket)
    {
        // forget the socket first, the close frees the handle
        this->socketHandles.erase(std::remove(this->socketHandles.begin(),
                                              this->socketHandles.end(),
                                              socket),
                                  this->socketHandles.end());

        // close the socket
        return zmq_close(socket) == 0;
    }

    /*
     * Receive a message with a bounded wait.
     * Get false when no message arrives in time.
     */
    [[nodiscard]] static bool receiveMessage(zmq::socket_t &socket, zmq::message_t &message)
    {
        // try without blocking until a message arrives
        return TestSupport::waitFor([&socket, &message]() {
            const zmq::recv_result_t result = socket.recv(message, zmq::recv_flags::dontwait);
            return result.has_value();
        });
    }

    /*
     * Receive a message of the C API with a bounded wait.
     * Get false when no message arrives in time.
     */
    [[nodiscard]] static bool receiveRawMessage(void *socket, zmq_msg_t &message)
    {
        // try without blocking until a message arrives
        return TestSupport::waitFor(
            [socket, &message]() { return zmq_msg_recv(&message, socket, ZMQ_DONTWAIT) >= 0; });
    }

    /*
     * Get bytes that depend on their place, so a wrong copy shows.
     */
    [[nodiscard]] static std::vector<uint8_t> getPattern(const size_t size)
    {
        // fill with a counter that wraps before 256
        std::vector<uint8_t> pattern(size, 0);
        for (size_t index = 0; index < size; ++index) {
            pattern.at(index) = static_cast<uint8_t>(index % PatternPeriod);
        }

        // expose the bytes
        return pattern;
    }

    /*
     * Get the bytes of a message of cppzmq.
     */
    [[nodiscard]] static std::vector<uint8_t> getBytes(const zmq::message_t &message)
    {
        // copy the bytes out
        return std::vector<uint8_t>(message.data<uint8_t>(),
                                    message.data<uint8_t>() + message.size());
    }

    /*
     * Count a call of the free function of a zero-copy message in the counter that the hint points to.
     */
    static void freeBuffer([[maybe_unused]] void *data, void *hint)
    {
        // skip without a counter
        if (hint == nullptr) {
            return;
        }

        // count one call
        static_cast<std::atomic<int> *>(hint)->fetch_add(1);
    }

    // delete copy and move operators
    TestApiMessage(const TestApiMessage &other) = delete;
    TestApiMessage &operator=(const TestApiMessage &other) = delete;
    TestApiMessage(TestApiMessage &&other) noexcept = delete;
    TestApiMessage &operator=(TestApiMessage &&other) noexcept = delete;

protected:
    static constexpr size_t SmallMessageSize = 33;     // largest message inside the structure
    static constexpr size_t TextSize = 5;              // bytes of the text of the cases
    static constexpr size_t ShiftSize = 1;             // bytes that the buffers shift by
    static constexpr size_t BufferSize = 4;            // bytes of the small buffers of the cases
    static constexpr size_t MessageStructureSize = 64; // bytes of the message structure
    static constexpr size_t EndpointSize = 256;        // room for the text of an endpoint
    static constexpr size_t PatternPeriod = 251;       // prime below 256 at which the pattern wraps
    static constexpr int UnknownProperty = -1;         // message property that does not exist

protected:
    std::unique_ptr<zmq::context_t> context; // context of the sockets of the case
    std::vector<void *> socketHandles;       // open sockets of the C API
};

TEST_CASE_METHOD(TestApiMessage,
                 "Message of the C API starts empty, with a size or with a copy of data",
                 "[ApiMessage][testRawInit]")
{
    // an empty message has no bytes and no more flag
    zmq_msg_t emptyMessage;
    REQUIRE(zmq_msg_init(&emptyMessage) == 0);
    REQUIRE(zmq_msg_size(&emptyMessage) == static_cast<size_t>(0));
    REQUIRE(zmq_msg_more(&emptyMessage) == 0);
    REQUIRE(zmq_msg_get(&emptyMessage, ZMQ_MORE) == 0);
    REQUIRE(zmq_msg_close(&emptyMessage) == 0);

    // a message with a size has room for the bytes
    zmq_msg_t sizedMessage;
    REQUIRE(zmq_msg_init_size(&sizedMessage, TextSize) == 0);
    REQUIRE(zmq_msg_size(&sizedMessage) == TextSize);
    REQUIRE_FALSE(zmq_msg_data(&sizedMessage) == nullptr);
    std::memcpy(zmq_msg_data(&sizedMessage), "hello", TextSize);
    REQUIRE(std::memcmp(zmq_msg_data(&sizedMessage), "hello", TextSize) == 0);
    REQUIRE(zmq_msg_close(&sizedMessage) == 0);

    // a message of size zero is a valid message
    zmq_msg_t zeroMessage;
    REQUIRE(zmq_msg_init_size(&zeroMessage, 0) == 0);
    REQUIRE(zmq_msg_size(&zeroMessage) == static_cast<size_t>(0));
    REQUIRE(zmq_msg_close(&zeroMessage) == 0);

    // the structure of a message is 64 bytes
    REQUIRE(sizeof(zmq_msg_t) == MessageStructureSize);
}

TEST_CASE_METHOD(TestApiMessage,
                 "Message copy shares the bytes and message move empties the source",
                 "[ApiMessage][testRawCopyMove]")
{
    // create a message that is too large to live inside the structure
    const std::vector<uint8_t> pattern = getPattern(SmallMessageSize * 2);
    zmq_msg_t source;
    REQUIRE(zmq_msg_init_size(&source, pattern.size()) == 0);
    std::memcpy(zmq_msg_data(&source), pattern.data(), pattern.size());
    REQUIRE(zmq_msg_get(&source, ZMQ_SHARED) == 0);

    // copy: both messages hold the bytes and the large buffer is shared
    zmq_msg_t copy;
    REQUIRE(zmq_msg_init(&copy) == 0);
    REQUIRE(zmq_msg_copy(&copy, &source) == 0);
    REQUIRE(zmq_msg_size(&copy) == pattern.size());
    REQUIRE(zmq_msg_size(&source) == pattern.size());
    REQUIRE(std::memcmp(zmq_msg_data(&copy), pattern.data(), pattern.size()) == 0);
    REQUIRE(zmq_msg_get(&source, ZMQ_SHARED) == 1);
    REQUIRE(zmq_msg_get(&copy, ZMQ_SHARED) == 1);

    // closing the copy leaves the source intact
    REQUIRE(zmq_msg_close(&copy) == 0);
    REQUIRE(std::memcmp(zmq_msg_data(&source), pattern.data(), pattern.size()) == 0);

    // move: the destination takes the bytes and the source is empty
    zmq_msg_t destination;
    REQUIRE(zmq_msg_init(&destination) == 0);
    REQUIRE(zmq_msg_move(&destination, &source) == 0);
    REQUIRE(zmq_msg_size(&destination) == pattern.size());
    REQUIRE(zmq_msg_size(&source) == static_cast<size_t>(0));
    REQUIRE(std::memcmp(zmq_msg_data(&destination), pattern.data(), pattern.size()) == 0);
    REQUIRE(zmq_msg_close(&destination) == 0);
    REQUIRE(zmq_msg_close(&source) == 0);
}

TEST_CASE_METHOD(
    TestApiMessage,
    "Message property calls tell the more flag and refuse every property that is not known",
    "[ApiMessage][testRawProperties]")
{
    // a new message has no more flag, and an unknown property number fails with EINVAL
    zmq_msg_t message;
    REQUIRE(zmq_msg_init(&message) == 0);
    REQUIRE(zmq_msg_get(&message, ZMQ_MORE) == 0);
    REQUIRE(zmq_msg_get(&message, UnknownProperty) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // no property can be set on a message
    REQUIRE(zmq_msg_set(&message, ZMQ_MORE, 1) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // a metadata property that the message does not carry is a null pointer
    REQUIRE(zmq_msg_gets(&message, "Peer-Address") == nullptr);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_msg_close(&message) == 0);
}

TEST_CASE_METHOD(TestApiMessage,
                 "Message of the C API keeps its bytes and more flag, in-process without metadata",
                 "[ApiMessage][testRawSendReceive]")
{
    // connect two pair sockets over an in-process endpoint
    void *server = openRawSocket(ZMQ_PAIR);
    void *client = openRawSocket(ZMQ_PAIR);
    REQUIRE_FALSE(server == nullptr);
    REQUIRE_FALSE(client == nullptr);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("raw-send-receive");
    REQUIRE(zmq_bind(server, endpoint.c_str()) == 0);
    REQUIRE(zmq_connect(client, endpoint.c_str()) == 0);

    // send two frames, the send call returns the bytes and empties the message
    const std::vector<uint8_t> pattern = getPattern(TextSize);
    zmq_msg_t first;
    REQUIRE(zmq_msg_init_size(&first, pattern.size()) == 0);
    std::memcpy(zmq_msg_data(&first), pattern.data(), pattern.size());
    REQUIRE(zmq_msg_send(&first, client, ZMQ_SNDMORE) == static_cast<int>(pattern.size()));
    REQUIRE(zmq_msg_size(&first) == static_cast<size_t>(0));
    zmq_msg_t second;
    REQUIRE(zmq_msg_init_size(&second, ShiftSize) == 0);
    std::memcpy(zmq_msg_data(&second), pattern.data(), ShiftSize);
    REQUIRE(zmq_msg_send(&second, client, 0) == static_cast<int>(ShiftSize));
    REQUIRE(zmq_msg_close(&first) == 0);
    REQUIRE(zmq_msg_close(&second) == 0);

    // receive the first frame with its bytes and its more flag
    zmq_msg_t received;
    REQUIRE(zmq_msg_init(&received) == 0);
    REQUIRE(receiveRawMessage(server, received));
    REQUIRE(zmq_msg_size(&received) == pattern.size());
    REQUIRE(std::memcmp(zmq_msg_data(&received), pattern.data(), pattern.size()) == 0);
    REQUIRE(zmq_msg_more(&received) == 1);
    REQUIRE(zmq_msg_get(&received, ZMQ_MORE) == 1);

    // a message inside the process carries no metadata
    REQUIRE(zmq_msg_gets(&received, "Socket-Type") == nullptr);
    REQUIRE(zmq_errno() == EINVAL);

    // the second frame ends the message
    REQUIRE(receiveRawMessage(server, received));
    REQUIRE(zmq_msg_size(&received) == ShiftSize);
    REQUIRE(std::memcmp(zmq_msg_data(&received), pattern.data(), ShiftSize) == 0);
    REQUIRE(zmq_msg_more(&received) == 0);
    REQUIRE(zmq_msg_close(&received) == 0);

    // close the sockets
    REQUIRE(closeRawSocket(client));
    REQUIRE(closeRawSocket(server));
}

TEST_CASE_METHOD(TestApiMessage,
                 "Message over TCP carries the socket type and the address of its peer",
                 "[ApiMessage][testRawPeerAddress]")
{
    // connect a push socket to a pull socket over the loopback address
    void *puller = openRawSocket(ZMQ_PULL);
    void *pusher = openRawSocket(ZMQ_PUSH);
    REQUIRE_FALSE(puller == nullptr);
    REQUIRE_FALSE(pusher == nullptr);
    REQUIRE(zmq_bind(puller, TestSupport::getWildcardEndpoint().c_str()) == 0);
    std::vector<char> endpoint(EndpointSize, '\0');
    size_t endpointSize = endpoint.size();
    REQUIRE(zmq_getsockopt(puller, ZMQ_LAST_ENDPOINT, endpoint.data(), &endpointSize) == 0);
    REQUIRE(zmq_connect(pusher, endpoint.data()) == 0);
    REQUIRE(zmq_send(pusher, "x", 1, 0) == 1);

    // the receiver knows the socket type of the pusher
    zmq_msg_t message;
    REQUIRE(zmq_msg_init(&message) == 0);
    REQUIRE(receiveRawMessage(puller, message));
    const char *socketType = zmq_msg_gets(&message, "Socket-Type");
    REQUIRE_FALSE(socketType == nullptr);
    REQUIRE(std::string(socketType) == "PUSH");

    // the receiver knows the address of the pusher too, without the port
    const char *peerAddress = zmq_msg_gets(&message, "Peer-Address");
    REQUIRE_FALSE(peerAddress == nullptr);
    REQUIRE(std::string(peerAddress) == Settings::LOOPBACK_ADDRESS);

    // no user was authenticated
    REQUIRE(zmq_msg_gets(&message, "User-Id") == nullptr);
    REQUIRE(zmq_msg_close(&message) == 0);
    REQUIRE(closeRawSocket(pusher));
    REQUIRE(closeRawSocket(puller));
}

TEST_CASE_METHOD(TestApiMessage,
                 "Receive into a buffer returns the full size even when the buffer truncates",
                 "[ApiMessage][testRawBuffers]")
{
    // connect two pair sockets
    void *server = openRawSocket(ZMQ_PAIR);
    void *client = openRawSocket(ZMQ_PAIR);
    REQUIRE_FALSE(server == nullptr);
    REQUIRE_FALSE(client == nullptr);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("raw-buffers");
    REQUIRE(zmq_bind(server, endpoint.c_str()) == 0);
    REQUIRE(zmq_connect(client, endpoint.c_str()) == 0);

    // nothing waits yet, so a receive that must not block fails with EAGAIN
    std::vector<char> buffer(BufferSize, '\0');
    REQUIRE(zmq_recv(server, buffer.data(), buffer.size(), ZMQ_DONTWAIT) == -1);
    REQUIRE(zmq_errno() == EAGAIN);

    // send more bytes than the buffer holds
    const std::string text = "0123456789";
    REQUIRE(zmq_send(client, text.data(), text.size(), 0) == static_cast<int>(text.size()));
    int receivedSize = -1;
    REQUIRE(TestSupport::waitFor([server, &buffer, &receivedSize]() {
        receivedSize = zmq_recv(server, buffer.data(), buffer.size(), ZMQ_DONTWAIT);
        return receivedSize >= 0;
    }));

    // the call reports the size of the message and the buffer keeps the first bytes only
    REQUIRE(receivedSize == static_cast<int>(text.size()));
    REQUIRE(std::string(buffer.begin(), buffer.end()) == text.substr(0, BufferSize));

    // a send that cannot be queued without blocking fails with EAGAIN as well (no peer on a push socket)
    void *lonelyPusher = openRawSocket(ZMQ_PUSH);
    REQUIRE_FALSE(lonelyPusher == nullptr);
    REQUIRE(zmq_send(lonelyPusher, "x", 1, ZMQ_DONTWAIT) == -1);
    REQUIRE(zmq_errno() == EAGAIN);
    REQUIRE(closeRawSocket(lonelyPusher));
    REQUIRE(closeRawSocket(client));
    REQUIRE(closeRawSocket(server));
}

TEST_CASE_METHOD(TestApiMessage,
                 "Constant data goes out without a copy and without a free function",
                 "[ApiMessage][testRawSendConst]")
{
    // connect two pair sockets
    void *server = openRawSocket(ZMQ_PAIR);
    void *client = openRawSocket(ZMQ_PAIR);
    REQUIRE_FALSE(server == nullptr);
    REQUIRE_FALSE(client == nullptr);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("raw-send-const");
    REQUIRE(zmq_bind(server, endpoint.c_str()) == 0);
    REQUIRE(zmq_connect(client, endpoint.c_str()) == 0);

    // the data must outlive the message, so it has static storage
    static constexpr std::string_view constantText
        = "constant text that is longer than a small message holds";
    REQUIRE(zmq_send_const(client, constantText.data(), constantText.size(), 0)
            == static_cast<int>(constantText.size()));

    // the receiver gets the same bytes, and the sender still owns the constant
    zmq_msg_t message;
    REQUIRE(zmq_msg_init(&message) == 0);
    REQUIRE(receiveRawMessage(server, message));
    REQUIRE(zmq_msg_size(&message) == constantText.size());
    REQUIRE(zmq_msg_data(&message) == constantText.data());
    REQUIRE(zmq_msg_close(&message) == 0);
    REQUIRE(closeRawSocket(client));
    REQUIRE(closeRawSocket(server));
}

TEST_CASE_METHOD(TestApiMessage,
                 "Free function of a zero-copy message of the C API runs exactly once",
                 "[ApiMessage][testRawFreeFunction]")
{
    // wrap a buffer of the test, the free function counts its calls through the hint
    std::atomic<int> freeCount(0);
    std::vector<uint8_t> buffer = getPattern(SmallMessageSize * 2);
    zmq_msg_t unsentMessage;
    zmq_free_fn *freeFunction = &TestApiMessage::freeBuffer;
    REQUIRE(zmq_msg_init_data(&unsentMessage, buffer.data(), buffer.size(), freeFunction, &freeCount)
            == 0);
    REQUIRE(zmq_msg_data(&unsentMessage) == buffer.data());
    REQUIRE(zmq_msg_size(&unsentMessage) == buffer.size());

    // closing an unsent message calls the function once
    REQUIRE(freeCount.load() == 0);
    REQUIRE(zmq_msg_close(&unsentMessage) == 0);
    REQUIRE(freeCount.load() == 1);

    // a sent message hands the buffer to the receiver, so the sender may not touch it and the call waits
    void *server = openRawSocket(ZMQ_PAIR);
    void *client = openRawSocket(ZMQ_PAIR);
    REQUIRE_FALSE(server == nullptr);
    REQUIRE_FALSE(client == nullptr);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("raw-free-function");
    REQUIRE(zmq_bind(server, endpoint.c_str()) == 0);
    REQUIRE(zmq_connect(client, endpoint.c_str()) == 0);
    zmq_msg_t sentMessage;
    REQUIRE(zmq_msg_init_data(&sentMessage, buffer.data(), buffer.size(), freeFunction, &freeCount)
            == 0);
    REQUIRE(zmq_msg_send(&sentMessage, client, 0) == static_cast<int>(buffer.size()));
    REQUIRE(zmq_msg_close(&sentMessage) == 0);

    // an in-process receiver sees the very same bytes, the function has not run yet
    zmq_msg_t received;
    REQUIRE(zmq_msg_init(&received) == 0);
    REQUIRE(receiveRawMessage(server, received));
    REQUIRE(zmq_msg_data(&received) == buffer.data());
    REQUIRE(freeCount.load() == 1);

    // the last close of the message runs the function the second time and no more
    REQUIRE(zmq_msg_close(&received) == 0);
    REQUIRE(freeCount.load() == 2);
    REQUIRE(closeRawSocket(client));
    REQUIRE(closeRawSocket(server));
    REQUIRE(freeCount.load() == 2);
}

TEST_CASE_METHOD(TestApiMessage,
                 "Messages of every size around the small message limit cross a socket intact",
                 "[ApiMessage][testSizes]")
{
    // connect two pair sockets
    zmq::socket_t server = openSocket(zmq::socket_type::pair);
    zmq::socket_t client = openSocket(zmq::socket_type::pair);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("sizes");
    server.bind(endpoint);
    client.connect(endpoint);

    // send each size and compare the received bytes
    const std::vector<size_t> sizes = {0,
                                       1,
                                       SmallMessageSize - 1,
                                       SmallMessageSize,
                                       SmallMessageSize + 1,
                                       256,
                                       Settings::MaximumMessageSize};
    std::for_each(sizes.cbegin(), sizes.cend(), [&server, &client](const size_t size) {
        CAPTURE(size);
        const std::vector<uint8_t> pattern = getPattern(size);
        const zmq::send_result_t sendResult = client.send(zmq::message_t(pattern.data(), size),
                                                          zmq::send_flags::none);
        REQUIRE(sendResult.has_value());
        REQUIRE(sendResult.value() == size);
        zmq::message_t received;
        REQUIRE(receiveMessage(server, received));
        REQUIRE(received.size() == size);
        REQUIRE(received.empty() == (size == 0));
        REQUIRE(getBytes(received) == pattern);
    });
}

TEST_CASE_METHOD(TestApiMessage,
                 "Message of cppzmq is built from nothing, a size, bytes, text or a range",
                 "[ApiMessage][testConstructors]")
{
    // an empty message has no bytes
    const zmq::message_t emptyMessage;
    REQUIRE(emptyMessage.size() == static_cast<size_t>(0));
    REQUIRE(emptyMessage.empty());
    REQUIRE_FALSE(emptyMessage.more());

    // a message with a size has room for the bytes
    zmq::message_t sizedMessage(TextSize);
    REQUIRE(sizedMessage.size() == TextSize);
    REQUIRE_FALSE(sizedMessage.empty());
    REQUIRE_FALSE(sizedMessage.data() == nullptr);
    std::memcpy(sizedMessage.data(), "hello", TextSize);
    REQUIRE(sizedMessage.to_string() == "hello");

    // pointer and size copy the bytes, a change of the source does not reach the message
    std::string source = "hello";
    const zmq::message_t copiedMessage(source.data(), source.size());
    source.at(0) = 'j';
    REQUIRE(copiedMessage.to_string() == "hello");

    // a range copies the elements and the size counts bytes, not elements
    const std::vector<uint8_t> bytes = getPattern(TextSize);
    const zmq::message_t byteMessage(bytes.begin(), bytes.end());
    REQUIRE(byteMessage.size() == bytes.size());
    const std::vector<uint32_t> words = {1, 2, 3};
    const zmq::message_t wordMessage(words.begin(), words.end());
    REQUIRE(wordMessage.size() == words.size() * sizeof(uint32_t));
    REQUIRE(wordMessage.data<uint32_t>()[2] == static_cast<uint32_t>(3));

    // a whole container is a range too
    const zmq::message_t containerMessage(words);
    REQUIRE(containerMessage == wordMessage);

    // text becomes a message from a string and from a string view
    const std::string text = "from a string";
    const zmq::message_t stringMessage(text);
    REQUIRE(stringMessage.to_string() == text);
    const std::string_view view = "from a view";
    const zmq::message_t viewMessage(view);
    REQUIRE(viewMessage.to_string_view() == view);
    REQUIRE(viewMessage.to_string() == "from a view");
}

TEST_CASE_METHOD(TestApiMessage,
                 "Messages of cppzmq compare by their bytes and print for debugging",
                 "[ApiMessage][testCompare]")
{
    // equal bytes make equal messages, whatever way they were built
    const std::string sameText = "same";
    const zmq::message_t first(sameText);
    const zmq::message_t second(sameText.data(), sameText.size());
    const zmq::message_t third(std::string("other"));
    REQUIRE(first == second);
    REQUIRE_FALSE(first == third);
    const bool firstDiffersFromThird = first != third;
    const bool firstDiffersFromSecond = first != second;
    REQUIRE(firstDiffersFromThird);
    REQUIRE_FALSE(firstDiffersFromSecond);

    // empty messages are equal
    const zmq::message_t emptyFirst;
    const zmq::message_t emptySecond(static_cast<size_t>(0));
    REQUIRE(emptyFirst == emptySecond);

    // the dump names the size and shows readable bytes as text
    const std::string dump = first.str();
    REQUIRE_FALSE(dump.find("size 004") == std::string::npos);
    REQUIRE_FALSE(dump.find("same") == std::string::npos);

    // a binary message shows its bytes in hex
    const std::vector<uint8_t> binary = {0x00, 0xFF};
    REQUIRE_FALSE(zmq::message_t(binary.begin(), binary.end()).str().find("00FF")
                  == std::string::npos);
}

TEST_CASE_METHOD(TestApiMessage,
                 "Message of cppzmq rebuilds in place with the same forms as its constructors",
                 "[ApiMessage][testRebuild]")
{
    // start with a message that holds bytes
    zmq::message_t message(std::string("first"));

    // rebuild empties it
    message.rebuild();
    REQUIRE(message.empty());

    // rebuild with a size
    message.rebuild(TextSize);
    REQUIRE(message.size() == TextSize);

    // rebuild with bytes, with text
    const std::string secondText = "second";
    message.rebuild(secondText.data(), secondText.size());
    REQUIRE(message.to_string() == secondText);
    message.rebuild(std::string("third"));
    REQUIRE(message.to_string() == "third");

    // rebuild with a buffer and a free function, which runs when the message goes away
    std::atomic<int> freeCount(0);
    std::vector<uint8_t> buffer = getPattern(TextSize);
    message.rebuild(buffer.data(), buffer.size(), &TestApiMessage::freeBuffer, &freeCount);
    REQUIRE(message.data() == buffer.data());
    REQUIRE(freeCount.load() == 0);
    message.rebuild();
    REQUIRE(freeCount.load() == 1);
}

TEST_CASE_METHOD(TestApiMessage,
                 "Message of cppzmq moves, copies and swaps without a lost byte",
                 "[ApiMessage][testMoveCopySwap]")
{
    // a move assignment from a new message takes its bytes and drops the old ones
    const std::vector<uint8_t> pattern = getPattern(SmallMessageSize * 2);
    zmq::message_t target(std::string("target"));
    target = zmq::message_t(pattern.data(), pattern.size());
    REQUIRE(getBytes(target) == pattern);

    // move() takes the bytes and empties the source
    zmq::message_t destination;
    destination.move(target);
    REQUIRE(getBytes(destination) == pattern);
    REQUIRE(target.empty());

    // copy() shares the bytes, both sides stay valid
    zmq::message_t duplicate;
    duplicate.copy(destination);
    REQUIRE(getBytes(duplicate) == pattern);
    REQUIRE(getBytes(destination) == pattern);
    REQUIRE(destination.get(ZMQ_SHARED) == 1);

    // swap exchanges the content, as member and as function
    zmq::message_t left(std::string("left"));
    zmq::message_t right(std::string("right"));
    left.swap(right);
    REQUIRE(left.to_string() == "right");
    REQUIRE(right.to_string() == "left");
    swap(left, right);
    REQUIRE(left.to_string() == "left");
    REQUIRE(right.to_string() == "right");
}

TEST_CASE_METHOD(TestApiMessage,
                 "Zero-copy message of cppzmq hands its buffer to the receiver and frees it once",
                 "[ApiMessage][testZeroCopy]")
{
    // connect two pair sockets
    zmq::socket_t server = openSocket(zmq::socket_type::pair);
    zmq::socket_t client = openSocket(zmq::socket_type::pair);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("zero-copy");
    server.bind(endpoint);
    client.connect(endpoint);

    // wrap a buffer that stays alive until the free function ran
    std::atomic<int> freeCount(0);
    std::vector<uint8_t> buffer = getPattern(SmallMessageSize * 2);
    zmq::free_fn *freeFunction = &TestApiMessage::freeBuffer;
    zmq::message_t message(buffer.data(), buffer.size(), freeFunction, &freeCount);
    REQUIRE(message.data() == buffer.data());
    REQUIRE(client.send(message, zmq::send_flags::none).has_value());

    // the receiver reads the bytes in place and the free function waits for its close
    {
        zmq::message_t received;
        REQUIRE(receiveMessage(server, received));
        REQUIRE(received.data() == buffer.data());
        REQUIRE(freeCount.load() == 0);
    }

    // the sent message is empty, so its destructor does not free a second time
    REQUIRE(message.empty());
    REQUIRE(freeCount.load() == 1);
}

TEST_CASE_METHOD(TestApiMessage,
                 "Message of cppzmq reports its more flag, its properties and its metadata",
                 "[ApiMessage][testProperties]")
{
    // connect two pair sockets over TCP, the metadata exists only after a connection handshake
    zmq::socket_t server = openSocket(zmq::socket_type::pair);
    zmq::socket_t client = openSocket(zmq::socket_type::pair);
    server.bind(TestSupport::getWildcardEndpoint());
    client.connect(server.get(zmq::sockopt::last_endpoint));
    REQUIRE(client.send(zmq::message_t(std::string("head")), zmq::send_flags::sndmore).has_value());
    REQUIRE(client.send(zmq::message_t(std::string("tail")), zmq::send_flags::none).has_value());

    // the first frame has the more flag and the metadata of its sender
    zmq::message_t head;
    REQUIRE(receiveMessage(server, head));
    REQUIRE(head.more());
    REQUIRE(head.get(ZMQ_MORE) == 1);
    const char *socketType = head.gets("Socket-Type");
    REQUIRE_FALSE(socketType == nullptr);
    REQUIRE(std::string(socketType) == "PAIR");

    // the last frame has no more flag
    zmq::message_t tail;
    REQUIRE(receiveMessage(server, tail));
    REQUIRE_FALSE(tail.more());
    REQUIRE(tail.get(ZMQ_MORE) == 0);
}

TEST_CASE_METHOD(TestApiMessage,
                 "Send and receive of cppzmq return the size, or nothing when the call would block",
                 "[ApiMessage][testResults]")
{
    // connect two pair sockets
    zmq::socket_t server = openSocket(zmq::socket_type::pair);
    zmq::socket_t client = openSocket(zmq::socket_type::pair);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("results");
    server.bind(endpoint);
    client.connect(endpoint);

    // a receive that would block is an empty result and no error
    zmq::message_t message;
    const zmq::recv_result_t emptyResult = server.recv(message, zmq::recv_flags::dontwait);
    REQUIRE_FALSE(emptyResult.has_value());

    // a send returns the size of the message
    const zmq::send_result_t sendResult = client.send(zmq::message_t(std::string("12345")),
                                                      zmq::send_flags::none);
    REQUIRE(sendResult.has_value());
    REQUIRE(sendResult.value() == TextSize);

    // a receive returns the size of the message as well
    zmq::recv_result_t receiveResult;
    REQUIRE(TestSupport::waitFor([&server, &message, &receiveResult]() {
        receiveResult = server.recv(message, zmq::recv_flags::dontwait);
        return receiveResult.has_value();
    }));
    REQUIRE(receiveResult.value() == TextSize);
    REQUIRE(message.size() == TextSize);

    // a send that would block is an empty result: a push socket without a peer has no place to queue
    zmq::socket_t lonelyPusher = openSocket(zmq::socket_type::push);
    const zmq::send_result_t blockedResult = lonelyPusher.send(zmq::message_t(std::string("x")),
                                                               zmq::send_flags::dontwait);
    REQUIRE_FALSE(blockedResult.has_value());

    // the failing call did not take the message away from a message that is sent by lvalue
    zmq::message_t keptMessage(std::string("kept"));
    const zmq::send_result_t keptResult = lonelyPusher.send(keptMessage, zmq::send_flags::dontwait);
    REQUIRE_FALSE(keptResult.has_value());
    REQUIRE(keptMessage.to_string() == "kept");
}

TEST_CASE_METHOD(TestApiMessage,
                 "Flags of cppzmq combine like the flags of the C API",
                 "[ApiMessage][testFlags]")
{
    // the values are the ones of the header
    REQUIRE(static_cast<int>(zmq::send_flags::none) == 0);
    REQUIRE(static_cast<int>(zmq::send_flags::dontwait) == ZMQ_DONTWAIT);
    REQUIRE(static_cast<int>(zmq::send_flags::sndmore) == ZMQ_SNDMORE);
    REQUIRE(static_cast<int>(zmq::recv_flags::none) == 0);
    REQUIRE(static_cast<int>(zmq::recv_flags::dontwait) == ZMQ_DONTWAIT);

    // the bit operators work as on integers
    const zmq::send_flags both = zmq::send_flags::dontwait | zmq::send_flags::sndmore;
    REQUIRE(static_cast<int>(both) == (ZMQ_DONTWAIT | ZMQ_SNDMORE));
    REQUIRE((both & zmq::send_flags::sndmore) == zmq::send_flags::sndmore);
    REQUIRE((both ^ zmq::send_flags::dontwait) == zmq::send_flags::sndmore);
    REQUIRE((both & ~zmq::send_flags::dontwait) == zmq::send_flags::sndmore);
    REQUIRE((zmq::recv_flags::none | zmq::recv_flags::dontwait) == zmq::recv_flags::dontwait);
    REQUIRE((zmq::recv_flags::dontwait & zmq::recv_flags::none) == zmq::recv_flags::none);
    REQUIRE((zmq::recv_flags::dontwait ^ zmq::recv_flags::dontwait) == zmq::recv_flags::none);
    REQUIRE((~zmq::recv_flags::none & zmq::recv_flags::dontwait) == zmq::recv_flags::dontwait);

    // the group name limit of the draft sockets is a constant of the header
    REQUIRE(ZMQ_GROUP_MAX_LENGTH == 255);
}

TEST_CASE_METHOD(TestApiMessage,
                 "Buffers of cppzmq view bytes without owning them and shift without a copy",
                 "[ApiMessage][testBuffers]")
{
    // a const buffer views text, a mutable buffer views a vector
    const std::string text = "buffer";
    const zmq::const_buffer textBuffer = zmq::buffer(text);
    REQUIRE(textBuffer.size() == text.size());
    REQUIRE(textBuffer.data() == text.data());
    std::vector<uint8_t> bytes = getPattern(TextSize);
    const zmq::mutable_buffer byteBuffer = zmq::buffer(bytes);
    REQUIRE(byteBuffer.size() == bytes.size());
    REQUIRE(byteBuffer.data() == bytes.data());

    // arrays and pointers with a size work as well
    const std::array<uint16_t, 3> words = {1, 2, 3};
    REQUIRE(zmq::buffer(words).size() == sizeof(uint16_t) * words.size());
    REQUIRE(zmq::buffer(bytes.data(), BufferSize).size() == BufferSize);

    // the size argument can only shorten the view
    REQUIRE(zmq::buffer(textBuffer, BufferSize).size() == BufferSize);
    REQUIRE(zmq::buffer(textBuffer, text.size() * 2).size() == text.size());
    REQUIRE(zmq::buffer(byteBuffer, BufferSize).size() == BufferSize);

    // a const buffer can be made from a mutable one and shifts by an offset
    const zmq::const_buffer viewOfBytes(byteBuffer);
    REQUIRE(viewOfBytes.data() == byteBuffer.data());
    zmq::const_buffer shifted = textBuffer + ShiftSize;
    REQUIRE(shifted.size() == text.size() - ShiftSize);
    REQUIRE(static_cast<const char *>(shifted.data()) == text.data() + ShiftSize);
    shifted += text.size();
    REQUIRE(shifted.size() == static_cast<size_t>(0));
    zmq::mutable_buffer shiftedBytes = ShiftSize + byteBuffer;
    REQUIRE(shiftedBytes.size() == bytes.size() - ShiftSize);
    shiftedBytes += ShiftSize;
    REQUIRE(shiftedBytes.size() == bytes.size() - 2 * ShiftSize);

    // an empty buffer has no bytes
    const zmq::const_buffer emptyBuffer;
    REQUIRE(emptyBuffer.size() == static_cast<size_t>(0));
    REQUIRE(emptyBuffer.data() == nullptr);
    const zmq::mutable_buffer emptyMutableBuffer;
    REQUIRE(emptyMutableBuffer.data() == nullptr);
}

TEST_CASE_METHOD(TestApiMessage,
                 "String literals become buffers without their terminating zero",
                 "[ApiMessage][testLiteralBuffers]")
{
    // str_buffer takes an array and leaves the terminator out
    const zmq::const_buffer text = zmq::str_buffer("hello");
    REQUIRE(text.size() == TextSize);
    REQUIRE(std::memcmp(text.data(), "hello", TextSize) == 0);

    // the literal operator does the same for any character width
    static constexpr size_t characterCount = 2;
    const zmq::const_buffer literal = "hello"_zbuf;
    REQUIRE(literal.size() == TextSize);
    REQUIRE(std::memcmp(literal.data(), "hello", TextSize) == 0);
    REQUIRE((u"ab"_zbuf).size() == characterCount * sizeof(char16_t));
    REQUIRE((U"ab"_zbuf).size() == characterCount * sizeof(char32_t));
    REQUIRE((L"ab"_zbuf).size() == characterCount * sizeof(wchar_t));
}

TEST_CASE_METHOD(TestApiMessage,
                 "Buffers cross a socket and a short receive buffer reports the truncation",
                 "[ApiMessage][testBufferTruncation]")
{
    // connect two pair sockets
    zmq::socket_t server = openSocket(zmq::socket_type::pair);
    zmq::socket_t client = openSocket(zmq::socket_type::pair);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("buffer-truncation");
    server.bind(endpoint);
    client.connect(endpoint);

    // a receive that would block is an empty result
    std::vector<char> room(BufferSize, '\0');
    const zmq::recv_buffer_result_t emptyResult = server.recv(zmq::buffer(room),
                                                              zmq::recv_flags::dontwait);
    REQUIRE_FALSE(emptyResult.has_value());

    // send bytes from a buffer
    const std::string text = "0123456789";
    const zmq::send_result_t sendResult = client.send(zmq::buffer(text), zmq::send_flags::none);
    REQUIRE(sendResult.has_value());
    REQUIRE(sendResult.value() == text.size());

    // the short buffer holds the first bytes, the result tells how many bytes the message had
    zmq::recv_buffer_result_t result;
    REQUIRE(TestSupport::waitFor([&server, &room, &result]() {
        result = server.recv(zmq::buffer(room), zmq::recv_flags::dontwait);
        return result.has_value();
    }));
    const zmq::recv_buffer_size sizes = result.value();
    REQUIRE(sizes.size == BufferSize);
    REQUIRE(sizes.untruncated_size == text.size());
    REQUIRE(result.value().truncated());
    REQUIRE(std::string(room.begin(), room.end()) == text.substr(0, BufferSize));

    // a buffer that is large enough shows no truncation
    REQUIRE(client.send(zmq::buffer(text), zmq::send_flags::none).has_value());
    std::vector<char> largeRoom(text.size() * 2, '\0');
    zmq::recv_buffer_result_t largeResult;
    REQUIRE(TestSupport::waitFor([&server, &largeRoom, &largeResult]() {
        largeResult = server.recv(zmq::buffer(largeRoom), zmq::recv_flags::dontwait);
        return largeResult.has_value();
    }));
    REQUIRE(largeResult.value().size == text.size());
    REQUIRE_FALSE(largeResult.value().truncated());

    // a literal buffer goes out too
    REQUIRE(client.send(zmq::str_buffer("literal"), zmq::send_flags::none).value()
            == static_cast<size_t>(7));
    zmq::message_t literalMessage;
    REQUIRE(receiveMessage(server, literalMessage));
    REQUIRE(literalMessage.to_string() == "literal");
}

TEST_CASE_METHOD(TestApiMessage,
                 "Socket reference of cppzmq views a socket of cppzmq or a handle of the C API",
                 "[ApiMessage][testSocketReference]")
{
    // an empty reference has no handle
    const zmq::socket_ref emptyReference;
    REQUIRE_FALSE(static_cast<bool>(emptyReference));

    // a socket converts to a reference of the same handle
    zmq::socket_t server = openSocket(zmq::socket_type::pair);
    zmq::socket_t client = openSocket(zmq::socket_type::pair);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket-reference");
    server.bind(endpoint);
    client.connect(endpoint);
    zmq::socket_ref clientReference = client;
    REQUIRE(static_cast<bool>(clientReference));
    REQUIRE(clientReference.handle() == client.handle());

    // a raw handle is wrapped only on request, with the marker from_handle
    zmq::socket_ref serverReference(zmq::from_handle, server.handle());
    REQUIRE(serverReference.handle() == server.handle());

    // both ends work through the references
    REQUIRE(
        clientReference.send(zmq::message_t(std::string("via reference")), zmq::send_flags::none)
            .has_value());
    zmq::message_t message;
    REQUIRE(TestSupport::waitFor([&serverReference, &message]() {
        return serverReference.recv(message, zmq::recv_flags::dontwait).has_value();
    }));
    REQUIRE(message.to_string() == "via reference");
}

TEST_CASE_METHOD(TestApiMessage,
                 "Type aliases of cppzmq are the types of the C API",
                 "[ApiMessage][testAliases]")
{
    // the free function and the descriptor types are the ones of the header
    REQUIRE(std::is_same<zmq::free_fn, zmq_free_fn>::value);
    REQUIRE(std::is_same<zmq::fd_t, zmq_fd_t>::value);
    REQUIRE(std::is_same<zmq::sockopt::cppzmq_fd_t, zmq::fd_t>::value);

    // the results hold the byte count of the call
    REQUIRE(std::is_same<zmq::send_result_t, zmq::recv_result_t>::value);
    REQUIRE(std::is_same<zmq::recv_result_t::value_type, size_t>::value);
}
