#ifndef NETCOM_LAST_VALUE_CACHE_H
#define NETCOM_LAST_VALUE_CACHE_H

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

namespace netcom::LastValueCache {

/*
 * Newest publication of a topic in the cache.
 */
struct CachedPublication
{
    std::vector<uint8_t> envelopeBytes; // envelope frame of the newest publication
    std::chrono::milliseconds updateTime
        = std::chrono::milliseconds::zero(); // steady time of the newest publication
};

class LastValueCache final : public GenericWorker::GenericWorker
{
public:
    /*
     * Last value cache on the stable API in a thread of its own (added in L086).
     * It connects an XSUB to the publisher upstream and binds an XPUB for the subscribers downstream.
     * The XPUB runs with XPUB_VERBOSE and XPUB_MANUAL, the draft XPUB_MANUAL_LAST_VALUE is not used.
     * A new subscription gets the newest publication of every matching topic before it goes upstream.
     * On the stable path every subscriber of the topic gets it again and its sequence tracker drops it.
     * The XSUB subscribes to every topic, so the cache holds the newest publication before a subscriber came.
     * A subscription is no authorisation, every peer of the downstream endpoint gets what matches its prefix.
     * The cache keeps the newest envelope of every topic of the two-frame form.
     * It forwards a publication of the single frame form without caching it.
     * It holds at most the maximum topic count, a new topic then replaces the topic that was updated longest ago.
     * A topic without a publication for the maximum topic age is forgotten, a zero age keeps every topic.
     * A maximum topic count of zero becomes one.
     */
    explicit LastValueCache(Context::Context &context,
                            const Clock::Clock &clock,
                            std::string_view name,
                            const std::string &upstreamEndpoint,
                            const std::string &downstreamEndpoint,
                            size_t maximumTopicCount,
                            std::chrono::milliseconds maximumTopicAge);
    ~LastValueCache() final;

    // delete copy constructor and copy assignment operator
    LastValueCache(const LastValueCache &) = delete;
    LastValueCache &operator=(const LastValueCache &) = delete;

    // delete move constructor and move assignment operator
    LastValueCache(LastValueCache &&) = delete;
    LastValueCache &operator=(LastValueCache &&) = delete;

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
     * Get the number of cached publications sent to new subscriptions.
     */
    [[nodiscard]] uint64_t getReplayCount() const;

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
     * Maintain the topic ages, a topic without a publication for the maximum topic age is forgotten.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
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
    std::map<std::string, CachedPublication> lastPublications; // newest publication of every topic
    std::set<std::pair<std::chrono::milliseconds, std::string>>
        updateOrder;                     // topics by the time of their newest publication
    size_t upstreamIndex;                // reactor index of the upstream
    size_t downstreamIndex;              // reactor index of the downstream
    mutable std::mutex endpointMutex;    // lock of the endpoint and the count
    std::string boundDownstreamEndpoint; // bound downstream endpoint
    size_t topicCount;                   // cached topics
    std::atomic<uint64_t> replayCount;   // cached publications sent
    std::atomic<uint64_t> evictedCount;  // topics replaced at the maximum topic count
    std::atomic<uint64_t> expiredCount;  // topics forgotten after the maximum topic age
};

} // namespace netcom::LastValueCache

#endif // NETCOM_LAST_VALUE_CACHE_H
