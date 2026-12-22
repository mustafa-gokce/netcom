#ifndef NETCOM_INTEREST_FILTER_H
#define NETCOM_INTEREST_FILTER_H

#include <cstdint>
#include <vector>

#include "../include/ArenaMessages.h"
#include "../include/World.h"

namespace netcom::InterestFilter {

class InterestFilter final
{
public:
    /*
     * Split of the state of a world into what everybody may see and what one player may see (L099, taught in L105).
     * The public states are the pickups, they go on the room topic that any subscriber of the prefix receives.
     * A player sees itself, its own projectiles and the players and projectiles within the view radius and line of sight.
     * The view of a player goes only over its session, a PUB topic hides nothing from an empty-prefix subscription.
     * A dead player sees what it saw at its death position, it keeps no view of the whole map.
     */
    explicit InterestFilter(const World::World &world, int32_t viewRadius);
    ~InterestFilter();

    // delete copy constructor and copy assignment operator
    InterestFilter(const InterestFilter &) = delete;
    InterestFilter &operator=(const InterestFilter &) = delete;

    // delete move constructor and move assignment operator
    InterestFilter(InterestFilter &&) = delete;
    InterestFilter &operator=(InterestFilter &&) = delete;

public:
    /*
     * Get the public states in rising id order.
     */
    [[nodiscard]] std::vector<ArenaMessages::EntityState> getPublicStates() const;

    /*
     * Get the states that a player sees in rising id order, empty for an unknown player.
     */
    [[nodiscard]] std::vector<ArenaMessages::EntityState> getVisibleStates(uint16_t viewerId) const;

    /*
     * Get whether the viewer sees the target: itself, its own projectile, or within the radius and the line of sight.
     * The distance is checked on each axis before it is squared, so the squares of any two positions fit 64 bits.
     */
    [[nodiscard]] bool getVisible(const World::Entity &viewer, const World::Entity &target) const;

    /*
     * Get the view radius in world units.
     */
    [[nodiscard]] int32_t getViewRadius() const;

private:
    const World::World &world; // reference for world
    const int32_t viewRadius;  // distance that a player sees in world units
};

} // namespace netcom::InterestFilter

#endif // NETCOM_INTEREST_FILTER_H
