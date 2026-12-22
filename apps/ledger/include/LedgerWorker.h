#ifndef NETCOM_LEDGER_WORKER_H
#define NETCOM_LEDGER_WORKER_H

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "../../../core/include/Clock.h"
#include "../../../core/include/Definitions.h"
#include "../../../message/include/Envelope.h"
#include "../../../patterns/include/ServerHandler.h"
#include "../../../patterns/include/ShardMap.h"
#include "../include/IdempotencyTable.h"
#include "../include/LedgerDatabase.h"
#include "../include/LedgerDefinitions.h"
#include "../include/Money.h"
#include "../include/SessionTable.h"

namespace netcom::LedgerWorker {

/*
 * Options of the request handling of a ledger server.
 */
struct LedgerWorkerOptions
{
    std::string databasePath;   // database file of the shard
    std::string shardName;      // name of the shard, such as "shard-0"
    size_t connectionCount = 1; // database connections, one per worker thread
    LedgerDefinitions::SynchronousType synchronousType
        = LedgerDefinitions::SynchronousType::FULL; // synchronous mode of the WAL
    uint64_t maximumPageCount = 0;                  // page limit of the database file, 0 for none
    bool secured = true; // CURVE with ZAP and session tokens, false only for the lab mode
    std::vector<uint8_t> sessionKey; // key of the session tokens, needed when secured
    std::map<std::string, LedgerDefinitions::LedgerRoleType> roles; // role of every ZAP user id
    size_t shardCount = 0; // shards of the ring, 0 for a ring of this shard alone that checks nothing
};

/*
 * Request of a peer as the worker reads it, one struct for every request type.
 */
struct LedgerRequest
{
    LedgerDefinitions::LedgerMessageType ledgerMessageType
        = LedgerDefinitions::LedgerMessageType::UNKNOWN; // type of the request
    std::vector<uint8_t> requestKey;                     // idempotency key, empty without one
    std::vector<uint8_t> contentBytes;                   // bytes that idempotency compares
    std::vector<uint8_t> token;                          // session token, empty without one
    std::vector<uint8_t> holdKey;                        // key of the hold of a clearing request
    std::string userName;                                // user of a login
    std::string password;                                // password of a login, never logged
    std::string accountName;       // account of the request, the source of a transfer
    std::string targetAccountName; // target account of a transfer
    std::string ownerName;         // owner that a hold names
    Money::Money amount;           // amount of the request
    uint64_t afterEntryId = 0;     // entry id after which a statement starts
    uint32_t maximumLineCount = 0; // lines that a statement asks for
    uint64_t firstSequence = 0;    // first sequence of an audit range
    uint64_t lastSequence = 0;     // last sequence of an audit range
};

/*
 * Answer of a request before its envelope is built.
 */
struct LedgerResponse
{
    uint16_t messageType = 0;  // message type of the answer
    std::vector<uint8_t> body; // MessagePack body of the answer, empty for a refusal
    LedgerDefinitions::LedgerStatusType ledgerStatusType
        = LedgerDefinitions::LedgerStatusType::UNKNOWN; // status of the answer
};

class LedgerWorker final : public ServerHandler::ServerHandler
{
public:
    /*
     * Request handling of a ledger shard (added in L062).
     * The worker threads of a WorkerPool call it at the same time.
     * Each write runs in one BEGIN IMMEDIATE transaction on a pool connection, a read takes one without a transaction.
     * The transaction holds the idempotency check, the operation, the entry with its audit record and the response.
     * Requests outside the replay window are refused with STALE_REQUEST before anything else.
     * A secured worker takes the role and the binding of a request from the ZAP user id.
     * Clients need a session token for everything but a login.
     * Holds, credits, settlements and reversals need the clearing role, audit ranges the auditor role.
     * The idempotency scope is the ZAP user id, or the insecure scope of the lab mode.
     * A full database (SQLITE_FULL) turns the worker read-only, writes get STORAGE_FULL and reads still work.
     * The maintain function probes the database until it takes writes again.
     */
    explicit LedgerWorker(const Clock::Clock &clock, const LedgerWorkerOptions &ledgerWorkerOptions);
    ~LedgerWorker() final;

    // delete copy constructor and copy assignment operator
    LedgerWorker(const LedgerWorker &) = delete;
    LedgerWorker &operator=(const LedgerWorker &) = delete;

    // delete move constructor and move assignment operator
    LedgerWorker(LedgerWorker &&) = delete;
    LedgerWorker &operator=(LedgerWorker &&) = delete;

public:
    /*
     * Open the database connections, false with a warning when one fails.
     */
    [[nodiscard]] bool open();

    /*
     * Close the database connections after the worker threads ended.
     */
    void close();

    /*
     * Answer one request with an envelope of the same request id, or refuse it with a message status.
     * A request type outside the ledger range or a body that does not decode is refused, never crashes the worker.
     */
    [[nodiscard]] Definitions::MessageStatusType onReceivedRequest(
        const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response) final;

    /*
     * Maintain the worker: prune old stored responses and logins, and probe a full database.
     */
    void maintain();

public:
    /*
     * Get the name of the shard.
     */
    [[nodiscard]] std::string getShardName() const;

    /*
     * Get the number of handled requests.
     */
    [[nodiscard]] uint64_t getRequestCount() const;

    /*
     * Get the number of requests that posted an entry.
     */
    [[nodiscard]] uint64_t getPostedCount() const;

    /*
     * Get the number of requests that were answered from a stored response.
     */
    [[nodiscard]] uint64_t getReplayedCount() const;

    /*
     * Get the number of requests that were refused for their sent time.
     */
    [[nodiscard]] uint64_t getStaleCount() const;

    /*
     * Get the number of requests that were refused for their session or role.
     */
    [[nodiscard]] uint64_t getUnauthorisedCount() const;

    /*
     * Get the number of requests whose body did not decode.
     */
    [[nodiscard]] uint64_t getMalformedCount() const;

    /*
     * Get whether the database is full and the worker takes no writes.
     */
    [[nodiscard]] bool getStorageFull() const;

private:
    /*
     * Get the role of a peer, UNKNOWN for a user id that the allow-list does not name.
     */
    [[nodiscard]] LedgerDefinitions::LedgerRoleType getRoleType(const std::string &userId) const;

    /*
     * Check the role and the session of a request of a secured worker and get the user of the session.
     * Get ACCEPTED for every request of an insecure worker.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType authorise(const std::string &userId,
                                                                const LedgerRequest &ledgerRequest,
                                                                bool checkSession,
                                                                std::string &sessionUserName);

    /*
     * Answer a login: lockout check, hash outside of any transaction, token bound to the ZAP user id.
     */
    void handleLogin(const std::string &userId,
                     const LedgerRequest &ledgerRequest,
                     LedgerResponse &ledgerResponse);

    /*
     * Answer a request that posts an entry in one BEGIN IMMEDIATE transaction.
     */
    void handleWrite(const std::string &userId,
                     const LedgerRequest &ledgerRequest,
                     LedgerResponse &ledgerResponse);

    /*
     * Run the transaction of a write on a connection and get whether it must be committed.
     */
    [[nodiscard]] bool runWrite(LedgerDatabase::LedgerDatabase &ledgerDatabase,
                                IdempotencyTable::IdempotencyTable &idempotencyTable,
                                const std::string &userId,
                                const LedgerRequest &ledgerRequest,
                                LedgerResponse &ledgerResponse);

    /*
     * Answer a balance or a statement request from the database without a write transaction.
     */
    void handleRead(const std::string &userId,
                    const LedgerRequest &ledgerRequest,
                    LedgerResponse &ledgerResponse);

    /*
     * Answer an audit range request from the outbox.
     */
    void handleAuditRange(const std::string &userId,
                          const LedgerRequest &ledgerRequest,
                          LedgerResponse &ledgerResponse);

    /*
     * Get the ledger status of a failed database call and turn the worker read-only when the disk is full.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType getFailedStatus(
        LedgerDatabase::DatabaseStatusType databaseStatusType);

    /*
     * Get whether an account of a customer name lives on this shard.
     */
    [[nodiscard]] bool getShardOwned(const std::string &accountName) const;

    /*
     * Take a database connection of the pool, waiting while every connection is in use.
     */
    [[nodiscard]] LedgerDatabase::LedgerDatabase &acquireDatabase();

    /*
     * Give a database connection back to the pool.
     */
    void releaseDatabase(LedgerDatabase::LedgerDatabase &ledgerDatabase);

private:
    const Clock::Clock &clock;                                // reference for clock
    const LedgerWorkerOptions ledgerWorkerOptions;            // options of the worker
    std::unique_ptr<SessionTable::SessionTable> sessionTable; // sessions of a secured worker
    ShardMap::ShardMap shardMap;                              // placement of the accounts
    std::string dummyPasswordHash;         // hash that an unknown user is verified against
    std::atomic<bool> opened;              // database connections are open
    mutable std::mutex poolMutex;          // lock of the connection pool
    std::condition_variable poolCondition; // signal of a returned connection
    std::vector<std::unique_ptr<LedgerDatabase::LedgerDatabase>> databases; // every database connection
    std::vector<LedgerDatabase::LedgerDatabase *> freeDatabases; // connections not in use
    std::map<const LedgerDatabase::LedgerDatabase *,
             std::unique_ptr<IdempotencyTable::IdempotencyTable>>
        idempotencyTables; // stored responses of every connection, read only after the open
    std::atomic<uint64_t> requestCount;            // handled requests
    std::atomic<uint64_t> postedCount;             // requests that posted an entry
    std::atomic<uint64_t> replayedCount;           // answers from a stored response
    std::atomic<uint64_t> staleCount;              // requests outside the replay window
    std::atomic<uint64_t> unauthorisedCount;       // requests refused for session or role
    std::atomic<uint64_t> malformedCount;          // bodies that did not decode
    std::atomic<bool> storageFull;                 // database refused a write with SQLITE_FULL
    std::mutex maintenanceMutex;                   // lock of the two times below
    std::chrono::milliseconds lastMaintenanceTime; // steady time of the last pruning
    std::chrono::milliseconds lastProbeTime;       // steady time of the last write probe
};

} // namespace netcom::LedgerWorker

#endif // NETCOM_LEDGER_WORKER_H
