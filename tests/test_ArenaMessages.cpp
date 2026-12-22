#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"
#include "../message/include/MessageInspector.h"
#include "../message/include/MessageWriter.h"

using namespace netcom;
using namespace std::chrono_literals;

class TestArenaMessages
{
public:
    /*
     * Arena messages test fixture.
     */
    TestArenaMessages()
        : zeroKey("0rJua1Qkhq2)}4G4gS)W5Ft->6=4P585:Cl9uDpB")
        , commandEndpoint("tcp://127.0.0.1:5582")
        , snapshotEndpoint("tcp://127.0.0.1:5593")
        , spectatorEndpoint("tcp://127.0.0.1:5587")
    {}
    ~TestArenaMessages() = default;

    // delete copy and move operators
    TestArenaMessages(const TestArenaMessages &other) = delete;
    TestArenaMessages &operator=(const TestArenaMessages &other) = delete;
    TestArenaMessages(TestArenaMessages &&other) noexcept = delete;
    TestArenaMessages &operator=(TestArenaMessages &&other) noexcept = delete;

    /*
     * One named field of a map message, the value already encoded.
     */
    using Field = std::pair<std::string, std::vector<uint8_t>>;

    /*
     * Read a file into bytes.
     * Get false when the file can not be opened.
     */
    [[nodiscard]] static bool readFile(const std::string &path, std::vector<uint8_t> &content)
    {
        // file must be opened
        std::ifstream file(path, std::ios::in | std::ios::binary);
        if (!file.is_open()) {
            return false;
        }

        // read all bytes
        content.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());

        // file read successfully
        return true;
    }

    /*
     * Read a golden file that tools/msgpack_reference.py wrote.
     * Get empty bytes when the file is in neither place.
     */
    [[nodiscard]] static std::vector<uint8_t> readGoldenFile(const std::string &name)
    {
        // try the copy that CMake put next to the test executable
        std::vector<uint8_t> content;
        const std::string fileName = name + ".msgpack";
        if (readFile("tests/test_data/arena/" + fileName, content)) {
            return content;
        }

        // try the source tree next to this file
        const std::string sourcePath = __FILE__;
        const std::string sourceDirectory = sourcePath.substr(0, sourcePath.find_last_of("/\\") + 1);
        if (readFile(sourceDirectory + "test_data/arena/" + fileName, content)) {
            return content;
        }

        // golden file is missing
        return std::vector<uint8_t>();
    }

    /*
     * Get a number of bytes that count up from a first value.
     */
    [[nodiscard]] static std::vector<uint8_t> getSequenceBytes(const uint8_t first,
                                                               const size_t count)
    {
        std::vector<uint8_t> bytes(count);
        std::iota(bytes.begin(), bytes.end(), first);
        return bytes;
    }

    /*
     * Get the first number that a 32-bit field can not hold.
     */
    [[nodiscard]] static uint64_t getAbove32Bits()
    {
        return static_cast<uint64_t>(std::numeric_limits<uint32_t>::max()) + 1;
    }

    /*
     * Get the bytes of one unsigned integer field.
     */
    [[nodiscard]] static std::vector<uint8_t> getUintBytes(const uint64_t value)
    {
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeUint(value);
        return messageWriter.getBytes();
    }

    /*
     * Get the bytes of one string field.
     */
    [[nodiscard]] static std::vector<uint8_t> getStringBytes(const std::string &value)
    {
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeString(value);
        return messageWriter.getBytes();
    }

    /*
     * Get the bytes of one binary field.
     */
    [[nodiscard]] static std::vector<uint8_t> getBinaryBytes(const std::vector<uint8_t> &value)
    {
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeBinary(value.data(), value.size());
        return messageWriter.getBytes();
    }

    /*
     * Get the bytes of one boolean field.
     */
    [[nodiscard]] static std::vector<uint8_t> getBoolBytes(const bool value)
    {
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeBool(value);
        return messageWriter.getBytes();
    }

    /*
     * Get the bytes of a nil field.
     */
    [[nodiscard]] static std::vector<uint8_t> getNilBytes()
    {
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeNil();
        return messageWriter.getBytes();
    }

    /*
     * Get the bytes of an array of fields that are already encoded.
     */
    [[nodiscard]] static std::vector<uint8_t> getArrayBytes(
        const std::vector<std::vector<uint8_t>> &fields)
    {
        // write the header and the fields in turn
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeArray(static_cast<uint32_t>(fields.size()));
        std::vector<uint8_t> bytes = messageWriter.getBytes();
        std::for_each(fields.cbegin(), fields.cend(), [&bytes](const std::vector<uint8_t> &field) {
            bytes.insert(bytes.end(), field.cbegin(), field.cend());
        });
        return bytes;
    }

    /*
     * Get the bytes of a map of named fields in the given order.
     */
    [[nodiscard]] static std::vector<uint8_t> getMapBytes(const std::vector<Field> &fields)
    {
        // write the header and the pairs in turn
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeMap(static_cast<uint32_t>(fields.size()));
        std::vector<uint8_t> bytes = messageWriter.getBytes();
        std::for_each(fields.cbegin(), fields.cend(), [&bytes](const Field &field) {
            const std::vector<uint8_t> keyBytes = getStringBytes(field.first);
            bytes.insert(bytes.end(), keyBytes.cbegin(), keyBytes.cend());
            bytes.insert(bytes.end(), field.second.cbegin(), field.second.cend());
        });
        return bytes;
    }

    /*
     * Get the state of one entity.
     */
    [[nodiscard]] static ArenaMessages::EntityState getEntityState(
        const uint16_t entityId,
        const ArenaDefinitions::EntityKindType entityKindType,
        const uint16_t positionX,
        const uint16_t positionY,
        const ArenaDefinitions::DirectionType directionType,
        const uint8_t health,
        const uint8_t entityFlags)
    {
        ArenaMessages::EntityState entityState;
        entityState.entityId = entityId;
        entityState.entityKindType = entityKindType;
        entityState.positionX = positionX;
        entityState.positionY = positionY;
        entityState.directionType = directionType;
        entityState.health = health;
        entityState.entityFlags = entityFlags;
        return entityState;
    }

    /*
     * Get the states of a number of entities with rising ids from 1 and every kind in turn.
     */
    [[nodiscard]] static std::vector<ArenaMessages::EntityState> getEntityStates(const size_t count)
    {
        std::vector<ArenaMessages::EntityState> entityStates;
        for (size_t index = 0; index < count; ++index) {
            const uint16_t entityId = static_cast<uint16_t>(index + 1);
            const uint8_t kind = static_cast<uint8_t>(index % 3 + 1);
            const uint8_t direction = static_cast<uint8_t>(index % 8 + 1);
            entityStates.push_back(getEntityState(entityId,
                                                  ArenaDefinitions::toEntityKindType(kind),
                                                  static_cast<uint16_t>(100 + index),
                                                  static_cast<uint16_t>(200 + 2 * index),
                                                  ArenaDefinitions::toDirectionType(direction),
                                                  static_cast<uint8_t>(index % 101),
                                                  static_cast<uint8_t>(index % 8)));
        }
        return entityStates;
    }

    /*
     * Get a change of one entity with the fields that the mask names.
     */
    [[nodiscard]] static ArenaMessages::EntityChange getEntityChange(const uint16_t entityId,
                                                                     const uint8_t changeMask)
    {
        ArenaMessages::EntityChange entityChange;
        entityChange.entityId = entityId;
        entityChange.changeMask = changeMask;
        entityChange.entityState.entityId = entityId;
        if ((changeMask & ArenaDefinitions::CHANGE_KIND) != 0) {
            entityChange.entityState.entityKindType = ArenaDefinitions::EntityKindType::PROJECTILE;
        }
        if ((changeMask & ArenaDefinitions::CHANGE_POSITION) != 0) {
            entityChange.entityState.positionX = static_cast<uint16_t>(300 + entityId);
            entityChange.entityState.positionY = static_cast<uint16_t>(400 + entityId);
        }
        if ((changeMask & ArenaDefinitions::CHANGE_FACING) != 0) {
            entityChange.entityState.directionType = ArenaDefinitions::DirectionType::SOUTH_WEST;
        }
        if ((changeMask & ArenaDefinitions::CHANGE_HEALTH) != 0) {
            entityChange.entityState.health = 75;
        }
        if ((changeMask & ArenaDefinitions::CHANGE_FLAGS) != 0) {
            entityChange.entityState.entityFlags = ArenaDefinitions::ENTITY_ALIVE
                                                   | ArenaDefinitions::ENTITY_FIRING;
        }
        return entityChange;
    }

    /*
     * Get the two entities of the golden keyframes.
     */
    [[nodiscard]] static std::vector<ArenaMessages::EntityState> getGoldenEntityStates()
    {
        return {getEntityState(3,
                               ArenaDefinitions::EntityKindType::PLAYER,
                               480,
                               100,
                               ArenaDefinitions::DirectionType::EAST,
                               100,
                               ArenaDefinitions::ENTITY_ALIVE),
                getEntityState(70,
                               ArenaDefinitions::EntityKindType::PROJECTILE,
                               500,
                               100,
                               ArenaDefinitions::DirectionType::EAST,
                               0,
                               ArenaDefinitions::ENTITY_ALIVE)};
    }

    /*
     * Get the three changes of the golden delta: a move and a turn, a removal and a new entity.
     */
    [[nodiscard]] static std::vector<ArenaMessages::EntityChange> getGoldenEntityChanges()
    {
        ArenaMessages::EntityChange moved;
        moved.entityId = 3;
        moved.changeMask = ArenaDefinitions::CHANGE_POSITION | ArenaDefinitions::CHANGE_FACING;
        moved.entityState.entityId = 3;
        moved.entityState.positionX = 481;
        moved.entityState.positionY = 100;
        moved.entityState.directionType = ArenaDefinitions::DirectionType::NORTH_EAST;
        ArenaMessages::EntityChange removed;
        removed.entityId = 70;
        removed.changeMask = ArenaDefinitions::CHANGE_REMOVED;
        removed.entityState.entityId = 70;
        ArenaMessages::EntityChange added;
        added.entityId = 71;
        added.changeMask = ArenaDefinitions::CHANGE_MASK & ~ArenaDefinitions::CHANGE_REMOVED;
        added.entityState = getEntityState(71,
                                           ArenaDefinitions::EntityKindType::PROJECTILE,
                                           502,
                                           101,
                                           ArenaDefinitions::DirectionType::EAST,
                                           0,
                                           ArenaDefinitions::ENTITY_ALIVE);
        return {moved, removed, added};
    }

    /*
     * Get the session id of the golden join request, sixteen bytes of 0x5A.
     */
    [[nodiscard]] static std::vector<uint8_t> getSessionId()
    {
        // expose the session id
        return std::vector<uint8_t>(ArenaSettings::SESSION_ID_SIZE, 0x5A);
    }

    /*
     * Get the fields of a valid join request map.
     */
    [[nodiscard]] static std::vector<Field> getJoinRequestFields()
    {
        return {{"version", getUintBytes(1)},
                {"room", getUintBytes(9)},
                {"name", getStringBytes("alice")},
                {"ticket", getBinaryBytes({1, 2, 3, 4})},
                {"session", getBinaryBytes(getSessionId())}};
    }

    /*
     * Get the fields of a valid join response map.
     */
    [[nodiscard]] static std::vector<Field> getJoinResponseFields()
    {
        return {{"status", getUintBytes(1)},
                {"room", getUintBytes(9)},
                {"player", getUintBytes(3)},
                {"tick", getUintBytes(1200)},
                {"tickPeriod", getUintBytes(50)},
                {"seed", getUintBytes(123456789)},
                {"snapshotEndpoint", getStringBytes("tcp://127.0.0.1:5592")},
                {"resumed", getBoolBytes(false)}};
    }

    /*
     * Get the fields of a valid kick map.
     */
    [[nodiscard]] static std::vector<Field> getKickFields()
    {
        return {{"reason", getUintBytes(1)}, {"text", getStringBytes("too many rejected inputs")}};
    }

    /*
     * Get the fields of a valid roster map.
     */
    [[nodiscard]] static std::vector<Field> getRosterFields()
    {
        return {{"tick", getUintBytes(1200)},
                {"players",
                 getArrayBytes(
                     {getArrayBytes({getUintBytes(3), getStringBytes("alice"), getUintBytes(4)}),
                      getArrayBytes({getUintBytes(5), getStringBytes("bob"), getUintBytes(0)})})}};
    }

    /*
     * Get the fields of a valid match request map.
     */
    [[nodiscard]] static std::vector<Field> getMatchRequestFields()
    {
        return {{"version", getUintBytes(1)},
                {"name", getStringBytes("alice")},
                {"previousRoom", getUintBytes(0)}};
    }

    /*
     * Get the fields of a valid match response map.
     */
    [[nodiscard]] std::vector<Field> getMatchResponseFields() const
    {
        return {{"status", getUintBytes(1)},
                {"room", getUintBytes(9)},
                {"node", getUintBytes(2)},
                {"commandEndpoint", getStringBytes(this->commandEndpoint)},
                {"snapshotEndpoint", getStringBytes(this->snapshotEndpoint)},
                {"serverKey", getStringBytes(this->zeroKey)},
                {"ticket", getBinaryBytes(getSequenceBytes(0, 32))},
                {"replaced", getBoolBytes(false)}};
    }

    /*
     * Get the fields of a valid node report map.
     */
    [[nodiscard]] std::vector<Field> getNodeReportFields() const
    {
        return {{"node", getUintBytes(2)},
                {"endpoints",
                 getArrayBytes({getStringBytes(this->commandEndpoint),
                                getStringBytes(this->snapshotEndpoint),
                                getStringBytes(this->spectatorEndpoint)})},
                {"serverKey", getStringBytes(this->zeroKey)},
                {"capacity", getUintBytes(30)},
                {"playerCount", getUintBytes(2)},
                {"tickTime", getUintBytes(1800)},
                {"rooms",
                 getArrayBytes({getArrayBytes(
                     {getUintBytes(9),
                      getArrayBytes({getStringBytes("alice"), getStringBytes("bob")})})})},
                {"token", getBinaryBytes(getSequenceBytes(64, 32))}};
    }

    /*
     * Get the result of a join result for the tests: a seat in room 9.
     */
    [[nodiscard]] ArenaMessages::JoinResult getJoinResult() const
    {
        ArenaMessages::JoinResult joinResult;
        joinResult.arenaStatusType = ArenaDefinitions::ArenaStatusType::ACCEPTED;
        joinResult.roomId = 9;
        joinResult.entityId = 3;
        joinResult.tick = 1200;
        joinResult.tickPeriod = 50ms;
        joinResult.seed = 123456789;
        joinResult.snapshotEndpoint = "tcp://127.0.0.1:5592";
        joinResult.resumed = false;
        return joinResult;
    }

    /*
     * Get the match result for the tests: a seat in room 9 of node 2.
     */
    [[nodiscard]] ArenaMessages::MatchResult getMatchResult() const
    {
        ArenaMessages::MatchResult matchResult;
        matchResult.arenaStatusType = ArenaDefinitions::ArenaStatusType::ACCEPTED;
        matchResult.roomId = 9;
        matchResult.nodeId = 2;
        matchResult.commandEndpoint = this->commandEndpoint;
        matchResult.snapshotEndpoint = this->snapshotEndpoint;
        matchResult.serverKey = this->zeroKey;
        matchResult.ticket = getSequenceBytes(0, 32);
        matchResult.replaced = false;
        return matchResult;
    }

    /*
     * Get the node status for the tests: node 2 with one room of two players.
     */
    [[nodiscard]] ArenaMessages::NodeStatus getNodeStatus() const
    {
        ArenaMessages::NodeStatus nodeStatus;
        nodeStatus.nodeId = 2;
        nodeStatus.commandEndpoint = this->commandEndpoint;
        nodeStatus.snapshotEndpoint = this->snapshotEndpoint;
        nodeStatus.spectatorEndpoint = this->spectatorEndpoint;
        nodeStatus.serverKey = this->zeroKey;
        nodeStatus.capacity = 30;
        nodeStatus.playerCount = 2;
        nodeStatus.tickTimeP99 = 1800;
        ArenaMessages::NodeRoom nodeRoom;
        nodeRoom.roomId = 9;
        nodeRoom.playerNames = {"alice", "bob"};
        nodeStatus.nodeRooms.push_back(nodeRoom);
        nodeStatus.token = getSequenceBytes(64, 32);
        return nodeStatus;
    }

    /*
     * Check that a decoder refuses every prefix of the bytes and the bytes with a byte behind them.
     */
    static void checkTruncationAndTrailing(
        const std::vector<uint8_t> &bytes,
        const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> &readStatus)
    {
        // the whole bytes decode
        REQUIRE(readStatus(bytes) == Definitions::MessageStatusType::DECODED);

        // no prefix decodes
        for (size_t length = 0; length < bytes.size(); ++length) {
            CAPTURE(length);
            const std::vector<uint8_t> prefix(bytes.cbegin(),
                                              bytes.cbegin() + static_cast<std::ptrdiff_t>(length));
            REQUIRE_FALSE(readStatus(prefix) == Definitions::MessageStatusType::DECODED);
        }

        // a byte behind the message is refused
        std::vector<uint8_t> longer = bytes;
        longer.push_back(0x00);
        REQUIRE(readStatus(longer) == Definitions::MessageStatusType::TRAILING_BYTES);
    }

    /*
     * Check the rules of a map message: unknown keys are ignored, a missing, a repeated or a mistyped key is malformed.
     */
    static void checkMapRules(
        const std::vector<Field> &fields,
        const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> &readStatus)
    {
        // the valid map decodes, also in a different key order
        REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::DECODED);
        const std::vector<Field> reversed(fields.crbegin(), fields.crend());
        REQUIRE(readStatus(getMapBytes(reversed)) == Definitions::MessageStatusType::DECODED);

        // a map of one pair more is only within the limits of a build that allows it
        const bool roomForPair = fields.size() < Settings::MaximumMapSize;

        // an unknown key of a later version is ignored, whatever its value is
        std::vector<Field> extended = fields;
        extended.push_back({"future", getArrayBytes({getUintBytes(1), getStringBytes("x")})});
        if (roomForPair) {
            REQUIRE(readStatus(getMapBytes(extended)) == Definitions::MessageStatusType::DECODED);
        } else {
            REQUIRE_FALSE(readStatus(getMapBytes(extended))
                          == Definitions::MessageStatusType::DECODED);
        }

        // every key is needed, repeated keys and values of another type are malformed
        for (size_t index = 0; index < fields.size(); ++index) {
            CAPTURE(fields.at(index).first);
            std::vector<Field> missing = fields;
            missing.erase(missing.begin() + static_cast<std::ptrdiff_t>(index));
            REQUIRE(readStatus(getMapBytes(missing))
                    == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
            std::vector<Field> repeated = fields;
            if (roomForPair) {
                repeated.push_back(fields.at(index));
            } else {
                repeated[(index + 1) % fields.size()] = fields.at(index);
            }
            REQUIRE(readStatus(getMapBytes(repeated))
                    == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
            std::vector<Field> mistyped = fields;
            mistyped[index].second = getNilBytes();
            REQUIRE(readStatus(getMapBytes(mistyped))
                    == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        }

        // the message must be a map
        REQUIRE(readStatus(getArrayBytes({getUintBytes(1)}))
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        REQUIRE(readStatus(getUintBytes(7)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        REQUIRE_FALSE(readStatus(std::vector<uint8_t>()) == Definitions::MessageStatusType::DECODED);
    }

    /*
     * Check the rules of an array message: the field count is exact and every field has its type.
     */
    static void checkArrayRules(
        const std::vector<std::vector<uint8_t>> &fields,
        const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> &readStatus)
    {
        // the valid array decodes
        REQUIRE(readStatus(getArrayBytes(fields)) == Definitions::MessageStatusType::DECODED);

        // one field less or more is another layout
        std::vector<std::vector<uint8_t>> fewer = fields;
        if (!fewer.empty()) {
            fewer.pop_back();
            REQUIRE(readStatus(getArrayBytes(fewer))
                    == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        }
        std::vector<std::vector<uint8_t>> more = fields;
        more.push_back(getUintBytes(0));
        REQUIRE(readStatus(getArrayBytes(more))
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

        // a field of another type is malformed
        for (size_t index = 0; index < fields.size(); ++index) {
            CAPTURE(index);
            std::vector<std::vector<uint8_t>> mistyped = fields;
            mistyped[index] = getNilBytes();
            REQUIRE(readStatus(getArrayBytes(mistyped))
                    == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        }

        // the message must be an array
        REQUIRE(readStatus(getMapBytes({{"a", getUintBytes(1)}}))
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        REQUIRE(readStatus(getUintBytes(7)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        REQUIRE_FALSE(readStatus(std::vector<uint8_t>()) == Definitions::MessageStatusType::DECODED);
    }

    /*
     * Get the entity states of a room of the given players and its pickups, spread over the map, for the budgets.
     */
    [[nodiscard]] static std::vector<ArenaMessages::EntityState> getBudgetStates(
        const size_t playerCount)
    {
        static constexpr size_t spacing = 40;  // steps between two entities from west to east
        static constexpr size_t firstRow = 10; // step of the first entity from north to south
        std::vector<ArenaMessages::EntityState> entityStates;
        for (size_t index = 0; index < playerCount + ArenaSettings::PICKUP_COUNT; ++index) {
            const bool player = index < playerCount;
            entityStates.push_back(getEntityState(static_cast<uint16_t>(index + 1),
                                                  player ? ArenaDefinitions::EntityKindType::PLAYER
                                                         : ArenaDefinitions::EntityKindType::PICKUP,
                                                  static_cast<uint16_t>(spacing * index),
                                                  static_cast<uint16_t>(firstRow + index),
                                                  ArenaDefinitions::DirectionType::EAST,
                                                  player ? 100 : 0,
                                                  ArenaDefinitions::ENTITY_ALIVE));
        }
        return entityStates;
    }

protected:
    const std::string zeroKey;           // Z85 text of a CURVE public key
    const std::string commandEndpoint;   // command ROUTER of node 2
    const std::string snapshotEndpoint;  // snapshot PUB of node 2
    const std::string spectatorEndpoint; // spectator XPUB of node 2
};

TEST_CASE_METHOD(TestArenaMessages,
                 "Position is quantised to the nearest step with an error of half a step",
                 "[ArenaMessages][getQuantisedPosition]")
{
    // check the steps and the points halfway between two steps
    REQUIRE(ArenaMessages::getQuantisedPosition(0) == 0);
    REQUIRE(ArenaMessages::getQuantisedPosition(7) == 0);
    REQUIRE(ArenaMessages::getQuantisedPosition(8) == 1);
    REQUIRE(ArenaMessages::getQuantisedPosition(16) == 1);
    REQUIRE(ArenaMessages::getQuantisedPosition(23) == 1);
    REQUIRE(ArenaMessages::getQuantisedPosition(24) == 2);
    REQUIRE(ArenaMessages::getQuantisedPosition(160) == 10);

    // check the two edges of the 16 bits
    static constexpr int32_t largest = 65535 * ArenaSettings::POSITION_QUANTUM;
    REQUIRE(ArenaMessages::getQuantisedPosition(largest) == 65535);
    REQUIRE(ArenaMessages::getQuantisedPosition(largest + 7) == 65535);
    REQUIRE(ArenaMessages::getQuantisedPosition(largest + 8) == 65535);
    REQUIRE(ArenaMessages::getQuantisedPosition(largest - 8) == 65535);
    REQUIRE(ArenaMessages::getQuantisedPosition(largest - 9) == 65534);

    // check the values outside the 16 bits, nothing wraps
    REQUIRE(ArenaMessages::getQuantisedPosition(-1) == 0);
    REQUIRE(ArenaMessages::getQuantisedPosition(-8) == 0);
    REQUIRE(ArenaMessages::getQuantisedPosition(-1000000) == 0);
    REQUIRE(ArenaMessages::getQuantisedPosition(std::numeric_limits<int32_t>::min()) == 0);
    REQUIRE(ArenaMessages::getQuantisedPosition(std::numeric_limits<int32_t>::max()) == 65535);
    REQUIRE(ArenaMessages::getQuantisedPosition(largest + 1000) == 65535);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Position of a quantised step is the centre of its quantum",
                 "[ArenaMessages][getPosition]")
{
    // the centre of a step is the step times the quantum
    REQUIRE(ArenaMessages::getPosition(0) == 0);
    REQUIRE(ArenaMessages::getPosition(1) == ArenaSettings::POSITION_QUANTUM);
    REQUIRE(ArenaMessages::getPosition(10) == 160);
    REQUIRE(ArenaMessages::getPosition(65535) == 65535 * ArenaSettings::POSITION_QUANTUM);

    // every step survives the way back
    for (uint32_t step = 0; step <= 65535; ++step) {
        const uint16_t quantised = static_cast<uint16_t>(step);
        REQUIRE(ArenaMessages::getQuantisedPosition(ArenaMessages::getPosition(quantised))
                == quantised);
    }
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Quantisation error is at most half a quantum over the whole map",
                 "[ArenaMessages][testQuantisationError]")
{
    // every world unit of the width and of the height, each axis with its far border
    static constexpr int32_t halfQuantum = ArenaSettings::POSITION_QUANTUM / 2;
    static constexpr int32_t mapWidth = ArenaSettings::MAP_COLUMN_COUNT * ArenaSettings::CELL_SIZE;
    static constexpr int32_t mapHeight = ArenaSettings::MAP_ROW_COUNT * ArenaSettings::CELL_SIZE;
    static const std::vector<int32_t> axisSizes = {mapWidth, mapHeight};
    std::for_each(axisSizes.cbegin(), axisSizes.cend(), [](const int32_t axisSize) {
        CAPTURE(axisSize);
        int32_t largestError = 0;
        for (int32_t position = 0; position <= axisSize; ++position) {
            const int32_t error = std::abs(
                ArenaMessages::getPosition(ArenaMessages::getQuantisedPosition(position))
                - position);
            largestError = std::max(largestError, error);
            if (error > halfQuantum) {
                CAPTURE(position);
                REQUIRE(error <= halfQuantum);
            }
        }

        // the bound is reached (the quantum is not wasted) and the far border has a step on the wire
        REQUIRE(largestError == halfQuantum);
        REQUIRE(ArenaMessages::getQuantisedPosition(axisSize) < 65535);
    });
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity block of entities is ten bytes per entity in network byte order",
                 "[ArenaMessages][getEntityBlockBytes]")
{
    // check the bytes of one entity field by field
    const std::vector<ArenaMessages::EntityState> entityStates = {
        getEntityState(0x0102,
                       ArenaDefinitions::EntityKindType::PICKUP,
                       0x0304,
                       0x0506,
                       ArenaDefinitions::DirectionType::NORTH_WEST,
                       0x07,
                       ArenaDefinitions::ENTITY_HIT)};
    const std::vector<uint8_t> bytes = ArenaMessages::getEntityBlockBytes(entityStates);
    REQUIRE(bytes
            == std::vector<uint8_t>({0x01, 0x02, 0x03, 0x03, 0x04, 0x05, 0x06, 0x08, 0x07, 0x04}));

    // an empty list is an empty block
    REQUIRE(ArenaMessages::getEntityBlockBytes(std::vector<ArenaMessages::EntityState>()).empty());

    // every entity takes ten bytes
    REQUIRE(ArenaMessages::getEntityBlockBytes(getEntityStates(7)).size()
            == static_cast<size_t>(70));
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity block refuses states that a reader would refuse",
                 "[ArenaMessages][testEntityBlockWrite]")
{
    // unknown or undefined kind
    std::vector<ArenaMessages::EntityState> entityStates = getEntityStates(3);
    entityStates[1].entityKindType = ArenaDefinitions::EntityKindType::UNKNOWN;
    REQUIRE(ArenaMessages::getEntityBlockBytes(entityStates).empty());
    entityStates[1].entityKindType = static_cast<ArenaDefinitions::EntityKindType>(4);
    REQUIRE(ArenaMessages::getEntityBlockBytes(entityStates).empty());

    // unknown or undefined direction
    entityStates = getEntityStates(3);
    entityStates[2].directionType = ArenaDefinitions::DirectionType::UNKNOWN;
    REQUIRE(ArenaMessages::getEntityBlockBytes(entityStates).empty());
    entityStates[2].directionType = static_cast<ArenaDefinitions::DirectionType>(9);
    REQUIRE(ArenaMessages::getEntityBlockBytes(entityStates).empty());

    // undefined flags
    entityStates = getEntityStates(3);
    entityStates[0].entityFlags = 0x08;
    REQUIRE(ArenaMessages::getEntityBlockBytes(entityStates).empty());
    entityStates[0].entityFlags = 0x80;
    REQUIRE(ArenaMessages::getEntityBlockBytes(entityStates).empty());

    // ids that do not rise, equal ids included
    entityStates = getEntityStates(3);
    entityStates[2].entityId = 2;
    REQUIRE(ArenaMessages::getEntityBlockBytes(entityStates).empty());
    entityStates[2].entityId = 1;
    REQUIRE(ArenaMessages::getEntityBlockBytes(entityStates).empty());
    std::swap(entityStates[0], entityStates[1]);
    REQUIRE(ArenaMessages::getEntityBlockBytes(entityStates).empty());

    // more entities than a room holds
    REQUIRE_FALSE(
        ArenaMessages::getEntityBlockBytes(getEntityStates(ArenaSettings::MAXIMUM_ENTITY_COUNT))
            .empty());
    REQUIRE(
        ArenaMessages::getEntityBlockBytes(getEntityStates(ArenaSettings::MAXIMUM_ENTITY_COUNT + 1))
            .empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity block survives writing and reading",
                 "[ArenaMessages][readEntityBlock]")
{
    // the golden entities and the largest room
    const std::vector<std::vector<ArenaMessages::EntityState>> blocks
        = {getGoldenEntityStates(),
           getEntityStates(1),
           getEntityStates(64),
           getEntityStates(ArenaSettings::MAXIMUM_ENTITY_COUNT)};
    std::for_each(blocks.cbegin(),
                  blocks.cend(),
                  [](const std::vector<ArenaMessages::EntityState> &block) {
                      CAPTURE(block.size());
                      const std::vector<uint8_t> bytes = ArenaMessages::getEntityBlockBytes(block);
                      std::vector<ArenaMessages::EntityState> readStates;
                      REQUIRE(
                          ArenaMessages::readEntityBlock(bytes.data(), bytes.size(), readStates));
                      REQUIRE(readStates.size() == block.size());
                      for (size_t index = 0; index < block.size(); ++index) {
                          REQUIRE(readStates.at(index).entityId == block.at(index).entityId);
                          REQUIRE(readStates.at(index).entityKindType
                                  == block.at(index).entityKindType);
                          REQUIRE(readStates.at(index).positionX == block.at(index).positionX);
                          REQUIRE(readStates.at(index).positionY == block.at(index).positionY);
                          REQUIRE(readStates.at(index).directionType
                                  == block.at(index).directionType);
                          REQUIRE(readStates.at(index).health == block.at(index).health);
                          REQUIRE(readStates.at(index).entityFlags == block.at(index).entityFlags);
                      }
                  });

    // the extreme values of the fields survive
    const std::vector<ArenaMessages::EntityState> extremes
        = {getEntityState(0,
                          ArenaDefinitions::EntityKindType::PLAYER,
                          0,
                          0,
                          ArenaDefinitions::DirectionType::NORTH,
                          0,
                          0),
           getEntityState(65535,
                          ArenaDefinitions::EntityKindType::PICKUP,
                          65535,
                          65535,
                          ArenaDefinitions::DirectionType::NORTH_WEST,
                          255,
                          ArenaDefinitions::ENTITY_ALIVE | ArenaDefinitions::ENTITY_FIRING
                              | ArenaDefinitions::ENTITY_HIT)};
    const std::vector<uint8_t> extremeBytes = ArenaMessages::getEntityBlockBytes(extremes);
    std::vector<ArenaMessages::EntityState> readExtremes;
    REQUIRE(ArenaMessages::readEntityBlock(extremeBytes.data(), extremeBytes.size(), readExtremes));
    REQUIRE(readExtremes.size() == static_cast<size_t>(2));
    REQUIRE(readExtremes.at(1).entityId == 65535);
    REQUIRE(readExtremes.at(1).positionX == 65535);
    REQUIRE(readExtremes.at(1).health == 255);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity block reads no bytes as no entities",
                 "[ArenaMessages][testEntityBlockEmpty]")
{
    // no bytes, with and without a pointer
    std::vector<ArenaMessages::EntityState> entityStates = getEntityStates(2);
    REQUIRE(ArenaMessages::readEntityBlock(nullptr, 0, entityStates));
    REQUIRE(entityStates.empty());
    const uint8_t byte = 0;
    entityStates = getEntityStates(2);
    REQUIRE(ArenaMessages::readEntityBlock(&byte, 0, entityStates));
    REQUIRE(entityStates.empty());

    // bytes without a pointer are refused, never read
    REQUIRE_FALSE(ArenaMessages::readEntityBlock(nullptr, 10, entityStates));
    REQUIRE(entityStates.empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity block of a size that is no multiple of ten is refused",
                 "[ArenaMessages][testEntityBlockTruncated]")
{
    // cut a good block at every length
    const std::vector<uint8_t> bytes = ArenaMessages::getEntityBlockBytes(getEntityStates(3));
    for (size_t length = 0; length <= bytes.size(); ++length) {
        CAPTURE(length);
        std::vector<ArenaMessages::EntityState> entityStates = getEntityStates(1);
        const bool read = ArenaMessages::readEntityBlock(bytes.data(), length, entityStates);
        REQUIRE(read == (length % ArenaDefinitions::ENTITY_BLOCK_SIZE == 0));
        REQUIRE(entityStates.size() == (read ? length / ArenaDefinitions::ENTITY_BLOCK_SIZE : 0));
    }

    // a byte too many
    std::vector<uint8_t> longer = bytes;
    longer.push_back(0);
    std::vector<ArenaMessages::EntityState> entityStates;
    REQUIRE_FALSE(ArenaMessages::readEntityBlock(longer.data(), longer.size(), entityStates));
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity block with a field outside its type is refused as a whole",
                 "[ArenaMessages][testEntityBlockFields]")
{
    // every position of the second entity that holds a type or flags
    const std::vector<uint8_t> good = ArenaMessages::getEntityBlockBytes(getEntityStates(3));
    const std::vector<std::pair<size_t, uint8_t>> bad
        = {{2, 0}, {2, 4}, {2, 255}, {7, 0}, {7, 9}, {7, 255}, {9, 0x08}, {9, 0x80}, {9, 0xFF}};
    std::for_each(bad.cbegin(), bad.cend(), [&good](const std::pair<size_t, uint8_t> &change) {
        CAPTURE(change.first);
        CAPTURE(change.second);
        std::vector<uint8_t> bytes = good;
        bytes[10 + change.first] = change.second;
        std::vector<ArenaMessages::EntityState> entityStates = getEntityStates(1);
        REQUIRE_FALSE(ArenaMessages::readEntityBlock(bytes.data(), bytes.size(), entityStates));
        REQUIRE(entityStates.empty());
    });
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity block with ids that do not rise is refused",
                 "[ArenaMessages][testEntityBlockOrder]")
{
    // equal ids
    std::vector<uint8_t> bytes = ArenaMessages::getEntityBlockBytes(getEntityStates(3));
    bytes[10] = bytes.at(0);
    bytes[11] = bytes.at(1);
    std::vector<ArenaMessages::EntityState> entityStates;
    REQUIRE_FALSE(ArenaMessages::readEntityBlock(bytes.data(), bytes.size(), entityStates));

    // falling ids, the byte order matters: 0x0100 follows 0x00FF
    std::vector<uint8_t> falling = {0x01, 0x00, 1, 0, 1, 0, 2, 1, 50, 1,
                                    0x00, 0xFF, 1, 0, 1, 0, 2, 1, 50, 1};
    REQUIRE_FALSE(ArenaMessages::readEntityBlock(falling.data(), falling.size(), entityStates));
    falling = {0x00, 0xFF, 1, 0, 1, 0, 2, 1, 50, 1, 0x01, 0x00, 1, 0, 1, 0, 2, 1, 50, 1};
    REQUIRE(ArenaMessages::readEntityBlock(falling.data(), falling.size(), entityStates));
    REQUIRE(entityStates.size() == static_cast<size_t>(2));
    REQUIRE(entityStates.at(0).entityId == 0x00FF);
    REQUIRE(entityStates.at(1).entityId == 0x0100);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity block of more entities than a room holds is refused",
                 "[ArenaMessages][testEntityBlockLimit]")
{
    // the largest room is read, one entity more is not
    std::vector<uint8_t> bytes(ArenaSettings::MAXIMUM_ENTITY_COUNT
                               * ArenaDefinitions::ENTITY_BLOCK_SIZE);
    for (size_t index = 0; index < ArenaSettings::MAXIMUM_ENTITY_COUNT; ++index) {
        uint8_t *entity = bytes.data() + index * ArenaDefinitions::ENTITY_BLOCK_SIZE;
        entity[0] = static_cast<uint8_t>((index + 1) >> 8);
        entity[1] = static_cast<uint8_t>((index + 1) & 0xFF);
        entity[2] = 1;
        entity[7] = 1;
    }
    std::vector<ArenaMessages::EntityState> entityStates;
    REQUIRE(ArenaMessages::readEntityBlock(bytes.data(), bytes.size(), entityStates));
    REQUIRE(entityStates.size() == ArenaSettings::MAXIMUM_ENTITY_COUNT);
    bytes.resize(bytes.size() + ArenaDefinitions::ENTITY_BLOCK_SIZE, 0);
    uint8_t *last = bytes.data() + bytes.size() - ArenaDefinitions::ENTITY_BLOCK_SIZE;
    last[0] = 0x7F;
    last[2] = 1;
    last[7] = 1;
    REQUIRE_FALSE(ArenaMessages::readEntityBlock(bytes.data(), bytes.size(), entityStates));
    REQUIRE(entityStates.empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity changes are the id, the mask and the fields that the mask names",
                 "[ArenaMessages][getEntityChangeBytes]")
{
    // the golden changes byte by byte
    const std::vector<uint8_t> bytes = ArenaMessages::getEntityChangeBytes(getGoldenEntityChanges());
    const std::vector<uint8_t> expected
        = {0x00, 0x03, 0x06, 0x01, 0xE1, 0x00, 0x64, 0x02, // moved and turned
           0x00, 0x46, 0x80,                               // removed
           0x00, 0x47, 0x1F, 0x02, 0x01, 0xF6, 0x00, 0x65, 0x03, 0x00, 0x01};
    REQUIRE(bytes == expected);

    // an empty list is an empty byte string
    REQUIRE(ArenaMessages::getEntityChangeBytes(std::vector<ArenaMessages::EntityChange>()).empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity changes of every mask survive writing and reading",
                 "[ArenaMessages][readEntityChanges]")
{
    // every combination of the five field bits and the removed bit alone
    std::vector<uint8_t> masks;
    for (uint8_t mask = 0; mask <= 0x1F; ++mask) {
        masks.push_back(mask);
    }
    masks.push_back(ArenaDefinitions::CHANGE_REMOVED);
    std::for_each(masks.cbegin(), masks.cend(), [](const uint8_t mask) {
        CAPTURE(static_cast<int>(mask));
        const std::vector<ArenaMessages::EntityChange> changes = {getEntityChange(9, mask)};
        const std::vector<uint8_t> bytes = ArenaMessages::getEntityChangeBytes(changes);
        REQUIRE(bytes.size() >= ArenaDefinitions::ENTITY_CHANGE_HEADER_SIZE);

        // size of the fields follows the bits
        size_t expectedSize = ArenaDefinitions::ENTITY_CHANGE_HEADER_SIZE;
        expectedSize += (mask & ArenaDefinitions::CHANGE_KIND) != 0 ? 1 : 0;
        expectedSize += (mask & ArenaDefinitions::CHANGE_POSITION) != 0 ? 4 : 0;
        expectedSize += (mask & ArenaDefinitions::CHANGE_FACING) != 0 ? 1 : 0;
        expectedSize += (mask & ArenaDefinitions::CHANGE_HEALTH) != 0 ? 1 : 0;
        expectedSize += (mask & ArenaDefinitions::CHANGE_FLAGS) != 0 ? 1 : 0;
        REQUIRE(bytes.size() == expectedSize);

        // fields come back, the others stay at their defaults
        std::vector<ArenaMessages::EntityChange> readChanges;
        REQUIRE(ArenaMessages::readEntityChanges(bytes.data(), bytes.size(), readChanges));
        REQUIRE(readChanges.size() == static_cast<size_t>(1));
        REQUIRE(readChanges.at(0).entityId == 9);
        REQUIRE(readChanges.at(0).changeMask == mask);
        REQUIRE(readChanges.at(0).entityState.entityId == 9);
        REQUIRE(readChanges.at(0).entityState.entityKindType
                == changes.at(0).entityState.entityKindType);
        REQUIRE(readChanges.at(0).entityState.positionX == changes.at(0).entityState.positionX);
        REQUIRE(readChanges.at(0).entityState.positionY == changes.at(0).entityState.positionY);
        REQUIRE(readChanges.at(0).entityState.directionType
                == changes.at(0).entityState.directionType);
        REQUIRE(readChanges.at(0).entityState.health == changes.at(0).entityState.health);
        REQUIRE(readChanges.at(0).entityState.entityFlags == changes.at(0).entityState.entityFlags);
    });
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity changes of the golden delta are read back",
                 "[ArenaMessages][testGoldenChanges]")
{
    // write, read and compare field by field
    const std::vector<ArenaMessages::EntityChange> changes = getGoldenEntityChanges();
    const std::vector<uint8_t> bytes = ArenaMessages::getEntityChangeBytes(changes);
    std::vector<ArenaMessages::EntityChange> readChanges;
    REQUIRE(ArenaMessages::readEntityChanges(bytes.data(), bytes.size(), readChanges));
    REQUIRE(readChanges.size() == changes.size());
    REQUIRE(readChanges.at(0).entityState.positionX == 481);
    REQUIRE(readChanges.at(0).entityState.directionType
            == ArenaDefinitions::DirectionType::NORTH_EAST);
    REQUIRE(readChanges.at(0).entityState.entityKindType
            == ArenaDefinitions::EntityKindType::UNKNOWN);
    REQUIRE(readChanges.at(1).changeMask == ArenaDefinitions::CHANGE_REMOVED);
    REQUIRE(readChanges.at(2).entityState.entityKindType
            == ArenaDefinitions::EntityKindType::PROJECTILE);
    REQUIRE(readChanges.at(2).entityState.positionY == 101);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity changes read no bytes as no changes",
                 "[ArenaMessages][testEntityChangesEmpty]")
{
    // no bytes, with and without a pointer
    std::vector<ArenaMessages::EntityChange> entityChanges = {getEntityChange(1, 1)};
    REQUIRE(ArenaMessages::readEntityChanges(nullptr, 0, entityChanges));
    REQUIRE(entityChanges.empty());

    // bytes without a pointer are refused, never read
    REQUIRE_FALSE(ArenaMessages::readEntityChanges(nullptr, 3, entityChanges));

    // a change with the mask zero names no field and is read
    const std::vector<uint8_t> noFields = {0x00, 0x05, 0x00};
    REQUIRE(ArenaMessages::readEntityChanges(noFields.data(), noFields.size(), entityChanges));
    REQUIRE(entityChanges.size() == static_cast<size_t>(1));
    REQUIRE(entityChanges.at(0).changeMask == 0);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity changes with an undefined mask bit are refused as a whole",
                 "[ArenaMessages][testEntityChangesMask]")
{
    // every mask with a bit outside 0x9F is refused on both sides
    for (uint32_t mask = 0; mask <= 0xFF; ++mask) {
        const uint8_t changeMask = static_cast<uint8_t>(mask);
        const bool defined = (changeMask & ~ArenaDefinitions::CHANGE_MASK) == 0;
        const bool removedAlone = (changeMask & ArenaDefinitions::CHANGE_REMOVED) == 0
                                  || changeMask == ArenaDefinitions::CHANGE_REMOVED;
        CAPTURE(mask);

        if (defined && removedAlone) {
            // a defined mask is written and read back with its fields
            const std::vector<uint8_t> exact = ArenaMessages::getEntityChangeBytes(
                {getEntityChange(1, changeMask)});
            std::vector<ArenaMessages::EntityChange> readChanges;
            REQUIRE_FALSE(exact.empty());
            REQUIRE(ArenaMessages::readEntityChanges(exact.data(), exact.size(), readChanges));
            REQUIRE(readChanges.size() == static_cast<size_t>(1));
        } else {
            // reading: the fields that the mask could name follow, enough of them
            std::vector<uint8_t> bytes = {0x00, 0x01, changeMask};
            bytes.insert(bytes.end(), {2, 0, 1, 0, 2, 3, 100, 1});
            std::vector<ArenaMessages::EntityChange> readChanges = {getEntityChange(1, 1)};
            REQUIRE_FALSE(ArenaMessages::readEntityChanges(bytes.data(), bytes.size(), readChanges));
            REQUIRE(readChanges.empty());

            // writing: the same masks give no bytes
            REQUIRE(ArenaMessages::getEntityChangeBytes({getEntityChange(1, changeMask)}).empty());
        }
    }
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity change that is removed together with other bits makes the list malformed",
                 "[ArenaMessages][testEntityChangesRemoved]")
{
    // removed with position
    const std::vector<uint8_t> bytes = {0x00, 0x01, 0x82, 0, 1, 0, 2};
    std::vector<ArenaMessages::EntityChange> entityChanges;
    REQUIRE_FALSE(ArenaMessages::readEntityChanges(bytes.data(), bytes.size(), entityChanges));

    // a good change in front of it does not save the list
    const std::vector<uint8_t> list = {0x00, 0x01, 0x80, 0x00, 0x02, 0x81, 1};
    REQUIRE_FALSE(ArenaMessages::readEntityChanges(list.data(), list.size(), entityChanges));
    REQUIRE(entityChanges.empty());

    // writing refuses it too
    REQUIRE(ArenaMessages::getEntityChangeBytes({getEntityChange(1, 0x81)}).empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity changes cut at any length are refused",
                 "[ArenaMessages][testEntityChangesTruncated]")
{
    // every prefix of the golden list that is not a whole list is malformed, the whole prefixes are lists
    const std::vector<uint8_t> bytes = ArenaMessages::getEntityChangeBytes(getGoldenEntityChanges());
    const std::vector<size_t> boundaries = {0, 8, 11, bytes.size()};
    for (size_t length = 0; length <= bytes.size(); ++length) {
        CAPTURE(length);
        std::vector<ArenaMessages::EntityChange> entityChanges;
        const bool read = ArenaMessages::readEntityChanges(bytes.data(), length, entityChanges);
        const bool boundary = std::find(boundaries.cbegin(), boundaries.cend(), length)
                              != boundaries.cend();
        REQUIRE(read == boundary);
        if (!read) {
            REQUIRE(entityChanges.empty());
        }
    }
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity changes with ids that do not rise are refused",
                 "[ArenaMessages][testEntityChangesOrder]")
{
    // equal ids and falling ids
    const std::vector<uint8_t> equal = {0x00, 0x05, 0x80, 0x00, 0x05, 0x80};
    const std::vector<uint8_t> falling = {0x00, 0x05, 0x80, 0x00, 0x04, 0x80};
    const std::vector<uint8_t> rising = {0x00, 0x04, 0x80, 0x00, 0x05, 0x80};
    const std::vector<uint8_t> byteOrder = {0x01, 0x00, 0x80, 0x00, 0xFF, 0x80};
    std::vector<ArenaMessages::EntityChange> entityChanges;
    REQUIRE_FALSE(ArenaMessages::readEntityChanges(equal.data(), equal.size(), entityChanges));
    REQUIRE_FALSE(ArenaMessages::readEntityChanges(falling.data(), falling.size(), entityChanges));
    REQUIRE_FALSE(
        ArenaMessages::readEntityChanges(byteOrder.data(), byteOrder.size(), entityChanges));
    REQUIRE(ArenaMessages::readEntityChanges(rising.data(), rising.size(), entityChanges));
    REQUIRE(entityChanges.size() == static_cast<size_t>(2));

    // writing refuses the same lists
    REQUIRE(ArenaMessages::getEntityChangeBytes({getEntityChange(5, 0x80), getEntityChange(5, 0x80)})
                .empty());
    REQUIRE(ArenaMessages::getEntityChangeBytes({getEntityChange(5, 0x80), getEntityChange(4, 0x80)})
                .empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity changes of the largest room are read and one more is refused",
                 "[ArenaMessages][testEntityChangesLimit]")
{
    // the largest room, every entity removed
    std::vector<ArenaMessages::EntityChange> changes;
    for (size_t index = 0; index < ArenaSettings::MAXIMUM_ENTITY_COUNT; ++index) {
        changes.push_back(
            getEntityChange(static_cast<uint16_t>(index + 1), ArenaDefinitions::CHANGE_REMOVED));
    }
    const std::vector<uint8_t> bytes = ArenaMessages::getEntityChangeBytes(changes);
    REQUIRE(bytes.size()
            == ArenaSettings::MAXIMUM_ENTITY_COUNT * ArenaDefinitions::ENTITY_CHANGE_HEADER_SIZE);
    std::vector<ArenaMessages::EntityChange> readChanges;
    REQUIRE(ArenaMessages::readEntityChanges(bytes.data(), bytes.size(), readChanges));
    REQUIRE(readChanges.size() == ArenaSettings::MAXIMUM_ENTITY_COUNT);

    // the largest room with every field, the largest list that the wire carries
    changes.clear();
    for (size_t index = 0; index < ArenaSettings::MAXIMUM_ENTITY_COUNT; ++index) {
        changes.push_back(
            getEntityChange(static_cast<uint16_t>(index + 1),
                            ArenaDefinitions::CHANGE_MASK & ~ArenaDefinitions::CHANGE_REMOVED));
    }
    const std::vector<uint8_t> largest = ArenaMessages::getEntityChangeBytes(changes);
    REQUIRE(largest.size()
            == ArenaSettings::MAXIMUM_ENTITY_COUNT
                   * (ArenaDefinitions::ENTITY_CHANGE_HEADER_SIZE + 8));
    REQUIRE(ArenaMessages::readEntityChanges(largest.data(), largest.size(), readChanges));

    // one change more than a room has entities
    changes.push_back(getEntityChange(static_cast<uint16_t>(ArenaSettings::MAXIMUM_ENTITY_COUNT + 1),
                                      ArenaDefinitions::CHANGE_REMOVED));
    REQUIRE(ArenaMessages::getEntityChangeBytes(changes).empty());
    std::vector<uint8_t> tooMany = bytes;
    tooMany.insert(tooMany.end(), {0x7F, 0xFF, 0x80});
    REQUIRE_FALSE(ArenaMessages::readEntityChanges(tooMany.data(), tooMany.size(), readChanges));
    REQUIRE(readChanges.empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Entity changes with a field outside its type are refused",
                 "[ArenaMessages][testEntityChangesFields]")
{
    // kind, direction and flags that are not defined
    std::vector<ArenaMessages::EntityChange> entityChanges;
    const std::vector<std::vector<uint8_t>> lists = {{0, 1, 0x01, 0},    // unknown kind
                                                     {0, 1, 0x01, 4},    // kind above the last
                                                     {0, 1, 0x04, 0},    // unknown direction
                                                     {0, 1, 0x04, 9},    // direction above the last
                                                     {0, 1, 0x10, 0x08}, // undefined flag
                                                     {0, 1, 0x10, 0x80}}; // undefined flag
    std::for_each(lists.cbegin(), lists.cend(), [&entityChanges](const std::vector<uint8_t> &list) {
        REQUIRE_FALSE(ArenaMessages::readEntityChanges(list.data(), list.size(), entityChanges));
    });

    // writing refuses the same values
    ArenaMessages::EntityChange change = getEntityChange(1, ArenaDefinitions::CHANGE_KIND);
    change.entityState.entityKindType = ArenaDefinitions::EntityKindType::UNKNOWN;
    REQUIRE(ArenaMessages::getEntityChangeBytes({change}).empty());
    change = getEntityChange(1, ArenaDefinitions::CHANGE_FACING);
    change.entityState.directionType = static_cast<ArenaDefinitions::DirectionType>(9);
    REQUIRE(ArenaMessages::getEntityChangeBytes({change}).empty());
    change = getEntityChange(1, ArenaDefinitions::CHANGE_FLAGS);
    change.entityState.entityFlags = 0x10;
    REQUIRE(ArenaMessages::getEntityChangeBytes({change}).empty());

    // a field that the mask does not name is not written and not checked
    change = getEntityChange(1, ArenaDefinitions::CHANGE_HEALTH);
    change.entityState.entityKindType = ArenaDefinitions::EntityKindType::UNKNOWN;
    REQUIRE(ArenaMessages::getEntityChangeBytes({change}).size() == static_cast<size_t>(4));
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Topics of a room end with a dot",
                 "[ArenaMessages][getRoomTopic]")
{
    // check the texts of the specification
    REQUIRE(ArenaMessages::getRoomTopic(9) == "room.9.");
    REQUIRE(ArenaMessages::getRoomTopic(0) == "room.0.");
    REQUIRE(ArenaMessages::getRoomTopic(10) == "room.10.");
    REQUIRE(ArenaMessages::getRoomTopic(std::numeric_limits<uint32_t>::max()) == "room.4294967295.");
    REQUIRE(ArenaMessages::getSpectatorTopic(9) == "spectate.9.");
    REQUIRE(ArenaMessages::getSpectatorTopic(std::numeric_limits<uint32_t>::max())
            == "spectate.4294967295.");

    // a subscription to room 1 does not match room 10, the dot is the reason
    const std::string topicOfRoomOne = ArenaMessages::getRoomTopic(1);
    REQUIRE_FALSE(ArenaMessages::getRoomTopic(10).compare(0, topicOfRoomOne.size(), topicOfRoomOne)
                  == 0);
    REQUIRE(ArenaMessages::getRoomTopic(1).compare(0, topicOfRoomOne.size(), topicOfRoomOne) == 0);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Room id of a topic is read when the prefix, the digits and the dot are right",
                 "[ArenaMessages][readTopicRoomId]")
{
    // every id of a few thousand and the edges survive writing and reading
    uint32_t roomId = 77;
    for (uint32_t value = 0; value < 3000; ++value) {
        REQUIRE(ArenaMessages::readTopicRoomId(ArenaMessages::getRoomTopic(value),
                                               ArenaDefinitions::ROOM_TOPIC_PREFIX,
                                               roomId));
        REQUIRE(roomId == value);
    }
    REQUIRE(ArenaMessages::readTopicRoomId(ArenaMessages::getSpectatorTopic(
                                               std::numeric_limits<uint32_t>::max()),
                                           ArenaDefinitions::SPECTATOR_TOPIC_PREFIX,
                                           roomId));
    REQUIRE(roomId == std::numeric_limits<uint32_t>::max());

    // an id that is not read keeps the old value of the caller
    roomId = 55;
    REQUIRE_FALSE(ArenaMessages::readTopicRoomId("room.4294967296.",
                                                 ArenaDefinitions::ROOM_TOPIC_PREFIX,
                                                 roomId));
    REQUIRE(roomId == static_cast<uint32_t>(55));
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Room id of a malformed topic is refused",
                 "[ArenaMessages][testTopicRefusals]")
{
    // other prefix, empty parts, signs, spaces, letters, leading zeros, overflow and a missing or extra dot
    static const std::vector<std::pair<std::string, std::string>> topics
        = {{"", "empty topic"},
           {"room.", "no id"},
           {"room..", "empty id"},
           {"room.9", "no dot at the end"},
           {"room.9..", "two dots at the end"},
           {"room.9.x", "text after the dot"},
           {"room.9.9.", "two ids"},
           {"room.09.", "leading zero"},
           {"room.00.", "two zeros"},
           {"room.+9.", "plus sign"},
           {"room.-9.", "minus sign"},
           {"room. 9.", "space before the id"},
           {"room.9 .", "space after the id"},
           {"room.9a.", "letter in the id"},
           {"room.0x9.", "hexadecimal id"},
           {"room.1e3.", "exponent"},
           {"room.4294967296.", "one above 32 bits"},
           {"room.99999999999.", "eleven digits"},
           {"room.00000000009.", "leading zeros"},
           {"room.18446744073709551616.", "one above 64 bits"},
           {"spectate.9.", "spectator prefix"},
           {"Room.9.", "prefix in capitals"},
           {"rooms.9.", "longer prefix"},
           {"room9.", "prefix without its dot"},
           {".9.", "no prefix"},
           {"9.", "only the id"},
           {"room.\xD9\xA9.", "Arabic-Indic digit nine"}};
    std::for_each(topics.cbegin(),
                  topics.cend(),
                  [](const std::pair<std::string, std::string> &topic) {
                      CAPTURE(topic.second);
                      uint32_t roomId = 3;
                      REQUIRE_FALSE(
                          ArenaMessages::readTopicRoomId(topic.first,
                                                         ArenaDefinitions::ROOM_TOPIC_PREFIX,
                                                         roomId));
                      REQUIRE(roomId == static_cast<uint32_t>(3));
                  });

    // the prefix decides: a spectator topic is no room topic and the other way round
    uint32_t roomId = 3;
    REQUIRE_FALSE(
        ArenaMessages::readTopicRoomId("room.9.", ArenaDefinitions::SPECTATOR_TOPIC_PREFIX, roomId));
    REQUIRE_FALSE(
        ArenaMessages::readTopicRoomId("spectate.9.", ArenaDefinitions::ROOM_TOPIC_PREFIX, roomId));
    REQUIRE(roomId == static_cast<uint32_t>(3));
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Audience and subject of tickets and node tokens follow the specification",
                 "[ArenaMessages][getTicketAudience]")
{
    // check the texts of section 13.4
    REQUIRE(ArenaMessages::getTicketAudience(2, 9) == "arena.node.2.room.9");
    REQUIRE(ArenaMessages::getTicketAudience(0, 0) == "arena.node.0.room.0");
    REQUIRE(ArenaMessages::getTicketAudience(std::numeric_limits<uint32_t>::max(),
                                             std::numeric_limits<uint32_t>::max())
            == "arena.node.4294967295.room.4294967295");
    REQUIRE(ArenaMessages::getNodeSubject(2) == "node.2");
    REQUIRE(ArenaMessages::getNodeSubject(std::numeric_limits<uint32_t>::max())
            == "node.4294967295");

    // another room or another node gives another audience, so a ticket does not travel
    REQUIRE_FALSE(ArenaMessages::getTicketAudience(2, 9) == ArenaMessages::getTicketAudience(2, 10));
    REQUIRE_FALSE(ArenaMessages::getTicketAudience(2, 9) == ArenaMessages::getTicketAudience(3, 9));
    REQUIRE_FALSE(ArenaMessages::getTicketAudience(1, 23)
                  == ArenaMessages::getTicketAudience(12, 3));
    REQUIRE(ArenaMessages::getTicketAudience(2, 9)
            != std::string(ArenaDefinitions::NODE_TOKEN_AUDIENCE));
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Name is valid with 1 to 16 letters, digits, minus and underscore",
                 "[ArenaMessages][getNameValid]")
{
    // accepted names
    REQUIRE(ArenaMessages::getNameValid("a"));
    REQUIRE(ArenaMessages::getNameValid("alice"));
    REQUIRE(ArenaMessages::getNameValid("Player_1-b"));
    REQUIRE(ArenaMessages::getNameValid("0123456789abcdef"));
    REQUIRE(ArenaMessages::getNameValid(std::string(ArenaSettings::MAXIMUM_NAME_SIZE, 'Z')));
    REQUIRE(ArenaMessages::getNameValid("-_-"));
    REQUIRE(ArenaMessages::getNameValid(ArenaSettings::DEFAULT_PLAYER_NAME));

    // refused names: empty, too long, spaces, dots, controls, escapes, non-ASCII and the end of a string
    REQUIRE_FALSE(ArenaMessages::getNameValid(""));
    REQUIRE_FALSE(
        ArenaMessages::getNameValid(std::string(ArenaSettings::MAXIMUM_NAME_SIZE + 1, 'a')));
    REQUIRE_FALSE(ArenaMessages::getNameValid("a b"));
    REQUIRE_FALSE(ArenaMessages::getNameValid(" alice"));
    REQUIRE_FALSE(ArenaMessages::getNameValid("alice."));
    REQUIRE_FALSE(ArenaMessages::getNameValid("room.9."));
    REQUIRE_FALSE(ArenaMessages::getNameValid("al\nice"));
    REQUIRE_FALSE(ArenaMessages::getNameValid("\x1b[31mred"));
    REQUIRE_FALSE(ArenaMessages::getNameValid("caf\xC3\xA9"));
    REQUIRE_FALSE(ArenaMessages::getNameValid(std::string("ab\0cd", 5)));
    REQUIRE_FALSE(ArenaMessages::getNameValid("a/b"));
    REQUIRE_FALSE(ArenaMessages::getNameValid("a*"));

    // every byte outside the four classes is refused as a name of its own
    for (uint32_t value = 0; value <= 0xFF; ++value) {
        const char character = static_cast<char>(value);
        const bool allowed = (value >= '0' && value <= '9') || (value >= 'a' && value <= 'z')
                             || (value >= 'A' && value <= 'Z') || value == '-' || value == '_';
        CAPTURE(value);
        REQUIRE(ArenaMessages::getNameValid(std::string(1, character)) == allowed);
    }
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Datagram size is allowed within the payload, the group and the UDP buffer",
                 "[ArenaMessages][getDatagramSizeAllowed]")
{
    // the payload of an Ethernet frame without fragments
    REQUIRE(ArenaMessages::getDatagramSizeAllowed(0, 0));
    REQUIRE(ArenaMessages::getDatagramSizeAllowed(5, 100));
    REQUIRE(ArenaMessages::getDatagramSizeAllowed(5, ArenaSettings::DATAGRAM_PAYLOAD_SIZE));
    REQUIRE_FALSE(
        ArenaMessages::getDatagramSizeAllowed(5, ArenaSettings::DATAGRAM_PAYLOAD_SIZE + 1));

    // the group of at most 127 bytes
    REQUIRE(ArenaMessages::getDatagramSizeAllowed(ArenaSettings::MAXIMUM_DATAGRAM_GROUP_SIZE, 10));
    REQUIRE_FALSE(
        ArenaMessages::getDatagramSizeAllowed(ArenaSettings::MAXIMUM_DATAGRAM_GROUP_SIZE + 1, 10));
    REQUIRE(ArenaMessages::getDatagramSizeAllowed(ArenaSettings::MAXIMUM_DATAGRAM_GROUP_SIZE,
                                                  ArenaSettings::DATAGRAM_PAYLOAD_SIZE));

    // sizes that wrap when they are added
    REQUIRE_FALSE(ArenaMessages::getDatagramSizeAllowed(std::numeric_limits<size_t>::max(), 1));
    REQUIRE_FALSE(ArenaMessages::getDatagramSizeAllowed(1, std::numeric_limits<size_t>::max()));
    REQUIRE_FALSE(ArenaMessages::getDatagramSizeAllowed(std::numeric_limits<size_t>::max(),
                                                        std::numeric_limits<size_t>::max()));

    // the length byte, the group and the payload together stay below the buffer of libzmq
    REQUIRE(1 + ArenaSettings::MAXIMUM_DATAGRAM_GROUP_SIZE + ArenaSettings::DATAGRAM_PAYLOAD_SIZE
            <= ArenaSettings::MAXIMUM_DATAGRAM_SIZE);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Join request survives writing and reading and matches its golden file",
                 "[ArenaMessages][JoinRequest]")
{
    // write the request and compare with the bytes of the reference encoder
    const ArenaMessages::JoinRequest joinRequest(1, 9, "alice", {1, 2, 3, 4}, getSessionId());
    REQUIRE(joinRequest.getValid());
    REQUIRE(joinRequest.getMessageStatusType() == Definitions::MessageStatusType::DECODED);
    REQUIRE(joinRequest.getBytes() == readGoldenFile("join_request"));

    // read the bytes back
    const std::vector<uint8_t> &bytes = joinRequest.getBytes();
    const ArenaMessages::JoinRequest received(bytes.data(), bytes.size());
    REQUIRE(received.getValid());
    REQUIRE(received.getVersion() == 1);
    REQUIRE(received.getRoomId() == static_cast<uint32_t>(9));
    REQUIRE(received.getName() == "alice");
    REQUIRE(received.getTicket() == std::vector<uint8_t>({1, 2, 3, 4}));
    REQUIRE(received.getSessionId() == getSessionId());
    REQUIRE(received.getBytes() == bytes);

    // an open room has an empty ticket and room zero stands for any room of the node
    const ArenaMessages::JoinRequest open(1, 0, "bob", std::vector<uint8_t>(), getSessionId());
    REQUIRE(open.getValid());
    const ArenaMessages::JoinRequest openReceived(open.getBytes().data(), open.getBytes().size());
    REQUIRE(openReceived.getValid());
    REQUIRE(openReceived.getRoomId() == static_cast<uint32_t>(0));
    REQUIRE(openReceived.getTicket().empty());

    // the largest room id and the version byte
    static constexpr uint32_t largestRoomId = std::numeric_limits<uint32_t>::max();
    const std::string shortName = "a";
    const ArenaMessages::JoinRequest largest(255,
                                             largestRoomId,
                                             shortName,
                                             std::vector<uint8_t>(),
                                             getSessionId());
    const ArenaMessages::JoinRequest largestReceived(largest.getBytes().data(),
                                                     largest.getBytes().size());
    REQUIRE(largestReceived.getValid());
    REQUIRE(largestReceived.getVersion() == 255);
    REQUIRE(largestReceived.getRoomId() == std::numeric_limits<uint32_t>::max());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Join request of another arena version is still read",
                 "[ArenaMessages][testJoinRequestVersion]")
{
    // the golden file of a request of version 2 with a key of the future
    const std::vector<uint8_t> bytes = readGoldenFile("join_request_version_2");
    REQUIRE_FALSE(bytes.empty());
    const ArenaMessages::JoinRequest joinRequest(bytes.data(), bytes.size());
    REQUIRE(joinRequest.getValid());
    REQUIRE(joinRequest.getVersion() == 2);
    REQUIRE(joinRequest.getRoomId() == static_cast<uint32_t>(9));
    REQUIRE(joinRequest.getName() == "alice");
    REQUIRE(joinRequest.getSessionId() == getSessionId());

    // so the room can answer with UNSUPPORTED_VERSION
    REQUIRE(joinRequest.getVersion() > ArenaDefinitions::ARENA_PROTOCOL_VERSION);
    ArenaMessages::JoinResult joinResult;
    joinResult.arenaStatusType = ArenaDefinitions::ArenaStatusType::UNSUPPORTED_VERSION;
    const ArenaMessages::JoinResponse answer(joinResult);
    REQUIRE(answer.getValid());

    // versions 0 and 255 are read too, the room decides
    static const std::vector<uint8_t> versions = {0, 255};
    std::for_each(versions.cbegin(), versions.cend(), [](const uint8_t version) {
        const std::string name = "alice";
        const ArenaMessages::JoinRequest other(version,
                                               1,
                                               name,
                                               std::vector<uint8_t>(),
                                               getSessionId());
        const ArenaMessages::JoinRequest otherReceived(other.getBytes().data(),
                                                       other.getBytes().size());
        REQUIRE(otherReceived.getValid());
        REQUIRE(otherReceived.getVersion() == version);
    });
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Join request keeps a name that the room refuses with NAME_INVALID",
                 "[ArenaMessages][testJoinRequestName]")
{
    // the message layer reads any text, the room checks the name and answers
    const ArenaMessages::JoinRequest empty(1, 1, "", std::vector<uint8_t>(), getSessionId());
    REQUIRE(empty.getValid());
    const ArenaMessages::JoinRequest bad(1, 1, "a b\n", std::vector<uint8_t>(), getSessionId());
    const ArenaMessages::JoinRequest badReceived(bad.getBytes().data(), bad.getBytes().size());
    REQUIRE(badReceived.getValid());
    REQUIRE_FALSE(ArenaMessages::getNameValid(badReceived.getName()));
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Join request with a malformed body is refused",
                 "[ArenaMessages][testJoinRequestMalformed]")
{
    // decode the bytes of a join request to its status
    const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> readStatus =
        [](const std::vector<uint8_t> &bytes) {
            return ArenaMessages::JoinRequest(bytes.data(), bytes.size()).getMessageStatusType();
        };
    checkMapRules(getJoinRequestFields(), readStatus);
    checkTruncationAndTrailing(ArenaMessages::JoinRequest(1, 9, "alice", {1, 2, 3, 4}, getSessionId())
                                   .getBytes(),
                               readStatus);

    // an integer wider than its field
    std::vector<Field> fields = getJoinRequestFields();
    fields[0].second = getUintBytes(256);
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields = getJoinRequestFields();
    fields[1].second = getUintBytes(getAbove32Bits());
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields[1].second = getUintBytes(std::numeric_limits<uint32_t>::max());
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::DECODED);

    // a text where a number belongs and a binary where a text belongs
    fields = getJoinRequestFields();
    fields[1].second = getStringBytes("9");
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields = getJoinRequestFields();
    fields[2].second = getBinaryBytes({'a'});
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields = getJoinRequestFields();
    fields[3].second = getStringBytes("ticket");
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields = getJoinRequestFields();
    fields[4].second = getStringBytes("session");
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a session id of another size, a byte short, a byte over or empty
    const std::vector<size_t> sessionSizes = {ArenaSettings::SESSION_ID_SIZE - 1,
                                              ArenaSettings::SESSION_ID_SIZE + 1,
                                              0};
    std::for_each(sessionSizes.cbegin(),
                  sessionSizes.cend(),
                  [&readStatus](const size_t sessionSize) {
                      // the reader refuses the bytes and the writer refuses the field
                      const std::string name = "alice";
                      std::vector<Field> sizedFields = getJoinRequestFields();
                      sizedFields[4].second = getBinaryBytes(std::vector<uint8_t>(sessionSize, 7));
                      REQUIRE(readStatus(getMapBytes(sizedFields))
                              == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
                      const ArenaMessages::JoinRequest written(1,
                                                               9,
                                                               name,
                                                               {1, 2, 3, 4},
                                                               std::vector<uint8_t>(sessionSize, 7));
                      REQUIRE_FALSE(written.getValid());
                      REQUIRE(written.getMessageStatusType()
                              == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
                      REQUIRE(written.getBytes().empty());
                      REQUIRE(written.getName().empty());
                      REQUIRE(written.getSessionId().empty());
                  });

    // a name that is not valid UTF-8
    fields = getJoinRequestFields();
    fields[2].second = {0xA2, 0xC3, 0x28};
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a malformed message leaves nothing behind
    const std::vector<uint8_t> bytes = getArrayBytes({getUintBytes(1)});
    const ArenaMessages::JoinRequest refused(bytes.data(), bytes.size());
    REQUIRE_FALSE(refused.getValid());
    REQUIRE(refused.getBytes().empty());
    REQUIRE(refused.getName().empty());
    REQUIRE(refused.getTicket().empty());
    REQUIRE(refused.getSessionId().empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Join request above a limit of the build is refused",
                 "[ArenaMessages][testJoinRequestLimits]")
{
    // a ticket of the largest binary is built, one byte more is not
    const std::vector<uint8_t> largestTicket(Settings::MaximumBinarySize, 7);
    const ArenaMessages::JoinRequest built(1, 1, "alice", largestTicket, getSessionId());
    REQUIRE(built.getValid());
    const ArenaMessages::JoinRequest received(built.getBytes().data(), built.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getTicket() == largestTicket);
    const std::vector<uint8_t> oversizedTicket(Settings::MaximumBinarySize + 1, 7);
    const ArenaMessages::JoinRequest tooLarge(1, 1, "alice", oversizedTicket, getSessionId());
    REQUIRE_FALSE(tooLarge.getValid());
    REQUIRE(tooLarge.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(tooLarge.getBytes().empty());
    REQUIRE(tooLarge.getTicket().empty());

    // a name above the maximum string size
    const ArenaMessages::JoinRequest longName(1,
                                              1,
                                              std::string(Settings::MaximumStringSize + 1, 'a'),
                                              std::vector<uint8_t>(),
                                              getSessionId());
    REQUIRE_FALSE(longName.getValid());
    REQUIRE(longName.getBytes().empty());

    // bytes that a sender with larger limits wrote are refused by the limits of this build
    MessageInspector::MessageLimits wide;
    wide.maximumMessageSize = 1 << 20;
    wide.maximumBinarySize = 1 << 19;
    wide.maximumStringSize = 1 << 19;
    MessageWriter::MessageWriter messageWriter(wide);
    messageWriter.writeMap(5);
    messageWriter.writeString("version");
    messageWriter.writeUint(1);
    messageWriter.writeString("room");
    messageWriter.writeUint(1);
    messageWriter.writeString("name");
    messageWriter.writeString("alice");
    messageWriter.writeString("ticket");
    const std::vector<uint8_t> hugeTicket(Settings::MaximumBinarySize + 1, 1);
    messageWriter.writeBinary(hugeTicket.data(), hugeTicket.size());
    messageWriter.writeString("session");
    const std::vector<uint8_t> sessionId = getSessionId();
    messageWriter.writeBinary(sessionId.data(), sessionId.size());
    REQUIRE(messageWriter.getValid());
    const ArenaMessages::JoinRequest refused(messageWriter.getData(), messageWriter.getSize());
    REQUIRE_FALSE(refused.getValid());
    REQUIRE(refused.getBytes().empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Join response survives writing and reading and matches its golden file",
                 "[ArenaMessages][JoinResponse]")
{
    // write the response and compare with the bytes of the reference encoder
    const ArenaMessages::JoinResponse joinResponse(getJoinResult());
    REQUIRE(joinResponse.getValid());
    REQUIRE(joinResponse.getBytes() == readGoldenFile("join_response"));

    // read the bytes back
    const std::vector<uint8_t> &bytes = joinResponse.getBytes();
    const ArenaMessages::JoinResponse received(bytes.data(), bytes.size());
    REQUIRE(received.getValid());
    const ArenaMessages::JoinResult &joinResult = received.getJoinResult();
    REQUIRE(joinResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(joinResult.roomId == static_cast<uint32_t>(9));
    REQUIRE(joinResult.entityId == 3);
    REQUIRE(joinResult.tick == static_cast<uint64_t>(1200));
    REQUIRE(joinResult.tickPeriod == 50ms);
    REQUIRE(joinResult.seed == static_cast<uint64_t>(123456789));
    REQUIRE(joinResult.snapshotEndpoint == "tcp://127.0.0.1:5592");
    REQUIRE_FALSE(joinResult.resumed);
    REQUIRE(received.getBytes() == bytes);

    // every status of the protocol and the largest values of the fields
    for (uint8_t status = 1; status <= 13; ++status) {
        ArenaMessages::JoinResult other = getJoinResult();
        other.arenaStatusType = ArenaDefinitions::toArenaStatusType(status);
        other.roomId = std::numeric_limits<uint32_t>::max();
        other.entityId = 65535;
        other.tick = std::numeric_limits<uint64_t>::max();
        other.seed = std::numeric_limits<uint64_t>::max();
        other.tickPeriod = std::chrono::milliseconds(std::numeric_limits<uint32_t>::max());
        other.resumed = status == 2;
        const ArenaMessages::JoinResponse response(other);
        REQUIRE(response.getValid());
        const ArenaMessages::JoinResponse back(response.getBytes().data(),
                                               response.getBytes().size());
        REQUIRE(back.getValid());
        REQUIRE(back.getJoinResult().arenaStatusType == other.arenaStatusType);
        REQUIRE(back.getJoinResult().tick == other.tick);
        REQUIRE(back.getJoinResult().seed == other.seed);
        REQUIRE(back.getJoinResult().tickPeriod == other.tickPeriod);
        REQUIRE(back.getJoinResult().resumed == other.resumed);
    }
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Join response with a status outside its type is not built",
                 "[ArenaMessages][testJoinResponseStatus]")
{
    // unknown status, undefined status and a tick period that does not fit
    ArenaMessages::JoinResult joinResult = getJoinResult();
    joinResult.arenaStatusType = ArenaDefinitions::ArenaStatusType::UNKNOWN;
    const ArenaMessages::JoinResponse unknown(joinResult);
    REQUIRE_FALSE(unknown.getValid());
    REQUIRE(unknown.getBytes().empty());
    REQUIRE(unknown.getJoinResult().roomId == static_cast<uint32_t>(0));
    joinResult.arenaStatusType = static_cast<ArenaDefinitions::ArenaStatusType>(14);
    REQUIRE_FALSE(ArenaMessages::JoinResponse(joinResult).getValid());
    joinResult = getJoinResult();
    joinResult.tickPeriod = std::chrono::milliseconds(-1);
    REQUIRE_FALSE(ArenaMessages::JoinResponse(joinResult).getValid());
    joinResult.tickPeriod = std::chrono::milliseconds(static_cast<int64_t>(getAbove32Bits()));
    REQUIRE_FALSE(ArenaMessages::JoinResponse(joinResult).getValid());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Join response with a malformed body is refused",
                 "[ArenaMessages][testJoinResponseMalformed]")
{
    // decode the bytes of a join response to its status
    const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> readStatus =
        [](const std::vector<uint8_t> &bytes) {
            return ArenaMessages::JoinResponse(bytes.data(), bytes.size()).getMessageStatusType();
        };
    checkMapRules(getJoinResponseFields(), readStatus);
    checkTruncationAndTrailing(ArenaMessages::JoinResponse(getJoinResult()).getBytes(), readStatus);

    // a status outside its type: unknown, undefined and wider than a byte
    static const std::vector<uint64_t> badStatuses = {0, 14, 255, 256};
    std::for_each(badStatuses.cbegin(), badStatuses.cend(), [&readStatus](const uint64_t status) {
        std::vector<Field> statusFields = getJoinResponseFields();
        statusFields[0].second = getUintBytes(status);
        REQUIRE(readStatus(getMapBytes(statusFields))
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    });

    // an entity id above 65535 read as uint64 is refused, the edge is read
    std::vector<Field> fields = getJoinResponseFields();
    fields[2].second = getUintBytes(65536);
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields[2].second = getUintBytes(65535);
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::DECODED);

    // a tick period above 32 bits, a room above 32 bits and a negative number
    fields = getJoinResponseFields();
    fields[4].second = getUintBytes(getAbove32Bits());
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields = getJoinResponseFields();
    fields[1].second = getUintBytes(getAbove32Bits());
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields = getJoinResponseFields();
    MessageWriter::MessageWriter negative;
    negative.writeInt(-1);
    fields[3].second = negative.getBytes();
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a boolean that is a number
    fields = getJoinResponseFields();
    fields[7].second = getUintBytes(1);
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Input survives writing and reading and matches its golden file",
                 "[ArenaMessages][InputMessage]")
{
    // write the input and compare with the bytes of the reference encoder
    const ArenaMessages::InputMessage inputMessage(7,
                                                   1201,
                                                   ArenaDefinitions::INPUT_UP
                                                       | ArenaDefinitions::INPUT_RIGHT);
    REQUIRE(inputMessage.getValid());
    REQUIRE(inputMessage.getBytes() == readGoldenFile("input"));
    REQUIRE(inputMessage.getBytes().size() == static_cast<size_t>(6));

    // read the bytes back
    const std::vector<uint8_t> &bytes = inputMessage.getBytes();
    const ArenaMessages::InputMessage received(bytes.data(), bytes.size());
    REQUIRE(received.getValid());
    REQUIRE(received.getSequence() == static_cast<uint64_t>(7));
    REQUIRE(received.getTick() == static_cast<uint64_t>(1201));
    REQUIRE(received.getInputFlags() == 0x09);

    // the largest values, and flags that are not defined are the business of the input queue
    const ArenaMessages::InputMessage largest(std::numeric_limits<uint64_t>::max(),
                                              std::numeric_limits<uint64_t>::max(),
                                              0xFF);
    REQUIRE(largest.getValid());
    const ArenaMessages::InputMessage largestReceived(largest.getBytes().data(),
                                                      largest.getBytes().size());
    REQUIRE(largestReceived.getValid());
    REQUIRE(largestReceived.getSequence() == std::numeric_limits<uint64_t>::max());
    REQUIRE(largestReceived.getInputFlags() == 0xFF);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Input with a malformed body is refused",
                 "[ArenaMessages][testInputMalformed]")
{
    // decode the bytes of a input to its status
    const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> readStatus =
        [](const std::vector<uint8_t> &bytes) {
            return ArenaMessages::InputMessage(bytes.data(), bytes.size()).getMessageStatusType();
        };
    checkArrayRules({getUintBytes(7), getUintBytes(1201), getUintBytes(9)}, readStatus);
    checkTruncationAndTrailing(ArenaMessages::InputMessage(7, 1201, 9).getBytes(), readStatus);

    // flags wider than a byte
    REQUIRE(readStatus(getArrayBytes({getUintBytes(7), getUintBytes(1201), getUintBytes(256)}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a negative sequence
    MessageWriter::MessageWriter negative;
    negative.writeInt(-1);
    REQUIRE(readStatus(getArrayBytes({negative.getBytes(), getUintBytes(1201), getUintBytes(9)}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a refused input leaves nothing behind
    const std::vector<uint8_t> bytes = getArrayBytes({getUintBytes(7)});
    const ArenaMessages::InputMessage refused(bytes.data(), bytes.size());
    REQUIRE_FALSE(refused.getValid());
    REQUIRE(refused.getBytes().empty());
    REQUIRE(refused.getSequence() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Keyframe survives writing and reading and matches its golden files",
                 "[ArenaMessages][KeyframeMessage]")
{
    // the room keyframe has acknowledged sequence zero, the player keyframe its last applied input
    const ArenaMessages::KeyframeMessage roomKeyframe(1200, 0, getGoldenEntityStates());
    REQUIRE(roomKeyframe.getValid());
    REQUIRE(roomKeyframe.getBytes() == readGoldenFile("room_keyframe"));
    const ArenaMessages::KeyframeMessage playerKeyframe(1200, 1198, getGoldenEntityStates());
    REQUIRE(playerKeyframe.getValid());
    REQUIRE(playerKeyframe.getBytes() == readGoldenFile("player_keyframe"));

    // read the bytes back
    const std::vector<uint8_t> &bytes = playerKeyframe.getBytes();
    const ArenaMessages::KeyframeMessage received(bytes.data(), bytes.size());
    REQUIRE(received.getValid());
    REQUIRE(received.getTick() == static_cast<uint64_t>(1200));
    REQUIRE(received.getAcknowledgedSequence() == static_cast<uint64_t>(1198));
    REQUIRE(received.getEntityStates().size() == static_cast<size_t>(2));
    REQUIRE(received.getEntityStates().at(0).entityId == 3);
    REQUIRE(received.getEntityStates().at(0).positionX == 480);
    REQUIRE(received.getEntityStates().at(0).directionType == ArenaDefinitions::DirectionType::EAST);
    REQUIRE(received.getEntityStates().at(1).entityKindType
            == ArenaDefinitions::EntityKindType::PROJECTILE);
    REQUIRE(received.getBytes() == bytes);

    // a room without entities is a keyframe of an empty block
    const ArenaMessages::KeyframeMessage empty(0, 0, std::vector<ArenaMessages::EntityState>());
    REQUIRE(empty.getValid());
    const ArenaMessages::KeyframeMessage emptyReceived(empty.getBytes().data(),
                                                       empty.getBytes().size());
    REQUIRE(emptyReceived.getValid());
    REQUIRE(emptyReceived.getEntityStates().empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Keyframe that a reader would refuse is not built",
                 "[ArenaMessages][testKeyframeInvalidStates]")
{
    // unsorted ids, an unknown kind and more entities than a room holds
    std::vector<ArenaMessages::EntityState> entityStates = getEntityStates(3);
    std::swap(entityStates[0], entityStates[2]);
    const ArenaMessages::KeyframeMessage unsorted(1, 0, entityStates);
    REQUIRE_FALSE(unsorted.getValid());
    REQUIRE(unsorted.getMessageStatusType() == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(unsorted.getBytes().empty());
    REQUIRE(unsorted.getEntityStates().empty());
    entityStates = getEntityStates(3);
    entityStates[1].entityKindType = ArenaDefinitions::EntityKindType::UNKNOWN;
    REQUIRE_FALSE(ArenaMessages::KeyframeMessage(1, 0, entityStates).getValid());
    REQUIRE_FALSE(
        ArenaMessages::KeyframeMessage(1,
                                       0,
                                       getEntityStates(ArenaSettings::MAXIMUM_ENTITY_COUNT + 1))
            .getValid());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Keyframe with a malformed body is refused",
                 "[ArenaMessages][testKeyframeMalformed]")
{
    // decode the bytes of a keyframe to its status
    const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> readStatus =
        [](const std::vector<uint8_t> &bytes) {
            return ArenaMessages::KeyframeMessage(bytes.data(), bytes.size()).getMessageStatusType();
        };
    const std::vector<uint8_t> block = ArenaMessages::getEntityBlockBytes(getGoldenEntityStates());
    checkArrayRules({getUintBytes(1200), getUintBytes(1198), getBinaryBytes(block)}, readStatus);
    checkTruncationAndTrailing(ArenaMessages::KeyframeMessage(1200, 1198, getGoldenEntityStates())
                                   .getBytes(),
                               readStatus);

    // a block of nine bytes, a block as a string and a block of two equal ids
    REQUIRE(readStatus(getArrayBytes(
                {getUintBytes(1), getUintBytes(0), getBinaryBytes(std::vector<uint8_t>(9, 0))}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(readStatus(getArrayBytes({getUintBytes(1),
                                      getUintBytes(0),
                                      getStringBytes(std::string(block.cbegin(), block.cend()))}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    std::vector<uint8_t> equal = block;
    equal[10] = equal.at(0);
    equal[11] = equal.at(1);
    REQUIRE(readStatus(getArrayBytes({getUintBytes(1), getUintBytes(0), getBinaryBytes(equal)}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // an entity block with a kind outside its type
    std::vector<uint8_t> unknownKind = block;
    unknownKind[2] = 9;
    REQUIRE(
        readStatus(getArrayBytes({getUintBytes(1), getUintBytes(0), getBinaryBytes(unknownKind)}))
        == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a block of more entities than a room holds, within the limits of the build
    const std::vector<uint8_t> tooMany((ArenaSettings::MAXIMUM_ENTITY_COUNT + 1) * 10, 0);
    if (tooMany.size() <= Settings::MaximumBinarySize) {
        REQUIRE(
            readStatus(getArrayBytes({getUintBytes(1), getUintBytes(0), getBinaryBytes(tooMany)}))
            != Definitions::MessageStatusType::DECODED);
    }

    // ticks that are no numbers
    REQUIRE(readStatus(getArrayBytes({getStringBytes("1"), getUintBytes(0), getBinaryBytes(block)}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Keyframe of the largest room is built when the limits of the build allow it",
                 "[ArenaMessages][testKeyframeLimit]")
{
    // the largest room has 326 entities, 3260 bytes in the block
    const std::vector<ArenaMessages::EntityState> entityStates = getEntityStates(
        ArenaSettings::MAXIMUM_ENTITY_COUNT);
    const ArenaMessages::KeyframeMessage keyframe(123456, 123450, entityStates);
    static constexpr bool allowed = ArenaSettings::MAXIMUM_ENTITY_COUNT
                                        * ArenaDefinitions::ENTITY_BLOCK_SIZE
                                    <= Settings::MaximumBinarySize;
    CAPTURE(Settings::MaximumBinarySize);
    REQUIRE(keyframe.getValid() == allowed);
    if (allowed) {
        const ArenaMessages::KeyframeMessage received(keyframe.getBytes().data(),
                                                      keyframe.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getEntityStates().size() == ArenaSettings::MAXIMUM_ENTITY_COUNT);
        REQUIRE(received.getTick() == static_cast<uint64_t>(123456));
        REQUIRE(keyframe.getBytes().size() <= Settings::MaximumMessageSize);
    } else {
        // the limit of the build is a refusal, never a crash and never a cut message
        REQUIRE(keyframe.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
        REQUIRE(keyframe.getBytes().empty());
        REQUIRE(keyframe.getEntityStates().empty());
    }

    // a block just above the maximum binary size of the build is refused when it arrives
    const std::vector<uint8_t> block(Settings::MaximumBinarySize + 10, 0);
    MessageInspector::MessageLimits wide;
    wide.maximumMessageSize = block.size() + 100;
    wide.maximumBinarySize = block.size() + 10;
    MessageWriter::MessageWriter messageWriter(wide);
    messageWriter.writeArray(3);
    messageWriter.writeUint(1);
    messageWriter.writeUint(0);
    messageWriter.writeBinary(block.data(), block.size());
    const ArenaMessages::KeyframeMessage refused(messageWriter.getData(), messageWriter.getSize());
    REQUIRE_FALSE(refused.getValid());
    REQUIRE(refused.getBytes().empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Delta survives writing and reading and matches its golden file",
                 "[ArenaMessages][DeltaMessage]")
{
    // write the delta and compare with the bytes of the reference encoder
    const ArenaMessages::DeltaMessage delta(1210, 1200, 0, getGoldenEntityChanges());
    REQUIRE(delta.getValid());
    REQUIRE(delta.getBytes() == readGoldenFile("room_delta"));

    // read the bytes back
    const std::vector<uint8_t> &bytes = delta.getBytes();
    const ArenaMessages::DeltaMessage received(bytes.data(), bytes.size());
    REQUIRE(received.getValid());
    REQUIRE(received.getTick() == static_cast<uint64_t>(1210));
    REQUIRE(received.getBaseTick() == static_cast<uint64_t>(1200));
    REQUIRE(received.getAcknowledgedSequence() == static_cast<uint64_t>(0));
    REQUIRE(received.getEntityChanges().size() == static_cast<size_t>(3));
    REQUIRE(received.getEntityChanges().at(1).changeMask == ArenaDefinitions::CHANGE_REMOVED);
    REQUIRE(received.getBytes() == bytes);

    // a delta of a quiet tick has no changes, and a player delta carries its acknowledged input
    const ArenaMessages::DeltaMessage quiet(1211,
                                            1200,
                                            1209,
                                            std::vector<ArenaMessages::EntityChange>());
    REQUIRE(quiet.getValid());
    const ArenaMessages::DeltaMessage quietReceived(quiet.getBytes().data(),
                                                    quiet.getBytes().size());
    REQUIRE(quietReceived.getValid());
    REQUIRE(quietReceived.getEntityChanges().empty());
    REQUIRE(quietReceived.getAcknowledgedSequence() == static_cast<uint64_t>(1209));
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Delta that a reader would refuse is not built",
                 "[ArenaMessages][testDeltaInvalidChanges]")
{
    // an undefined mask bit, removed with another bit and ids that do not rise
    const std::vector<std::vector<ArenaMessages::EntityChange>> lists
        = {{getEntityChange(1, 0x20)},
           {getEntityChange(1, 0x40)},
           {getEntityChange(1, 0x81)},
           {getEntityChange(4, 0x02), getEntityChange(3, 0x02)},
           {getEntityChange(4, 0x02), getEntityChange(4, 0x02)}};
    std::for_each(lists.cbegin(),
                  lists.cend(),
                  [](const std::vector<ArenaMessages::EntityChange> &list) {
                      const ArenaMessages::DeltaMessage delta(2, 1, 0, list);
                      REQUIRE_FALSE(delta.getValid());
                      REQUIRE(delta.getMessageStatusType()
                              == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
                      REQUIRE(delta.getBytes().empty());
                      REQUIRE(delta.getEntityChanges().empty());
                      REQUIRE(delta.getTick() == static_cast<uint64_t>(0));
                  });
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Delta with a malformed body is refused",
                 "[ArenaMessages][testDeltaMalformed]")
{
    // decode the bytes of a delta to its status
    const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> readStatus =
        [](const std::vector<uint8_t> &bytes) {
            return ArenaMessages::DeltaMessage(bytes.data(), bytes.size()).getMessageStatusType();
        };
    const std::vector<uint8_t> changes = ArenaMessages::getEntityChangeBytes(
        getGoldenEntityChanges());
    checkArrayRules({getUintBytes(1210),
                     getUintBytes(1200),
                     getUintBytes(0),
                     getBinaryBytes(changes)},
                    readStatus);
    checkTruncationAndTrailing(ArenaMessages::DeltaMessage(1210, 1200, 0, getGoldenEntityChanges())
                                   .getBytes(),
                               readStatus);

    // every cut of the change bytes makes the delta malformed as a whole, except at a change boundary
    for (size_t length = 0; length <= changes.size(); ++length) {
        CAPTURE(length);
        const std::vector<uint8_t> cut(changes.cbegin(),
                                       changes.cbegin() + static_cast<std::ptrdiff_t>(length));
        const bool boundary = length == 0 || length == 8 || length == 11
                              || length == changes.size();
        const Definitions::MessageStatusType status = readStatus(getArrayBytes(
            {getUintBytes(1), getUintBytes(0), getUintBytes(0), getBinaryBytes(cut)}));
        REQUIRE((status == Definitions::MessageStatusType::DECODED) == boundary);
    }

    // an undefined mask bit and removed together with position
    REQUIRE(readStatus(getArrayBytes(
                {getUintBytes(1), getUintBytes(0), getUintBytes(0), getBinaryBytes({0, 1, 0x20})}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(readStatus(getArrayBytes({getUintBytes(1),
                                      getUintBytes(0),
                                      getUintBytes(0),
                                      getBinaryBytes({0, 1, 0x82, 0, 1, 0, 2})}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // ids that do not rise
    REQUIRE(readStatus(getArrayBytes({getUintBytes(1),
                                      getUintBytes(0),
                                      getUintBytes(0),
                                      getBinaryBytes({0, 5, 0x80, 0, 5, 0x80})}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Delta of the largest room is built when the limits of the build allow it",
                 "[ArenaMessages][testDeltaLimit]")
{
    // every entity of the largest room changed in every field
    std::vector<ArenaMessages::EntityChange> changes;
    for (size_t index = 0; index < ArenaSettings::MAXIMUM_ENTITY_COUNT; ++index) {
        changes.push_back(
            getEntityChange(static_cast<uint16_t>(index + 1),
                            ArenaDefinitions::CHANGE_MASK & ~ArenaDefinitions::CHANGE_REMOVED));
    }
    const ArenaMessages::DeltaMessage delta(2000, 1980, 1990, changes);
    static constexpr size_t fieldsSize = 4 + 1 + 1 + 1 + 1; // position, kind, facing, health, flags
    static constexpr size_t changeSize = ArenaSettings::MAXIMUM_ENTITY_COUNT
                                         * (ArenaDefinitions::ENTITY_CHANGE_HEADER_SIZE
                                            + fieldsSize);
    static constexpr bool allowed = changeSize <= Settings::MaximumBinarySize;
    REQUIRE(delta.getValid() == allowed);
    if (allowed) {
        const ArenaMessages::DeltaMessage received(delta.getBytes().data(), delta.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getEntityChanges().size() == ArenaSettings::MAXIMUM_ENTITY_COUNT);
    } else {
        REQUIRE(delta.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
        REQUIRE(delta.getBytes().empty());
    }
}

TEST_CASE_METHOD(TestArenaMessages,
                 "NACK survives writing and reading and matches its golden file",
                 "[ArenaMessages][NackMessage]")
{
    // write the NACK and compare with the bytes of the reference encoder
    const ArenaMessages::NackMessage nackMessage(ArenaDefinitions::ChannelType::ROOM, 1190);
    REQUIRE(nackMessage.getValid());
    REQUIRE(nackMessage.getBytes() == readGoldenFile("nack"));

    // read the bytes back, for both channels that a NACK names
    const ArenaMessages::NackMessage received(nackMessage.getBytes().data(),
                                              nackMessage.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getChannelType() == ArenaDefinitions::ChannelType::ROOM);
    REQUIRE(received.getLastTick() == static_cast<uint64_t>(1190));
    const ArenaMessages::NackMessage player(ArenaDefinitions::ChannelType::PLAYER, 0);
    const ArenaMessages::NackMessage playerReceived(player.getBytes().data(),
                                                    player.getBytes().size());
    REQUIRE(playerReceived.getValid());
    REQUIRE(playerReceived.getChannelType() == ArenaDefinitions::ChannelType::PLAYER);
    REQUIRE(playerReceived.getLastTick() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestArenaMessages,
                 "NACK of a channel that has no NACK is refused",
                 "[ArenaMessages][testNackChannel]")
{
    // the spectator channel conflates and has no NACK, unknown and undefined channels have none either
    for (const ArenaDefinitions::ChannelType channelType :
         {ArenaDefinitions::ChannelType::UNKNOWN,
          ArenaDefinitions::ChannelType::SPECTATOR,
          static_cast<ArenaDefinitions::ChannelType>(4)}) {
        const ArenaMessages::NackMessage nackMessage(channelType, 5);
        REQUIRE_FALSE(nackMessage.getValid());
        REQUIRE(nackMessage.getBytes().empty());
        REQUIRE(nackMessage.getMessageStatusType()
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    }

    // the same values on the wire
    const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> readStatus =
        [](const std::vector<uint8_t> &bytes) {
            return ArenaMessages::NackMessage(bytes.data(), bytes.size()).getMessageStatusType();
        };
    static const std::vector<uint64_t> badChannels = {0, 3, 4, 255, 256};
    std::for_each(badChannels.cbegin(), badChannels.cend(), [&readStatus](const uint64_t channel) {
        REQUIRE(readStatus(getArrayBytes({getUintBytes(channel), getUintBytes(1)}))
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    });
    checkArrayRules({getUintBytes(1), getUintBytes(1190)}, readStatus);
    checkTruncationAndTrailing(ArenaMessages::NackMessage(ArenaDefinitions::ChannelType::PLAYER, 77)
                                   .getBytes(),
                               readStatus);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Kick survives writing and reading and matches its golden file",
                 "[ArenaMessages][KickMessage]")
{
    // write the kick and compare with the bytes of the reference encoder
    const ArenaMessages::KickMessage kickMessage(ArenaDefinitions::KickReasonType::CHEATING,
                                                 "too many rejected inputs");
    REQUIRE(kickMessage.getValid());
    REQUIRE(kickMessage.getBytes() == readGoldenFile("kick"));

    // read the bytes back
    const ArenaMessages::KickMessage received(kickMessage.getBytes().data(),
                                              kickMessage.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getKickReasonType() == ArenaDefinitions::KickReasonType::CHEATING);
    REQUIRE(received.getText() == "too many rejected inputs");

    // every reason, with an empty text
    for (uint8_t reason = 1; reason <= 5; ++reason) {
        const ArenaMessages::KickMessage other(ArenaDefinitions::toKickReasonType(reason), "");
        REQUIRE(other.getValid());
        const ArenaMessages::KickMessage back(other.getBytes().data(), other.getBytes().size());
        REQUIRE(back.getValid());
        REQUIRE(ArenaDefinitions::fromKickReasonType(back.getKickReasonType()) == reason);
        REQUIRE(back.getText().empty());
    }
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Kick with a reason outside its type or a malformed body is refused",
                 "[ArenaMessages][testKickMalformed]")
{
    // reasons that no kick has
    REQUIRE_FALSE(
        ArenaMessages::KickMessage(ArenaDefinitions::KickReasonType::UNKNOWN, "x").getValid());
    REQUIRE_FALSE(ArenaMessages::KickMessage(static_cast<ArenaDefinitions::KickReasonType>(6), "x")
                      .getValid());
    REQUIRE(ArenaMessages::KickMessage(static_cast<ArenaDefinitions::KickReasonType>(6), "x")
                .getBytes()
                .empty());
    REQUIRE_FALSE(ArenaMessages::KickMessage(ArenaDefinitions::KickReasonType::BANNED,
                                             std::string(Settings::MaximumStringSize + 1, 'x'))
                      .getValid());

    // the same on the wire
    const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> readStatus =
        [](const std::vector<uint8_t> &bytes) {
            return ArenaMessages::KickMessage(bytes.data(), bytes.size()).getMessageStatusType();
        };
    checkMapRules(getKickFields(), readStatus);
    checkTruncationAndTrailing(ArenaMessages::KickMessage(ArenaDefinitions::KickReasonType::FLOODING,
                                                          "slow down")
                                   .getBytes(),
                               readStatus);
    static const std::vector<uint64_t> badReasons = {0, 6, 255, 256};
    std::for_each(badReasons.cbegin(), badReasons.cend(), [&readStatus](const uint64_t reason) {
        REQUIRE(readStatus(
                    getMapBytes({{"reason", getUintBytes(reason)}, {"text", getStringBytes("x")}}))
                == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    });
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Leave is an empty array and matches its golden file",
                 "[ArenaMessages][LeaveMessage]")
{
    // write the leave
    const ArenaMessages::LeaveMessage leaveMessage;
    REQUIRE(leaveMessage.getValid());
    REQUIRE(leaveMessage.getBytes() == readGoldenFile("leave"));
    REQUIRE(leaveMessage.getBytes() == std::vector<uint8_t>({0x90}));

    // read the bytes back
    const ArenaMessages::LeaveMessage received(leaveMessage.getBytes().data(),
                                               leaveMessage.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getBytes() == leaveMessage.getBytes());

    // an array with a field, a map, a number and no bytes are not a leave
    const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> readStatus =
        [](const std::vector<uint8_t> &bytes) {
            return ArenaMessages::LeaveMessage(bytes.data(), bytes.size()).getMessageStatusType();
        };
    REQUIRE(readStatus({0x91, 0x00}) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(readStatus({0x80}) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(readStatus({0x00}) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE_FALSE(readStatus(std::vector<uint8_t>()) == Definitions::MessageStatusType::DECODED);
    REQUIRE(readStatus({0x90, 0x90}) == Definitions::MessageStatusType::TRAILING_BYTES);
    const std::vector<uint8_t> refusedBytes = {0x91, 0x00};
    const ArenaMessages::LeaveMessage refused(refusedBytes.data(), refusedBytes.size());
    REQUIRE(refused.getBytes().empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Roster survives writing and reading and matches its golden file",
                 "[ArenaMessages][RosterMessage]")
{
    // write the roster and compare with the bytes of the reference encoder
    const std::vector<ArenaMessages::RosterEntry> entries = {{3, "alice", 4}, {5, "bob", 0}};
    const ArenaMessages::RosterMessage rosterMessage(1200, entries);
    REQUIRE(rosterMessage.getValid());
    REQUIRE(rosterMessage.getBytes() == readGoldenFile("roster"));

    // read the bytes back
    const ArenaMessages::RosterMessage received(rosterMessage.getBytes().data(),
                                                rosterMessage.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getTick() == static_cast<uint64_t>(1200));
    REQUIRE(received.getRosterEntries().size() == static_cast<size_t>(2));
    REQUIRE(received.getRosterEntries().at(0).entityId == 3);
    REQUIRE(received.getRosterEntries().at(0).name == "alice");
    REQUIRE(received.getRosterEntries().at(0).score == static_cast<uint32_t>(4));
    REQUIRE(received.getRosterEntries().at(1).name == "bob");

    // an empty room and the largest score
    const ArenaMessages::RosterMessage empty(0, std::vector<ArenaMessages::RosterEntry>());
    REQUIRE(empty.getValid());
    const ArenaMessages::RosterMessage emptyReceived(empty.getBytes().data(),
                                                     empty.getBytes().size());
    REQUIRE(emptyReceived.getValid());
    REQUIRE(emptyReceived.getRosterEntries().empty());
    const ArenaMessages::RosterMessage scores(1,
                                              {{65535,
                                                std::string(16, 'n'),
                                                std::numeric_limits<uint32_t>::max()}});
    const ArenaMessages::RosterMessage scoresReceived(scores.getBytes().data(),
                                                      scores.getBytes().size());
    REQUIRE(scoresReceived.getValid());
    REQUIRE(scoresReceived.getRosterEntries().at(0).score == std::numeric_limits<uint32_t>::max());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Roster with an invalid player is not built",
                 "[ArenaMessages][testRosterInvalid]")
{
    // names that a player could not have, ids that do not rise and too many players
    REQUIRE_FALSE(ArenaMessages::RosterMessage(1, {{1, "", 0}}).getValid());
    REQUIRE_FALSE(ArenaMessages::RosterMessage(1, {{1, "a b", 0}}).getValid());
    REQUIRE_FALSE(ArenaMessages::RosterMessage(1, {{1, "\x1b[2J", 0}}).getValid());
    REQUIRE_FALSE(ArenaMessages::RosterMessage(1, {{1, std::string(17, 'a'), 0}}).getValid());
    REQUIRE_FALSE(ArenaMessages::RosterMessage(1, {{2, "a", 0}, {1, "b", 0}}).getValid());
    REQUIRE_FALSE(ArenaMessages::RosterMessage(1, {{2, "a", 0}, {2, "b", 0}}).getValid());
    std::vector<ArenaMessages::RosterEntry> tooMany;
    for (size_t index = 0; index <= ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM; ++index) {
        tooMany.push_back({static_cast<uint16_t>(index + 1), "p" + std::to_string(index), 0});
    }
    const ArenaMessages::RosterMessage refused(1, tooMany);
    REQUIRE_FALSE(refused.getValid());
    REQUIRE(refused.getBytes().empty());
    REQUIRE(refused.getRosterEntries().empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Roster with a malformed body is refused",
                 "[ArenaMessages][testRosterMalformed]")
{
    // decode the bytes of a roster to its status
    const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> readStatus =
        [](const std::vector<uint8_t> &bytes) {
            return ArenaMessages::RosterMessage(bytes.data(), bytes.size()).getMessageStatusType();
        };
    checkMapRules(getRosterFields(), readStatus);
    checkTruncationAndTrailing(ArenaMessages::RosterMessage(5, {{1, "a", 0}, {2, "b", 3}}).getBytes(),
                               readStatus);

    // build a roster from players that are already encoded
    const auto getRoster = [](const std::vector<std::vector<uint8_t>> &players) {
        return getMapBytes({{"tick", getUintBytes(1)}, {"players", getArrayBytes(players)}});
    };

    // an entity id read as uint64 above 65535 is refused, the edge is read
    REQUIRE(readStatus(getRoster(
                {getArrayBytes({getUintBytes(65536), getStringBytes("a"), getUintBytes(0)})}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(readStatus(getRoster(
                {getArrayBytes({getUintBytes(65535), getStringBytes("a"), getUintBytes(0)})}))
            == Definitions::MessageStatusType::DECODED);

    // a score above 32 bits
    REQUIRE(readStatus(getRoster({getArrayBytes(
                {getUintBytes(1), getStringBytes("a"), getUintBytes(getAbove32Bits())})}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a player of two or four fields
    REQUIRE(readStatus(getRoster({getArrayBytes({getUintBytes(1), getStringBytes("a")})}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(readStatus(getRoster({getArrayBytes(
                {getUintBytes(1), getStringBytes("a"), getUintBytes(0), getUintBytes(0)})}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // names that are empty, too long, hold a space or an escape
    const std::vector<std::string> badNames = {std::string(),
                                               std::string(17, 'a'),
                                               std::string("a b"),
                                               std::string("\x1b[2J")};
    std::for_each(badNames.cbegin(),
                  badNames.cend(),
                  [&readStatus, &getRoster](const std::string &name) {
                      CAPTURE(name);
                      REQUIRE(readStatus(getRoster({getArrayBytes(
                                  {getUintBytes(1), getStringBytes(name), getUintBytes(0)})}))
                              == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
                  });

    // ids that do not rise
    REQUIRE(readStatus(
                getRoster({getArrayBytes({getUintBytes(2), getStringBytes("a"), getUintBytes(0)}),
                           getArrayBytes({getUintBytes(2), getStringBytes("b"), getUintBytes(0)})}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a player that is no array and players that are no array
    REQUIRE(readStatus(getRoster({getUintBytes(1)}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(readStatus(getMapBytes({{"tick", getUintBytes(1)}, {"players", getUintBytes(1)}}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Roster of the largest room is built when the limits of the build allow it",
                 "[ArenaMessages][testRosterLimit]")
{
    // 64 players with names of 16 characters
    std::vector<ArenaMessages::RosterEntry> entries;
    for (size_t index = 0; index < ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM; ++index) {
        std::string name = "player-" + std::to_string(index);
        name.resize(ArenaSettings::MAXIMUM_NAME_SIZE, 'x');
        entries.push_back(
            {static_cast<uint16_t>(index + 1), name, static_cast<uint32_t>(index * 1000)});
    }
    const ArenaMessages::RosterMessage roster(99, entries);

    // the default build carries it, the small build refuses it as a whole (sizes are upper bounds)
    static constexpr size_t entrySize = 1 + 3 + 1 + ArenaSettings::MAXIMUM_NAME_SIZE
                                        + 5; // array, id, name header, name, score
    static constexpr size_t rosterSize = 1 + 5 + 9 + 8 + 3
                                         + ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM
                                               * entrySize; // map, tick key, tick, players key, array
    if (Settings::MaximumArraySize >= ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM
        && Settings::MaximumMessageSize >= rosterSize) {
        REQUIRE(roster.getValid());
        const ArenaMessages::RosterMessage received(roster.getBytes().data(),
                                                    roster.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getRosterEntries().size() == ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM);
        REQUIRE(received.getRosterEntries().at(63).name == entries.at(63).name);
    } else {
        REQUIRE_FALSE(roster.getValid());
        REQUIRE(roster.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
        REQUIRE(roster.getBytes().empty());
        REQUIRE(roster.getRosterEntries().empty());
    }
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Match request survives writing and reading and matches its golden file",
                 "[ArenaMessages][MatchRequest]")
{
    // write the request and compare with the bytes of the reference encoder
    const ArenaMessages::MatchRequest matchRequest(1, "alice", 0);
    REQUIRE(matchRequest.getValid());
    REQUIRE(matchRequest.getBytes() == readGoldenFile("match_request"));

    // read the bytes back
    const ArenaMessages::MatchRequest received(matchRequest.getBytes().data(),
                                               matchRequest.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(received.getVersion() == 1);
    REQUIRE(received.getName() == "alice");
    REQUIRE(received.getPreviousRoomId() == static_cast<uint32_t>(0));

    // a player that lost room 9, and a request of another version that still decodes
    const ArenaMessages::MatchRequest lost(7, "bob", 9);
    const ArenaMessages::MatchRequest lostReceived(lost.getBytes().data(), lost.getBytes().size());
    REQUIRE(lostReceived.getValid());
    REQUIRE(lostReceived.getVersion() == 7);
    REQUIRE(lostReceived.getPreviousRoomId() == static_cast<uint32_t>(9));
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Match request with a malformed body is refused",
                 "[ArenaMessages][testMatchRequestMalformed]")
{
    // decode the bytes of a match request to its status
    const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> readStatus =
        [](const std::vector<uint8_t> &bytes) {
            return ArenaMessages::MatchRequest(bytes.data(), bytes.size()).getMessageStatusType();
        };
    checkMapRules(getMatchRequestFields(), readStatus);
    checkTruncationAndTrailing(ArenaMessages::MatchRequest(1, "alice", 3).getBytes(), readStatus);

    // numbers wider than their fields
    REQUIRE(readStatus(getMapBytes({{"version", getUintBytes(300)},
                                    {"name", getStringBytes("a")},
                                    {"previousRoom", getUintBytes(0)}}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(readStatus(getMapBytes({{"version", getUintBytes(1)},
                                    {"name", getStringBytes("a")},
                                    {"previousRoom", getUintBytes(getAbove32Bits())}}))
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Match response survives writing and reading and matches its golden file",
                 "[ArenaMessages][MatchResponse]")
{
    // write the response and compare with the bytes of the reference encoder
    const ArenaMessages::MatchResponse matchResponse(getMatchResult());
    REQUIRE(matchResponse.getValid());
    REQUIRE(matchResponse.getBytes() == readGoldenFile("match_response"));

    // read the bytes back
    const ArenaMessages::MatchResponse received(matchResponse.getBytes().data(),
                                                matchResponse.getBytes().size());
    REQUIRE(received.getValid());
    const ArenaMessages::MatchResult &matchResult = received.getMatchResult();
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(matchResult.roomId == static_cast<uint32_t>(9));
    REQUIRE(matchResult.nodeId == static_cast<uint32_t>(2));
    REQUIRE(matchResult.commandEndpoint == commandEndpoint);
    REQUIRE(matchResult.snapshotEndpoint == snapshotEndpoint);
    REQUIRE(matchResult.serverKey == zeroKey);
    REQUIRE(matchResult.ticket == getSequenceBytes(0, 32));
    REQUIRE_FALSE(matchResult.replaced);

    // a refusal has no room and no ticket, an open room has no key and no ticket, a re-placed player is marked
    ArenaMessages::MatchResult refusal;
    refusal.arenaStatusType = ArenaDefinitions::ArenaStatusType::NO_NODE;
    const ArenaMessages::MatchResponse refusalResponse(refusal);
    REQUIRE(refusalResponse.getValid());
    const ArenaMessages::MatchResponse refusalReceived(refusalResponse.getBytes().data(),
                                                       refusalResponse.getBytes().size());
    REQUIRE(refusalReceived.getValid());
    REQUIRE(refusalReceived.getMatchResult().arenaStatusType
            == ArenaDefinitions::ArenaStatusType::NO_NODE);
    REQUIRE(refusalReceived.getMatchResult().serverKey.empty());
    REQUIRE(refusalReceived.getMatchResult().ticket.empty());
    ArenaMessages::MatchResult replaced = getMatchResult();
    replaced.replaced = true;
    const ArenaMessages::MatchResponse replacedResponse(replaced);
    const ArenaMessages::MatchResponse replacedReceived(replacedResponse.getBytes().data(),
                                                        replacedResponse.getBytes().size());
    REQUIRE(replacedReceived.getMatchResult().replaced);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Match response with a status or a key outside its type is refused",
                 "[ArenaMessages][testMatchResponseMalformed]")
{
    // not built: unknown status, undefined status, a key that is no Z85 text
    ArenaMessages::MatchResult matchResult = getMatchResult();
    matchResult.arenaStatusType = ArenaDefinitions::ArenaStatusType::UNKNOWN;
    REQUIRE_FALSE(ArenaMessages::MatchResponse(matchResult).getValid());
    matchResult = getMatchResult();
    matchResult.serverKey = "not a key";
    const ArenaMessages::MatchResponse badKey(matchResult);
    REQUIRE_FALSE(badKey.getValid());
    REQUIRE(badKey.getBytes().empty());
    matchResult.serverKey = std::string(39, 'a');
    REQUIRE_FALSE(ArenaMessages::MatchResponse(matchResult).getValid());
    matchResult.serverKey = zeroKey + "a";
    REQUIRE_FALSE(ArenaMessages::MatchResponse(matchResult).getValid());
    matchResult.serverKey = std::string(40, '_');
    REQUIRE_FALSE(ArenaMessages::MatchResponse(matchResult).getValid());

    // the same on the wire
    const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> readStatus =
        [](const std::vector<uint8_t> &bytes) {
            return ArenaMessages::MatchResponse(bytes.data(), bytes.size()).getMessageStatusType();
        };
    checkMapRules(getMatchResponseFields(), readStatus);
    checkTruncationAndTrailing(ArenaMessages::MatchResponse(getMatchResult()).getBytes(),
                               readStatus);
    static const std::vector<uint64_t> badStatuses = {0, 14, 256};
    std::for_each(badStatuses.cbegin(),
                  badStatuses.cend(),
                  [this, &readStatus](const uint64_t status) {
                      std::vector<Field> statusFields = getMatchResponseFields();
                      statusFields[0].second = getUintBytes(status);
                      REQUIRE(readStatus(getMapBytes(statusFields))
                              == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
                  });
    std::vector<Field> fields = getMatchResponseFields();
    fields[5].second = getStringBytes("short");
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields = getMatchResponseFields();
    fields[2].second = getUintBytes(getAbove32Bits());
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Match response with a ticket above the binary limit of the build is refused",
                 "[ArenaMessages][testMatchResponseLimits]")
{
    // a ticket of the largest binary leaves room for the other fields only when the message limit allows
    ArenaMessages::MatchResult matchResult = getMatchResult();
    matchResult.ticket = std::vector<uint8_t>(Settings::MaximumBinarySize + 1, 3);
    const ArenaMessages::MatchResponse tooLarge(matchResult);
    REQUIRE_FALSE(tooLarge.getValid());
    REQUIRE(tooLarge.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(tooLarge.getBytes().empty());
    REQUIRE(tooLarge.getMatchResult().ticket.empty());

    // an endpoint above the maximum string size
    matchResult = getMatchResult();
    matchResult.commandEndpoint = std::string(Settings::MaximumStringSize + 1, 'e');
    const ArenaMessages::MatchResponse longEndpoint(matchResult);
    REQUIRE_FALSE(longEndpoint.getValid());
    REQUIRE(longEndpoint.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Node report survives writing and reading and matches its golden file",
                 "[ArenaMessages][NodeReport]")
{
    // write the report and compare with the bytes of the reference encoder
    const ArenaMessages::NodeReport nodeReport(getNodeStatus());
    REQUIRE(nodeReport.getValid());
    CAPTURE(nodeReport.getBytes().size());
    REQUIRE(nodeReport.getBytes() == readGoldenFile("node_report"));

    // read the bytes back
    const ArenaMessages::NodeReport received(nodeReport.getBytes().data(),
                                             nodeReport.getBytes().size());
    REQUIRE(received.getValid());
    const ArenaMessages::NodeStatus &nodeStatus = received.getNodeStatus();
    REQUIRE(nodeStatus.nodeId == static_cast<uint32_t>(2));
    REQUIRE(nodeStatus.commandEndpoint == commandEndpoint);
    REQUIRE(nodeStatus.snapshotEndpoint == snapshotEndpoint);
    REQUIRE(nodeStatus.spectatorEndpoint == spectatorEndpoint);
    REQUIRE(nodeStatus.serverKey == zeroKey);
    REQUIRE(nodeStatus.capacity == static_cast<uint32_t>(30));
    REQUIRE(nodeStatus.playerCount == static_cast<uint32_t>(2));
    REQUIRE(nodeStatus.tickTimeP99 == static_cast<uint32_t>(1800));
    REQUIRE(nodeStatus.nodeRooms.size() == static_cast<size_t>(1));
    REQUIRE(nodeStatus.nodeRooms.at(0).roomId == static_cast<uint32_t>(9));
    REQUIRE(nodeStatus.nodeRooms.at(0).playerNames == std::vector<std::string>({"alice", "bob"}));
    REQUIRE(nodeStatus.token == getSequenceBytes(64, 32));

    // a node without rooms, without CURVE and without a ticket key
    ArenaMessages::NodeStatus quiet = getNodeStatus();
    quiet.nodeRooms.clear();
    quiet.serverKey.clear();
    quiet.token.clear();
    const ArenaMessages::NodeReport quietReport(quiet);
    REQUIRE(quietReport.getValid());
    const ArenaMessages::NodeReport quietReceived(quietReport.getBytes().data(),
                                                  quietReport.getBytes().size());
    REQUIRE(quietReceived.getValid());
    REQUIRE(quietReceived.getNodeStatus().nodeRooms.empty());
    REQUIRE(quietReceived.getNodeStatus().serverKey.empty());
    REQUIRE(quietReceived.getNodeStatus().token.empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Node report endpoints are an array of exactly three strings",
                 "[ArenaMessages][testNodeReportEndpoints]")
{
    // decode the bytes of a node report to its status
    const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> readStatus =
        [](const std::vector<uint8_t> &bytes) {
            return ArenaMessages::NodeReport(bytes.data(), bytes.size()).getMessageStatusType();
        };

    // two, four and zero endpoints, and endpoints that are no strings
    const std::vector<uint8_t> first = getStringBytes(commandEndpoint);
    const std::vector<uint8_t> second = getStringBytes(snapshotEndpoint);
    const std::vector<uint8_t> third = getStringBytes(spectatorEndpoint);
    const std::vector<std::vector<std::vector<uint8_t>>> wrong = {{first, second},
                                                                  {first, second, third, third},
                                                                  {},
                                                                  {first, second, getUintBytes(5)},
                                                                  {first,
                                                                   getBinaryBytes({1}),
                                                                   third}};
    std::for_each(wrong.cbegin(),
                  wrong.cend(),
                  [this, &readStatus](const std::vector<std::vector<uint8_t>> &endpoints) {
                      std::vector<Field> fields = getNodeReportFields();
                      fields[1].second = getArrayBytes(endpoints);
                      REQUIRE(readStatus(getMapBytes(fields))
                              == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
                  });

    // endpoints as a map or as one string
    std::vector<Field> fields = getNodeReportFields();
    fields[1].second = getStringBytes(commandEndpoint);
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields[1].second = getMapBytes({{"command", first}});
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Node report with a malformed body is refused",
                 "[ArenaMessages][testNodeReportMalformed]")
{
    // decode the bytes of a node report to its status
    const std::function<Definitions::MessageStatusType(const std::vector<uint8_t> &)> readStatus =
        [](const std::vector<uint8_t> &bytes) {
            return ArenaMessages::NodeReport(bytes.data(), bytes.size()).getMessageStatusType();
        };
    checkMapRules(getNodeReportFields(), readStatus);
    checkTruncationAndTrailing(ArenaMessages::NodeReport(getNodeStatus()).getBytes(), readStatus);

    // numbers above 32 bits
    static const std::vector<size_t> numberIndexes = {0, 3, 4, 5};
    std::for_each(numberIndexes.cbegin(),
                  numberIndexes.cend(),
                  [this, &readStatus](const size_t index) {
                      std::vector<Field> numberFields = getNodeReportFields();
                      numberFields[index].second = getUintBytes(getAbove32Bits());
                      CAPTURE(numberFields.at(index).first);
                      REQUIRE(readStatus(getMapBytes(numberFields))
                              == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
                  });

    // a key that is not a Z85 text
    std::vector<Field> fields = getNodeReportFields();
    fields[2].second = getStringBytes("tooshort");
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a room of one field, a room id above 32 bits, a name that is no name, a name list that is no array
    const auto getRooms = [](const std::vector<uint8_t> &room) { return getArrayBytes({room}); };
    fields = getNodeReportFields();
    fields[6].second = getRooms(getArrayBytes({getUintBytes(1)}));
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields[6].second = getRooms(getArrayBytes(
        {getUintBytes(getAbove32Bits()), getArrayBytes(std::vector<std::vector<uint8_t>>())}));
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields[6].second = getRooms(
        getArrayBytes({getUintBytes(1), getArrayBytes({getStringBytes("a b")})}));
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields[6].second = getRooms(
        getArrayBytes({getUintBytes(1), getArrayBytes({getStringBytes(std::string(17, 'a'))})}));
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields[6].second = getRooms(getArrayBytes({getUintBytes(1), getStringBytes("alice")}));
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    fields[6].second = getRooms(getArrayBytes({getUintBytes(1), getArrayBytes({getUintBytes(1)})}));
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a valid room with no players
    fields[6].second = getRooms(
        getArrayBytes({getUintBytes(1), getArrayBytes(std::vector<std::vector<uint8_t>>())}));
    REQUIRE(readStatus(getMapBytes(fields)) == Definitions::MessageStatusType::DECODED);
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Node report that would not read back is not built",
                 "[ArenaMessages][testNodeReportInvalid]")
{
    // a name that is no name, a key that is no key, too many rooms and too many players
    ArenaMessages::NodeStatus nodeStatus = getNodeStatus();
    nodeStatus.nodeRooms[0].playerNames.push_back("bad name");
    const ArenaMessages::NodeReport badName(nodeStatus);
    REQUIRE_FALSE(badName.getValid());
    REQUIRE(badName.getMessageStatusType() == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(badName.getBytes().empty());
    REQUIRE(badName.getNodeStatus().nodeId == static_cast<uint32_t>(0));
    nodeStatus = getNodeStatus();
    nodeStatus.serverKey = "key";
    REQUIRE_FALSE(ArenaMessages::NodeReport(nodeStatus).getValid());
    nodeStatus = getNodeStatus();
    nodeStatus.nodeRooms.assign(ArenaSettings::MAXIMUM_ROOM_COUNT + 1, nodeStatus.nodeRooms.at(0));
    REQUIRE_FALSE(ArenaMessages::NodeReport(nodeStatus).getValid());
    nodeStatus = getNodeStatus();
    nodeStatus.nodeRooms[0].playerNames.assign(ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM + 1, "p");
    REQUIRE_FALSE(ArenaMessages::NodeReport(nodeStatus).getValid());

    // an endpoint above the maximum string size is a limit of the build
    nodeStatus = getNodeStatus();
    nodeStatus.commandEndpoint = std::string(Settings::MaximumStringSize + 1, 'e');
    const ArenaMessages::NodeReport longEndpoint(nodeStatus);
    REQUIRE_FALSE(longEndpoint.getValid());
    REQUIRE(longEndpoint.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(longEndpoint.getBytes().empty());
    REQUIRE(longEndpoint.getNodeStatus().commandEndpoint.empty());
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Node report of a full node is built when the limits of the build allow it",
                 "[ArenaMessages][testNodeReportLimit]")
{
    // 32 rooms of 8 players each
    ArenaMessages::NodeStatus nodeStatus = getNodeStatus();
    nodeStatus.nodeRooms.clear();
    for (size_t index = 0; index < ArenaSettings::MAXIMUM_ROOM_COUNT; ++index) {
        ArenaMessages::NodeRoom nodeRoom;
        nodeRoom.roomId = static_cast<uint32_t>(index + 1);
        for (size_t player = 0; player < ArenaSettings::ROOM_PLAYER_COUNT; ++player) {
            nodeRoom.playerNames.push_back("player" + std::to_string(player));
        }
        nodeStatus.nodeRooms.push_back(nodeRoom);
    }
    const ArenaMessages::NodeReport nodeReport(nodeStatus);

    // the default build carries it, the small build refuses it as a whole (sizes are upper bounds)
    ArenaMessages::NodeStatus emptyStatus = getNodeStatus();
    emptyStatus.nodeRooms.clear();
    const ArenaMessages::NodeReport emptyReport(emptyStatus);
    REQUIRE(emptyReport.getValid());
    static constexpr size_t roomSize = 1 + 5 + 1
                                       + ArenaSettings::ROOM_PLAYER_COUNT
                                             * (1 + 7); // array, id, array, names of 7 bytes
    const size_t reportSize = emptyReport.getBytes().size() + 2
                              + ArenaSettings::MAXIMUM_ROOM_COUNT * roomSize; // wider room array
    if (Settings::MaximumArraySize >= ArenaSettings::MAXIMUM_ROOM_COUNT
        && Settings::MaximumMessageSize >= reportSize) {
        REQUIRE(nodeReport.getValid());
        const ArenaMessages::NodeReport received(nodeReport.getBytes().data(),
                                                 nodeReport.getBytes().size());
        REQUIRE(received.getValid());
        REQUIRE(received.getNodeStatus().nodeRooms.size() == ArenaSettings::MAXIMUM_ROOM_COUNT);
        REQUIRE(received.getNodeStatus().nodeRooms.at(31).playerNames.size()
                == ArenaSettings::ROOM_PLAYER_COUNT);
    } else {
        // the small build refuses the report as a whole and keeps nothing
        REQUIRE_FALSE(nodeReport.getValid());
        REQUIRE(nodeReport.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
        REQUIRE(nodeReport.getBytes().empty());
        REQUIRE(nodeReport.getNodeStatus().nodeRooms.empty());
    }
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Message that reads fewer or other bytes than it was given never reads past them",
                 "[ArenaMessages][testReadersWithoutBytes]")
{
    // no bytes at all and a pointer without bytes
    REQUIRE_FALSE(ArenaMessages::JoinRequest(nullptr, 0).getValid());
    REQUIRE_FALSE(ArenaMessages::JoinResponse(nullptr, 0).getValid());
    REQUIRE_FALSE(ArenaMessages::InputMessage(nullptr, 0).getValid());
    REQUIRE_FALSE(ArenaMessages::KeyframeMessage(nullptr, 0).getValid());
    REQUIRE_FALSE(ArenaMessages::DeltaMessage(nullptr, 0).getValid());
    REQUIRE_FALSE(ArenaMessages::NackMessage(nullptr, 0).getValid());
    REQUIRE_FALSE(ArenaMessages::KickMessage(nullptr, 0).getValid());
    REQUIRE_FALSE(ArenaMessages::LeaveMessage(nullptr, 0).getValid());
    REQUIRE_FALSE(ArenaMessages::RosterMessage(nullptr, 0).getValid());
    REQUIRE_FALSE(ArenaMessages::MatchRequest(nullptr, 0).getValid());
    REQUIRE_FALSE(ArenaMessages::MatchResponse(nullptr, 0).getValid());
    REQUIRE_FALSE(ArenaMessages::NodeReport(nullptr, 0).getValid());

    // every message refuses the bytes of every other message
    const std::vector<std::pair<std::string, std::vector<uint8_t>>> goldens
        = {{"join_request", readGoldenFile("join_request")},
           {"join_response", readGoldenFile("join_response")},
           {"input", readGoldenFile("input")},
           {"room_keyframe", readGoldenFile("room_keyframe")},
           {"room_delta", readGoldenFile("room_delta")},
           {"nack", readGoldenFile("nack")},
           {"kick", readGoldenFile("kick")},
           {"leave", readGoldenFile("leave")},
           {"roster", readGoldenFile("roster")},
           {"match_request", readGoldenFile("match_request")},
           {"match_response", readGoldenFile("match_response")},
           {"node_report", readGoldenFile("node_report")}};
    const std::vector<std::function<bool(const std::vector<uint8_t> &)>> decoders
        = {[](const std::vector<uint8_t> &b) {
               return ArenaMessages::JoinRequest(b.data(), b.size()).getValid();
           },
           [](const std::vector<uint8_t> &b) {
               return ArenaMessages::JoinResponse(b.data(), b.size()).getValid();
           },
           [](const std::vector<uint8_t> &b) {
               return ArenaMessages::InputMessage(b.data(), b.size()).getValid();
           },
           [](const std::vector<uint8_t> &b) {
               return ArenaMessages::KeyframeMessage(b.data(), b.size()).getValid();
           },
           [](const std::vector<uint8_t> &b) {
               return ArenaMessages::DeltaMessage(b.data(), b.size()).getValid();
           },
           [](const std::vector<uint8_t> &b) {
               return ArenaMessages::NackMessage(b.data(), b.size()).getValid();
           },
           [](const std::vector<uint8_t> &b) {
               return ArenaMessages::KickMessage(b.data(), b.size()).getValid();
           },
           [](const std::vector<uint8_t> &b) {
               return ArenaMessages::LeaveMessage(b.data(), b.size()).getValid();
           },
           [](const std::vector<uint8_t> &b) {
               return ArenaMessages::RosterMessage(b.data(), b.size()).getValid();
           },
           [](const std::vector<uint8_t> &b) {
               return ArenaMessages::MatchRequest(b.data(), b.size()).getValid();
           },
           [](const std::vector<uint8_t> &b) {
               return ArenaMessages::MatchResponse(b.data(), b.size()).getValid();
           },
           [](const std::vector<uint8_t> &b) {
               return ArenaMessages::NodeReport(b.data(), b.size()).getValid();
           }};
    REQUIRE(goldens.size() == decoders.size());
    for (size_t message = 0; message < goldens.size(); ++message) {
        CAPTURE(goldens.at(message).first);
        REQUIRE_FALSE(goldens.at(message).second.empty());
        for (size_t decoder = 0; decoder < decoders.size(); ++decoder) {
            CAPTURE(decoder);
            REQUIRE(decoders.at(decoder)(goldens.at(message).second) == (message == decoder));
        }
    }
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Message body travels in an envelope of its message type",
                 "[ArenaMessages][testEnvelope]")
{
    // an input of the hot path in the envelope of its type
    const ArenaMessages::InputMessage inputMessage(8, 1202, ArenaDefinitions::INPUT_RIGHT);
    const Envelope::Envelope envelope(ArenaDefinitions::fromArenaMessageType(
                                          ArenaDefinitions::ArenaMessageType::INPUT),
                                      8,
                                      0ms,
                                      inputMessage.getBytes());
    REQUIRE(envelope.getValid());
    const Envelope::Envelope received(envelope.getBytes().data(), envelope.getBytes().size());
    REQUIRE(received.getValid());
    REQUIRE(ArenaDefinitions::toArenaMessageType(received.getMessageType())
            == ArenaDefinitions::ArenaMessageType::INPUT);
    const ArenaMessages::InputMessage body(received.getBody().data(), received.getBody().size());
    REQUIRE(body.getValid());
    REQUIRE(body.getSequence() == static_cast<uint64_t>(8));
    REQUIRE(body.getInputFlags() == ArenaDefinitions::INPUT_RIGHT);

    // the sizes that the lecture shows: the input in an envelope
    WARN("INPUT body " << inputMessage.getBytes().size() << " bytes, in the envelope "
                       << envelope.getBytes().size() << " bytes");
}

TEST_CASE_METHOD(
    TestArenaMessages,
    "Sizes of keyframes and deltas of 8, 32 and 64 players are the budget of the lecture",
    "[ArenaMessages][testBudgetSeries]")
{
    // a keyframe of the players and the pickups, and a delta in which every player moved and turned
    static const std::vector<size_t> playerCounts = {8, 32, 64};
    std::for_each(playerCounts.cbegin(), playerCounts.cend(), [](const size_t playerCount) {
        CAPTURE(playerCount);
        const std::vector<ArenaMessages::EntityState> states = getBudgetStates(playerCount);
        const ArenaMessages::KeyframeMessage keyframe(1200, 1198, states);
        std::vector<ArenaMessages::EntityChange> changes;
        for (size_t index = 0; index < playerCount; ++index) {
            changes.push_back(getEntityChange(static_cast<uint16_t>(index + 1),
                                              ArenaDefinitions::CHANGE_POSITION
                                                  | ArenaDefinitions::CHANGE_FACING));
        }
        const ArenaMessages::DeltaMessage delta(1201, 1200, 1199, changes);

        // the block is ten bytes per entity, the delta eight bytes per moved player, the rest is the header
        const size_t blockSize = states.size() * ArenaDefinitions::ENTITY_BLOCK_SIZE;
        static constexpr size_t movedSize = 4 + 1; // two coordinates and the facing
        const size_t changeSize = changes.size()
                                  * (ArenaDefinitions::ENTITY_CHANGE_HEADER_SIZE + movedSize);
        const bool keyframeAllowed = blockSize <= Settings::MaximumBinarySize;
        const bool deltaAllowed = changeSize <= Settings::MaximumBinarySize;
        REQUIRE(keyframe.getValid() == keyframeAllowed);
        REQUIRE(delta.getValid() == deltaAllowed);

        // the header: array 1, tick 3, acknowledged 3, binary header 2 or 3
        if (keyframeAllowed) {
            const size_t binaryHeader = blockSize <= 255 ? 2 : 3;
            REQUIRE(keyframe.getBytes().size() == 1 + 3 + 3 + binaryHeader + blockSize);
        }
        if (deltaAllowed) {
            const size_t binaryHeader = changeSize <= 255 ? 2 : 3;
            REQUIRE(delta.getBytes().size() == 1 + 3 + 3 + 3 + binaryHeader + changeSize);
        }

        // the budget of one client in one second: one keyframe and the deltas of the other ticks
        const size_t ticksPerSecond = static_cast<size_t>(
            1000 / ArenaSettings::TICK_PERIOD_MSEC.count());
        const size_t deltaTicks = ticksPerSecond
                                  - ticksPerSecond / ArenaSettings::KEYFRAME_INTERVAL_TICKS;
        const size_t bytesPerSecond = keyframe.getBytes().size()
                                          * (ticksPerSecond / ArenaSettings::KEYFRAME_INTERVAL_TICKS)
                                      + delta.getBytes().size() * deltaTicks;
        WARN("players " << playerCount << ": keyframe " << keyframe.getBytes().size()
                        << " bytes, delta " << delta.getBytes().size()
                        << " bytes, one client gets about " << bytesPerSecond
                        << " bytes per second, the room sends " << bytesPerSecond * playerCount
                        << " bytes per second to its players");
    });
}

TEST_CASE_METHOD(TestArenaMessages,
                 "Every message that the build refuses leaves no bytes and no fields",
                 "[ArenaMessages][testRefusedMessagesAreEmpty]")
{
    // a message that is not valid has its fields dropped, so no caller uses half a message
    ArenaMessages::JoinResult joinResult = getJoinResult();
    joinResult.snapshotEndpoint = std::string(Settings::MaximumStringSize + 1, 'x');
    const ArenaMessages::JoinResponse response(joinResult);
    REQUIRE_FALSE(response.getValid());
    REQUIRE(response.getMessageStatusType() == Definitions::MessageStatusType::LIMIT_EXCEEDED);
    REQUIRE(response.getBytes().empty());
    REQUIRE(response.getJoinResult().roomId == static_cast<uint32_t>(0));
    REQUIRE(response.getJoinResult().snapshotEndpoint.empty());
    REQUIRE(response.getJoinResult().arenaStatusType == ArenaDefinitions::ArenaStatusType::UNKNOWN);

    // the same for a kick
    const ArenaMessages::KickMessage kick(ArenaDefinitions::KickReasonType::BANNED,
                                          std::string(Settings::MaximumStringSize + 1, 'x'));
    REQUIRE_FALSE(kick.getValid());
    REQUIRE(kick.getBytes().empty());
    REQUIRE(kick.getText().empty());
    REQUIRE(kick.getKickReasonType() == ArenaDefinitions::KickReasonType::UNKNOWN);
}
