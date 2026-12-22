#ifndef NETCOM_LAN_VIEWER_H
#define NETCOM_LAN_VIEWER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../message/include/Envelope.h"
#include "../../../patterns/include/SequenceTracker.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../include/ArenaMessages.h"

namespace netcom::LanViewer {

/*
 * Endpoints and room of a LAN viewer.
 */
struct LanViewerConfiguration
{
    std::string feedEndpoint;     // udp:// endpoint of the group that the DISH binds
    std::string recoveryEndpoint; // tcp:// endpoint of the recovery ROUTER of the feed
    uint32_t roomId = 0;          // room whose group the DISH joins
};

/*
 * Counters and shown state of a LAN viewer, readable from another thread.
 */
struct LanViewerStatistics
{
    uint64_t receivedCount = 0;  // datagrams of the room
    uint64_t malformedCount = 0; // datagrams and answers without a valid envelope or body
    uint64_t gapCount = 0;       // gaps of the sequence of the room topic
    uint64_t missingCount = 0;   // datagrams that the gaps lost
    uint64_t staleCount = 0;     // deltas against a keyframe that the viewer does not hold
    uint64_t requestCount = 0;   // recovery requests sent
    uint64_t recoveryCount = 0;  // recovery answers with the state of the room
    uint64_t shownTick = 0;      // tick of the shown state
    uint64_t pickupCount = 0;    // pickups of the shown state that can be taken
    std::vector<ArenaMessages::RosterEntry> rosterEntries; // names and scores of the newest roster
};

class LanViewer final : public GenericWorker::GenericWorker
{
public:
    /*
     * The screen of a LAN venue (added in L113): a DISH of the group of one room and a DEALER of the recovery ROUTER.
     * It finds a lost datagram by the sequence of the room topic, which counts every keyframe, delta and roster.
     * It asks the feed over TCP for the newest keyframe, delta and roster of the room after a gap or a restart.
     * A restarted room counts from 1 again, a lower sequence with a later sent time shows it when the 1 is lost.
     * It asks too at the start, a late join, and once after a silence of the feed that can hide a lost last datagram.
     * One request waits at a time, a request without an answer within the recovery timeout is asked again.
     * A delta counts against the keyframe of its base tick only, a delta of another base waits for the recovery.
     * The state of an answer or of a datagram never replaces a newer one, so both paths can arrive in any order.
     */
    explicit LanViewer(Context::Context &context,
                       const Clock::Clock &clock,
                       std::string_view name,
                       const LanViewerConfiguration &lanViewerConfiguration);
    ~LanViewer() final;

    // delete copy constructor and copy assignment operator
    LanViewer(const LanViewer &) = delete;
    LanViewer &operator=(const LanViewer &) = delete;

    // delete move constructor and move assignment operator
    LanViewer(LanViewer &&) = delete;
    LanViewer &operator=(LanViewer &&) = delete;

public:
    /*
     * Get a copy of the counters and the shown state, read under a lock.
     */
    [[nodiscard]] LanViewerStatistics getLanViewerStatistics() const;

protected:
    /*
     * Open the DISH, join the group of the room and bind it, then connect the DEALER of the recoveries.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the DEALER and the DISH.
     */
    void closeSockets() final;

    /*
     * Read a datagram of the feed or an answer of the recovery ROUTER.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Find a silence of the feed, give up an unanswered request and ask for the state when it is needed.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Track the sequence of a datagram and show its state.
     */
    void readDatagram(const std::vector<zmq::message_t> &frames);

    /*
     * Show the state of every envelope of a recovery answer in its order.
     */
    void readAnswer(const std::vector<zmq::message_t> &frames);

    /*
     * Show the state of a keyframe, a delta or a roster when it is newer than the shown one.
     * Get false for a body that does not decode.
     */
    [[nodiscard]] bool applyEnvelope(const Envelope::Envelope &envelope);

    /*
     * Show the entity states of a tick.
     */
    void showStates(uint64_t tick, const std::vector<ArenaMessages::EntityState> &entityStates);

    /*
     * Send a recovery request with the topic of the room.
     */
    void requestRecovery(std::chrono::milliseconds currentTime);

private:
    const LanViewerConfiguration lanViewerConfiguration;    // endpoints and room
    const std::string topic;                                // room topic and group of the DISH
    Socket::Socket dishSocket;                              // DISH of the group of the room
    Socket::Socket recoverySocket;                          // DEALER of the recovery ROUTER
    SequenceTracker::SequenceTracker sequenceTracker;       // sequence of the room topic
    std::vector<ArenaMessages::EntityState> keyframeStates; // states of the held keyframe
    uint64_t keyframeTick;                                  // tick of the held keyframe
    bool keyframeHeld;                                      // a keyframe is held
    uint64_t shownTick;                                     // tick of the shown state
    uint64_t rosterTick;                                    // tick of the shown roster
    bool recoveryNeeded;                                    // the next maintain sends a request
    bool recoveryPending;                                   // a request waits for its answer
    bool silenceRecovered;                                  // the current silence was recovered
    std::chrono::milliseconds newestSentTime;               // sent time of the newest datagram
    std::chrono::milliseconds lastDatagramTime;             // steady time of the last datagram
    std::chrono::milliseconds requestTime;                  // steady time of the last request
    size_t dishIndex;                                       // reactor index of the DISH
    size_t recoveryIndex;                                   // reactor index of the DEALER
    mutable std::mutex statisticsMutex;                     // lock of the counters
    LanViewerStatistics lanViewerStatistics;                // counters and shown state
};

} // namespace netcom::LanViewer

#endif // NETCOM_LAN_VIEWER_H
