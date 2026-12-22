#ifndef NETCOM_FLOOR_PANEL_H
#define NETCOM_FLOOR_PANEL_H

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
#include "../../../message/include/Envelope.h"
#include "../../../patterns/include/Subscriber.h"
#include "../../../patterns/include/SubscriberHandler.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/Dashboard.h"

namespace netcom::FloorPanel {

/*
 * Feed, prefix and key of a wall panel.
 */
struct FloorPanelConfiguration
{
    std::string feedEndpoint; // epgm:// endpoint of the floor, or the public XPUB of the proxy
    std::string prefix;       // prefix of the shown topics
    SocketOptions::SocketOptions socketOptions; // rate of the floor, or CURVE towards the proxy
    std::vector<uint8_t> floorKey; // key of the record tags, empty for the proxy over TCP
};

/*
 * Counters of a wall panel, readable from another thread.
 */
struct FloorPanelStatistics
{
    uint64_t receivedCount = 0; // messages of the feed
    uint64_t acceptedCount = 0; // samples shown
    uint64_t badTagCount = 0; // records without a tag or with a tag that the floor key does not verify
    uint64_t gapCount = 0;    // samples that the panel missed by the sequences of their topics
    uint64_t skippedCount = 0; // messages that are no sample and malformed ones
    uint64_t topicCount = 0;   // topics shown
};

class FloorPanel final : public GenericWorker::GenericWorker,
                         public SubscriberHandler::SubscriberHandler
{
public:
    /*
     * A wall panel of the plant floor (added in L117): the newest value of every topic of its prefix.
     * With a floor key it reads the signed records of the floor relay on epgm:// and drops every record whose tag fails.
     * Without a key it is a plain consumer of the proxy over TCP, the comparison of the bytes per panel.
     * The subscriber tracks the sequence of every topic, so an older record sent again is a duplicate.
     * The exception is sequence 1, which looks like a restarted device.
     * The table is the model of the terminal dashboard, bounded by its maximum row count.
     */
    explicit FloorPanel(Context::Context &context,
                        const Clock::Clock &clock,
                        std::string_view name,
                        const FloorPanelConfiguration &floorPanelConfiguration);
    ~FloorPanel() final;

    // delete copy constructor and copy assignment operator
    FloorPanel(const FloorPanel &) = delete;
    FloorPanel &operator=(const FloorPanel &) = delete;

    // delete move constructor and move assignment operator
    FloorPanel(FloorPanel &&) = delete;
    FloorPanel &operator=(FloorPanel &&) = delete;

public:
    /*
     * Get a copy of the counters, read under a lock.
     */
    [[nodiscard]] FloorPanelStatistics getFloorPanelStatistics() const;

    /*
     * Get the rows of the table in the order of their topics, read under a lock.
     */
    [[nodiscard]] std::vector<Dashboard::DashboardRow> getDashboardRows() const;

    /*
     * Show a sample of the feed in the table.
     */
    void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope) final;

    /*
     * Count the samples that the panel missed.
     */
    void onReceivedGap(const std::string &topic, uint64_t firstMissing, uint64_t lastMissing) final;

protected:
    /*
     * Open the subscriber of the feed in the thread of the panel.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the subscriber.
     */
    void closeSockets() final;

    /*
     * Check the tag of a record and hand its topic and envelope to the subscriber.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Nothing to maintain, the panel acts on messages only.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    const FloorPanelConfiguration floorPanelConfiguration; // feed, prefix and key
    std::unique_ptr<Subscriber::Subscriber> subscriber; // SUB of the feed with its sequence tracker
    size_t subscriberIndex;                             // reactor index of the subscriber
    mutable std::mutex statisticsMutex;                 // lock of the counters and the table
    FloorPanelStatistics floorPanelStatistics;          // counters
    Dashboard::Dashboard dashboard;                     // table of the newest values
};

} // namespace netcom::FloorPanel

#endif // NETCOM_FLOOR_PANEL_H
