#ifndef NETCOM_ROUTER_SERVER_H
#define NETCOM_ROUTER_SERVER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../core/include/Clock.h"
#include "../../core/include/Definitions.h"
#include "../../core/include/RateLimiter.h"
#include "../../transport/include/Context.h"
#include "../../transport/include/Socket.h"
#include "../../transport/include/SocketOptions.h"
#include "../include/ServerHandler.h"

namespace netcom::RouterServer {

/*
 * State of a peer of a router server.
 */
struct PeerState
{
    std::unique_ptr<RateLimiter::RateLimiter> rateLimiter; // requests that the peer may still send
    size_t pendingCount = 0;                               // requests that wait for a response
    bool delimited
        = false; // peer is a REQ socket, its frames hold an empty delimiter before the envelope
    std::chrono::milliseconds lastSeenTime
        = std::chrono::milliseconds::zero(); // steady time of the last request of the peer
};

class RouterServer final
{
public:
    /*
     * ROUTER front end that turns the routing id frame and the envelope frame of a request into a peer request.
     * Router mandatory is on: a response to a peer libzmq knows has left is counted as unroutable, not lost silently.
     * Every peer has a rate limiter and a pending cap, a refused request gets an error response with BUSY.
     * The owner watches the socket, in a reactor or a receive loop, and hands its messages and timers to the server.
     */
    explicit RouterServer(Context::Context &context,
                          const Clock::Clock &clock,
                          ServerHandler::ServerHandler &serverHandler,
                          std::string_view name);
    ~RouterServer();

    // delete copy constructor and copy assignment operator
    RouterServer(const RouterServer &) = delete;
    RouterServer &operator=(const RouterServer &) = delete;

    // delete move constructor and move assignment operator
    RouterServer(RouterServer &&) = delete;
    RouterServer &operator=(RouterServer &&) = delete;

public:
    /*
     * Open the socket in the calling thread with router mandatory on and bind it.
     * Get BOUND, or the status of the step that failed.
     */
    [[nodiscard]] Definitions::SocketStatusType open(
        const std::string &endpoint,
        const SocketOptions::SocketOptions &socketOptions = SocketOptions::SocketOptions());

    /*
     * Decode a request of the socket, check the limits of its peer and hand it to the handler.
     */
    [[nodiscard]] Definitions::MessageStatusType onReceivedMessage(
        std::vector<zmq::message_t> &frames);

    /*
     * Send the response envelope of a request that the handler answers later.
     */
    [[nodiscard]] Definitions::SocketStatusType sendResponse(const std::vector<uint8_t> &routingId,
                                                             const std::vector<uint8_t> &response);

    /*
     * Forget the peers that sent nothing for the peer deactivation period of Settings.
     * A peer that still waits for a late response stays, so the response keeps the frame shape of its requests.
     */
    void maintain(std::chrono::milliseconds currentTime);

    /*
     * Close the socket and forget the peers, an in-process endpoint is free again at once.
     */
    void close();

public:
    /*
     * Get the socket that the reactor of the owner watches.
     */
    [[nodiscard]] Socket::Socket &getSocket();

    /*
     * Get the bound endpoint with the port of the system.
     */
    [[nodiscard]] std::string getEndpoint() const;

    /*
     * Get the number of known peers.
     */
    [[nodiscard]] size_t getPeerCount() const;

    /*
     * Get the number of handled requests.
     */
    [[nodiscard]] uint64_t getRequestCount() const;

    /*
     * Get the number of requests refused by the limits of their peer.
     */
    [[nodiscard]] uint64_t getRejectedCount() const;

    /*
     * Get the number of responses to peers that left.
     */
    [[nodiscard]] uint64_t getUnroutableCount() const;

private:
    /*
     * Send the bytes of a response envelope to a peer in the frame shape of its requests.
     * A peer that left is counted as unroutable and forgotten.
     */
    [[nodiscard]] Definitions::SocketStatusType sendEnvelope(
        const std::vector<uint8_t> &routingId, const std::vector<uint8_t> &envelopeBytes);

    /*
     * Send an error response with a status to a peer.
     */
    [[nodiscard]] Definitions::SocketStatusType sendErrorResponse(
        const std::vector<uint8_t> &routingId,
        Definitions::MessageStatusType messageStatusType,
        uint64_t requestId);

private:
    Context::Context &context;                            // reference for context
    const Clock::Clock &clock;                            // reference for clock
    ServerHandler::ServerHandler &serverHandler;          // reference for server handler
    Socket::Socket socket;                                // ROUTER socket of the requests
    std::map<std::vector<uint8_t>, PeerState> peerStates; // state of every peer by routing id
    uint64_t requestCount;                                // handled requests
    uint64_t rejectedCount;                               // requests refused by the peer limits
    uint64_t unroutableCount;                             // responses to peers that left
};

} // namespace netcom::RouterServer

#endif // NETCOM_ROUTER_SERVER_H
