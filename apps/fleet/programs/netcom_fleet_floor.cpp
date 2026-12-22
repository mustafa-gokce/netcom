#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Endpoint.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../include/Dashboard.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetSecurity.h"
#include "../include/FleetSettings.h"
#include "../include/FloorPanel.h"
#include "../include/FloorRelay.h"

/*
 * Add the options of the program to its command line.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Read the floor key of a file that holds exactly its 32 bytes, such as head -c 32 /dev/urandom writes.
 */
[[nodiscard]] bool readFloorKey(const std::string &path, std::vector<uint8_t> &floorKey);

/*
 * Run the relay of the floor until a stop and get the exit code.
 */
[[nodiscard]] int runRelay(const netcom::CommandLine::CommandLine &commandLine,
                           const std::vector<uint8_t> &floorKey);

/*
 * Run the panels until a stop or the end of their time and get the exit code.
 */
[[nodiscard]] int runPanels(const netcom::CommandLine::CommandLine &commandLine,
                            const std::vector<uint8_t> &floorKey);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_fleet_floor", versionText);
    addOptions(commandLine);
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // the program is a relay or panels, never both
    const bool relay = commandLine.getFlag("--relay");
    if (relay == commandLine.getFlag("--panel")) {
        return commandLine.refuse("give either --relay or --panel");
    }

    // the floor needs its key, a panel over TCP reads the proxy without one
    std::vector<uint8_t> floorKey;
    const bool overTcp = !relay && commandLine.getFlag("--tcp");
    if (!overTcp && !readFloorKey(commandLine.getText("--floor-key"), floorKey)) {
        return commandLine.refuse("--floor-key needs a file of exactly "
                                  + std::to_string(Definitions::AUTHENTICATION_KEY_SIZE) + " bytes");
    }

    // run the program
    return relay ? runRelay(commandLine, floorKey) : runPanels(commandLine, floorKey);
}

void addOptions(netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the role and the endpoints
    commandLine.addFlag("--relay", "relay the public prefixes of the proxy to the floor");
    commandLine.addFlag("--panel", "show the newest value of every topic of the floor");
    commandLine.addFlag("--tcp",
                        "a panel reads the public XPUB of the proxy over TCP, without the floor");
    commandLine
        .addTextOption("--upstream",
                       "ENDPOINT",
                       "public XPUB of the proxy that the relay or a TCP panel subscribes to",
                       Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                FleetSettings::PROXY_PUBLIC_PORT));
    commandLine
        .addTextOption("--floor",
                       "ENDPOINT",
                       "epgm:// endpoint of the interface, the group and the port of the floor",
                       Endpoint::getMulticastEndpoint(Definitions::TransportType::EPGM,
                                                      Settings::LOOPBACK_ADDRESS,
                                                      Settings::FLOOR_FEED_GROUP,
                                                      Settings::FLOOR_FEED_PORT));
    commandLine.addTextOption("--floor-key",
                              "FILE",
                              "file of the 32 bytes of the key of the record tags",
                              "floor.key");
    commandLine.addNumberOption("--rate",
                                "KBITS",
                                "ZMQ_RATE of the floor in kilobits per second",
                                static_cast<uint64_t>(FleetSettings::FLOOR_RATE),
                                static_cast<uint64_t>(FleetSettings::MINIMUM_FLOOR_RATE),
                                1000000);

    // the relay
    commandLine.addTextOption("--public",
                              "PREFIXES",
                              "topic prefixes that the relay sends to the floor, comma separated",
                              "site1.");
    commandLine.addTextOption(
        "--keys",
        "DIR",
        "key pair of the relay or panel and the public key of the proxy, empty for no CURVE",
        "");
    commandLine.addTextOption("--name",
                              "NAME",
                              "name of the key pair in the key directory",
                              "floor-relay");

    // the panels
    commandLine.addTextOption("--prefix", "PREFIX", "prefix of the topics that a panel shows", "");
    commandLine.addNumberOption("--panels",
                                "N",
                                "panels of this process, each with its own socket",
                                1,
                                1,
                                FleetSettings::MAXIMUM_FLOOR_PANEL_COUNT);
    commandLine.addNumberOption("--seconds",
                                "N",
                                "seconds that the panels run, 0 runs until Ctrl-C",
                                0,
                                0,
                                UINT32_MAX);
    ProgramRunner::addControlOption(commandLine,
                                    Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                             Settings::FLOOR_CONTROL_PORT));

    // notes of the usage text
    commandLine.addNote(
        "head -c 32 /dev/urandom > floor.key && chmod 600 floor.key makes a floor key.");
    commandLine.addNote(
        "epgm needs the IPv4 address of the interface, OpenPGM refuses a name such as lo.");
    commandLine.addNote(
        "A panel prints one line a second and the newest value of every topic at the end.");
}

bool readFloorKey(const std::string &path, std::vector<uint8_t> &floorKey)
{
    // read every byte of the file
    std::ifstream file(path, std::ios::binary);
    if (!file.good()) {
        return false;
    }
    floorKey.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return floorKey.size() == netcom::Definitions::AUTHENTICATION_KEY_SIZE;
}

int runRelay(const netcom::CommandLine::CommandLine &commandLine,
             const std::vector<uint8_t> &floorKey)
{
    using namespace netcom;

    // the public prefixes must name at least one prefix, the floor endpoint must be multicast with repairs
    FloorRelay::FloorRelayConfiguration floorRelayConfiguration;
    floorRelayConfiguration.upstreamEndpoint = commandLine.getText("--upstream");
    floorRelayConfiguration.floorEndpoint = commandLine.getText("--floor");
    floorRelayConfiguration.publicPrefixes = commandLine.getTextList("--public");
    floorRelayConfiguration.floorKey = floorKey;
    floorRelayConfiguration.rate = static_cast<int>(commandLine.getNumber("--rate"));
    if (floorRelayConfiguration.publicPrefixes.empty()) {
        return commandLine.refuse("--public needs at least one topic prefix");
    }
    const Definitions::TransportType transportType = Endpoint::getTransportType(
        floorRelayConfiguration.floorEndpoint);
    if (transportType != Definitions::TransportType::EPGM
        && transportType != Definitions::TransportType::PGM) {
        return commandLine.refuse("--floor needs an epgm:// or a pgm:// endpoint");
    }

    // the relay is a CURVE client of the public XPUB with keys, a consumer of the dashboard class
    std::string reason;
    const std::string keyDirectory = commandLine.getText("--keys");
    if (!keyDirectory.empty()
        && !FleetSecurity::setConsumerSecurity(keyDirectory,
                                               commandLine.getText("--name"),
                                               FleetDefinitions::ConsumerClassType::DASHBOARD,
                                               floorRelayConfiguration.upstreamSocketOptions,
                                               reason)) {
        return commandLine.refuse(reason);
    }

    // the relay runs in its thread while this one serves the control endpoint
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_fleet_floor");
    if (!programRunner.start(commandLine.getText(std::string(CommonSettings::CONTROL_OPTION)))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }
    FloorRelay::FloorRelay floorRelay(context, hostClock, "floor", floorRelayConfiguration);
    if (!floorRelay.start()) {
        Utils::printErrorLine("netcom_fleet_floor: the floor relay did not start on "
                              + floorRelayConfiguration.floorEndpoint);
        programRunner.close();
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("FloorRelay", floorRelayConfiguration.floorEndpoint);

    // serve the control endpoint and report the counters until a stop
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        const FloorRelay::FloorRelayStatistics statistics = floorRelay.getFloorRelayStatistics();
        programRunner.setStatistic("received", statistics.receivedCount);
        programRunner.setStatistic("relayed", statistics.relayedCount);
        programRunner.setStatistic("dropped", statistics.droppedCount);
    }

    // the counters of the run
    floorRelay.stop();
    const FloorRelay::FloorRelayStatistics finalStatistics = floorRelay.getFloorRelayStatistics();
    Utils::printLine("received: " + std::to_string(finalStatistics.receivedCount));
    Utils::printLine("relayed: " + std::to_string(finalStatistics.relayedCount));
    Utils::printLine("dropped: " + std::to_string(finalStatistics.droppedCount));
    Utils::printLine("Closed FloorRelay");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int runPanels(const netcom::CommandLine::CommandLine &commandLine,
              const std::vector<uint8_t> &floorKey)
{
    using namespace netcom;

    // a panel of the floor checks the tags, a panel over TCP is a consumer of the proxy with CURVE when keys are given
    FloorPanel::FloorPanelConfiguration floorPanelConfiguration;
    floorPanelConfiguration.prefix = commandLine.getText("--prefix");
    floorPanelConfiguration.floorKey = floorKey;
    if (commandLine.getFlag("--tcp")) {
        floorPanelConfiguration.feedEndpoint = commandLine.getText("--upstream");
        std::string reason;
        const std::string keyDirectory = commandLine.getText("--keys");
        if (!keyDirectory.empty()
            && !FleetSecurity::setConsumerSecurity(keyDirectory,
                                                   commandLine.getText("--name"),
                                                   FleetDefinitions::ConsumerClassType::DASHBOARD,
                                                   floorPanelConfiguration.socketOptions,
                                                   reason)) {
            return commandLine.refuse(reason);
        }
    } else {
        floorPanelConfiguration.feedEndpoint = commandLine.getText("--floor");
        floorPanelConfiguration.socketOptions.rate = static_cast<int>(
            commandLine.getNumber("--rate"));
    }

    // the panels run in their threads while this one serves the control endpoint
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_fleet_floor");
    if (!programRunner.start(commandLine.getText(std::string(CommonSettings::CONTROL_OPTION)))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }
    std::vector<std::unique_ptr<FloorPanel::FloorPanel>> floorPanels;
    const uint64_t panelCount = commandLine.getNumber("--panels");
    for (uint64_t index = 0; index < panelCount; ++index) {
        floorPanels.emplace_back(new FloorPanel::FloorPanel(context,
                                                            hostClock,
                                                            "panel" + std::to_string(index + 1),
                                                            floorPanelConfiguration));
        if (!floorPanels.back()->start()) {
            Utils::printErrorLine("netcom_fleet_floor: a panel did not start on "
                                  + floorPanelConfiguration.feedEndpoint);
            programRunner.close();
            return CommonSettings::FAILED_EXIT_CODE;
        }
    }
    ProgramRunner::printStarted("FloorPanel", floorPanelConfiguration.feedEndpoint);

    // serve the control endpoint with the sums of the panels and print one line a second
    const uint64_t seconds = commandLine.getNumber("--seconds");
    const std::chrono::milliseconds endTime = hostClock.getTime()
                                              + std::chrono::seconds(static_cast<int64_t>(seconds));
    std::chrono::milliseconds nextLineTime = hostClock.getTime() + std::chrono::seconds(1);
    FloorPanel::FloorPanelStatistics sums;
    uint64_t servedPanelCount = 0;
    uint64_t fewestTopicCount = 0;
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        sums = FloorPanel::FloorPanelStatistics();
        servedPanelCount = 0;
        fewestTopicCount = UINT64_MAX;
        std::for_each(floorPanels.cbegin(),
                      floorPanels.cend(),
                      [&sums, &servedPanelCount, &fewestTopicCount](
                          const std::unique_ptr<FloorPanel::FloorPanel> &panel) {
                          const FloorPanel::FloorPanelStatistics statistics
                              = panel->getFloorPanelStatistics();
                          sums.receivedCount += statistics.receivedCount;
                          sums.acceptedCount += statistics.acceptedCount;
                          sums.badTagCount += statistics.badTagCount;
                          sums.gapCount += statistics.gapCount;
                          sums.skippedCount += statistics.skippedCount;
                          servedPanelCount += statistics.acceptedCount > 0 ? 1 : 0;
                          fewestTopicCount = std::min(fewestTopicCount, statistics.topicCount);
                      });
        programRunner.setStatistic("panels", panelCount);
        programRunner.setStatistic("served_panels", servedPanelCount);
        programRunner.setStatistic("received", sums.receivedCount);
        programRunner.setStatistic("accepted", sums.acceptedCount);
        programRunner.setStatistic("bad_tags", sums.badTagCount);
        programRunner.setStatistic("gaps", sums.gapCount);
        programRunner.setStatistic("skipped", sums.skippedCount);
        programRunner.setStatistic("topics", fewestTopicCount);
        if (hostClock.getTime() >= nextLineTime) {
            nextLineTime += std::chrono::seconds(1);
            Utils::printLine(
                "panels " + std::to_string(servedPanelCount) + " of " + std::to_string(panelCount)
                + " accepted " + std::to_string(sums.acceptedCount) + " bad tags "
                + std::to_string(sums.badTagCount) + " gaps " + std::to_string(sums.gapCount));
        }
        if (seconds > 0 && hostClock.getTime() >= endTime) {
            break;
        }
    }

    // the newest value of every topic of the first panel, then the sums
    const std::vector<Dashboard::DashboardRow> dashboardRows = floorPanels.front()
                                                                   ->getDashboardRows();
    std::for_each(dashboardRows.cbegin(),
                  dashboardRows.cend(),
                  [](const Dashboard::DashboardRow &dashboardRow) {
                      const FleetMessages::SampleValue &sampleValue = dashboardRow.sampleValue;
                      Utils::printLine("value " + dashboardRow.topic + " "
                                       + Utils::getDecimalText(sampleValue.value, 2) + " "
                                       + std::string(FleetDefinitions::getSensorProperties(
                                                         sampleValue.sensorKindType)
                                                         .unit));
                  });
    floorPanels.clear();
    Utils::printLine("accepted: " + std::to_string(sums.acceptedCount));
    Utils::printLine("bad tags: " + std::to_string(sums.badTagCount));
    Utils::printLine("gaps: " + std::to_string(sums.gapCount));
    Utils::printLine("Closed FloorPanel");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
