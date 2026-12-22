#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/ArenaView.h"
#include "../apps/arena/include/World.h"
#include "../apps/common/include/TerminalSequence.h"

using namespace netcom;
using namespace std::chrono_literals;

class TestArenaView
{
public:
    /*
     * Arena view test fixture.
     */
    TestArenaView()
        : world(1)
        , arenaView()
        , overlay()
    {
        // initialize the overlay
        this->overlay.statusText = "playing room 9 tick 1200";
        this->overlay.networkText = "rtt 50 ms, nacks 0";
    }
    ~TestArenaView() = default;

    // delete copy and move operators
    TestArenaView(const TestArenaView &other) = delete;
    TestArenaView &operator=(const TestArenaView &other) = delete;
    TestArenaView(TestArenaView &&other) noexcept = delete;
    TestArenaView &operator=(TestArenaView &&other) noexcept = delete;

public:
    /*
     * Get the rows of the map of the world with the seed 1 as the view draws them without any entity.
     */
    [[nodiscard]] static std::vector<std::string> getWallRows()
    {
        // twenty rows of sixty cells, the border and the segments of the seed
        return std::vector<std::string>(
            {"############################################################",
             "#.............................#####........................#",
             "#.................................######...................#",
             "#.......................#............#.....................#",
             "#.......................#..................................#",
             "#................######.#..................................#",
             "#.......................#..................................#",
             "#.......................#..................................#",
             "#................#####..#..................................#",
             "#..........................................................#",
             "#..........................................................#",
             "#..........................................................#",
             "#............................####......####................#",
             "#..............................###.........................#",
             "#............#........................................#....#",
             "#..................#..................................#....#",
             "#..................#..................................#....#",
             "#..................#.......................................#",
             "#..................#.......................................#",
             "############################################################"});
    }

    /*
     * Get the state of an entity in the middle of a map cell.
     */
    [[nodiscard]] static ArenaMessages::EntityState getState(
        const uint16_t entityId,
        const ArenaDefinitions::EntityKindType entityKindType,
        const int32_t column,
        const int32_t row,
        const uint8_t entityFlags)
    {
        // quantise the middle of the cell
        ArenaMessages::EntityState entityState;
        entityState.entityId = entityId;
        entityState.entityKindType = entityKindType;
        entityState.positionX = ArenaMessages::getQuantisedPosition(
            column * ArenaSettings::CELL_SIZE + ArenaSettings::CELL_SIZE / 2);
        entityState.positionY = ArenaMessages::getQuantisedPosition(row * ArenaSettings::CELL_SIZE
                                                                    + ArenaSettings::CELL_SIZE / 2);
        entityState.directionType = ArenaDefinitions::DirectionType::EAST;
        entityState.health = entityKindType == ArenaDefinitions::EntityKindType::PLAYER ? 100 : 0;
        entityState.entityFlags = entityFlags;
        return entityState;
    }

    /*
     * Get the text without its escape sequences, each sequence ends with a letter.
     */
    [[nodiscard]] static std::string getPlainText(const std::string &text)
    {
        // skip from the escape byte to the letter that ends the sequence
        std::string plainText;
        size_t index = 0;
        while (index < text.size()) {
            if (text.at(index) == '\x1B') {
                while (index < text.size()
                       && !((text.at(index) >= 'A' && text.at(index) <= 'Z')
                            || (text.at(index) >= 'a' && text.at(index) <= 'z'))) {
                    ++index;
                }
                ++index;
                continue;
            }
            plainText.push_back(text.at(index));
            ++index;
        }
        return plainText;
    }

protected:
    World::World world;             // world with the seed of the expected rows
    ArenaView::ArenaView arenaView; // view under test
    ArenaView::Overlay overlay;     // overlay of the frames
};

TEST_CASE_METHOD(TestArenaView,
                 "A frame without entities shows the walls and two overlay lines",
                 "[ArenaView][testWalls]")
{
    // draw the world alone
    const std::vector<std::string> lines
        = arenaView.getFrameLines(world, std::vector<ArenaMessages::EntityState>(), 0, overlay);

    // the map rows come first, the overlay under them
    std::vector<std::string> expectedLines = getWallRows();
    expectedLines.push_back("playing room 9 tick 1200");
    expectedLines.push_back("rtt 50 ms, nacks 0");
    REQUIRE(lines == expectedLines);
}

TEST_CASE_METHOD(TestArenaView,
                 "A frame is the same for the same input",
                 "[ArenaView][testDeterministic]")
{
    // two views draw the same states
    const std::vector<ArenaMessages::EntityState> entityStates = std::vector<
        ArenaMessages::EntityState>(
        {getState(1, ArenaDefinitions::EntityKindType::PLAYER, 2, 2, ArenaDefinitions::ENTITY_ALIVE),
         getState(2, ArenaDefinitions::EntityKindType::PLAYER, 5, 9, ArenaDefinitions::ENTITY_ALIVE)});
    ArenaView::ArenaView otherView;
    const std::vector<std::string> firstLines = arenaView.getFrameLines(world,
                                                                        entityStates,
                                                                        1,
                                                                        overlay);
    const std::vector<std::string> secondLines = otherView.getFrameLines(world,
                                                                         entityStates,
                                                                         1,
                                                                         overlay);
    REQUIRE(firstLines == secondLines);
    REQUIRE(arenaView.getFrameLines(world, entityStates, 1, overlay) == firstLines);
}

TEST_CASE_METHOD(TestArenaView,
                 "Every kind of entity has its character",
                 "[ArenaView][testCharacters]")
{
    // own player, a named player, an unnamed player, a dead player, a projectile and a pickup
    arenaView.setPlayerName(2, "bob");
    const std::vector<ArenaMessages::EntityState> entityStates = std::vector<
        ArenaMessages::EntityState>(
        {getState(1, ArenaDefinitions::EntityKindType::PLAYER, 2, 2, ArenaDefinitions::ENTITY_ALIVE),
         getState(2, ArenaDefinitions::EntityKindType::PLAYER, 5, 9, ArenaDefinitions::ENTITY_ALIVE),
         getState(3, ArenaDefinitions::EntityKindType::PLAYER, 7, 9, ArenaDefinitions::ENTITY_ALIVE),
         getState(4, ArenaDefinitions::EntityKindType::PLAYER, 9, 9, 0),
         getState(5,
                  ArenaDefinitions::EntityKindType::PROJECTILE,
                  11,
                  10,
                  ArenaDefinitions::ENTITY_ALIVE),
         getState(6,
                  ArenaDefinitions::EntityKindType::PICKUP,
                  13,
                  10,
                  ArenaDefinitions::ENTITY_ALIVE)});
    const std::vector<std::string> lines = arenaView.getFrameLines(world, entityStates, 1, overlay);

    // each character stands in its cell
    REQUIRE(lines.at(2).at(2) == '@');
    REQUIRE(lines.at(9).at(5) == 'b');
    REQUIRE(lines.at(9).at(7) == 'P');
    REQUIRE(lines.at(9).at(9) == 'x');
    REQUIRE(lines.at(10).at(11) == '*');
    REQUIRE(lines.at(10).at(13) == '+');

    // the rest of the rows is untouched
    REQUIRE(lines.at(0) == getWallRows().at(0));
    REQUIRE(lines.at(11) == getWallRows().at(11));
}

TEST_CASE_METHOD(TestArenaView,
                 "A frame with entities and the full overlay is exactly the expected frame",
                 "[ArenaView][testFullFrame]")
{
    // the own player, a named player, a projectile and a pickup on the floor of the seed 1
    arenaView.setPlayerName(2, "bob");
    const std::vector<ArenaMessages::EntityState> entityStates = std::vector<
        ArenaMessages::EntityState>(
        {getState(1, ArenaDefinitions::EntityKindType::PLAYER, 3, 1, ArenaDefinitions::ENTITY_ALIVE),
         getState(2, ArenaDefinitions::EntityKindType::PLAYER, 40, 9, ArenaDefinitions::ENTITY_ALIVE),
         getState(3,
                  ArenaDefinitions::EntityKindType::PROJECTILE,
                  41,
                  9,
                  ArenaDefinitions::ENTITY_ALIVE),
         getState(4,
                  ArenaDefinitions::EntityKindType::PICKUP,
                  58,
                  18,
                  ArenaDefinitions::ENTITY_ALIVE)});
    overlay.messageText = "kicked: CHEATING the room refused too many inputs";
    overlay.retryText = "rejoin attempt 2 of 5";
    overlay.rosterText = "ada 3, bob 1";
    const std::vector<std::string> lines = arenaView.getFrameLines(world, entityStates, 1, overlay);

    // every row of the map, then every line of the overlay
    std::vector<std::string> expectedLines = std::vector<std::string>(
        {"############################################################",
         "#..@..........................#####........................#",
         "#.................................######...................#",
         "#.......................#............#.....................#",
         "#.......................#..................................#",
         "#................######.#..................................#",
         "#.......................#..................................#",
         "#.......................#..................................#",
         "#................#####..#..................................#",
         "#.......................................b*.................#",
         "#..........................................................#",
         "#..........................................................#",
         "#............................####......####................#",
         "#..............................###.........................#",
         "#............#........................................#....#",
         "#..................#..................................#....#",
         "#..................#..................................#....#",
         "#..................#.......................................#",
         "#..................#......................................+#",
         "############################################################"});
    expectedLines.push_back(overlay.statusText);
    expectedLines.push_back(overlay.networkText);
    expectedLines.push_back(overlay.messageText);
    expectedLines.push_back(overlay.retryText);
    expectedLines.push_back(overlay.rosterText);
    REQUIRE(lines == expectedLines);
}

TEST_CASE_METHOD(TestArenaView,
                 "A pickup that is taken is not drawn",
                 "[ArenaView][testTakenPickup]")
{
    // pickup without the available flag
    const std::vector<ArenaMessages::EntityState> entityStates
        = std::vector<ArenaMessages::EntityState>(
            {getState(6, ArenaDefinitions::EntityKindType::PICKUP, 13, 10, 0)});
    const std::vector<std::string> lines = arenaView.getFrameLines(world, entityStates, 1, overlay);
    REQUIRE(lines.at(10) == getWallRows().at(10));
}

TEST_CASE_METHOD(TestArenaView,
                 "The own player is drawn over the others and the others over the projectiles",
                 "[ArenaView][testDrawOrder]")
{
    // four entities in one cell, in an order that is the opposite of the ranks
    const std::vector<ArenaMessages::EntityState> entityStates = std::vector<
        ArenaMessages::EntityState>(
        {getState(1, ArenaDefinitions::EntityKindType::PLAYER, 4, 9, ArenaDefinitions::ENTITY_ALIVE),
         getState(2,
                  ArenaDefinitions::EntityKindType::PROJECTILE,
                  4,
                  9,
                  ArenaDefinitions::ENTITY_ALIVE),
         getState(3, ArenaDefinitions::EntityKindType::PICKUP, 4, 9, ArenaDefinitions::ENTITY_ALIVE)});
    arenaView.setPlayerName(1, "ada");

    // another player is over the projectile and the pickup
    REQUIRE(arenaView.getFrameLines(world, entityStates, 7, overlay).at(9).at(4) == 'a');

    // the own player is over everything
    REQUIRE(arenaView.getFrameLines(world, entityStates, 1, overlay).at(9).at(4) == '@');
}

TEST_CASE_METHOD(TestArenaView,
                 "A player name without letters is cleared and the first letter is kept",
                 "[ArenaView][testNames]")
{
    // name gives its first letter, a replaced name its new letter
    const std::vector<ArenaMessages::EntityState> entityStates
        = std::vector<ArenaMessages::EntityState>({getState(2,
                                                            ArenaDefinitions::EntityKindType::PLAYER,
                                                            5,
                                                            9,
                                                            ArenaDefinitions::ENTITY_ALIVE)});
    arenaView.setPlayerName(2, "zed");
    REQUIRE(arenaView.getFrameLines(world, entityStates, 1, overlay).at(9).at(5) == 'z');
    arenaView.setPlayerName(2, "kim");
    REQUIRE(arenaView.getFrameLines(world, entityStates, 1, overlay).at(9).at(5) == 'k');

    // an empty name takes the name away
    arenaView.setPlayerName(2, "");
    REQUIRE(arenaView.getFrameLines(world, entityStates, 1, overlay).at(9).at(5) == 'P');
}

TEST_CASE_METHOD(TestArenaView, "An entity outside the map is not drawn", "[ArenaView][testOutside]")
{
    // cells beyond the last column and row
    const std::vector<ArenaMessages::EntityState> entityStates
        = std::vector<ArenaMessages::EntityState>(
            {getState(2,
                      ArenaDefinitions::EntityKindType::PLAYER,
                      ArenaSettings::MAP_COLUMN_COUNT,
                      3,
                      ArenaDefinitions::ENTITY_ALIVE),
             getState(3,
                      ArenaDefinitions::EntityKindType::PLAYER,
                      3,
                      ArenaSettings::MAP_ROW_COUNT,
                      ArenaDefinitions::ENTITY_ALIVE)});
    const std::vector<std::string> lines = arenaView.getFrameLines(world, entityStates, 1, overlay);

    // the frame is the one without entities
    REQUIRE(lines.size() == getWallRows().size() + 2);
    REQUIRE(lines.at(3) == getWallRows().at(3));
}

TEST_CASE_METHOD(TestArenaView,
                 "The frame is cut to the size of the terminal",
                 "[ArenaView][testCut]")
{
    // twelve rows of thirty columns
    arenaView.setSize(12, 30);
    const std::vector<std::string> lines
        = arenaView.getFrameLines(world, std::vector<ArenaMessages::EntityState>(), 0, overlay);
    const size_t rowCount = 12;
    REQUIRE(lines.size() == rowCount);
    REQUIRE(lines.at(0) == std::string(30, '#'));
    REQUIRE(lines.at(1) == getWallRows().at(1).substr(0, 30));

    // a size of zero has no limit
    arenaView.setSize(0, 0);
    REQUIRE(
        arenaView.getFrameLines(world, std::vector<ArenaMessages::EntityState>(), 0, overlay).size()
        == getWallRows().size() + 2);
}

TEST_CASE_METHOD(TestArenaView,
                 "A terminal of 24 rows shows the map and the first overlay lines",
                 "[ArenaView][testSmallTerminal]")
{
    // the map takes 20 rows, four overlay lines fit
    arenaView.setSize(24, 80);
    overlay.messageText = "kicked: cheating";
    overlay.retryText = "rejoin attempt 2 of 5";
    overlay.rosterText = "ada 3, bob 1";
    const std::vector<std::string> lines
        = arenaView.getFrameLines(world, std::vector<ArenaMessages::EntityState>(), 0, overlay);
    const size_t rowCount = 24;
    REQUIRE(lines.size() == rowCount);
    REQUIRE(lines.at(20) == "playing room 9 tick 1200");
    REQUIRE(lines.at(21) == "rtt 50 ms, nacks 0");
    REQUIRE(lines.at(22) == "kicked: cheating");
    REQUIRE(lines.at(23) == "rejoin attempt 2 of 5");
}

TEST_CASE_METHOD(TestArenaView,
                 "A long overlay line is cut to the width",
                 "[ArenaView][testOverlayCut]")
{
    // overlay line longer than the terminal
    arenaView.setSize(30, 20);
    overlay.statusText = "playing room 9 tick 1200 and more";
    const std::vector<std::string> lines
        = arenaView.getFrameLines(world, std::vector<ArenaMessages::EntityState>(), 0, overlay);
    REQUIRE(lines.at(20) == "playing room 9 tick ");
    REQUIRE(lines.at(21) == "rtt 50 ms, nacks 0");
}

TEST_CASE_METHOD(TestArenaView,
                 "The overlay lists the optional lines in the order of their importance",
                 "[ArenaView][testOverlayOrder]")
{
    // every line set
    overlay.messageText = "message";
    overlay.retryText = "retry";
    overlay.rosterText = "roster";
    const std::vector<std::string> lines
        = arenaView.getFrameLines(world, std::vector<ArenaMessages::EntityState>(), 0, overlay);
    REQUIRE(lines.size() == getWallRows().size() + 5);
    REQUIRE(lines.at(20) == "playing room 9 tick 1200");
    REQUIRE(lines.at(21) == "rtt 50 ms, nacks 0");
    REQUIRE(lines.at(22) == "message");
    REQUIRE(lines.at(23) == "retry");
    REQUIRE(lines.at(24) == "roster");
}

TEST_CASE_METHOD(TestArenaView,
                 "The colored frame starts at the cursor home and keeps the plain text",
                 "[ArenaView][testColored]")
{
    // frame with the own player
    const std::vector<ArenaMessages::EntityState> entityStates
        = std::vector<ArenaMessages::EntityState>({getState(1,
                                                            ArenaDefinitions::EntityKindType::PLAYER,
                                                            2,
                                                            2,
                                                            ArenaDefinitions::ENTITY_ALIVE)});
    const std::string frameText = arenaView.getFrameText(world, entityStates, 1, overlay);
    REQUIRE(frameText.compare(0,
                              TerminalSequence::getMoveCursorText(1, 1).size(),
                              TerminalSequence::getMoveCursorText(1, 1))
            == 0);

    // walls are blue, the own player green
    const std::string wallText = TerminalSequence::getColoredText(std::string(60, '#'),
                                                                  TerminalSequence::ColorType::BLUE);
    const std::string ownText = TerminalSequence::getColoredText("@",
                                                                 TerminalSequence::ColorType::GREEN);
    REQUIRE_FALSE(frameText.find(wallText) == std::string::npos);
    REQUIRE_FALSE(frameText.find(ownText) == std::string::npos);

    // every line ends with an erase to the end of the line, the last one has no line end
    REQUIRE_FALSE(frameText.find(TerminalSequence::getEraseLineText() + "\r\n")
                  == std::string::npos);
    const std::string eraseText = TerminalSequence::getEraseLineText();
    REQUIRE(frameText.compare(frameText.size() - eraseText.size(), eraseText.size(), eraseText)
            == 0);
}

TEST_CASE_METHOD(TestArenaView,
                 "The colored frame without its codes is the plain frame padded to the full height",
                 "[ArenaView][testPadded]")
{
    // plain lines of the frame and the text without codes
    const std::vector<std::string> lines
        = arenaView.getFrameLines(world, std::vector<ArenaMessages::EntityState>(), 0, overlay);
    const std::string plainText = getPlainText(
        arenaView.getFrameText(world, std::vector<ArenaMessages::EntityState>(), 0, overlay));

    // the frame is padded with empty lines up to the 25 lines of the largest overlay
    std::string expectedText;
    for (size_t index = 0; index < 25; ++index) {
        expectedText += index < lines.size() ? lines.at(index) : std::string();
        expectedText += index + 1 < 25 ? "\r\n" : "";
    }
    REQUIRE(plainText == expectedText);
}

TEST_CASE_METHOD(TestArenaView,
                 "A frame of a small terminal is padded to its rows only",
                 "[ArenaView][testPaddedSmall]")
{
    // eleven rows
    arenaView.setSize(11, 40);
    const std::string plainText = getPlainText(
        arenaView.getFrameText(world, std::vector<ArenaMessages::EntityState>(), 0, overlay));
    REQUIRE(std::count(plainText.cbegin(), plainText.cend(), '\n') == 10);
}
