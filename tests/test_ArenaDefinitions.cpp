#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../core/include/Definitions.h"

using namespace netcom;
using namespace std::chrono_literals;

class TestArenaDefinitions
{
public:
    /*
     * Arena definitions test fixture.
     */
    TestArenaDefinitions() = default;
    ~TestArenaDefinitions() = default;

    // delete copy and move operators
    TestArenaDefinitions(const TestArenaDefinitions &other) = delete;
    TestArenaDefinitions &operator=(const TestArenaDefinitions &other) = delete;
    TestArenaDefinitions(TestArenaDefinitions &&other) noexcept = delete;
    TestArenaDefinitions &operator=(TestArenaDefinitions &&other) noexcept = delete;
};

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Arena message type can be converted to integer",
                 "[ArenaDefinitions][fromArenaMessageType]")
{
    REQUIRE(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::UNKNOWN)
            == 0);
    REQUIRE(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST)
            == 0x401);
    REQUIRE(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::JOIN_RESPONSE)
            == 0x402);
    REQUIRE(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::INPUT)
            == 0x403);
    REQUIRE(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME)
            == 0x404);
    REQUIRE(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::ROOM_DELTA)
            == 0x405);
    REQUIRE(
        ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME)
        == 0x406);
    REQUIRE(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::PLAYER_DELTA)
            == 0x407);
    REQUIRE(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::NACK)
            == 0x408);
    REQUIRE(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::KICK)
            == 0x409);
    REQUIRE(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::LEAVE)
            == 0x40A);
    REQUIRE(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::ROSTER)
            == 0x40B);
    REQUIRE(ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::SPECTATOR_KEYFRAME)
            == 0x40C);
    REQUIRE(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::MATCH_REQUEST)
            == 0x410);
    REQUIRE(
        ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::MATCH_RESPONSE)
        == 0x411);
    REQUIRE(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::NODE_REPORT)
            == 0x412);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Arena message type can be converted from integer",
                 "[ArenaDefinitions][toArenaMessageType]")
{
    REQUIRE(ArenaDefinitions::toArenaMessageType(0) == ArenaDefinitions::ArenaMessageType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x401)
            == ArenaDefinitions::ArenaMessageType::JOIN_REQUEST);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x402)
            == ArenaDefinitions::ArenaMessageType::JOIN_RESPONSE);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x403)
            == ArenaDefinitions::ArenaMessageType::INPUT);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x404)
            == ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x405)
            == ArenaDefinitions::ArenaMessageType::ROOM_DELTA);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x406)
            == ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x407)
            == ArenaDefinitions::ArenaMessageType::PLAYER_DELTA);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x408) == ArenaDefinitions::ArenaMessageType::NACK);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x409) == ArenaDefinitions::ArenaMessageType::KICK);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x40A)
            == ArenaDefinitions::ArenaMessageType::LEAVE);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x40B)
            == ArenaDefinitions::ArenaMessageType::ROSTER);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x40C)
            == ArenaDefinitions::ArenaMessageType::SPECTATOR_KEYFRAME);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x410)
            == ArenaDefinitions::ArenaMessageType::MATCH_REQUEST);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x411)
            == ArenaDefinitions::ArenaMessageType::MATCH_RESPONSE);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x412)
            == ArenaDefinitions::ArenaMessageType::NODE_REPORT);

    // check the values that no member has
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x413)
            == ArenaDefinitions::ArenaMessageType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x3)
            == ArenaDefinitions::ArenaMessageType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0x400)
            == ArenaDefinitions::ArenaMessageType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toArenaMessageType(0xFFFF)
            == ArenaDefinitions::ArenaMessageType::UNKNOWN);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Arena message type survives the integer",
                 "[ArenaDefinitions][roundArenaMessageType]")
{
    // convert every integer up to the last member and past it
    for (uint32_t value = 0; value <= 0x416; ++value) {
        CAPTURE(value);
        const ArenaDefinitions::ArenaMessageType converted = ArenaDefinitions::toArenaMessageType(
            static_cast<uint16_t>(value));
        if (ArenaDefinitions::fromArenaMessageType(converted) != 0) {
            REQUIRE(static_cast<uint32_t>(ArenaDefinitions::fromArenaMessageType(converted))
                    == value);
        }
    }
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Arena message type can be converted to text",
                 "[ArenaDefinitions][getArenaMessageTypeText]")
{
    REQUIRE(
        ArenaDefinitions::getArenaMessageTypeText(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST)
        == "JOIN_REQUEST");
    REQUIRE(
        ArenaDefinitions::getArenaMessageTypeText(ArenaDefinitions::ArenaMessageType::JOIN_RESPONSE)
        == "JOIN_RESPONSE");
    REQUIRE(ArenaDefinitions::getArenaMessageTypeText(ArenaDefinitions::ArenaMessageType::INPUT)
            == "INPUT");
    REQUIRE(
        ArenaDefinitions::getArenaMessageTypeText(ArenaDefinitions::ArenaMessageType::ROOM_KEYFRAME)
        == "ROOM_KEYFRAME");
    REQUIRE(ArenaDefinitions::getArenaMessageTypeText(ArenaDefinitions::ArenaMessageType::ROOM_DELTA)
            == "ROOM_DELTA");
    REQUIRE(ArenaDefinitions::getArenaMessageTypeText(
                ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME)
            == "PLAYER_KEYFRAME");
    REQUIRE(
        ArenaDefinitions::getArenaMessageTypeText(ArenaDefinitions::ArenaMessageType::PLAYER_DELTA)
        == "PLAYER_DELTA");
    REQUIRE(ArenaDefinitions::getArenaMessageTypeText(ArenaDefinitions::ArenaMessageType::NACK)
            == "NACK");
    REQUIRE(ArenaDefinitions::getArenaMessageTypeText(ArenaDefinitions::ArenaMessageType::KICK)
            == "KICK");
    REQUIRE(ArenaDefinitions::getArenaMessageTypeText(ArenaDefinitions::ArenaMessageType::LEAVE)
            == "LEAVE");
    REQUIRE(ArenaDefinitions::getArenaMessageTypeText(ArenaDefinitions::ArenaMessageType::ROSTER)
            == "ROSTER");
    REQUIRE(ArenaDefinitions::getArenaMessageTypeText(
                ArenaDefinitions::ArenaMessageType::SPECTATOR_KEYFRAME)
            == "SPECTATOR_KEYFRAME");
    REQUIRE(
        ArenaDefinitions::getArenaMessageTypeText(ArenaDefinitions::ArenaMessageType::MATCH_REQUEST)
        == "MATCH_REQUEST");
    REQUIRE(ArenaDefinitions::getArenaMessageTypeText(
                ArenaDefinitions::ArenaMessageType::MATCH_RESPONSE)
            == "MATCH_RESPONSE");
    REQUIRE(
        ArenaDefinitions::getArenaMessageTypeText(ArenaDefinitions::ArenaMessageType::NODE_REPORT)
        == "NODE_REPORT");
    REQUIRE(ArenaDefinitions::getArenaMessageTypeText(ArenaDefinitions::ArenaMessageType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(ArenaDefinitions::getArenaMessageTypeText(
                static_cast<ArenaDefinitions::ArenaMessageType>(0xFFFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Entity kind type can be converted to integer",
                 "[ArenaDefinitions][fromEntityKindType]")
{
    REQUIRE(ArenaDefinitions::fromEntityKindType(ArenaDefinitions::EntityKindType::UNKNOWN) == 0);
    REQUIRE(ArenaDefinitions::fromEntityKindType(ArenaDefinitions::EntityKindType::PLAYER) == 1);
    REQUIRE(ArenaDefinitions::fromEntityKindType(ArenaDefinitions::EntityKindType::PROJECTILE) == 2);
    REQUIRE(ArenaDefinitions::fromEntityKindType(ArenaDefinitions::EntityKindType::PICKUP) == 3);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Entity kind type can be converted from integer",
                 "[ArenaDefinitions][toEntityKindType]")
{
    REQUIRE(ArenaDefinitions::toEntityKindType(0) == ArenaDefinitions::EntityKindType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toEntityKindType(1) == ArenaDefinitions::EntityKindType::PLAYER);
    REQUIRE(ArenaDefinitions::toEntityKindType(2) == ArenaDefinitions::EntityKindType::PROJECTILE);
    REQUIRE(ArenaDefinitions::toEntityKindType(3) == ArenaDefinitions::EntityKindType::PICKUP);

    // check the values that no member has
    REQUIRE(ArenaDefinitions::toEntityKindType(0x4) == ArenaDefinitions::EntityKindType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toEntityKindType(0x13) == ArenaDefinitions::EntityKindType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toEntityKindType(0x7F) == ArenaDefinitions::EntityKindType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toEntityKindType(0xFF) == ArenaDefinitions::EntityKindType::UNKNOWN);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Entity kind type survives the integer",
                 "[ArenaDefinitions][roundEntityKindType]")
{
    // convert every integer up to the last member and past it
    for (uint32_t value = 0; value <= 0x7; ++value) {
        CAPTURE(value);
        const ArenaDefinitions::EntityKindType converted = ArenaDefinitions::toEntityKindType(
            static_cast<uint8_t>(value));
        if (ArenaDefinitions::fromEntityKindType(converted) != 0) {
            REQUIRE(static_cast<uint32_t>(ArenaDefinitions::fromEntityKindType(converted)) == value);
        }
    }
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Entity kind type can be converted to text",
                 "[ArenaDefinitions][getEntityKindTypeText]")
{
    REQUIRE(ArenaDefinitions::getEntityKindTypeText(ArenaDefinitions::EntityKindType::PLAYER)
            == "PLAYER");
    REQUIRE(ArenaDefinitions::getEntityKindTypeText(ArenaDefinitions::EntityKindType::PROJECTILE)
            == "PROJECTILE");
    REQUIRE(ArenaDefinitions::getEntityKindTypeText(ArenaDefinitions::EntityKindType::PICKUP)
            == "PICKUP");
    REQUIRE(ArenaDefinitions::getEntityKindTypeText(ArenaDefinitions::EntityKindType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(
        ArenaDefinitions::getEntityKindTypeText(static_cast<ArenaDefinitions::EntityKindType>(0xFF))
        == "UNKNOWN");
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Direction type can be converted to integer",
                 "[ArenaDefinitions][fromDirectionType]")
{
    REQUIRE(ArenaDefinitions::fromDirectionType(ArenaDefinitions::DirectionType::UNKNOWN) == 0);
    REQUIRE(ArenaDefinitions::fromDirectionType(ArenaDefinitions::DirectionType::NORTH) == 1);
    REQUIRE(ArenaDefinitions::fromDirectionType(ArenaDefinitions::DirectionType::NORTH_EAST) == 2);
    REQUIRE(ArenaDefinitions::fromDirectionType(ArenaDefinitions::DirectionType::EAST) == 3);
    REQUIRE(ArenaDefinitions::fromDirectionType(ArenaDefinitions::DirectionType::SOUTH_EAST) == 4);
    REQUIRE(ArenaDefinitions::fromDirectionType(ArenaDefinitions::DirectionType::SOUTH) == 5);
    REQUIRE(ArenaDefinitions::fromDirectionType(ArenaDefinitions::DirectionType::SOUTH_WEST) == 6);
    REQUIRE(ArenaDefinitions::fromDirectionType(ArenaDefinitions::DirectionType::WEST) == 7);
    REQUIRE(ArenaDefinitions::fromDirectionType(ArenaDefinitions::DirectionType::NORTH_WEST) == 8);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Direction type can be converted from integer",
                 "[ArenaDefinitions][toDirectionType]")
{
    REQUIRE(ArenaDefinitions::toDirectionType(0) == ArenaDefinitions::DirectionType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toDirectionType(1) == ArenaDefinitions::DirectionType::NORTH);
    REQUIRE(ArenaDefinitions::toDirectionType(2) == ArenaDefinitions::DirectionType::NORTH_EAST);
    REQUIRE(ArenaDefinitions::toDirectionType(3) == ArenaDefinitions::DirectionType::EAST);
    REQUIRE(ArenaDefinitions::toDirectionType(4) == ArenaDefinitions::DirectionType::SOUTH_EAST);
    REQUIRE(ArenaDefinitions::toDirectionType(5) == ArenaDefinitions::DirectionType::SOUTH);
    REQUIRE(ArenaDefinitions::toDirectionType(6) == ArenaDefinitions::DirectionType::SOUTH_WEST);
    REQUIRE(ArenaDefinitions::toDirectionType(7) == ArenaDefinitions::DirectionType::WEST);
    REQUIRE(ArenaDefinitions::toDirectionType(8) == ArenaDefinitions::DirectionType::NORTH_WEST);

    // check the values that no member has
    REQUIRE(ArenaDefinitions::toDirectionType(0x9) == ArenaDefinitions::DirectionType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toDirectionType(0x18) == ArenaDefinitions::DirectionType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toDirectionType(0x7F) == ArenaDefinitions::DirectionType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toDirectionType(0xFF) == ArenaDefinitions::DirectionType::UNKNOWN);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Direction type survives the integer",
                 "[ArenaDefinitions][roundDirectionType]")
{
    // convert every integer up to the last member and past it
    for (uint32_t value = 0; value <= 0xC; ++value) {
        CAPTURE(value);
        const ArenaDefinitions::DirectionType converted = ArenaDefinitions::toDirectionType(
            static_cast<uint8_t>(value));
        if (ArenaDefinitions::fromDirectionType(converted) != 0) {
            REQUIRE(static_cast<uint32_t>(ArenaDefinitions::fromDirectionType(converted)) == value);
        }
    }
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Direction type can be converted to text",
                 "[ArenaDefinitions][getDirectionTypeText]")
{
    REQUIRE(ArenaDefinitions::getDirectionTypeText(ArenaDefinitions::DirectionType::NORTH)
            == "NORTH");
    REQUIRE(ArenaDefinitions::getDirectionTypeText(ArenaDefinitions::DirectionType::NORTH_EAST)
            == "NORTH_EAST");
    REQUIRE(ArenaDefinitions::getDirectionTypeText(ArenaDefinitions::DirectionType::EAST) == "EAST");
    REQUIRE(ArenaDefinitions::getDirectionTypeText(ArenaDefinitions::DirectionType::SOUTH_EAST)
            == "SOUTH_EAST");
    REQUIRE(ArenaDefinitions::getDirectionTypeText(ArenaDefinitions::DirectionType::SOUTH)
            == "SOUTH");
    REQUIRE(ArenaDefinitions::getDirectionTypeText(ArenaDefinitions::DirectionType::SOUTH_WEST)
            == "SOUTH_WEST");
    REQUIRE(ArenaDefinitions::getDirectionTypeText(ArenaDefinitions::DirectionType::WEST) == "WEST");
    REQUIRE(ArenaDefinitions::getDirectionTypeText(ArenaDefinitions::DirectionType::NORTH_WEST)
            == "NORTH_WEST");
    REQUIRE(ArenaDefinitions::getDirectionTypeText(ArenaDefinitions::DirectionType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(
        ArenaDefinitions::getDirectionTypeText(static_cast<ArenaDefinitions::DirectionType>(0xFF))
        == "UNKNOWN");
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Arena status type can be converted to integer",
                 "[ArenaDefinitions][fromArenaStatusType]")
{
    REQUIRE(ArenaDefinitions::fromArenaStatusType(ArenaDefinitions::ArenaStatusType::UNKNOWN) == 0);
    REQUIRE(ArenaDefinitions::fromArenaStatusType(ArenaDefinitions::ArenaStatusType::ACCEPTED) == 1);
    REQUIRE(ArenaDefinitions::fromArenaStatusType(ArenaDefinitions::ArenaStatusType::RESUMED) == 2);
    REQUIRE(ArenaDefinitions::fromArenaStatusType(ArenaDefinitions::ArenaStatusType::ROOM_FULL)
            == 3);
    REQUIRE(ArenaDefinitions::fromArenaStatusType(ArenaDefinitions::ArenaStatusType::NODE_FULL)
            == 4);
    REQUIRE(ArenaDefinitions::fromArenaStatusType(
                ArenaDefinitions::ArenaStatusType::UNSUPPORTED_VERSION)
            == 5);
    REQUIRE(ArenaDefinitions::fromArenaStatusType(ArenaDefinitions::ArenaStatusType::TICKET_REQUIRED)
            == 6);
    REQUIRE(ArenaDefinitions::fromArenaStatusType(ArenaDefinitions::ArenaStatusType::TICKET_INVALID)
            == 7);
    REQUIRE(ArenaDefinitions::fromArenaStatusType(ArenaDefinitions::ArenaStatusType::TICKET_EXPIRED)
            == 8);
    REQUIRE(ArenaDefinitions::fromArenaStatusType(ArenaDefinitions::ArenaStatusType::TICKET_REUSED)
            == 9);
    REQUIRE(ArenaDefinitions::fromArenaStatusType(ArenaDefinitions::ArenaStatusType::BANNED) == 0xA);
    REQUIRE(ArenaDefinitions::fromArenaStatusType(ArenaDefinitions::ArenaStatusType::NAME_INVALID)
            == 0xB);
    REQUIRE(ArenaDefinitions::fromArenaStatusType(ArenaDefinitions::ArenaStatusType::NO_NODE)
            == 0xC);
    REQUIRE(ArenaDefinitions::fromArenaStatusType(ArenaDefinitions::ArenaStatusType::RATE_LIMITED)
            == 0xD);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Arena status type can be converted from integer",
                 "[ArenaDefinitions][toArenaStatusType]")
{
    REQUIRE(ArenaDefinitions::toArenaStatusType(0) == ArenaDefinitions::ArenaStatusType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toArenaStatusType(1) == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(ArenaDefinitions::toArenaStatusType(2) == ArenaDefinitions::ArenaStatusType::RESUMED);
    REQUIRE(ArenaDefinitions::toArenaStatusType(3) == ArenaDefinitions::ArenaStatusType::ROOM_FULL);
    REQUIRE(ArenaDefinitions::toArenaStatusType(4) == ArenaDefinitions::ArenaStatusType::NODE_FULL);
    REQUIRE(ArenaDefinitions::toArenaStatusType(5)
            == ArenaDefinitions::ArenaStatusType::UNSUPPORTED_VERSION);
    REQUIRE(ArenaDefinitions::toArenaStatusType(6)
            == ArenaDefinitions::ArenaStatusType::TICKET_REQUIRED);
    REQUIRE(ArenaDefinitions::toArenaStatusType(7)
            == ArenaDefinitions::ArenaStatusType::TICKET_INVALID);
    REQUIRE(ArenaDefinitions::toArenaStatusType(8)
            == ArenaDefinitions::ArenaStatusType::TICKET_EXPIRED);
    REQUIRE(ArenaDefinitions::toArenaStatusType(9)
            == ArenaDefinitions::ArenaStatusType::TICKET_REUSED);
    REQUIRE(ArenaDefinitions::toArenaStatusType(0xA) == ArenaDefinitions::ArenaStatusType::BANNED);
    REQUIRE(ArenaDefinitions::toArenaStatusType(0xB)
            == ArenaDefinitions::ArenaStatusType::NAME_INVALID);
    REQUIRE(ArenaDefinitions::toArenaStatusType(0xC) == ArenaDefinitions::ArenaStatusType::NO_NODE);
    REQUIRE(ArenaDefinitions::toArenaStatusType(0xD)
            == ArenaDefinitions::ArenaStatusType::RATE_LIMITED);

    // check the values that no member has
    REQUIRE(ArenaDefinitions::toArenaStatusType(0xE) == ArenaDefinitions::ArenaStatusType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toArenaStatusType(0x1D) == ArenaDefinitions::ArenaStatusType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toArenaStatusType(0x7F) == ArenaDefinitions::ArenaStatusType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toArenaStatusType(0xFF) == ArenaDefinitions::ArenaStatusType::UNKNOWN);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Arena status type survives the integer",
                 "[ArenaDefinitions][roundArenaStatusType]")
{
    // convert every integer up to the last member and past it
    for (uint32_t value = 0; value <= 0x11; ++value) {
        CAPTURE(value);
        const ArenaDefinitions::ArenaStatusType converted = ArenaDefinitions::toArenaStatusType(
            static_cast<uint8_t>(value));
        if (ArenaDefinitions::fromArenaStatusType(converted) != 0) {
            REQUIRE(static_cast<uint32_t>(ArenaDefinitions::fromArenaStatusType(converted))
                    == value);
        }
    }
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Arena status type can be converted to text",
                 "[ArenaDefinitions][getArenaStatusTypeText]")
{
    REQUIRE(ArenaDefinitions::getArenaStatusTypeText(ArenaDefinitions::ArenaStatusType::ACCEPTED)
            == "ACCEPTED");
    REQUIRE(ArenaDefinitions::getArenaStatusTypeText(ArenaDefinitions::ArenaStatusType::RESUMED)
            == "RESUMED");
    REQUIRE(ArenaDefinitions::getArenaStatusTypeText(ArenaDefinitions::ArenaStatusType::ROOM_FULL)
            == "ROOM_FULL");
    REQUIRE(ArenaDefinitions::getArenaStatusTypeText(ArenaDefinitions::ArenaStatusType::NODE_FULL)
            == "NODE_FULL");
    REQUIRE(ArenaDefinitions::getArenaStatusTypeText(
                ArenaDefinitions::ArenaStatusType::UNSUPPORTED_VERSION)
            == "UNSUPPORTED_VERSION");
    REQUIRE(
        ArenaDefinitions::getArenaStatusTypeText(ArenaDefinitions::ArenaStatusType::TICKET_REQUIRED)
        == "TICKET_REQUIRED");
    REQUIRE(
        ArenaDefinitions::getArenaStatusTypeText(ArenaDefinitions::ArenaStatusType::TICKET_INVALID)
        == "TICKET_INVALID");
    REQUIRE(
        ArenaDefinitions::getArenaStatusTypeText(ArenaDefinitions::ArenaStatusType::TICKET_EXPIRED)
        == "TICKET_EXPIRED");
    REQUIRE(
        ArenaDefinitions::getArenaStatusTypeText(ArenaDefinitions::ArenaStatusType::TICKET_REUSED)
        == "TICKET_REUSED");
    REQUIRE(ArenaDefinitions::getArenaStatusTypeText(ArenaDefinitions::ArenaStatusType::BANNED)
            == "BANNED");
    REQUIRE(ArenaDefinitions::getArenaStatusTypeText(ArenaDefinitions::ArenaStatusType::NAME_INVALID)
            == "NAME_INVALID");
    REQUIRE(ArenaDefinitions::getArenaStatusTypeText(ArenaDefinitions::ArenaStatusType::NO_NODE)
            == "NO_NODE");
    REQUIRE(ArenaDefinitions::getArenaStatusTypeText(ArenaDefinitions::ArenaStatusType::RATE_LIMITED)
            == "RATE_LIMITED");
    REQUIRE(ArenaDefinitions::getArenaStatusTypeText(ArenaDefinitions::ArenaStatusType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(ArenaDefinitions::getArenaStatusTypeText(
                static_cast<ArenaDefinitions::ArenaStatusType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Kick reason type can be converted to integer",
                 "[ArenaDefinitions][fromKickReasonType]")
{
    REQUIRE(ArenaDefinitions::fromKickReasonType(ArenaDefinitions::KickReasonType::UNKNOWN) == 0);
    REQUIRE(ArenaDefinitions::fromKickReasonType(ArenaDefinitions::KickReasonType::CHEATING) == 1);
    REQUIRE(ArenaDefinitions::fromKickReasonType(ArenaDefinitions::KickReasonType::FLOODING) == 2);
    REQUIRE(ArenaDefinitions::fromKickReasonType(ArenaDefinitions::KickReasonType::BANNED) == 3);
    REQUIRE(ArenaDefinitions::fromKickReasonType(ArenaDefinitions::KickReasonType::ROOM_CLOSED)
            == 4);
    REQUIRE(ArenaDefinitions::fromKickReasonType(ArenaDefinitions::KickReasonType::EXPIRED) == 5);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Kick reason type can be converted from integer",
                 "[ArenaDefinitions][toKickReasonType]")
{
    REQUIRE(ArenaDefinitions::toKickReasonType(0) == ArenaDefinitions::KickReasonType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toKickReasonType(1) == ArenaDefinitions::KickReasonType::CHEATING);
    REQUIRE(ArenaDefinitions::toKickReasonType(2) == ArenaDefinitions::KickReasonType::FLOODING);
    REQUIRE(ArenaDefinitions::toKickReasonType(3) == ArenaDefinitions::KickReasonType::BANNED);
    REQUIRE(ArenaDefinitions::toKickReasonType(4) == ArenaDefinitions::KickReasonType::ROOM_CLOSED);
    REQUIRE(ArenaDefinitions::toKickReasonType(5) == ArenaDefinitions::KickReasonType::EXPIRED);

    // check the values that no member has
    REQUIRE(ArenaDefinitions::toKickReasonType(0x6) == ArenaDefinitions::KickReasonType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toKickReasonType(0x15) == ArenaDefinitions::KickReasonType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toKickReasonType(0x7F) == ArenaDefinitions::KickReasonType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toKickReasonType(0xFF) == ArenaDefinitions::KickReasonType::UNKNOWN);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Kick reason type survives the integer",
                 "[ArenaDefinitions][roundKickReasonType]")
{
    // convert every integer up to the last member and past it
    for (uint32_t value = 0; value <= 0x9; ++value) {
        CAPTURE(value);
        const ArenaDefinitions::KickReasonType converted = ArenaDefinitions::toKickReasonType(
            static_cast<uint8_t>(value));
        if (ArenaDefinitions::fromKickReasonType(converted) != 0) {
            REQUIRE(static_cast<uint32_t>(ArenaDefinitions::fromKickReasonType(converted)) == value);
        }
    }
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Kick reason type can be converted to text",
                 "[ArenaDefinitions][getKickReasonTypeText]")
{
    REQUIRE(ArenaDefinitions::getKickReasonTypeText(ArenaDefinitions::KickReasonType::CHEATING)
            == "CHEATING");
    REQUIRE(ArenaDefinitions::getKickReasonTypeText(ArenaDefinitions::KickReasonType::FLOODING)
            == "FLOODING");
    REQUIRE(ArenaDefinitions::getKickReasonTypeText(ArenaDefinitions::KickReasonType::BANNED)
            == "BANNED");
    REQUIRE(ArenaDefinitions::getKickReasonTypeText(ArenaDefinitions::KickReasonType::ROOM_CLOSED)
            == "ROOM_CLOSED");
    REQUIRE(ArenaDefinitions::getKickReasonTypeText(ArenaDefinitions::KickReasonType::EXPIRED)
            == "EXPIRED");
    REQUIRE(ArenaDefinitions::getKickReasonTypeText(ArenaDefinitions::KickReasonType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(
        ArenaDefinitions::getKickReasonTypeText(static_cast<ArenaDefinitions::KickReasonType>(0xFF))
        == "UNKNOWN");
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Channel type can be converted to integer",
                 "[ArenaDefinitions][fromChannelType]")
{
    REQUIRE(ArenaDefinitions::fromChannelType(ArenaDefinitions::ChannelType::UNKNOWN) == 0);
    REQUIRE(ArenaDefinitions::fromChannelType(ArenaDefinitions::ChannelType::ROOM) == 1);
    REQUIRE(ArenaDefinitions::fromChannelType(ArenaDefinitions::ChannelType::PLAYER) == 2);
    REQUIRE(ArenaDefinitions::fromChannelType(ArenaDefinitions::ChannelType::SPECTATOR) == 3);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Channel type can be converted from integer",
                 "[ArenaDefinitions][toChannelType]")
{
    REQUIRE(ArenaDefinitions::toChannelType(0) == ArenaDefinitions::ChannelType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toChannelType(1) == ArenaDefinitions::ChannelType::ROOM);
    REQUIRE(ArenaDefinitions::toChannelType(2) == ArenaDefinitions::ChannelType::PLAYER);
    REQUIRE(ArenaDefinitions::toChannelType(3) == ArenaDefinitions::ChannelType::SPECTATOR);

    // check the values that no member has
    REQUIRE(ArenaDefinitions::toChannelType(0x4) == ArenaDefinitions::ChannelType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toChannelType(0x13) == ArenaDefinitions::ChannelType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toChannelType(0x7F) == ArenaDefinitions::ChannelType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toChannelType(0xFF) == ArenaDefinitions::ChannelType::UNKNOWN);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Channel type survives the integer",
                 "[ArenaDefinitions][roundChannelType]")
{
    // convert every integer up to the last member and past it
    for (uint32_t value = 0; value <= 0x7; ++value) {
        CAPTURE(value);
        const ArenaDefinitions::ChannelType converted = ArenaDefinitions::toChannelType(
            static_cast<uint8_t>(value));
        if (ArenaDefinitions::fromChannelType(converted) != 0) {
            REQUIRE(static_cast<uint32_t>(ArenaDefinitions::fromChannelType(converted)) == value);
        }
    }
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Channel type can be converted to text",
                 "[ArenaDefinitions][getChannelTypeText]")
{
    REQUIRE(ArenaDefinitions::getChannelTypeText(ArenaDefinitions::ChannelType::ROOM) == "ROOM");
    REQUIRE(ArenaDefinitions::getChannelTypeText(ArenaDefinitions::ChannelType::PLAYER) == "PLAYER");
    REQUIRE(ArenaDefinitions::getChannelTypeText(ArenaDefinitions::ChannelType::SPECTATOR)
            == "SPECTATOR");
    REQUIRE(ArenaDefinitions::getChannelTypeText(ArenaDefinitions::ChannelType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(ArenaDefinitions::getChannelTypeText(static_cast<ArenaDefinitions::ChannelType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Input verdict type can be converted to text",
                 "[ArenaDefinitions][fromInputVerdictType]")
{
    REQUIRE(ArenaDefinitions::fromInputVerdictType(ArenaDefinitions::InputVerdictType::ACCEPTED)
            == "ACCEPTED");
    REQUIRE(ArenaDefinitions::fromInputVerdictType(ArenaDefinitions::InputVerdictType::MOVED_LATE)
            == "MOVED_LATE");
    REQUIRE(ArenaDefinitions::fromInputVerdictType(ArenaDefinitions::InputVerdictType::DUPLICATE)
            == "DUPLICATE");
    REQUIRE(ArenaDefinitions::fromInputVerdictType(ArenaDefinitions::InputVerdictType::TOO_EARLY)
            == "TOO_EARLY");
    REQUIRE(ArenaDefinitions::fromInputVerdictType(ArenaDefinitions::InputVerdictType::TOO_LATE)
            == "TOO_LATE");
    REQUIRE(ArenaDefinitions::fromInputVerdictType(ArenaDefinitions::InputVerdictType::OVER_RATE)
            == "OVER_RATE");
    REQUIRE(ArenaDefinitions::fromInputVerdictType(ArenaDefinitions::InputVerdictType::INVALID_FLAGS)
            == "INVALID_FLAGS");
    REQUIRE(ArenaDefinitions::fromInputVerdictType(ArenaDefinitions::InputVerdictType::QUEUE_FULL)
            == "QUEUE_FULL");
    REQUIRE(ArenaDefinitions::fromInputVerdictType(ArenaDefinitions::InputVerdictType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(ArenaDefinitions::fromInputVerdictType(
                static_cast<ArenaDefinitions::InputVerdictType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Input verdict type can be converted from text",
                 "[ArenaDefinitions][toInputVerdictType]")
{
    REQUIRE(ArenaDefinitions::toInputVerdictType("ACCEPTED")
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    REQUIRE(ArenaDefinitions::toInputVerdictType("MOVED_LATE")
            == ArenaDefinitions::InputVerdictType::MOVED_LATE);
    REQUIRE(ArenaDefinitions::toInputVerdictType("DUPLICATE")
            == ArenaDefinitions::InputVerdictType::DUPLICATE);
    REQUIRE(ArenaDefinitions::toInputVerdictType("TOO_EARLY")
            == ArenaDefinitions::InputVerdictType::TOO_EARLY);
    REQUIRE(ArenaDefinitions::toInputVerdictType("TOO_LATE")
            == ArenaDefinitions::InputVerdictType::TOO_LATE);
    REQUIRE(ArenaDefinitions::toInputVerdictType("OVER_RATE")
            == ArenaDefinitions::InputVerdictType::OVER_RATE);
    REQUIRE(ArenaDefinitions::toInputVerdictType("INVALID_FLAGS")
            == ArenaDefinitions::InputVerdictType::INVALID_FLAGS);
    REQUIRE(ArenaDefinitions::toInputVerdictType("QUEUE_FULL")
            == ArenaDefinitions::InputVerdictType::QUEUE_FULL);
    REQUIRE(ArenaDefinitions::toInputVerdictType("UNKNOWN")
            == ArenaDefinitions::InputVerdictType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toInputVerdictType("") == ArenaDefinitions::InputVerdictType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toInputVerdictType("accepted")
            == ArenaDefinitions::InputVerdictType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toInputVerdictType("ACCEPTED ")
            == ArenaDefinitions::InputVerdictType::UNKNOWN);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Input verdict type survives the text",
                 "[ArenaDefinitions][roundInputVerdictType]")
{
    // every value survives the text and back
    REQUIRE(ArenaDefinitions::toInputVerdictType(
                ArenaDefinitions::fromInputVerdictType(ArenaDefinitions::InputVerdictType::UNKNOWN))
            == ArenaDefinitions::InputVerdictType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toInputVerdictType(ArenaDefinitions::fromInputVerdictType(
                ArenaDefinitions::InputVerdictType::ACCEPTED))
            == ArenaDefinitions::InputVerdictType::ACCEPTED);
    REQUIRE(ArenaDefinitions::toInputVerdictType(ArenaDefinitions::fromInputVerdictType(
                ArenaDefinitions::InputVerdictType::MOVED_LATE))
            == ArenaDefinitions::InputVerdictType::MOVED_LATE);
    REQUIRE(ArenaDefinitions::toInputVerdictType(ArenaDefinitions::fromInputVerdictType(
                ArenaDefinitions::InputVerdictType::DUPLICATE))
            == ArenaDefinitions::InputVerdictType::DUPLICATE);
    REQUIRE(ArenaDefinitions::toInputVerdictType(ArenaDefinitions::fromInputVerdictType(
                ArenaDefinitions::InputVerdictType::TOO_EARLY))
            == ArenaDefinitions::InputVerdictType::TOO_EARLY);
    REQUIRE(ArenaDefinitions::toInputVerdictType(ArenaDefinitions::fromInputVerdictType(
                ArenaDefinitions::InputVerdictType::TOO_LATE))
            == ArenaDefinitions::InputVerdictType::TOO_LATE);
    REQUIRE(ArenaDefinitions::toInputVerdictType(ArenaDefinitions::fromInputVerdictType(
                ArenaDefinitions::InputVerdictType::OVER_RATE))
            == ArenaDefinitions::InputVerdictType::OVER_RATE);
    REQUIRE(ArenaDefinitions::toInputVerdictType(ArenaDefinitions::fromInputVerdictType(
                ArenaDefinitions::InputVerdictType::INVALID_FLAGS))
            == ArenaDefinitions::InputVerdictType::INVALID_FLAGS);
    REQUIRE(ArenaDefinitions::toInputVerdictType(ArenaDefinitions::fromInputVerdictType(
                ArenaDefinitions::InputVerdictType::QUEUE_FULL))
            == ArenaDefinitions::InputVerdictType::QUEUE_FULL);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Session state type can be converted to text",
                 "[ArenaDefinitions][fromSessionStateType]")
{
    REQUIRE(ArenaDefinitions::fromSessionStateType(ArenaDefinitions::SessionStateType::JOINING)
            == "JOINING");
    REQUIRE(ArenaDefinitions::fromSessionStateType(ArenaDefinitions::SessionStateType::PLAYING)
            == "PLAYING");
    REQUIRE(ArenaDefinitions::fromSessionStateType(ArenaDefinitions::SessionStateType::LOST)
            == "LOST");
    REQUIRE(ArenaDefinitions::fromSessionStateType(ArenaDefinitions::SessionStateType::REJOINED)
            == "REJOINED");
    REQUIRE(ArenaDefinitions::fromSessionStateType(ArenaDefinitions::SessionStateType::LEFT)
            == "LEFT");
    REQUIRE(ArenaDefinitions::fromSessionStateType(ArenaDefinitions::SessionStateType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(ArenaDefinitions::fromSessionStateType(
                static_cast<ArenaDefinitions::SessionStateType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Session state type can be converted from text",
                 "[ArenaDefinitions][toSessionStateType]")
{
    REQUIRE(ArenaDefinitions::toSessionStateType("JOINING")
            == ArenaDefinitions::SessionStateType::JOINING);
    REQUIRE(ArenaDefinitions::toSessionStateType("PLAYING")
            == ArenaDefinitions::SessionStateType::PLAYING);
    REQUIRE(ArenaDefinitions::toSessionStateType("LOST")
            == ArenaDefinitions::SessionStateType::LOST);
    REQUIRE(ArenaDefinitions::toSessionStateType("REJOINED")
            == ArenaDefinitions::SessionStateType::REJOINED);
    REQUIRE(ArenaDefinitions::toSessionStateType("LEFT")
            == ArenaDefinitions::SessionStateType::LEFT);
    REQUIRE(ArenaDefinitions::toSessionStateType("UNKNOWN")
            == ArenaDefinitions::SessionStateType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toSessionStateType("") == ArenaDefinitions::SessionStateType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toSessionStateType("joining")
            == ArenaDefinitions::SessionStateType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toSessionStateType("JOINING ")
            == ArenaDefinitions::SessionStateType::UNKNOWN);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Session state type survives the text",
                 "[ArenaDefinitions][roundSessionStateType]")
{
    // every value survives the text and back
    REQUIRE(ArenaDefinitions::toSessionStateType(
                ArenaDefinitions::fromSessionStateType(ArenaDefinitions::SessionStateType::UNKNOWN))
            == ArenaDefinitions::SessionStateType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toSessionStateType(
                ArenaDefinitions::fromSessionStateType(ArenaDefinitions::SessionStateType::JOINING))
            == ArenaDefinitions::SessionStateType::JOINING);
    REQUIRE(ArenaDefinitions::toSessionStateType(
                ArenaDefinitions::fromSessionStateType(ArenaDefinitions::SessionStateType::PLAYING))
            == ArenaDefinitions::SessionStateType::PLAYING);
    REQUIRE(ArenaDefinitions::toSessionStateType(
                ArenaDefinitions::fromSessionStateType(ArenaDefinitions::SessionStateType::LOST))
            == ArenaDefinitions::SessionStateType::LOST);
    REQUIRE(ArenaDefinitions::toSessionStateType(ArenaDefinitions::fromSessionStateType(
                ArenaDefinitions::SessionStateType::REJOINED))
            == ArenaDefinitions::SessionStateType::REJOINED);
    REQUIRE(ArenaDefinitions::toSessionStateType(
                ArenaDefinitions::fromSessionStateType(ArenaDefinitions::SessionStateType::LEFT))
            == ArenaDefinitions::SessionStateType::LEFT);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Client state type can be converted to text",
                 "[ArenaDefinitions][fromClientStateType]")
{
    REQUIRE(ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::IDLE)
            == "IDLE");
    REQUIRE(ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::MATCHING)
            == "MATCHING");
    REQUIRE(ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::JOINING)
            == "JOINING");
    REQUIRE(ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::PLAYING)
            == "PLAYING");
    REQUIRE(ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::REJOINING)
            == "REJOINING");
    REQUIRE(ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::GAVE_UP)
            == "GAVE_UP");
    REQUIRE(ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::KICKED)
            == "KICKED");
    REQUIRE(ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::REFUSED)
            == "REFUSED");
    REQUIRE(ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::LEFT)
            == "LEFT");
    REQUIRE(ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(
        ArenaDefinitions::fromClientStateType(static_cast<ArenaDefinitions::ClientStateType>(0xFF))
        == "UNKNOWN");
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Client state type can be converted from text",
                 "[ArenaDefinitions][toClientStateType]")
{
    REQUIRE(ArenaDefinitions::toClientStateType("IDLE") == ArenaDefinitions::ClientStateType::IDLE);
    REQUIRE(ArenaDefinitions::toClientStateType("MATCHING")
            == ArenaDefinitions::ClientStateType::MATCHING);
    REQUIRE(ArenaDefinitions::toClientStateType("JOINING")
            == ArenaDefinitions::ClientStateType::JOINING);
    REQUIRE(ArenaDefinitions::toClientStateType("PLAYING")
            == ArenaDefinitions::ClientStateType::PLAYING);
    REQUIRE(ArenaDefinitions::toClientStateType("REJOINING")
            == ArenaDefinitions::ClientStateType::REJOINING);
    REQUIRE(ArenaDefinitions::toClientStateType("GAVE_UP")
            == ArenaDefinitions::ClientStateType::GAVE_UP);
    REQUIRE(ArenaDefinitions::toClientStateType("KICKED")
            == ArenaDefinitions::ClientStateType::KICKED);
    REQUIRE(ArenaDefinitions::toClientStateType("REFUSED")
            == ArenaDefinitions::ClientStateType::REFUSED);
    REQUIRE(ArenaDefinitions::toClientStateType("LEFT") == ArenaDefinitions::ClientStateType::LEFT);
    REQUIRE(ArenaDefinitions::toClientStateType("UNKNOWN")
            == ArenaDefinitions::ClientStateType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toClientStateType("") == ArenaDefinitions::ClientStateType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toClientStateType("idle")
            == ArenaDefinitions::ClientStateType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toClientStateType("IDLE ")
            == ArenaDefinitions::ClientStateType::UNKNOWN);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Client state type survives the text",
                 "[ArenaDefinitions][roundClientStateType]")
{
    // every value survives the text and back
    REQUIRE(ArenaDefinitions::toClientStateType(
                ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::UNKNOWN))
            == ArenaDefinitions::ClientStateType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toClientStateType(
                ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::IDLE))
            == ArenaDefinitions::ClientStateType::IDLE);
    REQUIRE(ArenaDefinitions::toClientStateType(
                ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::MATCHING))
            == ArenaDefinitions::ClientStateType::MATCHING);
    REQUIRE(ArenaDefinitions::toClientStateType(
                ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::JOINING))
            == ArenaDefinitions::ClientStateType::JOINING);
    REQUIRE(ArenaDefinitions::toClientStateType(
                ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::PLAYING))
            == ArenaDefinitions::ClientStateType::PLAYING);
    REQUIRE(ArenaDefinitions::toClientStateType(
                ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::REJOINING))
            == ArenaDefinitions::ClientStateType::REJOINING);
    REQUIRE(ArenaDefinitions::toClientStateType(
                ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::GAVE_UP))
            == ArenaDefinitions::ClientStateType::GAVE_UP);
    REQUIRE(ArenaDefinitions::toClientStateType(
                ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::KICKED))
            == ArenaDefinitions::ClientStateType::KICKED);
    REQUIRE(ArenaDefinitions::toClientStateType(
                ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::REFUSED))
            == ArenaDefinitions::ClientStateType::REFUSED);
    REQUIRE(ArenaDefinitions::toClientStateType(
                ArenaDefinitions::fromClientStateType(ArenaDefinitions::ClientStateType::LEFT))
            == ArenaDefinitions::ClientStateType::LEFT);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Replay record type can be converted to integer",
                 "[ArenaDefinitions][fromReplayRecordType]")
{
    REQUIRE(ArenaDefinitions::fromReplayRecordType(ArenaDefinitions::ReplayRecordType::UNKNOWN)
            == 0);
    REQUIRE(ArenaDefinitions::fromReplayRecordType(ArenaDefinitions::ReplayRecordType::HEADER) == 1);
    REQUIRE(ArenaDefinitions::fromReplayRecordType(ArenaDefinitions::ReplayRecordType::PLAYER_JOINED)
            == 2);
    REQUIRE(ArenaDefinitions::fromReplayRecordType(ArenaDefinitions::ReplayRecordType::PLAYER_LEFT)
            == 3);
    REQUIRE(ArenaDefinitions::fromReplayRecordType(ArenaDefinitions::ReplayRecordType::TICK_INPUTS)
            == 4);
    REQUIRE(ArenaDefinitions::fromReplayRecordType(ArenaDefinitions::ReplayRecordType::CHECKSUM)
            == 5);
    REQUIRE(ArenaDefinitions::fromReplayRecordType(ArenaDefinitions::ReplayRecordType::END) == 6);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Replay record type can be converted from integer",
                 "[ArenaDefinitions][toReplayRecordType]")
{
    REQUIRE(ArenaDefinitions::toReplayRecordType(0) == ArenaDefinitions::ReplayRecordType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toReplayRecordType(1) == ArenaDefinitions::ReplayRecordType::HEADER);
    REQUIRE(ArenaDefinitions::toReplayRecordType(2)
            == ArenaDefinitions::ReplayRecordType::PLAYER_JOINED);
    REQUIRE(ArenaDefinitions::toReplayRecordType(3)
            == ArenaDefinitions::ReplayRecordType::PLAYER_LEFT);
    REQUIRE(ArenaDefinitions::toReplayRecordType(4)
            == ArenaDefinitions::ReplayRecordType::TICK_INPUTS);
    REQUIRE(ArenaDefinitions::toReplayRecordType(5) == ArenaDefinitions::ReplayRecordType::CHECKSUM);
    REQUIRE(ArenaDefinitions::toReplayRecordType(6) == ArenaDefinitions::ReplayRecordType::END);

    // check the values that no member has
    REQUIRE(ArenaDefinitions::toReplayRecordType(0x7)
            == ArenaDefinitions::ReplayRecordType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toReplayRecordType(0x400)
            == ArenaDefinitions::ReplayRecordType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toReplayRecordType(0xFFFF)
            == ArenaDefinitions::ReplayRecordType::UNKNOWN);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Replay record type survives the integer",
                 "[ArenaDefinitions][roundReplayRecordType]")
{
    // convert every integer up to the last member and past it
    for (uint32_t value = 0; value <= 0xA; ++value) {
        CAPTURE(value);
        const ArenaDefinitions::ReplayRecordType converted = ArenaDefinitions::toReplayRecordType(
            static_cast<uint16_t>(value));
        if (ArenaDefinitions::fromReplayRecordType(converted) != 0) {
            REQUIRE(static_cast<uint32_t>(ArenaDefinitions::fromReplayRecordType(converted))
                    == value);
        }
    }
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Replay record type can be converted to text",
                 "[ArenaDefinitions][getReplayRecordTypeText]")
{
    REQUIRE(ArenaDefinitions::getReplayRecordTypeText(ArenaDefinitions::ReplayRecordType::HEADER)
            == "HEADER");
    REQUIRE(
        ArenaDefinitions::getReplayRecordTypeText(ArenaDefinitions::ReplayRecordType::PLAYER_JOINED)
        == "PLAYER_JOINED");
    REQUIRE(
        ArenaDefinitions::getReplayRecordTypeText(ArenaDefinitions::ReplayRecordType::PLAYER_LEFT)
        == "PLAYER_LEFT");
    REQUIRE(
        ArenaDefinitions::getReplayRecordTypeText(ArenaDefinitions::ReplayRecordType::TICK_INPUTS)
        == "TICK_INPUTS");
    REQUIRE(ArenaDefinitions::getReplayRecordTypeText(ArenaDefinitions::ReplayRecordType::CHECKSUM)
            == "CHECKSUM");
    REQUIRE(ArenaDefinitions::getReplayRecordTypeText(ArenaDefinitions::ReplayRecordType::END)
            == "END");
    REQUIRE(ArenaDefinitions::getReplayRecordTypeText(ArenaDefinitions::ReplayRecordType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(ArenaDefinitions::getReplayRecordTypeText(
                static_cast<ArenaDefinitions::ReplayRecordType>(0xFFFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Simulation command type can be converted to integer",
                 "[ArenaDefinitions][fromSimulationCommandType]")
{
    REQUIRE(ArenaDefinitions::fromSimulationCommandType(
                ArenaDefinitions::SimulationCommandType::UNKNOWN)
            == 0);
    REQUIRE(
        ArenaDefinitions::fromSimulationCommandType(ArenaDefinitions::SimulationCommandType::JOIN)
        == 1);
    REQUIRE(
        ArenaDefinitions::fromSimulationCommandType(ArenaDefinitions::SimulationCommandType::INPUT)
        == 2);
    REQUIRE(
        ArenaDefinitions::fromSimulationCommandType(ArenaDefinitions::SimulationCommandType::LEAVE)
        == 3);
    REQUIRE(
        ArenaDefinitions::fromSimulationCommandType(ArenaDefinitions::SimulationCommandType::NACK)
        == 4);
    REQUIRE(
        ArenaDefinitions::fromSimulationCommandType(ArenaDefinitions::SimulationCommandType::LOST)
        == 5);
    REQUIRE(
        ArenaDefinitions::fromSimulationCommandType(ArenaDefinitions::SimulationCommandType::RESUME)
        == 6);
    REQUIRE(
        ArenaDefinitions::fromSimulationCommandType(ArenaDefinitions::SimulationCommandType::SEND)
        == 7);
    REQUIRE(
        ArenaDefinitions::fromSimulationCommandType(ArenaDefinitions::SimulationCommandType::JOINED)
        == 8);
    REQUIRE(
        ArenaDefinitions::fromSimulationCommandType(ArenaDefinitions::SimulationCommandType::KICK)
        == 9);
    REQUIRE(
        ArenaDefinitions::fromSimulationCommandType(ArenaDefinitions::SimulationCommandType::REPORT)
        == 0xA);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Simulation command type can be converted from integer",
                 "[ArenaDefinitions][toSimulationCommandType]")
{
    REQUIRE(ArenaDefinitions::toSimulationCommandType(0)
            == ArenaDefinitions::SimulationCommandType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toSimulationCommandType(1)
            == ArenaDefinitions::SimulationCommandType::JOIN);
    REQUIRE(ArenaDefinitions::toSimulationCommandType(2)
            == ArenaDefinitions::SimulationCommandType::INPUT);
    REQUIRE(ArenaDefinitions::toSimulationCommandType(3)
            == ArenaDefinitions::SimulationCommandType::LEAVE);
    REQUIRE(ArenaDefinitions::toSimulationCommandType(4)
            == ArenaDefinitions::SimulationCommandType::NACK);
    REQUIRE(ArenaDefinitions::toSimulationCommandType(5)
            == ArenaDefinitions::SimulationCommandType::LOST);
    REQUIRE(ArenaDefinitions::toSimulationCommandType(6)
            == ArenaDefinitions::SimulationCommandType::RESUME);
    REQUIRE(ArenaDefinitions::toSimulationCommandType(7)
            == ArenaDefinitions::SimulationCommandType::SEND);
    REQUIRE(ArenaDefinitions::toSimulationCommandType(8)
            == ArenaDefinitions::SimulationCommandType::JOINED);
    REQUIRE(ArenaDefinitions::toSimulationCommandType(9)
            == ArenaDefinitions::SimulationCommandType::KICK);
    REQUIRE(ArenaDefinitions::toSimulationCommandType(0xA)
            == ArenaDefinitions::SimulationCommandType::REPORT);

    // check the values that no member has
    REQUIRE(ArenaDefinitions::toSimulationCommandType(0xB)
            == ArenaDefinitions::SimulationCommandType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toSimulationCommandType(0x1A)
            == ArenaDefinitions::SimulationCommandType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toSimulationCommandType(0x7F)
            == ArenaDefinitions::SimulationCommandType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toSimulationCommandType(0xFF)
            == ArenaDefinitions::SimulationCommandType::UNKNOWN);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Simulation command type survives the integer",
                 "[ArenaDefinitions][roundSimulationCommandType]")
{
    // convert every integer up to the last member and past it
    for (uint32_t value = 0; value <= 0xE; ++value) {
        CAPTURE(value);
        const ArenaDefinitions::SimulationCommandType converted
            = ArenaDefinitions::toSimulationCommandType(static_cast<uint8_t>(value));
        if (ArenaDefinitions::fromSimulationCommandType(converted) != 0) {
            REQUIRE(static_cast<uint32_t>(ArenaDefinitions::fromSimulationCommandType(converted))
                    == value);
        }
    }
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Spectator command type can be converted to integer",
                 "[ArenaDefinitions][fromSpectatorCommandType]")
{
    REQUIRE(
        ArenaDefinitions::fromSpectatorCommandType(ArenaDefinitions::SpectatorCommandType::UNKNOWN)
        == 0);
    REQUIRE(
        ArenaDefinitions::fromSpectatorCommandType(ArenaDefinitions::SpectatorCommandType::CONNECT)
        == 1);
    REQUIRE(ArenaDefinitions::fromSpectatorCommandType(
                ArenaDefinitions::SpectatorCommandType::DISCONNECT)
            == 2);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Spectator command type can be converted from integer",
                 "[ArenaDefinitions][toSpectatorCommandType]")
{
    REQUIRE(ArenaDefinitions::toSpectatorCommandType(0)
            == ArenaDefinitions::SpectatorCommandType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toSpectatorCommandType(1)
            == ArenaDefinitions::SpectatorCommandType::CONNECT);
    REQUIRE(ArenaDefinitions::toSpectatorCommandType(2)
            == ArenaDefinitions::SpectatorCommandType::DISCONNECT);

    // check the values that no member has
    REQUIRE(ArenaDefinitions::toSpectatorCommandType(0x3)
            == ArenaDefinitions::SpectatorCommandType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toSpectatorCommandType(0x12)
            == ArenaDefinitions::SpectatorCommandType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toSpectatorCommandType(0x7F)
            == ArenaDefinitions::SpectatorCommandType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toSpectatorCommandType(0xFF)
            == ArenaDefinitions::SpectatorCommandType::UNKNOWN);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Spectator command type survives the integer",
                 "[ArenaDefinitions][roundSpectatorCommandType]")
{
    // convert every integer up to the last member and past it
    for (uint32_t value = 0; value <= 0x6; ++value) {
        CAPTURE(value);
        const ArenaDefinitions::SpectatorCommandType converted
            = ArenaDefinitions::toSpectatorCommandType(static_cast<uint8_t>(value));
        if (ArenaDefinitions::fromSpectatorCommandType(converted) != 0) {
            REQUIRE(static_cast<uint32_t>(ArenaDefinitions::fromSpectatorCommandType(converted))
                    == value);
        }
    }
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Bot behaviour type can be converted to text",
                 "[ArenaDefinitions][fromBotBehaviourType]")
{
    REQUIRE(ArenaDefinitions::fromBotBehaviourType(ArenaDefinitions::BotBehaviourType::RANDOM)
            == "RANDOM");
    REQUIRE(ArenaDefinitions::fromBotBehaviourType(ArenaDefinitions::BotBehaviourType::SCRIPTED)
            == "SCRIPTED");
    REQUIRE(ArenaDefinitions::fromBotBehaviourType(ArenaDefinitions::BotBehaviourType::IDLE)
            == "IDLE");
    REQUIRE(ArenaDefinitions::fromBotBehaviourType(ArenaDefinitions::BotBehaviourType::SPEED_HACK)
            == "SPEED_HACK");
    REQUIRE(ArenaDefinitions::fromBotBehaviourType(ArenaDefinitions::BotBehaviourType::INPUT_FLOOD)
            == "INPUT_FLOOD");
    REQUIRE(ArenaDefinitions::fromBotBehaviourType(ArenaDefinitions::BotBehaviourType::UNKNOWN)
            == "UNKNOWN");
    REQUIRE(ArenaDefinitions::fromBotBehaviourType(
                static_cast<ArenaDefinitions::BotBehaviourType>(0xFF))
            == "UNKNOWN");
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Bot behaviour type can be converted from text",
                 "[ArenaDefinitions][toBotBehaviourType]")
{
    REQUIRE(ArenaDefinitions::toBotBehaviourType("RANDOM")
            == ArenaDefinitions::BotBehaviourType::RANDOM);
    REQUIRE(ArenaDefinitions::toBotBehaviourType("SCRIPTED")
            == ArenaDefinitions::BotBehaviourType::SCRIPTED);
    REQUIRE(ArenaDefinitions::toBotBehaviourType("IDLE")
            == ArenaDefinitions::BotBehaviourType::IDLE);
    REQUIRE(ArenaDefinitions::toBotBehaviourType("SPEED_HACK")
            == ArenaDefinitions::BotBehaviourType::SPEED_HACK);
    REQUIRE(ArenaDefinitions::toBotBehaviourType("INPUT_FLOOD")
            == ArenaDefinitions::BotBehaviourType::INPUT_FLOOD);
    REQUIRE(ArenaDefinitions::toBotBehaviourType("UNKNOWN")
            == ArenaDefinitions::BotBehaviourType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toBotBehaviourType("") == ArenaDefinitions::BotBehaviourType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toBotBehaviourType("random")
            == ArenaDefinitions::BotBehaviourType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toBotBehaviourType("RANDOM ")
            == ArenaDefinitions::BotBehaviourType::UNKNOWN);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Bot behaviour type survives the text",
                 "[ArenaDefinitions][roundBotBehaviourType]")
{
    // every value survives the text and back
    REQUIRE(ArenaDefinitions::toBotBehaviourType(
                ArenaDefinitions::fromBotBehaviourType(ArenaDefinitions::BotBehaviourType::UNKNOWN))
            == ArenaDefinitions::BotBehaviourType::UNKNOWN);
    REQUIRE(ArenaDefinitions::toBotBehaviourType(
                ArenaDefinitions::fromBotBehaviourType(ArenaDefinitions::BotBehaviourType::RANDOM))
            == ArenaDefinitions::BotBehaviourType::RANDOM);
    REQUIRE(ArenaDefinitions::toBotBehaviourType(ArenaDefinitions::fromBotBehaviourType(
                ArenaDefinitions::BotBehaviourType::SCRIPTED))
            == ArenaDefinitions::BotBehaviourType::SCRIPTED);
    REQUIRE(ArenaDefinitions::toBotBehaviourType(
                ArenaDefinitions::fromBotBehaviourType(ArenaDefinitions::BotBehaviourType::IDLE))
            == ArenaDefinitions::BotBehaviourType::IDLE);
    REQUIRE(ArenaDefinitions::toBotBehaviourType(ArenaDefinitions::fromBotBehaviourType(
                ArenaDefinitions::BotBehaviourType::SPEED_HACK))
            == ArenaDefinitions::BotBehaviourType::SPEED_HACK);
    REQUIRE(ArenaDefinitions::toBotBehaviourType(ArenaDefinitions::fromBotBehaviourType(
                ArenaDefinitions::BotBehaviourType::INPUT_FLOOD))
            == ArenaDefinitions::BotBehaviourType::INPUT_FLOOD);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Arena range holds exactly the types from 0x0400 to 0x04FF",
                 "[ArenaDefinitions][getInArenaRange]")
{
    // check both edges and the neighbours
    REQUIRE_FALSE(ArenaDefinitions::getInArenaRange(0x0000));
    REQUIRE_FALSE(ArenaDefinitions::getInArenaRange(0x0001));
    REQUIRE_FALSE(ArenaDefinitions::getInArenaRange(Definitions::MAXIMUM_GENERIC_MESSAGE_TYPE));
    REQUIRE_FALSE(ArenaDefinitions::getInArenaRange(0x03FF));
    REQUIRE(ArenaDefinitions::getInArenaRange(0x0400));
    REQUIRE(ArenaDefinitions::getInArenaRange(0x0401));
    REQUIRE(ArenaDefinitions::getInArenaRange(0x04FF));
    REQUIRE_FALSE(ArenaDefinitions::getInArenaRange(0x0500));
    REQUIRE_FALSE(ArenaDefinitions::getInArenaRange(0xFFFF));

    // check every number of the 16 bits against the two constants
    for (uint32_t messageType = 0; messageType <= 0xFFFF; ++messageType) {
        const bool expected = messageType >= 0x0400 && messageType <= 0x04FF;
        REQUIRE(ArenaDefinitions::getInArenaRange(static_cast<uint16_t>(messageType)) == expected);
    }

    // check that the ranges of the ledger, jobq and fleetscope studies are outside the arena range
    static const std::vector<std::pair<uint16_t, uint16_t>> otherRanges = {{0x0100, 0x01FF},
                                                                           {0x0200, 0x02FF},
                                                                           {0x0300, 0x03FF}};
    std::for_each(otherRanges.cbegin(),
                  otherRanges.cend(),
                  [](const std::pair<uint16_t, uint16_t> &otherRange) {
                      CAPTURE(otherRange.first);
                      REQUIRE(otherRange.second < ArenaDefinitions::MINIMUM_ARENA_MESSAGE_TYPE);
                      REQUIRE_FALSE(ArenaDefinitions::getInArenaRange(otherRange.first));
                      REQUIRE_FALSE(ArenaDefinitions::getInArenaRange(otherRange.second));
                  });
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Every arena message type lies in the arena range and above the library range",
                 "[ArenaDefinitions][testMessageTypeRange]")
{
    // every defined type is in the range and none is below the library range
    uint32_t definedCount = 0;
    for (uint32_t value = 0; value <= 0xFFFF; ++value) {
        const ArenaDefinitions::ArenaMessageType arenaMessageType
            = ArenaDefinitions::toArenaMessageType(static_cast<uint16_t>(value));
        if (arenaMessageType == ArenaDefinitions::ArenaMessageType::UNKNOWN) {
            continue;
        }
        ++definedCount;
        CAPTURE(value);
        REQUIRE(ArenaDefinitions::getInArenaRange(static_cast<uint16_t>(value)));
        REQUIRE(value > Definitions::MAXIMUM_GENERIC_MESSAGE_TYPE);
        REQUIRE(ArenaDefinitions::fromArenaMessageType(arenaMessageType) == value);
    }

    // the protocol has these 15 message types
    REQUIRE(definedCount == static_cast<uint32_t>(15));
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Change mask is the union of its bits and the bits do not overlap",
                 "[ArenaDefinitions][testChangeMask]")
{
    // the five field bits and the removed bit are distinct
    static const std::vector<uint8_t> bits = {ArenaDefinitions::CHANGE_KIND,
                                              ArenaDefinitions::CHANGE_POSITION,
                                              ArenaDefinitions::CHANGE_FACING,
                                              ArenaDefinitions::CHANGE_HEALTH,
                                              ArenaDefinitions::CHANGE_FLAGS,
                                              ArenaDefinitions::CHANGE_REMOVED};
    uint8_t unionOfBits = 0;
    std::for_each(bits.cbegin(), bits.cend(), [&unionOfBits](const uint8_t bit) {
        REQUIRE((unionOfBits & bit) == 0);
        unionOfBits = static_cast<uint8_t>(unionOfBits | bit);
    });
    REQUIRE(unionOfBits == ArenaDefinitions::CHANGE_MASK);

    // the input flags are distinct too
    REQUIRE((ArenaDefinitions::INPUT_UP | ArenaDefinitions::INPUT_DOWN | ArenaDefinitions::INPUT_LEFT
             | ArenaDefinitions::INPUT_RIGHT | ArenaDefinitions::INPUT_FIRE)
            == ArenaDefinitions::INPUT_FLAG_MASK);
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Protocol constants keep the values of the specification",
                 "[ArenaDefinitions][testConstants]")
{
    // chapter 13 of the protocol specification
    REQUIRE(ArenaDefinitions::ARENA_PROTOCOL_VERSION == 1);
    REQUIRE(ArenaDefinitions::MINIMUM_ARENA_PROTOCOL_VERSION == 1);
    REQUIRE(ArenaDefinitions::ENTITY_BLOCK_SIZE == static_cast<size_t>(10));
    REQUIRE(ArenaDefinitions::ENTITY_CHANGE_HEADER_SIZE == static_cast<size_t>(3));
    REQUIRE(ArenaDefinitions::INPUT_FIELD_COUNT == static_cast<size_t>(3));
    REQUIRE(ArenaDefinitions::KEYFRAME_FIELD_COUNT == static_cast<size_t>(3));
    REQUIRE(ArenaDefinitions::DELTA_FIELD_COUNT == static_cast<size_t>(4));
    REQUIRE(ArenaDefinitions::NACK_FIELD_COUNT == static_cast<size_t>(2));
    REQUIRE(ArenaDefinitions::LEAVE_FIELD_COUNT == static_cast<size_t>(0));
    REQUIRE(ArenaDefinitions::NODE_ENDPOINT_COUNT == static_cast<size_t>(3));
    REQUIRE(ArenaDefinitions::ROOM_TOPIC_PREFIX == "room.");
    REQUIRE(ArenaDefinitions::SPECTATOR_TOPIC_PREFIX == "spectate.");
    REQUIRE(ArenaDefinitions::TOPIC_TERMINATOR == ".");
    REQUIRE(ArenaDefinitions::TICKET_AUDIENCE_PREFIX == "arena.node.");
    REQUIRE(ArenaDefinitions::NODE_TOKEN_AUDIENCE == "arena.lobby");
    REQUIRE(ArenaDefinitions::NODE_SUBJECT_PREFIX == "node.");

    // a map of the protocol fits the small limit build
    REQUIRE(ArenaDefinitions::MAXIMUM_MESSAGE_MAP_SIZE <= static_cast<size_t>(8));
}

TEST_CASE_METHOD(TestArenaDefinitions,
                 "Arena settings keep the world inside the wire and the datagram inside its buffer",
                 "[ArenaDefinitions][testSettings]")
{
    // positions of the whole map fit the 16 bits of the wire
    REQUIRE(ArenaSettings::MAP_COLUMN_COUNT * ArenaSettings::CELL_SIZE
                / ArenaSettings::POSITION_QUANTUM
            <= 65535);
    REQUIRE(ArenaSettings::MAP_ROW_COUNT * ArenaSettings::CELL_SIZE / ArenaSettings::POSITION_QUANTUM
            <= 65535);

    // the largest room fits the ids of the entity block
    REQUIRE(ArenaSettings::MAXIMUM_ENTITY_COUNT == static_cast<size_t>(64 * 5 + 6));
    REQUIRE(ArenaSettings::MAXIMUM_ENTITY_COUNT <= static_cast<size_t>(65535));

    // the datagram payload stays under the UDP buffer of libzmq
    REQUIRE(ArenaSettings::DATAGRAM_PAYLOAD_SIZE + 1 + ArenaSettings::MAXIMUM_GROUP_SIZE
            < ArenaSettings::MAXIMUM_DATAGRAM_SIZE);

    // the ports of the lobby and of the four room nodes do not overlap
    REQUIRE(ArenaSettings::LOBBY_PORT < ArenaSettings::ROOM_COMMAND_PORT);
    REQUIRE(ArenaSettings::ROOM_COMMAND_PORT + ArenaSettings::MAXIMUM_NODE_NUMBER - 1
            < ArenaSettings::LOBBY_SPECTATOR_PORT);
    REQUIRE(ArenaSettings::LOBBY_SPECTATOR_PORT < ArenaSettings::ROOM_SPECTATOR_PORT);
    REQUIRE(ArenaSettings::ROOM_SPECTATOR_PORT + ArenaSettings::MAXIMUM_NODE_NUMBER - 1
            < ArenaSettings::ROOM_SNAPSHOT_PORT);
    REQUIRE(ArenaSettings::LOBBY_CONTROL_PORT < ArenaSettings::ROOM_CONTROL_PORT);

    // the ports stay in the blocks of the arena in the port table of docs/OVERVIEW.md
    static constexpr uint32_t lastDataPort = 5589;     // 5590 is the control endpoint of example 33
    static constexpr uint32_t lastSnapshotPort = 5595; // 5596 is the DISH of example 42
    static constexpr uint32_t lastControlPort = 5619;  // 5620 is the control port of jobq
    REQUIRE(ArenaSettings::ROOM_SPECTATOR_PORT + ArenaSettings::MAXIMUM_NODE_NUMBER - 1
            <= lastDataPort);
    REQUIRE(ArenaSettings::ROOM_SNAPSHOT_PORT + ArenaSettings::MAXIMUM_NODE_NUMBER - 1
            <= lastSnapshotPort);
    REQUIRE(ArenaSettings::ROOM_CONTROL_PORT + ArenaSettings::MAXIMUM_NODE_NUMBER - 1
            <= lastControlPort);
}
