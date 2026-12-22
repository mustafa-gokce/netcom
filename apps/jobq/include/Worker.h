#ifndef NETCOM_WORKER_H
#define NETCOM_WORKER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../core/include/Definitions.h"
#include "../../../core/include/RetryPolicy.h"
#include "../../../core/include/RetryReport.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/ReactorHandler.h"
#include "../../../transport/include/Socket.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/JobqDefinitions.h"
#include "../include/JobqMessages.h"

namespace netcom::Worker {

/*
 * Service type, the services that the jobq worker serves.
 */
enum class ServiceType : uint8_t {
    UNKNOWN = 0,  // unknown service
    CHECKSUM = 1, // CRC32 of the payload as decimal text
    BURN = 2,     // busy for the burn period, then the payload size as decimal text
    RENDER = 3,   // a large result of the result size, sent in chunks under credit
    ECHO = 4,     // the payload unchanged
};

/*
 * Service type to string.
 */
std::string_view fromServiceType(ServiceType serviceType);

/*
 * String to service type.
 */
ServiceType toServiceType(std::string_view serviceType);

/*
 * Configuration of a worker, the program fills it from its command line and the tests from their fixtures.
 */
struct WorkerConfiguration
{
    std::string workerName;                         // name of the worker in its READY
    ServiceType serviceType = ServiceType::UNKNOWN; // service of the worker
    std::vector<std::string> brokerEndpoints; // worker endpoints of the brokers, tried in their order
    uint32_t credit = 1;                      // jobs that the worker runs at once
    std::chrono::milliseconds burnPeriod
        = std::chrono::milliseconds::zero(); // busy time of a burn job
    uint64_t resultSize = 0;                 // bytes of a render result
    std::string crashPayload;                // payload that makes the worker crash, empty for none
    uint8_t protocolVersion = JobqDefinitions::JOBQ_PROTOCOL_VERSION; // version in READY
    SocketOptions::SocketOptions socketOptions; // options of the DEALER, the CURVE keys included
    uint32_t seed = 1;                          // seed of the reconnect delays
};

/*
 * Job that runs on the worker.
 */
struct RunningJob
{
    uint64_t jobId = 0;           // job id of the client
    uint32_t attempt = 0;         // attempt of the job
    std::vector<uint8_t> payload; // payload of the job
    std::chrono::milliseconds finishTime
        = std::chrono::milliseconds::zero(); // steady time at which a job is done or gives up waiting
    uint64_t nextChunkIndex = 0;             // next chunk of a render result
    uint64_t chunkCount = 0;                 // chunks of a render result
    uint32_t chunkCredit = 0;                // chunks that the client accepts now
    uint32_t resultChecksum = 0;             // CRC32 of the chunks sent so far
};

class Worker final : public ReactorHandler::ReactorHandler
{
public:
    /*
     * Jobq worker: a DEALER that registers for one service with READY and its credit, runs jobs and sends results.
     * Heartbeats go both ways, after the broker silence timeout it reconnects to the next endpoint and registers again.
     * The reconnects wait for the delays of the retry policy, the worker gives up with a retry report when they are exhausted.
     * A burn job finishes in maintain, so the reactor never blocks.
     * A render result goes out in chunks without a copy, at most as many as the credit of the client allows.
     */
    explicit Worker(Context::Context &context,
                    const Clock::Clock &clock,
                    const WorkerConfiguration &workerConfiguration);
    ~Worker() final;

    // delete copy constructor and copy assignment operator
    Worker(const Worker &) = delete;
    Worker &operator=(const Worker &) = delete;

    // delete move constructor and move assignment operator
    Worker(Worker &&) = delete;
    Worker &operator=(Worker &&) = delete;

public:
    /*
     * Open the DEALER in the calling thread, connect it to the first endpoint, add it to the reactor and send READY.
     */
    [[nodiscard]] bool open(Reactor::Reactor &reactor);

    /*
     * Close the DEALER, with a zero linger after a crash request.
     */
    void close();

    /*
     * Start a drain: finish the running jobs, then send DISCONNECT with DRAINING.
     */
    void startDrain();

    /*
     * Listen for a message of the broker: JOB, CREDIT, HEARTBEAT and DISCONNECT.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Finish burn jobs, send chunks under credit, send heartbeats and reconnect after the broker silence timeout.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

public:
    /*
     * Get the state of the worker.
     */
    [[nodiscard]] JobqDefinitions::WorkerStateType getWorkerStateType() const;

    /*
     * Get whether a drain finished and DISCONNECT went out.
     */
    [[nodiscard]] bool getDrained() const;

    /*
     * Get whether the crash payload arrived, the program then exits at once without a clean up.
     */
    [[nodiscard]] bool getCrashRequested() const;

    /*
     * Get whether the reconnects are exhausted, the retry report tells the attempts.
     */
    [[nodiscard]] bool getExhausted() const;

    /*
     * Get the report of the reconnect attempts.
     */
    [[nodiscard]] RetryReport::RetryReport getRetryReport() const;

    /*
     * Get the number of jobs that the worker finished.
     */
    [[nodiscard]] uint64_t getFinishedCount() const;

    /*
     * Get the number of jobs that run now.
     */
    [[nodiscard]] size_t getRunningCount() const;

    /*
     * Get the number of reconnects.
     */
    [[nodiscard]] uint64_t getReconnectCount() const;

    /*
     * Get the endpoint of the broker that the worker is connected to.
     */
    [[nodiscard]] std::string getEndpoint() const;

private:
    /*
     * Run a job: answer checksum and echo at once, start a burn or a render.
     */
    void onJobMessage(const JobqMessages::JobMessage &jobMessage,
                      std::chrono::milliseconds currentTime);

    /*
     * Send the result of a job and give its credit back.
     */
    [[nodiscard]] bool sendResult(const RunningJob &runningJob,
                                  JobqDefinitions::JobqStatusType jobqStatusType,
                                  const std::vector<uint8_t> &payload);

    /*
     * Send the chunks of a render result that its credit allows, each body a frame without a copy.
     */
    void sendChunks(RunningJob &runningJob);

    /*
     * Close the DEALER, open it on the next endpoint and send READY again.
     */
    [[nodiscard]] bool reconnect(std::chrono::milliseconds currentTime);

    /*
     * Send an envelope, with an optional data frame, to the broker.
     */
    [[nodiscard]] bool sendEnvelope(uint16_t messageType,
                                    const std::vector<uint8_t> &body,
                                    zmq::message_t *dataFrame);

    /*
     * Take a CREDIT of the client, which the broker passes on: add it to the job and send the chunks it allows.
     */
    void onCreditMessage(const JobqMessages::CreditMessage &creditMessage);

    /*
     * Take a DISCONNECT of the broker: register again, move to the next broker or stop for good.
     */
    void onDisconnectMessage(const JobqMessages::DisconnectMessage &disconnectMessage,
                             std::chrono::milliseconds currentTime);

    /*
     * Send READY with the protocol version, the name, the service and the credit of the worker.
     */
    [[nodiscard]] bool sendReady();

    /*
     * Send DISCONNECT to the broker.
     */
    [[nodiscard]] bool sendDisconnect(JobqDefinitions::JobqStatusType jobqStatusType,
                                      std::string_view reasonText);

    /*
     * Send a heartbeat when the period has passed since the last one.
     */
    void sendHeartbeat(std::chrono::milliseconds currentTime);

    /*
     * Answer every checksum, echo and burn job that is done, and send the chunks and trailers that wait.
     */
    void finishJobs(std::chrono::milliseconds currentTime);

    /*
     * Finish the drain when no job runs any more or the drain timeout passed.
     */
    void finishDrain(std::chrono::milliseconds currentTime);

    /*
     * Count the broker attempt as failed: wait for the delay of the retry policy or stop when no retry is left.
     */
    void scheduleReconnect(std::chrono::milliseconds currentTime);

    /*
     * Stop for good, the worker is exhausted with a report and never retries.
     */
    void stopWorker(std::chrono::milliseconds currentTime,
                    Definitions::RequestStatusType requestStatusType);

    /*
     * Open the DEALER on the current endpoint with the configured linger, a lost connection gets a zero linger at its close.
     */
    [[nodiscard]] bool connectSocket();

    /*
     * Set the state of the worker from its jobs and the silence of the broker.
     */
    void updateWorkerStateType();

    /*
     * Note that the broker knows the worker: the READY holds and the reconnect cycle ended.
     */
    void confirmRegistration();

private:
    Context::Context &context;                        // reference to context
    const Clock::Clock &clock;                        // reference for clock
    const WorkerConfiguration workerConfiguration;    // configuration of the worker
    Socket::Socket socket;                            // DEALER to the broker
    RetryPolicy::RetryPolicy retryPolicy;             // delays of the reconnects
    RetryReport::RetryReport retryReport;             // attempts of the current reconnect
    Reactor::Reactor *reactor;                        // reactor of the DEALER, null before open
    size_t dealerIndex;                               // reactor index of the DEALER
    size_t endpointIndex;                             // index of the current broker endpoint
    JobqDefinitions::WorkerStateType workerStateType; // state of the worker
    std::map<uint64_t, RunningJob> runningJobs;       // jobs that run by job id
    bool draining;                                    // drain started
    bool drained;                                     // DISCONNECT went out after the drain
    bool crashRequested;                              // crash payload arrived
    bool exhausted;                                   // reconnects are exhausted
    uint32_t reconnectAttempt;                        // attempt of the current reconnect
    uint64_t reconnectCount;                          // reconnects since the start
    uint64_t finishedCount;                           // jobs finished
    uint64_t heartbeatCounter;                        // heartbeats sent
    std::chrono::milliseconds brokerSeenTime;    // steady time of the last message of the broker
    std::chrono::milliseconds lastHeartbeatTime; // steady time of the last heartbeat sent
    std::chrono::milliseconds reconnectTime;     // steady time of the next reconnect
    std::chrono::milliseconds drainStartTime;    // steady time at which the drain started
    std::chrono::milliseconds sessionStartTime;  // steady time of the last connect
    std::chrono::milliseconds readyTime;         // steady time of the last READY sent
    bool reconnecting;                           // reconnect waits for its delay
    bool suspect;    // broker was silent for more than one heartbeat period
    bool registered; // broker confirmed the last READY with a heartbeat, a job or a credit
};

} // namespace netcom::Worker

#endif // NETCOM_WORKER_H
