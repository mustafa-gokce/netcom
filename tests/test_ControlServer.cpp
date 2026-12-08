#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.hpp>
#include <zmq_addon.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/ControlClient.h"
#include "../patterns/include/ControlHandler.h"
#include "../patterns/include/ControlServer.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/GenericWorker.h"
#include "../transport/include/Socket.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

class MockControlHandler final : public ControlHandler::ControlHandler
{
public:
    /*
     * Mock control handler that records the commands it was asked and fills a response for each of them.
     * Its counters are atomic, the server of a test may run in a thread of its own.
     */
    MockControlHandler()
        : ControlHandler::ControlHandler()
        , responseFilled(true)
        , responseLarge(false)
        , requestCount(0)
        , stopCount(0)
        , lastControlCommandType(ControlMessages::ControlCommandType::UNKNOWN)
    {}
    ~MockControlHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockControlHandler(const MockControlHandler &) = delete;
    MockControlHandler &operator=(const MockControlHandler &) = delete;

    // delete move constructor and move assignment operator
    MockControlHandler(MockControlHandler &&) = delete;
    MockControlHandler &operator=(MockControlHandler &&) = delete;

public:
    /*
     * Listen for a control request, keep track of it and fill the response of its command.
     */
    void onReceivedControlRequest(const ControlMessages::ControlRequest &controlRequest,
                                  ControlMessages::ControlResponse &controlResponse) final
    {
        // keep track of the request
        const uint64_t callNumber = ++this->requestCount;
        this->lastControlCommandType = controlRequest.getControlCommandType();

        // a handler that forgets its response is a defect that the server must survive
        if (!this->responseFilled) {
            return;
        }

        // a response that fits into a message but not into the body of an envelope
        if (this->responseLarge) {
            controlResponse = this->getLargeResponse();
            return;
        }

        // fill the response of the command
        switch (controlRequest.getControlCommandType()) {
        case ControlMessages::ControlCommandType::STATISTICS: {
            controlResponse
                = ControlMessages::ControlResponse(ControlMessages::ControlCommandType::STATISTICS,
                                                   "Running",
                                                   {{"requests", callNumber},
                                                    {"stops", this->stopCount}});
            break;
        }
        case ControlMessages::ControlCommandType::STOP: {
            ++this->stopCount;
            controlResponse
                = ControlMessages::ControlResponse(ControlMessages::ControlCommandType::STOP,
                                                   "Stopping",
                                                   std::vector<ControlMessages::ControlStatistic>());
            break;
        }
        case ControlMessages::ControlCommandType::STATUS:
        case ControlMessages::ControlCommandType::UNKNOWN:
        default: {
            controlResponse
                = ControlMessages::ControlResponse(controlRequest.getControlCommandType(),
                                                   "Running",
                                                   std::vector<ControlMessages::ControlStatistic>());
            break;
        }
        }
    }

    /*
     * Get a valid statistics response whose bytes are above the maximum binary size of an envelope body.
     */
    [[nodiscard]] static ControlMessages::ControlResponse getLargeResponse()
    {
        // add counters with long names until the response no longer fits into an envelope
        static constexpr size_t nameSize = 100;
        std::vector<ControlMessages::ControlStatistic> controlStatistics;
        ControlMessages::ControlResponse controlResponse;
        while (controlResponse.getBytes().size() <= Settings::MaximumBinarySize) {
            controlStatistics.push_back({std::string(nameSize, 'n'), controlStatistics.size()});
            controlResponse
                = ControlMessages::ControlResponse(ControlMessages::ControlCommandType::STATISTICS,
                                                   "Running",
                                                   controlStatistics);
        }
        return controlResponse;
    }

public:
    /*
     * Get the number of requests that reached the handler.
     */
    [[nodiscard]] uint64_t getRequestCount() const
    {
        // expose the counter
        return this->requestCount;
    }

    /*
     * Get the number of STOP requests that reached the handler.
     */
    [[nodiscard]] uint64_t getStopCount() const
    {
        // expose the counter
        return this->stopCount;
    }

    /*
     * Get the command of the last request.
     */
    [[nodiscard]] ControlMessages::ControlCommandType getLastControlCommandType() const
    {
        // expose the command
        return this->lastControlCommandType;
    }

    /*
     * Set whether the handler fills the response of a request.
     */
    void setResponseFilled(const bool responseFilled)
    {
        // set whether the response is filled
        this->responseFilled = responseFilled;
    }

    /*
     * Set whether the handler fills a response that is too large for an envelope.
     */
    void setResponseLarge(const bool responseLarge)
    {
        // set whether the response is large
        this->responseLarge = responseLarge;
    }

private:
    std::atomic<bool> responseFilled;   // handler fills the response of a request
    std::atomic<bool> responseLarge;    // handler fills a response too large for an envelope
    std::atomic<uint64_t> requestCount; // requests that reached the handler
    std::atomic<uint64_t> stopCount;    // STOP requests that reached the handler
    std::atomic<ControlMessages::ControlCommandType>
        lastControlCommandType; // command of the last request
};

class MockServerWorker final : public GenericWorker::GenericWorker
{
public:
    /*
     * Mock program that owns a control server in the reactor of its thread and binds it to an endpoint.
     * Its destructor stops the thread, as every leaf worker must do.
     */
    explicit MockServerWorker(Context::Context &context,
                              const Clock::Clock &clock,
                              MockControlHandler &controlHandler,
                              const std::string &endpoint)
        : GenericWorker::GenericWorker(context, clock, "control worker")
        , endpointLock()
        , controlServer(context, clock, controlHandler, "control server")
        , requestedEndpoint(endpoint)
        , boundEndpoint()
    {}
    ~MockServerWorker() final
    {
        // NOTE: the thread uses the members of this class, so it must end before they are destroyed
        this->stop();
    }

    // delete copy constructor and copy assignment operator
    MockServerWorker(const MockServerWorker &) = delete;
    MockServerWorker &operator=(const MockServerWorker &) = delete;

    // delete move constructor and move assignment operator
    MockServerWorker(MockServerWorker &&) = delete;
    MockServerWorker &operator=(MockServerWorker &&) = delete;

public:
    /*
     * Get the endpoint that the server bound, with the port of the system.
     */
    [[nodiscard]] std::string getBoundEndpoint() const
    {
        // expose a copy under the lock
        const std::lock_guard<std::mutex> locker(this->endpointLock);
        return this->boundEndpoint;
    }

    /*
     * Get the number of requests that the server answered, read after the thread ended.
     */
    [[nodiscard]] uint64_t getRequestCount() const
    {
        // expose the counter of the server, which belongs to the thread of the worker
        return this->controlServer.getRequestCount();
    }

protected:
    /*
     * Open and bind the server in the thread of the worker.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final
    {
        // server must bind
        if (this->controlServer.open(this->requestedEndpoint)
            != Definitions::SocketStatusType::BOUND) {
            return false;
        }

        // keep the endpoint under the lock
        {
            const std::lock_guard<std::mutex> locker(this->endpointLock);
            this->boundEndpoint = this->controlServer.getEndpoint();
        }

        // watch the socket
        [[maybe_unused]] const size_t socketIndex = reactor.addSocket(
            this->controlServer.getSocket());
        return true;
    }

    /*
     * Close the server in the thread of the worker.
     */
    void closeSockets() final
    {
        // close the server
        this->controlServer.close();
    }

    /*
     * Hand the request to the server.
     */
    void onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                           std::vector<zmq::message_t> &frames) final
    {
        // the server answers every request
        [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
            = this->controlServer.onReceivedMessage(frames);
    }

    /*
     * Check the timers, the worker has none.
     */
    void maintain([[maybe_unused]] const std::chrono::milliseconds currentTime) final {}

private:
    mutable std::mutex endpointLock;            // lock of the bound endpoint
    ControlServer::ControlServer controlServer; // server of the thread
    const std::string requestedEndpoint;        // endpoint to bind
    std::string boundEndpoint;                  // endpoint that the server bound
};

} // namespace

class TestControlServer
{
public:
    /*
     * Control server test fixture.
     */
    TestControlServer()
        : hostClock()
        , context(nullptr)
        , controlHandler()
        , controlServer(nullptr)
        , peerSocket(nullptr)
        , lastMessageStatusType(Definitions::MessageStatusType::UNKNOWN)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize the server that the tests pump by hand
        this->controlServer.reset(new ControlServer::ControlServer(*this->context,
                                                                   this->hostClock,
                                                                   this->controlHandler,
                                                                   "control server"));

        // initialize the raw peer of the server, a DEALER like the client
        this->peerSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::DEALER, "peer client"));
    }
    ~TestControlServer()
    {
        // close peer socket
        this->peerSocket.reset(nullptr);

        // close control server
        this->controlServer.reset(nullptr);

        // close context
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestControlServer(const TestControlServer &other) = delete;
    TestControlServer &operator=(const TestControlServer &other) = delete;
    TestControlServer(TestControlServer &&other) noexcept = delete;
    TestControlServer &operator=(TestControlServer &&other) noexcept = delete;

    /*
     * Bind the server to a new in-process endpoint and connect the peer DEALER to it.
     */
    void openPair()
    {
        // bind the server and connect the peer
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("control");
        REQUIRE(this->controlServer->open(endpoint) == Definitions::SocketStatusType::BOUND);
        REQUIRE(this->peerSocket->open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->peerSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    }

    /*
     * Get a TCP endpoint that nobody serves, a port that the system gave and that was given back.
     * An in-process endpoint that is never bound would stay a pending connection of the context.
     */
    [[nodiscard]] std::string getUnusedEndpoint()
    {
        // bind a wildcard port and give it back
        Socket::Socket bindSocket(*this->context, Definitions::SocketType::PULL, "port finder");
        REQUIRE(bindSocket.open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(bindSocket.bind(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);
        const std::string endpoint = bindSocket.getLastEndpoint();
        REQUIRE(bindSocket.unbind(endpoint) == Definitions::SocketStatusType::OPENED);
        return endpoint;
    }

    /*
     * Get the frame of some bytes.
     */
    [[nodiscard]] static zmq::message_t getFrame(const std::vector<uint8_t> &bytes)
    {
        // copy the bytes into the frame
        return zmq::message_t(bytes.data(), bytes.size());
    }

    /*
     * Get the envelope of a control request of a command, built the way the client builds it.
     */
    [[nodiscard]] static std::vector<uint8_t> getRequestBytes(
        const ControlMessages::ControlCommandType controlCommandType, const uint64_t requestId)
    {
        // wrap the request body
        static constexpr std::chrono::milliseconds sentTime = 4000ms;
        const ControlMessages::ControlRequest controlRequest(controlCommandType);
        const Envelope::Envelope envelope(Definitions::fromMessageType(
                                              Definitions::MessageType::CONTROL_REQUEST),
                                          requestId,
                                          sentTime,
                                          controlRequest.getBytes());
        REQUIRE(envelope.getValid());
        return envelope.getBytes();
    }

    /*
     * Send the frames after the empty delimiter from the peer DEALER and let the server handle the request.
     * Get the frames of the reply without the delimiter.
     */
    [[nodiscard]] std::vector<zmq::message_t> exchange(
        const std::vector<std::vector<uint8_t>> &payloads)
    {
        // send the delimiter and the payload frames
        std::vector<zmq::message_t> frames;
        frames.emplace_back();
        std::for_each(payloads.cbegin(),
                      payloads.cend(),
                      [&frames](const std::vector<uint8_t> &payload) {
                          // add the frame of the payload
                          frames.push_back(getFrame(payload));
                      });
        REQUIRE(this->peerSocket->send(frames, true) == Definitions::SocketStatusType::SENT);

        // the server receives the request and hands it to its method, as its owner does
        std::vector<zmq::message_t> requestFrames;
        REQUIRE(TestSupport::waitFor([this, &requestFrames]() {
            return this->controlServer->getSocket().receive(requestFrames, true)
                   == Definitions::SocketStatusType::RECEIVED;
        }));
        this->lastMessageStatusType = this->controlServer->onReceivedMessage(requestFrames);

        // the peer receives the reply with the delimiter in front
        std::vector<zmq::message_t> replyFrames;
        REQUIRE(TestSupport::waitFor([this, &replyFrames]() {
            return this->peerSocket->receive(replyFrames, true)
                   == Definitions::SocketStatusType::RECEIVED;
        }));
        REQUIRE(replyFrames.size() >= static_cast<size_t>(1));
        REQUIRE(replyFrames.at(0).size() == static_cast<size_t>(0));
        replyFrames.erase(replyFrames.begin());
        return replyFrames;
    }

    /*
     * Decode the one frame of a reply into its envelope.
     */
    [[nodiscard]] static Envelope::Envelope getEnvelope(
        const std::vector<zmq::message_t> &replyFrames)
    {
        // reply must be one frame
        REQUIRE(replyFrames.size() == static_cast<size_t>(1));
        Envelope::Envelope envelope;
        REQUIRE(Envelope::readEnvelope(replyFrames.at(0).data<uint8_t>(),
                                       replyFrames.at(0).size(),
                                       envelope)
                == Definitions::MessageStatusType::DECODED);
        return envelope;
    }

    /*
     * Check that a reply is an error response with a reason and the request id of the refused request.
     */
    static void requireErrorResponse(const std::vector<zmq::message_t> &replyFrames,
                                     const Definitions::MessageStatusType refusedMessageStatusType,
                                     const uint64_t requestId)
    {
        // envelope must say error response and repeat the request id
        const Envelope::Envelope envelope = getEnvelope(replyFrames);
        REQUIRE(envelope.getMessageType()
                == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE));
        REQUIRE(envelope.getRequestId() == requestId);

        // body must name the reason
        const ControlMessages::ErrorResponse errorResponse(envelope.getBody().data(),
                                                           envelope.getBody().size());
        REQUIRE(errorResponse.getValid());
        REQUIRE(errorResponse.getRefusedMessageStatusType() == refusedMessageStatusType);
        REQUIRE(errorResponse.getRequestId() == requestId);
    }

    /*
     * Ask a control request through a new control client of the calling thread and get the result.
     */
    [[nodiscard]] Definitions::RequestStatusType askThroughClient(
        const std::string &endpoint,
        const ControlMessages::ControlCommandType controlCommandType,
        ControlMessages::ControlResponse &controlResponse)
    {
        // the client opens its socket in the calling thread
        ControlClient::ControlClient controlClient(*this->context,
                                                   this->hostClock,
                                                   "control client");
        if (controlClient.open(endpoint) != Definitions::SocketStatusType::CONNECTED) {
            return Definitions::RequestStatusType::UNKNOWN;
        }

        // ask and wait for the answer
        return controlClient.sendControlRequest(controlCommandType,
                                                controlResponse,
                                                Settings::TEST_WAIT_TIMEOUT_MSEC);
    }

protected:
    HostClock::HostClock hostClock;            // clock of the server and the clients
    std::unique_ptr<Context::Context> context; // context of the sockets
    MockControlHandler controlHandler;         // handler of the server
    std::unique_ptr<ControlServer::ControlServer> controlServer; // server under test
    std::unique_ptr<Socket::Socket> peerSocket;           // DEALER that sends the frames of a test
    Definitions::MessageStatusType lastMessageStatusType; // result of the last handled request
};

TEST_CASE_METHOD(TestControlServer,
                 "Server binds a new endpoint and refuses a second server on it",
                 "[ControlServer][testOpen]")
{
    // a new server has no endpoint and has answered nothing
    REQUIRE(controlServer->getEndpoint().empty());
    REQUIRE(controlServer->getRequestCount() == static_cast<uint64_t>(0));
    REQUIRE_FALSE(controlServer->getSocket().getOpened());

    // bind a wildcard TCP endpoint and read the port back
    REQUIRE(controlServer->open(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    REQUIRE(controlServer->getSocket().getOpened());
    REQUIRE(controlServer->getSocket().getSocketType() == Definitions::SocketType::REP);
    const std::string endpoint = controlServer->getEndpoint();
    REQUIRE(endpoint.find("tcp://127.0.0.1:") == static_cast<size_t>(0));
    REQUIRE(endpoint.find('*') == std::string::npos);

    // a second server on the same endpoint can not bind and stays closed
    ControlServer::ControlServer secondServer(*context, hostClock, controlHandler, "second server");
    REQUIRE(secondServer.open(endpoint) == Definitions::SocketStatusType::BIND_FAILED);
    REQUIRE_FALSE(secondServer.getSocket().getOpened());

    // close frees the endpoint, a closed server may close again
    controlServer->close();
    REQUIRE_FALSE(controlServer->getSocket().getOpened());
    controlServer->close();
}

TEST_CASE_METHOD(TestControlServer,
                 "Status request gets a response with the request id of the request",
                 "[ControlServer][testStatus]")
{
    // ask for the status
    openPair();
    const std::vector<zmq::message_t> replyFrames = exchange(
        {getRequestBytes(ControlMessages::ControlCommandType::STATUS, 7)});
    REQUIRE(lastMessageStatusType == Definitions::MessageStatusType::DECODED);

    // check the envelope
    const Envelope::Envelope envelope = getEnvelope(replyFrames);
    REQUIRE(envelope.getMessageType()
            == Definitions::fromMessageType(Definitions::MessageType::CONTROL_RESPONSE));
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(7));
    REQUIRE(envelope.getSentTime().count() > 0);

    // check the response
    const ControlMessages::ControlResponse controlResponse(envelope.getBody().data(),
                                                           envelope.getBody().size());
    REQUIRE(controlResponse.getValid());
    REQUIRE(controlResponse.getControlCommandType() == ControlMessages::ControlCommandType::STATUS);
    REQUIRE(controlResponse.getStatusText() == "Running");
    REQUIRE(controlResponse.getControlStatistics().empty());

    // check the handler and the counter
    REQUIRE(controlHandler.getRequestCount() == static_cast<uint64_t>(1));
    REQUIRE(controlHandler.getLastControlCommandType()
            == ControlMessages::ControlCommandType::STATUS);
    REQUIRE(controlServer->getRequestCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestControlServer,
                 "Statistics request gets the named counters of the handler",
                 "[ControlServer][testStatistics]")
{
    // ask twice, the handler counts its calls
    openPair();
    const std::vector<zmq::message_t> firstFrames = exchange(
        {getRequestBytes(ControlMessages::ControlCommandType::STATISTICS, 1)});
    const std::vector<zmq::message_t> secondFrames = exchange(
        {getRequestBytes(ControlMessages::ControlCommandType::STATISTICS, 2)});

    // check the second response
    const Envelope::Envelope envelope = getEnvelope(secondFrames);
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(2));
    const ControlMessages::ControlResponse controlResponse(envelope.getBody().data(),
                                                           envelope.getBody().size());
    REQUIRE(controlResponse.getValid());
    REQUIRE(controlResponse.getControlCommandType()
            == ControlMessages::ControlCommandType::STATISTICS);
    REQUIRE(controlResponse.getControlStatistics().size() == static_cast<size_t>(2));
    REQUIRE(controlResponse.getControlStatistics().at(0).name == "requests");
    REQUIRE(controlResponse.getControlStatistics().at(0).value == static_cast<uint64_t>(2));
    REQUIRE(controlResponse.getControlStatistics().at(1).name == "stops");
    REQUIRE(controlResponse.getControlStatistics().at(1).value == static_cast<uint64_t>(0));

    // the first response had the first count
    const Envelope::Envelope firstEnvelope = getEnvelope(firstFrames);
    const ControlMessages::ControlResponse firstResponse(firstEnvelope.getBody().data(),
                                                         firstEnvelope.getBody().size());
    REQUIRE(firstResponse.getControlStatistics().at(0).value == static_cast<uint64_t>(1));
    REQUIRE(controlServer->getRequestCount() == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestControlServer,
                 "Stop request is answered after the handler saw it",
                 "[ControlServer][testStop]")
{
    // ask to stop
    openPair();
    const std::vector<zmq::message_t> replyFrames = exchange(
        {getRequestBytes(ControlMessages::ControlCommandType::STOP, 3)});

    // the response is the last word of the program
    const Envelope::Envelope envelope = getEnvelope(replyFrames);
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(3));
    const ControlMessages::ControlResponse controlResponse(envelope.getBody().data(),
                                                           envelope.getBody().size());
    REQUIRE(controlResponse.getValid());
    REQUIRE(controlResponse.getControlCommandType() == ControlMessages::ControlCommandType::STOP);
    REQUIRE(controlResponse.getStatusText() == "Stopping");
    REQUIRE(controlHandler.getStopCount() == static_cast<uint64_t>(1));
    REQUIRE(controlServer->getRequestCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestControlServer,
                 "Request that is no envelope gets an error response and the server goes on",
                 "[ControlServer][testNotAnEnvelope]")
{
    // a frame of garbage, the request id is unknown so it is zero
    openPair();
    const std::vector<uint8_t> garbage = {0xC1, 0xFF, 0x00};
    const std::vector<zmq::message_t> garbageFrames = exchange({garbage});
    REQUIRE_FALSE(lastMessageStatusType == Definitions::MessageStatusType::DECODED);
    requireErrorResponse(garbageFrames, lastMessageStatusType, 0);

    // a frame without bytes
    const std::vector<zmq::message_t> emptyFrames = exchange({std::vector<uint8_t>()});
    REQUIRE_FALSE(lastMessageStatusType == Definitions::MessageStatusType::DECODED);
    requireErrorResponse(emptyFrames, lastMessageStatusType, 0);

    // the server did not stall and answers the next request
    const std::vector<zmq::message_t> replyFrames = exchange(
        {getRequestBytes(ControlMessages::ControlCommandType::STATUS, 9)});
    REQUIRE(lastMessageStatusType == Definitions::MessageStatusType::DECODED);
    REQUIRE(getEnvelope(replyFrames).getRequestId() == static_cast<uint64_t>(9));

    // the refused requests are no answered control requests, and the handler never saw them
    REQUIRE(controlServer->getRequestCount() == static_cast<uint64_t>(1));
    REQUIRE(controlHandler.getRequestCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestControlServer,
                 "Truncated envelope is refused as truncated",
                 "[ControlServer][testTruncated]")
{
    // cut the last bytes of a valid request
    openPair();
    std::vector<uint8_t> bytes = getRequestBytes(ControlMessages::ControlCommandType::STATUS, 5);
    bytes.resize(bytes.size() - 2);
    requireErrorResponse(exchange({bytes}), Definitions::MessageStatusType::TRUNCATED, 0);
    REQUIRE(lastMessageStatusType == Definitions::MessageStatusType::TRUNCATED);
    REQUIRE(controlHandler.getRequestCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestControlServer,
                 "Request with an unsupported version is refused with its reason",
                 "[ControlServer][testUnsupportedVersion]")
{
    // the version is the first element of the envelope array
    openPair();
    std::vector<uint8_t> bytes = getRequestBytes(ControlMessages::ControlCommandType::STATUS, 5);
    REQUIRE(bytes.size() > static_cast<size_t>(1));
    ++bytes.at(1);
    const std::vector<zmq::message_t> replyFrames = exchange({bytes});
    REQUIRE(lastMessageStatusType == Definitions::MessageStatusType::UNSUPPORTED_VERSION);
    requireErrorResponse(replyFrames, Definitions::MessageStatusType::UNSUPPORTED_VERSION, 0);
    REQUIRE(controlHandler.getRequestCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestControlServer,
                 "Request of two frames is refused and the REP socket does not stall",
                 "[ControlServer][testTwoFrames]")
{
    // a client that sends a multipart request
    openPair();
    const std::vector<uint8_t> bytes = getRequestBytes(ControlMessages::ControlCommandType::STATUS,
                                                       4);
    requireErrorResponse(exchange({bytes, bytes}),
                         Definitions::MessageStatusType::MALFORMED_PAYLOAD,
                         0);
    REQUIRE(lastMessageStatusType == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(controlHandler.getRequestCount() == static_cast<uint64_t>(0));

    // the next request works
    const std::vector<zmq::message_t> replyFrames = exchange({bytes});
    REQUIRE(lastMessageStatusType == Definitions::MessageStatusType::DECODED);
    REQUIRE(getEnvelope(replyFrames).getRequestId() == static_cast<uint64_t>(4));
}

TEST_CASE_METHOD(TestControlServer,
                 "Request without frames gets an error response without a request id",
                 "[ControlServer][testNoFrames]")
{
    // the reactor hands a request that its socket dropped for the frame count over without frames
    openPair();
    std::vector<zmq::message_t> frames;
    frames.emplace_back();
    frames.push_back(getFrame(getRequestBytes(ControlMessages::ControlCommandType::STATUS, 6)));
    REQUIRE(peerSocket->send(frames, true) == Definitions::SocketStatusType::SENT);
    std::vector<zmq::message_t> requestFrames;
    REQUIRE(TestSupport::waitFor([this, &requestFrames]() {
        return controlServer->getSocket().receive(requestFrames, true)
               == Definitions::SocketStatusType::RECEIVED;
    }));
    requestFrames.clear();
    REQUIRE(controlServer->onReceivedMessage(requestFrames)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // the peer gets the error response without a request id
    std::vector<zmq::message_t> replyFrames;
    REQUIRE(TestSupport::waitFor([this, &replyFrames]() {
        return peerSocket->receive(replyFrames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(replyFrames.size() == static_cast<size_t>(2));
    replyFrames.erase(replyFrames.begin());
    requireErrorResponse(replyFrames, Definitions::MessageStatusType::MALFORMED_PAYLOAD, 0);
    REQUIRE(controlHandler.getRequestCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestControlServer,
                 "Request above the frame count gets an error response and the server goes on",
                 "[ControlServer][testTooManyFrames]")
{
    // the server runs in the reactor of a worker, as in a program
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("frames");
    MockServerWorker worker(*context, hostClock, controlHandler, endpoint);
    REQUIRE(worker.start());

    // a plain libzmq DEALER sends the delimiter and one frame more than the frame count
    zmq::socket_t plainSocket(context->getContext(), zmq::socket_type::dealer);
    plainSocket.set(zmq::sockopt::linger, 0);
    plainSocket.connect(endpoint);
    const std::vector<uint8_t> bytes = getRequestBytes(ControlMessages::ControlCommandType::STATUS,
                                                       8);
    std::vector<zmq::message_t> frames;
    frames.emplace_back();
    while (frames.size() < Settings::MaximumFrameCount + 2) {
        frames.push_back(getFrame(bytes));
    }
    REQUIRE(zmq::send_multipart(plainSocket, frames).has_value());

    // the server answers the dropped request with an error response, a REP stalls without one
    std::vector<zmq::message_t> replyFrames;
    REQUIRE(TestSupport::waitFor([&plainSocket, &replyFrames]() {
        return zmq::recv_multipart(plainSocket,
                                   std::back_inserter(replyFrames),
                                   zmq::recv_flags::dontwait)
            .has_value();
    }));
    REQUIRE(replyFrames.size() == static_cast<size_t>(2));
    REQUIRE(replyFrames.at(0).size() == static_cast<size_t>(0));
    replyFrames.erase(replyFrames.begin());
    requireErrorResponse(replyFrames, Definitions::MessageStatusType::MALFORMED_PAYLOAD, 0);
    plainSocket.close();

    // the next client is answered
    ControlMessages::ControlResponse controlResponse;
    REQUIRE(askThroughClient(endpoint, ControlMessages::ControlCommandType::STATUS, controlResponse)
            == Definitions::RequestStatusType::ANSWERED);
    REQUIRE(controlHandler.getRequestCount() == static_cast<uint64_t>(1));
    worker.stop();
    REQUIRE(worker.getRequestCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestControlServer,
                 "Message of another type is refused with the request id of its envelope",
                 "[ControlServer][testWrongMessageType]")
{
    // a heartbeat envelope sent to the control endpoint
    openPair();
    static constexpr std::chrono::milliseconds sentTime = 4000ms;
    const ControlMessages::HeartbeatMessage heartbeatMessage("peer", 1);
    const Envelope::Envelope envelope(Definitions::fromMessageType(
                                          Definitions::MessageType::HEARTBEAT),
                                      11,
                                      sentTime,
                                      heartbeatMessage.getBytes());
    requireErrorResponse(exchange({envelope.getBytes()}),
                         Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE,
                         11);
    REQUIRE(lastMessageStatusType == Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
    REQUIRE(controlHandler.getRequestCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestControlServer,
                 "Control request with a bad body is refused with the request id of its envelope",
                 "[ControlServer][testBadBody]")
{
    // a control request type with a body that is no control request
    openPair();
    static constexpr std::chrono::milliseconds sentTime = 4000ms;
    const std::vector<uint8_t> bodyBytes = {0xC0};
    const Envelope::Envelope envelope(Definitions::fromMessageType(
                                          Definitions::MessageType::CONTROL_REQUEST),
                                      12,
                                      sentTime,
                                      bodyBytes);
    const std::vector<zmq::message_t> replyFrames = exchange({envelope.getBytes()});
    REQUIRE_FALSE(lastMessageStatusType == Definitions::MessageStatusType::DECODED);
    requireErrorResponse(replyFrames, lastMessageStatusType, 12);
    REQUIRE(controlHandler.getRequestCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestControlServer,
                 "Control request of an unknown command is refused before the handler",
                 "[ControlServer][testUnknownCommand]")
{
    // the codec builds a request of command zero, the server does not pass it on
    openPair();
    requireErrorResponse(exchange(
                             {getRequestBytes(ControlMessages::ControlCommandType::UNKNOWN, 13)}),
                         Definitions::MessageStatusType::MALFORMED_PAYLOAD,
                         13);
    REQUIRE(controlHandler.getRequestCount() == static_cast<uint64_t>(0));
    REQUIRE(controlServer->getRequestCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestControlServer,
                 "Handler that fills no response gets an error response, never silence",
                 "[ControlServer][testHandlerFillsNothing]")
{
    // a handler with a defect
    openPair();
    controlHandler.setResponseFilled(false);
    requireErrorResponse(exchange(
                             {getRequestBytes(ControlMessages::ControlCommandType::STATUS, 14)}),
                         Definitions::MessageStatusType::BUSY,
                         14);
    REQUIRE(lastMessageStatusType == Definitions::MessageStatusType::BUSY);
    REQUIRE(controlHandler.getRequestCount() == static_cast<uint64_t>(1));
    REQUIRE(controlServer->getRequestCount() == static_cast<uint64_t>(0));

    // the server answers again when the handler works
    controlHandler.setResponseFilled(true);
    const std::vector<zmq::message_t> replyFrames = exchange(
        {getRequestBytes(ControlMessages::ControlCommandType::STATUS, 15)});
    REQUIRE(getEnvelope(replyFrames).getMessageType()
            == Definitions::fromMessageType(Definitions::MessageType::CONTROL_RESPONSE));
}

TEST_CASE_METHOD(TestControlServer,
                 "Response too large for an envelope is replaced by an error response",
                 "[ControlServer][testResponseTooLarge]")
{
    // the response of the handler is valid but no envelope can carry it
    openPair();
    const ControlMessages::ControlResponse largeResponse = MockControlHandler::getLargeResponse();
    REQUIRE(largeResponse.getValid());
    REQUIRE(largeResponse.getBytes().size() > Settings::MaximumBinarySize);
    controlHandler.setResponseLarge(true);

    // the peer gets a short error response with the request id instead of silence
    requireErrorResponse(exchange({getRequestBytes(ControlMessages::ControlCommandType::STATISTICS,
                                                   16)}),
                         Definitions::MessageStatusType::TOO_LARGE,
                         16);
    REQUIRE(controlHandler.getRequestCount() == static_cast<uint64_t>(1));
    REQUIRE(controlServer->getRequestCount() == static_cast<uint64_t>(0));

    // the server answers the next request
    controlHandler.setResponseLarge(false);
    const std::vector<zmq::message_t> replyFrames = exchange(
        {getRequestBytes(ControlMessages::ControlCommandType::STATUS, 17)});
    REQUIRE(getEnvelope(replyFrames).getRequestId() == static_cast<uint64_t>(17));
    REQUIRE(controlServer->getRequestCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestControlServer,
                 "Server that is not open answers nothing and does not crash",
                 "[ControlServer][testNotOpen]")
{
    // a request handed to a closed server finds no socket for its reply
    const std::vector<uint8_t> bytes = getRequestBytes(ControlMessages::ControlCommandType::STATUS,
                                                       1);
    std::vector<zmq::message_t> frames;
    frames.push_back(getFrame(bytes));
    REQUIRE(controlServer->onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);
    REQUIRE(controlServer->getRequestCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestControlServer,
                 "Control server answers a control client over TCP in a thread of its own",
                 "[ControlServer][testClientRoundTrip]")
{
    // the worker owns the server
    MockServerWorker worker(*context, hostClock, controlHandler, TestSupport::getWildcardEndpoint());
    REQUIRE(worker.start());
    const std::string endpoint = worker.getBoundEndpoint();
    REQUIRE(endpoint.find("tcp://127.0.0.1:") == static_cast<size_t>(0));

    // the client connects and asks the three questions
    ControlClient::ControlClient controlClient(*context, hostClock, "control client");
    REQUIRE(controlClient.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(controlClient.getEndpoint() == endpoint);
    ControlMessages::ControlResponse controlResponse;
    REQUIRE(controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATUS,
                                             controlResponse,
                                             Settings::TEST_WAIT_TIMEOUT_MSEC)
            == Definitions::RequestStatusType::ANSWERED);
    REQUIRE(controlResponse.getControlCommandType() == ControlMessages::ControlCommandType::STATUS);
    REQUIRE(controlResponse.getStatusText() == "Running");
    REQUIRE(controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATISTICS,
                                             controlResponse,
                                             Settings::TEST_WAIT_TIMEOUT_MSEC)
            == Definitions::RequestStatusType::ANSWERED);
    REQUIRE(controlResponse.getControlStatistics().size() == static_cast<size_t>(2));
    REQUIRE(controlResponse.getControlStatistics().at(0).value == static_cast<uint64_t>(2));
    REQUIRE(controlClient.sendControlRequest(ControlMessages::ControlCommandType::STOP,
                                             controlResponse,
                                             Settings::TEST_WAIT_TIMEOUT_MSEC)
            == Definitions::RequestStatusType::ANSWERED);
    REQUIRE(controlResponse.getControlCommandType() == ControlMessages::ControlCommandType::STOP);
    REQUIRE(controlResponse.getStatusText() == "Stopping");
    REQUIRE(controlHandler.getStopCount() == static_cast<uint64_t>(1));

    // the server of the thread counted its answers once the thread ended
    worker.stop();
    REQUIRE(worker.getRequestCount() == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestControlServer,
                 "Control client times out when no server listens",
                 "[ControlServer][testClientTimeout]")
{
    // connect to an endpoint without a server, the connect itself succeeds
    ControlClient::ControlClient controlClient(*context, hostClock, "control client");
    REQUIRE(controlClient.open(getUnusedEndpoint()) == Definitions::SocketStatusType::CONNECTED);

    // the request waits for its timeout on the clock of the client and no longer
    static constexpr std::chrono::milliseconds requestTimeout = 150ms;
    ControlMessages::ControlResponse controlResponse;
    const std::chrono::milliseconds startTime = hostClock.getTime();
    REQUIRE(controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATUS,
                                             controlResponse,
                                             requestTimeout)
            == Definitions::RequestStatusType::TIMED_OUT);
    const std::chrono::milliseconds waitedTime = hostClock.getTime() - startTime;
    CAPTURE(waitedTime.count());
    REQUIRE(waitedTime >= requestTimeout);
    REQUIRE(waitedTime < Settings::TEST_WAIT_TIMEOUT_MSEC);
    REQUIRE_FALSE(controlResponse.getValid());
}

TEST_CASE_METHOD(TestControlServer,
                 "Control client with a zero timeout does not wait",
                 "[ControlServer][testClientZeroTimeout]")
{
    // no server and no time
    ControlClient::ControlClient controlClient(*context, hostClock, "control client");
    REQUIRE(controlClient.open(getUnusedEndpoint()) == Definitions::SocketStatusType::CONNECTED);
    ControlMessages::ControlResponse controlResponse;
    REQUIRE(controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATUS,
                                             controlResponse,
                                             std::chrono::milliseconds::zero())
            == Definitions::RequestStatusType::TIMED_OUT);

    // a negative timeout counts as zero
    static constexpr std::chrono::milliseconds negativeTimeout = -5ms;
    REQUIRE(controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATUS,
                                             controlResponse,
                                             negativeTimeout)
            == Definitions::RequestStatusType::TIMED_OUT);
}

TEST_CASE_METHOD(TestControlServer,
                 "Control client drops the stale response of a request that timed out",
                 "[ControlServer][testClientStaleResponse]")
{
    // the first request times out because nobody listens yet, it waits in the queue of the client
    static constexpr std::chrono::milliseconds shortTimeout = 20ms;
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("late");
    ControlClient::ControlClient controlClient(*context, hostClock, "control client");
    REQUIRE(controlClient.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    ControlMessages::ControlResponse controlResponse;
    REQUIRE(controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATISTICS,
                                             controlResponse,
                                             shortTimeout)
            == Definitions::RequestStatusType::TIMED_OUT);

    // the server appears and answers the old request and the new one
    MockServerWorker worker(*context, hostClock, controlHandler, endpoint);
    REQUIRE(worker.start());
    REQUIRE(controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATISTICS,
                                             controlResponse,
                                             Settings::TEST_WAIT_TIMEOUT_MSEC)
            == Definitions::RequestStatusType::ANSWERED);

    // the response is the one of the second request, the counter of the handler says so
    REQUIRE(controlResponse.getControlStatistics().size() == static_cast<size_t>(2));
    REQUIRE(controlResponse.getControlStatistics().at(0).value == static_cast<uint64_t>(2));
    worker.stop();
    REQUIRE(worker.getRequestCount() == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestControlServer,
                 "Control client reports an error response as rejected",
                 "[ControlServer][testClientRejected]")
{
    // a ROUTER that answers every request with an error response
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("router");
    Socket::Socket routerSocket(*context, Definitions::SocketType::ROUTER, "peer router");
    REQUIRE(routerSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(routerSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);

    // the client asks in a thread of its own, because it owns its socket there
    std::future<Definitions::RequestStatusType> answer
        = std::async(std::launch::async, [this, &endpoint]() {
              // ask for the status
              ControlMessages::ControlResponse controlResponse;
              return askThroughClient(endpoint,
                                      ControlMessages::ControlCommandType::STATUS,
                                      controlResponse);
          });

    // read the request: routing id, empty delimiter, envelope
    std::vector<zmq::message_t> requestFrames;
    REQUIRE(TestSupport::waitFor([&routerSocket, &requestFrames]() {
        return routerSocket.receive(requestFrames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(requestFrames.size() == static_cast<size_t>(3));
    REQUIRE(requestFrames.at(1).size() == static_cast<size_t>(0));
    Envelope::Envelope request;
    REQUIRE(Envelope::readEnvelope(requestFrames.at(2).data<uint8_t>(),
                                   requestFrames.at(2).size(),
                                   request)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(request.getMessageType()
            == Definitions::fromMessageType(Definitions::MessageType::CONTROL_REQUEST));
    REQUIRE(request.getRequestId() == static_cast<uint64_t>(1));

    // answer with an error response
    static constexpr std::chrono::milliseconds sentTime = 4000ms;
    const ControlMessages::ErrorResponse errorResponse(Definitions::MessageStatusType::BUSY, 1);
    const Envelope::Envelope reply(Definitions::fromMessageType(
                                       Definitions::MessageType::ERROR_RESPONSE),
                                   1,
                                   sentTime,
                                   errorResponse.getBytes());
    std::vector<zmq::message_t> replyFrames;
    replyFrames.push_back(zmq::message_t(requestFrames.at(0).data(), requestFrames.at(0).size()));
    replyFrames.emplace_back();
    replyFrames.push_back(getFrame(reply.getBytes()));
    REQUIRE(routerSocket.send(replyFrames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(answer.get() == Definitions::RequestStatusType::REJECTED);
}

TEST_CASE_METHOD(TestControlServer,
                 "Control client skips replies that do not belong to its request",
                 "[ControlServer][testClientSkipsForeignReplies]")
{
    // a ROUTER that sends noise before the real answer
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("router");
    Socket::Socket routerSocket(*context, Definitions::SocketType::ROUTER, "peer router");
    REQUIRE(routerSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(routerSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    std::future<Definitions::RequestStatusType> answer
        = std::async(std::launch::async, [this, &endpoint]() {
              // only the right answer counts as answered
              ControlMessages::ControlResponse controlResponse;
              const Definitions::RequestStatusType requestStatusType
                  = askThroughClient(endpoint,
                                     ControlMessages::ControlCommandType::STATUS,
                                     controlResponse);
              return controlResponse.getStatusText() == "Right one"
                         ? requestStatusType
                         : Definitions::RequestStatusType::UNKNOWN;
          });
    std::vector<zmq::message_t> requestFrames;
    REQUIRE(TestSupport::waitFor([&routerSocket, &requestFrames]() {
        return routerSocket.receive(requestFrames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(requestFrames.size() == static_cast<size_t>(3));

    // build the bodies of the replies
    static constexpr std::chrono::milliseconds sentTime = 4000ms;
    const std::vector<ControlMessages::ControlStatistic> noStatistics;
    const ControlMessages::ControlResponse wrongResponse(ControlMessages::ControlCommandType::STATUS,
                                                         "Wrong id",
                                                         noStatistics);
    const ControlMessages::ControlResponse rightResponse(ControlMessages::ControlCommandType::STATUS,
                                                         "Right one",
                                                         noStatistics);
    const std::vector<uint8_t> garbage = {0xC1};
    const uint16_t responseType = Definitions::fromMessageType(
        Definitions::MessageType::CONTROL_RESPONSE);
    const Envelope::Envelope wrongIdEnvelope(responseType, 99, sentTime, wrongResponse.getBytes());
    const Envelope::Envelope rightEnvelope(responseType, 1, sentTime, rightResponse.getBytes());
    const Envelope::Envelope wrongTypeEnvelope(Definitions::fromMessageType(
                                                   Definitions::MessageType::HEARTBEAT),
                                               1,
                                               sentTime,
                                               rightResponse.getBytes());

    // noise first: no delimiter, garbage, a wrong request id and a wrong message type, then the answer
    const std::vector<std::vector<std::vector<uint8_t>>> replies = {
        {rightEnvelope.getBytes()},
        {std::vector<uint8_t>(), garbage},
        {std::vector<uint8_t>(), wrongIdEnvelope.getBytes()},
        {std::vector<uint8_t>(), wrongTypeEnvelope.getBytes()},
        {std::vector<uint8_t>(), rightEnvelope.getBytes()},
    };
    std::for_each(replies.cbegin(),
                  replies.cend(),
                  [&routerSocket, &requestFrames](const std::vector<std::vector<uint8_t>> &reply) {
                      // route the payload frames of one reply to the client
                      std::vector<zmq::message_t> replyFrames;
                      replyFrames.push_back(
                          zmq::message_t(requestFrames.at(0).data(), requestFrames.at(0).size()));
                      std::transform(reply.cbegin(),
                                     reply.cend(),
                                     std::back_inserter(replyFrames),
                                     getFrame);
                      REQUIRE(routerSocket.send(replyFrames, true)
                              == Definitions::SocketStatusType::SENT);
                  });
    REQUIRE(answer.get() == Definitions::RequestStatusType::ANSWERED);
}

TEST_CASE_METHOD(TestControlServer,
                 "Control client sends the empty delimiter and counts its request ids",
                 "[ControlServer][testClientRequestIds]")
{
    // a ROUTER that only listens
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("router");
    Socket::Socket routerSocket(*context, Definitions::SocketType::ROUTER, "peer router");
    REQUIRE(routerSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(routerSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    ControlClient::ControlClient controlClient(*context, hostClock, "control client");
    REQUIRE(controlClient.open(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // three requests that nobody answers
    static constexpr uint64_t requestCount = 3;
    static constexpr std::chrono::milliseconds shortTimeout = 1ms;
    ControlMessages::ControlResponse controlResponse;
    for (uint64_t index = 0; index < requestCount; ++index) {
        CAPTURE(index);
        REQUIRE(controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATUS,
                                                 controlResponse,
                                                 shortTimeout)
                == Definitions::RequestStatusType::TIMED_OUT);
    }

    // the router saw the delimiter and the ids 1, 2 and 3 in order
    for (uint64_t index = 0; index < requestCount; ++index) {
        CAPTURE(index);
        std::vector<zmq::message_t> requestFrames;
        REQUIRE(TestSupport::waitFor([&routerSocket, &requestFrames]() {
            return routerSocket.receive(requestFrames, true)
                   == Definitions::SocketStatusType::RECEIVED;
        }));
        REQUIRE(requestFrames.size() == static_cast<size_t>(3));
        REQUIRE(requestFrames.at(1).size() == static_cast<size_t>(0));
        Envelope::Envelope envelope;
        REQUIRE(Envelope::readEnvelope(requestFrames.at(2).data<uint8_t>(),
                                       requestFrames.at(2).size(),
                                       envelope)
                == Definitions::MessageStatusType::DECODED);
        REQUIRE(envelope.getRequestId() == index + 1);
    }
}

TEST_CASE_METHOD(TestControlServer,
                 "Control client refuses what it can not send and what it can not connect",
                 "[ControlServer][testClientErrors]")
{
    // a client that is not open has no socket for its request
    static constexpr std::chrono::milliseconds shortTimeout = 1ms;
    ControlClient::ControlClient controlClient(*context, hostClock, "control client");
    REQUIRE(controlClient.getEndpoint().empty());
    ControlMessages::ControlResponse controlResponse;
    REQUIRE(controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATUS,
                                             controlResponse,
                                             shortTimeout)
            == Definitions::RequestStatusType::UNKNOWN);

    // an endpoint with a bad scheme does not connect and leaves the client closed
    REQUIRE(controlClient.open("udp://nowhere") == Definitions::SocketStatusType::CONNECT_FAILED);
    REQUIRE(controlClient.getEndpoint().empty());

    // an unknown command is not sent
    REQUIRE(controlClient.open(getUnusedEndpoint()) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(controlClient.sendControlRequest(ControlMessages::ControlCommandType::UNKNOWN,
                                             controlResponse,
                                             shortTimeout)
            == Definitions::RequestStatusType::UNKNOWN);

    // close forgets the endpoint, may repeat and the client opens again
    controlClient.close();
    REQUIRE(controlClient.getEndpoint().empty());
    controlClient.close();
    REQUIRE(controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATUS,
                                             controlResponse,
                                             shortTimeout)
            == Definitions::RequestStatusType::UNKNOWN);
    REQUIRE(controlClient.open(getUnusedEndpoint()) == Definitions::SocketStatusType::CONNECTED);
}

TEST_CASE_METHOD(TestControlServer,
                 "Control client belongs to the thread that opened it",
                 "[ControlServer][testClientThread]")
{
    // the thread of the test opens the client, another thread may not use it
    ControlClient::ControlClient controlClient(*context, hostClock, "control client");
    REQUIRE(controlClient.open(getUnusedEndpoint()) == Definitions::SocketStatusType::CONNECTED);
    std::future<Definitions::RequestStatusType> answer
        = std::async(std::launch::async, [&controlClient]() {
              // ask from the wrong thread
              static constexpr std::chrono::milliseconds shortTimeout = 1ms;
              ControlMessages::ControlResponse controlResponse;
              return controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATUS,
                                                      controlResponse,
                                                      shortTimeout);
          });
    REQUIRE(answer.get() == Definitions::RequestStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestControlServer,
                 "Control server serves several clients one after the other",
                 "[ControlServer][testSeveralClients]")
{
    // one server, three clients of their own
    MockServerWorker worker(*context, hostClock, controlHandler, TestSupport::getWildcardEndpoint());
    REQUIRE(worker.start());
    static constexpr size_t clientCount = 3;
    for (size_t index = 0; index < clientCount; ++index) {
        CAPTURE(index);
        ControlMessages::ControlResponse controlResponse;
        REQUIRE(askThroughClient(worker.getBoundEndpoint(),
                                 ControlMessages::ControlCommandType::STATUS,
                                 controlResponse)
                == Definitions::RequestStatusType::ANSWERED);
    }
    REQUIRE(controlHandler.getRequestCount() == static_cast<uint64_t>(clientCount));
    worker.stop();
    REQUIRE(worker.getRequestCount() == static_cast<uint64_t>(clientCount));
}
