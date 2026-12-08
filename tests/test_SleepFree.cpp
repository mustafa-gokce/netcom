#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Monitor.h"
#include "../transport/include/MonitorHandler.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Reactor.h"
#include "../transport/include/ReactorHandler.h"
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
 * Get the options of the sleep-free tests: no linger, so a test never waits at close.
 */
[[nodiscard]] SocketOptions::SocketOptions getTestOptions()
{
    // close without waiting
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = 0ms;

    // expose the options
    return socketOptions;
}

class MockBeatEmitter final : public ReactorHandler::ReactorHandler
{
public:
    /*
     * Mock emitter of a beat message at every period of the clock, the code under test of the clock based cases.
     * It checks its timer in maintain like every timer of netcom does, so only the clock moves it.
     */
    explicit MockBeatEmitter(Socket::Socket &beatSocket, const std::chrono::milliseconds beatPeriod)
        : ReactorHandler::ReactorHandler()
        , beatSocket(beatSocket)
        , beatPeriod(beatPeriod)
        , lastBeatTime(0ms)
        , started(false)
        , beatCount(0)
    {}
    ~MockBeatEmitter() final {}

    // delete copy constructor and copy assignment operator
    MockBeatEmitter(const MockBeatEmitter &) = delete;
    MockBeatEmitter &operator=(const MockBeatEmitter &) = delete;

    // delete move constructor and move assignment operator
    MockBeatEmitter(MockBeatEmitter &&) = delete;
    MockBeatEmitter &operator=(MockBeatEmitter &&) = delete;

public:
    /*
     * Listen for a message, nothing arrives at the emitter.
     */
    void onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                           [[maybe_unused]] std::vector<zmq::message_t> &frames) final
    {}

    /*
     * Send a beat when a period passed since the last one, the first call starts the period.
     */
    void maintain(const std::chrono::milliseconds currentTime) final
    {
        // the first call only starts the timer
        if (!this->started) {
            this->started = true;
            this->lastBeatTime = currentTime;
            return;
        }

        // the period must be over
        if (currentTime - this->lastBeatTime < this->beatPeriod) {
            return;
        }

        // send the beat and start the next period
        std::vector<zmq::message_t> frames = getFrames({"beat"});
        if (this->beatSocket.send(frames, true) == Definitions::SocketStatusType::SENT) {
            ++this->beatCount;
        }
        this->lastBeatTime = currentTime;
    }

public:
    /*
     * Get the number of beats that left.
     */
    [[nodiscard]] size_t getBeatCount() const
    {
        // expose the number of beats
        return this->beatCount;
    }

private:
    Socket::Socket &beatSocket;                 // reference for beat socket
    const std::chrono::milliseconds beatPeriod; // period of the beats
    std::chrono::milliseconds lastBeatTime;     // time of the last beat
    bool started;                               // first maintain call happened
    size_t beatCount;                           // beats that left
};

class MockMonitorHandler final : public MonitorHandler::MonitorHandler
{
public:
    /*
     * Mock monitor handler that counts the completed handshakes of the monitored socket.
     */
    MockMonitorHandler()
        : MonitorHandler::MonitorHandler()
        , handshakeCount(0)
    {}
    ~MockMonitorHandler() final {}

    // delete copy constructor and copy assignment operator
    MockMonitorHandler(const MockMonitorHandler &) = delete;
    MockMonitorHandler &operator=(const MockMonitorHandler &) = delete;

    // delete move constructor and move assignment operator
    MockMonitorHandler(MockMonitorHandler &&) = delete;
    MockMonitorHandler &operator=(MockMonitorHandler &&) = delete;

public:
    /*
     * Listen for an event of the monitored socket and count the completed handshakes.
     */
    void onReceivedSocketEvent(const netcom::MonitorHandler::SocketEvent &socketEvent) final
    {
        // event must be a completed handshake
        if (socketEvent.socketEventType != Definitions::SocketEventType::HANDSHAKE_SUCCEEDED) {
            return;
        }

        // keep track of handshakes
        ++this->handshakeCount;
    }

public:
    /*
     * Get the number of completed handshakes.
     */
    [[nodiscard]] size_t getHandshakeCount() const
    {
        // expose the number of handshakes
        return this->handshakeCount;
    }

private:
    size_t handshakeCount; // completed handshakes
};

} // namespace

class TestSleepFree
{
public:
    /*
     * Sleep-free test fixture.
     */
    TestSleepFree()
        : mockClock(StartTime)
        , context(nullptr)
        , beatSocket(nullptr)
        , listenerSocket(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize the two ends of the beat connection
        this->beatSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PAIR, "beat"));
        this->listenerSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PAIR, "listener"));
    }
    ~TestSleepFree()
    {
        // close the sockets before the context
        this->listenerSocket.reset(nullptr);
        this->beatSocket.reset(nullptr);
        this->context.reset(nullptr);
    }

    /*
     * Join the two ends of the beat connection over a unique inproc endpoint.
     */
    void joinPair()
    {
        // open the sockets and join them
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("sleep-free");
        REQUIRE(this->listenerSocket->open(getTestOptions())
                == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->beatSocket->open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->listenerSocket->bind(endpoint) == Definitions::SocketStatusType::BOUND);
        REQUIRE(this->beatSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    }

    /*
     * Receive the next beat, waiting until it is there.
     */
    [[nodiscard]] bool receiveBeat()
    {
        // wait for the message with the deadline of the tests
        return TestSupport::waitFor([this]() {
            std::vector<zmq::message_t> frames;
            return this->listenerSocket->receive(frames, true)
                       == Definitions::SocketStatusType::RECEIVED
                   && frames.size() == static_cast<size_t>(1) && frames.at(0).to_string() == "beat";
        });
    }

    /*
     * Hand the waiting events of a monitor to its handler in the thread that owns the monitored socket.
     */
    static void receiveSocketEvents(Monitor::Monitor &monitor)
    {
        // read the PAIR of the monitor without waiting
        std::vector<zmq::message_t> frames;
        while (monitor.getSocket().receive(frames, true)
               == Definitions::SocketStatusType::RECEIVED) {
            REQUIRE(monitor.onReceivedMessage(frames));
        }
    }

    // delete copy and move operators
    TestSleepFree(const TestSleepFree &other) = delete;
    TestSleepFree &operator=(const TestSleepFree &other) = delete;
    TestSleepFree(TestSleepFree &&other) noexcept = delete;
    TestSleepFree &operator=(TestSleepFree &&other) noexcept = delete;

protected:
    static constexpr std::chrono::milliseconds StartTime = 5000ms; // time of the clock at the start
    static constexpr std::chrono::milliseconds BeatPeriod = 1000ms; // period of the beats

protected:
    MockClock::MockClock mockClock;                 // clock that only the test moves
    std::unique_ptr<Context::Context> context;      // context of the sockets
    std::unique_ptr<Socket::Socket> beatSocket;     // socket of the emitter
    std::unique_ptr<Socket::Socket> listenerSocket; // socket that hears the beats
};

TEST_CASE_METHOD(TestSleepFree,
                 "SleepFree flaky: a fixed sleep guesses how long a thread needs",
                 "[SleepFree][.][testFlakySleep]")
{
    // a worker needs a moment of real time, the test sleeps a little longer and hopes that this is enough
    static constexpr std::chrono::milliseconds workTime = 20ms;
    static constexpr std::chrono::milliseconds guessedTime = 25ms;
    std::atomic<bool> done(false);
    std::thread workerThread([&done]() {
        std::this_thread::sleep_for(workTime);
        done = true;
    });
    std::this_thread::sleep_for(guessedTime);

    // on a busy machine the worker is late and the check fails now and then
    const bool finished = done.load();
    workerThread.join();
    REQUIRE(finished);
}

TEST_CASE_METHOD(TestSleepFree,
                 "SleepFree rewrite: a bounded wait on a flag takes as long as the thread needs",
                 "[SleepFree][testWaitForFlag]")
{
    // the worker sets its flag whenever the scheduler lets it, the test waits for the flag with a deadline
    std::atomic<bool> done(false);
    std::thread workerThread([&done]() noexcept { done = true; });
    const bool finished = TestSupport::waitFor([&done]() noexcept { return done.load(); });
    workerThread.join();
    REQUIRE(finished);
}

TEST_CASE_METHOD(
    TestSleepFree,
    "SleepFree flaky: a fixed sleep after connect guesses when the subscription arrived",
    "[SleepFree][.][testFlakySlowJoiner]")
{
    // a publisher sends once after a pause that should be long enough for the subscription
    static constexpr std::chrono::milliseconds guessedTime = 1ms;
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("sleep-free-joiner");
    Socket::Socket publisher(*context, Definitions::SocketType::PUB, "publisher");
    Socket::Socket subscriber(*context, Definitions::SocketType::SUB, "subscriber");
    REQUIRE(publisher.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(publisher.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(subscriber.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(subscriber.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("news") == Definitions::SocketStatusType::OPENED);
    std::this_thread::sleep_for(guessedTime);
    std::vector<zmq::message_t> frames = getFrames({"news 1"});
    REQUIRE(publisher.send(frames, true) == Definitions::SocketStatusType::SENT);

    // the pause was a guess, so the message may be gone
    std::this_thread::sleep_for(guessedTime);
    std::vector<zmq::message_t> received;
    REQUIRE(subscriber.receive(received, true) == Definitions::SocketStatusType::RECEIVED);
}

TEST_CASE_METHOD(TestSleepFree,
                 "SleepFree rewrite: the subscription frame of an XPUB tells when to publish",
                 "[SleepFree][testSynchronizedStart]")
{
    // an XPUB hears the subscription as a message, so the first publication reaches the subscriber
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("sleep-free-sync");
    Socket::Socket publisher(*context, Definitions::SocketType::XPUB, "publisher");
    Socket::Socket subscriber(*context, Definitions::SocketType::SUB, "subscriber");
    REQUIRE(publisher.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(publisher.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(subscriber.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(subscriber.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("news") == Definitions::SocketStatusType::OPENED);

    // wait for the subscription message: byte 1 and the prefix
    std::vector<zmq::message_t> subscription;
    REQUIRE(TestSupport::waitFor([&publisher, &subscription]() {
        return publisher.receive(subscription, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(subscription.size() == static_cast<size_t>(1));
    REQUIRE(subscription.at(0).to_string() == std::string("\x01news"));

    // one publication is enough now and the subscriber waits for it with a deadline
    std::vector<zmq::message_t> frames = getFrames({"news 1"});
    REQUIRE(publisher.send(frames, true) == Definitions::SocketStatusType::SENT);
    std::vector<zmq::message_t> received;
    REQUIRE(TestSupport::waitFor([&subscriber, &received]() {
        return subscriber.receive(received, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(received.at(0).to_string() == "news 1");
}

TEST_CASE_METHOD(TestSleepFree,
                 "SleepFree flaky: a fixed sleep after connect guesses when the handshake is done",
                 "[SleepFree][.][testFlakyHandshake]")
{
    // an immediate DEALER takes a message only on a completed connection, the test hopes that a pause is enough
    static constexpr std::chrono::milliseconds guessedTime = 1ms;
    SocketOptions::SocketOptions dealerOptions = getTestOptions();
    dealerOptions.immediate = true;
    Socket::Socket router(*context, Definitions::SocketType::ROUTER, "router");
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    REQUIRE(router.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(router.bind(TestSupport::getWildcardEndpoint()) == Definitions::SocketStatusType::BOUND);
    REQUIRE(dealer.open(dealerOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(dealer.connect(router.getLastEndpoint()) == Definitions::SocketStatusType::CONNECTED);
    std::this_thread::sleep_for(guessedTime);

    // on a busy machine the handshake may not be done yet, and then the send says WOULD_BLOCK
    std::vector<zmq::message_t> frames = getFrames({"hello"});
    REQUIRE(dealer.send(frames, true) == Definitions::SocketStatusType::SENT);
}

TEST_CASE_METHOD(
    TestSleepFree,
    "SleepFree rewrite: the handshake event of a monitor tells when the connection is complete",
    "[SleepFree][testHandshakeEvent]")
{
    // the same pair, the monitor of the DEALER starts before the connect so it misses no event
    SocketOptions::SocketOptions dealerOptions = getTestOptions();
    dealerOptions.immediate = true;
    Socket::Socket router(*context, Definitions::SocketType::ROUTER, "router");
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    MockMonitorHandler monitorHandler;
    Monitor::Monitor monitor(*context, monitorHandler, "dealer");
    REQUIRE(router.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(router.bind(TestSupport::getWildcardEndpoint()) == Definitions::SocketStatusType::BOUND);
    REQUIRE(dealer.open(dealerOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(monitor.open(dealer));
    REQUIRE(dealer.connect(router.getLastEndpoint()) == Definitions::SocketStatusType::CONNECTED);

    // the thread that owns the DEALER reads its monitor until the handshake event, up to the deadline of the tests
    REQUIRE(TestSupport::waitFor([&monitor, &monitorHandler]() {
        receiveSocketEvents(monitor);
        return monitorHandler.getHandshakeCount() == 1;
    }));

    // the socket takes the new connection on its next command check, so the send is a bounded wait too
    REQUIRE(TestSupport::waitFor([&dealer]() {
        std::vector<zmq::message_t> frames = getFrames({"hello"});
        return dealer.send(frames, true) == Definitions::SocketStatusType::SENT;
    }));
    std::vector<zmq::message_t> received;
    REQUIRE(TestSupport::waitFor([&router, &received]() {
        return router.receive(received, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(received.back().to_string() == "hello");
    REQUIRE(monitorHandler.getHandshakeCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestSleepFree,
                 "SleepFree rewrite: the mock clock moves a timer without any waiting",
                 "[SleepFree][testMockClockTimer]")
{
    // a reactor with an emitter whose period is one second of clock time
    static constexpr int64_t skippedPeriodCount = 5;
    joinPair();
    MockBeatEmitter emitter(*beatSocket, BeatPeriod);
    Reactor::Reactor reactor(emitter, mockClock);

    // the first poll starts the timer and sends nothing
    REQUIRE(reactor.runOnce(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE(emitter.getBeatCount() == static_cast<size_t>(0));

    // one millisecond short of the period still sends nothing
    mockClock.advanceTime(BeatPeriod - 1ms);
    REQUIRE(reactor.runOnce(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE(emitter.getBeatCount() == static_cast<size_t>(0));

    // the last millisecond sends the first beat
    mockClock.advanceTime(1ms);
    REQUIRE(reactor.runOnce(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE(emitter.getBeatCount() == static_cast<size_t>(1));
    REQUIRE(receiveBeat());

    // a period later comes the second one, a jump over several periods still sends one beat
    mockClock.advanceTime(BeatPeriod);
    REQUIRE(reactor.runOnce(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE(emitter.getBeatCount() == static_cast<size_t>(2));
    mockClock.advanceTime(skippedPeriodCount * BeatPeriod);
    REQUIRE(reactor.runOnce(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE(emitter.getBeatCount() == static_cast<size_t>(3));
    REQUIRE(receiveBeat());
    REQUIRE(receiveBeat());
}

TEST_CASE_METHOD(TestSleepFree,
                 "SleepFree rewrite: waitFor with the mock clock steps until the condition holds",
                 "[SleepFree][testWaitForMockClock]")
{
    // wait for three beats by moving the clock in quarter periods
    static constexpr size_t beatCount = 3;
    static constexpr std::chrono::milliseconds step = BeatPeriod / 4;
    joinPair();
    MockBeatEmitter emitter(*beatSocket, BeatPeriod);
    Reactor::Reactor reactor(emitter, mockClock);
    const std::chrono::milliseconds startTime = mockClock.getTime();
    REQUIRE(TestSupport::waitFor(mockClock, step, [&reactor, &emitter]() {
        return reactor.runOnce(0ms) != Poller::PollStatusType::FAILED
               && emitter.getBeatCount() >= beatCount;
    }));

    // the clock time is exact because no real time enters: the first poll starts the timer, three periods follow
    REQUIRE(mockClock.getTime() - startTime == static_cast<int64_t>(beatCount) * BeatPeriod);
    REQUIRE(emitter.getBeatCount() == beatCount);
    REQUIRE(receiveBeat());
    REQUIRE(receiveBeat());
    REQUIRE(receiveBeat());
}

TEST_CASE_METHOD(
    TestSleepFree,
    "SleepFree rewrite: waitFor with the mock clock gives up at the test timeout in clock time",
    "[SleepFree][testWaitForMockClockTimeout]")
{
    // a condition that never holds ends after the timeout of Settings, in clock time and without delay
    static constexpr std::chrono::milliseconds step = BeatPeriod;
    const std::chrono::milliseconds startTime = mockClock.getTime();
    size_t checkCount = 0;
    const std::chrono::steady_clock::time_point realStart = std::chrono::steady_clock::now();
    REQUIRE_FALSE(TestSupport::waitFor(mockClock, step, [&checkCount]() noexcept {
        ++checkCount;
        return false;
    }));
    REQUIRE(mockClock.getTime() - startTime == Settings::TEST_WAIT_TIMEOUT_MSEC);

    // the condition is checked at the start and after every step
    const size_t stepCount = static_cast<size_t>(Settings::TEST_WAIT_TIMEOUT_MSEC / step);
    REQUIRE(checkCount == stepCount + static_cast<size_t>(1));

    // the clock time of the timeout took far less real time than that
    REQUIRE(std::chrono::steady_clock::now() - realStart < Settings::TEST_WAIT_TIMEOUT_MSEC);
}

TEST_CASE_METHOD(TestSleepFree,
                 "SleepFree rewrite: waitFor with the mock clock first checks the condition",
                 "[SleepFree][testWaitForMockClockImmediate]")
{
    // a condition that holds at once leaves the clock where it was
    static constexpr std::chrono::milliseconds step = 100ms;
    static constexpr std::chrono::milliseconds negativeStep = -5ms;
    static constexpr int64_t moveCount = 3;
    const std::chrono::milliseconds startTime = mockClock.getTime();
    REQUIRE(TestSupport::waitFor(mockClock, step, []() noexcept { return true; }));
    REQUIRE(mockClock.getTime() == startTime);

    // a step that does not move the clock forward gets one check and no loop
    size_t checkCount = 0;
    REQUIRE_FALSE(TestSupport::waitFor(mockClock, 0ms, [&checkCount]() noexcept {
        ++checkCount;
        return false;
    }));
    REQUIRE_FALSE(TestSupport::waitFor(mockClock, negativeStep, [&checkCount]() noexcept {
        ++checkCount;
        return false;
    }));
    REQUIRE(checkCount == static_cast<size_t>(2));
    REQUIRE(mockClock.getTime() == startTime);

    // a condition that holds after three moves stops at the third step
    REQUIRE(TestSupport::waitFor(mockClock, step, [this, startTime]() {
        return mockClock.getTime() - startTime == moveCount * step;
    }));
    REQUIRE(mockClock.getTime() - startTime == moveCount * step);
}

TEST_CASE_METHOD(TestSleepFree,
                 "SleepFree rewrite: the real waitFor checks again until the condition holds",
                 "[SleepFree][testWaitForRealTime]")
{
    // a condition that holds on the fifth check ends the wait at the fifth check
    static constexpr size_t holdingCheck = 5;
    size_t checkCount = 0;
    REQUIRE(TestSupport::waitFor([&checkCount]() noexcept {
        ++checkCount;
        return checkCount == holdingCheck;
    }));
    REQUIRE(checkCount == holdingCheck);
}

TEST_CASE_METHOD(
    TestSleepFree,
    "SleepFree unique endpoints never repeat and the wildcard endpoint asks the system for a port",
    "[SleepFree][testUniqueEndpoints]")
{
    // two features, three calls, no repeat
    const std::string first = TestSupport::getUniqueInprocEndpoint("feature");
    const std::string second = TestSupport::getUniqueInprocEndpoint("feature");
    const std::string third = TestSupport::getUniqueInprocEndpoint("other");
    REQUIRE_FALSE(first == second);
    REQUIRE_FALSE(second == third);
    REQUIRE(first.rfind("inproc://feature-", 0) == static_cast<size_t>(0));
    REQUIRE(third.rfind("inproc://other-", 0) == static_cast<size_t>(0));

    // the wildcard endpoint is a loopback TCP endpoint with port *, never a fixed port
    REQUIRE(TestSupport::getWildcardEndpoint() == "tcp://127.0.0.1:*");
    Socket::Socket firstSocket(*context, Definitions::SocketType::PAIR, "first");
    Socket::Socket secondSocket(*context, Definitions::SocketType::PAIR, "second");
    REQUIRE(firstSocket.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(secondSocket.open(getTestOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(firstSocket.bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    REQUIRE(secondSocket.bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    REQUIRE_FALSE(firstSocket.getLastEndpoint() == secondSocket.getLastEndpoint());
    REQUIRE(firstSocket.getLastEndpoint().find('*') == std::string::npos);
}
