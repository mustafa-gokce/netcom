#ifndef NETCOM_ARENA_VIEW_H
#define NETCOM_ARENA_VIEW_H

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "../include/ArenaMessages.h"
#include "../include/World.h"

namespace netcom::ArenaView {

/*
 * Lines of the debug overlay under the map.
 */
struct Overlay
{
    std::string statusText;  // state of the client, such as "playing room 9 tick 1200"
    std::string networkText; // round-trip time, NACKs and bytes per second
    std::string retryText;   // latest retry report, empty for none
    std::string rosterText;  // names and scores of the room
    std::string messageText; // last kick, refusal or give-up text, empty for none
};

class ArenaView final
{
public:
    /*
     * Text frame of an arena: one character per map cell and the overlay lines under it (added in L101).
     * A wall is #, the own player @, another player the first letter of its name or P, a projectile * and a pickup +.
     * A dead player is x, a cell outside the terminal size is cut, the overlay lines are cut to the width.
     * The plain frame is what the tests compare, the colored frame adds the ANSI codes of TerminalSequence.
     */
    ArenaView();
    ~ArenaView() = default;

    // delete copy constructor and copy assignment operator
    ArenaView(const ArenaView &) = delete;
    ArenaView &operator=(const ArenaView &) = delete;

    // delete move constructor and move assignment operator
    ArenaView(ArenaView &&) = delete;
    ArenaView &operator=(ArenaView &&) = delete;

public:
    /*
     * Set the terminal size that the frame must fit, zero for no limit.
     */
    void setSize(size_t rowCount, size_t columnCount);

    /*
     * Set the name of a player entity, its first letter marks it on the map.
     */
    void setPlayerName(uint16_t entityId, const std::string &name);

    /*
     * Get the frame lines without escape codes: the map rows from the walls of the world and the states, the overlay.
     */
    [[nodiscard]] std::vector<std::string> getFrameLines(
        const World::World &world,
        const std::vector<ArenaMessages::EntityState> &entityStates,
        uint16_t ownEntityId,
        const Overlay &overlay) const;

    /*
     * Get the frame as terminal text: cursor home, the colored lines and an erase to the end of each line.
     */
    [[nodiscard]] std::string getFrameText(
        const World::World &world,
        const std::vector<ArenaMessages::EntityState> &entityStates,
        uint16_t ownEntityId,
        const Overlay &overlay) const;

private:
    size_t rowCount;                             // terminal rows, zero for no limit
    size_t columnCount;                          // terminal columns, zero for no limit
    std::map<uint16_t, std::string> playerNames; // names of the players by entity id
};

} // namespace netcom::ArenaView

#endif // NETCOM_ARENA_VIEW_H
