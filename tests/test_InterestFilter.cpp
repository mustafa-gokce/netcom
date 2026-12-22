#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <queue>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/InterestFilter.h"
#include "../apps/arena/include/World.h"

using namespace netcom;
using namespace std::chrono_literals;

class TestInterestFilter
{
public:
    /*
     * Interest filter test fixture.
     */
    TestInterestFilter()
        : world(nullptr)
        , interestFilter(nullptr)
        , shooterId(0)
        , targetId(0)
    {
        // initialize world of seed one with six players
        this->world.reset(new World::World(1));
        for (uint32_t index = 0; index < 6; ++index) {
            REQUIRE_FALSE(this->world->addPlayer() == 0);
        }

        // initialize interest filter on the world with the view radius of the arena
        this->interestFilter.reset(
            new InterestFilter::InterestFilter(*this->world, ArenaSettings::VIEW_RADIUS));
    }
    ~TestInterestFilter()
    {
        // close interest filter and world in reverse order
        this->interestFilter.reset(nullptr);
        this->world.reset(nullptr);
    }

    /*
     * Get one input of a player.
     */
    [[nodiscard]] static std::vector<World::PlayerInput> getInputs(const uint16_t entityId,
                                                                   const uint8_t inputFlags)
    {
        // one input
        World::PlayerInput playerInput;
        playerInput.entityId = entityId;
        playerInput.sequence = 1;
        playerInput.inputFlags = inputFlags;
        return std::vector<World::PlayerInput>(1, playerInput);
    }

    /*
     * Get the entities of a kind of a world by rising id.
     */
    [[nodiscard]] static std::vector<World::Entity> getKindList(
        const World::World &testedWorld, const ArenaDefinitions::EntityKindType entityKindType)
    {
        // keep the entities of the kind
        std::vector<World::Entity> kindList;
        std::for_each(testedWorld.getEntities().cbegin(),
                      testedWorld.getEntities().cend(),
                      [&kindList,
                       entityKindType](const std::pair<const uint16_t, World::Entity> &entityPair) {
                          if (entityPair.second.entityKindType == entityKindType) {
                              kindList.push_back(entityPair.second);
                          }
                      });
        return kindList;
    }

    /*
     * Get the ids of states.
     */
    [[nodiscard]] static std::vector<uint16_t> getIds(
        const std::vector<ArenaMessages::EntityState> &entityStates)
    {
        // one id per state
        std::vector<uint16_t> entityIds;
        std::transform(entityStates.cbegin(),
                       entityStates.cend(),
                       std::back_inserter(entityIds),
                       [](const ArenaMessages::EntityState &entityState) {
                           return entityState.entityId;
                       });
        return entityIds;
    }

    /*
     * Get whether the ids contain an id.
     */
    [[nodiscard]] static bool getContains(const std::vector<uint16_t> &entityIds,
                                          const uint16_t entityId)
    {
        // search the list
        return std::find(entityIds.cbegin(), entityIds.cend(), entityId) != entityIds.cend();
    }

    /*
     * Get a player entity at a place for the visibility rule.
     */
    [[nodiscard]] static World::Entity getPlayerAt(const uint16_t entityId,
                                                   const int32_t positionX,
                                                   const int32_t positionY)
    {
        // the fields that the rule reads
        World::Entity entity;
        entity.entityId = entityId;
        entity.entityKindType = ArenaDefinitions::EntityKindType::PLAYER;
        entity.positionX = positionX;
        entity.positionY = positionY;
        entity.health = ArenaSettings::PLAYER_HEALTH;
        entity.entityFlags = ArenaDefinitions::ENTITY_ALIVE;
        return entity;
    }

    /*
     * Get the centre of a cell in world units.
     */
    [[nodiscard]] static int32_t getCentre(const int32_t cell)
    {
        // middle of the cell
        return cell * ArenaSettings::CELL_SIZE + ArenaSettings::CELL_SIZE / 2;
    }

    /*
     * Get a cell whose neighbours are all floor, searching from a column.
     */
    [[nodiscard]] static std::pair<int32_t, int32_t> getOpenCell(const World::World &testedWorld)
    {
        // all nine cells of the block must be floor
        for (int32_t column = 2; column < ArenaSettings::MAP_COLUMN_COUNT - 1; ++column) {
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
     * Get the input flags that bring a player one step nearer to the centre of a cell on the shortest path.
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

        // the other axis is centred before a step into a corridor
        uint8_t horizontalFlags = 0;
        if (entity.positionX < getCentre(nextColumn)) {
            horizontalFlags = ArenaDefinitions::INPUT_RIGHT;
        } else if (entity.positionX > getCentre(nextColumn)) {
            horizontalFlags = ArenaDefinitions::INPUT_LEFT;
        }
        uint8_t verticalFlags = 0;
        if (entity.positionY < getCentre(nextRow)) {
            verticalFlags = ArenaDefinitions::INPUT_DOWN;
        } else if (entity.positionY > getCentre(nextRow)) {
            verticalFlags = ArenaDefinitions::INPUT_UP;
        }
        uint8_t inputFlags = horizontalFlags;
        if (nextColumn != column && verticalFlags != 0) {
            inputFlags = verticalFlags;
        } else if (horizontalFlags == 0) {
            inputFlags = verticalFlags;
        }
        return inputFlags;
    }

    /*
     * Walk a player to the centre of a cell while the others stand still, get false when it does not arrive.
     */
    [[nodiscard]] static bool moveToCell(World::World &testedWorld,
                                         const uint16_t entityId,
                                         const int32_t targetColumn,
                                         const int32_t targetRow)
    {
        // one step per tick
        const uint32_t maximumTicks = static_cast<uint32_t>(4 * ArenaSettings::MAP_COLUMN_COUNT
                                                            * ArenaSettings::MAP_ROW_COUNT);
        for (uint32_t tick = 0; tick < maximumTicks; ++tick) {
            World::Entity entity;
            REQUIRE(testedWorld.getEntity(entityId, entity));
            if (entity.positionX == getCentre(targetColumn)
                && entity.positionY == getCentre(targetRow)) {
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

                // the shooter must not have moved, the filter follows the new world
                World::Entity movedShooter;
                REQUIRE(candidate->getEntity(firstId, movedShooter));
                if (movedShooter.positionX == shooter.positionX
                    && movedShooter.positionY == shooter.positionY) {
                    this->interestFilter.reset(nullptr);
                    this->world.reset(candidate.release());
                    this->interestFilter.reset(
                        new InterestFilter::InterestFilter(*this->world,
                                                           ArenaSettings::VIEW_RADIUS));
                    this->shooterId = firstId;
                    this->targetId = secondId;
                    return true;
                }
            }
        }
        return false;
    }

    // delete copy and move operators
    TestInterestFilter(const TestInterestFilter &other) = delete;
    TestInterestFilter &operator=(const TestInterestFilter &other) = delete;
    TestInterestFilter(TestInterestFilter &&other) noexcept = delete;
    TestInterestFilter &operator=(TestInterestFilter &&other) noexcept = delete;

protected:
    std::unique_ptr<World::World> world; // world that the filter looks at
    std::unique_ptr<InterestFilter::InterestFilter> interestFilter; // interest filter under test
    uint16_t shooterId; // player that fires in the duel tests
    uint16_t targetId;  // player that stands in the way in the duel tests
};

TEST_CASE_METHOD(TestInterestFilter,
                 "Interest filter keeps the view radius it got",
                 "[InterestFilter][testViewRadius]")
{
    // the radius of the arena and another one
    REQUIRE(interestFilter->getViewRadius() == ArenaSettings::VIEW_RADIUS);
    const InterestFilter::InterestFilter smallFilter(*world, 256);
    REQUIRE(smallFilter.getViewRadius() == 256);
}

TEST_CASE_METHOD(TestInterestFilter,
                 "Interest filter gives the pickups as public states and nothing else",
                 "[InterestFilter][testPublicStates]")
{
    // the pickups of the world with their kind and state
    const std::vector<ArenaMessages::EntityState> publicStates = interestFilter->getPublicStates();
    REQUIRE(publicStates.size() == static_cast<size_t>(ArenaSettings::PICKUP_COUNT));
    for (size_t index = 0; index < publicStates.size(); ++index) {
        REQUIRE(publicStates.at(index).entityKindType == ArenaDefinitions::EntityKindType::PICKUP);
        REQUIRE(publicStates.at(index).entityFlags == ArenaDefinitions::ENTITY_ALIVE);
        REQUIRE(publicStates.at(index).entityId == static_cast<uint16_t>(index + 1));
    }

    // players and projectiles are never public, however many there are
    for (uint32_t tick = 0; tick < 30; ++tick) {
        std::vector<World::PlayerInput> playerInputs;
        for (uint16_t entityId = 7; entityId < 13; ++entityId) {
            playerInputs.push_back(getInputs(entityId, ArenaDefinitions::INPUT_FIRE).front());
        }
        world->step(playerInputs);
    }
    REQUIRE(interestFilter->getPublicStates().size()
            == static_cast<size_t>(ArenaSettings::PICKUP_COUNT));
    REQUIRE_FALSE(getKindList(*world, ArenaDefinitions::EntityKindType::PROJECTILE).empty());
}

TEST_CASE_METHOD(TestInterestFilter,
                 "Interest filter shows a taken pickup to everybody as not available",
                 "[InterestFilter][testPublicPickupTaken]")
{
    // a hurt player takes a pickup
    REQUIRE(prepareDuel());
    for (uint32_t tick = 0; tick < 40; ++tick) {
        World::Entity target;
        REQUIRE(world->getEntity(targetId, target));
        if (target.health < ArenaSettings::PLAYER_HEALTH) {
            break;
        }
        world->step(getInputs(shooterId,
                              (tick == 0)
                                  ? ArenaDefinitions::INPUT_RIGHT | ArenaDefinitions::INPUT_FIRE
                                  : ArenaDefinitions::INPUT_FIRE));
    }
    const World::Entity pickup = getKindList(*world, ArenaDefinitions::EntityKindType::PICKUP)
                                     .front();
    uint32_t walkTicks = 0;
    World::Entity target;
    REQUIRE(world->getEntity(targetId, target));
    while (target.health < ArenaSettings::PLAYER_HEALTH && walkTicks < 2000) {
        world->step(getInputs(targetId,
                              getNavigationFlags(*world,
                                                 targetId,
                                                 pickup.positionX / ArenaSettings::CELL_SIZE,
                                                 pickup.positionY / ArenaSettings::CELL_SIZE)));
        REQUIRE(world->getEntity(targetId, target));
        ++walkTicks;
    }

    // one public state shows the pickup as gone
    const std::vector<ArenaMessages::EntityState> publicStates = interestFilter->getPublicStates();
    const size_t takenCount = static_cast<size_t>(
        std::count_if(publicStates.cbegin(),
                      publicStates.cend(),
                      [](const ArenaMessages::EntityState &entityState) {
                          return (entityState.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0;
                      }));
    REQUIRE(takenCount == static_cast<size_t>(1));
}

TEST_CASE_METHOD(
    TestInterestFilter,
    "Interest filter shows a player itself, never the pickups, and nothing for an unknown viewer",
    "[InterestFilter][testVisibleSelf]")
{
    // a view holds the viewer and no pickup
    const std::vector<ArenaMessages::EntityState> visibleStates = interestFilter->getVisibleStates(
        7);
    const std::vector<uint16_t> entityIds = getIds(visibleStates);
    REQUIRE(getContains(entityIds, 7));
    for (size_t index = 0; index < visibleStates.size(); ++index) {
        REQUIRE_FALSE(visibleStates.at(index).entityKindType
                      == ArenaDefinitions::EntityKindType::PICKUP);
        if (index > 0) {
            REQUIRE(entityIds.at(index) > entityIds.at(index - 1));
        }
    }

    // an unknown id, a pickup and id zero have no view
    REQUIRE(interestFilter->getVisibleStates(60000).empty());
    REQUIRE(interestFilter->getVisibleStates(1).empty());
    REQUIRE(interestFilter->getVisibleStates(0).empty());
}

TEST_CASE_METHOD(TestInterestFilter,
                 "Interest filter view equals the visibility rule applied to every entity",
                 "[InterestFilter][testVisibleStates]")
{
    // six players move and fire for 100 ticks on this map, a viewer of every id is checked in every tenth tick
    for (uint32_t tick = 0; tick < 100; ++tick) {
        std::vector<World::PlayerInput> playerInputs;
        for (uint16_t entityId = 7; entityId < 13; ++entityId) {
            const uint8_t inputFlags = static_cast<uint8_t>(
                (tick * 5 + static_cast<uint32_t>(entityId) * 3) % 32);
            playerInputs.push_back(getInputs(entityId, inputFlags).front());
        }
        world->step(playerInputs);
        if (tick % 10 != 9) {
            continue;
        }

        // the states of the view are those of the entities that the rule shows, in rising id order
        for (uint16_t viewerId = 7; viewerId < 13; ++viewerId) {
            CAPTURE(tick);
            CAPTURE(viewerId);
            World::Entity viewer;
            REQUIRE(world->getEntity(viewerId, viewer));
            std::vector<uint16_t> expectedIds;
            std::for_each(world->getEntities().cbegin(),
                          world->getEntities().cend(),
                          [this, &viewer, &expectedIds](
                              const std::pair<const uint16_t, World::Entity> &entityPair) {
                              if (entityPair.second.entityKindType
                                      != ArenaDefinitions::EntityKindType::PICKUP
                                  && interestFilter->getVisible(viewer, entityPair.second)) {
                                  expectedIds.push_back(entityPair.first);
                              }
                          });
            const std::vector<ArenaMessages::EntityState> visibleStates
                = interestFilter->getVisibleStates(viewerId);
            REQUIRE(getIds(visibleStates) == expectedIds);

            // every state is the wire state of its entity
            for (size_t index = 0; index < visibleStates.size(); ++index) {
                World::Entity entity;
                REQUIRE(world->getEntity(visibleStates.at(index).entityId, entity));
                REQUIRE(visibleStates.at(index).positionX
                        == World::World::getEntityState(entity).positionX);
                REQUIRE(visibleStates.at(index).health
                        == World::World::getEntityState(entity).health);
            }
        }
    }
}

TEST_CASE_METHOD(TestInterestFilter,
                 "Interest filter shows a target within the radius and not beyond it",
                 "[InterestFilter][testRadius]")
{
    // two cells apart in a block of open cells
    const std::pair<int32_t, int32_t> cell = getOpenCell(*world);
    REQUIRE(cell.first > 0);
    const World::Entity viewer = getPlayerAt(100, getCentre(cell.first - 1), getCentre(cell.second));
    const World::Entity target = getPlayerAt(101, getCentre(cell.first + 1), getCentre(cell.second));

    // the distance is 512, a target at the radius is seen, one unit less of radius does not see it
    const InterestFilter::InterestFilter exactFilter(*world, 2 * ArenaSettings::CELL_SIZE);
    REQUIRE(exactFilter.getVisible(viewer, target));
    const InterestFilter::InterestFilter shortFilter(*world, 2 * ArenaSettings::CELL_SIZE - 1);
    REQUIRE_FALSE(shortFilter.getVisible(viewer, target));

    // the distance is measured on both axes
    const World::Entity diagonalTarget = getPlayerAt(102,
                                                     getCentre(cell.first + 1),
                                                     getCentre(cell.second + 1));
    const InterestFilter::InterestFilter squareFilter(*world, 2 * ArenaSettings::CELL_SIZE);
    REQUIRE_FALSE(squareFilter.getVisible(viewer, diagonalTarget));
    const InterestFilter::InterestFilter wideFilter(*world, 3 * ArenaSettings::CELL_SIZE);
    REQUIRE(wideFilter.getVisible(viewer, diagonalTarget));

    // a projectile of another player follows the same rule
    World::Entity projectile = target;
    projectile.entityKindType = ArenaDefinitions::EntityKindType::PROJECTILE;
    projectile.ownerId = 101;
    REQUIRE(exactFilter.getVisible(viewer, projectile));
    REQUIRE_FALSE(shortFilter.getVisible(viewer, projectile));
}

TEST_CASE_METHOD(TestInterestFilter,
                 "Interest filter shows a player its own projectiles at any distance",
                 "[InterestFilter][testOwnProjectiles]")
{
    // a radius of zero shows the player itself and its own projectile only
    const std::pair<int32_t, int32_t> cell = getOpenCell(*world);
    const World::Entity viewer = getPlayerAt(100, getCentre(cell.first), getCentre(cell.second));
    World::Entity ownProjectile = getPlayerAt(200, 20000, 20000);
    ownProjectile.entityKindType = ArenaDefinitions::EntityKindType::PROJECTILE;
    ownProjectile.ownerId = 100;
    World::Entity otherProjectile = ownProjectile;
    otherProjectile.entityId = 201;
    otherProjectile.ownerId = 101;
    const InterestFilter::InterestFilter blindFilter(*world, 0);
    REQUIRE(blindFilter.getVisible(viewer, viewer));
    REQUIRE(blindFilter.getVisible(viewer, ownProjectile));
    REQUIRE_FALSE(blindFilter.getVisible(viewer, otherProjectile));

    // a player never owns the projectile of an entity with the same owner id but another kind
    World::Entity namesake = getPlayerAt(300, 20000, 20000);
    namesake.ownerId = 100;
    REQUIRE_FALSE(blindFilter.getVisible(viewer, namesake));
}

TEST_CASE_METHOD(TestInterestFilter,
                 "Interest filter hides a target behind a wall",
                 "[InterestFilter][testLineOfSight]")
{
    // a wall cell with floor on both sides in one row
    int32_t wallColumn = -1;
    int32_t wallRow = -1;
    for (int32_t row = 1; row < ArenaSettings::MAP_ROW_COUNT - 1 && wallColumn < 0; ++row) {
        for (int32_t column = 2; column < ArenaSettings::MAP_COLUMN_COUNT - 2 && wallColumn < 0;
             ++column) {
            if (world->getWall(column, row) && !world->getWall(column - 1, row)
                && !world->getWall(column + 1, row)) {
                wallColumn = column;
                wallRow = row;
            }
        }
    }
    REQUIRE(wallColumn > 0);

    // the target is close and still not seen, the viewer sees it from the same side
    const World::Entity viewer = getPlayerAt(100, getCentre(wallColumn - 1), getCentre(wallRow));
    const World::Entity hiddenTarget = getPlayerAt(101,
                                                   getCentre(wallColumn + 1),
                                                   getCentre(wallRow));
    REQUIRE_FALSE(interestFilter->getVisible(viewer, hiddenTarget));
    REQUIRE_FALSE(interestFilter->getVisible(hiddenTarget, viewer));
    const World::Entity sameSideTarget = getPlayerAt(102,
                                                     getCentre(wallColumn - 1),
                                                     getCentre(wallRow));
    REQUIRE(interestFilter->getVisible(viewer, sameSideTarget));

    // the wall hides a projectile of another player too, and not the own projectile
    World::Entity projectile = hiddenTarget;
    projectile.entityKindType = ArenaDefinitions::EntityKindType::PROJECTILE;
    projectile.ownerId = 101;
    REQUIRE_FALSE(interestFilter->getVisible(viewer, projectile));
    projectile.ownerId = 100;
    REQUIRE(interestFilter->getVisible(viewer, projectile));
}

TEST_CASE_METHOD(TestInterestFilter,
                 "Interest filter squares the radius in 64 bits",
                 "[InterestFilter][testOverflow]")
{
    // a radius whose square does not fit 32 bits and a target far away on a long open line
    const std::pair<int32_t, int32_t> cell = getOpenCell(*world);
    const World::Entity viewer = getPlayerAt(100, getCentre(cell.first), getCentre(cell.second));
    const World::Entity neighbour = getPlayerAt(101,
                                                getCentre(cell.first + 1),
                                                getCentre(cell.second));
    const InterestFilter::InterestFilter hugeFilter(*world, 100000);
    REQUIRE(hugeFilter.getVisible(viewer, neighbour));
    const InterestFilter::InterestFilter largestFilter(*world, std::numeric_limits<int32_t>::max());
    REQUIRE(largestFilter.getVisible(viewer, neighbour));

    // the squared distance of far points does not overflow either, a target outside the map is not seen
    const World::Entity farTarget = getPlayerAt(102, 2000000000, -2000000000);
    REQUIRE_FALSE(largestFilter.getVisible(viewer, farTarget));

    // a negative radius shows nothing but the player itself
    const InterestFilter::InterestFilter negativeFilter(*world, -5);
    REQUIRE_FALSE(negativeFilter.getVisible(viewer, neighbour));
    REQUIRE(negativeFilter.getVisible(viewer, viewer));
}

TEST_CASE_METHOD(TestInterestFilter,
                 "Interest filter shows a player the other player in an open row",
                 "[InterestFilter][testDuelView]")
{
    // shooter and target on one open row, three to five cells apart
    REQUIRE(prepareDuel());
    const std::vector<uint16_t> shooterView = getIds(interestFilter->getVisibleStates(shooterId));
    const std::vector<uint16_t> targetView = getIds(interestFilter->getVisibleStates(targetId));
    REQUIRE(getContains(shooterView, targetId));
    REQUIRE(getContains(targetView, shooterId));

    // a shot of the shooter is in the view of the shooter, and in that of the target once it flies
    world->step(getInputs(shooterId, ArenaDefinitions::INPUT_RIGHT | ArenaDefinitions::INPUT_FIRE));
    const std::vector<World::Entity> projectiles
        = getKindList(*world, ArenaDefinitions::EntityKindType::PROJECTILE);
    REQUIRE(projectiles.size() == static_cast<size_t>(1));
    REQUIRE(getContains(getIds(interestFilter->getVisibleStates(shooterId)),
                        projectiles.front().entityId));
    REQUIRE(getContains(getIds(interestFilter->getVisibleStates(targetId)),
                        projectiles.front().entityId));

    // a filter of a short radius shows the shooter its own projectile and not the target
    const InterestFilter::InterestFilter shortFilter(*world, ArenaSettings::CELL_SIZE);
    const std::vector<uint16_t> shortView = getIds(shortFilter.getVisibleStates(shooterId));
    REQUIRE(getContains(shortView, shooterId));
    REQUIRE(getContains(shortView, projectiles.front().entityId));
    REQUIRE_FALSE(getContains(shortView, targetId));
}

TEST_CASE_METHOD(TestInterestFilter,
                 "Interest filter shows a dead player the world from its death position",
                 "[InterestFilter][testDeadViewer]")
{
    // the shooter kills the target
    REQUIRE(prepareDuel());
    World::Entity target;
    for (uint32_t tick = 0; tick < 120; ++tick) {
        world->step(getInputs(shooterId,
                              (tick == 0)
                                  ? ArenaDefinitions::INPUT_RIGHT | ArenaDefinitions::INPUT_FIRE
                                  : ArenaDefinitions::INPUT_FIRE));
        REQUIRE(world->getEntity(targetId, target));
        if ((target.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0) {
            break;
        }
    }
    REQUIRE((target.entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0);

    // the dead player still has a view: itself, dead, and the shooter at the other end of the open row
    const std::vector<ArenaMessages::EntityState> visibleStates = interestFilter->getVisibleStates(
        targetId);
    const std::vector<uint16_t> entityIds = getIds(visibleStates);
    REQUIRE(getContains(entityIds, targetId));
    REQUIRE(getContains(entityIds, shooterId));
    const std::vector<ArenaMessages::EntityState>::const_iterator &iterator
        = std::find_if(visibleStates.cbegin(),
                       visibleStates.cend(),
                       [this](const ArenaMessages::EntityState &entityState) {
                           return entityState.entityId == targetId;
                       });
    REQUIRE_FALSE(iterator == visibleStates.cend());
    REQUIRE((iterator->entityFlags & ArenaDefinitions::ENTITY_ALIVE) == 0);
    REQUIRE(iterator->health == 0);

    // the view is taken at the death position of the dead player, which does not move while it is dead
    const World::Entity deadViewer = target;
    world->step(getInputs(targetId, ArenaDefinitions::INPUT_UP | ArenaDefinitions::INPUT_LEFT));
    World::Entity stillDead;
    REQUIRE(world->getEntity(targetId, stillDead));
    REQUIRE(stillDead.positionX == deadViewer.positionX);
    REQUIRE(stillDead.positionY == deadViewer.positionY);
    REQUIRE(getContains(getIds(interestFilter->getVisibleStates(targetId)), shooterId));
}
