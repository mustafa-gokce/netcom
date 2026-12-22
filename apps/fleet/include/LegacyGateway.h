#ifndef NETCOM_LEGACY_GATEWAY_H
#define NETCOM_LEGACY_GATEWAY_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../core/include/RateLimiter.h"
#include "../../../core/include/RetryPolicy.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/FleetMessages.h"
#include "../include/LegacyFrameDecoder.h"

namespace netcom::LegacyGateway {

/*
 * State of one legacy connection.
 */
struct LegacyConnection
{
    std::unique_ptr<LegacyFrameDecoder::LegacyFrameDecoder> frameDecoder; // reassembly of its frames
    std::unique_ptr<RateLimiter::RateLimiter> rateLimiter; // frames that it may still send
    std::string deviceName; // device of its first sample, the only one that it may send
    std::chrono::milliseconds lastSeenTime
        = std::chrono::milliseconds::zero(); // steady time of its connection or of its last frame
    std::chrono::milliseconds nextBatchTime
        = std::chrono::milliseconds::zero();              // steady time of its next durable batch
    std::vector<FleetMessages::SampleValue> batchSamples; // samples that wait for the next batch
    uint64_t batchSequence = 0;                           // sequence of its last batch
    std::map<std::string, uint64_t> topicSequences; // sequence of the last sample of every topic
};

/*
 * Durable batch that the PUSH refused and that waits for its next attempt.
 */
struct LegacyBatch
{
    std::string deviceName;             // device of the batch
    uint64_t batchSequence = 0;         // batch sequence of the device
    std::vector<uint8_t> envelopeBytes; // envelope of the batch
    uint32_t attemptCount = 0;          // attempts that the PUSH refused
    std::chrono::milliseconds firstAttemptTime
        = std::chrono::milliseconds::zero(); // steady time of the first attempt
    std::chrono::milliseconds nextAttemptTime
        = std::chrono::milliseconds::zero(); // steady time of the next attempt
};

/*
 * Counters of the legacy gateway, readable from another thread.
 */
struct GatewayStatistics
{
    size_t connectionCount = 0;     // open legacy connections
    uint64_t acceptedCount = 0;     // connections accepted
    uint64_t refusedCount = 0;      // connections refused at the maximum connection count
    uint64_t frameCount = 0;        // frames decoded
    uint64_t sampleCount = 0;       // samples published
    uint64_t batchCount = 0;        // batches pushed
    uint64_t givenUpBatchCount = 0; // batches given up after their retries or at a full queue
    uint64_t crcErrorCount = 0;     // frames that failed their CRC32
    uint64_t skippedByteCount = 0;  // bytes skipped to find a frame
    uint64_t abusiveCount = 0; // connections closed for a too large frame, a full buffer or a flood
    uint64_t impostorCount = 0; // connections closed for sending a second device
    uint64_t idleCount = 0;     // connections closed after the idle timeout
    uint64_t invalidCount = 0;  // frames of an unknown type or a sample that is not valid
};

class LegacyGateway final : public GenericWorker::GenericWorker
{
public:
    /*
     * A gateway for legacy TCP devices that do not speak ZMTP, on a STREAM socket.
     * Every connection is a routing id, and a zero-length frame announces a connection and its end.
     * The bytes of a connection are reassembled into legacy frames.
     * Every sample frame becomes a fleet sample on the live path and joins the durable batch of its device.
     * The wall time of a legacy sample is that of its arrival, flagged CLOCK_UNSYNCED: legacy devices have no clock.
     * A connection may send only the device of its first sample.
     * A frame above the maximum size, a full buffer, a flood or a second device closes it, and it is counted.
     * A connection without a frame for the idle timeout is closed, connections beyond the maximum are closed at once.
     * The live PUB and the durable PUSH connect to the proxy, so the gateway publishes like a device.
     * Every topic of a connection counts its own sequence from 1, a reconnected device restarts it.
     * A batch that the PUSH refuses waits for the retry policy in a bounded queue and is reported when given up.
     */
    explicit LegacyGateway(Context::Context &context,
                           const Clock::Clock &clock,
                           std::string_view name,
                           const std::string &legacyEndpoint,
                           const std::string &liveEndpoint,
                           const std::string &durableEndpoint,
                           const SocketOptions::SocketOptions &upstreamSocketOptions);
    ~LegacyGateway() final;

    // delete copy constructor and copy assignment operator
    LegacyGateway(const LegacyGateway &) = delete;
    LegacyGateway &operator=(const LegacyGateway &) = delete;

    // delete move constructor and move assignment operator
    LegacyGateway(LegacyGateway &&) = delete;
    LegacyGateway &operator=(LegacyGateway &&) = delete;

public:
    /*
     * Get a copy of the counters, read under a lock.
     */
    [[nodiscard]] GatewayStatistics getGatewayStatistics() const;

    /*
     * Get the bound endpoint of the STREAM socket.
     */
    [[nodiscard]] std::string getLegacyEndpoint() const;

protected:
    /*
     * Bind the STREAM socket, connect the live PUB and the durable PUSH, in the thread of the gateway.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the sockets.
     */
    void closeSockets() final;

    /*
     * Handle a connection, a disconnection or the bytes of a connection.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Close the idle connections and push the due batches.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Accept a new connection, or close it at once beyond the maximum connection count.
     */
    void acceptConnection(const std::string &routingId, std::chrono::milliseconds currentTime);

    /*
     * Decode the frames of a connection and publish its samples, get false when the connection must be closed.
     */
    [[nodiscard]] bool handleBytes(LegacyConnection &legacyConnection,
                                   const uint8_t *data,
                                   size_t size,
                                   std::chrono::milliseconds currentTime);

    /*
     * Publish the sample of a frame and keep it for the batch, get false for a second device.
     */
    [[nodiscard]] bool handleSample(LegacyConnection &legacyConnection,
                                    const LegacyFrameDecoder::LegacyFrame &legacyFrame,
                                    std::chrono::milliseconds currentTime);

    /*
     * Close a connection from the gateway side with a zero-length frame and forget it.
     */
    void closeConnection(const std::string &routingId);

    /*
     * Forget a connection after its batch is queued, the peer closed it or the gateway did.
     */
    void forgetConnection(const std::string &routingId, std::chrono::milliseconds currentTime);

    /*
     * Build the batch of the samples of a connection and queue it for the PUSH.
     */
    void queueBatch(LegacyConnection &legacyConnection, std::chrono::milliseconds currentTime);

    /*
     * Send the queued batches in their order, a refused batch waits for the retry policy.
     */
    void sendPendingBatches(std::chrono::milliseconds currentTime);

    /*
     * Count a batch as given up and warn with its retry report at most once a second.
     */
    void giveUpBatch(const LegacyBatch &legacyBatch, std::chrono::milliseconds currentTime);

    /*
     * Copy the counters of the thread to the counters that other threads read.
     */
    void publishStatistics();

private:
    const std::string legacyEndpoint;  // endpoint of the STREAM socket
    const std::string liveEndpoint;    // ingest XSUB of the proxy
    const std::string durableEndpoint; // durable PULL of the proxy, empty for none
    const SocketOptions::SocketOptions upstreamSocketOptions;  // options of the PUB and the PUSH
    Socket::Socket streamSocket;                               // STREAM of the legacy devices
    Socket::Socket liveSocket;                                 // PUB of the live path
    Socket::Socket durableSocket;                              // PUSH of the durable path
    size_t streamIndex;                                        // reactor index of the STREAM socket
    std::map<std::string, LegacyConnection> legacyConnections; // connections by routing id
    std::deque<LegacyBatch> pendingBatches;                    // batches that wait for the PUSH
    std::unique_ptr<RetryPolicy::RetryPolicy> retryPolicy;     // backoff of the refused batches
    std::chrono::milliseconds nextWarningTime;                 // steady time of the next warning
    GatewayStatistics threadStatistics;                        // counters of the thread
    mutable std::mutex statisticsMutex;  // lock of the counters and the endpoint
    GatewayStatistics gatewayStatistics; // counters
    std::string boundLegacyEndpoint;     // bound endpoint of the STREAM socket
};

} // namespace netcom::LegacyGateway

#endif // NETCOM_LEGACY_GATEWAY_H
