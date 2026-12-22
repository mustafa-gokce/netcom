#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/jobq/include/JobClient.h"
#include "../apps/jobq/include/JobClientHandler.h"
#include "../apps/jobq/include/JobqDefinitions.h"
#include "../apps/jobq/include/JobqMessages.h"
#include "../apps/jobq/include/JobqSettings.h"
#include "../apps/jobq/include/Worker.h"
#include "../core/include/CRC32.h"
#include "../core/include/Definitions.h"
#include "../message/include/Envelope.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Reactor.h"
#include "../transport/include/Socket.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

class MockJobClientHandler final : public JobClientHandler::JobClientHandler
{
public:
    /*
     * Mock handler that keeps only counters, so a result of any size costs it no memory.
     * A chunk with the index zero starts the result again, as the client asks of its handler for a new attempt.
     */
    MockJobClientHandler()
        : JobClientHandler::JobClientHandler()
        , chunkCount(0)
        , byteCount(0)
        , checksum(0)
        , largestChunk(0)
        , lastAttempt(0)
        , restartCount(0)
        , oldAttemptCount(0)
        , resultCount(0)
        , failureCount(0)
        , resultAttempt(0)
        , resultSize(0)
        , resultChecksum(0)
        , resultChunkCount(0)
        , failureStatusType(JobqDefinitions::JobqStatusType::UNKNOWN)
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
     * Ignore the acceptance.
     */
    void onAcceptedJob([[maybe_unused]] const uint64_t jobId,
                       [[maybe_unused]] const uint64_t queuedCount) final
    {
        // nothing to keep
    }

    /*
     * Count the chunk and fold it into the running CRC32 of its attempt.
     */
    void onReceivedChunk([[maybe_unused]] const uint64_t jobId,
                         const uint32_t attempt,
                         const uint64_t chunkIndex,
                         const uint8_t *data,
                         const size_t size) final
    {
        // a chunk of an older attempt must never reach the handler
        if (attempt < this->lastAttempt) {
            ++this->oldAttemptCount;
        }

        // the first chunk starts the result, again after a new attempt
        if (chunkIndex == 0) {
            if (this->chunkCount > 0) {
                ++this->restartCount;
            }
            this->byteCount = 0;
            this->checksum = 0;
        }
        this->lastAttempt = attempt;

        // keep counters only, the data is valid during the call alone
        this->checksum = CRC32::getCRC32(this->checksum, data, size);
        this->byteCount += size;
        this->largestChunk = std::max(this->largestChunk, size);
        ++this->chunkCount;
    }

    /*
     * Keep the numbers of the trailer.
     */
    void onReceivedResult([[maybe_unused]] const uint64_t jobId,
                          const JobqMessages::ResultMessage &resultMessage) final
    {
        // keep the numbers
        this->resultAttempt = resultMessage.getAttempt();
        this->resultSize = resultMessage.getResultSize();
        this->resultChecksum = resultMessage.getResultChecksum();
        this->resultChunkCount = resultMessage.getChunkCount();
        ++this->resultCount;
    }

    /*
     * Keep the reason of the failure.
     */
    void onFailedJob([[maybe_unused]] const uint64_t jobId,
                     const JobqDefinitions::JobqStatusType jobqStatusType,
                     [[maybe_unused]] const std::string_view reasonText) final
    {
        // keep the reason
        this->failureStatusType = jobqStatusType;
        ++this->failureCount;
    }

public:
    uint64_t chunkCount;       // chunks handed on, of every attempt
    uint64_t byteCount;        // bytes handed on since the last chunk zero
    uint32_t checksum;         // CRC32 of the bytes since the last chunk zero
    size_t largestChunk;       // largest chunk handed on
    uint32_t lastAttempt;      // attempt of the last chunk
    uint64_t restartCount;     // chunk zero after other chunks
    uint64_t oldAttemptCount;  // chunks of an attempt older than the last
    uint64_t resultCount;      // results handed on
    uint64_t failureCount;     // failures handed on
    uint32_t resultAttempt;    // attempt in the trailer
    uint64_t resultSize;       // size in the trailer
    uint32_t resultChecksum;   // CRC32 in the trailer
    uint64_t resultChunkCount; // chunk count in the trailer
    JobqDefinitions::JobqStatusType failureStatusType; // reason of the last failure
};

/*
 * Counters of what a relay forwarded, held back and dropped.
 */
struct RelayCounters
{
    uint64_t chunksFromWorkers = 0;  // chunks of every attempt that the workers sent
    uint64_t chunksToClient = 0;     // chunks of every attempt that went on to the client
    uint64_t creditToWorkers = 0;    // credit chunks of every attempt that went on to the workers
    uint64_t creditMessages = 0;     // credit messages of the client
    uint64_t droppedCredit = 0;      // credit messages of an old attempt that stopped at the relay
    uint64_t overrunCount = 0;       // chunks beyond the window and the credit of their attempt
    uint64_t lateChunks = 0;         // chunks of the old attempt sent after the new one began
    uint64_t resultsFromWorkers = 0; // trailers of the workers
};

/*
 * Chunk of an old attempt that a relay holds back until the new attempt began.
 */
struct HeldChunk
{
    uint32_t attempt = 0;      // attempt of the chunk
    uint64_t chunkIndex = 0;   // index of the chunk
    uint64_t chunkCount = 0;   // chunks of the result
    std::vector<uint8_t> data; // data of the chunk
};

class MockBroker final
{
public:
    static constexpr uint64_t FirstDispatchId = 77; // dispatch id of the first attempt

    /*
     * Mock broker that hands one job over to a worker and forwards its chunks and the credit of the client.
     * On request it requeues the job to a second worker in the middle of the stream, as a broker that lost the first.
     * The late chunks of the first attempt then go on to the client after the first chunk of the second attempt.
     */
    MockBroker(Context::Context &context, const Clock::Clock &clock)
        : clock(clock)
        , clientSocket(context, Definitions::SocketType::ROUTER, "largeBrokerClient")
        , workerSocket(context, Definitions::SocketType::ROUTER, "largeBrokerWorker")
        , clientRoutingId()
        , workerRoutingIds()
        , submission()
        , clientJobId(0)
        , currentAttempt(0)
        , forwardCredit(true)
        , corruptChunk(false)
        , corruptChunkIndex(0)
        , requeueRequested(false)
        , requeueChunkIndex(0)
        , newAttemptStarted(false)
        , heldChunks()
        , attemptChunks()
        , attemptCredit()
        , relayCounters()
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
     * Bind both sockets, the routing ids come from libzmq and from the messages that the peers send.
     */
    [[nodiscard]] bool open(const std::string &clientEndpoint, const std::string &workerEndpoint)
    {
        // nothing waits at the close
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();

        // expose whether both listen
        return this->clientSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED
               && this->workerSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED
               && this->clientSocket.bind(clientEndpoint) == Definitions::SocketStatusType::BOUND
               && this->workerSocket.bind(workerEndpoint) == Definitions::SocketStatusType::BOUND;
    }

    /*
     * Move the waiting messages of both sides.
     */
    void pump()
    {
        // client side
        std::vector<zmq::message_t> frames;
        while (this->clientSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            this->onClientFrames(frames);
        }

        // worker side
        while (this->workerSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            this->onWorkerFrames(frames);
        }
    }

    /*
     * Set whether the credit of the client goes on to the worker.
     */
    void setForwardCredit(const bool forwardCredit)
    {
        // set the flag
        this->forwardCredit = forwardCredit;
    }

    /*
     * Let one byte of a chunk change on its way to the client.
     */
    void setCorruptChunk(const uint64_t corruptChunkIndex)
    {
        // set the chunk
        this->corruptChunk = true;
        this->corruptChunkIndex = corruptChunkIndex;
    }

    /*
     * Requeue the job to the second worker once the chunk of the first attempt went on to the client.
     */
    void setRequeueChunk(const uint64_t requeueChunkIndex)
    {
        // set the chunk
        this->requeueRequested = true;
        this->requeueChunkIndex = requeueChunkIndex;
    }

    /*
     * Get the counters of the relay.
     */
    [[nodiscard]] const RelayCounters &getRelayCounters() const
    {
        // expose the counters
        return this->relayCounters;
    }

    /*
     * Get the number of workers that sent READY.
     */
    [[nodiscard]] size_t getWorkerCount() const
    {
        // expose the number of workers
        return this->workerRoutingIds.size();
    }

private:
    /*
     * Decode the envelope of the frame after the routing id.
     */
    [[nodiscard]] bool readEnvelope(const std::vector<zmq::message_t> &frames,
                                    Envelope::Envelope &envelope) const
    {
        // routing id and envelope are the first two frames
        return frames.size() >= 2
               && Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                         frames.at(1).size(),
                                         envelope)
                      == Definitions::MessageStatusType::DECODED;
    }

    /*
     * Send an envelope with an optional data frame to a peer.
     */
    void sendTo(Socket::Socket &socket,
                const std::string &routingId,
                const uint16_t messageType,
                const uint64_t requestId,
                const std::vector<uint8_t> &body,
                const std::vector<uint8_t> *data)
    {
        // build the frames
        const Envelope::Envelope envelope(messageType, requestId, this->clock.getWallTime(), body);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(routingId.data(), routingId.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        if (data != nullptr) {
            frames.emplace_back(data->data(), data->size());
        }
        REQUIRE(socket.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Send the JOB of an attempt to the worker of that attempt, the first worker runs the first attempt.
     */
    void sendJob(const uint32_t attempt, const JobqMessages::SubmitRequest &submitRequest)
    {
        // the attempt goes into the header of the job
        JobqMessages::JobHeader jobHeader = submitRequest.getJobHeader();
        jobHeader.attempt = attempt;
        const JobqMessages::JobMessage jobMessage(FirstDispatchId + attempt - 1,
                                                  jobHeader,
                                                  submitRequest.getPayload());
        REQUIRE(jobMessage.getValid());
        this->currentAttempt = attempt;
        this->sendTo(this->workerSocket,
                     this->workerRoutingIds.at(attempt - 1),
                     JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::JOB),
                     0,
                     jobMessage.getBytes(),
                     nullptr);
    }

    /*
     * Send a chunk to the client under the job id of the client.
     */
    void sendChunk(const uint32_t attempt,
                   const uint64_t chunkIndex,
                   const uint64_t chunkCount,
                   const std::vector<uint8_t> &data)
    {
        // forward the chunk
        const JobqMessages::ChunkMessage chunkMessage(this->clientJobId,
                                                      attempt,
                                                      chunkIndex,
                                                      chunkCount);
        this->sendTo(this->clientSocket,
                     this->clientRoutingId,
                     JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CHUNK),
                     0,
                     chunkMessage.getBytes(),
                     &data);
        ++this->relayCounters.chunksToClient;
    }

    /*
     * Handle a message of the client: SUBMIT starts the job, CREDIT of the current attempt goes on to its worker.
     */
    void onClientFrames(const std::vector<zmq::message_t> &frames)
    {
        // message must decode
        Envelope::Envelope envelope;
        if (!this->readEnvelope(frames, envelope)) {
            return;
        }
        const std::vector<uint8_t> &body = envelope.getBody();

        // a submission is accepted and goes to the first worker as the first attempt
        if (envelope.getMessageType()
            == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::SUBMIT)) {
            const JobqMessages::SubmitRequest submitRequest(body.data(), body.size());
            REQUIRE(submitRequest.getValid());
            REQUIRE_FALSE(this->workerRoutingIds.empty());
            this->clientRoutingId = std::string(static_cast<const char *>(frames.at(0).data()),
                                                frames.at(0).size());
            this->clientJobId = submitRequest.getJobId();
            this->submission = std::vector<uint8_t>(body.cbegin(), body.cend());
            this->sendTo(this->clientSocket,
                         this->clientRoutingId,
                         JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::ACCEPTED),
                         envelope.getRequestId(),
                         JobqMessages::AcceptedResponse(this->clientJobId, 1).getBytes(),
                         nullptr);
            this->sendJob(1, submitRequest);
            return;
        }

        // message must be a credit
        if (envelope.getMessageType()
            != JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CREDIT)) {
            return;
        }
        const JobqMessages::CreditMessage creditMessage(body.data(), body.size());
        REQUIRE(creditMessage.getValid());
        ++this->relayCounters.creditMessages;

        // credit of an old attempt stops here, as the broker forwards only that of the running attempt
        const uint32_t attempt = creditMessage.getAttempt();
        if (!this->forwardCredit || attempt != this->currentAttempt) {
            ++this->relayCounters.droppedCredit;
            return;
        }

        // credit goes on to the worker of the attempt under its dispatch id
        this->attemptCredit[attempt] += creditMessage.getCredit();
        this->relayCounters.creditToWorkers += creditMessage.getCredit();
        this->sendTo(this->workerSocket,
                     this->workerRoutingIds.at(attempt - 1),
                     JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CREDIT),
                     0,
                     JobqMessages::CreditMessage(FirstDispatchId + attempt - 1,
                                                 attempt,
                                                 creditMessage.getCredit())
                         .getBytes(),
                     nullptr);
    }

    /*
     * Handle a chunk of a worker: check its flow control, hold an old one back or send it on.
     */
    void onWorkerChunk(const JobqMessages::ChunkMessage &chunkMessage,
                       const zmq::message_t &dataFrame)
    {
        // a chunk beyond the window and the credit of its attempt is a flow control failure
        const uint32_t attempt = chunkMessage.getAttempt();
        ++this->relayCounters.chunksFromWorkers;
        ++this->attemptChunks[attempt];
        if (this->attemptChunks[attempt]
            > JobqSettings::CHUNK_CREDIT_WINDOW + this->attemptCredit[attempt]) {
            ++this->relayCounters.overrunCount;
        }

        // the relay may change a byte of one chunk
        const uint8_t *data = static_cast<const uint8_t *>(dataFrame.data());
        std::vector<uint8_t> chunkData(data, data + dataFrame.size());
        if (this->corruptChunk && chunkMessage.getChunkIndex() == this->corruptChunkIndex
            && !chunkData.empty()) {
            static constexpr uint8_t flipMask = 0xFF;
            chunkData.at(0) = static_cast<uint8_t>(chunkData.at(0) ^ flipMask);
        }

        // a chunk of an old attempt waits until the new attempt began, then it goes on late
        if (attempt < this->currentAttempt) {
            if (this->newAttemptStarted) {
                this->sendChunk(attempt,
                                chunkMessage.getChunkIndex(),
                                chunkMessage.getChunkCount(),
                                chunkData);
                ++this->relayCounters.lateChunks;
                return;
            }
            HeldChunk heldChunk;
            heldChunk.attempt = attempt;
            heldChunk.chunkIndex = chunkMessage.getChunkIndex();
            heldChunk.chunkCount = chunkMessage.getChunkCount();
            heldChunk.data = chunkData;
            this->heldChunks.push_back(heldChunk);
            return;
        }

        // a chunk of the current attempt goes on at once
        this->sendChunk(attempt,
                        chunkMessage.getChunkIndex(),
                        chunkMessage.getChunkCount(),
                        chunkData);

        // the first chunk of a new attempt lets the held chunks of the old one through behind it
        if (attempt > 1 && !this->newAttemptStarted) {
            this->newAttemptStarted = true;
            std::for_each(this->heldChunks.cbegin(),
                          this->heldChunks.cend(),
                          [this](const HeldChunk &heldChunk) {
                              this->sendChunk(heldChunk.attempt,
                                              heldChunk.chunkIndex,
                                              heldChunk.chunkCount,
                                              heldChunk.data);
                              ++this->relayCounters.lateChunks;
                          });
            this->heldChunks.clear();
        }

        // the requeue starts the second attempt on the second worker
        if (this->requeueRequested && attempt == 1
            && chunkMessage.getChunkIndex() == this->requeueChunkIndex) {
            this->requeueRequested = false;
            const JobqMessages::SubmitRequest submitRequest(this->submission.data(),
                                                            this->submission.size());
            REQUIRE(this->workerRoutingIds.size() >= static_cast<size_t>(2));
            this->sendJob(2, submitRequest);
        }
    }

    /*
     * Handle a message of a worker: READY registers it, CHUNK and RESULT go on to the client.
     */
    void onWorkerFrames(const std::vector<zmq::message_t> &frames)
    {
        // message must decode
        Envelope::Envelope envelope;
        if (!this->readEnvelope(frames, envelope)) {
            return;
        }
        const std::vector<uint8_t> &body = envelope.getBody();
        const uint16_t messageType = envelope.getMessageType();

        // a worker registers in the order of its READY
        if (messageType == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::READY)) {
            this->workerRoutingIds.push_back(
                std::string(static_cast<const char *>(frames.at(0).data()), frames.at(0).size()));
            return;
        }

        // a chunk brings its data frame
        if (messageType == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CHUNK)) {
            const JobqMessages::ChunkMessage chunkMessage(body.data(), body.size());
            REQUIRE(chunkMessage.getValid());
            REQUIRE(frames.size() == static_cast<size_t>(3));
            this->onWorkerChunk(chunkMessage, frames.at(2));
            return;
        }

        // message must be a trailer
        if (messageType != JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT)) {
            return;
        }
        const JobqMessages::ResultMessage resultMessage(body.data(), body.size());
        REQUIRE(resultMessage.getValid());
        ++this->relayCounters.resultsFromWorkers;

        // the trailer of an old attempt stops here, that of the current one goes on under the job id of the client
        if (resultMessage.getAttempt() != this->currentAttempt) {
            return;
        }
        this->sendTo(this->clientSocket,
                     this->clientRoutingId,
                     messageType,
                     0,
                     JobqMessages::ResultMessage(this->clientJobId,
                                                 resultMessage.getAttempt(),
                                                 resultMessage.getJobqStatusType(),
                                                 resultMessage.getPayload(),
                                                 resultMessage.getChunkCount(),
                                                 resultMessage.getResultSize(),
                                                 resultMessage.getResultChecksum())
                         .getBytes(),
                     nullptr);
    }

private:
    const Clock::Clock &clock;                 // reference for clock
    Socket::Socket clientSocket;               // ROUTER for the client
    Socket::Socket workerSocket;               // ROUTER for the workers
    std::string clientRoutingId;               // routing id of the client
    std::vector<std::string> workerRoutingIds; // routing ids of the workers in the order of READY
    std::vector<uint8_t> submission;           // body of the submission, for the requeue
    uint64_t clientJobId;                      // job id of the client, zero before the submission
    uint32_t currentAttempt;                   // attempt that runs now, zero before the submission
    bool forwardCredit;                        // credit of the client goes on
    bool corruptChunk;                         // one chunk changes
    uint64_t corruptChunkIndex;                // chunk that changes
    bool requeueRequested;                     // job moves to the second worker
    uint64_t requeueChunkIndex;        // chunk of the first attempt after which the job moves
    bool newAttemptStarted;            // first chunk of the second attempt went on
    std::vector<HeldChunk> heldChunks; // chunks of the old attempt that wait
    std::map<uint32_t, uint64_t> attemptChunks; // chunks that the worker of an attempt sent
    std::map<uint32_t, uint64_t> attemptCredit; // credit that went on to the worker of an attempt
    RelayCounters relayCounters;                // what the relay did
};

} // namespace

class TestJobqLargeResult
{
public:
    static constexpr uint32_t TestSeed = 5; // seed of the client

    /*
     * Jobq large result test fixture: a client, a mock broker and the workers that render, all in one thread.
     */
    TestJobqLargeResult()
        : mockClock(4000ms, 1000000ms)
        , context()
        , clientEndpoint(TestSupport::getUniqueInprocEndpoint("largeClient"))
        , workerEndpoint(TestSupport::getUniqueInprocEndpoint("largeWorker"))
        , broker(context, mockClock)
        , handler()
        , maximumOutstandingCount(0)
    {
        // initialize the broker
        REQUIRE(broker.open(clientEndpoint, workerEndpoint));
    }
    ~TestJobqLargeResult() = default;

    // delete copy and move operators
    TestJobqLargeResult(const TestJobqLargeResult &other) = delete;
    TestJobqLargeResult &operator=(const TestJobqLargeResult &other) = delete;
    TestJobqLargeResult(TestJobqLargeResult &&other) noexcept = delete;
    TestJobqLargeResult &operator=(TestJobqLargeResult &&other) noexcept = delete;

    /*
     * Get the configuration of a render worker of the result size.
     */
    [[nodiscard]] Worker::WorkerConfiguration getWorkerConfiguration(const std::string &workerName,
                                                                     const uint64_t resultSize) const
    {
        // fill the configuration
        Worker::WorkerConfiguration workerConfiguration;
        workerConfiguration.workerName = workerName;
        workerConfiguration.serviceType = Worker::ServiceType::RENDER;
        workerConfiguration.brokerEndpoints.push_back(workerEndpoint);
        workerConfiguration.resultSize = resultSize;
        workerConfiguration.socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        return workerConfiguration;
    }

    /*
     * Get the configuration of the client.
     */
    [[nodiscard]] JobClient::JobClientConfiguration getClientConfiguration() const
    {
        // fill the configuration
        JobClient::JobClientConfiguration jobClientConfiguration;
        jobClientConfiguration.clientName = "big";
        jobClientConfiguration.brokerEndpoints.push_back(clientEndpoint);
        jobClientConfiguration.seed = TestSeed;
        jobClientConfiguration.socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        return jobClientConfiguration;
    }

    /*
     * Run the reactors and the broker until the condition holds, a few rounds per check.
     * The chunks that went on to the client and did not reach its handler yet are counted at every round.
     */
    [[nodiscard]] bool run(const std::vector<Reactor::Reactor *> &reactors,
                           const std::function<bool()> &condition)
    {
        // every check runs several rounds
        return TestSupport::waitFor([this, &reactors, &condition]() {
            static constexpr size_t roundCount = 20;
            for (size_t round = 0; round < roundCount; ++round) {
                std::for_each(reactors.cbegin(), reactors.cend(), [this](Reactor::Reactor *reactor) {
                    [[maybe_unused]] const Poller::PollStatusType pollStatusType = reactor->runOnce(
                        0ms);
                    broker.pump();
                    const uint64_t outstandingCount = broker.getRelayCounters().chunksToClient
                                                      - handler.chunkCount;
                    maximumOutstandingCount = std::max(maximumOutstandingCount, outstandingCount);
                });
            }
            return condition();
        });
    }

    /*
     * Run until the job ended, every check must see the handler move on, so a long transfer has no total limit.
     */
    [[nodiscard]] bool runToEnd(const std::vector<Reactor::Reactor *> &reactors)
    {
        // wait for one chunk more or the end, again and again
        while (handler.resultCount == 0 && handler.failureCount == 0) {
            const uint64_t chunkCount = handler.chunkCount;
            if (!run(reactors, [this, chunkCount]() noexcept {
                    return handler.chunkCount > chunkCount || handler.resultCount > 0
                           || handler.failureCount > 0;
                })) {
                return false;
            }
        }

        // job ended successfully
        return true;
    }

    /*
     * Submit a render job with a payload of one byte.
     */
    void submitRender(JobClient::JobClient &client, const uint8_t payloadByte)
    {
        // the payload decides the bytes of the result
        JobqMessages::JobHeader jobHeader;
        jobHeader.service = "render";
        uint64_t jobId = 0;
        REQUIRE(client.submitJob(jobHeader, std::vector<uint8_t>(1, payloadByte), jobId)
                == JobqDefinitions::JobqStatusType::DONE);
    }

protected:
    MockClock::MockClock mockClock;   // clock of all peers
    Context::Context context;         // context of the sockets
    std::string clientEndpoint;       // endpoint for the client
    std::string workerEndpoint;       // endpoint for the workers
    MockBroker broker;                // broker between them
    MockJobClientHandler handler;     // handler that keeps counters only
    uint64_t maximumOutstandingCount; // most chunks on their way to the handler at one time
};

TEST_CASE_METHOD(
    TestJobqLargeResult,
    "Render result of 64 MiB reaches the handler in chunks under credit with flat memory",
    "[JobqLargeResult][testSixtyFourMebibytes]")
{
    // worker renders 64 MiB, the client asks for one
    static constexpr uint64_t resultSize = 64ULL * 1024 * 1024;
    Worker::Worker worker(context, mockClock, getWorkerConfiguration("renderer", resultSize));
    Reactor::Reactor workerReactor(worker, mockClock);
    REQUIRE(worker.open(workerReactor));
    JobClient::JobClient client(context, mockClock, handler, getClientConfiguration());
    Reactor::Reactor clientReactor(client, mockClock);
    REQUIRE(client.open(clientReactor));
    const std::vector<Reactor::Reactor *> reactors = {&workerReactor, &clientReactor};
    REQUIRE(run(reactors,
                [this]() noexcept { return broker.getWorkerCount() == static_cast<size_t>(1); }));
    submitRender(client, 9);

    // the result arrives complete
    REQUIRE(runToEnd(reactors));
    REQUIRE(handler.resultCount == static_cast<uint64_t>(1));
    REQUIRE(handler.failureCount == static_cast<uint64_t>(0));
    REQUIRE(handler.byteCount == resultSize);
    REQUIRE(handler.chunkCount == resultSize / JobqSettings::ResultChunkSize);
    REQUIRE(handler.resultChunkCount == handler.chunkCount);
    REQUIRE(handler.resultSize == resultSize);
    REQUIRE(handler.resultChecksum == handler.checksum);
    REQUIRE(handler.restartCount == static_cast<uint64_t>(0));
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));

    // memory stays flat: a chunk at most of the chunk size, never more than the window on its way
    REQUIRE(handler.largestChunk <= JobqSettings::ResultChunkSize);
    REQUIRE(maximumOutstandingCount <= JobqSettings::CHUNK_CREDIT_WINDOW);

    // the worker never went beyond its window and the credit, and the credit followed the handler
    const RelayCounters &relayCounters = broker.getRelayCounters();
    REQUIRE(relayCounters.overrunCount == static_cast<uint64_t>(0));
    REQUIRE(relayCounters.chunksFromWorkers == handler.chunkCount);
    REQUIRE(relayCounters.creditToWorkers <= handler.chunkCount);
    REQUIRE(relayCounters.creditToWorkers + JobqSettings::CHUNK_CREDIT_WINDOW >= handler.chunkCount);
    REQUIRE(relayCounters.resultsFromWorkers == static_cast<uint64_t>(1));
    REQUIRE(worker.getFinishedCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestJobqLargeResult,
                 "Worker stops at the credit window when the client credit does not arrive",
                 "[JobqLargeResult][testCreditWindow]")
{
    // the broker drops the credit
    broker.setForwardCredit(false);
    static constexpr uint64_t chunkCount = 64;
    Worker::Worker worker(context,
                          mockClock,
                          getWorkerConfiguration("renderer",
                                                 chunkCount * JobqSettings::ResultChunkSize));
    Reactor::Reactor workerReactor(worker, mockClock);
    REQUIRE(worker.open(workerReactor));
    JobClient::JobClient client(context, mockClock, handler, getClientConfiguration());
    Reactor::Reactor clientReactor(client, mockClock);
    REQUIRE(client.open(clientReactor));
    const std::vector<Reactor::Reactor *> reactors = {&workerReactor, &clientReactor};
    REQUIRE(run(reactors,
                [this]() noexcept { return broker.getWorkerCount() == static_cast<size_t>(1); }));
    submitRender(client, 1);

    // exactly the window goes out, then the worker waits though the client asked for more
    REQUIRE(run(reactors, [this]() noexcept {
        return handler.chunkCount == JobqSettings::CHUNK_CREDIT_WINDOW;
    }));
    REQUIRE(run(reactors, [this]() noexcept {
        return broker.getRelayCounters().creditMessages
               >= JobqSettings::CHUNK_CREDIT_WINDOW / JobqSettings::CHUNK_CREDIT_STEP;
    }));
    static constexpr size_t quietRoundCount = 10;
    for (size_t round = 0; round < quietRoundCount; ++round) {
        // more rounds change nothing
        REQUIRE(run(reactors, []() noexcept { return true; }));
    }
    REQUIRE(broker.getRelayCounters().chunksFromWorkers == JobqSettings::CHUNK_CREDIT_WINDOW);
    REQUIRE(broker.getRelayCounters().overrunCount == static_cast<uint64_t>(0));
    REQUIRE(handler.resultCount == static_cast<uint64_t>(0));
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(1));
    REQUIRE(worker.getRunningCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(
    TestJobqLargeResult,
    "Requeue in the middle of a stream starts the result again and drops the old attempt",
    "[JobqLargeResult][testAttemptReset]")
{
    // two workers render the same bytes, the job moves to the second after the tenth chunk
    static constexpr uint64_t chunkCount = 64;
    static constexpr uint64_t requeueChunkIndex = 9;
    const uint64_t resultSize = chunkCount * JobqSettings::ResultChunkSize;
    broker.setRequeueChunk(requeueChunkIndex);
    Worker::Worker firstWorker(context, mockClock, getWorkerConfiguration("renderer-1", resultSize));
    Reactor::Reactor firstReactor(firstWorker, mockClock);
    REQUIRE(firstWorker.open(firstReactor));
    JobClient::JobClient client(context, mockClock, handler, getClientConfiguration());
    Reactor::Reactor clientReactor(client, mockClock);
    REQUIRE(client.open(clientReactor));
    REQUIRE(run({&firstReactor, &clientReactor},
                [this]() noexcept { return broker.getWorkerCount() == static_cast<size_t>(1); }));
    Worker::Worker secondWorker(context,
                                mockClock,
                                getWorkerConfiguration("renderer-2", resultSize));
    Reactor::Reactor secondReactor(secondWorker, mockClock);
    REQUIRE(secondWorker.open(secondReactor));
    const std::vector<Reactor::Reactor *> reactors = {&firstReactor, &secondReactor, &clientReactor};
    REQUIRE(run(reactors,
                [this]() noexcept { return broker.getWorkerCount() == static_cast<size_t>(2); }));
    submitRender(client, 3);

    // the result of the second attempt arrives once and complete
    REQUIRE(runToEnd(reactors));
    REQUIRE(handler.resultCount == static_cast<uint64_t>(1));
    REQUIRE(handler.failureCount == static_cast<uint64_t>(0));
    REQUIRE(handler.resultAttempt == static_cast<uint32_t>(2));
    REQUIRE(handler.resultChunkCount == chunkCount);
    REQUIRE(handler.resultSize == resultSize);
    REQUIRE(handler.byteCount == resultSize);
    REQUIRE(handler.resultChecksum == handler.checksum);
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
    REQUIRE(client.getDuplicateCount() == static_cast<uint64_t>(0));

    // the handler started again once and saw the first attempt only up to the requeue
    REQUIRE(handler.restartCount == static_cast<uint64_t>(1));
    REQUIRE(handler.lastAttempt == static_cast<uint32_t>(2));
    REQUIRE(handler.oldAttemptCount == static_cast<uint64_t>(0));
    REQUIRE(handler.chunkCount == requeueChunkIndex + 1 + chunkCount);

    // late chunks of the first attempt reached the client and were dropped, both attempts kept the window
    const RelayCounters &relayCounters = broker.getRelayCounters();
    REQUIRE(relayCounters.lateChunks >= static_cast<uint64_t>(2));
    REQUIRE(relayCounters.chunksToClient == handler.chunkCount + relayCounters.lateChunks);
    REQUIRE(relayCounters.overrunCount == static_cast<uint64_t>(0));
    REQUIRE(relayCounters.resultsFromWorkers == static_cast<uint64_t>(1));
    REQUIRE(secondWorker.getFinishedCount() == static_cast<uint64_t>(1));
    REQUIRE(firstWorker.getFinishedCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobqLargeResult,
                 "Chunk that changes on its way gives CORRUPT_RESULT at the trailer",
                 "[JobqLargeResult][testCorruptChunk]")
{
    // the broker changes one byte of chunk five
    static constexpr uint64_t chunkCount = 16;
    static constexpr uint64_t corruptChunkIndex = 5;
    const uint64_t resultSize = chunkCount * JobqSettings::ResultChunkSize;
    broker.setCorruptChunk(corruptChunkIndex);
    Worker::Worker worker(context, mockClock, getWorkerConfiguration("renderer", resultSize));
    Reactor::Reactor workerReactor(worker, mockClock);
    REQUIRE(worker.open(workerReactor));
    JobClient::JobClient client(context, mockClock, handler, getClientConfiguration());
    Reactor::Reactor clientReactor(client, mockClock);
    REQUIRE(client.open(clientReactor));
    const std::vector<Reactor::Reactor *> reactors = {&workerReactor, &clientReactor};
    REQUIRE(run(reactors,
                [this]() noexcept { return broker.getWorkerCount() == static_cast<size_t>(1); }));
    submitRender(client, 2);

    // every chunk reached the handler, the check of the whole failed
    REQUIRE(runToEnd(reactors));
    REQUIRE(handler.failureCount == static_cast<uint64_t>(1));
    REQUIRE(handler.failureStatusType == JobqDefinitions::JobqStatusType::CORRUPT_RESULT);
    REQUIRE(handler.resultCount == static_cast<uint64_t>(0));
    REQUIRE(handler.chunkCount == chunkCount);
    REQUIRE(handler.byteCount == resultSize);
    REQUIRE(client.getUnfinishedCount() == static_cast<size_t>(0));
}
