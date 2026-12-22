#ifndef NETCOM_ARENA_DEFINITIONS_H
#define NETCOM_ARENA_DEFINITIONS_H

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "../../../core/include/Definitions.h"

namespace netcom::ArenaDefinitions {

constexpr uint8_t ARENA_PROTOCOL_VERSION = 1; // version of the arena messages that this build speaks
constexpr uint8_t MINIMUM_ARENA_PROTOCOL_VERSION = 1; // oldest arena version that a room still serves

constexpr uint16_t MINIMUM_ARENA_MESSAGE_TYPE = 0x0400; // lowest message type of the arena range
constexpr uint16_t MAXIMUM_ARENA_MESSAGE_TYPE = 0x04FF; // highest message type of the arena range

constexpr size_t INPUT_FIELD_COUNT = 3;        // fields of an input array
constexpr size_t KEYFRAME_FIELD_COUNT = 3;     // fields of a keyframe array
constexpr size_t DELTA_FIELD_COUNT = 4;        // fields of a delta array
constexpr size_t NACK_FIELD_COUNT = 2;         // fields of a NACK array
constexpr size_t LEAVE_FIELD_COUNT = 0;        // fields of a leave array
constexpr size_t ROSTER_ENTRY_FIELD_COUNT = 3; // fields of one player of a roster
constexpr size_t NODE_ROOM_FIELD_COUNT = 2;    // fields of one room of a node report
constexpr size_t NODE_ENDPOINT_COUNT
    = 3; // endpoints of a node report: command, snapshot and spectator
constexpr size_t MAXIMUM_MESSAGE_MAP_SIZE
    = 8; // keys of a map form message, within the small limit build

constexpr size_t ENTITY_BLOCK_SIZE = 10;        // bytes of one entity in a packed entity block
constexpr size_t ENTITY_CHANGE_HEADER_SIZE = 3; // bytes of the id and the change mask of one change

constexpr uint8_t CHANGE_KIND = 0x01;     // change mask bit of a new entity or a changed kind
constexpr uint8_t CHANGE_POSITION = 0x02; // change mask bit of a moved entity
constexpr uint8_t CHANGE_FACING = 0x04;   // change mask bit of a turned entity
constexpr uint8_t CHANGE_HEALTH = 0x08;   // change mask bit of a changed health
constexpr uint8_t CHANGE_FLAGS = 0x10;    // change mask bit of changed entity flags
constexpr uint8_t CHANGE_REMOVED = 0x80;  // change mask bit of an entity that is gone
constexpr uint8_t CHANGE_MASK = 0x9F;     // every change mask bit that is defined

constexpr uint8_t ENTITY_ALIVE = 0x01;  // entity flag of a living player or an available pickup
constexpr uint8_t ENTITY_FIRING = 0x02; // entity flag of a player that fired in the tick
constexpr uint8_t ENTITY_HIT = 0x04;    // entity flag of a player that was hit in the tick

constexpr uint8_t INPUT_UP = 0x01;        // input flag that moves north
constexpr uint8_t INPUT_DOWN = 0x02;      // input flag that moves south
constexpr uint8_t INPUT_LEFT = 0x04;      // input flag that moves west
constexpr uint8_t INPUT_RIGHT = 0x08;     // input flag that moves east
constexpr uint8_t INPUT_FIRE = 0x10;      // input flag that fires in the facing direction
constexpr uint8_t INPUT_FLAG_MASK = 0x1F; // every input flag that is defined

constexpr std::string_view ROOM_TOPIC_PREFIX = "room."; // topic start of the public room state
constexpr std::string_view SPECTATOR_TOPIC_PREFIX = "spectate."; // topic start of the spectator feed
constexpr std::string_view TOPIC_TERMINATOR = "."; // end of a topic, so room 1 never matches room 10

constexpr std::string_view TICKET_AUDIENCE_PREFIX = "arena.node."; // audience start of a join ticket
constexpr std::string_view TICKET_ROOM_INFIX = ".room."; // audience part before the room id
constexpr std::string_view NODE_TOKEN_AUDIENCE
    = "arena.lobby";                                      // audience of the token of a node report
constexpr std::string_view NODE_SUBJECT_PREFIX = "node."; // subject start of a node token

constexpr std::string_view LOBBY_KEY_NAME = "arena_lobby"; // key file name of the lobby CURVE key pair
constexpr std::string_view ROOM_KEY_NAME = "arena_room"; // key file name of the room CURVE key pair

constexpr std::string_view VERSION_FIELD = "version";            // map key of the arena version
constexpr std::string_view ROOM_FIELD = "room";                  // map key of the room id
constexpr std::string_view NAME_FIELD = "name";                  // map key of the player name
constexpr std::string_view TICKET_FIELD = "ticket";              // map key of the join ticket
constexpr std::string_view SESSION_FIELD = "session";            // map key of the session id
constexpr std::string_view STATUS_FIELD = "status";              // map key of the arena status
constexpr std::string_view PLAYER_FIELD = "player";              // map key of the entity id
constexpr std::string_view TICK_FIELD = "tick";                  // map key of the room tick
constexpr std::string_view TICK_PERIOD_FIELD = "tickPeriod";     // map key of the tick period
constexpr std::string_view SEED_FIELD = "seed";                  // map key of the map seed
constexpr std::string_view RESUMED_FIELD = "resumed";            // map key of a resumed session
constexpr std::string_view REASON_FIELD = "reason";              // map key of the kick reason
constexpr std::string_view TEXT_FIELD = "text";                  // map key of a reason text
constexpr std::string_view PLAYERS_FIELD = "players";            // map key of the roster players
constexpr std::string_view PREVIOUS_ROOM_FIELD = "previousRoom"; // map key of the room before a loss
constexpr std::string_view NODE_FIELD = "node";                  // map key of the node id
constexpr std::string_view COMMAND_ENDPOINT_FIELD
    = "commandEndpoint"; // map key of the command endpoint
constexpr std::string_view SNAPSHOT_ENDPOINT_FIELD
    = "snapshotEndpoint"; // map key of the snapshot endpoint
constexpr std::string_view ENDPOINTS_FIELD
    = "endpoints"; // map key of the command, snapshot and spectator endpoints
constexpr std::string_view SERVER_KEY_FIELD = "serverKey"; // map key of the room CURVE public key
constexpr std::string_view CAPACITY_FIELD = "capacity";    // map key of the room capacity of a node
constexpr std::string_view PLAYER_COUNT_FIELD = "playerCount"; // map key of the player count
constexpr std::string_view TICK_TIME_FIELD = "tickTime";       // map key of the tick time p99 in us
constexpr std::string_view ROOMS_FIELD = "rooms";              // map key of the rooms of a node
constexpr std::string_view TOKEN_FIELD = "token";              // map key of the token of a node
constexpr std::string_view REPLACED_FIELD = "replaced";        // map key of a re-placed player

/*
 * Arena message type, the range of the arena case study above the library range.
 */
enum class ArenaMessageType : uint16_t {
    UNKNOWN = 0x0000,            // unknown arena message type
    JOIN_REQUEST = 0x0401,       // player asks a room for a seat, map form
    JOIN_RESPONSE = 0x0402,      // room answers a join, map form
    INPUT = 0x0403,              // player intent for a tick, array form
    ROOM_KEYFRAME = 0x0404,      // full public state of a room, array form
    ROOM_DELTA = 0x0405,         // public changes against the latest room keyframe, array form
    PLAYER_KEYFRAME = 0x0406,    // full view of one player with its acknowledged input, array form
    PLAYER_DELTA = 0x0407,       // view changes against the latest player keyframe, array form
    NACK = 0x0408,               // player asks for a keyframe of a channel, array form
    KICK = 0x0409,               // room ends a session with a reason, map form
    LEAVE = 0x040A,              // player leaves its room, array form
    ROSTER = 0x040B,             // names and scores of the players of a room, map form
    SPECTATOR_KEYFRAME = 0x040C, // full delayed state of a room for spectators, array form
    MATCH_REQUEST = 0x0410,      // player asks the lobby for a room, map form
    MATCH_RESPONSE = 0x0411,     // lobby answers with a room and a ticket, map form
    NODE_REPORT = 0x0412,        // room node heartbeat with its load and its rooms, map form
};

/*
 * Arena message type to integer.
 */
uint16_t fromArenaMessageType(ArenaMessageType arenaMessageType);

/*
 * Integer to arena message type.
 */
ArenaMessageType toArenaMessageType(uint16_t arenaMessageType);

/*
 * Get arena message type as text.
 */
[[nodiscard]] std::string_view getArenaMessageTypeText(ArenaMessageType arenaMessageType);

/*
 * Entity kind type.
 */
enum class EntityKindType : uint8_t {
    UNKNOWN = 0,    // unknown entity kind
    PLAYER = 1,     // player that moves, fires and takes hits
    PROJECTILE = 2, // projectile that flies until it hits a wall or a player
    PICKUP = 3,     // health pickup that returns after it was taken
};

/*
 * Entity kind type to integer.
 */
uint8_t fromEntityKindType(EntityKindType entityKindType);

/*
 * Integer to entity kind type.
 */
EntityKindType toEntityKindType(uint8_t entityKindType);

/*
 * Get entity kind type as text.
 */
[[nodiscard]] std::string_view getEntityKindTypeText(EntityKindType entityKindType);

/*
 * Direction type, the facing of an entity in eight steps.
 */
enum class DirectionType : uint8_t {
    UNKNOWN = 0,    // unknown direction
    NORTH = 1,      // towards row zero
    NORTH_EAST = 2, // towards row zero and the last column
    EAST = 3,       // towards the last column
    SOUTH_EAST = 4, // towards the last row and the last column
    SOUTH = 5,      // towards the last row
    SOUTH_WEST = 6, // towards the last row and column zero
    WEST = 7,       // towards column zero
    NORTH_WEST = 8, // towards row zero and column zero
};

/*
 * Direction type to integer.
 */
uint8_t fromDirectionType(DirectionType directionType);

/*
 * Integer to direction type.
 */
DirectionType toDirectionType(uint8_t directionType);

/*
 * Get direction type as text.
 */
[[nodiscard]] std::string_view getDirectionTypeText(DirectionType directionType);

/*
 * Arena status type, the answer of a room to a join and of the lobby to a match request.
 */
enum class ArenaStatusType : uint8_t {
    UNKNOWN = 0,             // unknown arena status
    ACCEPTED = 1,            // player got a seat
    RESUMED = 2,             // lost session of the player took its seat again
    ROOM_FULL = 3,           // room has no seat left
    NODE_FULL = 4,           // room node has no room or session left
    UNSUPPORTED_VERSION = 5, // arena version of the player is not served
    TICKET_REQUIRED = 6,     // room needs a ticket of the lobby
    TICKET_INVALID = 7,      // ticket is malformed, forged or for another room
    TICKET_EXPIRED = 8,      // ticket lifetime passed
    TICKET_REUSED = 9,       // ticket was used by another session before
    BANNED = 10,             // player is banned from the room node
    NAME_INVALID = 11,       // name is empty, too long or holds a character that is not allowed
    NO_NODE = 12,            // lobby knows no living room node with space
    RATE_LIMITED = 13,       // player sent requests faster than allowed
};

/*
 * Arena status type to integer.
 */
uint8_t fromArenaStatusType(ArenaStatusType arenaStatusType);

/*
 * Integer to arena status type.
 */
ArenaStatusType toArenaStatusType(uint8_t arenaStatusType);

/*
 * Get arena status type as text.
 */
[[nodiscard]] std::string_view getArenaStatusTypeText(ArenaStatusType arenaStatusType);

/*
 * Kick reason type.
 */
enum class KickReasonType : uint8_t {
    UNKNOWN = 0,     // unknown kick reason
    CHEATING = 1,    // session sent too many rejected inputs
    FLOODING = 2,    // session sent messages faster than its rate limit
    BANNED = 3,      // player was banned by the operator
    ROOM_CLOSED = 4, // room or room node stops
    EXPIRED = 5,     // lost session did not come back in time
};

/*
 * Kick reason type to integer.
 */
uint8_t fromKickReasonType(KickReasonType kickReasonType);

/*
 * Integer to kick reason type.
 */
KickReasonType toKickReasonType(uint8_t kickReasonType);

/*
 * Get kick reason type as text.
 */
[[nodiscard]] std::string_view getKickReasonTypeText(KickReasonType kickReasonType);

/*
 * Channel type, the path that a snapshot takes.
 */
enum class ChannelType : uint8_t {
    UNKNOWN = 0,   // unknown channel
    ROOM = 1,      // public room topic of the snapshot PUB
    PLAYER = 2,    // session of one player on the command ROUTER
    SPECTATOR = 3, // delayed spectator topic of the spectator XPUB
};

/*
 * Channel type to integer.
 */
uint8_t fromChannelType(ChannelType channelType);

/*
 * Integer to channel type.
 */
ChannelType toChannelType(uint8_t channelType);

/*
 * Get channel type as text.
 */
[[nodiscard]] std::string_view getChannelTypeText(ChannelType channelType);

/*
 * Input verdict type, what an input queue made of an input.
 */
enum class InputVerdictType : uint8_t {
    UNKNOWN = 0,       // unknown input verdict
    ACCEPTED = 1,      // input waits for its tick
    MOVED_LATE = 2,    // late input within the lag window moved to the current tick
    DUPLICATE = 3,     // input sequence is not above the last accepted one
    TOO_EARLY = 4,     // input tick lies more than the lead window ahead
    TOO_LATE = 5,      // input lies beyond the lag window, or late on a taken tick
    OVER_RATE = 6,     // tick has an input of the player already
    INVALID_FLAGS = 7, // input holds a flag that is not defined
    QUEUE_FULL = 8,    // queue of the player holds its maximum
};

/*
 * Input verdict type to string.
 */
std::string_view fromInputVerdictType(InputVerdictType inputVerdictType);

/*
 * String to input verdict type.
 */
InputVerdictType toInputVerdictType(std::string_view inputVerdictType);

/*
 * Session state type.
 */
enum class SessionStateType : uint8_t {
    UNKNOWN = 0,  // unknown session state
    JOINING = 1,  // join is checked
    PLAYING = 2,  // session sends inputs and gets snapshots
    LOST = 3,     // session fell silent and its seat waits
    REJOINED = 4, // lost session came back or a playing one joined again
    LEFT = 5,     // session left, was kicked or expired
};

/*
 * Session state type to string.
 */
std::string_view fromSessionStateType(SessionStateType sessionStateType);

/*
 * String to session state type.
 */
SessionStateType toSessionStateType(std::string_view sessionStateType);

/*
 * Client state type, the state of a player client.
 */
enum class ClientStateType : uint8_t {
    UNKNOWN = 0,   // unknown client state
    IDLE = 1,      // client is not started
    MATCHING = 2,  // client asks the lobby for a room
    JOINING = 3,   // client waits for the answer of the room
    PLAYING = 4,   // client sends inputs and gets snapshots
    REJOINING = 5, // client lost the room and tries again with backoff
    GAVE_UP = 6,   // every attempt failed, the retry report tells why
    KICKED = 7,    // room ended the session
    REFUSED = 8,   // room or lobby refused the client for good
    LEFT = 9,      // client left the room
};

/*
 * Client state type to string.
 */
std::string_view fromClientStateType(ClientStateType clientStateType);

/*
 * String to client state type.
 */
ClientStateType toClientStateType(std::string_view clientStateType);

/*
 * Replay record type, the record type of a replay journal.
 */
enum class ReplayRecordType : uint16_t {
    UNKNOWN = 0,       // unknown replay record
    HEADER = 1,        // arena version, room id, seed and tick period
    PLAYER_JOINED = 2, // player entity added at a tick
    PLAYER_LEFT = 3,   // player entity removed at a tick
    TICK_INPUTS = 4,   // inputs that the world got in one tick
    CHECKSUM = 5,      // world checksum after a keyframe tick
    END = 6,           // last tick of the match
};

/*
 * Replay record type to integer.
 */
uint16_t fromReplayRecordType(ReplayRecordType replayRecordType);

/*
 * Integer to replay record type.
 */
ReplayRecordType toReplayRecordType(uint16_t replayRecordType);

/*
 * Get replay record type as text.
 */
[[nodiscard]] std::string_view getReplayRecordTypeText(ReplayRecordType replayRecordType);

/*
 * Simulation command type, the first frame of a message between the network and the simulation thread of a room node.
 */
enum class SimulationCommandType : uint8_t {
    UNKNOWN = 0, // unknown simulation command
    JOIN = 1,    // network thread hands a checked join to the simulation
    INPUT = 2,   // network thread hands an input envelope to the simulation
    LEAVE = 3,   // network thread reports a session that left or was dropped
    NACK = 4,    // network thread hands a NACK envelope to the simulation
    LOST = 5,    // network thread reports a session that fell silent
    RESUME = 6,  // network thread reports a lost session that came back
    SEND = 7,    // simulation asks the network thread to send an envelope to a session
    JOINED = 8,  // simulation answers a join with its status and entity id
    KICK = 9,    // simulation asks the network thread to kick a session
    REPORT = 10, // simulation hands its load and its rooms to the network thread
};

/*
 * Simulation command type to integer.
 */
uint8_t fromSimulationCommandType(SimulationCommandType simulationCommandType);

/*
 * Integer to simulation command type.
 */
SimulationCommandType toSimulationCommandType(uint8_t simulationCommandType);

/*
 * Spectator command type, the first frame of a command of the lobby to its spectator proxy.
 */
enum class SpectatorCommandType : uint8_t {
    UNKNOWN = 0,    // unknown spectator command
    CONNECT = 1,    // connect the upstream to the spectator endpoint of a room node
    DISCONNECT = 2, // disconnect the upstream from the spectator endpoint of a dead room node
};

/*
 * Spectator command type to integer.
 */
uint8_t fromSpectatorCommandType(SpectatorCommandType spectatorCommandType);

/*
 * Integer to spectator command type.
 */
SpectatorCommandType toSpectatorCommandType(uint8_t spectatorCommandType);

/*
 * Bot behaviour type.
 */
enum class BotBehaviourType : uint8_t {
    UNKNOWN = 0,     // unknown bot behaviour
    RANDOM = 1,      // seeded random walk that fires now and then
    SCRIPTED = 2,    // inputs of a script file, tick by tick
    IDLE = 3,        // no input, only heartbeats
    SPEED_HACK = 4,  // cheat that sends inputs for future ticks to move faster
    INPUT_FLOOD = 5, // cheat that sends many inputs per tick
};

/*
 * Bot behaviour type to string.
 */
std::string_view fromBotBehaviourType(BotBehaviourType botBehaviourType);

/*
 * String to bot behaviour type.
 */
BotBehaviourType toBotBehaviourType(std::string_view botBehaviourType);

/*
 * Get whether a message type lies in the arena range.
 */
[[nodiscard]] bool getInArenaRange(uint16_t messageType);

} // namespace netcom::ArenaDefinitions

// check definitions
static_assert(netcom::ArenaDefinitions::MINIMUM_ARENA_MESSAGE_TYPE
                  > netcom::Definitions::MAXIMUM_GENERIC_MESSAGE_TYPE,
              "Arena message types must lie above the library range");
static_assert(netcom::ArenaDefinitions::MINIMUM_ARENA_MESSAGE_TYPE
                  < netcom::ArenaDefinitions::MAXIMUM_ARENA_MESSAGE_TYPE,
              "Arena message type range must not be empty");
static_assert(netcom::ArenaDefinitions::MINIMUM_ARENA_PROTOCOL_VERSION
                  <= netcom::ArenaDefinitions::ARENA_PROTOCOL_VERSION,
              "Minimum arena protocol version must not be above the arena protocol version");
static_assert(netcom::ArenaDefinitions::ENTITY_BLOCK_SIZE == 10,
              "Entity block size must be 10 bytes");

#endif // NETCOM_ARENA_DEFINITIONS_H
