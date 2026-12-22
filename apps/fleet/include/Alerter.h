#ifndef NETCOM_ALERTER_H
#define NETCOM_ALERTER_H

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
#include "../../../core/include/RetryPolicy.h"
#include "../../../core/include/RetryReport.h"
#include "../../../message/include/Envelope.h"
#include "../../../patterns/include/Subscriber.h"
#include "../../../patterns/include/SubscriberHandler.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/AlertRules.h"

namespace netcom::Alerter {

/*
 * Counters of the alerter, readable from another thread.
 */
struct AlerterStatistics
{
    uint64_t sampleCount = 0;  // samples checked
    uint64_t gapCount = 0;     // publications missed, from the sequence gaps
    uint64_t skippedCount = 0; // messages of an unknown type, an unknown sensor or a malformed body
    uint64_t eventCount = 0;   // state changes
    uint64_t resubscribeCount = 0;  // subscriptions sent again after a silence of the feed
    uint64_t pendingEventCount = 0; // events that wait to be taken
    uint64_t droppedEventCount = 0; // oldest events that were dropped at the bound
};

class Alerter final : public GenericWorker::GenericWorker,
                      public SubscriberHandler::SubscriberHandler
{
public:
    /*
     * The alerter: a lossless subscriber of the alerter XPUB of the proxy that checks every sample against its rules.
     * It keeps the state changes for the program to print.
     * The feed is lossless up to the queue of the proxy, a gap after a proxy restart is counted and reported.
     * The subscriber queues up to the alerter receive high-water mark of FleetSettings, whatever the options say.
     * A silence of the whole feed for the live silence of FleetSettings is a lost proxy.
     * Then the alerter subscribes again with the backoff of the retry policy, the reconnect of libzmq stays on.
     * After the last retry it reports the attempts once and waits, libzmq subscribes again on every reconnect.
     * The next publication starts the retries of the next silence from the first delay.
     * The silences of the devices are checked once per poll period.
     * Events that wait are bounded, beyond the bound the oldest one is dropped and counted.
     */
    explicit Alerter(Context::Context &context,
                     const Clock::Clock &clock,
                     std::string_view name,
                     const std::string &feedEndpoint,
                     const std::vector<std::string> &prefixes,
                     const std::string &rulesText,
                     const SocketOptions::SocketOptions &feedSocketOptions,
                     uint32_t seed);
    ~Alerter() final;

    // delete copy constructor and copy assignment operator
    Alerter(const Alerter &) = delete;
    Alerter &operator=(const Alerter &) = delete;

    // delete move constructor and move assignment operator
    Alerter(Alerter &&) = delete;
    Alerter &operator=(Alerter &&) = delete;

public:
    /*
     * Take the state changes that wait, in their order.
     */
    [[nodiscard]] std::vector<AlertRules::AlertEvent> takeAlertEvents();

    /*
     * Get a copy of the counters, read under a lock.
     */
    [[nodiscard]] AlerterStatistics getAlerterStatistics() const;

    /*
     * Check a sample of the feed against the rules.
     */
    void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope) final;

    /*
     * Count the missed publications of a topic and report them.
     */
    void onReceivedGap(const std::string &topic, uint64_t firstMissing, uint64_t lastMissing) final;

protected:
    /*
     * Parse the rules, open the subscriber and subscribe to the prefixes, in the thread of the alerter.
     * A rules text that does not parse fails the start.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the subscriber.
     */
    void closeSockets() final;

    /*
     * Hand a message to the subscriber.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Check the silence of the devices and of the feed.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Keep state changes for the program, the oldest beyond the bound are dropped.
     */
    void keepAlertEvents(const std::vector<AlertRules::AlertEvent> &newAlertEvents);

    /*
     * Subscribe again to every prefix after a silence of the feed and report when the retries are used up.
     */
    void resubscribe(std::chrono::milliseconds currentTime);

private:
    const std::string feedEndpoint;                       // alerter XPUB of the proxy
    const std::vector<std::string> prefixes;              // prefixes of the subscription
    const std::string rulesText;                          // text of the rules file
    const SocketOptions::SocketOptions feedSocketOptions; // options of the subscriber
    AlertRules::AlertRules alertRules;                    // rules and states
    std::unique_ptr<Subscriber::Subscriber> subscriber;   // SUB of the feed
    size_t subscriberIndex;                               // reactor index of the subscriber
    std::chrono::milliseconds lastHeardTime;              // steady time of the last publication
    RetryPolicy::RetryPolicy retryPolicy;                 // backoff of the resubscriptions
    uint32_t resubscribeAttempt;                          // resubscriptions in a row
    std::chrono::milliseconds firstResubscribeTime;       // steady time of the first resubscription
    std::chrono::milliseconds nextResubscribeTime;        // steady time of the next resubscription
    std::chrono::milliseconds nextGapLogTime;             // steady time of the next gap report
    std::chrono::milliseconds nextSilenceCheckTime;       // steady time of the next silence check
    mutable std::mutex eventMutex;                        // lock of the events and the counters
    std::vector<AlertRules::AlertEvent> alertEvents;      // events that wait
    AlerterStatistics alerterStatistics;                  // counters
};

} // namespace netcom::Alerter

#endif // NETCOM_ALERTER_H
