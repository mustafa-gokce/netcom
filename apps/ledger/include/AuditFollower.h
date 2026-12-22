#ifndef NETCOM_AUDIT_FOLLOWER_H
#define NETCOM_AUDIT_FOLLOWER_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../message/include/Envelope.h"
#include "../../../message/include/MessageJournal.h"
#include "../../../patterns/include/RequestClient.h"
#include "../../../patterns/include/Subscriber.h"
#include "../../../patterns/include/SubscriberHandler.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../common/include/CommandLine.h"
#include "../include/AuditChain.h"
#include "../include/LedgerMessages.h"
#include "../include/ResponseCollector.h"

namespace netcom::AuditFollower {

/*
 * Options of an audit follower.
 */
struct AuditFollowerOptions
{
    std::vector<std::string> followEndpoints; // audit feed of every shard, by shard index
    std::vector<std::vector<std::string>>
        serverEndpoints;       // request endpoints of every shard for the gap fill
    std::string storePath;     // journal file of the verified records
    bool secured = true;       // CURVE client with the key pair of the key name
    std::string keyDirectory;  // directory of the key files
    std::string keyName;       // name of the key pair of the auditor
    std::string serverKeyName; // name of the public key of the servers
    uint32_t seed = 0;         // seed of the retry jitter
};

/*
 * Audit option type, the options that every program with an audit follower shares.
 */
enum class AuditOptionType : uint8_t {
    UNKNOWN = 0,    // unknown option
    FOLLOW = 1,     // audit feeds of the shards as ENDPOINT
    SERVER = 2,     // endpoints of the shards as ENDPOINT
    SHARDS = 3,     // number of shards to follow
    STORE = 4,      // journal of the verified audit records
    KEYS = 5,       // directory of the key files
    NAME = 6,       // name of the key pair of the auditor
    SERVER_KEY = 7, // name of the public key of the servers
    INSECURE = 8,   // lab mode without CURVE
    SEED = 9,       // seed of the retry jitter
};

/*
 * Audit option type to string.
 */
std::string_view fromAuditOptionType(AuditOptionType auditOptionType);

/*
 * String to audit option type.
 */
AuditOptionType toAuditOptionType(std::string_view auditOptionType);

/*
 * Add the options of an audit follower to the option table, with the default path of its store.
 */
void addAuditOptions(CommandLine::CommandLine &commandLine, std::string_view defaultStorePath);

/*
 * Get the options of an audit follower from a parsed command line, false with the reason for a refusal.
 * The feeds and the request endpoints come from the port table of the shards when the options leave them out.
 */
[[nodiscard]] bool getAuditFollowerOptions(const CommandLine::CommandLine &commandLine,
                                           AuditFollowerOptions &auditFollowerOptions,
                                           std::string &reason);

class AuditFollower final : public GenericWorker::GenericWorker,
                            public SubscriberHandler::SubscriberHandler
{
public:
    /*
     * Auditor that follows the audit feeds of the shards and keeps every record in one journal (added in L066).
     * Every record is verified against the chain of its shard before it is stored, so each chain is in order.
     * A record after a gap waits while an audit range request fills the gap from the outbox of the shard.
     * An audit head newer than the chain also starts a range request, so a lost tail is caught.
     * At the start the store is read and verified, the chains resume at their heads and catch up by range requests.
     * A broken chain is reported and stops the following of that shard; it is never stored.
     * A store that fails to write is opened again once a head period passed, the records meanwhile come by range.
     */
    explicit AuditFollower(Context::Context &context,
                           const Clock::Clock &clock,
                           const AuditFollowerOptions &auditFollowerOptions);
    ~AuditFollower() final;

    // delete copy constructor and copy assignment operator
    AuditFollower(const AuditFollower &) = delete;
    AuditFollower &operator=(const AuditFollower &) = delete;

    // delete move constructor and move assignment operator
    AuditFollower(AuditFollower &&) = delete;
    AuditFollower &operator=(AuditFollower &&) = delete;

public:
    /*
     * Listen for a publication of an audit feed: a sealed record or an audit head.
     */
    void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope) final;

    /*
     * Listen for a gap in the publications of a feed.
     */
    void onReceivedGap(const std::string &topic, uint64_t firstMissing, uint64_t lastMissing) final;

public:
    /*
     * Get the sequence of the newest stored record of a shard.
     */
    [[nodiscard]] uint64_t getHeadSequence(size_t shardIndex) const;

    /*
     * Get the number of stored records of every shard together.
     */
    [[nodiscard]] uint64_t getStoredCount() const;

    /*
     * Get the number of records that came through range requests.
     */
    [[nodiscard]] uint64_t getFilledCount() const;

    /*
     * Get the number of shards whose chain broke.
     */
    [[nodiscard]] uint64_t getBrokenCount() const;

protected:
    /*
     * Read and verify the store, then open the subscribers and the request clients in the thread of the worker.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the sockets and the store.
     */
    void closeSockets() final;

    /*
     * Listen for a message of a subscriber or of a request client.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Maintain the follower: retries of the range requests and the reopening of a store that failed.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Verify a record against the chain of its shard, store it when it is the next one and get the verdict.
     */
    [[nodiscard]] AuditChain::ChainStatusType acceptRecord(
        size_t shardIndex, const LedgerMessages::AuditRecord &auditRecord, bool fromRange);

    /*
     * Handle a record of the feed or of a range response, a record after a gap waits.
     */
    void handleRecord(size_t shardIndex,
                      const LedgerMessages::AuditRecord &auditRecord,
                      bool fromRange);

    /*
     * Store the waiting records that follow the head of a shard.
     */
    void drainWaitingRecords(size_t shardIndex);

    /*
     * Stop following a shard whose chain broke.
     */
    void breakChain(size_t shardIndex, const std::string &reason);

    /*
     * Send the range request of a shard that needs one when none is in flight.
     */
    void requestRange(size_t shardIndex);

    /*
     * Handle the responses and the retry reports of the range client of a shard.
     */
    void collectRangeResults(size_t shardIndex);

private:
    const AuditFollowerOptions auditFollowerOptions;            // options of the follower
    std::unique_ptr<MessageJournal::MessageJournal> auditStore; // journal of the verified records
    std::vector<std::unique_ptr<AuditChain::AuditChain>> auditChains; // chain of every shard
    std::vector<std::unique_ptr<Subscriber::Subscriber>> subscribers; // subscriber of every feed
    std::vector<std::unique_ptr<ResponseCollector::ResponseCollector>>
        rangeCollectors; // handler of every range client
    std::vector<std::unique_ptr<RequestClient::RequestClient>>
        rangeClients; // range request client of every shard
    std::vector<std::map<uint64_t, LedgerMessages::AuditRecord>>
        waitingRecords;                               // records after a gap by sequence
    std::vector<size_t> socketShardIndexes;           // shard of every reactor socket index
    std::vector<bool> rangeSockets;                   // reactor socket index is a range client
    std::vector<bool> brokenShards;                   // chain of the shard broke
    std::vector<bool> rangeWanted;                    // shard needs a range request
    std::vector<bool> rangePending;                   // range request of the shard is in flight
    bool storeFailed;                                 // last write of the store failed
    std::chrono::milliseconds storeFailedTime;        // steady time of the last failed store write
    std::vector<std::atomic<uint64_t>> headSequences; // head of every shard for other threads
    std::atomic<uint64_t> storedCount;                // stored records
    std::atomic<uint64_t> filledCount;                // records of range responses
    std::atomic<uint64_t> brokenCount;                // shards with a broken chain
};

} // namespace netcom::AuditFollower

#endif // NETCOM_AUDIT_FOLLOWER_H
