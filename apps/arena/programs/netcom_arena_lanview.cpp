#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Endpoint.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../include/ArenaMessages.h"
#include "../include/ArenaSettings.h"
#include "../include/LanViewer.h"

/*
 * Add the options of the program to its command line.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Get the screen line of a viewer: the room, the tick, the pickups, the counters and the scores.
 */
[[nodiscard]] std::string getScreenLine(const std::string &topic,
                                        const netcom::LanViewer::LanViewerStatistics &statistics);

/*
 * Run the LAN viewer until a stop or the end of its time and get the exit code.
 */
[[nodiscard]] int run(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_arena_lanview", versionText);
    addOptions(commandLine);
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // run the program
    return run(commandLine);
}

void addOptions(netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the room and the endpoints of the feed of its node, node 1 shown
    commandLine.addNumberOption(
        "--node",
        "N",
        "number of the room node, node N adds N - 1 to the default ports of the endpoints",
        1,
        1,
        ArenaSettings::MAXIMUM_NODE_NUMBER);
    commandLine
        .addNumberOption("--room", "ID", "room whose group the viewer joins", 1, 1, UINT32_MAX);
    commandLine
        .addTextOption("--feed",
                       "ENDPOINT",
                       "udp:// endpoint of the interface, the group and the port of the feed",
                       Endpoint::getMulticastEndpoint(Definitions::TransportType::UDP,
                                                      Settings::LOOPBACK_ADDRESS,
                                                      Settings::LAN_FEED_GROUP,
                                                      Settings::LAN_FEED_FIRST_PORT));
    commandLine.addTextOption("--recovery",
                              "ENDPOINT",
                              "TCP endpoint of the recovery ROUTER of the feed",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                       Settings::LAN_FEED_FIRST_PORT));
    commandLine.addNumberOption("--seconds",
                                "N",
                                "seconds that the viewer runs, 0 runs until Ctrl-C",
                                0,
                                0,
                                UINT32_MAX);
    ProgramRunner::addControlOption(commandLine, "");

    // notes of the usage text
    commandLine.addNote("The viewer prints one screen line a second and its counters at the end.");
    commandLine.addNote(
        "Viewers of one host share the port of the feed, each joins the group of its room.");
}

std::string getScreenLine(const std::string &topic,
                          const netcom::LanViewer::LanViewerStatistics &statistics)
{
    // the shown state and the counters, then every player with its score
    std::string line = topic + " tick " + std::to_string(statistics.shownTick) + " pickups "
                       + std::to_string(statistics.pickupCount) + " received "
                       + std::to_string(statistics.receivedCount) + " gaps "
                       + std::to_string(statistics.gapCount) + " recoveries "
                       + std::to_string(statistics.recoveryCount) + " scores";
    std::for_each(statistics.rosterEntries.cbegin(),
                  statistics.rosterEntries.cend(),
                  [&line](const netcom::ArenaMessages::RosterEntry &rosterEntry) {
                      line += " " + rosterEntry.name + " " + std::to_string(rosterEntry.score);
                  });
    return line;
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // node N adds N - 1 to the port of the feed
    const uint16_t feedPort = static_cast<uint16_t>(Settings::LAN_FEED_FIRST_PORT
                                                    + commandLine.getNumber("--node") - 1);
    LanViewer::LanViewerConfiguration lanViewerConfiguration;
    lanViewerConfiguration.roomId = static_cast<uint32_t>(commandLine.getNumber("--room"));
    lanViewerConfiguration.feedEndpoint
        = commandLine.getTextOr("--feed",
                                Endpoint::getMulticastEndpoint(Definitions::TransportType::UDP,
                                                               Settings::LOOPBACK_ADDRESS,
                                                               Settings::LAN_FEED_GROUP,
                                                               feedPort));
    lanViewerConfiguration.recoveryEndpoint
        = commandLine.getTextOr("--recovery",
                                Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, feedPort));
    if (Endpoint::getTransportType(lanViewerConfiguration.feedEndpoint)
        != Definitions::TransportType::UDP) {
        return commandLine.refuse("--feed needs a udp:// endpoint");
    }

    // the viewer runs in its thread while this one serves the control endpoint and prints the screen line
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_arena_lanview");
    if (!programRunner.start(commandLine.getText(std::string(CommonSettings::CONTROL_OPTION)))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }
    LanViewer::LanViewer lanViewer(context, hostClock, "lanview", lanViewerConfiguration);
    if (!lanViewer.start()) {
        Utils::printErrorLine("netcom_arena_lanview: the LAN viewer did not start on "
                              + lanViewerConfiguration.feedEndpoint);
        programRunner.close();
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("LanViewer", lanViewerConfiguration.feedEndpoint);

    // serve the control endpoint and print the screen line once a second until a stop or the end of the time
    const std::string topic = ArenaMessages::getRoomTopic(lanViewerConfiguration.roomId);
    const uint64_t seconds = commandLine.getNumber("--seconds");
    const std::chrono::milliseconds endTime = hostClock.getTime()
                                              + std::chrono::seconds(static_cast<int64_t>(seconds));
    std::chrono::milliseconds nextLineTime = hostClock.getTime() + ArenaSettings::STATE_PERIOD_MSEC;
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        const LanViewer::LanViewerStatistics statistics = lanViewer.getLanViewerStatistics();
        programRunner.setStatistic("received", statistics.receivedCount);
        programRunner.setStatistic("malformed", statistics.malformedCount);
        programRunner.setStatistic("gaps", statistics.gapCount);
        programRunner.setStatistic("missing", statistics.missingCount);
        programRunner.setStatistic("stale", statistics.staleCount);
        programRunner.setStatistic("requests", statistics.requestCount);
        programRunner.setStatistic("recoveries", statistics.recoveryCount);
        programRunner.setStatistic("shown_tick", statistics.shownTick);
        if (hostClock.getTime() >= nextLineTime) {
            nextLineTime += ArenaSettings::STATE_PERIOD_MSEC;
            Utils::printLine(getScreenLine(topic, statistics));
        }
        if (seconds > 0 && hostClock.getTime() >= endTime) {
            break;
        }
    }

    // the counters of the run
    lanViewer.stop();
    const LanViewer::LanViewerStatistics finalStatistics = lanViewer.getLanViewerStatistics();
    Utils::printLine("received: " + std::to_string(finalStatistics.receivedCount));
    Utils::printLine("gaps: " + std::to_string(finalStatistics.gapCount));
    Utils::printLine("missing: " + std::to_string(finalStatistics.missingCount));
    Utils::printLine("recoveries: " + std::to_string(finalStatistics.recoveryCount));
    Utils::printLine("shown tick: " + std::to_string(finalStatistics.shownTick));
    Utils::printLine("Closed LanViewer");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
