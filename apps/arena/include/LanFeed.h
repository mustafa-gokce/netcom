#ifndef NETCOM_LAN_FEED_H
#define NETCOM_LAN_FEED_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../core/include/Settings.h"
#include "../../../message/include/Envelope.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"

namespace netcom::LanFeed {

/*
 * Endpoints of the LAN feed of one room node.
 */
struct LanFeedConfiguration
{
    std::string upstreamEndpoint; // snapshot PUB of the room node
    std::string feedEndpoint;     // udp:// endpoint of the group that the RADIO sends to
    std::string recoveryEndpoint; // tcp:// endpoint of the recovery ROUTER
    int multicastHops = Settings::MULTICAST_HOPS; // routers that a datagram crosses
};

/*
 * Counters of the LAN feed, readable from another thread.
 */
struct LanFeedStatistics
{
    uint64_t receivedCount = 0;       // publications of the room node
    uint64_t sentCount = 0;           // datagrams sent to the room groups
    uint64_t oversizeCount = 0;       // publications above the datagram payload, never sent
    uint64_t droppedCount = 0;        // datagrams that the RADIO did not take
    uint64_t malformedCount = 0;      // publications without a room topic or a valid envelope
    uint64_t recoveryCount = 0;       // recovery requests answered with the state of a room
    uint64_t unknownRoomCount = 0;    // recovery requests of a room without a kept state
    uint64_t refusedRequestCount = 0; // recovery requests that are no room topic
    uint64_t roomCount = 0;           // rooms with a kept state
    uint64_t newestTick = 0;          // newest kept tick of a keyframe or a delta of any room
};

/*
 * Newest envelopes of a room that a recovery answer carries, in the order in which a viewer applies them.
 */
struct RoomFeedState
{
    std::vector<uint8_t> keyframeBytes; // envelope of the newest room keyframe
    std::vector<uint8_t> deltaBytes;    // envelope of the newest delta against that keyframe
    std::vector<uint8_t> rosterBytes;   // envelope of the newest roster
    uint64_t keyframeTick = 0;          // tick of the newest room keyframe
    uint64_t tick = 0;                  // newest tick of the keyframe or a delta
    std::chrono::milliseconds updateTime
        = std::chrono::milliseconds::zero(); // steady time of the last publication
};

class LanFeed final : public GenericWorker::GenericWorker
{
public:
    /*
     * The spectator feed of a LAN venue (added in L113): a subscriber of the room topics of a room node.
     * It sends every public snapshot once, as one RADIO datagram to the group of its room, such as room.7.
     * Every screen of a room joins that group with a DISH, so one send reaches all of them at the cost of one.
     * A publication above the datagram payload of ArenaSettings is counted and never sent.
     * udp:// repairs nothing, so the feed keeps the newest keyframe, delta and roster of every room.
     * A viewer that lost a datagram or joined late asks the recovery ROUTER over TCP for them.
     * The rooms are bounded by the room count of a room node, a new room replaces the one silent the longest.
     * The feed carries the room topics only: no handshake and no CURVE exist on udp://.
     * A filtered player view never leaves the room node, every host of the venue may read the feed.
     */
    explicit LanFeed(Context::Context &context,
                     const Clock::Clock &clock,
                     std::string_view name,
                     const LanFeedConfiguration &lanFeedConfiguration);
    ~LanFeed() final;

    // delete copy constructor and copy assignment operator
    LanFeed(const LanFeed &) = delete;
    LanFeed &operator=(const LanFeed &) = delete;

    // delete move constructor and move assignment operator
    LanFeed(LanFeed &&) = delete;
    LanFeed &operator=(LanFeed &&) = delete;

public:
    /*
     * Get a copy of the counters, read under a lock.
     */
    [[nodiscard]] LanFeedStatistics getLanFeedStatistics() const;

    /*
     * Get the bound recovery endpoint with the port that the system picked, empty before the start.
     */
    [[nodiscard]] std::string getRecoveryEndpoint() const;

protected:
    /*
     * Open the subscriber of the room topics, the RADIO and the recovery ROUTER in the thread of the feed.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the recovery ROUTER, the RADIO and the subscriber.
     */
    void closeSockets() final;

    /*
     * Send a publication of the room node to its group or answer a recovery request.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Nothing to maintain, the feed acts on messages only.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Keep the envelope of a room as its newest state when it is a keyframe, a delta of that keyframe or a roster.
     */
    void keepState(const std::string &topic, const Envelope::Envelope &envelope);

    /*
     * Send a publication as one datagram to the group of its topic when it fits the payload.
     */
    void sendPublication(std::vector<zmq::message_t> &frames);

    /*
     * Answer a recovery request with the topic and the kept envelopes of its room.
     */
    void answerRecovery(std::vector<zmq::message_t> &frames);

private:
    const LanFeedConfiguration lanFeedConfiguration; // endpoints of the feed
    Socket::Socket upstreamSocket;                   // SUB of the room topics of the room node
    Socket::Socket radioSocket;                      // RADIO of the room groups
    Socket::Socket recoverySocket;                   // ROUTER of the recovery requests
    std::map<std::string, RoomFeedState> roomStates; // newest state of every room by its topic
    size_t upstreamIndex;                            // reactor index of the subscriber
    size_t recoveryIndex;                            // reactor index of the ROUTER
    mutable std::mutex statisticsMutex;              // lock of the counters and the endpoint
    LanFeedStatistics lanFeedStatistics;             // counters
    std::string boundRecoveryEndpoint;               // bound recovery endpoint
};

} // namespace netcom::LanFeed

#endif // NETCOM_LAN_FEED_H
