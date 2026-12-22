#ifndef NETCOM_INGEST_PROXY_H
#define NETCOM_INGEST_PROXY_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../core/include/RetryPolicy.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/FleetSettings.h"
#include "../include/TopicAccessTable.h"

namespace netcom::IngestProxy {

/*
 * Get whether a frame starts like a netcom envelope, read without decoding it and without an allocation.
 * The frame must open with an array of at least the envelope fields and a version of the protocol or newer.
 * The consumers decode the whole envelope with their limits, the proxy refuses only what can never be one.
 */
[[nodiscard]] bool getEnvelopeHeaderValid(const zmq::message_t &frame);

/*
 * Endpoints and security of the ingest proxy.
 */
struct IngestProxyConfiguration
{
    std::string ingestEndpoint;   // XSUB that the devices publish to
    std::string publicEndpoint;   // XPUB of the dashboards, the cache and the analytics
    std::string alerterEndpoint;  // lossless XPUB of the alerter, empty for none
    std::string upstreamEndpoint; // XSUB of a central proxy that an XPUB connects to, empty for none
    size_t prefixDepth = FleetSettings::DEFAULT_PREFIX_DEPTH; // topic levels of a counted prefix
    SocketOptions::SocketOptions ingestSocketOptions; // CURVE server and ZAP domain of the devices
    SocketOptions::SocketOptions publicSocketOptions; // CURVE server and ZAP domain of the consumers
    SocketOptions::SocketOptions alerterSocketOptions; // CURVE server and ZAP domain of the alerter
};

/*
 * Counters of one topic prefix.
 */
struct PrefixCounter
{
    uint64_t messageCount = 0; // messages of the prefix
    uint64_t byteCount = 0;    // bytes of the messages of the prefix, every frame counted
};

/*
 * Counters of the ingest proxy, readable from another thread.
 */
struct IngestStatistics
{
    uint64_t ingestCount = 0;              // messages received from the devices
    uint64_t ingestByteCount = 0;          // bytes received from the devices
    uint64_t forwardedCount = 0;           // messages sent to the public XPUB
    uint64_t alerterSentCount = 0;         // messages sent to the alerter XPUB
    uint64_t alerterPendingCount = 0;      // messages that wait for the alerter XPUB
    uint64_t alerterDroppedCount = 0;      // messages dropped because the alerter queue was full
    uint64_t upstreamSentCount = 0;        // messages sent to the central proxy
    uint64_t subscriptionCount = 0;        // subscribe messages that reached the proxy
    uint64_t unsubscriptionCount = 0;      // unsubscribe messages that reached the proxy
    uint64_t forgedCount = 0;              // publishes dropped by the publish ACL
    uint64_t refusedSubscriptionCount = 0; // subscriptions refused by the subscribe ACL
    uint64_t malformedCount = 0;           // messages that are not a topic and an envelope
    size_t prefixCount = 0;                // counted prefixes
    uint64_t otherPrefixCount = 0;         // messages of prefixes beyond the counted ones
};

class IngestProxy final : public GenericWorker::GenericWorker
{
public:
    /*
     * The ingest tier written by hand on the reactor: devices publish to an XSUB, consumers subscribe to XPUBs.
     * Subscriptions flow upstream from every XPUB to the XSUB.
     * The proxy counts them per prefix over all of its XPUBs and forwards a subscribe on the first one.
     * It forwards an unsubscribe on the last one, so one consumer leaving never cancels the prefix of another.
     * Every publication is counted per topic prefix of the prefix depth, up to the maximum prefix counter count.
     * The public XPUB drops at its high water mark, the subscribers see the gaps in their sequences.
     * The alerter XPUB is lossless: XPUB_NODROP refuses at its high water mark.
     * The proxy keeps the refused messages in a bounded queue and sends them when the socket can take them.
     * A full queue drops and counts.
     * With a topic access table, a publish outside the prefixes of its ZAP User-Id is dropped and counted.
     * Then the public XPUB runs with XPUB_MANUAL as well.
     * A subscription outside the prefixes of its User-Id is neither applied nor forwarded, and counted.
     * ZAP decides only at the handshake, so a new table that withdraws an applied subscription reopens the public XPUB.
     * Then every consumer connects, passes ZAP and subscribes again under the new table.
     * The upstream XPUB connects to the XSUB of a central proxy and forwards every publication there.
     * With CURVE ingest options it is a CURVE client with the same key pair, every proxy of a tree shares it.
     */
    explicit IngestProxy(Context::Context &context,
                         const Clock::Clock &clock,
                         std::string_view name,
                         const IngestProxyConfiguration &ingestProxyConfiguration);
    ~IngestProxy() final;

    // delete copy constructor and copy assignment operator
    IngestProxy(const IngestProxy &) = delete;
    IngestProxy &operator=(const IngestProxy &) = delete;

    // delete move constructor and move assignment operator
    IngestProxy(IngestProxy &&) = delete;
    IngestProxy &operator=(IngestProxy &&) = delete;

public:
    /*
     * Replace the topic access table from another thread, the proxy takes it at its next maintain.
     * A null table turns the ACLs off; the ACL mode of the public XPUB is chosen at start from the table then.
     */
    void setTopicAccessTable(
        const std::shared_ptr<const TopicAccessTable::TopicAccessTable> &changedTopicAccessTable);

    /*
     * Get a copy of the counters, read under a lock.
     */
    [[nodiscard]] IngestStatistics getIngestStatistics() const;

    /*
     * Get a copy of the counters of every prefix, read under a lock.
     */
    [[nodiscard]] std::map<std::string, PrefixCounter> getPrefixCounters() const;

    /*
     * Get the bound endpoint of the ingest XSUB.
     */
    [[nodiscard]] std::string getIngestEndpoint() const;

    /*
     * Get the bound endpoint of the public XPUB.
     */
    [[nodiscard]] std::string getPublicEndpoint() const;

    /*
     * Get the bound endpoint of the alerter XPUB, empty without one.
     */
    [[nodiscard]] std::string getAlerterEndpoint() const;

protected:
    /*
     * Open and bind the XSUB and the XPUBs, connect the upstream XPUB, in the thread of the proxy.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the sockets.
     */
    void closeSockets() final;

    /*
     * Forward a publication of the XSUB, or a subscription of an XPUB.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Send the pending alerter messages, take a new topic access table and publish the counters.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Check, count and forward a publication of a device.
     */
    void onReceivedPublication(std::vector<zmq::message_t> &frames);

    /*
     * Check, count and forward a subscription message of an XPUB.
     */
    void onReceivedSubscription(size_t socketIndex, std::vector<zmq::message_t> &frames);

    /*
     * Check a subscription message of the manual public XPUB against the subscribe ACL of its User-Id.
     */
    void onReceivedManualSubscription(bool subscribed,
                                      const std::string &prefix,
                                      const std::string &userId);

    /*
     * Forget one refused or applied subscription of a prefix of the manual public XPUB.
     * An unsubscription without a User-Id comes from a peer that left, it takes a refused one first.
     */
    void removeManualSubscription(const std::string &prefix,
                                  const std::string &userId,
                                  bool allowed);

    /*
     * Count a prefix that an XPUB holds now and forward the subscribe when it is the first XPUB.
     */
    void holdPrefix(std::set<std::string> &heldPrefixes, const std::string &prefix);

    /*
     * Forget a prefix that an XPUB no longer holds and forward the unsubscribe when it was the last XPUB.
     */
    void releasePrefix(std::set<std::string> &heldPrefixes, const std::string &prefix);

    /*
     * Send a subscribe or an unsubscribe of a prefix to the devices through the XSUB.
     */
    void sendSubscription(bool subscribed, const std::string &prefix);

    /*
     * Send a copy of a publication to the alerter XPUB, or queue it behind the pending messages.
     */
    void sendToAlerter(std::vector<zmq::message_t> &frames);

    /*
     * Send the pending alerter messages while the alerter XPUB takes them.
     */
    void sendPendingAlerterMessages();

    /*
     * Count the messages and the bytes of a publication under its topic prefix.
     */
    void countPublication(std::string_view topic, uint64_t byteCount);

    /*
     * Take a new topic access table and revoke the subscriptions that it no longer allows.
     */
    void takeTopicAccessTable(
        const std::shared_ptr<const TopicAccessTable::TopicAccessTable> &newTopicAccessTable);

    /*
     * Close the public XPUB and bind it again, so that every consumer connects and subscribes anew.
     * A bind that fails while the system still frees the port is retried with a backoff.
     */
    void reopenPublicSocket(std::chrono::milliseconds currentTime);

    /*
     * Copy the counters of the thread into the counters that the getters read, under one lock.
     */
    void publishStatistics();

private:
    const IngestProxyConfiguration ingestProxyConfiguration; // endpoints and security
    Socket::Socket ingestSocket;                             // XSUB of the devices
    Socket::Socket publicSocket;                             // XPUB of the consumers
    std::unique_ptr<Socket::Socket> alerterSocket;           // lossless XPUB of the alerter
    std::unique_ptr<Socket::Socket> upstreamSocket;          // XPUB to the central proxy
    size_t ingestIndex;                                      // reactor index of the XSUB
    size_t publicIndex;                                      // reactor index of the public XPUB
    size_t alerterIndex;                                     // reactor index of the alerter XPUB
    size_t upstreamIndex;                                    // reactor index of the upstream XPUB
    Reactor::Reactor *reactor;                               // reactor of the thread, null outside
    std::map<std::string, uint64_t> subscriptionCounts;      // XPUBs that hold every prefix
    std::set<std::string> publicPrefixes;                    // prefixes that the public XPUB holds
    std::set<std::string> alerterPrefixes;                   // prefixes that the alerter XPUB holds
    std::set<std::string> upstreamPrefixes;        // prefixes that the upstream XPUB holds
    std::map<std::string, uint64_t> appliedCounts; // applied manual subscriptions of every prefix
    std::map<std::string, uint64_t> refusedCounts; // refused manual subscriptions of every prefix
    std::map<std::string, std::map<std::string, uint64_t>>
        userSubscriptionCounts; // manual subscriptions of every prefix by User-Id
    std::deque<std::vector<zmq::message_t>> alerterPending; // messages that wait for the alerter
    std::vector<zmq::message_t> copiedFrames;               // copy of a publication for one XPUB
    std::shared_ptr<const TopicAccessTable::TopicAccessTable>
        topicAccessTable;  // table of the ACLs in the thread of the proxy, null for none
    bool accessControlled; // public XPUB runs the subscribe ACL, chosen at start
    std::unique_ptr<RetryPolicy::RetryPolicy> reopenRetryPolicy; // backoff of a failed rebind
    bool reopenPending;                        // public XPUB waits for its next bind attempt
    uint32_t reopenAttempt;                    // failed bind attempts of the current reopen
    std::chrono::milliseconds reopenTime;      // steady time of the next bind attempt
    std::chrono::milliseconds reopenStartTime; // steady time of the first bind attempt
    IngestStatistics threadStatistics;         // counters of the thread of the proxy
    bool threadStatisticsChanged;              // counters changed since they were published
    std::map<std::string, PrefixCounter, std::less<>>
        threadPrefixCounters; // counters of every prefix in the thread of the proxy
    std::vector<std::map<std::string, PrefixCounter, std::less<>>::const_iterator>
        changedPrefixCounters;          // prefix counters changed since they were published
    mutable std::mutex statisticsMutex; // lock of the counters, the endpoints and the next table
    std::shared_ptr<const TopicAccessTable::TopicAccessTable>
        nextTopicAccessTable;                            // table handed over by another thread
    bool nextTopicAccessTableSet;                        // another thread handed over a table
    IngestStatistics ingestStatistics;                   // counters
    std::map<std::string, PrefixCounter> prefixCounters; // counters of every prefix
    std::string boundIngestEndpoint;                     // bound endpoint of the XSUB
    std::string boundPublicEndpoint;                     // bound endpoint of the public XPUB
    std::string boundAlerterEndpoint;                    // bound endpoint of the alerter XPUB
};

} // namespace netcom::IngestProxy

#endif // NETCOM_INGEST_PROXY_H
