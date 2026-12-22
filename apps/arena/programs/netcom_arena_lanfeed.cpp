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
#include "../include/ArenaSettings.h"
#include "../include/LanFeed.h"

/*
 * Add the options of the program to its command line.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the LAN feed until a stop and get the exit code.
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
    CommandLine::CommandLine commandLine("netcom_arena_lanfeed", versionText);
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

    // the room node and the endpoints of the feed, node 1 shown
    commandLine.addNumberOption(
        "--node",
        "N",
        "number of the room node, node N adds N - 1 to the default ports of the endpoints",
        1,
        1,
        ArenaSettings::MAXIMUM_NODE_NUMBER);
    commandLine.addTextOption("--upstream",
                              "ENDPOINT",
                              "snapshot PUB of the room node that the feed subscribes to",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                       ArenaSettings::ROOM_SNAPSHOT_PORT));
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
                              "TCP endpoint of the recovery ROUTER that the viewers ask",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                       Settings::LAN_FEED_FIRST_PORT));
    commandLine.addNumberOption("--hops",
                                "N",
                                "routers that a datagram crosses, ZMQ_MULTICAST_HOPS",
                                static_cast<uint64_t>(Settings::MULTICAST_HOPS),
                                1,
                                255);
    ProgramRunner::addControlOption(commandLine,
                                    Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                             Settings::LAN_FEED_CONTROL_PORT));

    // notes of the usage text
    commandLine.addNote(
        "The feed and the recovery use the same port number, one over UDP and one over TCP.");
    commandLine.addNote(
        "Every room is the group of its topic, such as room.1., which a viewer joins.");
    commandLine.addNote(
        "The control port does not move with --node, a second feed on one host needs its own.");
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // node N adds N - 1 to the snapshot port of its room node and to the port of the feed
    const uint16_t nodeOffset = static_cast<uint16_t>(commandLine.getNumber("--node") - 1);
    const uint16_t feedPort = static_cast<uint16_t>(Settings::LAN_FEED_FIRST_PORT + nodeOffset);
    LanFeed::LanFeedConfiguration lanFeedConfiguration;
    lanFeedConfiguration.upstreamEndpoint
        = commandLine.getTextOr("--upstream",
                                Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                         static_cast<uint16_t>(
                                                             ArenaSettings::ROOM_SNAPSHOT_PORT
                                                             + nodeOffset)));
    lanFeedConfiguration.feedEndpoint
        = commandLine.getTextOr("--feed",
                                Endpoint::getMulticastEndpoint(Definitions::TransportType::UDP,
                                                               Settings::LOOPBACK_ADDRESS,
                                                               Settings::LAN_FEED_GROUP,
                                                               feedPort));
    lanFeedConfiguration.recoveryEndpoint
        = commandLine.getTextOr("--recovery",
                                Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, feedPort));
    lanFeedConfiguration.multicastHops = static_cast<int>(commandLine.getNumber("--hops"));
    if (Endpoint::getTransportType(lanFeedConfiguration.feedEndpoint)
        != Definitions::TransportType::UDP) {
        return commandLine.refuse("--feed needs a udp:// endpoint");
    }

    // the feed runs in its thread while this one serves the control endpoint
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_arena_lanfeed");
    if (!programRunner.start(commandLine.getText(std::string(CommonSettings::CONTROL_OPTION)))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }
    LanFeed::LanFeed lanFeed(context, hostClock, "lanfeed", lanFeedConfiguration);
    if (!lanFeed.start()) {
        Utils::printErrorLine("netcom_arena_lanfeed: the LAN feed did not start on "
                              + lanFeedConfiguration.feedEndpoint);
        programRunner.close();
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("LanFeed", lanFeedConfiguration.feedEndpoint);
    ProgramRunner::printStarted("LanRecovery", lanFeed.getRecoveryEndpoint());

    // serve the control endpoint and report the counters until a stop
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        const LanFeed::LanFeedStatistics lanFeedStatistics = lanFeed.getLanFeedStatistics();
        programRunner.setStatistic("received", lanFeedStatistics.receivedCount);
        programRunner.setStatistic("sent", lanFeedStatistics.sentCount);
        programRunner.setStatistic("oversize", lanFeedStatistics.oversizeCount);
        programRunner.setStatistic("dropped", lanFeedStatistics.droppedCount);
        programRunner.setStatistic("malformed", lanFeedStatistics.malformedCount);
        programRunner.setStatistic("recoveries", lanFeedStatistics.recoveryCount);
        programRunner.setStatistic("unknown_rooms", lanFeedStatistics.unknownRoomCount);
        programRunner.setStatistic("refused_requests", lanFeedStatistics.refusedRequestCount);
        programRunner.setStatistic("rooms", lanFeedStatistics.roomCount);
        programRunner.setStatistic("newest_tick", lanFeedStatistics.newestTick);
    }

    // the counters of the run
    lanFeed.stop();
    const LanFeed::LanFeedStatistics finalStatistics = lanFeed.getLanFeedStatistics();
    Utils::printLine("received: " + std::to_string(finalStatistics.receivedCount));
    Utils::printLine("sent: " + std::to_string(finalStatistics.sentCount));
    Utils::printLine("oversize: " + std::to_string(finalStatistics.oversizeCount));
    Utils::printLine("dropped: " + std::to_string(finalStatistics.droppedCount));
    Utils::printLine("recoveries: " + std::to_string(finalStatistics.recoveryCount));
    Utils::printLine("newest tick: " + std::to_string(finalStatistics.newestTick));
    Utils::printLine("Closed LanFeed");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
