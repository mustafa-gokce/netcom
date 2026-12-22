#ifndef NETCOM_MANUAL_LAST_VALUE_CACHE_H
#define NETCOM_MANUAL_LAST_VALUE_CACHE_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <zmq.hpp>

#include "../../core/include/Clock.h"
#include "../../transport/include/Context.h"
#include "../../transport/include/GenericWorker.h"
#include "../../transport/include/Reactor.h"
#include "../../transport/include/Socket.h"
#include "../include/LastValueCache.h"

namespace netcom::ManualLastValueCache {

class ManualLastValueCache final : public GenericWorker::GenericWorker
{
public:
    /*
     * Last value cache on the draft API in a thread of its own (added in L126), the twin of LastValueCache.
     * It connects an XSUB to the publisher upstream and binds an XPUB for the subscribers downstream.
     * The XPUB runs with XPUB_MANUAL_LAST_VALUE, so the first replay after a subscription reaches the new subscriber only.
     * The later replays of a wide prefix reach every subscriber of their topic, as on the stable path.
     * NOTE: after the read of a subscription or a cancel, libzmq 4.3.5 sends the next message to its sender only.
     * So the cache turns the option on just before a first replay and off after a read without one.
     * A cancel goes upstream when no subscription of its prefix is left, a cancel of everything never does.
     * The cache keeps, bounds and forgets the topics as LastValueCache does.
     * A maximum topic count of zero becomes one.
     */
    explicit ManualLastValueCache(Context::Context &context,
                                  const Clock::Clock &clock,
                                  std::string_view name,
                                  const std::string &upstreamEndpoint,
                                  const std::string &downstreamEndpoint,
                                  size_t maximumTopicCount,
                                  std::chrono::milliseconds maximumTopicAge);
    ~ManualLastValueCache() final;

    // delete copy constructor and copy assignment operator
    ManualLastValueCache(const ManualLastValueCache &) = delete;
    ManualLastValueCache &operator=(const ManualLastValueCache &) = delete;

    // delete move constructor and move assignment operator
    ManualLastValueCache(ManualLastValueCache &&) = delete;
    ManualLastValueCache &operator=(ManualLastValueCache &&) = delete;

public:
    /*
     * Get the bound downstream endpoint with the port of the system, empty before the start.
     */
    [[nodiscard]] std::string getDownstreamEndpoint() const;

    /*
     * Get the number of cached topics.
     */
    [[nodiscard]] size_t getTopicCount() const;

    /*
     * Get the number of distinct prefixes of the subscribers, ZMQ_TOPICS_COUNT of the XPUB at the last maintenance.
     * NOTE: libzmq 4.3.5 does not lower it when a subscriber disconnects without a cancel, so it can drift upward.
     */
    [[nodiscard]] size_t getSubscribedTopicCount() const;

    /*
     * Get the number of cached publications sent to new subscriptions.
     */
    [[nodiscard]] uint64_t getReplayCount() const;

    /*
     * Get the number of first replays that reached the new subscriber only.
     */
    [[nodiscard]] uint64_t getExclusiveReplayCount() const;

    /*
     * Get the number of topics that a new topic replaced at the maximum topic count.
     */
    [[nodiscard]] uint64_t getEvictedCount() const;

    /*
     * Get the number of topics forgotten after the maximum topic age.
     */
    [[nodiscard]] uint64_t getExpiredCount() const;

    /*
     * Get the maximum topic count.
     */
    [[nodiscard]] size_t getMaximumTopicCount() const;

    /*
     * Get the maximum topic age, zero for none.
     */
    [[nodiscard]] std::chrono::milliseconds getMaximumTopicAge() const;

protected:
    /*
     * Open the XSUB and the XPUB in the thread of the cache.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the sockets in the thread of the cache.
     */
    void closeSockets() final;

    /*
     * Cache and forward a publication of the upstream or replay and forward a subscription of the downstream.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Maintain the topic ages and read the subscribed topic count of the XPUB.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Turn the last value mode of the XPUB on or off, off keeps the manual subscriptions.
     * Get false when libzmq refuses an option.
     */
    [[nodiscard]] bool setLastValueMode(bool lastValueMode);

    /*
     * Send the newest envelope of every cached topic that starts with the prefix.
     * Get the number of sent replays.
     */
    [[nodiscard]] uint64_t replayTopics(const std::string &prefix);

    /*
     * Keep the newest envelope of a topic and replace the topic updated longest ago at the maximum topic count.
     */
    void cachePublication(const std::string &topic,
                          const uint8_t *envelopeData,
                          size_t envelopeSize,
                          std::chrono::milliseconds currentTime);

    /*
     * Forget a topic and its place in the update order.
     */
    void removeTopic(const std::string &topic);

    /*
     * Set the number of cached topics that the getter reads from another thread.
     */
    void setTopicCount(size_t topicCount);

private:
    const std::string upstreamEndpoint;              // endpoint of the publisher
    const std::string downstreamEndpoint;            // endpoint of the subscribers
    const size_t maximumTopicCount;                  // most topics in the cache
    const std::chrono::milliseconds maximumTopicAge; // age that forgets a topic, zero for none
    Socket::Socket upstreamSocket;                   // XSUB socket to the publisher
    Socket::Socket downstreamSocket;                 // XPUB socket of the subscribers
    std::map<std::string, LastValueCache::CachedPublication>
        lastPublications; // newest publication of every topic
    std::set<std::pair<std::chrono::milliseconds, std::string>>
        updateOrder;                  // topics by the time of their newest publication
    size_t upstreamIndex;             // reactor index of the upstream
    size_t downstreamIndex;           // reactor index of the downstream
    bool lastValueMode;               // the XPUB sends the next message to the last subscriber only
    mutable std::mutex endpointMutex; // lock of the endpoint and the count
    std::string boundDownstreamEndpoint;        // bound downstream endpoint
    size_t topicCount;                          // cached topics
    std::atomic<size_t> subscribedTopicCount;   // distinct prefixes of the subscribers
    std::atomic<uint64_t> replayCount;          // cached publications sent
    std::atomic<uint64_t> exclusiveReplayCount; // first replays for the new subscriber only
    std::atomic<uint64_t> evictedCount;         // topics replaced at the maximum topic count
    std::atomic<uint64_t> expiredCount;         // topics forgotten after the maximum topic age
};

} // namespace netcom::ManualLastValueCache

#endif // NETCOM_MANUAL_LAST_VALUE_CACHE_H
