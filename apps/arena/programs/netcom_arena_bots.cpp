#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

#include "../../../core/include/Endpoint.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Poller.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../include/ArenaDefinitions.h"
#include "../include/ArenaSettings.h"
#include "../include/BotClient.h"

namespace {

/*
 * Read the whole text of a file, get false when the file can not be read.
 */
[[nodiscard]] bool readTextFile(const std::string &path, std::string &text)
{
    // read every byte of the file
    std::ifstream file(path, std::ios::binary);
    if (!file.good()) {
        return false;
    }
    text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return true;
}

/*
 * Get the behaviour of a command line text such as speed-hack.
 */
[[nodiscard]] netcom::ArenaDefinitions::BotBehaviourType getBehaviourWithText(const std::string &text)
{
    // the definitions know the names in upper case with underscores
    std::string definitionText = text;
    std::transform(definitionText.begin(),
                   definitionText.end(),
                   definitionText.begin(),
                   [](const char character) {
                       if (character == '-') {
                           return '_';
                       }
                       return static_cast<char>(character >= 'a' && character <= 'z'
                                                    ? character - 'a' + 'A'
                                                    : character);
                   });
    return netcom::ArenaDefinitions::toBotBehaviourType(definitionText);
}

/*
 * Get the number of bots in a state.
 */
[[nodiscard]] uint64_t getBotCount(
    const std::vector<std::unique_ptr<netcom::BotClient::BotClient>> &botClients,
    const netcom::ArenaDefinitions::ClientStateType clientStateType)
{
    // count the bots whose client core is in the state
    return static_cast<uint64_t>(
        std::count_if(botClients.cbegin(),
                      botClients.cend(),
                      [clientStateType](
                          const std::unique_ptr<netcom::BotClient::BotClient> &botClient) {
                          return botClient->getPlayerClient().getClientStateType()
                                 == clientStateType;
                      }));
}

/*
 * Get the number of inputs that the bots sent.
 */
[[nodiscard]] uint64_t getSentInputCount(
    const std::vector<std::unique_ptr<netcom::BotClient::BotClient>> &botClients)
{
    // add the counters of the client cores
    return std::accumulate(
        botClients.cbegin(),
        botClients.cend(),
        static_cast<uint64_t>(0),
        [](const uint64_t count, const std::unique_ptr<netcom::BotClient::BotClient> &botClient) {
            return count + botClient->getPlayerClient().getPlayerStatistics().sentInputCount;
        });
}

} // namespace

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_arena_bots", versionText);
    commandLine.addTextOption("--room",
                              "ENDPOINT",
                              "command endpoint of a room node, the bots join it without a lobby",
                              "");
    commandLine.addTextOption("--lobby",
                              "ENDPOINT",
                              "lobby that places the bots, used when --room is not given",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                       ArenaSettings::LOBBY_PORT));
    commandLine.addNumberOption("--count",
                                "N",
                                "bots of this process",
                                ArenaSettings::DEFAULT_BOT_COUNT,
                                1,
                                ArenaSettings::MAXIMUM_BOTS_PER_PROCESS);
    commandLine.addNumberOption("--first-index",
                                "N",
                                "index of the first bot, the bots are named bot-<index>",
                                0,
                                0,
                                std::numeric_limits<uint32_t>::max());
    commandLine.addNumberOption("--seed",
                                "N",
                                "seed of the behaviours, bot i uses seed + i",
                                1,
                                0,
                                std::numeric_limits<uint32_t>::max());
    commandLine.addTextOption("--behaviour",
                              "BEHAVIOUR",
                              "behaviour of every bot",
                              "random",
                              std::vector<std::string>(
                                  {"random", "scripted", "idle", "speed-hack", "input-flood"}));
    commandLine.addTextOption("--script", "FILE", "script of the scripted behaviour", "");
    commandLine.addTextOption(
        "--keys",
        "DIRECTORY",
        "directory with the public keys arena_lobby and arena_room, an empty text uses no CURVE",
        "");
    commandLine.addNumberOption("--seconds",
                                "N",
                                "run time in seconds, zero runs until a stop",
                                0,
                                0,
                                86400);
    ProgramRunner::addControlOption(commandLine, "");
    commandLine.addNote(
        "the last line is the summary: bots, playing, gave up, kicked and refused counts");
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // behaviour of the bots, a scripted bot needs its script
    const ArenaDefinitions::BotBehaviourType botBehaviourType = getBehaviourWithText(
        commandLine.getText("--behaviour"));
    std::string scriptText;
    if (botBehaviourType == ArenaDefinitions::BotBehaviourType::SCRIPTED) {
        if (commandLine.getText("--script").empty()) {
            return commandLine.refuse("--behaviour scripted needs --script FILE");
        }
        std::vector<BotClient::ScriptStep> scriptSteps;
        if (!readTextFile(commandLine.getText("--script"), scriptText)
            || !BotClient::readBotScript(scriptText, scriptSteps)) {
            Utils::printErrorLine("netcom_arena_bots: the script " + commandLine.getText("--script")
                                  + " can not be read");
            return CommonSettings::FAILED_EXIT_CODE;
        }
    }

    // bots need a room or a lobby, the room wins
    const std::string roomEndpoint = commandLine.getText("--room");
    std::string lobbyEndpoint;
    if (roomEndpoint.empty()) {
        lobbyEndpoint = commandLine.getText("--lobby");
    }

    // the control server answers with the counters of the bots
    Utils::installStopHandlers();
    Context::Context context(ArenaSettings::BOT_IO_THREAD_COUNT,
                             ArenaSettings::BOT_MAXIMUM_SOCKET_COUNT);
    HostClock::HostClock clock;
    ProgramRunner::ProgramRunner programRunner(context, clock, "netcom_arena_bots");
    if (!programRunner.start(commandLine.getText("--control"))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // create the bots, each one with its name, its seed and its client core
    const size_t botCount = static_cast<size_t>(commandLine.getNumber("--count"));
    const uint64_t firstIndex = commandLine.getNumber("--first-index");
    const uint64_t seed = commandLine.getNumber("--seed");
    std::vector<std::unique_ptr<BotClient::BotClient>> botClients;
    uint64_t failedStartCount = 0;
    for (size_t index = 0; index < botCount; ++index) {
        // the seed counts up from bot to bot
        BotClient::BotConfiguration botConfiguration;
        botConfiguration.botBehaviourType = botBehaviourType;
        botConfiguration.seed = static_cast<uint32_t>(seed + index);
        botConfiguration.scriptText = scriptText;
        botConfiguration.playerConfiguration.roomEndpoint = roomEndpoint;
        botConfiguration.playerConfiguration.lobbyEndpoint = lobbyEndpoint;
        botConfiguration.playerConfiguration.keyDirectory = commandLine.getText("--keys");
        botConfiguration.playerConfiguration.prediction = false;
        botConfiguration.playerConfiguration.interpolation = false;
        botConfiguration.playerConfiguration.interactive = false;
        botConfiguration.playerConfiguration.automaticInput = true;
        botConfiguration.playerConfiguration.seed = botConfiguration.seed;

        // a bot that can not start never plays and counts as given up
        const std::string name = "bot-" + std::to_string(firstIndex + index);
        botClients.push_back(std::unique_ptr<BotClient::BotClient>(
            new BotClient::BotClient(context, clock, name, botConfiguration)));
        if (!botClients.back()->start()) {
            Utils::logWarning("Bot " + name + " can not start");
            ++failedStartCount;
        }
    }

    // run the bots round-robin, one wait for all of them keeps the loop from spinning
    const std::chrono::milliseconds startTime = clock.getTime();
    const std::chrono::seconds runTime(static_cast<int64_t>(commandLine.getNumber("--seconds")));
    bool running = Utils::getRunning();
    while (running) {
        // every bot gets its turn without waiting
        std::for_each(botClients.cbegin(),
                      botClients.cend(),
                      [](const std::unique_ptr<BotClient::BotClient> &botClient) {
                          [[maybe_unused]] const Poller::PollStatusType pollStatusType
                              = botClient->runOnce(std::chrono::milliseconds::zero());
                      });

        // the counters of the control server
        programRunner.setStatistic("bots", botCount);
        programRunner.setStatistic("playing",
                                   getBotCount(botClients,
                                               ArenaDefinitions::ClientStateType::PLAYING));
        programRunner.setStatistic("gave_up",
                                   getBotCount(botClients,
                                               ArenaDefinitions::ClientStateType::GAVE_UP)
                                       + failedStartCount);
        programRunner.setStatistic("kicked",
                                   getBotCount(botClients,
                                               ArenaDefinitions::ClientStateType::KICKED));
        programRunner.setStatistic("refused",
                                   getBotCount(botClients,
                                               ArenaDefinitions::ClientStateType::REFUSED));
        programRunner.setStatistic("inputs", getSentInputCount(botClients));

        // one wait of the round, a control request or the poll period
        running = programRunner.serve(ArenaSettings::CLIENT_POLL_PERIOD_MSEC)
                  && Utils::getRunning();
        if (runTime > std::chrono::seconds::zero() && clock.getTime() - startTime >= runTime) {
            running = false;
        }
    }

    // the summary counts the bots before they leave
    const uint64_t playingCount = getBotCount(botClients,
                                              ArenaDefinitions::ClientStateType::PLAYING);
    const uint64_t gaveUpCount = getBotCount(botClients, ArenaDefinitions::ClientStateType::GAVE_UP)
                                 + failedStartCount;
    const uint64_t kickedCount = getBotCount(botClients, ArenaDefinitions::ClientStateType::KICKED);
    const uint64_t refusedCount = getBotCount(botClients,
                                              ArenaDefinitions::ClientStateType::REFUSED);
    const uint64_t inputCount = getSentInputCount(botClients);

    // the bots leave their rooms
    std::for_each(botClients.cbegin(),
                  botClients.cend(),
                  [](const std::unique_ptr<BotClient::BotClient> &botClient) {
                      botClient->leave();
                  });

    // the last line is the summary that scripts parse
    Utils::printLine("bots: " + std::to_string(botCount) + " playing "
                     + std::to_string(playingCount) + " gave-up " + std::to_string(gaveUpCount)
                     + " kicked " + std::to_string(kickedCount) + " refused "
                     + std::to_string(refusedCount) + " inputs " + std::to_string(inputCount));
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
