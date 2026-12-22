#include <cstdint>
#include <string>

#include "../../../core/include/HostClock.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../include/DashboardApplication.h"
#include "../include/FleetSettings.h"

/*
 * Add the options of the program to its command line.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the program with its parsed command line and get its exit code.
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
    CommandLine::CommandLine commandLine("netcom_fleet_dashboard", versionText);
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

    // the prefix stands outside the options
    commandLine.setArguments("[PREFIX]", 0, 1);

    // the sources
    commandLine.addTextOption("--values",
                              "ENDPOINT",
                              "last value cache, or the public XPUB of the proxy",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::CACHE_LAST_VALUE_PORT));
    commandLine.addTextOption("--snapshot",
                              "ENDPOINT",
                              "ROUTER of the registry snapshots, empty for no device count",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::CACHE_SNAPSHOT_PORT));
    commandLine.addTextOption("--updates",
                              "ENDPOINT",
                              "XPUB of the registry updates",
                              "tcp://127.0.0.1:" + std::to_string(FleetSettings::CACHE_UPDATE_PORT));
    commandLine.addFlag("--plain", "print one summary line per refresh period instead of drawing");
    commandLine.addNumberOption("--seed", "N", "seed of the backoff", 1, 0, UINT32_MAX);
    commandLine.addNote("keys: q quits, up and down scroll the rows");
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the endpoints, the prefix and the choice between drawing and plain lines
    DashboardApplication::DashboardConfiguration dashboardConfiguration;
    dashboardConfiguration.valueEndpoint = commandLine.getText("--values");
    dashboardConfiguration.snapshotEndpoint = commandLine.getText("--snapshot");
    dashboardConfiguration.updateEndpoint = commandLine.getText("--updates");
    dashboardConfiguration.prefix = commandLine.getArguments().empty()
                                        ? std::string()
                                        : commandLine.getArguments().at(0);
    dashboardConfiguration.seed = static_cast<uint32_t>(commandLine.getNumber("--seed"));
    dashboardConfiguration.drawing = !commandLine.getFlag("--plain");

    // a Ctrl-C and a SIGTERM end the run, the terminal gets its modes back on the way out
    Utils::installStopHandlers();
    HostClock::HostClock hostClock;
    Context::Context context;
    DashboardApplication::DashboardApplication dashboardApplication(context,
                                                                    hostClock,
                                                                    dashboardConfiguration);
    return dashboardApplication.run();
}
