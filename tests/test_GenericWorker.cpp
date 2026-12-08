#include <algorithm>
#include <atomic>
#include <chrono>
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
#include "../core/include/Utils.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/GenericWorker.h"
#include "../transport/include/Socket.h"
#include "../transport/include/ThreadPipe.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

class MockWorker final : public GenericWorker::GenericWorker
{
public:
    /*
     * Mock worker that listens on a PULL socket, records what its thread does and may fail to open.
     * Its destructor stops the thread, as every leaf worker must do.
     */
    explicit MockWorker(Context::Context &context,
                        const Clock::Clock &clock,
                        const std::string_view name,
                        std::atomic<size_t> &closedWorkerCounter)
        : GenericWorker::GenericWorker(context, clock, name)
        , lock()
        , failToOpen(false)
        , clearProcessFlag(false)
        , openCount(0)
        , closeCount(0)
        , loopCount(0)
        , receivedCount(0)
        , lastMaintainTime(0)
        , closedWorkerCounter(closedWorkerCounter)
        , pullSocket(context, Definitions::SocketType::PULL, std::string(name) + " puller")
        , endpoint()
        , receivedTexts()
        , openThreadId()
        , closeThreadId()
    {}
    ~MockWorker() final
    {
        // NOTE: the thread uses the members of this class, so it must end before they are destroyed
        this->stop();
    }

    // delete copy constructor and copy assignment operator
    MockWorker(const MockWorker &) = delete;
    MockWorker &operator=(const MockWorker &) = delete;

    // delete move constructor and move assignment operator
    MockWorker(MockWorker &&) = delete;
    MockWorker &operator=(MockWorker &&) = delete;

public:
    /*
     * Listen for a message and keep track of its first frame.
     */
    void onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                           std::vector<zmq::message_t> &frames) final
    {
        // keep track of the first frame under the lock
        {
            const std::lock_guard<std::mutex> locker(this->lock);
            this->receivedTexts.push_back(frames.empty() ? std::string() : frames.at(0).to_string());
        }

        // count the message after the text, so that a test that waits for the count finds the text
        ++this->receivedCount;
    }

    /*
     * Keep track of the time of the last maintain call.
     */
    void maintain(const std::chrono::milliseconds currentTime) final
    {
        // keep track of the call
        this->lastMaintainTime = currentTime.count();
    }

public:
    /*
     * Get the in-process endpoint that the worker bound in its last start.
     */
    [[nodiscard]] std::string getEndpoint() const
    {
        // expose the endpoint under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        return this->endpoint;
    }

    /*
     * Get the texts of the first frames that the worker received.
     */
    [[nodiscard]] std::vector<std::string> getReceivedTexts() const
    {
        // expose a copy under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        return this->receivedTexts;
    }

    /*
     * Get the thread that opened the sockets in the last start.
     */
    [[nodiscard]] std::thread::id getOpenThreadId() const
    {
        // expose the thread under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        return this->openThreadId;
    }

    /*
     * Get the thread that closed the sockets in the last stop.
     */
    [[nodiscard]] std::thread::id getCloseThreadId() const
    {
        // expose the thread under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        return this->closeThreadId;
    }

    /*
     * Get the socket that the thread of the worker owns.
     */
    [[nodiscard]] Socket::Socket &getPullSocket()
    {
        // expose the socket
        return this->pullSocket;
    }

    /*
     * Get the calls of openSockets.
     */
    [[nodiscard]] size_t getOpenCount() const
    {
        // expose the calls
        return this->openCount;
    }

    /*
     * Get the calls of closeSockets.
     */
    [[nodiscard]] size_t getCloseCount() const
    {
        // expose the calls
        return this->closeCount;
    }

    /*
     * Get the calls of runLoop.
     */
    [[nodiscard]] size_t getLoopCount() const
    {
        // expose the calls
        return this->loopCount;
    }

    /*
     * Get the received messages.
     */
    [[nodiscard]] size_t getReceivedCount() const
    {
        // expose the messages
        return this->receivedCount;
    }

    /*
     * Get the time of the last maintain call in milliseconds.
     */
    [[nodiscard]] int64_t getLastMaintainTime() const
    {
        // expose the time
        return this->lastMaintainTime;
    }

    /*
     * Set whether openSockets fails.
     */
    void setFailToOpen(const bool failToOpen)
    {
        // set the flag
        this->failToOpen = failToOpen;
    }

    /*
     * Set whether runLoop clears the stop flag of the process.
     */
    void setClearProcessFlag(const bool clearProcessFlag)
    {
        // set the flag
        this->clearProcessFlag = clearProcessFlag;
    }

protected:
    /*
     * Open the PULL socket in the thread of the worker and let the reactor watch it.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final
    {
        // keep track of the call and of the thread
        ++this->openCount;
        {
            const std::lock_guard<std::mutex> locker(this->lock);
            this->openThreadId = std::this_thread::get_id();
        }

        // the test decides whether the start fails
        if (this->failToOpen) {
            return false;
        }

        // bind a new endpoint, libzmq frees the one of an earlier start a moment after the close
        const std::string newEndpoint = TestSupport::getUniqueInprocEndpoint("worker");
        if (this->pullSocket.open() != Definitions::SocketStatusType::OPENED
            || this->pullSocket.bind(newEndpoint) != Definitions::SocketStatusType::BOUND) {
            return false;
        }

        // watch the socket and keep track of its endpoint
        [[maybe_unused]] const size_t pullIndex = reactor.addSocket(this->pullSocket);
        {
            const std::lock_guard<std::mutex> locker(this->lock);
            this->endpoint = newEndpoint;
        }

        // sockets opened successfully
        return true;
    }

    /*
     * Close the PULL socket in the thread of the worker.
     */
    void closeSockets() final
    {
        // keep track of the thread
        {
            const std::lock_guard<std::mutex> locker(this->lock);
            this->closeThreadId = std::this_thread::get_id();
        }

        // close the socket and keep track of the call
        this->pullSocket.close();
        ++this->closeCount;
        ++this->closedWorkerCounter;
    }

    /*
     * Count the call and run the reactor.
     */
    void runLoop(Reactor::Reactor &reactor) final
    {
        // keep track of the call
        ++this->loopCount;

        // ask the process to stop from this thread, the flag of the signal handlers has no lock
        if (this->clearProcessFlag) {
            Utils::setRunning(false);
        }

        // run the reactor
        GenericWorker::GenericWorker::runLoop(reactor);
    }

private:
    mutable std::mutex lock;                  // lock of the recorded data
    std::atomic<bool> failToOpen;             // openSockets fails while this is set
    std::atomic<bool> clearProcessFlag;       // runLoop clears the stop flag of the process
    std::atomic<size_t> openCount;            // calls of openSockets
    std::atomic<size_t> closeCount;           // calls of closeSockets
    std::atomic<size_t> loopCount;            // calls of runLoop
    std::atomic<size_t> receivedCount;        // received messages
    std::atomic<int64_t> lastMaintainTime;    // time of the last maintain call in milliseconds
    std::atomic<size_t> &closedWorkerCounter; // reference for the counter of the closed workers
    Socket::Socket pullSocket;                // PULL socket of the thread
    std::string endpoint;                     // endpoint of the PULL socket
    std::vector<std::string> receivedTexts;   // first frames of the received messages
    std::thread::id openThreadId;             // thread of the last openSockets
    std::thread::id closeThreadId;            // thread of the last closeSockets
};

} // namespace

class TestGenericWorker
{
public:
    /*
     * Generic worker test fixture.
     */
    TestGenericWorker()
        : mockClock(4000ms)
        , closedWorkerCounter(0)
        , context(nullptr)
        , worker(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize worker
        this->worker.reset(
            new MockWorker(*this->context, this->mockClock, "worker", this->closedWorkerCounter));
    }
    ~TestGenericWorker()
    {
        // close worker
        this->worker.reset(nullptr);

        // close context
        this->context.reset(nullptr);

        // keep the process running for the next tests
        Utils::setRunning(true);
    }

    /*
     * Push a message of one frame into the endpoint of a worker and wait until it arrived.
     */
    void pushText(MockWorker &targetWorker, const std::string &text)
    {
        // connect a pusher to the endpoint of the worker
        Socket::Socket pushSocket(*context, Definitions::SocketType::PUSH, "pusher");
        REQUIRE(pushSocket.open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(pushSocket.connect(targetWorker.getEndpoint())
                == Definitions::SocketStatusType::CONNECTED);

        // send the message and wait for the worker
        const size_t receivedBefore = targetWorker.getReceivedCount();
        std::vector<zmq::message_t> frames;
        frames.emplace_back(text.data(), text.size());
        REQUIRE(TestSupport::waitFor([&pushSocket, &frames]() {
            return pushSocket.send(frames, true) == Definitions::SocketStatusType::SENT;
        }));
        REQUIRE(TestSupport::waitFor([&targetWorker, receivedBefore]() noexcept {
            return targetWorker.getReceivedCount() > receivedBefore;
        }));
        pushSocket.close();
    }

    // delete copy and move operators
    TestGenericWorker(const TestGenericWorker &other) = delete;
    TestGenericWorker &operator=(const TestGenericWorker &other) = delete;
    TestGenericWorker(TestGenericWorker &&other) noexcept = delete;
    TestGenericWorker &operator=(TestGenericWorker &&other) noexcept = delete;

protected:
    MockClock::MockClock mockClock;            // clock of the workers
    std::atomic<size_t> closedWorkerCounter;   // closeSockets calls of every worker of the test
    std::unique_ptr<Context::Context> context; // context of the workers
    std::unique_ptr<MockWorker> worker;        // worker under test
};

TEST_CASE_METHOD(TestGenericWorker,
                 "Worker that was not started does nothing",
                 "[GenericWorker][testNotStarted]")
{
    // check the state of a new worker
    REQUIRE_FALSE(worker->getRunning());
    REQUIRE(worker->getName() == "worker");
    REQUIRE(worker->getOpenCount() == static_cast<size_t>(0));
    REQUIRE_FALSE(worker->getPullSocket().getOpened());

    // stopping a worker that never started changes nothing
    worker->stop();
    REQUIRE_FALSE(worker->getRunning());
    REQUIRE(worker->getCloseCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Start opens the sockets in the thread and stop closes them there",
                 "[GenericWorker][testStartStop]")
{
    // start the worker
    REQUIRE(worker->start());
    REQUIRE(worker->getRunning());
    REQUIRE(worker->getOpenCount() == static_cast<size_t>(1));
    REQUIRE(worker->getPullSocket().getOpened());
    REQUIRE(TestSupport::waitFor([this]() noexcept { return worker->getLoopCount() == 1; }));

    // check that the thread of the worker opened the sockets
    REQUIRE_FALSE(worker->getOpenThreadId() == std::this_thread::get_id());
    REQUIRE_FALSE(worker->getOpenThreadId() == std::thread::id());

    // stop the worker
    worker->stop();
    REQUIRE_FALSE(worker->getRunning());
    REQUIRE(worker->getCloseCount() == static_cast<size_t>(1));
    REQUIRE_FALSE(worker->getPullSocket().getOpened());
    REQUIRE(worker->getCloseThreadId() == worker->getOpenThreadId());
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Worker receives the messages of its socket in its thread",
                 "[GenericWorker][testReceive]")
{
    // push two messages into the worker
    REQUIRE(worker->start());
    pushText(*worker, "first");
    pushText(*worker, "second");

    // check what the thread received
    const std::vector<std::string> receivedTexts = worker->getReceivedTexts();
    REQUIRE(receivedTexts == std::vector<std::string>({"first", "second"}));
    REQUIRE(worker->getPullSocket().getIncomingMessageCounter() == static_cast<uint64_t>(2));
    worker->stop();
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Socket of the worker refuses the thread that started the worker",
                 "[GenericWorker][testSocketOfOtherThread]")
{
    // start the worker and use its socket from this thread
    REQUIRE(worker->start());
    std::vector<zmq::message_t> frames;
    REQUIRE(worker->getPullSocket().receive(frames, true)
            == Definitions::SocketStatusType::WRONG_THREAD);
    REQUIRE(worker->getPullSocket().bind(TestSupport::getUniqueInprocEndpoint("worker"))
            == Definitions::SocketStatusType::WRONG_THREAD);
    REQUIRE(worker->getPullSocket().open() == Definitions::SocketStatusType::WRONG_THREAD);
    worker->getPullSocket().close();

    // the socket still works in the thread of the worker
    REQUIRE(worker->getPullSocket().getOpened());
    pushText(*worker, "still alive");
    worker->stop();
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Maintain runs in the thread with the time of the clock",
                 "[GenericWorker][testMaintain]")
{
    // wait for a maintain call at the time of the clock
    static constexpr std::chrono::milliseconds timeStep = 500ms;
    const int64_t startTime = mockClock.getTime().count();
    REQUIRE(worker->start());
    REQUIRE(TestSupport::waitFor(
        [this, startTime]() noexcept { return worker->getLastMaintainTime() == startTime; }));

    // move the clock between two runs, so the second start reads the new time
    worker->stop();
    mockClock.advanceTime(timeStep);
    REQUIRE(worker->start());
    REQUIRE(TestSupport::waitFor([this, startTime]() noexcept {
        return worker->getLastMaintainTime() == startTime + timeStep.count();
    }));
    worker->stop();
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Start fails when the sockets do not open and joins the thread",
                 "[GenericWorker][testStartFailure]")
{
    // let the thread fail to open
    worker->setFailToOpen(true);
    REQUIRE_FALSE(worker->start());
    REQUIRE_FALSE(worker->getRunning());

    // check that the thread ran openSockets and closeSockets and ended
    REQUIRE(worker->getOpenCount() == static_cast<size_t>(1));
    REQUIRE(worker->getCloseCount() == static_cast<size_t>(1));
    REQUIRE(worker->getLoopCount() == static_cast<size_t>(0));
    REQUIRE(worker->getCloseThreadId() == worker->getOpenThreadId());
    REQUIRE_FALSE(worker->getOpenThreadId() == std::this_thread::get_id());

    // stop has nothing to join
    worker->stop();

    // the same worker starts once the cause is gone
    worker->setFailToOpen(false);
    REQUIRE(worker->start());
    REQUIRE(worker->getRunning());
    REQUIRE(worker->getOpenCount() == static_cast<size_t>(2));
    pushText(*worker, "after the failure");
    worker->stop();
    REQUIRE(worker->getCloseCount() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Start of a worker that runs is refused",
                 "[GenericWorker][testStartTwice]")
{
    // start twice
    REQUIRE(worker->start());
    REQUIRE_FALSE(worker->start());

    // the worker is untouched
    REQUIRE(worker->getRunning());
    REQUIRE(worker->getOpenCount() == static_cast<size_t>(1));
    pushText(*worker, "still running");
    worker->stop();
}

TEST_CASE_METHOD(TestGenericWorker, "Stop may repeat", "[GenericWorker][testStopTwice]")
{
    // stop twice
    REQUIRE(worker->start());
    worker->stop();
    worker->stop();

    // the sockets were closed once
    REQUIRE_FALSE(worker->getRunning());
    REQUIRE(worker->getCloseCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Worker starts and stops again and again",
                 "[GenericWorker][testRestart]")
{
    // run three rounds, each start binds the pipe endpoint that the stop before freed
    static constexpr size_t roundCount = 3;
    size_t roundIndex = 0;
    while (roundIndex < roundCount) {
        // start, use and stop the worker
        REQUIRE(worker->start());
        pushText(*worker, "round " + std::to_string(roundIndex));
        worker->stop();
        REQUIRE_FALSE(worker->getRunning());
        ++roundIndex;
    }

    // check the calls and the messages of the rounds
    REQUIRE(worker->getOpenCount() == roundCount);
    REQUIRE(worker->getCloseCount() == roundCount);
    REQUIRE(worker->getReceivedTexts()
            == std::vector<std::string>({"round 0", "round 1", "round 2"}));
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Destructor of the leaf stops the thread before the sockets go",
                 "[GenericWorker][testLeafDestructor]")
{
    // destroy a running worker
    REQUIRE(worker->start());
    REQUIRE(worker->getRunning());
    REQUIRE(closedWorkerCounter.load() == static_cast<size_t>(0));
    worker.reset(nullptr);

    // the leaf destructor stopped the thread, which closed its sockets once
    REQUIRE(closedWorkerCounter.load() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Worker names must be unique in a context",
                 "[GenericWorker][testDuplicateName]")
{
    // start a worker and another one with the same name
    MockWorker sameNameWorker(*context, mockClock, "worker", closedWorkerCounter);
    REQUIRE(worker->start());
    REQUIRE_FALSE(sameNameWorker.start());
    REQUIRE_FALSE(sameNameWorker.getRunning());
    REQUIRE(sameNameWorker.getOpenCount() == static_cast<size_t>(0));

    // the first worker is not harmed
    REQUIRE(worker->getRunning());
    pushText(*worker, "first worker");

    // a worker with another name starts next to it
    MockWorker otherWorker(*context, mockClock, "other worker", closedWorkerCounter);
    REQUIRE(otherWorker.start());
    pushText(otherWorker, "other worker");
    REQUIRE(worker->getReceivedTexts() == std::vector<std::string>({"first worker"}));
    REQUIRE(otherWorker.getReceivedTexts() == std::vector<std::string>({"other worker"}));
    otherWorker.stop();

    // after the first worker stopped, the name is free
    worker->stop();
    REQUIRE(sameNameWorker.start());
    sameNameWorker.stop();
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Start fails when something else holds the pipe endpoint",
                 "[GenericWorker][testPipeEndpointTaken]")
{
    // bind the pipe endpoint of the worker with a thread pipe of the test
    ThreadPipe::ThreadPipe foreignPipe(*context, Endpoint::getInprocEndpoint("worker.pipe"), true);
    REQUIRE(foreignPipe.open() == Definitions::SocketStatusType::BOUND);

    // the worker can not bind its pipe, so it does not start its thread
    REQUIRE_FALSE(worker->start());
    REQUIRE_FALSE(worker->getRunning());
    REQUIRE(worker->getOpenCount() == static_cast<size_t>(0));
    foreignPipe.close();
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Shutdown of the context ends the loop of the worker",
                 "[GenericWorker][testContextShutdown]")
{
    // start the worker and shut the context down
    REQUIRE(worker->start());
    context->shutdown();

    // the thread leaves its loop and closes its sockets
    REQUIRE(TestSupport::waitFor([this]() { return !worker->getRunning(); }));
    REQUIRE(TestSupport::waitFor([this]() noexcept { return worker->getCloseCount() == 1; }));

    // stop joins the thread that ended
    worker->stop();
    REQUIRE_FALSE(worker->getPullSocket().getOpened());
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Stop flag of the process ends the loop of the worker",
                 "[GenericWorker][testProcessStopFlag]")
{
    // start the worker, which asks the process to stop from its own thread
    worker->setClearProcessFlag(true);
    REQUIRE(worker->start());

    // the thread leaves its loop within a poll period
    REQUIRE(TestSupport::waitFor([this]() { return !worker->getRunning(); }));
    worker->stop();
    REQUIRE(worker->getCloseCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Stop from another thread is refused and the owner can still stop",
                 "[GenericWorker][testStopFromOtherThread]")
{
    // start the worker and stop it from a thread that did not start it
    REQUIRE(worker->start());
    std::thread otherThread([this]() { worker->stop(); });
    otherThread.join();

    // the worker still runs
    REQUIRE(worker->getRunning());
    pushText(*worker, "still running");

    // the thread that started it stops it
    worker->stop();
    REQUIRE_FALSE(worker->getRunning());
    REQUIRE(worker->getCloseCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestGenericWorker,
                 "Run loop of the worker may be replaced and runs once per start",
                 "[GenericWorker][testRunLoop]")
{
    // start twice in a row with a stop between
    REQUIRE(worker->start());
    REQUIRE(TestSupport::waitFor([this]() noexcept { return worker->getLoopCount() == 1; }));
    worker->stop();
    REQUIRE(worker->start());
    REQUIRE(TestSupport::waitFor([this]() noexcept { return worker->getLoopCount() == 2; }));
    worker->stop();
}
