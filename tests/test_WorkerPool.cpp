#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/WorkerPool.h"
#include "../patterns/include/WorkerSelector.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Behavior of the mock pool handler.
 */
enum class PoolHandlerModeType : uint8_t {
    ECHO = 0,     // answer with the body of the request
    REFUSE = 1,   // refuse with the status of the test
    NO_ANSWER = 2 // return DECODED without a response, which a worker can not honor
};

class MockPoolHandler final : public ServerHandler::ServerHandler
{
public:
    /*
     * Mock handler that runs in several worker threads at once, so every field is guarded by one lock.
     * It can hold the requests at a gate until the test opens it, to have many requests in flight at once.
     */
    explicit MockPoolHandler(const Clock::Clock &clock)
        : ServerHandler::ServerHandler()
        , clock(clock)
        , lock()
        , gateCondition()
        , gateClosed(false)
        , handlerModeType(PoolHandlerModeType::ECHO)
        , refuseStatusType(Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE)
        , arrivedCount(0)
        , threadIds()
        , threadsOfRequests()
        , requestIds()
        , userIds()
    {}
    ~MockPoolHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockPoolHandler(const MockPoolHandler &) = delete;
    MockPoolHandler &operator=(const MockPoolHandler &) = delete;

    // delete move constructor and move assignment operator
    MockPoolHandler(MockPoolHandler &&) = delete;
    MockPoolHandler &operator=(MockPoolHandler &&) = delete;

public:
    /*
     * Keep track of the request, wait at the gate and answer as the test decides.
     */
    [[nodiscard]] Definitions::MessageStatusType onReceivedRequest(
        const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response) final
    {
        // keep track of the request under the lock and wait at the gate, a test that fails leaves it open
        PoolHandlerModeType currentModeType = PoolHandlerModeType::ECHO;
        Definitions::MessageStatusType currentRefuseStatusType = Definitions::MessageStatusType::BUSY;
        {
            std::unique_lock<std::mutex> locker(this->lock);
            ++this->arrivedCount;
            this->threadIds.insert(std::this_thread::get_id());
            this->threadsOfRequests[peerRequest.envelope.getRequestId()] = std::this_thread::get_id();
            this->requestIds.push_back(peerRequest.envelope.getRequestId());
            this->userIds.push_back(peerRequest.userId);
            this->gateCondition.wait_for(locker, Settings::TEST_WAIT_TIMEOUT_MSEC, [this]() {
                return !this->gateClosed;
            });
            currentModeType = this->handlerModeType;
            currentRefuseStatusType = this->refuseStatusType;
        }

        // refuse
        if (currentModeType == PoolHandlerModeType::REFUSE) {
            return currentRefuseStatusType;
        }

        // answer nothing
        if (currentModeType == PoolHandlerModeType::NO_ANSWER) {
            return Definitions::MessageStatusType::DECODED;
        }

        // answer with the echo, one message type above the request
        const Envelope::Envelope envelope(static_cast<uint16_t>(
                                              peerRequest.envelope.getMessageType() + 1),
                                          peerRequest.envelope.getRequestId(),
                                          this->clock.getWallTime(),
                                          peerRequest.envelope.getBody());
        response = envelope.getBytes();
        return Definitions::MessageStatusType::DECODED;
    }

    /*
     * Hold the next requests at the gate.
     */
    void closeGate()
    {
        // close under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        this->gateClosed = true;
    }

    /*
     * Let the requests at the gate go on.
     */
    void openGate()
    {
        // open under the lock and wake the workers
        {
            const std::lock_guard<std::mutex> locker(this->lock);
            this->gateClosed = false;
        }
        this->gateCondition.notify_all();
    }

    /*
     * Set how the handler answers.
     */
    void setMode(const PoolHandlerModeType handlerModeType,
                 const Definitions::MessageStatusType refuseStatusType
                 = Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE)
    {
        // set under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        this->handlerModeType = handlerModeType;
        this->refuseStatusType = refuseStatusType;
    }

    /*
     * Get the requests that reached the handler.
     */
    [[nodiscard]] size_t getArrivedCount() const
    {
        // expose under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        return this->arrivedCount;
    }

    /*
     * Get the threads that ran the handler.
     */
    [[nodiscard]] std::set<std::thread::id> getThreadIds() const
    {
        // expose a copy under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        return this->threadIds;
    }

    /*
     * Get the thread that ran the handler for a request id.
     */
    [[nodiscard]] std::thread::id getThreadId(const uint64_t requestId) const
    {
        // expose under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        const std::map<uint64_t, std::thread::id>::const_iterator iterator = this->threadsOfRequests
                                                                                 .find(requestId);
        if (iterator == this->threadsOfRequests.cend()) {
            return std::thread::id();
        }
        return iterator->second;
    }

    /*
     * Get the request ids in the order of their arrival.
     */
    [[nodiscard]] std::vector<uint64_t> getRequestIds() const
    {
        // expose a copy under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        return this->requestIds;
    }

    /*
     * Get the user ids in the order of the arrival.
     */
    [[nodiscard]] std::vector<std::string> getUserIds() const
    {
        // expose a copy under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        return this->userIds;
    }

private:
    const Clock::Clock &clock;                             // reference for clock
    mutable std::mutex lock;                               // lock of every field below
    std::condition_variable gateCondition;                 // signal of the gate
    bool gateClosed;                                       // requests wait at the gate
    PoolHandlerModeType handlerModeType;                   // behavior of the handler
    Definitions::MessageStatusType refuseStatusType;       // status of the refusals
    size_t arrivedCount;                                   // requests that reached the handler
    std::set<std::thread::id> threadIds;                   // threads that ran the handler
    std::map<uint64_t, std::thread::id> threadsOfRequests; // thread of every request id
    std::vector<uint64_t> requestIds;                      // request ids in their order
    std::vector<std::string> userIds;                      // user ids in their order
};

} // namespace

class TestWorkerPool
{
public:
    /*
     * Worker pool test fixture.
     */
    TestWorkerPool()
        : mockClock(4000ms, 1000000ms)
        , context(nullptr)
        , serverHandler(mockClock)
        , workerPool(nullptr)
        , poolCounter(0)
    {
        // initialize context
        this->context.reset(new Context::Context());
    }
    ~TestWorkerPool()
    {
        // let the workers go on, so that the pool can stop
        this->serverHandler.openGate();
        this->workerPool.reset(nullptr);
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestWorkerPool(const TestWorkerPool &other) = delete;
    TestWorkerPool &operator=(const TestWorkerPool &other) = delete;
    TestWorkerPool(TestWorkerPool &&other) noexcept = delete;
    TestWorkerPool &operator=(TestWorkerPool &&other) noexcept = delete;

    /*
     * Create a pool without starting it, the pool before it stops first.
     */
    void createPool(
        const std::string &poolName,
        const size_t workerCount,
        const WorkerSelector::SelectionStrategyType selectionStrategyType,
        const std::string &frontendEndpoint,
        const SocketOptions::SocketOptions &frontendOptions = SocketOptions::SocketOptions())
    {
        // the pool before this one stops first
        this->workerPool.reset(nullptr);

        // create the pool
        this->workerPool.reset(new WorkerPool::WorkerPool(*this->context,
                                                          this->mockClock,
                                                          poolName,
                                                          this->serverHandler,
                                                          frontendEndpoint,
                                                          workerCount,
                                                          selectionStrategyType,
                                                          TestSeed,
                                                          frontendOptions));
    }

    /*
     * Create a pool with a name and an endpoint of its own and start it.
     */
    void startPool(const size_t workerCount,
                   const WorkerSelector::SelectionStrategyType selectionStrategyType,
                   const std::string &frontendEndpoint = std::string())
    {
        // name and endpoint are unique, libzmq frees an endpoint a moment after the close
        ++this->poolCounter;
        const std::string poolName = "pool" + std::to_string(this->poolCounter);
        const std::string endpoint = frontendEndpoint.empty()
                                         ? TestSupport::getUniqueInprocEndpoint("frontend")
                                         : frontendEndpoint;
        this->createPool(poolName, workerCount, selectionStrategyType, endpoint);
        REQUIRE(this->workerPool->start());
    }

    /*
     * Open a client socket of the type and connect it to the frontend of the pool.
     */
    void openClient(Socket::Socket &client)
    {
        // open and connect
        REQUIRE(client.open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(client.connect(this->workerPool->getFrontendEndpoint())
                == Definitions::SocketStatusType::CONNECTED);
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
     * Wait until the client receives a message, get its only frame as an envelope.
     */
    [[nodiscard]] bool receiveEnvelope(Socket::Socket &client, Envelope::Envelope &envelope)
    {
        // receive
        std::vector<zmq::message_t> frames;
        const bool received = TestSupport::waitFor([&client, &frames]() {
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
     * Get the status that an error response carries, UNKNOWN for another message.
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

    /*
     * Get the sum of the answers of the workers.
     */
    [[nodiscard]] uint64_t getAnsweredSum() const
    {
        // add up the counts
        const std::vector<uint64_t> answeredCounts = this->workerPool->getAnsweredCounts();
        return std::accumulate(answeredCounts.cbegin(),
                               answeredCounts.cend(),
                               static_cast<uint64_t>(0));
    }

    /*
     * Hold one request in each of the workers at the gate, and let them go on, so that every worker answers one.
     */
    void serveOneRequestPerWorker(Socket::Socket &client, const size_t workerCount)
    {
        // send as many requests as there are workers, they can only be in flight together on different workers
        const size_t firstArrivedCount = this->serverHandler.getArrivedCount();
        this->serverHandler.closeGate();
        for (size_t index = 0; index < workerCount; ++index) {
            this->sendRequest(client, 1 + index);
        }
        REQUIRE(TestSupport::waitFor([this, firstArrivedCount, workerCount]() {
            return this->serverHandler.getArrivedCount() == firstArrivedCount + workerCount;
        }));
        this->serverHandler.openGate();

        // collect the answers
        Envelope::Envelope response;
        for (size_t index = 0; index < workerCount; ++index) {
            REQUIRE(this->receiveEnvelope(client, response));
        }
    }

protected:
    static constexpr uint16_t TestMessageType = 0x0100; // message type of the test requests
    static constexpr uint32_t TestSeed = 3;             // seed of the selection

protected:
    MockClock::MockClock mockClock;                     // clock of the pool
    std::unique_ptr<Context::Context> context;          // context of the sockets
    MockPoolHandler serverHandler;                      // handler of the pool workers
    std::unique_ptr<WorkerPool::WorkerPool> workerPool; // pool under test
    size_t poolCounter;                                 // pools of this test so far
};

TEST_CASE_METHOD(TestWorkerPool,
                 "Pool answers a request through a worker thread of its own",
                 "[WorkerPool][testRoundTrip]")
{
    // pool is not running before its start
    serverHandler.setMode(PoolHandlerModeType::ECHO);
    const std::string poolName = "early";
    createPool(poolName,
               3,
               WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
               TestSupport::getUniqueInprocEndpoint("frontend"));
    REQUIRE(workerPool->getFrontendEndpoint().empty());
    REQUIRE(workerPool->getAnsweredCounts() == std::vector<uint64_t>({0, 0, 0}));
    REQUIRE_FALSE(workerPool->getRunning());

    // start it, a DEALER sends a request
    REQUIRE(workerPool->start());
    REQUIRE(workerPool->getRunning());
    REQUIRE_FALSE(workerPool->getFrontendEndpoint().empty());
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer);
    sendRequest(dealer, 11, {1, 2, 3});

    // the response is the echo with the same request id
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getMessageType() == TestMessageType + 1);
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(11));
    REQUIRE(response.getBody() == std::vector<uint8_t>({1, 2, 3}));

    // the handler ran in a thread that is neither this one nor the broker, without a user id
    REQUIRE(serverHandler.getArrivedCount() == static_cast<size_t>(1));
    REQUIRE_FALSE(serverHandler.getThreadId(11) == std::this_thread::get_id());
    REQUIRE(serverHandler.getUserIds() == std::vector<std::string>({""}));
    REQUIRE(getAnsweredSum() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Pool answers a REQ client in its frame shape",
                 "[WorkerPool][testReqClient]")
{
    // a REQ sends two requests one after the other
    startPool(2, WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED);
    Socket::Socket req(*context, Definitions::SocketType::REQ, "req");
    openClient(req);
    Envelope::Envelope response;
    sendRequest(req, 1, {1});
    REQUIRE(receiveEnvelope(req, response));
    REQUIRE(response.getBody() == std::vector<uint8_t>({1}));
    sendRequest(req, 2, {2});
    REQUIRE(receiveEnvelope(req, response));
    REQUIRE(response.getBody() == std::vector<uint8_t>({2}));
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Pool serves over TCP and reports the port that the system picked",
                 "[WorkerPool][testTcp]")
{
    // start on the wildcard port
    startPool(2,
              WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
              TestSupport::getWildcardEndpoint());
    const std::string frontendEndpoint = workerPool->getFrontendEndpoint();
    REQUIRE(frontendEndpoint.find("tcp://127.0.0.1:") == static_cast<size_t>(0));
    REQUIRE_FALSE(frontendEndpoint.back() == '*');

    // a request over the port is answered
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer);
    sendRequest(dealer, 4);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(4));
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Every strategy keeps all workers busy with one request each at the same time",
                 "[WorkerPool][testStrategySpread]")
{
    // every strategy of the selector
    const std::vector<WorkerSelector::SelectionStrategyType> strategies
        = {WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
           WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED,
           WorkerSelector::SelectionStrategyType::LEAST_LOADED,
           WorkerSelector::SelectionStrategyType::POWER_OF_TWO_CHOICES,
           WorkerSelector::SelectionStrategyType::STICKY_KEY};
    std::for_each(strategies.cbegin(),
                  strategies.cend(),
                  [this](const WorkerSelector::SelectionStrategyType selectionStrategyType) {
                      CAPTURE(WorkerSelector::fromSelectionStrategyType(selectionStrategyType));
                      static constexpr size_t workerCount = 4;
                      startPool(workerCount, selectionStrategyType);
                      Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
                      openClient(dealer);

                      // four requests at once reach four different workers, as every worker takes one at a time
                      const size_t firstArrivedCount = serverHandler.getArrivedCount();
                      serverHandler.closeGate();
                      for (size_t count = 0; count < workerCount; ++count) {
                          sendRequest(dealer, 1 + count);
                      }
                      REQUIRE(TestSupport::waitFor([this, firstArrivedCount]() {
                          return serverHandler.getArrivedCount() == firstArrivedCount + workerCount;
                      }));
                      REQUIRE(workerPool->getAnsweredCounts()
                              == std::vector<uint64_t>({0, 0, 0, 0}));
                      serverHandler.openGate();

                      // every worker answered exactly one of them
                      Envelope::Envelope response;
                      for (size_t count = 0; count < workerCount; ++count) {
                          REQUIRE(receiveEnvelope(dealer, response));
                      }
                      REQUIRE(workerPool->getAnsweredCounts()
                              == std::vector<uint64_t>({1, 1, 1, 1}));
                  });

    // the handlers ran in threads of their own
    REQUIRE(serverHandler.getThreadIds().size() > static_cast<size_t>(3));
    REQUIRE(serverHandler.getThreadIds().count(std::this_thread::get_id())
            == static_cast<size_t>(0));
}

TEST_CASE_METHOD(
    TestWorkerPool,
    "Round robin and least recently used give every worker the same share of a sequence",
    "[WorkerPool][testEvenShare]")
{
    // both strategies that rotate through the workers
    const std::vector<WorkerSelector::SelectionStrategyType> strategies
        = {WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
           WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED};
    std::for_each(strategies.cbegin(),
                  strategies.cend(),
                  [this](const WorkerSelector::SelectionStrategyType selectionStrategyType) {
                      CAPTURE(WorkerSelector::fromSelectionStrategyType(selectionStrategyType));
                      startPool(3, selectionStrategyType);
                      Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
                      openClient(dealer);

                      // every worker has told its credit once all of them were busy together
                      serveOneRequestPerWorker(dealer, 3);
                      REQUIRE(workerPool->getAnsweredCounts() == std::vector<uint64_t>({1, 1, 1}));

                      // twelve requests one after the other, four for each worker
                      Envelope::Envelope response;
                      for (size_t count = 0; count < 12; ++count) {
                          sendRequest(dealer, 100 + count);
                          REQUIRE(receiveEnvelope(dealer, response));
                          REQUIRE(response.getRequestId() == static_cast<uint64_t>(100 + count));
                      }
                      REQUIRE(workerPool->getAnsweredCounts() == std::vector<uint64_t>({5, 5, 5}));
                  });
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Sticky key sends a request id to its own worker",
                 "[WorkerPool][testStickyKey]")
{
    // eight requests one after the other, the request id modulo four chooses the worker
    startPool(4, WorkerSelector::SelectionStrategyType::STICKY_KEY);
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer);
    serveOneRequestPerWorker(dealer, 4);
    Envelope::Envelope response;
    for (size_t count = 5; count <= 12; ++count) {
        sendRequest(dealer, count);
        REQUIRE(receiveEnvelope(dealer, response));
    }

    // every worker answered two more requests, and ids that differ by four ran in the same thread
    REQUIRE(workerPool->getAnsweredCounts() == std::vector<uint64_t>({3, 3, 3, 3}));
    for (uint64_t requestId = 1; requestId <= 4; ++requestId) {
        CAPTURE(requestId);
        REQUIRE(serverHandler.getThreadId(requestId) == serverHandler.getThreadId(requestId + 4));
        REQUIRE(serverHandler.getThreadId(requestId) == serverHandler.getThreadId(requestId + 8));
    }
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Sticky request that waits for its busy worker does not block the others",
                 "[WorkerPool][testStickyHeadOfLine]")
{
    // two workers, requests 10 and 12 belong to the first one, request 11 to the second one
    startPool(2, WorkerSelector::SelectionStrategyType::STICKY_KEY);
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer);
    serveOneRequestPerWorker(dealer, 2);
    const size_t firstArrivedCount = serverHandler.getArrivedCount();
    serverHandler.closeGate();
    sendRequest(dealer, 10);
    REQUIRE(TestSupport::waitFor([this, firstArrivedCount]() {
        return serverHandler.getArrivedCount() == firstArrivedCount + 1;
    }));
    sendRequest(dealer, 12);
    sendRequest(dealer, 11);

    // request 11 passes request 12, which waits for the worker of 10
    REQUIRE(TestSupport::waitFor([this, firstArrivedCount]() {
        return serverHandler.getArrivedCount() == firstArrivedCount + 2;
    }));
    const std::vector<uint64_t> requestIds = serverHandler.getRequestIds();
    REQUIRE(requestIds.at(requestIds.size() - 2) == static_cast<uint64_t>(10));
    REQUIRE(requestIds.back() == static_cast<uint64_t>(11));

    // all three are answered once the gate opens
    serverHandler.openGate();
    Envelope::Envelope response;
    std::set<uint64_t> answeredIds;
    for (size_t count = 0; count < 3; ++count) {
        REQUIRE(receiveEnvelope(dealer, response));
        answeredIds.insert(response.getRequestId());
    }
    REQUIRE(answeredIds == std::set<uint64_t>({10, 11, 12}));
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Requests above the workers and the queue get BUSY",
                 "[WorkerPool][testQueueCap]")
{
    // two workers have told their credit and hold the next requests at the gate
    static constexpr size_t workerCount = 2;
    startPool(workerCount, WorkerSelector::SelectionStrategyType::ROUND_ROBIN);
    Socket::Socket first(*context, Definitions::SocketType::DEALER, "first");
    Socket::Socket second(*context, Definitions::SocketType::DEALER, "second");
    openClient(first);
    openClient(second);
    serveOneRequestPerWorker(second, workerCount);
    serverHandler.closeGate();

    // the two clients send three requests more than the workers and the queue of the broker take
    for (size_t count = 0; count < Settings::MaximumPendingRequests; ++count) {
        sendRequest(first, 1 + count);
    }
    for (size_t count = 0; count < workerCount + 3; ++count) {
        sendRequest(second, 1000 + count);
    }

    // three requests are above the places and get BUSY at once
    Envelope::Envelope response;
    size_t busyCount = 0;
    std::set<uint64_t> busyIds;
    REQUIRE(TestSupport::waitFor([&first, &second, &response, &busyCount, &busyIds]() {
        std::vector<zmq::message_t> frames;
        while (first.receive(frames, true) == Definitions::SocketStatusType::RECEIVED
               || second.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            REQUIRE(Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(0).data()),
                                           frames.at(0).size(),
                                           response)
                    == Definitions::MessageStatusType::DECODED);
            REQUIRE(getErrorStatus(response) == Definitions::MessageStatusType::BUSY);
            busyIds.insert(response.getRequestId());
            ++busyCount;
        }
        return busyCount >= 3;
    }));
    REQUIRE(busyCount == static_cast<size_t>(3));

    // the others are answered when the gate opens, none of them is lost
    serverHandler.openGate();
    size_t answeredCount = 0;
    static constexpr size_t acceptedCount = Settings::MaximumPendingRequests + workerCount;
    REQUIRE(TestSupport::waitFor([&first, &second, &response, &busyIds, &answeredCount]() {
        std::vector<zmq::message_t> frames;
        while (first.receive(frames, true) == Definitions::SocketStatusType::RECEIVED
               || second.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            REQUIRE(Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(0).data()),
                                           frames.at(0).size(),
                                           response)
                    == Definitions::MessageStatusType::DECODED);
            REQUIRE(response.getMessageType() == TestMessageType + 1);
            REQUIRE(busyIds.count(response.getRequestId()) == static_cast<size_t>(0));
            ++answeredCount;
        }
        return answeredCount >= acceptedCount;
    }));
    REQUIRE(answeredCount == acceptedCount);
    REQUIRE(getAnsweredSum() == acceptedCount + workerCount);
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Refusal of the handler reaches the client and the worker takes the next request",
                 "[WorkerPool][testHandlerRefusal]")
{
    // one worker, a handler that refuses
    startPool(1, WorkerSelector::SelectionStrategyType::ROUND_ROBIN);
    serverHandler.setMode(PoolHandlerModeType::REFUSE,
                          Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer);
    Envelope::Envelope response;
    for (size_t count = 0; count < 3; ++count) {
        sendRequest(dealer, 1 + count);
        REQUIRE(receiveEnvelope(dealer, response));
        REQUIRE(getErrorStatus(response)
                == Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
        REQUIRE(response.getRequestId() == 1 + count);
    }

    // the worker has credit again after each refusal
    serverHandler.setMode(PoolHandlerModeType::ECHO);
    sendRequest(dealer, 9);
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getMessageType() == TestMessageType + 1);
    REQUIRE(getAnsweredSum() == static_cast<uint64_t>(4));
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Handler that returns DECODED without a response is answered with an error",
                 "[WorkerPool][testNoAnswer]")
{
    // a worker can not answer later, so the client must not wait for ever
    startPool(1, WorkerSelector::SelectionStrategyType::ROUND_ROBIN);
    serverHandler.setMode(PoolHandlerModeType::NO_ANSWER);
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer);
    sendRequest(dealer, 5);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(getErrorStatus(response) == Definitions::MessageStatusType::UNKNOWN);
    REQUIRE(response.getMessageType()
            == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(5));
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Malformed request is answered by the frontend and never reaches a worker",
                 "[WorkerPool][testMalformedRequest]")
{
    // send bytes that are no envelope
    startPool(2, WorkerSelector::SelectionStrategyType::ROUND_ROBIN);
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer);
    const std::vector<uint8_t> garbage = {0xC1, 0xFF};
    std::vector<zmq::message_t> frames;
    frames.emplace_back(garbage.data(), garbage.size());
    REQUIRE(dealer.send(frames, true) == Definitions::SocketStatusType::SENT);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE_FALSE(getErrorStatus(response) == Definitions::MessageStatusType::UNKNOWN);
    REQUIRE(serverHandler.getArrivedCount() == static_cast<size_t>(0));

    // the pool still works
    sendRequest(dealer, 1);
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Many requests of several clients are all answered exactly once",
                 "[WorkerPool][testLoad]")
{
    // three clients send forty requests each to four workers, in rounds that fit the places of the pool
    startPool(4, WorkerSelector::SelectionStrategyType::LEAST_LOADED);
    static constexpr size_t clientCount = 3;
    static constexpr size_t requestsPerClient = 40;
    const size_t requestsPerRound = std::max<size_t>(1,
                                                     Settings::MaximumPendingRequests / clientCount);
    std::vector<std::unique_ptr<Socket::Socket>> clients;
    for (size_t index = 0; index < clientCount; ++index) {
        clients.emplace_back(new Socket::Socket(*context,
                                                Definitions::SocketType::DEALER,
                                                "client" + std::to_string(index)));
        openClient(*clients.back());
    }
    std::vector<std::set<uint64_t>> answeredIds(clientCount);
    for (size_t sentCount = 0; sentCount < requestsPerClient; sentCount += requestsPerRound) {
        // every client sends a round of requests, as many as the places of the pool allow
        const size_t roundCount = std::min(requestsPerRound, requestsPerClient - sentCount);
        for (size_t index = 0; index < clientCount; ++index) {
            for (size_t count = 0; count < roundCount; ++count) {
                sendRequest(*clients.at(index),
                            1 + sentCount + count,
                            {static_cast<uint8_t>(index)});
            }
        }

        // each client gets its answers with its own body
        for (size_t index = 0; index < clientCount; ++index) {
            Envelope::Envelope response;
            for (size_t count = 0; count < roundCount; ++count) {
                REQUIRE(receiveEnvelope(*clients.at(index), response));
                REQUIRE(response.getMessageType() == TestMessageType + 1);
                REQUIRE(response.getBody() == std::vector<uint8_t>({static_cast<uint8_t>(index)}));
                answeredIds.at(index).insert(response.getRequestId());
            }
        }
    }

    // every request was answered once
    for (size_t index = 0; index < clientCount; ++index) {
        REQUIRE(answeredIds.at(index).size() == requestsPerClient);
    }
    REQUIRE(serverHandler.getArrivedCount() == clientCount * requestsPerClient);
    REQUIRE(getAnsweredSum() == clientCount * requestsPerClient);
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Client that left before its answer does not disturb the pool",
                 "[WorkerPool][testClientLeft]")
{
    // a client sends a request that waits at the gate and goes away
    startPool(1, WorkerSelector::SelectionStrategyType::ROUND_ROBIN);
    serverHandler.closeGate();
    std::unique_ptr<Socket::Socket> leaving(
        new Socket::Socket(*context, Definitions::SocketType::DEALER, "leaving"));
    openClient(*leaving);
    sendRequest(*leaving, 1);
    REQUIRE(TestSupport::waitFor([this]() { return serverHandler.getArrivedCount() == 1; }));
    leaving.reset(nullptr);

    // the answer has nowhere to go, the worker is free again and serves the next client
    serverHandler.openGate();
    REQUIRE(TestSupport::waitFor([this]() { return getAnsweredSum() == 1; }));
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer);
    sendRequest(dealer, 2);
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(dealer, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Pool stops its workers and starts again on the same endpoints at once",
                 "[WorkerPool][testRestart]")
{
    // serve a request on an in-process endpoint and stop
    startPool(2, WorkerSelector::SelectionStrategyType::ROUND_ROBIN);
    const std::string frontendEndpoint = workerPool->getFrontendEndpoint();
    {
        Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
        openClient(dealer);
        sendRequest(dealer, 1);
        Envelope::Envelope response;
        REQUIRE(receiveEnvelope(dealer, response));
    }
    workerPool->stop();
    REQUIRE_FALSE(workerPool->getRunning());
    REQUIRE(workerPool->getFrontendEndpoint().empty());

    // the stop freed both in-process endpoints, so the second run binds them again at once
    REQUIRE(workerPool->start());
    REQUIRE(workerPool->getRunning());
    REQUIRE(workerPool->getFrontendEndpoint() == frontendEndpoint);
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer);
    serveOneRequestPerWorker(dealer, 2);
    REQUIRE(getAnsweredSum() == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Pool without a worker does not start",
                 "[WorkerPool][testNoWorker]")
{
    // no worker, no pool
    const std::string poolName = "empty";
    createPool(poolName,
               0,
               WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
               TestSupport::getUniqueInprocEndpoint("frontend"));
    REQUIRE_FALSE(workerPool->start());
    REQUIRE_FALSE(workerPool->getRunning());
    REQUIRE(workerPool->getAnsweredCounts().empty());
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Pool does not start on an endpoint that is in use",
                 "[WorkerPool][testFrontendInUse]")
{
    // another socket holds the endpoint
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("frontend");
    Socket::Socket holder(*context, Definitions::SocketType::ROUTER, "holder");
    REQUIRE(holder.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(holder.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    const std::string poolName = "busy";
    createPool(poolName, 2, WorkerSelector::SelectionStrategyType::ROUND_ROBIN, endpoint);
    REQUIRE_FALSE(workerPool->start());
    REQUIRE_FALSE(workerPool->getRunning());
    REQUIRE(workerPool->getFrontendEndpoint().empty());
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Destroying a running pool stops its threads",
                 "[WorkerPool][testDestroyRunning]")
{
    // destroy the pool with a request at the gate
    startPool(2, WorkerSelector::SelectionStrategyType::ROUND_ROBIN);
    Socket::Socket dealer(*context, Definitions::SocketType::DEALER, "dealer");
    openClient(dealer);
    serverHandler.closeGate();
    sendRequest(dealer, 1);
    REQUIRE(TestSupport::waitFor([this]() { return serverHandler.getArrivedCount() == 1; }));
    serverHandler.openGate();
    workerPool.reset(nullptr);
    REQUIRE(serverHandler.getArrivedCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Worker sends its credit first and answers a request with the user id forwarded",
                 "[WorkerPool][testPoolWorkerProtocol]")
{
    // a raw ROUTER plays the broker, a pool worker with a credit of five connects to it
    const std::string backendEndpoint = TestSupport::getUniqueInprocEndpoint("backend");
    Socket::Socket backend(*context, Definitions::SocketType::ROUTER, "backend");
    REQUIRE(backend.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(backend.bind(backendEndpoint) == Definitions::SocketStatusType::BOUND);
    const std::string workerName = "worker7";
    WorkerPool::PoolWorker poolWorker(*context,
                                      mockClock,
                                      workerName,
                                      serverHandler,
                                      backendEndpoint,
                                      5);
    REQUIRE(poolWorker.start());

    // the first message is READY with the credit in four bytes of network order
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([&backend, &frames]() {
        return backend.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.size() == static_cast<size_t>(3));
    REQUIRE(frames.at(0).to_string() == "worker7");
    REQUIRE(frames.at(1).to_string() == WorkerPool::WORKER_READY_COMMAND);
    REQUIRE(frames.at(2).size() == static_cast<size_t>(4));
    const std::vector<uint8_t> creditBytes(static_cast<const uint8_t *>(frames.at(2).data()),
                                           static_cast<const uint8_t *>(frames.at(2).data()) + 4);
    REQUIRE(creditBytes == std::vector<uint8_t>({0, 0, 0, 5}));

    // a request with a user id: worker routing id, client routing id, user id and envelope
    const Envelope::Envelope request(TestMessageType, 77, mockClock.getWallTime(), {3});
    frames.clear();
    frames.emplace_back("worker7", 7);
    frames.emplace_back("client-1", 8);
    frames.emplace_back("carol", 5);
    frames.emplace_back(request.getBytes().data(), request.getBytes().size());
    REQUIRE(backend.send(frames, true) == Definitions::SocketStatusType::SENT);

    // the answer comes with the routing ids in front: worker, client and the envelope
    REQUIRE(TestSupport::waitFor([&backend, &frames]() {
        return backend.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.size() == static_cast<size_t>(3));
    REQUIRE(frames.at(0).to_string() == "worker7");
    REQUIRE(frames.at(1).to_string() == "client-1");
    Envelope::Envelope response;
    REQUIRE(Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(2).data()),
                                   frames.at(2).size(),
                                   response)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(77));
    REQUIRE(response.getBody() == std::vector<uint8_t>({3}));
    REQUIRE(serverHandler.getUserIds() == std::vector<std::string>({"carol"}));

    // a message of the wrong shape is dropped, the worker still serves the next request
    frames.clear();
    frames.emplace_back("worker7", 7);
    frames.emplace_back("client-1", 8);
    REQUIRE(backend.send(frames, true) == Definitions::SocketStatusType::SENT);
    frames.clear();
    frames.emplace_back("worker7", 7);
    frames.emplace_back("client-2", 8);
    frames.emplace_back();
    frames.emplace_back(request.getBytes().data(), request.getBytes().size());
    REQUIRE(backend.send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor([&backend, &frames]() {
        return backend.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.at(1).to_string() == "client-2");
    REQUIRE(serverHandler.getArrivedCount() == static_cast<size_t>(2));
    REQUIRE(serverHandler.getUserIds().back().empty());

    // bytes that are no envelope get an error response with the status of the reader
    const std::vector<uint8_t> garbage = {0xC1};
    frames.clear();
    frames.emplace_back("worker7", 7);
    frames.emplace_back("client-3", 8);
    frames.emplace_back();
    frames.emplace_back(garbage.data(), garbage.size());
    REQUIRE(backend.send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor([&backend, &frames]() {
        return backend.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.at(1).to_string() == "client-3");
    REQUIRE(Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(2).data()),
                                   frames.at(2).size(),
                                   response)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE_FALSE(getErrorStatus(response) == Definitions::MessageStatusType::UNKNOWN);
    REQUIRE(serverHandler.getArrivedCount() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestWorkerPool,
                 "Pool opens its frontend with the socket options of its owner",
                 "[WorkerPool][testFrontendOptions]")
{
    // the frontend is a CURVE server, a client without the server key would fail its handshake
    CurveKeyPair::CurveKeyPair serverPair;
    CurveKeyPair::CurveKeyPair clientPair;
    REQUIRE(CurveKeys::generate(serverPair) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(CurveKeys::generate(clientPair) == CurveKeys::KeyStatusType::VALID);
    SocketOptions::SocketOptions frontendOptions;
    frontendOptions.mechanismType = Definitions::MechanismType::CURVE;
    frontendOptions.curveServer = true;
    frontendOptions.curveSecretKey = serverPair.secretKey;
    serverHandler.setMode(PoolHandlerModeType::ECHO);
    createPool("curve",
               2,
               WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
               TestSupport::getWildcardEndpoint(),
               frontendOptions);
    REQUIRE(workerPool->start());

    // a CURVE client that pins the server key gets its answer through a worker
    SocketOptions::SocketOptions clientOptions;
    clientOptions.mechanismType = Definitions::MechanismType::CURVE;
    clientOptions.curvePublicKey = clientPair.publicKey;
    clientOptions.curveSecretKey = clientPair.secretKey;
    clientOptions.curveServerKey = serverPair.publicKey;
    Socket::Socket client(*context, Definitions::SocketType::DEALER, "client");
    REQUIRE(client.open(clientOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(client.connect(workerPool->getFrontendEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    sendRequest(client, 7, std::vector<uint8_t>({0x2A}));
    Envelope::Envelope response;
    REQUIRE(receiveEnvelope(client, response));
    REQUIRE(response.getRequestId() == static_cast<uint64_t>(7));
    REQUIRE(response.getBody() == std::vector<uint8_t>({0x2A}));
    REQUIRE(getAnsweredSum() == static_cast<uint64_t>(1));

    // close the client before the pool and the context
    client.close();
}
