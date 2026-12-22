#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include <msgpack.hpp>

#include "../apps/jobq/include/JobqDefinitions.h"
#include "../apps/jobq/include/JobqMessages.h"
#include "../apps/jobq/include/JobqSettings.h"
#include "../apps/jobq/include/Worker.h"
#include "../core/include/CRC32.h"
#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Reactor.h"
#include "../transport/include/Socket.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Message of a worker as the mock broker recorded it.
 */
struct BrokerMessage
{
    std::string routingId;     // routing id that libzmq gave the connection
    std::string workerName;    // name of the worker of the connection, from its READY
    uint16_t messageType = 0;  // message type of the envelope
    uint64_t requestId = 0;    // request id of the envelope
    std::vector<uint8_t> body; // body of the envelope
    std::vector<uint8_t> data; // data frame of a chunk
    size_t frameCount = 0;     // frames of the message with the routing id
};

class MockBroker final
{
public:
    /*
     * Mock broker on a ROUTER that records what the workers send and sends what a test asks for.
     */
    MockBroker(Context::Context &context, const Clock::Clock &clock, const std::string &name)
        : clock(clock)
        , socket(context, Definitions::SocketType::ROUTER, name)
        , messages()
        , workerNames()
        , routingIds()
    {}
    ~MockBroker() = default;

    // delete copy constructor and copy assignment operator
    MockBroker(const MockBroker &) = delete;
    MockBroker &operator=(const MockBroker &) = delete;

    // delete move constructor and move assignment operator
    MockBroker(MockBroker &&) = delete;
    MockBroker &operator=(MockBroker &&) = delete;

public:
    /*
     * Open the socket and bind it, a worker that connects again is found by the name in its READY.
     */
    [[nodiscard]] bool open(const std::string &endpoint)
    {
        // libzmq gives the routing ids
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();

        // expose whether the broker listens
        return this->socket.open(socketOptions) == Definitions::SocketStatusType::OPENED
               && this->socket.bind(endpoint) == Definitions::SocketStatusType::BOUND;
    }

    /*
     * Record every waiting message of the workers.
     */
    void pump()
    {
        // receive without waiting
        std::vector<zmq::message_t> frames;
        while (this->socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            // message must be a routing id and an envelope, a chunk has a data frame too
            BrokerMessage brokerMessage;
            brokerMessage.frameCount = frames.size();
            const std::string routingId(static_cast<const char *>(frames.at(0).data()),
                                        frames.at(0).size());
            brokerMessage.routingId = routingId;
            brokerMessage.workerName = this->getWorkerName(routingId);
            if (frames.size() < 2) {
                this->messages.push_back(brokerMessage);
                continue;
            }

            // envelope must decode
            Envelope::Envelope envelope;
            if (Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                       frames.at(1).size(),
                                       envelope)
                != Definitions::MessageStatusType::DECODED) {
                this->messages.push_back(brokerMessage);
                continue;
            }
            brokerMessage.messageType = envelope.getMessageType();
            brokerMessage.requestId = envelope.getRequestId();
            brokerMessage.body = envelope.getBody();
            if (frames.size() > 2) {
                const uint8_t *data = static_cast<const uint8_t *>(frames.at(2).data());
                brokerMessage.data = std::vector<uint8_t>(data, data + frames.at(2).size());
            }

            // a READY gives the connection to the name of the worker, as the broker does
            if (brokerMessage.messageType == getReadyType()) {
                const JobqMessages::ReadyMessage readyMessage(brokerMessage.body.data(),
                                                              brokerMessage.body.size());
                this->workerNames[routingId] = readyMessage.getWorkerName();
                this->routingIds[readyMessage.getWorkerName()] = routingId;
                brokerMessage.workerName = readyMessage.getWorkerName();
            }
            this->messages.push_back(brokerMessage);
        }
    }

    /*
     * Send an envelope to a worker.
     */
    void sendMessage(const std::string &workerName,
                     const uint16_t messageType,
                     const std::vector<uint8_t> &body)
    {
        // build the frames: routing id of the latest connection of the worker and envelope
        const Envelope::Envelope envelope(messageType, 0, this->clock.getWallTime(), body);
        const std::string routingId = this->getRoutingId(workerName);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(routingId.data(), routingId.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(this->socket.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Send raw frames to a worker after the routing id of its latest connection.
     */
    void sendFrames(const std::string &workerName, const std::vector<std::vector<uint8_t>> &parts)
    {
        // build the frames: routing id and the parts
        const std::string routingId = this->getRoutingId(workerName);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(routingId.data(), routingId.size());
        std::for_each(parts.cbegin(), parts.cend(), [&frames](const std::vector<uint8_t> &part) {
            frames.emplace_back(part.data(), part.size());
        });
        REQUIRE(this->socket.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Get the recorded messages of a type.
     */
    [[nodiscard]] std::vector<BrokerMessage> getMessages(const uint16_t messageType) const
    {
        // collect the messages of the type
        std::vector<BrokerMessage> selectedMessages;
        std::for_each(this->messages.cbegin(),
                      this->messages.cend(),
                      [messageType, &selectedMessages](const BrokerMessage &brokerMessage) {
                          if (brokerMessage.messageType == messageType) {
                              selectedMessages.push_back(brokerMessage);
                          }
                      });

        // expose them
        return selectedMessages;
    }

    /*
     * Get the number of recorded messages of a type.
     */
    [[nodiscard]] size_t getCount(const uint16_t messageType) const
    {
        // expose the number of the messages of the type
        return this->getMessages(messageType).size();
    }

    /*
     * Get the number of all recorded messages.
     */
    [[nodiscard]] size_t getTotalCount() const
    {
        // expose the number of the messages
        return this->messages.size();
    }

private:
    /*
     * Get the message type of READY as the number of the envelope.
     */
    [[nodiscard]] static uint16_t getReadyType()
    {
        // expose the number
        return JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::READY);
    }

    /*
     * Get the name of the worker of a connection, the routing id itself before its READY.
     */
    [[nodiscard]] std::string getWorkerName(const std::string &routingId) const
    {
        // connection must be known
        const std::map<std::string, std::string>::const_iterator iterator = this->workerNames.find(
            routingId);
        if (iterator == this->workerNames.cend()) {
            return routingId;
        }

        // expose the name
        return iterator->second;
    }

    /*
     * Get the routing id of the latest connection of a worker name, the name itself before its READY.
     */
    [[nodiscard]] std::string getRoutingId(const std::string &workerName)
    {
        // a worker whose READY waits is known after one more pump
        if (this->routingIds.count(workerName) == 0) {
            this->pump();
        }

        // name must be found, else it is the routing id of a connection before its READY
        const std::map<std::string, std::string>::const_iterator iterator = this->routingIds.find(
            workerName);
        if (iterator == this->routingIds.cend()) {
            return workerName;
        }

        // expose the routing id
        return iterator->second;
    }

private:
    const Clock::Clock &clock;           // reference for clock
    Socket::Socket socket;               // ROUTER socket of the broker
    std::vector<BrokerMessage> messages; // messages in their order
    std::map<std::string, std::string>
        workerNames; // name of the worker of every connection by its routing id
    std::map<std::string, std::string>
        routingIds; // routing id of the latest connection of every worker
};

/*
 * Get the message type of a jobq message as the number of the envelope.
 */
[[nodiscard]] uint16_t getType(const JobqDefinitions::MessageType messageType)
{
    // expose the number
    return JobqDefinitions::fromMessageType(messageType);
}

/*
 * Get the message type of the generic heartbeat.
 */
[[nodiscard]] uint16_t getHeartbeatType()
{
    // expose the number
    return Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT);
}

/*
 * Get the bytes of a text.
 */
[[nodiscard]] std::vector<uint8_t> getBytes(const std::string &text)
{
    // expose the bytes
    return std::vector<uint8_t>(text.cbegin(), text.cend());
}

/*
 * Get the text of some bytes.
 */
[[nodiscard]] std::string getText(const std::vector<uint8_t> &bytes)
{
    // expose the text
    return std::string(bytes.cbegin(), bytes.cend());
}

/*
 * Get the bytes of a render result as the worker derives them from the payload.
 */
[[nodiscard]] std::vector<uint8_t> getExpectedRender(const std::vector<uint8_t> &payload,
                                                     const uint64_t size)
{
    // every byte mixes one byte of the CRC32 of the payload with its position, as the worker does
    static constexpr uint64_t seedByteCount = 4;
    static constexpr uint64_t bitsPerByte = 8;
    static constexpr uint64_t positionFactor = 167;
    static constexpr uint64_t byteMask = 0xFF;
    const uint32_t seed = CRC32::getCRC32(payload.data(), payload.size());
    std::vector<uint8_t> result(static_cast<size_t>(size));
    for (size_t position = 0; position < result.size(); ++position) {
        const uint64_t seedByte = (seed >> ((position % seedByteCount) * bitsPerByte)) & byteMask;
        result.at(position) = static_cast<uint8_t>((seedByte ^ (position * positionFactor))
                                                   & byteMask);
    }

    // expose the bytes
    return result;
}

} // namespace

class TestWorker
{
public:
    static constexpr std::string_view WorkerName = "worker-1"; // name of the worker under test
    static constexpr uint32_t TestSeed = 5;                    // seed of the reconnect delays
    static constexpr uint64_t BarrierBase = 987654;            // job id of the first barrier job

    /*
     * Worker test fixture.
     */
    TestWorker()
        : mockClock(4000ms, 1000000ms)
        , context()
        , firstEndpoint(TestSupport::getUniqueInprocEndpoint("firstBroker"))
        , secondEndpoint(TestSupport::getUniqueInprocEndpoint("secondBroker"))
        , firstBroker(context, mockClock, "firstBroker")
        , secondBroker(context, mockClock, "secondBroker")
        , barrierCount(0)
    {
        // initialize the brokers
        REQUIRE(firstBroker.open(firstEndpoint));
        REQUIRE(secondBroker.open(secondEndpoint));
    }
    ~TestWorker() = default;

    // delete copy and move operators
    TestWorker(const TestWorker &other) = delete;
    TestWorker &operator=(const TestWorker &other) = delete;
    TestWorker(TestWorker &&other) noexcept = delete;
    TestWorker &operator=(TestWorker &&other) noexcept = delete;

    /*
     * Get the configuration of a worker for the first broker, or for both.
     */
    [[nodiscard]] Worker::WorkerConfiguration getConfiguration(const Worker::ServiceType serviceType,
                                                               const bool bothBrokers = false) const
    {
        // fill the configuration
        Worker::WorkerConfiguration workerConfiguration;
        workerConfiguration.workerName = std::string(WorkerName);
        workerConfiguration.serviceType = serviceType;
        workerConfiguration.brokerEndpoints.push_back(firstEndpoint);
        if (bothBrokers) {
            workerConfiguration.brokerEndpoints.push_back(secondEndpoint);
        }
        workerConfiguration.credit = 2;
        workerConfiguration.seed = TestSeed;
        workerConfiguration.socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        return workerConfiguration;
    }

    /*
     * Run the reactor once and let the brokers record what arrived.
     */
    void step(Reactor::Reactor &reactor)
    {
        // poll for a millisecond, the worker maintains its timers after the poll
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = reactor.runOnce(1ms);
        firstBroker.pump();
        secondBroker.pump();
    }

    /*
     * Wait until the broker recorded the number of messages of a type.
     */
    [[nodiscard]] bool waitForCount(Reactor::Reactor &reactor,
                                    MockBroker &broker,
                                    const uint16_t messageType,
                                    const size_t count)
    {
        // run the reactor until the messages arrived
        return TestSupport::waitFor([this, &reactor, &broker, messageType, count]() {
            step(reactor);
            return broker.getCount(messageType) >= count;
        });
    }

    /*
     * Wait until the broker recorded the number of results of jobs, the barrier answers do not count.
     */
    [[nodiscard]] bool waitForResults(Reactor::Reactor &reactor,
                                      MockBroker &broker,
                                      const size_t count)
    {
        // run the reactor until the results arrived
        return TestSupport::waitFor([this, &reactor, &broker, count]() {
            step(reactor);
            return getResults(broker).size() >= count;
        });
    }

    /*
     * Move the clock by the step until the condition holds, up to the limit of clock time.
     */
    [[nodiscard]] bool advanceUntil(Reactor::Reactor &reactor,
                                    const std::chrono::milliseconds stepTime,
                                    const std::chrono::milliseconds limit,
                                    const std::function<bool()> &condition)
    {
        // step the reactor, then the clock
        std::chrono::milliseconds passedTime = std::chrono::milliseconds::zero();
        step(reactor);
        while (!condition()) {
            // do not pass the limit
            if (passedTime >= limit) {
                return false;
            }
            mockClock.advanceTime(stepTime);
            passedTime += stepTime;
            step(reactor);
        }

        // condition held successfully
        return true;
    }

    /*
     * Send a JOB of the broker to the worker.
     */
    void sendJob(MockBroker &broker,
                 const uint64_t dispatchId,
                 const std::string &service,
                 const std::vector<uint8_t> &payload,
                 const uint32_t attempt = 1)
    {
        // build the job with the attempt in its header
        JobqMessages::JobHeader jobHeader;
        jobHeader.service = service;
        jobHeader.attempt = attempt;
        const JobqMessages::JobMessage jobMessage(dispatchId, jobHeader, payload);
        REQUIRE(jobMessage.getValid());
        broker.sendMessage(std::string(WorkerName),
                           getType(JobqDefinitions::MessageType::JOB),
                           jobMessage.getBytes());
    }

    /*
     * Send a CREDIT of the broker to the worker.
     */
    void sendCredit(MockBroker &broker,
                    const uint64_t dispatchId,
                    const uint32_t attempt,
                    const uint32_t credit)
    {
        // build the credit
        const JobqMessages::CreditMessage creditMessage(dispatchId, attempt, credit);
        broker.sendMessage(std::string(WorkerName),
                           getType(JobqDefinitions::MessageType::CREDIT),
                           creditMessage.getBytes());
    }

    /*
     * Send a DISCONNECT of the broker to the worker.
     */
    void sendDisconnect(MockBroker &broker, const JobqDefinitions::JobqStatusType jobqStatusType)
    {
        // build the disconnect
        const JobqMessages::DisconnectMessage disconnectMessage(jobqStatusType, "test");
        broker.sendMessage(std::string(WorkerName),
                           getType(JobqDefinitions::MessageType::DISCONNECT),
                           disconnectMessage.getBytes());
    }

    /*
     * Send a heartbeat of the broker to the worker.
     */
    void sendHeartbeat(MockBroker &broker)
    {
        // build the heartbeat
        const ControlMessages::HeartbeatMessage heartbeatMessage("broker", 1);
        broker.sendMessage(std::string(WorkerName), getHeartbeatType(), heartbeatMessage.getBytes());
    }

    /*
     * Make sure that every earlier message of the worker reached the broker.
     * A job of an unknown service is answered at once and the pipe keeps its order.
     */
    [[nodiscard]] bool waitForBarrier(Reactor::Reactor &reactor, MockBroker &broker)
    {
        // send the barrier job and wait for its answer
        const uint64_t barrierId = BarrierBase + barrierCount;
        ++barrierCount;
        sendJob(broker, barrierId, "barrier", std::vector<uint8_t>());
        return TestSupport::waitFor([this, &reactor, &broker, barrierId]() {
            step(reactor);
            const std::vector<BrokerMessage> results = broker.getMessages(
                getType(JobqDefinitions::MessageType::RESULT));
            return std::any_of(results.cbegin(),
                               results.cend(),
                               [barrierId](const BrokerMessage &brokerMessage) {
                                   const JobqMessages::ResultMessage
                                       resultMessage(brokerMessage.body.data(),
                                                     brokerMessage.body.size());
                                   return resultMessage.getJobId() == barrierId;
                               });
        });
    }

    /*
     * Get the result messages of the broker without the barrier answers.
     */
    [[nodiscard]] std::vector<JobqMessages::ResultMessage> getResults(const MockBroker &broker) const
    {
        // decode every result
        std::vector<JobqMessages::ResultMessage> results;
        const std::vector<BrokerMessage> brokerMessages = broker.getMessages(
            getType(JobqDefinitions::MessageType::RESULT));
        std::for_each(brokerMessages.cbegin(),
                      brokerMessages.cend(),
                      [this, &results](const BrokerMessage &brokerMessage) {
                          const JobqMessages::ResultMessage resultMessage(brokerMessage.body.data(),
                                                                          brokerMessage.body.size());
                          if (resultMessage.getJobId() >= BarrierBase + barrierCount
                              || resultMessage.getJobId() < BarrierBase) {
                              results.push_back(resultMessage);
                          }
                      });
        return results;
    }

protected:
    MockClock::MockClock mockClock; // clock of the worker and the brokers
    Context::Context context;       // context of the sockets
    std::string firstEndpoint;      // endpoint of the first broker
    std::string secondEndpoint;     // endpoint of the second broker
    MockBroker firstBroker;         // first broker
    MockBroker secondBroker;        // second broker
    uint64_t barrierCount;          // barrier jobs sent
};

TEST_CASE_METHOD(TestWorker,
                 "Service types convert to their names and back",
                 "[Worker][testServiceType]")
{
    // every service has its name
    REQUIRE(Worker::fromServiceType(Worker::ServiceType::CHECKSUM) == std::string_view("checksum"));
    REQUIRE(Worker::fromServiceType(Worker::ServiceType::BURN) == std::string_view("burn"));
    REQUIRE(Worker::fromServiceType(Worker::ServiceType::RENDER) == std::string_view("render"));
    REQUIRE(Worker::fromServiceType(Worker::ServiceType::ECHO) == std::string_view("echo"));
    REQUIRE(Worker::fromServiceType(Worker::ServiceType::UNKNOWN) == std::string_view("unknown"));

    // the names convert back
    REQUIRE(Worker::toServiceType("checksum") == Worker::ServiceType::CHECKSUM);
    REQUIRE(Worker::toServiceType("burn") == Worker::ServiceType::BURN);
    REQUIRE(Worker::toServiceType("render") == Worker::ServiceType::RENDER);
    REQUIRE(Worker::toServiceType("echo") == Worker::ServiceType::ECHO);

    // a name that no service has is unknown
    REQUIRE(Worker::toServiceType("") == Worker::ServiceType::UNKNOWN);
    REQUIRE(Worker::toServiceType("Checksum") == Worker::ServiceType::UNKNOWN);
    REQUIRE(Worker::toServiceType("mmi.service") == Worker::ServiceType::UNKNOWN);
}

TEST_CASE_METHOD(TestWorker,
                 "Worker sends READY with its version, name, service and credit on open",
                 "[Worker][testReady]")
{
    // open the worker
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::ECHO);
    workerConfiguration.credit = 3;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.getWorkerStateType() == JobqDefinitions::WorkerStateType::UNKNOWN);
    REQUIRE(worker.open(reactor));
    REQUIRE(worker.getEndpoint() == firstEndpoint);

    // READY names the worker, libzmq gave the routing id: a zero byte and four more
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::READY), 1));
    const std::vector<BrokerMessage> readyMessages = firstBroker.getMessages(
        getType(JobqDefinitions::MessageType::READY));
    REQUIRE(readyMessages.size() == static_cast<size_t>(1));
    REQUIRE(readyMessages.at(0).routingId.size() == static_cast<size_t>(5));
    REQUIRE(readyMessages.at(0).routingId.at(0) == '\0');
    REQUIRE(readyMessages.at(0).workerName == std::string(WorkerName));
    REQUIRE(readyMessages.at(0).frameCount == static_cast<size_t>(2));
    const JobqMessages::ReadyMessage readyMessage(readyMessages.at(0).body.data(),
                                                  readyMessages.at(0).body.size());
    REQUIRE(readyMessage.getValid());
    REQUIRE(readyMessage.getProtocolVersion() == JobqDefinitions::JOBQ_PROTOCOL_VERSION);
    REQUIRE(readyMessage.getWorkerName() == std::string(WorkerName));
    REQUIRE(readyMessage.getService() == "echo");
    REQUIRE(readyMessage.getCredit() == static_cast<uint32_t>(3));

    // the worker has credit left
    REQUIRE(worker.getWorkerStateType() == JobqDefinitions::WorkerStateType::READY);
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(0));
    REQUIRE(worker.getFinishedCount() == static_cast<uint64_t>(0));
    REQUIRE_FALSE(worker.getExhausted());
    REQUIRE_FALSE(worker.getDrained());
    REQUIRE_FALSE(worker.getCrashRequested());
    REQUIRE(secondBroker.getTotalCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestWorker,
                 "Worker refuses a configuration that the broker would refuse",
                 "[Worker][testOpenRefused]")
{
    // name that is empty or above 32 bytes
    Worker::WorkerConfiguration emptyName = getConfiguration(Worker::ServiceType::ECHO);
    emptyName.workerName = std::string();
    Worker::Worker emptyNameWorker(context, mockClock, emptyName);
    Reactor::Reactor emptyNameReactor(emptyNameWorker, mockClock);
    REQUIRE_FALSE(emptyNameWorker.open(emptyNameReactor));
    Worker::WorkerConfiguration longName = getConfiguration(Worker::ServiceType::ECHO);
    longName.workerName = std::string(JobqSettings::MAXIMUM_PEER_NAME_SIZE + 1, 'w');
    Worker::Worker longNameWorker(context, mockClock, longName);
    Reactor::Reactor longNameReactor(longNameWorker, mockClock);
    REQUIRE_FALSE(longNameWorker.open(longNameReactor));

    // service that the worker does not know
    Worker::WorkerConfiguration unknownService = getConfiguration(Worker::ServiceType::UNKNOWN);
    Worker::Worker unknownServiceWorker(context, mockClock, unknownService);
    Reactor::Reactor unknownServiceReactor(unknownServiceWorker, mockClock);
    REQUIRE_FALSE(unknownServiceWorker.open(unknownServiceReactor));

    // no broker endpoint
    Worker::WorkerConfiguration noEndpoint = getConfiguration(Worker::ServiceType::ECHO);
    noEndpoint.brokerEndpoints.clear();
    Worker::Worker noEndpointWorker(context, mockClock, noEndpoint);
    Reactor::Reactor noEndpointReactor(noEndpointWorker, mockClock);
    REQUIRE_FALSE(noEndpointWorker.open(noEndpointReactor));

    // credit of zero or above the maximum
    Worker::WorkerConfiguration zeroCredit = getConfiguration(Worker::ServiceType::ECHO);
    zeroCredit.credit = 0;
    Worker::Worker zeroCreditWorker(context, mockClock, zeroCredit);
    Reactor::Reactor zeroCreditReactor(zeroCreditWorker, mockClock);
    REQUIRE_FALSE(zeroCreditWorker.open(zeroCreditReactor));
    Worker::WorkerConfiguration highCredit = getConfiguration(Worker::ServiceType::ECHO);
    highCredit.credit = JobqSettings::MAXIMUM_WORKER_CREDIT + 1;
    Worker::Worker highCreditWorker(context, mockClock, highCredit);
    Reactor::Reactor highCreditReactor(highCreditWorker, mockClock);
    REQUIRE_FALSE(highCreditWorker.open(highCreditReactor));

    // burn period and result size above their maximum
    Worker::WorkerConfiguration longBurn = getConfiguration(Worker::ServiceType::BURN);
    longBurn.burnPeriod = JobqSettings::MAXIMUM_BURN_PERIOD_MSEC + 1ms;
    Worker::Worker longBurnWorker(context, mockClock, longBurn);
    Reactor::Reactor longBurnReactor(longBurnWorker, mockClock);
    REQUIRE_FALSE(longBurnWorker.open(longBurnReactor));
    Worker::WorkerConfiguration hugeResult = getConfiguration(Worker::ServiceType::RENDER);
    hugeResult.resultSize = JobqSettings::MAXIMUM_RESULT_SIZE + 1;
    Worker::Worker hugeResultWorker(context, mockClock, hugeResult);
    Reactor::Reactor hugeResultReactor(hugeResultWorker, mockClock);
    REQUIRE_FALSE(hugeResultWorker.open(hugeResultReactor));

    // endpoint that libzmq does not take
    Worker::WorkerConfiguration badEndpoint = getConfiguration(Worker::ServiceType::ECHO);
    badEndpoint.brokerEndpoints.clear();
    badEndpoint.brokerEndpoints.push_back("nonsense://nowhere");
    Worker::Worker badEndpointWorker(context, mockClock, badEndpoint);
    Reactor::Reactor badEndpointReactor(badEndpointWorker, mockClock);
    REQUIRE_FALSE(badEndpointWorker.open(badEndpointReactor));
    REQUIRE(badEndpointWorker.getEndpoint().empty());

    // nothing reached the broker
    firstBroker.pump();
    REQUIRE(firstBroker.getTotalCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestWorker, "Worker opens only once", "[Worker][testOpenTwice]")
{
    // open the worker twice
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::ECHO));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    REQUIRE_FALSE(worker.open(reactor));
    REQUIRE(reactor.getSocketCount() == static_cast<size_t>(1));

    // only one READY went out
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::READY), 1));
    REQUIRE(waitForBarrier(reactor, firstBroker));
    REQUIRE(firstBroker.getCount(getType(JobqDefinitions::MessageType::READY))
            == static_cast<size_t>(1));
}

TEST_CASE_METHOD(
    TestWorker,
    "Checksum service answers the CRC32 of the payload as decimal text with the dispatch id",
    "[Worker][testChecksum]")
{
    // open the worker and send a job
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::CHECKSUM));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    const std::vector<uint8_t> payload = getBytes("123456789");
    static constexpr uint64_t dispatchId = 0x1122334455667788;
    sendJob(firstBroker, dispatchId, "checksum", payload, 2);

    // the answer carries the dispatch id and the attempt of the job
    REQUIRE(waitForResults(reactor, firstBroker, 1));
    const std::vector<JobqMessages::ResultMessage> results = getResults(firstBroker);
    REQUIRE(results.size() == static_cast<size_t>(1));
    REQUIRE(results.at(0).getValid());
    REQUIRE(results.at(0).getJobId() == dispatchId);
    REQUIRE(results.at(0).getAttempt() == static_cast<uint32_t>(2));
    REQUIRE(results.at(0).getJobqStatusType() == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(results.at(0).getChunkCount() == static_cast<uint64_t>(0));

    // CRC32 of "123456789" is CBF43926
    REQUIRE(getText(results.at(0).getPayload()) == std::to_string(0xCBF43926));
    REQUIRE(worker.getFinishedCount() == static_cast<uint64_t>(1));
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestWorker,
                 "Checksum service answers an empty payload",
                 "[Worker][testChecksumEmpty]")
{
    // the CRC32 of nothing is zero
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::CHECKSUM));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    sendJob(firstBroker, 5, "checksum", std::vector<uint8_t>());
    REQUIRE(waitForResults(reactor, firstBroker, 1));
    const std::vector<JobqMessages::ResultMessage> results = getResults(firstBroker);
    REQUIRE(getText(results.at(0).getPayload()) == "0");
}

TEST_CASE_METHOD(TestWorker, "Echo service answers every payload unchanged", "[Worker][testEcho]")
{
    // open the worker
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::ECHO));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));

    // an empty payload, a text and every byte value
    std::vector<uint8_t> allBytes;
    for (size_t value = 0; value < 256; ++value) {
        allBytes.push_back(static_cast<uint8_t>(value));
    }
    const std::vector<std::vector<uint8_t>> payloads
        = {std::vector<uint8_t>(),
           getBytes("hello"),
           allBytes,
           std::vector<uint8_t>(JobqSettings::MaximumPayloadSize, 0x5A)};
    for (size_t index = 0; index < payloads.size(); ++index) {
        sendJob(firstBroker, 100 + index, "echo", payloads.at(index));
        REQUIRE(waitForResults(reactor, firstBroker, index + 1));
    }

    // the answers come back in order with their ids
    const std::vector<JobqMessages::ResultMessage> results = getResults(firstBroker);
    REQUIRE(results.size() == payloads.size());
    for (size_t index = 0; index < payloads.size(); ++index) {
        REQUIRE(results.at(index).getJobId() == 100 + index);
        REQUIRE(results.at(index).getPayload() == payloads.at(index));
    }
    REQUIRE(worker.getFinishedCount() == static_cast<uint64_t>(payloads.size()));
}

TEST_CASE_METHOD(TestWorker,
                 "Burn service waits for its period without blocking the reactor",
                 "[Worker][testBurn]")
{
    // open the worker with a burn period of half a second
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::BURN);
    workerConfiguration.burnPeriod = 500ms;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    sendJob(firstBroker, 7, "burn", getBytes("twelve bytes"));

    // the job runs and the reactor stays free, a poll returns within its timeout
    REQUIRE(TestSupport::waitFor([this, &reactor, &worker]() {
        step(reactor);
        return worker.getRunningCount() == static_cast<size_t>(1);
    }));
    const std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
    step(reactor);
    REQUIRE(std::chrono::steady_clock::now() - startTime < Settings::POLL_PERIOD_MSEC);
    REQUIRE(getResults(firstBroker).empty());
    REQUIRE(worker.getWorkerStateType() == JobqDefinitions::WorkerStateType::READY);

    // just before the period nothing happens
    mockClock.advanceTime(499ms);
    step(reactor);
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(1));
    REQUIRE(getResults(firstBroker).empty());

    // at the period the answer is the size of the payload
    mockClock.advanceTime(1ms);
    REQUIRE(waitForResults(reactor, firstBroker, 1));
    const std::vector<JobqMessages::ResultMessage> results = getResults(firstBroker);
    REQUIRE(results.at(0).getJobId() == static_cast<uint64_t>(7));
    REQUIRE(getText(results.at(0).getPayload()) == "12");
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(0));
    REQUIRE(worker.getFinishedCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestWorker,
                 "Burn jobs run in parallel up to the credit and the worker is busy at the credit",
                 "[Worker][testBurnCredit]")
{
    // open the worker with the credit of two
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::BURN);
    workerConfiguration.burnPeriod = 200ms;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));

    // three jobs arrive, the third one exceeds the credit and is dropped
    sendJob(firstBroker, 1, "burn", getBytes("a"));
    sendJob(firstBroker, 2, "burn", getBytes("bb"));
    sendJob(firstBroker, 3, "burn", getBytes("ccc"));
    REQUIRE(TestSupport::waitFor([this, &reactor, &worker]() {
        step(reactor);
        return worker.getRunningCount() == static_cast<size_t>(2);
    }));
    REQUIRE(worker.getWorkerStateType() == JobqDefinitions::WorkerStateType::BUSY);

    // both jobs finish together and the worker has credit again
    REQUIRE(advanceUntil(reactor, 100ms, 1000ms, [&worker]() {
        return worker.getFinishedCount() == static_cast<uint64_t>(2);
    }));
    REQUIRE(worker.getWorkerStateType() == JobqDefinitions::WorkerStateType::READY);
    REQUIRE(waitForResults(reactor, firstBroker, 2));

    // the third job was dropped, so nothing else runs or is answered
    REQUIRE(waitForBarrier(reactor, firstBroker));
    const std::vector<JobqMessages::ResultMessage> results = getResults(firstBroker);
    REQUIRE(results.size() == static_cast<size_t>(2));
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestWorker,
                 "Worker ignores a job with a dispatch id that it runs already",
                 "[Worker][testDuplicateDispatch]")
{
    // the same dispatch id twice
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::BURN);
    workerConfiguration.burnPeriod = 200ms;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    sendJob(firstBroker, 9, "burn", getBytes("x"));
    sendJob(firstBroker, 9, "burn", getBytes("x"));
    REQUIRE(TestSupport::waitFor([this, &reactor, &worker]() {
        step(reactor);
        return worker.getRunningCount() == static_cast<size_t>(1);
    }));

    // only one answer comes
    REQUIRE(advanceUntil(reactor, 100ms, 1000ms, [&worker]() {
        return worker.getFinishedCount() == static_cast<uint64_t>(1);
    }));
    REQUIRE(waitForResults(reactor, firstBroker, 1));
    mockClock.advanceTime(1000ms);
    step(reactor);
    REQUIRE(getResults(firstBroker).size() == static_cast<size_t>(1));
    REQUIRE(worker.getFinishedCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestWorker,
                 "Worker refuses a job of another service with WORKER_FAILED",
                 "[Worker][testWrongService]")
{
    // a checksum worker gets an echo job
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::CHECKSUM));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    sendJob(firstBroker, 21, "echo", getBytes("payload"));

    // the broker learns that a retry would fail again
    REQUIRE(waitForResults(reactor, firstBroker, 1));
    const std::vector<JobqMessages::ResultMessage> results = getResults(firstBroker);
    REQUIRE(results.at(0).getJobId() == static_cast<uint64_t>(21));
    REQUIRE(results.at(0).getJobqStatusType() == JobqDefinitions::JobqStatusType::WORKER_FAILED);
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestWorker,
                 "Render service sends a deterministic result in chunks with a trailer",
                 "[Worker][testRender]")
{
    // render three full chunks and a short one
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::RENDER);
    workerConfiguration.resultSize = JobqSettings::ResultChunkSize * 3 + 100;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    const std::vector<uint8_t> payload = getBytes("scene-1");
    sendJob(firstBroker, 31, "render", payload, 3);
    REQUIRE(waitForResults(reactor, firstBroker, 1));

    // four chunks, each an envelope and a data frame of at most the chunk size
    const std::vector<BrokerMessage> chunks = firstBroker.getMessages(
        getType(JobqDefinitions::MessageType::CHUNK));
    REQUIRE(chunks.size() == static_cast<size_t>(4));
    std::vector<uint8_t> received;
    for (size_t index = 0; index < chunks.size(); ++index) {
        const JobqMessages::ChunkMessage chunkMessage(chunks.at(index).body.data(),
                                                      chunks.at(index).body.size());
        REQUIRE(chunkMessage.getValid());
        REQUIRE(chunks.at(index).frameCount == static_cast<size_t>(3));
        REQUIRE(chunkMessage.getJobId() == static_cast<uint64_t>(31));
        REQUIRE(chunkMessage.getAttempt() == static_cast<uint32_t>(3));
        REQUIRE(chunkMessage.getChunkIndex() == index);
        REQUIRE(chunkMessage.getChunkCount() == static_cast<uint64_t>(4));
        REQUIRE(chunks.at(index).data.size() <= JobqSettings::ResultChunkSize);
        received.insert(received.end(),
                        chunks.at(index).data.cbegin(),
                        chunks.at(index).data.cend());
    }
    REQUIRE(chunks.at(3).data.size() == static_cast<size_t>(100));

    // the bytes are the ones that the payload derives
    REQUIRE(received == getExpectedRender(payload, workerConfiguration.resultSize));

    // the trailer carries the count, the size and the CRC32 of the whole result
    const std::vector<JobqMessages::ResultMessage> results = getResults(firstBroker);
    REQUIRE(results.size() == static_cast<size_t>(1));
    REQUIRE(results.at(0).getJobId() == static_cast<uint64_t>(31));
    REQUIRE(results.at(0).getAttempt() == static_cast<uint32_t>(3));
    REQUIRE(results.at(0).getJobqStatusType() == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(results.at(0).getPayload().empty());
    REQUIRE(results.at(0).getChunkCount() == static_cast<uint64_t>(4));
    REQUIRE(results.at(0).getResultSize() == workerConfiguration.resultSize);
    REQUIRE(results.at(0).getResultChecksum() == CRC32::getCRC32(received.data(), received.size()));
    REQUIRE(worker.getFinishedCount() == static_cast<uint64_t>(1));
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestWorker,
                 "Render results of two payloads differ and the same payload gives the same result",
                 "[Worker][testRenderDeterministic]")
{
    // render a result of one chunk three times
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::RENDER);
    workerConfiguration.resultSize = 1000;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    sendJob(firstBroker, 1, "render", getBytes("a"));
    sendJob(firstBroker, 2, "render", getBytes("b"));
    REQUIRE(waitForResults(reactor, firstBroker, 2));
    sendJob(firstBroker, 3, "render", getBytes("a"));
    REQUIRE(waitForResults(reactor, firstBroker, 3));

    // the first and the third job have the same CRC32, the second one differs
    const std::vector<JobqMessages::ResultMessage> results = getResults(firstBroker);
    REQUIRE(results.size() == static_cast<size_t>(3));
    REQUIRE(results.at(0).getResultChecksum() == results.at(2).getResultChecksum());
    REQUIRE_FALSE(results.at(0).getResultChecksum() == results.at(1).getResultChecksum());
    const std::vector<BrokerMessage> chunks = firstBroker.getMessages(
        getType(JobqDefinitions::MessageType::CHUNK));
    REQUIRE(chunks.size() == static_cast<size_t>(3));
    REQUIRE(chunks.at(0).data == chunks.at(2).data);
    REQUIRE_FALSE(chunks.at(0).data == chunks.at(1).data);
}

TEST_CASE_METHOD(TestWorker,
                 "Render never sends more chunks than the credit allows",
                 "[Worker][testRenderCredit]")
{
    // render twenty chunks with room for two jobs
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::RENDER);
    workerConfiguration.resultSize = JobqSettings::ResultChunkSize * 20;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    sendJob(firstBroker, 41, "render", getBytes("big"));

    // the implicit window of eight chunks goes out, then the worker waits
    REQUIRE(waitForCount(reactor,
                         firstBroker,
                         getType(JobqDefinitions::MessageType::CHUNK),
                         JobqSettings::CHUNK_CREDIT_WINDOW));
    REQUIRE(waitForBarrier(reactor, firstBroker));
    const uint16_t chunkType = getType(JobqDefinitions::MessageType::CHUNK);
    REQUIRE(firstBroker.getCount(chunkType)
            == static_cast<size_t>(JobqSettings::CHUNK_CREDIT_WINDOW));
    REQUIRE(getResults(firstBroker).empty());
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(1));

    // a step of credit lets exactly that many chunks go
    sendCredit(firstBroker, 41, 1, JobqSettings::CHUNK_CREDIT_STEP);
    REQUIRE(waitForCount(reactor,
                         firstBroker,
                         chunkType,
                         JobqSettings::CHUNK_CREDIT_WINDOW + JobqSettings::CHUNK_CREDIT_STEP));
    REQUIRE(waitForBarrier(reactor, firstBroker));
    REQUIRE(firstBroker.getCount(chunkType)
            == static_cast<size_t>(JobqSettings::CHUNK_CREDIT_WINDOW
                                   + JobqSettings::CHUNK_CREDIT_STEP));

    // credit of a job that does not run and of another attempt is dropped
    sendCredit(firstBroker, 999, 1, JobqSettings::MAXIMUM_WORKER_CREDIT);
    sendCredit(firstBroker, 41, 7, JobqSettings::MAXIMUM_WORKER_CREDIT);
    sendCredit(firstBroker, 41, 1, 0);
    REQUIRE(waitForBarrier(reactor, firstBroker));
    REQUIRE(firstBroker.getCount(chunkType)
            == static_cast<size_t>(JobqSettings::CHUNK_CREDIT_WINDOW
                                   + JobqSettings::CHUNK_CREDIT_STEP));

    // the rest of the credit finishes the result, the last chunk is the twentieth
    sendCredit(firstBroker, 41, 1, JobqSettings::MAXIMUM_WORKER_CREDIT);
    REQUIRE(waitForResults(reactor, firstBroker, 1));
    REQUIRE(firstBroker.getCount(chunkType) == static_cast<size_t>(20));
    const std::vector<JobqMessages::ResultMessage> results = getResults(firstBroker);
    REQUIRE(results.size() == static_cast<size_t>(1));
    REQUIRE(results.at(0).getChunkCount() == static_cast<uint64_t>(20));
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestWorker, "Render of an empty result answers inline", "[Worker][testRenderEmpty]")
{
    // render nothing
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::RENDER);
    workerConfiguration.resultSize = 0;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    sendJob(firstBroker, 51, "render", getBytes("nothing"));
    REQUIRE(waitForResults(reactor, firstBroker, 1));
    const std::vector<JobqMessages::ResultMessage> results = getResults(firstBroker);
    REQUIRE(results.at(0).getJobqStatusType() == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(results.at(0).getChunkCount() == static_cast<uint64_t>(0));
    REQUIRE(results.at(0).getPayload().empty());
    REQUIRE(firstBroker.getCount(getType(JobqDefinitions::MessageType::CHUNK))
            == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestWorker,
                 "Render gives up a job whose client grants no credit and tells the broker",
                 "[Worker][testRenderStall]")
{
    // render more than the window and never grant credit
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::RENDER);
    workerConfiguration.resultSize = JobqSettings::ResultChunkSize * 10;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    sendJob(firstBroker, 61, "render", getBytes("stall"));
    REQUIRE(waitForCount(reactor,
                         firstBroker,
                         getType(JobqDefinitions::MessageType::CHUNK),
                         JobqSettings::CHUNK_CREDIT_WINDOW));

    // the broker keeps the worker alive, so only the stalled job ends
    REQUIRE(
        advanceUntil(reactor, 1000ms, 2 * JobqSettings::DEFAULT_JOB_TIMEOUT_MSEC, [this, &worker]() {
            sendHeartbeat(firstBroker);
            return worker.getRunningCount() == static_cast<size_t>(0);
        }));
    REQUIRE(waitForResults(reactor, firstBroker, 1));
    const std::vector<JobqMessages::ResultMessage> results = getResults(firstBroker);
    REQUIRE(results.at(0).getJobqStatusType() == JobqDefinitions::JobqStatusType::WORKER_FAILED);
    REQUIRE(results.at(0).getJobId() == static_cast<uint64_t>(61));
    REQUIRE(worker.getReconnectCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestWorker,
                 "Worker sends a heartbeat every period and none before",
                 "[Worker][testHeartbeat]")
{
    // open the worker
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::ECHO));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::READY), 1));

    // just before the period there is none
    mockClock.advanceTime(JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC - 1ms);
    REQUIRE(waitForBarrier(reactor, firstBroker));
    REQUIRE(firstBroker.getCount(getHeartbeatType()) == static_cast<size_t>(0));

    // at the period the first one goes out
    mockClock.advanceTime(1ms);
    REQUIRE(waitForCount(reactor, firstBroker, getHeartbeatType(), 1));

    // the heartbeats carry the name of the worker and a counter that grows
    for (size_t index = 2; index <= 4; ++index) {
        mockClock.advanceTime(JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC);
        sendHeartbeat(firstBroker);
        REQUIRE(waitForCount(reactor, firstBroker, getHeartbeatType(), index));
    }
    const std::vector<BrokerMessage> heartbeats = firstBroker.getMessages(getHeartbeatType());
    for (size_t index = 0; index < heartbeats.size(); ++index) {
        const ControlMessages::HeartbeatMessage heartbeatMessage(heartbeats.at(index).body.data(),
                                                                 heartbeats.at(index).body.size());
        REQUIRE(heartbeatMessage.getValid());
        REQUIRE(heartbeatMessage.getName() == std::string(WorkerName));
        REQUIRE(heartbeatMessage.getHeartbeatCounter() == static_cast<uint64_t>(index + 1));
    }
    REQUIRE(worker.getReconnectCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestWorker,
                 "Heartbeats of the broker keep the worker connected beyond the silence timeout",
                 "[Worker][testBrokerAlive]")
{
    // open the worker and let three silence timeouts pass with a heartbeat of the broker every second
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::ECHO, true));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    const std::chrono::milliseconds endTime = mockClock.getTime()
                                              + 3 * JobqSettings::BROKER_SILENCE_TIMEOUT_MSEC;
    REQUIRE(advanceUntil(reactor, 500ms, 20000ms, [this, endTime]() {
        sendHeartbeat(firstBroker);
        return mockClock.getTime() >= endTime;
    }));

    // the worker never left the first broker
    REQUIRE(worker.getReconnectCount() == static_cast<uint64_t>(0));
    REQUIRE(worker.getEndpoint() == firstEndpoint);
    REQUIRE(worker.getWorkerStateType() == JobqDefinitions::WorkerStateType::READY);
    REQUIRE(secondBroker.getTotalCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestWorker,
                 "Silent broker makes the worker suspect and then reconnect to the next endpoint",
                 "[Worker][testReconnect]")
{
    // open the worker with two brokers, the first one never answers
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::BURN,
                                                                       true);
    workerConfiguration.burnPeriod = 60s;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    sendJob(firstBroker, 71, "burn", getBytes("lost"));
    REQUIRE(TestSupport::waitFor([this, &reactor, &worker]() {
        step(reactor);
        return worker.getRunningCount() == static_cast<size_t>(1);
    }));

    // after more than a heartbeat period of silence the worker is suspect
    REQUIRE(advanceUntil(reactor, 250ms, 5000ms, [&worker]() {
        return worker.getWorkerStateType() == JobqDefinitions::WorkerStateType::SUSPECT;
    }));
    REQUIRE(secondBroker.getTotalCount() == static_cast<size_t>(0));

    // after the silence timeout it registers at the second broker
    REQUIRE(advanceUntil(reactor, 250ms, 10000ms, [this]() {
        return secondBroker.getCount(getType(JobqDefinitions::MessageType::READY))
               == static_cast<size_t>(1);
    }));
    REQUIRE(worker.getReconnectCount() == static_cast<uint64_t>(1));
    REQUIRE(worker.getEndpoint() == secondEndpoint);
    REQUIRE(worker.getWorkerStateType() == JobqDefinitions::WorkerStateType::READY);

    // the job of the lost broker is dropped, the broker requeues it
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(0));
    const std::vector<BrokerMessage> readyMessages = secondBroker.getMessages(
        getType(JobqDefinitions::MessageType::READY));
    REQUIRE(readyMessages.at(0).workerName == std::string(WorkerName));
    const JobqMessages::ReadyMessage readyMessage(readyMessages.at(0).body.data(),
                                                  readyMessages.at(0).body.size());
    REQUIRE(readyMessage.getValid());
    REQUIRE(readyMessage.getService() == "burn");
    REQUIRE_FALSE(worker.getExhausted());

    // a job of the new broker runs as usual
    sendJob(secondBroker, 72, "burn", getBytes("new"));
    REQUIRE(TestSupport::waitFor([this, &reactor, &worker]() {
        step(reactor);
        return worker.getRunningCount() == static_cast<size_t>(1);
    }));
}

TEST_CASE_METHOD(TestWorker,
                 "Worker with one endpoint reconnects to the same broker",
                 "[Worker][testReconnectSameEndpoint]")
{
    // open the worker with one broker that stays silent
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::ECHO));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    REQUIRE(advanceUntil(reactor, 250ms, 10000ms, [this]() {
        return firstBroker.getCount(getType(JobqDefinitions::MessageType::READY))
               == static_cast<size_t>(2);
    }));
    REQUIRE(worker.getReconnectCount() == static_cast<uint64_t>(1));
    REQUIRE(worker.getEndpoint() == firstEndpoint);
}

TEST_CASE_METHOD(TestWorker,
                 "Worker gives up with a report after its reconnects are used and never loops",
                 "[Worker][testExhausted]")
{
    // open the worker with two silent brokers
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::ECHO, true));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    REQUIRE(advanceUntil(reactor, 250ms, 120000ms, [&worker]() { return worker.getExhausted(); }));

    // the maximum of retries went out, round robin over the endpoints
    REQUIRE(worker.getWorkerStateType() == JobqDefinitions::WorkerStateType::EXPIRED);
    REQUIRE(worker.getReconnectCount() == static_cast<uint64_t>(Settings::MAXIMUM_RETRY_COUNT));
    const RetryReport::RetryReport retryReport = worker.getRetryReport();
    REQUIRE(retryReport.attemptCount == Settings::MAXIMUM_RETRY_COUNT + 1);
    REQUIRE(retryReport.lastRequestStatusType == Definitions::RequestStatusType::EXHAUSTED);
    REQUIRE(retryReport.endpoints
            == std::vector<std::string>{firstEndpoint,
                                        secondEndpoint,
                                        firstEndpoint,
                                        secondEndpoint,
                                        firstEndpoint});
    REQUIRE(retryReport.waitedTime > JobqSettings::BROKER_SILENCE_TIMEOUT_MSEC);
    REQUIRE(retryReport.lastAttemptTime > retryReport.firstAttemptTime);
    REQUIRE(firstBroker.getCount(getType(JobqDefinitions::MessageType::READY))
            == static_cast<size_t>(3));
    REQUIRE(secondBroker.getCount(getType(JobqDefinitions::MessageType::READY))
            == static_cast<size_t>(2));

    // nothing more happens, however long the clock runs
    const size_t firstTotal = firstBroker.getTotalCount();
    const size_t secondTotal = secondBroker.getTotalCount();
    for (size_t index = 0; index < 20; ++index) {
        mockClock.advanceTime(JobqSettings::BROKER_SILENCE_TIMEOUT_MSEC);
        step(reactor);
    }
    REQUIRE(worker.getReconnectCount() == static_cast<uint64_t>(Settings::MAXIMUM_RETRY_COUNT));
    REQUIRE(firstBroker.getTotalCount() == firstTotal);
    REQUIRE(secondBroker.getTotalCount() == secondTotal);
    REQUIRE(worker.getExhausted());
}

TEST_CASE_METHOD(
    TestWorker,
    "Message of the broker ends a reconnect cycle and gives the worker its retries back",
    "[Worker][testReconnectRecovered]")
{
    // open the worker with two brokers, the brokers stay silent until the second reconnect
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::ECHO, true));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    REQUIRE(advanceUntil(reactor, 250ms, 60000ms, [&worker]() {
        return worker.getReconnectCount() == static_cast<uint64_t>(2);
    }));

    // a heartbeat of the broker that holds the worker now proves it
    REQUIRE(worker.getEndpoint() == firstEndpoint);
    sendHeartbeat(firstBroker);
    REQUIRE(waitForBarrier(reactor, firstBroker));

    // three more silent cycles pass, without the heartbeat the retries would be gone
    REQUIRE(advanceUntil(reactor, 250ms, 120000ms, [&worker]() {
        return worker.getReconnectCount() == static_cast<uint64_t>(5) || worker.getExhausted();
    }));
    REQUIRE_FALSE(worker.getExhausted());
    REQUIRE(worker.getReconnectCount() == static_cast<uint64_t>(5));
}

TEST_CASE_METHOD(TestWorker,
                 "DISCONNECT with UNKNOWN_WORKER makes the worker register again and drop its jobs",
                 "[Worker][testDisconnectUnknownWorker]")
{
    // open the worker with a running burn job
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::BURN);
    workerConfiguration.burnPeriod = 10s;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    sendJob(firstBroker, 81, "burn", getBytes("x"));
    REQUIRE(TestSupport::waitFor([this, &reactor, &worker]() {
        step(reactor);
        return worker.getRunningCount() == static_cast<size_t>(1);
    }));

    // the broker forgot the worker
    sendDisconnect(firstBroker, JobqDefinitions::JobqStatusType::UNKNOWN_WORKER);
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::READY), 2));

    // the same connection carries the second READY and the worker goes on
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(0));
    REQUIRE(worker.getReconnectCount() == static_cast<uint64_t>(0));
    REQUIRE_FALSE(worker.getExhausted());
    REQUIRE(worker.getEndpoint() == firstEndpoint);
    sendJob(firstBroker, 82, "burn", getBytes("y"));
    REQUIRE(TestSupport::waitFor([this, &reactor, &worker]() {
        step(reactor);
        return worker.getRunningCount() == static_cast<size_t>(1);
    }));
}

TEST_CASE_METHOD(
    TestWorker,
    "Refusal of a message sent before the new READY does not register the worker twice",
    "[Worker][testDisconnectUnknownStale]")
{
    // open the worker with a running burn job, the job proves the registration
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::BURN);
    workerConfiguration.burnPeriod = 10s;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    sendJob(firstBroker, 81, "burn", getBytes("x"));
    REQUIRE(TestSupport::waitFor([this, &reactor, &worker]() {
        step(reactor);
        return worker.getRunningCount() == static_cast<size_t>(1);
    }));

    // the broker forgot the worker and refuses a heartbeat that left before the new READY too
    const uint16_t readyType = getType(JobqDefinitions::MessageType::READY);
    sendDisconnect(firstBroker, JobqDefinitions::JobqStatusType::UNKNOWN_WORKER);
    sendDisconnect(firstBroker, JobqDefinitions::JobqStatusType::UNKNOWN_WORKER);
    REQUIRE(waitForBarrier(reactor, firstBroker));
    REQUIRE(firstBroker.getCount(readyType) == static_cast<size_t>(2));
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(0));

    // a refusal after the confirmation is a new loss, and so is one after an unconfirmed heartbeat period
    sendDisconnect(firstBroker, JobqDefinitions::JobqStatusType::UNKNOWN_WORKER);
    REQUIRE(waitForCount(reactor, firstBroker, readyType, 3));
    mockClock.advanceTime(JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC);
    sendDisconnect(firstBroker, JobqDefinitions::JobqStatusType::UNKNOWN_WORKER);
    REQUIRE(waitForCount(reactor, firstBroker, readyType, 4));
    REQUIRE(worker.getReconnectCount() == static_cast<uint64_t>(0));
    REQUIRE_FALSE(worker.getExhausted());
}

TEST_CASE_METHOD(TestWorker,
                 "DISCONNECT with NOT_ACTIVE or DRAINING moves the worker to the next endpoint",
                 "[Worker][testDisconnectNotActive]")
{
    // the first broker is the passive one of its pair
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::ECHO, true));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::READY), 1));
    sendDisconnect(firstBroker, JobqDefinitions::JobqStatusType::NOT_ACTIVE);

    // the worker registers at the second broker after the delay of its policy
    REQUIRE(advanceUntil(reactor, 100ms, 5000ms, [this]() {
        return secondBroker.getCount(getType(JobqDefinitions::MessageType::READY))
               == static_cast<size_t>(1);
    }));
    REQUIRE(worker.getEndpoint() == secondEndpoint);
    REQUIRE(worker.getReconnectCount() == static_cast<uint64_t>(1));
    REQUIRE_FALSE(worker.getExhausted());

    // a broker that drains sends the worker back to the first one
    sendDisconnect(secondBroker, JobqDefinitions::JobqStatusType::DRAINING);
    REQUIRE(advanceUntil(reactor, 100ms, 5000ms, [this]() {
        return firstBroker.getCount(getType(JobqDefinitions::MessageType::READY))
               == static_cast<size_t>(2);
    }));
    REQUIRE(worker.getEndpoint() == firstEndpoint);
}

TEST_CASE_METHOD(TestWorker,
                 "Two passive brokers cannot keep the worker in an endless loop",
                 "[Worker][testDisconnectLoopBounded]")
{
    // both brokers answer every READY with NOT_ACTIVE
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::ECHO, true));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    size_t firstAnsweredCount = 0;
    size_t secondAnsweredCount = 0;
    REQUIRE(advanceUntil(reactor,
                         100ms,
                         120000ms,
                         [this, &worker, &firstAnsweredCount, &secondAnsweredCount]() {
                             // every READY of a broker gets a refusal
                             const uint16_t readyType = getType(JobqDefinitions::MessageType::READY);
                             if (firstBroker.getCount(readyType) > firstAnsweredCount) {
                                 firstAnsweredCount = firstBroker.getCount(readyType);
                                 sendDisconnect(firstBroker,
                                                JobqDefinitions::JobqStatusType::NOT_ACTIVE);
                             }
                             if (secondBroker.getCount(readyType) > secondAnsweredCount) {
                                 secondAnsweredCount = secondBroker.getCount(readyType);
                                 sendDisconnect(secondBroker,
                                                JobqDefinitions::JobqStatusType::NOT_ACTIVE);
                             }
                             return worker.getExhausted();
                         }));
    REQUIRE(worker.getRetryReport().attemptCount == Settings::MAXIMUM_RETRY_COUNT + 1);
}

TEST_CASE_METHOD(TestWorker,
                 "Refusals of the broker stop the worker at once with a report and no retry",
                 "[Worker][testDisconnectRefused]")
{
    // every final refusal
    static const std::vector<JobqDefinitions::JobqStatusType> refusals
        = {JobqDefinitions::JobqStatusType::NOT_AUTHORISED,
           JobqDefinitions::JobqStatusType::UNSUPPORTED_VERSION,
           JobqDefinitions::JobqStatusType::TOO_MANY_SERVICES,
           JobqDefinitions::JobqStatusType::INVALID_HEADER};
    for (size_t index = 0; index < refusals.size(); ++index) {
        // open the worker and let the broker refuse it
        Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::ECHO, true));
        Reactor::Reactor reactor(worker, mockClock);
        REQUIRE(worker.open(reactor));
        REQUIRE(waitForCount(reactor,
                             firstBroker,
                             getType(JobqDefinitions::MessageType::READY),
                             index + 1));
        sendDisconnect(firstBroker, refusals.at(index));
        REQUIRE(TestSupport::waitFor([this, &reactor, &worker]() {
            step(reactor);
            return worker.getExhausted();
        }));

        // the report says that the broker refused, nothing is tried again
        const RetryReport::RetryReport retryReport = worker.getRetryReport();
        REQUIRE(retryReport.attemptCount == static_cast<uint32_t>(1));
        REQUIRE(retryReport.lastRequestStatusType == Definitions::RequestStatusType::REJECTED);
        REQUIRE(retryReport.endpoints == std::vector<std::string>{firstEndpoint});
        REQUIRE(worker.getWorkerStateType() == JobqDefinitions::WorkerStateType::EXPIRED);
        for (size_t round = 0; round < 10; ++round) {
            mockClock.advanceTime(JobqSettings::BROKER_SILENCE_TIMEOUT_MSEC);
            step(reactor);
        }
        REQUIRE(worker.getReconnectCount() == static_cast<uint64_t>(0));
        REQUIRE(firstBroker.getCount(getType(JobqDefinitions::MessageType::READY))
                == static_cast<size_t>(index + 1));
        REQUIRE(secondBroker.getTotalCount() == static_cast<size_t>(0));
    }
}

TEST_CASE_METHOD(TestWorker,
                 "Drain of an idle worker sends DISCONNECT DRAINING at once",
                 "[Worker][testDrainIdle]")
{
    // open the worker and drain it
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::ECHO));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    REQUIRE_FALSE(worker.getDrained());
    worker.startDrain();
    REQUIRE(worker.getDrained());

    // the broker gets the reason
    REQUIRE(
        waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::DISCONNECT), 1));
    const std::vector<BrokerMessage> disconnects = firstBroker.getMessages(
        getType(JobqDefinitions::MessageType::DISCONNECT));
    const JobqMessages::DisconnectMessage disconnectMessage(disconnects.at(0).body.data(),
                                                            disconnects.at(0).body.size());
    REQUIRE(disconnectMessage.getValid());
    REQUIRE(disconnectMessage.getJobqStatusType() == JobqDefinitions::JobqStatusType::DRAINING);

    // a second drain and later time change nothing
    worker.startDrain();
    mockClock.advanceTime(10s);
    step(reactor);
    REQUIRE(firstBroker.getCount(getType(JobqDefinitions::MessageType::DISCONNECT))
            == static_cast<size_t>(1));
    REQUIRE(firstBroker.getCount(getHeartbeatType()) == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestWorker,
                 "Drain takes no new job and finishes the running one before DISCONNECT",
                 "[Worker][testDrain]")
{
    // open the worker with a running burn job
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::BURN);
    workerConfiguration.burnPeriod = 2s;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    sendJob(firstBroker, 91, "burn", getBytes("running"));
    REQUIRE(TestSupport::waitFor([this, &reactor, &worker]() {
        step(reactor);
        return worker.getRunningCount() == static_cast<size_t>(1);
    }));

    // drain: the running job stays and a new job is ignored
    worker.startDrain();
    REQUIRE_FALSE(worker.getDrained());
    sendJob(firstBroker, 92, "burn", getBytes("late"));
    step(reactor);
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(1));

    // the job finishes, then DISCONNECT follows its result
    REQUIRE(advanceUntil(reactor, 250ms, 5000ms, [&worker]() { return worker.getDrained(); }));
    REQUIRE(
        waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::DISCONNECT), 1));
    const std::vector<JobqMessages::ResultMessage> results = getResults(firstBroker);
    REQUIRE(results.size() == static_cast<size_t>(1));
    REQUIRE(results.at(0).getJobId() == static_cast<uint64_t>(91));
    REQUIRE(worker.getFinishedCount() == static_cast<uint64_t>(1));
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestWorker,
                 "Drain ends at its timeout and drops the jobs that do not finish",
                 "[Worker][testDrainTimeout]")
{
    // open the worker with a burn job that outlasts the drain
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::BURN);
    workerConfiguration.burnPeriod = 10 * JobqSettings::DRAIN_TIMEOUT_MSEC;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    sendJob(firstBroker, 93, "burn", getBytes("long"));
    REQUIRE(TestSupport::waitFor([this, &reactor, &worker]() {
        step(reactor);
        return worker.getRunningCount() == static_cast<size_t>(1);
    }));
    worker.startDrain();

    // the broker keeps the worker alive and the timeout ends the drain
    REQUIRE(advanceUntil(reactor, 1000ms, 2 * JobqSettings::DRAIN_TIMEOUT_MSEC, [this, &worker]() {
        sendHeartbeat(firstBroker);
        return worker.getDrained();
    }));
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(0));
    REQUIRE(
        waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::DISCONNECT), 1));
    REQUIRE(getResults(firstBroker).empty());
}

TEST_CASE_METHOD(TestWorker,
                 "Crash payload sets the crash request and the worker answers nothing more",
                 "[Worker][testCrash]")
{
    // open the worker with a crash payload
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::ECHO);
    workerConfiguration.crashPayload = "poison";
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));

    // an ordinary payload is answered
    sendJob(firstBroker, 1, "echo", getBytes("fine"));
    REQUIRE(waitForResults(reactor, firstBroker, 1));
    REQUIRE_FALSE(worker.getCrashRequested());

    // a payload that only starts like the crash payload is answered too
    sendJob(firstBroker, 2, "echo", getBytes("poisoned"));
    REQUIRE(waitForResults(reactor, firstBroker, 2));
    REQUIRE_FALSE(worker.getCrashRequested());

    // the crash payload is not answered, the program exits at once
    sendJob(firstBroker, 3, "echo", getBytes("poison"));
    REQUIRE(TestSupport::waitFor([this, &reactor, &worker]() {
        step(reactor);
        return worker.getCrashRequested();
    }));
    sendJob(firstBroker, 4, "echo", getBytes("after"));
    mockClock.advanceTime(10s);
    step(reactor);
    step(reactor);
    REQUIRE(getResults(firstBroker).size() == static_cast<size_t>(2));
    REQUIRE(firstBroker.getCount(getHeartbeatType()) == static_cast<size_t>(0));

    // closing after a crash leaves at once
    worker.close();
    REQUIRE(worker.getEndpoint().empty());
    REQUIRE(worker.getCrashRequested());
}

TEST_CASE_METHOD(
    TestWorker,
    "Worker of protocol version 1 registers with it and reads a header with unknown keys",
    "[Worker][testProtocolVersionOne]")
{
    // open the worker with the old protocol version
    Worker::WorkerConfiguration workerConfiguration = getConfiguration(Worker::ServiceType::ECHO);
    workerConfiguration.protocolVersion = 1;
    Worker::Worker worker(context, mockClock, workerConfiguration);
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::READY), 1));
    const std::vector<BrokerMessage> readyMessages = firstBroker.getMessages(
        getType(JobqDefinitions::MessageType::READY));
    const JobqMessages::ReadyMessage readyMessage(readyMessages.at(0).body.data(),
                                                  readyMessages.at(0).body.size());
    REQUIRE(readyMessage.getProtocolVersion() == static_cast<uint8_t>(1));

    // a newer broker adds a key that the worker does not know, and leaves the others out
    msgpack::sbuffer buffer;
    msgpack::packer<msgpack::sbuffer> packer(buffer);
    packer.pack_array(JobqDefinitions::JOB_FIELD_COUNT);
    packer.pack_uint64(77);
    packer.pack_map(2);
    packer.pack(std::string("service"));
    packer.pack(std::string("echo"));
    packer.pack(std::string("future-key"));
    packer.pack_uint32(12345);
    const std::vector<uint8_t> payload = getBytes("v1 payload");
    packer.pack_bin(static_cast<uint32_t>(payload.size()));
    packer.pack_bin_body(reinterpret_cast<const char *>(payload.data()),
                         static_cast<uint32_t>(payload.size()));
    firstBroker.sendMessage(std::string(WorkerName),
                            getType(JobqDefinitions::MessageType::JOB),
                            std::vector<uint8_t>(reinterpret_cast<const uint8_t *>(buffer.data()),
                                                 reinterpret_cast<const uint8_t *>(buffer.data())
                                                     + buffer.size()));

    // the job runs with the defaults of the missing keys
    REQUIRE(waitForResults(reactor, firstBroker, 1));
    const std::vector<JobqMessages::ResultMessage> results = getResults(firstBroker);
    REQUIRE(results.at(0).getJobId() == static_cast<uint64_t>(77));
    REQUIRE(results.at(0).getAttempt() == static_cast<uint32_t>(1));
    REQUIRE(results.at(0).getPayload() == payload);
}

TEST_CASE_METHOD(TestWorker,
                 "Worker drops malformed messages and keeps working",
                 "[Worker][testMalformed]")
{
    // open the worker
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::ECHO));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));

    // send two frames, garbage, broken bodies of JOB, CREDIT and DISCONNECT and a type that a worker never gets
    firstBroker.sendFrames(std::string(WorkerName), {{1, 2, 3}, {4, 5}});
    firstBroker.sendFrames(std::string(WorkerName), {{0xC1, 0xC1, 0xC1}});
    firstBroker.sendMessage(std::string(WorkerName),
                            getType(JobqDefinitions::MessageType::JOB),
                            {0x90});
    firstBroker.sendMessage(std::string(WorkerName),
                            getType(JobqDefinitions::MessageType::CREDIT),
                            {0x91});
    firstBroker.sendMessage(std::string(WorkerName),
                            getType(JobqDefinitions::MessageType::DISCONNECT),
                            {0xC0});
    firstBroker.sendMessage(std::string(WorkerName),
                            getType(JobqDefinitions::MessageType::STATISTICS),
                            {0x90});

    // the next job is answered and the worker still lives
    sendJob(firstBroker, 5, "echo", getBytes("still here"));
    REQUIRE(waitForResults(reactor, firstBroker, 1));
    REQUIRE(getResults(firstBroker).at(0).getPayload() == getBytes("still here"));
    REQUIRE(worker.getReconnectCount() == static_cast<uint64_t>(0));
    REQUIRE_FALSE(worker.getExhausted());
    REQUIRE(worker.getWorkerStateType() == JobqDefinitions::WorkerStateType::READY);
}

TEST_CASE_METHOD(TestWorker,
                 "Closed worker has no endpoint and closes again without harm",
                 "[Worker][testClose]")
{
    // close the worker
    Worker::Worker worker(context, mockClock, getConfiguration(Worker::ServiceType::ECHO));
    Reactor::Reactor reactor(worker, mockClock);
    REQUIRE(worker.open(reactor));
    REQUIRE(worker.getEndpoint() == firstEndpoint);
    worker.close();
    REQUIRE(worker.getEndpoint().empty());
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(0));

    // a second close does nothing
    worker.close();
    REQUIRE(worker.getEndpoint().empty());
}
