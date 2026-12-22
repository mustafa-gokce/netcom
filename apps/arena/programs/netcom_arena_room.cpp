#include <chrono>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "../../../core/include/Endpoint.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../include/ArenaSettings.h"
#include "../include/RoomServer.h"

namespace {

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

/*
 * Get the loopback TCP endpoint of the default port moved by the node number, node N adds N - 1.
 */
[[nodiscard]] std::string getDefaultEndpoint(const uint16_t defaultPort, const uint64_t node)
{
    // expose the endpoint
    return netcom::Endpoint::getTcpEndpoint(netcom::Settings::LOOPBACK_ADDRESS,
                                            static_cast<uint16_t>(defaultPort + node - 1));
}

/*
 * Get the endpoint of the option, or the default endpoint of the node.
 */
[[nodiscard]] std::string getNodeEndpoint(const netcom::CommandLine::CommandLine &commandLine,
                                          const std::string &option,
                                          const uint16_t defaultPort,
                                          const uint64_t node)
{
    // an endpoint that the user gave is used as it is
    if (commandLine.getGiven(option) && !commandLine.getText(option).empty()) {
        return commandLine.getText(option);
    }

    // the default port moves with the node number
    return getDefaultEndpoint(defaultPort, node);
}

/*
 * Get the usage text of an endpoint option with the default endpoint of node 1.
 */
[[nodiscard]] std::string getEndpointDescription(const std::string &socketText,
                                                 const uint16_t defaultPort)
{
    // expose the description
    return socketText + ", an empty text is " + getDefaultEndpoint(defaultPort, 1) + " for node 1";
}

/*
 * Check whether an address is a wildcard, which a player can not connect to.
 */
[[nodiscard]] bool getWildcardAddress(const std::string &address)
{
    // the wildcard host and the any addresses of IPv4 and IPv6
    static constexpr std::string_view wildcardHost = "*";
    static constexpr std::string_view anyIpv4Address = "0.0.0.0";
    static constexpr std::string_view anyIpv6Address = "::";
    return address.empty() || address == wildcardHost || address == anyIpv4Address
           || address == anyIpv6Address;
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
    CommandLine::CommandLine commandLine("netcom_arena_room", versionText);
    commandLine.addNumberOption("--node",
                                "N",
                                "number of the room node, node N adds N - 1 to every default port",
                                1,
                                1,
                                ArenaSettings::MAXIMUM_NODE_NUMBER);
    commandLine.addTextOption("--endpoint",
                              "ENDPOINT",
                              getEndpointDescription("command ROUTER of the players",
                                                     ArenaSettings::ROOM_COMMAND_PORT),
                              "");
    commandLine.addTextOption("--snapshot-endpoint",
                              "ENDPOINT",
                              getEndpointDescription("snapshot PUB of the room topics",
                                                     ArenaSettings::ROOM_SNAPSHOT_PORT),
                              "");
    commandLine.addTextOption("--spectator-endpoint",
                              "ENDPOINT",
                              getEndpointDescription("spectator XPUB of the delayed feeds",
                                                     ArenaSettings::ROOM_SPECTATOR_PORT),
                              "");
    commandLine.addTextOption(
        "--advertise",
        "ADDRESS",
        "address in the endpoints that the node reports to the lobby, never a wildcard",
        Settings::LOOPBACK_ADDRESS);
    commandLine.addTextOption("--lobby",
                              "ENDPOINT",
                              "lobby that the node reports to, an empty text runs without a lobby",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                       ArenaSettings::LOBBY_PORT));
    commandLine.addNumberOption("--seed",
                                "N",
                                "seed of the first room, the next rooms count up from it",
                                1,
                                0,
                                std::numeric_limits<uint32_t>::max());
    commandLine.addTextOption(
        "--ticket-key",
        "FILE",
        "file with the ticket key of the lobby, an empty text accepts joins without ticket",
        "");
    commandLine.addTextOption("--keys",
                              "DIRECTORY",
                              "directory with the arena_room CURVE key pair and the "
                              "arena_lobby.key of a CURVE lobby, an empty text runs without CURVE",
                              "");
    commandLine.addTextOption(
        "--record",
        "DIRECTORY",
        "directory of the replay files of the matches, an empty text records nothing",
        "");
    commandLine.addNumberOption("--room-size",
                                "N",
                                "players of one room",
                                ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM,
                                1,
                                ArenaSettings::MAXIMUM_PLAYERS_PER_ROOM);
    commandLine.addNumberOption("--rooms",
                                "N",
                                "rooms of the node",
                                ArenaSettings::MAXIMUM_ROOM_COUNT,
                                1,
                                ArenaSettings::MAXIMUM_ROOM_COUNT);
    static constexpr uint64_t maximumRunSeconds = 86400;
    commandLine.addNumberOption("--seconds",
                                "N",
                                "run time in seconds, zero runs until a stop",
                                0,
                                0,
                                maximumRunSeconds);
    ProgramRunner::addControlOption(commandLine,
                                    getDefaultEndpoint(ArenaSettings::ROOM_CONTROL_PORT, 1));
    commandLine.addNote("--node N adds N - 1 to the port of the default --control as well");
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // the advertised address is what players connect to, a wildcard reaches nobody
    if (getWildcardAddress(commandLine.getText("--advertise"))) {
        return commandLine.refuse(
            "--advertise needs an address that players reach, not a wildcard");
    }

    // the ticket key must have exactly the size of the key, a node never starts with a weaker one
    RoomSimulation::RoomNodeConfiguration roomNodeConfiguration;
    const std::string ticketKeyPath = commandLine.getText("--ticket-key");
    if (!ticketKeyPath.empty() && !readTicketKey(ticketKeyPath, roomNodeConfiguration.ticketKey)) {
        Utils::logWarning("Can not read a ticket key of "
                          + std::to_string(ArenaSettings::TICKET_KEY_SIZE) + " bytes from "
                          + ticketKeyPath);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // node N adds N - 1 to every default port, the control endpoint too when it is not given
    const uint64_t node = commandLine.getNumber("--node");
    roomNodeConfiguration.nodeId = static_cast<uint32_t>(node);
    roomNodeConfiguration.commandEndpoint = getNodeEndpoint(commandLine,
                                                            "--endpoint",
                                                            ArenaSettings::ROOM_COMMAND_PORT,
                                                            node);
    roomNodeConfiguration.snapshotEndpoint = getNodeEndpoint(commandLine,
                                                             "--snapshot-endpoint",
                                                             ArenaSettings::ROOM_SNAPSHOT_PORT,
                                                             node);
    roomNodeConfiguration.spectatorEndpoint = getNodeEndpoint(commandLine,
                                                              "--spectator-endpoint",
                                                              ArenaSettings::ROOM_SPECTATOR_PORT,
                                                              node);
    roomNodeConfiguration.advertisedAddress = commandLine.getText("--advertise");
    roomNodeConfiguration.lobbyEndpoint = commandLine.getText("--lobby");
    roomNodeConfiguration.seed = commandLine.getNumber("--seed");
    roomNodeConfiguration.keyDirectory = commandLine.getText("--keys");
    roomNodeConfiguration.recordDirectory = commandLine.getText("--record");
    roomNodeConfiguration.roomCapacity = static_cast<size_t>(commandLine.getNumber("--room-size"));
    roomNodeConfiguration.maximumRoomCount = static_cast<size_t>(commandLine.getNumber("--rooms"));
    std::string controlEndpoint = commandLine.getText("--control");
    if (!commandLine.getGiven("--control")) {
        controlEndpoint = getDefaultEndpoint(ArenaSettings::ROOM_CONTROL_PORT, node);
    }

    // start the control server first, so a script can stop the node from the first moment
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_arena_room");
    if (!programRunner.start(controlEndpoint)) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // start the network thread, which starts the simulation
    RoomServer::RoomServer roomServer(context, hostClock, "room", roomNodeConfiguration);
    if (!roomServer.start()) {
        Utils::logWarning("The room node can not start on " + roomNodeConfiguration.commandEndpoint);
        programRunner.close();
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("RoomServer", roomServer.getCommandEndpoint());
    ProgramRunner::printStarted("RoomSimulation", roomServer.getSnapshotEndpoint());
    ProgramRunner::printStarted("RoomSpectators", roomServer.getSpectatorEndpoint());

    // serve the control requests until a stop or the end of the run time
    const uint64_t seconds = commandLine.getNumber("--seconds");
    const std::chrono::milliseconds endTime = hostClock.getTime()
                                              + std::chrono::seconds(static_cast<int64_t>(seconds));
    std::chrono::milliseconds nextStatisticTime = hostClock.getTime();
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        // the counters of the node are the statistics of the control endpoint, once a second
        if (hostClock.getTime() >= nextStatisticTime) {
            nextStatisticTime = hostClock.getTime() + ArenaSettings::STATE_PERIOD_MSEC;
            const RoomServer::RoomServerStatistics roomServerStatistics
                = roomServer.getRoomServerStatistics();
            const RoomSimulation::SimulationStatistics &simulationStatistics
                = roomServerStatistics.simulationStatistics;
            programRunner.setStatistic("sessions", roomServerStatistics.sessionCount);
            programRunner.setStatistic("joins_accepted", roomServerStatistics.acceptedJoinCount);
            programRunner.setStatistic("joins_resumed", roomServerStatistics.resumedJoinCount);
            programRunner.setStatistic("sessions_moved", roomServerStatistics.movedSessionCount);
            programRunner.setStatistic("joins_refused", roomServerStatistics.refusedJoinCount);
            programRunner.setStatistic("tickets_refused", roomServerStatistics.refusedTicketCount);
            programRunner.setStatistic("tickets_reused", roomServerStatistics.reusedTicketCount);
            programRunner.setStatistic("rate_limited", roomServerStatistics.rateLimitedCount);
            programRunner.setStatistic("sessions_lost", roomServerStatistics.lostSessionCount);
            programRunner.setStatistic("sessions_expired", roomServerStatistics.expiredSessionCount);
            programRunner.setStatistic("kicks", roomServerStatistics.kickCount);
            programRunner.setStatistic("joins_banned", roomServerStatistics.bannedJoinCount);
            programRunner.setStatistic("unsupported", roomServerStatistics.unsupportedCount);
            programRunner.setStatistic("malformed", roomServerStatistics.malformedCount);
            programRunner.setStatistic("unroutable", roomServerStatistics.unroutableCount);
            programRunner.setStatistic("sends_blocked", roomServerStatistics.blockedSendCount);
            programRunner.setStatistic("node_reports", roomServerStatistics.nodeReportCount);
            programRunner.setStatistic("commands_dropped", roomServerStatistics.droppedCommandCount);
            programRunner.setStatistic("ticks", simulationStatistics.tickCount);
            programRunner.setStatistic("dropped_periods", simulationStatistics.droppedPeriodCount);
            programRunner.setStatistic("over_budget", simulationStatistics.overBudgetCount);
            programRunner.setStatistic("tick_time_p50_us", simulationStatistics.tickTimeP50);
            programRunner.setStatistic("tick_time_p99_us", simulationStatistics.tickTimeP99);
            programRunner.setStatistic("rooms", simulationStatistics.roomCount);
            programRunner.setStatistic("players", simulationStatistics.playerCount);
            programRunner.setStatistic("inputs_accepted", simulationStatistics.acceptedInputCount);
            programRunner.setStatistic("inputs_refused", simulationStatistics.refusedInputCount);
            programRunner.setStatistic("keyframes", simulationStatistics.keyframeCount);
            programRunner.setStatistic("deltas", simulationStatistics.deltaCount);
            programRunner.setStatistic("nacks", simulationStatistics.nackCount);
            programRunner.setStatistic("snapshot_bytes", simulationStatistics.snapshotByteCount);
            programRunner.setStatistic("spectator_frames", simulationStatistics.spectatorFrameCount);
            programRunner.setStatistic("watched_rooms", simulationStatistics.watchedRoomCount);
        }
        if (seconds > 0 && hostClock.getTime() >= endTime) {
            break;
        }
    }

    // stop the node before the control server
    roomServer.stop();
    programRunner.close();
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
