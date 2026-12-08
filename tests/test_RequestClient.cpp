#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/RetryPolicy.h"
#include "../core/include/RetryReport.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/RequestClient.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

struct ReceivedResponse
{
    uint64_t requestId = 0;    // request id of the response
    uint16_t messageType = 0;  // message type of the response
    std::vector<uint8_t> body; // body of the response
};

class MockRequestHandler final : public RequestHandler::RequestHandler
{
public:
    /*
     * Mock request handler that records the responses and the reports, and may send a follow-up request.
     */
    MockRequestHandler()
        : RequestHandler::RequestHandler()
        , responses()
        , retryReports()
        , followUpClient(nullptr)
        , followUpStatusType(Definitions::RequestStatusType::UNKNOWN)
    {}
    ~MockRequestHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockRequestHandler(const MockRequestHandler &) = delete;
    MockRequestHandler &operator=(const MockRequestHandler &) = delete;

    // delete move constructor and move assignment operator
    MockRequestHandler(MockRequestHandler &&) = delete;
    MockRequestHandler &operator=(MockRequestHandler &&) = delete;

public:
    /*
     * Keep track of the response and send the follow-up request of a test that asks for one.
     */
    void onReceivedResponse(const uint64_t requestId,
                            const uint16_t messageType,
                            const std::vector<uint8_t> &body) final
    {
        // keep track of the response
        ReceivedResponse receivedResponse;
        receivedResponse.requestId = requestId;
        receivedResponse.messageType = messageType;
        receivedResponse.body = body;
        this->responses.push_back(receivedResponse);

        // send the follow-up request from inside the callback once
        if (this->followUpClient != nullptr) {
            RequestClient::RequestClient *client = this->followUpClient;
            this->followUpClient = nullptr;
            uint64_t followUpId = 0;
            this->followUpStatusType = client->sendRequest(messageType, body, followUpId);
        }
    }

    /*
     * Keep track of the report.
     */
    void onReceivedRetryReport(const RetryReport::RetryReport &retryReport) final
    {
        // keep track of the report
        this->retryReports.push_back(retryReport);
    }

public:
    std::vector<ReceivedResponse> responses;            // responses in their order
    std::vector<RetryReport::RetryReport> retryReports; // reports in their order
    RequestClient::RequestClient *followUpClient; // client that sends a request in the next response
    Definitions::RequestStatusType followUpStatusType; // status of the follow-up request
};

class MockEchoServer final
{
public:
    /*
     * Mock server on a ROUTER that answers every request with an echo, or drops the replies on demand.
     */
    MockEchoServer(Context::Context &context, const Clock::Clock &clock, const std::string &name)
        : clock(clock)
        , socket(context, Definitions::SocketType::ROUTER, name)
        , silent(false)
        , dropCount(0)
        , droppedCount(0)
        , receivedRequestIds()
    {}
    ~MockEchoServer() = default;

    // delete copy constructor and copy assignment operator
    MockEchoServer(const MockEchoServer &) = delete;
    MockEchoServer &operator=(const MockEchoServer &) = delete;

    // delete move constructor and move assignment operator
    MockEchoServer(MockEchoServer &&) = delete;
    MockEchoServer &operator=(MockEchoServer &&) = delete;

public:
    /*
     * Open the socket and bind it.
     */
    [[nodiscard]] bool open(const std::string &endpoint)
    {
        // expose whether the server listens
        return this->socket.open() == Definitions::SocketStatusType::OPENED
               && this->socket.bind(endpoint) == Definitions::SocketStatusType::BOUND;
    }

    /*
     * Close the socket, so that the endpoint has no server.
     */
    void close()
    {
        // close the socket
        this->socket.close();
    }

    /*
     * Receive every waiting request and answer it unless the server is silent or still drops replies.
     */
    void pump()
    {
        // answer the waiting requests
        std::vector<zmq::message_t> frames;
        while (this->socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            // request must be a routing id and an envelope
            if (frames.size() != 2) {
                continue;
            }

            // envelope must decode, the server keeps the request id of every attempt
            Envelope::Envelope envelope;
            if (Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                       frames.at(1).size(),
                                       envelope)
                != Definitions::MessageStatusType::DECODED) {
                continue;
            }
            this->receivedRequestIds.push_back(envelope.getRequestId());

            // silent server drops every reply
            if (this->silent) {
                continue;
            }

            // server drops the replies that it still has to drop
            if (this->droppedCount < this->dropCount) {
                ++this->droppedCount;
                continue;
            }

            // answer with the body of the request in a message type one above
            const Envelope::Envelope response(static_cast<uint16_t>(envelope.getMessageType() + 1),
                                              envelope.getRequestId(),
                                              this->clock.getWallTime(),
                                              envelope.getBody());
            std::vector<zmq::message_t> responseFrames;
            responseFrames.emplace_back(frames.at(0).data(), frames.at(0).size());
            responseFrames.emplace_back(response.getBytes().data(), response.getBytes().size());
            REQUIRE(this->socket.send(responseFrames, true) == Definitions::SocketStatusType::SENT);
        }
    }

    /*
     * Set whether the server drops every reply.
     */
    void setSilent(const bool silent)
    {
        // set the flag
        this->silent = silent;
    }

    /*
     * Drop the replies to the next requests.
     */
    void setDropCount(const size_t dropCount)
    {
        // set the count
        this->dropCount = dropCount;
        this->droppedCount = 0;
    }

    /*
     * Get the request ids of the requests that arrived, one for every attempt.
     */
    [[nodiscard]] std::vector<uint64_t> getReceivedRequestIds() const
    {
        // expose the request ids
        return this->receivedRequestIds;
    }

private:
    const Clock::Clock &clock;                // reference for clock
    Socket::Socket socket;                    // ROUTER socket of the server
    bool silent;                              // server drops every reply
    size_t dropCount;                         // replies that the server still drops
    size_t droppedCount;                      // replies that the server dropped
    std::vector<uint64_t> receivedRequestIds; // request ids of the arrived requests
};

} // namespace

class TestRequestClient
{
public:
    static constexpr uint16_t TestMessageType = 0x0100;      // message type of the test requests
    static constexpr uint32_t TestSeed = 3;                  // seed of the retry delays
    static constexpr std::string_view ClientName = "client"; // name of the client under test
    static constexpr std::string_view SecondClientName = "second"; // name of a second client

    /*
     * Request client test fixture.
     */
    TestRequestClient()
        : mockClock(4000ms, 1000000ms)
        , context(nullptr)
        , requestHandler()
        , firstEndpoint(TestSupport::getUniqueInprocEndpoint("firstServer"))
        , secondEndpoint(TestSupport::getUniqueInprocEndpoint("secondServer"))
        , firstServer(nullptr)
        , secondServer(nullptr)
        , requestClient(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize the servers
        this->firstServer.reset(new MockEchoServer(*this->context, this->mockClock, "firstServer"));
        this->secondServer.reset(
            new MockEchoServer(*this->context, this->mockClock, "secondServer"));
    }
    ~TestRequestClient()
    {
        // close the client before the servers and the context
        this->requestClient.reset(nullptr);
        this->firstServer.reset(nullptr);
        this->secondServer.reset(nullptr);
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestRequestClient(const TestRequestClient &other) = delete;
    TestRequestClient &operator=(const TestRequestClient &other) = delete;
    TestRequestClient(TestRequestClient &&other) noexcept = delete;
    TestRequestClient &operator=(TestRequestClient &&other) noexcept = delete;

    /*
     * Create the client for the endpoints and open its socket.
     */
    void createClient(const std::vector<std::string> &endpoints)
    {
        // create and open the client
        this->requestClient.reset(new RequestClient::RequestClient(*this->context,
                                                                   this->mockClock,
                                                                   this->requestHandler,
                                                                   ClientName,
                                                                   endpoints,
                                                                   TestSeed));
        REQUIRE(this->requestClient->open() == Definitions::SocketStatusType::CONNECTED);
    }

    /*
     * Let the servers answer and hand every waiting message of the client socket to the client.
     */
    void pump()
    {
        // servers first, their answers wait in the client socket
        this->firstServer->pump();
        this->secondServer->pump();

        // client takes what is there
        std::vector<zmq::message_t> frames;
        while (this->requestClient->getSocket().receive(frames, true)
               == Definitions::SocketStatusType::RECEIVED) {
            REQUIRE(this->requestClient->onReceivedMessage(frames)
                    == Definitions::MessageStatusType::DECODED);
        }
    }

    /*
     * Wait until the server received the number of requests.
     */
    [[nodiscard]] bool waitForRequests(MockEchoServer &server, const size_t requestCount)
    {
        // pump until the requests arrived
        return TestSupport::waitFor([&server, requestCount]() {
            server.pump();
            return server.getReceivedRequestIds().size() >= requestCount;
        });
    }

    /*
     * Build the frame of a response envelope.
     */
    [[nodiscard]] std::vector<zmq::message_t> getResponseFrames(
        const uint16_t messageType, const uint64_t requestId, const std::vector<uint8_t> &body) const
    {
        // build the envelope and put it into one frame
        const Envelope::Envelope envelope(messageType,
                                          requestId,
                                          this->mockClock.getWallTime(),
                                          body);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        return frames;
    }

protected:
    MockClock::MockClock mockClock;               // clock of the client and the servers
    std::unique_ptr<Context::Context> context;    // context of the sockets
    MockRequestHandler requestHandler;            // handler that records the outcomes
    std::string firstEndpoint;                    // endpoint of the first server
    std::string secondEndpoint;                   // endpoint of the second server
    std::unique_ptr<MockEchoServer> firstServer;  // first server
    std::unique_ptr<MockEchoServer> secondServer; // second server
    std::unique_ptr<RequestClient::RequestClient> requestClient; // client under test
};

TEST_CASE_METHOD(TestRequestClient,
                 "Request is sent as one envelope frame and its response reaches the handler",
                 "[RequestClient][testRoundTrip]")
{
    // connect to one server
    REQUIRE(firstServer->open(firstEndpoint));
    createClient({firstEndpoint});
    REQUIRE(requestClient->getEndpoint() == firstEndpoint);
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));

    // send a request
    uint64_t requestId = 0;
    const std::vector<uint8_t> body = {0xC3, 0x01, 0x02};
    REQUIRE(requestClient->sendRequest(TestMessageType, body, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(requestId == static_cast<uint64_t>(1));
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(1));

    // wait for the response
    REQUIRE(TestSupport::waitFor([this]() {
        pump();
        return requestHandler.responses.size() == static_cast<size_t>(1);
    }));

    // check the response
    REQUIRE(requestHandler.responses.at(0).requestId == requestId);
    REQUIRE(requestHandler.responses.at(0).messageType == TestMessageType + 1);
    REQUIRE(requestHandler.responses.at(0).body == body);
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));
    REQUIRE(requestHandler.retryReports.empty());
    REQUIRE(requestClient->getReopenCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Server sees the envelope of the client with its fields",
                 "[RequestClient][testWireFormat]")
{
    // send a request and read it at the server socket
    Socket::Socket plainServer(*context, Definitions::SocketType::ROUTER, "raw");
    REQUIRE(plainServer.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(plainServer.bind(firstEndpoint) == Definitions::SocketStatusType::BOUND);
    createClient({firstEndpoint});
    uint64_t requestId = 0;
    const std::vector<uint8_t> body = {1, 2, 3, 4};
    REQUIRE(requestClient->sendRequest(TestMessageType, body, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([&plainServer, &frames]() {
        return plainServer.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));

    // check the frames: routing id of the client and its envelope
    REQUIRE(frames.size() == static_cast<size_t>(2));
    Envelope::Envelope envelope;
    REQUIRE(Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                   frames.at(1).size(),
                                   envelope)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(envelope.getVersion() == Definitions::PROTOCOL_VERSION);
    REQUIRE(envelope.getMessageType() == TestMessageType);
    REQUIRE(envelope.getRequestId() == requestId);
    REQUIRE(envelope.getSentTime() == mockClock.getWallTime());
    REQUIRE(envelope.getBody() == body);
}

TEST_CASE_METHOD(TestRequestClient,
                 "Request ids count up and each request gets its own response",
                 "[RequestClient][testRequestIds]")
{
    // send three requests with different bodies
    REQUIRE(firstServer->open(firstEndpoint));
    createClient({firstEndpoint});
    std::vector<uint64_t> requestIds;
    for (uint8_t number = 1; number <= 3; ++number) {
        uint64_t requestId = 0;
        REQUIRE(requestClient->sendRequest(TestMessageType, {number}, requestId)
                == Definitions::RequestStatusType::UNKNOWN);
        requestIds.push_back(requestId);
    }
    REQUIRE(requestIds == std::vector<uint64_t>({1, 2, 3}));
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(3));

    // wait for the responses, the order of the arrival is the order of the requests on one connection
    REQUIRE(TestSupport::waitFor([this]() {
        pump();
        return requestHandler.responses.size() == static_cast<size_t>(3);
    }));
    for (size_t index = 0; index < 3; ++index) {
        CAPTURE(index);
        REQUIRE(requestHandler.responses.at(index).requestId == requestIds.at(index));
        REQUIRE(requestHandler.responses.at(index).body
                == std::vector<uint8_t>({static_cast<uint8_t>(index + 1)}));
    }
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Pending requests are capped at the maximum of the settings",
                 "[RequestClient][testPendingCap]")
{
    // fill the pending requests, nobody answers
    REQUIRE(firstServer->open(firstEndpoint));
    firstServer->setSilent(true);
    createClient({firstEndpoint});
    std::vector<uint64_t> requestIds;
    for (size_t count = 0; count < Settings::MaximumPendingRequests; ++count) {
        uint64_t requestId = 0;
        REQUIRE(requestClient->sendRequest(TestMessageType, {}, requestId)
                == Definitions::RequestStatusType::UNKNOWN);
        requestIds.push_back(requestId);
    }
    REQUIRE(requestClient->getPendingCount() == Settings::MaximumPendingRequests);

    // one more is refused and forgotten
    uint64_t refusedId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, refusedId)
            == Definitions::RequestStatusType::REJECTED);
    REQUIRE(refusedId == static_cast<uint64_t>(0));
    REQUIRE(requestClient->getPendingCount() == Settings::MaximumPendingRequests);

    // a freed place takes the next request, with the next id
    REQUIRE(requestClient->cancelRequest(requestIds.front()));
    uint64_t acceptedId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, acceptedId)
            == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(acceptedId == requestIds.back() + 1);
    REQUIRE(requestClient->getPendingCount() == Settings::MaximumPendingRequests);
}

TEST_CASE_METHOD(TestRequestClient,
                 "Response frees its place in the pending requests",
                 "[RequestClient][testPendingFreed]")
{
    // fill the pending requests and let the server answer
    REQUIRE(firstServer->open(firstEndpoint));
    createClient({firstEndpoint});
    for (size_t count = 0; count < Settings::MaximumPendingRequests; ++count) {
        uint64_t requestId = 0;
        REQUIRE(requestClient->sendRequest(TestMessageType, {}, requestId)
                == Definitions::RequestStatusType::UNKNOWN);
    }
    REQUIRE(TestSupport::waitFor([this]() {
        pump();
        return requestClient->getPendingCount() == static_cast<size_t>(0);
    }));
    REQUIRE(requestHandler.responses.size() == Settings::MaximumPendingRequests);

    // the client takes a full round of requests again
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestRequestClient,
                 "Cancelled request is forgotten without a report and its response is dropped",
                 "[RequestClient][testCancel]")
{
    // send and cancel a request
    REQUIRE(firstServer->open(firstEndpoint));
    createClient({firstEndpoint});
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {7}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(requestClient->cancelRequest(requestId));
    REQUIRE_FALSE(requestClient->cancelRequest(requestId));
    REQUIRE_FALSE(requestClient->cancelRequest(12345));
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));

    // the server answers anyway, the answer arrives and is dropped
    REQUIRE(waitForRequests(*firstServer, 1));
    REQUIRE(TestSupport::waitFor([this]() {
        pump();
        return requestClient->getSocket().getIncomingMessageCounter() >= 1;
    }));
    REQUIRE(requestHandler.responses.empty());
    REQUIRE(requestHandler.retryReports.empty());

    // timeouts do not bring it back
    mockClock.advanceTime(Settings::REQUEST_TIMEOUT_MSEC);
    requestClient->maintain(mockClock.getTime());
    REQUIRE(requestHandler.retryReports.empty());
    REQUIRE(requestClient->getReopenCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Response without a pending request is dropped",
                 "[RequestClient][testUnknownResponse]")
{
    // answer a request that nobody sent
    REQUIRE(firstServer->open(firstEndpoint));
    createClient({firstEndpoint});
    std::vector<zmq::message_t> frames = getResponseFrames(TestMessageType, 99, {1});
    REQUIRE(requestClient->onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);
    REQUIRE(requestHandler.responses.empty());

    // answer with the request id zero, which no request has
    frames = getResponseFrames(TestMessageType, 0, {1});
    REQUIRE(requestClient->onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);
    REQUIRE(requestHandler.responses.empty());

    // the response to a real request still works
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
    frames = getResponseFrames(TestMessageType, requestId + 1, {1});
    REQUIRE(requestClient->onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);
    REQUIRE(requestHandler.responses.empty());
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(1));
    frames = getResponseFrames(TestMessageType, requestId, {1});
    REQUIRE(requestClient->onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);
    REQUIRE(requestHandler.responses.size() == static_cast<size_t>(1));

    // the same response again is a duplicate and dropped
    frames = getResponseFrames(TestMessageType, requestId, {1});
    REQUIRE(requestClient->onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);
    REQUIRE(requestHandler.responses.size() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Malformed response is refused with its status and the request stays pending",
                 "[RequestClient][testMalformedResponse]")
{
    // send a request
    REQUIRE(firstServer->open(firstEndpoint));
    createClient({firstEndpoint});
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);

    // no frame, two frames
    std::vector<zmq::message_t> frames;
    REQUIRE(requestClient->onReceivedMessage(frames)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    frames = getResponseFrames(TestMessageType, requestId, std::vector<uint8_t>());
    frames.emplace_back();
    REQUIRE(requestClient->onReceivedMessage(frames)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // bytes that are no envelope
    const std::vector<uint8_t> garbage = {0xC1, 0xFF, 0x00};
    frames.clear();
    frames.emplace_back(garbage.data(), garbage.size());
    REQUIRE_FALSE(requestClient->onReceivedMessage(frames)
                  == Definitions::MessageStatusType::DECODED);

    // an empty frame
    frames.clear();
    frames.emplace_back();
    REQUIRE_FALSE(requestClient->onReceivedMessage(frames)
                  == Definitions::MessageStatusType::DECODED);

    // an envelope that a newer protocol version sent: array of five with version 2
    const std::vector<uint8_t> newerEnvelope = {0x95, 0x02, 0x01, 0x01, 0x00, 0xC4, 0x00};
    frames.clear();
    frames.emplace_back(newerEnvelope.data(), newerEnvelope.size());
    REQUIRE(requestClient->onReceivedMessage(frames)
            == Definitions::MessageStatusType::UNSUPPORTED_VERSION);

    // nothing arrived at the handler and the request still waits
    REQUIRE(requestHandler.responses.empty());
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Error response reaches the handler with its message type",
                 "[RequestClient][testErrorResponse]")
{
    // send a request and answer it with an error response
    REQUIRE(firstServer->open(firstEndpoint));
    createClient({firstEndpoint});
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
    const ControlMessages::ErrorResponse errorResponse(Definitions::MessageStatusType::BUSY,
                                                       requestId);
    std::vector<zmq::message_t> frames
        = getResponseFrames(Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE),
                            requestId,
                            errorResponse.getBytes());
    REQUIRE(requestClient->onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);

    // check the response, the handler reads the error from its body
    REQUIRE(requestHandler.responses.size() == static_cast<size_t>(1));
    REQUIRE(requestHandler.responses.at(0).messageType
            == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE));
    const ControlMessages::ErrorResponse received(requestHandler.responses.at(0).body.data(),
                                                  requestHandler.responses.at(0).body.size());
    REQUIRE(received.getRefusedMessageStatusType() == Definitions::MessageStatusType::BUSY);
    REQUIRE(received.getRequestId() == requestId);
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Handler may send the next request from inside its callback",
                 "[RequestClient][testReentrantHandler]")
{
    // answer a request while the handler sends a follow-up request
    REQUIRE(firstServer->open(firstEndpoint));
    createClient({firstEndpoint});
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {5}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
    requestHandler.followUpClient = requestClient.get();
    std::vector<zmq::message_t> frames = getResponseFrames(TestMessageType, requestId, {5});
    REQUIRE(requestClient->onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);

    // the follow-up is pending and the first request is not
    REQUIRE(requestHandler.followUpStatusType == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(1));
    REQUIRE(waitForRequests(*firstServer, 2));
    REQUIRE(firstServer->getReceivedRequestIds() == std::vector<uint64_t>({1, 2}));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Timed out request is sent again with the same request id",
                 "[RequestClient][testResendSameId]")
{
    // the server swallows the first reply and answers the second request
    REQUIRE(firstServer->open(firstEndpoint));
    firstServer->setDropCount(1);
    createClient({firstEndpoint});
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {9}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(waitForRequests(*firstServer, 1));
    pump();
    REQUIRE(requestHandler.responses.empty());

    // nothing happens one millisecond before the deadline
    mockClock.advanceTime(Settings::REQUEST_TIMEOUT_MSEC - 1ms);
    requestClient->maintain(mockClock.getTime());
    REQUIRE(requestClient->getReopenCount() == static_cast<uint64_t>(0));

    // the deadline closes the socket and opens it again
    mockClock.advanceTime(1ms);
    requestClient->maintain(mockClock.getTime());
    REQUIRE(requestClient->getReopenCount() == static_cast<uint64_t>(1));
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(1));

    // after the longest delay the request goes out again
    mockClock.advanceTime(Settings::RETRY_BASE_DELAY_MSEC);
    requestClient->maintain(mockClock.getTime());
    REQUIRE(waitForRequests(*firstServer, 2));
    REQUIRE(firstServer->getReceivedRequestIds() == std::vector<uint64_t>({requestId, requestId}));

    // the answer of the second attempt completes the request
    REQUIRE(TestSupport::waitFor([this]() {
        pump();
        return requestHandler.responses.size() == static_cast<size_t>(1);
    }));
    REQUIRE(requestHandler.responses.at(0).requestId == requestId);
    REQUIRE(requestHandler.responses.at(0).body == std::vector<uint8_t>({9}));
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));
    REQUIRE(requestHandler.retryReports.empty());
}

TEST_CASE_METHOD(TestRequestClient,
                 "Delays between the attempts follow the retry policy of the seed",
                 "[RequestClient][testBackoffSchedule]")
{
    // a silent server, and the delays that the seed draws
    REQUIRE(firstServer->open(firstEndpoint));
    firstServer->setSilent(true);
    createClient({firstEndpoint});
    RetryPolicy::RetryPolicy retryPolicy(TestSeed);
    std::vector<std::chrono::milliseconds> delays;
    for (uint32_t attempt = 0; attempt < Settings::MAXIMUM_RETRY_COUNT; ++attempt) {
        delays.push_back(retryPolicy.getDelay(attempt));
    }
    uint64_t requestId = 0;
    const std::chrono::milliseconds firstTime = mockClock.getTime();
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);

    // walk through the attempts at the exact times
    std::chrono::milliseconds attemptTime = firstTime;
    for (size_t retry = 0; retry < Settings::MAXIMUM_RETRY_COUNT; ++retry) {
        CAPTURE(retry);
        const std::chrono::milliseconds timeoutTime = attemptTime + Settings::REQUEST_TIMEOUT_MSEC;
        mockClock.setTime(timeoutTime - 1ms);
        requestClient->maintain(mockClock.getTime());
        REQUIRE(requestClient->getReopenCount() == retry);
        mockClock.setTime(timeoutTime);
        requestClient->maintain(mockClock.getTime());
        REQUIRE(requestClient->getReopenCount() == retry + 1);

        // the next attempt waits for the delay of the policy
        const std::chrono::milliseconds retryTime = timeoutTime + delays.at(retry);
        if (delays.at(retry) > 0ms) {
            mockClock.setTime(retryTime - 1ms);
            requestClient->maintain(mockClock.getTime());
        }
        mockClock.setTime(retryTime);
        requestClient->maintain(mockClock.getTime());
        attemptTime = retryTime;
    }

    // the last attempt times out without a retry left
    REQUIRE(requestHandler.retryReports.empty());
    const std::chrono::milliseconds lastTimeoutTime = attemptTime + Settings::REQUEST_TIMEOUT_MSEC;
    mockClock.setTime(lastTimeoutTime - 1ms);
    requestClient->maintain(mockClock.getTime());
    REQUIRE(requestHandler.retryReports.empty());
    mockClock.setTime(lastTimeoutTime);
    requestClient->maintain(mockClock.getTime());

    // check the report
    REQUIRE(requestHandler.retryReports.size() == static_cast<size_t>(1));
    const RetryReport::RetryReport &retryReport = requestHandler.retryReports.at(0);
    REQUIRE(retryReport.requestId == requestId);
    REQUIRE(retryReport.attemptCount == Settings::MAXIMUM_RETRY_COUNT + 1);
    REQUIRE(retryReport.firstAttemptTime == firstTime);
    REQUIRE(retryReport.lastAttemptTime == attemptTime);
    REQUIRE(retryReport.waitedTime == lastTimeoutTime - firstTime);
    REQUIRE(retryReport.lastRequestStatusType == Definitions::RequestStatusType::EXHAUSTED);
    REQUIRE(retryReport.endpoints.size() == Settings::MAXIMUM_RETRY_COUNT + 1);
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Server that never answers exhausts the request with a report of every endpoint",
                 "[RequestClient][testExhaustion]")
{
    // two silent servers
    REQUIRE(firstServer->open(firstEndpoint));
    REQUIRE(secondServer->open(secondEndpoint));
    firstServer->setSilent(true);
    secondServer->setSilent(true);
    createClient({firstEndpoint, secondEndpoint});
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {1}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);

    // move the clock by the timeout and the longest delay until the report arrives
    size_t stepCount = 0;
    while (requestHandler.retryReports.empty() && stepCount < 100) {
        mockClock.advanceTime(Settings::REQUEST_TIMEOUT_MSEC);
        requestClient->maintain(mockClock.getTime());
        mockClock.advanceTime(Settings::RETRY_MAXIMUM_DELAY_MSEC);
        requestClient->maintain(mockClock.getTime());
        ++stepCount;
    }

    // check the report: every attempt went to the next endpoint of the list
    REQUIRE(requestHandler.retryReports.size() == static_cast<size_t>(1));
    const RetryReport::RetryReport &retryReport = requestHandler.retryReports.at(0);
    REQUIRE(retryReport.requestId == requestId);
    REQUIRE(retryReport.attemptCount == Settings::MAXIMUM_RETRY_COUNT + 1);
    REQUIRE(retryReport.lastRequestStatusType == Definitions::RequestStatusType::EXHAUSTED);
    REQUIRE(retryReport.endpoints
            == std::vector<std::string>(
                {firstEndpoint, secondEndpoint, firstEndpoint, secondEndpoint, firstEndpoint}));
    REQUIRE(retryReport.waitedTime
            == retryReport.lastAttemptTime - retryReport.firstAttemptTime
                   + Settings::REQUEST_TIMEOUT_MSEC);
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));
    REQUIRE(requestClient->getReopenCount() == Settings::MAXIMUM_RETRY_COUNT + 1);
    REQUIRE(requestHandler.responses.empty());

    // the servers saw the same request id in every attempt that reached them
    REQUIRE(waitForRequests(*firstServer, 3));
    REQUIRE(waitForRequests(*secondServer, 2));
    const std::vector<uint64_t> firstIds = firstServer->getReceivedRequestIds();
    REQUIRE(firstIds == std::vector<uint64_t>({requestId, requestId, requestId}));
    const std::vector<uint64_t> secondIds = secondServer->getReceivedRequestIds();
    REQUIRE(secondIds == std::vector<uint64_t>({requestId, requestId}));

    // a response after the report is dropped
    std::vector<zmq::message_t> frames = getResponseFrames(TestMessageType, requestId, {1});
    REQUIRE(requestClient->onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);
    REQUIRE(requestHandler.responses.empty());
}

TEST_CASE_METHOD(TestRequestClient,
                 "Client fails over to the second server when the first one stays silent",
                 "[RequestClient][testFailover]")
{
    // the first server is silent, the second one answers
    REQUIRE(firstServer->open(firstEndpoint));
    REQUIRE(secondServer->open(secondEndpoint));
    firstServer->setSilent(true);
    createClient({firstEndpoint, secondEndpoint});
    REQUIRE(requestClient->getEndpoint() == firstEndpoint);
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {4, 2}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(waitForRequests(*firstServer, 1));

    // the timeout moves the socket to the second endpoint
    mockClock.advanceTime(Settings::REQUEST_TIMEOUT_MSEC);
    requestClient->maintain(mockClock.getTime());
    REQUIRE(requestClient->getEndpoint() == secondEndpoint);
    REQUIRE(requestClient->getReopenCount() == static_cast<uint64_t>(1));
    mockClock.advanceTime(Settings::RETRY_BASE_DELAY_MSEC);
    requestClient->maintain(mockClock.getTime());

    // the second server answers the request with the same id
    REQUIRE(TestSupport::waitFor([this]() {
        pump();
        return requestHandler.responses.size() == static_cast<size_t>(1);
    }));
    REQUIRE(requestHandler.responses.at(0).requestId == requestId);
    REQUIRE(requestHandler.responses.at(0).body == std::vector<uint8_t>({4, 2}));
    REQUIRE(secondServer->getReceivedRequestIds() == std::vector<uint64_t>({requestId}));
    REQUIRE(firstServer->getReceivedRequestIds() == std::vector<uint64_t>({requestId}));
    REQUIRE(requestHandler.retryReports.empty());

    // later requests go to the second server without another reopen
    uint64_t nextRequestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, nextRequestId)
            == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(TestSupport::waitFor([this]() {
        pump();
        return requestHandler.responses.size() == static_cast<size_t>(2);
    }));
    REQUIRE(requestClient->getReopenCount() == static_cast<uint64_t>(1));
    REQUIRE(firstServer->getReceivedRequestIds().size() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Client fails over when the first server is gone altogether",
                 "[RequestClient][testFailoverDeadServer]")
{
    // the first endpoint is a loopback port without a listener, so every TCP connection attempt to it is refused
    static constexpr uint16_t unusedPort = 1;
    const std::string deadEndpoint = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                              unusedPort);
    REQUIRE(secondServer->open(secondEndpoint));
    createClient({deadEndpoint, secondEndpoint});
    REQUIRE(requestClient->getEndpoint() == deadEndpoint);
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {1}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);

    // the timeout moves on to the second server
    mockClock.advanceTime(Settings::REQUEST_TIMEOUT_MSEC);
    requestClient->maintain(mockClock.getTime());
    mockClock.advanceTime(Settings::RETRY_BASE_DELAY_MSEC);
    requestClient->maintain(mockClock.getTime());
    REQUIRE(TestSupport::waitFor([this]() {
        pump();
        return requestHandler.responses.size() == static_cast<size_t>(1);
    }));
    REQUIRE(requestClient->getEndpoint() == secondEndpoint);
}

TEST_CASE_METHOD(TestRequestClient,
                 "Other requests in flight are sent again when the socket is reopened",
                 "[RequestClient][testReopenResendsOthers]")
{
    // two requests, the second one is younger by one second, the server drops the replies to both
    REQUIRE(firstServer->open(firstEndpoint));
    firstServer->setDropCount(2);
    createClient({firstEndpoint});
    uint64_t firstId = 0;
    uint64_t secondId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {1}, firstId)
            == Definitions::RequestStatusType::UNKNOWN);
    mockClock.advanceTime(1000ms);
    REQUIRE(requestClient->sendRequest(TestMessageType, {2}, secondId)
            == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(waitForRequests(*firstServer, 2));

    // the first request times out and the reopen takes the second one with it
    mockClock.setTime(4000ms + Settings::REQUEST_TIMEOUT_MSEC);
    requestClient->maintain(mockClock.getTime());
    REQUIRE(requestClient->getReopenCount() == static_cast<uint64_t>(1));
    REQUIRE(waitForRequests(*firstServer, 3));
    const std::vector<uint64_t> receivedIds = firstServer->getReceivedRequestIds();
    REQUIRE(std::count(receivedIds.cbegin() + 2, receivedIds.cend(), secondId) == 1);
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(2));

    // the server answers now, both requests end with a response
    mockClock.advanceTime(Settings::RETRY_BASE_DELAY_MSEC);
    requestClient->maintain(mockClock.getTime());
    REQUIRE(TestSupport::waitFor([this]() {
        pump();
        return requestHandler.responses.size() >= static_cast<size_t>(2);
    }));
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Last attempt lost with a reopened socket is reported without another send",
                 "[RequestClient][testLastAttemptLost]")
{
    // a silent server, and the delays that the seed draws in the order of the timeouts
    REQUIRE(firstServer->open(firstEndpoint));
    firstServer->setSilent(true);
    createClient({firstEndpoint});
    RetryPolicy::RetryPolicy retryPolicy(TestSeed);
    std::vector<std::chrono::milliseconds> delays;
    for (uint32_t attempt = 0; attempt < Settings::MAXIMUM_RETRY_COUNT; ++attempt) {
        delays.push_back(retryPolicy.getDelay(attempt));
    }
    const std::chrono::milliseconds secondDelay = retryPolicy.getDelay(0);
    REQUIRE(delays.back() > 0ms);
    REQUIRE(delays.back() < Settings::REQUEST_TIMEOUT_MSEC);

    // the first request times out until its last attempt waits for its delay
    const std::chrono::milliseconds firstTime = mockClock.getTime();
    uint64_t firstId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {1}, firstId)
            == Definitions::RequestStatusType::UNKNOWN);
    std::chrono::milliseconds attemptTime = firstTime;
    for (size_t retry = 0; retry < Settings::MAXIMUM_RETRY_COUNT; ++retry) {
        CAPTURE(retry);
        mockClock.setTime(attemptTime + Settings::REQUEST_TIMEOUT_MSEC);
        requestClient->maintain(mockClock.getTime());
        attemptTime = mockClock.getTime() + delays.at(retry);
        if (retry + 1 < Settings::MAXIMUM_RETRY_COUNT) {
            mockClock.setTime(attemptTime);
            requestClient->maintain(mockClock.getTime());
        }
    }

    // a second request goes out before the last attempt of the first one
    const std::chrono::milliseconds secondTime = mockClock.getTime();
    uint64_t secondId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {2}, secondId)
            == Definitions::RequestStatusType::UNKNOWN);
    mockClock.setTime(attemptTime);
    requestClient->maintain(mockClock.getTime());
    REQUIRE(requestHandler.retryReports.empty());
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(2));

    // the second request times out first and its reopen takes the last attempt of the first one with it
    const uint64_t sentCount = requestClient->getSocket().getOutgoingMessageCounter();
    mockClock.setTime(secondTime + Settings::REQUEST_TIMEOUT_MSEC);
    requestClient->maintain(mockClock.getTime());
    REQUIRE(requestClient->getReopenCount() == Settings::MAXIMUM_RETRY_COUNT + 1);

    // check the report: the first request is exhausted at once and never sent a sixth time
    REQUIRE(requestHandler.retryReports.size() == static_cast<size_t>(1));
    const RetryReport::RetryReport &retryReport = requestHandler.retryReports.at(0);
    REQUIRE(retryReport.requestId == firstId);
    REQUIRE(retryReport.attemptCount == Settings::MAXIMUM_RETRY_COUNT + 1);
    REQUIRE(retryReport.lastAttemptTime == attemptTime);
    REQUIRE(retryReport.waitedTime == mockClock.getTime() - firstTime);
    REQUIRE(retryReport.lastRequestStatusType == Definitions::RequestStatusType::EXHAUSTED);
    const uint64_t secondResendCount = secondDelay == 0ms ? 1 : 0;
    REQUIRE(requestClient->getSocket().getOutgoingMessageCounter() == sentCount + secondResendCount);
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Late response while the request waits for its next attempt completes it",
                 "[RequestClient][testLateResponse]")
{
    // let the request time out
    REQUIRE(firstServer->open(firstEndpoint));
    firstServer->setSilent(true);
    createClient({firstEndpoint});
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {3}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
    mockClock.advanceTime(Settings::REQUEST_TIMEOUT_MSEC);
    requestClient->maintain(mockClock.getTime());

    // a response with the id of the request is handed in while it waits for its delay
    std::vector<zmq::message_t> frames = getResponseFrames(TestMessageType, requestId, {3});
    REQUIRE(requestClient->onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);
    REQUIRE(requestHandler.responses.size() == static_cast<size_t>(1));
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));

    // nothing is sent again and no report follows
    const uint64_t sentCount = requestClient->getSocket().getOutgoingMessageCounter();
    mockClock.advanceTime(Settings::RETRY_MAXIMUM_DELAY_MSEC + Settings::REQUEST_TIMEOUT_MSEC);
    requestClient->maintain(mockClock.getTime());
    REQUIRE(requestHandler.retryReports.empty());
    REQUIRE(requestClient->getSocket().getOutgoingMessageCounter() == sentCount);
    REQUIRE(requestClient->getReopenCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Request that is answered at its last attempt reports no exhaustion",
                 "[RequestClient][testAnsweredAtLastAttempt]")
{
    // the server drops the replies of four attempts and answers the fifth
    REQUIRE(firstServer->open(firstEndpoint));
    firstServer->setDropCount(Settings::MAXIMUM_RETRY_COUNT);
    createClient({firstEndpoint});
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {8}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
    for (size_t retry = 0; retry < Settings::MAXIMUM_RETRY_COUNT; ++retry) {
        CAPTURE(retry);
        REQUIRE(waitForRequests(*firstServer, retry + 1));
        mockClock.advanceTime(Settings::REQUEST_TIMEOUT_MSEC);
        requestClient->maintain(mockClock.getTime());
        mockClock.advanceTime(Settings::RETRY_MAXIMUM_DELAY_MSEC);
        requestClient->maintain(mockClock.getTime());
    }

    // the fifth attempt is answered
    REQUIRE(TestSupport::waitFor([this]() {
        pump();
        return requestHandler.responses.size() == static_cast<size_t>(1);
    }));
    REQUIRE(requestHandler.retryReports.empty());
    REQUIRE(requestHandler.responses.at(0).requestId == requestId);
    REQUIRE(firstServer->getReceivedRequestIds().size() == Settings::MAXIMUM_RETRY_COUNT + 1);
}

TEST_CASE_METHOD(TestRequestClient,
                 "Close reports every pending request as cancelled",
                 "[RequestClient][testClose]")
{
    // two requests in flight
    REQUIRE(firstServer->open(firstEndpoint));
    firstServer->setSilent(true);
    createClient({firstEndpoint});
    uint64_t firstId = 0;
    uint64_t secondId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, firstId)
            == Definitions::RequestStatusType::UNKNOWN);
    mockClock.advanceTime(100ms);
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, secondId)
            == Definitions::RequestStatusType::UNKNOWN);
    mockClock.advanceTime(50ms);

    // close the client
    requestClient->close();
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));
    REQUIRE_FALSE(requestClient->getSocket().getOpened());
    REQUIRE(requestClient->getEndpoint().empty());

    // check the reports
    REQUIRE(requestHandler.retryReports.size() == static_cast<size_t>(2));
    REQUIRE(requestHandler.retryReports.at(0).requestId == firstId);
    REQUIRE(requestHandler.retryReports.at(0).lastRequestStatusType
            == Definitions::RequestStatusType::CANCELLED);
    REQUIRE(requestHandler.retryReports.at(0).attemptCount == static_cast<uint32_t>(1));
    REQUIRE(requestHandler.retryReports.at(0).waitedTime == 150ms);
    REQUIRE(requestHandler.retryReports.at(1).requestId == secondId);
    REQUIRE(requestHandler.retryReports.at(1).waitedTime == 50ms);
    REQUIRE(requestHandler.retryReports.at(1).endpoints
            == std::vector<std::string>({firstEndpoint}));

    // a closed client takes no request, closing twice reports nothing more
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, requestId)
            == Definitions::RequestStatusType::REJECTED);
    requestClient->close();
    REQUIRE(requestHandler.retryReports.size() == static_cast<size_t>(2));
    requestClient->maintain(mockClock.getTime() + 1h);
    REQUIRE(requestHandler.retryReports.size() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Client can be opened again after close",
                 "[RequestClient][testOpenAgain]")
{
    // close and open the client
    REQUIRE(firstServer->open(firstEndpoint));
    createClient({firstEndpoint});
    requestClient->close();
    REQUIRE(requestClient->open() == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(requestClient->getEndpoint() == firstEndpoint);

    // it works as before
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {1}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(TestSupport::waitFor([this]() {
        pump();
        return requestHandler.responses.size() == static_cast<size_t>(1);
    }));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Client refuses requests before it is open",
                 "[RequestClient][testNotOpened]")
{
    // client without a socket
    requestClient.reset(new RequestClient::RequestClient(*context,
                                                         mockClock,
                                                         requestHandler,
                                                         ClientName,
                                                         {firstEndpoint},
                                                         TestSeed));
    REQUIRE(requestClient->getEndpoint().empty());
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, requestId)
            == Definitions::RequestStatusType::REJECTED);
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));

    // maintain and close of a client that never opened do nothing
    mockClock.advanceTime(1h);
    requestClient->maintain(mockClock.getTime());
    requestClient->close();
    REQUIRE(requestHandler.retryReports.empty());
}

TEST_CASE_METHOD(TestRequestClient,
                 "Client without an endpoint does not open",
                 "[RequestClient][testNoEndpoint]")
{
    // open without a server to connect to
    requestClient.reset(new RequestClient::RequestClient(*context,
                                                         mockClock,
                                                         requestHandler,
                                                         ClientName,
                                                         {},
                                                         TestSeed));
    REQUIRE(requestClient->open() == Definitions::SocketStatusType::CONNECT_FAILED);
    REQUIRE_FALSE(requestClient->getSocket().getOpened());
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, requestId)
            == Definitions::RequestStatusType::REJECTED);
}

TEST_CASE_METHOD(TestRequestClient,
                 "Endpoint that libzmq refuses fails the open",
                 "[RequestClient][testBadEndpoint]")
{
    // connect to a text that is no endpoint
    requestClient.reset(new RequestClient::RequestClient(*context,
                                                         mockClock,
                                                         requestHandler,
                                                         ClientName,
                                                         {"not an endpoint"},
                                                         TestSeed));
    REQUIRE(requestClient->open() == Definitions::SocketStatusType::CONNECT_FAILED);

    // the socket stays closed, so the client takes no request
    REQUIRE_FALSE(requestClient->getSocket().getOpened());
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, requestId)
            == Definitions::RequestStatusType::REJECTED);
}

TEST_CASE_METHOD(TestRequestClient,
                 "Body above the limit of the envelope is rejected and not remembered",
                 "[RequestClient][testBodyTooLarge]")
{
    // send a body that is one byte too large
    REQUIRE(firstServer->open(firstEndpoint));
    createClient({firstEndpoint});
    const std::vector<uint8_t> body(Settings::MaximumBinarySize + 1, 0);
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, body, requestId)
            == Definitions::RequestStatusType::REJECTED);
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));
    REQUIRE(requestId == static_cast<uint64_t>(0));

    // the next request still gets the first id
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(requestId == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Thread that does not own the socket can not send a request",
                 "[RequestClient][testWrongThread]")
{
    // another thread tries to send
    REQUIRE(firstServer->open(firstEndpoint));
    createClient({firstEndpoint});
    Definitions::RequestStatusType requestStatusType = Definitions::RequestStatusType::UNKNOWN;
    std::thread otherThread([this, &requestStatusType]() {
        uint64_t requestId = 0;
        requestStatusType = requestClient->sendRequest(TestMessageType, {}, requestId);
    });
    otherThread.join();

    // the socket refused it and the request was forgotten
    REQUIRE(requestStatusType == Definitions::RequestStatusType::REJECTED);
    REQUIRE(requestClient->getPendingCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestRequestClient,
                 "Same seed gives the same attempt times on two clients",
                 "[RequestClient][testSameSeed]")
{
    // two clients that talk to a silent server with the same seed
    REQUIRE(firstServer->open(firstEndpoint));
    firstServer->setSilent(true);
    createClient({firstEndpoint});
    MockRequestHandler secondHandler;
    RequestClient::RequestClient secondClient(*context,
                                              mockClock,
                                              secondHandler,
                                              SecondClientName,
                                              {firstEndpoint},
                                              TestSeed);
    REQUIRE(secondClient.open() == Definitions::SocketStatusType::CONNECTED);
    uint64_t firstId = 0;
    uint64_t secondId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, firstId)
            == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(secondClient.sendRequest(TestMessageType, {}, secondId)
            == Definitions::RequestStatusType::UNKNOWN);

    // run both until their reports
    size_t stepCount = 0;
    while ((requestHandler.retryReports.empty() || secondHandler.retryReports.empty())
           && stepCount < 100) {
        mockClock.advanceTime(250ms);
        requestClient->maintain(mockClock.getTime());
        secondClient.maintain(mockClock.getTime());
        ++stepCount;
    }

    // the reports agree on every time
    REQUIRE(requestHandler.retryReports.size() == static_cast<size_t>(1));
    REQUIRE(secondHandler.retryReports.size() == static_cast<size_t>(1));
    REQUIRE(requestHandler.retryReports.at(0).lastAttemptTime
            == secondHandler.retryReports.at(0).lastAttemptTime);
    REQUIRE(requestHandler.retryReports.at(0).waitedTime
            == secondHandler.retryReports.at(0).waitedTime);
    secondClient.close();
}

TEST_CASE_METHOD(TestRequestClient,
                 "Destroying the client closes its socket without reports",
                 "[RequestClient][testDestructor]")
{
    // destroy a client with a request in flight
    REQUIRE(firstServer->open(firstEndpoint));
    createClient({firstEndpoint});
    uint64_t requestId = 0;
    REQUIRE(requestClient->sendRequest(TestMessageType, {}, requestId)
            == Definitions::RequestStatusType::UNKNOWN);
    requestClient.reset(nullptr);
    REQUIRE(requestHandler.retryReports.empty());
}
