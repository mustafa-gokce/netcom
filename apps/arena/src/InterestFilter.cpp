#include "../include/InterestFilter.h"

#include <algorithm>
#include <cstdlib>

namespace netcom::InterestFilter {

InterestFilter::InterestFilter(const World::World &world, const int32_t viewRadius)
    : world(world)
    , viewRadius(viewRadius)
{}

InterestFilter::~InterestFilter() {}

std::vector<ArenaMessages::EntityState> InterestFilter::getPublicStates() const
{
    // the pickups in rising id order
    std::vector<ArenaMessages::EntityState> entityStates;
    std::for_each(this->world.getEntities().cbegin(),
                  this->world.getEntities().cend(),
                  [&entityStates](const std::pair<const uint16_t, World::Entity> &entityPair) {
                      if (entityPair.second.entityKindType
                          == ArenaDefinitions::EntityKindType::PICKUP) {
                          entityStates.push_back(World::World::getEntityState(entityPair.second));
                      }
                  });

    // expose the states
    return entityStates;
}

std::vector<ArenaMessages::EntityState> InterestFilter::getVisibleStates(const uint16_t viewerId) const
{
    // viewer must be a player of the world, a dead player keeps its death position
    World::Entity viewer;
    if (!this->world.getEntity(viewerId, viewer)
        || viewer.entityKindType != ArenaDefinitions::EntityKindType::PLAYER) {
        return std::vector<ArenaMessages::EntityState>();
    }

    // the players and projectiles that the viewer sees, the pickups are public
    std::vector<ArenaMessages::EntityState> entityStates;
    std::for_each(this->world.getEntities().cbegin(),
                  this->world.getEntities().cend(),
                  [this, &viewer, &entityStates](
                      const std::pair<const uint16_t, World::Entity> &entityPair) {
                      if (entityPair.second.entityKindType
                              != ArenaDefinitions::EntityKindType::PICKUP
                          && this->getVisible(viewer, entityPair.second)) {
                          entityStates.push_back(World::World::getEntityState(entityPair.second));
                      }
                  });

    // expose the states
    return entityStates;
}

bool InterestFilter::getVisible(const World::Entity &viewer, const World::Entity &target) const
{
    // a player sees itself and its own projectiles wherever they are
    if (target.entityId == viewer.entityId
        || (target.entityKindType == ArenaDefinitions::EntityKindType::PROJECTILE
            && target.ownerId == viewer.entityId)) {
        return true;
    }

    // target must lie within the radius on each axis
    const int64_t differenceX = static_cast<int64_t>(target.positionX)
                                - static_cast<int64_t>(viewer.positionX);
    const int64_t differenceY = static_cast<int64_t>(target.positionY)
                                - static_cast<int64_t>(viewer.positionY);
    const int64_t radius = this->viewRadius;
    if (radius < 0 || std::abs(differenceX) > radius || std::abs(differenceY) > radius) {
        return false;
    }

    // target must lie within the view radius
    if (differenceX * differenceX + differenceY * differenceY > radius * radius) {
        return false;
    }

    // no wall may lie between the two
    return this->world.getLineOfSight(viewer.positionX,
                                      viewer.positionY,
                                      target.positionX,
                                      target.positionY);
}

int32_t InterestFilter::getViewRadius() const
{
    // expose the view radius
    return this->viewRadius;
}

} // namespace netcom::InterestFilter
