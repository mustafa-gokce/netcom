#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.hpp>

#include "../apps/jobq/include/Broker.h"
#include "../apps/jobq/include/JobqDefinitions.h"
#include "../apps/jobq/include/JobqMessages.h"
#include "../apps/jobq/include/JobqSettings.h"
#include "../apps/jobq/include/QueueProbeHandler.h"
#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Reactor.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Message that a mock peer received, the envelope and the data frame of a chunk.
 */
struct ReceivedMessage
{
    Envelope::Envelope envelope; // envelope of the message
    std::vector<uint8_t> data;   // data frame of a chunk, empty for any other message
};

class MockPeer
{
public:
    /*
     * Raw DEALER that plays a client or a worker of the broker.
     */
    explicit MockPeer(Context::Context &context, const Clock::Clock &clock, const std::string &name)
        : clock(clock)
        , socket(context, Definitions::SocketType::DEALER, name)
        , inbox()
        , clientName()
    {}
    ~MockPeer() = default;

    // delete copy and move operators
    MockPeer(const MockPeer &other) = delete;
    MockPeer &operator=(const MockPeer &other) = delete;
    MockPeer(MockPeer &&other) noexcept = delete;
    MockPeer &operator=(MockPeer &&other) noexcept = delete;

public:
    /*
     * Open the DEALER and connect it, a routing name chooses the routing id and the client name goes into every submission.
     */
    [[nodiscard]] bool open(const std::string &endpoint,
                            const std::string &routingName,
                            const std::string &clientName,
                            const int receiveHighWaterMark = Settings::RECEIVE_HIGH_WATER_MARK)
    {
        // a chosen routing id names a client that sends no name
        SocketOptions::SocketOptions socketOptions;
        socketOptions.routingId = std::vector<uint8_t>(routingName.cbegin(), routingName.cend());
        socketOptions.receiveHighWaterMark = receiveHighWaterMark;
        this->clientName = clientName;
        return this->socket.open(socketOptions) == Definitions::SocketStatusType::OPENED
               && this->socket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED;
    }

    /*
     * Get the name of the peer in its submissions, empty for a client that its routing id names.
     */
    [[nodiscard]] const std::string &getClientName() const
    {
        // expose the name
        return this->clientName;
    }

    /*
     * Send an envelope with a body without waiting.
     */
    [[nodiscard]] bool send(const uint16_t messageType,
                            const uint64_t requestId,
                            const std::vector<uint8_t> &body)
    {
        // build the envelope and send its frame
        const Envelope::Envelope envelope(messageType, requestId, this->clock.getWallTime(), body);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        return this->socket.send(frames, true) == Definitions::SocketStatusType::SENT;
    }

    /*
     * Send raw frames without waiting.
     */
    [[nodiscard]] bool sendRaw(const std::vector<std::vector<uint8_t>> &frameBytes)
    {
        // copy every frame
        std::vector<zmq::message_t> frames;
        std::for_each(frameBytes.cbegin(),
                      frameBytes.cend(),
                      [&frames](const std::vector<uint8_t> &frameByte) {
                          frames.emplace_back(frameByte.data(), frameByte.size());
                      });
        return this->socket.send(frames, true) == Definitions::SocketStatusType::SENT;
    }

    /*
     * Send an envelope with a body and a data frame, the shape of a chunk.
     */
    [[nodiscard]] bool sendWithData(const uint16_t messageType,
                                    const std::vector<uint8_t> &body,
                                    const std::vector<uint8_t> &data)
    {
        // two frames
        const Envelope::Envelope envelope(messageType, 0, this->clock.getWallTime(), body);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        frames.emplace_back(data.data(), data.size());
        return this->socket.send(frames, true) == Definitions::SocketStatusType::SENT;
    }

    /*
     * Receive every waiting message into the inbox.
     */
    void receiveAll()
    {
        // read until nothing waits
        std::vector<zmq::message_t> frames;
        while (this->socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            ReceivedMessage receivedMessage;
            const zmq::message_t &first = frames.front();
            [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                = Envelope::readEnvelope(static_cast<const uint8_t *>(first.data()),
                                         first.size(),
                                         receivedMessage.envelope);
            if (frames.size() > static_cast<size_t>(1)) {
                const uint8_t *data = static_cast<const uint8_t *>(frames.at(1).data());
                receivedMessage.data.assign(data, data + frames.at(1).size());
            }
            this->inbox.push_back(receivedMessage);
        }
    }

    /*
     * Take the oldest message of a type out of the inbox.
     */
    [[nodiscard]] bool take(const uint16_t messageType, ReceivedMessage &receivedMessage)
    {
        // look for the type
        this->receiveAll();
        const std::deque<ReceivedMessage>::iterator iterator
            = std::find_if(this->inbox.begin(),
                           this->inbox.end(),
                           [messageType](const ReceivedMessage &inboxMessage) {
                               return inboxMessage.envelope.getMessageType() == messageType;
                           });
        if (iterator == this->inbox.end()) {
            return false;
        }

        // hand it over
        receivedMessage = *iterator;
        this->inbox.erase(iterator);
        return true;
    }

    /*
     * Get the number of messages of a type that wait in the inbox.
     */
    [[nodiscard]] size_t getCount(const uint16_t messageType)
    {
        // count after a receive
        this->receiveAll();
        return static_cast<size_t>(
            std::count_if(this->inbox.cbegin(),
                          this->inbox.cend(),
                          [messageType](const ReceivedMessage &inboxMessage) {
                              return inboxMessage.envelope.getMessageType() == messageType;
                          }));
    }

    /*
     * Close the socket.
     */
    void close()
    {
        // close it
        this->socket.close();
    }

private:
    const Clock::Clock &clock;         // reference for clock
    Socket::Socket socket;             // DEALER of the peer
    std::deque<ReceivedMessage> inbox; // messages that were received and not taken
    std::string clientName; // name in the submissions, empty for one that its routing id names
};

class MockQueueProbe final : public QueueProbeHandler::QueueProbeHandler
{
public:
    /*
     * Queue probe that reports the pipe of one worker as full and gives a number of rows to the statistics.
     */
    explicit MockQueueProbe(const std::string &fullWorkerName, const size_t rowCount)
        : fullWorkerName(fullWorkerName)
        , rowCount(rowCount)
    {}
    ~MockQueueProbe() final = default;

    // delete copy and move operators
    MockQueueProbe(const MockQueueProbe &other) = delete;
    MockQueueProbe &operator=(const MockQueueProbe &other) = delete;
    MockQueueProbe(MockQueueProbe &&other) noexcept = delete;
    MockQueueProbe &operator=(MockQueueProbe &&other) noexcept = delete;

public:
    [[nodiscard]] bool onWorkerSocketOpened([[maybe_unused]] Socket::Socket &workerSocket) final
    {
        return true;
    }
    void onWorkerSocketClosed() final {}
    void onQueueDepth([[maybe_unused]] const std::string &workerName,
                      [[maybe_unused]] const size_t queued) final
    {}
    [[nodiscard]] bool getWorkerWritable(
        const std::string &workerName, [[maybe_unused]] const std::vector<uint8_t> &routingId) final
    {
        return workerName != this->fullWorkerName;
    }
    void maintain([[maybe_unused]] const std::chrono::milliseconds currentTime) final {}
    [[nodiscard]] std::vector<ControlMessages::ControlStatistic> takeQueueStatistics() final
    {
        std::vector<ControlMessages::ControlStatistic> controlStatistics;
        for (size_t index = 0; index < this->rowCount; ++index) {
            controlStatistics.push_back({"queue.w-" + std::to_string(index) + ".inflight", 1});
        }
        return controlStatistics;
    }

private:
    const std::string fullWorkerName; // worker whose pipe is full
    const size_t rowCount;            // rows of every publication
};

class TestBroker
{
public:
    /*
     * Broker test fixture.
     */
    TestBroker()
        : mockClock(10000ms, 1700000000000ms)
        , context(nullptr)
        , brokerConfiguration()
        , broker(nullptr)
        , reactor(nullptr)
        , peers()
        , journalPath()
        , queueProbe(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize the configuration, inproc endpoints and the default strategy
        this->brokerConfiguration.brokerName = "broker-test";
        this->brokerConfiguration.clientEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-c");
        this->brokerConfiguration.workerEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-w");
        this->brokerConfiguration.statisticsEndpoint = TestSupport::getUniqueInprocEndpoint(
            "jobq-s");
        this->brokerConfiguration.selectionStrategyType
            = WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED;
    }
    ~TestBroker()
    {
        // close the peers before the broker and the broker before the context
        this->peers.clear();
        this->reactor.reset(nullptr);
        this->broker.reset(nullptr);
        this->context.reset(nullptr);

        // remove the journal files
        if (!this->journalPath.empty()) {
            [[maybe_unused]] const int journalResult = std::remove(this->journalPath.c_str());
            [[maybe_unused]] const int compactResult = std::remove(
                (this->journalPath + std::string(JobqSettings::JOURNAL_COMPACTION_SUFFIX)).c_str());
        }
    }

    // delete copy and move operators
    TestBroker(const TestBroker &other) = delete;
    TestBroker &operator=(const TestBroker &other) = delete;
    TestBroker(TestBroker &&other) noexcept = delete;
    TestBroker &operator=(TestBroker &&other) noexcept = delete;

protected:
    /*
     * Start a broker with the configuration of the fixture.
     */
    [[nodiscard]] bool startBroker()
    {
        // make the broker and its reactor
        this->broker.reset(
            new Broker::Broker(*this->context, this->mockClock, this->brokerConfiguration));
        this->broker->setQueueProbeHandler(this->queueProbe.get());
        this->reactor.reset(new Reactor::Reactor(*this->broker, this->mockClock));
        return this->broker->open(*this->reactor);
    }

    /*
     * Stop the broker and its reactor, the journal stays.
     */
    void stopBroker()
    {
        // close in reverse order
        this->reactor.reset(nullptr);
        this->broker->close();
        this->broker.reset(nullptr);

        // libzmq frees a closed inproc endpoint in its own time, the next start gets new endpoints
        this->brokerConfiguration.clientEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-c");
        this->brokerConfiguration.workerEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-w");
        this->brokerConfiguration.statisticsEndpoint = TestSupport::getUniqueInprocEndpoint(
            "jobq-s");
    }

    /*
     * Let the broker poll once and run its timers.
     */
    void pump()
    {
        // one poll without a wait
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = this->reactor->runOnce(0ms);
    }

    /*
     * Make a peer that is connected to the client endpoint or the worker endpoint.
     */
    [[nodiscard]] MockPeer &makePeer(
        const std::string &name,
        const bool worker,
        const int receiveHighWaterMark = Settings::RECEIVE_HIGH_WATER_MARK)
    {
        // open and connect
        this->peers.push_back(
            std::unique_ptr<MockPeer>(new MockPeer(*this->context, this->mockClock, name)));
        MockPeer &peer = *this->peers.back();
        const std::string endpoint = worker ? this->broker->getWorkerEndpoint()
                                            : this->broker->getClientEndpoint();
        REQUIRE(peer.open(endpoint, std::string(), name, receiveHighWaterMark));
        return peer;
    }

    /*
     * Make a client that sends no name with its own routing id, an empty one lets ZeroMQ generate a binary one.
     */
    [[nodiscard]] MockPeer &makeClientWithRoutingName(const std::string &name,
                                                      const std::string &routingName)
    {
        // open and connect
        this->peers.push_back(
            std::unique_ptr<MockPeer>(new MockPeer(*this->context, this->mockClock, name)));
        MockPeer &peer = *this->peers.back();
        REQUIRE(peer.open(this->broker->getClientEndpoint(), routingName, std::string()));
        return peer;
    }

    /*
     * Wait until a peer got a message of a type while the broker runs.
     */
    [[nodiscard]] bool waitMessage(MockPeer &peer,
                                   const JobqDefinitions::MessageType messageType,
                                   ReceivedMessage &receivedMessage)
    {
        // pump and look
        return TestSupport::waitFor([this, &peer, messageType, &receivedMessage]() {
            this->pump();
            return peer.take(JobqDefinitions::fromMessageType(messageType), receivedMessage);
        });
    }

    /*
     * Wait until a condition holds while the broker runs.
     */
    [[nodiscard]] bool waitCondition(const std::function<bool()> &condition)
    {
        // pump and check
        return TestSupport::waitFor([this, &condition]() {
            this->pump();
            return condition();
        });
    }

    /*
     * Send a SUBMIT of a client.
     */
    [[nodiscard]] bool submit(
        MockPeer &client,
        const uint64_t jobId,
        const std::string &service,
        const uint64_t requestId = 1,
        const JobqDefinitions::PriorityType priorityType = JobqDefinitions::PriorityType::NORMAL,
        const std::chrono::milliseconds deadline = std::chrono::milliseconds::zero(),
        const uint64_t traceId = 0,
        const std::vector<uint8_t> &payload = std::vector<uint8_t>(3, 7))
    {
        // build the request
        JobqMessages::JobHeader jobHeader;
        jobHeader.service = service;
        jobHeader.priorityType = priorityType;
        jobHeader.deadline = deadline;
        jobHeader.traceId = traceId;
        const JobqMessages::SubmitRequest submitRequest(jobId,
                                                        jobHeader,
                                                        payload,
                                                        client.getClientName());
        REQUIRE(submitRequest.getValid());
        return client.send(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::SUBMIT),
                           requestId,
                           submitRequest.getBytes());
    }

    /*
     * Send a READY of a worker.
     */
    [[nodiscard]] bool sendReady(
        MockPeer &worker,
        const std::string &workerName,
        const std::string &service,
        const uint32_t credit,
        const uint8_t protocolVersion = JobqDefinitions::JOBQ_PROTOCOL_VERSION)
    {
        // build the registration
        const JobqMessages::ReadyMessage readyMessage(protocolVersion, workerName, service, credit);
        REQUIRE(readyMessage.getValid());
        return worker.send(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::READY),
                           0,
                           readyMessage.getBytes());
    }

    /*
     * Send a SUBMIT with a deadline.
     */
    [[nodiscard]] bool submitWithDeadline(MockPeer &client,
                                          const uint64_t jobId,
                                          const std::string &service,
                                          const std::chrono::milliseconds deadline)
    {
        // normal priority and the first request
        return this
            ->submit(client, jobId, service, 1, JobqDefinitions::PriorityType::NORMAL, deadline);
    }

    /*
     * Send a SUBMIT with a payload and a request id.
     */
    [[nodiscard]] bool submitWithPayload(MockPeer &client,
                                         const uint64_t jobId,
                                         const std::string &service,
                                         const uint64_t requestId,
                                         const std::vector<uint8_t> &payload)
    {
        // normal priority, no deadline and no trace
        return this->submit(client,
                            jobId,
                            service,
                            requestId,
                            JobqDefinitions::PriorityType::NORMAL,
                            std::chrono::milliseconds::zero(),
                            0,
                            payload);
    }

    /*
     * Send a READY of the refused worker with a protocol version.
     */
    [[nodiscard]] bool sendReadyVersion(MockPeer &worker, const uint8_t protocolVersion)
    {
        // one service and one credit
        return this->sendReady(worker, "refused-worker", "checksum", 1, protocolVersion);
    }

    /*
     * Send a RESULT of a worker for a dispatch id.
     */
    [[nodiscard]] bool sendResult(
        MockPeer &worker,
        const uint64_t dispatchId,
        const uint32_t attempt,
        const JobqDefinitions::JobqStatusType jobqStatusType = JobqDefinitions::JobqStatusType::DONE,
        const std::vector<uint8_t> &payload = std::vector<uint8_t>(2, 9))
    {
        // build the result
        const JobqMessages::ResultMessage
            resultMessage(dispatchId, attempt, jobqStatusType, payload, 0, 0, 0);
        REQUIRE(resultMessage.getValid());
        return worker.send(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT),
                           0,
                           resultMessage.getBytes());
    }

    /*
     * Wait for a JOB and get its message.
     */
    [[nodiscard]] bool waitJob(MockPeer &worker, JobqMessages::JobMessage &jobMessage)
    {
        // wait for the envelope and decode its body
        ReceivedMessage receivedMessage;
        if (!this->waitMessage(worker, JobqDefinitions::MessageType::JOB, receivedMessage)) {
            return false;
        }
        jobMessage = JobqMessages::JobMessage(receivedMessage.envelope.getBody().data(),
                                              receivedMessage.envelope.getBody().size());
        return jobMessage.getValid();
    }

    /*
     * Wait until a client got the status of a refusal for a job.
     */
    [[nodiscard]] bool waitRejected(MockPeer &client,
                                    const uint64_t jobId,
                                    const JobqDefinitions::JobqStatusType jobqStatusType,
                                    uint64_t &limit)
    {
        // wait for the message and compare
        ReceivedMessage receivedMessage;
        if (!this->waitMessage(client, JobqDefinitions::MessageType::REJECTED, receivedMessage)) {
            return false;
        }
        const JobqMessages::RejectedResponse
            rejectedResponse(receivedMessage.envelope.getBody().data(),
                             receivedMessage.envelope.getBody().size());
        limit = rejectedResponse.getLimit();
        return rejectedResponse.getJobId() == jobId
               && rejectedResponse.getJobqStatusType() == jobqStatusType;
    }

    /*
     * Wait until a client got an ACCEPTED for a job and get the queued count.
     */
    [[nodiscard]] bool waitAccepted(MockPeer &client, const uint64_t jobId, uint64_t &queuedCount)
    {
        // wait for the message and compare
        ReceivedMessage receivedMessage;
        if (!this->waitMessage(client, JobqDefinitions::MessageType::ACCEPTED, receivedMessage)) {
            return false;
        }
        const JobqMessages::AcceptedResponse
            acceptedResponse(receivedMessage.envelope.getBody().data(),
                             receivedMessage.envelope.getBody().size());
        queuedCount = acceptedResponse.getQueuedCount();
        return acceptedResponse.getJobId() == jobId;
    }

    /*
     * Wait until a subscriber got a statistics message, the clock moves by the statistics period.
     */
    [[nodiscard]] bool waitStatistics(Socket::Socket &monitor,
                                      JobqMessages::StatisticsMessage &statisticsMessage)
    {
        // a publication arrives once the period passes
        return TestSupport::waitFor(
            this->mockClock,
            JobqSettings::STATISTICS_PERIOD_MSEC,
            [this, &monitor, &statisticsMessage]() {
                this->pump();
                std::vector<zmq::message_t> frames;
                if (monitor.receive(frames, true) != Definitions::SocketStatusType::RECEIVED) {
                    return false;
                }
                Envelope::Envelope envelope;
                if (Envelope::readEnvelope(static_cast<const uint8_t *>(frames.back().data()),
                                           frames.back().size(),
                                           envelope)
                    != Definitions::MessageStatusType::DECODED) {
                    return false;
                }
                statisticsMessage = JobqMessages::StatisticsMessage(envelope.getBody().data(),
                                                                    envelope.getBody().size());
                return statisticsMessage.getValid();
            });
    }

    /*
     * Wait until a client got a RESULT and get its message.
     */
    [[nodiscard]] bool waitResult(MockPeer &client, JobqMessages::ResultMessage &resultMessage)
    {
        // wait for the envelope and decode its body
        ReceivedMessage receivedMessage;
        if (!this->waitMessage(client, JobqDefinitions::MessageType::RESULT, receivedMessage)) {
            return false;
        }
        resultMessage = JobqMessages::ResultMessage(receivedMessage.envelope.getBody().data(),
                                                    receivedMessage.envelope.getBody().size());
        return resultMessage.getValid();
    }

    /*
     * Wait until a client got a FAILED and get its message.
     */
    [[nodiscard]] bool waitFailed(MockPeer &client, JobqMessages::FailedMessage &failedMessage)
    {
        // wait for the envelope and decode its body
        ReceivedMessage receivedMessage;
        if (!this->waitMessage(client, JobqDefinitions::MessageType::FAILED, receivedMessage)) {
            return false;
        }
        failedMessage = JobqMessages::FailedMessage(receivedMessage.envelope.getBody().data(),
                                                    receivedMessage.envelope.getBody().size());
        return failedMessage.getValid();
    }

    /*
     * Make a unique journal path in the working directory.
     */
    void setJournalPath()
    {
        // name the file after a counter
        static uint64_t journalCounter = 0;
        ++journalCounter;
        this->journalPath = "netcom_test_broker_" + std::to_string(journalCounter) + ".journal";
        [[maybe_unused]] const int removed = std::remove(this->journalPath.c_str());
        this->brokerConfiguration.journalPath = this->journalPath;
    }

protected:
    MockClock::MockClock mockClock;                  // clock of the broker and the peers
    std::unique_ptr<Context::Context> context;       // context of the sockets
    Broker::BrokerConfiguration brokerConfiguration; // configuration of the broker
    std::unique_ptr<Broker::Broker> broker;          // broker under test
    std::unique_ptr<Reactor::Reactor> reactor;       // reactor of the broker
    std::vector<std::unique_ptr<MockPeer>> peers;    // peers of the test
    std::string journalPath;                         // path of the journal of the test
    std::unique_ptr<MockQueueProbe> queueProbe;      // queue probe of the broker, null for none
};

} // namespace

TEST_CASE_METHOD(TestBroker, "Broker opens and closes its sockets", "[Broker][testOpenClose]")
{
    // open the broker
    REQUIRE(startBroker());
    REQUIRE_FALSE(broker->getClientEndpoint().empty());
    REQUIRE_FALSE(broker->getWorkerEndpoint().empty());
    REQUIRE_FALSE(broker->getStatisticsEndpoint().empty());
    REQUIRE(broker->getStateEndpoint().empty());
    REQUIRE(broker->getPairStateType() == JobqDefinitions::PairStateType::ACTIVE);
    REQUIRE_FALSE(broker->getFatal());
    REQUIRE_FALSE(broker->getDrained());

    // a second open is refused
    REQUIRE_FALSE(broker->open(*reactor));

    // close it and open the same endpoints again
    stopBroker();
    REQUIRE(startBroker());
}

TEST_CASE_METHOD(TestBroker, "Broker refuses a tap together with keys", "[Broker][testTapAndKeys]")
{
    // keys and a tap exclude each other
    brokerConfiguration.keyDirectory = ".";
    brokerConfiguration.tapEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-tap");
    REQUIRE_FALSE(startBroker());
    REQUIRE_FALSE(broker->getFatal());
}

TEST_CASE_METHOD(TestBroker,
                 "Broker refuses a configuration without endpoints",
                 "[Broker][testNoEndpoint]")
{
    // client endpoint missing
    brokerConfiguration.clientEndpoint.clear();
    REQUIRE_FALSE(startBroker());

    // worker endpoint missing
    brokerConfiguration.clientEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-c");
    brokerConfiguration.workerEndpoint.clear();
    REQUIRE_FALSE(startBroker());
}

TEST_CASE_METHOD(TestBroker, "Broker refuses a bound worker endpoint", "[Broker][testBindFailure]")
{
    // another broker holds the worker endpoint
    REQUIRE(startBroker());
    Broker::BrokerConfiguration otherConfiguration = brokerConfiguration;
    otherConfiguration.clientEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-c2");
    otherConfiguration.statisticsEndpoint.clear();
    Broker::Broker otherBroker(*context, mockClock, otherConfiguration);
    Reactor::Reactor otherReactor(otherBroker, mockClock);
    REQUIRE_FALSE(otherBroker.open(otherReactor));
}

TEST_CASE_METHOD(TestBroker,
                 "A job goes from the client through the broker to a worker and back",
                 "[Broker][testJobRoundTrip]")
{
    // start with a client and a worker
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-a", false);
    MockPeer &worker = makePeer("worker-a", true);
    REQUIRE(sendReady(worker, "worker-a", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));

    // the client submits a job and gets ACCEPTED with the request id of its submission
    REQUIRE(submit(client, 41, "checksum", 77));
    ReceivedMessage acceptedMessage;
    REQUIRE(waitMessage(client, JobqDefinitions::MessageType::ACCEPTED, acceptedMessage));
    REQUIRE(acceptedMessage.envelope.getRequestId() == static_cast<uint64_t>(77));
    const JobqMessages::AcceptedResponse acceptedResponse(acceptedMessage.envelope.getBody().data(),
                                                          acceptedMessage.envelope.getBody().size());
    REQUIRE(acceptedResponse.getJobId() == static_cast<uint64_t>(41));
    REQUIRE(acceptedResponse.getQueuedCount() == static_cast<uint64_t>(1));

    // the worker gets a JOB with a dispatch id of the broker and attempt 1
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    CAPTURE(jobMessage.getJobId());
    REQUIRE(jobMessage.getJobId() >= (static_cast<uint64_t>(mockClock.getWallTime().count()) << 20));
    REQUIRE_FALSE(jobMessage.getJobId() == static_cast<uint64_t>(41));
    REQUIRE(jobMessage.getJobHeader().attempt == static_cast<uint32_t>(1));
    REQUIRE(jobMessage.getJobHeader().service == "checksum");
    REQUIRE(jobMessage.getPayload() == std::vector<uint8_t>(3, 7));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::RUNNING) == static_cast<size_t>(1));

    // the result goes back with the job id of the client
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    REQUIRE(resultMessage.getJobId() == static_cast<uint64_t>(41));
    REQUIRE(resultMessage.getAttempt() == static_cast<uint32_t>(1));
    REQUIRE(resultMessage.getJobqStatusType() == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(resultMessage.getPayload() == std::vector<uint8_t>(2, 9));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::DONE) == static_cast<size_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::SUBMITTED) == static_cast<uint64_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::ACCEPTED) == static_cast<uint64_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::DISPATCHED) == static_cast<uint64_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::FINISHED) == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestBroker, "A job goes through the broker over TCP", "[Broker][testJobOverTcp]")
{
    // bind the sockets to wildcard ports of the loopback address
    brokerConfiguration.clientEndpoint = TestSupport::getWildcardEndpoint();
    brokerConfiguration.workerEndpoint = TestSupport::getWildcardEndpoint();
    brokerConfiguration.statisticsEndpoint = TestSupport::getWildcardEndpoint();
    REQUIRE(startBroker());
    REQUIRE(broker->getClientEndpoint().substr(0, 6) == "tcp://");

    // a client submits and a worker answers
    MockPeer &client = makePeer("tcp-client", false);
    MockPeer &worker = makePeer("tcp-worker", true);
    REQUIRE(sendReady(worker, "tcp-worker", "echo", 2));
    REQUIRE(submit(client, 1, "echo"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    REQUIRE(resultMessage.getJobId() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestBroker,
                 "A job waits in the queue until a worker joins",
                 "[Broker][testWorkerJoinsLate]")
{
    // submit before any worker exists
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-late", false);
    REQUIRE(submit(client, 5, "render"));
    uint64_t queuedCount = 0;
    REQUIRE(waitAccepted(client, 5, queuedCount));
    REQUIRE(queuedCount == static_cast<uint64_t>(1));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(1));

    // the worker joins and gets the job at once
    MockPeer &worker = makePeer("worker-late", true);
    REQUIRE(sendReady(worker, "worker-late", "render", 1));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::RUNNING) == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestBroker,
                 "Credit lets a worker hold several jobs and no more",
                 "[Broker][testWorkerCredit]")
{
    // a worker with credit 2 and three jobs
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-credit", false);
    MockPeer &worker = makePeer("worker-credit", true);
    REQUIRE(sendReady(worker, "worker-credit", "burn", 2));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));
    REQUIRE(submit(client, 1, "burn"));
    REQUIRE(submit(client, 2, "burn"));
    REQUIRE(submit(client, 3, "burn"));

    // two jobs run and one waits
    JobqMessages::JobMessage firstJob(nullptr, 0);
    JobqMessages::JobMessage secondJob(nullptr, 0);
    REQUIRE(waitJob(worker, firstJob));
    REQUIRE(waitJob(worker, secondJob));
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(1);
    }));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::RUNNING) == static_cast<size_t>(2));

    // a result gives the credit back and the third job runs
    REQUIRE(sendResult(worker, firstJob.getJobId(), 1));
    JobqMessages::JobMessage thirdJob(nullptr, 0);
    REQUIRE(waitJob(worker, thirdJob));
    REQUIRE_FALSE(thirdJob.getJobId() == firstJob.getJobId());
    REQUIRE_FALSE(thirdJob.getJobId() == secondJob.getJobId());
}

namespace {

/*
 * Strategy and the largest share of six jobs that one of three workers may get with it.
 */
struct StrategyCase
{
    WorkerSelector::SelectionStrategyType selectionStrategyType; // strategy under test
    size_t minimumShare;                                         // smallest share of a worker
    size_t maximumShare;                                         // largest share of a worker
};

} // namespace

TEST_CASE_METHOD(TestBroker, "Workers share jobs by their strategy", "[Broker][testStrategies]")
{
    // every strategy with the shares of six jobs over three workers with credit six
    static const std::vector<StrategyCase> strategyCases = {
        {WorkerSelector::SelectionStrategyType::ROUND_ROBIN, 2, 2},
        {WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED, 0, 6},
        {WorkerSelector::SelectionStrategyType::LEAST_LOADED, 2, 2},
        {WorkerSelector::SelectionStrategyType::POWER_OF_TWO_CHOICES, 0, 6},
        {WorkerSelector::SelectionStrategyType::STICKY_KEY, 0, 6},
    };
    std::for_each(
        strategyCases.cbegin(), strategyCases.cend(), [this](const StrategyCase &strategyCase) {
            // a fresh broker per strategy
            brokerConfiguration.clientEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-c");
            brokerConfiguration.workerEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-w");
            brokerConfiguration.selectionStrategyType = strategyCase.selectionStrategyType;
            brokerConfiguration.seed = 7;
            REQUIRE(startBroker());
            MockPeer &client = makePeer("strategy-client", false);
            std::vector<MockPeer *> workers;
            for (size_t index = 0; index < 3; ++index) {
                const std::string name = "strategy-worker-" + std::to_string(index);
                MockPeer &worker = makePeer(name, true);
                REQUIRE(sendReady(worker, name, "checksum", 6));
                workers.push_back(&worker);
            }
            REQUIRE(waitCondition(
                [this]() { return broker->getWorkerCount() == static_cast<size_t>(3); }));

            // six jobs, each worker counts what it got
            for (uint64_t jobId = 1; jobId <= 6; ++jobId) {
                REQUIRE(submit(client, jobId, "checksum"));
            }
            REQUIRE(waitCondition([this]() {
                return broker->getJobCount(JobqDefinitions::JobStateType::RUNNING)
                       == static_cast<size_t>(6);
            }));
            std::vector<size_t> shares;
            REQUIRE(waitCondition([&workers, &shares]() {
                shares.clear();
                std::for_each(workers.cbegin(), workers.cend(), [&shares](MockPeer *worker) {
                    shares.push_back(worker->getCount(
                        JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::JOB)));
                });
                return std::accumulate(shares.cbegin(), shares.cend(), static_cast<size_t>(0))
                       == static_cast<size_t>(6);
            }));
            REQUIRE(*std::min_element(shares.cbegin(), shares.cend()) >= strategyCase.minimumShare);
            REQUIRE(*std::max_element(shares.cbegin(), shares.cend()) <= strategyCase.maximumShare);
            CAPTURE(fromSelectionStrategyType(strategyCase.selectionStrategyType));

            // sticky keys keep one client on one worker
            if (strategyCase.selectionStrategyType
                == WorkerSelector::SelectionStrategyType::STICKY_KEY) {
                REQUIRE(*std::max_element(shares.cbegin(), shares.cend()) == static_cast<size_t>(6));
            }

            // stop for the next strategy
            peers.clear();
            stopBroker();
        });
}

TEST_CASE_METHOD(TestBroker,
                 "A worker whose pipe is full is passed over and the others get its jobs",
                 "[Broker][testFullWorker]")
{
    // every strategy that is free in its choice, a sticky key waits for its worker
    static const std::vector<WorkerSelector::SelectionStrategyType> selectionStrategyTypes = {
        WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
        WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED,
        WorkerSelector::SelectionStrategyType::LEAST_LOADED,
        WorkerSelector::SelectionStrategyType::POWER_OF_TWO_CHOICES,
    };
    queueProbe.reset(new MockQueueProbe("worker-full", 0));
    std::for_each(selectionStrategyTypes.cbegin(),
                  selectionStrategyTypes.cend(),
                  [this](const WorkerSelector::SelectionStrategyType selectionStrategyType) {
                      // a full worker and a free one with credit for every job
                      CAPTURE(fromSelectionStrategyType(selectionStrategyType));
                      brokerConfiguration.selectionStrategyType = selectionStrategyType;
                      REQUIRE(startBroker());
                      MockPeer &client = makePeer("client-full", false);
                      MockPeer &fullWorker = makePeer("worker-full", true);
                      MockPeer &freeWorker = makePeer("worker-free", true);
                      REQUIRE(sendReady(fullWorker, "worker-full", "checksum", 6));
                      REQUIRE(sendReady(freeWorker, "worker-free", "checksum", 6));
                      REQUIRE(waitCondition(
                          [this]() { return broker->getWorkerCount() == static_cast<size_t>(2); }));

                      // the free worker gets all of them
                      for (uint64_t jobId = 1; jobId <= 6; ++jobId) {
                          REQUIRE(submit(client, jobId, "checksum"));
                      }
                      REQUIRE(waitCondition([&freeWorker]() {
                          return freeWorker.getCount(JobqDefinitions::fromMessageType(
                                     JobqDefinitions::MessageType::JOB))
                                 == static_cast<size_t>(6);
                      }));
                      REQUIRE(fullWorker.getCount(JobqDefinitions::fromMessageType(
                                  JobqDefinitions::MessageType::JOB))
                              == static_cast<size_t>(0));

                      // stop for the next strategy
                      peers.clear();
                      stopBroker();
                  });
}

TEST_CASE_METHOD(TestBroker,
                 "The same seed gives the same shares with two choices",
                 "[Broker][testTwoChoicesSeed]")
{
    // run the same load twice with one seed
    std::vector<std::vector<size_t>> runs;
    for (size_t run = 0; run < 2; ++run) {
        brokerConfiguration.clientEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-c");
        brokerConfiguration.workerEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-w");
        brokerConfiguration.selectionStrategyType
            = WorkerSelector::SelectionStrategyType::POWER_OF_TWO_CHOICES;
        brokerConfiguration.seed = 99;
        REQUIRE(startBroker());
        MockPeer &client = makePeer("seed-client", false);
        std::vector<MockPeer *> workers;
        for (size_t index = 0; index < 3; ++index) {
            const std::string name = "seed-worker-" + std::to_string(index);
            MockPeer &worker = makePeer(name, true);
            REQUIRE(sendReady(worker, name, "checksum", 8));
            workers.push_back(&worker);
        }
        REQUIRE(
            waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(3); }));
        for (uint64_t jobId = 1; jobId <= 9; ++jobId) {
            REQUIRE(submit(client, jobId, "checksum"));
        }
        REQUIRE(waitCondition([this]() {
            return broker->getJobCount(JobqDefinitions::JobStateType::RUNNING)
                   == static_cast<size_t>(9);
        }));
        std::vector<size_t> shares;
        REQUIRE(waitCondition([&workers, &shares]() {
            shares.clear();
            std::for_each(workers.cbegin(), workers.cend(), [&shares](MockPeer *worker) {
                shares.push_back(worker->getCount(
                    JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::JOB)));
            });
            return std::accumulate(shares.cbegin(), shares.cend(), static_cast<size_t>(0))
                   == static_cast<size_t>(9);
        }));
        runs.push_back(shares);
        peers.clear();
        stopBroker();
    }
    REQUIRE(runs.at(0) == runs.at(1));
}

TEST_CASE_METHOD(TestBroker,
                 "High priority jobs go first and low ones still run",
                 "[Broker][testPriorities]")
{
    // one worker with credit 1 stays busy with the first job while the others queue up
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-priority", false);
    MockPeer &worker = makePeer("worker-priority", true);
    REQUIRE(sendReady(worker, "worker-priority", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));
    REQUIRE(submit(client, 1, "checksum", 1, JobqDefinitions::PriorityType::NORMAL));
    JobqMessages::JobMessage firstJob(nullptr, 0);
    REQUIRE(waitJob(worker, firstJob));
    for (uint64_t jobId = 2; jobId <= 9; ++jobId) {
        REQUIRE(submit(client, jobId, "checksum", 1, JobqDefinitions::PriorityType::HIGH));
    }
    for (uint64_t jobId = 10; jobId <= 13; ++jobId) {
        REQUIRE(submit(client, jobId, "checksum", 1, JobqDefinitions::PriorityType::LOW));
    }
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED)
               == static_cast<size_t>(12);
    }));

    // answer every job and note the order in which the jobs of the client come back to the worker
    std::vector<uint64_t> order;
    uint64_t dispatchId = firstJob.getJobId();
    for (size_t round = 0; round < 12; ++round) {
        REQUIRE(sendResult(worker, dispatchId, 1));
        JobqMessages::JobMessage nextJob(nullptr, 0);
        REQUIRE(waitJob(worker, nextJob));
        order.push_back(
            nextJob.getJobHeader().priorityType == JobqDefinitions::PriorityType::HIGH ? 3 : 1);
        dispatchId = nextJob.getJobId();
    }

    // the first four picks are high, a low job runs before the last high one
    REQUIRE(std::count(order.cbegin(), order.cbegin() + 4, 3) == 4);
    const std::vector<uint64_t>::const_iterator firstLow = std::find(order.cbegin(),
                                                                     order.cend(),
                                                                     1);
    REQUIRE_FALSE(firstLow == order.cend());
    const std::vector<uint64_t>::const_reverse_iterator lastHigh = std::find(order.crbegin(),
                                                                             order.crend(),
                                                                             3);
    REQUIRE(std::distance(order.cbegin(), firstLow)
            < std::distance(order.cbegin(), lastHigh.base()) - 1);
}

TEST_CASE_METHOD(TestBroker, "Clients take turns in a lane", "[Broker][testFairness]")
{
    // one worker, a client with many jobs and a client with two
    REQUIRE(startBroker());
    MockPeer &busyClient = makePeer("client-busy", false);
    MockPeer &smallClient = makePeer("client-small", false);
    MockPeer &worker = makePeer("worker-fair", true);
    REQUIRE(sendReady(worker, "worker-fair", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));
    for (uint64_t jobId = 1; jobId <= 6; ++jobId) {
        REQUIRE(submit(busyClient, jobId, "checksum"));
    }
    REQUIRE(submit(smallClient, 1, "checksum"));
    REQUIRE(submit(smallClient, 2, "checksum"));
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(7);
    }));

    // the small client has both jobs among the first five dispatches
    std::vector<uint64_t> dispatchOrder;
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    for (size_t index = 0; index < 5; ++index) {
        dispatchOrder.push_back(jobMessage.getJobId());
        REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
        if (index < 4) {
            REQUIRE(waitJob(worker, jobMessage));
        }
    }
    size_t smallResults = 0;
    ReceivedMessage receivedMessage;
    REQUIRE(waitCondition([&smallClient]() {
        return smallClient.getCount(
                   JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT))
               == static_cast<size_t>(2);
    }));
    while (smallClient.take(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT),
                            receivedMessage)) {
        ++smallResults;
    }
    REQUIRE(smallResults == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestBroker, "The same job id of two clients is two jobs", "[Broker][testSameJobId]")
{
    // two clients choose the job id 1
    REQUIRE(startBroker());
    MockPeer &firstClient = makePeer("client-one", false);
    MockPeer &secondClient = makePeer("client-two", false);
    MockPeer &worker = makePeer("worker-same", true);
    REQUIRE(sendReady(worker, "worker-same", "echo", 2));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));
    REQUIRE(submit(firstClient, 1, "echo"));
    REQUIRE(submit(secondClient, 1, "echo"));
    JobqMessages::JobMessage firstJob(nullptr, 0);
    JobqMessages::JobMessage secondJob(nullptr, 0);
    REQUIRE(waitJob(worker, firstJob));
    REQUIRE(waitJob(worker, secondJob));
    REQUIRE_FALSE(firstJob.getJobId() == secondJob.getJobId());

    // each client gets its own result and no other
    REQUIRE(sendResult(worker,
                       secondJob.getJobId(),
                       1,
                       JobqDefinitions::JobqStatusType::DONE,
                       std::vector<uint8_t>(1, 2)));
    REQUIRE(sendResult(worker,
                       firstJob.getJobId(),
                       1,
                       JobqDefinitions::JobqStatusType::DONE,
                       std::vector<uint8_t>(1, 1)));
    JobqMessages::ResultMessage firstResult(nullptr, 0);
    JobqMessages::ResultMessage secondResult(nullptr, 0);
    REQUIRE(waitResult(firstClient, firstResult));
    REQUIRE(waitResult(secondClient, secondResult));
    REQUIRE(firstResult.getPayload() == std::vector<uint8_t>(1, 1));
    REQUIRE(secondResult.getPayload() == std::vector<uint8_t>(1, 2));
    REQUIRE(
        firstClient.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT))
        == static_cast<size_t>(0));
    REQUIRE(secondClient.getCount(
                JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT))
            == static_cast<size_t>(0));
}

TEST_CASE_METHOD(
    TestBroker,
    "A client that names itself on a new connection gets its result there, past a stuck old one",
    "[Broker][testClientMoves]")
{
    // the old connection of the client submits a job and then reads nothing, a queue of one message
    REQUIRE(startBroker());
    MockPeer &worker = makePeer("worker-moves", true);
    REQUIRE(sendReady(worker, "worker-moves", "checksum", 1));
    MockPeer &stuck = makePeer("client-moves", false, 1);
    REQUIRE(submit(stuck, 1, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));

    // the answers to its heartbeats fill the queue to the old connection
    const ControlMessages::HeartbeatMessage heartbeatMessage("client-moves", 1);
    const size_t maximumRequestCount = 4 * static_cast<size_t>(Settings::SEND_HIGH_WATER_MARK);
    size_t requestCount = 0;
    while (broker->getCount(BrokerStatistics::CounterType::UNROUTABLE) == static_cast<uint64_t>(0)
           && requestCount < maximumRequestCount) {
        ++requestCount;
        REQUIRE(stuck.send(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                           requestCount,
                           heartbeatMessage.getBytes()));
        pump();
    }
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::UNROUTABLE) >= static_cast<uint64_t>(1));

    // the client submits the job again on a new connection under its name, the broker knows the job
    MockPeer &fresh = makePeer("client-moves", false);
    REQUIRE(submit(fresh, 1, "checksum", 2));
    uint64_t queuedCount = 0;
    REQUIRE(waitAccepted(fresh, 1, queuedCount));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::DUPLICATED) == static_cast<uint64_t>(1));

    // the result goes to the new connection, the old one reads its full queue again and holds no result
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(fresh, resultMessage));
    REQUIRE(resultMessage.getJobId() == static_cast<uint64_t>(1));
    REQUIRE(stuck.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT))
            == static_cast<size_t>(0));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::DONE) == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestBroker,
                 "A binary routing id is a hex identity that survives a restart",
                 "[Broker][testBinaryIdentity]")
{
    // a client with a binary routing id and a client with a routing id of ZeroMQ submit one job each
    setJournalPath();
    REQUIRE(startBroker());
    const std::string binaryRoutingName = std::string(1, '\0') + "\x80\xFF#A";
    MockPeer &binaryClient = makeClientWithRoutingName("client-binary", binaryRoutingName);
    MockPeer &generatedClient = makeClientWithRoutingName("client-generated", "");
    REQUIRE(submit(binaryClient, 1, "checksum"));
    REQUIRE(submit(generatedClient, 1, "checksum"));
    uint64_t queuedCount = 0;
    REQUIRE(waitAccepted(binaryClient, 1, queuedCount));
    REQUIRE(waitAccepted(generatedClient, 1, queuedCount));

    // the journal brings both jobs back under their identities
    peers.clear();
    stopBroker();
    REQUIRE(startBroker());
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::RECOVERED) == static_cast<uint64_t>(2));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(2));

    // the binary client asks for its job again and the broker knows the job
    MockPeer &returnedClient = makeClientWithRoutingName("client-binary-again", binaryRoutingName);
    REQUIRE(submit(returnedClient, 1, "checksum", 2));
    REQUIRE(waitAccepted(returnedClient, 1, queuedCount));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::DUPLICATED) == static_cast<uint64_t>(1));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(2));

    // a worker runs both jobs and the result of the binary client reaches it
    MockPeer &worker = makePeer("worker-binary", true);
    REQUIRE(sendReady(worker, "worker-binary", "checksum", 2));
    JobqMessages::JobMessage firstJob(nullptr, 0);
    JobqMessages::JobMessage secondJob(nullptr, 0);
    REQUIRE(waitJob(worker, firstJob));
    REQUIRE(waitJob(worker, secondJob));
    REQUIRE(sendResult(worker, firstJob.getJobId(), 1));
    REQUIRE(sendResult(worker, secondJob.getJobId(), 1));

    // check the result
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(returnedClient, resultMessage));
    REQUIRE(resultMessage.getJobId() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestBroker,
                 "A routing id whose identity does not fit a peer name is dropped",
                 "[Broker][testIdentitySize]")
{
    // binary ids of 15 and 16 bytes, printable ids of 32 and 33 bytes
    REQUIRE(startBroker());
    MockPeer &fittingBinary = makeClientWithRoutingName("client-fitting-binary",
                                                        std::string(15, '\x01'));
    MockPeer &longBinary = makeClientWithRoutingName("client-long-binary", std::string(16, '\x01'));
    MockPeer &fittingText = makeClientWithRoutingName("client-fitting-text", std::string(32, 'p'));
    MockPeer &longText = makeClientWithRoutingName("client-long-text", std::string(33, 'q'));
    REQUIRE(submit(longBinary, 1, "checksum"));
    REQUIRE(submit(longText, 1, "checksum"));
    REQUIRE(submit(fittingBinary, 1, "checksum"));
    REQUIRE(submit(fittingText, 1, "checksum"));

    // the fitting ones are accepted, a binary id of 15 bytes is a hash mark and 30 hex digits
    uint64_t queuedCount = 0;
    REQUIRE(waitAccepted(fittingBinary, 1, queuedCount));
    REQUIRE(waitAccepted(fittingText, 1, queuedCount));

    // the long ones are dropped and counted without an answer
    REQUIRE(waitCondition([this]() {
        return broker->getCount(BrokerStatistics::CounterType::MALFORMED)
               == static_cast<uint64_t>(2);
    }));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(2));
    REQUIRE(longBinary.getCount(
                JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::ACCEPTED))
            == static_cast<size_t>(0));
    REQUIRE(
        longText.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::ACCEPTED))
        == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestBroker,
                 "A client gets its burst, a refill and at most its unfinished jobs",
                 "[Broker][testQuota]")
{
    // a client without a worker sends a full burst and one job more
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-quota", false);
    uint64_t jobId = 0;
    for (size_t index = 0; index < JobqSettings::CLIENT_BURST_COUNT; ++index) {
        ++jobId;
        REQUIRE(submit(client, jobId, "checksum"));
    }
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED)
               == JobqSettings::CLIENT_BURST_COUNT;
    }));
    ++jobId;
    REQUIRE(submit(client, jobId, "checksum", 2));

    // the job more is refused with the burst as its limit
    uint64_t limit = 0;
    REQUIRE(waitRejected(client, jobId, JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED, limit));
    REQUIRE(limit == static_cast<uint64_t>(JobqSettings::CLIENT_BURST_COUNT));

    // one refill period later the same job is taken
    mockClock.advanceTime(JobqSettings::CLIENT_REFILL_PERIOD_MSEC);
    REQUIRE(submit(client, jobId, "checksum", 3));
    REQUIRE(waitCondition([this, jobId]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == jobId;
    }));

    // full buckets bring the client to its cap of unfinished jobs
    while (jobId < JobqSettings::MAXIMUM_CLIENT_QUEUED_JOB_COUNT) {
        mockClock.advanceTime(JobqSettings::CLIENT_REFILL_PERIOD_MSEC
                              * JobqSettings::CLIENT_BURST_COUNT);
        for (size_t index = 0; index < JobqSettings::CLIENT_BURST_COUNT
                               && jobId < JobqSettings::MAXIMUM_CLIENT_QUEUED_JOB_COUNT;
             ++index) {
            ++jobId;
            REQUIRE(submit(client, jobId, "checksum"));
        }
        REQUIRE(waitCondition([this, jobId]() {
            return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == jobId;
        }));
    }

    // a job above the cap is refused with the cap as its limit although the bucket has room
    mockClock.advanceTime(JobqSettings::CLIENT_REFILL_PERIOD_MSEC
                          * JobqSettings::CLIENT_BURST_COUNT);
    ++jobId;
    REQUIRE(submit(client, jobId, "checksum", 4));
    REQUIRE(waitRejected(client, jobId, JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED, limit));
    REQUIRE(limit == static_cast<uint64_t>(JobqSettings::MAXIMUM_CLIENT_QUEUED_JOB_COUNT));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED)
            == JobqSettings::MAXIMUM_CLIENT_QUEUED_JOB_COUNT);
}

TEST_CASE_METHOD(TestBroker,
                 "A duplicate submission is answered from the state of the job",
                 "[Broker][testDuplicates]")
{
    // submit a job and the same job again while it is queued
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-dup", false);
    REQUIRE(submit(client, 9, "checksum", 1));
    uint64_t queuedCount = 0;
    REQUIRE(waitAccepted(client, 9, queuedCount));
    REQUIRE(submit(client, 9, "checksum", 2));
    ReceivedMessage acceptedMessage;
    REQUIRE(waitMessage(client, JobqDefinitions::MessageType::ACCEPTED, acceptedMessage));
    REQUIRE(acceptedMessage.envelope.getRequestId() == static_cast<uint64_t>(2));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::DUPLICATED) == static_cast<uint64_t>(1));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::ACCEPTED) == static_cast<uint64_t>(1));

    // the job runs and finishes, then a duplicate gets the retained result
    MockPeer &worker = makePeer("worker-dup", true);
    REQUIRE(sendReady(worker, "worker-dup", "checksum", 1));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    REQUIRE(submit(client, 9, "checksum", 3));
    REQUIRE(waitMessage(client, JobqDefinitions::MessageType::ACCEPTED, acceptedMessage));
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    REQUIRE(submit(client, 9, "checksum", 4));
    ReceivedMessage resultAgain;
    REQUIRE(waitMessage(client, JobqDefinitions::MessageType::RESULT, resultAgain));
    REQUIRE(resultAgain.envelope.getRequestId() == static_cast<uint64_t>(4));
    const JobqMessages::ResultMessage repeatedResult(resultAgain.envelope.getBody().data(),
                                                     resultAgain.envelope.getBody().size());
    REQUIRE(repeatedResult.getJobId() == static_cast<uint64_t>(9));
    REQUIRE(repeatedResult.getPayload() == resultMessage.getPayload());
    REQUIRE(worker.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::JOB))
            == static_cast<size_t>(0));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::DUPLICATED) == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestBroker,
                 "A failed job answers a duplicate with FAILED",
                 "[Broker][testDuplicateOfFailed]")
{
    // the worker reports a failure
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-fail", false);
    MockPeer &worker = makePeer("worker-fail", true);
    REQUIRE(sendReady(worker, "worker-fail", "checksum", 1));
    REQUIRE(submit(client, 3, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    REQUIRE(sendResult(worker,
                       jobMessage.getJobId(),
                       1,
                       JobqDefinitions::JobqStatusType::WORKER_FAILED));
    JobqMessages::FailedMessage failedMessage(nullptr, 0);
    REQUIRE(waitFailed(client, failedMessage));
    REQUIRE(failedMessage.getJobId() == static_cast<uint64_t>(3));
    REQUIRE(failedMessage.getJobqStatusType() == JobqDefinitions::JobqStatusType::WORKER_FAILED);
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::FAILED) == static_cast<size_t>(1));

    // the duplicate gets FAILED again
    REQUIRE(submit(client, 3, "checksum", 5));
    ReceivedMessage failedAgain;
    REQUIRE(waitMessage(client, JobqDefinitions::MessageType::FAILED, failedAgain));
    REQUIRE(failedAgain.envelope.getRequestId() == static_cast<uint64_t>(5));
}

TEST_CASE_METHOD(TestBroker,
                 "A late result finishes a job that went back to the queue",
                 "[Broker][testLateResult]")
{
    // a worker takes a job and goes silent
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-late-result", false);
    MockPeer &worker = makePeer("worker-silent", true);
    REQUIRE(sendReady(worker, "worker-silent", "checksum", 1));
    REQUIRE(submit(client, 8, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));

    // the broker expires the worker, the job is queued again
    mockClock.advanceTime(JobqSettings::WORKER_EXPIRY_TIMEOUT_MSEC);
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(0); }));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(1));

    // its late result finishes the job and takes it out of the queue
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    REQUIRE(resultMessage.getJobId() == static_cast<uint64_t>(8));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(0));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::DONE) == static_cast<size_t>(1));

    // the worker is told to register again
    ReceivedMessage disconnectMessage;
    REQUIRE(waitMessage(worker, JobqDefinitions::MessageType::DISCONNECT, disconnectMessage));
    const JobqMessages::DisconnectMessage disconnect(disconnectMessage.envelope.getBody().data(),
                                                     disconnectMessage.envelope.getBody().size());
    REQUIRE(disconnect.getJobqStatusType() == JobqDefinitions::JobqStatusType::UNKNOWN_WORKER);

    // a second late result of the same job is dropped
    const uint64_t malformedBefore = broker->getCount(BrokerStatistics::CounterType::MALFORMED);
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    REQUIRE(waitCondition([this]() {
        return broker->getCount(BrokerStatistics::CounterType::FINISHED)
               == static_cast<uint64_t>(1);
    }));
    REQUIRE(client.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT))
            == static_cast<size_t>(0));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::MALFORMED) == malformedBefore);
}

TEST_CASE_METHOD(TestBroker,
                 "A result with an unknown dispatch id is dropped and counted",
                 "[Broker][testUnknownDispatchId]")
{
    // a worker answers a job that the broker never gave
    REQUIRE(startBroker());
    MockPeer &worker = makePeer("worker-unknown", true);
    REQUIRE(sendReady(worker, "worker-unknown", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));
    REQUIRE(sendResult(worker, 12345, 1));
    REQUIRE(waitCondition([this]() {
        return broker->getCount(BrokerStatistics::CounterType::MALFORMED)
               == static_cast<uint64_t>(1);
    }));
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestBroker, "A full queue refuses with QUEUE_FULL", "[Broker][testQueueFull]")
{
    // fill the queue of a service without a worker with the jobs of eleven clients
    REQUIRE(startBroker());
    std::vector<MockPeer *> clients;
    for (size_t index = 0; index < 11; ++index) {
        clients.push_back(&makePeer("full-client-" + std::to_string(index), false));
    }
    uint64_t jobId = 0;
    for (size_t round = 0; round < 5; ++round) {
        // one burst of the bucket per client and round, then the bucket refills
        for (size_t index = 0; index < 10; ++index) {
            for (size_t burst = 0; burst < JobqSettings::CLIENT_BURST_COUNT; ++burst) {
                ++jobId;
                REQUIRE(TestSupport::waitFor([this, &clients, index, jobId]() {
                    pump();
                    return submit(*clients.at(index), jobId, "bulk");
                }));
            }
        }
        REQUIRE(waitCondition([this, round]() {
            return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED)
                   == (round + 1) * 10 * JobqSettings::CLIENT_BURST_COUNT;
        }));
        mockClock.advanceTime(JobqSettings::CLIENT_REFILL_PERIOD_MSEC
                              * JobqSettings::CLIENT_BURST_COUNT);
    }
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED)
            == JobqSettings::MAXIMUM_QUEUED_JOB_COUNT);

    // the next job of another client is refused with the bound as its limit
    REQUIRE(submit(*clients.at(10), 1, "bulk", 9));
    uint64_t limit = 0;
    REQUIRE(waitRejected(*clients.at(10), 1, JobqDefinitions::JobqStatusType::QUEUE_FULL, limit));
    REQUIRE(limit == JobqSettings::MAXIMUM_QUEUED_JOB_COUNT);
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED)
            == JobqSettings::MAXIMUM_QUEUED_JOB_COUNT);
}

TEST_CASE_METHOD(TestBroker, "A broker serves at most 64 services", "[Broker][testTooManyServices]")
{
    // 64 services with one job each
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-services", false);
    for (uint64_t index = 1; index <= JobqSettings::MAXIMUM_SERVICE_COUNT; ++index) {
        REQUIRE(submit(client, index, "service-" + std::to_string(index)));
    }
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED)
               == JobqSettings::MAXIMUM_SERVICE_COUNT;
    }));

    // the 65th is refused
    REQUIRE(submit(client, 100, "service-extra"));
    uint64_t limit = 0;
    REQUIRE(waitRejected(client, 100, JobqDefinitions::JobqStatusType::TOO_MANY_SERVICES, limit));
    REQUIRE(limit == JobqSettings::MAXIMUM_SERVICE_COUNT);
    REQUIRE(broker->getServiceStatistics().size() == JobqSettings::MAXIMUM_SERVICE_COUNT);

    // a worker of a new service is refused too
    MockPeer &worker = makePeer("worker-extra", true);
    REQUIRE(sendReady(worker, "worker-extra", "service-extra", 1));
    ReceivedMessage disconnectMessage;
    REQUIRE(waitMessage(worker, JobqDefinitions::MessageType::DISCONNECT, disconnectMessage));
    const JobqMessages::DisconnectMessage disconnect(disconnectMessage.envelope.getBody().data(),
                                                     disconnectMessage.envelope.getBody().size());
    REQUIRE(disconnect.getJobqStatusType() == JobqDefinitions::JobqStatusType::TOO_MANY_SERVICES);
}

TEST_CASE_METHOD(TestBroker,
                 "A submission is refused for a bad header and a passed deadline",
                 "[Broker][testRefusals]")
{
    // an empty service name and a name above the maximum do not decode, the answer is an error
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-refuse", false);
    REQUIRE(submit(client, 1, ""));
    REQUIRE(submit(client, 2, std::string(JobqSettings::MAXIMUM_SERVICE_NAME_SIZE + 1, 'x')));
    REQUIRE(TestSupport::waitFor([this, &client]() {
        pump();
        return client.getCount(
                   Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE))
               == static_cast<size_t>(2);
    }));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::MALFORMED) == static_cast<uint64_t>(2));
    uint64_t limit = 0;

    // an unknown name of the mmi namespace is an invalid header
    REQUIRE(submit(client, 3, "mmi.unknown"));
    REQUIRE(waitRejected(client, 3, JobqDefinitions::JobqStatusType::INVALID_HEADER, limit));

    // a deadline in the past is refused and nothing is queued
    REQUIRE(submitWithDeadline(client, 4, "checksum", mockClock.getWallTime() - 1ms));
    REQUIRE(waitRejected(client, 4, JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED, limit));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(0));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::REJECTED) == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestBroker,
                 "The deadline of a job is converted once and expires queued and running jobs",
                 "[Broker][testDeadlines]")
{
    // a job without a worker and a job on a worker, both with deadlines
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-deadline", false);
    MockPeer &worker = makePeer("worker-deadline", true);
    REQUIRE(submitWithDeadline(client, 1, "idle", mockClock.getWallTime() + 1000ms));
    REQUIRE(sendReady(worker, "worker-deadline", "busy", 1));
    REQUIRE(submitWithDeadline(client, 2, "busy", mockClock.getWallTime() + 2000ms));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(1));

    // the clock passes the first deadline, the queued job fails
    mockClock.advanceTime(1000ms);
    JobqMessages::FailedMessage failedMessage(nullptr, 0);
    REQUIRE(waitFailed(client, failedMessage));
    REQUIRE(failedMessage.getJobId() == static_cast<uint64_t>(1));
    REQUIRE(failedMessage.getJobqStatusType() == JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED);

    // the clock passes the second deadline, the running job fails
    mockClock.advanceTime(1000ms);
    REQUIRE(waitFailed(client, failedMessage));
    REQUIRE(failedMessage.getJobId() == static_cast<uint64_t>(2));
    REQUIRE(failedMessage.getJobqStatusType() == JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED);
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::EXPIRED_JOBS)
            == static_cast<uint64_t>(2));

    // the later result of the worker is dropped and its credit is back
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    REQUIRE(submit(client, 3, "busy"));
    JobqMessages::JobMessage nextJob(nullptr, 0);
    REQUIRE(waitJob(worker, nextJob));
    REQUIRE(client.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT))
            == static_cast<size_t>(0));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::FAILED) == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestBroker,
                 "The broker answers mmi.service with 200 and 404",
                 "[Broker][testMmiService]")
{
    // one service has a worker
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-mmi", false);
    MockPeer &worker = makePeer("worker-mmi", true);
    REQUIRE(sendReady(worker, "worker-mmi", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));

    // the served service is found with the request id of the submission
    const std::vector<uint8_t> served = {'c', 'h', 'e', 'c', 'k', 's', 'u', 'm'};
    REQUIRE(
        submit(client, 1, "mmi.service", 31, JobqDefinitions::PriorityType::NORMAL, 0ms, 0, served));
    ReceivedMessage receivedMessage;
    REQUIRE(waitMessage(client, JobqDefinitions::MessageType::RESULT, receivedMessage));
    REQUIRE(receivedMessage.envelope.getRequestId() == static_cast<uint64_t>(31));
    const JobqMessages::ResultMessage found(receivedMessage.envelope.getBody().data(),
                                            receivedMessage.envelope.getBody().size());
    REQUIRE(std::string(found.getPayload().cbegin(), found.getPayload().cend()) == "200");

    // another service is not found
    const std::vector<uint8_t> unknown = {'n', 'o', 'p', 'e'};
    REQUIRE(
        submit(client, 2, "mmi.service", 32, JobqDefinitions::PriorityType::NORMAL, 0ms, 0, unknown));
    REQUIRE(waitMessage(client, JobqDefinitions::MessageType::RESULT, receivedMessage));
    const JobqMessages::ResultMessage notFound(receivedMessage.envelope.getBody().data(),
                                               receivedMessage.envelope.getBody().size());
    REQUIRE(std::string(notFound.getPayload().cbegin(), notFound.getPayload().cend()) == "404");
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestBroker,
                 "A drain without a journal fails the queued jobs and lets running ones finish",
                 "[Broker][testDrain]")
{
    // one job runs and one waits
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-drain", false);
    MockPeer &worker = makePeer("worker-drain", true);
    REQUIRE(sendReady(worker, "worker-drain", "checksum", 1));
    REQUIRE(submit(client, 1, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    REQUIRE(submit(client, 2, "checksum"));
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(1);
    }));

    // the drain fails the queued job with DRAINING and refuses new jobs
    broker->startDrain();
    JobqMessages::FailedMessage failedMessage(nullptr, 0);
    REQUIRE(waitFailed(client, failedMessage));
    REQUIRE(failedMessage.getJobId() == static_cast<uint64_t>(2));
    REQUIRE(failedMessage.getJobqStatusType() == JobqDefinitions::JobqStatusType::DRAINING);
    REQUIRE(submit(client, 3, "checksum"));
    uint64_t limit = 0;
    REQUIRE(waitRejected(client, 3, JobqDefinitions::JobqStatusType::DRAINING, limit));
    REQUIRE_FALSE(broker->getDrained());

    // the running job finishes and the broker is drained
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    REQUIRE(waitCondition([this]() { return broker->getDrained(); }));
}

TEST_CASE_METHOD(TestBroker,
                 "A drain ends at the drain timeout while a job still runs",
                 "[Broker][testDrainTimeout]")
{
    // a job runs and its worker never answers
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-drain-timeout", false);
    MockPeer &worker = makePeer("worker-drain-timeout", true);
    REQUIRE(sendReady(worker, "worker-drain-timeout", "checksum", 1));
    REQUIRE(submit(client, 1, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    broker->startDrain();
    pump();
    REQUIRE_FALSE(broker->getDrained());

    // the timeout passes
    mockClock.advanceTime(JobqSettings::DRAIN_TIMEOUT_MSEC);
    REQUIRE(broker->getDrained());
}

TEST_CASE_METHOD(TestBroker,
                 "A drain with a journal keeps the queued jobs for the next start",
                 "[Broker][testDrainWithJournal]")
{
    // two jobs queue up, no worker exists
    setJournalPath();
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-drain-journal", false);
    REQUIRE(submit(client, 1, "checksum"));
    REQUIRE(submit(client, 2, "checksum"));
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(2);
    }));

    // the drain keeps them and is done at once
    broker->startDrain();
    pump();
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(2));
    REQUIRE(broker->getDrained());
    REQUIRE(client.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::FAILED))
            == static_cast<size_t>(0));

    // the next start recovers both
    peers.clear();
    stopBroker();
    REQUIRE(startBroker());
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::RECOVERED) == static_cast<uint64_t>(2));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestBroker, "A restarted broker replays its journal", "[Broker][testRestartReplay]")
{
    // three jobs are accepted, one of them runs and one finishes
    setJournalPath();
    REQUIRE(startBroker());
    MockPeer &client = makePeer("replay-client", false);
    MockPeer &worker = makePeer("replay-worker", true);
    REQUIRE(submit(client, 1, "checksum"));
    REQUIRE(submit(client, 2, "checksum"));
    REQUIRE(submit(client, 3, "checksum"));
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(3);
    }));
    REQUIRE(sendReady(worker, "replay-worker", "checksum", 1));
    JobqMessages::JobMessage firstJob(nullptr, 0);
    REQUIRE(waitJob(worker, firstJob));
    REQUIRE(sendResult(worker, firstJob.getJobId(), 1));
    JobqMessages::JobMessage secondJob(nullptr, 0);
    REQUIRE(waitJob(worker, secondJob));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));

    // the broker stops with one job running and one queued
    peers.clear();
    stopBroker();
    mockClock.advanceTime(1000ms);
    REQUIRE(startBroker());

    // the unfinished jobs are queued again, the second one with its attempt
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::RECOVERED) == static_cast<uint64_t>(2));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(2));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::RUNNING) == static_cast<size_t>(0));

    // a worker gets the recovered jobs, the one that ran before has attempt 2
    MockPeer &newWorker = makePeer("replay-worker-2", true);
    REQUIRE(sendReady(newWorker, "replay-worker-2", "checksum", 2));
    JobqMessages::JobMessage recoveredFirst(nullptr, 0);
    JobqMessages::JobMessage recoveredSecond(nullptr, 0);
    REQUIRE(waitJob(newWorker, recoveredFirst));
    REQUIRE(waitJob(newWorker, recoveredSecond));
    const uint32_t attemptSum = recoveredFirst.getJobHeader().attempt
                                + recoveredSecond.getJobHeader().attempt;
    REQUIRE(attemptSum == static_cast<uint32_t>(3));
    REQUIRE(recoveredFirst.getJobId() > firstJob.getJobId());
}

TEST_CASE_METHOD(TestBroker,
                 "A recovered job with its attempts used is dead-lettered",
                 "[Broker][testRecoverDeadLetter]")
{
    // a job runs three times and the broker stops each time
    setJournalPath();
    for (size_t run = 0; run < JobqSettings::MAXIMUM_ATTEMPT_COUNT; ++run) {
        REQUIRE(startBroker());
        MockPeer &worker = makePeer("poison-worker-" + std::to_string(run), true);
        if (run == 0) {
            MockPeer &client = makePeer("poison-client", false);
            REQUIRE(submit(client, 1, "poison"));
            REQUIRE(waitCondition([this]() {
                return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED)
                       == static_cast<size_t>(1);
            }));
        }
        REQUIRE(sendReady(worker, "poison-worker-" + std::to_string(run), "poison", 1));
        JobqMessages::JobMessage jobMessage(nullptr, 0);
        REQUIRE(waitJob(worker, jobMessage));
        REQUIRE(jobMessage.getJobHeader().attempt == run + 1);
        peers.clear();
        stopBroker();
    }

    // the next start finds no attempt left
    REQUIRE(startBroker());
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::RECOVERED) == static_cast<uint64_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::DEAD_LETTERED)
            == static_cast<uint64_t>(1));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::DEAD_LETTERED)
            == static_cast<size_t>(1));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(0));

    // and the dead letter is listed by the operator service
    MockPeer &operatorClient = makePeer("poison-operator", false);
    const std::vector<uint8_t> subject = {'p', 'o', 'i', 's', 'o', 'n'};
    REQUIRE(submitWithPayload(operatorClient, 1, "mmi.deadletters", 4, subject));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(operatorClient, resultMessage));
    const JobqMessages::DeadLetterList deadLetterList(resultMessage.getPayload().data(),
                                                      resultMessage.getPayload().size());
    REQUIRE(deadLetterList.getValid());
    REQUIRE(deadLetterList.getDeadLetters().size() == static_cast<size_t>(1));
    REQUIRE(deadLetterList.getDeadLetters().front().jobId == static_cast<uint64_t>(1));
    REQUIRE(deadLetterList.getDeadLetters().front().attemptCount
            == JobqSettings::MAXIMUM_ATTEMPT_COUNT);
}

TEST_CASE_METHOD(TestBroker,
                 "Batch mode holds ACCEPTED until the journal flush",
                 "[Broker][testBatchFlush]")
{
    // flush per batch
    setJournalPath();
    brokerConfiguration.flushEveryRecord = false;
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-batch", false);
    REQUIRE(submit(client, 1, "checksum"));
    REQUIRE(submit(client, 2, "checksum"));

    // the jobs are queued but nothing is accepted before the flush period passes
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(2);
    }));
    pump();
    REQUIRE(client.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::ACCEPTED))
            == static_cast<size_t>(0));

    // the period passes and both responses go out
    mockClock.advanceTime(JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC);
    pump();
    REQUIRE(waitCondition([&client]() {
        return client.getCount(
                   JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::ACCEPTED))
               == static_cast<size_t>(2);
    }));
}

TEST_CASE_METHOD(TestBroker,
                 "Batch mode holds the ACCEPTED of a repeated SUBMIT until the journal flush",
                 "[Broker][testBatchFlushRepeat]")
{
    // flush per batch
    setJournalPath();
    brokerConfiguration.flushEveryRecord = false;
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-repeat", false);
    REQUIRE(submit(client, 1, "checksum"));
    REQUIRE(submit(client, 1, "checksum"));

    // the repeat is counted but nothing is accepted before the flush period passes
    REQUIRE(waitCondition([this]() {
        return broker->getCount(BrokerStatistics::CounterType::DUPLICATED)
               == static_cast<uint64_t>(1);
    }));
    pump();
    REQUIRE(client.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::ACCEPTED))
            == static_cast<size_t>(0));

    // the period passes and both responses go out
    mockClock.advanceTime(JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC);
    pump();
    REQUIRE(waitCondition([&client]() {
        return client.getCount(
                   JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::ACCEPTED))
               == static_cast<size_t>(2);
    }));
}

TEST_CASE_METHOD(TestBroker,
                 "Recovered jobs keep the order of their client",
                 "[Broker][testRecoverOrder]")
{
    // four jobs are accepted and none runs
    setJournalPath();
    REQUIRE(startBroker());
    MockPeer &client = makePeer("order-client", false);
    static constexpr uint64_t jobCount = 4;
    for (uint64_t jobId = 1; jobId <= jobCount; ++jobId) {
        const std::vector<uint8_t> payload(1, static_cast<uint8_t>(jobId));
        REQUIRE(submitWithPayload(client, jobId, "checksum", jobId, payload));
    }
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == jobCount;
    }));

    // the broker stops and starts on its journal
    peers.clear();
    stopBroker();
    REQUIRE(startBroker());
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::RECOVERED) == jobCount);

    // a worker of credit one gets the jobs in the order of their submission
    MockPeer &worker = makePeer("order-worker", true);
    REQUIRE(sendReady(worker, "order-worker", "checksum", 1));
    for (uint64_t jobId = 1; jobId <= jobCount; ++jobId) {
        CAPTURE(jobId);
        JobqMessages::JobMessage jobMessage(nullptr, 0);
        REQUIRE(waitJob(worker, jobMessage));
        REQUIRE(jobMessage.getPayload() == std::vector<uint8_t>(1, static_cast<uint8_t>(jobId)));
        REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    }
}

TEST_CASE_METHOD(TestBroker,
                 "Results that did not reach their client go out at its next message",
                 "[Broker][testHeldResults]")
{
    // a job for a worker and a job with a deadline are accepted, then the broker stops
    setJournalPath();
    REQUIRE(startBroker());
    MockPeer &client = makePeer("held-client", false);
    REQUIRE(submit(client, 1, "checksum", 1));
    uint64_t queuedCount = 0;
    REQUIRE(waitAccepted(client, 1, queuedCount));
    REQUIRE(submitWithDeadline(client, 2, "unserved", mockClock.getWallTime() + 5000ms));
    REQUIRE(waitAccepted(client, 2, queuedCount));
    peers.clear();
    stopBroker();

    // the restarted broker ends both jobs before the client is back, nothing can reach it
    REQUIRE(startBroker());
    MockPeer &worker = makePeer("held-worker", true);
    REQUIRE(sendReady(worker, "held-worker", "checksum", 1));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::DONE) == static_cast<size_t>(1);
    }));
    mockClock.advanceTime(6000ms);
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::FAILED) == static_cast<size_t>(1);
    }));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::UNROUTABLE) == static_cast<uint64_t>(2));

    // the client comes back with a heartbeat and gets the result and the failure
    MockPeer &returnedClient = makePeer("held-client", false);
    const uint16_t heartbeatType = Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT);
    const ControlMessages::HeartbeatMessage heartbeatMessage("held-client", 1);
    REQUIRE(returnedClient.send(heartbeatType, 7, heartbeatMessage.getBytes()));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(returnedClient, resultMessage));
    REQUIRE(resultMessage.getJobId() == static_cast<uint64_t>(1));
    REQUIRE(resultMessage.getPayload() == std::vector<uint8_t>(2, 9));
    JobqMessages::FailedMessage failedMessage(nullptr, 0);
    REQUIRE(waitFailed(returnedClient, failedMessage));
    REQUIRE(failedMessage.getJobId() == static_cast<uint64_t>(2));
    REQUIRE(failedMessage.getJobqStatusType() == JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED);

    // the next message brings no second copy
    REQUIRE(returnedClient.send(heartbeatType, 8, heartbeatMessage.getBytes()));
    REQUIRE(waitCondition([&returnedClient, heartbeatType]() {
        return returnedClient.getCount(heartbeatType) == static_cast<size_t>(2);
    }));
    const uint16_t resultType = JobqDefinitions::fromMessageType(
        JobqDefinitions::MessageType::RESULT);
    const uint16_t failedType = JobqDefinitions::fromMessageType(
        JobqDefinitions::MessageType::FAILED);
    REQUIRE(returnedClient.getCount(resultType) == static_cast<size_t>(0));
    REQUIRE(returnedClient.getCount(failedType) == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestBroker,
                 "Deadlines at the ends of the time range neither overflow nor expire early",
                 "[Broker][testDeadlineRange]")
{
    // a deadline at the start of the time range passed long ago
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-range", false);
    REQUIRE(submitWithDeadline(client, 1, "checksum", std::chrono::milliseconds::min() + 1000ms));
    uint64_t limit = 0;
    REQUIRE(waitRejected(client, 1, JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED, limit));

    // a deadline at the end of the time range is accepted and does not pass in a year
    REQUIRE(submitWithDeadline(client, 2, "checksum", std::chrono::milliseconds::max()));
    uint64_t queuedCount = 0;
    REQUIRE(waitAccepted(client, 2, queuedCount));
    mockClock.advanceTime(std::chrono::hours(365 * 24));
    pump();
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::EXPIRED_JOBS)
            == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestBroker, "Malformed frames never stop the broker", "[Broker][testMalformed]")
{
    // a client and a worker send garbage of every kind
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-garbage", false);
    MockPeer &worker = makePeer("worker-garbage", true);
    REQUIRE(sendReady(worker, "worker-garbage", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));
    const std::vector<std::vector<std::vector<uint8_t>>> garbage = {
        {{0xC1, 0xFF, 0x00}},
        {{}},
        {{1, 2, 3}, {4, 5, 6}},
        std::vector<std::vector<uint8_t>>(Settings::MaximumFrameCount - 1,
                                          std::vector<uint8_t>(1, 1)),
    };
    std::for_each(garbage.cbegin(),
                  garbage.cend(),
                  [&client, &worker](const std::vector<std::vector<uint8_t>> &frameBytes) {
                      REQUIRE(client.sendRaw(frameBytes));
                      REQUIRE(worker.sendRaw(frameBytes));
                  });

    // a valid envelope with an unknown type and a SUBMIT with a garbage body
    REQUIRE(client.send(0x0777, 5, std::vector<uint8_t>(2, 1)));
    REQUIRE(worker.send(0x0777, 5, std::vector<uint8_t>(2, 1)));
    REQUIRE(client.send(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::SUBMIT),
                        6,
                        std::vector<uint8_t>(5, 0xC1)));
    REQUIRE(worker.send(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT),
                        6,
                        std::vector<uint8_t>(5, 0xC1)));
    REQUIRE(worker.send(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::READY),
                        6,
                        std::vector<uint8_t>(5, 0xC1)));
    REQUIRE(waitCondition([this]() {
        return broker->getCount(BrokerStatistics::CounterType::MALFORMED)
               >= static_cast<uint64_t>(10);
    }));

    // the broker still serves a job
    REQUIRE(submit(client, 1, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    REQUIRE_FALSE(broker->getFatal());
}

TEST_CASE_METHOD(TestBroker,
                 "A chunk and its credit pass the broker with the right job ids",
                 "[Broker][testChunkAndCredit]")
{
    // a job runs on a worker
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-chunk", false);
    MockPeer &worker = makePeer("worker-chunk", true);
    REQUIRE(sendReady(worker, "worker-chunk", "render", 1));
    REQUIRE(submit(client, 12, "render"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));

    // the chunk reaches the client with its job id and its data
    const JobqMessages::ChunkMessage chunkMessage(jobMessage.getJobId(), 1, 0, 2);
    const std::vector<uint8_t> data(1000, 0x5A);
    REQUIRE(
        worker.sendWithData(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CHUNK),
                            chunkMessage.getBytes(),
                            data));
    ReceivedMessage receivedMessage;
    REQUIRE(waitMessage(client, JobqDefinitions::MessageType::CHUNK, receivedMessage));
    const JobqMessages::ChunkMessage received(receivedMessage.envelope.getBody().data(),
                                              receivedMessage.envelope.getBody().size());
    REQUIRE(received.getJobId() == static_cast<uint64_t>(12));
    REQUIRE(received.getChunkIndex() == static_cast<uint64_t>(0));
    REQUIRE(received.getChunkCount() == static_cast<uint64_t>(2));
    REQUIRE(receivedMessage.data == data);

    // a chunk of another attempt is dropped
    const JobqMessages::ChunkMessage staleChunk(jobMessage.getJobId(), 2, 1, 2);
    REQUIRE(
        worker.sendWithData(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CHUNK),
                            staleChunk.getBytes(),
                            data));

    // the credit of the client reaches the worker with the dispatch id
    const JobqMessages::CreditMessage creditMessage(12, 1, 4);
    REQUIRE(client.send(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CREDIT),
                        0,
                        creditMessage.getBytes()));
    REQUIRE(waitMessage(worker, JobqDefinitions::MessageType::CREDIT, receivedMessage));
    const JobqMessages::CreditMessage forwardedCredit(receivedMessage.envelope.getBody().data(),
                                                      receivedMessage.envelope.getBody().size());
    REQUIRE(forwardedCredit.getJobId() == jobMessage.getJobId());
    REQUIRE(forwardedCredit.getAttempt() == static_cast<uint32_t>(1));
    REQUIRE(forwardedCredit.getCredit() == static_cast<uint32_t>(4));

    // a credit of the wrong attempt is dropped, and so is a credit for an unknown job
    const JobqMessages::CreditMessage wrongAttempt(12, 2, 4);
    REQUIRE(client.send(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CREDIT),
                        0,
                        wrongAttempt.getBytes()));
    const JobqMessages::CreditMessage unknownJob(99, 1, 4);
    REQUIRE(client.send(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CREDIT),
                        0,
                        unknownJob.getBytes()));
    REQUIRE(waitCondition([&client]() {
        return client.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CHUNK))
               == static_cast<size_t>(0);
    }));
    pump();
    REQUIRE(worker.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CREDIT))
            == static_cast<size_t>(0));
    REQUIRE(client.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CHUNK))
            == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestBroker,
                 "A result for a client that left is counted and kept for its return",
                 "[Broker][testUnroutable]")
{
    // the client submits several jobs and leaves before the results
    REQUIRE(startBroker());
    MockPeer &worker = makePeer("worker-gone", true);
    REQUIRE(sendReady(worker, "worker-gone", "checksum", 30));
    MockPeer &client = makePeer("client-gone", false);
    static constexpr uint64_t jobCount = 30;
    for (uint64_t jobId = 1; jobId <= jobCount; ++jobId) {
        REQUIRE(submit(client, jobId, "checksum"));
    }
    std::vector<uint64_t> dispatchIds;
    for (uint64_t index = 0; index < jobCount; ++index) {
        JobqMessages::JobMessage jobMessage(nullptr, 0);
        REQUIRE(waitJob(worker, jobMessage));
        dispatchIds.push_back(jobMessage.getJobId());
    }
    client.close();

    // libzmq drops the pipe of the client in its own time, a result every tenth check until one is unroutable
    static constexpr size_t checkCount = 10;
    size_t resultCount = 0;
    size_t checkIndex = 0;
    REQUIRE(waitCondition([this, &worker, &dispatchIds, &resultCount, &checkIndex]() {
        ++checkIndex;
        if (checkIndex % checkCount == 0 && resultCount < dispatchIds.size()) {
            REQUIRE(sendResult(worker, dispatchIds.at(resultCount), 1));
            ++resultCount;
        }
        return broker->getCount(BrokerStatistics::CounterType::UNROUTABLE)
               >= static_cast<uint64_t>(1);
    }));
    REQUIRE(waitCondition([this, &resultCount]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::DONE) == resultCount;
    }));

    // the same client identity comes back and asks for the first job again
    const uint64_t unroutableCount = broker->getCount(BrokerStatistics::CounterType::UNROUTABLE);
    MockPeer &returned = makePeer("client-gone", false);
    REQUIRE(submit(returned, 1, "checksum", 8));

    // the held results arrive without a request id, the answer to the submission with its own
    std::vector<ReceivedMessage> results;
    REQUIRE(waitCondition([&returned, &results, unroutableCount]() {
        ReceivedMessage receivedMessage;
        if (returned.take(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT),
                          receivedMessage)) {
            results.push_back(receivedMessage);
        }
        return results.size() == unroutableCount + 1;
    }));
    const size_t answerCount = static_cast<size_t>(
        std::count_if(results.cbegin(), results.cend(), [](const ReceivedMessage &result) {
            return result.envelope.getRequestId() == static_cast<uint64_t>(8);
        }));
    REQUIRE(answerCount == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestBroker,
                 "The statistics feed carries the counters and the rows of the services",
                 "[Broker][testStatisticsFeed]")
{
    // a monitor subscribes to the statistics
    REQUIRE(startBroker());
    Socket::Socket monitor(*context, Definitions::SocketType::SUB, "monitor");
    REQUIRE(monitor.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(monitor.connect(broker->getStatisticsEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(monitor.subscribe(std::string(JobqDefinitions::STATISTICS_TOPIC))
            == Definitions::SocketStatusType::OPENED);

    // a job waits in a service
    MockPeer &client = makePeer("client-stat", false);
    REQUIRE(submit(client, 1, "checksum"));
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(1);
    }));

    // a publication arrives once the period passes
    JobqMessages::StatisticsMessage statisticsMessage(nullptr, 0);
    REQUIRE(waitStatistics(monitor, statisticsMessage));
    REQUIRE(statisticsMessage.getBrokerName() == "broker-test");
    REQUIRE(statisticsMessage.getPairStateType() == JobqDefinitions::PairStateType::ACTIVE);
    REQUIRE_FALSE(statisticsMessage.getDraining());
    REQUIRE(statisticsMessage.getServiceStatistics().size() == static_cast<size_t>(1));
    REQUIRE(statisticsMessage.getServiceStatistics().front().service == "checksum");
    REQUIRE(statisticsMessage.getServiceStatistics().front().queuedCount
            == static_cast<uint64_t>(1));
    REQUIRE(statisticsMessage.getControlStatistics().size() >= static_cast<size_t>(15));
    monitor.close();
}

TEST_CASE_METHOD(
    TestBroker,
    "The statistics feed carries the rows of a queue probe when they fit into a message",
    "[Broker][testQueueStatistics]")
{
    // one row fits, also with the small limits, thousands of rows do not and the counters go out alone
    static const std::vector<size_t> rowCounts = {1, 5000};
    std::for_each(rowCounts.cbegin(), rowCounts.cend(), [this](const size_t rowCount) {
        queueProbe.reset(new MockQueueProbe(std::string(), rowCount));
        REQUIRE(startBroker());
        Socket::Socket monitor(*context, Definitions::SocketType::SUB, "monitor");
        REQUIRE(monitor.open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(monitor.connect(broker->getStatisticsEndpoint())
                == Definitions::SocketStatusType::CONNECTED);
        REQUIRE(monitor.subscribe(std::string(JobqDefinitions::STATISTICS_TOPIC))
                == Definitions::SocketStatusType::OPENED);
        JobqMessages::StatisticsMessage statisticsMessage(nullptr, 0);
        REQUIRE(waitStatistics(monitor, statisticsMessage));

        // count the rows of the probe among the counters
        const std::vector<ControlMessages::ControlStatistic> controlStatistics
            = statisticsMessage.getControlStatistics();
        const size_t queueRowCount = static_cast<size_t>(
            std::count_if(controlStatistics.cbegin(),
                          controlStatistics.cend(),
                          [](const ControlMessages::ControlStatistic &controlStatistic) {
                              return controlStatistic.name
                                         .rfind(QueueProbeHandler::QUEUE_STATISTIC_PREFIX, 0)
                                     == static_cast<size_t>(0);
                          }));
        REQUIRE(queueRowCount == (rowCount == 1 ? rowCount : static_cast<size_t>(0)));
        REQUIRE(controlStatistics.size() - queueRowCount >= static_cast<size_t>(15));
        monitor.close();
        stopBroker();
    });
}

TEST_CASE_METHOD(TestBroker,
                 "Trace events go out only for traced jobs and never carry a payload",
                 "[Broker][testTrace]")
{
    // a monitor subscribes to the trace topic
    REQUIRE(startBroker());
    Socket::Socket monitor(*context, Definitions::SocketType::SUB, "monitor-trace");
    REQUIRE(monitor.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(monitor.connect(broker->getStatisticsEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(monitor.subscribe(std::string(JobqDefinitions::TRACE_TOPIC))
            == Definitions::SocketStatusType::OPENED);
    MockPeer &client = makePeer("client-trace", false);
    MockPeer &worker = makePeer("worker-trace", true);
    REQUIRE(sendReady(worker, "worker-trace", "checksum", 2));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));

    // wait until the subscription is in place with a traced probe job
    std::set<JobqDefinitions::JobEventType> events;
    uint64_t probeId = 100;
    REQUIRE(TestSupport::waitFor([this, &client, &worker, &monitor, &events, &probeId]() {
        pump();
        ++probeId;
        REQUIRE(
            submit(client, probeId, "checksum", 1, JobqDefinitions::PriorityType::NORMAL, 0ms, 55));
        JobqMessages::JobMessage jobMessage(nullptr, 0);
        REQUIRE(waitJob(worker, jobMessage));
        REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
        std::vector<zmq::message_t> frames;
        while (monitor.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            Envelope::Envelope envelope;
            if (Envelope::readEnvelope(static_cast<const uint8_t *>(frames.back().data()),
                                       frames.back().size(),
                                       envelope)
                != Definitions::MessageStatusType::DECODED) {
                continue;
            }
            const JobqMessages::TraceMessage traceMessage(envelope.getBody().data(),
                                                          envelope.getBody().size());
            if (traceMessage.getValid()) {
                events.insert(traceMessage.getJobEventType());
            }
        }
        return events.count(JobqDefinitions::JobEventType::DELIVERED) == static_cast<size_t>(1);
    }));
    REQUIRE(events.count(JobqDefinitions::JobEventType::SUBMITTED) == static_cast<size_t>(1));
    REQUIRE(events.count(JobqDefinitions::JobEventType::QUEUED) == static_cast<size_t>(1));
    REQUIRE(events.count(JobqDefinitions::JobEventType::DISPATCHED) == static_cast<size_t>(1));
    REQUIRE(events.count(JobqDefinitions::JobEventType::FINISHED) == static_cast<size_t>(1));

    // an untraced job publishes nothing, a traced sentinel behind it shows that the feed is complete
    REQUIRE(submit(client, 1, "checksum"));
    JobqMessages::JobMessage untracedJob(nullptr, 0);
    REQUIRE(waitJob(worker, untracedJob));
    REQUIRE(sendResult(worker, untracedJob.getJobId(), 1));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    REQUIRE(submit(client, 900, "checksum", 1, JobqDefinitions::PriorityType::NORMAL, 0ms, 56));
    JobqMessages::JobMessage sentinelJob(nullptr, 0);
    REQUIRE(waitJob(worker, sentinelJob));
    REQUIRE(sendResult(worker, sentinelJob.getJobId(), 1));
    std::set<uint64_t> tracedJobIds;
    REQUIRE(waitCondition([&monitor, &tracedJobIds]() {
        std::vector<zmq::message_t> frames;
        while (monitor.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            Envelope::Envelope envelope;
            if (Envelope::readEnvelope(static_cast<const uint8_t *>(frames.back().data()),
                                       frames.back().size(),
                                       envelope)
                != Definitions::MessageStatusType::DECODED) {
                continue;
            }
            const JobqMessages::TraceMessage traceMessage(envelope.getBody().data(),
                                                          envelope.getBody().size());
            if (traceMessage.getValid()) {
                tracedJobIds.insert(traceMessage.getJobId());
            }
        }
        return tracedJobIds.count(900) == static_cast<size_t>(1);
    }));
    REQUIRE(tracedJobIds.count(1) == static_cast<size_t>(0));
    monitor.close();
}

TEST_CASE_METHOD(TestBroker,
                 "A broker behind a tap routes by the identity of the client",
                 "[Broker][testTap]")
{
    // the tap is a DEALER that the client ROUTER of the broker connects to
    Socket::Socket tap(*context, Definitions::SocketType::DEALER, "tap");
    const std::string tapEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-tap");
    REQUIRE(tap.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(tap.bind(tapEndpoint) == Definitions::SocketStatusType::BOUND);
    brokerConfiguration.tapEndpoint = tapEndpoint;
    REQUIRE(startBroker());
    REQUIRE(broker->getClientEndpoint() == tapEndpoint);
    MockPeer &worker = makePeer("worker-tap", true);
    REQUIRE(sendReady(worker, "worker-tap", "checksum", 1));

    // the tap passes the identity of a client in front of the envelope
    const Envelope::Envelope envelope(JobqDefinitions::fromMessageType(
                                          JobqDefinitions::MessageType::SUBMIT),
                                      3,
                                      mockClock.getWallTime(),
                                      JobqMessages::SubmitRequest(
                                          7,
                                          []() {
                                              JobqMessages::JobHeader jobHeader;
                                              jobHeader.service = "checksum";
                                              return jobHeader;
                                          }(),
                                          std::vector<uint8_t>(2, 2),
                                          "")
                                          .getBytes());
    std::vector<zmq::message_t> frames;
    frames.emplace_back("tap-client", 10);
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    REQUIRE(tap.send(frames, true) == Definitions::SocketStatusType::SENT);

    // the worker gets the job and answers it
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));

    // the tap receives ACCEPTED and RESULT behind the identity of the client
    std::vector<uint16_t> types;
    REQUIRE(TestSupport::waitFor([this, &tap, &types]() {
        pump();
        std::vector<zmq::message_t> received;
        while (tap.receive(received, true) == Definitions::SocketStatusType::RECEIVED) {
            REQUIRE(received.size() == static_cast<size_t>(2));
            REQUIRE(received.front().size() == static_cast<size_t>(10));
            Envelope::Envelope receivedEnvelope;
            REQUIRE(Envelope::readEnvelope(static_cast<const uint8_t *>(received.back().data()),
                                           received.back().size(),
                                           receivedEnvelope)
                    == Definitions::MessageStatusType::DECODED);
            types.push_back(receivedEnvelope.getMessageType());
        }
        return types.size() == static_cast<size_t>(2);
    }));
    REQUIRE(types.front()
            == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::ACCEPTED));
    REQUIRE(types.back() == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT));
    tap.close();
}

TEST_CASE_METHOD(TestBroker,
                 "Broker stops when a compaction leaves no open journal",
                 "[Broker][testCompactionStops]")
{
    // the broker starts with a journal that is long enough for a compaction
    setJournalPath();
    BrokerJournal::BrokerJournal brokerJournal(mockClock, journalPath, false);
    BrokerJournal::JournalReplay journalReplay;
    REQUIRE(brokerJournal.open(journalReplay));
    JobTable::JobKey jobKey;
    jobKey.clientName = "client-gone";
    jobKey.jobId = 1;
    bool appended = true;
    for (size_t index = 0; index < JobqSettings::JOURNAL_COMPACTION_RECORD_COUNT; ++index) {
        appended = appended
                   && brokerJournal.appendFinished(jobKey, JobqDefinitions::JobqStatusType::DONE);
    }
    REQUIRE(appended);
    brokerJournal.close();
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-late", false);

    // a directory with an entry takes the place of the journal, no file can move over it or open there
    if (std::remove(journalPath.c_str()) != 0) {
        SKIP("this system does not remove an open file");
    }
    const std::string entryPath = journalPath + "/entry";
    const bool blocked = std::system(("mkdir -p " + entryPath).c_str()) == 0;
    mockClock.advanceTime(JobqSettings::STATISTICS_PERIOD_MSEC);
    pump();
    const bool fatal = broker->getFatal();
    const bool cleared = std::remove(entryPath.c_str()) == 0
                         && std::remove(journalPath.c_str()) == 0;
    REQUIRE(blocked);
    REQUIRE(cleared);
    REQUIRE(fatal);

    // a job without a record is never answered
    REQUIRE(submit(client, 1, "checksum"));
    pump();
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(0));
    REQUIRE(client.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::ACCEPTED))
            == static_cast<size_t>(0));
}
