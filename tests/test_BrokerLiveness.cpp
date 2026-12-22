#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.hpp>

#include "../apps/jobq/include/Broker.h"
#include "../apps/jobq/include/JobqDefinitions.h"
#include "../apps/jobq/include/JobqMessages.h"
#include "../apps/jobq/include/JobqSettings.h"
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
     * Open the DEALER with the routing id of libzmq and connect it, the name goes into every submission.
     */
    [[nodiscard]] bool open(const std::string &endpoint,
                            const std::string &name,
                            const int receiveHighWaterMark)
    {
        // open and connect
        this->clientName = name;
        SocketOptions::SocketOptions socketOptions;
        socketOptions.receiveHighWaterMark = receiveHighWaterMark;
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

class TestBrokerLiveness
{
public:
    /*
     * Broker liveness test fixture.
     */
    TestBrokerLiveness()
        : mockClock(10000ms, 1700000000000ms)
        , context(nullptr)
        , brokerConfiguration()
        , broker(nullptr)
        , reactor(nullptr)
        , peers()
        , journalPath()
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
    ~TestBrokerLiveness()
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
    TestBrokerLiveness(const TestBrokerLiveness &other) = delete;
    TestBrokerLiveness &operator=(const TestBrokerLiveness &other) = delete;
    TestBrokerLiveness(TestBrokerLiveness &&other) noexcept = delete;
    TestBrokerLiveness &operator=(TestBrokerLiveness &&other) noexcept = delete;

protected:
    /*
     * Start a broker with the configuration of the fixture.
     */
    [[nodiscard]] bool startBroker()
    {
        // make the broker and its reactor
        this->broker.reset(
            new Broker::Broker(*this->context, this->mockClock, this->brokerConfiguration));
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
        REQUIRE(peer.open(endpoint, name, receiveHighWaterMark));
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
        this->journalPath = "netcom_test_broker_liveness_" + std::to_string(journalCounter)
                            + ".journal";
        [[maybe_unused]] const int removed = std::remove(this->journalPath.c_str());
        this->brokerConfiguration.journalPath = this->journalPath;
    }

    /*
     * Let time pass and run the timers of the broker.
     */
    void advance(const std::chrono::milliseconds duration)
    {
        // move the clock and poll once
        this->mockClock.advanceTime(duration);
        this->pump();
    }

    /*
     * Wait until a peer got a message of any type while the broker runs.
     */
    [[nodiscard]] bool waitType(MockPeer &peer,
                                const uint16_t messageType,
                                ReceivedMessage &receivedMessage)
    {
        // pump and look
        return TestSupport::waitFor([this, &peer, messageType, &receivedMessage]() {
            this->pump();
            return peer.take(messageType, receivedMessage);
        });
    }

    /*
     * Wait until a worker got a DISCONNECT and get its status.
     */
    [[nodiscard]] bool waitDisconnect(MockPeer &worker,
                                      JobqDefinitions::JobqStatusType &jobqStatusType)
    {
        // wait for the envelope and decode its body
        ReceivedMessage receivedMessage;
        if (!this->waitMessage(worker, JobqDefinitions::MessageType::DISCONNECT, receivedMessage)) {
            return false;
        }
        const JobqMessages::DisconnectMessage
            disconnectMessage(receivedMessage.envelope.getBody().data(),
                              receivedMessage.envelope.getBody().size());
        jobqStatusType = disconnectMessage.getJobqStatusType();
        return disconnectMessage.getValid();
    }

    /*
     * Get the value of a named statistic of the control endpoint, zero when it is missing.
     */
    [[nodiscard]] uint64_t getControlValue(const std::string &name) const
    {
        // look through the list
        const std::vector<ControlMessages::ControlStatistic> controlStatistics
            = this->broker->getControlStatistics();
        const std::vector<ControlMessages::ControlStatistic>::const_iterator iterator
            = std::find_if(controlStatistics.cbegin(),
                           controlStatistics.cend(),
                           [&name](const ControlMessages::ControlStatistic &controlStatistic) {
                               return controlStatistic.name == name;
                           });
        if (iterator == controlStatistics.cend()) {
            return 0;
        }
        return iterator->value;
    }

protected:
    MockClock::MockClock mockClock;                  // clock of the broker and the peers
    std::unique_ptr<Context::Context> context;       // context of the sockets
    Broker::BrokerConfiguration brokerConfiguration; // configuration of the broker
    std::unique_ptr<Broker::Broker> broker;          // broker under test
    std::unique_ptr<Reactor::Reactor> reactor;       // reactor of the broker
    std::vector<std::unique_ptr<MockPeer>> peers;    // peers of the test
    std::string journalPath;                         // path of the journal of the test
};

} // namespace

TEST_CASE_METHOD(TestBrokerLiveness,
                 "The broker sends a heartbeat to every worker once per period",
                 "[BrokerLiveness][testHeartbeatsOut]")
{
    // two workers register
    REQUIRE(startBroker());
    MockPeer &first = makePeer("hb-worker-1", true);
    MockPeer &second = makePeer("hb-worker-2", true);
    REQUIRE(sendReady(first, "hb-worker-1", "checksum", 1));
    REQUIRE(sendReady(second, "hb-worker-2", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(2); }));

    // less than a period brings nothing
    advance(JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC - 1ms);
    REQUIRE(first.getCount(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT))
            == static_cast<size_t>(0));

    // one period brings one heartbeat for each worker with the name of the broker
    static constexpr std::chrono::milliseconds lastMillisecond = 1ms;
    advance(lastMillisecond);
    ReceivedMessage receivedMessage;
    REQUIRE(waitType(first,
                     Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                     receivedMessage));
    const ControlMessages::HeartbeatMessage
        heartbeatMessage(receivedMessage.envelope.getBody().data(),
                         receivedMessage.envelope.getBody().size());
    REQUIRE(heartbeatMessage.getValid());
    REQUIRE(heartbeatMessage.getName() == "broker-test");
    REQUIRE(waitType(second,
                     Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                     receivedMessage));

    // the next period brings the next one, with a larger counter
    advance(JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC);
    REQUIRE(waitType(first,
                     Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                     receivedMessage));
    const ControlMessages::HeartbeatMessage nextHeartbeat(receivedMessage.envelope.getBody().data(),
                                                          receivedMessage.envelope.getBody().size());
    REQUIRE(nextHeartbeat.getHeartbeatCounter() > heartbeatMessage.getHeartbeatCounter());
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "A worker that is silent for three periods expires and one that answers stays",
                 "[BrokerLiveness][testWorkerExpiry]")
{
    // a silent worker and a worker that sends heartbeats
    REQUIRE(startBroker());
    MockPeer &silent = makePeer("silent-worker", true);
    MockPeer &lively = makePeer("lively-worker", true);
    REQUIRE(sendReady(silent, "silent-worker", "checksum", 1));
    REQUIRE(sendReady(lively, "lively-worker", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(2); }));
    const ControlMessages::HeartbeatMessage heartbeatMessage("lively-worker", 1);

    // it is silent for one and two periods, the broker keeps it
    for (size_t period = 1; period < JobqSettings::WORKER_LIVENESS_COUNT; ++period) {
        REQUIRE(lively.send(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                            0,
                            heartbeatMessage.getBytes()));
        advance(JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC);
        REQUIRE(
            waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(2); }));
    }
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::EXPIRED_WORKERS)
            == static_cast<uint64_t>(0));

    // the third period expires it, the worker with heartbeats stays
    REQUIRE(lively.send(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                        0,
                        heartbeatMessage.getBytes()));
    advance(JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC);
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::EXPIRED_WORKERS)
            == static_cast<uint64_t>(1));
    REQUIRE(broker->getServiceStatistics().front().workerCount == static_cast<uint64_t>(1));

    // the expired worker is told to register again when it speaks
    REQUIRE(silent.send(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                        0,
                        heartbeatMessage.getBytes()));
    JobqDefinitions::JobqStatusType jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    REQUIRE(waitDisconnect(silent, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::UNKNOWN_WORKER);
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "A worker that is silent for one period is suspect until it speaks",
                 "[BrokerLiveness][testSuspectWorker]")
{
    // a worker registers and is not suspect
    REQUIRE(startBroker());
    MockPeer &worker = makePeer("suspect-worker", true);
    REQUIRE(sendReady(worker, "suspect-worker", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));
    REQUIRE(getControlValue("suspect_workers") == static_cast<uint64_t>(0));

    // one silent period makes it suspect, the broker keeps it
    advance(JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC);
    REQUIRE(getControlValue("suspect_workers") == static_cast<uint64_t>(1));
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(1));

    // a heartbeat of the worker clears the mark
    const ControlMessages::HeartbeatMessage heartbeatMessage("suspect-worker", 1);
    REQUIRE(worker.send(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                        0,
                        heartbeatMessage.getBytes()));
    REQUIRE(waitCondition(
        [this]() { return getControlValue("suspect_workers") == static_cast<uint64_t>(0); }));
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "A drain without a journal fails the job of a worker that expires",
                 "[BrokerLiveness][testDrainExpiry]")
{
    // a worker takes a job and the broker drains
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-drain-expiry", false);
    MockPeer &worker = makePeer("worker-drain-expiry", true);
    REQUIRE(sendReady(worker, "worker-drain-expiry", "checksum", 1));
    REQUIRE(submit(client, 1, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    broker->startDrain();
    pump();
    REQUIRE_FALSE(broker->getDrained());

    // the worker stays silent until it expires, its job can not wait for a broker that stops
    advance(JobqSettings::WORKER_EXPIRY_TIMEOUT_MSEC);
    JobqMessages::FailedMessage failedMessage(nullptr, 0);
    REQUIRE(waitFailed(client, failedMessage));
    REQUIRE(failedMessage.getJobId() == static_cast<uint64_t>(1));
    REQUIRE(failedMessage.getJobqStatusType() == JobqDefinitions::JobqStatusType::DRAINING);

    // nothing is queued or running and the drain is done
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(0));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::REQUEUED) == static_cast<uint64_t>(0));
    REQUIRE(broker->getDrained());
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "Any message of a worker shows that it lives",
                 "[BrokerLiveness][testAnyMessageIsLife]")
{
    // a worker that never sends a heartbeat but returns results
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-life", false);
    MockPeer &worker = makePeer("worker-life", true);
    REQUIRE(sendReady(worker, "worker-life", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));

    // two periods of silence, then a result, then two more periods
    REQUIRE(submit(client, 1, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    advance(JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC * 2);
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    advance(JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC * 2);
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::EXPIRED_WORKERS)
            == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "The job of an expired worker runs again as attempt two",
                 "[BrokerLiveness][testRequeue]")
{
    // a worker takes the job and dies
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-requeue", false);
    MockPeer &dying = makePeer("dying-worker", true);
    REQUIRE(sendReady(dying, "dying-worker", "checksum", 1));
    REQUIRE(submit(client, 6, "checksum"));
    JobqMessages::JobMessage firstJob(nullptr, 0);
    REQUIRE(waitJob(dying, firstJob));
    REQUIRE(firstJob.getJobHeader().attempt == static_cast<uint32_t>(1));
    advance(JobqSettings::WORKER_EXPIRY_TIMEOUT_MSEC);
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(0); }));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::REQUEUED) == static_cast<uint64_t>(1));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(1));
    REQUIRE(client.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::FAILED))
            == static_cast<size_t>(0));

    // another worker gets the same job, with a new dispatch id and the second attempt
    MockPeer &healthy = makePeer("healthy-worker", true);
    REQUIRE(sendReady(healthy, "healthy-worker", "checksum", 1));
    JobqMessages::JobMessage secondJob(nullptr, 0);
    REQUIRE(waitJob(healthy, secondJob));
    REQUIRE(secondJob.getJobHeader().attempt == static_cast<uint32_t>(2));
    REQUIRE(secondJob.getJobId() == firstJob.getJobId());
    REQUIRE(secondJob.getPayload() == firstJob.getPayload());

    // its result reaches the client with the id of the client
    REQUIRE(sendResult(healthy, secondJob.getJobId(), 2));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    REQUIRE(resultMessage.getJobId() == static_cast<uint64_t>(6));
    REQUIRE(resultMessage.getAttempt() == static_cast<uint32_t>(2));
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "A job that kills three workers is dead-lettered and listed",
                 "[BrokerLiveness][testDeadLetter]")
{
    // three workers in turn take the job and expire
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-poison", false);
    REQUIRE(submit(client, 66, "poison"));
    for (uint32_t attempt = 1; attempt <= JobqSettings::MAXIMUM_ATTEMPT_COUNT; ++attempt) {
        const std::string name = "poison-worker-" + std::to_string(attempt);
        MockPeer &worker = makePeer(name, true);
        REQUIRE(sendReady(worker, name, "poison", 1));
        JobqMessages::JobMessage jobMessage(nullptr, 0);
        REQUIRE(waitJob(worker, jobMessage));
        REQUIRE(jobMessage.getJobHeader().attempt == attempt);
        advance(JobqSettings::WORKER_EXPIRY_TIMEOUT_MSEC);
        REQUIRE(
            waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(0); }));
    }

    // the client learns that the job is quarantined
    JobqMessages::FailedMessage failedMessage(nullptr, 0);
    REQUIRE(waitFailed(client, failedMessage));
    REQUIRE(failedMessage.getJobId() == static_cast<uint64_t>(66));
    REQUIRE(failedMessage.getJobqStatusType() == JobqDefinitions::JobqStatusType::DEAD_LETTERED);
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::DEAD_LETTERED)
            == static_cast<uint64_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::REQUEUED)
            == static_cast<uint64_t>(JobqSettings::MAXIMUM_ATTEMPT_COUNT - 1));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::DEAD_LETTERED)
            == static_cast<size_t>(1));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(0));
    REQUIRE(broker->getServiceStatistics().front().deadLetterCount == static_cast<uint64_t>(1));

    // the operator service lists it without its payload
    const std::vector<uint8_t> subject = {'p', 'o', 'i', 's', 'o', 'n'};
    REQUIRE(submit(
        client, 1, "mmi.deadletters", 9, JobqDefinitions::PriorityType::NORMAL, 0ms, 0, subject));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    const JobqMessages::DeadLetterList deadLetterList(resultMessage.getPayload().data(),
                                                      resultMessage.getPayload().size());
    REQUIRE(deadLetterList.getValid());
    REQUIRE(deadLetterList.getDeadLetters().size() == static_cast<size_t>(1));
    REQUIRE(deadLetterList.getDeadLetters().front().jobId == static_cast<uint64_t>(66));
    REQUIRE(deadLetterList.getDeadLetters().front().service == "poison");
    REQUIRE(deadLetterList.getDeadLetters().front().attemptCount
            == JobqSettings::MAXIMUM_ATTEMPT_COUNT);
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "A worker that joins late takes the waiting jobs and the wait is measured",
                 "[BrokerLiveness][testLateWorker]")
{
    // three jobs wait for two periods
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-wait", false);
    for (uint64_t jobId = 1; jobId <= 3; ++jobId) {
        REQUIRE(submit(client, jobId, "checksum"));
    }
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(3);
    }));
    advance(JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC * 2);

    // the worker takes all three at once
    MockPeer &worker = makePeer("late-worker", true);
    REQUIRE(sendReady(worker, "late-worker", "checksum", 3));
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::RUNNING)
               == static_cast<size_t>(3);
    }));

    // the statistics know the wait
    const std::vector<JobqMessages::ServiceStatistic> serviceStatistics
        = broker->getServiceStatistics();
    REQUIRE(serviceStatistics.size() == static_cast<size_t>(1));
    REQUIRE(serviceStatistics.front().medianWaitTime
            == JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC * 2);
    REQUIRE(serviceStatistics.front().runningCount == static_cast<uint64_t>(3));
    REQUIRE(serviceStatistics.front().queuedCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "A worker that disconnects gives its jobs back at once",
                 "[BrokerLiveness][testWorkerDisconnect]")
{
    // a worker with a running job leaves
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-leave", false);
    MockPeer &worker = makePeer("leaving-worker", true);
    REQUIRE(sendReady(worker, "leaving-worker", "checksum", 1));
    REQUIRE(submit(client, 2, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    const JobqMessages::DisconnectMessage disconnectMessage(JobqDefinitions::JobqStatusType::DRAINING,
                                                            "worker stops");
    REQUIRE(worker.send(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::DISCONNECT),
                        0,
                        disconnectMessage.getBytes()));

    // the job is queued again without a wait for the expiry
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(0); }));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::REQUEUED) == static_cast<uint64_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::EXPIRED_WORKERS)
            == static_cast<uint64_t>(0));

    // the broker does not answer a DISCONNECT
    pump();
    REQUIRE(
        worker.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::DISCONNECT))
        == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "An unknown routing id is told to register and may do so",
                 "[BrokerLiveness][testUnknownWorker]")
{
    // a peer that never registered sends a result, a credit message and a heartbeat
    REQUIRE(startBroker());
    MockPeer &stranger = makePeer("stranger-worker", true);
    REQUIRE(sendResult(stranger, 1234, 1));
    JobqDefinitions::JobqStatusType jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    REQUIRE(waitDisconnect(stranger, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::UNKNOWN_WORKER);
    const ControlMessages::HeartbeatMessage heartbeatMessage("stranger-worker", 1);
    REQUIRE(stranger.send(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                          0,
                          heartbeatMessage.getBytes()));
    REQUIRE(waitDisconnect(stranger, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::UNKNOWN_WORKER);
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(0));

    // its own DISCONNECT gets no answer
    const JobqMessages::DisconnectMessage disconnectMessage(JobqDefinitions::JobqStatusType::DRAINING,
                                                            "bye");
    REQUIRE(stranger.send(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::DISCONNECT),
                          0,
                          disconnectMessage.getBytes()));
    pump();
    pump();
    REQUIRE(stranger.getCount(
                JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::DISCONNECT))
            == static_cast<size_t>(0));

    // the READY registers it and a waiting job goes to it
    MockPeer &client = makePeer("client-stranger", false);
    REQUIRE(submit(client, 1, "checksum"));
    REQUIRE(sendReady(stranger, "stranger-worker", "checksum", 1));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(stranger, jobMessage));
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "A worker that expired registers again and works",
                 "[BrokerLiveness][testReregister]")
{
    // the worker expires with a job
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-again", false);
    MockPeer &worker = makePeer("again-worker", true);
    REQUIRE(sendReady(worker, "again-worker", "checksum", 1));
    REQUIRE(submit(client, 4, "checksum"));
    JobqMessages::JobMessage firstJob(nullptr, 0);
    REQUIRE(waitJob(worker, firstJob));
    advance(JobqSettings::WORKER_EXPIRY_TIMEOUT_MSEC);
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(0); }));

    // a result of the old run finishes the job and the worker is told to register
    REQUIRE(sendResult(worker, firstJob.getJobId(), 1));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    JobqDefinitions::JobqStatusType jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    REQUIRE(waitDisconnect(worker, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::UNKNOWN_WORKER);

    // it registers and takes the next job
    REQUIRE(sendReady(worker, "again-worker", "checksum", 1));
    REQUIRE(submit(client, 5, "checksum"));
    JobqMessages::JobMessage secondJob(nullptr, 0);
    REQUIRE(waitJob(worker, secondJob));
    REQUIRE(secondJob.getJobHeader().attempt == static_cast<uint32_t>(1));
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "A second READY of a worker replaces the first and its job runs again",
                 "[BrokerLiveness][testReadyTwice]")
{
    // a worker with a running job registers again with a higher credit
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-twice", false);
    MockPeer &worker = makePeer("twice-worker", true);
    REQUIRE(sendReady(worker, "twice-worker", "checksum", 1));
    REQUIRE(submit(client, 3, "checksum"));
    JobqMessages::JobMessage firstJob(nullptr, 0);
    REQUIRE(waitJob(worker, firstJob));
    REQUIRE(sendReady(worker, "twice-worker", "checksum", 2));

    // one worker remains, it gets the job back as the second attempt
    JobqMessages::JobMessage secondJob(nullptr, 0);
    REQUIRE(waitJob(worker, secondJob));
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(1));
    REQUIRE(secondJob.getJobHeader().attempt == static_cast<uint32_t>(2));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::REQUEUED) == static_cast<uint64_t>(1));

    // the credit of the new registration is in force
    REQUIRE(submit(client, 4, "checksum"));
    JobqMessages::JobMessage thirdJob(nullptr, 0);
    REQUIRE(waitJob(worker, thirdJob));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::RUNNING) == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "A worker may not register with the same name under another routing id twice",
                 "[BrokerLiveness][testNameTaken]")
{
    // two connections claim one worker name
    REQUIRE(startBroker());
    MockPeer &first = makePeer("name-first", true);
    MockPeer &second = makePeer("name-second", true);
    REQUIRE(sendReady(first, "same-name", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));
    REQUIRE(sendReady(second, "same-name", "checksum", 1));

    // the newer registration replaces the older one, the table keeps one worker
    REQUIRE(TestSupport::waitFor([this, &second]() {
        pump();
        return broker->getWorkerCount() == static_cast<size_t>(1)
               && second.getCount(
                      JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::DISCONNECT))
                      == static_cast<size_t>(0);
    }));
    MockPeer &client = makePeer("client-name", false);
    REQUIRE(submit(client, 1, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(second, jobMessage));
    REQUIRE(first.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::JOB))
            == static_cast<size_t>(0));
}

TEST_CASE_METHOD(
    TestBrokerLiveness,
    "A worker whose old connection stopped reading with a full queue registers on a new one",
    "[BrokerLiveness][testReadyFullQueue]")
{
    // the old connection of the worker takes one job and then reads nothing, a queue of one message
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-stuck", false);
    MockPeer &stuck = makePeer("stuck-worker", true, 1);
    REQUIRE(sendReady(stuck, "stuck-worker", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));
    REQUIRE(submit(client, 1, "checksum"));
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::RUNNING)
               == static_cast<size_t>(1);
    }));

    // the heartbeats of the broker fill the queue to the old connection, the worker still beats
    const ControlMessages::HeartbeatMessage heartbeatMessage("stuck-worker", 1);
    const size_t maximumPeriodCount = 4 * static_cast<size_t>(Settings::SEND_HIGH_WATER_MARK);
    size_t periodCount = 0;
    while (broker->getCount(BrokerStatistics::CounterType::UNROUTABLE) == static_cast<uint64_t>(0)
           && periodCount < maximumPeriodCount) {
        advance(JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC);
        REQUIRE(stuck.send(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                           0,
                           heartbeatMessage.getBytes()));
        pump();
        ++periodCount;
    }
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::UNROUTABLE) >= static_cast<uint64_t>(1));
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(1));

    // the worker registers again on a new connection, its job runs again there
    MockPeer &fresh = makePeer("fresh-worker", true);
    REQUIRE(sendReady(fresh, "stuck-worker", "checksum", 1));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(fresh, jobMessage));
    REQUIRE(jobMessage.getJobHeader().attempt == static_cast<uint32_t>(2));
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::REQUEUED) == static_cast<uint64_t>(1));

    // the old connection reads its full queue again and the broker serves on: the result reaches the client
    stuck.receiveAll();
    REQUIRE(sendResult(fresh, jobMessage.getJobId(), 2));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    REQUIRE(resultMessage.getJobId() == static_cast<uint64_t>(1));

    // the old connection speaks for no worker any more
    REQUIRE(sendResult(stuck, jobMessage.getJobId(), 1));
    JobqDefinitions::JobqStatusType jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    REQUIRE(waitDisconnect(stuck, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::UNKNOWN_WORKER);
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "A registration with a wrong version, credit, service or name is refused",
                 "[BrokerLiveness][testReadyRefusals]")
{
    // a version above and below the accepted ones
    REQUIRE(startBroker());
    MockPeer &worker = makePeer("refused-worker", true);
    JobqDefinitions::JobqStatusType jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    REQUIRE(
        sendReadyVersion(worker, static_cast<uint8_t>(JobqDefinitions::JOBQ_PROTOCOL_VERSION + 1)));
    REQUIRE(waitDisconnect(worker, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::UNSUPPORTED_VERSION);
    REQUIRE(
        sendReadyVersion(worker,
                         static_cast<uint8_t>(JobqDefinitions::MINIMUM_JOBQ_PROTOCOL_VERSION - 1)));
    REQUIRE(waitDisconnect(worker, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::UNSUPPORTED_VERSION);

    // no credit and too much credit
    REQUIRE(sendReady(worker, "refused-worker", "checksum", 0));
    REQUIRE(waitDisconnect(worker, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::INVALID_HEADER);
    REQUIRE(
        sendReady(worker, "refused-worker", "checksum", JobqSettings::MAXIMUM_WORKER_CREDIT + 1));
    REQUIRE(waitDisconnect(worker, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::INVALID_HEADER);

    // a service in the namespace of the broker
    REQUIRE(sendReady(worker, "refused-worker", "mmi.service", 1));
    REQUIRE(waitDisconnect(worker, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::INVALID_HEADER);

    // an empty worker name
    REQUIRE(sendReady(worker, "", "checksum", 1));
    REQUIRE(waitDisconnect(worker, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::INVALID_HEADER);

    // none of them registered, the maximum credit registers
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(0));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::REFUSED_WORKERS)
            == static_cast<uint64_t>(4));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::MALFORMED) == static_cast<uint64_t>(2));
    REQUIRE(sendReady(worker, "refused-worker", "checksum", JobqSettings::MAXIMUM_WORKER_CREDIT));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "The sixty-fifth service is refused to a worker",
                 "[BrokerLiveness][testServiceLimit]")
{
    // 64 workers, one per service
    REQUIRE(startBroker());
    for (size_t index = 0; index < JobqSettings::MAXIMUM_SERVICE_COUNT; ++index) {
        const std::string name = "svc-worker-" + std::to_string(index);
        MockPeer &worker = makePeer(name, true);
        REQUIRE(sendReady(worker, name, "service-" + std::to_string(index), 1));
    }
    REQUIRE(waitCondition(
        [this]() { return broker->getWorkerCount() == JobqSettings::MAXIMUM_SERVICE_COUNT; }));

    // the next worker of a new service is refused, one of a known service is taken
    MockPeer &extra = makePeer("svc-worker-extra", true);
    REQUIRE(sendReady(extra, "svc-worker-extra", "service-extra", 1));
    JobqDefinitions::JobqStatusType jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    REQUIRE(waitDisconnect(extra, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::TOO_MANY_SERVICES);
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::REFUSED_WORKERS)
            == static_cast<uint64_t>(1));
    REQUIRE(sendReady(extra, "svc-worker-extra", "service-0", 1));
    REQUIRE(waitCondition(
        [this]() { return broker->getWorkerCount() == JobqSettings::MAXIMUM_SERVICE_COUNT + 1; }));
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "A client heartbeat is echoed with its request id",
                 "[BrokerLiveness][testClientHeartbeat]")
{
    // two heartbeats of one client
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-beat", false);
    const ControlMessages::HeartbeatMessage heartbeatMessage("client-beat", 1);
    REQUIRE(client.send(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                        41,
                        heartbeatMessage.getBytes()));
    REQUIRE(client.send(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                        42,
                        heartbeatMessage.getBytes()));
    ReceivedMessage first;
    ReceivedMessage second;
    REQUIRE(
        waitType(client, Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT), first));
    REQUIRE(
        waitType(client, Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT), second));
    REQUIRE(first.envelope.getRequestId() == static_cast<uint64_t>(41));
    REQUIRE(second.envelope.getRequestId() == static_cast<uint64_t>(42));
    const ControlMessages::HeartbeatMessage firstBeat(first.envelope.getBody().data(),
                                                      first.envelope.getBody().size());
    const ControlMessages::HeartbeatMessage secondBeat(second.envelope.getBody().data(),
                                                       second.envelope.getBody().size());
    REQUIRE(firstBeat.getName() == "broker-test");
    REQUIRE(secondBeat.getHeartbeatCounter() > firstBeat.getHeartbeatCounter());

    // a heartbeat creates no job and no worker
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(0));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::SUBMITTED) == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "A result is kept for duplicates only for the retention period",
                 "[BrokerLiveness][testRetention]")
{
    // a job finishes
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-retention", false);
    MockPeer &worker = makePeer("worker-retention", true);
    REQUIRE(sendReady(worker, "worker-retention", "checksum", 1));
    REQUIRE(submit(client, 1, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    ReceivedMessage firstAccepted;
    REQUIRE(waitMessage(client, JobqDefinitions::MessageType::ACCEPTED, firstAccepted));

    // a duplicate before the end of the period gets the result again
    advance(JobqSettings::RESULT_RETENTION_PERIOD_MSEC - 1ms);
    REQUIRE(submit(client, 1, "checksum", 2));
    ReceivedMessage resultAgain;
    REQUIRE(waitMessage(client, JobqDefinitions::MessageType::RESULT, resultAgain));
    REQUIRE(resultAgain.envelope.getRequestId() == static_cast<uint64_t>(2));

    // a submission after the period is a new job that waits in the queue
    advance(JobqSettings::RESULT_RETENTION_PERIOD_MSEC * 2);
    REQUIRE(submit(client, 1, "checksum", 3));
    ReceivedMessage acceptedMessage;
    REQUIRE(waitMessage(client, JobqDefinitions::MessageType::ACCEPTED, acceptedMessage));
    REQUIRE(acceptedMessage.envelope.getRequestId() == static_cast<uint64_t>(3));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(1));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::DONE) == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestBrokerLiveness,
                 "An expired job does not stop its worker",
                 "[BrokerLiveness][testDeadlineKeepsWorker]")
{
    // the worker has a running job with a deadline and keeps sending heartbeats
    static constexpr std::chrono::milliseconds deadlineDelay = 500ms;
    REQUIRE(startBroker());
    MockPeer &client = makePeer("client-keep", false);
    MockPeer &worker = makePeer("worker-keep", true);
    REQUIRE(sendReady(worker, "worker-keep", "checksum", 1));
    REQUIRE(submitWithDeadline(client, 1, "checksum", mockClock.getWallTime() + deadlineDelay));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    advance(deadlineDelay);
    JobqMessages::FailedMessage failedMessage(nullptr, 0);
    REQUIRE(waitFailed(client, failedMessage));
    REQUIRE(failedMessage.getJobqStatusType() == JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED);

    // the worker stays in the table and the late result gives its credit back
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(1));
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    REQUIRE(submit(client, 2, "checksum"));
    JobqMessages::JobMessage nextJob(nullptr, 0);
    REQUIRE(waitJob(worker, nextJob));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::EXPIRED_WORKERS)
            == static_cast<uint64_t>(0));
}
