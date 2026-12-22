#ifndef NETCOM_FLOOR_RELAY_H
#define NETCOM_FLOOR_RELAY_H

#include <chrono>
#include <cstddef>
#include <cstdint>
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
#include "../include/FleetSettings.h"

namespace netcom::FloorRelay {

/*
 * Endpoints, prefixes and key of the floor relay.
 */
struct FloorRelayConfiguration
{
    std::string upstreamEndpoint;                       // public XPUB of the proxy
    std::string floorEndpoint;                          // epgm:// endpoint of the plant floor
    std::vector<std::string> publicPrefixes;            // topic prefixes that the panels may see
    SocketOptions::SocketOptions upstreamSocketOptions; // options of the subscriber, CURVE with keys
    std::vector<uint8_t> floorKey;                      // key of the record tags, 32 bytes
    int rate = FleetSettings::FLOOR_RATE;               // kilobits per second of the floor feed
};

/*
 * Counters of the floor relay, readable from another thread.
 */
struct FloorRelayStatistics
{
    uint64_t receivedCount = 0; // publications of the proxy
    uint64_t relayedCount = 0;  // signed records sent to the floor
    uint64_t droppedCount = 0;  // malformed or refused ones, a full PUB queue drops uncounted
};

/*
 * Get the tag of a floor record under the floor key, the authenticator of Crypto (L065).
 * It covers the topic size in two bytes, the topic and the envelope, so no byte can move between the two.
 * Get false for a key that is not 32 bytes or a topic above 65535 bytes.
 */
[[nodiscard]] bool getRecordTag(const zmq::message_t &topicFrame,
                                const zmq::message_t &envelopeFrame,
                                const std::vector<uint8_t> &floorKey,
                                std::vector<uint8_t> &tag);

/*
 * Get whether the tag frame of a floor record belongs to its topic and its envelope under the floor key.
 */
[[nodiscard]] bool getRecordTagValid(const zmq::message_t &topicFrame,
                                     const zmq::message_t &envelopeFrame,
                                     const std::vector<uint8_t> &floorKey,
                                     const zmq::message_t &tagFrame);

class FloorRelay final : public GenericWorker::GenericWorker
{
public:
    /*
     * The relay of the plant floor (added in L117): a consumer of the public XPUB of the proxy and a PUB on epgm://.
     * It subscribes upstream to the public prefixes only, as the browser relay does, so a private topic never arrives.
     * Every publication goes to the floor once as a record of three frames: the topic, the envelope and its tag.
     * One send reaches every panel of the group, so the queues of the proxy do not grow with the panels.
     * epgm has no handshake, no CURVE and no ZAP: anybody on the LAN can send to the group.
     * The tag under the floor key shows a panel that the record comes from a holder of the key, unchanged.
     * The key is shared by the relay and the panels, so a panel that leaks it can sign records too.
     * The tag hides nothing: every host of the floor reads the public telemetry.
     */
    explicit FloorRelay(Context::Context &context,
                        const Clock::Clock &clock,
                        std::string_view name,
                        const FloorRelayConfiguration &floorRelayConfiguration);
    ~FloorRelay() final;

    // delete copy constructor and copy assignment operator
    FloorRelay(const FloorRelay &) = delete;
    FloorRelay &operator=(const FloorRelay &) = delete;

    // delete move constructor and move assignment operator
    FloorRelay(FloorRelay &&) = delete;
    FloorRelay &operator=(FloorRelay &&) = delete;

public:
    /*
     * Get a copy of the counters, read under a lock.
     */
    [[nodiscard]] FloorRelayStatistics getFloorRelayStatistics() const;

protected:
    /*
     * Open the subscriber and the floor PUB in the thread of the relay.
     * A configuration without a public prefix or with a key that is not 32 bytes fails the start.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the floor PUB and the subscriber.
     */
    void closeSockets() final;

    /*
     * Sign a publication of the proxy and send it to the floor.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Nothing to maintain, the relay acts on messages only.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    const FloorRelayConfiguration floorRelayConfiguration; // endpoints, prefixes and key
    Socket::Socket upstreamSocket;                         // SUB of the public XPUB of the proxy
    Socket::Socket floorSocket;                            // PUB of the plant floor on epgm
    size_t upstreamIndex;                                  // reactor index of the subscriber
    mutable std::mutex statisticsMutex;                    // lock of the counters
    FloorRelayStatistics floorRelayStatistics;             // counters
};

} // namespace netcom::FloorRelay

#endif // NETCOM_FLOOR_RELAY_H
