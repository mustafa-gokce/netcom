#ifndef NETCOM_WEB_RELAY_H
#define NETCOM_WEB_RELAY_H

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
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Monitor.h"
#include "../../../transport/include/MonitorHandler.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../../../transport/include/SocketOptions.h"

namespace netcom::WebRelay {

/*
 * Endpoints and bounds of the web relay.
 */
struct WebRelayConfiguration
{
    std::string upstreamEndpoint;                       // public XPUB of the proxy
    std::string webEndpoint;                            // ws:// endpoint of the browsers
    std::vector<std::string> publicPrefixes;            // topic prefixes that browsers may see
    SocketOptions::SocketOptions upstreamSocketOptions; // options of the subscriber, CURVE with keys
    size_t maximumFrameSize = 0;       // bytes of a relayed publication, topic and envelope
    size_t maximumConnectionCount = 0; // browsers at once, not enforced on Windows
};

/*
 * Counters of the web relay, readable from another thread.
 */
struct WebRelayStatistics
{
    uint64_t receivedCount = 0; // publications of the proxy
    uint64_t relayedCount = 0;  // publications sent to the browsers
    uint64_t oversizeCount = 0; // publications above the frame size cap
    uint64_t droppedCount = 0;  // publications that the WebSocket XPUB did not take
    uint64_t subscriptionCount
        = 0; // new prefixes of the browsers, libzmq passes one once while a browser holds it
    uint64_t unsubscriptionCount
        = 0; // prefixes that no browser holds any more, libzmq passes the last cancel
    uint64_t acceptedCount = 0;   // browser connections accepted
    uint64_t refusedCount = 0;    // browser connections shut down above the connection limit
    uint64_t connectionCount = 0; // browser connections open now
};

class WebRelay final : public GenericWorker::GenericWorker, public MonitorHandler::MonitorHandler
{
public:
    /*
     * The relay of the browser dashboard: a consumer of the public XPUB of the proxy and an XPUB on ws:// for browsers.
     * It subscribes upstream to the public prefixes only and relays a publication of them as it came, topic and envelope.
     * Its SUB drops a topic outside them in libzmq, so a browser sees none, whatever the proxy sends or it subscribes to.
     * A publication above the frame size cap is counted and not relayed.
     * A message of a browser above the subscription size of FleetSettings ends its connection in libzmq.
     * The monitor of the WebSocket XPUB counts the connections, one above the limit is shut down at once.
     * On Windows it stays open with a warning, because the shutdown aborts libzmq 4.3.5 (AcceptedConnection.h).
     * The WebSocket XPUB sends no heartbeats: a peer of bare ZWS2.0, as a browser, has no mechanism.
     * libzmq 4.3.5 then aborts at the first heartbeat, assertion "_mechanism != NULL" of stream_engine_base.cpp:603.
     * A browser has no CURVE, so TLS comes from wss or from a terminator in front of the relay.
     */
    explicit WebRelay(Context::Context &context,
                      const Clock::Clock &clock,
                      std::string_view name,
                      const WebRelayConfiguration &webRelayConfiguration);
    ~WebRelay() final;

    // delete copy constructor and copy assignment operator
    WebRelay(const WebRelay &) = delete;
    WebRelay &operator=(const WebRelay &) = delete;

    // delete move constructor and move assignment operator
    WebRelay(WebRelay &&) = delete;
    WebRelay &operator=(WebRelay &&) = delete;

public:
    /*
     * Get a copy of the counters, read under a lock.
     */
    [[nodiscard]] WebRelayStatistics getWebRelayStatistics() const;

    /*
     * Get the bound WebSocket endpoint with the port that the system picked, empty before the start.
     */
    [[nodiscard]] std::string getWebEndpoint() const;

    /*
     * Count a connection of a browser and shut down one above the limit, on Windows only warn, or count its end.
     */
    void onReceivedSocketEvent(const netcom::MonitorHandler::SocketEvent &socketEvent) final;

protected:
    /*
     * Open the subscriber, the WebSocket XPUB and its monitor in the thread of the relay.
     * A configuration without a public prefix, without a frame size or without a connection fails the start.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Close the monitor, the WebSocket XPUB and the subscriber.
     */
    void closeSockets() final;

    /*
     * Relay a publication of the proxy, count a subscription of a browser or read a monitor event.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Nothing to maintain, the relay acts on messages only.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Relay a publication of the proxy when its topic is public and its size fits the cap.
     */
    void relayPublication(std::vector<zmq::message_t> &frames);

    /*
     * Get the port of the bound WebSocket endpoint, 0 for an endpoint without one.
     */
    [[nodiscard]] static uint16_t getEndpointPort(const std::string &endpoint);

private:
    const WebRelayConfiguration webRelayConfiguration; // endpoints and bounds
    std::unique_ptr<Socket::Socket> upstreamSocket;    // SUB of the public XPUB of the proxy
    std::unique_ptr<Socket::Socket> webSocket;         // XPUB of the browsers on ws://
    std::unique_ptr<Monitor::Monitor> webMonitor;      // monitor of the connections of the browsers
    size_t upstreamIndex;                              // reactor index of the subscriber
    size_t webIndex;                                   // reactor index of the WebSocket XPUB
    size_t monitorIndex;                               // reactor index of the monitor
    uint16_t webPort;                                  // port of the bound WebSocket endpoint
    mutable std::mutex statisticsMutex;                // lock of the counters and the endpoint
    WebRelayStatistics webRelayStatistics;             // counters
    std::string webEndpoint;                           // bound WebSocket endpoint
};

} // namespace netcom::WebRelay

#endif // NETCOM_WEB_RELAY_H
