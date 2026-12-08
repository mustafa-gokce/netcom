#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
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
 * Send numbered messages "<prefix><number>" until the socket stops taking them or the count is reached.
 * A ROUTER needs the routing id as the first frame, an empty routing id sends the numbered frame alone.
 * Get the number of messages that the socket took, the status of the last send is left in the status.
 */
[[nodiscard]] size_t sendNumbered(Socket::Socket &socket,
                                  const std::string &routingId,
                                  const std::string &prefix,
                                  const size_t count,
                                  Definitions::SocketStatusType &status)
{
    // send until the socket says no or the count is reached
    size_t sentCount = 0;
    status = Definitions::SocketStatusType::SENT;
    while (sentCount < count && status == Definitions::SocketStatusType::SENT) {
        // the routing id goes first when there is one
        std::vector<std::string> texts;
        if (!routingId.empty()) {
            texts.push_back(routingId);
        }
        texts.push_back(prefix + std::to_string(sentCount));
        status = sendNow(socket, texts);

        // keep track of messages that the socket took
        if (status == Definitions::SocketStatusType::SENT) {
            ++sentCount;
        }
    }
    return sentCount;
}

/*
 * Get the numbered texts "<prefix><number>" from zero up to the count.
 */
[[nodiscard]] std::vector<std::string> getNumberedTexts(const std::string &prefix,
                                                        const size_t count)
{
    // number the texts in the order of their sending
    std::vector<std::string> texts;
    for (size_t number = 0; number < count; ++number) {
        texts.push_back(prefix + std::to_string(number));
    }
    return texts;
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
 * Receive every message that is waiting now and get the text of its last frame.
 */
[[nodiscard]] std::vector<std::string> receiveAll(Socket::Socket &socket)
{
    // collect until the socket has nothing more
    std::vector<std::string> lastFrames;
    std::vector<std::string> texts;
    while (receiveNow(socket, texts)) {
        lastFrames.push_back(texts.back());
    }
    return lastFrames;
}

/*
 * Receive and drop every message that is waiting now.
 */
void discardAll(Socket::Socket &socket)
{
    // the messages are of no interest
    [[maybe_unused]] const std::vector<std::string> discarded = receiveAll(socket);
}

/*
 * Get the options of the flow control tests: no linger and quick reconnects.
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

} // namespace

class TestFlowControl
{
public:
    /*
     * Flow control test fixture.
     */
    TestFlowControl()
        : context(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());
    }
    ~TestFlowControl()
    {
        // close context after the sockets of the test
        this->context.reset(nullptr);
    }

    /*
     * Get a TCP endpoint with a port that nobody serves: bind a wildcard port, read it and give it back.
     */
    [[nodiscard]] std::string getDeadEndpoint() const
    {
        // bind a socket to learn a free port and give the port back
        Socket::Socket probeSocket(*this->context, Definitions::SocketType::ROUTER, "probe");
        REQUIRE(probeSocket.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
        REQUIRE(probeSocket.bind(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);
        const std::string endpoint = probeSocket.getLastEndpoint();
        REQUIRE(probeSocket.unbind(endpoint) == Definitions::SocketStatusType::OPENED);

        // expose the endpoint
        return endpoint;
    }

    /*
     * Open a socket with the options and bind it to an endpoint.
     */
    static void bindTo(Socket::Socket &socket,
                       const SocketOptions::SocketOptions &socketOptions,
                       const std::string &endpoint)
    {
        // open and bind
        REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(socket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    }

    /*
     * Open a socket with the options and connect it to an endpoint.
     */
    static void connectTo(Socket::Socket &socket,
                          const SocketOptions::SocketOptions &socketOptions,
                          const std::string &endpoint)
    {
        // open and connect
        REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(socket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    }

    /*
     * Probe a publisher until its subscriber receives, then empty the queue of the subscriber.
     */
    static void waitForSubscription(Socket::Socket &publisher,
                                    Socket::Socket &subscriber,
                                    const std::string &probeText)
    {
        // the publisher drops the probes until the subscription arrived
        std::vector<std::string> texts;
        REQUIRE(TestSupport::waitFor([&publisher, &subscriber, &probeText, &texts]() {
            REQUIRE(sendNow(publisher, {probeText}) == Definitions::SocketStatusType::SENT);
            return receiveNow(subscriber, texts);
        }));
        discardAll(subscriber);
    }

    // delete copy and move operators
    TestFlowControl(const TestFlowControl &other) = delete;
    TestFlowControl &operator=(const TestFlowControl &other) = delete;
    TestFlowControl(TestFlowControl &&other) noexcept = delete;
    TestFlowControl &operator=(TestFlowControl &&other) noexcept = delete;

protected:
    std::unique_ptr<Context::Context> context; // context of the sockets
};

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl options default to the values of Settings and never wait forever",
                 "[FlowControl][testDefaults]")
{
    // the defaults come from Settings
    const SocketOptions::SocketOptions socketOptions;
    REQUIRE(socketOptions.sendHighWaterMark == Settings::SEND_HIGH_WATER_MARK);
    REQUIRE(socketOptions.receiveHighWaterMark == Settings::RECEIVE_HIGH_WATER_MARK);
    REQUIRE(socketOptions.maximumMessageSize == Settings::MaximumMessageSize);
    REQUIRE(socketOptions.lingerTimeout == Settings::SOCKET_LINGER_TIMEOUT_MSEC);
    REQUIRE_FALSE(socketOptions.immediate);
    REQUIRE_FALSE(socketOptions.conflate);

    // the linger timeout is finite and not zero by default
    REQUIRE(socketOptions.lingerTimeout > 0ms);
    REQUIRE(socketOptions.lingerTimeout < std::chrono::hours(1));
}

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl refuses a linger of minus one and one too long for the option",
                 "[FlowControl][testLingerNeverInfinite]")
{
    // the value that libzmq reads as "wait forever" never reaches the socket
    Socket::Socket socket(*context, Definitions::SocketType::PUSH, "linger");
    SocketOptions::SocketOptions socketOptions = getTestOptions();
    socketOptions.lingerTimeout = -1ms;
    REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(socket.getOpened());

    // a duration beyond the range of the option is refused too
    socketOptions.lingerTimeout = std::chrono::milliseconds::max();
    REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(socket.getOpened());

    // zero and a positive value are fine
    static constexpr std::chrono::milliseconds positiveLinger = 250ms;
    socketOptions.lingerTimeout = 0ms;
    REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    socketOptions.lingerTimeout = positiveLinger;
    REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
}

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl refuses a negative high-water mark and takes zero as unlimited",
                 "[FlowControl][testHighWaterMarkValues]")
{
    // libzmq refuses a negative mark on either side
    Socket::Socket socket(*context, Definitions::SocketType::PUSH, "marks");
    SocketOptions::SocketOptions socketOptions = getTestOptions();
    socketOptions.sendHighWaterMark = -1;
    REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    socketOptions.sendHighWaterMark = 1;
    socketOptions.receiveHighWaterMark = -1;
    REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);

    // zero means no limit, so the queue to a dead peer takes far more than the default mark
    static constexpr size_t messageCount = 5 * static_cast<size_t>(Settings::SEND_HIGH_WATER_MARK);
    socketOptions.sendHighWaterMark = 0;
    socketOptions.receiveHighWaterMark = 0;
    connectTo(socket, socketOptions, getDeadEndpoint());
    Definitions::SocketStatusType status = Definitions::SocketStatusType::UNKNOWN;
    REQUIRE(sendNumbered(socket, std::string(), "u", messageCount, status) == messageCount);
    REQUIRE(status == Definitions::SocketStatusType::SENT);
}

TEST_CASE_METHOD(
    TestFlowControl,
    "FlowControl of a PUSH counts the send and receive marks of an inproc pipe together",
    "[FlowControl][testPushHighWaterMark]")
{
    // a PUSH and a PULL with small marks, nobody reads
    static constexpr int pushHighWaterMark = 3;
    static constexpr int pullHighWaterMark = 2;
    static constexpr size_t pipeDepth = static_cast<size_t>(pushHighWaterMark + pullHighWaterMark);
    static constexpr size_t attemptCount = 10 * pipeDepth;
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("flow-push");
    SocketOptions::SocketOptions pushOptions = getTestOptions();
    pushOptions.sendHighWaterMark = pushHighWaterMark;
    SocketOptions::SocketOptions pullOptions = getTestOptions();
    pullOptions.receiveHighWaterMark = pullHighWaterMark;
    Socket::Socket pull(*context, Definitions::SocketType::PULL, "pull");
    Socket::Socket push(*context, Definitions::SocketType::PUSH, "push");
    bindTo(pull, pullOptions, endpoint);
    connectTo(push, pushOptions, endpoint);

    // the queue depth is the sum of both marks and the next send says WOULD_BLOCK
    Definitions::SocketStatusType status = Definitions::SocketStatusType::UNKNOWN;
    REQUIRE(sendNumbered(push, std::string(), "p", attemptCount, status) == pipeDepth);
    REQUIRE(status == Definitions::SocketStatusType::WOULD_BLOCK);

    // the receiver gets every queued message in order, nothing was dropped
    REQUIRE(receiveAll(pull) == getNumberedTexts("p", pipeDepth));

    // the queue has room again
    REQUIRE(sendWaiting(push, {"after"}));
}

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl keeps the frames of a send that would block and sends them later",
                 "[FlowControl][testWouldBlockKeepsFrames]")
{
    // fill an inproc pipe of two messages
    static constexpr int highWaterMark = 1;
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("flow-keep");
    SocketOptions::SocketOptions socketOptions = getTestOptions();
    socketOptions.sendHighWaterMark = highWaterMark;
    socketOptions.receiveHighWaterMark = highWaterMark;
    Socket::Socket pull(*context, Definitions::SocketType::PULL, "pull");
    Socket::Socket push(*context, Definitions::SocketType::PUSH, "push");
    bindTo(pull, socketOptions, endpoint);
    connectTo(push, socketOptions, endpoint);
    REQUIRE(sendNow(push, {"first"}) == Definitions::SocketStatusType::SENT);
    REQUIRE(sendNow(push, {"second"}) == Definitions::SocketStatusType::SENT);

    // the third send would block and leaves both frames as they were
    std::vector<zmq::message_t> frames = getFrames({"head", "tail"});
    REQUIRE(push.send(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(getTexts(frames) == std::vector<std::string>({"head", "tail"}));
    REQUIRE(push.getOutgoingMessageCounter() == static_cast<uint64_t>(2));

    // the receiver makes room and the same frames go out as one message
    std::vector<std::string> texts;
    REQUIRE(receiveWaiting(pull, texts));
    REQUIRE(receiveWaiting(pull, texts));
    REQUIRE(TestSupport::waitFor([&push, &frames]() {
        return push.send(frames, true) == Definitions::SocketStatusType::SENT;
    }));
    REQUIRE(receiveWaiting(pull, texts));
    REQUIRE(texts == std::vector<std::string>({"head", "tail"}));
    REQUIRE(push.getOutgoingMessageCounter() == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl of a DEALER blocks at its mark and delivers the queue in order",
                 "[FlowControl][testDealerBlocks]")
{
    // a DEALER with a small mark connects to a port that nobody serves yet
    static constexpr int highWaterMark = 2;
    static constexpr size_t attemptCount = 10 * static_cast<size_t>(highWaterMark);
    const std::string endpoint = getDeadEndpoint();
    SocketOptions::SocketOptions socketOptions = getTestOptions();
    socketOptions.sendHighWaterMark = highWaterMark;
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    connectTo(dealer, socketOptions, endpoint);

    // the queue of the connect holds the mark, the next send blocks and nothing is lost
    Definitions::SocketStatusType status = Definitions::SocketStatusType::UNKNOWN;
    REQUIRE(sendNumbered(dealer, std::string(), "d", attemptCount, status)
            == static_cast<size_t>(highWaterMark));
    REQUIRE(status == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(dealer.getOutgoingMessageCounter() == static_cast<uint64_t>(highWaterMark));

    // the peer comes up and gets the queue in the order of the sends
    Socket::Socket router(*context, Definitions::SocketType::ROUTER, "router");
    REQUIRE(router.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(TestSupport::waitFor([&router, &endpoint]() {
        return router.bind(endpoint) == Definitions::SocketStatusType::BOUND;
    }));
    std::vector<std::string> received;
    std::vector<std::string> texts;
    while (received.size() < static_cast<size_t>(highWaterMark)) {
        REQUIRE(receiveWaiting(router, texts));
        received.push_back(texts.back());
    }
    REQUIRE(received == getNumberedTexts("d", static_cast<size_t>(highWaterMark)));

    // the queue has room again
    REQUIRE(sendWaiting(dealer, {"after"}));
}

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl of a PUB with a full pipe drops the newest messages and says SENT",
                 "[FlowControl][testPublisherDrops]")
{
    // the full-queue loss: a subscriber that does not read
    static constexpr int highWaterMark = 4;
    static constexpr size_t pipeDepth = static_cast<size_t>(2 * highWaterMark);
    static constexpr size_t messageCount = 10 * pipeDepth;
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("flow-pub");
    SocketOptions::SocketOptions socketOptions = getTestOptions();
    socketOptions.sendHighWaterMark = highWaterMark;
    socketOptions.receiveHighWaterMark = highWaterMark;
    Socket::Socket publisher(*context, Definitions::SocketType::PUB, "publisher");
    Socket::Socket subscriber(*context, Definitions::SocketType::SUB, "subscriber");
    bindTo(publisher, socketOptions, endpoint);
    connectTo(subscriber, socketOptions, endpoint);
    REQUIRE(subscriber.subscribe("") == Definitions::SocketStatusType::OPENED);
    waitForSubscription(publisher, subscriber, "sync");

    // every send succeeds and the messages beyond the pipe are gone without a word
    Definitions::SocketStatusType status = Definitions::SocketStatusType::UNKNOWN;
    REQUIRE(sendNumbered(publisher, std::string(), "n", messageCount, status) == messageCount);
    REQUIRE(status == Definitions::SocketStatusType::SENT);
    const std::vector<std::string> received = receiveAll(subscriber);

    // the oldest ones arrive, at most the sum of both marks and fewer when the publisher still counts read probes
    REQUIRE(received.size() >= static_cast<size_t>(highWaterMark));
    REQUIRE(received.size() <= pipeDepth);
    REQUIRE(received == getNumberedTexts("n", received.size()));
}

TEST_CASE_METHOD(
    TestFlowControl,
    "FlowControl of a ROUTER with a full pipe drops and reports WOULD_BLOCK only when mandatory",
    "[FlowControl][testRouterDrops]")
{
    // two ROUTERs with the same mark, each with a DEALER that does not read
    static constexpr int highWaterMark = 2;
    static constexpr size_t pipeDepth = static_cast<size_t>(2 * highWaterMark);
    static constexpr size_t messageCount = 10 * pipeDepth;
    const std::string routingId = "peer";
    const std::string numberPrefix = "m";
    const std::vector<bool> mandatoryChoices = {false, true};
    std::for_each(mandatoryChoices.cbegin(),
                  mandatoryChoices.cend(),
                  [this, &routingId, &numberPrefix](const bool mandatory) {
                      CAPTURE(mandatory);
                      const std::string endpoint = TestSupport::getUniqueInprocEndpoint(
                          "flow-router");
                      SocketOptions::SocketOptions routerOptions = getTestOptions();
                      routerOptions.sendHighWaterMark = highWaterMark;
                      routerOptions.routerMandatory = mandatory;
                      SocketOptions::SocketOptions dealerOptions = getTestOptions();
                      dealerOptions.receiveHighWaterMark = highWaterMark;
                      dealerOptions.routingId = std::vector<uint8_t>(routingId.cbegin(),
                                                                     routingId.cend());
                      Socket::Socket router(*context, Definitions::SocketType::ROUTER, "router");
                      Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
                      bindTo(router, routerOptions, endpoint);
                      connectTo(dealer, dealerOptions, endpoint);
                      REQUIRE(sendWaiting(dealer, {"hello"}));
                      std::vector<std::string> texts;
                      REQUIRE(receiveWaiting(router, texts));

                      // the sends fill the pipe of both marks
                      Definitions::SocketStatusType status = Definitions::SocketStatusType::UNKNOWN;
                      const size_t sentCount = sendNumbered(router,
                                                            routingId,
                                                            numberPrefix,
                                                            messageCount,
                                                            status);

                      // a mandatory ROUTER says WOULD_BLOCK, the other one says SENT for every message
                      if (mandatory) {
                          REQUIRE(status == Definitions::SocketStatusType::WOULD_BLOCK);
                          REQUIRE(sentCount == pipeDepth);
                      } else {
                          REQUIRE(status == Definitions::SocketStatusType::SENT);
                          REQUIRE(sentCount == messageCount);
                      }

                      // the dealer got the oldest ones either way
                      REQUIRE(receiveAll(dealer) == getNumberedTexts(numberPrefix, pipeDepth));
                  });
}

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl of a conflated SUB keeps only the newest message",
                 "[FlowControl][testConflate]")
{
    // a conflating subscriber and a publisher on one inproc endpoint
    static constexpr size_t messageCount = 100;
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("flow-conflate");
    SocketOptions::SocketOptions subscriberOptions = getTestOptions();
    subscriberOptions.conflate = true;
    Socket::Socket publisher(*context, Definitions::SocketType::PUB, "publisher");
    Socket::Socket subscriber(*context, Definitions::SocketType::SUB, "subscriber");
    bindTo(publisher, getTestOptions(), endpoint);
    connectTo(subscriber, subscriberOptions, endpoint);
    REQUIRE(subscriber.subscribe("") == Definitions::SocketStatusType::OPENED);
    waitForSubscription(publisher, subscriber, "sync");

    // many messages go out and the last one is left
    Definitions::SocketStatusType status = Definitions::SocketStatusType::UNKNOWN;
    REQUIRE(sendNumbered(publisher, std::string(), "n", messageCount, status) == messageCount);
    REQUIRE(receiveAll(subscriber)
            == std::vector<std::string>({"n" + std::to_string(messageCount - 1)}));
}

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl of a conflated SUB conflates over every topic of the socket",
                 "[FlowControl][testConflatePerSocket]")
{
    // with one publisher, a conflating subscriber of every topic holds one message for the whole socket
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("flow-topics");
    SocketOptions::SocketOptions subscriberOptions = getTestOptions();
    subscriberOptions.conflate = true;
    Socket::Socket publisher(*context, Definitions::SocketType::PUB, "publisher");
    Socket::Socket subscriber(*context, Definitions::SocketType::SUB, "subscriber");
    bindTo(publisher, getTestOptions(), endpoint);
    connectTo(subscriber, subscriberOptions, endpoint);
    REQUIRE(subscriber.subscribe("") == Definitions::SocketStatusType::OPENED);
    waitForSubscription(publisher, subscriber, "A sync");

    // the newest message of topic A is lost when a message of topic B follows
    REQUIRE(sendNow(publisher, {"A 1"}) == Definitions::SocketStatusType::SENT);
    REQUIRE(sendNow(publisher, {"A 2"}) == Definitions::SocketStatusType::SENT);
    REQUIRE(sendNow(publisher, {"B 1"}) == Definitions::SocketStatusType::SENT);
    REQUIRE(receiveAll(subscriber) == std::vector<std::string>({"B 1"}));
}

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl of a conflated SUB keeps one frame and cuts a multipart message",
                 "[FlowControl][testConflateSingleFrame]")
{
    // a conflating subscriber of every topic
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("flow-frames");
    SocketOptions::SocketOptions subscriberOptions = getTestOptions();
    subscriberOptions.conflate = true;
    Socket::Socket publisher(*context, Definitions::SocketType::PUB, "publisher");
    Socket::Socket subscriber(*context, Definitions::SocketType::SUB, "subscriber");
    bindTo(publisher, getTestOptions(), endpoint);
    connectTo(subscriber, subscriberOptions, endpoint);
    REQUIRE(subscriber.subscribe("") == Definitions::SocketStatusType::OPENED);
    waitForSubscription(publisher, subscriber, "sync");

    // the queue holds one frame, so of a message of two frames only the last one is left
    REQUIRE(sendNow(publisher, {"head", "tail"}) == Definitions::SocketStatusType::SENT);
    std::vector<std::string> texts;
    REQUIRE(receiveWaiting(subscriber, texts));
    REQUIRE(texts == std::vector<std::string>({"tail"}));
    REQUIRE_FALSE(receiveNow(subscriber, texts));
}

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl without the immediate option queues for a peer that is not connected",
                 "[FlowControl][testNotImmediate]")
{
    // the default queues the message at once, even for a dead peer
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    connectTo(dealer, getTestOptions(), getDeadEndpoint());
    REQUIRE(sendNow(dealer, {"queued"}) == Definitions::SocketStatusType::SENT);
    REQUIRE(dealer.getOutgoingMessageCounter() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl with the immediate option queues only on a completed connection",
                 "[FlowControl][testImmediate]")
{
    // an immediate DEALER has no pipe to a dead peer
    SocketOptions::SocketOptions socketOptions = getTestOptions();
    socketOptions.immediate = true;
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    connectTo(dealer, socketOptions, getDeadEndpoint());
    REQUIRE(sendNow(dealer, {"nowhere"}) == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(dealer.getOutgoingMessageCounter() == static_cast<uint64_t>(0));

    // it takes messages once the connection to a live peer is complete
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("flow-immediate");
    Socket::Socket router(*context, Definitions::SocketType::ROUTER, "router");
    Socket::Socket liveDealer(*context, Definitions::SocketType::DEALER, "live");
    bindTo(router, getTestOptions(), endpoint);
    connectTo(liveDealer, socketOptions, endpoint);
    REQUIRE(sendWaiting(liveDealer, {"there"}));
    std::vector<std::string> texts;
    REQUIRE(receiveWaiting(router, texts));
    REQUIRE(texts.back() == "there");
}

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl drops a frame above the maximum message size and its connection",
                 "[FlowControl][testMaximumMessageSize]")
{
    // a receiver that takes small frames only
    static constexpr size_t maximumMessageSize = 100;
    SocketOptions::SocketOptions receiverOptions = getTestOptions();
    receiverOptions.maximumMessageSize = maximumMessageSize;
    Socket::Socket receiver(*context, Definitions::SocketType::PULL, "receiver");
    Socket::Socket sender(*context, Definitions::SocketType::PUSH, "sender");
    bindTo(receiver, receiverOptions, TestSupport::getWildcardEndpoint());
    connectTo(sender, getTestOptions(), receiver.getLastEndpoint());

    // a frame of exactly the limit arrives
    REQUIRE(sendWaiting(sender, {std::string(maximumMessageSize, 'a')}));
    std::vector<std::string> texts;
    REQUIRE(receiveWaiting(receiver, texts));
    REQUIRE(texts.at(0).size() == maximumMessageSize);

    // a frame of one byte more is dropped with the connection, and the sender must reconnect
    REQUIRE(sendWaiting(sender, {std::string(maximumMessageSize + 1, 'b')}));
    REQUIRE(TestSupport::waitFor([&sender, &receiver, &texts]() {
        // a send may find the queue full while the sender reconnects, the next round tries again
        [[maybe_unused]] const Definitions::SocketStatusType socketStatusType = sendNow(sender,
                                                                                        {"small"});
        return receiveNow(receiver, texts);
    }));

    // the first message after the big one is a small one, the big one never came
    REQUIRE(texts.at(0) == "small");
    const std::vector<std::string> later = receiveAll(receiver);
    REQUIRE(std::all_of(later.cbegin(), later.cend(), [](const std::string &text) {
        return text == "small";
    }));
}

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl refuses a maximum message size that no option can hold",
                 "[FlowControl][testMaximumMessageSizeRange]")
{
    // the largest size that fits an int64 is fine, one more is not
    static constexpr size_t largestSize = static_cast<size_t>(std::numeric_limits<int64_t>::max());
    Socket::Socket socket(*context, Definitions::SocketType::PULL, "range");
    SocketOptions::SocketOptions socketOptions = getTestOptions();
    socketOptions.maximumMessageSize = largestSize;
    REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    socketOptions.maximumMessageSize = largestSize + 1;
    REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(socket.getOpened());
}

TEST_CASE_METHOD(TestFlowControl,
                 "FlowControl of a receive on an empty queue says WOULD_BLOCK without waiting",
                 "[FlowControl][testReceiveWouldBlock]")
{
    // a PULL socket with nothing to read clears the frames of the caller
    Socket::Socket pull(*context, Definitions::SocketType::PULL, "pull");
    REQUIRE(pull.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    std::vector<zmq::message_t> frames = getFrames({"stale"});
    REQUIRE(pull.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(frames.empty());
}
