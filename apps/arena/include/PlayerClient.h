#ifndef NETCOM_PLAYER_CLIENT_H
#define NETCOM_PLAYER_CLIENT_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../core/include/RetryPolicy.h"
#include "../../../core/include/RetryReport.h"
#include "../../../message/include/Envelope.h"
#include "../../../patterns/include/RequestClient.h"
#include "../../../patterns/include/RequestHandler.h"
#include "../../../security/include/CurveKeyPair.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Poller.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/ReactorHandler.h"
#include "../../../transport/include/Socket.h"
#include "../../../transport/include/SocketOptions.h"
#include "../../common/include/Terminal.h"
#include "../include/ArenaDefinitions.h"
#include "../include/ArenaMessages.h"
#include "../include/ArenaView.h"
#include "../include/InputQueue.h"
#include "../include/World.h"

namespace netcom::PlayerClient {

/*
 * Configuration of a player client, the options of netcom_arena_player.
 */
struct PlayerConfiguration
{
    std::string name;          // name of the player
    std::string roomEndpoint;  // command endpoint of a room node, empty with a lobby
    std::string lobbyEndpoint; // endpoint of the lobby, empty with a room
    uint32_t roomId = 0;       // room of a join without lobby, zero for any room of the node
    std::string
        keyDirectory; // directory with the public keys arena_lobby and arena_room, empty for NULL
    bool prediction = true; // predict the own player from the unacknowledged inputs
    bool interpolation
        = true; // draw the others INTERPOLATION_DELAY_MSEC in the past between two snapshots
    bool interactive = false; // read the keys and draw the frames on the terminal
    bool automaticInput
        = true;            // send the held input flags once per tick, bots with a cheat turn it off
    std::string tracePath; // CSV file of the positions of every frame, empty for none
    uint32_t seed = 1;     // seed of the retry jitter
};

/*
 * Counters and state of a player client for the overlay, the bots and the tests.
 */
struct PlayerStatistics
{
    ArenaDefinitions::ClientStateType clientStateType
        = ArenaDefinitions::ClientStateType::UNKNOWN; // state of the client
    uint32_t roomId = 0;                              // room of the seat
    uint16_t entityId = 0;                            // entity of the player
    uint64_t serverTick = 0;                          // tick of the newest snapshot
    std::chrono::milliseconds roundTripTime
        = std::chrono::milliseconds::zero(); // time from an input to its acknowledgement
    uint64_t sentInputCount = 0;             // inputs sent
    uint64_t acknowledgedSequence = 0;       // newest input that the room applied
    uint64_t keyframeCount = 0;              // keyframes received on every channel
    uint64_t deltaCount = 0;                 // deltas received on every channel
    uint64_t nackCount = 0;                  // NACKs sent
    uint64_t receivedByteCount = 0;          // bytes of every received frame
    uint64_t bytesPerSecond = 0;             // received bytes of the last second
    uint64_t correctionCount = 0;            // reconciliations that moved the own player
    int32_t correctionDistance = 0;          // distance of the latest correction in world units
    uint64_t rejoinCount = 0;                // rejoins after a loss
    ArenaDefinitions::ArenaStatusType arenaStatusType
        = ArenaDefinitions::ArenaStatusType::UNKNOWN; // answer of the latest join or match
    ArenaDefinitions::KickReasonType kickReasonType
        = ArenaDefinitions::KickReasonType::UNKNOWN; // reason of a kick
};

/*
 * Snapshot of the player view with the time at which it arrived, an entry of the interpolation buffer.
 */
struct TimedSnapshot
{
    uint64_t tick = 0; // tick of the snapshot
    std::chrono::milliseconds receivedTime
        = std::chrono::milliseconds::zero();              // time at which it arrived
    std::vector<ArenaMessages::EntityState> entityStates; // states of the view
};

class PlayerClient final : public ReactorHandler::ReactorHandler,
                           public RequestHandler::RequestHandler
{
public:
    /*
     * Terminal player client of the arena on one reactor: session DEALER, snapshot SUB, keys and frames (added in L101).
     * The session id is 16 random bytes of libsodium in every join, so a join on a new connection resumes the seat.
     * With a lobby the client asks for a room with its name and joins with the ticket of the answer.
     * Keys are read from maintain() without blocking, the terminal is never a poll item.
     * Terminal::readKey reports no key release, a key counts as held for KEY_HOLD_MSEC after its last press.
     * The own player is predicted from the unacknowledged inputs and corrected beyond the reconciliation tolerance.
     * The others are drawn INTERPOLATION_DELAY_MSEC in the past between the two snapshots around that time.
     * A missing keyframe of a channel is NACKed once per keyframe interval, never in a loop.
     * A silent session makes the client rejoin with the RetryPolicy, an exhausted policy gives up with its RetryReport.
     * An EXPIRED kick while playing makes it rejoin too, the room forgets a connection that libzmq replaced.
     * With a lobby, a refused ticket, a full room and a closed room send the client to the lobby for a new room.
     * An input is never for a tick beyond the lead window of the newest snapshot, so a slow room refuses none.
     * Every frame can go to a CSV trace: time, tick, true, received, predicted and rendered positions.
     */
    explicit PlayerClient(Context::Context &context,
                          const Clock::Clock &clock,
                          std::string_view name,
                          const PlayerConfiguration &playerConfiguration);
    ~PlayerClient() final;

    // delete copy constructor and copy assignment operator
    PlayerClient(const PlayerClient &) = delete;
    PlayerClient &operator=(const PlayerClient &) = delete;

    // delete move constructor and move assignment operator
    PlayerClient(PlayerClient &&) = delete;
    PlayerClient &operator=(PlayerClient &&) = delete;

public:
    /*
     * Open the terminal of an interactive client, the trace and the sockets, then ask the lobby or join the room.
     * Get false for a terminal, trace file or socket that can not be opened, the client is then closed and idle again.
     */
    [[nodiscard]] bool start();

    /*
     * Wait up to the timeout for messages and run the timers, the keys and the frame of the client.
     */
    [[nodiscard]] Poller::PollStatusType runOnce(std::chrono::milliseconds timeout);

    /*
     * Hold the input flags for the next ticks, the input of the tests and the bots.
     */
    void setInputFlags(uint8_t newInputFlags);

    /*
     * Send one input for any tick with the next sequence, the path of a cheating bot.
     * Get false when the client is not playing or the send failed.
     */
    [[nodiscard]] bool sendInputForTick(uint64_t tick, uint8_t tickInputFlags);

    /*
     * Send LEAVE to the room and end the session.
     */
    void leave();

    /*
     * Close the sockets, the trace and the terminal; a client that still plays ends as left and stays closed.
     */
    void close();

public:
    /*
     * Get the state of the client.
     */
    [[nodiscard]] ArenaDefinitions::ClientStateType getClientStateType() const;

    /*
     * Get whether the client still plays or tries to, false after a give-up, a kick, a refusal or a leave.
     */
    [[nodiscard]] bool getActive() const;

    /*
     * Get the counters and the state of the client.
     */
    [[nodiscard]] PlayerStatistics getPlayerStatistics() const;

    /*
     * Get the retry report of the latest give-up or failed request, false for none.
     */
    [[nodiscard]] bool getRetryReport(RetryReport::RetryReport &latestRetryReport) const;

    /*
     * Get the tick that the room is at by the estimate of the client.
     */
    [[nodiscard]] uint64_t getEstimatedTick(std::chrono::milliseconds currentTime) const;

    /*
     * Get the own player as the client draws it, predicted when prediction is on, false without a seat.
     */
    [[nodiscard]] bool getOwnEntity(World::Entity &entity) const;

    /*
     * Get the states as the client draws them at the time, interpolated when interpolation is on.
     */
    [[nodiscard]] std::vector<ArenaMessages::EntityState> getRenderedStates(
        std::chrono::milliseconds currentTime) const;

    /*
     * Get the lines of the current frame without escape codes.
     */
    [[nodiscard]] std::vector<std::string> getFrameLines() const;

protected:
    /*
     * Handle a message of the session or a snapshot of the room topic.
     */
    void onReceivedMessage(size_t socketIndex, std::vector<zmq::message_t> &frames) final;

    /*
     * Read the keys, send the input of the tick and the heartbeat, detect a silent room and draw the frame.
     */
    void maintain(std::chrono::milliseconds currentTime) final;

    /*
     * Handle the answer of the lobby to a match request.
     */
    void onReceivedResponse(uint64_t requestId,
                            uint16_t messageType,
                            const std::vector<uint8_t> &body) final;

    /*
     * Handle a match request that the lobby never answered.
     */
    void onReceivedRetryReport(const RetryReport::RetryReport &retryReport) final;

private:
    /*
     * Open the terminal, the trace and the sockets, then ask the lobby or join the room, false on a failure.
     */
    [[nodiscard]] bool openClient();

    /*
     * Open a new session DEALER and send the join with the session id.
     */
    [[nodiscard]] bool joinRoom(std::chrono::milliseconds currentTime);

    /*
     * Handle one envelope of the session.
     */
    void handleSessionMessage(const std::vector<uint8_t> &bytes,
                              std::chrono::milliseconds currentTime);

    /*
     * Handle one envelope of the room topic.
     */
    void handleRoomMessage(const std::vector<uint8_t> &bytes, std::chrono::milliseconds currentTime);

    /*
     * Drop the acknowledged inputs and replay the others on the acknowledged own player.
     */
    void reconcile(const World::Entity &acknowledgedEntity, uint64_t acknowledgedSequence);

    /*
     * Start a rejoin attempt or give up when the retry policy is exhausted.
     */
    void rejoin(std::chrono::milliseconds currentTime);

    /*
     * Read the pressed keys into the held input flags.
     */
    void readKeys(std::chrono::milliseconds currentTime);

    /*
     * Draw the frame and write the trace line.
     */
    void render(std::chrono::milliseconds currentTime);

    /*
     * Handle the answer of the room to a join: seat, refusal or resume.
     */
    void handleJoinResponse(const ArenaMessages::JoinResult &joinResult,
                            std::chrono::milliseconds currentTime);

    /*
     * Apply a keyframe or a delta of a channel to the states of the view and keep the snapshot.
     */
    void handleSnapshot(ArenaDefinitions::ChannelType channelType,
                        const Envelope::Envelope &envelope,
                        std::chrono::milliseconds currentTime);

    /*
     * Start an attempt of the join or of the match request, ask the lobby after the first rejoin attempt.
     */
    void startAttempt(std::chrono::milliseconds currentTime);

    /*
     * End the attempt without an answer, wait for the delay of the retry policy or give up.
     */
    void failAttempt(std::chrono::milliseconds currentTime);

    /*
     * End the session with the state and the text of the overlay.
     */
    void finish(ArenaDefinitions::ClientStateType clientStateType, std::string_view text);

    /*
     * Send the join request of the current endpoints on the session socket.
     */
    [[nodiscard]] bool sendJoin(std::chrono::milliseconds currentTime);

    /*
     * Send one input with the next sequence and keep it until the room acknowledges it.
     */
    [[nodiscard]] bool sendInput(uint64_t tick, uint8_t tickInputFlags, bool predicted);

    /*
     * Send a NACK for the channel unless one went out within the keyframe interval.
     */
    void sendNack(ArenaDefinitions::ChannelType channelType, std::chrono::milliseconds currentTime);

    /*
     * Send the envelope of a message to the room on the session socket without waiting.
     */
    [[nodiscard]] bool sendEnvelope(uint16_t messageType, const std::vector<uint8_t> &body);

    /*
     * Set the CURVE options of the session socket from the key of the room.
     */
    [[nodiscard]] bool setSecurityOptions(SocketOptions::SocketOptions &socketOptions) const;

    /*
     * Write a line of the trace, nothing without a trace file.
     */
    void writeTrace(std::chrono::milliseconds time,
                    std::string_view kind,
                    uint16_t entityId,
                    uint64_t tick,
                    const ArenaMessages::EntityState &entityState);

    /*
     * Get the time of the room in milliseconds that the client clock shows at the time.
     */
    [[nodiscard]] int64_t getRoomTime(std::chrono::milliseconds currentTime) const;

    /*
     * Get the lines of the overlay under the map.
     */
    [[nodiscard]] ArenaView::Overlay getOverlay(std::chrono::milliseconds currentTime) const;

private:
    Context::Context &context;                     // reference for context
    const Clock::Clock &clock;                     // reference for clock
    const std::string name;                        // name of the client in the log lines
    const PlayerConfiguration playerConfiguration; // configuration of the client
    Reactor::Reactor reactor;                      // reactor of the client sockets
    Socket::Socket sessionSocket;                  // DEALER of the session
    Socket::Socket snapshotSocket;                 // SUB of the room topic
    std::unique_ptr<RequestClient::RequestClient>
        lobbyClient;                        // request client of the lobby, empty without one
    Terminal::Terminal terminal;            // terminal of an interactive client
    ArenaView::ArenaView arenaView;         // renderer of the frames
    World::World world;                     // walls of the room and the prediction rule
    RetryPolicy::RetryPolicy retryPolicy;   // backoff of the rejoins
    std::ofstream traceStream;              // CSV trace, closed for none
    std::vector<uint8_t> sessionId;         // session id that every join carries
    ArenaMessages::MatchResult matchResult; // answer of the lobby
    ArenaMessages::JoinResult joinResult;   // answer of the room
    std::vector<ArenaMessages::EntityState> roomKeyframeStates; // states of the latest room keyframe
    std::vector<ArenaMessages::EntityState>
        playerKeyframeStates;                             // states of the latest player keyframe
    uint64_t roomKeyframeTick;                            // tick of the latest room keyframe
    uint64_t playerKeyframeTick;                          // tick of the latest player keyframe
    std::deque<TimedSnapshot> timedSnapshots;             // interpolation buffer of the player view
    std::vector<ArenaMessages::EntityState> publicStates; // newest public states
    std::deque<InputQueue::QueuedInput> pendingInputs; // inputs that the room has not acknowledged
    World::Entity predictedEntity;                     // own player as predicted
    uint8_t inputFlags;                                // held input flags
    uint64_t nextSequence;                             // sequence of the next input
    uint64_t lastInputTick;                            // tick of the latest input sent
    uint32_t attempt;                                  // rejoin attempt, zero while playing
    std::chrono::milliseconds firstAttemptTime;        // time of the first rejoin attempt
    std::chrono::milliseconds nextAttemptTime;         // time of the next rejoin attempt
    std::chrono::milliseconds lastReceivedTime;        // time of the latest message of the room
    std::chrono::milliseconds lastSentTime;            // time of the latest message to the room
    std::chrono::milliseconds nextRenderTime;          // time of the next frame
    std::chrono::milliseconds joinTime;        // time of the join answer, the tick estimate base
    uint64_t lobbyRequestId;                   // request id of the pending match request
    uint64_t secondByteCount;                  // received bytes of the current second
    std::chrono::milliseconds secondStartTime; // start of the current second
    bool retryReportSet;                       // retry report holds a report
    RetryReport::RetryReport retryReport;      // latest retry report
    PlayerStatistics playerStatistics;         // counters and state
    size_t sessionIndex;                       // reactor index of the DEALER
    size_t snapshotIndex;                      // reactor index of the SUB
    size_t lobbyIndex;                         // reactor index of the lobby client
    std::string commandEndpoint;               // command endpoint of the room of the session
    std::string snapshotEndpoint;              // snapshot endpoint of the room of the session
    std::string serverKey;                     // Z85 CURVE key of the room, empty for none
    std::vector<uint8_t> ticket;               // join ticket of the lobby, empty for none
    CurveKeyPair::CurveKeyPair clientKeyPair;  // CURVE pair of the lobby connection
    bool awaitingAnswer;                       // attempt waits for its answer until its deadline
    bool quitRequested;                        // player pressed the key to leave
    uint64_t joinRequestId;                    // request id of the latest join
    uint64_t heartbeatCounter;                 // heartbeats sent
    std::vector<std::string> attemptEndpoints; // endpoints of the attempts for the retry report
    std::deque<std::chrono::milliseconds> pendingSentTimes; // send times of the pending inputs
    std::map<uint8_t, std::chrono::milliseconds> nackTimes; // time of the latest NACK per channel
    std::map<uint8_t, std::chrono::milliseconds> keyExpiryTimes; // time that each held key expires
    bool roomKeyframeHeld;                 // a keyframe of the room channel arrived
    bool playerKeyframeHeld;               // a keyframe of the player channel arrived
    bool joined;                           // join answer gave a seat in this session
    std::string connectedSnapshotEndpoint; // snapshot endpoint that the SUB is connected to
    uint32_t subscribedRoomId;             // room of the subscription of the SUB
    std::string messageText;               // last kick, refusal or give-up text
    std::string rosterText;                // names and scores of the room
    bool socketsWatched;                   // sockets are on the reactor, a restart adds none
    bool lobbyFirst; // next attempt asks the lobby, the room of the session is gone or refused
};

} // namespace netcom::PlayerClient

#endif // NETCOM_PLAYER_CLIENT_H
