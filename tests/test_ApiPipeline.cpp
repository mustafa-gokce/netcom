#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>
#include <zmq_addon.hpp>

#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

class TestApiPipeline
{
public:
    /*
     * ZeroMQ pipeline and exclusive pair API test fixture.
     */
    TestApiPipeline()
    {
        // initialize context
        this->context.reset(new zmq::context_t());
    }
    ~TestApiPipeline()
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
        zmq::socket_t socket(*this->context, socketType);
        socket.set(zmq::sockopt::linger, 0);

        // expose the socket
        return socket;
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
     * Take every text that waits on a socket right now, without waiting for more.
     */
    [[nodiscard]] static std::vector<std::string> receiveAvailable(zmq::socket_t &socket)
    {
        // read until the socket has nothing
        std::vector<std::string> texts;
        zmq::message_t frame;
        while (socket.recv(frame, zmq::recv_flags::dontwait).has_value()) {
            texts.push_back(frame.to_string());
        }

        // expose the texts
        return texts;
    }

    /*
     * Check that nothing waits on a socket right now.
     */
    [[nodiscard]] static bool isIdle(zmq::socket_t &socket)
    {
        // a receive without waiting gives nothing
        zmq::message_t frame;
        return !socket.recv(frame, zmq::recv_flags::dontwait).has_value();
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

    /*
     * Count the texts that start with a prefix.
     */
    [[nodiscard]] static size_t countPrefix(const std::vector<std::string> &texts,
                                            const std::string &prefix)
    {
        // compare the start of each text
        return static_cast<size_t>(
            std::count_if(texts.cbegin(), texts.cend(), [&prefix](const std::string &text) {
                return text.compare(0, prefix.size(), prefix) == 0;
            }));
    }

    /*
     * Run a worker thread: pull texts, answer each one with a prefix and push it on, until told to stop.
     * The thread opens its own sockets.
     */
    void runWorker(const std::string &inputEndpoint,
                   const std::string &outputEndpoint,
                   const std::atomic<bool> &stopRequested,
                   std::vector<std::string> &handled)
    {
        // the sockets of this thread
        zmq::socket_t input = openSocket(zmq::socket_type::pull);
        zmq::socket_t output = openSocket(zmq::socket_type::push);
        input.connect(inputEndpoint);
        output.connect(outputEndpoint);

        // handle each task as it comes, a stop request or a timeout ends the loop
        std::string text;
        bool received = true;
        while (received && !stopRequested.load()) {
            received = TestSupport::waitFor([&input, &text, &stopRequested]() {
                zmq::message_t frame;
                if (input.recv(frame, zmq::recv_flags::dontwait).has_value()) {
                    text = frame.to_string();
                    return true;
                }
                return stopRequested.load();
            });
            if (received && !stopRequested.load()) {
                handled.push_back(text);
                received = TestSupport::waitFor(
                    [&output, &text]() { return sendText(output, "done " + text); });
            }
        }
    }

    // delete copy and move operators
    TestApiPipeline(const TestApiPipeline &other) = delete;
    TestApiPipeline &operator=(const TestApiPipeline &other) = delete;
    TestApiPipeline(TestApiPipeline &&other) noexcept = delete;
    TestApiPipeline &operator=(TestApiPipeline &&other) noexcept = delete;

protected:
    static constexpr size_t TaskCount = 10;         // messages that a ventilator sends
    static constexpr size_t FloodCount = 100;       // messages that fill a queue
    static constexpr size_t ReceiveBufferSize = 16; // room for a received test message
    static constexpr size_t PullerCount = 3;        // pullers of the load balancing case
    static constexpr size_t MessagesPerPuller = 3;  // messages that each of them gets
    static constexpr size_t MultipartCount = 4;     // messages of two frames in the multipart case
    static constexpr size_t FramesPerMessage = 2;   // frames of each of them
    static constexpr size_t WorkerCount = 2;        // workers of the pipeline cases
    static constexpr int QueueLimit = 1;            // high water mark of the full queue cases

protected:
    std::unique_ptr<zmq::context_t> context; // context of the sockets of the case
};

TEST_CASE_METHOD(TestApiPipeline, "Pushed messages arrive in order", "[ApiPipeline][testPushPull]")
{
    // connect a pusher to a puller
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("push-pull");
    puller.bind(endpoint);
    pusher.connect(endpoint);
    for (size_t index = 0; index < TaskCount; ++index) {
        REQUIRE(sendText(pusher, "task " + std::to_string(index)));
    }

    // they arrive in the order of sending
    for (size_t index = 0; index < TaskCount; ++index) {
        std::string text;
        REQUIRE(receiveText(puller, text));
        REQUIRE(text == "task " + std::to_string(index));
    }
    REQUIRE(isIdle(puller));
}

TEST_CASE_METHOD(TestApiPipeline,
                 "Pushed messages cross a TCP connection in order",
                 "[ApiPipeline][testOverTcp]")
{
    // the puller binds a wildcard port and the pusher connects
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    puller.bind(TestSupport::getWildcardEndpoint());
    pusher.connect(puller.get(zmq::sockopt::last_endpoint));
    for (size_t index = 0; index < FloodCount; ++index) {
        REQUIRE(sendText(pusher, "task " + std::to_string(index)));
    }
    for (size_t index = 0; index < FloodCount; ++index) {
        std::string text;
        REQUIRE(receiveText(puller, text));
        REQUIRE(text == "task " + std::to_string(index));
    }
}

TEST_CASE_METHOD(TestApiPipeline,
                 "Pusher balances its load over the pullers in turn",
                 "[ApiPipeline][testLoadBalancing]")
{
    // a pusher with three pullers
    zmq::socket_t first = openSocket(zmq::socket_type::pull);
    zmq::socket_t second = openSocket(zmq::socket_type::pull);
    zmq::socket_t third = openSocket(zmq::socket_type::pull);
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    const std::string firstEndpoint = TestSupport::getUniqueInprocEndpoint("balancing-first");
    const std::string secondEndpoint = TestSupport::getUniqueInprocEndpoint("balancing-second");
    const std::string thirdEndpoint = TestSupport::getUniqueInprocEndpoint("balancing-third");
    first.bind(firstEndpoint);
    second.bind(secondEndpoint);
    third.bind(thirdEndpoint);
    pusher.connect(firstEndpoint);
    pusher.connect(secondEndpoint);
    pusher.connect(thirdEndpoint);

    // nine messages go three to each puller, in turn
    for (size_t index = 0; index < PullerCount * MessagesPerPuller; ++index) {
        REQUIRE(sendText(pusher, std::to_string(index)));
    }
    const std::vector<std::vector<std::string>> texts = {receiveAvailable(first),
                                                         receiveAvailable(second),
                                                         receiveAvailable(third)};

    // the messages of one puller are every third one, and the pullers start with different ones
    std::vector<size_t> starts;
    std::for_each(texts.cbegin(),
                  texts.cend(),
                  [&starts](const std::vector<std::string> &pullerTexts) {
                      REQUIRE(pullerTexts.size() == MessagesPerPuller);
                      const size_t start = std::stoul(pullerTexts.at(0));
                      starts.push_back(start);
                      for (size_t index = 0; index < pullerTexts.size(); ++index) {
                          REQUIRE(pullerTexts.at(index)
                                  == std::to_string(start + index * PullerCount));
                      }
                  });
    std::sort(starts.begin(), starts.end());
    REQUIRE(starts == std::vector<size_t>({0, 1, 2}));
}

TEST_CASE_METHOD(TestApiPipeline,
                 "Pusher keeps whole messages together when it balances",
                 "[ApiPipeline][testMultipartBalancing]")
{
    // a pusher with two pullers
    zmq::socket_t first = openSocket(zmq::socket_type::pull);
    zmq::socket_t second = openSocket(zmq::socket_type::pull);
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    const std::string firstEndpoint = TestSupport::getUniqueInprocEndpoint("multipart-first");
    const std::string secondEndpoint = TestSupport::getUniqueInprocEndpoint("multipart-second");
    first.bind(firstEndpoint);
    second.bind(secondEndpoint);
    pusher.connect(firstEndpoint);
    pusher.connect(secondEndpoint);

    // four messages of two frames
    const std::string headPrefix = "head ";
    const std::string bodyPrefix = "body ";
    for (size_t index = 0; index < MultipartCount; ++index) {
        std::vector<zmq::message_t> parts;
        parts.emplace_back(headPrefix + std::to_string(index));
        parts.emplace_back(bodyPrefix + std::to_string(index));
        REQUIRE(zmq::send_multipart(pusher, parts, zmq::send_flags::dontwait).has_value());
    }

    // each puller gets two whole messages: every head is followed by its own body
    const std::vector<std::vector<std::string>> texts = {receiveAvailable(first),
                                                         receiveAvailable(second)};
    const size_t frameCount = MultipartCount / texts.size() * FramesPerMessage;
    std::for_each(texts.cbegin(),
                  texts.cend(),
                  [&headPrefix, &bodyPrefix, frameCount](
                      const std::vector<std::string> &pullerTexts) {
                      REQUIRE(pullerTexts.size() == frameCount);
                      for (size_t index = 0; index < pullerTexts.size(); index += FramesPerMessage) {
                          const std::string &head = pullerTexts.at(index);
                          REQUIRE(head.compare(0, headPrefix.size(), headPrefix) == 0);
                          REQUIRE(pullerTexts.at(index + 1)
                                  == bodyPrefix + head.substr(headPrefix.size()));
                      }
                  });
}

TEST_CASE_METHOD(TestApiPipeline,
                 "Pusher skips a puller whose queue is full",
                 "[ApiPipeline][testFullPeer]")
{
    // a puller with a queue of one that does not read, and one that has room
    zmq::socket_t stalled = openSocket(zmq::socket_type::pull);
    zmq::socket_t ready = openSocket(zmq::socket_type::pull);
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    stalled.set(zmq::sockopt::rcvhwm, QueueLimit);
    pusher.set(zmq::sockopt::sndhwm, QueueLimit);
    const std::string stalledEndpoint = TestSupport::getUniqueInprocEndpoint("full-stalled");
    const std::string readyEndpoint = TestSupport::getUniqueInprocEndpoint("full-ready");
    stalled.bind(stalledEndpoint);
    ready.bind(readyEndpoint);
    pusher.connect(stalledEndpoint);
    pusher.connect(readyEndpoint);

    // every send is accepted, the stalled puller holds only what fits into its pipe (both limits on inproc)
    for (size_t index = 0; index < FloodCount; ++index) {
        REQUIRE(sendText(pusher, std::to_string(index)));
    }
    const std::vector<std::string> stalledTexts = receiveAvailable(stalled);
    const std::vector<std::string> readyTexts = receiveAvailable(ready);
    REQUIRE(stalledTexts.size() <= static_cast<size_t>(QueueLimit + QueueLimit));
    REQUIRE(stalledTexts.size() + readyTexts.size() == FloodCount);
}

TEST_CASE_METHOD(TestApiPipeline,
                 "Pusher whose only puller is full reports EAGAIN instead of dropping",
                 "[ApiPipeline][testHighWaterMark]")
{
    // a puller with a queue of one that does not read
    zmq::socket_t stalled = openSocket(zmq::socket_type::pull);
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    stalled.set(zmq::sockopt::rcvhwm, QueueLimit);
    pusher.set(zmq::sockopt::sndhwm, QueueLimit);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("high-water-mark");
    stalled.bind(endpoint);
    pusher.connect(endpoint);

    // the sends fill the pipe, then a send that must not wait fails with EAGAIN
    size_t accepted = 0;
    int lastError = sendRaw(pusher, "fill");
    while (lastError == 0 && accepted < FloodCount) {
        ++accepted;
        lastError = sendRaw(pusher, "fill");
    }
    REQUIRE(lastError == EAGAIN);
    REQUIRE(accepted > static_cast<size_t>(0));

    // nothing was dropped: the puller holds every accepted message
    REQUIRE(receiveAvailable(stalled).size() == accepted);
}

TEST_CASE_METHOD(TestApiPipeline,
                 "Puller takes from its pushers fairly",
                 "[ApiPipeline][testFairQueueing]")
{
    // two pushers on one puller, one sends all its messages before the other starts
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    zmq::socket_t noisy = openSocket(zmq::socket_type::push);
    zmq::socket_t quiet = openSocket(zmq::socket_type::push);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("fair");
    puller.bind(endpoint);
    noisy.connect(endpoint);
    quiet.connect(endpoint);
    for (size_t index = 0; index < FloodCount; ++index) {
        REQUIRE(sendText(noisy, "noisy " + std::to_string(index)));
    }
    for (size_t index = 0; index < TaskCount; ++index) {
        REQUIRE(sendText(quiet, "quiet " + std::to_string(index)));
    }

    // the quiet one is not stuck behind the noisy one, its messages come among the first twenty
    std::vector<std::string> firstTexts;
    for (size_t index = 0; index < TaskCount * 2; ++index) {
        std::string text;
        REQUIRE(receiveText(puller, text));
        firstTexts.push_back(text);
    }
    REQUIRE(countPrefix(firstTexts, "quiet") == TaskCount);
    REQUIRE(countPrefix(firstTexts, "noisy") == TaskCount);

    // the order within each pusher is kept
    const std::vector<std::string> rest = receiveAvailable(puller);
    REQUIRE(rest.size() == FloodCount - TaskCount);
    REQUIRE(rest.front() == "noisy " + std::to_string(TaskCount));
    REQUIRE(rest.back() == "noisy " + std::to_string(FloodCount - 1));
}

TEST_CASE_METHOD(TestApiPipeline,
                 "Pipeline passes work through a ventilator, workers and a sink",
                 "[ApiPipeline][testStages]")
{
    // a ventilator, two workers and a sink, every stage with its own pair of sockets
    zmq::socket_t ventilator = openSocket(zmq::socket_type::push);
    zmq::socket_t sink = openSocket(zmq::socket_type::pull);
    const std::string taskEndpoint = TestSupport::getUniqueInprocEndpoint("stages-tasks");
    const std::string resultEndpoint = TestSupport::getUniqueInprocEndpoint("stages-results");
    ventilator.bind(taskEndpoint);
    sink.bind(resultEndpoint);
    zmq::socket_t firstInput = openSocket(zmq::socket_type::pull);
    zmq::socket_t firstOutput = openSocket(zmq::socket_type::push);
    zmq::socket_t secondInput = openSocket(zmq::socket_type::pull);
    zmq::socket_t secondOutput = openSocket(zmq::socket_type::push);
    firstInput.connect(taskEndpoint);
    firstOutput.connect(resultEndpoint);
    secondInput.connect(taskEndpoint);
    secondOutput.connect(resultEndpoint);

    // the ventilator sends the tasks and the workers turn them into results
    for (size_t index = 0; index < TaskCount; ++index) {
        REQUIRE(TestSupport::waitFor([&ventilator, index]() {
            return sendText(ventilator, "task " + std::to_string(index));
        }));
    }
    std::vector<std::string> results;
    for (size_t round = 0; round < TaskCount; ++round) {
        std::string text;
        zmq::socket_t &worker = round % WorkerCount == 0 ? firstInput : secondInput;
        zmq::socket_t &output = round % WorkerCount == 0 ? firstOutput : secondOutput;
        REQUIRE(receiveText(worker, text));
        REQUIRE(sendText(output, "done " + text));
    }
    for (size_t round = 0; round < TaskCount; ++round) {
        std::string text;
        REQUIRE(receiveText(sink, text));
        results.push_back(text);
    }

    // the sink has all results, each task once
    std::sort(results.begin(), results.end());
    std::vector<std::string> expected;
    for (size_t index = 0; index < TaskCount; ++index) {
        expected.push_back("done task " + std::to_string(index));
    }
    std::sort(expected.begin(), expected.end());
    REQUIRE(results == expected);
}

TEST_CASE_METHOD(TestApiPipeline,
                 "Worker threads with their own sockets handle every task once",
                 "[ApiPipeline][testWorkerThreads]")
{
    // a ventilator and a sink, bound before the workers connect
    zmq::socket_t ventilator = openSocket(zmq::socket_type::push);
    zmq::socket_t sink = openSocket(zmq::socket_type::pull);
    const std::string taskEndpoint = TestSupport::getUniqueInprocEndpoint("threads-tasks");
    const std::string resultEndpoint = TestSupport::getUniqueInprocEndpoint("threads-results");
    ventilator.bind(taskEndpoint);
    sink.bind(resultEndpoint);

    // two worker threads, each takes the tasks that are sent to it
    std::atomic<bool> stopRequested(false);
    std::vector<std::string> firstHandled;
    std::vector<std::string> secondHandled;
    std::thread firstWorker([this, &taskEndpoint, &resultEndpoint, &stopRequested, &firstHandled]() {
        runWorker(taskEndpoint, resultEndpoint, stopRequested, firstHandled);
    });
    std::thread secondWorker(
        [this, &taskEndpoint, &resultEndpoint, &stopRequested, &secondHandled]() {
            runWorker(taskEndpoint, resultEndpoint, stopRequested, secondHandled);
        });
    bool sent = true;
    for (size_t index = 0; index < TaskCount && sent; ++index) {
        const std::string task = "task " + std::to_string(index);
        sent = TestSupport::waitFor([&ventilator, &task]() { return sendText(ventilator, task); });
    }

    // the sink collects a result for every task, whichever worker made it
    std::vector<std::string> results;
    bool arrived = sent;
    while (arrived && results.size() < TaskCount) {
        std::string text;
        arrived = receiveText(sink, text);
        results.push_back(text);
    }

    // the workers stop and are joined before any check
    stopRequested.store(true);
    firstWorker.join();
    secondWorker.join();
    REQUIRE(sent);
    REQUIRE(arrived);
    REQUIRE(firstHandled.size() + secondHandled.size() == TaskCount);

    // each task has its one result
    std::vector<std::string> expected;
    for (size_t index = 0; index < TaskCount; ++index) {
        expected.push_back("done task " + std::to_string(index));
    }
    std::sort(results.begin(), results.end());
    std::sort(expected.begin(), expected.end());
    REQUIRE(results == expected);
}

TEST_CASE_METHOD(TestApiPipeline,
                 "Pipeline sockets are one-way and push cannot send without a bind or connect",
                 "[ApiPipeline][testDirections]")
{
    // the pusher cannot receive, the puller cannot send
    zmq::socket_t pusher = openSocket(zmq::socket_type::push);
    zmq::socket_t puller = openSocket(zmq::socket_type::pull);
    REQUIRE(receiveRaw(pusher) == ENOTSUP);
    REQUIRE(sendRaw(puller, "no") == ENOTSUP);

    // a pusher that neither binds nor connects would block, and a puller without a message would block
    REQUIRE(sendRaw(pusher, "nobody") == EAGAIN);
    REQUIRE(receiveRaw(puller) == EAGAIN);
}

TEST_CASE_METHOD(TestApiPipeline, "Pair talks both ways", "[ApiPipeline][testPair]")
{
    // two pair sockets
    zmq::socket_t server = openSocket(zmq::socket_type::pair);
    zmq::socket_t client = openSocket(zmq::socket_type::pair);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("pair");
    server.bind(endpoint);
    client.connect(endpoint);

    // messages in both directions, in any order and without a lockstep
    REQUIRE(sendText(client, "one"));
    REQUIRE(sendText(client, "two"));
    REQUIRE(sendText(server, "three"));
    std::string text;
    REQUIRE(receiveText(server, text));
    REQUIRE(text == "one");
    REQUIRE(receiveText(server, text));
    REQUIRE(text == "two");
    REQUIRE(receiveText(client, text));
    REQUIRE(text == "three");
}

TEST_CASE_METHOD(TestApiPipeline,
                 "Pair accepts one peer and refuses the next one",
                 "[ApiPipeline][testPairExclusive]")
{
    // the first peer connects and is heard
    zmq::socket_t server = openSocket(zmq::socket_type::pair);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("pair-exclusive");
    server.bind(endpoint);
    zmq::socket_t first = openSocket(zmq::socket_type::pair);
    first.connect(endpoint);
    REQUIRE(sendText(first, "from first"));
    std::string text;
    REQUIRE(receiveText(server, text));
    REQUIRE(text == "from first");

    // a second peer is refused, the server talks to the first one only
    zmq::socket_t second = openSocket(zmq::socket_type::pair);
    second.connect(endpoint);
    REQUIRE(sendText(second, "from second"));
    REQUIRE(sendText(server, "to first"));
    REQUIRE(receiveText(first, text));
    REQUIRE(text == "to first");
    REQUIRE(isIdle(second));
    REQUIRE(isIdle(server));
}

TEST_CASE_METHOD(TestApiPipeline,
                 "Pair over TCP carries multipart messages",
                 "[ApiPipeline][testPairOverTcp]")
{
    // connect two pair sockets over a wildcard port
    zmq::socket_t server = openSocket(zmq::socket_type::pair);
    zmq::socket_t client = openSocket(zmq::socket_type::pair);
    server.bind(TestSupport::getWildcardEndpoint());
    client.connect(server.get(zmq::sockopt::last_endpoint));

    // a message of two frames
    std::vector<zmq::message_t> parts;
    parts.emplace_back(std::string("first"));
    parts.emplace_back(std::string("second"));
    REQUIRE(zmq::send_multipart(client, parts).has_value());
    std::vector<zmq::message_t> received;
    REQUIRE(TestSupport::waitFor([&server, &received]() {
        return zmq::recv_multipart(server, std::back_inserter(received), zmq::recv_flags::dontwait)
            .has_value();
    }));
    REQUIRE(received.size() == static_cast<size_t>(2));
    REQUIRE(received.at(0).to_string() == "first");
    REQUIRE(received.at(1).to_string() == "second");
}

TEST_CASE_METHOD(TestApiPipeline,
                 "Socket type constants open the sockets of their types",
                 "[ApiPipeline][testTypeConstants]")
{
    // the numbers of the C API and the enum of cppzmq name the same types
    REQUIRE(static_cast<int>(zmq::socket_type::pair) == ZMQ_PAIR);
    REQUIRE(static_cast<int>(zmq::socket_type::push) == ZMQ_PUSH);
    REQUIRE(static_cast<int>(zmq::socket_type::pull) == ZMQ_PULL);
    {
        // a pair socket from the number
        zmq::socket_t socket(*context, ZMQ_PAIR);
        socket.set(zmq::sockopt::linger, 0);
        REQUIRE(socket.get(zmq::sockopt::socket_type) == zmq::socket_type::pair);
    }
    {
        // a pusher from the number
        zmq::socket_t socket(*context, ZMQ_PUSH);
        socket.set(zmq::sockopt::linger, 0);
        REQUIRE(socket.get(zmq::sockopt::socket_type) == zmq::socket_type::push);
    }
    {
        // a puller from the number
        zmq::socket_t socket(*context, ZMQ_PULL);
        socket.set(zmq::sockopt::linger, 0);
        REQUIRE(socket.get(zmq::sockopt::socket_type) == zmq::socket_type::pull);
    }
}
