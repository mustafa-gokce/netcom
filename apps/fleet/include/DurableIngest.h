#ifndef NETCOM_DURABLE_INGEST_H
#define NETCOM_DURABLE_INGEST_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/TopicAccessTable.h"

namespace netcom::DurableIngest {

/*
 * Counters of the durable ingest, readable from another thread.
 */
struct DurableStatistics
{
    uint64_t receivedCount = 0; // batches received from the devices
    uint64_t sentCount = 0;     // batches sent to the recorders
    uint64_t blockedCount
        = 0; // times that no recorder could take a batch and the ingest stopped reading
    uint64_t forgedCount = 0;    // batches dropped by the publish ACL
    uint64_t malformedCount = 0; // messages that are not a device frame and an envelope
};

/*
 * Get the options of a socket of the durable path or of the alerter feed from the options of its program.
 * Both paths block instead of dropping, so their connections must outlive a reader that stalls.
 * ZMTP heartbeats would drop such a connection with the messages in its buffers, so TCP keepalive finds a lost host.
 * libzmq 4.3.5 can also abort the reader when it reads on after its own heartbeat timeout.
 */
[[nodiscard]] SocketOptions::SocketOptions getDurableSocketOptions(
    const SocketOptions::SocketOptions &socketOptions);

class DurableIngest final : public GenericWorker::GenericWorker
{
public:
    /*
     * The durable path of the proxy: devices PUSH batches to its PULL, recorders PULL them from its PUSH.
     * It blocks instead of dropping: while a batch waits for a recorder it stops reading the PULL.
     * So the queues fill up to the devices and their sends are refused, which their retry policy reports.
     * The PUSH has immediate on, so no batch is queued to a recorder that is not connected.
     * A message is the device name frame and the envelope frame.
     * With a topic access table, a batch whose device lies outside the prefixes of its ZAP User-Id is dropped.
     * The loop polls the PULL only while no batch waits and the PUSH only for writing, the reactor cannot do that.
     */
    explicit DurableIngest(Context::Context &context,
                           const Clock::Clock &clock,
                           std::string_view name,
                           const std::string &inputEndpoint,
                           const std::string &outputEndpoint,
                           const SocketOptions::SocketOptions &inputSocketOptions,
                           const SocketOptions::SocketOptions &outputSocketOptions);
    ~DurableIngest() final;

    // delete copy constructor and copy assignment operator
    DurableIngest(const DurableIngest &) = delete;
    DurableIngest &operator=(const DurableIngest &) = delete;

    // delete move constructor and move assignment operator
    DurableIngest(DurableIngest &&) = delete;
    DurableIngest &operator=(DurableIngest &&) = delete;

public:
    /*
     * Stop the loop of the ingest through its flag and join the thread.
     */
    void stop() final;

    /*
     * Replace the topic access table from another thread, the loop takes it before its next poll.
     */
    void setTopicAccessTable(
        const std::shared_ptr<const TopicAccessTable::TopicAccessTable> &changedTopicAccessTable);

    /*
     * Get a copy of the counters, read under a lock.
     */
    [[nodiscard]] DurableStatistics getDurableStatistics() const;

    /*
     * Get whether a batch waits for a recorder.
     */
    [[nodiscard]] bool getBlocked() const;

    /*
     * Get the bound endpoint of the PULL.
     */
    [[nodiscard]] std::string getInputEndpoint() const;

    /*
     * Get the bound endpoint of the PUSH.
     */
    [[nodiscard]] std::string getOutputEndpoint() const;

protected:
    /*
     * Open and bind the PULL and the PUSH in the thread of the ingest.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the sockets.
     */
    void closeSockets() final;

    /*
     * Poll the PULL while no batch waits and the PUSH while one waits, until the stop flag is set.
     */
    void runLoop(Reactor::Reactor &reactor) final;

    /*
     * The loop reads its sockets itself, the reactor hands it nothing.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Take a new topic access table.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Receive the waiting batches of the devices and send each one on, until no recorder takes one.
     */
    void receiveBatches();

    /*
     * Send the waiting batch to a recorder, get whether one took it.
     */
    [[nodiscard]] bool sendPendingBatch();

    /*
     * Check that a message is a device frame and an envelope that the ACL of its User-Id allows, count a refusal.
     */
    [[nodiscard]] bool checkBatch(const std::vector<zmq::message_t> &frames);

    /*
     * Copy the counters of the thread into the counters that the getter reads, under one lock.
     */
    void publishStatistics();

private:
    const std::string inputEndpoint;                        // endpoint of the PULL
    const std::string outputEndpoint;                       // endpoint of the PUSH
    const SocketOptions::SocketOptions inputSocketOptions;  // options of the PULL
    const SocketOptions::SocketOptions outputSocketOptions; // options of the PUSH
    Socket::Socket inputSocket;                             // PULL of the devices
    Socket::Socket outputSocket;                            // PUSH of the recorders
    std::vector<zmq::message_t> pendingFrames;              // batch that waits for a recorder
    bool pending;                                           // a batch waits
    std::atomic<bool> stopRequested;                        // stop flag of the loop
    std::shared_ptr<const TopicAccessTable::TopicAccessTable>
        topicAccessTable; // table of the ACL in the thread of the ingest, null for none
    DurableStatistics threadStatistics; // counters of the thread of the ingest
    bool threadStatisticsChanged;       // counters changed since they were published
    mutable std::mutex statisticsMutex; // lock of the counters, the endpoints and the next table
    std::shared_ptr<const TopicAccessTable::TopicAccessTable>
        nextTopicAccessTable;            // table handed over by another thread
    bool nextTopicAccessTableSet;        // another thread handed over a table
    DurableStatistics durableStatistics; // counters
    std::atomic<bool> blocked;           // a batch waits for a recorder
    std::string boundInputEndpoint;      // bound endpoint of the PULL
    std::string boundOutputEndpoint;     // bound endpoint of the PUSH
};

} // namespace netcom::DurableIngest

#endif // NETCOM_DURABLE_INGEST_H
