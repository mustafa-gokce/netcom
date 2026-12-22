#ifndef NETCOM_JOB_CLIENT_H
#define NETCOM_JOB_CLIENT_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../core/include/RetryPolicy.h"
#include "../../../core/include/RetryReport.h"
#include "../../../patterns/include/RequestClient.h"
#include "../../../patterns/include/RequestHandler.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/ReactorHandler.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/JobClientHandler.h"
#include "../include/JobqDefinitions.h"
#include "../include/JobqMessages.h"

namespace netcom::JobClient {

/*
 * Configuration of a job client, the program fills it from its command line and the tests from their fixtures.
 */
struct JobClientConfiguration
{
    std::string clientName;                   // name of the client, the start of its routing name
    std::vector<std::string> brokerEndpoints; // client endpoints of the brokers, the failover order
    std::chrono::milliseconds jobTimeout
        = std::chrono::milliseconds::zero();    // wait for a job without a deadline
    SocketOptions::SocketOptions socketOptions; // options of the DEALER, the CURVE keys included
    uint32_t seed = 1; // seed of the job id epoch, the routing name and the retries
};

/*
 * Job that the client submitted and that has not ended.
 */
struct UnfinishedJob
{
    uint64_t jobId = 0;                // job id of the job
    JobqMessages::JobHeader jobHeader; // header of the job
    std::vector<uint8_t> payload;      // payload, kept for a resubmission after a failover
    uint64_t requestId = 0;            // request id of the pending submission, zero once answered
    bool accepted = false;             // broker accepted the job
    uint32_t resubmitCount = 0;        // resubmissions after a failover or a refusal
    std::chrono::milliseconds giveUpTime
        = std::chrono::milliseconds::zero(); // steady time at which the client gives up the job
    uint32_t chunkAttempt = 0;               // attempt of the chunks that arrive
    uint64_t nextChunkIndex = 0;             // index of the next expected chunk
    uint64_t receivedSize = 0;               // bytes of the chunks of the attempt
    uint32_t receivedChecksum = 0;           // CRC32 of the chunks of the attempt
    uint32_t grantedCredit = 0;              // chunks granted and not yet received
};

class JobClient final : public ReactorHandler::ReactorHandler, public RequestHandler::RequestHandler
{
public:
    /*
     * Job client with several jobs in flight on one RequestClient, asynchronous Majordomo.
     * Job ids are chosen by the client, a random epoch from the seed above a counter, so they survive a failover.
     * The routing name is the client name with a random suffix, every SUBMIT and HEARTBEAT carries it.
     * The broker routes the results of the routing name to its latest connection, so a reopen keeps the jobs.
     * Every unfinished job is kept until its RESULT or FAILED and submitted again after a failover.
     * Results are deduplicated by job id, a job is given up at its deadline or the job timeout with a report.
     * Render results arrive in chunks under a credit window that the client grants.
     */
    explicit JobClient(Context::Context &context,
                       const Clock::Clock &clock,
                       JobClientHandler::JobClientHandler &jobClientHandler,
                       const JobClientConfiguration &jobClientConfiguration);
    ~JobClient() final;

    // delete copy constructor and copy assignment operator
    JobClient(const JobClient &) = delete;
    JobClient &operator=(const JobClient &) = delete;

    // delete move constructor and move assignment operator
    JobClient(JobClient &&) = delete;
    JobClient &operator=(JobClient &&) = delete;

public:
    /*
     * Open the request client in the calling thread and add its socket to the reactor.
     */
    [[nodiscard]] bool open(Reactor::Reactor &reactor);

    /*
     * Close the request client, every unfinished job ends with CANCELLED.
     */
    void close();

    /*
     * Submit a job with a new job id and get it back in the job id.
     * Get DONE when the job is on its way, INVALID_HEADER or PAYLOAD_TOO_LARGE for a job that the broker would refuse.
     * Get QUOTA_EXCEEDED when the client holds the maximum of unfinished jobs, the caller must wait for one to end.
     */
    [[nodiscard]] JobqDefinitions::JobqStatusType submitJob(const JobqMessages::JobHeader &jobHeader,
                                                            const std::vector<uint8_t> &payload,
                                                            uint64_t &jobId);

    /*
     * Ask the broker whether it serves a service, the result payload is "200" or "404".
     */
    [[nodiscard]] JobqDefinitions::JobqStatusType discoverService(std::string_view service,
                                                                  uint64_t &jobId);

    /*
     * Ask the broker for the dead letters of a service, the result payload is a dead letter list.
     */
    [[nodiscard]] JobqDefinitions::JobqStatusType listDeadLetters(std::string_view service,
                                                                  uint64_t &jobId);

    /*
     * Listen for a message of the socket: RESULT, FAILED and CHUNK are handled here, the rest by the request client.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Run the request client, ping the broker while jobs are open, resubmit after a failover and give up late jobs.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

    /*
     * Listen for the answer to a submission or a heartbeat.
     */
    void onReceivedResponse(uint64_t requestId,
                            uint16_t messageType,
                            const std::vector<uint8_t> &body) final;

    /*
     * Listen for a submission or a heartbeat that ended without an answer.
     */
    void onReceivedRetryReport(const RetryReport::RetryReport &retryReport) final;

public:
    /*
     * Get the number of unfinished jobs.
     */
    [[nodiscard]] size_t getUnfinishedCount() const;

    /*
     * Get the number of results that arrived for a job that had ended already.
     */
    [[nodiscard]] uint64_t getDuplicateCount() const;

    /*
     * Get the number of jobs submitted again after a failover or a refusal.
     */
    [[nodiscard]] uint64_t getResubmittedCount() const;

    /*
     * Get the number of failovers, the reopens of the request client.
     */
    [[nodiscard]] uint64_t getFailoverCount() const;

    /*
     * Get the routing name of the client, the name in its messages.
     */
    [[nodiscard]] std::string getRoutingName() const;

    /*
     * Get the endpoint of the broker that the client talks to.
     */
    [[nodiscard]] std::string getEndpoint() const;

private:
    /*
     * Send a submission of an unfinished job, false when the request client refused it.
     */
    [[nodiscard]] bool sendSubmission(UnfinishedJob &unfinishedJob);

    /*
     * Take a chunk: check its order and attempt, hand it over and grant more credit.
     */
    void onChunkMessage(const JobqMessages::ChunkMessage &chunkMessage,
                        const zmq::message_t &dataFrame);

    /*
     * End an unfinished job and remember its id against duplicates.
     */
    void finishJob(uint64_t jobId);

    /*
     * Get the next job id: the epoch in the upper 32 bits and the counter in the lower ones.
     */
    [[nodiscard]] uint64_t getNextJobId();

    /*
     * Check the job against the limits of the client, keep it and send its submission.
     */
    [[nodiscard]] JobqDefinitions::JobqStatusType addJob(const JobqMessages::JobHeader &jobHeader,
                                                         const std::vector<uint8_t> &payload,
                                                         uint64_t &jobId);

    /*
     * Take a RESULT: an inline result, the trailer of a large result or an answer of the broker itself.
     */
    void onResultMessage(const JobqMessages::ResultMessage &resultMessage, uint64_t requestId);

    /*
     * Take a FAILED of the broker.
     */
    void onFailedMessage(const JobqMessages::FailedMessage &failedMessage);

    /*
     * Send the credit that a large result of a job needs to go on.
     */
    void sendCredit(UnfinishedJob &unfinishedJob);

    /*
     * Send the jobs that wait for room in the request client or for their delay.
     */
    void submitWaitingJobs(std::chrono::milliseconds currentTime);

    /*
     * Let a job wait for its next submission, after the delay of the retry policy when it asks for one.
     */
    void scheduleSubmission(uint64_t jobId, std::chrono::milliseconds currentTime, bool delayed);

    /*
     * Submit every unfinished job again after a failover.
     */
    void resubmitJobs(std::chrono::milliseconds currentTime);

    /*
     * End the jobs whose give-up time passed.
     */
    void giveUpJobs(std::chrono::milliseconds currentTime);

    /*
     * Ask the broker whether it lives, when jobs are open and it was quiet for the ping period.
     */
    void sendPing(std::chrono::milliseconds currentTime);

private:
    const Clock::Clock &clock;                            // reference for clock
    JobClientHandler::JobClientHandler &jobClientHandler; // reference for job client handler
    const JobClientConfiguration jobClientConfiguration;  // configuration of the client
    const uint32_t resolvedSeed;                          // seed of the client, never zero
    const std::string routingName;                        // name of the client in its messages
    RequestClient::RequestClient requestClient;           // DEALER with request ids and failover
    Reactor::Reactor *reactor;                            // reactor of the DEALER, null before open
    size_t dealerIndex;                                   // reactor index of the DEALER
    uint32_t jobIdEpoch;                                  // random upper half of the job ids
    uint32_t jobIdCounter;                                // lower half of the next job id
    std::map<uint64_t, UnfinishedJob> unfinishedJobs;     // unfinished jobs by job id
    std::map<uint64_t, uint64_t> requestJobs;             // job id of every pending request id
    std::deque<uint64_t> waitingJobs; // jobs that wait for room in the request client
    std::map<uint64_t, std::chrono::milliseconds> submissionTimes; // steady time of the next submission
    RetryPolicy::RetryPolicy retryPolicy;    // delays of the refused submissions
    std::set<uint64_t> finishedJobIds;       // ended jobs, against duplicate results
    std::deque<uint64_t> finishedOrder;      // ended jobs in their order, to bound the set
    uint64_t lastReopenCount;                // reopen count of the request client seen last
    uint64_t heartbeatRequestId;             // request id of the pending heartbeat, zero for none
    uint64_t heartbeatCounter;               // heartbeats sent
    std::chrono::milliseconds lastSentTime;  // steady time of the last message to the broker
    std::chrono::milliseconds lastHeardTime; // steady time of the last message of the broker
    uint64_t duplicateCount;                 // duplicate results
    uint64_t resubmittedCount;               // resubmitted jobs
    uint64_t failoverCount;                  // failovers
};

} // namespace netcom::JobClient

#endif // NETCOM_JOB_CLIENT_H
