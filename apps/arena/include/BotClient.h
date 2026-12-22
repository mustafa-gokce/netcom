#ifndef NETCOM_BOT_CLIENT_H
#define NETCOM_BOT_CLIENT_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "../../../core/include/Clock.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Poller.h"
#include "../include/ArenaDefinitions.h"
#include "../include/PlayerClient.h"

namespace netcom::BotClient {

/*
 * Configuration of one bot.
 */
struct BotConfiguration
{
    ArenaDefinitions::BotBehaviourType botBehaviourType
        = ArenaDefinitions::BotBehaviourType::RANDOM;      // behaviour of the bot
    uint32_t seed = 1;                                     // seed of the random behaviour
    std::string scriptText;                                // script of a scripted bot
    PlayerClient::PlayerConfiguration playerConfiguration; // client core of the bot, never interactive
};

/*
 * Step of a bot script: input flags held for a number of ticks.
 */
struct ScriptStep
{
    uint32_t tickCount = 0; // ticks that the flags are held
    uint8_t inputFlags = 0; // flags of the step
};

/*
 * Read a bot script: one step per line, the tick count, a space and the keys w, a, s, d and f or a minus for none.
 * Empty lines and lines that start with # are skipped, the script repeats from the start at its end.
 * Get false for a malformed line, a tick count of zero or no step at all.
 */
[[nodiscard]] bool readBotScript(std::string_view scriptText, std::vector<ScriptStep> &scriptSteps);

class BotClient final
{
public:
    /*
     * Headless player: a behaviour that chooses the inputs over the client core of the player (added in L103).
     * A random bot walks in a seeded random direction for a seeded number of ticks and fires now and then.
     * A scripted bot plays its script tick by tick, the same script against the same room gives the same match.
     * An idle bot sends no input, the heartbeats keep its session.
     * A speed-hack bot sends inputs for future ticks and an input-flood bot many inputs per tick, the room refuses them.
     * The bot rejoins with the retry policy of the client, the load report counts the bots that gave up.
     */
    explicit BotClient(Context::Context &context,
                       const Clock::Clock &clock,
                       std::string_view name,
                       const BotConfiguration &botConfiguration);
    ~BotClient();

    // delete copy constructor and copy assignment operator
    BotClient(const BotClient &) = delete;
    BotClient &operator=(const BotClient &) = delete;

    // delete move constructor and move assignment operator
    BotClient(BotClient &&) = delete;
    BotClient &operator=(BotClient &&) = delete;

public:
    /*
     * Read the script of a scripted bot and start the client core, get false for a bad script or a failed start.
     */
    [[nodiscard]] bool start();

    /*
     * Run the client core once and choose the input of the current tick.
     */
    [[nodiscard]] Poller::PollStatusType runOnce(std::chrono::milliseconds timeout);

    /*
     * Leave the room.
     */
    void leave();

public:
    /*
     * Get the client core.
     */
    [[nodiscard]] const PlayerClient::PlayerClient &getPlayerClient() const;

    /*
     * Get the behaviour of the bot.
     */
    [[nodiscard]] ArenaDefinitions::BotBehaviourType getBotBehaviourType() const;

    /*
     * Get the number of inputs that the behaviour chose, cheating ones included.
     */
    [[nodiscard]] uint64_t getChosenInputCount() const;

private:
    /*
     * Choose the input flags of a tick.
     */
    [[nodiscard]] uint8_t getInputFlags(uint64_t tick);

    /*
     * Send the inputs of a cheat for the tick.
     */
    void sendCheatInputs(uint64_t tick);

private:
    const Clock::Clock &clock;               // reference for clock
    const BotConfiguration botConfiguration; // configuration of the bot
    PlayerClient::PlayerClient playerClient; // client core of the bot
    std::mt19937 random;                     // random source of the behaviour
    std::vector<ScriptStep> scriptSteps;     // steps of the script
    size_t scriptIndex;                      // current step of the script
    uint32_t stepTicksLeft;                  // ticks left of the current step or random walk
    uint8_t currentInputFlags;               // flags of the current step or random walk
    uint64_t lastChosenTick;                 // tick of the latest chosen input
    uint64_t chosenInputCount;               // inputs chosen
    bool baselineSet;                        // tick of the first choice is known
};

} // namespace netcom::BotClient

#endif // NETCOM_BOT_CLIENT_H
