#include "../include/World.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>

#include "../../../core/include/CRC32.h"
#include "../include/ArenaSettings.h"

namespace netcom::World {

namespace {

/*
 * Get the random source of a seed, the seed sequence of the standard is specified exactly, so every build gets one stream.
 */
[[nodiscard]] std::mt19937 getRandomSource(const uint64_t seed)
{
    // both halves of the seed enter, two seeds with the same low half differ
    std::seed_seq seedSequence{static_cast<uint32_t>(seed & 0xFFFFFFFF),
                               static_cast<uint32_t>(seed >> 32)};
    return std::mt19937(seedSequence);
}

/*
 * Get the quotient rounded towards negative infinity, a position left of the map must land in a cell of the border.
 */
[[nodiscard]] int32_t getFloorDivision(const int32_t value, const int32_t divisor)
{
    // C++ rounds towards zero
    const int32_t quotient = value / divisor;
    if (value % divisor != 0 && value < 0) {
        return quotient - 1;
    }
    return quotient;
}

/*
 * Get the index of a cell in the tables of the map, the rows follow each other.
 */
[[nodiscard]] size_t getCellIndex(const int32_t column, const int32_t row)
{
    // the product is formed in the size type, a cast of the product of int would widen it after an overflow
    return static_cast<size_t>(row) * static_cast<size_t>(ArenaSettings::MAP_COLUMN_COUNT)
           + static_cast<size_t>(column);
}

/*
 * Get the unit step of a direction on the horizontal axis, a diagonal moves on both axes.
 */
[[nodiscard]] int32_t getDirectionStepX(const ArenaDefinitions::DirectionType directionType)
{
    // steps by direction number, north is towards row zero
    static const std::array<int32_t, 9> stepXs = {0, 0, 1, 1, 1, 0, -1, -1, -1};
    const size_t index = ArenaDefinitions::fromDirectionType(directionType);
    if (index >= stepXs.size()) {
        return 0;
    }

    // expose the step
    return stepXs.at(index);
}

/*
 * Get the unit step of a direction on the vertical axis, a diagonal moves on both axes.
 */
[[nodiscard]] int32_t getDirectionStepY(const ArenaDefinitions::DirectionType directionType)
{
    // steps by direction number, north is towards row zero
    static const std::array<int32_t, 9> stepYs = {0, -1, -1, 0, 1, 1, 1, 0, -1};
    const size_t index = ArenaDefinitions::fromDirectionType(directionType);
    if (index >= stepYs.size()) {
        return 0;
    }

    // expose the step
    return stepYs.at(index);
}

/*
 * Get the direction of a step on both axes, unknown for no step.
 */
[[nodiscard]] ArenaDefinitions::DirectionType getStepDirection(const int32_t stepX,
                                                               const int32_t stepY)
{
    // rows of the table rise south, its columns east
    static const std::array<ArenaDefinitions::DirectionType, 9> directionTypes
        = {ArenaDefinitions::DirectionType::NORTH_WEST,
           ArenaDefinitions::DirectionType::NORTH,
           ArenaDefinitions::DirectionType::NORTH_EAST,
           ArenaDefinitions::DirectionType::WEST,
           ArenaDefinitions::DirectionType::UNKNOWN,
           ArenaDefinitions::DirectionType::EAST,
           ArenaDefinitions::DirectionType::SOUTH_WEST,
           ArenaDefinitions::DirectionType::SOUTH,
           ArenaDefinitions::DirectionType::SOUTH_EAST};
    if (stepX < -1 || stepX > 1 || stepY < -1 || stepY > 1) {
        return ArenaDefinitions::DirectionType::UNKNOWN;
    }
    const size_t index = static_cast<size_t>(stepY + 1) * 3 + static_cast<size_t>(stepX + 1);

    // expose the direction
    return directionTypes.at(index);
}

/*
 * Get the squared distance of two points, the squares are 64 bits wide because 32 bits overflow at 46341 units.
 */
[[nodiscard]] int64_t getSquaredDistance(const int32_t firstX,
                                         const int32_t firstY,
                                         const int32_t secondX,
                                         const int32_t secondY)
{
    // widen before the subtraction and the square
    const int64_t differenceX = static_cast<int64_t>(firstX) - static_cast<int64_t>(secondX);
    const int64_t differenceY = static_cast<int64_t>(firstY) - static_cast<int64_t>(secondY);

    // expose the square of the distance
    return differenceX * differenceX + differenceY * differenceY;
}

/*
 * Get whether a point lies within the radius of a segment, every product is 64 bits wide and exact.
 */
[[nodiscard]] bool getNearSegment(const int32_t pointX,
                                  const int32_t pointY,
                                  const int32_t startX,
                                  const int32_t startY,
                                  const int32_t endX,
                                  const int32_t endY,
                                  const int32_t radius)
{
    // compare against the square of the radius
    const int64_t radiusSquare = static_cast<int64_t>(radius) * static_cast<int64_t>(radius);
    const int64_t segmentX = static_cast<int64_t>(endX) - static_cast<int64_t>(startX);
    const int64_t segmentY = static_cast<int64_t>(endY) - static_cast<int64_t>(startY);
    const int64_t pointOffsetX = static_cast<int64_t>(pointX) - static_cast<int64_t>(startX);
    const int64_t pointOffsetY = static_cast<int64_t>(pointY) - static_cast<int64_t>(startY);
    const int64_t segmentSquare = segmentX * segmentX + segmentY * segmentY;

    // a segment of no length is a point
    if (segmentSquare == 0) {
        return getSquaredDistance(pointX, pointY, startX, startY) <= radiusSquare;
    }

    // the nearest point is an end of the segment or the projection of the point
    const int64_t projection = pointOffsetX * segmentX + pointOffsetY * segmentY;
    if (projection <= 0) {
        return getSquaredDistance(pointX, pointY, startX, startY) <= radiusSquare;
    }
    if (projection >= segmentSquare) {
        return getSquaredDistance(pointX, pointY, endX, endY) <= radiusSquare;
    }

    // the cross product over the segment length is the distance to the line, compared squared without a division
    const int64_t cross = pointOffsetX * segmentY - pointOffsetY * segmentX;
    return cross * cross <= radiusSquare * segmentSquare;
}

/*
 * Append an unsigned integer of the byte size in network byte order.
 */
void appendNumber(std::vector<uint8_t> &bytes, const uint64_t value, const size_t size)
{
    // most significant byte first
    for (size_t index = 0; index < size; ++index) {
        bytes.push_back(static_cast<uint8_t>((value >> (8 * (size - 1 - index))) & 0xFF));
    }
}

} // namespace

World::World(const uint64_t seed)
    : seed(seed)
    , tick(0)
    , random(getRandomSource(seed))
    , walls()
    , entities()
    , releasedEntityIds()
{
    // build the walls and the pickups
    this->buildMap();
}

uint16_t World::addPlayer()
{
    // room must have a seat and an entity
    if (this->getPlayerCount() >= ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM
        || this->entities.size() >= ArenaSettings::MAXIMUM_ENTITY_COUNT) {
        return 0;
    }

    // an id must be free
    const uint16_t entityId = this->getFreeEntityId();
    if (entityId == 0) {
        return 0;
    }

    // spawn on a free floor cell, facing one of the eight directions
    Entity entity;
    entity.entityId = entityId;
    entity.entityKindType = ArenaDefinitions::EntityKindType::PLAYER;
    this->getSpawnPosition(entity.positionX, entity.positionY);
    entity.directionType = ArenaDefinitions::toDirectionType(
        static_cast<uint8_t>(1 + this->random() % 8));
    entity.health = ArenaSettings::PLAYER_HEALTH;
    entity.entityFlags = ArenaDefinitions::ENTITY_ALIVE;
    this->releasedEntityIds.erase(entityId);
    this->entities[entityId] = entity;

    // player is added successfully
    return entityId;
}

bool World::removePlayer(const uint16_t entityId)
{
    // entity must be a player
    const std::map<uint16_t, Entity>::const_iterator &iterator = this->entities.find(entityId);
    if (iterator == this->entities.cend()
        || iterator->second.entityKindType != ArenaDefinitions::EntityKindType::PLAYER) {
        return false;
    }

    // the id returns after the reuse delay
    this->removeEntity(entityId, this->tick);

    // player is removed successfully
    return true;
}

void World::step(const std::vector<PlayerInput> &playerInputs)
{
    // this step ends at the next tick
    const uint64_t stepTick = this->tick + 1;

    // the firing and hit flags last one tick
    std::for_each(this->entities.begin(),
                  this->entities.end(),
                  [](std::pair<const uint16_t, Entity> &entityPair) {
                      entityPair.second.entityFlags = static_cast<uint8_t>(
                          entityPair.second.entityFlags
                          & static_cast<uint8_t>(
                              ~(ArenaDefinitions::ENTITY_FIRING | ArenaDefinitions::ENTITY_HIT)));
                  });

    // run the phases in their order
    this->stepInputs(playerInputs);
    this->stepProjectiles(stepTick);
    this->stepHits(stepTick);
    this->stepPickups();
    this->stepTimers(stepTick);
    this->tick = stepTick;

    // freed ids whose delay passed return
    std::vector<uint16_t> returnedIds;
    std::for_each(this->releasedEntityIds.cbegin(),
                  this->releasedEntityIds.cend(),
                  [this, &returnedIds](const std::pair<const uint16_t, uint64_t> &releasedId) {
                      if (releasedId.second <= this->tick) {
                          returnedIds.push_back(releasedId.first);
                      }
                  });
    std::for_each(returnedIds.cbegin(), returnedIds.cend(), [this](const uint16_t returnedId) {
        this->releasedEntityIds.erase(returnedId);
    });
}

Entity World::getMovedPlayer(const Entity &entity, const uint8_t inputFlags) const
{
    // the axes of the input, opposite keys cancel
    int32_t stepX = 0;
    int32_t stepY = 0;
    if ((inputFlags & ArenaDefinitions::INPUT_LEFT) != 0) {
        --stepX;
    }
    if ((inputFlags & ArenaDefinitions::INPUT_RIGHT) != 0) {
        ++stepX;
    }
    if ((inputFlags & ArenaDefinitions::INPUT_UP) != 0) {
        --stepY;
    }
    if ((inputFlags & ArenaDefinitions::INPUT_DOWN) != 0) {
        ++stepY;
    }

    // a player without a move keeps its facing
    Entity movedEntity = entity;
    if (stepX == 0 && stepY == 0) {
        return movedEntity;
    }
    movedEntity.directionType = getStepDirection(stepX, stepY);

    // an axis that would enter a wall keeps its position, so the player slides along the wall
    const int32_t distanceX = stepX * ArenaSettings::PLAYER_SPEED;
    if (stepX != 0
        && this->getPlayerFits(movedEntity.positionX + distanceX, movedEntity.positionY)) {
        movedEntity.positionX += distanceX;
    }
    const int32_t distanceY = stepY * ArenaSettings::PLAYER_SPEED;
    if (stepY != 0
        && this->getPlayerFits(movedEntity.positionX, movedEntity.positionY + distanceY)) {
        movedEntity.positionY += distanceY;
    }

    // expose the moved player
    return movedEntity;
}

uint64_t World::getTick() const
{
    // expose the ticks run
    return this->tick;
}

uint64_t World::getSeed() const
{
    // expose the seed
    return this->seed;
}

const std::map<uint16_t, Entity> &World::getEntities() const
{
    // expose the entities
    return this->entities;
}

bool World::getEntity(const uint16_t entityId, Entity &entity) const
{
    // entity must exist
    const std::map<uint16_t, Entity>::const_iterator &iterator = this->entities.find(entityId);
    if (iterator == this->entities.cend()) {
        return false;
    }

    // expose a copy
    entity = iterator->second;
    return true;
}

size_t World::getPlayerCount() const
{
    // count the players
    return static_cast<size_t>(
        std::count_if(this->entities.cbegin(),
                      this->entities.cend(),
                      [](const std::pair<const uint16_t, Entity> &entityPair) {
                          return entityPair.second.entityKindType
                                 == ArenaDefinitions::EntityKindType::PLAYER;
                      }));
}

bool World::getWall(const int32_t column, const int32_t row) const
{
    // the outside of the map is a wall
    if (column < 0 || column >= ArenaSettings::MAP_COLUMN_COUNT || row < 0
        || row >= ArenaSettings::MAP_ROW_COUNT) {
        return true;
    }

    // expose the cell, the rows follow each other
    return this->walls.at(getCellIndex(column, row)) != 0;
}

bool World::getLineOfSight(const int32_t fromX,
                           const int32_t fromY,
                           const int32_t toX,
                           const int32_t toY) const
{
    // walk the cells from one point to the other
    return this->getPathClear(getFloorDivision(fromX, ArenaSettings::CELL_SIZE),
                              getFloorDivision(fromY, ArenaSettings::CELL_SIZE),
                              getFloorDivision(toX, ArenaSettings::CELL_SIZE),
                              getFloorDivision(toY, ArenaSettings::CELL_SIZE));
}

uint32_t World::getChecksum() const
{
    // the tick first, then every entity by rising id with every field in network byte order
    std::vector<uint8_t> bytes;
    appendNumber(bytes, this->tick, 8);
    std::for_each(this->entities.cbegin(),
                  this->entities.cend(),
                  [&bytes](const std::pair<const uint16_t, Entity> &entityPair) {
                      const Entity &entity = entityPair.second;
                      appendNumber(bytes, entity.entityId, 2);
                      appendNumber(bytes,
                                   ArenaDefinitions::fromEntityKindType(entity.entityKindType),
                                   1);
                      appendNumber(bytes, static_cast<uint32_t>(entity.positionX), 4);
                      appendNumber(bytes, static_cast<uint32_t>(entity.positionY), 4);
                      appendNumber(bytes,
                                   ArenaDefinitions::fromDirectionType(entity.directionType),
                                   1);
                      appendNumber(bytes, static_cast<uint32_t>(entity.health), 4);
                      appendNumber(bytes, entity.ownerId, 2);
                      appendNumber(bytes, entity.timerTicks, 4);
                      appendNumber(bytes, entity.cooldownTicks, 4);
                      appendNumber(bytes, entity.score, 4);
                      appendNumber(bytes, entity.entityFlags, 1);
                  });

    // expose the checksum
    return CRC32::getCRC32(bytes.data(), bytes.size());
}

std::vector<ArenaMessages::EntityState> World::getEntityStates() const
{
    // the map walks in rising id order
    std::vector<ArenaMessages::EntityState> entityStates;
    std::for_each(this->entities.cbegin(),
                  this->entities.cend(),
                  [&entityStates](const std::pair<const uint16_t, Entity> &entityPair) {
                      entityStates.push_back(getEntityState(entityPair.second));
                  });

    // expose the states
    return entityStates;
}

ArenaMessages::EntityState World::getEntityState(const Entity &entity)
{
    // positions are quantised, the health of a player fits one byte
    ArenaMessages::EntityState entityState;
    entityState.entityId = entity.entityId;
    entityState.entityKindType = entity.entityKindType;
    entityState.positionX = ArenaMessages::getQuantisedPosition(entity.positionX);
    entityState.positionY = ArenaMessages::getQuantisedPosition(entity.positionY);
    entityState.directionType = entity.directionType;
    entityState.health = static_cast<uint8_t>(std::clamp<int32_t>(entity.health, 0, 255));
    entityState.entityFlags = entity.entityFlags;

    // expose the state
    return entityState;
}

void World::buildMap()
{
    // roll maps from the same stream until every floor cell is reachable
    static constexpr uint32_t maximumAttempts = 64;
    bool reachable = false;
    for (uint32_t attempt = 0; attempt < maximumAttempts && !reachable; ++attempt) {
        this->buildBorder();
        this->buildSegments();
        reachable = this->getReachable();
    }

    // the border alone is connected, a stream that failed every roll still gives a map
    if (!reachable) {
        this->buildBorder();
    }

    // pickups on floor cells
    this->buildPickups();
}

void World::buildBorder()
{
    // floor everywhere, then the first and last row and column
    this->walls.assign(getCellIndex(0, ArenaSettings::MAP_ROW_COUNT), 0);
    for (int32_t column = 0; column < ArenaSettings::MAP_COLUMN_COUNT; ++column) {
        this->walls.at(static_cast<size_t>(column)) = 1;
        this->walls.at(getCellIndex(column, ArenaSettings::MAP_ROW_COUNT - 1)) = 1;
    }
    for (int32_t row = 0; row < ArenaSettings::MAP_ROW_COUNT; ++row) {
        this->walls.at(getCellIndex(0, row)) = 1;
        this->walls.at(getCellIndex(ArenaSettings::MAP_COLUMN_COUNT - 1, row)) = 1;
    }
}

void World::buildSegments()
{
    // straight segments inside the border, the raw output of the random source taken modulo
    for (uint32_t segment = 0; segment < ArenaSettings::WALL_SEGMENT_COUNT; ++segment) {
        const int32_t startColumn = 1
                                    + static_cast<int32_t>(this->random()
                                                           % static_cast<uint32_t>(
                                                               ArenaSettings::MAP_COLUMN_COUNT - 2));
        const int32_t startRow = 1
                                 + static_cast<int32_t>(
                                     this->random()
                                     % static_cast<uint32_t>(ArenaSettings::MAP_ROW_COUNT - 2));
        const bool horizontal = this->random() % 2 == 0;
        const int32_t length = 1
                               + static_cast<int32_t>(this->random()
                                                      % ArenaSettings::WALL_SEGMENT_SIZE);

        // cells that would leave the interior are cut off
        for (int32_t index = 0; index < length; ++index) {
            const int32_t column = horizontal ? startColumn + index : startColumn;
            const int32_t row = horizontal ? startRow : startRow + index;
            if (column < ArenaSettings::MAP_COLUMN_COUNT - 1
                && row < ArenaSettings::MAP_ROW_COUNT - 1) {
                this->walls.at(getCellIndex(column, row)) = 1;
            }
        }
    }
}

void World::buildPickups()
{
    // one draw per pickup, the first free floor cell at or after the drawn cell
    const size_t cellCount = this->walls.size();
    for (uint32_t pickup = 0; pickup < ArenaSettings::PICKUP_COUNT; ++pickup) {
        const size_t start = this->random() % cellCount;
        for (size_t offset = 0; offset < cellCount; ++offset) {
            // cell must be floor without a pickup
            const size_t index = (start + offset) % cellCount;
            const int32_t column = static_cast<int32_t>(index) % ArenaSettings::MAP_COLUMN_COUNT;
            const int32_t row = static_cast<int32_t>(index) / ArenaSettings::MAP_COLUMN_COUNT;
            const int32_t centreX = column * ArenaSettings::CELL_SIZE
                                    + ArenaSettings::CELL_SIZE / 2;
            const int32_t centreY = row * ArenaSettings::CELL_SIZE + ArenaSettings::CELL_SIZE / 2;
            const bool pickupHere
                = std::any_of(this->entities.cbegin(),
                              this->entities.cend(),
                              [centreX,
                               centreY](const std::pair<const uint16_t, Entity> &entityPair) {
                                  return entityPair.second.positionX == centreX
                                         && entityPair.second.positionY == centreY;
                              });
            if (this->getWall(column, row) || pickupHere) {
                continue;
            }

            // place the pickup, it is available
            Entity entity;
            entity.entityId = static_cast<uint16_t>(pickup + 1);
            entity.entityKindType = ArenaDefinitions::EntityKindType::PICKUP;
            entity.positionX = centreX;
            entity.positionY = centreY;
            entity.directionType = ArenaDefinitions::DirectionType::NORTH;
            entity.entityFlags = ArenaDefinitions::ENTITY_ALIVE;
            this->entities[entity.entityId] = entity;
            break;
        }
    }
}

bool World::getReachable() const
{
    // flood fill from the first floor cell over the four neighbours
    std::vector<uint8_t> reached(this->walls.size(), 0);
    std::vector<size_t> pendingCells;
    size_t floorCount = 0;
    for (size_t index = 0; index < this->walls.size(); ++index) {
        if (this->walls.at(index) == 0) {
            ++floorCount;
            if (pendingCells.empty()) {
                pendingCells.push_back(index);
                reached.at(index) = 1;
            }
        }
    }
    size_t reachedCount = 0;
    static const std::array<int32_t, 4> offsetColumns = {1, -1, 0, 0};
    static const std::array<int32_t, 4> offsetRows = {0, 0, 1, -1};
    while (!pendingCells.empty()) {
        // take a cell and queue its unvisited floor neighbours
        const size_t index = pendingCells.back();
        pendingCells.pop_back();
        ++reachedCount;
        const int32_t column = static_cast<int32_t>(index) % ArenaSettings::MAP_COLUMN_COUNT;
        const int32_t row = static_cast<int32_t>(index) / ArenaSettings::MAP_COLUMN_COUNT;
        for (size_t side = 0; side < offsetColumns.size(); ++side) {
            const int32_t nextColumn = column + offsetColumns.at(side);
            const int32_t nextRow = row + offsetRows.at(side);
            const size_t nextIndex = getCellIndex(nextColumn, nextRow);
            if (!this->getWall(nextColumn, nextRow) && reached.at(nextIndex) == 0) {
                reached.at(nextIndex) = 1;
                pendingCells.push_back(nextIndex);
            }
        }
    }

    // map must have floor and the fill must have reached all of it
    return floorCount > 0 && reachedCount == floorCount;
}

uint16_t World::getFreeEntityId() const
{
    // walk both maps by rising id
    std::map<uint16_t, Entity>::const_iterator entityIterator = this->entities.cbegin();
    std::map<uint16_t, uint64_t>::const_iterator releasedIterator = this->releasedEntityIds.cbegin();
    uint32_t entityId = 1;
    while (entityId <= std::numeric_limits<uint16_t>::max()) {
        // skip the ids below the candidate
        while (entityIterator != this->entities.cend() && entityIterator->first < entityId) {
            ++entityIterator;
        }
        while (releasedIterator != this->releasedEntityIds.cend()
               && releasedIterator->first < entityId) {
            ++releasedIterator;
        }

        // id must be unused and past its reuse delay
        const bool used = entityIterator != this->entities.cend()
                          && entityIterator->first == entityId;
        const bool waiting = releasedIterator != this->releasedEntityIds.cend()
                             && releasedIterator->first == entityId
                             && releasedIterator->second > this->tick;
        if (!used && !waiting) {
            return static_cast<uint16_t>(entityId);
        }
        ++entityId;
    }

    // no id is free
    return 0;
}

void World::getSpawnPosition(int32_t &positionX, int32_t &positionY)
{
    // cells of the pickups and of the living players are taken
    const size_t cellCount = this->walls.size();
    std::vector<uint8_t> occupied(cellCount, 0);
    std::for_each(this->entities.cbegin(),
                  this->entities.cend(),
                  [this, &occupied](const std::pair<const uint16_t, Entity> &entityPair) {
                      const Entity &entity = entityPair.second;
                      const bool pickup = entity.entityKindType
                                          == ArenaDefinitions::EntityKindType::PICKUP;
                      const bool livingPlayer = entity.entityKindType
                                                    == ArenaDefinitions::EntityKindType::PLAYER
                                                && (entity.entityFlags
                                                    & ArenaDefinitions::ENTITY_ALIVE)
                                                       != 0;
                      const int32_t column = getFloorDivision(entity.positionX,
                                                              ArenaSettings::CELL_SIZE);
                      const int32_t row = getFloorDivision(entity.positionY,
                                                           ArenaSettings::CELL_SIZE);
                      if ((pickup || livingPlayer) && !this->getWall(column, row)) {
                          occupied.at(getCellIndex(column, row)) = 1;
                      }
                  });

    // first free floor cell at or after the drawn cell, one draw per spawn
    const size_t start = this->random() % cellCount;
    size_t chosen = cellCount;
    for (size_t offset = 0; offset < cellCount && chosen == cellCount; ++offset) {
        const size_t index = (start + offset) % cellCount;
        if (this->walls.at(index) == 0 && occupied.at(index) == 0) {
            chosen = index;
        }
    }

    // a crowded map falls back to any floor cell
    for (size_t offset = 0; offset < cellCount && chosen == cellCount; ++offset) {
        const size_t index = (start + offset) % cellCount;
        if (this->walls.at(index) == 0) {
            chosen = index;
        }
    }

    // expose the centre of the cell
    const int32_t chosenColumn = static_cast<int32_t>(chosen) % ArenaSettings::MAP_COLUMN_COUNT;
    const int32_t chosenRow = static_cast<int32_t>(chosen) / ArenaSettings::MAP_COLUMN_COUNT;
    positionX = chosenColumn * ArenaSettings::CELL_SIZE + ArenaSettings::CELL_SIZE / 2;
    positionY = chosenRow * ArenaSettings::CELL_SIZE + ArenaSettings::CELL_SIZE / 2;
}

bool World::getPathClear(const int32_t fromColumn,
                         const int32_t fromRow,
                         const int32_t toColumn,
                         const int32_t toRow) const
{
    // integer Bresenham over the cells
    const int32_t deltaColumn = std::abs(toColumn - fromColumn);
    const int32_t deltaRow = -std::abs(toRow - fromRow);
    const int32_t stepColumn = fromColumn < toColumn ? 1 : -1;
    const int32_t stepRow = fromRow < toRow ? 1 : -1;
    int32_t error = deltaColumn + deltaRow;
    int32_t column = fromColumn;
    int32_t row = fromRow;
    while (column != toColumn || row != toRow) {
        // every cell on the way must be floor
        if (this->getWall(column, row)) {
            return false;
        }

        // next cell of the line
        const int32_t doubleError = 2 * error;
        int32_t nextColumn = column;
        int32_t nextRow = row;
        if (doubleError >= deltaRow) {
            error += deltaRow;
            nextColumn += stepColumn;
        }
        if (doubleError <= deltaColumn) {
            error += deltaColumn;
            nextRow += stepRow;
        }

        // a diagonal step between two wall cells is a corner that nothing squeezes through
        if (nextColumn != column && nextRow != row && this->getWall(nextColumn, row)
            && this->getWall(column, nextRow)) {
            return false;
        }
        column = nextColumn;
        row = nextRow;
    }

    // the last cell must be floor too
    return !this->getWall(toColumn, toRow);
}

bool World::getMoveClear(const int32_t fromX,
                         const int32_t fromY,
                         const int32_t toX,
                         const int32_t toY) const
{
    // the cells of both ends must be floor
    const int32_t fromColumn = getFloorDivision(fromX, ArenaSettings::CELL_SIZE);
    const int32_t fromRow = getFloorDivision(fromY, ArenaSettings::CELL_SIZE);
    const int32_t toColumn = getFloorDivision(toX, ArenaSettings::CELL_SIZE);
    const int32_t toRow = getFloorDivision(toY, ArenaSettings::CELL_SIZE);
    if (this->getWall(fromColumn, fromRow) || this->getWall(toColumn, toRow)) {
        return false;
    }

    // a move within a column or a row crosses no third cell
    if (fromColumn == toColumn || fromRow == toRow) {
        return true;
    }

    // get the distances to the borders of the next column and row
    const int64_t cellSize = ArenaSettings::CELL_SIZE;
    const int64_t columnDistance = (toColumn > fromColumn)
                                       ? static_cast<int64_t>(toColumn) * cellSize - fromX
                                       : fromX - static_cast<int64_t>(fromColumn) * cellSize;
    const int64_t rowDistance = (toRow > fromRow)
                                    ? static_cast<int64_t>(toRow) * cellSize - fromY
                                    : fromY - static_cast<int64_t>(fromRow) * cellSize;

    // a move through the corner point is blocked by two walls only
    const int64_t moveX = std::abs(static_cast<int64_t>(toX) - static_cast<int64_t>(fromX));
    const int64_t moveY = std::abs(static_cast<int64_t>(toY) - static_cast<int64_t>(fromY));
    const int64_t columnTime = columnDistance * moveY;
    const int64_t rowTime = rowDistance * moveX;
    if (columnTime == rowTime) {
        return !(this->getWall(toColumn, fromRow) && this->getWall(fromColumn, toRow));
    }

    // the side cell that the move crosses must be floor
    if (columnTime < rowTime) {
        return !this->getWall(toColumn, fromRow);
    }
    return !this->getWall(fromColumn, toRow);
}

bool World::getPlayerFits(const int32_t positionX, const int32_t positionY) const
{
    // the four corners of the player box must stand on floor
    static constexpr std::array<int32_t, 2> corners = {-1, 1};
    return std::none_of(
        corners.cbegin(), corners.cend(), [this, positionX, positionY](const int32_t cornerX) {
            return std::any_of(corners.cbegin(),
                               corners.cend(),
                               [this, positionX, positionY, cornerX](const int32_t cornerY) {
                                   return this->getWall(
                                       getFloorDivision(positionX
                                                            + cornerX * ArenaSettings::PLAYER_RADIUS,
                                                        ArenaSettings::CELL_SIZE),
                                       getFloorDivision(positionY
                                                            + cornerY * ArenaSettings::PLAYER_RADIUS,
                                                        ArenaSettings::CELL_SIZE));
                               });
        });
}

size_t World::getProjectileCount(const uint16_t ownerId) const
{
    // count the projectiles of the owner
    return static_cast<size_t>(
        std::count_if(this->entities.cbegin(),
                      this->entities.cend(),
                      [ownerId](const std::pair<const uint16_t, Entity> &entityPair) {
                          return entityPair.second.entityKindType
                                     == ArenaDefinitions::EntityKindType::PROJECTILE
                                 && entityPair.second.ownerId == ownerId;
                      }));
}

void World::removeEntity(const uint16_t entityId, const uint64_t stepTick)
{
    // the id waits for the reuse delay, so no client applies an old delta to a new entity
    this->entities.erase(entityId);
    this->releasedEntityIds[entityId] = stepTick + ArenaSettings::ENTITY_ID_REUSE_TICKS;
}

uint16_t World::getHitPlayerId(const Entity &projectile) const
{
    // the projectile flew a segment in this tick, the end alone could miss a player in the middle
    const int32_t startX = projectile.positionX
                           - getDirectionStepX(projectile.directionType)
                                 * ArenaSettings::PROJECTILE_SPEED;
    const int32_t startY = projectile.positionY
                           - getDirectionStepY(projectile.directionType)
                                 * ArenaSettings::PROJECTILE_SPEED;
    const int64_t segmentX = static_cast<int64_t>(projectile.positionX) - startX;
    const int64_t segmentY = static_cast<int64_t>(projectile.positionY) - startY;

    // find the nearest player on the way
    uint16_t hitPlayerId = 0;
    int64_t hitProjection = 0;
    std::for_each(this->entities.cbegin(),
                  this->entities.cend(),
                  [&projectile, startX, startY, segmentX, segmentY, &hitPlayerId, &hitProjection](
                      const std::pair<const uint16_t, Entity> &entityPair) {
                      // player must live, must not be the owner and must be near the segment
                      const Entity &player = entityPair.second;
                      if (player.entityKindType != ArenaDefinitions::EntityKindType::PLAYER
                          || (player.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0
                          || player.entityId == projectile.ownerId
                          || !getNearSegment(player.positionX,
                                             player.positionY,
                                             startX,
                                             startY,
                                             projectile.positionX,
                                             projectile.positionY,
                                             ArenaSettings::HIT_RADIUS)) {
                          return;
                      }

                      // keep the lower id on a tie
                      const int64_t projection = (static_cast<int64_t>(player.positionX) - startX)
                                                     * segmentX
                                                 + (static_cast<int64_t>(player.positionY) - startY)
                                                       * segmentY;
                      if (hitPlayerId == 0 || projection < hitProjection) {
                          hitPlayerId = entityPair.first;
                          hitProjection = projection;
                      }
                  });

    // expose the player
    return hitPlayerId;
}

uint16_t World::getPickupPlayerId(const Entity &pickup) const
{
    // first living player below full health within the pickup radius
    static constexpr int64_t radiusSquare = static_cast<int64_t>(ArenaSettings::PICKUP_RADIUS)
                                            * static_cast<int64_t>(ArenaSettings::PICKUP_RADIUS);
    const std::map<uint16_t, Entity>::const_iterator &iterator
        = std::find_if(this->entities.cbegin(),
                       this->entities.cend(),
                       [&pickup](const std::pair<const uint16_t, Entity> &entityPair) {
                           const Entity &player = entityPair.second;
                           return player.entityKindType == ArenaDefinitions::EntityKindType::PLAYER
                                  && (player.entityFlags & ArenaDefinitions::ENTITY_ALIVE) != 0
                                  && player.health < ArenaSettings::PLAYER_HEALTH
                                  && getSquaredDistance(player.positionX,
                                                        player.positionY,
                                                        pickup.positionX,
                                                        pickup.positionY)
                                         <= radiusSquare;
                       });
    if (iterator == this->entities.cend()) {
        return 0;
    }

    // expose the player
    return iterator->first;
}

void World::applyHit(const uint16_t playerId, const uint16_t ownerId)
{
    // damage and the hit flag
    Entity &player = this->entities.at(playerId);
    player.health -= ArenaSettings::PROJECTILE_DAMAGE;
    player.entityFlags |= ArenaDefinitions::ENTITY_HIT;

    // a dead player waits for its respawn, the step of its death counts as the first tick
    if (player.health <= 0) {
        player.health = 0;
        player.entityFlags = static_cast<uint8_t>(
            player.entityFlags & static_cast<uint8_t>(~ArenaDefinitions::ENTITY_ALIVE));
        player.timerTicks = ArenaSettings::RESPAWN_DELAY_TICKS;
    }

    // the owner scores when it is still in the room
    const std::map<uint16_t, Entity>::iterator &iterator = this->entities.find(ownerId);
    if (iterator != this->entities.end()
        && iterator->second.entityKindType == ArenaDefinitions::EntityKindType::PLAYER) {
        ++iterator->second.score;
    }
}

bool World::fireProjectile(const Entity &player)
{
    // the room must hold one more entity and have a free id
    if (this->entities.size() >= ArenaSettings::MAXIMUM_ENTITY_COUNT) {
        return false;
    }
    const uint16_t entityId = this->getFreeEntityId();
    if (entityId == 0) {
        return false;
    }

    // the projectile starts at the player and flies where it faces
    Entity projectile;
    projectile.entityId = entityId;
    projectile.entityKindType = ArenaDefinitions::EntityKindType::PROJECTILE;
    projectile.positionX = player.positionX;
    projectile.positionY = player.positionY;
    projectile.directionType = player.directionType;
    projectile.ownerId = player.entityId;
    projectile.timerTicks = ArenaSettings::PROJECTILE_LIFETIME_TICKS;
    projectile.entityFlags = ArenaDefinitions::ENTITY_ALIVE;
    this->releasedEntityIds.erase(entityId);
    this->entities[entityId] = projectile;

    // projectile is fired successfully
    return true;
}

void World::stepInputs(const std::vector<PlayerInput> &playerInputs)
{
    // one input per player, the first one counts, taken in rising entity id order
    std::map<uint16_t, PlayerInput> inputsByPlayer;
    std::for_each(playerInputs.cbegin(),
                  playerInputs.cend(),
                  [&inputsByPlayer](const PlayerInput &playerInput) {
                      inputsByPlayer.emplace(playerInput.entityId, playerInput);
                  });

    // apply them
    std::for_each(inputsByPlayer.cbegin(),
                  inputsByPlayer.cend(),
                  [this](const std::pair<const uint16_t, PlayerInput> &inputPair) {
                      // player must be alive
                      const std::map<uint16_t, Entity>::iterator &iterator = this->entities.find(
                          inputPair.first);
                      if (iterator == this->entities.end()
                          || iterator->second.entityKindType
                                 != ArenaDefinitions::EntityKindType::PLAYER
                          || (iterator->second.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0) {
                          return;
                      }

                      // move and face with the rule that the prediction of the client uses too
                      const uint8_t inputFlags = inputPair.second.inputFlags
                                                 & ArenaDefinitions::INPUT_FLAG_MASK;
                      const Entity movedEntity = this->getMovedPlayer(iterator->second, inputFlags);
                      iterator->second.positionX = movedEntity.positionX;
                      iterator->second.positionY = movedEntity.positionY;
                      iterator->second.directionType = movedEntity.directionType;

                      // fire after the cooldown with a limited number of projectiles in flight
                      if ((inputFlags & ArenaDefinitions::INPUT_FIRE) == 0
                          || iterator->second.cooldownTicks != 0
                          || this->getProjectileCount(inputPair.first)
                                 >= ArenaSettings::MAXIMUM_PROJECTILES_PER_PLAYER
                          || !this->fireProjectile(iterator->second)) {
                          return;
                      }
                      iterator->second.cooldownTicks = ArenaSettings::FIRE_COOLDOWN_TICKS;
                      iterator->second.entityFlags |= ArenaDefinitions::ENTITY_FIRING;
                  });
}

void World::stepProjectiles(const uint64_t stepTick)
{
    // projectiles by rising id, every cell on the way is checked, so a projectile never skips a wall
    std::vector<uint16_t> endedIds;
    std::for_each(this->entities.begin(),
                  this->entities.end(),
                  [this, &endedIds](std::pair<const uint16_t, Entity> &entityPair) {
                      Entity &projectile = entityPair.second;
                      if (projectile.entityKindType
                          != ArenaDefinitions::EntityKindType::PROJECTILE) {
                          return;
                      }

                      // a projectile that meets a wall ends
                      const int32_t nextX = projectile.positionX
                                            + getDirectionStepX(projectile.directionType)
                                                  * ArenaSettings::PROJECTILE_SPEED;
                      const int32_t nextY = projectile.positionY
                                            + getDirectionStepY(projectile.directionType)
                                                  * ArenaSettings::PROJECTILE_SPEED;
                      if (!this->getMoveClear(projectile.positionX,
                                              projectile.positionY,
                                              nextX,
                                              nextY)) {
                          endedIds.push_back(entityPair.first);
                          return;
                      }
                      projectile.positionX = nextX;
                      projectile.positionY = nextY;
                  });

    // ended projectiles are gone
    std::for_each(endedIds.cbegin(), endedIds.cend(), [this, stepTick](const uint16_t endedId) {
        this->removeEntity(endedId, stepTick);
    });
}

void World::stepHits(const uint64_t stepTick)
{
    // projectiles by rising id
    std::vector<uint16_t> projectileIds;
    std::for_each(this->entities.cbegin(),
                  this->entities.cend(),
                  [&projectileIds](const std::pair<const uint16_t, Entity> &entityPair) {
                      if (entityPair.second.entityKindType
                          == ArenaDefinitions::EntityKindType::PROJECTILE) {
                          projectileIds.push_back(entityPair.first);
                      }
                  });

    // a projectile that hits a player is spent
    std::for_each(projectileIds.cbegin(),
                  projectileIds.cend(),
                  [this, stepTick](const uint16_t projectileId) {
                      const Entity projectile = this->entities.at(projectileId);
                      const uint16_t playerId = this->getHitPlayerId(projectile);
                      if (playerId == 0) {
                          return;
                      }
                      this->applyHit(playerId, projectile.ownerId);
                      this->removeEntity(projectileId, stepTick);
                  });
}

void World::stepPickups()
{
    // available pickups by rising id
    std::for_each(this->entities.begin(),
                  this->entities.end(),
                  [this](std::pair<const uint16_t, Entity> &entityPair) {
                      Entity &pickup = entityPair.second;
                      if (pickup.entityKindType != ArenaDefinitions::EntityKindType::PICKUP
                          || (pickup.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0) {
                          return;
                      }

                      // a player below full health takes it
                      const uint16_t playerId = this->getPickupPlayerId(pickup);
                      if (playerId == 0) {
                          return;
                      }

                      // the health is capped, the pickup waits for its return
                      Entity &player = this->entities.at(playerId);
                      player.health = std::min(ArenaSettings::PLAYER_HEALTH,
                                               player.health + ArenaSettings::PICKUP_HEALTH);
                      pickup.entityFlags = static_cast<uint8_t>(
                          pickup.entityFlags
                          & static_cast<uint8_t>(~ArenaDefinitions::ENTITY_ALIVE));
                      pickup.timerTicks = ArenaSettings::PICKUP_RESPAWN_TICKS;
                  });
}

void World::stepTimers(const uint64_t stepTick)
{
    // every entity by rising id, the respawns draw from the random source in that order
    std::vector<uint16_t> endedIds;
    std::for_each(this->entities.begin(),
                  this->entities.end(),
                  [this, &endedIds](std::pair<const uint16_t, Entity> &entityPair) {
                      Entity &entity = entityPair.second;
                      const bool alive = (entity.entityFlags & ArenaDefinitions::ENTITY_ALIVE) != 0;
                      if (entity.entityKindType == ArenaDefinitions::EntityKindType::PLAYER) {
                          // cooldown of the weapon
                          if (entity.cooldownTicks > 0) {
                              --entity.cooldownTicks;
                          }

                          // the dead come back with full health on a free cell
                          if (!alive && entity.timerTicks > 0) {
                              --entity.timerTicks;
                              if (entity.timerTicks == 0) {
                                  this->getSpawnPosition(entity.positionX, entity.positionY);
                                  entity.health = ArenaSettings::PLAYER_HEALTH;
                                  entity.cooldownTicks = 0;
                                  entity.entityFlags |= ArenaDefinitions::ENTITY_ALIVE;
                              }
                          }
                      } else if (entity.entityKindType
                                 == ArenaDefinitions::EntityKindType::PROJECTILE) {
                          // a projectile that hit nothing ends after its lifetime
                          if (entity.timerTicks > 0) {
                              --entity.timerTicks;
                          }
                          if (entity.timerTicks == 0) {
                              endedIds.push_back(entityPair.first);
                          }
                      } else if (entity.entityKindType == ArenaDefinitions::EntityKindType::PICKUP
                                 && !alive && entity.timerTicks > 0) {
                          // a taken pickup returns
                          --entity.timerTicks;
                          if (entity.timerTicks == 0) {
                              entity.entityFlags |= ArenaDefinitions::ENTITY_ALIVE;
                          }
                      }
                  });

    // ended projectiles are gone
    std::for_each(endedIds.cbegin(), endedIds.cend(), [this, stepTick](const uint16_t endedId) {
        this->removeEntity(endedId, stepTick);
    });
}

} // namespace netcom::World
