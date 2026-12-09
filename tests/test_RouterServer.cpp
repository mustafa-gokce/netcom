#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/RouterServer.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/GenericWorker.h"
#include "../transport/include/Reactor.h"
#include "../transport/include/Socket.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Behavior of the mock server handler.
 */
enum class HandlerModeType : uint8_t {
    ECHO = 0,          // answer at once with the body of the request
    LATER = 1,         // answer later through sendResponse
    REFUSE = 2,        // refuse with the status of the test
    ANSWER_INSIDE = 3, // answer through sendResponse and return an empty response
};

struct HandledRequest
{
    std::vector<uint8_t> routingId; // routing id of the peer
    uint16_t messageType = 0;       // message type of the request
    uint64_t requestId = 0;         // request id of the request
    std::vector<uint8_t> body;      // body of the request
    std::string userId;             // user id of the peer
    std::thread::id threadId;       // thread that ran the handler
};

class MockServerHandler final : public ServerHandler::ServerHandler
{
public:
    /*
     * Mock server handler that records the requests and answers as the test decides.
     */
    explicit MockServerHandler(const Clock::Clock &clock)
        : ServerHandler::ServerHandler()
        , clock(clock)
        , routerServer(nullptr)
        , handlerModeType(HandlerModeType::ECHO)
        , refuseStatusType(Definitions::MessageStatusType::BUSY)
        , handledRequests()
    {}
    ~MockServerHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockServerHandler(const MockServerHandler &) = delete;
    MockServerHandler &operator=(const MockServerHandler &) = delete;

    // delete move constructor and move assignment operator
    MockServerHandler(MockServerHandler &&) = delete;
    MockServerHandler &operator=(MockServerHandler &&) = delete;

public:
    /*
     * Keep track of the request and answer it.
     */
    [[nodiscard]] Definitions::MessageStatusType onReceivedRequest(
        const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response) final
    {
        // keep track of the request
        HandledRequest handledRequest;
        handledRequest.routingId = peerRequest.routingId;
        handledRequest.messageType = peerRequest.envelope.getMessageType();
        handledRequest.requestId = peerRequest.envelope.getRequestId();
        handledRequest.body = peerRequest.envelope.getBody();
        handledRequest.userId = peerRequest.userId;
        handledRequest.threadId = std::this_thread::get_id();
        this->handledRequests.push_back(handledRequest);

        // refuse as the test wants
        if (this->handlerModeType == HandlerModeType::REFUSE) {
            return this->refuseStatusType;
        }

        // answer later
        if (this->handlerModeType == HandlerModeType::LATER) {
            return Definitions::MessageStatusType::DECODED;
        }

        // answer through sendResponse from inside the call
        const std::vector<uint8_t> responseBytes = getEchoBytes(peerRequest);
        if (this->handlerModeType == HandlerModeType::ANSWER_INSIDE) {
            [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
                = this->routerServer->sendResponse(peerRequest.routingId, responseBytes);
            return Definitions::MessageStatusType::DECODED;
        }

        // answer at once
        response = responseBytes;
        return Definitions::MessageStatusType::DECODED;
    }

    /*
     * Get the bytes of the echo of a request, one message type above it.
     */
    [[nodiscard]] std::vector<uint8_t> getEchoBytes(
        const netcom::ServerHandler::PeerRequest &peerRequest) const
    {
        // build the envelope of the echo
        const Envelope::Envelope envelope(static_cast<uint16_t>(
                                              peerRequest.envelope.getMessageType() + 1),
                                          peerRequest.envelope.getRequestId(),
                                          this->clock.getWallTime(),
                                          peerRequest.envelope.getBody());
        return envelope.getBytes();
    }

public:
    const Clock::Clock &clock;                       // reference for clock
    RouterServer::RouterServer *routerServer;        // server for the answers from inside the call
    HandlerModeType handlerModeType;                 // behavior of the handler
    Definitions::MessageStatusType refuseStatusType; // status of the refusals
    std::vector<HandledRequest> handledRequests;     // requests in their order
};

class MockZapWorker final : public GenericWorker::GenericWorker
{
public:
    /*
     * Mock ZAP handler in a thread: a raw REP socket on the ZAP endpoint that grants every connection a user id.
     * The real ZapHandler belongs to the security package, the test needs only the protocol.
     */
    explicit MockZapWorker(Context::Context &context, const Clock::Clock &clock)
        : GenericWorker::GenericWorker(context, clock, "zap")
        , lock()
        , requestCount(0)
        , deny(false)
        , userId("alice")
        , domain()
        , zapSocket(context, Definitions::SocketType::REP, "zap")
    {}
    ~MockZapWorker() final
    {
        // the thread uses the members of this class, so it must end before they are destroyed
        this->stop();
    }

    // delete copy constructor and copy assignment operator
    MockZapWorker(const MockZapWorker &) = delete;
    MockZapWorker &operator=(const MockZapWorker &) = delete;

    // delete move constructor and move assignment operator
    MockZapWorker(MockZapWorker &&) = delete;
    MockZapWorker &operator=(MockZapWorker &&) = delete;

public:
    /*
     * Answer a ZAP request with the user id or with a denial.
     */
    void onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                           std::vector<zmq::message_t> &frames) final
    {
        // request must hold the version, the request id, the domain, the address, the identity and the mechanism
        if (frames.size() < 6) {
            return;
        }

        // keep track of the request
        std::string answeredUserId;
        bool denied = false;
        {
            const std::lock_guard<std::mutex> locker(this->lock);
            this->domain = frames.at(2).to_string();
            answeredUserId = this->userId;
            denied = this->deny;
        }
        ++this->requestCount;

        // reply with version, request id, status code, status text, user id and metadata
        std::vector<zmq::message_t> reply;
        reply.emplace_back(frames.at(0).data(), frames.at(0).size());
        reply.emplace_back(frames.at(1).data(), frames.at(1).size());
        const std::string statusCode = denied ? "400" : "200";
        const std::string statusText = denied ? "denied" : "OK";
        reply.emplace_back(statusCode.data(), statusCode.size());
        reply.emplace_back(statusText.data(), statusText.size());
        reply.emplace_back(answeredUserId.data(), answeredUserId.size());
        reply.emplace_back();
        [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
            = this->zapSocket.send(reply, true);
    }

    /*
     * Nothing to maintain.
     */
    void maintain([[maybe_unused]] const std::chrono::milliseconds currentTime) final {}

public:
    /*
     * Set the user id of the next connections.
     */
    void setUserId(const std::string &userId)
    {
        // set the user id under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        this->userId = userId;
    }

    /*
     * Set whether the handler denies the next connections.
     */
    void setDeny(const bool deny)
    {
        // set the flag under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        this->deny = deny;
    }

    /*
     * Get the ZAP requests that the handler answered.
     */
    [[nodiscard]] size_t getRequestCount() const
    {
        // expose the count
        return this->requestCount;
    }

    /*
     * Get the ZAP domain of the last request.
     */
    [[nodiscard]] std::string getDomain() const
    {
        // expose the domain under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        return this->domain;
    }

protected:
    /*
     * Bind the REP socket on the ZAP endpoint of the context.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final
    {
        // open and bind
        if (this->zapSocket.open() != Definitions::SocketStatusType::OPENED
            || this->zapSocket.bind(Endpoint::getInprocEndpoint(Definitions::ZAP_ENDPOINT_NAME))
                   != Definitions::SocketStatusType::BOUND) {
            return false;
        }

        // watch the socket
        [[maybe_unused]] const size_t socketIndex = reactor.addSocket(this->zapSocket);
        return true;
    }

    /*
     * Close the socket in the thread that owns it.
     */
    void closeSockets() final
    {
        // close the socket
        this->zapSocket.close();
    }

private:
    mutable std::mutex lock;          // lock of the user id and the domain
    std::atomic<size_t> requestCount; // answered ZAP requests
    bool deny;                        // handler denies the connections
    std::string userId;               // user id that the handler grants
    std::string domain;               // domain of the last request
    Socket::Socket zapSocket;         // REP socket of the handler
};

} // namespace

class TestRouterServer
{
public:
    /*
     * Router server test fixture.
     */
    TestRouterServer()
        : mockClock(4000ms, 1000000ms)
        , context(nullptr)
        , serverHandler(mockClock)
        , routerServer(nullptr)
        , endpoint(TestSupport::getUniqueInprocEndpoint("router"))
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize server
        this->routerServer.reset(new RouterServer::RouterServer(*this->context,
                                                                this->mockClock,
                                                                this->serverHandler,
                                                                "router"));
        this->serverHandler.routerServer = this->routerServer.get();
    }
    ~TestRouterServer()
    {
        // close the server before the context
        this->routerServer.reset(nullptr);
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestRouterServer(const TestRouterServer &other) = delete;
    TestRouterServer &operator=(const TestRouterServer &other) = delete;
    TestRouterServer(TestRouterServer &&other) noexcept = delete;
    TestRouterServer &operator=(TestRouterServer &&other) noexcept = delete;

    /*
     * Skip a test whose ZAP messages do not fit into the frame count of this build, such as the small-limit build.
     */
    static void skipWithoutZapFrames()
    {
        // a ZAP request and its reply of the NULL mechanism have six frames each
        static constexpr size_t zapFrameCount = 6;
        if (Settings::MaximumFrameCount < zapFrameCount) {
            SKIP("The maximum frame count of this build is below the frames of a ZAP request");
        }
    }

    /*
     * Open the server on its in-process endpoint.
     */
    void openServer()
    {
        // open and bind
        REQUIRE(this->routerServer->open(this->endpoint) == Definitions::SocketStatusType::BOUND);
        REQUIRE(this->routerServer->getEndpoint() == this->endpoint);
    }

    /*
     * Open a client socket of the type and connect it to the endpoint.
     */
    void openClient(Socket::Socket &client, const std::string &serverEndpoint)
    {
        // open and connect
        REQUIRE(client.open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(client.connect(serverEndpoint) == Definitions::SocketStatusType::CONNECTED);
    }

    /*
     * Hand every waiting message of the server socket to the server.
     */
    void serve()
    {
        // take what is there
        std::vector<zmq::message_t> frames;
        while (this->routerServer->getSocket().receive(frames, true)
               == Definitions::SocketStatusType::RECEIVED) {
            [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                = this->routerServer->onReceivedMessage(frames);
        }
    }

    /*
     * Send a request envelope as the only frame of a client message.
     */
    void sendRequest(Socket::Socket &client,
                     const uint64_t requestId,
                     const std::vector<uint8_t> &body = std::vector<uint8_t>())
    {
        // build the envelope and send it
        const Envelope::Envelope envelope(TestMessageType,
                                          requestId,
                                          this->mockClock.getWallTime(),
                                          body);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(client.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Serve until the client receives a message, get its only frame as an envelope.
     */
    [[nodiscard]] bool receiveEnvelope(Socket::Socket &client, Envelope::Envelope &envelope)
    {
        // serve and receive
        std::vector<zmq::message_t> frames;
        const bool received = TestSupport::waitFor([this, &client, &frames]() {
            this->serve();
            return client.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        });

        // message must be one envelope
        if (!received || frames.size() != 1) {
            return false;
        }
        return Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(0).data()),
                                      frames.at(0).size(),
                                      envelope)
               == Definitions::MessageStatusType::DECODED;
    }

    /*
     * Get the status that an error response carries.
     */
    [[nodiscard]] static Definitions::MessageStatusType getErrorStatus(
        const Envelope::Envelope &envelope)
    {
        // envelope must be an error response
        if (envelope.getMessageType()
            != Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE)) {
            return Definitions::MessageStatusType::UNKNOWN;
        }
        const ControlMessages::ErrorResponse errorResponse(envelope.getBody().data(),
                                                           envelope.getBody().size());
        return errorResponse.getRefusedMessageStatusType();
    }

protected:
    static constexpr uint16_t TestMessageType = 0x0100; // message type of the test requests

protected:
    MockClock::MockClock mockClock;                           // clock of the server
    std::unique_ptr<Context::Context> context;                // context of the sockets
    MockServerHandler serverHandler;                          // handler that records the requests
    std::unique_ptr<RouterServer::RouterServer> routerServer; // server under test
    std::string endpoint;                                     // in-process endpoint of the server
};

TEST_CASE_METHOD(TestRouterServer,
                 "Request of a DEALER reaches the handler and its response comes back",
                 "[RouterServer][testDealerRoundTrip]")
{
    // connect a DEALER and send a request
    openServer();
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, endpoint);
    sendRequest(dealer, 17, {1, 2, 3});

    // the response is the echo with the same request id
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getMessageType() == TestMessageType + 1);
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(17));
    REQUIRE(response.getBody() == std::vector<uint8_t>({1, 2, 3}));

    // the handler saw the request of one peer without a user id
    REQUIRE(serverHandler.handledRequests.size() == static_cast<size_t>(1));
    const HandledRequest &handledRequest = serverHandler.handledRequests.at(0);
    REQUIRE(handledRequest.requestId == static_cast<uint64_t>(17));
    REQUIRE(handledRequest.messageType == TestMessageType);
    REQUIRE(handledRequest.body == std::vector<uint8_t>({1, 2, 3}));
    REQUIRE_FALSE(handledRequest.routingId.empty());
    REQUIRE(handledRequest.userId.empty());
    REQUIRE(handledRequest.threadId == std::this_thread::get_id());
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(1));
    REQUIRE(routerServer->getRequestCount() == static_cast<uint64_t>(1));
    REQUIRE(routerServer->getRejectedCount() == static_cast<uint64_t>(0));
    REQUIRE(routerServer->getUnroutableCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Request of a REQ keeps its empty delimiter frame in the response",
                 "[RouterServer][testReqRoundTrip]")
{
    // connect a REQ and send a request
    openServer();
    Socket::Socket req(*context, Definitions::SocketType::REQ, "req");
    openClient(req, endpoint);
    sendRequest(req, 5, {9});

    // the REQ takes only an answer in its own shape, so receiving it proves the shape
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(req, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(5));
    REQUIRE(response.getBody() == std::vector<uint8_t>({9}));
    REQUIRE(serverHandler.handledRequests.size() == static_cast<size_t>(1));

    // the REQ can send the next request, so its lock step is intact
    sendRequest(req, 6, {10});
    REQUIRE(receiveEnvelope(req, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(6));
}

TEST_CASE_METHOD(TestRouterServer,
                 "DEALER and REQ peers of one server each get the shape of their requests",
                 "[RouterServer][testMixedPeers]")
{
    // connect both kinds
    openServer();
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    Socket::Socket req(*context, Definitions::SocketType::REQ, "req");
    openClient(dealer, endpoint);
    openClient(req, endpoint);
    sendRequest(dealer, 1);
    sendRequest(req, 2);

    // both get their answer
    Envelope::Envelope dealerResponse;
    Envelope::Envelope reqResponse;
    REQUIRE(receiveEnvelope(dealer, dealerResponse));
    REQUIRE(receiveEnvelope(req, reqResponse));
    REQUIRE(dealerResponse.getRequestId() == static_cast<uint64_t>(1));
    REQUIRE(reqResponse.getRequestId() == static_cast<uint64_t>(2));
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(2));
    REQUIRE_FALSE(serverHandler.handledRequests.at(0).routingId
                  == serverHandler.handledRequests.at(1).routingId);
}

TEST_CASE_METHOD(TestRouterServer,
                 "Server works over TCP with the port that the system picks",
                 "[RouterServer][testTcp]")
{
    // bind the wildcard endpoint
    REQUIRE(routerServer->open(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    const std::string boundEndpoint = routerServer->getEndpoint();
    REQUIRE(boundEndpoint.find("tcp://127.0.0.1:") == static_cast<size_t>(0));
    REQUIRE_FALSE(boundEndpoint.back() == '*');

    // a DEALER on the bound port gets its answer
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, boundEndpoint);
    sendRequest(dealer, 3, {4});
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Bind to an endpoint in use fails",
                 "[RouterServer][testBindFailed]")
{
    // another socket holds the endpoint
    Socket::Socket holder(*context, Definitions::SocketType::ROUTER, "holder");
    REQUIRE(holder.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(holder.bind(endpoint) == Definitions::SocketStatusType::BOUND);

    // the server can not bind it
    REQUIRE(routerServer->open(endpoint) == Definitions::SocketStatusType::BIND_FAILED);
}

TEST_CASE_METHOD(TestRouterServer,
                 "Handler refusal is sent as an error response with its status",
                 "[RouterServer][testHandlerRefusal]")
{
    // the handler refuses with a status that the client must hear
    openServer();
    serverHandler.handlerModeType = HandlerModeType::REFUSE;
    serverHandler.refuseStatusType = Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE;
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, endpoint);
    sendRequest(dealer, 41);

    // check the error response
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(getErrorStatus(response) == Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(41));
    REQUIRE(routerServer->getRequestCount() == static_cast<uint64_t>(1));

    // BUSY of the handler works the same, and the refusals free the place of the request
    serverHandler.refuseStatusType = Definitions::MessageStatusType::BUSY;
    for (size_t count = 0; count < Settings::MaximumPendingRequests + 2; ++count) {
        sendRequest(dealer, 100 + count);
        REQUIRE(receiveEnvelope(dealer, response));
        REQUIRE(getErrorStatus(response) == Definitions::MessageStatusType::BUSY);
        REQUIRE(response.getRequestId() == 100 + count);
    }
    REQUIRE(routerServer->getRejectedCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Malformed envelope gets an error response with its status",
                 "[RouterServer][testMalformedEnvelope]")
{
    // send bytes that are no envelope, and an envelope that ends early
    openServer();
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, endpoint);
    const std::vector<std::vector<uint8_t>> badEnvelopes = {
        {0xC1, 0xFF},                               // byte that MessagePack never uses
        {0x95, 0x01, 0x01},                         // array of five that ends after two elements
        {0x95, 0x02, 0x01, 0x01, 0x00, 0xC4, 0x00}, // version 2 of the protocol
    };
    const std::vector<Definitions::MessageStatusType> expectedStatuses
        = {Definitions::MessageStatusType::MALFORMED_PAYLOAD,
           Definitions::MessageStatusType::TRUNCATED,
           Definitions::MessageStatusType::UNSUPPORTED_VERSION};
    for (size_t index = 0; index < badEnvelopes.size(); ++index) {
        CAPTURE(index);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(badEnvelopes.at(index).data(), badEnvelopes.at(index).size());
        REQUIRE(dealer.send(frames, true) == Definitions::SocketStatusType::SENT);
        Envelope::Envelope response;
        REQUIRE(receiveEnvelope(dealer, response));
        REQUIRE(getErrorStatus(response) == expectedStatuses.at(index));
        REQUIRE(response.getRequestId() == static_cast<uint64_t>(0));
    }

    // the handler never saw one of them and the server still works
    REQUIRE(serverHandler.handledRequests.empty());
    sendRequest(dealer, 8);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(8));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Empty frame and trailing bytes are no valid envelope",
                 "[RouterServer][testEmptyAndTrailing]")
{
    // send an empty frame
    openServer();
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, endpoint);
    std::vector<zmq::message_t> frames;
    frames.emplace_back();
    REQUIRE(dealer.send(frames, true) == Definitions::SocketStatusType::SENT);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE_FALSE(getErrorStatus(response) == Definitions::MessageStatusType::DECODED);
    REQUIRE_FALSE(getErrorStatus(response) == Definitions::MessageStatusType::UNKNOWN);

    // send a valid envelope with a byte behind it
    const Envelope::Envelope envelope(TestMessageType,
                                      3,
                                      mockClock.getWallTime(),
                                      std::vector<uint8_t>());
    std::vector<uint8_t> bytes = envelope.getBytes();
    bytes.push_back(0x00);
    frames.clear();
    frames.emplace_back(bytes.data(), bytes.size());
    REQUIRE(dealer.send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(getErrorStatus(response) == Definitions::MessageStatusType::TRAILING_BYTES);
    REQUIRE(serverHandler.handledRequests.empty());
}

TEST_CASE_METHOD(TestRouterServer,
                 "Request of the wrong frame shape is refused",
                 "[RouterServer][testWrongShape]")
{
    // a DEALER sends two frames, which a server sees as a routing id and two frames that are not a REQ shape
    openServer();
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, endpoint);
    const Envelope::Envelope envelope(TestMessageType,
                                      3,
                                      mockClock.getWallTime(),
                                      std::vector<uint8_t>());
    std::vector<zmq::message_t> frames;
    frames.emplace_back("x", 1);
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    REQUIRE(dealer.send(frames, true) == Definitions::SocketStatusType::SENT);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(getErrorStatus(response) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // three empty frames are refused the same way, a REQ shape has one frame after its delimiter
    frames.clear();
    for (size_t count = 0; count < 3; ++count) {
        frames.emplace_back();
    }
    REQUIRE(dealer.send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(getErrorStatus(response) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(serverHandler.handledRequests.empty());
}

TEST_CASE_METHOD(TestRouterServer,
                 "Message without a request frame is dropped",
                 "[RouterServer][testRoutingIdOnly]")
{
    // hand the server a message of one frame and one of none
    openServer();
    std::vector<zmq::message_t> frames;
    REQUIRE(routerServer->onReceivedMessage(frames)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    frames.emplace_back("peer", 4);
    REQUIRE(routerServer->onReceivedMessage(frames)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(serverHandler.handledRequests.empty());
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Handler may answer later through sendResponse",
                 "[RouterServer][testAnswerLater]")
{
    // the handler keeps the request
    openServer();
    serverHandler.handlerModeType = HandlerModeType::LATER;
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, endpoint);
    sendRequest(dealer, 21, {5});
    REQUIRE(TestSupport::waitFor([this]() {
        serve();
        return serverHandler.handledRequests.size() == static_cast<size_t>(1);
    }));

    // no response comes by itself
    std::vector<zmq::message_t> frames;
    serve();
    REQUIRE(dealer.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);

    // the answer through the routing id of the request arrives
    const Envelope::Envelope answer(TestMessageType + 1, 21, mockClock.getWallTime(), {6});
    REQUIRE(
        routerServer->sendResponse(serverHandler.handledRequests.at(0).routingId, answer.getBytes())
        == Definitions::SocketStatusType::SENT);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(21));
    REQUIRE(response.getBody() == std::vector<uint8_t>({6}));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Handler may answer through sendResponse from inside its own call",
                 "[RouterServer][testAnswerInside]")
{
    // the handler answers inside the call and returns an empty response
    openServer();
    serverHandler.handlerModeType = HandlerModeType::ANSWER_INSIDE;
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, endpoint);
    sendRequest(dealer, 31, {1});
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(31));

    // exactly one answer came and the request is not pending any more
    std::vector<zmq::message_t> frames;
    serve();
    REQUIRE(dealer.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
    mockClock.advanceTime(Settings::PEER_DEACTIVATION_PERIOD_MSEC);
    routerServer->maintain(mockClock.getTime());
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Peer is refused beyond the pending cap and served again after an answer",
                 "[RouterServer][testPendingCap]")
{
    // the handler keeps every request, the peer fills its places
    openServer();
    serverHandler.handlerModeType = HandlerModeType::LATER;
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, endpoint);
    for (size_t count = 0; count < Settings::MaximumPendingRequests; ++count) {
        sendRequest(dealer, 1 + count);
    }
    REQUIRE(TestSupport::waitFor([this]() {
        serve();
        return serverHandler.handledRequests.size() == Settings::MaximumPendingRequests;
    }));
    REQUIRE(routerServer->getRejectedCount() == static_cast<uint64_t>(0));

    // one more is refused with BUSY and its request id
    const uint64_t refusedId = Settings::MaximumPendingRequests + 1;
    sendRequest(dealer, refusedId);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(getErrorStatus(response) == Definitions::MessageStatusType::BUSY);
    REQUIRE(response.getRequestId() == refusedId);
    REQUIRE(routerServer->getRejectedCount() == static_cast<uint64_t>(1));
    REQUIRE(serverHandler.handledRequests.size() == Settings::MaximumPendingRequests);

    // another peer has its own places
    Socket::Socket other(*context, Definitions::SocketType::DEALER, "other");
    openClient(other, endpoint);
    sendRequest(other, 500);
    REQUIRE(TestSupport::waitFor([this]() {
        serve();
        return serverHandler.handledRequests.size() == Settings::MaximumPendingRequests + 1;
    }));

    // an answer frees one place of the first peer
    const Envelope::Envelope answer(TestMessageType + 1,
                                    1,
                                    mockClock.getWallTime(),
                                    std::vector<uint8_t>());
    REQUIRE(
        routerServer->sendResponse(serverHandler.handledRequests.at(0).routingId, answer.getBytes())
        == Definitions::SocketStatusType::SENT);
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(1));
    sendRequest(dealer, 900);
    REQUIRE(TestSupport::waitFor([this]() {
        serve();
        return serverHandler.handledRequests.size() == Settings::MaximumPendingRequests + 2;
    }));
    REQUIRE(serverHandler.handledRequests.back().requestId == static_cast<uint64_t>(900));
    REQUIRE(routerServer->getRejectedCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(
    TestRouterServer,
    "Peer is refused when its rate limit is used up and gets a token per refill period",
    "[RouterServer][testRateLimit]")
{
    // a peer sends the whole burst at once, the clock stands still
    openServer();
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, endpoint);
    const size_t burstCount = Settings::MAXIMUM_PEER_BURST_COUNT;
    for (size_t count = 0; count < burstCount; ++count) {
        sendRequest(dealer, 1 + count);
    }
    sendRequest(dealer, burstCount + 1);

    // every request of the burst is answered, the one behind it is refused
    Envelope::Envelope response;
    size_t answeredCount = 0;
    for (size_t count = 0; count < burstCount; ++count) {
        REQUIRE(receiveEnvelope(dealer, response));
        REQUIRE(response.getRequestId() == 1 + count);
        REQUIRE(response.getMessageType() == TestMessageType + 1);
        ++answeredCount;
    }
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(getErrorStatus(response) == Definitions::MessageStatusType::BUSY);
    REQUIRE(response.getRequestId() == burstCount + 1);
    REQUIRE(answeredCount == burstCount);
    REQUIRE(routerServer->getRequestCount() == burstCount);
    REQUIRE(routerServer->getRejectedCount() == static_cast<uint64_t>(1));

    // another peer is not affected
    Socket::Socket other(*context, Definitions::SocketType::DEALER, "other");
    openClient(other, endpoint);
    sendRequest(other, 1);
    REQUIRE(receiveEnvelope(other, response));
    REQUIRE(response.getMessageType() == TestMessageType + 1);

    // one refill period gives one token back, the second request in it is refused
    mockClock.advanceTime(Settings::PEER_REFILL_PERIOD_MSEC - 1ms);
    sendRequest(dealer, 1000);
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(getErrorStatus(response) == Definitions::MessageStatusType::BUSY);
    mockClock.advanceTime(1ms);
    sendRequest(dealer, 1001);
    sendRequest(dealer, 1002);
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(1001));
    REQUIRE(response.getMessageType() == TestMessageType + 1);
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(1002));
    REQUIRE(getErrorStatus(response) == Definitions::MessageStatusType::BUSY);
    REQUIRE(routerServer->getRejectedCount() == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Malformed requests use up the tokens of their peer too",
                 "[RouterServer][testRateLimitMalformed]")
{
    // flood the server from one peer with garbage and with messages of the wrong shape in turn
    openServer();
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, endpoint);
    const std::vector<uint8_t> garbage = {0xC1};
    for (size_t count = 0; count < Settings::MAXIMUM_PEER_BURST_COUNT + 1; ++count) {
        std::vector<zmq::message_t> frames;
        frames.emplace_back(garbage.data(), garbage.size());
        if (count % 2 == 1) {
            frames.emplace_back(garbage.data(), garbage.size());
        }
        REQUIRE(dealer.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    // the answers are the errors of the garbage, the last one is BUSY
    Envelope::Envelope response;
    for (size_t count = 0; count < Settings::MAXIMUM_PEER_BURST_COUNT; ++count) {
        REQUIRE(receiveEnvelope(dealer, response));
        REQUIRE(getErrorStatus(response) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    }
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(getErrorStatus(response) == Definitions::MessageStatusType::BUSY);
    REQUIRE(routerServer->getRejectedCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Response to an unknown routing id is counted as unroutable",
                 "[RouterServer][testUnroutable]")
{
    // answer a peer that never existed
    openServer();
    const Envelope::Envelope answer(TestMessageType + 1,
                                    1,
                                    mockClock.getWallTime(),
                                    std::vector<uint8_t>());
    REQUIRE(routerServer->sendResponse({1, 2, 3}, answer.getBytes())
            == Definitions::SocketStatusType::UNROUTABLE);
    REQUIRE(routerServer->getUnroutableCount() == static_cast<uint64_t>(1));
    REQUIRE(routerServer->sendResponse({1, 2, 3}, answer.getBytes())
            == Definitions::SocketStatusType::UNROUTABLE);
    REQUIRE(routerServer->getUnroutableCount() == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Response to a peer that left is unroutable and the peer is forgotten",
                 "[RouterServer][testPeerLeft]")
{
    // the handler keeps the request and the peer goes away
    openServer();
    serverHandler.handlerModeType = HandlerModeType::LATER;
    std::unique_ptr<Socket::Socket> dealer(
        new Socket::Socket(*context, Definitions::SocketType::DEALER, "dealer"));
    openClient(*dealer, endpoint);
    sendRequest(*dealer, 1);
    REQUIRE(TestSupport::waitFor([this]() {
        serve();
        return serverHandler.handledRequests.size() == static_cast<size_t>(1);
    }));
    const std::vector<uint8_t> routingId = serverHandler.handledRequests.at(0).routingId;
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(1));
    dealer.reset(nullptr);

    // sooner or later the server knows that the peer is gone
    const Envelope::Envelope answer(TestMessageType + 1,
                                    1,
                                    mockClock.getWallTime(),
                                    std::vector<uint8_t>());
    REQUIRE(TestSupport::waitFor([this, &routingId, &answer]() {
        return routerServer->sendResponse(routingId, answer.getBytes())
               == Definitions::SocketStatusType::UNROUTABLE;
    }));
    REQUIRE(routerServer->getUnroutableCount() >= static_cast<uint64_t>(1));
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Response of a handler to a peer that left does not stop the server",
                 "[RouterServer][testHandlerResponseUnroutable]")
{
    // a request from a routing id that has no connection, as if the peer left right after it sent
    openServer();
    const Envelope::Envelope envelope(TestMessageType,
                                      12,
                                      mockClock.getWallTime(),
                                      std::vector<uint8_t>());
    std::vector<zmq::message_t> frames;
    frames.emplace_back("ghost", 5);
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    REQUIRE(routerServer->onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);

    // the handler ran, its response had nowhere to go and the server counted it
    REQUIRE(serverHandler.handledRequests.size() == static_cast<size_t>(1));
    REQUIRE(routerServer->getUnroutableCount() == static_cast<uint64_t>(1));
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Peer that is silent for the deactivation period is forgotten",
                 "[RouterServer][testForgetPeers]")
{
    // one request of one peer
    openServer();
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, endpoint);
    sendRequest(dealer, 1);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(1));

    // one millisecond before the period the peer stays
    mockClock.advanceTime(Settings::PEER_DEACTIVATION_PERIOD_MSEC - 1ms);
    routerServer->maintain(mockClock.getTime());
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(1));

    // a request moves the period
    sendRequest(dealer, 2);
    REQUIRE(receiveEnvelope(dealer, response));
    mockClock.advanceTime(1ms);
    routerServer->maintain(mockClock.getTime());
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(1));

    // at the period the peer goes
    mockClock.advanceTime(Settings::PEER_DEACTIVATION_PERIOD_MSEC - 1ms);
    routerServer->maintain(mockClock.getTime());
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(0));

    // the same peer comes back with a full bucket
    sendRequest(dealer, 3);
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(3));
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Peer that waits for a late answer is kept with the shape of its requests",
                 "[RouterServer][testKeepPendingPeer]")
{
    // a REQ peer waits for an answer that the handler gives much later
    openServer();
    serverHandler.handlerModeType = HandlerModeType::LATER;
    Socket::Socket req(*context, Definitions::SocketType::REQ, "req");
    openClient(req, endpoint);
    sendRequest(req, 7);
    REQUIRE(TestSupport::waitFor([this]() {
        serve();
        return serverHandler.handledRequests.size() == static_cast<size_t>(1);
    }));
    mockClock.advanceTime(10 * Settings::PEER_DEACTIVATION_PERIOD_MSEC);
    routerServer->maintain(mockClock.getTime());
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(1));

    // the answer finds the REQ in its own shape
    const Envelope::Envelope answer(TestMessageType + 1,
                                    7,
                                    mockClock.getWallTime(),
                                    std::vector<uint8_t>());
    REQUIRE(
        routerServer->sendResponse(serverHandler.handledRequests.at(0).routingId, answer.getBytes())
        == Definitions::SocketStatusType::SENT);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(req, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(7));

    // now nothing is pending and the peer goes after its period
    mockClock.advanceTime(Settings::PEER_DEACTIVATION_PERIOD_MSEC);
    routerServer->maintain(mockClock.getTime());
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Response from another thread is refused by the socket",
                 "[RouterServer][testWrongThread]")
{
    // answer from a thread that does not own the socket
    openServer();
    Definitions::SocketStatusType socketStatusType = Definitions::SocketStatusType::UNKNOWN;
    const Envelope::Envelope answer(TestMessageType + 1,
                                    1,
                                    mockClock.getWallTime(),
                                    std::vector<uint8_t>());
    std::thread otherThread([this, &socketStatusType, &answer]() {
        socketStatusType = routerServer->sendResponse({1}, answer.getBytes());
    });
    otherThread.join();

    // the socket said so and the response did not count as unroutable
    REQUIRE(socketStatusType == Definitions::SocketStatusType::WRONG_THREAD);
    REQUIRE(routerServer->getUnroutableCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Closed server forgets its peers and opens again on the same endpoint at once",
                 "[RouterServer][testClose]")
{
    // serve one peer, close the server
    openServer();
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, endpoint);
    sendRequest(dealer, 1);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    routerServer->close();
    REQUIRE_FALSE(routerServer->getSocket().getOpened());
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(0));

    // a response through the closed server fails and counts nothing as a peer
    const Envelope::Envelope answer(TestMessageType + 1,
                                    1,
                                    mockClock.getWallTime(),
                                    std::vector<uint8_t>());
    REQUIRE(routerServer->sendResponse({1}, answer.getBytes())
            == Definitions::SocketStatusType::NOT_OPENED);

    // the close freed the in-process endpoint, so the server binds it again at once and serves
    openServer();
    REQUIRE(routerServer->getSocket().getOpened());
    Socket::Socket another(*context, Definitions::SocketType::DEALER, "another");
    openClient(another, endpoint);
    sendRequest(another, 2);
    REQUIRE(receiveEnvelope(another, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(2));
    REQUIRE(routerServer->getPeerCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRouterServer,
                 "User id is empty without ZAP",
                 "[RouterServer][testUserIdWithoutZap]")
{
    // a TCP connection without a ZAP handler
    REQUIRE(routerServer->open(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer, routerServer->getEndpoint());
    sendRequest(dealer, 1);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));

    // the handler saw no user id
    REQUIRE(serverHandler.handledRequests.size() == static_cast<size_t>(1));
    REQUIRE(serverHandler.handledRequests.at(0).userId.empty());
}

TEST_CASE_METHOD(TestRouterServer,
                 "User id of the ZAP handler reaches the handler of the server",
                 "[RouterServer][testUserIdWithZap]")
{
    // a ZAP handler that grants alice, a server of the ZAP domain
    skipWithoutZapFrames();
    MockZapWorker zapWorker(*context, mockClock);
    REQUIRE(zapWorker.start());
    SocketOptions::SocketOptions socketOptions;
    socketOptions.zapDomain = "netcom";
    REQUIRE(routerServer->open(TestSupport::getWildcardEndpoint(), socketOptions)
            == Definitions::SocketStatusType::BOUND);
    const std::string boundEndpoint = routerServer->getEndpoint();

    // the first connection is alice
    Socket::Socket first(*context, Definitions::SocketType::DEALER, "first");
    openClient(first, boundEndpoint);
    sendRequest(first, 1);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(first, response));
    REQUIRE(serverHandler.handledRequests.back().userId == "alice");
    REQUIRE(zapWorker.getDomain() == "netcom");

    // the second connection is bob
    zapWorker.setUserId("bob");
    Socket::Socket second(*context, Definitions::SocketType::DEALER, "second");
    openClient(second, boundEndpoint);
    sendRequest(second, 2);
    REQUIRE(receiveEnvelope(second, response));
    REQUIRE(serverHandler.handledRequests.back().userId == "bob");

    // the user id belongs to the connection, so every request of the first one is still alice
    sendRequest(first, 3);
    REQUIRE(receiveEnvelope(first, response));
    REQUIRE(serverHandler.handledRequests.back().requestId == static_cast<uint64_t>(3));
    REQUIRE(serverHandler.handledRequests.back().userId == "alice");
    REQUIRE(zapWorker.getRequestCount() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestRouterServer,
                 "Connection that the ZAP handler denies never reaches the handler",
                 "[RouterServer][testZapDenied]")
{
    // a ZAP handler that denies the first connection
    skipWithoutZapFrames();
    MockZapWorker zapWorker(*context, mockClock);
    REQUIRE(zapWorker.start());
    SocketOptions::SocketOptions socketOptions;
    socketOptions.zapDomain = "netcom";
    REQUIRE(routerServer->open(TestSupport::getWildcardEndpoint(), socketOptions)
            == Definitions::SocketStatusType::BOUND);
    const std::string boundEndpoint = routerServer->getEndpoint();
    zapWorker.setDeny(true);
    Socket::Socket denied(*context, Definitions::SocketType::DEALER, "denied");
    openClient(denied, boundEndpoint);
    sendRequest(denied, 1);
    REQUIRE(
        TestSupport::waitFor([&zapWorker]() noexcept { return zapWorker.getRequestCount() >= 1; }));

    // a granted connection is served
    zapWorker.setDeny(false);
    Socket::Socket granted(*context, Definitions::SocketType::DEALER, "granted");
    openClient(granted, boundEndpoint);
    sendRequest(granted, 2);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(granted, response));

    // only its request was handled
    REQUIRE(serverHandler.handledRequests.size() == static_cast<size_t>(1));
    REQUIRE(serverHandler.handledRequests.at(0).requestId == static_cast<uint64_t>(2));
    REQUIRE(serverHandler.handledRequests.at(0).userId == "alice");
}
