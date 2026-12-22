#include "../include/ArenaView.h"

#include <algorithm>

#include "../../common/include/TerminalSequence.h"
#include "../include/ArenaSettings.h"

namespace netcom::ArenaView {

namespace {

/*
 * Get the character of a wall.
 */
[[nodiscard]] char getWallCharacter()
{
    // expose the wall character
    return '#';
}

/*
 * Get the character of an empty map cell.
 */
[[nodiscard]] char getFloorCharacter()
{
    // expose the floor character
    return '.';
}

/*
 * Get the character of the own player.
 */
[[nodiscard]] char getOwnCharacter()
{
    // expose the own character
    return '@';
}

/*
 * Get the character of a dead player.
 */
[[nodiscard]] char getDeadCharacter()
{
    // expose the dead character
    return 'x';
}

/*
 * Get the character of a projectile.
 */
[[nodiscard]] char getProjectileCharacter()
{
    // expose the projectile character
    return '*';
}

/*
 * Get the character of a pickup.
 */
[[nodiscard]] char getPickupCharacter()
{
    // expose the pickup character
    return '+';
}

/*
 * Get the character of a player whose name is unknown.
 */
[[nodiscard]] char getUnknownPlayerCharacter()
{
    // expose the character of an unnamed player
    return 'P';
}

/*
 * Get the map cell of a quantised position, false when it lies outside the map.
 */
[[nodiscard]] bool getCell(const uint16_t quantisedX,
                           const uint16_t quantisedY,
                           size_t &column,
                           size_t &row)
{
    // cell must lie inside the map
    const int32_t cellColumn = ArenaMessages::getPosition(quantisedX) / ArenaSettings::CELL_SIZE;
    const int32_t cellRow = ArenaMessages::getPosition(quantisedY) / ArenaSettings::CELL_SIZE;
    if (cellColumn < 0 || cellColumn >= ArenaSettings::MAP_COLUMN_COUNT || cellRow < 0
        || cellRow >= ArenaSettings::MAP_ROW_COUNT) {
        return false;
    }

    // expose the cell
    column = static_cast<size_t>(cellColumn);
    row = static_cast<size_t>(cellRow);
    return true;
}

/*
 * Get the rank of an entity in the drawing order, a higher rank is drawn over a lower one.
 */
[[nodiscard]] size_t getDrawRank(const ArenaMessages::EntityState &entityState,
                                 const uint16_t ownEntityId)
{
    // the own player is on top, then the other players, the projectiles and the pickups
    static constexpr size_t pickupRank = 1;
    static constexpr size_t projectileRank = 2;
    static constexpr size_t playerRank = 3;
    static constexpr size_t ownRank = 4;
    if (entityState.entityKindType == ArenaDefinitions::EntityKindType::PICKUP) {
        return pickupRank;
    }
    if (entityState.entityKindType == ArenaDefinitions::EntityKindType::PROJECTILE) {
        return projectileRank;
    }
    if (entityState.entityId == ownEntityId) {
        return ownRank;
    }
    return playerRank;
}

/*
 * Get the color of a character of the map.
 */
[[nodiscard]] TerminalSequence::ColorType getColor(const char character)
{
    // each kind of character has a color of its own
    if (character == getWallCharacter()) {
        return TerminalSequence::ColorType::BLUE;
    }
    if (character == getOwnCharacter()) {
        return TerminalSequence::ColorType::GREEN;
    }
    if (character == getDeadCharacter()) {
        return TerminalSequence::ColorType::RED;
    }
    if (character == getProjectileCharacter()) {
        return TerminalSequence::ColorType::YELLOW;
    }
    if (character == getPickupCharacter()) {
        return TerminalSequence::ColorType::MAGENTA;
    }
    if (character == getFloorCharacter()) {
        return TerminalSequence::ColorType::DEFAULT;
    }
    return TerminalSequence::ColorType::CYAN;
}

/*
 * Get a map line as text with a color for each run of equal colors.
 */
[[nodiscard]] std::string getColoredLine(const std::string &line)
{
    // collect the runs of one color
    std::string coloredLine;
    size_t runStart = 0;
    while (runStart < line.size()) {
        // extend the run while the color stays
        const TerminalSequence::ColorType colorType = getColor(line.at(runStart));
        size_t runEnd = runStart + 1;
        while (runEnd < line.size() && getColor(line.at(runEnd)) == colorType) {
            ++runEnd;
        }

        // the default color needs no code
        const std::string run = line.substr(runStart, runEnd - runStart);
        if (colorType == TerminalSequence::ColorType::DEFAULT) {
            coloredLine += run;
        } else {
            coloredLine += TerminalSequence::getColoredText(run, colorType);
        }
        runStart = runEnd;
    }

    // expose the line with its codes
    return coloredLine;
}

} // namespace

ArenaView::ArenaView()
    : rowCount(0)
    , columnCount(0)
    , playerNames()
{}

void ArenaView::setSize(const size_t rowCount, const size_t columnCount)
{
    // keep the size of the terminal
    this->rowCount = rowCount;
    this->columnCount = columnCount;
}

void ArenaView::setPlayerName(const uint16_t entityId, const std::string &name)
{
    // an empty name is forgotten
    if (name.empty()) {
        this->playerNames.erase(entityId);
        return;
    }

    // keep the name of the entity
    this->playerNames[entityId] = name;
}

std::vector<std::string> ArenaView::getFrameLines(
    const World::World &world,
    const std::vector<ArenaMessages::EntityState> &entityStates,
    const uint16_t ownEntityId,
    const Overlay &overlay) const
{
    // lay out the cells of the map from the walls
    std::vector<std::string> mapLines;
    for (int32_t row = 0; row < ArenaSettings::MAP_ROW_COUNT; ++row) {
        // one character for each map cell of the row
        std::string line;
        for (int32_t column = 0; column < ArenaSettings::MAP_COLUMN_COUNT; ++column) {
            line.push_back(world.getWall(column, row) ? getWallCharacter() : getFloorCharacter());
        }
        mapLines.push_back(line);
    }

    // draw the entities from the lowest rank to the highest
    static constexpr size_t maximumRank = 4;
    for (size_t rank = 1; rank <= maximumRank; ++rank) {
        std::for_each(
            entityStates.cbegin(),
            entityStates.cend(),
            [this, &mapLines, ownEntityId, rank](const ArenaMessages::EntityState &entityState) {
                // entity must be of the rank and inside the map
                size_t column = 0;
                size_t row = 0;
                if (getDrawRank(entityState, ownEntityId) != rank
                    || !getCell(entityState.positionX, entityState.positionY, column, row)) {
                    return;
                }

                // a pickup that is taken is not drawn
                const bool alive = (entityState.entityFlags & ArenaDefinitions::ENTITY_ALIVE) != 0;
                char character = getUnknownPlayerCharacter();
                if (entityState.entityKindType == ArenaDefinitions::EntityKindType::PICKUP) {
                    if (!alive) {
                        return;
                    }
                    character = getPickupCharacter();
                } else if (entityState.entityKindType
                           == ArenaDefinitions::EntityKindType::PROJECTILE) {
                    character = getProjectileCharacter();
                } else if (!alive) {
                    character = getDeadCharacter();
                } else if (entityState.entityId == ownEntityId) {
                    character = getOwnCharacter();
                } else {
                    // the first letter of the name marks another player
                    const std::map<uint16_t, std::string>::const_iterator nameIterator
                        = this->playerNames.find(entityState.entityId);
                    if (nameIterator != this->playerNames.cend()) {
                        character = nameIterator->second.front();
                    }
                }
                mapLines.at(row).at(column) = character;
            });
    }

    // collect the overlay lines, the optional ones only when they say something
    std::vector<std::string> lines = mapLines;
    lines.push_back(overlay.statusText);
    lines.push_back(overlay.networkText);
    if (!overlay.messageText.empty()) {
        lines.push_back(overlay.messageText);
    }
    if (!overlay.retryText.empty()) {
        lines.push_back(overlay.retryText);
    }
    if (!overlay.rosterText.empty()) {
        lines.push_back(overlay.rosterText);
    }

    // cut the lines to the width of the terminal
    if (this->columnCount > 0) {
        std::for_each(lines.begin(), lines.end(), [this](std::string &line) {
            if (line.size() > this->columnCount) {
                line.resize(this->columnCount);
            }
        });
    }

    // cut the frame to the height of the terminal
    if (this->rowCount > 0 && lines.size() > this->rowCount) {
        lines.resize(this->rowCount);
    }

    // expose the lines
    return lines;
}

std::string ArenaView::getFrameText(const World::World &world,
                                    const std::vector<ArenaMessages::EntityState> &entityStates,
                                    const uint16_t ownEntityId,
                                    const Overlay &overlay) const
{
    // lines of the frame, a short frame is padded so the lines of the last frame are erased
    std::vector<std::string> lines = this->getFrameLines(world, entityStates, ownEntityId, overlay);
    const size_t mapLineCount = std::min(lines.size(),
                                         static_cast<size_t>(ArenaSettings::MAP_ROW_COUNT));
    static constexpr size_t maximumOverlayLineCount = 5;
    size_t paddedCount = static_cast<size_t>(ArenaSettings::MAP_ROW_COUNT)
                         + maximumOverlayLineCount;
    if (this->rowCount > 0) {
        paddedCount = std::min(paddedCount, this->rowCount);
    }
    while (lines.size() < paddedCount) {
        lines.push_back(std::string());
    }

    // cursor home, then each line with its erase to the end of the line
    std::string frameText = TerminalSequence::getMoveCursorText(1, 1);
    for (size_t index = 0; index < lines.size(); ++index) {
        // the map lines carry colors, the overlay lines stay plain
        if (index < mapLineCount) {
            frameText += getColoredLine(lines.at(index));
        } else {
            frameText += lines.at(index);
        }
        frameText += TerminalSequence::getEraseLineText();

        // the lines are separated by a carriage return and a line feed, the last one has none
        if (index + 1 < lines.size()) {
            frameText += "\r\n";
        }
    }

    // expose the frame
    return frameText;
}

} // namespace netcom::ArenaView
