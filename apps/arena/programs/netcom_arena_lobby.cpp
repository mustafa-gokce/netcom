#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../../../core/include/Endpoint.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../security/include/Crypto.h"
#include "../../../transport/include/Context.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../include/ArenaSettings.h"
#include "../include/Lobby.h"

namespace {

/*
 * Write the bytes to a new file that only its owner can read and write, where the system knows owners.
 * Get false when the file exists or can not be written completely.
 */
[[nodiscard]] bool writeNewSecretFile(const std::string &path, const std::vector<uint8_t> &bytes)
{
    /*
     * NOTE: O_EXCL refuses an existing file in the same call that creates the new one, so no key is overwritten.
     * Windows opens a file in text mode without O_BINARY and would write the key byte 10 as two bytes.
     */
#if defined(O_BINARY)
    static constexpr int openFlags = O_WRONLY | O_CREAT | O_EXCL | O_BINARY;
#else
    static constexpr int openFlags = O_WRONLY | O_CREAT | O_EXCL;
#endif
    const int handle = ::open(path.c_str(), openFlags, S_IRUSR | S_IWUSR);
    if (handle < 0) {
        return false;
    }

    // write every byte, a key is far below the 32-bit count that one call of every system takes
    size_t writtenSize = 0;
    while (writtenSize < bytes.size()) {
        const int64_t result = ::write(handle,
                                       bytes.data() + writtenSize,
                                       static_cast<uint32_t>(bytes.size() - writtenSize));
        if (result <= 0) {
            [[maybe_unused]] const int closeResult = ::close(handle);
            [[maybe_unused]] const int removeResult = std::remove(path.c_str());
            return false;
        }
        writtenSize += static_cast<size_t>(result);
    }

    // a key whose last bytes did not reach the disk is removed
    if (::close(handle) != 0) {
        [[maybe_unused]] const int removeResult = std::remove(path.c_str());
        return false;
    }

    // file written successfully
    return true;
}

/*
 * Read the ticket key of a file, get false when the file is missing or has not the size of the key.
 */
[[nodiscard]] bool readTicketKey(const std::string &path, std::vector<uint8_t> &ticketKey)
{
    // read every byte of the file
    std::ifstream file(path, std::ios::binary);
    if (!file.good()) {
        return false;
    }
    ticketKey.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return ticketKey.size() == netcom::ArenaSettings::TICKET_KEY_SIZE;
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
    CommandLine::CommandLine commandLine("netcom_arena_lobby", versionText);
    commandLine.addTextOption("--endpoint",
                              "ENDPOINT",
                              "ROUTER of the players and the room nodes",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                       ArenaSettings::LOBBY_PORT));
    commandLine.addTextOption("--spectator-endpoint",
                              "ENDPOINT",
                              "spectator XPUB of the proxy, an empty text runs without spectators",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                       ArenaSettings::LOBBY_SPECTATOR_PORT));
    commandLine
        .addTextOption("--ticket-key",
                       "FILE",
                       "file with the ticket key, an empty text places open rooms without tickets",
                       "");
    commandLine.addTextOption(
        "--generate-ticket-key",
        "FILE",
        "write a new random ticket key to the file and exit, an existing file is refused",
        "");
    commandLine.addTextOption(
        "--keys",
        "DIRECTORY",
        "directory with the arena_lobby CURVE key pair, an empty text runs without CURVE",
        "");
    commandLine.addNumberOption("--room-size",
                                "N",
                                "players that the lobby places into one room",
                                ArenaSettings::ROOM_PLAYER_COUNT,
                                1,
                                ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM);
    commandLine.addNumberOption("--seed",
                                "N",
                                "seed of the placement",
                                1,
                                0,
                                std::numeric_limits<uint32_t>::max());
    commandLine.addNumberOption("--seconds",
                                "N",
                                "run time in seconds, zero runs until a stop",
                                0,
                                0,
                                86400);
    ProgramRunner::addControlOption(commandLine,
                                    Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                             ArenaSettings::LOBBY_CONTROL_PORT));
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // a new ticket key is written and the program ends, the key itself is never printed
    const std::string generatePath = commandLine.getText("--generate-ticket-key");
    if (!generatePath.empty()) {
        const std::vector<uint8_t> newKey = Crypto::getRandomBytes(ArenaSettings::TICKET_KEY_SIZE);
        if (newKey.size() != ArenaSettings::TICKET_KEY_SIZE
            || !writeNewSecretFile(generatePath, newKey)) {
            // warn the user
            const std::string warningMessage
                = "Can not write a new ticket key to " + generatePath
                  + ", the file exists or can not be created: an existing key is never replaced, "
                    "write the key to a new file and install it with tools/deploy_keys.sh "
                    "SOURCE_DIRECTORY KEY_DIRECTORY --ticket-key FILE --replace";
            Utils::logWarning(warningMessage);

            // do not proceed further
            return CommonSettings::FAILED_EXIT_CODE;
        }

        // notify the user
        const std::string writtenLine = "Wrote a new ticket key of "
                                        + std::to_string(ArenaSettings::TICKET_KEY_SIZE)
                                        + " bytes to " + generatePath;
        Utils::printLine(writtenLine);
        return CommonSettings::SUCCEEDED_EXIT_CODE;
    }

    // the ticket key must load when it is named
    Lobby::LobbyConfiguration lobbyConfiguration;
    lobbyConfiguration.endpoint = commandLine.getText("--endpoint");
    lobbyConfiguration.spectatorEndpoint = commandLine.getText("--spectator-endpoint");
    lobbyConfiguration.keyDirectory = commandLine.getText("--keys");
    lobbyConfiguration.roomPlayerCount = static_cast<size_t>(commandLine.getNumber("--room-size"));
    lobbyConfiguration.seed = static_cast<uint32_t>(commandLine.getNumber("--seed"));
    const std::string ticketKeyPath = commandLine.getText("--ticket-key");
    if (!ticketKeyPath.empty() && !readTicketKey(ticketKeyPath, lobbyConfiguration.ticketKey)) {
        // warn the user
        const std::string warningMessage = "Can not read a ticket key of "
                                           + std::to_string(ArenaSettings::TICKET_KEY_SIZE)
                                           + " bytes from " + ticketKeyPath;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // start the control server first, so a script can stop the lobby from the first moment
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_arena_lobby");
    if (!programRunner.start(commandLine.getText("--control"))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // start the lobby with its spectator proxy
    Lobby::Lobby lobby(context, hostClock, "lobby", lobbyConfiguration);
    if (!lobby.start()) {
        // warn the user
        const std::string warningMessage = "The lobby can not start on "
                                           + lobbyConfiguration.endpoint;
        Utils::logWarning(warningMessage);

        // do not proceed further
        programRunner.close();
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("Lobby", lobby.getEndpoint());
    if (!lobby.getSpectatorEndpoint().empty()) {
        ProgramRunner::printStarted("SpectatorProxy", lobby.getSpectatorEndpoint());
    }

    // serve the control requests until a stop or the end of the run time
    const uint64_t seconds = commandLine.getNumber("--seconds");
    const std::chrono::milliseconds endTime = hostClock.getTime()
                                              + std::chrono::seconds(static_cast<int64_t>(seconds));
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        // the lobby counters are the statistics of the control endpoint
        const Lobby::LobbyStatistics lobbyStatistics = lobby.getLobbyStatistics();
        programRunner.setStatistic("nodes", lobbyStatistics.nodeCount);
        programRunner.setStatistic("rooms", lobbyStatistics.roomCount);
        programRunner.setStatistic("players", lobbyStatistics.playerCount);
        programRunner.setStatistic("matches", lobbyStatistics.matchCount);
        programRunner.setStatistic("matches_refused", lobbyStatistics.refusedMatchCount);
        programRunner.setStatistic("no_node", lobbyStatistics.noNodeCount);
        programRunner.setStatistic("tickets", lobbyStatistics.ticketCount);
        programRunner.setStatistic("dead_nodes", lobbyStatistics.deadNodeCount);
        programRunner.setStatistic("replaced_players", lobbyStatistics.replacedPlayerCount);
        programRunner.setStatistic("unplaced_players", lobbyStatistics.unplacedPlayerCount);
        programRunner.setStatistic("reservations", lobbyStatistics.reservationCount);
        programRunner.setStatistic("reports_refused", lobbyStatistics.refusedReportCount);
        programRunner.setStatistic("rate_limited", lobbyStatistics.rateLimitedCount);
        programRunner.setStatistic("unsupported", lobbyStatistics.unsupportedCount);
        programRunner.setStatistic("malformed", lobbyStatistics.malformedCount);
        programRunner.setStatistic("spectator_nodes", lobbyStatistics.spectatorStatistics.nodeCount);
        programRunner.setStatistic("spectator_forwarded",
                                   lobbyStatistics.spectatorStatistics.forwardedCount);
        programRunner.setStatistic("spectator_multipart_refused",
                                   lobbyStatistics.spectatorStatistics.refusedMultipartCount);
        programRunner.setStatistic("spectator_subscriptions",
                                   lobbyStatistics.spectatorStatistics.subscriptionCount);
        programRunner.setStatistic("spectator_unsubscriptions",
                                   lobbyStatistics.spectatorStatistics.unsubscriptionCount);
        programRunner.setStatistic("spectator_subscriptions_refused",
                                   lobbyStatistics.spectatorStatistics.refusedSubscriptionCount);
        if (seconds > 0 && hostClock.getTime() >= endTime) {
            break;
        }
    }

    // stop the lobby before the control server
    lobby.stop();
    programRunner.close();
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
