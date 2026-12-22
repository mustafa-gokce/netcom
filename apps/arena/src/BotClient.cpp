#include "../include/BotClient.h"

#include <algorithm>
#include <array>
#include <string>

#include "../../../core/include/Utils.h"
#include "../include/ArenaSettings.h"

namespace netcom::BotClient {

namespace {

/*
 * Get the configuration of the client core of a bot, which is never interactive.
 * A bot that chooses its own inputs lets the client core send none.
 */
[[nodiscard]] PlayerClient::PlayerConfiguration getPlayerConfiguration(
    const BotConfiguration &botConfiguration)
{
    // a bot has no terminal
    PlayerClient::PlayerConfiguration playerConfiguration = botConfiguration.playerConfiguration;
    playerConfiguration.interactive = false;

    // the cheats and the idle bot send their inputs themselves or none
    if (botConfiguration.botBehaviourType == ArenaDefinitions::BotBehaviourType::SPEED_HACK
        || botConfiguration.botBehaviourType == ArenaDefinitions::BotBehaviourType::INPUT_FLOOD
        || botConfiguration.botBehaviourType == ArenaDefinitions::BotBehaviourType::IDLE) {
        playerConfiguration.automaticInput = false;
    }

    // expose the configuration
    return playerConfiguration;
}

/*
 * Get the input flag of a key of a script, zero for a character that is no key.
 */
[[nodiscard]] uint8_t getInputFlagWithKey(const char key)
{
    // each key of the script has its flag
    switch (key) {
    case 'w': {
        return ArenaDefinitions::INPUT_UP;
    }
    case 's': {
        return ArenaDefinitions::INPUT_DOWN;
    }
    case 'a': {
        return ArenaDefinitions::INPUT_LEFT;
    }
    case 'd': {
        return ArenaDefinitions::INPUT_RIGHT;
    }
    case 'f': {
        return ArenaDefinitions::INPUT_FIRE;
    }
    default: {
        return 0;
    }
    }
}

/*
 * Get whether the text is a tick count of decimal digits without a sign.
 */
[[nodiscard]] bool getTickCount(const std::string &text, uint32_t &tickCount)
{
    // text must hold digits only, a few of them
    static constexpr size_t maximumDigitCount = 6;
    if (text.empty() || text.size() > maximumDigitCount
        || !std::all_of(text.cbegin(), text.cend(), [](const char character) {
               return character >= '0' && character <= '9';
           })) {
        return false;
    }

    // expose the count
    return Utils::parseUint32(text, tickCount);
}

} // namespace

bool readBotScript(const std::string_view scriptText, std::vector<ScriptStep> &scriptSteps)
{
    // read the lines, a script that fails leaves no step behind
    static constexpr size_t maximumStepCount = 1024;
    std::vector<ScriptStep> readSteps;
    size_t lineStart = 0;
    size_t lineNumber = 0;
    while (lineStart < scriptText.size()) {
        // one line without its line end, a Windows file has a carriage return in front of it
        const size_t lineEnd = std::min(scriptText.find('\n', lineStart), scriptText.size());
        std::string line(scriptText.substr(lineStart, lineEnd - lineStart));
        lineStart = lineEnd + 1;
        ++lineNumber;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        // empty lines and comments are skipped
        if (line.empty() || line.front() == '#') {
            continue;
        }

        // step is a tick count, one space and the keys
        const size_t spaceIndex = line.find(' ');
        ScriptStep scriptStep;
        if (spaceIndex == std::string::npos
            || !getTickCount(line.substr(0, spaceIndex), scriptStep.tickCount)
            || scriptStep.tickCount == 0) {
            Utils::logWarning("Bot script line " + std::to_string(lineNumber)
                              + " has no tick count above zero followed by a space and the keys");
            return false;
        }

        // keys are w, a, s, d and f once each, or a minus for none
        const std::string keys = line.substr(spaceIndex + 1);
        if (keys.empty()) {
            Utils::logWarning("Bot script line " + std::to_string(lineNumber) + " has no keys");
            return false;
        }
        const bool keysKnown
            = keys == "-" || std::all_of(keys.cbegin(), keys.cend(), [&scriptStep](const char key) {
                  // key must be known and must not repeat
                  const uint8_t inputFlag = getInputFlagWithKey(key);
                  if (inputFlag == 0 || (scriptStep.inputFlags & inputFlag) != 0) {
                      return false;
                  }
                  scriptStep.inputFlags = static_cast<uint8_t>(scriptStep.inputFlags | inputFlag);
                  return true;
              });
        if (!keysKnown) {
            Utils::logWarning("Bot script line " + std::to_string(lineNumber)
                              + " has a key that is unknown or repeated");
            return false;
        }

        // script must stay small
        if (readSteps.size() >= maximumStepCount) {
            Utils::logWarning("Bot script has more steps than the limit of "
                              + std::to_string(maximumStepCount));
            return false;
        }
        readSteps.push_back(scriptStep);
    }

    // script must have a step
    if (readSteps.empty()) {
        Utils::logWarning("Bot script has no step");
        return false;
    }

    // expose the steps
    scriptSteps = readSteps;
    return true;
}

BotClient::BotClient(Context::Context &context,
                     const Clock::Clock &clock,
                     const std::string_view name,
                     const BotConfiguration &botConfiguration)
    : clock(clock)
    , botConfiguration(botConfiguration)
    , playerClient(context, clock, name, getPlayerConfiguration(botConfiguration))
    , random(botConfiguration.seed)
    , scriptSteps()
    , scriptIndex(0)
    , stepTicksLeft(0)
    , currentInputFlags(0)
    , lastChosenTick(0)
    , chosenInputCount(0)
    , baselineSet(false)
{}

BotClient::~BotClient()
{
    // invoke clean up procedure
    this->playerClient.close();
}

bool BotClient::start()
{
    // the behaviour must be one that this bot knows
    if (this->botConfiguration.botBehaviourType == ArenaDefinitions::BotBehaviourType::UNKNOWN) {
        Utils::logWarning("Bot has an unknown behaviour");
        return false;
    }

    // a scripted bot needs a script that reads
    if (this->botConfiguration.botBehaviourType == ArenaDefinitions::BotBehaviourType::SCRIPTED
        && !readBotScript(this->botConfiguration.scriptText, this->scriptSteps)) {
        return false;
    }

    // start the client core
    return this->playerClient.start();
}

Poller::PollStatusType BotClient::runOnce(const std::chrono::milliseconds timeout)
{
    // run the client core first, it may move the room tick
    const Poller::PollStatusType pollStatusType = this->playerClient.runOnce(timeout);

    // only a bot that plays chooses inputs
    if (this->playerClient.getClientStateType() != ArenaDefinitions::ClientStateType::PLAYING) {
        return pollStatusType;
    }

    // the first tick of the play is the baseline, the behaviour starts there
    const bool cheating = this->botConfiguration.botBehaviourType
                              == ArenaDefinitions::BotBehaviourType::SPEED_HACK
                          || this->botConfiguration.botBehaviourType
                                 == ArenaDefinitions::BotBehaviourType::INPUT_FLOOD;
    const uint64_t tick = this->playerClient.getEstimatedTick(this->clock.getTime());
    if (!this->baselineSet) {
        this->baselineSet = true;
        this->lastChosenTick = tick;
        this->playerClient.setInputFlags(this->getInputFlags(tick));
        if (cheating) {
            this->sendCheatInputs(tick);
        }
        return pollStatusType;
    }

    // every passed tick gets its choice in order, the behaviour follows the ticks and not the polls
    static constexpr uint64_t maximumChosenTickCount = 1000;
    uint64_t firstTick = this->lastChosenTick + 1;
    if (tick > this->lastChosenTick + maximumChosenTickCount) {
        firstTick = tick - maximumChosenTickCount + 1;
    }
    for (uint64_t chosenTick = firstTick; chosenTick <= tick; ++chosenTick) {
        // the client core sends the flags of the newest choice
        this->playerClient.setInputFlags(this->getInputFlags(chosenTick));
        if (cheating) {
            this->sendCheatInputs(chosenTick);
        }
        this->lastChosenTick = chosenTick;
    }

    // expose the result of the poll
    return pollStatusType;
}

void BotClient::leave()
{
    // leave the room
    this->playerClient.leave();
}

const PlayerClient::PlayerClient &BotClient::getPlayerClient() const
{
    // expose the client core
    return this->playerClient;
}

ArenaDefinitions::BotBehaviourType BotClient::getBotBehaviourType() const
{
    // expose the behaviour
    return this->botConfiguration.botBehaviourType;
}

uint64_t BotClient::getChosenInputCount() const
{
    // expose the count
    return this->chosenInputCount;
}

uint8_t BotClient::getInputFlags([[maybe_unused]] const uint64_t tick)
{
    // a scripted bot plays the step of its script, the script repeats
    if (this->botConfiguration.botBehaviourType == ArenaDefinitions::BotBehaviourType::SCRIPTED) {
        if (this->stepTicksLeft == 0) {
            const ScriptStep &scriptStep = this->scriptSteps.at(this->scriptIndex);
            this->currentInputFlags = scriptStep.inputFlags;
            this->stepTicksLeft = scriptStep.tickCount;
            this->scriptIndex = (this->scriptIndex + 1) % this->scriptSteps.size();
        }
        --this->stepTicksLeft;
        ++this->chosenInputCount;
        return this->currentInputFlags;
    }

    // a random bot walks in a direction for a while and fires now and then
    if (this->botConfiguration.botBehaviourType == ArenaDefinitions::BotBehaviourType::RANDOM) {
        // a walk ends after its ticks, the raw generator output is the same on every platform
        static constexpr std::array<uint8_t, 9> directionFlags
            = {0,
               ArenaDefinitions::INPUT_UP,
               ArenaDefinitions::INPUT_DOWN,
               ArenaDefinitions::INPUT_LEFT,
               ArenaDefinitions::INPUT_RIGHT,
               ArenaDefinitions::INPUT_UP | ArenaDefinitions::INPUT_LEFT,
               ArenaDefinitions::INPUT_UP | ArenaDefinitions::INPUT_RIGHT,
               ArenaDefinitions::INPUT_DOWN | ArenaDefinitions::INPUT_LEFT,
               ArenaDefinitions::INPUT_DOWN | ArenaDefinitions::INPUT_RIGHT};
        static constexpr uint32_t minimumWalkTicks = 5;
        static constexpr uint32_t walkTickRange = 20;
        static constexpr uint32_t fireOdds = 8;
        if (this->stepTicksLeft == 0) {
            this->currentInputFlags = directionFlags.at(this->random() % directionFlags.size());
            this->stepTicksLeft = minimumWalkTicks
                                  + static_cast<uint32_t>(this->random() % walkTickRange);
        }
        --this->stepTicksLeft;
        ++this->chosenInputCount;

        // a shot is a flag of this tick only
        uint8_t inputFlags = this->currentInputFlags;
        if (this->random() % fireOdds == 0) {
            inputFlags = static_cast<uint8_t>(inputFlags | ArenaDefinitions::INPUT_FIRE);
        }
        return inputFlags;
    }

    // the other behaviours hold no flags, the cheats send their own inputs
    return 0;
}

void BotClient::sendCheatInputs(const uint64_t tick)
{
    // a speed hack sends inputs for ticks that lie beyond the lead window of the room
    static constexpr uint32_t speedHackInputCount = 2;
    static constexpr uint32_t inputFloodCount = 8;
    if (this->botConfiguration.botBehaviourType == ArenaDefinitions::BotBehaviourType::SPEED_HACK) {
        for (uint32_t index = 0; index < speedHackInputCount; ++index) {
            const uint64_t futureTick = tick + ArenaSettings::MAXIMUM_INPUT_LEAD_TICKS + 1 + index;
            [[maybe_unused]] const bool sent
                = this->playerClient.sendInputForTick(futureTick, ArenaDefinitions::INPUT_RIGHT);
            ++this->chosenInputCount;
        }
        return;
    }

    // a flood sends many inputs for the same tick, the room takes one
    for (uint32_t index = 0; index < inputFloodCount; ++index) {
        [[maybe_unused]] const bool sent
            = this->playerClient.sendInputForTick(tick + 1, ArenaDefinitions::INPUT_RIGHT);
        ++this->chosenInputCount;
    }
}

} // namespace netcom::BotClient
