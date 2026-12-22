#ifndef NETCOM_WORLD_H
#define NETCOM_WORLD_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <random>
#include <vector>

#include "../include/ArenaDefinitions.h"
#include "../include/ArenaMessages.h"

namespace netcom::World {

/*
 * Entity of a world in world units, the simulation state that the wire carries only in quantised form.
 */
struct Entity
{
    uint16_t entityId = 0; // id of the entity in its room, never zero
    ArenaDefinitions::EntityKindType entityKindType
        = ArenaDefinitions::EntityKindType::UNKNOWN; // kind of the entity
    int32_t positionX = 0;                           // world units from the west border
    int32_t positionY = 0;                           // world units from the north border
    ArenaDefinitions::DirectionType directionType
        = ArenaDefinitions::DirectionType::UNKNOWN; // facing of the entity
    int32_t health = 0;                             // health of a player, zero for the other kinds
    uint16_t ownerId = 0; // player that fired a projectile, zero for the other kinds
    uint32_t timerTicks
        = 0; // ticks left of a projectile, of a dead player until respawn or of a taken pickup
    uint32_t cooldownTicks = 0; // ticks until the player may fire again
    uint32_t score = 0;         // hits of the player in this match
    uint8_t entityFlags = 0;    // ENTITY_ALIVE, ENTITY_FIRING and ENTITY_HIT bits
};

/*
 * Input of one player for one tick as the world applies it.
 */
struct PlayerInput
{
    uint16_t entityId = 0;  // player of the input
    uint64_t sequence = 0;  // input sequence of the session, kept for the acknowledgement
    uint8_t inputFlags = 0; // input flags, only the defined bits
};

class World final
{
public:
    /*
     * Deterministic arena of one room: the same seed and the same inputs per tick give the same state on every build.
     * Every position, speed and distance is an integer in world units, CELL_SIZE units per map cell.
     * Random numbers are the raw output of an mt19937 taken modulo, std distributions differ between libraries.
     * The map comes from the seed: a border wall, WALL_SEGMENT_COUNT straight wall segments and PICKUP_COUNT pickups.
     * A step applies the inputs in rising entity id order, then moves the projectiles, then hits, pickups and timers.
     * A freed entity id returns only after ENTITY_ID_REUSE_TICKS, so no client mixes an old entity with a new one.
     * Iteration runs over ordered containers only, an unordered container would make the order depend on the library.
     * A copy holds the map, the entities and the random source, so the prediction of a client can copy a world.
     */
    explicit World(uint64_t seed);
    ~World() = default;

    // default copy constructor and copy assignment operator
    World(const World &) = default;
    World &operator=(const World &) = default;

    // default move constructor and move assignment operator
    World(World &&) = default;
    World &operator=(World &&) = default;

public:
    /*
     * Spawn a player on a free floor cell chosen by the seeded random source and get its entity id.
     * Get zero when the room holds the maximum of players or entities.
     */
    [[nodiscard]] uint16_t addPlayer();

    /*
     * Remove a player, its projectiles in flight stay until they end, get false for an unknown player.
     */
    [[nodiscard]] bool removePlayer(uint16_t entityId);

    /*
     * Run one tick with the inputs of this tick, a player without an input stands still.
     * An input of an unknown or dead player is ignored, at most one input per player is applied.
     */
    void step(const std::vector<PlayerInput> &playerInputs);

    /*
     * Get a player moved by the input flags against the walls, the one movement rule of the room and the prediction.
     * A diagonal moves on both axes, an axis that would enter a wall keeps its position, so a player slides along walls.
     */
    [[nodiscard]] Entity getMovedPlayer(const Entity &entity, uint8_t inputFlags) const;

public:
    /*
     * Get the number of ticks run.
     */
    [[nodiscard]] uint64_t getTick() const;

    /*
     * Get the seed of the world.
     */
    [[nodiscard]] uint64_t getSeed() const;

    /*
     * Get the entities by rising id.
     */
    [[nodiscard]] const std::map<uint16_t, Entity> &getEntities() const;

    /*
     * Get an entity, false for an unknown id.
     */
    [[nodiscard]] bool getEntity(uint16_t entityId, Entity &entity) const;

    /*
     * Get the number of players.
     */
    [[nodiscard]] size_t getPlayerCount() const;

    /*
     * Get whether a map cell is a wall, cells outside the map count as walls.
     */
    [[nodiscard]] bool getWall(int32_t column, int32_t row) const;

    /*
     * Get whether the straight line between two points in world units crosses no wall cell.
     */
    [[nodiscard]] bool getLineOfSight(int32_t fromX, int32_t fromY, int32_t toX, int32_t toY) const;

    /*
     * Get the CRC32 of the tick and every entity field in rising id order, the checksum of the replays.
     * The fields enter in network byte order, so the checksum is the same on every platform.
     */
    [[nodiscard]] uint32_t getChecksum() const;

    /*
     * Get the wire states of the entities by rising id.
     */
    [[nodiscard]] std::vector<ArenaMessages::EntityState> getEntityStates() const;

    /*
     * Get the wire state of one entity.
     */
    [[nodiscard]] static ArenaMessages::EntityState getEntityState(const Entity &entity);

private:
    /*
     * Build the walls and the pickups of the map from the seed.
     */
    void buildMap();

    /*
     * Set the border cells of the map to walls and every other cell to floor.
     */
    void buildBorder();

    /*
     * Place the wall segments of the seed inside the border.
     */
    void buildSegments();

    /*
     * Place the pickups of the seed on free floor cells.
     */
    void buildPickups();

    /*
     * Get whether every floor cell is reachable from the first one over its four neighbours, the flood fill.
     */
    [[nodiscard]] bool getReachable() const;

    /*
     * Get the lowest entity id that is free and not waiting for its reuse delay, zero when none is.
     * The ids go up to the 16 bits of the wire, the held ids of a busy room outnumber its entities.
     */
    [[nodiscard]] uint16_t getFreeEntityId() const;

    /*
     * Choose a free floor cell with the random source and get its centre in world units.
     */
    void getSpawnPosition(int32_t &positionX, int32_t &positionY);

    /*
     * Get whether the straight run of cells from one cell to another is free of walls, the walk is the integer Bresenham line.
     * A step that crosses a corner between two wall cells is blocked too, so nothing squeezes through a diagonal gap.
     */
    [[nodiscard]] bool getPathClear(int32_t fromColumn,
                                    int32_t fromRow,
                                    int32_t toColumn,
                                    int32_t toRow) const;

    /*
     * Get whether a straight move of less than a cell on each axis crosses floor cells only, every cell on its way.
     * A diagonal move passes the cell of the axis that it crosses first, so it never cuts the corner of a wall cell.
     * A move through the corner point itself is blocked only between two wall cells, like the line of sight.
     */
    [[nodiscard]] bool getMoveClear(int32_t fromX, int32_t fromY, int32_t toX, int32_t toY) const;

    /*
     * Get whether a player centred on the point stands on floor cells only.
     */
    [[nodiscard]] bool getPlayerFits(int32_t positionX, int32_t positionY) const;

    /*
     * Get the number of projectiles in flight of an owner.
     */
    [[nodiscard]] size_t getProjectileCount(uint16_t ownerId) const;

    /*
     * Remove an entity and hold its id back until the reuse delay after the tick has passed.
     */
    void removeEntity(uint16_t entityId, uint64_t stepTick);

    /*
     * Get the id of the living player other than the owner that the projectile met first on its way, zero for none.
     * Of two players at the same place on the way the lower id is hit.
     */
    [[nodiscard]] uint16_t getHitPlayerId(const Entity &projectile) const;

    /*
     * Get the id of the first living player that hurts and stands within reach of the pickup, zero for none.
     */
    [[nodiscard]] uint16_t getPickupPlayerId(const Entity &pickup) const;

    /*
     * Take the damage of a hit from a player, a dead player waits for its respawn, the owner scores.
     */
    void applyHit(uint16_t playerId, uint16_t ownerId);

    /*
     * Fire a projectile from a player, get false when no id or room is free.
     */
    [[nodiscard]] bool fireProjectile(const Entity &player);

    /*
     * Apply the inputs of the tick in rising entity id order: move, face and fire.
     */
    void stepInputs(const std::vector<PlayerInput> &playerInputs);

    /*
     * Move the projectiles and remove those that meet a wall on their way.
     */
    void stepProjectiles(uint64_t stepTick);

    /*
     * Apply the hits of the projectiles on the players.
     */
    void stepHits(uint64_t stepTick);

    /*
     * Let the players take the pickups.
     */
    void stepPickups();

    /*
     * Count the cooldowns and timers down, end projectiles and bring back the dead and the taken.
     */
    void stepTimers(uint64_t stepTick);

private:
    uint64_t seed;                       // seed of the map and the spawns
    uint64_t tick;                       // ticks run
    std::mt19937 random;                 // random source of the map and the spawns
    std::vector<uint8_t> walls;          // wall flag of every map cell, row by row
    std::map<uint16_t, Entity> entities; // entities by rising id
    std::map<uint16_t, uint64_t>
        releasedEntityIds; // freed entity ids and the tick from which they return
};

} // namespace netcom::World

#endif // NETCOM_WORLD_H
