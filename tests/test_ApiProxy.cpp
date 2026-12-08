#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Description of one proxy: the socket types of both ends and the endpoints the proxy binds.
 * An empty endpoint leaves the capture or control socket out.
 */
struct ProxyConfiguration
{
    int frontendType = 0;         // socket type of the frontend
    int backendType = 0;          // socket type of the backend
    std::string frontendEndpoint; // endpoint of the frontend
    std::string backendEndpoint;  // endpoint of the backend
    std::string captureEndpoint;  // endpoint of the capture socket, empty for none
    std::string controlEndpoint;  // endpoint of the control socket, empty for none
    bool cppApi = false; // run the proxy with the cppzmq function instead of the C function
};

/*
 * Send the texts as the frames of one multipart message without blocking.
 */
[[nodiscard]] bool sendTexts(zmq::socket_t &socket, const std::vector<std::string> &texts)
{
    // send every frame, the last one without the more flag
    for (size_t index = 0; index < texts.size(); ++index) {
        const zmq::send_flags flags = index + 1 < texts.size() ? zmq::send_flags::sndmore
                                                               : zmq::send_flags::none;
        if (!socket.send(zmq::buffer(texts.at(index)), flags).has_value()) {
            return false;
        }
    }

    // all frames are sent
    return true;
}

/*
 * Wait for one multipart message and get the texts of its frames.
 * Get false when no message arrives in time.
 */
[[nodiscard]] bool receiveTexts(zmq::socket_t &socket, std::vector<std::string> &texts)
{
    // wait for the first frame
    zmq::message_t frame;
    if (!TestSupport::waitFor([&socket, &frame]() {
            return socket.recv(frame, zmq::recv_flags::dontwait).has_value();
        })) {
        return false;
    }

    // take the frames of the message, they arrive together
    texts.clear();
    texts.push_back(frame.to_string());
    while (frame.more()) {
        if (!socket.recv(frame, zmq::recv_flags::none).has_value()) {
            return false;
        }
        texts.push_back(frame.to_string());
    }

    // the whole message is taken
    return true;
}

class ProxyRunner final
{
public:
    /*
     * Proxy that runs in a thread of its own, the thread opens, binds and closes the proxy sockets.
     * Only the control client belongs to the thread of the test.
     */
    explicit ProxyRunner(zmq::context_t &context, const ProxyConfiguration &proxyConfiguration)
        : context(context)
        , proxyConfiguration(proxyConfiguration)
        , proxyThread()
        , control()
        , bound(false)
        , returned(false)
        , result(-1)
        , errorNumber(0)
    {}
    ~ProxyRunner()
    {
        // invoke clean up procedure
        this->cleanUp();
    }

    // delete copy and move operators
    ProxyRunner(const ProxyRunner &other) = delete;
    ProxyRunner &operator=(const ProxyRunner &other) = delete;
    ProxyRunner(ProxyRunner &&other) noexcept = delete;
    ProxyRunner &operator=(ProxyRunner &&other) noexcept = delete;

public:
    /*
     * Start the thread and wait until its sockets are bound.
     * Get false when the thread is not ready in time or ended before.
     */
    [[nodiscard]] bool start()
    {
        // NOTE: an exception that leaves a std::thread ends the process, std::async keeps it in the future
        this->proxyThread = std::async(std::launch::async, [this]() { this->run(); });

        // wait until the sockets are bound or the thread ended early
        const bool settled = TestSupport::waitFor([this]() {
            return this->bound.load()
                   || this->proxyThread.wait_for(0ms) == std::future_status::ready;
        });
        if (!settled || !this->bound.load()) {
            return false;
        }

        // connect the control client of the test thread
        if (!this->proxyConfiguration.controlEndpoint.empty()) {
            this->control = zmq::socket_t(this->context, zmq::socket_type::req);
            this->control.set(zmq::sockopt::linger, 0);
            this->control.connect(this->proxyConfiguration.controlEndpoint);
        }
        return true;
    }

    /*
     * Send a command to the control socket and get the frames of the reply.
     */
    [[nodiscard]] bool command(const std::string &name, std::vector<std::string> &reply)
    {
        // send the command and wait for the reply
        return sendTexts(this->control, {name}) && receiveTexts(this->control, reply);
    }

    /*
     * Ask for the statistics, eight numbers of eight bytes each.
     */
    [[nodiscard]] bool getStatistics(std::vector<uint64_t> &numbers)
    {
        // ask for the numbers
        static constexpr size_t numberCount = 8;
        std::vector<std::string> reply;
        if (!this->command("STATISTICS", reply) || reply.size() != numberCount) {
            return false;
        }

        // decode the numbers in the byte order of this machine
        numbers.clear();
        for (size_t index = 0; index < reply.size(); ++index) {
            if (reply.at(index).size() != sizeof(uint64_t)) {
                return false;
            }
            uint64_t number = 0;
            std::memcpy(&number, reply.at(index).data(), sizeof(number));
            numbers.push_back(number);
        }
        return true;
    }

    /*
     * Wait with a bound until the thread of the proxy ended.
     */
    [[nodiscard]] bool finish()
    {
        // wait for the future
        return this->proxyThread.wait_for(Settings::TEST_WAIT_TIMEOUT_MSEC)
               == std::future_status::ready;
    }

    /*
     * Get whether the proxy function returned, a cppzmq function that throws never returns.
     */
    [[nodiscard]] bool getReturned() const
    {
        // expose the flag
        return this->returned.load();
    }

    /*
     * Get the return value of the proxy function.
     */
    [[nodiscard]] int getResult() const
    {
        // expose the value
        return this->result.load();
    }

    /*
     * Get the error number that the proxy function left.
     */
    [[nodiscard]] int getErrorNumber() const
    {
        // expose the number
        return this->errorNumber.load();
    }

private:
    /*
     * End a proxy that still runs and wait for its thread.
     */
    void cleanUp()
    {
        // nothing to end when the thread never started or already ended
        if (!this->proxyThread.valid()
            || this->proxyThread.wait_for(0ms) == std::future_status::ready) {
            return;
        }

        // shut the context down, which ends every blocking call of the thread
        this->context.shutdown();

        // wait with a bound, a thread that is still running holds the destruction of the future
        if (this->proxyThread.wait_for(Settings::TEST_WAIT_TIMEOUT_MSEC)
            != std::future_status::ready) {
            WARN("The proxy thread did not end in time");
        }
    }

    /*
     * Body of the thread: open and bind the sockets, run the proxy and close the sockets.
     */
    void run()
    {
        // open and bind the ends
        zmq::socket_t frontend(this->context, this->proxyConfiguration.frontendType);
        zmq::socket_t backend(this->context, this->proxyConfiguration.backendType);
        frontend.set(zmq::sockopt::linger, 0);
        backend.set(zmq::sockopt::linger, 0);
        frontend.bind(this->proxyConfiguration.frontendEndpoint);
        backend.bind(this->proxyConfiguration.backendEndpoint);

        // open the capture socket when the configuration asks for it
        zmq::socket_t capture;
        if (!this->proxyConfiguration.captureEndpoint.empty()) {
            capture = zmq::socket_t(this->context, zmq::socket_type::push);
            capture.set(zmq::sockopt::linger, 0);
            capture.bind(this->proxyConfiguration.captureEndpoint);
        }

        // open the control socket when the configuration asks for it
        zmq::socket_t controlSocket;
        if (!this->proxyConfiguration.controlEndpoint.empty()) {
            controlSocket = zmq::socket_t(this->context, zmq::socket_type::rep);
            controlSocket.set(zmq::sockopt::linger, 0);
            controlSocket.bind(this->proxyConfiguration.controlEndpoint);
        }

        // tell the test that everything is bound
        this->bound.store(true);

        // run the proxy until a terminate command or the end of the context, the cppzmq functions throw on an error
        const bool steerable = static_cast<bool>(controlSocket);
        if (steerable && this->proxyConfiguration.cppApi) {
            zmq::proxy_steerable(zmq::socket_ref(frontend),
                                 zmq::socket_ref(backend),
                                 zmq::socket_ref(capture),
                                 zmq::socket_ref(controlSocket));
            this->result.store(0);
        } else if (this->proxyConfiguration.cppApi) {
            zmq::proxy(zmq::socket_ref(frontend),
                       zmq::socket_ref(backend),
                       zmq::socket_ref(capture));
            this->result.store(0);
        } else if (steerable) {
            const int proxyResult = zmq_proxy_steerable(frontend.handle(),
                                                        backend.handle(),
                                                        capture.handle(),
                                                        controlSocket.handle());
            this->errorNumber.store(zmq_errno());
            this->result.store(proxyResult);
        } else {
            const int proxyResult = zmq_proxy(frontend.handle(), backend.handle(), capture.handle());
            this->errorNumber.store(zmq_errno());
            this->result.store(proxyResult);
        }
        this->returned.store(true);

        // close the sockets in the thread that opened them
        controlSocket.close();
        capture.close();
        backend.close();
        frontend.close();
    }

private:
    zmq::context_t &context;               // context of the test
    ProxyConfiguration proxyConfiguration; // description of the proxy
    std::future<void> proxyThread;         // thread that owns the proxy sockets
    zmq::socket_t control;                 // socket of the test thread that sends the commands
    std::atomic<bool> bound;               // the sockets of the thread are bound
    std::atomic<bool> returned;            // the proxy function returned instead of throwing
    std::atomic<int> result;               // return value of the proxy function
    std::atomic<int> errorNumber;          // error number after the proxy function
};

} // namespace

class TestApiProxy
{
public:
    /*
     * ZeroMQ proxy API test fixture.
     */
    TestApiProxy()
    {
        // initialize context
        this->context.reset(new zmq::context_t(Settings::IO_THREAD_COUNT));
    }
    ~TestApiProxy()
    {
        // close context
        this->context.reset(nullptr);
    }

    /*
     * Open a socket that drops its unsent messages at once on close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const int socketType) const
    {
        // open the socket
        zmq::socket_t socket(*this->context, socketType);

        // never wait for unsent messages on close
        socket.set(zmq::sockopt::linger, 0);

        // expose the socket
        return socket;
    }

    /*
     * Describe a proxy with in-process endpoints of its own.
     */
    [[nodiscard]] static ProxyConfiguration getProxyConfiguration(const int frontendType,
                                                                  const int backendType,
                                                                  const bool withCapture,
                                                                  const bool withControl)
    {
        // name the endpoints
        ProxyConfiguration proxyConfiguration;
        proxyConfiguration.frontendType = frontendType;
        proxyConfiguration.backendType = backendType;
        proxyConfiguration.frontendEndpoint = TestSupport::getUniqueInprocEndpoint("proxy-front");
        proxyConfiguration.backendEndpoint = TestSupport::getUniqueInprocEndpoint("proxy-back");
        if (withCapture) {
            proxyConfiguration.captureEndpoint = TestSupport::getUniqueInprocEndpoint(
                "proxy-capture");
        }
        if (withControl) {
            proxyConfiguration.controlEndpoint = TestSupport::getUniqueInprocEndpoint(
                "proxy-control");
        }

        // expose the description
        return proxyConfiguration;
    }

    // delete copy and move operators
    TestApiProxy(const TestApiProxy &other) = delete;
    TestApiProxy &operator=(const TestApiProxy &other) = delete;
    TestApiProxy(TestApiProxy &&other) noexcept = delete;
    TestApiProxy &operator=(TestApiProxy &&other) noexcept = delete;

protected:
    std::unique_ptr<zmq::context_t> context; // context of every socket of a test
};

TEST_CASE_METHOD(TestApiProxy,
                 "A streamer proxy moves work from producers to a worker in order",
                 "[ApiProxy][testStreamer]")
{
    // run a proxy with a PULL frontend and a PUSH backend
    const ProxyConfiguration proxyConfiguration = getProxyConfiguration(ZMQ_PULL,
                                                                        ZMQ_PUSH,
                                                                        false,
                                                                        true);
    ProxyRunner runner(*context, proxyConfiguration);
    REQUIRE(runner.start());

    // connect a producer to the frontend and a worker to the backend
    zmq::socket_t producer = openSocket(ZMQ_PUSH);
    producer.connect(proxyConfiguration.frontendEndpoint);
    zmq::socket_t worker = openSocket(ZMQ_PULL);
    worker.connect(proxyConfiguration.backendEndpoint);

    // send three jobs
    REQUIRE(sendTexts(producer, {"job 1"}));
    REQUIRE(sendTexts(producer, {"job 2"}));
    REQUIRE(sendTexts(producer, {"job 3"}));

    // the worker takes them in order
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(worker, texts));
    REQUIRE(texts == std::vector<std::string>({"job 1"}));
    REQUIRE(receiveTexts(worker, texts));
    REQUIRE(texts == std::vector<std::string>({"job 2"}));
    REQUIRE(receiveTexts(worker, texts));
    REQUIRE(texts == std::vector<std::string>({"job 3"}));

    // end the proxy
    REQUIRE(runner.command("TERMINATE", texts));
    REQUIRE(runner.finish());
}

TEST_CASE_METHOD(TestApiProxy,
                 "A forwarder proxy with XSUB and XPUB passes subscriptions to the publisher",
                 "[ApiProxy][testForwarder]")
{
    // run a proxy with an XSUB frontend and an XPUB backend
    const ProxyConfiguration proxyConfiguration = getProxyConfiguration(ZMQ_XSUB,
                                                                        ZMQ_XPUB,
                                                                        false,
                                                                        true);
    ProxyRunner runner(*context, proxyConfiguration);
    REQUIRE(runner.start());

    // connect a publisher to the frontend and a subscriber to the backend
    zmq::socket_t publisher = openSocket(ZMQ_PUB);
    publisher.connect(proxyConfiguration.frontendEndpoint);
    zmq::socket_t subscriber = openSocket(ZMQ_SUB);
    subscriber.set(zmq::sockopt::subscribe, "a");
    subscriber.connect(proxyConfiguration.backendEndpoint);

    // publish until the subscription travelled through the proxy to the publisher
    std::vector<std::string> texts;
    REQUIRE(TestSupport::waitFor([&publisher, &subscriber, &texts]() {
        if (!sendTexts(publisher, {"a first"})) {
            return false;
        }
        zmq::message_t frame;
        if (!subscriber.recv(frame, zmq::recv_flags::dontwait).has_value()) {
            return false;
        }
        texts.push_back(frame.to_string());
        return true;
    }));
    REQUIRE(texts.front() == "a first");

    // a message of another topic is filtered and the next one of the topic still comes
    REQUIRE(sendTexts(publisher, {"b skipped"}));
    REQUIRE(sendTexts(publisher, {"a last"}));
    std::vector<std::string> message;
    do {
        REQUIRE(receiveTexts(subscriber, message));
        REQUIRE(message.front().at(0) == 'a');
    } while (message.front() != "a last");

    // end the proxy
    REQUIRE(runner.command("TERMINATE", message));
    REQUIRE(runner.finish());
}

TEST_CASE_METHOD(TestApiProxy,
                 "A queue proxy with ROUTER and DEALER carries a request and its reply",
                 "[ApiProxy][testQueue]")
{
    // run a proxy with a ROUTER frontend and a DEALER backend
    const ProxyConfiguration proxyConfiguration = getProxyConfiguration(ZMQ_ROUTER,
                                                                        ZMQ_DEALER,
                                                                        false,
                                                                        true);
    ProxyRunner runner(*context, proxyConfiguration);
    REQUIRE(runner.start());

    // connect a client to the frontend and a server to the backend
    zmq::socket_t client = openSocket(ZMQ_REQ);
    client.connect(proxyConfiguration.frontendEndpoint);
    zmq::socket_t server = openSocket(ZMQ_REP);
    server.connect(proxyConfiguration.backendEndpoint);

    // the request reaches the server and the reply finds the way back
    std::vector<std::string> texts;
    REQUIRE(sendTexts(client, {"question"}));
    REQUIRE(receiveTexts(server, texts));
    REQUIRE(texts == std::vector<std::string>({"question"}));
    REQUIRE(sendTexts(server, {"answer"}));
    REQUIRE(receiveTexts(client, texts));
    REQUIRE(texts == std::vector<std::string>({"answer"}));

    // end the proxy
    REQUIRE(runner.command("TERMINATE", texts));
    REQUIRE(runner.finish());
}

TEST_CASE_METHOD(TestApiProxy,
                 "The capture socket receives a copy of every message",
                 "[ApiProxy][testCapture]")
{
    // run a streamer with a capture socket
    const ProxyConfiguration proxyConfiguration = getProxyConfiguration(ZMQ_PULL,
                                                                        ZMQ_PUSH,
                                                                        true,
                                                                        true);
    ProxyRunner runner(*context, proxyConfiguration);
    REQUIRE(runner.start());

    // connect a producer, a worker and a reader of the capture
    zmq::socket_t producer = openSocket(ZMQ_PUSH);
    producer.connect(proxyConfiguration.frontendEndpoint);
    zmq::socket_t worker = openSocket(ZMQ_PULL);
    worker.connect(proxyConfiguration.backendEndpoint);
    zmq::socket_t reader = openSocket(ZMQ_PULL);
    reader.connect(proxyConfiguration.captureEndpoint);

    // send two messages, one of them with two frames
    REQUIRE(sendTexts(producer, {"alpha"}));
    REQUIRE(sendTexts(producer, {"beta", "gamma"}));

    // the worker and the reader get the same frames
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(worker, texts));
    REQUIRE(texts == std::vector<std::string>({"alpha"}));
    REQUIRE(receiveTexts(worker, texts));
    REQUIRE(texts == std::vector<std::string>({"beta", "gamma"}));
    REQUIRE(receiveTexts(reader, texts));
    REQUIRE(texts == std::vector<std::string>({"alpha"}));
    REQUIRE(receiveTexts(reader, texts));
    REQUIRE(texts == std::vector<std::string>({"beta", "gamma"}));

    // the statistics count frames and not the copies, three frames of 14 bytes came in
    std::vector<uint64_t> numbers;
    REQUIRE(runner.getStatistics(numbers));
    REQUIRE(numbers.at(0) == static_cast<uint64_t>(3));
    REQUIRE(numbers.at(1) == static_cast<uint64_t>(14));

    // end the proxy
    REQUIRE(runner.command("TERMINATE", texts));
    REQUIRE(runner.finish());
}

TEST_CASE_METHOD(TestApiProxy,
                 "The statistics command returns eight numbers of eight bytes",
                 "[ApiProxy][testStatistics]")
{
    // run a streamer with a control socket
    const ProxyConfiguration proxyConfiguration = getProxyConfiguration(ZMQ_PULL,
                                                                        ZMQ_PUSH,
                                                                        false,
                                                                        true);
    ProxyRunner runner(*context, proxyConfiguration);
    REQUIRE(runner.start());

    // before any traffic all numbers are zero
    std::vector<uint64_t> numbers;
    REQUIRE(runner.getStatistics(numbers));
    REQUIRE(numbers == std::vector<uint64_t>({0, 0, 0, 0, 0, 0, 0, 0}));

    // move five messages of five bytes through the proxy
    static constexpr size_t messageCount = 5;
    zmq::socket_t producer = openSocket(ZMQ_PUSH);
    producer.connect(proxyConfiguration.frontendEndpoint);
    zmq::socket_t worker = openSocket(ZMQ_PULL);
    worker.connect(proxyConfiguration.backendEndpoint);
    std::vector<std::string> texts;
    for (size_t messageIndex = 0; messageIndex < messageCount; ++messageIndex) {
        REQUIRE(sendTexts(producer, {"12345"}));
        REQUIRE(receiveTexts(worker, texts));
    }

    // the numbers are the count and the bytes of the frontend receive, frontend send, backend receive and backend send
    REQUIRE(runner.getStatistics(numbers));
    REQUIRE(numbers == std::vector<uint64_t>({5, 25, 0, 0, 0, 0, 5, 25}));

    // end the proxy
    REQUIRE(runner.command("TERMINATE", texts));
    REQUIRE(runner.finish());
}

TEST_CASE_METHOD(TestApiProxy,
                 "The control socket answers every command but STATISTICS with an empty frame",
                 "[ApiProxy][testControlReplies]")
{
    // run a streamer with a control socket
    const ProxyConfiguration proxyConfiguration = getProxyConfiguration(ZMQ_PULL,
                                                                        ZMQ_PUSH,
                                                                        false,
                                                                        true);
    ProxyRunner runner(*context, proxyConfiguration);
    REQUIRE(runner.start());

    // an unknown command gets an empty reply
    std::vector<std::string> reply;
    REQUIRE(runner.command("NONSENSE", reply));
    REQUIRE(reply == std::vector<std::string>({""}));

    // the proxy still forwards after it
    zmq::socket_t producer = openSocket(ZMQ_PUSH);
    producer.connect(proxyConfiguration.frontendEndpoint);
    zmq::socket_t worker = openSocket(ZMQ_PULL);
    worker.connect(proxyConfiguration.backendEndpoint);
    REQUIRE(sendTexts(producer, {"still alive"}));
    REQUIRE(receiveTexts(worker, reply));
    REQUIRE(reply == std::vector<std::string>({"still alive"}));

    // end the proxy, the terminate command gets its empty reply too
    REQUIRE(runner.command("TERMINATE", reply));
    REQUIRE(reply == std::vector<std::string>({""}));
    REQUIRE(runner.finish());
}

TEST_CASE_METHOD(TestApiProxy,
                 "A paused proxy holds messages back and a resumed one delivers them",
                 "[ApiProxy][testPauseResume]")
{
    // run a streamer with a control socket
    const ProxyConfiguration proxyConfiguration = getProxyConfiguration(ZMQ_PULL,
                                                                        ZMQ_PUSH,
                                                                        false,
                                                                        true);
    ProxyRunner runner(*context, proxyConfiguration);
    REQUIRE(runner.start());
    zmq::socket_t producer = openSocket(ZMQ_PUSH);
    producer.connect(proxyConfiguration.frontendEndpoint);
    zmq::socket_t worker = openSocket(ZMQ_PULL);
    worker.connect(proxyConfiguration.backendEndpoint);

    // NOTE: libzmq 4.3.5 has the two commands swapped, RESUME pauses the proxy and PAUSE resumes it
    std::vector<std::string> reply;
    REQUIRE(runner.command("RESUME", reply));
    REQUIRE(reply == std::vector<std::string>({""}));

    // a message sent now waits in the frontend, the paused proxy reads the control socket only
    REQUIRE(sendTexts(producer, {"held"}));
    std::vector<uint64_t> numbers;
    REQUIRE(runner.getStatistics(numbers));
    REQUIRE(numbers.at(0) == static_cast<uint64_t>(0));
    zmq::message_t frame;
    REQUIRE_FALSE(worker.recv(frame, zmq::recv_flags::dontwait).has_value());

    // the other command lets the proxy go on and the message arrives
    REQUIRE(runner.command("PAUSE", reply));
    REQUIRE(reply == std::vector<std::string>({""}));
    REQUIRE(receiveTexts(worker, reply));
    REQUIRE(reply == std::vector<std::string>({"held"}));
    REQUIRE(runner.getStatistics(numbers));
    REQUIRE(numbers.at(0) == static_cast<uint64_t>(1));

    // end the proxy
    REQUIRE(runner.command("TERMINATE", reply));
    REQUIRE(runner.finish());
}

TEST_CASE_METHOD(TestApiProxy,
                 "The terminate command makes the steerable proxy return zero",
                 "[ApiProxy][testTerminate]")
{
    // run a streamer with a control socket
    const ProxyConfiguration proxyConfiguration = getProxyConfiguration(ZMQ_PULL,
                                                                        ZMQ_PUSH,
                                                                        false,
                                                                        true);
    ProxyRunner runner(*context, proxyConfiguration);
    REQUIRE(runner.start());

    // terminate it
    std::vector<std::string> reply;
    REQUIRE(runner.command("TERMINATE", reply));
    REQUIRE(runner.finish());
    REQUIRE(runner.getReturned());
    REQUIRE(runner.getResult() == 0);
}

TEST_CASE_METHOD(TestApiProxy,
                 "The cppzmq proxy_steerable function forwards and ends with the terminate command",
                 "[ApiProxy][testCppApi]")
{
    // run a queue with the cppzmq function
    ProxyConfiguration proxyConfiguration = getProxyConfiguration(ZMQ_ROUTER,
                                                                  ZMQ_DEALER,
                                                                  false,
                                                                  true);
    proxyConfiguration.cppApi = true;
    ProxyRunner runner(*context, proxyConfiguration);
    REQUIRE(runner.start());

    // one request and one reply go through
    zmq::socket_t client = openSocket(ZMQ_REQ);
    client.connect(proxyConfiguration.frontendEndpoint);
    zmq::socket_t server = openSocket(ZMQ_REP);
    server.connect(proxyConfiguration.backendEndpoint);
    std::vector<std::string> texts;
    REQUIRE(sendTexts(client, {"ping"}));
    REQUIRE(receiveTexts(server, texts));
    REQUIRE(sendTexts(server, {"pong"}));
    REQUIRE(receiveTexts(client, texts));
    REQUIRE(texts == std::vector<std::string>({"pong"}));

    // end the proxy, the function returns normally after the terminate command
    REQUIRE(runner.command("TERMINATE", texts));
    REQUIRE(runner.finish());
    REQUIRE(runner.getReturned());
    REQUIRE(runner.getResult() == 0);
}

TEST_CASE_METHOD(
    TestApiProxy,
    "The cppzmq proxy function forwards until the context shuts down and never returns",
    "[ApiProxy][testCppProxy]")
{
    // run a streamer without control through the cppzmq function
    ProxyConfiguration proxyConfiguration = getProxyConfiguration(ZMQ_PULL, ZMQ_PUSH, false, false);
    proxyConfiguration.cppApi = true;
    ProxyRunner runner(*context, proxyConfiguration);
    REQUIRE(runner.start());

    // one job goes through
    zmq::socket_t producer = openSocket(ZMQ_PUSH);
    producer.connect(proxyConfiguration.frontendEndpoint);
    zmq::socket_t worker = openSocket(ZMQ_PULL);
    worker.connect(proxyConfiguration.backendEndpoint);
    REQUIRE(sendTexts(producer, {"job"}));
    std::vector<std::string> texts;
    REQUIRE(receiveTexts(worker, texts));
    REQUIRE(texts == std::vector<std::string>({"job"}));

    // a proxy without a control socket ends only with the context
    context->shutdown();

    // NOTE: zmq_proxy returns only with an error, so the cppzmq function always ends with an exception
    REQUIRE(runner.finish());
    REQUIRE_FALSE(runner.getReturned());
}

TEST_CASE_METHOD(
    TestApiProxy,
    "A proxy without control ends with the termination error when the context shuts down",
    "[ApiProxy][testContextShutdown]")
{
    // run a proxy without a control socket
    const ProxyConfiguration proxyConfiguration = getProxyConfiguration(ZMQ_PULL,
                                                                        ZMQ_PUSH,
                                                                        false,
                                                                        false);
    ProxyRunner runner(*context, proxyConfiguration);
    REQUIRE(runner.start());

    // shut the context down
    context->shutdown();

    // the proxy function fails with ETERM
    REQUIRE(runner.finish());
    REQUIRE(runner.getReturned());
    REQUIRE(runner.getResult() == -1);
    REQUIRE(runner.getErrorNumber() == ETERM);
}

TEST_CASE_METHOD(TestApiProxy,
                 "The proxy functions refuse missing sockets",
                 "[ApiProxy][testNullSockets]")
{
    // the plain proxy needs a frontend and a backend
    REQUIRE(zmq_proxy(nullptr, nullptr, nullptr) == -1);
    REQUIRE(zmq_errno() == EFAULT);

    // the steerable proxy needs them too
    REQUIRE(zmq_proxy_steerable(nullptr, nullptr, nullptr, nullptr) == -1);
    REQUIRE(zmq_errno() == EFAULT);
}
