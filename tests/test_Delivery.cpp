#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Clock.h"
#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Get the frames of a message with the texts.
 */
[[nodiscard]] std::vector<zmq::message_t> getFrames(const std::vector<std::string> &texts)
{
    // copy the texts into frames
    std::vector<zmq::message_t> frames;
    std::for_each(texts.cbegin(), texts.cend(), [&frames](const std::string &text) {
        frames.emplace_back(text.data(), text.size());
    });
    return frames;
}

/*
 * Get the texts of the frames of a message.
 */
[[nodiscard]] std::vector<std::string> getTexts(const std::vector<zmq::message_t> &frames)
{
    // copy the frames into texts
    std::vector<std::string> texts;
    std::for_each(frames.cbegin(), frames.cend(), [&texts](const zmq::message_t &frame) {
        texts.push_back(frame.to_string());
    });
    return texts;
}

/*
 * Get the number that follows the prefix of a numbered text, get false when the text holds none.
 */
[[nodiscard]] bool getNumber(const std::string &text, const size_t prefixSize, uint64_t &number)
{
    // text must be longer than its prefix
    if (text.size() <= prefixSize) {
        return false;
    }

    // expose the number after the prefix
    return Utils::parseUint64(text.substr(prefixSize), number);
}

/*
 * Send a message without blocking and get the status.
 */
[[nodiscard]] Definitions::SocketStatusType sendNow(Socket::Socket &socket,
                                                    const std::vector<std::string> &texts)
{
    // send the frames of the texts once
    std::vector<zmq::message_t> frames = getFrames(texts);
    return socket.send(frames, true);
}

/*
 * Send a message and wait until the socket takes it.
 */
[[nodiscard]] bool sendWaiting(Socket::Socket &socket, const std::vector<std::string> &texts)
{
    // the queue of the socket may be full for a moment
    return TestSupport::waitFor([&socket, &texts]() {
        return sendNow(socket, texts) == Definitions::SocketStatusType::SENT;
    });
}

/*
 * Receive the next message without blocking, get false when there is none.
 */
[[nodiscard]] bool receiveNow(Socket::Socket &socket, std::vector<std::string> &texts)
{
    // message must be waiting
    std::vector<zmq::message_t> frames;
    if (socket.receive(frames, true) != Definitions::SocketStatusType::RECEIVED) {
        return false;
    }

    // expose the texts of the frames
    texts = getTexts(frames);
    return true;
}

/*
 * Receive the next message and wait until it is there.
 */
[[nodiscard]] bool receiveWaiting(Socket::Socket &socket, std::vector<std::string> &texts)
{
    // wait for the message with the deadline of the tests
    return TestSupport::waitFor([&socket, &texts]() { return receiveNow(socket, texts); });
}

/*
 * Get the options of the delivery tests: no linger and quick reconnects.
 */
[[nodiscard]] SocketOptions::SocketOptions getTestOptions()
{
    // shorten what a test waits for
    static constexpr std::chrono::milliseconds reconnectPeriod = 10ms;
    static constexpr std::chrono::milliseconds reconnectMaximumPeriod = 40ms;
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = 0ms;
    socketOptions.reconnectPeriod = reconnectPeriod;
    socketOptions.reconnectMaximumPeriod = reconnectMaximumPeriod;

    // expose the options
    return socketOptions;
}

/*
 * Request of the retrying client that waits for its acknowledgement.
 */
struct PendingRequest
{
    std::string payload;                     // payload of the request
    uint32_t attemptCount = 0;               // attempts so far
    std::chrono::milliseconds dueTime = 0ms; // time of the next attempt on the clock
};

class MockDeduplicatingServer final
{
public:
    /*
     * Mock server of an at-least-once exchange on a ROUTER.
     * A request is [id, payload] and its acknowledgement is [ack, id].
     * It applies the payload of an id once and acknowledges a repeated id again without applying it.
     * A test can lose the first request or the first acknowledgement of an id, every acknowledgement and the table of ids.
     */
    explicit MockDeduplicatingServer(Context::Context &context)
        : routerSocket(context, Definitions::SocketType::ROUTER, "deduplicating server")
        , seenIds()
        , appliedPayloads()
        , lostRequestId()
        , lostAcknowledgementId()
        , acknowledgementsLost(false)
        , receivedCount(0)
        , acknowledgedCount(0)
    {}
    ~MockDeduplicatingServer() {}

    // delete copy constructor and copy assignment operator
    MockDeduplicatingServer(const MockDeduplicatingServer &) = delete;
    MockDeduplicatingServer &operator=(const MockDeduplicatingServer &) = delete;

    // delete move constructor and move assignment operator
    MockDeduplicatingServer(MockDeduplicatingServer &&) = delete;
    MockDeduplicatingServer &operator=(MockDeduplicatingServer &&) = delete;

public:
    /*
     * Open the ROUTER and bind it to an endpoint.
     */
    [[nodiscard]] bool start(const std::string &endpoint)
    {
        // open and bind the router
        return this->routerSocket.open(getTestOptions()) == Definitions::SocketStatusType::OPENED
               && this->routerSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND;
    }

    /*
     * Handle every request that is waiting.
     */
    void serve()
    {
        // take the requests that are there
        std::vector<std::string> texts;
        while (receiveNow(this->routerSocket, texts)) {
            this->handleRequest(texts);
        }
    }

    /*
     * Handle requests until the number of requests reached the server, lost ones included.
     */
    [[nodiscard]] bool serveUntil(const size_t count)
    {
        // wait for the requests with the deadline of the tests
        return TestSupport::waitFor([this, count]() {
            this->serve();
            return this->receivedCount >= count;
        });
    }

    /*
     * Forget every id that the server applied, as a crash and a restart do, the socket stays.
     */
    void forgetIds()
    {
        // the table of seen ids lives in memory only
        this->seenIds.clear();
    }

public:
    /*
     * Set the id whose first request the network loses on its way in.
     */
    void setLostRequestId(const std::string &lostRequestId)
    {
        // set the id
        this->lostRequestId = lostRequestId;
    }

    /*
     * Set the id whose first acknowledgement the network loses on its way out.
     */
    void setLostAcknowledgementId(const std::string &lostAcknowledgementId)
    {
        // set the id
        this->lostAcknowledgementId = lostAcknowledgementId;
    }

    /*
     * Set whether the network loses every acknowledgement.
     */
    void setAcknowledgementsLost(const bool acknowledgementsLost)
    {
        // set whether the acknowledgements are lost
        this->acknowledgementsLost = acknowledgementsLost;
    }

    /*
     * Get the payloads that the server applied in their order.
     */
    [[nodiscard]] std::vector<std::string> getAppliedPayloads() const
    {
        // expose the payloads
        return this->appliedPayloads;
    }

    /*
     * Get the number of requests that reached the server, repeated and lost ones included.
     */
    [[nodiscard]] size_t getReceivedCount() const
    {
        // expose the number of requests
        return this->receivedCount;
    }

    /*
     * Get the number of acknowledgements that left the server.
     */
    [[nodiscard]] size_t getAcknowledgedCount() const
    {
        // expose the number of acknowledgements
        return this->acknowledgedCount;
    }

private:
    /*
     * Apply a request once and acknowledge it unless the network loses it or its acknowledgement.
     */
    void handleRequest(const std::vector<std::string> &texts)
    {
        // keep track of requests
        ++this->receivedCount;

        // request must hold the routing id, the id and the payload
        static constexpr size_t requestFrameCount = 3;
        if (texts.size() != requestFrameCount) {
            return;
        }
        const std::string &requestId = texts.at(1);

        // the network loses the first copy of this request on its way in
        if (requestId == this->lostRequestId) {
            this->lostRequestId.clear();
            return;
        }

        // apply a payload once, the table of seen ids stops the repeated one
        if (this->seenIds.insert(requestId).second) {
            this->appliedPayloads.push_back(texts.at(2));
        }

        // the network loses this acknowledgement on its way out
        if (this->acknowledgementsLost || requestId == this->lostAcknowledgementId) {
            this->lostAcknowledgementId.clear();
            return;
        }

        // acknowledge every request that arrived, a repeated one too
        REQUIRE(sendNow(this->routerSocket, {texts.at(0), "ack", requestId})
                == Definitions::SocketStatusType::SENT);
        ++this->acknowledgedCount;
    }

private:
    Socket::Socket routerSocket;              // router of the exchange
    std::set<std::string> seenIds;            // ids that the server applied
    std::vector<std::string> appliedPayloads; // payloads in the order of their application
    std::string lostRequestId;                // id whose first request is lost
    std::string lostAcknowledgementId;        // id whose first acknowledgement is lost
    bool acknowledgementsLost;                // every acknowledgement is lost
    size_t receivedCount;                     // requests that reached the server
    size_t acknowledgedCount;                 // acknowledgements that left the server
};

class MockRetryingClient final
{
public:
    /*
     * Mock client of an at-least-once exchange on a DEALER.
     * It keeps every request until its acknowledgement arrives and repeats it with the same id after the retry timeout.
     * It gives up at the maximum attempt count, so the retries are bounded, and only the clock moves its timers.
     */
    explicit MockRetryingClient(Context::Context &context,
                                const Clock::Clock &clock,
                                const std::chrono::milliseconds retryTimeout,
                                const uint32_t maximumAttemptCount)
        : clock(clock)
        , retryTimeout(retryTimeout)
        , maximumAttemptCount(maximumAttemptCount)
        , dealerSocket(context, Definitions::SocketType::DEALER, "retrying client")
        , pendingRequests()
        , givenUpIds()
        , retryCount(0)
    {}
    ~MockRetryingClient() {}

    // delete copy constructor and copy assignment operator
    MockRetryingClient(const MockRetryingClient &) = delete;
    MockRetryingClient &operator=(const MockRetryingClient &) = delete;

    // delete move constructor and move assignment operator
    MockRetryingClient(MockRetryingClient &&) = delete;
    MockRetryingClient &operator=(MockRetryingClient &&) = delete;

public:
    /*
     * Open the DEALER and connect it to an endpoint.
     */
    [[nodiscard]] bool start(const std::string &endpoint)
    {
        // open and connect the dealer
        return this->dealerSocket.open(getTestOptions()) == Definitions::SocketStatusType::OPENED
               && this->dealerSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED;
    }

    /*
     * Send a request and keep it until it is acknowledged.
     */
    [[nodiscard]] bool sendRequest(const std::string &requestId, const std::string &payload)
    {
        // first attempt must leave
        if (!sendWaiting(this->dealerSocket, {requestId, payload})) {
            return false;
        }

        // keep the request with the time of its next attempt
        PendingRequest pendingRequest;
        pendingRequest.payload = payload;
        pendingRequest.attemptCount = 1;
        pendingRequest.dueTime = this->clock.getTime() + this->retryTimeout;
        this->pendingRequests[requestId] = pendingRequest;

        // request sent successfully
        return true;
    }

    /*
     * Take the acknowledgements that arrived and forget their requests.
     */
    void receiveAcknowledgements()
    {
        // every acknowledgement is [ack, id]
        static constexpr size_t acknowledgementFrameCount = 2;
        std::vector<std::string> texts;
        while (receiveNow(this->dealerSocket, texts)) {
            if (texts.size() == acknowledgementFrameCount && texts.at(0) == "ack") {
                this->pendingRequests.erase(texts.at(1));
            }
        }
    }

    /*
     * Wait until every request is acknowledged, get false at the deadline of the tests.
     */
    [[nodiscard]] bool waitForAcknowledgements()
    {
        // take the acknowledgements until no request waits
        return TestSupport::waitFor([this]() {
            this->receiveAcknowledgements();
            return this->pendingRequests.empty();
        });
    }

    /*
     * Repeat the requests whose time is up and give up on those at the maximum attempt count.
     * Get the number of repeated requests.
     */
    [[nodiscard]] size_t retryDueRequests()
    {
        // look at every pending request at the current time
        size_t repeatedCount = 0;
        const std::chrono::milliseconds currentTime = this->clock.getTime();
        std::map<std::string, PendingRequest>::iterator pendingIterator = this->pendingRequests
                                                                              .begin();
        while (pendingIterator != this->pendingRequests.end()) {
            // time of the next attempt must have come
            if (currentTime < pendingIterator->second.dueTime) {
                ++pendingIterator;
                continue;
            }

            // attempts must stay below the bound
            if (pendingIterator->second.attemptCount >= this->maximumAttemptCount) {
                this->givenUpIds.push_back(pendingIterator->first);
                pendingIterator = this->pendingRequests.erase(pendingIterator);
                continue;
            }

            // repeat the request with the same id
            REQUIRE(sendWaiting(this->dealerSocket,
                                {pendingIterator->first, pendingIterator->second.payload}));
            ++pendingIterator->second.attemptCount;
            pendingIterator->second.dueTime = currentTime + this->retryTimeout;
            ++repeatedCount;
            ++this->retryCount;
            ++pendingIterator;
        }
        return repeatedCount;
    }

public:
    /*
     * Get the number of requests that wait for an acknowledgement.
     */
    [[nodiscard]] size_t getPendingCount() const
    {
        // expose the number of pending requests
        return this->pendingRequests.size();
    }

    /*
     * Get the ids that the client gave up on.
     */
    [[nodiscard]] std::vector<std::string> getGivenUpIds() const
    {
        // expose the ids
        return this->givenUpIds;
    }

    /*
     * Get the number of repeated requests.
     */
    [[nodiscard]] size_t getRetryCount() const
    {
        // expose the number of retries
        return this->retryCount;
    }

private:
    const Clock::Clock &clock;                             // reference for clock
    const std::chrono::milliseconds retryTimeout;          // wait for an acknowledgement
    const uint32_t maximumAttemptCount;                    // attempts of one request
    Socket::Socket dealerSocket;                           // dealer of the exchange
    std::map<std::string, PendingRequest> pendingRequests; // requests without an acknowledgement
    std::vector<std::string> givenUpIds;                   // ids that reached the attempt bound
    size_t retryCount;                                     // repeated requests
};

} // namespace

class TestDelivery
{
public:
    /*
     * Delivery test fixture.
     */
    TestDelivery()
        : mockClock()
        , context()
        , server(context)
        , client(context, mockClock, RetryTimeout, MaximumAttemptCount)
    {}
    ~TestDelivery() {}

    /*
     * Start the server and the client of the at-least-once exchange on a unique inproc endpoint.
     */
    void startExchange()
    {
        // join the client to the server
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("delivery-exchange");
        REQUIRE(this->server.start(endpoint));
        REQUIRE(this->client.start(endpoint));
    }

    /*
     * Get a TCP endpoint with a port that nobody serves: bind a wildcard port, read it and give it back.
     */
    [[nodiscard]] std::string getFreeEndpoint()
    {
        // bind a socket to learn a free port and give the port back
        Socket::Socket probeSocket(this->context, Definitions::SocketType::ROUTER, "probe");
        REQUIRE(probeSocket.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
        REQUIRE(probeSocket.bind(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);
        const std::string endpoint = probeSocket.getLastEndpoint();
        REQUIRE(probeSocket.unbind(endpoint) == Definitions::SocketStatusType::OPENED);

        // expose the endpoint
        return endpoint;
    }

    /*
     * Bind a socket to an endpoint that an earlier owner released a moment ago, libzmq frees the port in the background.
     */
    [[nodiscard]] static bool bindWaiting(Socket::Socket &socket, const std::string &endpoint)
    {
        // retry while the port is still taken
        return TestSupport::waitFor([&socket, &endpoint]() {
            return socket.bind(endpoint) == Definitions::SocketStatusType::BOUND;
        });
    }

    /*
     * Wait until the socket has a message that can be received, without receiving it.
     */
    [[nodiscard]] static bool waitForReadable(Socket::Socket &socket)
    {
        // watch the socket with a poller
        Poller::Poller poller;
        const size_t socketIndex = poller.add(socket, Poller::PollEventType::READABLE);
        return TestSupport::waitFor([&poller, socketIndex]() {
            return poller.poll(0ms) == Poller::PollStatusType::READY
                   && poller.getReadable(socketIndex);
        });
    }

    // delete copy and move operators
    TestDelivery(const TestDelivery &other) = delete;
    TestDelivery &operator=(const TestDelivery &other) = delete;
    TestDelivery(TestDelivery &&other) noexcept = delete;
    TestDelivery &operator=(TestDelivery &&other) noexcept = delete;

protected:
    static constexpr std::chrono::milliseconds RetryTimeout = 500ms; // wait for an acknowledgement
    static constexpr uint32_t MaximumAttemptCount = 3;               // attempts of one request

protected:
    MockClock::MockClock mockClock; // clock of the retrying client, only the test moves it
    Context::Context context;       // context of the sockets of the fixture and of the tests
    MockDeduplicatingServer server; // server of the at-least-once exchange
    MockRetryingClient client;      // client of the at-least-once exchange
};

TEST_CASE_METHOD(TestDelivery,
                 "Delivery of a PUB without subscriber drops the message and tells nobody",
                 "[Delivery][testPublisherWithoutSubscriber]")
{
    // publish before anyone subscribed, the send still reports success
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("delivery-pub");
    Socket::Socket publisher(context, Definitions::SocketType::PUB, "publisher");
    Socket::Socket subscriber(context, Definitions::SocketType::SUB, "subscriber");
    REQUIRE(publisher.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(publisher.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(sendNow(publisher, {"early"}) == Definitions::SocketStatusType::SENT);

    // the subscriber joins later and the first message that it gets is a later one
    REQUIRE(subscriber.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(subscriber.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("") == Definitions::SocketStatusType::OPENED);
    std::vector<std::string> texts;
    REQUIRE(TestSupport::waitFor([&publisher, &subscriber, &texts]() {
        REQUIRE(sendNow(publisher, {"later"}) == Definitions::SocketStatusType::SENT);
        return receiveNow(subscriber, texts);
    }));
    REQUIRE(texts == std::vector<std::string>({"later"}));
}

TEST_CASE_METHOD(TestDelivery,
                 "Delivery with linger 0 loses a queued message at close, as a process exit does",
                 "[Delivery][testLingerZero]")
{
    // a sender of its own context queues a message for a peer that is not there and closes with linger 0
    const std::string endpoint = getFreeEndpoint();
    {
        // the end of the context waits until the close is done, the stand-in for a process that exits after a send
        Context::Context senderContext;
        Socket::Socket sender(senderContext, Definitions::SocketType::DEALER, "sender");
        REQUIRE(sender.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
        REQUIRE(sender.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
        REQUIRE(sendNow(sender, {"lost"}) == Definitions::SocketStatusType::SENT);
        REQUIRE(sender.getOutgoingMessageCounter() == static_cast<uint64_t>(1));
        sender.close();
    }

    // the peer shows up afterwards and gets a marker of another sender
    Socket::Socket receiver(context, Definitions::SocketType::ROUTER, "receiver");
    REQUIRE(receiver.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(bindWaiting(receiver, endpoint));
    Socket::Socket marker(context, Definitions::SocketType::DEALER, "marker");
    REQUIRE(marker.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(marker.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(sendWaiting(marker, {"marker"}));

    // the marker is the only message, the sent one went with the queue
    std::vector<std::string> texts;
    REQUIRE(receiveWaiting(receiver, texts));
    REQUIRE(texts.back() == "marker");
    REQUIRE_FALSE(receiveNow(receiver, texts));
}

TEST_CASE_METHOD(
    TestDelivery,
    "Delivery with a positive linger keeps a closed socket's message until the peer shows up",
    "[Delivery][testLingerPositive]")
{
    // a sender thread queues a message for a missing peer, closes its socket and ends its context
    const std::string endpoint = getFreeEndpoint();
    std::atomic<bool> closed(false);
    std::atomic<bool> sendFailed(false);
    std::thread senderThread([&endpoint, &closed, &sendFailed]() {
        // the assertions of Catch2 belong to the test thread, so the thread reports through flags
        Context::Context senderContext;
        {
            SocketOptions::SocketOptions socketOptions = getTestOptions();
            socketOptions.lingerTimeout = Settings::TEST_WAIT_TIMEOUT_MSEC;
            Socket::Socket sender(senderContext, Definitions::SocketType::DEALER, "sender");
            if (sender.open(socketOptions) != Definitions::SocketStatusType::OPENED
                || sender.connect(endpoint) != Definitions::SocketStatusType::CONNECTED
                || sendNow(sender, {"late"}) != Definitions::SocketStatusType::SENT) {
                sendFailed = true;
            }
        }

        // the socket is closed, the end of the context waits for the linger
        closed = true;
    });

    // the peer binds after the sender closed, the queue was kept and is delivered
    REQUIRE(TestSupport::waitFor([&closed]() noexcept { return closed.load(); }));
    Socket::Socket receiver(context, Definitions::SocketType::ROUTER, "receiver");
    REQUIRE(receiver.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(bindWaiting(receiver, endpoint));
    std::vector<std::string> texts;
    const bool received = receiveWaiting(receiver, texts);
    senderThread.join();
    REQUIRE_FALSE(sendFailed.load());
    REQUIRE(received);
    REQUIRE(texts.back() == "late");
}

TEST_CASE_METHOD(
    TestDelivery,
    "Delivery of a ROUTER to an unknown id drops silently unless the mandatory option is set",
    "[Delivery][testRouterUnknownId]")
{
    // a ROUTER without the mandatory option reports success for an id that nobody has
    Socket::Socket router(context, Definitions::SocketType::ROUTER, "router");
    REQUIRE(router.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(sendNow(router, {"nobody", "payload"}) == Definitions::SocketStatusType::SENT);
    REQUIRE(router.getOutgoingMessageCounter() == static_cast<uint64_t>(1));

    // with the mandatory option the same send fails and the frames stay with the caller
    Socket::Socket mandatoryRouter(context, Definitions::SocketType::ROUTER, "mandatory");
    SocketOptions::SocketOptions socketOptions = getTestOptions();
    socketOptions.routerMandatory = true;
    REQUIRE(mandatoryRouter.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    std::vector<zmq::message_t> frames = getFrames({"nobody", "payload"});
    REQUIRE(mandatoryRouter.send(frames, true) == Definitions::SocketStatusType::UNROUTABLE);
    REQUIRE(getTexts(frames) == std::vector<std::string>({"nobody", "payload"}));
    REQUIRE(mandatoryRouter.getOutgoingMessageCounter() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestDelivery,
                 "Delivery of a ROUTER reaches a known id and loses it when the peer is gone",
                 "[Delivery][testRouterKnownId]")
{
    // a DEALER with its own routing id talks to a mandatory ROUTER
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("delivery-router");
    SocketOptions::SocketOptions routerOptions = getTestOptions();
    routerOptions.routerMandatory = true;
    Socket::Socket router(context, Definitions::SocketType::ROUTER, "router");
    REQUIRE(router.open(routerOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(router.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    const std::string routingId = "alpha";
    SocketOptions::SocketOptions dealerOptions = getTestOptions();
    dealerOptions.routingId = std::vector<uint8_t>(routingId.cbegin(), routingId.cend());
    Socket::Socket dealer(context, Definitions::SocketType::DEALER, "dealer");
    REQUIRE(dealer.open(dealerOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(dealer.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // the router knows the id once the dealer wrote
    REQUIRE(sendWaiting(dealer, {"hello"}));
    std::vector<std::string> texts;
    REQUIRE(receiveWaiting(router, texts));
    REQUIRE(texts == std::vector<std::string>({routingId, "hello"}));
    REQUIRE(sendNow(router, {routingId, "reply"}) == Definitions::SocketStatusType::SENT);
    REQUIRE(receiveWaiting(dealer, texts));
    REQUIRE(texts == std::vector<std::string>({"reply"}));

    // the dealer leaves and the id is unknown once the router noticed
    dealer.close();
    REQUIRE(TestSupport::waitFor([&router, &routingId]() {
        return sendNow(router, {routingId, "too late"})
               == Definitions::SocketStatusType::UNROUTABLE;
    }));
}

TEST_CASE_METHOD(TestDelivery,
                 "Delivery to a peer that crashes loses what the peer had not read",
                 "[Delivery][testPeerCrash]")
{
    // a server of its own context takes one message and leaves the next one unread in its queue
    const std::string endpoint = getFreeEndpoint();
    Socket::Socket client(context, Definitions::SocketType::DEALER, "client");
    REQUIRE(client.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(client.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    std::unique_ptr<Context::Context> serverContext(new Context::Context());
    std::unique_ptr<Socket::Socket> server(
        new Socket::Socket(*serverContext, Definitions::SocketType::ROUTER, "server"));
    REQUIRE(server->open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(bindWaiting(*server, endpoint));
    REQUIRE(sendWaiting(client, {"hello"}));
    std::vector<std::string> texts;
    REQUIRE(receiveWaiting(*server, texts));
    REQUIRE(sendWaiting(client, {"unread"}));
    REQUIRE(waitForReadable(*server));

    // the crash: the socket closes with linger 0 and its context ends, as with a process that dies
    server.reset(nullptr);
    serverContext.reset(nullptr);

    // a restarted server binds the endpoint again, the client sends until the new server hears it
    Socket::Socket restartedServer(context, Definitions::SocketType::ROUTER, "restarted");
    REQUIRE(restartedServer.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(bindWaiting(restartedServer, endpoint));
    REQUIRE(TestSupport::waitFor([&client, &restartedServer, &texts]() {
        // a send may find the queue full while the client reconnects, the next round tries again
        [[maybe_unused]] const Definitions::SocketStatusType socketStatusType = sendNow(client,
                                                                                        {"again"});
        return receiveNow(restartedServer, texts);
    }));

    // the unread message never comes back, every message of the new server is a new one
    REQUIRE(texts.back() == "again");
    while (receiveNow(restartedServer, texts)) {
        REQUIRE(texts.back() == "again");
    }
}

TEST_CASE_METHOD(TestDelivery,
                 "Delivery to a restarted client needs its new routing id",
                 "[Delivery][testPeerRestart]")
{
    // a mandatory ROUTER learns the generated id of a client
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("delivery-restart");
    SocketOptions::SocketOptions routerOptions = getTestOptions();
    routerOptions.routerMandatory = true;
    Socket::Socket router(context, Definitions::SocketType::ROUTER, "router");
    REQUIRE(router.open(routerOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(router.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    std::unique_ptr<Socket::Socket> restartingClient(
        new Socket::Socket(context, Definitions::SocketType::DEALER, "client"));
    REQUIRE(restartingClient->open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(restartingClient->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(sendWaiting(*restartingClient, {"first life"}));
    std::vector<std::string> texts;
    REQUIRE(receiveWaiting(router, texts));
    const std::string oldId = texts.at(0);

    // the client restarts and gets a new id
    restartingClient.reset(nullptr);
    restartingClient.reset(
        new Socket::Socket(context, Definitions::SocketType::DEALER, "restarted"));
    REQUIRE(restartingClient->open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(restartingClient->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(sendWaiting(*restartingClient, {"second life"}));
    REQUIRE(receiveWaiting(router, texts));
    const std::string newId = texts.at(0);
    REQUIRE(texts.at(1) == "second life");
    REQUIRE_FALSE(newId == oldId);

    // an answer to the old id is refused and the new id works
    REQUIRE(TestSupport::waitFor([&router, &oldId]() {
        return sendNow(router, {oldId, "stale reply"}) == Definitions::SocketStatusType::UNROUTABLE;
    }));
    REQUIRE(sendNow(router, {newId, "reply"}) == Definitions::SocketStatusType::SENT);
    REQUIRE(receiveWaiting(*restartingClient, texts));
    REQUIRE(texts == std::vector<std::string>({"reply"}));
}

TEST_CASE_METHOD(TestDelivery,
                 "Delivery of a DEALER strands every second message in the queue of a dead peer",
                 "[Delivery][testQueueAtDeadPeer]")
{
    // a DEALER connects to a live server and to a port that nobody serves, without immediate each connect has a queue
    const std::string liveEndpoint = TestSupport::getUniqueInprocEndpoint("delivery-live");
    const std::string deadEndpoint = getFreeEndpoint();
    Socket::Socket liveServer(context, Definitions::SocketType::ROUTER, "live server");
    REQUIRE(liveServer.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(liveServer.bind(liveEndpoint) == Definitions::SocketStatusType::BOUND);
    Socket::Socket dealer(context, Definitions::SocketType::DEALER, "dealer");
    REQUIRE(dealer.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(dealer.connect(liveEndpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(dealer.connect(deadEndpoint) == Definitions::SocketStatusType::CONNECTED);

    // round robin puts every second message into the queue of the dead peer, and every send says SENT
    static constexpr uint64_t queueCount = 2;
    static constexpr uint64_t messageCount = 10;
    static constexpr size_t prefixSize = 1;
    for (uint64_t number = 0; number < messageCount; ++number) {
        REQUIRE(sendNow(dealer, {"m" + std::to_string(number)})
                == Definitions::SocketStatusType::SENT);
    }

    // the live server gets half of the messages, the first or the second one and then every second one
    std::vector<uint64_t> liveNumbers;
    std::vector<std::string> texts;
    uint64_t number = 0;
    while (liveNumbers.size() < messageCount / queueCount) {
        REQUIRE(receiveWaiting(liveServer, texts));
        REQUIRE(getNumber(texts.back(), prefixSize, number));
        liveNumbers.push_back(number);
    }
    REQUIRE(liveNumbers.at(0) <= static_cast<uint64_t>(1));
    for (size_t index = 1; index < liveNumbers.size(); ++index) {
        REQUIRE(liveNumbers.at(index) == liveNumbers.at(index - 1) + queueCount);
    }

    // the other half waited for the dead peer and arrives when it comes up, a linger 0 close would lose it
    Socket::Socket returningServer(context, Definitions::SocketType::ROUTER, "returning server");
    REQUIRE(returningServer.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(bindWaiting(returningServer, deadEndpoint));
    std::vector<uint64_t> strandedNumbers;
    while (strandedNumbers.size() < messageCount / queueCount) {
        REQUIRE(receiveWaiting(returningServer, texts));
        REQUIRE(getNumber(texts.back(), prefixSize, number));
        strandedNumbers.push_back(number);
    }

    // the stranded half holds the other numbers, in the order of the sends
    const uint64_t firstStrandedNumber = 1 - liveNumbers.at(0);
    for (size_t index = 0; index < strandedNumbers.size(); ++index) {
        REQUIRE(strandedNumbers.at(index) == firstStrandedNumber + queueCount * index);
    }
}

TEST_CASE_METHOD(TestDelivery,
                 "Delivery of two senders keeps the order of each sender",
                 "[Delivery][testOrdering]")
{
    // two PUSH sockets feed one PULL socket
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("delivery-order");
    Socket::Socket receiver(context, Definitions::SocketType::PULL, "receiver");
    Socket::Socket firstSender(context, Definitions::SocketType::PUSH, "first");
    Socket::Socket secondSender(context, Definitions::SocketType::PUSH, "second");
    REQUIRE(receiver.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(receiver.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(firstSender.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(firstSender.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(secondSender.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(secondSender.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // both send twenty numbered messages
    static constexpr uint64_t messageCount = 20;
    static constexpr size_t prefixSize = 1;
    for (uint64_t number = 0; number < messageCount; ++number) {
        REQUIRE(sendWaiting(firstSender, {"a" + std::to_string(number)}));
        REQUIRE(sendWaiting(secondSender, {"b" + std::to_string(number)}));
    }

    // twenty messages of each sender arrive, each sender's numbers in sorted order, the interleaving is not promised
    std::map<char, std::vector<uint64_t>> numbers = {{'a', std::vector<uint64_t>()},
                                                     {'b', std::vector<uint64_t>()}};
    std::vector<std::string> texts;
    uint64_t number = 0;
    for (uint64_t index = 0; index < 2 * messageCount; ++index) {
        REQUIRE(receiveWaiting(receiver, texts));
        REQUIRE(getNumber(texts.at(0), prefixSize, number));
        numbers.at(texts.at(0).at(0)).push_back(number);
    }
    REQUIRE(numbers.at('a').size() == messageCount);
    REQUIRE(numbers.at('b').size() == messageCount);
    REQUIRE(std::is_sorted(numbers.at('a').cbegin(), numbers.at('a').cend()));
    REQUIRE(std::is_sorted(numbers.at('b').cbegin(), numbers.at('b').cend()));
}

TEST_CASE_METHOD(TestDelivery,
                 "Delivery with acknowledgements does without retries when nothing is lost",
                 "[Delivery][testAcknowledged]")
{
    // two requests are acknowledged
    startExchange();
    REQUIRE(client.sendRequest("1", "a"));
    REQUIRE(client.sendRequest("2", "b"));
    REQUIRE(server.serveUntil(2));
    REQUIRE(client.waitForAcknowledgements());

    // the time passes and nothing is repeated, because nothing is pending
    static constexpr int64_t periodCount = 10;
    mockClock.advanceTime(periodCount * RetryTimeout);
    REQUIRE(client.retryDueRequests() == static_cast<size_t>(0));
    REQUIRE(server.getAppliedPayloads() == std::vector<std::string>({"a", "b"}));
    REQUIRE(server.getReceivedCount() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestDelivery,
                 "Delivery repeats a request only after the retry timeout of the clock",
                 "[Delivery][testRetryTimeout]")
{
    // the server never answers
    startExchange();
    server.setAcknowledgementsLost(true);
    REQUIRE(client.sendRequest("1", "a"));
    REQUIRE(server.serveUntil(1));

    // just before the timeout nothing is repeated, at the timeout one request is
    mockClock.advanceTime(RetryTimeout - 1ms);
    REQUIRE(client.retryDueRequests() == static_cast<size_t>(0));
    mockClock.advanceTime(1ms);
    REQUIRE(client.retryDueRequests() == static_cast<size_t>(1));
    REQUIRE(client.getRetryCount() == static_cast<size_t>(1));

    // the next attempt waits for a new timeout from the retry
    REQUIRE(client.retryDueRequests() == static_cast<size_t>(0));
    REQUIRE(server.serveUntil(2));
}

TEST_CASE_METHOD(TestDelivery,
                 "Delivery repeats a request whose acknowledgement was lost and applies it once",
                 "[Delivery][testLostAcknowledgement]")
{
    // the acknowledgement of the second request is lost
    startExchange();
    server.setLostAcknowledgementId("2");
    REQUIRE(client.sendRequest("1", "a"));
    REQUIRE(client.sendRequest("2", "b"));
    REQUIRE(server.serveUntil(2));

    // the client has one pending request after the first round
    REQUIRE(TestSupport::waitFor([this]() {
        client.receiveAcknowledgements();
        return client.getPendingCount() == 1;
    }));
    REQUIRE(server.getAcknowledgedCount() == static_cast<size_t>(1));

    // the retry brings a duplicate that the server acknowledges without applying it again
    mockClock.advanceTime(RetryTimeout);
    REQUIRE(client.retryDueRequests() == static_cast<size_t>(1));
    REQUIRE(server.serveUntil(3));
    REQUIRE(client.waitForAcknowledgements());
    REQUIRE(server.getAppliedPayloads() == std::vector<std::string>({"a", "b"}));
    REQUIRE(server.getReceivedCount() == static_cast<size_t>(3));
    REQUIRE(server.getAcknowledgedCount() == static_cast<size_t>(2));
    REQUIRE(client.getGivenUpIds().empty());
}

TEST_CASE_METHOD(TestDelivery,
                 "Delivery repeats a request that was lost on its way in",
                 "[Delivery][testLostRequest]")
{
    // the first request of id 1 never reaches the handler of the server
    startExchange();
    server.setLostRequestId("1");
    REQUIRE(client.sendRequest("1", "a"));
    REQUIRE(server.serveUntil(1));
    REQUIRE(server.getAppliedPayloads().empty());

    // the retry arrives and is applied
    mockClock.advanceTime(RetryTimeout);
    REQUIRE(client.retryDueRequests() == static_cast<size_t>(1));
    REQUIRE(server.serveUntil(2));
    REQUIRE(client.waitForAcknowledgements());
    REQUIRE(server.getAppliedPayloads() == std::vector<std::string>({"a"}));
}

TEST_CASE_METHOD(TestDelivery,
                 "Delivery stops the retries at the maximum attempt count and reports the request",
                 "[Delivery][testRetryLimit]")
{
    // no acknowledgement ever arrives
    startExchange();
    server.setAcknowledgementsLost(true);
    REQUIRE(client.sendRequest("1", "a"));

    // the client repeats up to the bound and then gives up
    size_t sentCount = 1;
    while (sentCount < static_cast<size_t>(MaximumAttemptCount)) {
        REQUIRE(server.serveUntil(sentCount));
        mockClock.advanceTime(RetryTimeout);
        REQUIRE(client.retryDueRequests() == static_cast<size_t>(1));
        ++sentCount;
    }
    REQUIRE(server.serveUntil(sentCount));
    mockClock.advanceTime(RetryTimeout);
    REQUIRE(client.retryDueRequests() == static_cast<size_t>(0));
    REQUIRE(client.getGivenUpIds() == std::vector<std::string>({"1"}));
    REQUIRE(client.getPendingCount() == static_cast<size_t>(0));

    // the server saw every attempt and applied the payload once
    REQUIRE(server.getReceivedCount() == static_cast<size_t>(MaximumAttemptCount));
    REQUIRE(server.getAppliedPayloads() == std::vector<std::string>({"a"}));
}

TEST_CASE_METHOD(TestDelivery,
                 "Delivery does not become exactly once when the server forgets its table",
                 "[Delivery][testExactlyOnceNotOffered]")
{
    // the server applies the request, loses the acknowledgement and then crashes with its table of ids
    startExchange();
    server.setLostAcknowledgementId("1");
    REQUIRE(client.sendRequest("1", "charge"));
    REQUIRE(server.serveUntil(1));
    server.forgetIds();

    // the retry is applied a second time
    mockClock.advanceTime(RetryTimeout);
    REQUIRE(client.retryDueRequests() == static_cast<size_t>(1));
    REQUIRE(server.serveUntil(2));
    REQUIRE(client.waitForAcknowledgements());
    REQUIRE(server.getAppliedPayloads() == std::vector<std::string>({"charge", "charge"}));
}
