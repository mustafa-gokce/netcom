#ifndef NETCOM_SPECTATOR_PROXY_H
#define NETCOM_SPECTATOR_PROXY_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"

namespace netcom::SpectatorProxy {

constexpr uint8_t DISCONNECT_COMMAND = 0; // first frame of a command that drops a node feed
constexpr uint8_t CONNECT_COMMAND = 1;    // first frame of a command that adds a node feed

/*
 * Counters of a spectator proxy.
 */
struct SpectatorStatistics
{
    uint64_t nodeCount = 0;      // room nodes whose spectator XPUB the upstream is connected to
    uint64_t forwardedCount = 0; // spectator keyframes forwarded downstream
    uint64_t refusedMultipartCount
        = 0; // multipart messages dropped, a conflated socket would tear them
    uint64_t subscriptionCount = 0;        // subscriptions forwarded upstream, one for each topic
    uint64_t unsubscriptionCount = 0;      // unsubscriptions forwarded upstream
    uint64_t refusedSubscriptionCount = 0; // subscriptions dropped, 1024 topics are subscribed
};

class SpectatorProxy final : public GenericWorker::GenericWorker
{
public:
    /*
     * Fan-out of the spectator feeds of every room node to the spectators (added in L104).
     * The XSUB connects to the spectator XPUB of each living node, the XPUB binds the spectator endpoint of the lobby.
     * The downstream XPUB runs with xpub_verbose, so every subscription reaches the proxy and a watched room publishes.
     * Each topic goes upstream once, and the unsubscription of its last spectator stops the feed of the nodes.
     * Only single-frame messages pass, a spectator SUB with conflate keeps the newest one and never stalls a tick.
     * A multipart message is dropped and counted, conflate would keep a torn part of it.
     * The lobby connects and disconnects the nodes over an inproc command PAIR as the nodes come and go.
     * A subscription is no authorisation, the feeds carry delayed public state only.
     */
    explicit SpectatorProxy(Context::Context &context,
                            const Clock::Clock &clock,
                            std::string_view name,
                            const std::string &spectatorEndpoint,
                            const std::string &commandEndpoint);
    ~SpectatorProxy() final;

    // delete copy constructor and copy assignment operator
    SpectatorProxy(const SpectatorProxy &) = delete;
    SpectatorProxy &operator=(const SpectatorProxy &) = delete;

    // delete move constructor and move assignment operator
    SpectatorProxy(SpectatorProxy &&) = delete;
    SpectatorProxy &operator=(SpectatorProxy &&) = delete;

public:
    /*
     * Get the bound spectator endpoint, empty before the start and after the stop.
     */
    [[nodiscard]] std::string getSpectatorEndpoint() const;

    /*
     * Get the counters of the proxy, from any thread.
     */
    [[nodiscard]] SpectatorStatistics getSpectatorStatistics() const;

protected:
    /*
     * Open the XSUB, bind the XPUB and connect the command PAIR to the lobby.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the sockets.
     */
    void closeSockets() final;

    /*
     * Forward a keyframe downstream, a subscription upstream or apply a command of the lobby.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Check the timers, the proxy has none.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Connect or disconnect the upstream to or from the spectator endpoint of a node.
     */
    void handleCommand(const std::vector<zmq::message_t> &frames);

    /*
     * Forward the first subscription of a topic and the unsubscription of its last spectator upstream.
     */
    void handleSubscription(std::vector<zmq::message_t> &frames);

    /*
     * Forward a keyframe of a node to the spectators, a multipart message is dropped and counted.
     */
    void handleKeyframe(std::vector<zmq::message_t> &frames);

private:
    const std::string spectatorEndpoint;     // endpoint that the XPUB binds
    const std::string commandEndpoint;       // inproc endpoint of the lobby command PAIR
    Socket::Socket upstreamSocket;           // XSUB to the room nodes
    Socket::Socket downstreamSocket;         // XPUB of the spectators
    Socket::Socket commandSocket;            // PAIR to the lobby
    std::set<std::string> nodeEndpoints;     // spectator endpoints of the connected nodes
    std::set<std::string> subscribedTopics;  // topics subscribed upstream, each once
    size_t upstreamIndex;                    // reactor index of the XSUB
    size_t downstreamIndex;                  // reactor index of the XPUB
    size_t commandIndex;                     // reactor index of the PAIR
    mutable std::mutex statisticsMutex;      // lock of the endpoint and the statistics
    std::string boundSpectatorEndpoint;      // bound spectator endpoint
    SpectatorStatistics spectatorStatistics; // counters of the proxy
};

} // namespace netcom::SpectatorProxy

#endif // NETCOM_SPECTATOR_PROXY_H
