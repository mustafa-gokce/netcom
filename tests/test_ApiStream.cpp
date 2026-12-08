#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

namespace {

/*
 * One message of a STREAM socket: the routing id frame of the peer and the frame with its bytes.
 */
struct StreamMessage
{
    std::string routingId;      // routing id of the peer, the first frame
    std::string payload;        // bytes of the peer, empty for a connect or disconnect notification
    bool routingIdMore = false; // more flag of the routing id frame
    bool payloadMore = false;   // more flag of the payload frame
};

} // namespace

class TestApiStream
{
public:
    /*
     * ZeroMQ stream API test fixture.
     */
    TestApiStream()
    {
        // initialize context
        this->context.reset(new zmq::context_t(Settings::IO_THREAD_COUNT));
    }
    ~TestApiStream()
    {
        // close context
        this->context.reset(nullptr);
    }

    /*
     * Open a socket that drops its unsent messages at once on close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const zmq::socket_type socketType) const
    {
        // open the socket
        zmq::socket_t socket(*this->context, socketType);

        // never wait for unsent messages on close
        socket.set(zmq::sockopt::linger, 0);

        // expose the socket
        return socket;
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
     * Get a bound STREAM socket and its endpoint, with the connect and disconnect notifications on.
     */
    [[nodiscard]] zmq::socket_t openServer(std::string &endpoint) const
    {
        // open and bind the server
        zmq::socket_t server = this->openSocket(zmq::socket_type::stream);
        endpoint = bindWildcard(server);

        // expose the server
        return server;
    }

    /*
     * Try to take the next message of a STREAM socket, a routing id frame and a payload frame.
     * Get false when no message waits.
     */
    [[nodiscard]] static bool tryReceiveMessage(zmq::socket_t &socket, StreamMessage &streamMessage)
    {
        // read the routing id frame
        zmq::message_t routingIdFrame;
        const zmq::recv_result_t routingIdResult = socket.recv(routingIdFrame,
                                                               zmq::recv_flags::dontwait);
        if (!routingIdResult.has_value()) {
            return false;
        }

        // read the payload frame, it follows the routing id frame at once
        zmq::message_t payloadFrame;
        const zmq::recv_result_t payloadResult = socket.recv(payloadFrame, zmq::recv_flags::none);
        if (!payloadResult.has_value()) {
            return false;
        }

        // keep the frames
        streamMessage.routingId = routingIdFrame.to_string();
        streamMessage.payload = payloadFrame.to_string();
        streamMessage.routingIdMore = routingIdFrame.more();
        streamMessage.payloadMore = payloadFrame.more();
        return true;
    }

    /*
     * Wait for the next message of a STREAM socket.
     * Get false when no message arrives in time.
     */
    [[nodiscard]] static bool receiveMessage(zmq::socket_t &socket, StreamMessage &streamMessage)
    {
        // wait for the message
        return TestSupport::waitFor(
            [&socket, &streamMessage]() { return tryReceiveMessage(socket, streamMessage); });
    }

    /*
     * Wait for the next message of a STREAM socket while the thread also serves another socket.
     * A socket handles the commands of its I/O thread only when its thread calls it.
     * A close that the served socket asked for reaches the wire only after that.
     * Get false when no message arrives in time.
     */
    [[nodiscard]] static bool receiveMessageServing(zmq::socket_t &socket,
                                                    zmq::socket_t &servedSocket,
                                                    StreamMessage &streamMessage)
    {
        // wait for the message
        return TestSupport::waitFor([&socket, &servedSocket, &streamMessage]() {
            // read the events of the other socket, which makes it handle its commands
            if (servedSocket.get(zmq::sockopt::events) < 0) {
                return false;
            }

            // try to take the message
            return tryReceiveMessage(socket, streamMessage);
        });
    }

    /*
     * Send bytes to a peer of a STREAM socket as the routing id frame and the payload frame.
     * An empty payload closes the connection.
     */
    [[nodiscard]] static bool sendMessage(zmq::socket_t &socket,
                                          const std::string &routingId,
                                          const std::string &payload)
    {
        // send the routing id frame
        const zmq::send_result_t routingIdResult = socket.send(zmq::buffer(routingId),
                                                               zmq::send_flags::sndmore);
        if (!routingIdResult.has_value()) {
            return false;
        }

        // send the payload frame
        const zmq::send_result_t payloadResult = socket.send(zmq::buffer(payload),
                                                             zmq::send_flags::none);
        return payloadResult.has_value();
    }

    /*
     * Connect a client STREAM socket and take the connect notification of both sockets.
     * Get the routing ids of the client at the server and of the server at the client.
     */
    [[nodiscard]] bool connectPair(zmq::socket_t &server,
                                   zmq::socket_t &client,
                                   const std::string &endpoint,
                                   std::string &clientRoutingId,
                                   std::string &serverRoutingId) const
    {
        // connect the client
        client.connect(endpoint);

        // take the connect notification of the server
        StreamMessage serverNotification;
        if (!receiveMessage(server, serverNotification) || !serverNotification.payload.empty()) {
            return false;
        }

        // take the connect notification of the client
        StreamMessage clientNotification;
        if (!receiveMessage(client, clientNotification) || !clientNotification.payload.empty()) {
            return false;
        }

        // expose the routing ids
        clientRoutingId = serverNotification.routingId;
        serverRoutingId = clientNotification.routingId;
        return true;
    }

    // delete copy and move operators
    TestApiStream(const TestApiStream &other) = delete;
    TestApiStream &operator=(const TestApiStream &other) = delete;
    TestApiStream(TestApiStream &&other) noexcept = delete;
    TestApiStream &operator=(TestApiStream &&other) noexcept = delete;

protected:
    std::unique_ptr<zmq::context_t> context; // context of every socket of a test
};

TEST_CASE_METHOD(TestApiStream,
                 "A STREAM socket reports its type and refuses a read of the notify option",
                 "[ApiStream][testType]")
{
    // open a STREAM socket
    zmq::socket_t socket = openSocket(zmq::socket_type::stream);

    // check the socket type
    REQUIRE(socket.get(zmq::sockopt::type) == ZMQ_STREAM);
    REQUIRE(socket.get(zmq::sockopt::socket_type) == zmq::socket_type::stream);

    // switch the notifications off and on again
    socket.set(zmq::sockopt::stream_notify, false);
    socket.set(zmq::sockopt::stream_notify, true);

    // the notify option can be set but not read
    int notify = 0;
    size_t notifySize = sizeof(notify);
    REQUIRE(zmq_getsockopt(socket.handle(), ZMQ_STREAM_NOTIFY, &notify, &notifySize) == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestApiStream,
                 "A connect is announced to both sockets with an empty frame after the routing id",
                 "[ApiStream][testConnectNotification]")
{
    // bind the server and connect the client
    std::string endpoint;
    zmq::socket_t server = openServer(endpoint);
    zmq::socket_t client = openSocket(zmq::socket_type::stream);
    client.connect(endpoint);

    // wait for the notification of the server
    StreamMessage serverNotification;
    REQUIRE(receiveMessage(server, serverNotification));

    // check the notification of the server
    CAPTURE(serverNotification.routingId.size());
    REQUIRE_FALSE(serverNotification.routingId.empty());
    REQUIRE(serverNotification.payload.empty());
    REQUIRE(serverNotification.routingIdMore);
    REQUIRE_FALSE(serverNotification.payloadMore);

    // wait for the notification of the client
    StreamMessage clientNotification;
    REQUIRE(receiveMessage(client, clientNotification));

    // check the notification of the client
    REQUIRE_FALSE(clientNotification.routingId.empty());
    REQUIRE(clientNotification.payload.empty());

    // a generated routing id has five bytes: a zero byte, the range that libzmq keeps for itself, and a counter
    static constexpr size_t generatedRoutingIdSize = 5;
    REQUIRE(serverNotification.routingId.size() == generatedRoutingIdSize);
    REQUIRE(serverNotification.routingId.front() == '\0');
    REQUIRE(clientNotification.routingId.size() == generatedRoutingIdSize);
    REQUIRE(clientNotification.routingId.front() == '\0');
}

TEST_CASE_METHOD(TestApiStream,
                 "Raw bytes cross a STREAM pair in both directions",
                 "[ApiStream][testRawBytes]")
{
    // connect a client to a server
    std::string endpoint;
    zmq::socket_t server = openServer(endpoint);
    zmq::socket_t client = openSocket(zmq::socket_type::stream);
    std::string clientRoutingId;
    std::string serverRoutingId;
    REQUIRE(connectPair(server, client, endpoint, clientRoutingId, serverRoutingId));

    // send bytes from the client to the server
    REQUIRE(sendMessage(client, serverRoutingId, "ping"));

    // check the bytes at the server
    StreamMessage serverMessage;
    REQUIRE(receiveMessage(server, serverMessage));
    REQUIRE(serverMessage.routingId == clientRoutingId);
    REQUIRE(serverMessage.payload == "ping");
    REQUIRE(serverMessage.routingIdMore);
    REQUIRE_FALSE(serverMessage.payloadMore);

    // answer with bytes from the server to the same peer
    REQUIRE(sendMessage(server, serverMessage.routingId, "pong"));

    // check the bytes at the client
    StreamMessage clientMessage;
    REQUIRE(receiveMessage(client, clientMessage));
    REQUIRE(clientMessage.routingId == serverRoutingId);
    REQUIRE(clientMessage.payload == "pong");
}

TEST_CASE_METHOD(TestApiStream,
                 "An HTTP request is answered and the connection closed by the server",
                 "[ApiStream][testHttpReply]")
{
    // connect a web client to a web server
    std::string endpoint;
    zmq::socket_t server = openServer(endpoint);
    zmq::socket_t client = openSocket(zmq::socket_type::stream);
    std::string clientRoutingId;
    std::string serverRoutingId;
    REQUIRE(connectPair(server, client, endpoint, clientRoutingId, serverRoutingId));

    // send the request line and the empty line that ends the header
    REQUIRE(sendMessage(client, serverRoutingId, "GET / HTTP/1.0\r\n\r\n"));

    // check the request line at the server
    const std::string requestLine = "GET / HTTP/1.0";
    StreamMessage request;
    REQUIRE(receiveMessage(server, request));
    REQUIRE(request.payload.compare(0, requestLine.size(), requestLine) == 0);

    // answer with a reply that has a body of two bytes
    const std::string reply
        = "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 2\r\n\r\nok";
    REQUIRE(sendMessage(server, request.routingId, reply));

    // check the reply at the client
    StreamMessage clientReply;
    REQUIRE(receiveMessage(client, clientReply));
    REQUIRE(clientReply.payload == reply);

    // close the connection from the server side with an empty payload
    REQUIRE(sendMessage(server, request.routingId, ""));

    // the client learns about the close from an empty frame
    StreamMessage closeNotification;
    REQUIRE(receiveMessageServing(client, server, closeNotification));
    REQUIRE(closeNotification.routingId == serverRoutingId);
    REQUIRE(closeNotification.payload.empty());
}

TEST_CASE_METHOD(TestApiStream,
                 "A disconnect of the client is announced to the server with an empty frame",
                 "[ApiStream][testDisconnectNotification]")
{
    // connect a client to a server
    std::string endpoint;
    zmq::socket_t server = openServer(endpoint);
    zmq::socket_t client = openSocket(zmq::socket_type::stream);
    std::string clientRoutingId;
    std::string serverRoutingId;
    REQUIRE(connectPair(server, client, endpoint, clientRoutingId, serverRoutingId));

    // close the client
    client.close();

    // check the disconnect notification of the server
    StreamMessage notification;
    REQUIRE(receiveMessage(server, notification));
    REQUIRE(notification.routingId == clientRoutingId);
    REQUIRE(notification.payload.empty());
}

TEST_CASE_METHOD(TestApiStream,
                 "A reconnect of the same client gets a new routing id",
                 "[ApiStream][testNewRoutingId]")
{
    // connect a first client
    std::string endpoint;
    zmq::socket_t server = openServer(endpoint);
    zmq::socket_t firstClient = openSocket(zmq::socket_type::stream);
    std::string firstRoutingId;
    std::string serverRoutingId;
    REQUIRE(connectPair(server, firstClient, endpoint, firstRoutingId, serverRoutingId));

    // close it and take its disconnect notification
    firstClient.close();
    StreamMessage disconnectNotification;
    REQUIRE(receiveMessage(server, disconnectNotification));
    REQUIRE(disconnectNotification.routingId == firstRoutingId);

    // connect a second client
    zmq::socket_t secondClient = openSocket(zmq::socket_type::stream);
    std::string secondRoutingId;
    REQUIRE(connectPair(server, secondClient, endpoint, secondRoutingId, serverRoutingId));

    // a connection that comes later is a new peer
    REQUIRE_FALSE(secondRoutingId == firstRoutingId);

    // sending to the old routing id fails because the peer is gone
    REQUIRE(zmq_send(server.handle(), firstRoutingId.data(), firstRoutingId.size(), ZMQ_SNDMORE)
            == -1);
    REQUIRE(zmq_errno() == EHOSTUNREACH);
}

TEST_CASE_METHOD(TestApiStream,
                 "Two clients are told apart by their routing ids and answered one by one",
                 "[ApiStream][testTwoClients]")
{
    // connect two clients to a server
    std::string endpoint;
    zmq::socket_t server = openServer(endpoint);
    zmq::socket_t firstClient = openSocket(zmq::socket_type::stream);
    zmq::socket_t secondClient = openSocket(zmq::socket_type::stream);
    std::string firstRoutingId;
    std::string secondRoutingId;
    std::string firstServerRoutingId;
    std::string secondServerRoutingId;
    REQUIRE(connectPair(server, firstClient, endpoint, firstRoutingId, firstServerRoutingId));
    REQUIRE(connectPair(server, secondClient, endpoint, secondRoutingId, secondServerRoutingId));
    REQUIRE_FALSE(firstRoutingId == secondRoutingId);

    // send different bytes from both clients
    REQUIRE(sendMessage(firstClient, firstServerRoutingId, "first"));
    REQUIRE(sendMessage(secondClient, secondServerRoutingId, "second"));

    // take both messages and answer every client with its own name
    static constexpr size_t clientCount = 2;
    for (size_t clientIndex = 0; clientIndex < clientCount; ++clientIndex) {
        StreamMessage request;
        REQUIRE(receiveMessage(server, request));
        const std::string expectedName = request.routingId == firstRoutingId ? "first" : "second";
        REQUIRE(request.payload == expectedName);
        REQUIRE(sendMessage(server, request.routingId, "hello " + request.payload));
    }

    // check that every client got its own answer
    StreamMessage firstAnswer;
    REQUIRE(receiveMessage(firstClient, firstAnswer));
    REQUIRE(firstAnswer.payload == "hello first");
    StreamMessage secondAnswer;
    REQUIRE(receiveMessage(secondClient, secondAnswer));
    REQUIRE(secondAnswer.payload == "hello second");
}

TEST_CASE_METHOD(TestApiStream,
                 "Sending to a routing id that names no peer fails with an unreachable host",
                 "[ApiStream][testUnknownRoutingId]")
{
    // open a server without any client
    std::string endpoint;
    zmq::socket_t server = openServer(endpoint);

    // send to a peer that does not exist
    const std::string unknownRoutingId = "nobody";
    const int result = zmq_send(server.handle(),
                                unknownRoutingId.data(),
                                unknownRoutingId.size(),
                                ZMQ_SNDMORE);

    // check the error
    REQUIRE(result == -1);
    REQUIRE(zmq_errno() == EHOSTUNREACH);
}

TEST_CASE_METHOD(TestApiStream,
                 "A connect routing id names the server before the first frame arrives",
                 "[ApiStream][testConnectRoutingId]")
{
    // name the server before the connect
    std::string endpoint;
    zmq::socket_t server = openServer(endpoint);
    zmq::socket_t client = openSocket(zmq::socket_type::stream);
    const std::string serverName = "web-server";
    client.set(zmq::sockopt::connect_routing_id, serverName);
    client.connect(endpoint);

    // the notification of the client carries the chosen name
    StreamMessage clientNotification;
    REQUIRE(receiveMessage(client, clientNotification));
    REQUIRE(clientNotification.routingId == serverName);
    REQUIRE(clientNotification.payload.empty());

    // the server sees its own notification
    StreamMessage serverNotification;
    REQUIRE(receiveMessage(server, serverNotification));
    REQUIRE(serverNotification.payload.empty());

    // the client can send with the chosen name
    REQUIRE(sendMessage(client, serverName, "named"));
    StreamMessage message;
    REQUIRE(receiveMessage(server, message));
    REQUIRE(message.routingId == serverNotification.routingId);
    REQUIRE(message.payload == "named");
}

TEST_CASE_METHOD(TestApiStream,
                 "Without notifications the first frame of a peer is its first bytes",
                 "[ApiStream][testNotifyOff]")
{
    // switch the notifications off on both sides and name the server
    zmq::socket_t server = openSocket(zmq::socket_type::stream);
    server.set(zmq::sockopt::stream_notify, false);
    const std::string endpoint = bindWildcard(server);
    zmq::socket_t client = openSocket(zmq::socket_type::stream);
    client.set(zmq::sockopt::stream_notify, false);
    const std::string serverName = "quiet-server";
    client.set(zmq::sockopt::connect_routing_id, serverName);
    client.connect(endpoint);

    // send bytes as the first thing on the connection
    REQUIRE(sendMessage(client, serverName, "first bytes"));

    // the first message of the server holds those bytes, not a notification
    StreamMessage message;
    REQUIRE(receiveMessage(server, message));
    REQUIRE(message.payload == "first bytes");

    // the server answers the peer that it learned from the bytes
    REQUIRE(sendMessage(server, message.routingId, "first answer"));
    StreamMessage answer;
    REQUIRE(receiveMessage(client, answer));
    REQUIRE(answer.routingId == serverName);
    REQUIRE(answer.payload == "first answer");
}

TEST_CASE_METHOD(TestApiStream,
                 "A large payload arrives in chunks that join to the original bytes",
                 "[ApiStream][testLargePayload]")
{
    // connect a client to a server
    std::string endpoint;
    zmq::socket_t server = openServer(endpoint);
    zmq::socket_t client = openSocket(zmq::socket_type::stream);
    std::string clientRoutingId;
    std::string serverRoutingId;
    REQUIRE(connectPair(server, client, endpoint, clientRoutingId, serverRoutingId));

    // build a payload of 200000 bytes with the letters of the alphabet over and over
    static constexpr size_t payloadSize = 200000;
    static constexpr size_t letterCount = 26;
    std::string payload;
    for (size_t index = 0; index < payloadSize; ++index) {
        payload.push_back(static_cast<char>('a' + index % letterCount));
    }

    // send it in one message
    REQUIRE(sendMessage(server, clientRoutingId, payload));

    // collect chunks until all bytes arrived
    std::string received;
    size_t chunkCount = 0;
    while (received.size() < payloadSize) {
        StreamMessage chunk;
        REQUIRE(receiveMessage(client, chunk));
        REQUIRE(chunk.routingId == serverRoutingId);
        REQUIRE_FALSE(chunk.payload.empty());
        received += chunk.payload;
        ++chunkCount;
    }

    // check the joined bytes, a TCP stream has no message borders
    CAPTURE(chunkCount);
    REQUIRE(chunkCount >= static_cast<size_t>(1));
    REQUIRE(received == payload);
}

TEST_CASE_METHOD(TestApiStream,
                 "A ZeroMQ peer shows its ZMTP greeting to a STREAM socket as raw bytes",
                 "[ApiStream][testZmtpGreeting]")
{
    // let a DEALER connect to a STREAM socket
    std::string endpoint;
    zmq::socket_t server = openServer(endpoint);
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    dealer.connect(endpoint);

    // take the connect notification
    StreamMessage notification;
    REQUIRE(receiveMessage(server, notification));
    REQUIRE(notification.payload.empty());

    // the first bytes are the ten byte signature of the ZMTP greeting, the rest waits for the peer
    static constexpr size_t signatureSize = 10;
    StreamMessage signature;
    REQUIRE(receiveMessage(server, signature));
    REQUIRE(signature.routingId == notification.routingId);
    REQUIRE(signature.payload.size() == signatureSize);
    REQUIRE(static_cast<uint8_t>(signature.payload.front()) == 0xFF);
    REQUIRE(static_cast<uint8_t>(signature.payload.back()) == 0x7F);
}
