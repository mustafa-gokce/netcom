#ifndef NETCOM_ROOM_SERVER_H
#define NETCOM_ROOM_SERVER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../core/include/Definitions.h"
#include "../../../core/include/RateLimiter.h"
#include "../../../message/include/Envelope.h"
#include "../../../patterns/include/HeartbeatTracker.h"
#include "../../../security/include/TokenAuthority.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/GenericWorker.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../include/ArenaDefinitions.h"
#include "../include/ArenaMessages.h"
#include "../include/RoomSimulation.h"

namespace netcom::RoomServer {

/*
 * Session of a player, keyed by the session id that its join carries.
 */
struct Session
{
    std::string sessionId; // session id of the join, never logged or published
    std::string
        routingId; // routing id that libzmq gave the connection of the latest join, empty without one
    std::string name;      // name of the player
    uint32_t roomId = 0;   // room of the seat
    uint16_t entityId = 0; // entity of the seat, zero while joining
    ArenaDefinitions::SessionStateType sessionStateType
        = ArenaDefinitions::SessionStateType::UNKNOWN; // state of the session
    std::chrono::milliseconds lostTime
        = std::chrono::milliseconds::zero(); // time at which the session fell silent
    uint64_t joinRequestId = 0;              // request id of the join, the answer carries it
    uint64_t joinToken = 0; // token of the join or rejoin that waits for the simulation, zero for none
    uint64_t droppedMessageCount = 0; // messages that the rate limit dropped in the flood
    std::chrono::milliseconds lastDroppedTime
        = std::chrono::milliseconds::zero(); // time of the latest message that the rate limit dropped
};

/*
 * Join or rejoin that waits for the answer of the simulation, keyed by its join token.
 */
struct PendingJoin
{
    std::string sessionId;      // session of the join, never logged
    std::vector<uint8_t> nonce; // nonce of the ticket that the join used, empty without a ticket
    std::chrono::milliseconds sentTime
        = std::chrono::milliseconds::zero(); // time at which the join went to the simulation
};

/*
 * Counters of the network thread of a room node with the counters of its simulation.
 */
struct RoomServerStatistics
{
    uint64_t sessionCount = 0;        // sessions of every state but LEFT
    uint64_t acceptedJoinCount = 0;   // joins that got a seat
    uint64_t resumedJoinCount = 0;    // lost sessions that came back, by a message or by a new join
    uint64_t movedSessionCount = 0;   // sessions that a join moved to a new connection
    uint64_t refusedJoinCount = 0;    // joins refused for any reason
    uint64_t refusedTicketCount = 0;  // joins with a missing, forged, expired or foreign ticket
    uint64_t reusedTicketCount = 0;   // joins with a ticket that was used before
    uint64_t rateLimitedCount = 0;    // messages dropped by the rate limit of a session
    uint64_t lostSessionCount = 0;    // sessions that fell silent
    uint64_t expiredSessionCount = 0; // lost sessions that did not come back in time
    uint64_t kickCount = 0;           // sessions kicked for cheating, flooding or a ban
    uint64_t bannedJoinCount = 0;     // joins refused by the ban list
    uint64_t unsupportedCount
        = 0; // messages of an unknown type, answered with UNSUPPORTED_MESSAGE_TYPE
    uint64_t malformedCount = 0;      // messages that were not a valid envelope or body
    uint64_t unroutableCount = 0;     // messages to a session whose connection is gone
    uint64_t blockedSendCount = 0;    // messages to a session whose queue was full, dropped
    uint64_t nodeReportCount = 0;     // node reports sent to the lobby
    uint64_t droppedCommandCount = 0; // commands that found the PAIR to the simulation full
    RoomSimulation::SimulationStatistics simulationStatistics; // counters of the simulation thread
};

class RoomServer final : public GenericWorker::GenericWorker
{
public:
    /*
     * Network thread of a room node: the command ROUTER of the player sessions and the DEALER to the lobby.
     * The ROUTER keeps the routing ids of libzmq, a join carries the session id, 16 random bytes that the player chose.
     * A join of a known session id moves the session to its connection, the session resumes in its seat.
     * The old connection of a moved session is forgotten and speaks for no session any more.
     * NOTE: The node never sets router_handover, libzmq 4.3.5 aborts when a takeover meets a full pipe.
     * The session id is the only secret of the session, it is never published, logged or sent to another session.
     * A session falls silent after SESSION_TIMEOUT_MSEC without input or heartbeat, its seat waits SESSION_EXPIRY_MSEC.
     * ZMTP heartbeats close dead connections only, a ROUTER does not tell its owner, the application heartbeats do.
     * With a ticket key a join needs a ticket of the lobby for this node and room, each ticket nonce is used once.
     * Every session has a rate limit, a flood is dropped and counted, a long flood and too many refused inputs kick.
     * A session kicked for cheating bans its name for BAN_PERIOD_MSEC.
     * The node reports its endpoints, load and rooms to the lobby every NODE_REPORT_PERIOD_MSEC with a node token.
     * The DEALER is a CURVE client of the lobby when the key directory holds arena_lobby.key, NULL otherwise.
     * The simulation runs in its own worker, which this thread starts and stops and reaches over inproc.
     */
    explicit RoomServer(Context::Context &context,
                        const Clock::Clock &clock,
                        std::string_view name,
                        const RoomSimulation::RoomNodeConfiguration &roomNodeConfiguration);
    ~RoomServer() final;

    // delete copy constructor and copy assignment operator
    RoomServer(const RoomServer &) = delete;
    RoomServer &operator=(const RoomServer &) = delete;

    // delete move constructor and move assignment operator
    RoomServer(RoomServer &&) = delete;
    RoomServer &operator=(RoomServer &&) = delete;

public:
    /*
     * Get the bound command endpoint, empty before the start.
     */
    [[nodiscard]] std::string getCommandEndpoint() const;

    /*
     * Get the bound snapshot endpoint of the simulation, empty before the start.
     */
    [[nodiscard]] std::string getSnapshotEndpoint() const;

    /*
     * Get the bound spectator endpoint of the simulation, empty before the start.
     */
    [[nodiscard]] std::string getSpectatorEndpoint() const;

    /*
     * Get the Z85 CURVE public key of the node, empty without a key directory.
     */
    [[nodiscard]] std::string getServerKey() const;

    /*
     * Get the counters of the node, from any thread.
     */
    [[nodiscard]] RoomServerStatistics getRoomServerStatistics() const;

protected:
    /*
     * Load the keys, bind the ROUTER, connect to the lobby, bind the PAIR and start the simulation.
     */
    [[nodiscard]] bool openSockets(Reactor::Reactor &reactor) final;

    /*
     * Kick every session with ROOM_CLOSED, stop the simulation and close the sockets.
     */
    void closeSockets() final;

    /*
     * Handle a message of a player, of the lobby or of the simulation.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Find silent sessions, expire lost seats and old ticket nonces and bans, and report to the lobby.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

private:
    /*
     * Handle one envelope of a player connection, a join names its session and every other message the connection.
     */
    void handlePlayerMessage(const std::string &routingId, const Envelope::Envelope &envelope);

    /*
     * Check a join and hand it to the simulation, or answer it at once with a refusal or a resume.
     */
    void handleJoin(const std::string &routingId, const Envelope::Envelope &envelope);

    /*
     * Check a ticket for the node and the room, get the status of the check and the token of the ticket.
     * A node without a ticket key accepts every join and leaves the token empty.
     */
    [[nodiscard]] ArenaDefinitions::ArenaStatusType getTicketStatus(
        const std::vector<uint8_t> &ticket,
        uint32_t roomId,
        const std::string &name,
        TokenAuthority::Token &token);

    /*
     * Handle one command of the simulation.
     */
    void handleSimulationCommand(std::vector<zmq::message_t> &frames);

    /*
     * Send an envelope to the connection of a session, count the session as gone when it has none.
     */
    void sendToSession(const std::string &sessionId,
                       uint16_t messageType,
                       uint64_t requestId,
                       const std::vector<uint8_t> &body);

    /*
     * Send an envelope to a connection, count the connection as gone when it is.
     */
    void sendToPeer(const std::string &routingId,
                    uint16_t messageType,
                    uint64_t requestId,
                    const std::vector<uint8_t> &body);

    /*
     * Send a KICK to a session, free its seat and ban its name for a cheating reason.
     */
    void kickSession(const std::string &sessionId,
                     ArenaDefinitions::KickReasonType kickReasonType,
                     std::string_view text);

    /*
     * Send the node report with the latest load of the simulation to the lobby.
     */
    void sendNodeReport();

    /*
     * Answer a join on its connection with a refusal.
     */
    void sendJoinRefusal(const std::string &routingId,
                         uint64_t requestId,
                         ArenaDefinitions::ArenaStatusType arenaStatusType);

    /*
     * Answer a message that can not be used on its connection with an error response.
     */
    void sendErrorResponse(const std::string &routingId,
                           Definitions::MessageStatusType messageStatusType,
                           uint64_t requestId);

    /*
     * Send one command over the PAIR to the simulation, a command that does not fit is dropped and warned about.
     * The PAIR never blocks the network thread, so the caller undoes what a dropped command would have started.
     */
    [[nodiscard]] bool sendCommand(ArenaDefinitions::SimulationCommandType simulationCommandType,
                                   const std::vector<uint8_t> &body);

    /*
     * Send the LEAVE of a seat to the simulation, a LEAVE that finds the PAIR full is kept for the next pass.
     * A lost LEAVE would leave the player standing in its room, the simulation keeps the seat until it hears.
     */
    void sendLeave(uint32_t roomId, uint16_t entityId);

    /*
     * Send the kept LEAVEs again in the order of their seats, until the PAIR is full again.
     */
    void sendUnsentLeaves();

    /*
     * Forget a session with its connection, heartbeat, rate limit and seat.
     */
    void removeSession(const std::string &sessionId);

    /*
     * Give a session the connection of its latest join, the connection speaks for this session only.
     * The old connection of the session is forgotten and another session of the connection loses it.
     */
    void setSessionPeer(const std::string &sessionId, const std::string &routingId);

    /*
     * Hand a join to the simulation with a new join token, the answer finds the session again.
     * A join that can not be handed over is refused with NODE_FULL and frees its session and nonce.
     */
    void sendJoinCommand(const std::string &sessionId,
                         const std::string &name,
                         uint32_t roomId,
                         const std::vector<uint8_t> &nonce);

    /*
     * Resume a known session that joins again, the simulation answers with the seat.
     */
    void resumeSession(const std::string &sessionId, const Envelope::Envelope &envelope);

    /*
     * Handle the answer of the simulation to a join.
     */
    void handleJoined(const zmq::message_t &frame);

    /*
     * Handle the order of the simulation to end the session of a seat that it freed already.
     */
    void handleKick(const zmq::message_t &frame);

    /*
     * Refuse the joins that the simulation did not answer in time, a rejoin is only forgotten.
     */
    void removeStalledJoins(std::chrono::milliseconds currentTime);

    /*
     * Forget the ticket nonces whose tickets expired, a ticket can not be used after its expiry anyway.
     */
    void removeExpiredNonces(std::chrono::milliseconds wallTime);

    /*
     * Forget the bans that ended.
     */
    void removeEndedBans(std::chrono::milliseconds currentTime);

    /*
     * Forward an input envelope or a NACK of a session to the simulation.
     */
    void forwardToSimulation(Session &session, const Envelope::Envelope &envelope);

    /*
     * Count a message dropped by the rate limit and kick the session of a sustained flood.
     */
    void setRateLimited(const std::string &sessionId, std::chrono::milliseconds currentTime);

    /*
     * Ban a name for the ban period, the list stays within its bound.
     */
    void setBanned(const std::string &name, std::chrono::milliseconds currentTime);

    /*
     * Count one more event of the network thread.
     */
    void addCount(uint64_t RoomServerStatistics::*counter);

    /*
     * Make the session count of the statistics follow the table of sessions.
     */
    void setSessionCount();

private:
    const RoomSimulation::RoomNodeConfiguration roomNodeConfiguration; // configuration of the node
    const std::string pairEndpoint;                // inproc endpoint of the simulation PAIR
    Socket::Socket commandSocket;                  // ROUTER of the player sessions
    Socket::Socket lobbySocket;                    // DEALER to the lobby
    Socket::Socket pairSocket;                     // PAIR to the simulation
    RoomSimulation::RoomSimulation roomSimulation; // simulation thread of the node
    std::unique_ptr<TokenAuthority::TokenAuthority>
        tokenAuthority; // checker of the tickets, empty for open rooms
    HeartbeatTracker::HeartbeatTracker heartbeatTracker; // last message of every session
    std::map<std::string, Session> sessions;             // sessions by session id
    std::map<std::string, std::string> peerSessions; // session id of every connection by routing id
    std::map<uint64_t, std::string> seatSessions;    // session id of every seat by room and entity
    std::map<std::string, std::unique_ptr<RateLimiter::RateLimiter>>
        rateLimiters; // rate limit of every session
    std::map<std::vector<uint8_t>, std::chrono::milliseconds>
        usedTicketNonces; // used nonces until their expiry
    std::map<std::string, std::chrono::milliseconds>
        bannedNames;                              // banned names until the end of the ban
    std::string serverPublicKey;                  // Z85 CURVE public key, empty for NULL
    std::string serverSecretKey;                  // Z85 CURVE secret key, never logged
    std::map<uint64_t, PendingJoin> pendingJoins; // joins that wait for the simulation by token
    std::set<std::pair<uint32_t, uint16_t>> unsentLeaves; // seats whose LEAVE found the PAIR full
    uint64_t nextJoinToken;                               // token of the next join
    std::chrono::milliseconds nextPurgeTime;  // time of the next purge of nonces and bans
    ArenaMessages::NodeStatus reportedStatus; // latest load and rooms of the simulation
    bool statusReported;                      // simulation reported at least once
    bool reportFailing; // latest node report could not be sent, warned about once
    std::chrono::milliseconds nextReportTime;  // time of the next node report
    size_t commandIndex;                       // reactor index of the ROUTER
    size_t lobbyIndex;                         // reactor index of the DEALER
    size_t pairIndex;                          // reactor index of the PAIR
    mutable std::mutex statisticsMutex;        // lock of the endpoints and the statistics
    std::string boundCommandEndpoint;          // bound command endpoint
    RoomServerStatistics roomServerStatistics; // counters of the network thread
};

} // namespace netcom::RoomServer

#endif // NETCOM_ROOM_SERVER_H
