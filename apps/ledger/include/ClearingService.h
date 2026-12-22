#ifndef NETCOM_CLEARING_SERVICE_H
#define NETCOM_CLEARING_SERVICE_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../core/include/Definitions.h"
#include "../../../message/include/MessageJournal.h"
#include "../../../patterns/include/RequestClient.h"
#include "../../../patterns/include/RouterServer.h"
#include "../../../patterns/include/ServerHandler.h"
#include "../../../patterns/include/ShardMap.h"
#include "../../../security/include/ZapHandler.h"
#include "../../../transport/include/SocketOptions.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../include/ClearingSaga.h"
#include "../include/LedgerDefinitions.h"
#include "../include/ResponseCollector.h"
#include "../include/SessionTable.h"

namespace netcom::ClearingService {

/*
 * Options of the clearing service.
 */
struct ClearingServiceOptions
{
    std::string endpoint; // endpoint of the transfer requests of the clients
    std::vector<std::vector<std::string>> shardEndpoints; // failover endpoint list of every shard
    std::string journalPath;                              // saga log
    bool secured = true;       // CURVE server for the clients and CURVE client of the shards
    std::string keyDirectory;  // directory of the key files, the allow-list and the session key
    std::string keyName;       // name of the key pair of the clearing service
    std::string serverKeyName; // name of the public key of the shard servers
    uint32_t seed = 0;         // seed of the retry jitter
};

/*
 * Client request that waits for the end of its saga.
 */
struct WaitingRequest
{
    std::vector<uint8_t> routingId; // routing id of the client
    uint64_t requestId = 0;         // request id of the envelope of the client
};

/*
 * Timer of an open saga, the step that it sends next and what holds the step back.
 */
struct SagaTimer
{
    std::chrono::milliseconds nextSendTime
        = std::chrono::milliseconds::zero(); // steady time at which the next step may go out
    bool inFlight = false;                   // step waits for its answer in a request client
    bool unlogged = false; // state change is not in the saga log yet, nothing is sent before it is
    bool stuckReported = false; // stuck warning of the saga was logged
    bool resumed = false;       // saga was read from the log at the start, its end is printed too
};

class ClearingService final : public GenericWorker::GenericWorker,
                              public netcom::ServerHandler::ServerHandler
{
public:
    /*
     * Clearing service of the cross-shard transfers (added in L068), one thread with a RouterServer and shard clients.
     * A TransferRequest of a client starts a saga that is logged before its first step is sent.
     * The client is answered with an EntryResponse when the saga ends.
     * A retry of the same request joins the waiting answer, a retry after the end gets the logged outcome.
     * The client is authenticated by its session token.
     * Every step carries a request key derived from the hold key, so a step sent again is applied once.
     * At the start the saga log is read and every open saga resumes at its logged state.
     * A step that fails its maximum attempts is reported as stuck and retried at the maximum period, never dropped.
     * A secured service starts a ZapHandler, which binds the one ZAP endpoint of its context.
     */
    explicit ClearingService(Context::Context &context,
                             const Clock::Clock &clock,
                             const ClearingServiceOptions &clearingServiceOptions);
    ~ClearingService() final;

    // delete copy constructor and copy assignment operator
    ClearingService(const ClearingService &) = delete;
    ClearingService &operator=(const ClearingService &) = delete;

    // delete move constructor and move assignment operator
    ClearingService(ClearingService &&) = delete;
    ClearingService &operator=(ClearingService &&) = delete;

public:
    /*
     * Take a transfer request of a client, start or join its saga and answer later.
     */
    [[nodiscard]] Definitions::MessageStatusType onReceivedRequest(
        const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response) final;

public:
    /*
     * Get the bound endpoint of the client requests, empty before the start.
     */
    [[nodiscard]] std::string getEndpoint() const;

    /*
     * Get the number of open sagas.
     */
    [[nodiscard]] uint64_t getOpenSagaCount() const;

    /*
     * Get the number of sagas that resumed from the log at the start.
     */
    [[nodiscard]] uint64_t getResumedCount() const;

    /*
     * Get the number of settled sagas.
     */
    [[nodiscard]] uint64_t getSettledCount() const;

    /*
     * Get the number of reversed or failed sagas.
     */
    [[nodiscard]] uint64_t getFailedCount() const;

    /*
     * Get the number of sagas whose step failed its maximum attempts.
     */
    [[nodiscard]] uint64_t getStuckCount() const;

protected:
    /*
     * Read the saga log, open the sockets and resume the open sagas in the thread of the worker.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the sockets and the saga log.
     */
    void closeSockets() final;

    /*
     * Listen for a message of the router server or of a shard client.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Maintain the service: retries of the steps, the stuck reports and the peers of the router server.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Load the keys, the allow-list and the session key of a secured service and start its ZAP handler.
     * Get false with a warning when one of them is missing or malformed.
     */
    [[nodiscard]] bool openSecurity(SocketOptions::SocketOptions &routerOptions,
                                    SocketOptions::SocketOptions &shardOptions);

    /*
     * Open the saga log, read it and resume every open saga at its logged state.
     */
    [[nodiscard]] bool replaySagaLog();

    /*
     * Append a saga record to the saga log and flush it, false with a warning when it is not on the way to the disk.
     */
    [[nodiscard]] bool logSagaRecord(const ClearingSaga::SagaRecord &sagaRecord);

    /*
     * Send the next step of a saga to its shard and count the attempt.
     */
    void sendStep(uint64_t sagaId);

    /*
     * Take the responses and the retry reports of a shard client and let the sagas react.
     */
    void processShardAnswers(size_t shardIndex);

    /*
     * Let a saga take the answer of its step, log the new state before the next step goes out.
     */
    void onReceivedStepAnswer(uint64_t sagaId,
                              LedgerDefinitions::LedgerStatusType ledgerStatusType,
                              uint64_t entryId,
                              const Money::Money &balance);

    /*
     * Plan the next attempt of a step that was not answered for good, with the backoff and the stuck warning.
     */
    void planNextAttempt(uint64_t sagaId, bool refused);

    /*
     * Count an ended saga, answer the clients that wait for it and forget its runtime state.
     */
    void finishSaga(uint64_t sagaId);

    /*
     * Answer the client requests that wait for an ended saga.
     */
    void answerWaitingRequests(uint64_t sagaId, const ClearingSaga::SagaRecord &sagaRecord);

    /*
     * Get the response envelope bytes of a transfer request with the outcome of a saga record.
     */
    [[nodiscard]] std::vector<uint8_t> getAnswerBytes(
        uint64_t requestId,
        LedgerDefinitions::LedgerStatusType ledgerStatusType,
        uint64_t entryId,
        const Money::Money &balance) const;

    /*
     * Get the wait before the next attempt of a step after the given attempts.
     */
    [[nodiscard]] static std::chrono::milliseconds getStepDelay(uint32_t attemptCount);

    /*
     * Forget the ended sagas that are older than the retention of the idempotency records.
     */
    void pruneEndedSagas();

private:
    const ClearingServiceOptions clearingServiceOptions;      // options of the service
    ShardMap::ShardMap shardMap;                              // shard of every account name
    std::unique_ptr<SessionTable::SessionTable> sessionTable; // verifier of the session tokens
    std::unique_ptr<ZapHandler::ZapHandler> zapHandler;       // ZAP handler of a secured service
    std::unique_ptr<RouterServer::RouterServer> routerServer; // server of the client requests
    std::vector<std::unique_ptr<ResponseCollector::ResponseCollector>>
        shardCollectors; // handler of every shard client
    std::vector<std::unique_ptr<RequestClient::RequestClient>>
        shardClients;                                            // request client of every shard
    std::unique_ptr<MessageJournal::MessageJournal> sagaJournal; // saga log
    std::map<uint64_t, std::unique_ptr<ClearingSaga::ClearingSaga>> openSagas; // open sagas by saga id
    std::map<std::string, ClearingSaga::SagaRecord> endedSagas; // ended sagas by scope and request key
    std::map<std::string, uint64_t> sagaIds;                    // saga id of every open request
    std::map<uint64_t, std::vector<WaitingRequest>> waitingRequests; // client requests by saga id
    std::vector<std::map<uint64_t, uint64_t>> stepSagaIds; // saga id by request id of every shard
    std::map<uint64_t, SagaTimer> sagaTimers;              // timer of every open saga by saga id
    std::map<std::string, LedgerDefinitions::LedgerRoleType> roles; // role of every ZAP user id
    size_t routerSocketIndex;                // reactor index of the router socket
    std::chrono::milliseconds lastPruneTime; // steady time of the last pruning
    uint64_t nextSagaId;                     // id of the next saga
    mutable std::mutex endpointMutex;        // lock of the bound endpoint
    std::string boundEndpoint;               // bound endpoint of the requests
    std::atomic<uint64_t> openSagaCount;     // open sagas
    std::atomic<uint64_t> resumedCount;      // sagas resumed from the log
    std::atomic<uint64_t> settledCount;      // settled sagas
    std::atomic<uint64_t> failedCount;       // reversed or failed sagas
    std::atomic<uint64_t> stuckCount;        // sagas with a stuck step
};

} // namespace netcom::ClearingService

#endif // NETCOM_CLEARING_SERVICE_H
