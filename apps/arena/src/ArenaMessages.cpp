#include "../include/ArenaMessages.h"

#include <algorithm>
#include <limits>

#include "../../../core/include/Settings.h"
#include "../../../message/include/MessageReader.h"
#include "../../../message/include/MessageWriter.h"
#include "../../../security/include/CurveKeys.h"
#include "../include/ArenaSettings.h"

namespace netcom::ArenaMessages {

namespace {

/*
 * Get whether entity flags hold the defined bits only.
 */
bool getEntityFlagsValid(const uint8_t entityFlags)
{
    static constexpr uint8_t entityFlagMask = ArenaDefinitions::ENTITY_ALIVE
                                              | ArenaDefinitions::ENTITY_FIRING
                                              | ArenaDefinitions::ENTITY_HIT;
    return (entityFlags & ~entityFlagMask) == 0;
}

/*
 * Get the result of writing the fields of a message and keep the written bytes when it succeeded.
 */
Definitions::MessageStatusType getBuiltMessageStatusType(
    const MessageWriter::MessageWriter &messageWriter, std::vector<uint8_t> &bytes)
{
    // fields must be within the limits
    if (!messageWriter.getValid()) {
        bytes.clear();
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }

    // keep the bytes
    bytes = messageWriter.getBytes();

    // message built successfully
    return Definitions::MessageStatusType::DECODED;
}

/*
 * Get the result of decoding the bytes of a message as an array of exactly the field count.
 * A message of another field count belongs to another arena version, the version of the join decides the layout.
 */
Definitions::MessageStatusType getOpenedArrayStatusType(const uint8_t *data,
                                                        const size_t size,
                                                        const size_t fieldCount,
                                                        std::vector<msgpack::object> &elements,
                                                        MessageReader::MessageReader &messageReader)
{
    // bytes must be a message
    const Definitions::MessageStatusType openedMessageStatusType = messageReader.open(data, size);
    if (openedMessageStatusType != Definitions::MessageStatusType::DECODED) {
        return openedMessageStatusType;
    }

    // message must be an array of exactly the field count
    if (!MessageReader::readArray(messageReader.getObject(), fieldCount, elements)
        || elements.size() != fieldCount) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // message opened successfully
    return Definitions::MessageStatusType::DECODED;
}

/*
 * Get the result of decoding the bytes of a message as a map and finding every key once.
 * Keys that the version does not know are ignored, a missing or repeated key makes the message malformed.
 */
Definitions::MessageStatusType getOpenedMapStatusType(const uint8_t *data,
                                                      const size_t size,
                                                      const std::vector<std::string_view> &keys,
                                                      std::vector<msgpack::object> &values,
                                                      MessageReader::MessageReader &messageReader)
{
    // bytes must be a message
    const Definitions::MessageStatusType openedMessageStatusType = messageReader.open(data, size);
    if (openedMessageStatusType != Definitions::MessageStatusType::DECODED) {
        return openedMessageStatusType;
    }

    // message must be a map
    std::vector<msgpack::object_kv> pairs;
    if (!MessageReader::readMap(messageReader.getObject(), pairs)) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // find the value of every key, a key that is not a string never matches
    values.assign(keys.size(), msgpack::object());
    std::vector<bool> found(keys.size(), false);
    const bool keysRead = std::all_of(
        pairs.cbegin(), pairs.cend(), [&keys, &values, &found](const msgpack::object_kv &pair) {
            // keys of another type and unknown keys are ignored
            if (pair.key.type != msgpack::type::object_type::STR) {
                return true;
            }
            const std::string_view key(pair.key.via.str.ptr, pair.key.via.str.size);
            const std::vector<std::string_view>::const_iterator iterator = std::find(keys.cbegin(),
                                                                                     keys.cend(),
                                                                                     key);
            if (iterator == keys.cend()) {
                return true;
            }

            // a known key must not repeat, the readers would disagree about its value
            const size_t index = static_cast<size_t>(iterator - keys.cbegin());
            if (found[index]) {
                return false;
            }
            found[index] = true;
            values[index] = pair.val;
            return true;
        });
    if (!keysRead || !std::all_of(found.cbegin(), found.cend(), [](const bool keyFound) {
            return keyFound;
        })) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // message opened successfully
    return Definitions::MessageStatusType::DECODED;
}

/*
 * Get whether an arena status is one of the protocol and not UNKNOWN.
 */
bool getArenaStatusDefined(const ArenaDefinitions::ArenaStatusType arenaStatusType)
{
    return arenaStatusType != ArenaDefinitions::ArenaStatusType::UNKNOWN
           && ArenaDefinitions::toArenaStatusType(
                  ArenaDefinitions::fromArenaStatusType(arenaStatusType))
                  == arenaStatusType;
}

/*
 * Get whether an entity kind is one of the protocol and not UNKNOWN.
 */
bool getEntityKindDefined(const ArenaDefinitions::EntityKindType entityKindType)
{
    return entityKindType != ArenaDefinitions::EntityKindType::UNKNOWN
           && ArenaDefinitions::toEntityKindType(
                  ArenaDefinitions::fromEntityKindType(entityKindType))
                  == entityKindType;
}

/*
 * Get whether a direction is one of the protocol and not UNKNOWN.
 */
bool getDirectionDefined(const ArenaDefinitions::DirectionType directionType)
{
    return directionType != ArenaDefinitions::DirectionType::UNKNOWN
           && ArenaDefinitions::toDirectionType(ArenaDefinitions::fromDirectionType(directionType))
                  == directionType;
}

/*
 * Get whether a kick reason is one of the protocol and not UNKNOWN.
 */
bool getKickReasonDefined(const ArenaDefinitions::KickReasonType kickReasonType)
{
    return kickReasonType != ArenaDefinitions::KickReasonType::UNKNOWN
           && ArenaDefinitions::toKickReasonType(
                  ArenaDefinitions::fromKickReasonType(kickReasonType))
                  == kickReasonType;
}

/*
 * Get whether a channel is one that a NACK may name: the room topic or the player session.
 */
bool getNackChannelDefined(const ArenaDefinitions::ChannelType channelType)
{
    return channelType == ArenaDefinitions::ChannelType::ROOM
           || channelType == ArenaDefinitions::ChannelType::PLAYER;
}

/*
 * Append a 16-bit value in network byte order.
 */
void appendUint16(std::vector<uint8_t> &bytes, const uint16_t value)
{
    bytes.push_back(static_cast<uint8_t>(value >> 8));
    bytes.push_back(static_cast<uint8_t>(value & 0xFF));
}

/*
 * Get the 16-bit value that starts at the data, in network byte order.
 */
uint16_t getUint16At(const uint8_t *data)
{
    return static_cast<uint16_t>((static_cast<uint16_t>(data[0]) << 8) | data[1]);
}

/*
 * Get whether the fields of an entity state are of their types, as the entity block carries them.
 */
bool getEntityStateValid(const EntityState &entityState)
{
    return getEntityKindDefined(entityState.entityKindType)
           && getDirectionDefined(entityState.directionType)
           && getEntityFlagsValid(entityState.entityFlags);
}

/*
 * Get the number of bytes that the fields of a change mask take, without its id and mask.
 */
size_t getChangeFieldSize(const uint8_t changeMask)
{
    size_t fieldSize = 0;
    fieldSize += (changeMask & ArenaDefinitions::CHANGE_KIND) != 0 ? 1 : 0;
    fieldSize += (changeMask & ArenaDefinitions::CHANGE_POSITION) != 0 ? 4 : 0;
    fieldSize += (changeMask & ArenaDefinitions::CHANGE_FACING) != 0 ? 1 : 0;
    fieldSize += (changeMask & ArenaDefinitions::CHANGE_HEALTH) != 0 ? 1 : 0;
    fieldSize += (changeMask & ArenaDefinitions::CHANGE_FLAGS) != 0 ? 1 : 0;
    return fieldSize;
}

/*
 * Get whether a change can be written: a defined mask, REMOVED alone, and the named fields inside their types.
 */
bool getEntityChangeValid(const EntityChange &entityChange)
{
    // mask must hold defined bits only
    const uint8_t changeMask = entityChange.changeMask;
    if ((changeMask & ~ArenaDefinitions::CHANGE_MASK) != 0) {
        return false;
    }

    // a gone entity carries no other bit
    if ((changeMask & ArenaDefinitions::CHANGE_REMOVED) != 0) {
        return changeMask == ArenaDefinitions::CHANGE_REMOVED;
    }

    // the fields that the mask names must be of their types
    const EntityState &entityState = entityChange.entityState;
    if ((changeMask & ArenaDefinitions::CHANGE_KIND) != 0
        && !getEntityKindDefined(entityState.entityKindType)) {
        return false;
    }
    if ((changeMask & ArenaDefinitions::CHANGE_FACING) != 0
        && !getDirectionDefined(entityState.directionType)) {
        return false;
    }
    return (changeMask & ArenaDefinitions::CHANGE_FLAGS) == 0
           || getEntityFlagsValid(entityState.entityFlags);
}

/*
 * Get whether a room CURVE public key is empty, for a room without CURVE, or a Z85 key text.
 */
bool getServerKeyAllowed(const std::string &serverKey)
{
    return serverKey.empty()
           || CurveKeys::getKeyStatusType(serverKey) == CurveKeys::KeyStatusType::VALID;
}

/*
 * Write the entries of a roster as an array of arrays.
 */
void writeRosterEntries(MessageWriter::MessageWriter &messageWriter,
                        const std::vector<RosterEntry> &rosterEntries)
{
    messageWriter.writeArray(static_cast<uint32_t>(rosterEntries.size()));
    std::for_each(rosterEntries.cbegin(),
                  rosterEntries.cend(),
                  [&messageWriter](const RosterEntry &rosterEntry) {
                      // write one player
                      messageWriter.writeArray(
                          static_cast<uint32_t>(ArenaDefinitions::ROSTER_ENTRY_FIELD_COUNT));
                      messageWriter.writeUint(rosterEntry.entityId);
                      messageWriter.writeString(rosterEntry.name);
                      messageWriter.writeUint(rosterEntry.score);
                  });
}

/*
 * Get whether the entries of a roster can be written: a bounded count, valid names and rising entity ids.
 */
bool getRosterEntriesValid(const std::vector<RosterEntry> &rosterEntries)
{
    if (rosterEntries.size() > ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM) {
        return false;
    }
    for (size_t index = 0; index < rosterEntries.size(); ++index) {
        if (!getNameValid(rosterEntries[index].name)
            || (index > 0 && rosterEntries[index].entityId <= rosterEntries[index - 1].entityId)) {
            return false;
        }
    }
    return true;
}

/*
 * Get whether a node status can be written: an empty or valid server key and bounded rooms with valid names.
 */
bool getNodeStatusValid(const NodeStatus &nodeStatus)
{
    // the server key must be empty or a key, the endpoints are bounded by the limits of the build
    if (!getServerKeyAllowed(nodeStatus.serverKey)) {
        return false;
    }

    // rooms and the names of their players must be bounded and valid
    if (nodeStatus.nodeRooms.size() > ArenaSettings::MAXIMUM_ROOM_COUNT) {
        return false;
    }
    return std::all_of(nodeStatus.nodeRooms.cbegin(),
                       nodeStatus.nodeRooms.cend(),
                       [](const NodeRoom &nodeRoom) {
                           return nodeRoom.playerNames.size()
                                      <= ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM
                                  && std::all_of(nodeRoom.playerNames.cbegin(),
                                                 nodeRoom.playerNames.cend(),
                                                 [](const std::string &playerName) {
                                                     return getNameValid(playerName);
                                                 });
                       });
}

} // namespace

uint16_t getQuantisedPosition(const int32_t position)
{
    // round to the nearest step, a value halfway between two steps goes up
    const int64_t quantum = ArenaSettings::POSITION_QUANTUM;
    const int64_t steps = (static_cast<int64_t>(position) + quantum / 2 + quantum * 65536) / quantum
                          - 65536;

    // clamp to the 16 bits of the wire
    if (steps < 0) {
        return 0;
    }
    if (steps > std::numeric_limits<uint16_t>::max()) {
        return std::numeric_limits<uint16_t>::max();
    }
    return static_cast<uint16_t>(steps);
}

int32_t getPosition(const uint16_t quantisedPosition)
{
    // the quantum of a step is centred on the step
    return static_cast<int32_t>(quantisedPosition) * ArenaSettings::POSITION_QUANTUM;
}

std::vector<uint8_t> getEntityBlockBytes(const std::vector<EntityState> &entityStates)
{
    // block must hold a bounded number of entities
    if (entityStates.size() > ArenaSettings::MAXIMUM_ENTITY_COUNT) {
        return std::vector<uint8_t>();
    }

    // write every entity, ids must rise and the fields must be of their types
    std::vector<uint8_t> bytes;
    bytes.reserve(entityStates.size() * ArenaDefinitions::ENTITY_BLOCK_SIZE);
    for (size_t index = 0; index < entityStates.size(); ++index) {
        const EntityState &entityState = entityStates[index];
        if (!getEntityStateValid(entityState)
            || (index > 0 && entityState.entityId <= entityStates[index - 1].entityId)) {
            return std::vector<uint8_t>();
        }
        appendUint16(bytes, entityState.entityId);
        bytes.push_back(ArenaDefinitions::fromEntityKindType(entityState.entityKindType));
        appendUint16(bytes, entityState.positionX);
        appendUint16(bytes, entityState.positionY);
        bytes.push_back(ArenaDefinitions::fromDirectionType(entityState.directionType));
        bytes.push_back(entityState.health);
        bytes.push_back(entityState.entityFlags);
    }
    return bytes;
}

bool readEntityBlock(const uint8_t *data, const size_t size, std::vector<EntityState> &entityStates)
{
    // result stays empty unless the whole block is good
    entityStates.clear();

    // size must be a whole number of entities within the bound
    if (size % ArenaDefinitions::ENTITY_BLOCK_SIZE != 0
        || size / ArenaDefinitions::ENTITY_BLOCK_SIZE > ArenaSettings::MAXIMUM_ENTITY_COUNT
        || (data == nullptr && size > 0)) {
        return false;
    }

    // read every entity
    std::vector<EntityState> readEntityStates;
    for (size_t offset = 0; offset < size; offset += ArenaDefinitions::ENTITY_BLOCK_SIZE) {
        const uint8_t *entityData = data + offset;
        EntityState entityState;
        entityState.entityId = getUint16At(entityData);
        entityState.entityKindType = ArenaDefinitions::toEntityKindType(entityData[2]);
        entityState.positionX = getUint16At(entityData + 3);
        entityState.positionY = getUint16At(entityData + 5);
        entityState.directionType = ArenaDefinitions::toDirectionType(entityData[7]);
        entityState.health = entityData[8];
        entityState.entityFlags = entityData[9];

        // fields must be of their types and ids must rise
        if (!getEntityStateValid(entityState)
            || (!readEntityStates.empty()
                && entityState.entityId <= readEntityStates.back().entityId)) {
            return false;
        }
        readEntityStates.push_back(entityState);
    }

    // block read successfully
    entityStates = readEntityStates;
    return true;
}

std::vector<uint8_t> getEntityChangeBytes(const std::vector<EntityChange> &entityChanges)
{
    // list must hold a bounded number of changes
    if (entityChanges.size() > ArenaSettings::MAXIMUM_ENTITY_COUNT) {
        return std::vector<uint8_t>();
    }

    // write every change, ids must rise and the masks must be defined
    std::vector<uint8_t> bytes;
    for (size_t index = 0; index < entityChanges.size(); ++index) {
        const EntityChange &entityChange = entityChanges[index];
        if (!getEntityChangeValid(entityChange)
            || (index > 0 && entityChange.entityId <= entityChanges[index - 1].entityId)) {
            return std::vector<uint8_t>();
        }
        const uint8_t changeMask = entityChange.changeMask;
        const EntityState &entityState = entityChange.entityState;
        appendUint16(bytes, entityChange.entityId);
        bytes.push_back(changeMask);
        if ((changeMask & ArenaDefinitions::CHANGE_KIND) != 0) {
            bytes.push_back(ArenaDefinitions::fromEntityKindType(entityState.entityKindType));
        }
        if ((changeMask & ArenaDefinitions::CHANGE_POSITION) != 0) {
            appendUint16(bytes, entityState.positionX);
            appendUint16(bytes, entityState.positionY);
        }
        if ((changeMask & ArenaDefinitions::CHANGE_FACING) != 0) {
            bytes.push_back(ArenaDefinitions::fromDirectionType(entityState.directionType));
        }
        if ((changeMask & ArenaDefinitions::CHANGE_HEALTH) != 0) {
            bytes.push_back(entityState.health);
        }
        if ((changeMask & ArenaDefinitions::CHANGE_FLAGS) != 0) {
            bytes.push_back(entityState.entityFlags);
        }
    }
    return bytes;
}

bool readEntityChanges(const uint8_t *data,
                       const size_t size,
                       std::vector<EntityChange> &entityChanges)
{
    // result stays empty unless the whole list is good
    entityChanges.clear();
    if (data == nullptr && size > 0) {
        return false;
    }

    // read change after change
    std::vector<EntityChange> readEntityChanges;
    size_t offset = 0;
    while (offset < size) {
        // header must be complete and the list must stay bounded
        if (size - offset < ArenaDefinitions::ENTITY_CHANGE_HEADER_SIZE
            || readEntityChanges.size() >= ArenaSettings::MAXIMUM_ENTITY_COUNT) {
            return false;
        }
        EntityChange entityChange;
        entityChange.entityId = getUint16At(data + offset);
        entityChange.changeMask = data[offset + 2];
        offset += ArenaDefinitions::ENTITY_CHANGE_HEADER_SIZE;

        // mask must hold defined bits, REMOVED stands alone, the ids must rise
        const uint8_t changeMask = entityChange.changeMask;
        if ((changeMask & ~ArenaDefinitions::CHANGE_MASK) != 0
            || ((changeMask & ArenaDefinitions::CHANGE_REMOVED) != 0
                && changeMask != ArenaDefinitions::CHANGE_REMOVED)
            || (!readEntityChanges.empty()
                && entityChange.entityId <= readEntityChanges.back().entityId)) {
            return false;
        }

        // fields that the mask names must be complete
        if (size - offset < getChangeFieldSize(changeMask)) {
            return false;
        }
        EntityState &entityState = entityChange.entityState;
        entityState.entityId = entityChange.entityId;
        if ((changeMask & ArenaDefinitions::CHANGE_KIND) != 0) {
            entityState.entityKindType = ArenaDefinitions::toEntityKindType(data[offset]);
            ++offset;
        }
        if ((changeMask & ArenaDefinitions::CHANGE_POSITION) != 0) {
            entityState.positionX = getUint16At(data + offset);
            entityState.positionY = getUint16At(data + offset + 2);
            offset += 4;
        }
        if ((changeMask & ArenaDefinitions::CHANGE_FACING) != 0) {
            entityState.directionType = ArenaDefinitions::toDirectionType(data[offset]);
            ++offset;
        }
        if ((changeMask & ArenaDefinitions::CHANGE_HEALTH) != 0) {
            entityState.health = data[offset];
            ++offset;
        }
        if ((changeMask & ArenaDefinitions::CHANGE_FLAGS) != 0) {
            entityState.entityFlags = data[offset];
            ++offset;
        }

        // the fields must be of their types
        if (!getEntityChangeValid(entityChange)) {
            return false;
        }
        readEntityChanges.push_back(entityChange);
    }

    // list read successfully
    entityChanges = readEntityChanges;
    return true;
}

std::string getRoomTopic(const uint32_t roomId)
{
    return std::string(ArenaDefinitions::ROOM_TOPIC_PREFIX) + std::to_string(roomId)
           + std::string(ArenaDefinitions::TOPIC_TERMINATOR);
}

std::string getSpectatorTopic(const uint32_t roomId)
{
    return std::string(ArenaDefinitions::SPECTATOR_TOPIC_PREFIX) + std::to_string(roomId)
           + std::string(ArenaDefinitions::TOPIC_TERMINATOR);
}

bool readTopicRoomId(const std::string_view topic, const std::string_view prefix, uint32_t &roomId)
{
    // topic must start with the prefix
    if (topic.size() <= prefix.size() || topic.substr(0, prefix.size()) != prefix) {
        return false;
    }

    // topic must end with the terminator right behind the digits
    const std::string_view rest = topic.substr(prefix.size());
    const std::string_view terminator = ArenaDefinitions::TOPIC_TERMINATOR;
    if (rest.size() < 1 + terminator.size()
        || rest.substr(rest.size() - terminator.size()) != terminator) {
        return false;
    }
    const std::string_view digits = rest.substr(0, rest.size() - terminator.size());

    // digits must be 1 to 10 decimal digits without a leading zero
    static constexpr size_t maximumDigitCount = 10;
    if (digits.empty() || digits.size() > maximumDigitCount
        || (digits.size() > 1 && digits[0] == '0')) {
        return false;
    }
    uint64_t value = 0;
    const bool digitsRead = std::all_of(digits.cbegin(), digits.cend(), [&value](const char digit) {
        if (digit < '0' || digit > '9') {
            return false;
        }
        value = value * 10 + static_cast<uint64_t>(digit - '0');
        return true;
    });
    if (!digitsRead) {
        return false;
    }

    // value must fit the room id
    if (value > std::numeric_limits<uint32_t>::max()) {
        return false;
    }
    roomId = static_cast<uint32_t>(value);
    return true;
}

std::string getTicketAudience(const uint32_t nodeId, const uint32_t roomId)
{
    return std::string(ArenaDefinitions::TICKET_AUDIENCE_PREFIX) + std::to_string(nodeId)
           + std::string(ArenaDefinitions::TICKET_ROOM_INFIX) + std::to_string(roomId);
}

std::string getNodeSubject(const uint32_t nodeId)
{
    return std::string(ArenaDefinitions::NODE_SUBJECT_PREFIX) + std::to_string(nodeId);
}

bool getNameValid(const std::string_view name)
{
    // name must be 1 to 16 characters
    if (name.empty() || name.size() > ArenaSettings::MAXIMUM_NAME_SIZE) {
        return false;
    }

    // every character must be a letter, a digit, a minus or an underscore
    return std::all_of(name.cbegin(), name.cend(), [](const char character) {
        return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z')
               || (character >= '0' && character <= '9') || character == '-' || character == '_';
    });
}

bool getDatagramSizeAllowed(const size_t groupSize, const size_t payloadSize)
{
    // the payload has its own cap, the group and its length byte come on top of it in the datagram
    if (payloadSize > ArenaSettings::DATAGRAM_PAYLOAD_SIZE
        || groupSize > ArenaSettings::MAXIMUM_DATAGRAM_GROUP_SIZE) {
        return false;
    }

    // the length byte, the group and the payload share the buffer of libzmq
    return 1 + groupSize + payloadSize <= ArenaSettings::MAXIMUM_DATAGRAM_SIZE;
}

JoinRequest::JoinRequest(const uint8_t version,
                         const uint32_t roomId,
                         const std::string_view name,
                         const std::vector<uint8_t> &ticket,
                         const std::vector<uint8_t> &sessionId)
    : GenericMessage()
    , version(version)
    , roomId(roomId)
    , name(name)
    , ticket(ticket)
    , sessionId(sessionId)
{
    // session id must have the size of a session id
    if (this->sessionId.size() != ArenaSettings::SESSION_ID_SIZE) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        this->version = 0;
        this->roomId = 0;
        this->name.clear();
        this->ticket.clear();
        this->sessionId.clear();
        return;
    }

    // write the keys and the fields in wire order
    static constexpr uint32_t keyCount = 5; // keys of a join request map
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeMap(keyCount);
    messageWriter.writeString(ArenaDefinitions::VERSION_FIELD);
    messageWriter.writeUint(this->version);
    messageWriter.writeString(ArenaDefinitions::ROOM_FIELD);
    messageWriter.writeUint(this->roomId);
    messageWriter.writeString(ArenaDefinitions::NAME_FIELD);
    messageWriter.writeString(this->name);
    messageWriter.writeString(ArenaDefinitions::TICKET_FIELD);
    messageWriter.writeBinary(this->ticket.data(), this->ticket.size());
    messageWriter.writeString(ArenaDefinitions::SESSION_FIELD);
    messageWriter.writeBinary(this->sessionId.data(), this->sessionId.size());

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->version = 0;
        this->roomId = 0;
        this->name.clear();
        this->ticket.clear();
        this->sessionId.clear();
    }
}

JoinRequest::JoinRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , version(0)
    , roomId(0)
    , name()
    , ticket()
    , sessionId()
{
    // decode the bytes, a version of another arena still decodes so the room can answer it
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> values;
    this->messageStatusType = getOpenedMapStatusType(data,
                                                     size,
                                                     {ArenaDefinitions::VERSION_FIELD,
                                                      ArenaDefinitions::ROOM_FIELD,
                                                      ArenaDefinitions::NAME_FIELD,
                                                      ArenaDefinitions::TICKET_FIELD,
                                                      ArenaDefinitions::SESSION_FIELD},
                                                     values,
                                                     messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields, the session id must have the size of a session id
    uint8_t readVersion = 0;
    uint32_t readRoomId = 0;
    std::string readName;
    std::vector<uint8_t> readTicket;
    std::vector<uint8_t> readSessionId;
    if (!MessageReader::readUint8(values[0], readVersion)
        || !MessageReader::readUint32(values[1], readRoomId)
        || !MessageReader::readString(values[2], Settings::MaximumStringSize, readName)
        || !MessageReader::readBinary(values[3], Settings::MaximumBinarySize, readTicket)
        || !MessageReader::readBinary(values[4], ArenaSettings::SESSION_ID_SIZE, readSessionId)
        || readSessionId.size() != ArenaSettings::SESSION_ID_SIZE) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->version = readVersion;
    this->roomId = readRoomId;
    this->name = readName;
    this->ticket = readTicket;
    this->sessionId = readSessionId;
    this->bytes.assign(data, data + size);
}

uint8_t JoinRequest::getVersion() const
{
    // expose the version
    return this->version;
}

uint32_t JoinRequest::getRoomId() const
{
    // expose the room id
    return this->roomId;
}

std::string JoinRequest::getName() const
{
    // expose the name
    return this->name;
}

const std::vector<uint8_t> &JoinRequest::getTicket() const
{
    // expose the ticket
    return this->ticket;
}

const std::vector<uint8_t> &JoinRequest::getSessionId() const
{
    // expose the session id
    return this->sessionId;
}

JoinResponse::JoinResponse(const JoinResult &joinResult)
    : GenericMessage()
    , joinResult(joinResult)
{
    // status and texts must be within their types
    const bool tickPeriodAllowed = this->joinResult.tickPeriod.count() >= 0
                                   && this->joinResult.tickPeriod.count()
                                          <= std::numeric_limits<uint32_t>::max();
    if (!getArenaStatusDefined(this->joinResult.arenaStatusType) || !tickPeriodAllowed) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        this->joinResult = JoinResult();
        return;
    }

    // write the keys and the fields in wire order
    static constexpr uint32_t keyCount = 8; // keys of a join response map
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeMap(keyCount);
    messageWriter.writeString(ArenaDefinitions::STATUS_FIELD);
    messageWriter.writeUint(ArenaDefinitions::fromArenaStatusType(this->joinResult.arenaStatusType));
    messageWriter.writeString(ArenaDefinitions::ROOM_FIELD);
    messageWriter.writeUint(this->joinResult.roomId);
    messageWriter.writeString(ArenaDefinitions::PLAYER_FIELD);
    messageWriter.writeUint(this->joinResult.entityId);
    messageWriter.writeString(ArenaDefinitions::TICK_FIELD);
    messageWriter.writeUint(this->joinResult.tick);
    messageWriter.writeString(ArenaDefinitions::TICK_PERIOD_FIELD);
    messageWriter.writeUint(static_cast<uint64_t>(this->joinResult.tickPeriod.count()));
    messageWriter.writeString(ArenaDefinitions::SEED_FIELD);
    messageWriter.writeUint(this->joinResult.seed);
    messageWriter.writeString(ArenaDefinitions::SNAPSHOT_ENDPOINT_FIELD);
    messageWriter.writeString(this->joinResult.snapshotEndpoint);
    messageWriter.writeString(ArenaDefinitions::RESUMED_FIELD);
    messageWriter.writeBool(this->joinResult.resumed);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->joinResult = JoinResult();
    }
}

JoinResponse::JoinResponse(const uint8_t *data, const size_t size)
    : GenericMessage()
    , joinResult()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> values;
    this->messageStatusType = getOpenedMapStatusType(data,
                                                     size,
                                                     {ArenaDefinitions::STATUS_FIELD,
                                                      ArenaDefinitions::ROOM_FIELD,
                                                      ArenaDefinitions::PLAYER_FIELD,
                                                      ArenaDefinitions::TICK_FIELD,
                                                      ArenaDefinitions::TICK_PERIOD_FIELD,
                                                      ArenaDefinitions::SEED_FIELD,
                                                      ArenaDefinitions::SNAPSHOT_ENDPOINT_FIELD,
                                                      ArenaDefinitions::RESUMED_FIELD},
                                                     values,
                                                     messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields
    uint8_t statusAsInteger = 0;
    uint32_t tickPeriodCount = 0;
    JoinResult readJoinResult;
    if (!MessageReader::readUint8(values[0], statusAsInteger)
        || !MessageReader::readUint32(values[1], readJoinResult.roomId)
        || !MessageReader::readUint16(values[2], readJoinResult.entityId)
        || !MessageReader::readUint64(values[3], readJoinResult.tick)
        || !MessageReader::readUint32(values[4], tickPeriodCount)
        || !MessageReader::readUint64(values[5], readJoinResult.seed)
        || !MessageReader::readString(values[6],
                                      Settings::MaximumStringSize,
                                      readJoinResult.snapshotEndpoint)
        || !MessageReader::readBool(values[7], readJoinResult.resumed)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // status must be one of the protocol
    readJoinResult.arenaStatusType = ArenaDefinitions::toArenaStatusType(statusAsInteger);
    if (!getArenaStatusDefined(readJoinResult.arenaStatusType)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    readJoinResult.tickPeriod = std::chrono::milliseconds(tickPeriodCount);
    this->joinResult = readJoinResult;
    this->bytes.assign(data, data + size);
}

const JoinResult &JoinResponse::getJoinResult() const
{
    // expose the join result
    return this->joinResult;
}

InputMessage::InputMessage(const uint64_t sequence, const uint64_t tick, const uint8_t inputFlags)
    : GenericMessage()
    , sequence(sequence)
    , tick(tick)
    , inputFlags(inputFlags)
{
    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(ArenaDefinitions::INPUT_FIELD_COUNT));
    messageWriter.writeUint(this->sequence);
    messageWriter.writeUint(this->tick);
    messageWriter.writeUint(this->inputFlags);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->sequence = 0;
        this->tick = 0;
        this->inputFlags = 0;
    }
}

InputMessage::InputMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , sequence(0)
    , tick(0)
    , inputFlags(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedArrayStatusType(data,
                                                       size,
                                                       ArenaDefinitions::INPUT_FIELD_COUNT,
                                                       elements,
                                                       messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order, flags that are not defined are the business of the input queue
    uint64_t readSequence = 0;
    uint64_t readTick = 0;
    uint8_t readInputFlags = 0;
    if (!MessageReader::readUint64(elements[0], readSequence)
        || !MessageReader::readUint64(elements[1], readTick)
        || !MessageReader::readUint8(elements[2], readInputFlags)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->sequence = readSequence;
    this->tick = readTick;
    this->inputFlags = readInputFlags;
    this->bytes.assign(data, data + size);
}

uint64_t InputMessage::getSequence() const
{
    // expose the sequence
    return this->sequence;
}

uint64_t InputMessage::getTick() const
{
    // expose the tick
    return this->tick;
}

uint8_t InputMessage::getInputFlags() const
{
    // expose the input flags
    return this->inputFlags;
}

KeyframeMessage::KeyframeMessage(const uint64_t tick,
                                 const uint64_t acknowledgedSequence,
                                 const std::vector<EntityState> &entityStates)
    : GenericMessage()
    , tick(tick)
    , acknowledgedSequence(acknowledgedSequence)
    , entityStates(entityStates)
{
    // block must be one that a reader accepts, an empty block is a block of no entities
    const std::vector<uint8_t> entityBlock = getEntityBlockBytes(this->entityStates);
    if (entityBlock.empty() && !this->entityStates.empty()) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        this->tick = 0;
        this->acknowledgedSequence = 0;
        this->entityStates.clear();
        return;
    }

    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(ArenaDefinitions::KEYFRAME_FIELD_COUNT));
    messageWriter.writeUint(this->tick);
    messageWriter.writeUint(this->acknowledgedSequence);
    messageWriter.writeBinary(entityBlock.data(), entityBlock.size());

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->tick = 0;
        this->acknowledgedSequence = 0;
        this->entityStates.clear();
    }
}

KeyframeMessage::KeyframeMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , tick(0)
    , acknowledgedSequence(0)
    , entityStates()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedArrayStatusType(data,
                                                       size,
                                                       ArenaDefinitions::KEYFRAME_FIELD_COUNT,
                                                       elements,
                                                       messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readTick = 0;
    uint64_t readAcknowledgedSequence = 0;
    std::vector<uint8_t> entityBlock;
    std::vector<EntityState> readEntityStates;
    if (!MessageReader::readUint64(elements[0], readTick)
        || !MessageReader::readUint64(elements[1], readAcknowledgedSequence)
        || !MessageReader::readBinary(elements[2], Settings::MaximumBinarySize, entityBlock)
        || !readEntityBlock(entityBlock.data(), entityBlock.size(), readEntityStates)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->tick = readTick;
    this->acknowledgedSequence = readAcknowledgedSequence;
    this->entityStates = readEntityStates;
    this->bytes.assign(data, data + size);
}

uint64_t KeyframeMessage::getTick() const
{
    // expose the tick
    return this->tick;
}

uint64_t KeyframeMessage::getAcknowledgedSequence() const
{
    // expose the acknowledged sequence
    return this->acknowledgedSequence;
}

const std::vector<EntityState> &KeyframeMessage::getEntityStates() const
{
    // expose the entity states
    return this->entityStates;
}

DeltaMessage::DeltaMessage(const uint64_t tick,
                           const uint64_t baseTick,
                           const uint64_t acknowledgedSequence,
                           const std::vector<EntityChange> &entityChanges)
    : GenericMessage()
    , tick(tick)
    , baseTick(baseTick)
    , acknowledgedSequence(acknowledgedSequence)
    , entityChanges(entityChanges)
{
    // changes must be ones that a reader accepts, an empty list is a delta of no changes
    const std::vector<uint8_t> changeBytes = getEntityChangeBytes(this->entityChanges);
    if (changeBytes.empty() && !this->entityChanges.empty()) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        this->tick = 0;
        this->baseTick = 0;
        this->acknowledgedSequence = 0;
        this->entityChanges.clear();
        return;
    }

    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(ArenaDefinitions::DELTA_FIELD_COUNT));
    messageWriter.writeUint(this->tick);
    messageWriter.writeUint(this->baseTick);
    messageWriter.writeUint(this->acknowledgedSequence);
    messageWriter.writeBinary(changeBytes.data(), changeBytes.size());

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->tick = 0;
        this->baseTick = 0;
        this->acknowledgedSequence = 0;
        this->entityChanges.clear();
    }
}

DeltaMessage::DeltaMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , tick(0)
    , baseTick(0)
    , acknowledgedSequence(0)
    , entityChanges()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedArrayStatusType(data,
                                                       size,
                                                       ArenaDefinitions::DELTA_FIELD_COUNT,
                                                       elements,
                                                       messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint64_t readTick = 0;
    uint64_t readBaseTick = 0;
    uint64_t readAcknowledgedSequence = 0;
    std::vector<uint8_t> changeBytes;
    std::vector<EntityChange> decodedEntityChanges;
    if (!MessageReader::readUint64(elements[0], readTick)
        || !MessageReader::readUint64(elements[1], readBaseTick)
        || !MessageReader::readUint64(elements[2], readAcknowledgedSequence)
        || !MessageReader::readBinary(elements[3], Settings::MaximumBinarySize, changeBytes)
        || !ArenaMessages::readEntityChanges(changeBytes.data(),
                                             changeBytes.size(),
                                             decodedEntityChanges)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->tick = readTick;
    this->baseTick = readBaseTick;
    this->acknowledgedSequence = readAcknowledgedSequence;
    this->entityChanges = decodedEntityChanges;
    this->bytes.assign(data, data + size);
}

uint64_t DeltaMessage::getTick() const
{
    // expose the tick
    return this->tick;
}

uint64_t DeltaMessage::getBaseTick() const
{
    // expose the base tick
    return this->baseTick;
}

uint64_t DeltaMessage::getAcknowledgedSequence() const
{
    // expose the acknowledged sequence
    return this->acknowledgedSequence;
}

const std::vector<EntityChange> &DeltaMessage::getEntityChanges() const
{
    // expose the entity changes
    return this->entityChanges;
}

NackMessage::NackMessage(const ArenaDefinitions::ChannelType channelType, const uint64_t lastTick)
    : GenericMessage()
    , channelType(channelType)
    , lastTick(lastTick)
{
    // channel must be one that a NACK names
    if (!getNackChannelDefined(this->channelType)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        this->channelType = ArenaDefinitions::ChannelType::UNKNOWN;
        this->lastTick = 0;
        return;
    }

    // write the fields in wire order
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(ArenaDefinitions::NACK_FIELD_COUNT));
    messageWriter.writeUint(ArenaDefinitions::fromChannelType(this->channelType));
    messageWriter.writeUint(this->lastTick);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->channelType = ArenaDefinitions::ChannelType::UNKNOWN;
        this->lastTick = 0;
    }
}

NackMessage::NackMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , channelType(ArenaDefinitions::ChannelType::UNKNOWN)
    , lastTick(0)
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedArrayStatusType(data,
                                                       size,
                                                       ArenaDefinitions::NACK_FIELD_COUNT,
                                                       elements,
                                                       messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields in wire order
    uint8_t channelAsInteger = 0;
    uint64_t readLastTick = 0;
    if (!MessageReader::readUint8(elements[0], channelAsInteger)
        || !MessageReader::readUint64(elements[1], readLastTick)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // channel must be one that a NACK names
    const ArenaDefinitions::ChannelType readChannelType = ArenaDefinitions::toChannelType(
        channelAsInteger);
    if (!getNackChannelDefined(readChannelType)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->channelType = readChannelType;
    this->lastTick = readLastTick;
    this->bytes.assign(data, data + size);
}

ArenaDefinitions::ChannelType NackMessage::getChannelType() const
{
    // expose the channel type
    return this->channelType;
}

uint64_t NackMessage::getLastTick() const
{
    // expose the last tick
    return this->lastTick;
}

KickMessage::KickMessage(const ArenaDefinitions::KickReasonType kickReasonType,
                         const std::string_view text)
    : GenericMessage()
    , kickReasonType(kickReasonType)
    , text(text)
{
    // reason must be one of the protocol
    if (!getKickReasonDefined(this->kickReasonType)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        this->kickReasonType = ArenaDefinitions::KickReasonType::UNKNOWN;
        this->text.clear();
        return;
    }

    // write the keys and the fields in wire order
    static constexpr uint32_t keyCount = 2; // keys of a kick map
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeMap(keyCount);
    messageWriter.writeString(ArenaDefinitions::REASON_FIELD);
    messageWriter.writeUint(ArenaDefinitions::fromKickReasonType(this->kickReasonType));
    messageWriter.writeString(ArenaDefinitions::TEXT_FIELD);
    messageWriter.writeString(this->text);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->kickReasonType = ArenaDefinitions::KickReasonType::UNKNOWN;
        this->text.clear();
    }
}

KickMessage::KickMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , kickReasonType(ArenaDefinitions::KickReasonType::UNKNOWN)
    , text()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> values;
    this->messageStatusType = getOpenedMapStatusType(data,
                                                     size,
                                                     {ArenaDefinitions::REASON_FIELD,
                                                      ArenaDefinitions::TEXT_FIELD},
                                                     values,
                                                     messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields
    uint8_t reasonAsInteger = 0;
    std::string readText;
    if (!MessageReader::readUint8(values[0], reasonAsInteger)
        || !MessageReader::readString(values[1], Settings::MaximumStringSize, readText)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // reason must be one of the protocol
    const ArenaDefinitions::KickReasonType readKickReasonType = ArenaDefinitions::toKickReasonType(
        reasonAsInteger);
    if (!getKickReasonDefined(readKickReasonType)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->kickReasonType = readKickReasonType;
    this->text = readText;
    this->bytes.assign(data, data + size);
}

ArenaDefinitions::KickReasonType KickMessage::getKickReasonType() const
{
    // expose the kick reason type
    return this->kickReasonType;
}

std::string KickMessage::getText() const
{
    // expose the text
    return this->text;
}

LeaveMessage::LeaveMessage()
    : GenericMessage()
{
    // write the empty array
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(static_cast<uint32_t>(ArenaDefinitions::LEAVE_FIELD_COUNT));

    // keep the bytes
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
}

LeaveMessage::LeaveMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    this->messageStatusType = getOpenedArrayStatusType(data,
                                                       size,
                                                       ArenaDefinitions::LEAVE_FIELD_COUNT,
                                                       elements,
                                                       messageReader);
    if (!this->getValid()) {
        return;
    }

    // keep the bytes that the message came from
    this->bytes.assign(data, data + size);
}

RosterMessage::RosterMessage(const uint64_t tick, const std::vector<RosterEntry> &rosterEntries)
    : GenericMessage()
    , tick(tick)
    , rosterEntries(rosterEntries)
{
    // entries must be ones that a reader accepts
    if (!getRosterEntriesValid(this->rosterEntries)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        this->tick = 0;
        this->rosterEntries.clear();
        return;
    }

    // write the keys and the fields in wire order
    static constexpr uint32_t keyCount = 2; // keys of a roster map
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeMap(keyCount);
    messageWriter.writeString(ArenaDefinitions::TICK_FIELD);
    messageWriter.writeUint(this->tick);
    messageWriter.writeString(ArenaDefinitions::PLAYERS_FIELD);
    writeRosterEntries(messageWriter, this->rosterEntries);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->tick = 0;
        this->rosterEntries.clear();
    }
}

RosterMessage::RosterMessage(const uint8_t *data, const size_t size)
    : GenericMessage()
    , tick(0)
    , rosterEntries()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> values;
    this->messageStatusType = getOpenedMapStatusType(data,
                                                     size,
                                                     {ArenaDefinitions::TICK_FIELD,
                                                      ArenaDefinitions::PLAYERS_FIELD},
                                                     values,
                                                     messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the tick and the players
    uint64_t readTick = 0;
    std::vector<msgpack::object> playerObjects;
    if (!MessageReader::readUint64(values[0], readTick)
        || !MessageReader::readArray(values[1], 0, playerObjects)
        || playerObjects.size() > ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // read every player as an array of its entity id, its name and its score
    std::vector<RosterEntry> readRosterEntries;
    const bool playersRead
        = std::all_of(playerObjects.cbegin(),
                      playerObjects.cend(),
                      [&readRosterEntries](const msgpack::object &playerObject) {
                          // read the fields of one player
                          std::vector<msgpack::object> playerElements;
                          RosterEntry rosterEntry;
                          if (!MessageReader::readArray(playerObject,
                                                        ArenaDefinitions::ROSTER_ENTRY_FIELD_COUNT,
                                                        playerElements)
                              || playerElements.size() != ArenaDefinitions::ROSTER_ENTRY_FIELD_COUNT
                              || !MessageReader::readUint16(playerElements[0], rosterEntry.entityId)
                              || !MessageReader::readString(playerElements[1],
                                                            ArenaSettings::MAXIMUM_NAME_SIZE,
                                                            rosterEntry.name)
                              || !MessageReader::readUint32(playerElements[2], rosterEntry.score)) {
                              return false;
                          }

                          // keep the player
                          readRosterEntries.push_back(rosterEntry);
                          return true;
                      });
    if (!playersRead || !getRosterEntriesValid(readRosterEntries)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->tick = readTick;
    this->rosterEntries = readRosterEntries;
    this->bytes.assign(data, data + size);
}

uint64_t RosterMessage::getTick() const
{
    // expose the tick
    return this->tick;
}

const std::vector<RosterEntry> &RosterMessage::getRosterEntries() const
{
    // expose the roster entries
    return this->rosterEntries;
}

MatchRequest::MatchRequest(const uint8_t version,
                           const std::string_view name,
                           const uint32_t previousRoomId)
    : GenericMessage()
    , version(version)
    , name(name)
    , previousRoomId(previousRoomId)
{
    // write the keys and the fields in wire order
    static constexpr uint32_t keyCount = 3; // keys of a match request map
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeMap(keyCount);
    messageWriter.writeString(ArenaDefinitions::VERSION_FIELD);
    messageWriter.writeUint(this->version);
    messageWriter.writeString(ArenaDefinitions::NAME_FIELD);
    messageWriter.writeString(this->name);
    messageWriter.writeString(ArenaDefinitions::PREVIOUS_ROOM_FIELD);
    messageWriter.writeUint(this->previousRoomId);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->version = 0;
        this->name.clear();
        this->previousRoomId = 0;
    }
}

MatchRequest::MatchRequest(const uint8_t *data, const size_t size)
    : GenericMessage()
    , version(0)
    , name()
    , previousRoomId(0)
{
    // decode the bytes, a version of another arena still decodes so the lobby can answer it
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> values;
    this->messageStatusType = getOpenedMapStatusType(data,
                                                     size,
                                                     {ArenaDefinitions::VERSION_FIELD,
                                                      ArenaDefinitions::NAME_FIELD,
                                                      ArenaDefinitions::PREVIOUS_ROOM_FIELD},
                                                     values,
                                                     messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields
    uint8_t readVersion = 0;
    std::string readName;
    uint32_t readPreviousRoomId = 0;
    if (!MessageReader::readUint8(values[0], readVersion)
        || !MessageReader::readString(values[1], Settings::MaximumStringSize, readName)
        || !MessageReader::readUint32(values[2], readPreviousRoomId)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->version = readVersion;
    this->name = readName;
    this->previousRoomId = readPreviousRoomId;
    this->bytes.assign(data, data + size);
}

uint8_t MatchRequest::getVersion() const
{
    // expose the version
    return this->version;
}

std::string MatchRequest::getName() const
{
    // expose the name
    return this->name;
}

uint32_t MatchRequest::getPreviousRoomId() const
{
    // expose the previous room id
    return this->previousRoomId;
}

MatchResponse::MatchResponse(const MatchResult &matchResult)
    : GenericMessage()
    , matchResult(matchResult)
{
    // status and key must be of their types
    if (!getArenaStatusDefined(this->matchResult.arenaStatusType)
        || !getServerKeyAllowed(this->matchResult.serverKey)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        this->matchResult = MatchResult();
        return;
    }

    // write the keys and the fields in wire order
    static constexpr uint32_t keyCount = 8; // keys of a match response map
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeMap(keyCount);
    messageWriter.writeString(ArenaDefinitions::STATUS_FIELD);
    messageWriter.writeUint(
        ArenaDefinitions::fromArenaStatusType(this->matchResult.arenaStatusType));
    messageWriter.writeString(ArenaDefinitions::ROOM_FIELD);
    messageWriter.writeUint(this->matchResult.roomId);
    messageWriter.writeString(ArenaDefinitions::NODE_FIELD);
    messageWriter.writeUint(this->matchResult.nodeId);
    messageWriter.writeString(ArenaDefinitions::COMMAND_ENDPOINT_FIELD);
    messageWriter.writeString(this->matchResult.commandEndpoint);
    messageWriter.writeString(ArenaDefinitions::SNAPSHOT_ENDPOINT_FIELD);
    messageWriter.writeString(this->matchResult.snapshotEndpoint);
    messageWriter.writeString(ArenaDefinitions::SERVER_KEY_FIELD);
    messageWriter.writeString(this->matchResult.serverKey);
    messageWriter.writeString(ArenaDefinitions::TICKET_FIELD);
    messageWriter.writeBinary(this->matchResult.ticket.data(), this->matchResult.ticket.size());
    messageWriter.writeString(ArenaDefinitions::REPLACED_FIELD);
    messageWriter.writeBool(this->matchResult.replaced);

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->matchResult = MatchResult();
    }
}

MatchResponse::MatchResponse(const uint8_t *data, const size_t size)
    : GenericMessage()
    , matchResult()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> values;
    this->messageStatusType = getOpenedMapStatusType(data,
                                                     size,
                                                     {ArenaDefinitions::STATUS_FIELD,
                                                      ArenaDefinitions::ROOM_FIELD,
                                                      ArenaDefinitions::NODE_FIELD,
                                                      ArenaDefinitions::COMMAND_ENDPOINT_FIELD,
                                                      ArenaDefinitions::SNAPSHOT_ENDPOINT_FIELD,
                                                      ArenaDefinitions::SERVER_KEY_FIELD,
                                                      ArenaDefinitions::TICKET_FIELD,
                                                      ArenaDefinitions::REPLACED_FIELD},
                                                     values,
                                                     messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the fields
    uint8_t statusAsInteger = 0;
    MatchResult readMatchResult;
    if (!MessageReader::readUint8(values[0], statusAsInteger)
        || !MessageReader::readUint32(values[1], readMatchResult.roomId)
        || !MessageReader::readUint32(values[2], readMatchResult.nodeId)
        || !MessageReader::readString(values[3],
                                      Settings::MaximumStringSize,
                                      readMatchResult.commandEndpoint)
        || !MessageReader::readString(values[4],
                                      Settings::MaximumStringSize,
                                      readMatchResult.snapshotEndpoint)
        || !MessageReader::readString(values[5],
                                      Settings::MaximumStringSize,
                                      readMatchResult.serverKey)
        || !MessageReader::readBinary(values[6], Settings::MaximumBinarySize, readMatchResult.ticket)
        || !MessageReader::readBool(values[7], readMatchResult.replaced)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // status must be one of the protocol
    readMatchResult.arenaStatusType = ArenaDefinitions::toArenaStatusType(statusAsInteger);
    if (!getArenaStatusDefined(readMatchResult.arenaStatusType)
        || !getServerKeyAllowed(readMatchResult.serverKey)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->matchResult = readMatchResult;
    this->bytes.assign(data, data + size);
}

const MatchResult &MatchResponse::getMatchResult() const
{
    // expose the match result
    return this->matchResult;
}

NodeReport::NodeReport(const NodeStatus &nodeStatus)
    : GenericMessage()
    , nodeStatus(nodeStatus)
{
    // the server key and the rooms must be ones that a reader accepts
    if (!getNodeStatusValid(this->nodeStatus)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        this->nodeStatus = NodeStatus();
        return;
    }

    // write the keys and the fields in wire order
    static constexpr uint32_t keyCount = 8; // keys of a node report map
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeMap(keyCount);
    messageWriter.writeString(ArenaDefinitions::NODE_FIELD);
    messageWriter.writeUint(this->nodeStatus.nodeId);
    messageWriter.writeString(ArenaDefinitions::ENDPOINTS_FIELD);
    messageWriter.writeArray(static_cast<uint32_t>(ArenaDefinitions::NODE_ENDPOINT_COUNT));
    messageWriter.writeString(this->nodeStatus.commandEndpoint);
    messageWriter.writeString(this->nodeStatus.snapshotEndpoint);
    messageWriter.writeString(this->nodeStatus.spectatorEndpoint);
    messageWriter.writeString(ArenaDefinitions::SERVER_KEY_FIELD);
    messageWriter.writeString(this->nodeStatus.serverKey);
    messageWriter.writeString(ArenaDefinitions::CAPACITY_FIELD);
    messageWriter.writeUint(this->nodeStatus.capacity);
    messageWriter.writeString(ArenaDefinitions::PLAYER_COUNT_FIELD);
    messageWriter.writeUint(this->nodeStatus.playerCount);
    messageWriter.writeString(ArenaDefinitions::TICK_TIME_FIELD);
    messageWriter.writeUint(this->nodeStatus.tickTimeP99);
    messageWriter.writeString(ArenaDefinitions::ROOMS_FIELD);
    messageWriter.writeArray(static_cast<uint32_t>(this->nodeStatus.nodeRooms.size()));
    std::for_each(this->nodeStatus.nodeRooms.cbegin(),
                  this->nodeStatus.nodeRooms.cend(),
                  [&messageWriter](const NodeRoom &nodeRoom) {
                      // write one room with the names of its players
                      messageWriter.writeArray(
                          static_cast<uint32_t>(ArenaDefinitions::NODE_ROOM_FIELD_COUNT));
                      messageWriter.writeUint(nodeRoom.roomId);
                      messageWriter.writeArray(static_cast<uint32_t>(nodeRoom.playerNames.size()));
                      std::for_each(nodeRoom.playerNames.cbegin(),
                                    nodeRoom.playerNames.cend(),
                                    [&messageWriter](const std::string &playerName) {
                                        messageWriter.writeString(playerName);
                                    });
                  });
    messageWriter.writeString(ArenaDefinitions::TOKEN_FIELD);
    messageWriter.writeBinary(this->nodeStatus.token.data(), this->nodeStatus.token.size());

    // keep the bytes and drop the fields of a message that is not built
    this->messageStatusType = getBuiltMessageStatusType(messageWriter, this->bytes);
    if (!this->getValid()) {
        this->nodeStatus = NodeStatus();
    }
}

NodeReport::NodeReport(const uint8_t *data, const size_t size)
    : GenericMessage()
    , nodeStatus()
{
    // decode the bytes
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> values;
    this->messageStatusType = getOpenedMapStatusType(data,
                                                     size,
                                                     {ArenaDefinitions::NODE_FIELD,
                                                      ArenaDefinitions::ENDPOINTS_FIELD,
                                                      ArenaDefinitions::SERVER_KEY_FIELD,
                                                      ArenaDefinitions::CAPACITY_FIELD,
                                                      ArenaDefinitions::PLAYER_COUNT_FIELD,
                                                      ArenaDefinitions::TICK_TIME_FIELD,
                                                      ArenaDefinitions::ROOMS_FIELD,
                                                      ArenaDefinitions::TOKEN_FIELD},
                                                     values,
                                                     messageReader);
    if (!this->getValid()) {
        return;
    }

    // read the plain fields
    NodeStatus readNodeStatus;
    std::vector<msgpack::object> endpointObjects;
    std::vector<msgpack::object> roomObjects;
    if (!MessageReader::readUint32(values[0], readNodeStatus.nodeId)
        || !MessageReader::readArray(values[1], 0, endpointObjects)
        || endpointObjects.size() != ArenaDefinitions::NODE_ENDPOINT_COUNT
        || !MessageReader::readString(values[2],
                                      Settings::MaximumStringSize,
                                      readNodeStatus.serverKey)
        || !MessageReader::readUint32(values[3], readNodeStatus.capacity)
        || !MessageReader::readUint32(values[4], readNodeStatus.playerCount)
        || !MessageReader::readUint32(values[5], readNodeStatus.tickTimeP99)
        || !MessageReader::readArray(values[6], 0, roomObjects)
        || roomObjects.size() > ArenaSettings::MAXIMUM_ROOM_COUNT
        || !MessageReader::readBinary(values[7], Settings::MaximumBinarySize, readNodeStatus.token)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // read the three endpoints in their order
    if (!MessageReader::readString(endpointObjects[0],
                                   Settings::MaximumStringSize,
                                   readNodeStatus.commandEndpoint)
        || !MessageReader::readString(endpointObjects[1],
                                      Settings::MaximumStringSize,
                                      readNodeStatus.snapshotEndpoint)
        || !MessageReader::readString(endpointObjects[2],
                                      Settings::MaximumStringSize,
                                      readNodeStatus.spectatorEndpoint)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // read every room as an array of its id and the names of its players
    const bool roomsRead
        = std::all_of(roomObjects.cbegin(),
                      roomObjects.cend(),
                      [&readNodeStatus](const msgpack::object &roomObject) {
                          // read the fields of one room
                          std::vector<msgpack::object> roomElements;
                          std::vector<msgpack::object> nameObjects;
                          NodeRoom nodeRoom;
                          if (!MessageReader::readArray(roomObject,
                                                        ArenaDefinitions::NODE_ROOM_FIELD_COUNT,
                                                        roomElements)
                              || roomElements.size() != ArenaDefinitions::NODE_ROOM_FIELD_COUNT
                              || !MessageReader::readUint32(roomElements[0], nodeRoom.roomId)
                              || !MessageReader::readArray(roomElements[1], 0, nameObjects)
                              || nameObjects.size() > ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM) {
                              return false;
                          }

                          // read every name
                          const bool namesRead = std::all_of(
                              nameObjects.cbegin(),
                              nameObjects.cend(),
                              [&nodeRoom](const msgpack::object &nameObject) {
                                  std::string playerName;
                                  if (!MessageReader::readString(nameObject,
                                                                 ArenaSettings::MAXIMUM_NAME_SIZE,
                                                                 playerName)) {
                                      return false;
                                  }
                                  nodeRoom.playerNames.push_back(playerName);
                                  return true;
                              });
                          if (!namesRead) {
                              return false;
                          }

                          // keep the room
                          readNodeStatus.nodeRooms.push_back(nodeRoom);
                          return true;
                      });
    if (!roomsRead || !getNodeStatusValid(readNodeStatus)) {
        this->messageStatusType = Definitions::MessageStatusType::MALFORMED_PAYLOAD;
        return;
    }

    // keep the fields and the bytes that they came from
    this->nodeStatus = readNodeStatus;
    this->bytes.assign(data, data + size);
}

const NodeStatus &NodeReport::getNodeStatus() const
{
    // expose the node status
    return this->nodeStatus;
}

} // namespace netcom::ArenaMessages
