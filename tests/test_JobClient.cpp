#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/jobq/include/JobClient.h"
#include "../apps/jobq/include/JobClientHandler.h"
#include "../apps/jobq/include/JobqDefinitions.h"
#include "../apps/jobq/include/JobqMessages.h"
#include "../apps/jobq/include/JobqSettings.h"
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

struct BrokerMessage
{
    std::string clientName;    // name of the client in the message, else the name of its connection
    uint16_t messageType = 0;  // message type of the envelope
    uint64_t requestId = 0;    // request id of the envelope
    std::vector<uint8_t> body; // body of the envelope
};

struct ReceivedChunk
{
    uint64_t jobId = 0;        // job id of the chunk
    uint32_t attempt = 0;      // attempt of the chunk
    uint64_t chunkIndex = 0;   // index of the chunk
    std::vector<uint8_t> data; // copy of the data of the chunk
};

struct ReceivedFailure
{
    uint64_t jobId = 0; // job id of the failure
    JobqDefinitions::JobqStatusType jobqStatusType
        = JobqDefinitions::JobqStatusType::UNKNOWN; // reason
    std::string reasonText;                         // reason as text
};

class MockBroker final
{
public:
    /*
     * Mock broker on a ROUTER that records what the clients send and answers on demand.
     */
    MockBroker(Context::Context &context, const Clock::Clock &clock, const std::string &name)
        : clock(clock)
        , socket(context, Definitions::SocketType::ROUTER, name)
        , messages()
        , autoResult(false)
        , clientNames()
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
     * Open the socket and bind it, a client that connects again is found by the name in its messages.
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
     * Record every waiting message of the clients, and answer submissions at once in the automatic mode.
     */
    void pump()
    {
        // receive without waiting
        std::vector<zmq::message_t> frames;
        while (this->socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            // message must be a routing id and an envelope
            if (frames.size() != 2) {
                continue;
            }
            Envelope::Envelope envelope;
            if (Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                       frames.at(1).size(),
                                       envelope)
                != Definitions::MessageStatusType::DECODED) {
                continue;
            }
            BrokerMessage brokerMessage;
            const std::string routingId(static_cast<const char *>(frames.at(0).data()),
                                        frames.at(0).size());
            brokerMessage.messageType = envelope.getMessageType();
            brokerMessage.requestId = envelope.getRequestId();
            brokerMessage.body = envelope.getBody();
            brokerMessage.clientName = this->getClientName(routingId, brokerMessage);
            this->messages.push_back(brokerMessage);

            // the automatic mode accepts a submission and answers it with its payload
            if (this->autoResult
                && brokerMessage.messageType
                       == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::SUBMIT)) {
                const JobqMessages::SubmitRequest submitRequest(brokerMessage.body.data(),
                                                                brokerMessage.body.size());
                const JobqMessages::AcceptedResponse acceptedResponse(submitRequest.getJobId(), 1);
                this->sendMessage(brokerMessage.clientName,
                                  JobqDefinitions::fromMessageType(
                                      JobqDefinitions::MessageType::ACCEPTED),
                                  brokerMessage.requestId,
                                  acceptedResponse.getBytes());
                const JobqMessages::ResultMessage
                    resultMessage(submitRequest.getJobId(),
                                  1,
                                  JobqDefinitions::JobqStatusType::DONE,
                                  submitRequest.getPayload(),
                                  0,
                                  submitRequest.getPayload().size(),
                                  CRC32::getCRC32(submitRequest.getPayload().data(),
                                                  submitRequest.getPayload().size()));
                this->sendMessage(brokerMessage.clientName,
                                  JobqDefinitions::fromMessageType(
                                      JobqDefinitions::MessageType::RESULT),
                                  0,
                                  resultMessage.getBytes());
            }
        }
    }

    /*
     * Send an envelope to a client.
     */
    void sendMessage(const std::string &clientName,
                     const uint16_t messageType,
                     const uint64_t requestId,
                     const std::vector<uint8_t> &body)
    {
        // build the frames: routing id of the latest connection of the client and envelope
        const Envelope::Envelope envelope(messageType, requestId, this->clock.getWallTime(), body);
        const std::string routingId = this->getRoutingId(clientName);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(routingId.data(), routingId.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(this->socket.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Send a chunk, an envelope and a data frame, to a client.
     */
    void sendChunk(const std::string &clientName,
                   const JobqMessages::ChunkMessage &chunkMessage,
                   const std::vector<uint8_t> &data)
    {
        // build the frames: routing id, envelope and data
        const Envelope::Envelope envelope(JobqDefinitions::fromMessageType(
                                              JobqDefinitions::MessageType::CHUNK),
                                          0,
                                          this->clock.getWallTime(),
                                          chunkMessage.getBytes());
        const std::string routingId = this->getRoutingId(clientName);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(routingId.data(), routingId.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        frames.emplace_back(data.data(), data.size());
        REQUIRE(this->socket.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Send raw frames to a client after the routing id of its latest connection.
     */
    void sendFrames(const std::string &clientName, const std::vector<std::vector<uint8_t>> &parts)
    {
        // build the frames: routing id and the parts
        const std::string routingId = this->getRoutingId(clientName);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(routingId.data(), routingId.size());
        std::for_each(parts.cbegin(), parts.cend(), [&frames](const std::vector<uint8_t> &part) {
            frames.emplace_back(part.data(), part.size());
        });
        REQUIRE(this->socket.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Get the name of the client of a message: the name of a SUBMIT or a HEARTBEAT, else the name of its connection.
     * A named message gives the connection to its name, as the broker does.
     */
    [[nodiscard]] std::string getClientName(const std::string &routingId,
                                            const BrokerMessage &brokerMessage)
    {
        // the name in the message
        std::string clientName;
        if (brokerMessage.messageType
            == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::SUBMIT)) {
            clientName = JobqMessages::SubmitRequest(brokerMessage.body.data(),
                                                     brokerMessage.body.size())
                             .getClientName();
        }
        if (brokerMessage.messageType
            == Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT)) {
            clientName = ControlMessages::HeartbeatMessage(brokerMessage.body.data(),
                                                           brokerMessage.body.size())
                             .getName();
        }

        // a named message moves the name to its connection, any other one keeps the name of the connection
        if (clientName.empty()) {
            const std::map<std::string, std::string>::const_iterator iterator
                = this->clientNames.find(routingId);
            if (iterator != this->clientNames.cend()) {
                return iterator->second;
            }
            this->routingIds[routingId] = routingId;
            return routingId;
        }
        this->clientNames[routingId] = clientName;
        this->routingIds[clientName] = routingId;
        return clientName;
    }

    /*
     * Get the routing id of the latest connection of a client name, the name itself for a connection without one.
     */
    [[nodiscard]] std::string getRoutingId(const std::string &clientName)
    {
        // a client that named itself since the last pump is known after one more
        if (this->routingIds.count(clientName) == 0) {
            this->pump();
        }

        // name must be found, else it is the routing id of a connection without a name
        const std::map<std::string, std::string>::const_iterator iterator = this->routingIds.find(
            clientName);
        if (iterator == this->routingIds.cend()) {
            return clientName;
        }

        // expose the routing id
        return iterator->second;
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

    /*
     * Set whether the broker accepts every submission and answers it with its payload.
     */
    void setAutoResult(const bool autoResult)
    {
        // set the flag
        this->autoResult = autoResult;
    }

private:
    const Clock::Clock &clock;                      // reference for clock
    Socket::Socket socket;                          // ROUTER socket of the broker
    std::vector<BrokerMessage> messages;            // messages in their order
    bool autoResult;                                // broker accepts and answers every submission
    std::map<std::string, std::string> clientNames; // name of every connection by its routing id
    std::map<std::string, std::string> routingIds; // routing id of the latest connection of every name
};

class MockJobClientHandler final : public JobClientHandler::JobClientHandler
{
public:
    /*
     * Mock handler that records every call, and may submit another job from inside a result.
     */
    MockJobClientHandler()
        : JobClientHandler::JobClientHandler()
        , accepted()
        , chunks()
        , results()
        , failures()
        , callCount(0)
        , followUpClient(nullptr)
        , followUpStatusType(JobqDefinitions::JobqStatusType::UNKNOWN)
        , followUpJobId(0)
    {}
    ~MockJobClientHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockJobClientHandler(const MockJobClientHandler &) = delete;
    MockJobClientHandler &operator=(const MockJobClientHandler &) = delete;

    // delete move constructor and move assignment operator
    MockJobClientHandler(MockJobClientHandler &&) = delete;
    MockJobClientHandler &operator=(MockJobClientHandler &&) = delete;

public:
    /*
     * Keep track of the acceptance.
     */
    void onAcceptedJob(const uint64_t jobId, const uint64_t queuedCount) final
    {
        // keep track of the call
        this->accepted.push_back(std::make_pair(jobId, queuedCount));
        ++this->callCount;
    }

    /*
     * Keep track of the chunk with a copy of its data.
     */
    void onReceivedChunk(const uint64_t jobId,
                         const uint32_t attempt,
                         const uint64_t chunkIndex,
                         const uint8_t *data,
                         const size_t size) final
    {
        // keep track of the call
        ReceivedChunk receivedChunk;
        receivedChunk.jobId = jobId;
        receivedChunk.attempt = attempt;
        receivedChunk.chunkIndex = chunkIndex;
        receivedChunk.data = std::vector<uint8_t>(data, data + size);
        this->chunks.push_back(receivedChunk);
        ++this->callCount;
    }

    /*
     * Keep track of the result and submit the follow-up job of a test that asks for one.
     */
    void onReceivedResult(const uint64_t jobId,
                          const JobqMessages::ResultMessage &resultMessage) final
    {
        // keep track of the call
        this->results.push_back(std::make_pair(jobId, resultMessage));
        ++this->callCount;

        // submit from inside the callback once
        if (this->followUpClient != nullptr) {
            JobClient::JobClient *client = this->followUpClient;
            this->followUpClient = nullptr;
            JobqMessages::JobHeader jobHeader;
            jobHeader.service = "followup";
            uint64_t followUpJobId = 0;
            this->followUpStatusType = client->submitJob(jobHeader,
                                                         std::vector<uint8_t>(),
                                                         followUpJobId);
            this->followUpJobId = followUpJobId;
        }
    }

    /*
     * Keep track of the failure.
     */
    void onFailedJob(const uint64_t jobId,
                     const JobqDefinitions::JobqStatusType jobqStatusType,
                     const std::string_view reasonText) final
    {
        // keep track of the call
        ReceivedFailure receivedFailure;
        receivedFailure.jobId = jobId;
        receivedFailure.jobqStatusType = jobqStatusType;
        receivedFailure.reasonText = std::string(reasonText);
        this->failures.push_back(receivedFailure);
        ++this->callCount;
    }

public:
    std::vector<std::pair<uint64_t, uint64_t>> accepted; // accepted jobs with their queue length
    std::vector<ReceivedChunk> chunks;                   // chunks in their order
    std::vector<std::pair<uint64_t, JobqMessages::ResultMessage>> results; // results in their order
    std::vector<ReceivedFailure> failures;              // failures in their order
    size_t callCount;                                   // calls of every kind
    JobClient::JobClient *followUpClient;               // client that submits in the next result
    JobqDefinitions::JobqStatusType followUpStatusType; // status of the follow-up submission
    uint64_t followUpJobId;                             // job id of the follow-up submission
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
 * Get the header of a job for a service.
 */
[[nodiscard]] JobqMessages::JobHeader getHeader(const std::string &service)
{
    // expose the header with the defaults of the other keys
    JobqMessages::JobHeader jobHeader;
    jobHeader.service = service;
    return jobHeader;
}

} // namespace

class TestJobClient
{
public:
    static constexpr uint32_t TestSeed = 7; // seed of the client under test

    /*
     * Job client test fixture.
     */
    TestJobClient()
        : mockClock(4000ms, 1000000ms)
        , context()
        , handler()
        , firstEndpoint(TestSupport::getUniqueInprocEndpoint("firstBroker"))
        , secondEndpoint(TestSupport::getUniqueInprocEndpoint("secondBroker"))
        , firstBroker(context, mockClock, "firstBroker")
        , secondBroker(context, mockClock, "secondBroker")
    {
        // initialize the brokers
        REQUIRE(firstBroker.open(firstEndpoint));
        REQUIRE(secondBroker.open(secondEndpoint));
    }
    ~TestJobClient() = default;

    // delete copy and move operators
    TestJobClient(const TestJobClient &other) = delete;
    TestJobClient &operator=(const TestJobClient &other) = delete;
    TestJobClient(TestJobClient &&other) noexcept = delete;
    TestJobClient &operator=(TestJobClient &&other) noexcept = delete;

    /*
     * Get the configuration of a client for the first broker, or for both.
     */
    [[nodiscard]] JobClient::JobClientConfiguration getConfiguration(
        const bool bothBrokers = false) const
    {
        // fill the configuration
        JobClient::JobClientConfiguration jobClientConfiguration;
        jobClientConfiguration.clientName = "client";
        jobClientConfiguration.brokerEndpoints.push_back(firstEndpoint);
        if (bothBrokers) {
            jobClientConfiguration.brokerEndpoints.push_back(secondEndpoint);
        }
        jobClientConfiguration.seed = TestSeed;
        jobClientConfiguration.socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        return jobClientConfiguration;
    }

    /*
     * Run the reactor once and let the brokers record what arrived.
     */
    void step(Reactor::Reactor &reactor)
    {
        // poll for a millisecond, the client maintains its timers after the poll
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
     * Wait until the condition holds, the reactor runs between the checks.
     */
    [[nodiscard]] bool waitUntil(Reactor::Reactor &reactor, const std::function<bool()> &condition)
    {
        // run the reactor until the condition holds
        return TestSupport::waitFor([this, &reactor, &condition]() {
            step(reactor);
            return condition();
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
     * Submit a job of a service and get its job id.
     */
    [[nodiscard]] uint64_t submit(JobClient::JobClient &client,
                                  const std::string &service,
                                  const std::vector<uint8_t> &payload)
    {
        // the job is on its way
        uint64_t jobId = 0;
        REQUIRE(client.submitJob(getHeader(service), payload, jobId)
                == JobqDefinitions::JobqStatusType::DONE);
        return jobId;
    }

    /*
     * Answer a submission with ACCEPTED.
     */
    void accept(MockBroker &broker, const BrokerMessage &submission, const uint64_t queuedCount)
    {
        // the answer carries the request id and the job id of the submission
        const JobqMessages::SubmitRequest submitRequest(submission.body.data(),
                                                        submission.body.size());
        REQUIRE(submitRequest.getValid());
        const JobqMessages::AcceptedResponse acceptedResponse(submitRequest.getJobId(), queuedCount);
        broker.sendMessage(submission.clientName,
                           getType(JobqDefinitions::MessageType::ACCEPTED),
                           submission.requestId,
                           acceptedResponse.getBytes());
    }

    /*
     * Answer a submission with REJECTED.
     */
    void reject(MockBroker &broker,
                const BrokerMessage &submission,
                const JobqDefinitions::JobqStatusType jobqStatusType)
    {
        // the answer carries the request id and the job id of the submission
        const JobqMessages::SubmitRequest submitRequest(submission.body.data(),
                                                        submission.body.size());
        REQUIRE(submitRequest.getValid());
        const JobqMessages::RejectedResponse rejectedResponse(submitRequest.getJobId(),
                                                              jobqStatusType,
                                                              100);
        broker.sendMessage(submission.clientName,
                           getType(JobqDefinitions::MessageType::REJECTED),
                           submission.requestId,
                           rejectedResponse.getBytes());
    }

    /*
     * Send the inline RESULT of a job to the client.
     */
    void sendResult(MockBroker &broker,
                    const std::string &clientName,
                    const uint64_t jobId,
                    const std::vector<uint8_t> &payload)
    {
        // build the result
        const JobqMessages::ResultMessage resultMessage(jobId,
                                                        1,
                                                        JobqDefinitions::JobqStatusType::DONE,
                                                        payload,
                                                        0,
                                                        payload.size(),
                                                        CRC32::getCRC32(payload.data(),
                                                                        payload.size()));
        broker.sendMessage(clientName,
                           getType(JobqDefinitions::MessageType::RESULT),
                           0,
                           resultMessage.getBytes());
    }

    /*
     * Send the trailer RESULT of a large result to the client.
     */
    void sendTrailer(MockBroker &broker,
                     const std::string &clientName,
                     const uint64_t jobId,
                     const uint32_t attempt,
                     const uint64_t chunkCount,
                     const uint64_t resultSize,
                     const uint32_t resultChecksum)
    {
        // build the trailer
        const JobqMessages::ResultMessage resultMessage(jobId,
                                                        attempt,
                                                        JobqDefinitions::JobqStatusType::DONE,
                                                        std::vector<uint8_t>(),
                                                        chunkCount,
                                                        resultSize,
                                                        resultChecksum);
        broker.sendMessage(clientName,
                           getType(JobqDefinitions::MessageType::RESULT),
                           0,
                           resultMessage.getBytes());
    }

    /*
     * Send the FAILED of a job to the client.
     */
    void sendFailed(MockBroker &broker,
                    const std::string &clientName,
                    const uint64_t jobId,
                    const JobqDefinitions::JobqStatusType jobqStatusType)
    {
        // build the failure
        const JobqMessages::FailedMessage failedMessage(jobId, jobqStatusType, 3, "gave up");
        broker.sendMessage(clientName,
                           getType(JobqDefinitions::MessageType::FAILED),
                           0,
                           failedMessage.getBytes());
    }

    /*
     * Send one chunk to the client.
     */
    void sendChunk(MockBroker &broker,
                   const std::string &clientName,
                   const uint64_t jobId,
                   const uint32_t attempt,
                   const uint64_t chunkIndex,
                   const uint64_t chunkCount,
                   const std::vector<uint8_t> &data)
    {
        // build the chunk
        const JobqMessages::ChunkMessage chunkMessage(jobId, attempt, chunkIndex, chunkCount);
        broker.sendChunk(clientName, chunkMessage, data);
    }

    /*
     * Get the submission that a broker recorded, from its index among the SUBMIT messages.
     */
    [[nodiscard]] JobqMessages::SubmitRequest getSubmission(const MockBroker &broker,
                                                            const size_t index) const
    {
        // decode the submission
        const std::vector<BrokerMessage> submissions = broker.getMessages(
            getType(JobqDefinitions::MessageType::SUBMIT));
        return JobqMessages::SubmitRequest(submissions.at(index).body.data(),
                                           submissions.at(index).body.size());
    }

protected:
    MockClock::MockClock mockClock; // clock of the client and the brokers
    Context::Context context;       // context of the sockets
    MockJobClientHandler handler;   // handler that records the calls
    std::string firstEndpoint;      // endpoint of the first broker
    std::string secondEndpoint;     // endpoint of the second broker
    MockBroker firstBroker;         // first broker
    MockBroker secondBroker;        // second broker
};

TEST_CASE_METHOD(TestJobClient,
                 "Submission reaches the broker and its result reaches the handler",
                 "[JobClient][testSubmitAccepted]")
{
    // open the client and submit a job
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    REQUIRE(client.getEndpoint() == firstEndpoint);
    JobqMessages::JobHeader jobHeader = getHeader("checksum");
    jobHeader.priorityType = JobqDefinitions::PriorityType::HIGH;
    jobHeader.traceId = 99;
    uint64_t jobId = 0;
    REQUIRE(client.submitJob(jobHeader, getBytes("payload"), jobId)
            == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(1));

    // the broker sees the routing name of the client and the whole job
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 1));
    const std::vector<BrokerMessage> submissions = firstBroker.getMessages(
        getType(JobqDefinitions::MessageType::SUBMIT));
    REQUIRE(submissions.at(0).clientName == client.getRoutingName());
    REQUIRE_FALSE(submissions.at(0).requestId == static_cast<uint64_t>(0));
    const JobqMessages::SubmitRequest submitRequest = getSubmission(firstBroker, 0);
    REQUIRE(submitRequest.getValid());
    REQUIRE(submitRequest.getJobId() == jobId);
    REQUIRE(submitRequest.getClientName() == client.getRoutingName());
    REQUIRE(submitRequest.getJobHeader().service == "checksum");
    REQUIRE(submitRequest.getJobHeader().priorityType == JobqDefinitions::PriorityType::HIGH);
    REQUIRE(submitRequest.getJobHeader().traceId == static_cast<uint64_t>(99));
    REQUIRE(submitRequest.getPayload() == getBytes("payload"));

    // the broker accepts the job
    accept(firstBroker, submissions.at(0), 4);
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.accepted.size() == static_cast<size_t>(1);
    }));
    REQUIRE(handler.accepted.at(0).first == jobId);
    REQUIRE(handler.accepted.at(0).second == static_cast<uint64_t>(4));
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(1));

    // the result ends the job exactly once
    sendResult(firstBroker, submissions.at(0).clientName, jobId, getBytes("12345"));
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.results.size() == static_cast<size_t>(1);
    }));
    REQUIRE(handler.results.at(0).first == jobId);
    REQUIRE(handler.results.at(0).second.getPayload() == getBytes("12345"));
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
    REQUIRE(handler.failures.empty());
    REQUIRE(handler.callCount == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestJobClient,
                 "Job ids count up from an epoch and a fixed seed repeats routing name and job ids",
                 "[JobClient][testJobIds]")
{
    // two jobs of one client
    std::string firstRoutingName;
    std::vector<uint64_t> firstJobIds;
    {
        JobClient::JobClient client(context, mockClock, handler, getConfiguration());
        Reactor::Reactor reactor(client, mockClock);
        REQUIRE(client.open(reactor));
        firstRoutingName = client.getRoutingName();
        firstJobIds.push_back(submit(client, "echo", std::vector<uint8_t>()));
        firstJobIds.push_back(submit(client, "echo", std::vector<uint8_t>()));
        firstJobIds.push_back(submit(client, "echo", std::vector<uint8_t>()));
        client.close();
    }

    // the epoch is the upper half, the counter the lower half and counts up from one
    static constexpr uint32_t epochShift = 32;
    REQUIRE((firstJobIds.at(0) >> epochShift) == (firstJobIds.at(1) >> epochShift));
    REQUIRE((firstJobIds.at(0) >> epochShift) == (firstJobIds.at(2) >> epochShift));
    REQUIRE_FALSE((firstJobIds.at(0) >> epochShift) == static_cast<uint64_t>(0));
    REQUIRE((firstJobIds.at(0) & 0xFFFFFFFF) == static_cast<uint64_t>(1));
    REQUIRE(firstJobIds.at(1) == firstJobIds.at(0) + 1);
    REQUIRE(firstJobIds.at(2) == firstJobIds.at(0) + 2);

    // the routing name is the name, a dash and eight hexadecimal digits
    REQUIRE(firstRoutingName.size() == std::string("client-").size() + 8);
    REQUIRE(firstRoutingName.compare(0, 7, "client-") == 0);
    REQUIRE(firstRoutingName.size() <= JobqSettings::MAXIMUM_PEER_NAME_SIZE);

    // a restart with the same seed repeats both, so the broker knows the jobs again
    JobClient::JobClient restarted(context, mockClock, handler, getConfiguration());
    Reactor::Reactor restartedReactor(restarted, mockClock);
    REQUIRE(restarted.open(restartedReactor));
    REQUIRE(restarted.getRoutingName() == firstRoutingName);
    REQUIRE(submit(restarted, "echo", std::vector<uint8_t>()) == firstJobIds.at(0));
    REQUIRE(submit(restarted, "echo", std::vector<uint8_t>()) == firstJobIds.at(1));
    restarted.close();

    // another seed changes both
    JobClient::JobClientConfiguration otherConfiguration = getConfiguration();
    otherConfiguration.seed = TestSeed + 1;
    JobClient::JobClient other(context, mockClock, handler, otherConfiguration);
    Reactor::Reactor otherReactor(other, mockClock);
    REQUIRE(other.open(otherReactor));
    REQUIRE_FALSE(other.getRoutingName() == firstRoutingName);
    REQUIRE_FALSE((submit(other, "echo", std::vector<uint8_t>()) >> epochShift)
                  == (firstJobIds.at(0) >> epochShift));
}

TEST_CASE_METHOD(TestJobClient,
                 "Seed zero gives every client its own routing name and job id epoch",
                 "[JobClient][testRandomSeed]")
{
    // two clients with a random seed
    JobClient::JobClientConfiguration randomConfiguration = getConfiguration();
    randomConfiguration.seed = 0;
    JobClient::JobClient first(context, mockClock, handler, randomConfiguration);
    JobClient::JobClient second(context, mockClock, handler, randomConfiguration);
    Reactor::Reactor firstReactor(first, mockClock);
    Reactor::Reactor secondReactor(second, mockClock);
    REQUIRE(first.open(firstReactor));
    REQUIRE(second.open(secondReactor));

    // names and ids differ
    REQUIRE_FALSE(first.getRoutingName() == second.getRoutingName());
    REQUIRE_FALSE(submit(first, "echo", std::vector<uint8_t>())
                  == submit(second, "echo", std::vector<uint8_t>()));
}

TEST_CASE_METHOD(
    TestJobClient,
    "Client refuses to open without an endpoint or with a name that leaves no room for the suffix",
    "[JobClient][testOpenRefused]")
{
    // no endpoint
    JobClient::JobClientConfiguration noEndpoint = getConfiguration();
    noEndpoint.brokerEndpoints.clear();
    JobClient::JobClient noEndpointClient(context, mockClock, handler, noEndpoint);
    Reactor::Reactor noEndpointReactor(noEndpointClient, mockClock);
    REQUIRE_FALSE(noEndpointClient.open(noEndpointReactor));

    // name of 25 bytes with its suffix is above 32 bytes
    JobClient::JobClientConfiguration longName = getConfiguration();
    longName.clientName = std::string(25, 'c');
    JobClient::JobClient longNameClient(context, mockClock, handler, longName);
    Reactor::Reactor longNameReactor(longNameClient, mockClock);
    REQUIRE_FALSE(longNameClient.open(longNameReactor));

    // an empty name
    JobClient::JobClientConfiguration emptyName = getConfiguration();
    emptyName.clientName = std::string();
    JobClient::JobClient emptyNameClient(context, mockClock, handler, emptyName);
    Reactor::Reactor emptyNameReactor(emptyNameClient, mockClock);
    REQUIRE_FALSE(emptyNameClient.open(emptyNameReactor));

    // a client that is not open refuses a job
    uint64_t jobId = 0;
    REQUIRE_FALSE(noEndpointClient.submitJob(getHeader("echo"), std::vector<uint8_t>(), jobId)
                  == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(noEndpointClient.getUnfinishedCount() == static_cast<size_t>(0));

    // a client opens once, its reactor would watch the socket twice
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    REQUIRE_FALSE(client.open(reactor));
    REQUIRE(reactor.getSocketCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestJobClient,
                 "Local checks refuse a job before it is sent",
                 "[JobClient][testLocalChecks]")
{
    // open the client
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    uint64_t jobId = 0;

    // service must have 1 to 32 bytes
    REQUIRE(client.submitJob(getHeader(""), std::vector<uint8_t>(), jobId)
            == JobqDefinitions::JobqStatusType::INVALID_HEADER);
    REQUIRE(client.submitJob(getHeader(std::string(33, 's')), std::vector<uint8_t>(), jobId)
            == JobqDefinitions::JobqStatusType::INVALID_HEADER);

    // the services of the broker itself are not for jobs
    REQUIRE(client.submitJob(getHeader("mmi.service"), std::vector<uint8_t>(), jobId)
            == JobqDefinitions::JobqStatusType::INVALID_HEADER);
    REQUIRE(client.submitJob(getHeader("mmi.deadletters"), std::vector<uint8_t>(), jobId)
            == JobqDefinitions::JobqStatusType::INVALID_HEADER);
    REQUIRE(client.submitJob(getHeader("mmi."), std::vector<uint8_t>(), jobId)
            == JobqDefinitions::JobqStatusType::INVALID_HEADER);

    // priority must be known
    JobqMessages::JobHeader unknownPriority = getHeader("echo");
    unknownPriority.priorityType = JobqDefinitions::PriorityType::UNKNOWN;
    REQUIRE(client.submitJob(unknownPriority, std::vector<uint8_t>(), jobId)
            == JobqDefinitions::JobqStatusType::INVALID_HEADER);

    // payload must fit
    REQUIRE(client.submitJob(getHeader("echo"),
                             std::vector<uint8_t>(JobqSettings::MaximumPayloadSize + 1, 1),
                             jobId)
            == JobqDefinitions::JobqStatusType::PAYLOAD_TOO_LARGE);

    // a question to the broker must fit its message too, it would block the jobs behind it
    REQUIRE(client.discoverService(std::string(Settings::MaximumBinarySize + 1, 's'), jobId)
            == JobqDefinitions::JobqStatusType::PAYLOAD_TOO_LARGE);
    REQUIRE(client.listDeadLetters(std::string(Settings::MaximumBinarySize + 1, 's'), jobId)
            == JobqDefinitions::JobqStatusType::PAYLOAD_TOO_LARGE);

    // nothing was kept or sent
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
    REQUIRE(waitUntil(reactor, []() noexcept { return true; }));
    REQUIRE(firstBroker.getTotalCount() == static_cast<size_t>(0));
    REQUIRE(handler.callCount == static_cast<size_t>(0));

    // a service of 32 bytes and a payload of the maximum size are fine
    REQUIRE(client.submitJob(getHeader(std::string(32, 's')),
                             std::vector<uint8_t>(JobqSettings::MaximumPayloadSize, 1),
                             jobId)
            == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 1));
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestJobClient,
                 "Client holds at most the maximum of unfinished jobs and takes more when one ends",
                 "[JobClient][testQuota]")
{
    // fill the client up to its cap, the broker answers nothing
    JobClient::JobClientConfiguration jobClientConfiguration = getConfiguration();
    jobClientConfiguration.jobTimeout = 10 * JobqSettings::DEFAULT_JOB_TIMEOUT_MSEC;
    JobClient::JobClient client(context, mockClock, handler, jobClientConfiguration);
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    std::vector<uint64_t> jobIds;
    for (size_t index = 0; index < JobqSettings::MAXIMUM_CLIENT_QUEUED_JOB_COUNT; ++index) {
        jobIds.push_back(submit(client, "echo", std::vector<uint8_t>()));
    }
    REQUIRE(client.getUnfinishedCount() == JobqSettings::MAXIMUM_CLIENT_QUEUED_JOB_COUNT);

    // the next one is refused locally
    uint64_t jobId = 0;
    REQUIRE(client.submitJob(getHeader("echo"), std::vector<uint8_t>(), jobId)
            == JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED);
    REQUIRE(client.getUnfinishedCount() == JobqSettings::MAXIMUM_CLIENT_QUEUED_JOB_COUNT);

    // a result of one job makes room
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 1));
    sendResult(firstBroker, client.getRoutingName(), jobIds.at(0), std::vector<uint8_t>());
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.results.size() == static_cast<size_t>(1);
    }));
    REQUIRE(client.submitJob(getHeader("echo"), std::vector<uint8_t>(), jobId)
            == JobqDefinitions::JobqStatusType::DONE);
}

TEST_CASE_METHOD(TestJobClient,
                 "Jobs wait for room in the request client and all of them go out",
                 "[JobClient][testManyJobs]")
{
    // submit three times the pending requests that the request client keeps in flight
    firstBroker.setAutoResult(true);
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    static constexpr size_t jobCount = 3 * Settings::MaximumPendingRequests;
    std::set<uint64_t> jobIds;
    for (size_t index = 0; index < jobCount; ++index) {
        jobIds.insert(submit(client, "echo", getBytes("job " + std::to_string(index))));
    }
    REQUIRE(jobIds.size() == jobCount);

    // every job is accepted and answered once
    REQUIRE(waitUntil(reactor, [this]() noexcept { return handler.results.size() == jobCount; }));
    REQUIRE(handler.accepted.size() == jobCount);
    REQUIRE(handler.failures.empty());
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
    std::set<uint64_t> answeredJobIds;
    std::for_each(handler.results.cbegin(),
                  handler.results.cend(),
                  [&answeredJobIds](const std::pair<uint64_t, JobqMessages::ResultMessage> &entry) {
                      answeredJobIds.insert(entry.first);
                  });
    REQUIRE(answeredJobIds == jobIds);
    REQUIRE(client.getDuplicateCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobClient,
                 "Final refusals end the job at once with their reason",
                 "[JobClient][testRejectedFinal]")
{
    // every refusal that is not retried
    static const std::vector<JobqDefinitions::JobqStatusType> refusals
        = {JobqDefinitions::JobqStatusType::PAYLOAD_TOO_LARGE,
           JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED,
           JobqDefinitions::JobqStatusType::NOT_AUTHORISED,
           JobqDefinitions::JobqStatusType::DRAINING,
           JobqDefinitions::JobqStatusType::INVALID_HEADER,
           JobqDefinitions::JobqStatusType::TOO_MANY_SERVICES};
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    for (size_t index = 0; index < refusals.size(); ++index) {
        // submit and refuse
        const uint64_t jobId = submit(client, "echo", std::vector<uint8_t>());
        REQUIRE(waitForCount(reactor,
                             firstBroker,
                             getType(JobqDefinitions::MessageType::SUBMIT),
                             index + 1));
        reject(firstBroker,
               firstBroker.getMessages(getType(JobqDefinitions::MessageType::SUBMIT)).at(index),
               refusals.at(index));
        REQUIRE(waitUntil(reactor, [this, index]() noexcept {
            return handler.failures.size() == index + 1;
        }));

        // the job ended with the reason, once
        REQUIRE(handler.failures.at(index).jobId == jobId);
        REQUIRE(handler.failures.at(index).jobqStatusType == refusals.at(index));
        REQUIRE_FALSE(handler.failures.at(index).reasonText.empty());
        REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
    }

    // no job was sent again
    mockClock.advanceTime(10s);
    step(reactor);
    REQUIRE(firstBroker.getCount(getType(JobqDefinitions::MessageType::SUBMIT)) == refusals.size());
    REQUIRE(handler.results.empty());
    REQUIRE(handler.accepted.empty());
}

TEST_CASE_METHOD(
    TestJobClient,
    "QUEUE_FULL and QUOTA_EXCEEDED are retried with a bounded backoff until the job is accepted",
    "[JobClient][testBackoff]")
{
    // the broker refuses the same job four times, with the two retried reasons
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    const uint64_t jobId = submit(client, "echo", getBytes("again"));
    static const std::vector<JobqDefinitions::JobqStatusType> refusals
        = {JobqDefinitions::JobqStatusType::QUEUE_FULL,
           JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED,
           JobqDefinitions::JobqStatusType::QUEUE_FULL,
           JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED};
    const uint16_t submitType = getType(JobqDefinitions::MessageType::SUBMIT);
    for (size_t index = 0; index < refusals.size(); ++index) {
        // wait for the submission, refuse it
        REQUIRE(waitForCount(reactor, firstBroker, submitType, index + 1));
        reject(firstBroker, firstBroker.getMessages(submitType).at(index), refusals.at(index));
        const std::chrono::milliseconds refusedTime = mockClock.getTime();

        // the next submission comes after a delay of at most the ceiling of the policy
        REQUIRE(advanceUntil(reactor, 50ms, 5000ms, [this, submitType, index]() {
            return firstBroker.getCount(submitType) == index + 2;
        }));
        REQUIRE(mockClock.getTime() - refusedTime <= Settings::RETRY_MAXIMUM_DELAY_MSEC + 50ms);
        REQUIRE(handler.failures.empty());
    }

    // every submission names the same job
    for (size_t index = 0; index < refusals.size() + 1; ++index) {
        REQUIRE(getSubmission(firstBroker, index).getJobId() == jobId);
    }
    REQUIRE(client.getResubmittedCount() == static_cast<uint64_t>(refusals.size()));

    // the broker accepts at last
    accept(firstBroker, firstBroker.getMessages(submitType).at(refusals.size()), 1);
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.accepted.size() == static_cast<size_t>(1);
    }));
    REQUIRE(handler.failures.empty());
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(
    TestJobClient,
    "Backoff ends at the give-up time with CANCELLED and a bounded number of submissions",
    "[JobClient][testBackoffGiveUp]")
{
    // the broker refuses every submission with QUEUE_FULL
    JobClient::JobClientConfiguration jobClientConfiguration = getConfiguration();
    jobClientConfiguration.jobTimeout = 20s;
    JobClient::JobClient client(context, mockClock, handler, jobClientConfiguration);
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    const uint64_t jobId = submit(client, "echo", getBytes("full"));
    const uint16_t submitType = getType(JobqDefinitions::MessageType::SUBMIT);
    size_t refusedCount = 0;
    REQUIRE(advanceUntil(reactor, 50ms, 30000ms, [this, submitType, &refusedCount]() {
        const std::vector<BrokerMessage> submissions = firstBroker.getMessages(submitType);
        while (refusedCount < submissions.size()) {
            reject(firstBroker,
                   submissions.at(refusedCount),
                   JobqDefinitions::JobqStatusType::QUEUE_FULL);
            ++refusedCount;
        }
        return !handler.failures.empty();
    }));

    // the job ended once, at its time, with the reason of the broker
    REQUIRE(handler.failures.size() == static_cast<size_t>(1));
    REQUIRE(handler.failures.at(0).jobId == jobId);
    REQUIRE(handler.failures.at(0).jobqStatusType == JobqDefinitions::JobqStatusType::CANCELLED);
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
    REQUIRE(refusedCount >= static_cast<size_t>(3));
    REQUIRE(refusedCount < static_cast<size_t>(40));
    REQUIRE(handler.callCount == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestJobClient,
                 "Second result or failure of an ended job is counted and never delivered",
                 "[JobClient][testDuplicates]")
{
    // end two jobs, one with a result and one with a failure
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    const uint64_t resultJobId = submit(client, "echo", std::vector<uint8_t>());
    const uint64_t failedJobId = submit(client, "echo", std::vector<uint8_t>());
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 2));
    const std::string routingName = client.getRoutingName();
    sendResult(firstBroker, routingName, resultJobId, getBytes("first"));
    sendFailed(firstBroker,
               routingName,
               failedJobId,
               JobqDefinitions::JobqStatusType::DEAD_LETTERED);
    REQUIRE(waitUntil(reactor,
                      [this]() noexcept { return handler.callCount == static_cast<size_t>(2); }));
    REQUIRE(client.getDuplicateCount() == static_cast<uint64_t>(0));

    // a second result, a second failure and a failure of the job that had a result
    sendResult(firstBroker, routingName, resultJobId, getBytes("second"));
    sendFailed(firstBroker,
               routingName,
               failedJobId,
               JobqDefinitions::JobqStatusType::DEAD_LETTERED);
    sendFailed(firstBroker,
               routingName,
               resultJobId,
               JobqDefinitions::JobqStatusType::DEAD_LETTERED);
    sendResult(firstBroker, routingName, failedJobId, getBytes("late"));
    REQUIRE(waitUntil(reactor, [&client]() {
        return client.getDuplicateCount() == static_cast<uint64_t>(4);
    }));

    // the handler heard each job once
    REQUIRE(handler.callCount == static_cast<size_t>(2));
    REQUIRE(handler.results.size() == static_cast<size_t>(1));
    REQUIRE(handler.results.at(0).second.getPayload() == getBytes("first"));
    REQUIRE(handler.failures.size() == static_cast<size_t>(1));
    REQUIRE(handler.failures.at(0).jobqStatusType == JobqDefinitions::JobqStatusType::DEAD_LETTERED);

    // a result for a job that this client never had is no duplicate
    sendResult(firstBroker, routingName, 0xDEADBEEF, getBytes("stranger"));
    REQUIRE(waitUntil(reactor, []() noexcept { return true; }));
    REQUIRE(client.getDuplicateCount() == static_cast<uint64_t>(4));
    REQUIRE(handler.callCount == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestJobClient,
                 "FAILED of the broker ends the job with its reason and a WORKER_FAILED result too",
                 "[JobClient][testFailed]")
{
    // two jobs
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    const uint64_t firstJobId = submit(client, "echo", std::vector<uint8_t>());
    const uint64_t secondJobId = submit(client, "echo", std::vector<uint8_t>());
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 2));
    const std::string routingName = client.getRoutingName();

    // FAILED with its reason text
    sendFailed(firstBroker,
               routingName,
               firstJobId,
               JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED);
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.failures.size() == static_cast<size_t>(1);
    }));
    REQUIRE(handler.failures.at(0).jobId == firstJobId);
    REQUIRE(handler.failures.at(0).jobqStatusType
            == JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED);
    REQUIRE(handler.failures.at(0).reasonText == "gave up");

    // a result with the status WORKER_FAILED is a failure, its payload is the reason
    const JobqMessages::ResultMessage resultMessage(secondJobId,
                                                    1,
                                                    JobqDefinitions::JobqStatusType::WORKER_FAILED,
                                                    getBytes("no good"),
                                                    0,
                                                    0,
                                                    0);
    firstBroker.sendMessage(routingName,
                            getType(JobqDefinitions::MessageType::RESULT),
                            0,
                            resultMessage.getBytes());
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.failures.size() == static_cast<size_t>(2);
    }));
    REQUIRE(handler.failures.at(1).jobId == secondJobId);
    REQUIRE(handler.failures.at(1).jobqStatusType == JobqDefinitions::JobqStatusType::WORKER_FAILED);
    REQUIRE(handler.failures.at(1).reasonText == "no good");
    REQUIRE(handler.results.empty());
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(
    TestJobClient,
    "Broker services answer with an inline result that carries the request id of the submission",
    "[JobClient][testMmi]")
{
    // ask whether a service exists
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    uint64_t discoverJobId = 0;
    REQUIRE(client.discoverService("checksum", discoverJobId)
            == JobqDefinitions::JobqStatusType::DONE);
    uint64_t deadLetterJobId = 0;
    REQUIRE(client.listDeadLetters("checksum", deadLetterJobId)
            == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE_FALSE(discoverJobId == deadLetterJobId);
    const uint16_t submitType = getType(JobqDefinitions::MessageType::SUBMIT);
    REQUIRE(waitForCount(reactor, firstBroker, submitType, 2));

    // the submissions name the services of the broker and carry the service in the payload
    const JobqMessages::SubmitRequest discoverRequest = getSubmission(firstBroker, 0);
    REQUIRE(discoverRequest.getJobHeader().service == std::string(JobqDefinitions::MMI_SERVICE));
    REQUIRE(discoverRequest.getPayload() == getBytes("checksum"));
    const JobqMessages::SubmitRequest deadLetterRequest = getSubmission(firstBroker, 1);
    REQUIRE(deadLetterRequest.getJobHeader().service
            == std::string(JobqDefinitions::MMI_DEAD_LETTERS));

    // the broker answers the first one with 200 and the request id of the submission
    const std::vector<BrokerMessage> submissions = firstBroker.getMessages(submitType);
    const JobqMessages::ResultMessage foundResult(discoverJobId,
                                                  1,
                                                  JobqDefinitions::JobqStatusType::DONE,
                                                  getBytes("200"),
                                                  0,
                                                  3,
                                                  0);
    firstBroker.sendMessage(submissions.at(0).clientName,
                            getType(JobqDefinitions::MessageType::RESULT),
                            submissions.at(0).requestId,
                            foundResult.getBytes());
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.results.size() == static_cast<size_t>(1);
    }));
    REQUIRE(handler.results.at(0).first == discoverJobId);
    REQUIRE(handler.results.at(0).second.getPayload() == getBytes("200"));

    // the dead letter listing answers the same way
    JobqMessages::DeadLetter deadLetter;
    deadLetter.jobId = 1;
    deadLetter.clientName = "someone";
    deadLetter.service = "checksum";
    deadLetter.jobqStatusType = JobqDefinitions::JobqStatusType::DEAD_LETTERED;
    deadLetter.attemptCount = 3;
    deadLetter.failedTime = 5s;
    const JobqMessages::DeadLetterList deadLetterList(
        std::vector<JobqMessages::DeadLetter>(1, deadLetter));
    const JobqMessages::ResultMessage listResult(deadLetterJobId,
                                                 1,
                                                 JobqDefinitions::JobqStatusType::DONE,
                                                 deadLetterList.getBytes(),
                                                 0,
                                                 0,
                                                 0);
    firstBroker.sendMessage(submissions.at(1).clientName,
                            getType(JobqDefinitions::MessageType::RESULT),
                            submissions.at(1).requestId,
                            listResult.getBytes());
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.results.size() == static_cast<size_t>(2);
    }));
    const JobqMessages::DeadLetterList received(handler.results.at(1).second.getPayload().data(),
                                                handler.results.at(1).second.getPayload().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getDeadLetters().size() == static_cast<size_t>(1));
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));

    // the submissions were cancelled, so nothing is sent again after the request timeout
    mockClock.advanceTime(3 * Settings::REQUEST_TIMEOUT_MSEC);
    step(reactor);
    step(reactor);
    REQUIRE(firstBroker.getCount(submitType) == static_cast<size_t>(2));
    REQUIRE(client.getFailoverCount() == static_cast<uint64_t>(0));
    REQUIRE(handler.failures.empty());
}

TEST_CASE_METHOD(TestJobClient,
                 "Client without an answer gives up a job at the job timeout with CANCELLED",
                 "[JobClient][testGiveUpTimeout]")
{
    // submit a job with a timeout of five seconds, the broker never answers
    JobClient::JobClientConfiguration jobClientConfiguration = getConfiguration();
    jobClientConfiguration.jobTimeout = 5s;
    JobClient::JobClient client(context, mockClock, handler, jobClientConfiguration);
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    const uint64_t jobId = submit(client, "echo", std::vector<uint8_t>());

    // just before the timeout the job lives
    mockClock.advanceTime(5s - 1ms);
    step(reactor);
    REQUIRE(handler.failures.empty());
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(1));

    // at the timeout it ends once
    mockClock.advanceTime(1ms);
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.failures.size() == static_cast<size_t>(1);
    }));
    REQUIRE(handler.failures.at(0).jobId == jobId);
    REQUIRE(handler.failures.at(0).jobqStatusType == JobqDefinitions::JobqStatusType::CANCELLED);
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));

    // a late result on the connection that the client named last and later time change nothing for the handler
    REQUIRE(waitUntil(reactor, [this, &client, jobId]() {
        sendResult(firstBroker, client.getRoutingName(), jobId, getBytes("late"));
        return client.getDuplicateCount() >= static_cast<uint64_t>(1);
    }));
    mockClock.advanceTime(10s);
    step(reactor);
    REQUIRE(handler.callCount == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestJobClient,
                 "Job with a deadline gives up at the deadline with DEADLINE_EXPIRED",
                 "[JobClient][testGiveUpDeadline]")
{
    // submit a job whose deadline is three seconds ahead, longer than the job timeout is not used
    JobClient::JobClientConfiguration jobClientConfiguration = getConfiguration();
    jobClientConfiguration.jobTimeout = 60s;
    JobClient::JobClient client(context, mockClock, handler, jobClientConfiguration);
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    JobqMessages::JobHeader jobHeader = getHeader("echo");
    jobHeader.deadline = mockClock.getWallTime() + 3s;
    uint64_t jobId = 0;
    REQUIRE(client.submitJob(jobHeader, std::vector<uint8_t>(), jobId)
            == JobqDefinitions::JobqStatusType::DONE);

    // the deadline travels in the header
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 1));
    REQUIRE(getSubmission(firstBroker, 0).getJobHeader().deadline == jobHeader.deadline);

    // before the deadline the job lives, at the deadline it ends
    mockClock.advanceTime(3s - 1ms);
    step(reactor);
    REQUIRE(handler.failures.empty());
    mockClock.advanceTime(1ms);
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.failures.size() == static_cast<size_t>(1);
    }));
    REQUIRE(handler.failures.at(0).jobId == jobId);
    REQUIRE(handler.failures.at(0).jobqStatusType
            == JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED);

    // the FAILED of the broker that follows is a duplicate
    REQUIRE(waitUntil(reactor, [this, &client, jobId]() {
        sendFailed(firstBroker,
                   client.getRoutingName(),
                   jobId,
                   JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED);
        return client.getDuplicateCount() >= static_cast<uint64_t>(1);
    }));
    REQUIRE(handler.failures.size() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestJobClient,
                 "Client with open jobs pings a quiet broker and a pong keeps it where it is",
                 "[JobClient][testPing]")
{
    // no ping without a job
    JobClient::JobClient client(context, mockClock, handler, getConfiguration(true));
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    mockClock.advanceTime(5 * JobqSettings::CLIENT_PING_PERIOD_MSEC);
    step(reactor);
    REQUIRE(firstBroker.getCount(getHeartbeatType()) == static_cast<size_t>(0));

    // a job that is accepted, then the broker is quiet for the ping period
    const uint64_t jobId = submit(client, "echo", std::vector<uint8_t>());
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 1));
    accept(firstBroker,
           firstBroker.getMessages(getType(JobqDefinitions::MessageType::SUBMIT)).at(0),
           1);
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.accepted.size() == static_cast<size_t>(1);
    }));
    mockClock.advanceTime(JobqSettings::CLIENT_PING_PERIOD_MSEC - 1ms);
    step(reactor);
    REQUIRE(firstBroker.getCount(getHeartbeatType()) == static_cast<size_t>(0));
    mockClock.advanceTime(1ms);
    REQUIRE(waitForCount(reactor, firstBroker, getHeartbeatType(), 1));

    // the ping is a request with a heartbeat body, named by the routing name of the client
    const BrokerMessage ping = firstBroker.getMessages(getHeartbeatType()).at(0);
    REQUIRE(ping.clientName == client.getRoutingName());
    REQUIRE_FALSE(ping.requestId == static_cast<uint64_t>(0));
    const ControlMessages::HeartbeatMessage heartbeatMessage(ping.body.data(), ping.body.size());
    REQUIRE(heartbeatMessage.getValid());
    REQUIRE(heartbeatMessage.getName() == client.getRoutingName());

    // only one ping is open at a time
    mockClock.advanceTime(JobqSettings::CLIENT_PING_PERIOD_MSEC);
    step(reactor);
    REQUIRE(firstBroker.getCount(getHeartbeatType()) == static_cast<size_t>(1));

    // the broker answers with the same request id, the client stays on the first broker
    const ControlMessages::HeartbeatMessage pong("broker", 1);
    firstBroker.sendMessage(ping.clientName, getHeartbeatType(), ping.requestId, pong.getBytes());
    for (size_t index = 0; index < 20; ++index) {
        // let the pong arrive before time moves on
        step(reactor);
    }
    mockClock.advanceTime(JobqSettings::CLIENT_PING_PERIOD_MSEC);
    REQUIRE(waitForCount(reactor, firstBroker, getHeartbeatType(), 2));
    REQUIRE(client.getFailoverCount() == static_cast<uint64_t>(0));
    REQUIRE(client.getEndpoint() == firstEndpoint);
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(1));
    REQUIRE(secondBroker.getTotalCount() == static_cast<size_t>(0));
    REQUIRE(handler.failures.empty());
    REQUIRE(handler.accepted.at(0).first == jobId);
}

TEST_CASE_METHOD(TestJobClient,
                 "Silent broker makes the client fail over with the same job ids",
                 "[JobClient][testFailover]")
{
    // three jobs: one accepted, one accepted and one that the broker never answered
    JobClient::JobClient client(context, mockClock, handler, getConfiguration(true));
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    std::vector<uint64_t> jobIds;
    jobIds.push_back(submit(client, "echo", getBytes("one")));
    jobIds.push_back(submit(client, "echo", getBytes("two")));
    const uint16_t submitType = getType(JobqDefinitions::MessageType::SUBMIT);
    REQUIRE(waitForCount(reactor, firstBroker, submitType, 2));
    accept(firstBroker, firstBroker.getMessages(submitType).at(0), 1);
    accept(firstBroker, firstBroker.getMessages(submitType).at(1), 2);
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.accepted.size() == static_cast<size_t>(2);
    }));
    jobIds.push_back(submit(client, "echo", getBytes("three")));
    REQUIRE(waitForCount(reactor, firstBroker, submitType, 3));
    const std::string routingName = client.getRoutingName();

    // the first broker goes silent, the ping times out and the client moves on to the second one
    REQUIRE(advanceUntil(reactor, 100ms, 20000ms, [this, submitType]() {
        return secondBroker.getCount(submitType) >= static_cast<size_t>(3);
    }));
    REQUIRE(client.getEndpoint() == secondEndpoint);
    REQUIRE(client.getFailoverCount() >= static_cast<uint64_t>(1));
    REQUIRE(client.getResubmittedCount() >= static_cast<uint64_t>(2));

    // the second broker sees every unfinished job with its id, under the same routing name
    std::set<uint64_t> resubmittedJobIds;
    const std::vector<BrokerMessage> resubmissions = secondBroker.getMessages(submitType);
    for (size_t index = 0; index < resubmissions.size(); ++index) {
        REQUIRE(resubmissions.at(index).clientName == routingName);
        resubmittedJobIds.insert(getSubmission(secondBroker, index).getJobId());
    }
    REQUIRE(resubmittedJobIds == std::set<uint64_t>(jobIds.cbegin(), jobIds.cend()));

    // the second broker accepts and answers every job once
    for (size_t index = 0; index < resubmissions.size(); ++index) {
        accept(secondBroker, resubmissions.at(index), 1);
    }
    for (size_t index = 0; index < jobIds.size(); ++index) {
        sendResult(secondBroker, routingName, jobIds.at(index), getBytes("done"));
    }
    REQUIRE(waitUntil(reactor, [this, &jobIds]() noexcept {
        return handler.results.size() == jobIds.size();
    }));
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
    REQUIRE(handler.failures.empty());
    std::set<uint64_t> answeredJobIds;
    std::for_each(handler.results.cbegin(),
                  handler.results.cend(),
                  [&answeredJobIds](const std::pair<uint64_t, JobqMessages::ResultMessage> &entry) {
                      answeredJobIds.insert(entry.first);
                  });
    REQUIRE(answeredJobIds == std::set<uint64_t>(jobIds.cbegin(), jobIds.cend()));
    REQUIRE(client.getDuplicateCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobClient,
                 "Second result of a job after a failover is a duplicate",
                 "[JobClient][testFailoverDuplicate]")
{
    // one job at the first broker, then the failover
    JobClient::JobClient client(context, mockClock, handler, getConfiguration(true));
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    const uint64_t jobId = submit(client, "echo", getBytes("both"));
    const uint16_t submitType = getType(JobqDefinitions::MessageType::SUBMIT);
    REQUIRE(waitForCount(reactor, firstBroker, submitType, 1));
    const std::string routingName = client.getRoutingName();
    REQUIRE(advanceUntil(reactor, 100ms, 20000ms, [this, submitType]() {
        return secondBroker.getCount(submitType) >= static_cast<size_t>(1);
    }));

    // the second broker answers the job twice, as a recovered journal and a worker may both do
    sendResult(secondBroker, routingName, jobId, getBytes("from the journal"));
    sendResult(secondBroker, routingName, jobId, getBytes("from the worker"));
    REQUIRE(waitUntil(reactor, [&client]() {
        return client.getDuplicateCount() == static_cast<uint64_t>(1);
    }));
    REQUIRE(handler.results.size() == static_cast<size_t>(1));
    REQUIRE(handler.failures.empty());
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestJobClient,
                 "Unanswered submission goes out again and ends at its give-up time",
                 "[JobClient][testRetryReport]")
{
    // one silent broker, the request client retries and then reports
    JobClient::JobClientConfiguration jobClientConfiguration = getConfiguration();
    jobClientConfiguration.jobTimeout = 60s;
    JobClient::JobClient client(context, mockClock, handler, jobClientConfiguration);
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    const uint64_t jobId = submit(client, "echo", std::vector<uint8_t>());
    const uint16_t submitType = getType(JobqDefinitions::MessageType::SUBMIT);

    // the job is sent again with the same job id after the retries of its request are used
    REQUIRE(advanceUntil(reactor, 100ms, 50000ms, [this, submitType]() {
        std::set<uint64_t> requestIds;
        const std::vector<BrokerMessage> submissions = firstBroker.getMessages(submitType);
        std::for_each(submissions.cbegin(),
                      submissions.cend(),
                      [&requestIds](const BrokerMessage &brokerMessage) {
                          requestIds.insert(brokerMessage.requestId);
                      });
        return requestIds.size() >= static_cast<size_t>(2);
    }));
    REQUIRE(client.getResubmittedCount() >= static_cast<uint64_t>(1));
    REQUIRE(handler.failures.empty());

    // nothing answers, so the job ends once at its time
    REQUIRE(advanceUntil(reactor, 250ms, 120000ms, [this]() noexcept {
        return !handler.failures.empty();
    }));
    REQUIRE(handler.failures.size() == static_cast<size_t>(1));
    REQUIRE(handler.failures.at(0).jobId == jobId);
    REQUIRE(handler.failures.at(0).jobqStatusType == JobqDefinitions::JobqStatusType::CANCELLED);
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
    REQUIRE(handler.callCount == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestJobClient,
                 "Large result arrives in chunks with credit and a checked trailer",
                 "[JobClient][testChunks]")
{
    // submit a job and accept it
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    const uint64_t jobId = submit(client, "render", std::vector<uint8_t>());
    const uint16_t submitType = getType(JobqDefinitions::MessageType::SUBMIT);
    REQUIRE(waitForCount(reactor, firstBroker, submitType, 1));
    const std::string routingName = client.getRoutingName();

    // eight chunks of different sizes, each within the chunk size of the build
    static constexpr uint64_t chunkCount = 8;
    static constexpr uint64_t baseChunkSize = JobqSettings::ResultChunkSize / 2;
    static constexpr uint64_t chunkSizeStep = 10;
    std::vector<uint8_t> whole;
    for (uint64_t index = 0; index < chunkCount; ++index) {
        const std::vector<uint8_t> data(baseChunkSize + index * chunkSizeStep,
                                        static_cast<uint8_t>(index + 1));
        sendChunk(firstBroker, routingName, jobId, 1, index, chunkCount, data);
        whole.insert(whole.end(), data.cbegin(), data.cend());
    }
    REQUIRE(waitUntil(reactor, [this]() noexcept { return handler.chunks.size() == chunkCount; }));

    // the handler saw every chunk in order, nothing was kept, the job is still open
    for (uint64_t index = 0; index < chunkCount; ++index) {
        REQUIRE(handler.chunks.at(index).jobId == jobId);
        REQUIRE(handler.chunks.at(index).attempt == static_cast<uint32_t>(1));
        REQUIRE(handler.chunks.at(index).chunkIndex == index);
        REQUIRE(handler.chunks.at(index).data
                == std::vector<uint8_t>(baseChunkSize + index * chunkSizeStep,
                                        static_cast<uint8_t>(index + 1)));
    }
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(1));
    REQUIRE(handler.results.empty());

    // credit of a step went back after every fourth chunk
    const uint16_t creditType = getType(JobqDefinitions::MessageType::CREDIT);
    REQUIRE(waitForCount(reactor, firstBroker, creditType, 2));
    const std::vector<BrokerMessage> credits = firstBroker.getMessages(creditType);
    for (size_t index = 0; index < credits.size(); ++index) {
        const JobqMessages::CreditMessage creditMessage(credits.at(index).body.data(),
                                                        credits.at(index).body.size());
        REQUIRE(creditMessage.getValid());
        REQUIRE(creditMessage.getJobId() == jobId);
        REQUIRE(creditMessage.getAttempt() == static_cast<uint32_t>(1));
        REQUIRE(creditMessage.getCredit() == JobqSettings::CHUNK_CREDIT_STEP);
        REQUIRE(credits.at(index).clientName == routingName);
        REQUIRE(credits.at(index).requestId == static_cast<uint64_t>(0));
    }
    REQUIRE(credits.size() == static_cast<size_t>(2));

    // the trailer with the right count, size and CRC32 completes the job
    sendTrailer(firstBroker,
                routingName,
                jobId,
                1,
                chunkCount,
                whole.size(),
                CRC32::getCRC32(whole.data(), whole.size()));
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.results.size() == static_cast<size_t>(1);
    }));
    REQUIRE(handler.results.at(0).first == jobId);
    REQUIRE(handler.results.at(0).second.getChunkCount() == chunkCount);
    REQUIRE(handler.results.at(0).second.getResultSize() == whole.size());
    REQUIRE(handler.failures.empty());
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestJobClient,
                 "Trailer that does not match the chunks gives CORRUPT_RESULT",
                 "[JobClient][testCorruptResult]")
{
    // four jobs, each with three chunks and a wrong trailer
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    const std::string routingName = client.getRoutingName();
    const std::vector<uint8_t> data(500, 0x42);
    std::vector<uint8_t> whole;
    for (size_t index = 0; index < 3; ++index) {
        whole.insert(whole.end(), data.cbegin(), data.cend());
    }
    const uint32_t checksum = CRC32::getCRC32(whole.data(), whole.size());
    std::vector<uint64_t> jobIds;
    for (size_t index = 0; index < 4; ++index) {
        jobIds.push_back(submit(client, "render", std::vector<uint8_t>()));
    }
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 4));
    for (size_t jobIndex = 0; jobIndex < jobIds.size(); ++jobIndex) {
        for (uint64_t index = 0; index < 3; ++index) {
            sendChunk(firstBroker, routingName, jobIds.at(jobIndex), 1, index, 3, data);
        }
    }

    // wrong CRC32, wrong size, wrong count and the attempt that sent no chunk
    sendTrailer(firstBroker, routingName, jobIds.at(0), 1, 3, whole.size(), checksum + 1);
    sendTrailer(firstBroker, routingName, jobIds.at(1), 1, 3, whole.size() + 1, checksum);
    sendTrailer(firstBroker, routingName, jobIds.at(2), 1, 4, whole.size(), checksum);
    sendTrailer(firstBroker, routingName, jobIds.at(3), 2, 3, whole.size(), checksum);
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.failures.size() == static_cast<size_t>(4);
    }));
    for (size_t index = 0; index < jobIds.size(); ++index) {
        REQUIRE(handler.failures.at(index).jobId == jobIds.at(index));
        REQUIRE(handler.failures.at(index).jobqStatusType
                == JobqDefinitions::JobqStatusType::CORRUPT_RESULT);
    }
    REQUIRE(handler.results.empty());
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestJobClient,
                 "Chunk index gap is ignored and the trailer check then fails",
                 "[JobClient][testChunkGap]")
{
    // chunks 0, 2 and 3 arrive, chunk 1 is lost
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    const uint64_t jobId = submit(client, "render", std::vector<uint8_t>());
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 1));
    const std::string routingName = client.getRoutingName();
    const std::vector<uint8_t> data(100, 7);
    sendChunk(firstBroker, routingName, jobId, 1, 0, 4, data);
    sendChunk(firstBroker, routingName, jobId, 1, 2, 4, data);
    sendChunk(firstBroker, routingName, jobId, 1, 3, 4, data);

    // a duplicate of chunk zero and a chunk beyond the count are ignored too
    sendChunk(firstBroker, routingName, jobId, 1, 0, 4, data);
    sendChunk(firstBroker, routingName, jobId, 1, 4, 4, data);
    sendTrailer(firstBroker,
                routingName,
                jobId,
                1,
                4,
                4 * data.size(),
                CRC32::getCRC32(data.data(), data.size()));
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.failures.size() == static_cast<size_t>(1);
    }));
    REQUIRE(handler.failures.at(0).jobqStatusType
            == JobqDefinitions::JobqStatusType::CORRUPT_RESULT);

    // the handler only got the chunk that was in order
    REQUIRE(handler.chunks.size() == static_cast<size_t>(1));
    REQUIRE(handler.chunks.at(0).chunkIndex == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(
    TestJobClient,
    "Chunk of a newer attempt restarts the result and the handler gets chunk zero again",
    "[JobClient][testChunkNewAttempt]")
{
    // two chunks of attempt one arrive
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    const uint64_t jobId = submit(client, "render", std::vector<uint8_t>());
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 1));
    const std::string routingName = client.getRoutingName();
    const std::vector<uint8_t> oldData(300, 1);
    const std::vector<uint8_t> newData(200, 2);
    sendChunk(firstBroker, routingName, jobId, 1, 0, 3, oldData);
    sendChunk(firstBroker, routingName, jobId, 1, 1, 3, oldData);
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.chunks.size() == static_cast<size_t>(2);
    }));

    // the worker died, attempt two starts from chunk zero
    sendChunk(firstBroker, routingName, jobId, 2, 0, 2, newData);
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.chunks.size() == static_cast<size_t>(3);
    }));
    REQUIRE(handler.chunks.at(2).attempt == static_cast<uint32_t>(2));
    REQUIRE(handler.chunks.at(2).chunkIndex == static_cast<uint64_t>(0));
    REQUIRE(handler.chunks.at(2).data == newData);

    // a late chunk and a late trailer of attempt one are ignored, the job goes on
    sendChunk(firstBroker, routingName, jobId, 1, 2, 3, oldData);
    sendTrailer(firstBroker,
                routingName,
                jobId,
                1,
                3,
                900,
                CRC32::getCRC32(oldData.data(), oldData.size()));
    sendChunk(firstBroker, routingName, jobId, 2, 1, 2, newData);
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.chunks.size() == static_cast<size_t>(4);
    }));
    REQUIRE(handler.failures.empty());
    REQUIRE(handler.results.empty());
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(1));

    // the trailer of attempt two completes it
    std::vector<uint8_t> whole = newData;
    whole.insert(whole.end(), newData.cbegin(), newData.cend());
    sendTrailer(firstBroker,
                routingName,
                jobId,
                2,
                2,
                whole.size(),
                CRC32::getCRC32(whole.data(), whole.size()));
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.results.size() == static_cast<size_t>(1);
    }));
    REQUIRE(handler.results.at(0).second.getAttempt() == static_cast<uint32_t>(2));
    REQUIRE(handler.failures.empty());
}

TEST_CASE_METHOD(TestJobClient,
                 "Chunks of a job that no one waits for and malformed chunks are dropped",
                 "[JobClient][testChunkDropped]")
{
    // one job
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    const uint64_t jobId = submit(client, "render", std::vector<uint8_t>());
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 1));
    const std::string routingName = client.getRoutingName();
    const std::vector<uint8_t> data(100, 3);

    // drop a chunk of another job, one without its data frame, one without a header and one beyond its count
    sendChunk(firstBroker, routingName, 12345, 1, 0, 2, data);
    firstBroker.sendMessage(routingName,
                            getType(JobqDefinitions::MessageType::CHUNK),
                            0,
                            JobqMessages::ChunkMessage(jobId, 1, 0, 2).getBytes());
    firstBroker.sendFrames(routingName, {{1, 2, 3}, {4, 5, 6}});
    sendChunk(firstBroker, routingName, jobId, 1, 5, 2, data);

    // a chunk after these still goes through
    sendChunk(firstBroker, routingName, jobId, 1, 0, 2, data);
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.chunks.size() == static_cast<size_t>(1);
    }));
    REQUIRE(handler.chunks.at(0).jobId == jobId);
    REQUIRE(handler.failures.empty());
}

TEST_CASE_METHOD(TestJobClient,
                 "Client drops malformed messages and goes on",
                 "[JobClient][testMalformed]")
{
    // one job
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    const uint64_t jobId = submit(client, "echo", std::vector<uint8_t>());
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 1));
    const std::string routingName = client.getRoutingName();

    // garbage, a RESULT, a FAILED and an ACCEPTED with broken bodies, and a message of three frames
    firstBroker.sendFrames(routingName, {{0xC1, 0xC1}});
    firstBroker.sendMessage(routingName, getType(JobqDefinitions::MessageType::RESULT), 0, {0x90});
    firstBroker.sendMessage(routingName, getType(JobqDefinitions::MessageType::FAILED), 0, {0x90});
    firstBroker.sendMessage(routingName,
                            getType(JobqDefinitions::MessageType::ACCEPTED),
                            firstBroker.getMessages(getType(JobqDefinitions::MessageType::SUBMIT))
                                .at(0)
                                .requestId,
                            {0x90});
    firstBroker.sendFrames(routingName, {{1}, {2}, {3}});

    // the job is still open and a real result ends it
    sendResult(firstBroker, routingName, jobId, getBytes("fine"));
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.results.size() == static_cast<size_t>(1);
    }));
    REQUIRE(handler.failures.empty());
    REQUIRE(client.getDuplicateCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobClient,
                 "Handler may submit a job from inside its callback",
                 "[JobClient][testReentrant]")
{
    // the handler submits a follow-up job when the first result arrives
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    handler.followUpClient = &client;
    const uint64_t jobId = submit(client, "echo", std::vector<uint8_t>());
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 1));
    sendResult(firstBroker, client.getRoutingName(), jobId, getBytes("first"));
    REQUIRE(waitUntil(reactor, [this]() noexcept {
        return handler.results.size() == static_cast<size_t>(1);
    }));

    // the follow-up job was sent
    REQUIRE(handler.followUpStatusType == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 2));
    REQUIRE(getSubmission(firstBroker, 1).getJobId() == handler.followUpJobId);
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(
    TestJobClient,
    "Closing the client ends every unfinished job with CANCELLED once and refuses new jobs",
    "[JobClient][testClose]")
{
    // three unfinished jobs
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    std::set<uint64_t> jobIds;
    for (size_t index = 0; index < 3; ++index) {
        jobIds.insert(submit(client, "echo", std::vector<uint8_t>()));
    }
    REQUIRE(waitForCount(reactor, firstBroker, getType(JobqDefinitions::MessageType::SUBMIT), 3));

    // close ends them
    client.close();
    REQUIRE(handler.failures.size() == static_cast<size_t>(3));
    std::set<uint64_t> failedJobIds;
    for (size_t index = 0; index < handler.failures.size(); ++index) {
        failedJobIds.insert(handler.failures.at(index).jobId);
        REQUIRE(handler.failures.at(index).jobqStatusType
                == JobqDefinitions::JobqStatusType::CANCELLED);
    }
    REQUIRE(failedJobIds == jobIds);
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
    REQUIRE(client.getEndpoint().empty());

    // a second close and a new job do nothing
    client.close();
    REQUIRE(handler.failures.size() == static_cast<size_t>(3));
    uint64_t jobId = 0;
    REQUIRE_FALSE(client.submitJob(getHeader("echo"), std::vector<uint8_t>(), jobId)
                  == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(handler.callCount == static_cast<size_t>(3));
}

TEST_CASE_METHOD(TestJobClient,
                 "Ended job ids are kept in a bounded set, the oldest one is forgotten",
                 "[JobClient][testFinishedBound]")
{
    // end one job more than the client remembers, in batches below its quota
    firstBroker.setAutoResult(true);
    JobClient::JobClient client(context, mockClock, handler, getConfiguration());
    Reactor::Reactor reactor(client, mockClock);
    REQUIRE(client.open(reactor));
    static constexpr size_t jobCount = JobqSettings::MAXIMUM_RETAINED_JOB_COUNT + 1;
    uint64_t firstJobId = 0;
    size_t submittedCount = 0;
    while (submittedCount < jobCount) {
        // a batch of the quota size
        const size_t batchCount = std::min(JobqSettings::MAXIMUM_CLIENT_QUEUED_JOB_COUNT / 2,
                                           jobCount - submittedCount);
        for (size_t index = 0; index < batchCount; ++index) {
            const uint64_t jobId = submit(client, "echo", std::vector<uint8_t>());
            if (submittedCount + index == 0) {
                firstJobId = jobId;
            }
        }
        submittedCount += batchCount;
        REQUIRE(waitUntil(reactor, [this, submittedCount]() noexcept {
            return handler.results.size() == submittedCount;
        }));
    }
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));

    // a second result of the newest job is a duplicate, one of the oldest job is forgotten
    sendResult(firstBroker, client.getRoutingName(), firstJobId + jobCount - 1, getBytes("again"));
    REQUIRE(waitUntil(reactor, [&client]() {
        return client.getDuplicateCount() == static_cast<uint64_t>(1);
    }));
    sendResult(firstBroker, client.getRoutingName(), firstJobId, getBytes("again"));

    // the result of a new job comes after it on the same pipe, so the forgotten one was taken first
    [[maybe_unused]] const uint64_t lastJobId = submit(client, "echo", std::vector<uint8_t>());
    REQUIRE(
        waitUntil(reactor, [this]() noexcept { return handler.results.size() == jobCount + 1; }));
    REQUIRE(client.getDuplicateCount() == static_cast<uint64_t>(1));

    // a job id that the set still holds stays a duplicate
    sendResult(firstBroker, client.getRoutingName(), firstJobId + jobCount - 2, getBytes("again"));
    REQUIRE(waitUntil(reactor, [&client]() {
        return client.getDuplicateCount() == static_cast<uint64_t>(2);
    }));
    REQUIRE(handler.results.size() == jobCount + 1);
}
