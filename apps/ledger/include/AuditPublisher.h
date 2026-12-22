#ifndef NETCOM_AUDIT_PUBLISHER_H
#define NETCOM_AUDIT_PUBLISHER_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../patterns/include/Publisher.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/LedgerDatabase.h"

namespace netcom::AuditPublisher {

class AuditPublisher final : public GenericWorker::GenericWorker
{
public:
    /*
     * Polling publisher of the transactional outbox of a shard (added in L066).
     * Its thread reads the outbox through a connection of its own and publishes the new records in sequence order.
     * The topic of a shard is "audit/<shard>", and the audit head goes out every head period for a lost tail.
     * It starts at the head of the outbox; older records reach a follower through audit range requests.
     * A record is published after its transaction committed, never before, and never twice in one run.
     */
    explicit AuditPublisher(Context::Context &context,
                            const Clock::Clock &clock,
                            const std::string &databasePath,
                            const std::string &shardName,
                            const std::string &endpoint,
                            const SocketOptions::SocketOptions &socketOptions);
    ~AuditPublisher() final;

    // delete copy constructor and copy assignment operator
    AuditPublisher(const AuditPublisher &) = delete;
    AuditPublisher &operator=(const AuditPublisher &) = delete;

    // delete move constructor and move assignment operator
    AuditPublisher(AuditPublisher &&) = delete;
    AuditPublisher &operator=(AuditPublisher &&) = delete;

public:
    /*
     * Get the bound endpoint of the feed, empty before the start.
     */
    [[nodiscard]] std::string getEndpoint() const;

    /*
     * Get the sequence of the newest published record.
     */
    [[nodiscard]] uint64_t getPublishedSequence() const;

    /*
     * Get the number of published records.
     */
    [[nodiscard]] uint64_t getPublishedCount() const;

protected:
    /*
     * Open the database connection and bind the publisher in the thread of the worker.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the publisher and the database connection.
     */
    void closeSockets() final;

    /*
     * Listen for the subscriptions that reach the publisher.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Maintain the publisher: publish the new records of the outbox and the head when its period passed.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    const std::string databasePath;                   // database file of the shard
    const std::string shardName;                      // shard of the feed
    const std::string endpoint;                       // endpoint of the feed
    const SocketOptions::SocketOptions socketOptions; // options of the publisher socket
    std::unique_ptr<LedgerDatabase::LedgerDatabase> ledgerDatabase; // read connection of the thread
    std::unique_ptr<Publisher::Publisher> publisher;                // publisher of the thread
    mutable std::mutex endpointMutex;                               // lock of the bound endpoint
    std::string boundEndpoint;                                      // bound endpoint of the feed
    std::atomic<uint64_t> publishedSequence; // sequence of the newest published record
    std::atomic<uint64_t> publishedCount;    // published records
    std::chrono::milliseconds lastPollTime;  // steady time of the last outbox poll
    std::chrono::milliseconds lastHeadTime;  // steady time of the last head publication
    std::vector<uint8_t> publishedHash;      // hash of the newest published record
    size_t publisherIndex;                   // reactor index of the publisher socket
    bool pollFailed;                         // last outbox read failed
};

} // namespace netcom::AuditPublisher

#endif // NETCOM_AUDIT_PUBLISHER_H
