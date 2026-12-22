#include "../include/ArenaDefinitions.h"

namespace netcom::ArenaDefinitions {

uint16_t fromArenaMessageType(const ArenaMessageType arenaMessageType)
{
    return static_cast<uint16_t>(arenaMessageType);
}

ArenaMessageType toArenaMessageType(const uint16_t arenaMessageType)
{
    switch (static_cast<ArenaMessageType>(arenaMessageType)) {
    case ArenaMessageType::JOIN_REQUEST: {
        return ArenaMessageType::JOIN_REQUEST;
    }
    case ArenaMessageType::JOIN_RESPONSE: {
        return ArenaMessageType::JOIN_RESPONSE;
    }
    case ArenaMessageType::INPUT: {
        return ArenaMessageType::INPUT;
    }
    case ArenaMessageType::ROOM_KEYFRAME: {
        return ArenaMessageType::ROOM_KEYFRAME;
    }
    case ArenaMessageType::ROOM_DELTA: {
        return ArenaMessageType::ROOM_DELTA;
    }
    case ArenaMessageType::PLAYER_KEYFRAME: {
        return ArenaMessageType::PLAYER_KEYFRAME;
    }
    case ArenaMessageType::PLAYER_DELTA: {
        return ArenaMessageType::PLAYER_DELTA;
    }
    case ArenaMessageType::NACK: {
        return ArenaMessageType::NACK;
    }
    case ArenaMessageType::KICK: {
        return ArenaMessageType::KICK;
    }
    case ArenaMessageType::LEAVE: {
        return ArenaMessageType::LEAVE;
    }
    case ArenaMessageType::ROSTER: {
        return ArenaMessageType::ROSTER;
    }
    case ArenaMessageType::SPECTATOR_KEYFRAME: {
        return ArenaMessageType::SPECTATOR_KEYFRAME;
    }
    case ArenaMessageType::MATCH_REQUEST: {
        return ArenaMessageType::MATCH_REQUEST;
    }
    case ArenaMessageType::MATCH_RESPONSE: {
        return ArenaMessageType::MATCH_RESPONSE;
    }
    case ArenaMessageType::NODE_REPORT: {
        return ArenaMessageType::NODE_REPORT;
    }
    case ArenaMessageType::UNKNOWN:
    default: {
        return ArenaMessageType::UNKNOWN;
    }
    }
}

std::string_view getArenaMessageTypeText(const ArenaMessageType arenaMessageType)
{
    switch (arenaMessageType) {
    case ArenaMessageType::JOIN_REQUEST: {
        return {"JOIN_REQUEST"};
    }
    case ArenaMessageType::JOIN_RESPONSE: {
        return {"JOIN_RESPONSE"};
    }
    case ArenaMessageType::INPUT: {
        return {"INPUT"};
    }
    case ArenaMessageType::ROOM_KEYFRAME: {
        return {"ROOM_KEYFRAME"};
    }
    case ArenaMessageType::ROOM_DELTA: {
        return {"ROOM_DELTA"};
    }
    case ArenaMessageType::PLAYER_KEYFRAME: {
        return {"PLAYER_KEYFRAME"};
    }
    case ArenaMessageType::PLAYER_DELTA: {
        return {"PLAYER_DELTA"};
    }
    case ArenaMessageType::NACK: {
        return {"NACK"};
    }
    case ArenaMessageType::KICK: {
        return {"KICK"};
    }
    case ArenaMessageType::LEAVE: {
        return {"LEAVE"};
    }
    case ArenaMessageType::ROSTER: {
        return {"ROSTER"};
    }
    case ArenaMessageType::SPECTATOR_KEYFRAME: {
        return {"SPECTATOR_KEYFRAME"};
    }
    case ArenaMessageType::MATCH_REQUEST: {
        return {"MATCH_REQUEST"};
    }
    case ArenaMessageType::MATCH_RESPONSE: {
        return {"MATCH_RESPONSE"};
    }
    case ArenaMessageType::NODE_REPORT: {
        return {"NODE_REPORT"};
    }
    case ArenaMessageType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

uint8_t fromEntityKindType(const EntityKindType entityKindType)
{
    return static_cast<uint8_t>(entityKindType);
}

EntityKindType toEntityKindType(const uint8_t entityKindType)
{
    switch (static_cast<EntityKindType>(entityKindType)) {
    case EntityKindType::PLAYER: {
        return EntityKindType::PLAYER;
    }
    case EntityKindType::PROJECTILE: {
        return EntityKindType::PROJECTILE;
    }
    case EntityKindType::PICKUP: {
        return EntityKindType::PICKUP;
    }
    case EntityKindType::UNKNOWN:
    default: {
        return EntityKindType::UNKNOWN;
    }
    }
}

std::string_view getEntityKindTypeText(const EntityKindType entityKindType)
{
    switch (entityKindType) {
    case EntityKindType::PLAYER: {
        return {"PLAYER"};
    }
    case EntityKindType::PROJECTILE: {
        return {"PROJECTILE"};
    }
    case EntityKindType::PICKUP: {
        return {"PICKUP"};
    }
    case EntityKindType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

uint8_t fromDirectionType(const DirectionType directionType)
{
    return static_cast<uint8_t>(directionType);
}

DirectionType toDirectionType(const uint8_t directionType)
{
    switch (static_cast<DirectionType>(directionType)) {
    case DirectionType::NORTH: {
        return DirectionType::NORTH;
    }
    case DirectionType::NORTH_EAST: {
        return DirectionType::NORTH_EAST;
    }
    case DirectionType::EAST: {
        return DirectionType::EAST;
    }
    case DirectionType::SOUTH_EAST: {
        return DirectionType::SOUTH_EAST;
    }
    case DirectionType::SOUTH: {
        return DirectionType::SOUTH;
    }
    case DirectionType::SOUTH_WEST: {
        return DirectionType::SOUTH_WEST;
    }
    case DirectionType::WEST: {
        return DirectionType::WEST;
    }
    case DirectionType::NORTH_WEST: {
        return DirectionType::NORTH_WEST;
    }
    case DirectionType::UNKNOWN:
    default: {
        return DirectionType::UNKNOWN;
    }
    }
}

std::string_view getDirectionTypeText(const DirectionType directionType)
{
    switch (directionType) {
    case DirectionType::NORTH: {
        return {"NORTH"};
    }
    case DirectionType::NORTH_EAST: {
        return {"NORTH_EAST"};
    }
    case DirectionType::EAST: {
        return {"EAST"};
    }
    case DirectionType::SOUTH_EAST: {
        return {"SOUTH_EAST"};
    }
    case DirectionType::SOUTH: {
        return {"SOUTH"};
    }
    case DirectionType::SOUTH_WEST: {
        return {"SOUTH_WEST"};
    }
    case DirectionType::WEST: {
        return {"WEST"};
    }
    case DirectionType::NORTH_WEST: {
        return {"NORTH_WEST"};
    }
    case DirectionType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

uint8_t fromArenaStatusType(const ArenaStatusType arenaStatusType)
{
    return static_cast<uint8_t>(arenaStatusType);
}

ArenaStatusType toArenaStatusType(const uint8_t arenaStatusType)
{
    switch (static_cast<ArenaStatusType>(arenaStatusType)) {
    case ArenaStatusType::ACCEPTED: {
        return ArenaStatusType::ACCEPTED;
    }
    case ArenaStatusType::RESUMED: {
        return ArenaStatusType::RESUMED;
    }
    case ArenaStatusType::ROOM_FULL: {
        return ArenaStatusType::ROOM_FULL;
    }
    case ArenaStatusType::NODE_FULL: {
        return ArenaStatusType::NODE_FULL;
    }
    case ArenaStatusType::UNSUPPORTED_VERSION: {
        return ArenaStatusType::UNSUPPORTED_VERSION;
    }
    case ArenaStatusType::TICKET_REQUIRED: {
        return ArenaStatusType::TICKET_REQUIRED;
    }
    case ArenaStatusType::TICKET_INVALID: {
        return ArenaStatusType::TICKET_INVALID;
    }
    case ArenaStatusType::TICKET_EXPIRED: {
        return ArenaStatusType::TICKET_EXPIRED;
    }
    case ArenaStatusType::TICKET_REUSED: {
        return ArenaStatusType::TICKET_REUSED;
    }
    case ArenaStatusType::BANNED: {
        return ArenaStatusType::BANNED;
    }
    case ArenaStatusType::NAME_INVALID: {
        return ArenaStatusType::NAME_INVALID;
    }
    case ArenaStatusType::NO_NODE: {
        return ArenaStatusType::NO_NODE;
    }
    case ArenaStatusType::RATE_LIMITED: {
        return ArenaStatusType::RATE_LIMITED;
    }
    case ArenaStatusType::UNKNOWN:
    default: {
        return ArenaStatusType::UNKNOWN;
    }
    }
}

std::string_view getArenaStatusTypeText(const ArenaStatusType arenaStatusType)
{
    switch (arenaStatusType) {
    case ArenaStatusType::ACCEPTED: {
        return {"ACCEPTED"};
    }
    case ArenaStatusType::RESUMED: {
        return {"RESUMED"};
    }
    case ArenaStatusType::ROOM_FULL: {
        return {"ROOM_FULL"};
    }
    case ArenaStatusType::NODE_FULL: {
        return {"NODE_FULL"};
    }
    case ArenaStatusType::UNSUPPORTED_VERSION: {
        return {"UNSUPPORTED_VERSION"};
    }
    case ArenaStatusType::TICKET_REQUIRED: {
        return {"TICKET_REQUIRED"};
    }
    case ArenaStatusType::TICKET_INVALID: {
        return {"TICKET_INVALID"};
    }
    case ArenaStatusType::TICKET_EXPIRED: {
        return {"TICKET_EXPIRED"};
    }
    case ArenaStatusType::TICKET_REUSED: {
        return {"TICKET_REUSED"};
    }
    case ArenaStatusType::BANNED: {
        return {"BANNED"};
    }
    case ArenaStatusType::NAME_INVALID: {
        return {"NAME_INVALID"};
    }
    case ArenaStatusType::NO_NODE: {
        return {"NO_NODE"};
    }
    case ArenaStatusType::RATE_LIMITED: {
        return {"RATE_LIMITED"};
    }
    case ArenaStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

uint8_t fromKickReasonType(const KickReasonType kickReasonType)
{
    return static_cast<uint8_t>(kickReasonType);
}

KickReasonType toKickReasonType(const uint8_t kickReasonType)
{
    switch (static_cast<KickReasonType>(kickReasonType)) {
    case KickReasonType::CHEATING: {
        return KickReasonType::CHEATING;
    }
    case KickReasonType::FLOODING: {
        return KickReasonType::FLOODING;
    }
    case KickReasonType::BANNED: {
        return KickReasonType::BANNED;
    }
    case KickReasonType::ROOM_CLOSED: {
        return KickReasonType::ROOM_CLOSED;
    }
    case KickReasonType::EXPIRED: {
        return KickReasonType::EXPIRED;
    }
    case KickReasonType::UNKNOWN:
    default: {
        return KickReasonType::UNKNOWN;
    }
    }
}

std::string_view getKickReasonTypeText(const KickReasonType kickReasonType)
{
    switch (kickReasonType) {
    case KickReasonType::CHEATING: {
        return {"CHEATING"};
    }
    case KickReasonType::FLOODING: {
        return {"FLOODING"};
    }
    case KickReasonType::BANNED: {
        return {"BANNED"};
    }
    case KickReasonType::ROOM_CLOSED: {
        return {"ROOM_CLOSED"};
    }
    case KickReasonType::EXPIRED: {
        return {"EXPIRED"};
    }
    case KickReasonType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

uint8_t fromChannelType(const ChannelType channelType)
{
    return static_cast<uint8_t>(channelType);
}

ChannelType toChannelType(const uint8_t channelType)
{
    switch (static_cast<ChannelType>(channelType)) {
    case ChannelType::ROOM: {
        return ChannelType::ROOM;
    }
    case ChannelType::PLAYER: {
        return ChannelType::PLAYER;
    }
    case ChannelType::SPECTATOR: {
        return ChannelType::SPECTATOR;
    }
    case ChannelType::UNKNOWN:
    default: {
        return ChannelType::UNKNOWN;
    }
    }
}

std::string_view getChannelTypeText(const ChannelType channelType)
{
    switch (channelType) {
    case ChannelType::ROOM: {
        return {"ROOM"};
    }
    case ChannelType::PLAYER: {
        return {"PLAYER"};
    }
    case ChannelType::SPECTATOR: {
        return {"SPECTATOR"};
    }
    case ChannelType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

std::string_view fromInputVerdictType(const InputVerdictType inputVerdictType)
{
    switch (inputVerdictType) {
    case InputVerdictType::ACCEPTED: {
        return {"ACCEPTED"};
    }
    case InputVerdictType::MOVED_LATE: {
        return {"MOVED_LATE"};
    }
    case InputVerdictType::DUPLICATE: {
        return {"DUPLICATE"};
    }
    case InputVerdictType::TOO_EARLY: {
        return {"TOO_EARLY"};
    }
    case InputVerdictType::TOO_LATE: {
        return {"TOO_LATE"};
    }
    case InputVerdictType::OVER_RATE: {
        return {"OVER_RATE"};
    }
    case InputVerdictType::INVALID_FLAGS: {
        return {"INVALID_FLAGS"};
    }
    case InputVerdictType::QUEUE_FULL: {
        return {"QUEUE_FULL"};
    }
    case InputVerdictType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

InputVerdictType toInputVerdictType(const std::string_view inputVerdictType)
{
    if (inputVerdictType == std::string_view("ACCEPTED")) {
        return InputVerdictType::ACCEPTED;
    }
    if (inputVerdictType == std::string_view("MOVED_LATE")) {
        return InputVerdictType::MOVED_LATE;
    }
    if (inputVerdictType == std::string_view("DUPLICATE")) {
        return InputVerdictType::DUPLICATE;
    }
    if (inputVerdictType == std::string_view("TOO_EARLY")) {
        return InputVerdictType::TOO_EARLY;
    }
    if (inputVerdictType == std::string_view("TOO_LATE")) {
        return InputVerdictType::TOO_LATE;
    }
    if (inputVerdictType == std::string_view("OVER_RATE")) {
        return InputVerdictType::OVER_RATE;
    }
    if (inputVerdictType == std::string_view("INVALID_FLAGS")) {
        return InputVerdictType::INVALID_FLAGS;
    }
    if (inputVerdictType == std::string_view("QUEUE_FULL")) {
        return InputVerdictType::QUEUE_FULL;
    }
    return InputVerdictType::UNKNOWN;
}

std::string_view fromSessionStateType(const SessionStateType sessionStateType)
{
    switch (sessionStateType) {
    case SessionStateType::JOINING: {
        return {"JOINING"};
    }
    case SessionStateType::PLAYING: {
        return {"PLAYING"};
    }
    case SessionStateType::LOST: {
        return {"LOST"};
    }
    case SessionStateType::REJOINED: {
        return {"REJOINED"};
    }
    case SessionStateType::LEFT: {
        return {"LEFT"};
    }
    case SessionStateType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

SessionStateType toSessionStateType(const std::string_view sessionStateType)
{
    if (sessionStateType == std::string_view("JOINING")) {
        return SessionStateType::JOINING;
    }
    if (sessionStateType == std::string_view("PLAYING")) {
        return SessionStateType::PLAYING;
    }
    if (sessionStateType == std::string_view("LOST")) {
        return SessionStateType::LOST;
    }
    if (sessionStateType == std::string_view("REJOINED")) {
        return SessionStateType::REJOINED;
    }
    if (sessionStateType == std::string_view("LEFT")) {
        return SessionStateType::LEFT;
    }
    return SessionStateType::UNKNOWN;
}

std::string_view fromClientStateType(const ClientStateType clientStateType)
{
    switch (clientStateType) {
    case ClientStateType::IDLE: {
        return {"IDLE"};
    }
    case ClientStateType::MATCHING: {
        return {"MATCHING"};
    }
    case ClientStateType::JOINING: {
        return {"JOINING"};
    }
    case ClientStateType::PLAYING: {
        return {"PLAYING"};
    }
    case ClientStateType::REJOINING: {
        return {"REJOINING"};
    }
    case ClientStateType::GAVE_UP: {
        return {"GAVE_UP"};
    }
    case ClientStateType::KICKED: {
        return {"KICKED"};
    }
    case ClientStateType::REFUSED: {
        return {"REFUSED"};
    }
    case ClientStateType::LEFT: {
        return {"LEFT"};
    }
    case ClientStateType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

ClientStateType toClientStateType(const std::string_view clientStateType)
{
    if (clientStateType == std::string_view("IDLE")) {
        return ClientStateType::IDLE;
    }
    if (clientStateType == std::string_view("MATCHING")) {
        return ClientStateType::MATCHING;
    }
    if (clientStateType == std::string_view("JOINING")) {
        return ClientStateType::JOINING;
    }
    if (clientStateType == std::string_view("PLAYING")) {
        return ClientStateType::PLAYING;
    }
    if (clientStateType == std::string_view("REJOINING")) {
        return ClientStateType::REJOINING;
    }
    if (clientStateType == std::string_view("GAVE_UP")) {
        return ClientStateType::GAVE_UP;
    }
    if (clientStateType == std::string_view("KICKED")) {
        return ClientStateType::KICKED;
    }
    if (clientStateType == std::string_view("REFUSED")) {
        return ClientStateType::REFUSED;
    }
    if (clientStateType == std::string_view("LEFT")) {
        return ClientStateType::LEFT;
    }
    return ClientStateType::UNKNOWN;
}

uint16_t fromReplayRecordType(const ReplayRecordType replayRecordType)
{
    return static_cast<uint16_t>(replayRecordType);
}

ReplayRecordType toReplayRecordType(const uint16_t replayRecordType)
{
    switch (static_cast<ReplayRecordType>(replayRecordType)) {
    case ReplayRecordType::HEADER: {
        return ReplayRecordType::HEADER;
    }
    case ReplayRecordType::PLAYER_JOINED: {
        return ReplayRecordType::PLAYER_JOINED;
    }
    case ReplayRecordType::PLAYER_LEFT: {
        return ReplayRecordType::PLAYER_LEFT;
    }
    case ReplayRecordType::TICK_INPUTS: {
        return ReplayRecordType::TICK_INPUTS;
    }
    case ReplayRecordType::CHECKSUM: {
        return ReplayRecordType::CHECKSUM;
    }
    case ReplayRecordType::END: {
        return ReplayRecordType::END;
    }
    case ReplayRecordType::UNKNOWN:
    default: {
        return ReplayRecordType::UNKNOWN;
    }
    }
}

std::string_view getReplayRecordTypeText(const ReplayRecordType replayRecordType)
{
    switch (replayRecordType) {
    case ReplayRecordType::HEADER: {
        return {"HEADER"};
    }
    case ReplayRecordType::PLAYER_JOINED: {
        return {"PLAYER_JOINED"};
    }
    case ReplayRecordType::PLAYER_LEFT: {
        return {"PLAYER_LEFT"};
    }
    case ReplayRecordType::TICK_INPUTS: {
        return {"TICK_INPUTS"};
    }
    case ReplayRecordType::CHECKSUM: {
        return {"CHECKSUM"};
    }
    case ReplayRecordType::END: {
        return {"END"};
    }
    case ReplayRecordType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

uint8_t fromSimulationCommandType(const SimulationCommandType simulationCommandType)
{
    return static_cast<uint8_t>(simulationCommandType);
}

SimulationCommandType toSimulationCommandType(const uint8_t simulationCommandType)
{
    switch (static_cast<SimulationCommandType>(simulationCommandType)) {
    case SimulationCommandType::JOIN: {
        return SimulationCommandType::JOIN;
    }
    case SimulationCommandType::INPUT: {
        return SimulationCommandType::INPUT;
    }
    case SimulationCommandType::LEAVE: {
        return SimulationCommandType::LEAVE;
    }
    case SimulationCommandType::NACK: {
        return SimulationCommandType::NACK;
    }
    case SimulationCommandType::LOST: {
        return SimulationCommandType::LOST;
    }
    case SimulationCommandType::RESUME: {
        return SimulationCommandType::RESUME;
    }
    case SimulationCommandType::SEND: {
        return SimulationCommandType::SEND;
    }
    case SimulationCommandType::JOINED: {
        return SimulationCommandType::JOINED;
    }
    case SimulationCommandType::KICK: {
        return SimulationCommandType::KICK;
    }
    case SimulationCommandType::REPORT: {
        return SimulationCommandType::REPORT;
    }
    case SimulationCommandType::UNKNOWN:
    default: {
        return SimulationCommandType::UNKNOWN;
    }
    }
}

uint8_t fromSpectatorCommandType(const SpectatorCommandType spectatorCommandType)
{
    return static_cast<uint8_t>(spectatorCommandType);
}

SpectatorCommandType toSpectatorCommandType(const uint8_t spectatorCommandType)
{
    switch (static_cast<SpectatorCommandType>(spectatorCommandType)) {
    case SpectatorCommandType::CONNECT: {
        return SpectatorCommandType::CONNECT;
    }
    case SpectatorCommandType::DISCONNECT: {
        return SpectatorCommandType::DISCONNECT;
    }
    case SpectatorCommandType::UNKNOWN:
    default: {
        return SpectatorCommandType::UNKNOWN;
    }
    }
}

std::string_view fromBotBehaviourType(const BotBehaviourType botBehaviourType)
{
    switch (botBehaviourType) {
    case BotBehaviourType::RANDOM: {
        return {"RANDOM"};
    }
    case BotBehaviourType::SCRIPTED: {
        return {"SCRIPTED"};
    }
    case BotBehaviourType::IDLE: {
        return {"IDLE"};
    }
    case BotBehaviourType::SPEED_HACK: {
        return {"SPEED_HACK"};
    }
    case BotBehaviourType::INPUT_FLOOD: {
        return {"INPUT_FLOOD"};
    }
    case BotBehaviourType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

BotBehaviourType toBotBehaviourType(const std::string_view botBehaviourType)
{
    if (botBehaviourType == std::string_view("RANDOM")) {
        return BotBehaviourType::RANDOM;
    }
    if (botBehaviourType == std::string_view("SCRIPTED")) {
        return BotBehaviourType::SCRIPTED;
    }
    if (botBehaviourType == std::string_view("IDLE")) {
        return BotBehaviourType::IDLE;
    }
    if (botBehaviourType == std::string_view("SPEED_HACK")) {
        return BotBehaviourType::SPEED_HACK;
    }
    if (botBehaviourType == std::string_view("INPUT_FLOOD")) {
        return BotBehaviourType::INPUT_FLOOD;
    }
    return BotBehaviourType::UNKNOWN;
}

bool getInArenaRange(const uint16_t messageType)
{
    return messageType >= MINIMUM_ARENA_MESSAGE_TYPE && messageType <= MAXIMUM_ARENA_MESSAGE_TYPE;
}

} // namespace netcom::ArenaDefinitions
