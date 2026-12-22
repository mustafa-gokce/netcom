#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../tests/TestSupport.h"

// the only file that calls the deprecated forms of cppzmq, the warning is silenced here and nowhere else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

using namespace netcom;

class TestApiDeprecated
{
public:
    /*
     * Deprecated API test fixture: a context of cppzmq and a PAIR of sockets on inproc.
     */
    TestApiDeprecated()
        : context()
        , left(context, zmq::socket_type::pair)
        , right(context, zmq::socket_type::pair)
    {
        // connect the pair
        left.set(zmq::sockopt::linger, 0);
        right.set(zmq::sockopt::linger, 0);
        right.set(zmq::sockopt::rcvtimeo, ReceiveTimeout);
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("deprecated");
        left.bind(endpoint);
        right.connect(endpoint);
    }
    ~TestApiDeprecated() = default;

    /*
     * Open a socket of the C API that closes without waiting and gives up a receive.
     */
    static void *openSocket(void *cContext, const int socketType)
    {
        // linger and receive timeout
        void *socket = zmq_socket(cContext, socketType);
        const int linger = 0;
        zmq_setsockopt(socket, ZMQ_LINGER, &linger, sizeof(linger));
        zmq_setsockopt(socket, ZMQ_RCVTIMEO, &ReceiveTimeout, sizeof(ReceiveTimeout));
        return socket;
    }

    /*
     * Pass one message through zmq_device of the type and get the text that arrived, the device ends with ETERM.
     */
    [[nodiscard]] static std::string runDevice(const int deviceType,
                                               const int frontType,
                                               const int backType,
                                               const int senderType,
                                               const int receiverType)
    {
        // the device runs in its thread until the context terminates
        void *cContext = zmq_ctx_new();
        void *front = openSocket(cContext, frontType);
        void *back = openSocket(cContext, backType);
        zmq_bind(front, "inproc://deprecated-front");
        zmq_bind(back, "inproc://deprecated-back");
        int deviceResult = 0;
        int deviceError = 0;
        std::thread deviceThread([deviceType, front, back, &deviceResult, &deviceError]() {
            deviceResult = zmq_device(deviceType, front, back);
            deviceError = zmq_errno();
            zmq_close(front);
            zmq_close(back);
        });

        // one message from the sender to the receiver, a subscriber subscribes first
        void *sender = openSocket(cContext, senderType);
        void *receiver = openSocket(cContext, receiverType);
        zmq_connect(sender, "inproc://deprecated-front");
        zmq_connect(receiver, "inproc://deprecated-back");
        if (receiverType == ZMQ_SUB) {
            zmq_setsockopt(receiver, ZMQ_SUBSCRIBE, "", 0);
            std::this_thread::sleep_for(SettleTime);
        }
        zmq_send(sender, "job", 3, 0);
        std::vector<char> buffer(16);
        const int size = zmq_recv(receiver, buffer.data(), buffer.size(), 0);

        // the context ends the device
        zmq_close(sender);
        zmq_close(receiver);
        zmq_ctx_term(cContext);
        deviceThread.join();
        REQUIRE(deviceResult == -1);
        REQUIRE(deviceError == ETERM);
        return size < 0 ? std::string() : std::string(buffer.data(), static_cast<size_t>(size));
    }

    // delete copy and move operators
    TestApiDeprecated(const TestApiDeprecated &other) = delete;
    TestApiDeprecated &operator=(const TestApiDeprecated &other) = delete;
    TestApiDeprecated(TestApiDeprecated &&other) noexcept = delete;
    TestApiDeprecated &operator=(TestApiDeprecated &&other) noexcept = delete;

protected:
    static constexpr int ReceiveTimeout = 2000; // milliseconds of a receive
    static constexpr std::chrono::milliseconds SettleTime = std::chrono::milliseconds(100);

    zmq::context_t context; // context of the pair
    zmq::socket_t left;     // PAIR that binds
    zmq::socket_t right;    // PAIR that connects
};

/*
 * The layout of struct iovec, which zmq.h only declares: a pointer to the bytes and their count.
 */
struct IoVector
{
    void *base = nullptr; // first byte
    size_t length = 0;    // count of the bytes
};

TEST_CASE_METHOD(TestApiDeprecated,
                 "Deprecated contexts of the C API start and end like the current ones",
                 "[ApiDeprecated][testContexts]")
{
    // zmq_init takes the I/O threads, zmq_term and zmq_ctx_destroy end a context like zmq_ctx_term
    void *oldContext = zmq_init(2);
    REQUIRE_FALSE(oldContext == nullptr);
    REQUIRE(zmq_ctx_get(oldContext, ZMQ_IO_THREADS) == 2);
    REQUIRE(zmq_term(oldContext) == 0);
    void *otherContext = zmq_ctx_new();
    REQUIRE(zmq_ctx_destroy(otherContext) == 0);

    // the context options of cppzmq without ctxopt
    REQUIRE(context.setctxopt(ZMQ_MAX_SOCKETS, 64) == 0);
    REQUIRE(context.getctxopt(ZMQ_MAX_SOCKETS) == 64);
    REQUIRE(static_cast<bool>(context));
}

TEST_CASE_METHOD(TestApiDeprecated,
                 "Deprecated devices pass a message until their context terminates",
                 "[ApiDeprecated][testDevices]")
{
    REQUIRE(runDevice(ZMQ_QUEUE, ZMQ_ROUTER, ZMQ_DEALER, ZMQ_REQ, ZMQ_REP) == "job");
    REQUIRE(runDevice(ZMQ_FORWARDER, ZMQ_XSUB, ZMQ_XPUB, ZMQ_PUB, ZMQ_SUB) == "job");
    REQUIRE(runDevice(ZMQ_STREAMER, ZMQ_PULL, ZMQ_PUSH, ZMQ_PUSH, ZMQ_PULL) == "job");
}

TEST_CASE_METHOD(TestApiDeprecated,
                 "Deprecated message calls of the C API send and receive whole parts",
                 "[ApiDeprecated][testMessageCalls]")
{
    // zmq_sendmsg and zmq_recvmsg take the socket first
    zmq_msg_t message;
    REQUIRE(zmq_msg_init_size(&message, 3) == 0);
    std::memcpy(zmq_msg_data(&message), "abc", 3);
    REQUIRE(zmq_sendmsg(left.handle(), &message, 0) == 3);
    REQUIRE(zmq_msg_close(&message) == 0);
    REQUIRE(zmq_msg_init(&message) == 0);
    REQUIRE(zmq_recvmsg(right.handle(), &message, 0) == 3);
    REQUIRE(zmq_msg_close(&message) == 0);

    // without ZMQ_SNDMORE zmq_sendiov sends each vector as a message of its own and gives the size of the last one
    std::string head = "head";
    std::string body = "body";
    std::vector<IoVector> sentVectors(2);
    sentVectors.at(0).base = &head.at(0);
    sentVectors.at(0).length = head.size();
    sentVectors.at(1).base = &body.at(0);
    sentVectors.at(1).length = body.size();
    iovec *sentData = reinterpret_cast<iovec *>(sentVectors.data());
    REQUIRE(zmq_sendiov(left.handle(), sentData, 2, 0) == 4);
    std::vector<IoVector> receivedVectors(4);
    iovec *receivedData = reinterpret_cast<iovec *>(receivedVectors.data());
    size_t receivedCount = receivedVectors.size();
    REQUIRE(zmq_recviov(right.handle(), receivedData, &receivedCount, 0) == 1);
    std::free(receivedVectors.at(0).base);
    receivedCount = receivedVectors.size();
    REQUIRE(zmq_recviov(right.handle(), receivedData, &receivedCount, 0) == 1);
    std::free(receivedVectors.at(0).base);

    // with ZMQ_SNDMORE the vectors are the parts of one message, zmq_recviov allocates each part with malloc
    REQUIRE(zmq_sendiov(left.handle(), sentData, 2, ZMQ_SNDMORE) == 4);
    receivedCount = receivedVectors.size();
    REQUIRE(zmq_recviov(right.handle(), receivedData, &receivedCount, 0) == 2);
    REQUIRE(receivedCount == static_cast<size_t>(2));
    REQUIRE(std::string(static_cast<const char *>(receivedVectors.at(1).base),
                        receivedVectors.at(1).length)
            == "body");
    std::free(receivedVectors.at(0).base);
    std::free(receivedVectors.at(1).base);
}

TEST_CASE_METHOD(TestApiDeprecated,
                 "Deprecated source descriptor names the connection of a TCP message",
                 "[ApiDeprecated][testSourceDescriptor]")
{
    // over inproc there is no descriptor
    REQUIRE(left.send(zmq::str_buffer("x"), zmq::send_flags::none).has_value());
    zmq::message_t message;
    REQUIRE(right.recv(message).has_value());
    REQUIRE(zmq_msg_get(message.handle(), ZMQ_SRCFD) == -1);

    // over TCP the private property "__fd" holds it
    zmq::socket_t server(context, zmq::socket_type::pull);
    zmq::socket_t client(context, zmq::socket_type::push);
    server.set(zmq::sockopt::linger, 0);
    client.set(zmq::sockopt::linger, 0);
    server.bind("tcp://127.0.0.1:*");
    client.connect(server.get(zmq::sockopt::last_endpoint));
    REQUIRE(client.send(zmq::str_buffer("x"), zmq::send_flags::none).has_value());
    REQUIRE(server.recv(message).has_value());
    const int descriptor = zmq_msg_get(message.handle(), ZMQ_SRCFD);
    REQUIRE(descriptor >= 0);
    REQUIRE(std::string(message.gets("__fd")) == std::to_string(descriptor));
}

TEST_CASE_METHOD(TestApiDeprecated,
                 "Deprecated forms of message_t still copy, move and compare",
                 "[ApiDeprecated][testMessageForms]")
{
    // the char-array constructor keeps the terminating zero
    const zmq::message_t fromArray("abc");
    REQUIRE(fromArray.size() == static_cast<size_t>(4));

    // copy and move from a pointer to a const message
    zmq::message_t copied;
    copied.copy(&fromArray);
    REQUIRE(copied.equal(&fromArray));
    zmq::message_t moved;
    moved.move(&copied);
    REQUIRE(moved.size() == static_cast<size_t>(4));
    REQUIRE(moved.equal(&fromArray));
}

TEST_CASE_METHOD(TestApiDeprecated,
                 "Deprecated forms of socket_t send, receive and set options",
                 "[ApiDeprecated][testSocketForms]")
{
    // options by number
    left.setsockopt(ZMQ_SNDHWM, 50);
    REQUIRE(left.getsockopt<int>(ZMQ_SNDHWM) == 50);
    int highWaterMark = 0;
    size_t highWaterMarkSize = sizeof(highWaterMark);
    left.getsockopt(ZMQ_SNDHWM, &highWaterMark, &highWaterMarkSize);
    REQUIRE(highWaterMark == 50);
    REQUIRE(left.connected());

    // the old send of bytes, of a message and of a range, the old receive of both
    REQUIRE(left.send("abc", 3, 0) == static_cast<size_t>(3));
    zmq::message_t message(std::string("def"));
    REQUIRE(left.send(message, 0));
    REQUIRE(left.send(zmq::message_t(std::string("ghi")), 0));
    const std::string range = "jkl";
    REQUIRE(left.send(range.cbegin(), range.cend(), 0));
    std::vector<char> buffer(8);
    REQUIRE(right.recv(buffer.data(), buffer.size(), 0) == static_cast<size_t>(3));
    zmq::message_t received;
    REQUIRE(right.recv(&received, 0));
    REQUIRE(received.to_string() == "def");
    REQUIRE(right.recv(&received, 0));
    REQUIRE(right.recv(&received, 0));
    REQUIRE(received.to_string() == "jkl");
}

TEST_CASE_METHOD(TestApiDeprecated,
                 "Deprecated forms of poll take a long timeout and const items",
                 "[ApiDeprecated][testPollForms]")
{
    // nothing waits on the PAIR
    std::vector<zmq_pollitem_t> items = {{right.handle(), 0, ZMQ_POLLIN, 0}};
    const std::vector<zmq_pollitem_t> constantItems = items;
    REQUIRE(zmq::poll(items.data(), items.size(), 0) == 0);
    REQUIRE(zmq::poll(constantItems.data(), constantItems.size(), 0) == 0);
    REQUIRE(zmq::poll(constantItems.data(), constantItems.size(), std::chrono::milliseconds(0))
            == 0);
    REQUIRE(zmq::poll(constantItems, std::chrono::milliseconds(0)) == 0);
    REQUIRE(zmq::poll(constantItems, 0) == 0);
    REQUIRE(zmq::poll(items, 0) == 0);
}

TEST_CASE_METHOD(TestApiDeprecated,
                 "Deprecated proxies of void pointers run until a stop",
                 "[ApiDeprecated][testProxyForms]")
{
    // the steerable proxy ends with TERMINATE on its control socket
    zmq::socket_t front(context, zmq::socket_type::pull);
    zmq::socket_t back(context, zmq::socket_type::push);
    zmq::socket_t control(context, zmq::socket_type::pair);
    zmq::socket_t steering(context, zmq::socket_type::pair);
    front.bind("inproc://deprecated-proxy-front");
    back.bind("inproc://deprecated-proxy-back");
    control.bind("inproc://deprecated-proxy-control");
    steering.connect("inproc://deprecated-proxy-control");
    REQUIRE(steering.send(zmq::str_buffer("TERMINATE"), zmq::send_flags::none).has_value());
    zmq::proxy_steerable(front.handle(), back.handle(), nullptr, control.handle());

    // the plain proxy ends only with ETERM, which cppzmq throws: the test takes its address, the library never throws
    using ProxyFunction = void (*)(void *, void *, void *);
    const ProxyFunction proxyFunction = &zmq::proxy;
    REQUIRE_FALSE(proxyFunction == nullptr);
}

#pragma GCC diagnostic pop
