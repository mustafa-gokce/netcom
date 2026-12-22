#ifndef NETCOM_AUDIT_FORWARDER_H
#define NETCOM_AUDIT_FORWARDER_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../core/include/RetryPolicy.h"
#include "../../../message/include/MessageJournal.h"
#include "../../../message/include/MessageStreamReader.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../include/FluentForward.h"

namespace netcom::AuditForwarder {

constexpr size_t CHECKPOINT_FIELD_COUNT
    = 2; // shard name and acknowledged sequence of a checkpoint record

/*
 * Options of an audit forwarder.
 */
struct AuditForwarderOptions
{
    std::string storePath;       // journal of the verified records that the audit follower writes
    std::string checkpointPath;  // journal of the acknowledged sequences of every shard
    std::string fluentdEndpoint; // endpoint of Fluentd or Fluent Bit over TCP
    std::string tag;             // tag of the records in Fluentd
    FluentForward::ForwardModeType forwardModeType
        = FluentForward::ForwardModeType::PACKED_FORWARD; // message form of the chunks
    size_t batchCount = 0;                                // most records of one chunk
    std::chrono::milliseconds ackTimeout
        = std::chrono::milliseconds::zero(); // wait for an ack before a resend in milliseconds
    uint32_t seed = 0;                       // seed of the resend jitter
};

/*
 * Read the acknowledged sequence of every shard from a checkpoint journal, the highest one of each shard counts.
 * Get false when the file exists and can not be read, a missing file gives no sequences.
 */
[[nodiscard]] bool readCheckpoint(const std::string &path,
                                  std::map<std::string, uint64_t> &acknowledgedSequences);

class AuditForwarder final : public GenericWorker::GenericWorker
{
public:
    /*
     * Shipper of the verified audit records to Fluentd over the Forward protocol, at least once and in order per shard.
     * It reads the records of the store as the audit follower appends them, so only verified records leave.
     * One chunk is in flight: it is resent with the same chunk id until its ack arrives, the next one waits.
     * A resend follows an ack timeout after a jittered delay, an exhausted policy is reported and starts again.
     * A connection that ends or comes back sends the chunk again, a receiver drops a second copy by its sequence.
     * An ack appends the highest sequence of every shard of the chunk to the checkpoint and flushes it.
     * After a restart the records up to the acknowledged sequences are skipped, the rest is shipped again.
     */
    explicit AuditForwarder(Context::Context &context,
                            const Clock::Clock &clock,
                            const AuditForwarderOptions &auditForwarderOptions);
    ~AuditForwarder() final;

    // delete copy constructor and copy assignment operator
    AuditForwarder(const AuditForwarder &) = delete;
    AuditForwarder &operator=(const AuditForwarder &) = delete;

    // delete move constructor and move assignment operator
    AuditForwarder(AuditForwarder &&) = delete;
    AuditForwarder &operator=(AuditForwarder &&) = delete;

public:
    /*
     * Get the number of records read from the store and not skipped as acknowledged.
     */
    [[nodiscard]] uint64_t getReadCount() const;

    /*
     * Get the number of chunks sent for the first time.
     */
    [[nodiscard]] uint64_t getSentCount() const;

    /*
     * Get the number of chunks sent again.
     */
    [[nodiscard]] uint64_t getResentCount() const;

    /*
     * Get the number of records whose chunk was acknowledged.
     */
    [[nodiscard]] uint64_t getAcknowledgedCount() const;

    /*
     * Get the number of times a chunk exhausted its retry policy.
     */
    [[nodiscard]] uint64_t getExhaustedCount() const;

    /*
     * Get whether a TCP connection to Fluentd is open.
     */
    [[nodiscard]] bool getConnected() const;

protected:
    /*
     * Read the checkpoint, open it for appending and connect the STREAM socket in the thread of the worker.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the socket, the store and the checkpoint.
     */
    void closeSockets() final;

    /*
     * Listen for a connection, its end or the bytes of an ack on the STREAM socket.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Read the new records of the store, form the next chunk and resend the chunk whose ack is late.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Read the bytes that the store gained since the last read and queue its new records.
     */
    void readStore();

    /*
     * Form the next chunk from the queued records when no chunk is in flight.
     */
    void formChunk();

    /*
     * Send the chunk in flight over the open connection and plan its resend.
     */
    void sendChunk(std::chrono::milliseconds currentTime);

    /*
     * Handle the ack bytes of the connection, an ack of the chunk in flight completes it.
     */
    void handleAckBytes(const uint8_t *data, size_t size, std::chrono::milliseconds currentTime);

    /*
     * Complete the chunk in flight: checkpoint its sequences and free it for the next one.
     */
    void completeChunk();

    /*
     * Close the connection after bytes that are no ack and connect again.
     */
    void closeConnection();

private:
    const AuditForwarderOptions auditForwarderOptions;          // options of the forwarder
    Socket::Socket streamSocket;                                // STREAM socket to Fluentd
    RetryPolicy::RetryPolicy retryPolicy;                       // delays of the resends
    std::unique_ptr<MessageJournal::MessageJournal> checkpoint; // journal of the acknowledged sequences
    std::ifstream storeStream;                            // store of the follower, read as it grows
    MessageStreamReader::MessageStreamReader storeReader; // records of the store bytes
    std::map<std::string, uint64_t> acknowledgedSequences; // acknowledged sequence of every shard
    std::map<std::string, uint64_t> queuedSequences;       // newest queued sequence of every shard
    std::deque<FluentForward::AuditEvent> queuedEvents;    // records that wait for a chunk
    std::vector<FluentForward::AuditEvent> chunkEvents;    // records of the chunk in flight
    std::string chunkId;                                   // id of the chunk in flight
    std::vector<uint8_t> chunkBytes;                       // bytes of the chunk in flight
    uint32_t chunkAttempt;                    // attempts of the chunk since its policy started
    uint32_t chunkSendCount;                  // sends of the chunk in flight
    std::chrono::milliseconds chunkFirstTime; // steady time of the first attempt of the policy
    std::chrono::milliseconds chunkDeadline;  // steady time of the next send or of the ack timeout
    bool chunkDue;                  // chunk is sent at its deadline, else its ack is due then
    bool chunkRefused;              // shipping rests at records that can not form a chunk
    std::string routingId;          // routing id of the open connection
    std::vector<uint8_t> ackBuffer; // ack bytes that wait for their end
    std::chrono::milliseconds lastTailTime;  // steady time of the last store read
    std::atomic<uint64_t> readCount;         // records read from the store
    std::atomic<uint64_t> sentCount;         // chunks sent for the first time
    std::atomic<uint64_t> resentCount;       // chunks sent again
    std::atomic<uint64_t> acknowledgedCount; // records of acknowledged chunks
    std::atomic<uint64_t> exhaustedCount;    // exhausted retry policies
    std::atomic<bool> connected;             // a connection is open
};

} // namespace netcom::AuditForwarder

#endif // NETCOM_AUDIT_FORWARDER_H
