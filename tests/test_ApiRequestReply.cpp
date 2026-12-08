#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>
#include <zmq_addon.hpp>

#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

class TestApiRequestReply
{
public:
    /*
     * ZeroMQ request-reply API test fixture.
     */
    TestApiRequestReply()
    {
        // initialize context
        this->context.reset(new zmq::context_t());
    }
    ~TestApiRequestReply()
    {
        // close context (every socket of a test is closed before)
        this->context.reset(nullptr);
    }

    /*
     * Open a socket of the type that drops unsent messages at close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const zmq::socket_type socketType)
    {
        // open the socket with a linger of zero
        zmq::socket_t socket(*context, socketType);
        socket.set(zmq::sockopt::linger, 0);

        // expose the socket
        return socket;
    }

    /*
     * Open reply sockets that each bind an endpoint of their own, and connect the requester to all of them in order.
     */
    void openRepliers(zmq::socket_t &requester,
                      const std::string &feature,
                      const size_t replierCount,
                      std::vector<zmq::socket_t> &repliers)
    {
        // bind each replier and connect the requester to it
        repliers.clear();
        for (size_t replierIndex = 0; replierIndex < replierCount; ++replierIndex) {
            const std::string endpoint = TestSupport::getUniqueInprocEndpoint(
                feature + "-" + std::to_string(replierIndex));
            repliers.push_back(openSocket(zmq::socket_type::rep));
            repliers.back().bind(endpoint);
            requester.connect(endpoint);
        }
    }

    /*
     * Send a text as a message without waiting.
     * Get false when the send would block.
     */
    [[nodiscard]] static bool sendText(zmq::socket_t &socket, const std::string &text)
    {
        // send the one frame
        return socket.send(zmq::buffer(text), zmq::send_flags::dontwait).has_value();
    }

    /*
     * Receive a text with a bounded wait.
     * Get false when no message arrives in time.
     */
    [[nodiscard]] static bool receiveText(zmq::socket_t &socket, std::string &text)
    {
        // wait for one frame
        return TestSupport::waitFor([&socket, &text]() {
            zmq::message_t frame;
            if (!socket.recv(frame, zmq::recv_flags::dontwait).has_value()) {
                return false;
            }
            text = frame.to_string();
            return true;
        });
    }

    /*
     * Receive a text from the first of the sockets that gets one, with a bounded wait.
     * Get false when no message arrives in time.
     */
    [[nodiscard]] static bool receiveFromAny(std::vector<zmq::socket_t> &sockets,
                                             size_t &index,
                                             std::string &text)
    {
        // look at every socket until one has a message, the index of the socket is the result
        return TestSupport::waitFor([&sockets, &index, &text]() {
            zmq::message_t frame;
            for (size_t socketIndex = 0; socketIndex < sockets.size(); ++socketIndex) {
                if (sockets.at(socketIndex).recv(frame, zmq::recv_flags::dontwait).has_value()) {
                    index = socketIndex;
                    text = frame.to_string();
                    return true;
                }
            }
            return false;
        });
    }

    /*
     * Send a text with the C API, which reports an error instead of throwing.
     * Get the error number, zero for success.
     */
    [[nodiscard]] static int sendRaw(zmq::socket_t &socket, const std::string &text)
    {
        // send without waiting
        const int result = zmq_send(socket.handle(), text.data(), text.size(), ZMQ_DONTWAIT);
        return result == -1 ? zmq_errno() : 0;
    }

    /*
     * Receive with the C API, which reports an error instead of throwing.
     * Get the error number, zero for success.
     */
    [[nodiscard]] static int receiveRaw(zmq::socket_t &socket)
    {
        // receive without waiting
        std::array<char, ReceiveBufferSize> room = {};
        const int result = zmq_recv(socket.handle(), room.data(), room.size(), ZMQ_DONTWAIT);
        return result == -1 ? zmq_errno() : 0;
    }

    // delete copy and move operators
    TestApiRequestReply(const TestApiRequestReply &other) = delete;
    TestApiRequestReply &operator=(const TestApiRequestReply &other) = delete;
    TestApiRequestReply(TestApiRequestReply &&other) noexcept = delete;
    TestApiRequestReply &operator=(TestApiRequestReply &&other) noexcept = delete;

protected:
    static constexpr size_t RequestIdSize = 4; // bytes of the request id that the correlation adds
    static constexpr size_t ReceiveBufferSize = 64;     // room for a received test message
    static constexpr size_t RoundCount = 3;             // rounds of the lockstep case
    static constexpr size_t ReplierCount = 3;           // repliers of the round-robin case
    static constexpr size_t RoundRobinRequestCount = 9; // requests of the round-robin case
    static constexpr size_t RelaxedReplierCount = 2;    // repliers of the relaxed case
    static constexpr size_t TwoRequesterCount = 2;      // requesters of the case with two of them
    static constexpr std::chrono::milliseconds ShortTimeout = std::chrono::milliseconds(
        20); // wait of a receive that is expected to fail

protected:
    std::unique_ptr<zmq::context_t> context; // context of the sockets of the case
};

TEST_CASE_METHOD(TestApiRequestReply,
                 "Request gets its reply in lockstep",
                 "[ApiRequestReply][testRoundTrip]")
{
    // connect a requester to a replier
    zmq::socket_t replier = openSocket(zmq::socket_type::rep);
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("round-trip");
    replier.bind(endpoint);
    requester.connect(endpoint);

    // several rounds, each one completes before the next starts
    std::string text;
    for (size_t round = 0; round < RoundCount; ++round) {
        const std::string request = "request " + std::to_string(round);
        REQUIRE(sendText(requester, request));
        REQUIRE(receiveText(replier, text));
        REQUIRE(text == request);
        REQUIRE(sendText(replier, "reply " + std::to_string(round)));
        REQUIRE(receiveText(requester, text));
        REQUIRE(text == "reply " + std::to_string(round));
    }
}

TEST_CASE_METHOD(TestApiRequestReply,
                 "Request gets its reply over a TCP connection",
                 "[ApiRequestReply][testOverTcp]")
{
    // connect over a wildcard port
    zmq::socket_t replier = openSocket(zmq::socket_type::rep);
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    replier.bind(TestSupport::getWildcardEndpoint());
    requester.connect(replier.get(zmq::sockopt::last_endpoint));

    // one round
    std::string text;
    REQUIRE(sendText(requester, "ping"));
    REQUIRE(receiveText(replier, text));
    REQUIRE(text == "ping");
    REQUIRE(sendText(replier, "pong"));
    REQUIRE(receiveText(requester, text));
    REQUIRE(text == "pong");
}

TEST_CASE_METHOD(TestApiRequestReply,
                 "Out of order calls fail with EFSM",
                 "[ApiRequestReply][testStateMachine]")
{
    // connect a requester to a replier
    zmq::socket_t replier = openSocket(zmq::socket_type::rep);
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("state-machine");
    replier.bind(endpoint);
    requester.connect(endpoint);

    // the requester cannot receive before it sent, the replier cannot send before it received
    REQUIRE(receiveRaw(requester) == EFSM);
    REQUIRE(sendRaw(replier, "early") == EFSM);

    // the requester cannot send twice in a row
    REQUIRE(sendRaw(requester, "one") == 0);
    REQUIRE(sendRaw(requester, "two") == EFSM);

    // the replier cannot receive twice in a row
    std::string text;
    REQUIRE(receiveText(replier, text));
    REQUIRE(text == "one");
    REQUIRE(receiveRaw(replier) == EFSM);

    // the answer completes the round, and a second answer is out of order
    REQUIRE(sendRaw(replier, "answer") == 0);
    REQUIRE(sendRaw(replier, "again") == EFSM);
    REQUIRE(receiveText(requester, text));
    REQUIRE(text == "answer");

    // after the reply the requester is back at the start
    REQUIRE(receiveRaw(requester) == EFSM);
    REQUIRE(sendRaw(requester, "next") == 0);
}

TEST_CASE_METHOD(TestApiRequestReply,
                 "Requester without a pipe cannot send without waiting",
                 "[ApiRequestReply][testBlocking]")
{
    // a requester that neither binds nor connects has no pipe to queue the request in
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    REQUIRE(sendRaw(requester, "nobody") == EAGAIN);

    // the failed send leaves the state at the start, so the next call is a send again
    REQUIRE(receiveRaw(requester) == EFSM);
}

TEST_CASE_METHOD(TestApiRequestReply,
                 "Lost reply blocks the requester until its timeout and a new socket recovers",
                 "[ApiRequestReply][testTimeoutRecovery]")
{
    // a replier that takes the request and never answers in time
    zmq::socket_t replier = openSocket(zmq::socket_type::rep);
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("timeout-recovery");
    replier.bind(endpoint);
    requester.connect(endpoint);
    requester.set(zmq::sockopt::rcvtimeo, static_cast<int>(ShortTimeout.count()));
    REQUIRE(sendText(requester, "lost"));
    std::string text;
    REQUIRE(receiveText(replier, text));
    REQUIRE(text == "lost");

    // the blocking receive gives up with EAGAIN, and the socket is stuck: it still waits for the reply
    std::array<char, ReceiveBufferSize> room = {};
    REQUIRE(zmq_recv(requester.handle(), room.data(), room.size(), 0) == -1);
    REQUIRE(zmq_errno() == EAGAIN);
    REQUIRE(sendRaw(requester, "again") == EFSM);

    // the recovery closes the stuck socket and opens a new one in its place
    requester = openSocket(zmq::socket_type::req);
    requester.connect(endpoint);

    // the late answer goes to the closed socket and is lost, the new request gets its own answer
    REQUIRE(sendText(replier, "late"));
    REQUIRE(sendText(requester, "retry"));
    REQUIRE(receiveText(replier, text));
    REQUIRE(text == "retry");
    REQUIRE(sendText(replier, "answer"));
    REQUIRE(receiveText(requester, text));
    REQUIRE(text == "answer");
}

TEST_CASE_METHOD(TestApiRequestReply,
                 "Requester sends to its three repliers in turn",
                 "[ApiRequestReply][testRoundRobin]")
{
    // three repliers and a requester that is connected to all of them
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    std::vector<zmq::socket_t> repliers;
    openRepliers(requester, "round-robin", ReplierCount, repliers);

    // each round is answered by the replier that got the request
    std::vector<size_t> served;
    for (size_t round = 0; round < RoundRobinRequestCount; ++round) {
        std::string text;
        size_t index = 0;
        REQUIRE(sendText(requester, "request " + std::to_string(round)));
        REQUIRE(receiveFromAny(repliers, index, text));
        REQUIRE(text == "request " + std::to_string(round));
        served.push_back(index);
        REQUIRE(sendText(repliers.at(index), "reply"));
        REQUIRE(receiveText(requester, text));
        REQUIRE(text == "reply");
    }

    // the first three requests reach three different repliers
    REQUIRE_FALSE(served.at(0) == served.at(1));
    REQUIRE_FALSE(served.at(1) == served.at(2));
    REQUIRE_FALSE(served.at(0) == served.at(2));

    // and the order repeats, so every replier serves three requests
    for (size_t round = ReplierCount; round < served.size(); ++round) {
        REQUIRE(served.at(round) == served.at(round - ReplierCount));
    }
}

TEST_CASE_METHOD(TestApiRequestReply,
                 "Relaxed requester sends again and drops a late reply of another peer",
                 "[ApiRequestReply][testRelaxed]")
{
    // two repliers and a relaxed requester
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    requester.set(zmq::sockopt::req_relaxed, true);
    std::vector<zmq::socket_t> repliers;
    openRepliers(requester, "relaxed", RelaxedReplierCount, repliers);

    // the first request goes to one replier, which does not answer in time
    std::string text;
    size_t silent = 0;
    REQUIRE(sendText(requester, "lost"));
    REQUIRE(receiveFromAny(repliers, silent, text));
    REQUIRE(text == "lost");

    // the requester gives up on it and sends the next request, which goes to the other replier
    REQUIRE(sendText(requester, "retry"));
    zmq::socket_t &answering = repliers.at((silent + 1) % RelaxedReplierCount);
    REQUIRE(receiveText(answering, text));
    REQUIRE(text == "retry");

    // the late answer comes from another peer than the one asked last, so the requester drops it
    REQUIRE(sendText(repliers.at(silent), "late"));
    REQUIRE(sendText(answering, "recovered"));
    REQUIRE(receiveText(requester, text));
    REQUIRE(text == "recovered");
}

TEST_CASE_METHOD(TestApiRequestReply,
                 "Relaxed requester takes a late reply of the same peer as its answer",
                 "[ApiRequestReply][testRelaxedLateReply]")
{
    // a relaxed requester asks twice before its only replier answers
    zmq::socket_t replier = openSocket(zmq::socket_type::rep);
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("relaxed-late-reply");
    replier.bind(endpoint);
    requester.set(zmq::sockopt::req_relaxed, true);
    requester.connect(endpoint);
    REQUIRE(sendText(requester, "first"));
    std::string text;
    REQUIRE(receiveText(replier, text));
    REQUIRE(text == "first");
    REQUIRE(sendText(requester, "second"));

    // the answer to the first request comes from the peer that was asked last, so it passes as the answer
    REQUIRE(sendText(replier, "answer to first"));
    REQUIRE(receiveText(requester, text));
    REQUIRE(text == "answer to first");
}

TEST_CASE_METHOD(TestApiRequestReply,
                 "Correlated requester drops the late reply of an abandoned request",
                 "[ApiRequestReply][testCorrelate]")
{
    // a relaxed and correlating requester asks twice before its only replier answers
    zmq::socket_t replier = openSocket(zmq::socket_type::rep);
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("correlate");
    replier.bind(endpoint);
    requester.set(zmq::sockopt::req_relaxed, true);
    requester.set(zmq::sockopt::req_correlate, true);
    requester.connect(endpoint);
    REQUIRE(sendText(requester, "first"));
    std::string text;
    REQUIRE(receiveText(replier, text));
    REQUIRE(text == "first");
    REQUIRE(sendText(requester, "second"));

    // the answer to the first request carries the old request id, so the requester drops it
    REQUIRE(sendText(replier, "answer to first"));
    REQUIRE(receiveText(replier, text));
    REQUIRE(text == "second");
    REQUIRE(sendText(replier, "answer to second"));
    REQUIRE(receiveText(requester, text));
    REQUIRE(text == "answer to second");
}

TEST_CASE_METHOD(TestApiRequestReply,
                 "Correlation adds a request id frame to the envelope",
                 "[ApiRequestReply][testCorrelateEnvelope]")
{
    // a correlating requester talks to a router that shows the envelope
    zmq::socket_t router = openSocket(zmq::socket_type::router);
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("correlate-envelope");
    router.bind(endpoint);
    requester.connect(endpoint);
    requester.set(zmq::sockopt::req_correlate, true);
    requester.set(zmq::sockopt::req_relaxed, true);
    REQUIRE(sendText(requester, "body"));

    // routing id, request id, empty delimiter, body
    std::vector<zmq::message_t> parts;
    REQUIRE(TestSupport::waitFor([&router, &parts]() {
        return zmq::recv_multipart(router, std::back_inserter(parts), zmq::recv_flags::dontwait)
            .has_value();
    }));
    REQUIRE(parts.size() == static_cast<size_t>(4));
    REQUIRE(parts.at(1).size() == RequestIdSize);
    REQUIRE(parts.at(2).empty());
    REQUIRE(parts.at(3).to_string() == "body");

    // the reply echoes the envelope and the requester accepts it
    std::vector<zmq::message_t> reply;
    reply.emplace_back(parts.at(0).data(), parts.at(0).size());
    reply.emplace_back(parts.at(1).data(), parts.at(1).size());
    reply.emplace_back();
    reply.emplace_back(std::string("echo"));
    REQUIRE(zmq::send_multipart(router, reply).has_value());
    std::string text;
    REQUIRE(receiveText(requester, text));
    REQUIRE(text == "echo");
}

TEST_CASE_METHOD(TestApiRequestReply,
                 "Request and reply carry several frames",
                 "[ApiRequestReply][testMultipart]")
{
    // connect a requester to a replier
    zmq::socket_t replier = openSocket(zmq::socket_type::rep);
    zmq::socket_t requester = openSocket(zmq::socket_type::req);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("multipart");
    replier.bind(endpoint);
    requester.connect(endpoint);

    // a request of three frames
    std::vector<zmq::message_t> request;
    request.emplace_back(std::string("verb"));
    request.emplace_back();
    request.emplace_back(std::string("argument"));
    REQUIRE(zmq::send_multipart(requester, request).has_value());
    std::vector<zmq::message_t> received;
    REQUIRE(TestSupport::waitFor([&replier, &received]() {
        return zmq::recv_multipart(replier, std::back_inserter(received), zmq::recv_flags::dontwait)
            .has_value();
    }));
    REQUIRE(received.size() == static_cast<size_t>(3));
    REQUIRE(received.at(0).to_string() == "verb");
    REQUIRE(received.at(1).empty());
    REQUIRE(received.at(2).to_string() == "argument");

    // a reply of two frames
    std::vector<zmq::message_t> reply;
    reply.emplace_back(std::string("status"));
    reply.emplace_back(std::string("detail"));
    REQUIRE(zmq::send_multipart(replier, reply).has_value());
    received.clear();
    REQUIRE(TestSupport::waitFor([&requester, &received]() {
        return zmq::recv_multipart(requester,
                                   std::back_inserter(received),
                                   zmq::recv_flags::dontwait)
            .has_value();
    }));
    REQUIRE(received.size() == static_cast<size_t>(2));
    REQUIRE(received.at(0).to_string() == "status");
    REQUIRE(received.at(1).to_string() == "detail");
}

TEST_CASE_METHOD(TestApiRequestReply,
                 "Replier serves two requesters one at a time and each gets its own answer",
                 "[ApiRequestReply][testTwoRequesters]")
{
    // two requesters on one replier
    zmq::socket_t replier = openSocket(zmq::socket_type::rep);
    zmq::socket_t firstRequester = openSocket(zmq::socket_type::req);
    zmq::socket_t secondRequester = openSocket(zmq::socket_type::req);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("two-requesters");
    replier.bind(endpoint);
    firstRequester.connect(endpoint);
    secondRequester.connect(endpoint);

    // both ask, the replier takes one request, answers it and only then takes the next one
    REQUIRE(sendText(firstRequester, "from first"));
    REQUIRE(sendText(secondRequester, "from second"));
    std::string text;
    for (size_t round = 0; round < TwoRequesterCount; ++round) {
        REQUIRE(receiveText(replier, text));
        REQUIRE(receiveRaw(replier) == EFSM);
        REQUIRE(sendText(replier, "answer to " + text));
    }

    // the reply socket routes each answer back to the requester that asked
    REQUIRE(receiveText(firstRequester, text));
    REQUIRE(text == "answer to from first");
    REQUIRE(receiveText(secondRequester, text));
    REQUIRE(text == "answer to from second");
}

TEST_CASE_METHOD(TestApiRequestReply,
                 "Socket type constants open the sockets of their types",
                 "[ApiRequestReply][testTypeConstants]")
{
    // the numbers of the C API and the enum of cppzmq name the same types
    REQUIRE(static_cast<int>(zmq::socket_type::req) == ZMQ_REQ);
    REQUIRE(static_cast<int>(zmq::socket_type::rep) == ZMQ_REP);
    {
        // a request socket from the number
        zmq::socket_t socket(*context, ZMQ_REQ);
        socket.set(zmq::sockopt::linger, 0);
        REQUIRE(socket.get(zmq::sockopt::socket_type) == zmq::socket_type::req);
    }
    {
        // a reply socket from the number
        zmq::socket_t socket(*context, ZMQ_REP);
        socket.set(zmq::sockopt::linger, 0);
        REQUIRE(socket.get(zmq::sockopt::socket_type) == zmq::socket_type::rep);
    }
}
