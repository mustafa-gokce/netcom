#include <chrono>
#include <cstdint>
#include <limits>
#include <string>

#include "../../../core/include/Endpoint.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/RetryReport.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Poller.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../include/ArenaDefinitions.h"
#include "../include/ArenaMessages.h"
#include "../include/ArenaSettings.h"
#include "../include/PlayerClient.h"

namespace {

/*
 * Get the state line that a headless player prints once a second.
 */
[[nodiscard]] std::string getStateLine(const netcom::PlayerClient::PlayerClient &playerClient,
                                       const std::chrono::milliseconds currentTime)
{
    // the counters of the overlay in one line
    const netcom::PlayerClient::PlayerStatistics playerStatistics = playerClient
                                                                        .getPlayerStatistics();
    return "state "
           + std::string(
               netcom::ArenaDefinitions::fromClientStateType(playerStatistics.clientStateType))
           + " room " + std::to_string(playerStatistics.roomId) + " entity "
           + std::to_string(playerStatistics.entityId) + " tick "
           + std::to_string(playerClient.getEstimatedTick(currentTime)) + " rtt "
           + std::to_string(playerStatistics.roundTripTime.count()) + " ms inputs "
           + std::to_string(playerStatistics.sentInputCount) + " acknowledged "
           + std::to_string(playerStatistics.acknowledgedSequence) + " keyframes "
           + std::to_string(playerStatistics.keyframeCount) + " deltas "
           + std::to_string(playerStatistics.deltaCount) + " nacks "
           + std::to_string(playerStatistics.nackCount) + " corrections "
           + std::to_string(playerStatistics.correctionCount) + " rejoins "
           + std::to_string(playerStatistics.rejoinCount);
}

/*
 * Get the reason that a player ended with, empty for a player that left.
 */
[[nodiscard]] std::string getEndReason(const netcom::PlayerClient::PlayerClient &playerClient)
{
    // each end has its reason
    using namespace netcom;
    const PlayerClient::PlayerStatistics playerStatistics = playerClient.getPlayerStatistics();
    if (playerStatistics.clientStateType == ArenaDefinitions::ClientStateType::KICKED) {
        return "kicked by the room: "
               + std::string(
                   ArenaDefinitions::getKickReasonTypeText(playerStatistics.kickReasonType));
    }
    if (playerStatistics.clientStateType == ArenaDefinitions::ClientStateType::REFUSED) {
        return "refused: "
               + std::string(
                   ArenaDefinitions::getArenaStatusTypeText(playerStatistics.arenaStatusType));
    }
    if (playerStatistics.clientStateType == ArenaDefinitions::ClientStateType::GAVE_UP) {
        RetryReport::RetryReport retryReport;
        if (playerClient.getRetryReport(retryReport)) {
            return "gave up: " + RetryReport::getRetryReportText(retryReport);
        }
        return "gave up";
    }
    return std::string();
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
    CommandLine::CommandLine commandLine("netcom_arena_player", versionText);
    commandLine.addTextOption("--room",
                              "ENDPOINT",
                              "command endpoint of a room node, joins it without a lobby",
                              "");
    commandLine.addTextOption("--lobby",
                              "ENDPOINT",
                              "lobby that places the player, used when --room is not given",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                       ArenaSettings::LOBBY_PORT));
    commandLine.addTextOption("--name",
                              "NAME",
                              "name of the player, 1 to 16 letters, digits, minus or underscore",
                              ArenaSettings::DEFAULT_PLAYER_NAME);
    commandLine.addNumberOption("--room-id",
                                "N",
                                "room of a join with --room, zero for any room of the node",
                                0,
                                0,
                                std::numeric_limits<uint32_t>::max());
    commandLine.addTextOption(
        "--keys",
        "DIRECTORY",
        "directory with the public keys arena_lobby and arena_room, an empty text uses no CURVE",
        "");
    commandLine.addTextOption(
        "--trace",
        "FILE",
        "CSV file of the true, received, predicted and rendered positions of every frame",
        "");
    commandLine.addFlag("--no-prediction", "draw the own player only where the room put it");
    commandLine.addFlag("--no-interpolation", "draw the others at the newest snapshot");
    commandLine.addFlag("--headless", "run without the terminal and print the state once a second");
    commandLine.addNumberOption("--seed",
                                "N",
                                "seed of the rejoin jitter",
                                1,
                                0,
                                std::numeric_limits<uint32_t>::max());
    commandLine.addNumberOption("--seconds",
                                "N",
                                "run time in seconds, zero runs until q, Ctrl-C or a give-up",
                                0,
                                0,
                                86400);
    commandLine.addNote("keys: arrows or w, a, s, d move, space or f fires, q leaves");
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // name must be one that the room accepts
    const std::string name = commandLine.getText("--name");
    if (!ArenaMessages::getNameValid(name)) {
        return commandLine.refuse("--name needs 1 to 16 letters, digits, minus or underscore");
    }

    // a player needs a room or a lobby, the room wins
    PlayerClient::PlayerConfiguration playerConfiguration;
    playerConfiguration.name = name;
    playerConfiguration.roomEndpoint = commandLine.getText("--room");
    if (commandLine.getText("--room").empty()) {
        playerConfiguration.lobbyEndpoint = commandLine.getText("--lobby");
    }
    playerConfiguration.roomId = static_cast<uint32_t>(commandLine.getNumber("--room-id"));
    playerConfiguration.keyDirectory = commandLine.getText("--keys");
    playerConfiguration.prediction = !commandLine.getFlag("--no-prediction");
    playerConfiguration.interpolation = !commandLine.getFlag("--no-interpolation");
    playerConfiguration.interactive = !commandLine.getFlag("--headless");
    playerConfiguration.automaticInput = true;
    playerConfiguration.tracePath = commandLine.getText("--trace");
    playerConfiguration.seed = static_cast<uint32_t>(commandLine.getNumber("--seed"));

    // a Ctrl-C ends the play like q does
    Utils::installStopHandlers();

    // the context is declared first, so it is destroyed after every socket
    Context::Context context;
    HostClock::HostClock clock;
    PlayerClient::PlayerClient playerClient(context, clock, name, playerConfiguration);
    if (!playerClient.start()) {
        Utils::printErrorLine("netcom_arena_player: can not start, a terminal needs a console, "
                              "--headless runs without one");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // play until the end of the play, the time limit or a stop
    const std::chrono::milliseconds startTime = clock.getTime();
    const std::chrono::seconds runTime(static_cast<int64_t>(commandLine.getNumber("--seconds")));
    std::chrono::milliseconds nextStateTime = startTime;
    while (Utils::getRunning() && playerClient.getActive()) {
        // one turn of the reactor
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = playerClient.runOnce(
            ArenaSettings::CLIENT_POLL_PERIOD_MSEC);
        const std::chrono::milliseconds currentTime = clock.getTime();

        // a headless player prints its state once a second
        if (commandLine.getFlag("--headless") && currentTime >= nextStateTime) {
            Utils::printLine(getStateLine(playerClient, currentTime));
            nextStateTime = currentTime + ArenaSettings::STATE_PERIOD_MSEC;
        }

        // the time limit ends the play
        if (runTime > std::chrono::seconds::zero() && currentTime - startTime >= runTime) {
            break;
        }
    }

    // a player who is still in the room leaves it
    playerClient.leave();
    if (commandLine.getFlag("--headless")) {
        Utils::printLine(getStateLine(playerClient, clock.getTime()));
    }
    const std::string endReason = getEndReason(playerClient);
    playerClient.close();

    // an end that was not a leave is a failure with its reason
    if (!endReason.empty()) {
        Utils::printErrorLine("netcom_arena_player: " + endReason);
        return CommonSettings::FAILED_EXIT_CODE;
    }
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
