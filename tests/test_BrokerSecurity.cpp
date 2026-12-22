#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.hpp>

#include "../apps/jobq/include/Broker.h"
#include "../apps/jobq/include/BrokerSecurity.h"
#include "../apps/jobq/include/JobqDefinitions.h"
#include "../apps/jobq/include/JobqMessages.h"
#include "../apps/jobq/include/JobqSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../security/include/Crypto.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/KeyStore.h"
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
     * Open the DEALER as a CURVE client that pins the key of the broker and connect it, the name goes into its submissions.
     */
    [[nodiscard]] bool openSecure(const std::string &endpoint,
                                  const std::string &name,
                                  const CurveKeyPair::CurveKeyPair &clientKeys,
                                  const std::string &serverPublicKey)
    {
        // a denied connection retries slowly, so a test sees one denial
        this->clientName = name;
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        socketOptions.mechanismType = Definitions::MechanismType::CURVE;
        socketOptions.curvePublicKey = clientKeys.publicKey;
        socketOptions.curveSecretKey = clientKeys.secretKey;
        socketOptions.curveServerKey = serverPublicKey;
        socketOptions.reconnectPeriod = 5000ms;
        socketOptions.reconnectMaximumPeriod = 5000ms;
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

class KeyDirectory
{
public:
    /*
     * Key files and the policy file of one test in the working directory, removed when the test ends.
     * The tests of the executable run one after another, so the fixed names of the policy and the broker key are free.
     */
    explicit KeyDirectory()
        : path(".")
        , names()
        , keyPairs()
    {
        // the library of the keys must be ready and a policy of a test that stopped early goes
        REQUIRE(Crypto::initialize());
        [[maybe_unused]] const int removed = this->removeFiles();
    }
    ~KeyDirectory()
    {
        // remove the files
        [[maybe_unused]] const int removed = this->removeFiles();
    }

    // delete copy and move operators
    KeyDirectory(const KeyDirectory &other) = delete;
    KeyDirectory &operator=(const KeyDirectory &other) = delete;
    KeyDirectory(KeyDirectory &&other) noexcept = delete;
    KeyDirectory &operator=(KeyDirectory &&other) noexcept = delete;

public:
    /*
     * Get the path of the directory.
     */
    [[nodiscard]] std::string getPath() const
    {
        // expose the path
        return this->path;
    }

    /*
     * Make a key pair and write its two files under the name.
     */
    void addKey(const std::string &name)
    {
        // a new pair for the name
        CurveKeyPair::CurveKeyPair curveKeyPair;
        REQUIRE(CurveKeys::generate(curveKeyPair) == CurveKeys::KeyStatusType::VALID);
        this->addKeyPair(name, curveKeyPair);
    }

    /*
     * Write the two files of a given key pair under the name.
     */
    void addKeyPair(const std::string &name, const CurveKeyPair::CurveKeyPair &curveKeyPair)
    {
        // save and remember
        const KeyStore::KeyStore keyStore(this->path);
        REQUIRE(keyStore.saveKeyPair(name, curveKeyPair) == CurveKeys::KeyStatusType::VALID);
        this->names.push_back(name);
        this->keyPairs[name] = curveKeyPair;
    }

    /*
     * Add the keys of the standard policy and the key of the broker.
     */
    void addStandardKeys()
    {
        // one key per name of the policy
        const std::vector<std::string> keyNames
            = {"alice", "bob", "carol", "wendy", "wanda", "mona", "broker"};
        std::for_each(keyNames.cbegin(), keyNames.cend(), [this](const std::string &keyName) {
            this->addKey(keyName);
        });
    }

    /*
     * Write the policy file.
     */
    void writePolicy(const std::string &text) const
    {
        // replace the file
        std::ofstream policyFile(this->getPolicyPath(), std::ios::out | std::ios::trunc);
        REQUIRE(policyFile.is_open());
        policyFile << text;
        policyFile.close();
        REQUIRE_FALSE(policyFile.fail());
    }

    /*
     * Get the key pair that was added under the name.
     */
    [[nodiscard]] CurveKeyPair::CurveKeyPair getKeyPair(const std::string &name) const
    {
        // the name must be known
        const std::map<std::string, CurveKeyPair::CurveKeyPair>::const_iterator iterator
            = this->keyPairs.find(name);
        REQUIRE_FALSE(iterator == this->keyPairs.cend());
        return iterator->second;
    }

    /*
     * Remove the files of a key name, the public key file and the secret key file.
     */
    void removeKey(const std::string &name) const
    {
        // a missing file is no error
        const KeyStore::KeyStore keyStore(this->path);
        [[maybe_unused]] const int publicResult = std::remove(
            keyStore.getPublicKeyPath(name).c_str());
        [[maybe_unused]] const int secretResult = std::remove(
            keyStore.getSecretKeyPath(name).c_str());
    }

    /*
     * Get the path of the policy file.
     */
    [[nodiscard]] std::string getPolicyPath() const
    {
        // the file of the broker
        return this->path + "/" + std::string(JobqSettings::POLICY_FILE_NAME);
    }

private:
    /*
     * Remove the policy file and the files of every key name.
     */
    [[nodiscard]] int removeFiles() const
    {
        // the key files first
        std::for_each(this->names.cbegin(), this->names.cend(), [this](const std::string &name) {
            this->removeKey(name);
        });
        return std::remove(this->getPolicyPath().c_str());
    }

private:
    std::string path;                                           // path of the directory
    std::vector<std::string> names;                             // key names with files
    std::map<std::string, CurveKeyPair::CurveKeyPair> keyPairs; // key pairs by name
};

/*
 * Get the policy of most tests, two clients, an operator, two workers and a monitor.
 */
[[nodiscard]] std::string getStandardPolicy()
{
    // one line per key name
    return "# clients, workers and monitors of the tests\n"
           "alice client checksum,render\n"
           "bob   client *\n"
           "\n"
           "carol operator *   # may list dead letters\n"
           "wendy worker checksum\n"
           "wanda worker *\n"
           "mona  monitor\n";
}

/*
 * Policy text that must fail with a part of the reason.
 */
struct PolicyCase
{
    std::string name;         // name of the case in the report
    std::string policyText;   // content of the policy file
    std::string expectedText; // text that the reason holds
};

} // namespace

class TestBrokerSecurity
{
public:
    /*
     * Broker security test fixture.
     */
    TestBrokerSecurity()
        : keyDirectory()
        , strangerKeys()
        , brokerSecurity(burstCount, refillPeriod, maximumUnfinishedCount)
        , mockClock(10000ms, 1700000000000ms)
        , context(nullptr)
        , brokerConfiguration()
        , broker(nullptr)
        , reactor(nullptr)
        , peers()
    {
        // initialize the standard keys, the policy and the keys of a stranger
        this->keyDirectory.addStandardKeys();
        this->keyDirectory.writePolicy(getStandardPolicy());
        REQUIRE(CurveKeys::generate(this->strangerKeys) == CurveKeys::KeyStatusType::VALID);

        // initialize context
        this->context.reset(new Context::Context());

        // initialize the configuration, the keys and wildcard endpoints on the loopback address
        this->brokerConfiguration.brokerName = "broker-test";
        this->brokerConfiguration.keyDirectory = this->keyDirectory.getPath();
        this->brokerConfiguration.clientEndpoint = TestSupport::getWildcardEndpoint();
        this->brokerConfiguration.workerEndpoint = TestSupport::getWildcardEndpoint();
        this->brokerConfiguration.statisticsEndpoint = TestSupport::getWildcardEndpoint();
        this->brokerConfiguration.selectionStrategyType
            = WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED;
    }
    ~TestBrokerSecurity()
    {
        // close the peers before the broker and the broker before the context and the key files
        this->peers.clear();
        this->reactor.reset(nullptr);
        this->broker.reset(nullptr);
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestBrokerSecurity(const TestBrokerSecurity &other) = delete;
    TestBrokerSecurity &operator=(const TestBrokerSecurity &other) = delete;
    TestBrokerSecurity(TestBrokerSecurity &&other) noexcept = delete;
    TestBrokerSecurity &operator=(TestBrokerSecurity &&other) noexcept = delete;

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
     * Let the broker poll once and run its timers.
     */
    void pump()
    {
        // one poll without a wait
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = this->reactor->runOnce(0ms);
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
     * Get a counter of the control statistics of the broker, 0 when the broker does not list it.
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
     * Skip a test whose ZAP requests do not fit into the frame count of this build, such as the small-limit build.
     */
    static void skipWithoutZapFrames()
    {
        // a CURVE request has seven frames, the ZAP handler gets none of them in a smaller build
        static constexpr size_t zapRequestFrameCount = 7;
        if (Settings::MaximumFrameCount < zapRequestFrameCount) {
            SKIP("The maximum frame count of this build is below the frames of a ZAP request");
        }
    }

    /*
     * Load the standard policy.
     */
    void loadStandardPolicy()
    {
        // the policy must load
        std::string errorText;
        REQUIRE(this->brokerSecurity.loadPolicy(this->keyDirectory.getPath(), errorText));
        REQUIRE(errorText.empty());
    }

    /*
     * Submit one job of a key with a small payload.
     */
    [[nodiscard]] JobqDefinitions::JobqStatusType submitJob(
        const std::string &clientName,
        const std::string &userId,
        const std::string &service,
        const std::chrono::milliseconds currentTime,
        const size_t unfinishedCount = 0,
        const size_t payloadSize = 10)
    {
        // the limit is not needed here
        uint64_t limit = 0;
        return this->brokerSecurity.checkSubmission(clientName,
                                                    userId,
                                                    service,
                                                    payloadSize,
                                                    unfinishedCount,
                                                    currentTime,
                                                    limit);
    }

    /*
     * Make a peer with the keys of a key name, to the client or the worker endpoint.
     */
    [[nodiscard]] MockPeer &makeSecurePeer(const std::string &name,
                                           const bool worker,
                                           const CurveKeyPair::CurveKeyPair &peerKeys)
    {
        // open and connect with the key of the broker pinned
        this->peers.push_back(
            std::unique_ptr<MockPeer>(new MockPeer(*this->context, this->mockClock, name)));
        MockPeer &peer = *this->peers.back();
        const std::string endpoint = worker ? this->broker->getWorkerEndpoint()
                                            : this->broker->getClientEndpoint();
        REQUIRE(peer.openSecure(endpoint,
                                name,
                                peerKeys,
                                this->keyDirectory.getKeyPair("broker").publicKey));
        return peer;
    }

    /*
     * Make a peer with the keys of a key name that the directory holds.
     */
    [[nodiscard]] MockPeer &makeKeyPeer(const std::string &name,
                                        const bool worker,
                                        const std::string &keyName)
    {
        // the pair of the key name
        return this->makeSecurePeer(name, worker, this->keyDirectory.getKeyPair(keyName));
    }

protected:
    static constexpr size_t burstCount = 3;                           // submissions in one burst
    static constexpr std::chrono::milliseconds refillPeriod = 1000ms; // time for one more submission
    static constexpr size_t maximumUnfinishedCount = 5;               // unfinished jobs of a client

    KeyDirectory keyDirectory;                       // keys and policy of the test
    CurveKeyPair::CurveKeyPair strangerKeys;         // keys that the policy does not list
    BrokerSecurity::BrokerSecurity brokerSecurity;   // security under test without a broker
    MockClock::MockClock mockClock;                  // clock of the broker and the peers
    std::unique_ptr<Context::Context> context;       // context of the sockets
    Broker::BrokerConfiguration brokerConfiguration; // configuration of the secured broker
    std::unique_ptr<Broker::Broker> broker;          // broker under test
    std::unique_ptr<Reactor::Reactor> reactor;       // reactor of the broker
    std::vector<std::unique_ptr<MockPeer>> peers;    // peers of the test
};

TEST_CASE_METHOD(TestBrokerSecurity,
                 "Role names convert both ways",
                 "[BrokerSecurity][testRoleNames]")
{
    // the four roles
    REQUIRE(std::string(BrokerSecurity::fromRoleType(BrokerSecurity::RoleType::CLIENT)) == "client");
    REQUIRE(std::string(BrokerSecurity::fromRoleType(BrokerSecurity::RoleType::WORKER)) == "worker");
    REQUIRE(std::string(BrokerSecurity::fromRoleType(BrokerSecurity::RoleType::MONITOR))
            == "monitor");
    REQUIRE(std::string(BrokerSecurity::fromRoleType(BrokerSecurity::RoleType::OPERATOR))
            == "operator");
    REQUIRE(BrokerSecurity::toRoleType("client") == BrokerSecurity::RoleType::CLIENT);
    REQUIRE(BrokerSecurity::toRoleType("worker") == BrokerSecurity::RoleType::WORKER);
    REQUIRE(BrokerSecurity::toRoleType("monitor") == BrokerSecurity::RoleType::MONITOR);
    REQUIRE(BrokerSecurity::toRoleType("operator") == BrokerSecurity::RoleType::OPERATOR);

    // anything else is unknown, and a role is written in lower case
    REQUIRE(std::string(BrokerSecurity::fromRoleType(BrokerSecurity::RoleType::UNKNOWN))
            == "unknown");
    REQUIRE(std::string(BrokerSecurity::fromRoleType(static_cast<BrokerSecurity::RoleType>(77)))
            == "unknown");
    REQUIRE(BrokerSecurity::toRoleType("") == BrokerSecurity::RoleType::UNKNOWN);
    REQUIRE(BrokerSecurity::toRoleType("CLIENT") == BrokerSecurity::RoleType::UNKNOWN);
    REQUIRE(BrokerSecurity::toRoleType("admin") == BrokerSecurity::RoleType::UNKNOWN);
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "Without a policy every peer is allowed and the limits apply",
                 "[BrokerSecurity][testNoPolicy]")
{
    // nothing loaded
    REQUIRE_FALSE(brokerSecurity.getPolicyLoaded());
    REQUIRE(brokerSecurity.checkWorker("", "anything") == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(brokerSecurity.checkWorker("stranger", "anything")
            == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(brokerSecurity.checkOperator(""));
    REQUIRE(submitJob("c1", "", "anything", 0ms) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(submitJob("c1", "stranger", "anything", 0ms) == JobqDefinitions::JobqStatusType::DONE);
    BrokerSecurity::KeyPermission keyPermission;
    REQUIRE_FALSE(brokerSecurity.getKeyPermission("alice", keyPermission));

    // the access policy has the four domains and no key
    const AccessPolicy::AccessPolicy accessPolicy = brokerSecurity.getAccessPolicy();
    REQUIRE(accessPolicy.getDomainKnown(std::string(JobqSettings::CLIENT_ZAP_DOMAIN)));
    REQUIRE(accessPolicy.getCurveKeyCount(std::string(JobqSettings::CLIENT_ZAP_DOMAIN))
            == static_cast<size_t>(0));
    REQUIRE(accessPolicy.getCurveKeyCount(std::string(JobqSettings::PEER_ZAP_DOMAIN))
            == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "The standard policy loads with the roles and services of its keys",
                 "[BrokerSecurity][testLoadPolicy]")
{
    // load it
    REQUIRE_FALSE(brokerSecurity.getPolicyLoaded());
    loadStandardPolicy();
    REQUIRE(brokerSecurity.getPolicyLoaded());

    // a key with two services
    BrokerSecurity::KeyPermission keyPermission;
    REQUIRE(brokerSecurity.getKeyPermission("alice", keyPermission));
    REQUIRE(keyPermission.keyName == "alice");
    REQUIRE(keyPermission.roleType == BrokerSecurity::RoleType::CLIENT);
    REQUIRE(keyPermission.services == std::set<std::string>({"checksum", "render"}));
    REQUIRE(keyPermission.publicKey == keyDirectory.getKeyPair("alice").publicKey);

    // a key with the star, a comment after the services and a monitor without services
    REQUIRE(brokerSecurity.getKeyPermission("carol", keyPermission));
    REQUIRE(keyPermission.roleType == BrokerSecurity::RoleType::OPERATOR);
    REQUIRE(keyPermission.services == std::set<std::string>({"*"}));
    REQUIRE(brokerSecurity.getKeyPermission("mona", keyPermission));
    REQUIRE(keyPermission.roleType == BrokerSecurity::RoleType::MONITOR);
    REQUIRE(keyPermission.services.empty());

    // a key that the policy does not list, and the broker key is no peer of the policy
    REQUIRE_FALSE(brokerSecurity.getKeyPermission("ghost", keyPermission));
    REQUIRE_FALSE(brokerSecurity.getKeyPermission("broker", keyPermission));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "The access policy lets each role into its own domains",
                 "[BrokerSecurity][testAccessPolicy]")
{
    // the keys of every domain
    loadStandardPolicy();
    const AccessPolicy::AccessPolicy accessPolicy = brokerSecurity.getAccessPolicy();
    REQUIRE(accessPolicy.getDomainKnown(std::string(JobqSettings::CLIENT_ZAP_DOMAIN)));
    REQUIRE(accessPolicy.getDomainKnown(std::string(JobqSettings::WORKER_ZAP_DOMAIN)));
    REQUIRE(accessPolicy.getDomainKnown(std::string(JobqSettings::MONITOR_ZAP_DOMAIN)));
    REQUIRE(accessPolicy.getDomainKnown(std::string(JobqSettings::PEER_ZAP_DOMAIN)));
    REQUIRE_FALSE(accessPolicy.getDomainKnown("elsewhere"));

    // clients: alice, bob and the operator; workers: two; monitors: the monitor and the operator; peers: the broker
    REQUIRE(accessPolicy.getCurveKeyCount(std::string(JobqSettings::CLIENT_ZAP_DOMAIN))
            == static_cast<size_t>(3));
    REQUIRE(accessPolicy.getCurveKeyCount(std::string(JobqSettings::WORKER_ZAP_DOMAIN))
            == static_cast<size_t>(2));
    REQUIRE(accessPolicy.getCurveKeyCount(std::string(JobqSettings::MONITOR_ZAP_DOMAIN))
            == static_cast<size_t>(2));
    REQUIRE(accessPolicy.getCurveKeyCount(std::string(JobqSettings::PEER_ZAP_DOMAIN))
            == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A policy with only a monitor needs no services",
                 "[BrokerSecurity][testMonitorOnly]")
{
    // one monitor
    keyDirectory.writePolicy("mona monitor\n");
    loadStandardPolicy();
    const AccessPolicy::AccessPolicy accessPolicy = brokerSecurity.getAccessPolicy();
    REQUIRE(accessPolicy.getCurveKeyCount(std::string(JobqSettings::MONITOR_ZAP_DOMAIN))
            == static_cast<size_t>(1));
    REQUIRE(accessPolicy.getCurveKeyCount(std::string(JobqSettings::CLIENT_ZAP_DOMAIN))
            == static_cast<size_t>(0));
    REQUIRE(brokerSecurity.checkWorker("mona", "checksum")
            == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A wrong policy fails the whole file with its reason",
                 "[BrokerSecurity][testPolicyErrors]")
{
    // the table of wrong files, the line number is in the reason
    const std::vector<PolicyCase> policyCases = {
        {"empty file", "", "lists no key"},
        {"only comments", "# nothing here\n\n   # and nothing here\n", "lists no key"},
        {"one field", "alice\n", "1 fields"},
        {"four fields", "alice client checksum extra\n", "4 fields"},
        {"unknown role", "alice admin checksum\n", "role admin is unknown"},
        {"role in capitals", "alice CLIENT checksum\n", "role CLIENT is unknown"},
        {"client without services", "alice client\n", "needs its services"},
        {"worker without services", "wendy worker\n", "needs its services"},
        {"operator without services", "carol operator\n", "needs its services"},
        {"monitor with services", "mona monitor checksum\n", "takes no services"},
        {"empty service in the list", "alice client checksum,,render\n", "are not valid"},
        {"service of the mmi namespace", "alice client mmi.service\n", "are not valid"},
        {"too long a service",
         "alice client " + std::string(JobqSettings::MAXIMUM_SERVICE_NAME_SIZE + 1, 's') + "\n",
         "are not valid"},
        {"key name twice", "alice client checksum\nalice worker checksum\n", "appears twice"},
        {"second line wrong", "alice client checksum\nbob nobody *\n", "line 2"},
        {"key without files", "ghost client checksum\n", "ghost"},
        {"key name with a path", "../alice client checksum\n", "alice"},
    };
    std::for_each(policyCases.cbegin(), policyCases.cend(), [this](const PolicyCase &policyCase) {
        CAPTURE(policyCase.name);
        keyDirectory.writePolicy(policyCase.policyText);
        BrokerSecurity::BrokerSecurity candidate(burstCount, refillPeriod, maximumUnfinishedCount);
        std::string errorText;
        REQUIRE_FALSE(candidate.loadPolicy(keyDirectory.getPath(), errorText));
        CAPTURE(errorText);
        REQUIRE_FALSE(errorText.find(policyCase.expectedText) == std::string::npos);
        REQUIRE_FALSE(candidate.getPolicyLoaded());
        REQUIRE(candidate.checkWorker("alice", "checksum") == JobqDefinitions::JobqStatusType::DONE);
    });
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A policy file that does not exist fails",
                 "[BrokerSecurity][testNoPolicyFile]")
{
    // the directory holds keys and no policy
    REQUIRE(std::remove(keyDirectory.getPolicyPath().c_str()) == 0);
    std::string errorText;
    REQUIRE_FALSE(brokerSecurity.loadPolicy(keyDirectory.getPath(), errorText));
    REQUIRE_FALSE(errorText.find("can not be read") == std::string::npos);
    REQUIRE_FALSE(brokerSecurity.loadPolicy(keyDirectory.getPath() + "-missing", errorText));
    REQUIRE_FALSE(brokerSecurity.getPolicyLoaded());
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "Two key names must not share one public key",
                 "[BrokerSecurity][testSharedKey]")
{
    // twin names with one key pair
    CurveKeyPair::CurveKeyPair twinKeys;
    REQUIRE(CurveKeys::generate(twinKeys) == CurveKeys::KeyStatusType::VALID);
    keyDirectory.addKeyPair("twin-one", twinKeys);
    keyDirectory.addKeyPair("twin-two", twinKeys);
    keyDirectory.writePolicy("twin-one client checksum\ntwin-two worker checksum\n");
    std::string errorText;
    REQUIRE_FALSE(brokerSecurity.loadPolicy(keyDirectory.getPath(), errorText));
    REQUIRE_FALSE(errorText.find("shares its public key") == std::string::npos);
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "The policy needs the key of the broker",
                 "[BrokerSecurity][testBrokerKeyMissing]")
{
    // the public key file of the broker is gone
    keyDirectory.removeKey("broker");
    std::string errorText;
    REQUIRE_FALSE(brokerSecurity.loadPolicy(keyDirectory.getPath(), errorText));
    REQUIRE_FALSE(errorText.find("broker") == std::string::npos);
    REQUIRE_FALSE(brokerSecurity.getPolicyLoaded());
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A failed reload keeps the policy that was loaded",
                 "[BrokerSecurity][testReloadKeepsPolicy]")
{
    // a good policy, then a broken file
    loadStandardPolicy();
    keyDirectory.writePolicy("alice client\n");
    std::string errorText;
    REQUIRE_FALSE(brokerSecurity.loadPolicy(keyDirectory.getPath(), errorText));
    REQUIRE_FALSE(errorText.empty());

    // the old rules are still in force
    REQUIRE(brokerSecurity.getPolicyLoaded());
    REQUIRE(brokerSecurity.checkWorker("wendy", "checksum")
            == JobqDefinitions::JobqStatusType::DONE);
    BrokerSecurity::KeyPermission keyPermission;
    REQUIRE(brokerSecurity.getKeyPermission("bob", keyPermission));

    // a good file replaces the policy and an error text of an earlier failure is cleared
    keyDirectory.writePolicy("alice client render\n");
    REQUIRE(brokerSecurity.loadPolicy(keyDirectory.getPath(), errorText));
    REQUIRE(errorText.empty());
    REQUIRE_FALSE(brokerSecurity.getKeyPermission("bob", keyPermission));
    REQUIRE(brokerSecurity.checkWorker("wendy", "checksum")
            == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A worker may serve only the services of its key",
                 "[BrokerSecurity][testCheckWorker]")
{
    // with the standard policy
    loadStandardPolicy();
    REQUIRE(brokerSecurity.checkWorker("wendy", "checksum")
            == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(brokerSecurity.checkWorker("wendy", "render")
            == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
    REQUIRE(brokerSecurity.checkWorker("wanda", "render") == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(brokerSecurity.checkWorker("wanda", "anything")
            == JobqDefinitions::JobqStatusType::DONE);

    // other roles and strangers are no workers
    REQUIRE(brokerSecurity.checkWorker("alice", "checksum")
            == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
    REQUIRE(brokerSecurity.checkWorker("carol", "checksum")
            == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
    REQUIRE(brokerSecurity.checkWorker("mona", "checksum")
            == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
    REQUIRE(brokerSecurity.checkWorker("ghost", "checksum")
            == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
    REQUIRE(brokerSecurity.checkWorker("", "checksum")
            == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A client may submit only to the services of its key",
                 "[BrokerSecurity][testCheckSubmissionRoles]")
{
    // with the standard policy
    loadStandardPolicy();
    REQUIRE(submitJob("c-alice", "alice", "checksum", 0ms) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(submitJob("c-alice", "alice", "render", 0ms) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(submitJob("c-alice", "alice", "report", 0ms)
            == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
    REQUIRE(submitJob("c-bob", "bob", "report", 0ms) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(submitJob("c-carol", "carol", "report", 0ms) == JobqDefinitions::JobqStatusType::DONE);

    // workers, monitors and strangers do not submit
    REQUIRE(submitJob("c-wendy", "wendy", "checksum", 0ms)
            == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
    REQUIRE(submitJob("c-mona", "mona", "checksum", 0ms)
            == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
    REQUIRE(submitJob("c-ghost", "ghost", "checksum", 0ms)
            == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
    REQUIRE(submitJob("c-none", "", "checksum", 0ms)
            == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
    REQUIRE(brokerSecurity.getRefusedCount() == static_cast<uint64_t>(5));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "Only an operator lists dead letters",
                 "[BrokerSecurity][testCheckOperator]")
{
    // the standard policy
    loadStandardPolicy();
    REQUIRE(brokerSecurity.checkOperator("carol"));
    REQUIRE_FALSE(brokerSecurity.checkOperator("alice"));
    REQUIRE_FALSE(brokerSecurity.checkOperator("bob"));
    REQUIRE_FALSE(brokerSecurity.checkOperator("wanda"));
    REQUIRE_FALSE(brokerSecurity.checkOperator("mona"));
    REQUIRE_FALSE(brokerSecurity.checkOperator("ghost"));
    REQUIRE_FALSE(brokerSecurity.checkOperator(""));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A payload above the limit is refused with the limit",
                 "[BrokerSecurity][testPayloadLimit]")
{
    // the limit itself passes, one byte more does not
    uint64_t limit = 0;
    REQUIRE(
        brokerSecurity
            .checkSubmission("c1", "", "checksum", JobqSettings::MaximumPayloadSize, 0, 0ms, limit)
        == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(limit == static_cast<uint64_t>(0));
    REQUIRE(brokerSecurity.checkSubmission(
                "c1", "", "checksum", JobqSettings::MaximumPayloadSize + 1, 0, 0ms, limit)
            == JobqDefinitions::JobqStatusType::PAYLOAD_TOO_LARGE);
    REQUIRE(limit == static_cast<uint64_t>(JobqSettings::MaximumPayloadSize));
    REQUIRE(brokerSecurity.getRefusedCount() == static_cast<uint64_t>(1));

    // a refused payload does not use a token of the bucket
    REQUIRE(submitJob("c1", "", "checksum", 0ms) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(submitJob("c1", "", "checksum", 0ms) == JobqDefinitions::JobqStatusType::DONE);
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "The bucket allows a burst and refills one submission per period",
                 "[BrokerSecurity][testRateLimit]")
{
    // the burst passes at one instant
    uint64_t limit = 0;
    for (size_t index = 0; index < burstCount; ++index) {
        REQUIRE(brokerSecurity.checkSubmission("c1", "", "checksum", 1, 0, 0ms, limit)
                == JobqDefinitions::JobqStatusType::DONE);
    }

    // the next one is over the quota and names the burst as its limit
    REQUIRE(brokerSecurity.checkSubmission("c1", "", "checksum", 1, 0, 0ms, limit)
            == JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED);
    REQUIRE(limit == static_cast<uint64_t>(burstCount));
    REQUIRE(submitJob("c1", "", "checksum", refillPeriod - 1ms)
            == JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED);

    // one period brings one submission back
    REQUIRE(submitJob("c1", "", "checksum", refillPeriod) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(submitJob("c1", "", "checksum", refillPeriod)
            == JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED);

    // another client has a bucket of its own
    REQUIRE(submitJob("c2", "", "checksum", refillPeriod) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(brokerSecurity.getClientCount() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "The quota belongs to the key and not to the routing id",
                 "[BrokerSecurity][testQuotaPerKey]")
{
    // alice uses three connections with one key, the burst is shared
    loadStandardPolicy();
    REQUIRE(submitJob("conn-1", "alice", "checksum", 0ms) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(submitJob("conn-2", "alice", "checksum", 0ms) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(submitJob("conn-3", "alice", "checksum", 0ms) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(submitJob("conn-4", "alice", "checksum", 0ms)
            == JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED);
    REQUIRE(brokerSecurity.getClientCount() == static_cast<size_t>(1));

    // bob is not hurt by the use of alice
    REQUIRE(submitJob("conn-1", "bob", "checksum", 0ms) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(brokerSecurity.getClientCount() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A client with too many unfinished jobs is refused with the cap",
                 "[BrokerSecurity][testUnfinishedCap]")
{
    // one below the cap passes, the cap itself does not
    uint64_t limit = 0;
    REQUIRE(brokerSecurity
                .checkSubmission("c1", "", "checksum", 1, maximumUnfinishedCount - 1, 0ms, limit)
            == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(
        brokerSecurity.checkSubmission("c1", "", "checksum", 1, maximumUnfinishedCount, 0ms, limit)
        == JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED);
    REQUIRE(limit == static_cast<uint64_t>(maximumUnfinishedCount));
    REQUIRE(brokerSecurity
                .checkSubmission("c1", "", "checksum", 1, maximumUnfinishedCount + 100, 0ms, limit)
            == JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED);
    REQUIRE(brokerSecurity.getRefusedCount() == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "Idle clients leave the table after the retention period",
                 "[BrokerSecurity][testRemoveIdleClients]")
{
    // two clients submit at different times
    REQUIRE(submitJob("early", "", "checksum", 0ms) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(submitJob("late", "", "checksum", 10000ms) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(brokerSecurity.getClientCount() == static_cast<size_t>(2));

    // nobody is idle long enough yet
    REQUIRE(brokerSecurity.removeIdleClients(JobqSettings::RESULT_RETENTION_PERIOD_MSEC - 1ms)
            == static_cast<size_t>(0));
    REQUIRE(brokerSecurity.getClientCount() == static_cast<size_t>(2));

    // the first one is idle for the whole period
    REQUIRE(brokerSecurity.removeIdleClients(JobqSettings::RESULT_RETENTION_PERIOD_MSEC)
            == static_cast<size_t>(1));
    REQUIRE(brokerSecurity.getClientCount() == static_cast<size_t>(1));
    REQUIRE(brokerSecurity.removeIdleClients(JobqSettings::RESULT_RETENTION_PERIOD_MSEC + 10000ms)
            == static_cast<size_t>(1));
    REQUIRE(brokerSecurity.getClientCount() == static_cast<size_t>(0));

    // a forgotten client starts with a full bucket again
    for (size_t index = 0; index < burstCount; ++index) {
        REQUIRE(
            submitJob("early", "", "checksum", JobqSettings::RESULT_RETENTION_PERIOD_MSEC + 20000ms)
            == JobqDefinitions::JobqStatusType::DONE);
    }
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A client that keeps submitting is not forgotten",
                 "[BrokerSecurity][testBusyClientStays]")
{
    // a submission now and then refreshes the time of the client
    REQUIRE(submitJob("busy", "", "checksum", 0ms) == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(submitJob("busy", "", "checksum", JobqSettings::RESULT_RETENTION_PERIOD_MSEC - 1ms)
            == JobqDefinitions::JobqStatusType::DONE);
    REQUIRE(brokerSecurity.removeIdleClients(JobqSettings::RESULT_RETENTION_PERIOD_MSEC)
            == static_cast<size_t>(0));
    REQUIRE(brokerSecurity.getClientCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A key of the policy runs a job through the secured broker",
                 "[BrokerSecurity][testCurveJob]")
{
    // the secured broker needs the ZAP frames
    skipWithoutZapFrames();

    // alice submits, wendy serves
    REQUIRE(startBroker());
    MockPeer &client = makeKeyPeer("alice-1", false, "alice");
    MockPeer &worker = makeKeyPeer("wendy-1", true, "wendy");
    REQUIRE(sendReady(worker, "wendy-1", "checksum", 1));
    REQUIRE(submit(client, 1, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(client, resultMessage));
    REQUIRE(resultMessage.getJobId() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A key outside the policy never reaches the broker",
                 "[BrokerSecurity][testCurveStranger]")
{
    // the secured broker needs the ZAP frames
    skipWithoutZapFrames();

    // the stranger sends a job and a registration (a send after the denial finds no connection and fails)
    REQUIRE(startBroker());
    MockPeer &stranger = makeSecurePeer("stranger-c", false, strangerKeys);
    MockPeer &strangerWorker = makeSecurePeer("stranger-w", true, strangerKeys);
    [[maybe_unused]] const bool submitted = submit(stranger, 1, "checksum");
    [[maybe_unused]] const bool registered = sendReady(strangerWorker, "stranger-w", "checksum", 1);

    // a key of the policy that connects later is served, which shows that the broker polled
    MockPeer &client = makeKeyPeer("alice-2", false, "alice");
    REQUIRE(submit(client, 2, "checksum"));
    uint64_t queuedCount = 0;
    REQUIRE(waitAccepted(client, 2, queuedCount));

    // nothing of the stranger arrived
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::SUBMITTED) == static_cast<uint64_t>(1));
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(0));
    REQUIRE(
        stranger.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::ACCEPTED))
        == static_cast<size_t>(0));
    REQUIRE(strangerWorker.getCount(
                JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::DISCONNECT))
            == static_cast<size_t>(0));

    // the control statistics count both denials of the stranger and the handshake of alice
    REQUIRE(waitCondition([this]() { return getControlValue("zap_denied") >= 2; }));
    REQUIRE(getControlValue("zap_allowed") >= static_cast<uint64_t>(1));
    REQUIRE(getControlValue("zap_malformed") == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(
    TestBrokerSecurity,
    "A client key does not open the worker socket and a worker key does not open the client socket",
    "[BrokerSecurity][testCurveDomains]")
{
    // the secured broker needs the ZAP frames
    skipWithoutZapFrames();

    // alice tries the worker socket, wendy the client socket (a send after the denial finds no connection and fails)
    REQUIRE(startBroker());
    MockPeer &clientAtWorkers = makeKeyPeer("alice-3", true, "alice");
    MockPeer &workerAtClients = makeKeyPeer("wendy-3", false, "wendy");
    [[maybe_unused]] const bool registered = sendReady(clientAtWorkers, "alice-3", "checksum", 1);
    [[maybe_unused]] const bool submitted = submit(workerAtClients, 1, "checksum");

    // the right sockets work, so the broker has polled
    MockPeer &client = makeKeyPeer("alice-4", false, "alice");
    MockPeer &worker = makeKeyPeer("wendy-4", true, "wendy");
    REQUIRE(sendReady(worker, "wendy-4", "checksum", 1));
    REQUIRE(submit(client, 2, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::SUBMITTED) == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A worker is refused for a service that its key does not serve",
                 "[BrokerSecurity][testWorkerService]")
{
    // the secured broker needs the ZAP frames
    skipWithoutZapFrames();

    // wendy serves checksum only
    REQUIRE(startBroker());
    MockPeer &worker = makeKeyPeer("wendy-5", true, "wendy");
    REQUIRE(sendReady(worker, "wendy-5", "report", 1));
    JobqDefinitions::JobqStatusType jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    REQUIRE(waitDisconnect(worker, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(0));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::REFUSED_WORKERS)
            == static_cast<uint64_t>(1));

    // her own service works, and the star worker serves anything
    REQUIRE(sendReady(worker, "wendy-5", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));
    MockPeer &starWorker = makeKeyPeer("wanda-5", true, "wanda");
    REQUIRE(sendReady(starWorker, "wanda-5", "report", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(2); }));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A worker name of another key is refused and the same key takes it over",
                 "[BrokerSecurity][testWorkerName]")
{
    // the secured broker needs the ZAP frames
    skipWithoutZapFrames();

    // wendy registers the worker name first
    REQUIRE(startBroker());
    MockPeer &wendy = makeKeyPeer("wendy-11", true, "wendy");
    REQUIRE(sendReady(wendy, "shared-worker", "checksum", 1));
    REQUIRE(waitCondition([this]() { return broker->getWorkerCount() == static_cast<size_t>(1); }));

    // wanda may serve checksum but not under the name of a worker of wendy
    MockPeer &wanda = makeKeyPeer("wanda-11", true, "wanda");
    REQUIRE(sendReady(wanda, "shared-worker", "checksum", 1));
    JobqDefinitions::JobqStatusType jobqStatusType = JobqDefinitions::JobqStatusType::UNKNOWN;
    REQUIRE(waitDisconnect(wanda, jobqStatusType));
    REQUIRE(jobqStatusType == JobqDefinitions::JobqStatusType::NOT_AUTHORISED);
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::REFUSED_WORKERS)
            == static_cast<uint64_t>(1));

    // the worker of wendy keeps its job
    MockPeer &alice = makeKeyPeer("alice-11", false, "alice");
    REQUIRE(submit(alice, 1, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(wendy, jobMessage));

    // another connection of wendy takes the name over after a restart of the worker
    MockPeer &wendyAgain = makeKeyPeer("wendy-12", true, "wendy");
    REQUIRE(sendReady(wendyAgain, "shared-worker", "checksum", 1));
    JobqMessages::JobMessage requeuedJob(nullptr, 0);
    REQUIRE(waitJob(wendyAgain, requeuedJob));
    REQUIRE(requeuedJob.getJobHeader().attempt == static_cast<uint32_t>(2));
    REQUIRE(broker->getWorkerCount() == static_cast<size_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::REFUSED_WORKERS)
            == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "Two connections of one key share the burst of the key",
                 "[BrokerSecurity][testSharedBurst]")
{
    // the secured broker needs the ZAP frames
    skipWithoutZapFrames();

    // two connections of alice send the burst of the key between them
    REQUIRE(startBroker());
    MockPeer &firstAlice = makeKeyPeer("alice-13", false, "alice");
    MockPeer &secondAlice = makeKeyPeer("alice-14", false, "alice");
    static constexpr uint64_t firstCount = 150;
    for (uint64_t jobId = 1; jobId <= firstCount; ++jobId) {
        REQUIRE(submit(firstAlice, jobId, "checksum"));
    }
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == firstCount;
    }));
    static constexpr uint64_t secondCount = JobqSettings::CLIENT_BURST_COUNT - firstCount;
    for (uint64_t jobId = 1; jobId <= secondCount + 1; ++jobId) {
        REQUIRE(submit(secondAlice, jobId, "checksum"));
    }

    // the job above the burst of the key is refused with the burst as its limit
    uint64_t limit = 0;
    REQUIRE(waitRejected(secondAlice,
                         secondCount + 1,
                         JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED,
                         limit));
    REQUIRE(limit == static_cast<uint64_t>(JobqSettings::CLIENT_BURST_COUNT));
    REQUIRE(waitCondition([this]() {
        return broker->getJobCount(JobqDefinitions::JobStateType::QUEUED)
               == JobqSettings::CLIENT_BURST_COUNT;
    }));

    // a connection of bob has its own burst
    MockPeer &bob = makeKeyPeer("bob-13", false, "bob");
    REQUIRE(submit(bob, 1, "checksum"));
    uint64_t queuedCount = 0;
    REQUIRE(waitAccepted(bob, 1, queuedCount));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A client is refused for a service that its key does not use",
                 "[BrokerSecurity][testClientService]")
{
    // the secured broker needs the ZAP frames
    skipWithoutZapFrames();

    // alice may use checksum and render, bob everything
    REQUIRE(startBroker());
    MockPeer &alice = makeKeyPeer("alice-6", false, "alice");
    MockPeer &bob = makeKeyPeer("bob-6", false, "bob");
    REQUIRE(submit(alice, 1, "report"));
    uint64_t limit = 0;
    REQUIRE(waitRejected(alice, 1, JobqDefinitions::JobqStatusType::NOT_AUTHORISED, limit));
    REQUIRE(submit(bob, 1, "report"));
    uint64_t queuedCount = 0;
    REQUIRE(waitAccepted(bob, 1, queuedCount));
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(1));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::REJECTED) == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "Only an operator reads the dead letters",
                 "[BrokerSecurity][testDeadLettersOperator]")
{
    // the secured broker needs the ZAP frames
    skipWithoutZapFrames();

    // a client key asks, then the operator key asks
    REQUIRE(startBroker());
    MockPeer &alice = makeKeyPeer("alice-7", false, "alice");
    MockPeer &carol = makeKeyPeer("carol-7", false, "carol");
    const std::vector<uint8_t> subject = {'c', 'h', 'e', 'c', 'k', 's', 'u', 'm'};
    REQUIRE(submit(
        alice, 1, "mmi.deadletters", 1, JobqDefinitions::PriorityType::NORMAL, 0ms, 0, subject));
    uint64_t limit = 0;
    REQUIRE(waitRejected(alice, 1, JobqDefinitions::JobqStatusType::NOT_AUTHORISED, limit));
    REQUIRE(submit(
        carol, 1, "mmi.deadletters", 1, JobqDefinitions::PriorityType::NORMAL, 0ms, 0, subject));
    JobqMessages::ResultMessage resultMessage(nullptr, 0);
    REQUIRE(waitResult(carol, resultMessage));
    const JobqMessages::DeadLetterList deadLetterList(resultMessage.getPayload().data(),
                                                      resultMessage.getPayload().size());
    REQUIRE(deadLetterList.getValid());
    REQUIRE(deadLetterList.getDeadLetters().empty());

    // the operator submits ordinary jobs too
    REQUIRE(submit(carol, 2, "checksum"));
    uint64_t queuedCount = 0;
    REQUIRE(waitAccepted(carol, 2, queuedCount));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A payload at the limit is taken and one above it is an error",
                 "[BrokerSecurity][testCurvePayload]")
{
    // the secured broker needs the ZAP frames
    skipWithoutZapFrames();

    // alice sends the largest payload
    REQUIRE(startBroker());
    MockPeer &alice = makeKeyPeer("alice-8", false, "alice");
    const std::vector<uint8_t> largestPayload(JobqSettings::MaximumPayloadSize, 1);
    const std::string service = "checksum";
    REQUIRE(submitWithPayload(alice, 1, service, 1, largestPayload));
    uint64_t queuedCount = 0;
    REQUIRE(waitAccepted(alice, 1, queuedCount));

    // one byte more fits a binary of the writer but not the reader of a submission
    JobqMessages::JobHeader jobHeader;
    jobHeader.service = service;
    jobHeader.priorityType = JobqDefinitions::PriorityType::NORMAL;
    const JobqMessages::SubmitRequest
        tooLarge(2, jobHeader, std::vector<uint8_t>(JobqSettings::MaximumPayloadSize + 1, 1), "");
    REQUIRE(tooLarge.getValid());
    REQUIRE(alice.send(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::SUBMIT),
                       5,
                       tooLarge.getBytes()));

    // check the error response and the queue
    ReceivedMessage errorMessage;
    REQUIRE(waitType(alice,
                     Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE),
                     errorMessage));
    REQUIRE(errorMessage.envelope.getRequestId() == static_cast<uint64_t>(5));
    const ControlMessages::ErrorResponse errorResponse(errorMessage.envelope.getBody().data(),
                                                       errorMessage.envelope.getBody().size());
    REQUIRE(errorResponse.getValid());
    REQUIRE(errorResponse.getRefusedMessageStatusType()
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(broker->getJobCount(JobqDefinitions::JobStateType::QUEUED) == static_cast<size_t>(1));
}

TEST_CASE_METHOD(
    TestBrokerSecurity,
    "A key that claims the client name of another key gets nothing and the owner loses nothing",
    "[BrokerSecurity][testHijack]")
{
    // the secured broker needs the ZAP frames
    skipWithoutZapFrames();

    // alice has a job on a worker
    REQUIRE(startBroker());
    MockPeer &alice = makeKeyPeer("shared-name", false, "alice");
    MockPeer &worker = makeKeyPeer("wanda-9", true, "wanda");
    REQUIRE(sendReady(worker, "wanda-9", "checksum", 2));
    REQUIRE(submit(alice, 1, "checksum"));
    JobqMessages::JobMessage jobMessage(nullptr, 0);
    REQUIRE(waitJob(worker, jobMessage));

    // bob names himself as alice and sends a duplicate of the job
    MockPeer &bob = makeKeyPeer("shared-name", false, "bob");
    REQUIRE(TestSupport::waitFor([this, &bob]() {
        pump();
        REQUIRE(submit(bob, 1, "checksum", 7));
        return broker->getCount(BrokerStatistics::CounterType::REJECTED)
               >= static_cast<uint64_t>(1);
    }));

    // the result of the job goes to the connection of alice and never to the one of bob
    REQUIRE(sendResult(worker, jobMessage.getJobId(), 1));
    REQUIRE(waitCondition([&alice]() {
        return alice.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT))
               == static_cast<size_t>(1);
    }));
    REQUIRE(bob.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT))
            == static_cast<size_t>(0));
    REQUIRE(bob.getCount(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::ACCEPTED))
            == static_cast<size_t>(0));
    REQUIRE(broker->getCount(BrokerStatistics::CounterType::UNROUTABLE) == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A monitor key reads the statistics and a client key does not",
                 "[BrokerSecurity][testMonitorFeed]")
{
    // the secured broker needs the ZAP frames
    skipWithoutZapFrames();

    // the host clock runs this broker, the ZAP thread reads the clock and a mock clock must not move meanwhile
    HostClock::HostClock hostClock;
    Broker::Broker hostBroker(*context, hostClock, brokerConfiguration);
    Reactor::Reactor hostReactor(hostBroker, hostClock);
    REQUIRE(hostBroker.open(hostReactor));

    // mona and alice both subscribe
    const CurveKeyPair::CurveKeyPair monaKeys = keyDirectory.getKeyPair("mona");
    const CurveKeyPair::CurveKeyPair aliceKeys = keyDirectory.getKeyPair("alice");
    const std::string brokerKey = keyDirectory.getKeyPair("broker").publicKey;
    const auto openSubscriber = [&brokerKey, &hostBroker](Socket::Socket &subscriber,
                                                          const CurveKeyPair::CurveKeyPair &keys) {
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        socketOptions.mechanismType = Definitions::MechanismType::CURVE;
        socketOptions.curvePublicKey = keys.publicKey;
        socketOptions.curveSecretKey = keys.secretKey;
        socketOptions.curveServerKey = brokerKey;
        socketOptions.reconnectPeriod = 5000ms;
        socketOptions.reconnectMaximumPeriod = 5000ms;
        REQUIRE(subscriber.open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(subscriber.connect(hostBroker.getStatisticsEndpoint())
                == Definitions::SocketStatusType::CONNECTED);
        REQUIRE(subscriber.subscribe(std::string(JobqDefinitions::STATISTICS_TOPIC))
                == Definitions::SocketStatusType::OPENED);
    };
    Socket::Socket monitor(*context, Definitions::SocketType::SUB, "monitor-mona");
    Socket::Socket intruder(*context, Definitions::SocketType::SUB, "monitor-alice");
    openSubscriber(monitor, monaKeys);
    openSubscriber(intruder, aliceKeys);

    // the monitor gets a publication once the period passes
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([&hostReactor, &monitor, &frames]() {
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = hostReactor.runOnce(0ms);
        return monitor.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));

    // the client key got nothing
    REQUIRE(intruder.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
    monitor.close();
    intruder.close();
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A wrong policy line stops the broker at its start",
                 "[BrokerSecurity][testBadPolicyStopsStart]")
{
    // a role that does not exist
    keyDirectory.writePolicy("alice superuser checksum\n");
    REQUIRE_FALSE(startBroker());
    REQUIRE_FALSE(broker->getFatal());

    // a key without files
    keyDirectory.writePolicy("ghost client checksum\n");
    REQUIRE_FALSE(startBroker());

    // a directory without the policy file
    REQUIRE(std::remove(keyDirectory.getPolicyPath().c_str()) == 0);
    REQUIRE_FALSE(startBroker());

    // the good policy starts it
    keyDirectory.writePolicy(getStandardPolicy());
    REQUIRE(startBroker());
}

TEST_CASE_METHOD(TestBrokerSecurity,
                 "A directory without the key pair of the broker stops the start",
                 "[BrokerSecurity][testNoBrokerKey]")
{
    // the secret key file of the broker is gone
    keyDirectory.removeKey("broker");
    REQUIRE_FALSE(startBroker());
}
