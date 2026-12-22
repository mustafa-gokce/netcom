#ifndef NETCOM_ARENA_SETTINGS_H
#define NETCOM_ARENA_SETTINGS_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Settings.h"

namespace netcom::ArenaSettings {

using namespace std::chrono_literals;

constexpr uint16_t LOBBY_PORT = 5580; // port of the lobby ROUTER of the players and the room nodes
constexpr uint16_t LOBBY_SPECTATOR_PORT = 5585; // port of the spectator XPUB of the lobby proxy
constexpr uint16_t LOBBY_CONTROL_PORT = 5610;   // port of the control endpoint of the lobby
constexpr uint16_t ROOM_COMMAND_PORT = 5581;    // port of the command ROUTER of room node 1
constexpr uint16_t ROOM_SPECTATOR_PORT = 5586;  // port of the spectator XPUB of room node 1
constexpr uint16_t ROOM_SNAPSHOT_PORT = 5592;   // port of the snapshot PUB of room node 1
constexpr uint16_t ROOM_CONTROL_PORT = 5611;    // port of the control endpoint of room node 1
constexpr uint32_t MAXIMUM_NODE_NUMBER = 4; // highest node number, node N adds N - 1 to every port

constexpr std::chrono::milliseconds TICK_PERIOD_MSEC = 50ms; // simulated time of one tick
constexpr std::chrono::milliseconds TICK_BUDGET_MSEC = 8ms;  // longest step of the rooms of a node
constexpr uint32_t MAXIMUM_CATCH_UP_TICKS = 5;    // ticks that run at once after a late wake-up
constexpr uint32_t KEYFRAME_INTERVAL_TICKS = 20;  // ticks from one keyframe to the next
constexpr uint32_t SPECTATOR_INTERVAL_TICKS = 20; // ticks from one spectator keyframe to the next
constexpr uint32_t SPECTATOR_DELAY_TICKS = 60;    // age of the state that a spectator sees

constexpr int32_t CELL_SIZE = 256;          // world units of one map cell
constexpr int32_t MAP_COLUMN_COUNT = 60;    // map cells from west to east
constexpr int32_t MAP_ROW_COUNT = 20;       // map cells from north to south
constexpr uint32_t WALL_SEGMENT_COUNT = 12; // wall segments that the seed places inside the border
constexpr uint32_t WALL_SEGMENT_SIZE = 6;   // longest wall segment in cells
constexpr uint32_t PICKUP_COUNT = 6;        // health pickups of a map
constexpr int32_t POSITION_QUANTUM = 16;    // world units of one step of a position on the wire

constexpr int32_t PLAYER_SPEED = 64;      // world units that a player moves per tick on each axis
constexpr int32_t PROJECTILE_SPEED = 160; // world units that a projectile moves per tick on each axis
constexpr int32_t PLAYER_HEALTH = 100;    // health of a spawned player
constexpr int32_t PROJECTILE_DAMAGE = 25; // health that a hit takes
constexpr int32_t PICKUP_HEALTH = 50;     // health that a pickup gives, up to the player health
constexpr int32_t PLAYER_RADIUS = 96;     // world units from the centre of a player to its edge
constexpr int32_t HIT_RADIUS = 160;       // distance of a projectile that hits a player
constexpr int32_t PICKUP_RADIUS = 192;    // distance of a player that takes a pickup
constexpr int32_t VIEW_RADIUS = 12 * CELL_SIZE; // distance that a player sees, the interest radius
constexpr uint32_t PROJECTILE_LIFETIME_TICKS = 16; // ticks of a projectile that hits nothing
constexpr uint32_t FIRE_COOLDOWN_TICKS = 5;        // ticks between two shots of a player
constexpr uint32_t RESPAWN_DELAY_TICKS = 40;       // ticks of a dead player before it spawns again
constexpr uint32_t PICKUP_RESPAWN_TICKS = 200;     // ticks of a taken pickup before it returns
constexpr uint32_t ENTITY_ID_REUSE_TICKS
    = 2 * KEYFRAME_INTERVAL_TICKS; // ticks before a freed id returns

constexpr size_t MAXIMUM_PLAYERS_PER_ROOM = 64;      // players of one room
constexpr size_t MAXIMUM_PROJECTILES_PER_PLAYER = 4; // projectiles of one player in flight
constexpr size_t MAXIMUM_ENTITY_COUNT = MAXIMUM_PLAYERS_PER_ROOM
                                            * (1 + MAXIMUM_PROJECTILES_PER_PLAYER)
                                        + PICKUP_COUNT; // entities of one room

constexpr size_t INPUT_QUEUE_SIZE = 32;           // queued inputs of one player
constexpr uint32_t MAXIMUM_INPUT_LEAD_TICKS = 10; // ticks that an input may lie ahead of the room
constexpr uint32_t MAXIMUM_INPUT_LAG_TICKS = 4;   // ticks that a late input may lie behind the room
constexpr size_t INPUT_BURST_COUNT = 10;          // messages of a session in one burst
constexpr std::chrono::milliseconds INPUT_REFILL_PERIOD_MSEC
    = 25ms; // time that allows one more message of a session
constexpr uint32_t KICK_REJECTED_INPUT_COUNT
    = 50; // refused inputs that kick a session, the late ones not counted

constexpr size_t SESSION_ID_SIZE = 16;   // random bytes of a session id, carried by every join
constexpr size_t MAXIMUM_NAME_SIZE = 16; // bytes of a player name
constexpr size_t MAXIMUM_SESSION_COUNT = 2048; // sessions of a room node, a seat of every room
constexpr size_t MAXIMUM_ROOM_COUNT = 32;      // rooms of a room node
constexpr size_t MAXIMUM_BAN_COUNT = 1024;     // banned names and sessions of a room node
constexpr size_t PAIR_QUEUE_SIZE = 4 * MAXIMUM_PLAYERS_PER_ROOM
                                   * MAXIMUM_ROOM_COUNT; // commands at each end of the PAIR, 4 ticks
constexpr std::chrono::milliseconds SESSION_HEARTBEAT_PERIOD_MSEC
    = 500ms; // heartbeat period of a client without input
constexpr std::chrono::milliseconds SESSION_TIMEOUT_MSEC
    = 3 * 1000ms; // silence that makes a session lost
constexpr std::chrono::milliseconds SESSION_EXPIRY_MSEC
    = 30 * 1000ms; // time that a lost session waits for its player
constexpr std::chrono::milliseconds BAN_PERIOD_MSEC = 10 * 60 * 1000ms; // time of a ban

constexpr std::chrono::milliseconds TICKET_LIFETIME_MSEC = 30 * 1000ms; // lifetime of a join ticket
constexpr size_t TICKET_KEY_SIZE = Definitions::AUTHENTICATION_KEY_SIZE; // bytes of the ticket key
constexpr size_t MAXIMUM_USED_TICKET_COUNT = 65536; // remembered ticket nonces of a room node

constexpr std::chrono::milliseconds NODE_REPORT_PERIOD_MSEC = 1000ms; // period of a node report
constexpr std::chrono::milliseconds NODE_TIMEOUT_MSEC
    = 3 * 1000ms;                         // silence that makes a room node dead
constexpr size_t ROOM_PLAYER_COUNT = 8;   // players that the lobby places into one room
constexpr size_t MAXIMUM_NODE_COUNT = 64; // room nodes of a lobby
constexpr std::chrono::milliseconds RESERVATION_TIMEOUT_MSEC
    = 30 * 1000ms; // time that a seat of a re-placed player waits

constexpr std::chrono::milliseconds INTERPOLATION_DELAY_MSEC = 100ms; // age of the drawn others
constexpr std::chrono::milliseconds RENDER_PERIOD_MSEC = 50ms;        // time between two frames
constexpr std::chrono::milliseconds CLIENT_POLL_PERIOD_MSEC = 10ms;   // longest poll of a client
constexpr std::chrono::milliseconds BYTE_RATE_PERIOD_MSEC
    = 1000ms; // window of the received bytes per second of a client
constexpr std::chrono::milliseconds STATE_PERIOD_MSEC
    = 1000ms; // period of the state lines and statistics of the programs
constexpr std::chrono::milliseconds KEY_HOLD_MSEC
    = 200ms; // time that a key counts as held, readKey reports no release
constexpr size_t SNAPSHOT_BUFFER_SIZE = 32;   // snapshots that a client keeps for interpolation
constexpr size_t PREDICTION_BUFFER_SIZE = 64; // inputs that a client keeps until acknowledged
constexpr int32_t RECONCILIATION_TOLERANCE = 2
                                             * POSITION_QUANTUM; // error that a correction ignores
constexpr std::string_view DEFAULT_PLAYER_NAME = "player";       // name of a player without --name

constexpr int BOT_IO_THREAD_COUNT = 2;           // I/O threads of the context of a bots process
constexpr int BOT_MAXIMUM_SOCKET_COUNT = 4096;   // sockets of the context of a bots process
constexpr size_t MAXIMUM_BOTS_PER_PROCESS = 500; // bots of one process
constexpr size_t DEFAULT_BOT_COUNT = 8;          // bots of a process without --count

constexpr size_t DATAGRAM_PAYLOAD_SIZE = 1472; // RADIO body cap, group and length byte come on top
constexpr size_t MAXIMUM_DATAGRAM_SIZE
    = 8192; // UDP buffer of libzmq 4.3.5, the group and its length included
constexpr size_t MAXIMUM_GROUP_SIZE = 255; // bytes of the longest group that zmq_join takes
constexpr size_t MAXIMUM_DATAGRAM_GROUP_SIZE
    = 127; // bytes of a group over udp, a longer one aborts a DISH of libzmq 4.3.5 on x86-64

constexpr size_t MAXIMUM_RECOVERY_REQUEST_SIZE = 64; // bytes of a recovery request of a LAN viewer
constexpr std::chrono::milliseconds RECOVERY_TIMEOUT_MSEC
    = 1000ms; // wait of a LAN viewer for a recovery answer before it asks again
constexpr std::chrono::milliseconds FEED_SILENCE_MSEC
    = 10 * TICK_PERIOD_MSEC; // silence of the LAN feed after which a viewer recovers once

} // namespace netcom::ArenaSettings

// check settings
static_assert(netcom::ArenaSettings::MAXIMUM_NODE_NUMBER >= 1
                  && netcom::ArenaSettings::ROOM_COMMAND_PORT
                             + netcom::ArenaSettings::MAXIMUM_NODE_NUMBER - 1
                         < netcom::ArenaSettings::LOBBY_SPECTATOR_PORT,
              "Room command ports must stay below the lobby spectator port");
static_assert(netcom::ArenaSettings::ROOM_SPECTATOR_PORT
                      + netcom::ArenaSettings::MAXIMUM_NODE_NUMBER - 1
                  < netcom::ArenaSettings::ROOM_SNAPSHOT_PORT,
              "Room spectator ports must stay below the room snapshot ports");
static_assert(netcom::ArenaSettings::TICK_PERIOD_MSEC > std::chrono::milliseconds::zero(),
              "Tick period must be positive");
static_assert(netcom::ArenaSettings::TICK_BUDGET_MSEC < netcom::ArenaSettings::TICK_PERIOD_MSEC,
              "Tick budget must be below the tick period");
static_assert(netcom::ArenaSettings::MAXIMUM_CATCH_UP_TICKS >= 1,
              "Maximum catch up ticks must be at least 1 tick");
static_assert(netcom::ArenaSettings::KEYFRAME_INTERVAL_TICKS >= 1,
              "Keyframe interval must be at least 1 tick");
static_assert(netcom::ArenaSettings::SPECTATOR_DELAY_TICKS
                  >= netcom::ArenaSettings::SPECTATOR_INTERVAL_TICKS,
              "Spectator delay must be at least the spectator interval");
static_assert(netcom::ArenaSettings::MAP_COLUMN_COUNT * netcom::ArenaSettings::CELL_SIZE
                      / netcom::ArenaSettings::POSITION_QUANTUM
                  <= 65535,
              "Quantised positions must fit into 16 bits");
static_assert(netcom::ArenaSettings::MAP_ROW_COUNT * netcom::ArenaSettings::CELL_SIZE
                      / netcom::ArenaSettings::POSITION_QUANTUM
                  <= 65535,
              "Quantised positions must fit into 16 bits");
static_assert(netcom::ArenaSettings::PLAYER_SPEED < netcom::ArenaSettings::CELL_SIZE / 2,
              "Player speed must stay below half a cell, so a player never skips a wall");
static_assert(netcom::ArenaSettings::PROJECTILE_SPEED < netcom::ArenaSettings::CELL_SIZE,
              "Projectile speed must stay below a cell, so a projectile never skips a wall");
static_assert(netcom::ArenaSettings::MAXIMUM_ENTITY_COUNT <= 65535,
              "Entity ids must fit into 16 bits");
static_assert(netcom::ArenaSettings::ENTITY_ID_REUSE_TICKS
                  > netcom::ArenaSettings::KEYFRAME_INTERVAL_TICKS,
              "A freed entity id must not return before the next keyframe");
static_assert(netcom::ArenaSettings::MAXIMUM_INPUT_LEAD_TICKS
                      + netcom::ArenaSettings::MAXIMUM_INPUT_LAG_TICKS
                  < netcom::ArenaSettings::INPUT_QUEUE_SIZE,
              "Input queue must hold every tick of the input window");
static_assert(netcom::ArenaSettings::SESSION_TIMEOUT_MSEC
                  > netcom::ArenaSettings::SESSION_HEARTBEAT_PERIOD_MSEC,
              "Session timeout must be above the session heartbeat period");
static_assert(netcom::ArenaSettings::SESSION_EXPIRY_MSEC
                  > netcom::ArenaSettings::SESSION_TIMEOUT_MSEC,
              "Session expiry must be above the session timeout");
static_assert(netcom::ArenaSettings::NODE_TIMEOUT_MSEC
                  > netcom::ArenaSettings::NODE_REPORT_PERIOD_MSEC,
              "Node timeout must be above the node report period");
static_assert(netcom::ArenaSettings::ROOM_PLAYER_COUNT
                  <= netcom::ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM,
              "Room player count must fit into a room");
static_assert(netcom::ArenaSettings::MAXIMUM_SESSION_COUNT
                  >= netcom::ArenaSettings::MAXIMUM_ROOM_COUNT
                         * netcom::ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM,
              "Room node must take a session for every seat of its rooms");
static_assert(netcom::ArenaSettings::MAXIMUM_NAME_SIZE < netcom::Settings::MaximumStringSize,
              "Maximum name size must be below the maximum string size");
static_assert(netcom::ArenaSettings::TICKET_LIFETIME_MSEC > netcom::Settings::REQUEST_TIMEOUT_MSEC,
              "Ticket lifetime must be above the request timeout");
static_assert(netcom::ArenaSettings::INTERPOLATION_DELAY_MSEC
                  >= netcom::ArenaSettings::TICK_PERIOD_MSEC,
              "Interpolation delay must cover at least one tick");
static_assert(netcom::ArenaSettings::CLIENT_POLL_PERIOD_MSEC
                  < netcom::ArenaSettings::TICK_PERIOD_MSEC,
              "Client poll period must be below the tick period");
static_assert(netcom::ArenaSettings::BOT_MAXIMUM_SOCKET_COUNT
                  > netcom::Settings::MAXIMUM_SOCKET_COUNT,
              "Bots must raise the maximum socket count");
static_assert(netcom::ArenaSettings::DATAGRAM_PAYLOAD_SIZE
                  < netcom::ArenaSettings::MAXIMUM_DATAGRAM_SIZE,
              "Datagram payload must be below the UDP buffer of libzmq");

#endif // NETCOM_ARENA_SETTINGS_H
