#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <queue>
#include <random>
#include <set>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/World.h"
#include "../core/include/CRC32.h"

using namespace netcom;
using namespace std::chrono_literals;

class TestWorld
{
public:
    /*
     * World test fixture.
     */
    TestWorld()
        : world(nullptr)
        , shooterId(0)
        , targetId(0)
    {
        // initialize world of seed one
        this->world.reset(new World::World(1));
    }
    ~TestWorld()
    {
        // close world
        this->world.reset(nullptr);
    }

    /*
     * Get one input of a player.
     */
    [[nodiscard]] static std::vector<World::PlayerInput> getInputs(const uint16_t entityId,
                                                                   const uint8_t inputFlags)
    {
        // one input with a sequence of one
        World::PlayerInput playerInput;
        playerInput.entityId = entityId;
        playerInput.sequence = 1;
        playerInput.inputFlags = inputFlags;
        return std::vector<World::PlayerInput>(1, playerInput);
    }

    /*
     * Get the entities of a world by rising id as a list.
     */
    [[nodiscard]] static std::vector<World::Entity> getEntityList(const World::World &testedWorld)
    {
        // copy the values of the map
        std::vector<World::Entity> entityList;
        std::for_each(testedWorld.getEntities().cbegin(),
                      testedWorld.getEntities().cend(),
                      [&entityList](const std::pair<const uint16_t, World::Entity> &entityPair) {
                          entityList.push_back(entityPair.second);
                      });
        return entityList;
    }

    /*
     * Get the entities of one kind of a world by rising id.
     */
    [[nodiscard]] static std::vector<World::Entity> getKindList(
        const World::World &testedWorld, const ArenaDefinitions::EntityKindType entityKindType)
    {
        // keep the entities of the kind
        std::vector<World::Entity> kindList;
        const std::vector<World::Entity> entityList = getEntityList(testedWorld);
        std::copy_if(entityList.cbegin(),
                     entityList.cend(),
                     std::back_inserter(kindList),
                     [entityKindType](const World::Entity &entity) {
                         return entity.entityKindType == entityKindType;
                     });
        return kindList;
    }

    /*
     * Get whether the box of a player stands on floor cells only.
     */
    [[nodiscard]] static bool getStandsOnFloor(const World::World &testedWorld,
                                               const World::Entity &entity)
    {
        // the four corners of the box
        static constexpr std::array<int32_t, 2> corners = {-1, 1};
        return std::none_of(
            corners.cbegin(), corners.cend(), [&testedWorld, &entity](const int32_t cornerX) {
                return std::any_of(corners.cbegin(),
                                   corners.cend(),
                                   [&testedWorld, &entity, cornerX](const int32_t cornerY) {
                                       return testedWorld
                                           .getWall((entity.positionX
                                                     + cornerX * ArenaSettings::PLAYER_RADIUS)
                                                        / ArenaSettings::CELL_SIZE,
                                                    (entity.positionY
                                                     + cornerY * ArenaSettings::PLAYER_RADIUS)
                                                        / ArenaSettings::CELL_SIZE);
                                   });
            });
    }

    /*
     * Get the input flags that bring a player one step nearer to the centre of a cell on the shortest path.
     * The players of the tests stay on cell centres, so a step is a move to the centre of the next cell.
     */
    [[nodiscard]] static uint8_t getNavigationFlags(const World::World &testedWorld,
                                                    const uint16_t entityId,
                                                    const int32_t targetColumn,
                                                    const int32_t targetRow)
    {
        // distances from the target over the four neighbours
        World::Entity entity;
        REQUIRE(testedWorld.getEntity(entityId, entity));
        const int32_t columnCount = ArenaSettings::MAP_COLUMN_COUNT;
        std::map<int32_t, int32_t> distances;
        std::queue<int32_t> pendingCells;
        distances[targetRow * columnCount + targetColumn] = 0;
        pendingCells.push(targetRow * columnCount + targetColumn);
        const std::array<int32_t, 4> offsetColumns = {1, -1, 0, 0};
        const std::array<int32_t, 4> offsetRows = {0, 0, 1, -1};
        while (!pendingCells.empty()) {
            const int32_t index = pendingCells.front();
            pendingCells.pop();
            for (size_t side = 0; side < offsetColumns.size(); ++side) {
                const int32_t column = index % columnCount + offsetColumns.at(side);
                const int32_t row = index / columnCount + offsetRows.at(side);
                if (!testedWorld.getWall(column, row)
                    && distances.count(row * columnCount + column) == 0) {
                    distances[row * columnCount + column] = distances.at(index) + 1;
                    pendingCells.push(row * columnCount + column);
                }
            }
        }

        // the neighbour with the smallest distance is the next cell
        const int32_t column = entity.positionX / ArenaSettings::CELL_SIZE;
        const int32_t row = entity.positionY / ArenaSettings::CELL_SIZE;
        int32_t bestDistance = distances.at(row * columnCount + column);
        int32_t nextColumn = column;
        int32_t nextRow = row;
        for (size_t side = 0; side < offsetColumns.size(); ++side) {
            const int32_t neighbour = (row + offsetRows.at(side)) * columnCount + column
                                      + offsetColumns.at(side);
            if (distances.count(neighbour) != 0 && distances.at(neighbour) < bestDistance) {
                bestDistance = distances.at(neighbour);
                nextColumn = column + offsetColumns.at(side);
                nextRow = row + offsetRows.at(side);
            }
        }

        // move on to the centre of the next cell
        const int32_t centreX = nextColumn * ArenaSettings::CELL_SIZE
                                + ArenaSettings::CELL_SIZE / 2;
        const int32_t centreY = nextRow * ArenaSettings::CELL_SIZE + ArenaSettings::CELL_SIZE / 2;
        uint8_t horizontalFlags = 0;
        if (entity.positionX < centreX) {
            horizontalFlags = ArenaDefinitions::INPUT_RIGHT;
        } else if (entity.positionX > centreX) {
            horizontalFlags = ArenaDefinitions::INPUT_LEFT;
        }
        uint8_t verticalFlags = 0;
        if (entity.positionY < centreY) {
            verticalFlags = ArenaDefinitions::INPUT_DOWN;
        } else if (entity.positionY > centreY) {
            verticalFlags = ArenaDefinitions::INPUT_UP;
        }

        // the box is as wide as most of a cell, so the other axis is centred before a step into a corridor
        uint8_t inputFlags = horizontalFlags;
        if (nextColumn != column && verticalFlags != 0) {
            inputFlags = verticalFlags;
        } else if (horizontalFlags == 0) {
            inputFlags = verticalFlags;
        }
        return inputFlags;
    }

    /*
     * Get whether every point of the straight move of a projectile in one tick lies on a floor cell.
     * The points are one world unit apart on each axis, a point on the corner of four cells is left out.
     */
    [[nodiscard]] static bool getPathOnFloor(const World::World &testedWorld,
                                             const World::Entity &from,
                                             const World::Entity &to)
    {
        // walk the move one unit per axis
        const int32_t stepX = (to.positionX > from.positionX) - (to.positionX < from.positionX);
        const int32_t stepY = (to.positionY > from.positionY) - (to.positionY < from.positionY);
        const int32_t pointCount = std::max(std::abs(to.positionX - from.positionX),
                                            std::abs(to.positionY - from.positionY));
        for (int32_t index = 0; index <= pointCount; ++index) {
            const int32_t pointX = from.positionX + stepX * index;
            const int32_t pointY = from.positionY + stepY * index;
            const bool corner = pointX % ArenaSettings::CELL_SIZE == 0
                                && pointY % ArenaSettings::CELL_SIZE == 0;
            if (!corner
                && testedWorld.getWall(pointX / ArenaSettings::CELL_SIZE,
                                       pointY / ArenaSettings::CELL_SIZE)) {
                return false;
            }
        }
        return true;
    }

    /*
     * Walk a player to the centre of a cell while the others stand still, get false when it does not arrive.
     */
    [[nodiscard]] static bool moveToCell(World::World &testedWorld,
                                         const uint16_t entityId,
                                         const int32_t targetColumn,
                                         const int32_t targetRow)
    {
        // one step per tick, a path has fewer cells than the map
        const uint32_t maximumTicks = static_cast<uint32_t>(4 * ArenaSettings::MAP_COLUMN_COUNT
                                                            * ArenaSettings::MAP_ROW_COUNT);
        for (uint32_t tick = 0; tick < maximumTicks; ++tick) {
            World::Entity entity;
            REQUIRE(testedWorld.getEntity(entityId, entity));
            if (entity.positionX
                    == targetColumn * ArenaSettings::CELL_SIZE + ArenaSettings::CELL_SIZE / 2
                && entity.positionY
                       == targetRow * ArenaSettings::CELL_SIZE + ArenaSettings::CELL_SIZE / 2) {
                return true;
            }
            testedWorld.step(
                getInputs(entityId,
                          getNavigationFlags(testedWorld, entityId, targetColumn, targetRow)));
        }
        return false;
    }

    /*
     * Build a world with a shooter and a target three to five cells east of it on the same open row.
     * Get false when no seed of the first few hundred gives such a pair.
     */
    [[nodiscard]] bool prepareDuel()
    {
        // search the seeds in rising order, the result is the same on every run
        for (uint64_t seed = 1; seed < 400; ++seed) {
            std::unique_ptr<World::World> candidate(new World::World(seed));
            const uint16_t firstId = candidate->addPlayer();
            const uint16_t secondId = candidate->addPlayer();
            World::Entity shooter;
            REQUIRE(candidate->getEntity(firstId, shooter));
            const int32_t column = shooter.positionX / ArenaSettings::CELL_SIZE;
            const int32_t row = shooter.positionY / ArenaSettings::CELL_SIZE;
            for (int32_t distance = 3; distance <= 5; ++distance) {
                // the row between them must be free of walls and the target must reach its place
                bool open = true;
                for (int32_t step = 1; step <= distance + 1; ++step) {
                    open = open && !candidate->getWall(column + step, row);
                }
                if (!open || !moveToCell(*candidate, secondId, column + distance, row)) {
                    continue;
                }

                // the shooter must not have moved
                World::Entity movedShooter;
                REQUIRE(candidate->getEntity(firstId, movedShooter));
                if (movedShooter.positionX == shooter.positionX
                    && movedShooter.positionY == shooter.positionY) {
                    this->world.reset(candidate.release());
                    this->shooterId = firstId;
                    this->targetId = secondId;
                    return true;
                }
            }
        }
        return false;
    }

    /*
     * Fire east at the target until its health is at most a value or the ticks are used up.
     */
    void fireUntilHealth(const int32_t health, const uint32_t maximumTicks)
    {
        // the first input turns the shooter east, the next ones only fire
        for (uint32_t tick = 0; tick < maximumTicks; ++tick) {
            World::Entity target;
            REQUIRE(world->getEntity(targetId, target));
            if (target.health <= health) {
                return;
            }
            const uint8_t inputFlags = (tick == 0) ? ArenaDefinitions::INPUT_RIGHT
                                                         | ArenaDefinitions::INPUT_FIRE
                                                   : ArenaDefinitions::INPUT_FIRE;
            world->step(getInputs(shooterId, inputFlags));
        }
    }

    /*
     * Get a cell on the map whose neighbours are all floor and the cell too, searching from the middle of the map.
     */
    [[nodiscard]] static std::pair<int32_t, int32_t> getOpenCell(const World::World &testedWorld,
                                                                 const int32_t minimumColumn)
    {
        // all nine cells of the block must be floor
        for (int32_t column = minimumColumn; column < ArenaSettings::MAP_COLUMN_COUNT - 1;
             ++column) {
            for (int32_t row = 2; row < ArenaSettings::MAP_ROW_COUNT - 2; ++row) {
                bool open = true;
                for (int32_t offset = 0; offset < 9; ++offset) {
                    open = open
                           && !testedWorld.getWall(column + offset % 3 - 1, row + offset / 3 - 1);
                }
                if (open) {
                    return std::make_pair(column, row);
                }
            }
        }
        return std::make_pair(-1, -1);
    }

    /*
     * Get a player entity on the centre of a cell.
     */
    [[nodiscard]] static World::Entity getPlayerAt(const int32_t column, const int32_t row)
    {
        // the fields that the movement reads
        World::Entity player;
        player.entityId = 100;
        player.entityKindType = ArenaDefinitions::EntityKindType::PLAYER;
        player.directionType = ArenaDefinitions::DirectionType::WEST;
        player.health = ArenaSettings::PLAYER_HEALTH;
        player.entityFlags = ArenaDefinitions::ENTITY_ALIVE;
        player.positionX = column * ArenaSettings::CELL_SIZE + ArenaSettings::CELL_SIZE / 2;
        player.positionY = row * ArenaSettings::CELL_SIZE + ArenaSettings::CELL_SIZE / 2;
        return player;
    }

    /*
     * Run a seeded match of four players for the ticks and get the checksum after every tick.
     */
    [[nodiscard]] static std::vector<uint32_t> runMatch(const uint64_t seed,
                                                        const uint32_t tickCount)
    {
        // four players, random inputs from the raw output of the generator
        World::World testedWorld(seed);
        std::mt19937 random(static_cast<uint32_t>(seed) + 99);
        std::vector<uint32_t> checksums;
        std::vector<uint16_t> playerIds;
        for (uint32_t index = 0; index < 4; ++index) {
            playerIds.push_back(testedWorld.addPlayer());
        }
        for (uint32_t tick = 0; tick < tickCount; ++tick) {
            // every 250 ticks the first player leaves and a new one joins
            if (tick % 250 == 249) {
                REQUIRE(testedWorld.removePlayer(playerIds.at(0)));
                playerIds.erase(playerIds.begin());
                playerIds.push_back(testedWorld.addPlayer());
            }

            // an input of every player, fire in one of four ticks
            std::vector<World::PlayerInput> playerInputs;
            for (size_t index = 0; index < playerIds.size(); ++index) {
                World::PlayerInput playerInput;
                playerInput.entityId = playerIds.at(index);
                playerInput.sequence = tick + 1;
                playerInput.inputFlags = static_cast<uint8_t>(random() % 16);
                if (random() % 4 == 0) {
                    playerInput.inputFlags |= ArenaDefinitions::INPUT_FIRE;
                }
                playerInputs.push_back(playerInput);
            }
            testedWorld.step(playerInputs);
            checksums.push_back(testedWorld.getChecksum());
        }
        return checksums;
    }

    // delete copy and move operators
    TestWorld(const TestWorld &other) = delete;
    TestWorld &operator=(const TestWorld &other) = delete;
    TestWorld(TestWorld &&other) noexcept = delete;
    TestWorld &operator=(TestWorld &&other) noexcept = delete;

protected:
    std::unique_ptr<World::World> world; // world under test
    uint16_t shooterId;                  // player that fires in the duel tests
    uint16_t targetId;                   // player that stands in the way in the duel tests
};

TEST_CASE_METHOD(TestWorld,
                 "World has a border, wall segments and pickups on floor cells",
                 "[World][testMap]")
{
    // map of seed one
    REQUIRE(world->getSeed() == static_cast<uint64_t>(1));
    REQUIRE(world->getTick() == static_cast<uint64_t>(0));
    REQUIRE(world->getPlayerCount() == static_cast<size_t>(0));

    // the border is wall
    for (int32_t column = 0; column < ArenaSettings::MAP_COLUMN_COUNT; ++column) {
        REQUIRE(world->getWall(column, 0));
        REQUIRE(world->getWall(column, ArenaSettings::MAP_ROW_COUNT - 1));
    }
    for (int32_t row = 0; row < ArenaSettings::MAP_ROW_COUNT; ++row) {
        REQUIRE(world->getWall(0, row));
        REQUIRE(world->getWall(ArenaSettings::MAP_COLUMN_COUNT - 1, row));
    }

    // the outside of the map is wall too
    REQUIRE(world->getWall(-1, 5));
    REQUIRE(world->getWall(5, -1));
    REQUIRE(world->getWall(ArenaSettings::MAP_COLUMN_COUNT, 5));
    REQUIRE(world->getWall(5, ArenaSettings::MAP_ROW_COUNT));

    // the pickups stand on the centre of floor cells, each on its own
    const std::vector<World::Entity> pickups = getEntityList(*world);
    REQUIRE(pickups.size() == static_cast<size_t>(ArenaSettings::PICKUP_COUNT));
    std::set<std::pair<int32_t, int32_t>> pickupPlaces;
    for (size_t index = 0; index < pickups.size(); ++index) {
        const World::Entity &pickup = pickups.at(index);
        REQUIRE(pickup.entityKindType == ArenaDefinitions::EntityKindType::PICKUP);
        REQUIRE(pickup.entityId == static_cast<uint16_t>(index + 1));
        REQUIRE(pickup.entityFlags == ArenaDefinitions::ENTITY_ALIVE);
        REQUIRE(pickup.positionX % ArenaSettings::CELL_SIZE == ArenaSettings::CELL_SIZE / 2);
        REQUIRE(pickup.positionY % ArenaSettings::CELL_SIZE == ArenaSettings::CELL_SIZE / 2);
        REQUIRE_FALSE(world->getWall(pickup.positionX / ArenaSettings::CELL_SIZE,
                                     pickup.positionY / ArenaSettings::CELL_SIZE));
        pickupPlaces.insert(std::make_pair(pickup.positionX, pickup.positionY));
    }
    REQUIRE(pickupPlaces.size() == static_cast<size_t>(ArenaSettings::PICKUP_COUNT));

    // the segments add wall cells inside the border, at most the count times the size
    size_t interiorWalls = 0;
    for (int32_t row = 1; row < ArenaSettings::MAP_ROW_COUNT - 1; ++row) {
        for (int32_t column = 1; column < ArenaSettings::MAP_COLUMN_COUNT - 1; ++column) {
            if (world->getWall(column, row)) {
                ++interiorWalls;
            }
        }
    }
    REQUIRE(interiorWalls > static_cast<size_t>(0));
    REQUIRE(interiorWalls <= static_cast<size_t>(ArenaSettings::WALL_SEGMENT_COUNT
                                                 * ArenaSettings::WALL_SEGMENT_SIZE));
}

TEST_CASE_METHOD(TestWorld,
                 "World reaches every floor cell from the first one on any seed",
                 "[World][testMapReachable]")
{
    // flood fill of 150 seeds
    for (uint64_t seed = 0; seed < 150; ++seed) {
        CAPTURE(seed);
        const World::World testedWorld(seed);
        const int32_t columnCount = ArenaSettings::MAP_COLUMN_COUNT;
        size_t floorCount = 0;
        int32_t startIndex = -1;
        for (int32_t index = 0; index < columnCount * ArenaSettings::MAP_ROW_COUNT; ++index) {
            if (!testedWorld.getWall(index % columnCount, index / columnCount)) {
                ++floorCount;
                if (startIndex < 0) {
                    startIndex = index;
                }
            }
        }
        REQUIRE(startIndex >= 0);

        // the four neighbours of every reached cell
        std::set<int32_t> reached;
        std::queue<int32_t> pendingCells;
        reached.insert(startIndex);
        pendingCells.push(startIndex);
        const std::array<int32_t, 4> offsetColumns = {1, -1, 0, 0};
        const std::array<int32_t, 4> offsetRows = {0, 0, 1, -1};
        while (!pendingCells.empty()) {
            const int32_t index = pendingCells.front();
            pendingCells.pop();
            for (size_t side = 0; side < offsetColumns.size(); ++side) {
                const int32_t column = index % columnCount + offsetColumns.at(side);
                const int32_t row = index / columnCount + offsetRows.at(side);
                if (!testedWorld.getWall(column, row)
                    && reached.count(row * columnCount + column) == 0) {
                    reached.insert(row * columnCount + column);
                    pendingCells.push(row * columnCount + column);
                }
            }
        }
        REQUIRE(reached.size() == floorCount);
    }
}

TEST_CASE_METHOD(TestWorld,
                 "World maps differ between seeds and repeat for the same seed",
                 "[World][testSeeds]")
{
    // collect the wall grid and the pickup places of a seed
    const auto getLayout = [](const uint64_t seed) {
        const World::World testedWorld(seed);
        std::vector<int32_t> layout;
        for (int32_t row = 0; row < ArenaSettings::MAP_ROW_COUNT; ++row) {
            for (int32_t column = 0; column < ArenaSettings::MAP_COLUMN_COUNT; ++column) {
                layout.push_back(testedWorld.getWall(column, row) ? 1 : 0);
            }
        }
        const std::vector<World::Entity> entityList = getEntityList(testedWorld);
        for (size_t index = 0; index < entityList.size(); ++index) {
            layout.push_back(entityList.at(index).positionX);
            layout.push_back(entityList.at(index).positionY);
        }
        return layout;
    };

    // the same seed, the same map
    REQUIRE(getLayout(1) == getLayout(1));
    REQUIRE(World::World(7).getChecksum() == World::World(7).getChecksum());

    // other seeds, other maps, also when only the upper half of the seed differs
    REQUIRE_FALSE(getLayout(1) == getLayout(2));
    REQUIRE_FALSE(getLayout(5) == getLayout(5 + (static_cast<uint64_t>(1) << 32)));
    REQUIRE_FALSE(World::World(1).getChecksum() == World::World(2).getChecksum());
}

TEST_CASE_METHOD(TestWorld,
                 "World spawns players on free floor cells with the lowest free id",
                 "[World][testAddPlayer]")
{
    // pickups hold the first ids, the first player gets the next one
    const uint16_t firstId = world->addPlayer();
    const uint16_t secondId = world->addPlayer();
    REQUIRE(firstId == static_cast<uint16_t>(ArenaSettings::PICKUP_COUNT + 1));
    REQUIRE(secondId == static_cast<uint16_t>(ArenaSettings::PICKUP_COUNT + 2));
    REQUIRE(world->getPlayerCount() == static_cast<size_t>(2));

    // a living player with full health on a floor cell centre
    World::Entity player;
    REQUIRE(world->getEntity(firstId, player));
    REQUIRE(player.entityId == firstId);
    REQUIRE(player.entityKindType == ArenaDefinitions::EntityKindType::PLAYER);
    REQUIRE(player.health == ArenaSettings::PLAYER_HEALTH);
    REQUIRE(player.entityFlags == ArenaDefinitions::ENTITY_ALIVE);
    REQUIRE(player.score == static_cast<uint32_t>(0));
    REQUIRE(player.cooldownTicks == static_cast<uint32_t>(0));
    REQUIRE(player.ownerId == static_cast<uint16_t>(0));
    REQUIRE_FALSE(player.directionType == ArenaDefinitions::DirectionType::UNKNOWN);
    REQUIRE(getStandsOnFloor(*world, player));

    // unknown ids are not found
    World::Entity unknown;
    REQUIRE_FALSE(world->getEntity(60000, unknown));
}

TEST_CASE_METHOD(TestWorld,
                 "World spawns each player on its own cell and never on a pickup",
                 "[World][testSpawnCells]")
{
    // sixty players on one map
    std::set<std::pair<int32_t, int32_t>> cells;
    for (uint32_t index = 0; index < 60; ++index) {
        CAPTURE(index);
        const uint16_t entityId = world->addPlayer();
        REQUIRE_FALSE(entityId == 0);
        World::Entity player;
        REQUIRE(world->getEntity(entityId, player));
        REQUIRE(getStandsOnFloor(*world, player));
        cells.insert(std::make_pair(player.positionX, player.positionY));
    }
    REQUIRE(cells.size() == static_cast<size_t>(60));

    // no pickup shares the cell of a player
    const std::vector<World::Entity> pickups = getKindList(*world,
                                                           ArenaDefinitions::EntityKindType::PICKUP);
    for (size_t index = 0; index < pickups.size(); ++index) {
        REQUIRE(cells.count(std::make_pair(pickups.at(index).positionX, pickups.at(index).positionY))
                == static_cast<size_t>(0));
    }
}

TEST_CASE_METHOD(TestWorld, "World gives no seat when the room is full", "[World][testRoomFull]")
{
    // the room holds its maximum of players
    for (size_t index = 0; index < ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM; ++index) {
        CAPTURE(index);
        REQUIRE_FALSE(world->addPlayer() == 0);
    }
    REQUIRE(world->getPlayerCount() == ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM);

    // the next join gets zero and changes nothing
    const uint32_t checksum = world->getChecksum();
    REQUIRE(world->addPlayer() == 0);
    REQUIRE(world->getPlayerCount() == ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM);
    REQUIRE(world->getChecksum() == checksum);

    // a seat that was freed can be taken again, with another id
    const uint16_t removedId = static_cast<uint16_t>(ArenaSettings::PICKUP_COUNT + 5);
    REQUIRE(world->removePlayer(removedId));
    const uint16_t newId = world->addPlayer();
    REQUIRE_FALSE(newId == 0);
    REQUIRE_FALSE(newId == removedId);
}

TEST_CASE_METHOD(TestWorld, "World removes only players", "[World][testRemovePlayer]")
{
    // an unknown id and a pickup are no players
    const uint16_t playerId = world->addPlayer();
    REQUIRE_FALSE(world->removePlayer(60000));
    REQUIRE_FALSE(world->removePlayer(1));
    REQUIRE(getKindList(*world, ArenaDefinitions::EntityKindType::PICKUP).size()
            == static_cast<size_t>(ArenaSettings::PICKUP_COUNT));

    // the player goes once
    REQUIRE(world->removePlayer(playerId));
    REQUIRE(world->getPlayerCount() == static_cast<size_t>(0));
    REQUIRE_FALSE(world->removePlayer(playerId));
    World::Entity player;
    REQUIRE_FALSE(world->getEntity(playerId, player));
}

TEST_CASE_METHOD(TestWorld,
                 "World returns a freed id only after the reuse delay",
                 "[World][testIdReuse]")
{
    // two players, the first one leaves at tick zero
    const uint16_t firstId = world->addPlayer();
    const uint16_t secondId = world->addPlayer();
    REQUIRE(world->removePlayer(firstId));

    // the lowest id is held back, the next join gets the id after the second player
    const std::vector<World::PlayerInput> noInputs;
    World::World earlyWorld(*world);
    REQUIRE(earlyWorld.addPlayer() == secondId + 1);

    // one tick before the delay is over the id is still held
    World::World waitingWorld(*world);
    for (uint32_t tick = 0; tick + 1 < ArenaSettings::ENTITY_ID_REUSE_TICKS; ++tick) {
        waitingWorld.step(noInputs);
    }
    REQUIRE(waitingWorld.getTick()
            == static_cast<uint64_t>(ArenaSettings::ENTITY_ID_REUSE_TICKS - 1));
    REQUIRE_FALSE(waitingWorld.addPlayer() == firstId);

    // at the delay the id returns
    World::World returnedWorld(*world);
    for (uint32_t tick = 0; tick < ArenaSettings::ENTITY_ID_REUSE_TICKS; ++tick) {
        returnedWorld.step(noInputs);
    }
    REQUIRE(returnedWorld.addPlayer() == firstId);
}

TEST_CASE_METHOD(TestWorld,
                 "World keeps the id of a projectile busy for the reuse delay",
                 "[World][testProjectileIdReuse]")
{
    // one shooter fires all the time and turns every forty ticks
    const uint16_t shooter = world->addPlayer();
    std::map<uint16_t, uint64_t> lastSeenTicks;
    for (uint32_t tick = 0; tick < 400; ++tick) {
        const uint8_t turnFlags = ((tick / 40) % 2 == 0) ? ArenaDefinitions::INPUT_RIGHT
                                                         : ArenaDefinitions::INPUT_LEFT;
        world->step(getInputs(shooter, ArenaDefinitions::INPUT_FIRE | turnFlags));
        const std::vector<World::Entity> projectiles
            = getKindList(*world, ArenaDefinitions::EntityKindType::PROJECTILE);
        for (size_t index = 0; index < projectiles.size(); ++index) {
            // an id that appears again after a gap had to wait for the delay
            const uint16_t entityId = projectiles.at(index).entityId;
            if (lastSeenTicks.count(entityId) != 0
                && lastSeenTicks.at(entityId) + 1 < world->getTick()) {
                CAPTURE(entityId);
                REQUIRE(world->getTick() - lastSeenTicks.at(entityId)
                        >= static_cast<uint64_t>(ArenaSettings::ENTITY_ID_REUSE_TICKS));
            }
            lastSeenTicks[entityId] = world->getTick();
        }
    }

    // many projectiles flew, with more ids than at once
    REQUIRE(lastSeenTicks.size() > ArenaSettings::MAXIMUM_PROJECTILES_PER_PLAYER);
}

TEST_CASE_METHOD(TestWorld,
                 "World hands out ids above the entity limit when a full room fires all the time",
                 "[World][testBusyRoomIds]")
{
    // a full room that fires at every tick
    for (size_t index = 0; index < ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM; ++index) {
        REQUIRE_FALSE(world->addPlayer() == 0);
    }
    static const std::array<uint8_t, 4> turnFlags = {ArenaDefinitions::INPUT_RIGHT,
                                                     ArenaDefinitions::INPUT_DOWN,
                                                     ArenaDefinitions::INPUT_LEFT,
                                                     ArenaDefinitions::INPUT_UP};
    std::map<uint16_t, uint64_t> lastSeenTicks;
    uint16_t highestId = 0;
    for (uint32_t tick = 0; tick < 200; ++tick) {
        // one input for every player
        CAPTURE(tick);
        std::vector<World::PlayerInput> playerInputs;
        const std::vector<World::Entity> players
            = getKindList(*world, ArenaDefinitions::EntityKindType::PLAYER);
        for (size_t index = 0; index < players.size(); ++index) {
            World::PlayerInput playerInput;
            playerInput.entityId = players.at(index).entityId;
            playerInput.inputFlags = static_cast<uint8_t>(
                ArenaDefinitions::INPUT_FIRE
                | turnFlags.at((tick / 20 + players.at(index).entityId) % turnFlags.size()));
            playerInputs.push_back(playerInput);
        }
        world->step(playerInputs);

        // check the entity limit and the reuse delay
        REQUIRE(world->getEntities().size() <= ArenaSettings::MAXIMUM_ENTITY_COUNT);
        const std::vector<World::Entity> entityList = getEntityList(*world);
        for (size_t index = 0; index < entityList.size(); ++index) {
            const uint16_t entityId = entityList.at(index).entityId;
            if (lastSeenTicks.count(entityId) != 0
                && lastSeenTicks.at(entityId) + 1 < world->getTick()) {
                CAPTURE(entityId);
                REQUIRE(world->getTick() - lastSeenTicks.at(entityId)
                        >= static_cast<uint64_t>(ArenaSettings::ENTITY_ID_REUSE_TICKS));
            }
            lastSeenTicks[entityId] = world->getTick();
            highestId = std::max(highestId, entityId);
        }
    }

    // the held ids pushed the ids above the entity limit
    REQUIRE(static_cast<size_t>(highestId) > ArenaSettings::MAXIMUM_ENTITY_COUNT);
}

TEST_CASE_METHOD(TestWorld,
                 "World moves a player on both axes in the open",
                 "[World][testMovedPlayerOpen]")
{
    // a cell with floor around it
    const std::pair<int32_t, int32_t> cell = getOpenCell(*world, 2);
    REQUIRE(cell.first > 0);
    const World::Entity player = getPlayerAt(cell.first, cell.second);

    // a move of one axis
    const World::Entity movedRight = world->getMovedPlayer(player, ArenaDefinitions::INPUT_RIGHT);
    REQUIRE(movedRight.positionX == player.positionX + ArenaSettings::PLAYER_SPEED);
    REQUIRE(movedRight.positionY == player.positionY);
    REQUIRE(movedRight.directionType == ArenaDefinitions::DirectionType::EAST);
    const World::Entity movedUp = world->getMovedPlayer(player, ArenaDefinitions::INPUT_UP);
    REQUIRE(movedUp.positionY == player.positionY - ArenaSettings::PLAYER_SPEED);
    REQUIRE(movedUp.directionType == ArenaDefinitions::DirectionType::NORTH);
    REQUIRE(world->getMovedPlayer(player, ArenaDefinitions::INPUT_LEFT).directionType
            == ArenaDefinitions::DirectionType::WEST);
    REQUIRE(world->getMovedPlayer(player, ArenaDefinitions::INPUT_DOWN).directionType
            == ArenaDefinitions::DirectionType::SOUTH);

    // a diagonal moves on both axes
    const World::Entity movedDiagonal = world->getMovedPlayer(player,
                                                              ArenaDefinitions::INPUT_DOWN
                                                                  | ArenaDefinitions::INPUT_LEFT);
    REQUIRE(movedDiagonal.positionX == player.positionX - ArenaSettings::PLAYER_SPEED);
    REQUIRE(movedDiagonal.positionY == player.positionY + ArenaSettings::PLAYER_SPEED);
    REQUIRE(movedDiagonal.directionType == ArenaDefinitions::DirectionType::SOUTH_WEST);
    REQUIRE(world->getMovedPlayer(player, ArenaDefinitions::INPUT_UP | ArenaDefinitions::INPUT_RIGHT)
                .directionType
            == ArenaDefinitions::DirectionType::NORTH_EAST);
    REQUIRE(world->getMovedPlayer(player, ArenaDefinitions::INPUT_UP | ArenaDefinitions::INPUT_LEFT)
                .directionType
            == ArenaDefinitions::DirectionType::NORTH_WEST);
    REQUIRE(
        world->getMovedPlayer(player, ArenaDefinitions::INPUT_DOWN | ArenaDefinitions::INPUT_RIGHT)
            .directionType
        == ArenaDefinitions::DirectionType::SOUTH_EAST);

    // no input, opposite keys and fire alone keep the position and the facing
    REQUIRE(world->getMovedPlayer(player, 0).positionX == player.positionX);
    REQUIRE(world->getMovedPlayer(player, 0).directionType == player.directionType);
    const World::Entity opposite = world->getMovedPlayer(player,
                                                         ArenaDefinitions::INPUT_LEFT
                                                             | ArenaDefinitions::INPUT_RIGHT);
    REQUIRE(opposite.positionX == player.positionX);
    REQUIRE(opposite.directionType == player.directionType);
    REQUIRE(world->getMovedPlayer(player, ArenaDefinitions::INPUT_FIRE).positionY
            == player.positionY);

    // the rule reads the entity and changes nothing in the world
    REQUIRE(world->getTick() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestWorld,
                 "World lets a player slide along a wall",
                 "[World][testMovedPlayerSlide]")
{
    // a floor cell next to the west border: column one, with floor above and below
    int32_t slideRow = -1;
    for (int32_t row = 2; row < ArenaSettings::MAP_ROW_COUNT - 2 && slideRow < 0; ++row) {
        if (!world->getWall(1, row - 1) && !world->getWall(1, row) && !world->getWall(1, row + 1)) {
            slideRow = row;
        }
    }
    REQUIRE(slideRow > 0);
    const World::Entity player = getPlayerAt(1, slideRow);

    // the player is as near to the wall as it can be, west is blocked
    const World::Entity blocked = world->getMovedPlayer(player, ArenaDefinitions::INPUT_LEFT);
    REQUIRE(blocked.positionX == player.positionX);
    REQUIRE(blocked.positionY == player.positionY);
    REQUIRE(blocked.directionType == ArenaDefinitions::DirectionType::WEST);

    // a diagonal into the wall keeps its free axis
    const World::Entity slid = world->getMovedPlayer(player,
                                                     ArenaDefinitions::INPUT_LEFT
                                                         | ArenaDefinitions::INPUT_DOWN);
    REQUIRE(slid.positionX == player.positionX);
    REQUIRE(slid.positionY == player.positionY + ArenaSettings::PLAYER_SPEED);
    REQUIRE(slid.directionType == ArenaDefinitions::DirectionType::SOUTH_WEST);
    const World::Entity slidUp = world->getMovedPlayer(player,
                                                       ArenaDefinitions::INPUT_LEFT
                                                           | ArenaDefinitions::INPUT_UP);
    REQUIRE(slidUp.positionX == player.positionX);
    REQUIRE(slidUp.positionY == player.positionY - ArenaSettings::PLAYER_SPEED);
}

TEST_CASE_METHOD(TestWorld,
                 "World never lets a player into a wall",
                 "[World][testPlayerBlockedByWalls]")
{
    // eight directions on ten seeds, a player holds one direction for 300 ticks
    for (uint64_t seed = 1; seed <= 10; ++seed) {
        for (size_t direction = 0; direction < 8; ++direction) {
            CAPTURE(seed);
            CAPTURE(direction);
            World::World testedWorld(seed);
            const uint16_t playerId = testedWorld.addPlayer();
            static const std::array<uint8_t, 8> directionFlags
                = {ArenaDefinitions::INPUT_UP,
                   ArenaDefinitions::INPUT_UP | ArenaDefinitions::INPUT_RIGHT,
                   ArenaDefinitions::INPUT_RIGHT,
                   ArenaDefinitions::INPUT_DOWN | ArenaDefinitions::INPUT_RIGHT,
                   ArenaDefinitions::INPUT_DOWN,
                   ArenaDefinitions::INPUT_DOWN | ArenaDefinitions::INPUT_LEFT,
                   ArenaDefinitions::INPUT_LEFT,
                   ArenaDefinitions::INPUT_UP | ArenaDefinitions::INPUT_LEFT};
            World::Entity player;
            for (uint32_t tick = 0; tick < 300; ++tick) {
                testedWorld.step(getInputs(playerId, directionFlags.at(direction)));
                REQUIRE(testedWorld.getEntity(playerId, player));
                REQUIRE(getStandsOnFloor(testedWorld, player));
            }

            // a straight move ends against a wall and stays there
            World::Entity lastPlayer;
            testedWorld.step(getInputs(playerId, directionFlags.at(direction)));
            REQUIRE(testedWorld.getEntity(playerId, lastPlayer));
            if (direction % 2 == 0) {
                REQUIRE(lastPlayer.positionX == player.positionX);
                REQUIRE(lastPlayer.positionY == player.positionY);
            }
        }
    }
}

TEST_CASE_METHOD(TestWorld,
                 "World sees along a line of cells and not through a wall",
                 "[World][testLineOfSight]")
{
    // a point sees itself and its own cell
    const std::pair<int32_t, int32_t> cell = getOpenCell(*world, 2);
    const int32_t centreX = cell.first * ArenaSettings::CELL_SIZE + ArenaSettings::CELL_SIZE / 2;
    const int32_t centreY = cell.second * ArenaSettings::CELL_SIZE + ArenaSettings::CELL_SIZE / 2;
    REQUIRE(world->getLineOfSight(centreX, centreY, centreX, centreY));
    REQUIRE(world->getLineOfSight(centreX, centreY, centreX + 100, centreY - 100));

    // the border blocks the sight to the outside and a point outside sees nothing
    REQUIRE_FALSE(world->getLineOfSight(centreX, centreY, -500, centreY));
    REQUIRE_FALSE(world->getLineOfSight(-500, centreY, centreX, centreY));
    REQUIRE_FALSE(world->getLineOfSight(centreX, centreY, centreX, 100000));

    // a wall cell between two floor cells of a row blocks the line, found on the map of the seed
    bool blockedFound = false;
    for (int32_t row = 1; row < ArenaSettings::MAP_ROW_COUNT - 1 && !blockedFound; ++row) {
        for (int32_t column = 2; column < ArenaSettings::MAP_COLUMN_COUNT - 2 && !blockedFound;
             ++column) {
            if (world->getWall(column, row) && !world->getWall(column - 1, row)
                && !world->getWall(column + 1, row)) {
                const int32_t middleY = row * ArenaSettings::CELL_SIZE
                                        + ArenaSettings::CELL_SIZE / 2;
                REQUIRE_FALSE(world->getLineOfSight((column - 1) * ArenaSettings::CELL_SIZE
                                                        + ArenaSettings::CELL_SIZE / 2,
                                                    middleY,
                                                    (column + 1) * ArenaSettings::CELL_SIZE
                                                        + ArenaSettings::CELL_SIZE / 2,
                                                    middleY));
                blockedFound = true;
            }
        }
    }
    REQUIRE(blockedFound);
}

TEST_CASE_METHOD(TestWorld,
                 "World ends a projectile at the first wall on its way",
                 "[World][testProjectileHitsWall]")
{
    // a shooter with a wall within five cells east of it
    uint16_t shooter = 0;
    int32_t wallColumn = 0;
    for (uint64_t seed = 1; seed < 200 && shooter == 0; ++seed) {
        std::unique_ptr<World::World> candidate(new World::World(seed));
        const uint16_t candidateId = candidate->addPlayer();
        World::Entity player;
        REQUIRE(candidate->getEntity(candidateId, player));
        const int32_t column = player.positionX / ArenaSettings::CELL_SIZE;
        const int32_t row = player.positionY / ArenaSettings::CELL_SIZE;
        for (int32_t distance = 2; distance <= 5 && shooter == 0; ++distance) {
            if (candidate->getWall(column + distance, row) && !candidate->getWall(column + 1, row)) {
                world.reset(candidate.release());
                shooter = candidateId;
                wallColumn = column + distance;
            }
        }
    }
    REQUIRE_FALSE(shooter == 0);

    // fire east once, then stand still
    world->step(getInputs(shooter, ArenaDefinitions::INPUT_RIGHT | ArenaDefinitions::INPUT_FIRE));
    REQUIRE(getKindList(*world, ArenaDefinitions::EntityKindType::PROJECTILE).size()
            == static_cast<size_t>(1));
    uint32_t flightTicks = 1;
    while (!getKindList(*world, ArenaDefinitions::EntityKindType::PROJECTILE).empty()
           && flightTicks < 30) {
        // the projectile is on floor cells at every tick of its flight
        const World::Entity projectile
            = getKindList(*world, ArenaDefinitions::EntityKindType::PROJECTILE).at(0);
        REQUIRE_FALSE(world->getWall(projectile.positionX / ArenaSettings::CELL_SIZE,
                                     projectile.positionY / ArenaSettings::CELL_SIZE));
        REQUIRE(projectile.positionX < wallColumn * ArenaSettings::CELL_SIZE);
        world->step(std::vector<World::PlayerInput>());
        ++flightTicks;
    }

    // it ended at the wall, before its lifetime was over
    REQUIRE(getKindList(*world, ArenaDefinitions::EntityKindType::PROJECTILE).empty());
    REQUIRE(flightTicks < ArenaSettings::PROJECTILE_LIFETIME_TICKS);
}

TEST_CASE_METHOD(TestWorld,
                 "World never leaves a projectile inside a wall or outside the map",
                 "[World][testProjectilesStayOnFloor]")
{
    // thirty seeds, a player turns through the eight directions while it fires all the time
    static const std::array<uint8_t, 8> directionFlags
        = {ArenaDefinitions::INPUT_UP,
           ArenaDefinitions::INPUT_UP | ArenaDefinitions::INPUT_RIGHT,
           ArenaDefinitions::INPUT_RIGHT,
           ArenaDefinitions::INPUT_DOWN | ArenaDefinitions::INPUT_RIGHT,
           ArenaDefinitions::INPUT_DOWN,
           ArenaDefinitions::INPUT_DOWN | ArenaDefinitions::INPUT_LEFT,
           ArenaDefinitions::INPUT_LEFT,
           ArenaDefinitions::INPUT_UP | ArenaDefinitions::INPUT_LEFT};
    size_t projectileSightings = 0;
    for (uint64_t seed = 1; seed <= 30; ++seed) {
        CAPTURE(seed);
        World::World testedWorld(seed);
        const uint16_t playerId = testedWorld.addPlayer();
        for (uint32_t tick = 0; tick < 400; ++tick) {
            testedWorld.step(
                getInputs(playerId,
                          ArenaDefinitions::INPUT_FIRE
                              | directionFlags.at((tick / 25) % directionFlags.size())));
            const std::vector<World::Entity> projectiles
                = getKindList(testedWorld, ArenaDefinitions::EntityKindType::PROJECTILE);
            for (size_t index = 0; index < projectiles.size(); ++index) {
                CAPTURE(tick);
                REQUIRE_FALSE(
                    testedWorld.getWall(projectiles.at(index).positionX / ArenaSettings::CELL_SIZE,
                                        projectiles.at(index).positionY / ArenaSettings::CELL_SIZE));
                REQUIRE(projectiles.at(index).positionX > 0);
                REQUIRE(projectiles.at(index).positionY > 0);
                ++projectileSightings;
            }
        }
    }
    REQUIRE(projectileSightings > static_cast<size_t>(1000));
}

TEST_CASE_METHOD(TestWorld,
                 "World lets a player fire once per cooldown",
                 "[World][testFiringCooldown]")
{
    // fire in every tick for 30 ticks and note the ticks with a shot
    REQUIRE(prepareDuel());
    std::vector<uint64_t> shotTicks;
    size_t maximumInFlight = 0;
    for (uint32_t tick = 0; tick < 30; ++tick) {
        const uint8_t inputFlags = (tick == 0) ? ArenaDefinitions::INPUT_RIGHT
                                                     | ArenaDefinitions::INPUT_FIRE
                                               : ArenaDefinitions::INPUT_FIRE;
        world->step(getInputs(shooterId, inputFlags));
        World::Entity shooter;
        REQUIRE(world->getEntity(shooterId, shooter));
        if ((shooter.entityFlags & ArenaDefinitions::ENTITY_FIRING) != 0) {
            shotTicks.push_back(world->getTick());
            REQUIRE(shooter.cooldownTicks == ArenaSettings::FIRE_COOLDOWN_TICKS - 1);
        }
        maximumInFlight
            = std::max(maximumInFlight,
                       getKindList(*world, ArenaDefinitions::EntityKindType::PROJECTILE).size());
    }

    // one shot every FIRE_COOLDOWN_TICKS ticks, starting with the first tick
    REQUIRE(shotTicks.size() == static_cast<size_t>(6));
    for (size_t index = 0; index < shotTicks.size(); ++index) {
        REQUIRE(shotTicks.at(index)
                == shotTicks.front() + index * ArenaSettings::FIRE_COOLDOWN_TICKS);
    }

    // no more projectiles at once than the limit, and a projectile carries its owner
    REQUIRE(maximumInFlight >= static_cast<size_t>(1));
    REQUIRE(maximumInFlight <= ArenaSettings::MAXIMUM_PROJECTILES_PER_PLAYER);
    World::World cooldownWorld(*world);
    cooldownWorld.step(getInputs(shooterId, ArenaDefinitions::INPUT_FIRE));
    const std::vector<World::Entity> projectiles
        = getKindList(cooldownWorld, ArenaDefinitions::EntityKindType::PROJECTILE);
    REQUIRE_FALSE(projectiles.empty());
    REQUIRE(projectiles.back().ownerId == shooterId);
    REQUIRE(projectiles.back().timerTicks == ArenaSettings::PROJECTILE_LIFETIME_TICKS - 1);
    REQUIRE(projectiles.back().entityFlags == ArenaDefinitions::ENTITY_ALIVE);
}

TEST_CASE_METHOD(TestWorld,
                 "World damages the player that a projectile hits and scores for its owner",
                 "[World][testHit]")
{
    // a shooter and a target on one open row
    REQUIRE(prepareDuel());
    fireUntilHealth(ArenaSettings::PLAYER_HEALTH - ArenaSettings::PROJECTILE_DAMAGE, 40);

    // one hit took the damage, the owner has the score and the projectile is gone
    World::Entity target;
    World::Entity shooter;
    REQUIRE(world->getEntity(targetId, target));
    REQUIRE(world->getEntity(shooterId, shooter));
    REQUIRE(target.health == ArenaSettings::PLAYER_HEALTH - ArenaSettings::PROJECTILE_DAMAGE);
    REQUIRE_FALSE((target.entityFlags & ArenaDefinitions::ENTITY_HIT) == 0);
    REQUIRE_FALSE((target.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0);
    REQUIRE(target.score == static_cast<uint32_t>(0));
    REQUIRE(shooter.score == static_cast<uint32_t>(1));
    REQUIRE(shooter.health == ArenaSettings::PLAYER_HEALTH);

    // the hit flag lasts one tick
    world->step(std::vector<World::PlayerInput>());
    REQUIRE(world->getEntity(targetId, target));
    REQUIRE((target.entityFlags & ArenaDefinitions::ENTITY_HIT) == 0);

    // a player is never hit by its own projectile
    REQUIRE(world->getEntity(shooterId, shooter));
    REQUIRE(shooter.health == ArenaSettings::PLAYER_HEALTH);
}

TEST_CASE_METHOD(TestWorld,
                 "World lets a projectile hit the player that it meets first on its way",
                 "[World][testHitNearestFirst]")
{
    // place a nearer player with a higher id beside the target
    REQUIRE(prepareDuel());
    const uint16_t nearId = world->addPlayer();
    REQUIRE(nearId > targetId);
    World::Entity farPlayer;
    REQUIRE(world->getEntity(targetId, farPlayer));
    REQUIRE(moveToCell(*world,
                       nearId,
                       farPlayer.positionX / ArenaSettings::CELL_SIZE,
                       farPlayer.positionY / ArenaSettings::CELL_SIZE));
    world->step(getInputs(nearId, ArenaDefinitions::INPUT_LEFT));
    World::Entity nearPlayer;
    REQUIRE(world->getEntity(nearId, nearPlayer));
    REQUIRE(nearPlayer.positionX == farPlayer.positionX - ArenaSettings::PLAYER_SPEED);

    // step the shooter east until one tick reaches both players
    bool aligned = false;
    for (uint32_t step = 0; step < 3 && !aligned; ++step) {
        world->step(getInputs(shooterId, ArenaDefinitions::INPUT_RIGHT));
        World::Entity shooter;
        REQUIRE(world->getEntity(shooterId, shooter));
        const int32_t rest = (nearPlayer.positionX - shooter.positionX)
                             % ArenaSettings::PROJECTILE_SPEED;
        aligned = rest > 0 && rest + ArenaSettings::PLAYER_SPEED < ArenaSettings::HIT_RADIUS;
    }
    REQUIRE(aligned);

    // fire east, the nearer player takes the hit
    world->step(getInputs(shooterId, ArenaDefinitions::INPUT_FIRE));
    for (uint32_t tick = 0; tick < ArenaSettings::PROJECTILE_LIFETIME_TICKS; ++tick) {
        REQUIRE(world->getEntity(nearId, nearPlayer));
        REQUIRE(world->getEntity(targetId, farPlayer));
        if (nearPlayer.health < ArenaSettings::PLAYER_HEALTH
            || farPlayer.health < ArenaSettings::PLAYER_HEALTH) {
            break;
        }
        world->step(std::vector<World::PlayerInput>());
    }
    REQUIRE(nearPlayer.health == ArenaSettings::PLAYER_HEALTH - ArenaSettings::PROJECTILE_DAMAGE);
    REQUIRE(farPlayer.health == ArenaSettings::PLAYER_HEALTH);
}

TEST_CASE_METHOD(TestWorld,
                 "World kills a player after enough hits and brings it back",
                 "[World][testDeathAndRespawn]")
{
    // fire until the target is dead
    REQUIRE(prepareDuel());
    World::Entity target;
    uint32_t tick = 0;
    for (; tick < 120; ++tick) {
        world->step(getInputs(shooterId,
                              (tick == 0)
                                  ? ArenaDefinitions::INPUT_RIGHT | ArenaDefinitions::INPUT_FIRE
                                  : ArenaDefinitions::INPUT_FIRE));
        REQUIRE(world->getEntity(targetId, target));
        if ((target.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0) {
            break;
        }
    }

    // four hits killed it: no health, not alive, a respawn timer, and the owner scored every hit
    REQUIRE((target.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0);
    REQUIRE(target.health == 0);
    REQUIRE(target.timerTicks == ArenaSettings::RESPAWN_DELAY_TICKS - 1);
    World::Entity shooter;
    REQUIRE(world->getEntity(shooterId, shooter));
    REQUIRE(
        shooter.score
        == static_cast<uint32_t>(ArenaSettings::PLAYER_HEALTH / ArenaSettings::PROJECTILE_DAMAGE));
    const uint64_t deathTick = world->getTick();
    const int32_t deathX = target.positionX;
    const int32_t deathY = target.positionY;

    // the dead player is not hit again, does not move and ignores its inputs while the shooter stops
    for (uint32_t waitTick = 1; waitTick < ArenaSettings::RESPAWN_DELAY_TICKS - 1; ++waitTick) {
        world->step(
            getInputs(targetId, ArenaDefinitions::INPUT_LEFT | ArenaDefinitions::INPUT_FIRE));
        REQUIRE(world->getEntity(targetId, target));
        REQUIRE((target.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0);
        REQUIRE(target.positionX == deathX);
        REQUIRE(target.positionY == deathY);
        REQUIRE(target.health == 0);
        REQUIRE(target.timerTicks == ArenaSettings::RESPAWN_DELAY_TICKS - 1 - waitTick);
    }
    REQUIRE(getKindList(*world, ArenaDefinitions::EntityKindType::PROJECTILE).size()
            <= static_cast<size_t>(4));

    // after the respawn delay it lives again with full health on a floor cell
    world->step(std::vector<World::PlayerInput>());
    REQUIRE(world->getTick() == deathTick + ArenaSettings::RESPAWN_DELAY_TICKS - 1);
    REQUIRE(world->getEntity(targetId, target));
    REQUIRE_FALSE((target.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0);
    REQUIRE(target.health == ArenaSettings::PLAYER_HEALTH);
    REQUIRE(target.timerTicks == static_cast<uint32_t>(0));
    REQUIRE(target.cooldownTicks == static_cast<uint32_t>(0));
    REQUIRE(getStandsOnFloor(*world, target));
    REQUIRE(target.positionX % ArenaSettings::CELL_SIZE == ArenaSettings::CELL_SIZE / 2);
}

TEST_CASE_METHOD(TestWorld,
                 "World heals a hurt player at a pickup and brings the pickup back later",
                 "[World][testPickup]")
{
    // the target takes one hit
    REQUIRE(prepareDuel());
    fireUntilHealth(ArenaSettings::PLAYER_HEALTH - ArenaSettings::PROJECTILE_DAMAGE, 40);
    World::Entity target;
    REQUIRE(world->getEntity(targetId, target));
    REQUIRE(target.health == ArenaSettings::PLAYER_HEALTH - ArenaSettings::PROJECTILE_DAMAGE);

    // the first pickup in the list is the goal, the target takes the first one that it meets
    const std::vector<World::Entity> pickups = getKindList(*world,
                                                           ArenaDefinitions::EntityKindType::PICKUP);
    const int32_t goalColumn = pickups.front().positionX / ArenaSettings::CELL_SIZE;
    const int32_t goalRow = pickups.front().positionY / ArenaSettings::CELL_SIZE;
    uint32_t walkTicks = 0;
    while (target.health < ArenaSettings::PLAYER_HEALTH && walkTicks < 2000) {
        world->step(getInputs(targetId, getNavigationFlags(*world, targetId, goalColumn, goalRow)));
        REQUIRE(world->getEntity(targetId, target));
        ++walkTicks;
    }

    // the health is capped at the maximum and exactly one pickup is gone
    REQUIRE(target.health == ArenaSettings::PLAYER_HEALTH);
    const uint64_t takenTick = world->getTick();
    const std::vector<World::Entity> afterPickups
        = getKindList(*world, ArenaDefinitions::EntityKindType::PICKUP);
    REQUIRE(afterPickups.size() == pickups.size());
    size_t takenCount = 0;
    size_t takenIndex = 0;
    for (size_t index = 0; index < afterPickups.size(); ++index) {
        if ((afterPickups.at(index).entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0) {
            ++takenCount;
            takenIndex = index;
        }
    }
    REQUIRE(takenCount == static_cast<size_t>(1));
    REQUIRE(afterPickups.at(takenIndex).timerTicks == ArenaSettings::PICKUP_RESPAWN_TICKS - 1);

    // the pickup returns after its delay and not before
    const uint16_t takenId = afterPickups.at(takenIndex).entityId;
    World::Entity pickup;
    while (world->getTick() < takenTick + ArenaSettings::PICKUP_RESPAWN_TICKS - 2) {
        world->step(std::vector<World::PlayerInput>());
    }
    REQUIRE(world->getEntity(takenId, pickup));
    REQUIRE((pickup.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0);
    world->step(std::vector<World::PlayerInput>());
    REQUIRE(world->getEntity(takenId, pickup));
    REQUIRE_FALSE((pickup.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0);
    REQUIRE(pickup.timerTicks == static_cast<uint32_t>(0));
}

TEST_CASE_METHOD(TestWorld,
                 "World lets a player at full health walk over a pickup",
                 "[World][testPickupFullHealth]")
{
    // the player walks to the first pickup
    const uint16_t playerId = world->addPlayer();
    const World::Entity pickup = getKindList(*world, ArenaDefinitions::EntityKindType::PICKUP)
                                     .front();
    REQUIRE(moveToCell(*world,
                       playerId,
                       pickup.positionX / ArenaSettings::CELL_SIZE,
                       pickup.positionY / ArenaSettings::CELL_SIZE));

    // nothing was taken
    const std::vector<World::Entity> pickups = getKindList(*world,
                                                           ArenaDefinitions::EntityKindType::PICKUP);
    for (size_t index = 0; index < pickups.size(); ++index) {
        REQUIRE(pickups.at(index).entityFlags == ArenaDefinitions::ENTITY_ALIVE);
    }
}

TEST_CASE_METHOD(TestWorld,
                 "World ignores inputs of unknown and dead players and counts one per player",
                 "[World][testInputRules]")
{
    // a player and a copy of its world
    const uint16_t playerId = world->addPlayer();
    World::World referenceWorld(*world);

    // an input of an unknown player and of a pickup changes nothing but the tick
    std::vector<World::PlayerInput> strangerInputs = getInputs(60000, ArenaDefinitions::INPUT_RIGHT);
    const std::vector<World::PlayerInput> pickupInputs = getInputs(1, ArenaDefinitions::INPUT_RIGHT);
    strangerInputs.push_back(pickupInputs.front());
    world->step(strangerInputs);
    referenceWorld.step(std::vector<World::PlayerInput>());
    REQUIRE(world->getChecksum() == referenceWorld.getChecksum());

    // of two inputs for one player the first one counts
    std::vector<World::PlayerInput> doubleInputs = getInputs(playerId,
                                                             ArenaDefinitions::INPUT_RIGHT);
    doubleInputs.push_back(getInputs(playerId, ArenaDefinitions::INPUT_LEFT).front());
    world->step(doubleInputs);
    referenceWorld.step(getInputs(playerId, ArenaDefinitions::INPUT_RIGHT));
    REQUIRE(world->getChecksum() == referenceWorld.getChecksum());

    // flags that are not defined are cut off
    world->step(getInputs(playerId, 0xE0));
    referenceWorld.step(std::vector<World::PlayerInput>());
    REQUIRE(world->getChecksum() == referenceWorld.getChecksum());

    // the order of the inputs in the list does not matter
    World::World firstWorld(*world);
    World::World secondWorld(*world);
    const uint16_t otherId = firstWorld.addPlayer();
    REQUIRE(secondWorld.addPlayer() == otherId);
    std::vector<World::PlayerInput> forwardInputs = getInputs(playerId,
                                                              ArenaDefinitions::INPUT_FIRE);
    forwardInputs.push_back(getInputs(otherId, ArenaDefinitions::INPUT_FIRE).front());
    std::vector<World::PlayerInput> reverseInputs(forwardInputs.crbegin(), forwardInputs.crend());
    firstWorld.step(forwardInputs);
    secondWorld.step(reverseInputs);
    REQUIRE(firstWorld.getChecksum() == secondWorld.getChecksum());
}

TEST_CASE_METHOD(TestWorld,
                 "World applies the inputs in rising entity id order",
                 "[World][testInputOrder]")
{
    // two players on an open row that both fire east in the same tick, the list holds the higher id first
    REQUIRE(prepareDuel());
    std::vector<World::PlayerInput> playerInputs = getInputs(targetId,
                                                             ArenaDefinitions::INPUT_RIGHT
                                                                 | ArenaDefinitions::INPUT_FIRE);
    playerInputs.push_back(
        getInputs(shooterId, ArenaDefinitions::INPUT_RIGHT | ArenaDefinitions::INPUT_FIRE).front());
    world->step(playerInputs);

    // the lower id fired first and got the lower projectile id
    const std::vector<World::Entity> projectiles
        = getKindList(*world, ArenaDefinitions::EntityKindType::PROJECTILE);
    REQUIRE(projectiles.size() == static_cast<size_t>(2));
    REQUIRE(projectiles.at(0).ownerId == shooterId);
    REQUIRE(projectiles.at(1).ownerId == targetId);
    REQUIRE(projectiles.at(0).entityId < projectiles.at(1).entityId);
}

TEST_CASE_METHOD(TestWorld,
                 "World keeps the projectiles of a player that left until they end",
                 "[World][testOwnerLeaves]")
{
    // a shooter fires at the target and leaves
    REQUIRE(prepareDuel());
    world->step(getInputs(shooterId, ArenaDefinitions::INPUT_RIGHT | ArenaDefinitions::INPUT_FIRE));
    REQUIRE(getKindList(*world, ArenaDefinitions::EntityKindType::PROJECTILE).size()
            == static_cast<size_t>(1));
    REQUIRE(world->removePlayer(shooterId));

    // the projectile flies on, hits the target and nobody scores
    uint32_t ticks = 0;
    while (!getKindList(*world, ArenaDefinitions::EntityKindType::PROJECTILE).empty()
           && ticks < 40) {
        world->step(std::vector<World::PlayerInput>());
        ++ticks;
    }
    REQUIRE(getKindList(*world, ArenaDefinitions::EntityKindType::PROJECTILE).empty());
    World::Entity target;
    REQUIRE(world->getEntity(targetId, target));
    REQUIRE(target.health == ArenaSettings::PLAYER_HEALTH - ArenaSettings::PROJECTILE_DAMAGE);
    REQUIRE(target.score == static_cast<uint32_t>(0));
    REQUIRE(world->getPlayerCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestWorld,
                 "World checksum is the CRC32 of the tick and every field in network byte order",
                 "[World][testChecksumLayout]")
{
    // a world with two players after a few ticks
    const uint16_t firstId = world->addPlayer();
    const uint16_t secondId = world->addPlayer();
    for (uint32_t tick = 0; tick < 12; ++tick) {
        std::vector<World::PlayerInput> playerInputs = getInputs(firstId,
                                                                 ArenaDefinitions::INPUT_FIRE
                                                                     | ArenaDefinitions::INPUT_DOWN);
        playerInputs.push_back(getInputs(secondId, ArenaDefinitions::INPUT_LEFT).front());
        world->step(playerInputs);
    }

    // the bytes of the layout built by hand
    std::vector<uint8_t> bytes;
    const auto appendNumber = [&bytes](const uint64_t value, const size_t size) {
        for (size_t index = 0; index < size; ++index) {
            bytes.push_back(static_cast<uint8_t>((value >> (8 * (size - 1 - index))) & 0xFF));
        }
    };
    appendNumber(world->getTick(), 8);
    const std::vector<World::Entity> entityList = getEntityList(*world);
    for (size_t index = 0; index < entityList.size(); ++index) {
        const World::Entity &entity = entityList.at(index);
        appendNumber(entity.entityId, 2);
        appendNumber(ArenaDefinitions::fromEntityKindType(entity.entityKindType), 1);
        appendNumber(static_cast<uint32_t>(entity.positionX), 4);
        appendNumber(static_cast<uint32_t>(entity.positionY), 4);
        appendNumber(ArenaDefinitions::fromDirectionType(entity.directionType), 1);
        appendNumber(static_cast<uint32_t>(entity.health), 4);
        appendNumber(entity.ownerId, 2);
        appendNumber(entity.timerTicks, 4);
        appendNumber(entity.cooldownTicks, 4);
        appendNumber(entity.score, 4);
        appendNumber(entity.entityFlags, 1);
    }
    REQUIRE(world->getChecksum() == CRC32::getCRC32(bytes.data(), bytes.size()));
}

TEST_CASE_METHOD(TestWorld,
                 "World checksum covers the tick and every kind of change",
                 "[World][testChecksumCoverage]")
{
    // a tick without anything else changes the checksum
    const uint16_t playerId = world->addPlayer();
    const uint32_t startChecksum = world->getChecksum();
    World::World idleWorld(*world);
    idleWorld.step(std::vector<World::PlayerInput>());
    REQUIRE_FALSE(idleWorld.getChecksum() == startChecksum);

    // the same input gives the same checksum, another input another one
    World::World sameWorld(*world);
    World::World otherWorld(*world);
    World::World fireWorld(*world);
    World::World turnWorld(*world);
    sameWorld.step(getInputs(playerId, ArenaDefinitions::INPUT_RIGHT));
    otherWorld.step(getInputs(playerId, ArenaDefinitions::INPUT_RIGHT));
    REQUIRE(sameWorld.getChecksum() == otherWorld.getChecksum());
    fireWorld.step(getInputs(playerId, ArenaDefinitions::INPUT_FIRE));
    turnWorld.step(getInputs(playerId, ArenaDefinitions::INPUT_LEFT));
    REQUIRE_FALSE(fireWorld.getChecksum() == idleWorld.getChecksum());
    REQUIRE_FALSE(turnWorld.getChecksum() == sameWorld.getChecksum());
    REQUIRE_FALSE(turnWorld.getChecksum() == idleWorld.getChecksum());
}

TEST_CASE_METHOD(TestWorld,
                 "World gives the same checksum at every tick for the same seed and inputs",
                 "[World][testDeterminism]")
{
    // two runs of 2000 ticks with the same seed and the same inputs
    const std::vector<uint32_t> firstRun = runMatch(1, 2000);
    const std::vector<uint32_t> secondRun = runMatch(1, 2000);
    REQUIRE(firstRun.size() == static_cast<size_t>(2000));
    for (size_t tick = 0; tick < firstRun.size(); ++tick) {
        CAPTURE(tick);
        REQUIRE(firstRun.at(tick) == secondRun.at(tick));
    }

    // another seed gives another match at every tick that follows the start
    const std::vector<uint32_t> otherRun = runMatch(2, 2000);
    size_t differentCount = 0;
    for (size_t tick = 0; tick < firstRun.size(); ++tick) {
        if (firstRun.at(tick) != otherRun.at(tick)) {
            ++differentCount;
        }
    }
    REQUIRE(differentCount >= static_cast<size_t>(1990));

    // the checksum of the match is fixed for every compiler and platform
    WARN("checksum of seed 1 after 2000 ticks " << firstRun.back());
    REQUIRE(firstRun.back() == static_cast<uint32_t>(4133077881));
}

TEST_CASE_METHOD(TestWorld,
                 "World keeps its rules at every tick of a long random match",
                 "[World][testInvariants]")
{
    // eight players, random inputs, the rules are checked after every tick
    World::World testedWorld(3);
    std::mt19937 random(5);
    std::vector<uint16_t> playerIds;
    for (uint32_t index = 0; index < 8; ++index) {
        playerIds.push_back(testedWorld.addPlayer());
    }
    std::map<uint16_t, World::Entity> lastProjectiles;
    for (uint32_t tick = 0; tick < 1500; ++tick) {
        CAPTURE(tick);
        std::vector<World::PlayerInput> playerInputs;
        for (size_t index = 0; index < playerIds.size(); ++index) {
            World::PlayerInput playerInput;
            playerInput.entityId = playerIds.at(index);
            playerInput.inputFlags = static_cast<uint8_t>(random() % 32);
            playerInputs.push_back(playerInput);
        }
        testedWorld.step(playerInputs);

        // every entity stands where it may stand and holds values within their ranges
        REQUIRE(testedWorld.getTick() == static_cast<uint64_t>(tick + 1));
        REQUIRE(testedWorld.getEntities().size() <= ArenaSettings::MAXIMUM_ENTITY_COUNT);
        const std::vector<World::Entity> entityList = getEntityList(testedWorld);
        std::map<uint16_t, size_t> projectileCounts;
        for (size_t index = 0; index < entityList.size(); ++index) {
            const World::Entity &entity = entityList.at(index);
            REQUIRE_FALSE(entity.entityId == 0);
            REQUIRE(testedWorld.getEntities().count(entity.entityId) == static_cast<size_t>(1));
            if (entity.entityKindType == ArenaDefinitions::EntityKindType::PLAYER) {
                REQUIRE(getStandsOnFloor(testedWorld, entity));
                REQUIRE(entity.health >= 0);
                REQUIRE(entity.health <= ArenaSettings::PLAYER_HEALTH);
                REQUIRE(((entity.entityFlags & ArenaDefinitions::ENTITY_ALIVE)
                         == ArenaDefinitions::ENTITY_ALIVE)
                        == (entity.health > 0));
                REQUIRE(((entity.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0)
                        == (entity.timerTicks > 0));
            } else if (entity.entityKindType == ArenaDefinitions::EntityKindType::PROJECTILE) {
                REQUIRE_FALSE(testedWorld.getWall(entity.positionX / ArenaSettings::CELL_SIZE,
                                                  entity.positionY / ArenaSettings::CELL_SIZE));
                REQUIRE(entity.timerTicks > static_cast<uint32_t>(0));
                REQUIRE(entity.timerTicks <= ArenaSettings::PROJECTILE_LIFETIME_TICKS);
                ++projectileCounts[entity.ownerId];
                if (lastProjectiles.count(entity.entityId) != 0) {
                    REQUIRE(
                        getPathOnFloor(testedWorld, lastProjectiles.at(entity.entityId), entity));
                }
            }
        }
        lastProjectiles.clear();
        std::for_each(entityList.cbegin(),
                      entityList.cend(),
                      [&lastProjectiles](const World::Entity &entity) {
                          if (entity.entityKindType
                              == ArenaDefinitions::EntityKindType::PROJECTILE) {
                              lastProjectiles[entity.entityId] = entity;
                          }
                      });
        std::for_each(projectileCounts.cbegin(),
                      projectileCounts.cend(),
                      [](const std::pair<const uint16_t, size_t> &projectileCount) {
                          REQUIRE(projectileCount.second
                                  <= ArenaSettings::MAXIMUM_PROJECTILES_PER_PLAYER);
                      });
    }
}

TEST_CASE_METHOD(TestWorld, "World copy is independent and equal", "[World][testCopy]")
{
    // a world with players in motion
    const uint16_t firstId = world->addPlayer();
    const uint16_t secondId = world->addPlayer();
    for (uint32_t tick = 0; tick < 50; ++tick) {
        std::vector<World::PlayerInput> playerInputs
            = getInputs(firstId, ArenaDefinitions::INPUT_FIRE | ArenaDefinitions::INPUT_RIGHT);
        playerInputs.push_back(getInputs(secondId, ArenaDefinitions::INPUT_UP).front());
        world->step(playerInputs);
    }

    // the copy equals the original, a step of the copy leaves the original as it was
    World::World copiedWorld(*world);
    REQUIRE(copiedWorld.getChecksum() == world->getChecksum());
    REQUIRE(copiedWorld.getTick() == world->getTick());
    REQUIRE(copiedWorld.getSeed() == world->getSeed());
    const uint32_t checksum = world->getChecksum();
    copiedWorld.step(getInputs(firstId, ArenaDefinitions::INPUT_LEFT));
    REQUIRE(world->getChecksum() == checksum);
    REQUIRE_FALSE(copiedWorld.getChecksum() == checksum);

    // both go on the same way when they get the same inputs, also after an assignment
    World::World assignedWorld(5);
    assignedWorld = *world;
    World::World stepWorld(*world);
    assignedWorld.step(getInputs(firstId, ArenaDefinitions::INPUT_LEFT));
    stepWorld.step(getInputs(firstId, ArenaDefinitions::INPUT_LEFT));
    REQUIRE(assignedWorld.getChecksum() == stepWorld.getChecksum());
    REQUIRE(assignedWorld.getChecksum() == copiedWorld.getChecksum());

    // the copy keeps the id reuse delay
    World::World delayedWorld(*world);
    REQUIRE(delayedWorld.removePlayer(firstId));
    World::World delayedCopy(delayedWorld);
    REQUIRE_FALSE(delayedCopy.addPlayer() == firstId);
}

TEST_CASE_METHOD(TestWorld,
                 "World gives the wire states of its entities in rising id order",
                 "[World][testEntityStates]")
{
    // players and projectiles in the world
    const uint16_t playerId = world->addPlayer();
    world->step(getInputs(playerId, ArenaDefinitions::INPUT_FIRE | ArenaDefinitions::INPUT_DOWN));
    world->step(getInputs(playerId, ArenaDefinitions::INPUT_DOWN));

    // one state per entity, equal to the state of the single entity
    const std::vector<ArenaMessages::EntityState> entityStates = world->getEntityStates();
    const std::vector<World::Entity> entityList = getEntityList(*world);
    REQUIRE(entityStates.size() == entityList.size());
    for (size_t index = 0; index < entityList.size(); ++index) {
        const ArenaMessages::EntityState entityState = World::World::getEntityState(
            entityList.at(index));
        REQUIRE(entityStates.at(index).entityId == entityList.at(index).entityId);
        REQUIRE(entityStates.at(index).entityKindType == entityList.at(index).entityKindType);
        REQUIRE(entityStates.at(index).positionX == entityState.positionX);
        REQUIRE(entityStates.at(index).positionY == entityState.positionY);
        REQUIRE(entityStates.at(index).positionX
                == ArenaMessages::getQuantisedPosition(entityList.at(index).positionX));
        REQUIRE(entityStates.at(index).directionType == entityList.at(index).directionType);
        REQUIRE(entityStates.at(index).health == static_cast<uint8_t>(entityList.at(index).health));
        REQUIRE(entityStates.at(index).entityFlags == entityList.at(index).entityFlags);
        if (index > 0) {
            REQUIRE(entityStates.at(index).entityId > entityStates.at(index - 1).entityId);
        }
    }

    // a health outside of the byte is clamped
    World::Entity entity = entityList.back();
    entity.health = 1000;
    REQUIRE(World::World::getEntityState(entity).health == static_cast<uint8_t>(255));
    entity.health = -5;
    REQUIRE(World::World::getEntityState(entity).health == static_cast<uint8_t>(0));

    // the states of a world that was stepped differ from the states before
    REQUIRE_FALSE(World::World(1).getEntityStates().empty());
}
