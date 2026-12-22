#ifndef NETCOM_ARENA_MESSAGES_H
#define NETCOM_ARENA_MESSAGES_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../../../core/include/Definitions.h"
#include "../../../message/include/ControlMessages.h"
#include "../include/ArenaDefinitions.h"

namespace netcom::ArenaMessages {

/*
 * State of one entity as the wire carries it, ten bytes in a packed entity block with quantised positions.
 */
struct EntityState
{
    uint16_t entityId = 0; // id of the entity in its room
    ArenaDefinitions::EntityKindType entityKindType
        = ArenaDefinitions::EntityKindType::UNKNOWN; // kind of the entity
    uint16_t positionX = 0;                          // quantised position from west to east
    uint16_t positionY = 0;                          // quantised position from north to south
    ArenaDefinitions::DirectionType directionType
        = ArenaDefinitions::DirectionType::UNKNOWN; // facing of the entity
    uint8_t health = 0;                             // health of a player, zero for the other kinds
    uint8_t entityFlags = 0; // ENTITY_ALIVE, ENTITY_FIRING and ENTITY_HIT bits
};

/*
 * Change of one entity against a keyframe, the change mask names the fields of the state that the wire carries.
 */
struct EntityChange
{
    uint16_t entityId = 0; // id of the changed entity
    uint8_t changeMask
        = 0; // CHANGE_KIND, CHANGE_POSITION, CHANGE_FACING, CHANGE_HEALTH, CHANGE_FLAGS, CHANGE_REMOVED
    EntityState entityState; // fields that the change mask names, the others stay zero
};

/*
 * Player of a roster with its public name and score.
 */
struct RosterEntry
{
    uint16_t entityId = 0; // entity id of the player
    std::string name;      // name of the player
    uint32_t score = 0;    // hits of the player in this match
};

/*
 * Answer of a room to a join.
 */
struct JoinResult
{
    ArenaDefinitions::ArenaStatusType arenaStatusType
        = ArenaDefinitions::ArenaStatusType::UNKNOWN; // answer to the join
    uint32_t roomId = 0;                              // room of the seat
    uint16_t entityId = 0;                            // entity of the player, zero without a seat
    uint64_t tick = 0;                                // room tick at the answer
    std::chrono::milliseconds tickPeriod
        = std::chrono::milliseconds::zero(); // simulated time of one tick
    uint64_t seed = 0;            // seed of the map, so the client draws and predicts the walls
    std::string snapshotEndpoint; // snapshot PUB of the room node
    bool resumed = false;         // lost session took its seat back
};

/*
 * Answer of the lobby to a match request.
 */
struct MatchResult
{
    ArenaDefinitions::ArenaStatusType arenaStatusType
        = ArenaDefinitions::ArenaStatusType::UNKNOWN; // answer to the match request
    uint32_t roomId = 0;                              // room of the seat
    uint32_t nodeId = 0;                              // room node of the room
    std::string commandEndpoint;                      // command ROUTER of the room node
    std::string snapshotEndpoint;                     // snapshot PUB of the room node
    std::string serverKey;       // Z85 CURVE public key of the room node, empty without CURVE
    std::vector<uint8_t> ticket; // bytes of the join ticket, empty for open rooms
    bool replaced = false;       // seat replaces one on a room node that died
};

/*
 * Room of a node report with the names of its players.
 */
struct NodeRoom
{
    uint32_t roomId = 0;                  // id of the room
    std::vector<std::string> playerNames; // names of the seated players, lost ones included
};

/*
 * Load and rooms of a room node, its heartbeat to the lobby.
 */
struct NodeStatus
{
    uint32_t nodeId = 0;             // number of the room node
    std::string commandEndpoint;     // command ROUTER of the node
    std::string snapshotEndpoint;    // snapshot PUB of the node
    std::string spectatorEndpoint;   // spectator XPUB of the node
    std::string serverKey;           // Z85 CURVE public key of the node, empty without CURVE
    uint32_t capacity = 0;           // rooms that the node can still open
    uint32_t playerCount = 0;        // seated players of every room
    uint32_t tickTimeP99 = 0;        // 99th percentile of the tick time in microseconds
    std::vector<NodeRoom> nodeRooms; // open rooms of the node
    std::vector<uint8_t> token;      // node token of the ticket key, bound to the endpoints
};

/*
 * Get the wire form of a position in world units: a quantum step, clamped to 0 and 65535.
 * The error of a position inside the map is at most half a quantum.
 */
[[nodiscard]] uint16_t getQuantisedPosition(int32_t position);

/*
 * Get the position in world units of a quantised position, the centre of its quantum.
 */
[[nodiscard]] int32_t getPosition(uint16_t quantisedPosition);

/*
 * Get the packed entity block of the states, ten bytes per entity in network byte order.
 * Get no bytes when a state holds a kind or a direction outside its type.
 */
[[nodiscard]] std::vector<uint8_t> getEntityBlockBytes(const std::vector<EntityState> &entityStates);

/*
 * Read a packed entity block, get false for a size that is no multiple of ten or a field outside its type.
 * The ids must rise strictly, so a block never names an entity twice.
 */
[[nodiscard]] bool readEntityBlock(const uint8_t *data,
                                   size_t size,
                                   std::vector<EntityState> &entityStates);

/*
 * Get the packed changes: id, change mask and the fields that the mask names in the block order.
 * Get no bytes when a change mask holds a bit that is not defined.
 */
[[nodiscard]] std::vector<uint8_t> getEntityChangeBytes(
    const std::vector<EntityChange> &entityChanges);

/*
 * Read packed changes, get false for a truncated change, an undefined mask bit or ids that do not rise.
 */
[[nodiscard]] bool readEntityChanges(const uint8_t *data,
                                     size_t size,
                                     std::vector<EntityChange> &entityChanges);

/*
 * Get the public topic of a room, its prefix, the room id and the terminator, such as room.9.
 */
[[nodiscard]] std::string getRoomTopic(uint32_t roomId);

/*
 * Get the spectator topic of a room, such as spectate.9.
 */
[[nodiscard]] std::string getSpectatorTopic(uint32_t roomId);

/*
 * Read the room id of a room or spectator topic, get false for another prefix or a malformed id.
 */
[[nodiscard]] bool readTopicRoomId(std::string_view topic,
                                   std::string_view prefix,
                                   uint32_t &roomId);

/*
 * Get the audience of a join ticket for a room of a node, such as arena.node.2.room.9.
 */
[[nodiscard]] std::string getTicketAudience(uint32_t nodeId, uint32_t roomId);

/*
 * Get the subject of the token of a node report, such as node.2.
 */
[[nodiscard]] std::string getNodeSubject(uint32_t nodeId);

/*
 * Get whether a player name is valid: 1 to 16 letters, digits, minus or underscore.
 */
[[nodiscard]] bool getNameValid(std::string_view name);

/*
 * Get whether a datagram of a group and a payload fits into the UDP buffer of libzmq 4.3.5.
 * A RADIO puts the group length, the group and the payload into one buffer of 8192 bytes and checks nothing.
 * A group has at most 127 bytes, a longer one over udp aborts a DISH of libzmq 4.3.5 on x86-64.
 */
[[nodiscard]] bool getDatagramSizeAllowed(size_t groupSize, size_t payloadSize);

class JoinRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request of a player for a seat in a room, in map form: arena version, room id, name, ticket and session id.
     * The session id is the secret of the session, a join with it moves the session to the connection of the join.
     * A request of another arena version is still read, so the room can answer UNSUPPORTED_VERSION.
     * Unknown keys are ignored for later versions, a missing key or a session id of another size is malformed.
     */
    explicit JoinRequest(uint8_t version,
                         uint32_t roomId,
                         std::string_view name,
                         const std::vector<uint8_t> &ticket,
                         const std::vector<uint8_t> &sessionId);
    explicit JoinRequest(const uint8_t *data, size_t size);
    ~JoinRequest() = default;

    // default copy constructor and copy assignment operator
    JoinRequest(const JoinRequest &) = default;
    JoinRequest &operator=(const JoinRequest &) = default;

    // default move constructor and move assignment operator
    JoinRequest(JoinRequest &&) = default;
    JoinRequest &operator=(JoinRequest &&) = default;

public:
    /*
     * Get the arena version of the player.
     */
    [[nodiscard]] uint8_t getVersion() const;

    /*
     * Get the room id.
     */
    [[nodiscard]] uint32_t getRoomId() const;

    /*
     * Get the name of the player.
     */
    [[nodiscard]] std::string getName() const;

    /*
     * Get the ticket bytes, empty for an open room.
     */
    [[nodiscard]] const std::vector<uint8_t> &getTicket() const;

    /*
     * Get the session id, never logged or published.
     */
    [[nodiscard]] const std::vector<uint8_t> &getSessionId() const;

private:
    uint8_t version;                // arena version of the player
    uint32_t roomId;                // room id
    std::string name;               // name of the player
    std::vector<uint8_t> ticket;    // ticket bytes, empty for none
    std::vector<uint8_t> sessionId; // session id of SESSION_ID_SIZE random bytes
};

class JoinResponse final : public ControlMessages::GenericMessage
{
public:
    /*
     * Answer of a room to a join, in map form.
     */
    explicit JoinResponse(const JoinResult &joinResult);
    explicit JoinResponse(const uint8_t *data, size_t size);
    ~JoinResponse() = default;

    // default copy constructor and copy assignment operator
    JoinResponse(const JoinResponse &) = default;
    JoinResponse &operator=(const JoinResponse &) = default;

    // default move constructor and move assignment operator
    JoinResponse(JoinResponse &&) = default;
    JoinResponse &operator=(JoinResponse &&) = default;

public:
    /*
     * Get the answer to the join.
     */
    [[nodiscard]] const JoinResult &getJoinResult() const;

private:
    JoinResult joinResult; // answer to the join
};

class InputMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Intent of a player for a tick, in array form: input sequence, target tick and input flags.
     * The client never sends a position, the room simulates the result.
     */
    explicit InputMessage(uint64_t sequence, uint64_t tick, uint8_t inputFlags);
    explicit InputMessage(const uint8_t *data, size_t size);
    ~InputMessage() = default;

    // default copy constructor and copy assignment operator
    InputMessage(const InputMessage &) = default;
    InputMessage &operator=(const InputMessage &) = default;

    // default move constructor and move assignment operator
    InputMessage(InputMessage &&) = default;
    InputMessage &operator=(InputMessage &&) = default;

public:
    /*
     * Get the input sequence, one more than the previous input of the session.
     */
    [[nodiscard]] uint64_t getSequence() const;

    /*
     * Get the room tick that the input is meant for.
     */
    [[nodiscard]] uint64_t getTick() const;

    /*
     * Get the input flags.
     */
    [[nodiscard]] uint8_t getInputFlags() const;

private:
    uint64_t sequence;  // input sequence
    uint64_t tick;      // target tick
    uint8_t inputFlags; // input flags
};

class KeyframeMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Full state of a channel at a tick, in array form: tick, acknowledged input sequence and packed entity block.
     * The room and spectator channels carry zero as acknowledged sequence, a player channel its last applied input.
     */
    explicit KeyframeMessage(uint64_t tick,
                             uint64_t acknowledgedSequence,
                             const std::vector<EntityState> &entityStates);
    explicit KeyframeMessage(const uint8_t *data, size_t size);
    ~KeyframeMessage() = default;

    // default copy constructor and copy assignment operator
    KeyframeMessage(const KeyframeMessage &) = default;
    KeyframeMessage &operator=(const KeyframeMessage &) = default;

    // default move constructor and move assignment operator
    KeyframeMessage(KeyframeMessage &&) = default;
    KeyframeMessage &operator=(KeyframeMessage &&) = default;

public:
    /*
     * Get the tick of the state.
     */
    [[nodiscard]] uint64_t getTick() const;

    /*
     * Get the last input sequence that the room applied for the player, zero on a public channel.
     */
    [[nodiscard]] uint64_t getAcknowledgedSequence() const;

    /*
     * Get the entity states in rising id order.
     */
    [[nodiscard]] const std::vector<EntityState> &getEntityStates() const;

private:
    uint64_t tick;                         // tick of the state
    uint64_t acknowledgedSequence;         // last applied input sequence, zero on a public channel
    std::vector<EntityState> entityStates; // entity states in rising id order
};

class DeltaMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Changes of a channel against its latest keyframe, in array form.
     * The fields are the tick, the keyframe tick, the acknowledged sequence and the packed changes.
     */
    explicit DeltaMessage(uint64_t tick,
                          uint64_t baseTick,
                          uint64_t acknowledgedSequence,
                          const std::vector<EntityChange> &entityChanges);
    explicit DeltaMessage(const uint8_t *data, size_t size);
    ~DeltaMessage() = default;

    // default copy constructor and copy assignment operator
    DeltaMessage(const DeltaMessage &) = default;
    DeltaMessage &operator=(const DeltaMessage &) = default;

    // default move constructor and move assignment operator
    DeltaMessage(DeltaMessage &&) = default;
    DeltaMessage &operator=(DeltaMessage &&) = default;

public:
    /*
     * Get the tick of the state that the changes lead to.
     */
    [[nodiscard]] uint64_t getTick() const;

    /*
     * Get the tick of the keyframe that the changes apply to.
     */
    [[nodiscard]] uint64_t getBaseTick() const;

    /*
     * Get the last input sequence that the room applied for the player, zero on a public channel.
     */
    [[nodiscard]] uint64_t getAcknowledgedSequence() const;

    /*
     * Get the changes in rising id order.
     */
    [[nodiscard]] const std::vector<EntityChange> &getEntityChanges() const;

private:
    uint64_t tick;                 // tick of the resulting state
    uint64_t baseTick;             // tick of the keyframe
    uint64_t acknowledgedSequence; // last applied input sequence, zero on a public channel
    std::vector<EntityChange> entityChanges; // changes in rising id order
};

class NackMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request of a player for a keyframe of a channel whose keyframe it lacks, in array form: channel and last tick held.
     */
    explicit NackMessage(ArenaDefinitions::ChannelType channelType, uint64_t lastTick);
    explicit NackMessage(const uint8_t *data, size_t size);
    ~NackMessage() = default;

    // default copy constructor and copy assignment operator
    NackMessage(const NackMessage &) = default;
    NackMessage &operator=(const NackMessage &) = default;

    // default move constructor and move assignment operator
    NackMessage(NackMessage &&) = default;
    NackMessage &operator=(NackMessage &&) = default;

public:
    /*
     * Get the channel that lacks its keyframe.
     */
    [[nodiscard]] ArenaDefinitions::ChannelType getChannelType() const;

    /*
     * Get the last tick of the channel that the player holds, zero for none.
     */
    [[nodiscard]] uint64_t getLastTick() const;

private:
    ArenaDefinitions::ChannelType channelType; // channel without its keyframe
    uint64_t lastTick;                         // last tick held
};

class KickMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * End of a session by the room, in map form: reason and a text for the player.
     */
    explicit KickMessage(ArenaDefinitions::KickReasonType kickReasonType, std::string_view text);
    explicit KickMessage(const uint8_t *data, size_t size);
    ~KickMessage() = default;

    // default copy constructor and copy assignment operator
    KickMessage(const KickMessage &) = default;
    KickMessage &operator=(const KickMessage &) = default;

    // default move constructor and move assignment operator
    KickMessage(KickMessage &&) = default;
    KickMessage &operator=(KickMessage &&) = default;

public:
    /*
     * Get the reason of the kick.
     */
    [[nodiscard]] ArenaDefinitions::KickReasonType getKickReasonType() const;

    /*
     * Get the text for the player.
     */
    [[nodiscard]] std::string getText() const;

private:
    ArenaDefinitions::KickReasonType kickReasonType; // reason of the kick
    std::string text;                                // text for the player
};

class LeaveMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Leave of a player, an empty array, the room frees the seat at once instead of waiting for the session expiry.
     */
    LeaveMessage();
    explicit LeaveMessage(const uint8_t *data, size_t size);
    ~LeaveMessage() = default;

    // default copy constructor and copy assignment operator
    LeaveMessage(const LeaveMessage &) = default;
    LeaveMessage &operator=(const LeaveMessage &) = default;

    // default move constructor and move assignment operator
    LeaveMessage(LeaveMessage &&) = default;
    LeaveMessage &operator=(LeaveMessage &&) = default;
};

class RosterMessage final : public ControlMessages::GenericMessage
{
public:
    /*
     * Names and scores of the players of a room, in map form, published on the room topic when they change.
     */
    explicit RosterMessage(uint64_t tick, const std::vector<RosterEntry> &rosterEntries);
    explicit RosterMessage(const uint8_t *data, size_t size);
    ~RosterMessage() = default;

    // default copy constructor and copy assignment operator
    RosterMessage(const RosterMessage &) = default;
    RosterMessage &operator=(const RosterMessage &) = default;

    // default move constructor and move assignment operator
    RosterMessage(RosterMessage &&) = default;
    RosterMessage &operator=(RosterMessage &&) = default;

public:
    /*
     * Get the tick of the roster.
     */
    [[nodiscard]] uint64_t getTick() const;

    /*
     * Get the players in rising entity id order.
     */
    [[nodiscard]] const std::vector<RosterEntry> &getRosterEntries() const;

private:
    uint64_t tick;                          // tick of the roster
    std::vector<RosterEntry> rosterEntries; // players in rising entity id order
};

class MatchRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request of a player for a room at the lobby, in map form: arena version, name and the room that it lost.
     */
    explicit MatchRequest(uint8_t version, std::string_view name, uint32_t previousRoomId);
    explicit MatchRequest(const uint8_t *data, size_t size);
    ~MatchRequest() = default;

    // default copy constructor and copy assignment operator
    MatchRequest(const MatchRequest &) = default;
    MatchRequest &operator=(const MatchRequest &) = default;

    // default move constructor and move assignment operator
    MatchRequest(MatchRequest &&) = default;
    MatchRequest &operator=(MatchRequest &&) = default;

public:
    /*
     * Get the arena version of the player.
     */
    [[nodiscard]] uint8_t getVersion() const;

    /*
     * Get the name of the player.
     */
    [[nodiscard]] std::string getName() const;

    /*
     * Get the room that the player lost, zero for a first request.
     */
    [[nodiscard]] uint32_t getPreviousRoomId() const;

private:
    uint8_t version;         // arena version of the player
    std::string name;        // name of the player
    uint32_t previousRoomId; // room that the player lost, zero for none
};

class MatchResponse final : public ControlMessages::GenericMessage
{
public:
    /*
     * Answer of the lobby to a match request, in map form.
     */
    explicit MatchResponse(const MatchResult &matchResult);
    explicit MatchResponse(const uint8_t *data, size_t size);
    ~MatchResponse() = default;

    // default copy constructor and copy assignment operator
    MatchResponse(const MatchResponse &) = default;
    MatchResponse &operator=(const MatchResponse &) = default;

    // default move constructor and move assignment operator
    MatchResponse(MatchResponse &&) = default;
    MatchResponse &operator=(MatchResponse &&) = default;

public:
    /*
     * Get the answer to the match request.
     */
    [[nodiscard]] const MatchResult &getMatchResult() const;

private:
    MatchResult matchResult; // answer to the match request
};

class NodeReport final : public ControlMessages::GenericMessage
{
public:
    /*
     * Heartbeat of a room node to the lobby with its endpoints, load and rooms, in map form.
     */
    explicit NodeReport(const NodeStatus &nodeStatus);
    explicit NodeReport(const uint8_t *data, size_t size);
    ~NodeReport() = default;

    // default copy constructor and copy assignment operator
    NodeReport(const NodeReport &) = default;
    NodeReport &operator=(const NodeReport &) = default;

    // default move constructor and move assignment operator
    NodeReport(NodeReport &&) = default;
    NodeReport &operator=(NodeReport &&) = default;

public:
    /*
     * Get the load and the rooms of the node.
     */
    [[nodiscard]] const NodeStatus &getNodeStatus() const;

private:
    NodeStatus nodeStatus; // load and rooms of the node
};

} // namespace netcom::ArenaMessages

#endif // NETCOM_ARENA_MESSAGES_H
