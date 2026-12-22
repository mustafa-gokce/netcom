#ifndef NETCOM_JOBQ_MESSAGES_H
#define NETCOM_JOBQ_MESSAGES_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../../../core/include/Definitions.h"
#include "../../../message/include/ControlMessages.h"
#include "../include/JobqDefinitions.h"

namespace netcom::JobqMessages {

/*
 * Header of a job, a map so that a newer writer may add keys that an older reader skips.
 * The service is required, every other key has the default of this struct when it is missing.
 */
struct JobHeader
{
    std::string service; // service that runs the job, the mmi namespace belongs to the broker
    JobqDefinitions::PriorityType priorityType
        = JobqDefinitions::PriorityType::NORMAL; // priority lane of the job
    std::chrono::milliseconds deadline
        = std::chrono::milliseconds::zero(); // wall time by which the job must end, zero for none
    uint64_t traceId = 0;                    // trace id of the job, zero for a job without a trace
    uint32_t attempt = 1;                    // attempt of the job, set by the broker in JOB
};

/*
 * Counters of one service of a statistics message.
 */
struct ServiceStatistic
{
    std::string service;          // name of the service
    uint64_t queuedCount = 0;     // jobs that wait in the queue of the service
    uint64_t runningCount = 0;    // jobs that run on a worker
    uint64_t workerCount = 0;     // live workers of the service
    uint64_t deadLetterCount = 0; // quarantined jobs of the service
    std::chrono::milliseconds medianWaitTime
        = std::chrono::milliseconds::zero(); // median time from submission to dispatch
    std::chrono::milliseconds tailWaitTime
        = std::chrono::milliseconds::zero(); // 99th percentile of the time to dispatch
};

/*
 * Quarantined job of a dead-letter listing, without its payload.
 */
struct DeadLetter
{
    uint64_t jobId = 0;     // job id that the client gave the job
    std::string clientName; // identity of the client that submitted the job
    std::string service;    // service of the job
    JobqDefinitions::JobqStatusType jobqStatusType
        = JobqDefinitions::JobqStatusType::UNKNOWN; // reason of the quarantine
    uint32_t attemptCount = 0;                      // attempts that the job got
    std::chrono::milliseconds failedTime
        = std::chrono::milliseconds::zero(); // wall time of the quarantine
};

class SubmitRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Job that a client submits: its job id, its header, an opaque payload that the broker never decodes and its name.
     * The job id is chosen by the client, so a resubmission after a failover names the same job.
     * The client name keeps the jobs of a client together over every connection, empty names a client by its connection.
     * The client name is a field appended to the older layout of three fields, a client without a name writes that one.
     */
    explicit SubmitRequest(uint64_t jobId,
                           const JobHeader &jobHeader,
                           const std::vector<uint8_t> &payload,
                           std::string_view clientName);
    explicit SubmitRequest(const uint8_t *data, size_t size);
    ~SubmitRequest() = default;

    // default copy constructor and copy assignment operator
    SubmitRequest(const SubmitRequest &) = default;
    SubmitRequest &operator=(const SubmitRequest &) = default;

    // default move constructor and move assignment operator
    SubmitRequest(SubmitRequest &&) = default;
    SubmitRequest &operator=(SubmitRequest &&) = default;

public:
    /*
     * Get the job id.
     */
    [[nodiscard]] uint64_t getJobId() const;

    /*
     * Get the header of the job.
     */
    [[nodiscard]] const JobHeader &getJobHeader() const;

    /*
     * Get the opaque payload of the job.
     */
    [[nodiscard]] const std::vector<uint8_t> &getPayload() const;

    /*
     * Get the name of the client, empty for a client that its connection names.
     */
    [[nodiscard]] const std::string &getClientName() const;

private:
    uint64_t jobId;               // job id of the client
    JobHeader jobHeader;          // header of the job
    std::vector<uint8_t> payload; // opaque payload of the job
    std::string clientName;       // name of the client, empty for none
};

class AcceptedResponse final : public ControlMessages::GenericMessage
{
public:
    /*
     * Answer of the broker to a submission that it stored and queued, with the jobs queued for the service.
     */
    explicit AcceptedResponse(uint64_t jobId, uint64_t queuedCount);
    explicit AcceptedResponse(const uint8_t *data, size_t size);
    ~AcceptedResponse() = default;

    // default copy constructor and copy assignment operator
    AcceptedResponse(const AcceptedResponse &) = default;
    AcceptedResponse &operator=(const AcceptedResponse &) = default;

    // default move constructor and move assignment operator
    AcceptedResponse(AcceptedResponse &&) = default;
    AcceptedResponse &operator=(AcceptedResponse &&) = default;

public:
    /*
     * Get the job id.
     */
    [[nodiscard]] uint64_t getJobId() const;

    /*
     * Get the number of jobs queued for the service, this job included.
     */
    [[nodiscard]] uint64_t getQueuedCount() const;

private:
    uint64_t jobId;       // job id of the client
    uint64_t queuedCount; // jobs queued for the service
};

class RejectedResponse final : public ControlMessages::GenericMessage
{
public:
    /*
     * Answer of the broker to a submission that it refused, with the reason and the limit that was reached.
     */
    explicit RejectedResponse(uint64_t jobId,
                              JobqDefinitions::JobqStatusType jobqStatusType,
                              uint64_t limit);
    explicit RejectedResponse(const uint8_t *data, size_t size);
    ~RejectedResponse() = default;

    // default copy constructor and copy assignment operator
    RejectedResponse(const RejectedResponse &) = default;
    RejectedResponse &operator=(const RejectedResponse &) = default;

    // default move constructor and move assignment operator
    RejectedResponse(RejectedResponse &&) = default;
    RejectedResponse &operator=(RejectedResponse &&) = default;

public:
    /*
     * Get the job id.
     */
    [[nodiscard]] uint64_t getJobId() const;

    /*
     * Get the reason of the refusal.
     */
    [[nodiscard]] JobqDefinitions::JobqStatusType getJobqStatusType() const;

    /*
     * Get the limit that the submission reached, zero when the reason has none.
     */
    [[nodiscard]] uint64_t getLimit() const;

private:
    uint64_t jobId;                                 // job id of the client
    JobqDefinitions::JobqStatusType jobqStatusType; // reason of the refusal
    uint64_t limit;                                 // limit that was reached
};

class ReadyMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Registration of a worker: its jobq protocol version, its name, its service and the jobs it runs at once.
     */
    explicit ReadyMessage(uint8_t protocolVersion,
                          std::string_view workerName,
                          std::string_view service,
                          uint32_t credit);
    explicit ReadyMessage(const uint8_t *data, size_t size);
    ~ReadyMessage() = default;

    // default copy constructor and copy assignment operator
    ReadyMessage(const ReadyMessage &) = default;
    ReadyMessage &operator=(const ReadyMessage &) = default;

    // default move constructor and move assignment operator
    ReadyMessage(ReadyMessage &&) = default;
    ReadyMessage &operator=(ReadyMessage &&) = default;

public:
    /*
     * Get the jobq protocol version of the worker.
     */
    [[nodiscard]] uint8_t getProtocolVersion() const;

    /*
     * Get the name of the worker.
     */
    [[nodiscard]] std::string getWorkerName() const;

    /*
     * Get the service of the worker.
     */
    [[nodiscard]] std::string getService() const;

    /*
     * Get the number of jobs that the worker runs at once.
     */
    [[nodiscard]] uint32_t getCredit() const;

private:
    uint8_t protocolVersion; // jobq protocol version of the worker
    std::string workerName;  // name of the worker
    std::string service;     // service of the worker
    uint32_t credit;         // jobs that the worker runs at once
};

class JobMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Job that the broker hands to a worker, the header carries the attempt of this run.
     * Its job id is the dispatch id of the broker, which the worker sends back in RESULT and CHUNK.
     */
    explicit JobMessage(uint64_t jobId,
                        const JobHeader &jobHeader,
                        const std::vector<uint8_t> &payload);
    explicit JobMessage(const uint8_t *data, size_t size);
    ~JobMessage() = default;

    // default copy constructor and copy assignment operator
    JobMessage(const JobMessage &) = default;
    JobMessage &operator=(const JobMessage &) = default;

    // default move constructor and move assignment operator
    JobMessage(JobMessage &&) = default;
    JobMessage &operator=(JobMessage &&) = default;

public:
    /*
     * Get the job id.
     */
    [[nodiscard]] uint64_t getJobId() const;

    /*
     * Get the header of the job.
     */
    [[nodiscard]] const JobHeader &getJobHeader() const;

    /*
     * Get the opaque payload of the job.
     */
    [[nodiscard]] const std::vector<uint8_t> &getPayload() const;

private:
    uint64_t jobId;               // dispatch id of the broker
    JobHeader jobHeader;          // header of the job
    std::vector<uint8_t> payload; // opaque payload of the job
};

class ResultMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Answer of a worker to one attempt of a job, which the broker forwards to the client.
     * A small result travels inline in the payload with a chunk count of zero.
     * A large result announces its chunk count, size and CRC32, its chunks follow under the credit of the client.
     * Between worker and broker the job id is the dispatch id, the broker puts the job id of the client in its place.
     */
    explicit ResultMessage(uint64_t jobId,
                           uint32_t attempt,
                           JobqDefinitions::JobqStatusType jobqStatusType,
                           const std::vector<uint8_t> &payload,
                           uint64_t chunkCount,
                           uint64_t resultSize,
                           uint32_t resultChecksum);
    explicit ResultMessage(const uint8_t *data, size_t size);
    ~ResultMessage() = default;

    // default copy constructor and copy assignment operator
    ResultMessage(const ResultMessage &) = default;
    ResultMessage &operator=(const ResultMessage &) = default;

    // default move constructor and move assignment operator
    ResultMessage(ResultMessage &&) = default;
    ResultMessage &operator=(ResultMessage &&) = default;

public:
    /*
     * Get the job id.
     */
    [[nodiscard]] uint64_t getJobId() const;

    /*
     * Get the attempt that produced the result.
     */
    [[nodiscard]] uint32_t getAttempt() const;

    /*
     * Get the outcome of the job, DONE or WORKER_FAILED.
     */
    [[nodiscard]] JobqDefinitions::JobqStatusType getJobqStatusType() const;

    /*
     * Get the inline result, empty for a chunked one.
     */
    [[nodiscard]] const std::vector<uint8_t> &getPayload() const;

    /*
     * Get the number of chunks that follow, zero for an inline result.
     */
    [[nodiscard]] uint64_t getChunkCount() const;

    /*
     * Get the size of the whole result in bytes.
     */
    [[nodiscard]] uint64_t getResultSize() const;

    /*
     * Get the CRC32 of the whole result.
     */
    [[nodiscard]] uint32_t getResultChecksum() const;

private:
    uint64_t jobId;                                 // job id of the client, or the dispatch id
    uint32_t attempt;                               // attempt that produced the result
    JobqDefinitions::JobqStatusType jobqStatusType; // outcome of the job
    std::vector<uint8_t> payload;                   // inline result
    uint64_t chunkCount;                            // chunks that follow
    uint64_t resultSize;                            // size of the whole result
    uint32_t resultChecksum;                        // CRC32 of the whole result
};

class FailedMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Message of the broker that a job ended without a result, with the reason, the attempts and a text for people.
     */
    explicit FailedMessage(uint64_t jobId,
                           JobqDefinitions::JobqStatusType jobqStatusType,
                           uint32_t attemptCount,
                           std::string_view reasonText);
    explicit FailedMessage(const uint8_t *data, size_t size);
    ~FailedMessage() = default;

    // default copy constructor and copy assignment operator
    FailedMessage(const FailedMessage &) = default;
    FailedMessage &operator=(const FailedMessage &) = default;

    // default move constructor and move assignment operator
    FailedMessage(FailedMessage &&) = default;
    FailedMessage &operator=(FailedMessage &&) = default;

public:
    /*
     * Get the job id.
     */
    [[nodiscard]] uint64_t getJobId() const;

    /*
     * Get the reason of the failure.
     */
    [[nodiscard]] JobqDefinitions::JobqStatusType getJobqStatusType() const;

    /*
     * Get the number of attempts that the job got.
     */
    [[nodiscard]] uint32_t getAttemptCount() const;

    /*
     * Get the reason as a text for people.
     */
    [[nodiscard]] std::string getReasonText() const;

private:
    uint64_t jobId;                                 // job id of the client
    JobqDefinitions::JobqStatusType jobqStatusType; // reason of the failure
    uint32_t attemptCount;                          // attempts that the job got
    std::string reasonText;                         // reason as a text for people
};

class DisconnectMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * End of a registration, sent by a draining worker or by a broker that refuses or forgets a worker.
     */
    explicit DisconnectMessage(JobqDefinitions::JobqStatusType jobqStatusType,
                               std::string_view reasonText);
    explicit DisconnectMessage(const uint8_t *data, size_t size);
    ~DisconnectMessage() = default;

    // default copy constructor and copy assignment operator
    DisconnectMessage(const DisconnectMessage &) = default;
    DisconnectMessage &operator=(const DisconnectMessage &) = default;

    // default move constructor and move assignment operator
    DisconnectMessage(DisconnectMessage &&) = default;
    DisconnectMessage &operator=(DisconnectMessage &&) = default;

public:
    /*
     * Get the reason of the disconnect.
     */
    [[nodiscard]] JobqDefinitions::JobqStatusType getJobqStatusType() const;

    /*
     * Get the reason as a text for people.
     */
    [[nodiscard]] std::string getReasonText() const;

private:
    JobqDefinitions::JobqStatusType jobqStatusType; // reason of the disconnect
    std::string reasonText;                         // reason as a text for people
};

class ChunkMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Header of one chunk of a large result, the bytes of the chunk travel in the next frame without a copy.
     * Between worker and broker the job id is the dispatch id, the broker puts the job id of the client in its place.
     */
    explicit ChunkMessage(uint64_t jobId,
                          uint32_t attempt,
                          uint64_t chunkIndex,
                          uint64_t chunkCount);
    explicit ChunkMessage(const uint8_t *data, size_t size);
    ~ChunkMessage() = default;

    // default copy constructor and copy assignment operator
    ChunkMessage(const ChunkMessage &) = default;
    ChunkMessage &operator=(const ChunkMessage &) = default;

    // default move constructor and move assignment operator
    ChunkMessage(ChunkMessage &&) = default;
    ChunkMessage &operator=(ChunkMessage &&) = default;

public:
    /*
     * Get the job id.
     */
    [[nodiscard]] uint64_t getJobId() const;

    /*
     * Get the attempt that produced the chunk.
     */
    [[nodiscard]] uint32_t getAttempt() const;

    /*
     * Get the index of the chunk, zero for the first.
     */
    [[nodiscard]] uint64_t getChunkIndex() const;

    /*
     * Get the number of chunks of the result.
     */
    [[nodiscard]] uint64_t getChunkCount() const;

private:
    uint64_t jobId;      // job id of the client, or the dispatch id
    uint32_t attempt;    // attempt that produced the chunk
    uint64_t chunkIndex; // index of the chunk
    uint64_t chunkCount; // chunks of the result
};

class CreditMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Chunks of a large result that the client is ready to receive, the broker passes them to the worker.
     * The client sends its job id, the broker passes the dispatch id to the worker.
     */
    explicit CreditMessage(uint64_t jobId, uint32_t attempt, uint32_t credit);
    explicit CreditMessage(const uint8_t *data, size_t size);
    ~CreditMessage() = default;

    // default copy constructor and copy assignment operator
    CreditMessage(const CreditMessage &) = default;
    CreditMessage &operator=(const CreditMessage &) = default;

    // default move constructor and move assignment operator
    CreditMessage(CreditMessage &&) = default;
    CreditMessage &operator=(CreditMessage &&) = default;

public:
    /*
     * Get the job id.
     */
    [[nodiscard]] uint64_t getJobId() const;

    /*
     * Get the attempt whose chunks the credit is for.
     */
    [[nodiscard]] uint32_t getAttempt() const;

    /*
     * Get the number of further chunks that the client accepts.
     */
    [[nodiscard]] uint32_t getCredit() const;

private:
    uint64_t jobId;   // job id of the client, or the dispatch id
    uint32_t attempt; // attempt whose chunks the credit is for
    uint32_t credit;  // further chunks that the client accepts
};

class StatisticsMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Counters that the broker publishes every statistics period: its pair state, its drain and its services.
     */
    explicit StatisticsMessage(
        std::string_view brokerName,
        JobqDefinitions::PairStateType pairStateType,
        bool draining,
        const std::vector<ControlMessages::ControlStatistic> &controlStatistics,
        const std::vector<ServiceStatistic> &serviceStatistics);
    explicit StatisticsMessage(const uint8_t *data, size_t size);
    ~StatisticsMessage() = default;

    // default copy constructor and copy assignment operator
    StatisticsMessage(const StatisticsMessage &) = default;
    StatisticsMessage &operator=(const StatisticsMessage &) = default;

    // default move constructor and move assignment operator
    StatisticsMessage(StatisticsMessage &&) = default;
    StatisticsMessage &operator=(StatisticsMessage &&) = default;

public:
    /*
     * Get the name of the broker.
     */
    [[nodiscard]] std::string getBrokerName() const;

    /*
     * Get the Binary Star state of the broker.
     */
    [[nodiscard]] JobqDefinitions::PairStateType getPairStateType() const;

    /*
     * Get whether the broker drains.
     */
    [[nodiscard]] bool getDraining() const;

    /*
     * Get the named counters of the broker.
     */
    [[nodiscard]] const std::vector<ControlMessages::ControlStatistic> &getControlStatistics() const;

    /*
     * Get the counters of every service.
     */
    [[nodiscard]] const std::vector<ServiceStatistic> &getServiceStatistics() const;

private:
    std::string brokerName;                       // name of the broker
    JobqDefinitions::PairStateType pairStateType; // state of the Binary Star pair
    bool draining;                                // broker drains
    std::vector<ControlMessages::ControlStatistic> controlStatistics; // named counters
    std::vector<ServiceStatistic> serviceStatistics;                  // counters of every service
};

class TraceMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * One step of a traced job that the broker publishes, so that a job can be followed end to end.
     */
    explicit TraceMessage(uint64_t jobId,
                          uint64_t traceId,
                          JobqDefinitions::JobEventType jobEventType,
                          std::string_view service,
                          std::string_view workerName,
                          uint32_t attempt,
                          JobqDefinitions::JobqStatusType jobqStatusType);
    explicit TraceMessage(const uint8_t *data, size_t size);
    ~TraceMessage() = default;

    // default copy constructor and copy assignment operator
    TraceMessage(const TraceMessage &) = default;
    TraceMessage &operator=(const TraceMessage &) = default;

    // default move constructor and move assignment operator
    TraceMessage(TraceMessage &&) = default;
    TraceMessage &operator=(TraceMessage &&) = default;

public:
    /*
     * Get the job id.
     */
    [[nodiscard]] uint64_t getJobId() const;

    /*
     * Get the trace id.
     */
    [[nodiscard]] uint64_t getTraceId() const;

    /*
     * Get the step of the job.
     */
    [[nodiscard]] JobqDefinitions::JobEventType getJobEventType() const;

    /*
     * Get the service of the job.
     */
    [[nodiscard]] std::string getService() const;

    /*
     * Get the worker of the step, empty when no worker takes part.
     */
    [[nodiscard]] std::string getWorkerName() const;

    /*
     * Get the attempt of the job.
     */
    [[nodiscard]] uint32_t getAttempt() const;

    /*
     * Get the outcome of the step, UNKNOWN when it has none.
     */
    [[nodiscard]] JobqDefinitions::JobqStatusType getJobqStatusType() const;

private:
    uint64_t jobId;                                 // job id of the client
    uint64_t traceId;                               // trace id of the job
    JobqDefinitions::JobEventType jobEventType;     // step of the job
    std::string service;                            // service of the job
    std::string workerName;                         // worker of the step
    uint32_t attempt;                               // attempt of the job
    JobqDefinitions::JobqStatusType jobqStatusType; // outcome of the step
};

class PeerStateMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Binary Star state of a broker that its peer receives every peer state period.
     */
    explicit PeerStateMessage(JobqDefinitions::PairStateType pairStateType,
                              std::string_view brokerName);
    explicit PeerStateMessage(const uint8_t *data, size_t size);
    ~PeerStateMessage() = default;

    // default copy constructor and copy assignment operator
    PeerStateMessage(const PeerStateMessage &) = default;
    PeerStateMessage &operator=(const PeerStateMessage &) = default;

    // default move constructor and move assignment operator
    PeerStateMessage(PeerStateMessage &&) = default;
    PeerStateMessage &operator=(PeerStateMessage &&) = default;

public:
    /*
     * Get the Binary Star state of the broker.
     */
    [[nodiscard]] JobqDefinitions::PairStateType getPairStateType() const;

    /*
     * Get the name of the broker.
     */
    [[nodiscard]] std::string getBrokerName() const;

private:
    JobqDefinitions::PairStateType pairStateType; // state of the Binary Star pair
    std::string brokerName;                       // name of the broker
};

class DeadLetterList final : public ControlMessages::GenericMessage
{
public:
    /*
     * Dead letters of a service, the inline result of an mmi.deadletters request, at most the listed maximum.
     */
    explicit DeadLetterList(const std::vector<DeadLetter> &deadLetters);
    explicit DeadLetterList(const uint8_t *data, size_t size);
    ~DeadLetterList() = default;

    // default copy constructor and copy assignment operator
    DeadLetterList(const DeadLetterList &) = default;
    DeadLetterList &operator=(const DeadLetterList &) = default;

    // default move constructor and move assignment operator
    DeadLetterList(DeadLetterList &&) = default;
    DeadLetterList &operator=(DeadLetterList &&) = default;

public:
    /*
     * Get the dead letters.
     */
    [[nodiscard]] const std::vector<DeadLetter> &getDeadLetters() const;

private:
    std::vector<DeadLetter> deadLetters; // dead letters of the service
};

} // namespace netcom::JobqMessages

#endif // NETCOM_JOBQ_MESSAGES_H
