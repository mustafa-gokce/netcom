#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>

#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../patterns/include/LastValueCache.h"
#include "../../../transport/include/Context.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../include/DeviceRegistry.h"
#include "../include/FleetSettings.h"
#include "../include/RegistryMirror.h"

/*
 * Add the options of the program to its command line.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the program with its parsed command line and get its exit code.
 */
[[nodiscard]] int run(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the last value cache until a stop and get the exit code.
 */
[[nodiscard]] int runLastValueCache(const netcom::CommandLine::CommandLine &commandLine,
                                    netcom::Context::Context &context,
                                    const netcom::Clock::Clock &clock,
                                    netcom::ProgramRunner::ProgramRunner &programRunner);

/*
 * Run the device registry until a stop and get the exit code.
 */
[[nodiscard]] int runDeviceRegistry(const netcom::CommandLine::CommandLine &commandLine,
                                    netcom::Context::Context &context,
                                    const netcom::Clock::Clock &clock,
                                    netcom::ProgramRunner::ProgramRunner &programRunner);

/*
 * Run a mirror of the registry until a stop, print its size and sequence, and get the exit code.
 */
[[nodiscard]] int runRegistryMirror(const netcom::CommandLine::CommandLine &commandLine,
                                    netcom::Context::Context &context,
                                    const netcom::Clock::Clock &clock,
                                    netcom::ProgramRunner::ProgramRunner &programRunner);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_fleet_cache", versionText);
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

    // the three services of the cache program
    commandLine.addTextOption(
        "--mode",
        "MODE",
        "lvc runs the last value cache, registry the device registry, mirror a replica",
        "lvc",
        {"lvc", "registry", "mirror"});

    // the last value cache
    commandLine.addTextOption("--upstream",
                              "ENDPOINT",
                              "public XPUB of the proxy that the cache subscribes to",
                              "tcp://127.0.0.1:" + std::to_string(FleetSettings::PROXY_PUBLIC_PORT));
    commandLine.addTextOption("--downstream",
                              "ENDPOINT",
                              "XPUB of the cache for the late subscribers",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::CACHE_LAST_VALUE_PORT));
    commandLine
        .addNumberOption("--max-topics",
                         "N",
                         "most cached topics, a new topic replaces the one updated longest ago",
                         FleetSettings::MAXIMUM_CACHED_TOPIC_COUNT,
                         1,
                         UINT32_MAX);
    commandLine
        .addNumberOption("--max-age",
                         "SECONDS",
                         "seconds without a value after which a topic is forgotten, 0 for never",
                         static_cast<uint64_t>(FleetSettings::CACHED_TOPIC_MAXIMUM_AGE_MSEC.count()
                                               / 1000),
                         0,
                         UINT32_MAX);

    // the registry and its mirror
    commandLine.addTextOption("--snapshot",
                              "ENDPOINT",
                              "ROUTER of the registry snapshots",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::CACHE_SNAPSHOT_PORT));
    commandLine.addTextOption("--updates",
                              "ENDPOINT",
                              "XPUB of the registry updates",
                              "tcp://127.0.0.1:" + std::to_string(FleetSettings::CACHE_UPDATE_PORT));
    commandLine.addTextOption("--presence",
                              "ENDPOINT",
                              "PULL of the presence updates of the devices",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::CACHE_PRESENCE_PORT));
    commandLine.addTextOption(
        "--prefix",
        "PREFIX",
        "device prefix of the replica of the mirror mode, empty for the whole registry",
        "");
    commandLine.addNumberOption("--seed", "N", "seed of the backoff of the mirror", 1, 0, UINT32_MAX);
    ProgramRunner::addControlOption(commandLine,
                                    "tcp://127.0.0.1:"
                                        + std::to_string(FleetSettings::CACHE_CONTROL_PORT));
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the service runs in its thread while this one serves the control endpoint
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_fleet_cache");
    if (!programRunner.start(commandLine.getText(std::string(CommonSettings::CONTROL_OPTION)))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // run the service of the mode
    const std::string mode = commandLine.getText("--mode");
    if (mode == "registry") {
        return runDeviceRegistry(commandLine, context, hostClock, programRunner);
    }
    if (mode == "mirror") {
        return runRegistryMirror(commandLine, context, hostClock, programRunner);
    }
    return runLastValueCache(commandLine, context, hostClock, programRunner);
}

int runLastValueCache(const netcom::CommandLine::CommandLine &commandLine,
                      netcom::Context::Context &context,
                      const netcom::Clock::Clock &clock,
                      netcom::ProgramRunner::ProgramRunner &programRunner)
{
    using namespace netcom;

    // the cache is bounded in topics and in their age, an age of zero keeps a topic until it is replaced
    static constexpr uint64_t millisecondsPerSecond = 1000;
    const std::chrono::milliseconds maximumTopicAge(static_cast<std::chrono::milliseconds::rep>(
        commandLine.getNumber("--max-age") * millisecondsPerSecond));
    LastValueCache::LastValueCache lastValueCache(context,
                                                  clock,
                                                  "cache",
                                                  commandLine.getText("--upstream"),
                                                  commandLine.getText("--downstream"),
                                                  static_cast<size_t>(
                                                      commandLine.getNumber("--max-topics")),
                                                  maximumTopicAge);
    if (!lastValueCache.start()) {
        Utils::printErrorLine("netcom_fleet_cache: the last value cache did not start");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("LastValueCache", lastValueCache.getDownstreamEndpoint());

    // serve the control endpoint and report the counters until a stop
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        programRunner.setStatistic("topics", lastValueCache.getTopicCount());
        programRunner.setStatistic("replays", lastValueCache.getReplayCount());
        programRunner.setStatistic("evicted", lastValueCache.getEvictedCount());
        programRunner.setStatistic("expired", lastValueCache.getExpiredCount());
    }

    // the counters of the run, the topics are counted before the stop forgets them
    Utils::logDebug("Closing the LastValueCache");
    const size_t topicCount = lastValueCache.getTopicCount();
    lastValueCache.stop();
    Utils::printLine("topics: " + std::to_string(topicCount));
    Utils::printLine("replays: " + std::to_string(lastValueCache.getReplayCount()));
    Utils::printLine("evicted: " + std::to_string(lastValueCache.getEvictedCount()));
    Utils::printLine("expired: " + std::to_string(lastValueCache.getExpiredCount()));
    Utils::printLine("Closed LastValueCache");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int runDeviceRegistry(const netcom::CommandLine::CommandLine &commandLine,
                      netcom::Context::Context &context,
                      const netcom::Clock::Clock &clock,
                      netcom::ProgramRunner::ProgramRunner &programRunner)
{
    using namespace netcom;

    // the registry binds its three endpoints
    DeviceRegistry::DeviceRegistryConfiguration deviceRegistryConfiguration;
    deviceRegistryConfiguration.snapshotEndpoint = commandLine.getText("--snapshot");
    deviceRegistryConfiguration.updateEndpoint = commandLine.getText("--updates");
    deviceRegistryConfiguration.presenceEndpoint = commandLine.getText("--presence");
    DeviceRegistry::DeviceRegistry deviceRegistry(context,
                                                  clock,
                                                  "registry",
                                                  deviceRegistryConfiguration);
    if (!deviceRegistry.start()) {
        Utils::printErrorLine("netcom_fleet_cache: the device registry did not start");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("DeviceRegistry", deviceRegistry.getSnapshotEndpoint());
    ProgramRunner::printStarted("DeviceRegistry", deviceRegistry.getUpdateEndpoint());
    ProgramRunner::printStarted("DeviceRegistry", deviceRegistry.getPresenceEndpoint());

    // serve the control endpoint and report the counters until a stop
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        const DeviceRegistry::RegistryStatistics registryStatistics = deviceRegistry
                                                                          .getRegistryStatistics();
        programRunner.setStatistic("sequence", registryStatistics.sequence);
        programRunner.setStatistic("entries", registryStatistics.entryCount);
        programRunner.setStatistic("presence", registryStatistics.presenceCount);
        programRunner.setStatistic("removed", registryStatistics.removedCount);
        programRunner.setStatistic("expired", registryStatistics.expiredCount);
        programRunner.setStatistic("refused", registryStatistics.refusedCount);
        programRunner.setStatistic("malformed", registryStatistics.malformedCount);
        programRunner.setStatistic("snapshots", registryStatistics.snapshotCount);
    }

    // the counters of the run, read before the stop forgets the entries
    Utils::logDebug("Closing the DeviceRegistry");
    const DeviceRegistry::RegistryStatistics finalRegistryStatistics = deviceRegistry
                                                                           .getRegistryStatistics();
    deviceRegistry.stop();
    Utils::printLine("sequence: " + std::to_string(finalRegistryStatistics.sequence));
    Utils::printLine("entries: " + std::to_string(finalRegistryStatistics.entryCount));
    Utils::printLine("presence: " + std::to_string(finalRegistryStatistics.presenceCount));
    Utils::printLine("removed: " + std::to_string(finalRegistryStatistics.removedCount));
    Utils::printLine("expired: " + std::to_string(finalRegistryStatistics.expiredCount));
    Utils::printLine("refused: " + std::to_string(finalRegistryStatistics.refusedCount));
    Utils::printLine("malformed: " + std::to_string(finalRegistryStatistics.malformedCount));
    Utils::printLine("snapshots: " + std::to_string(finalRegistryStatistics.snapshotCount));
    Utils::printLine("Closed DeviceRegistry");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int runRegistryMirror(const netcom::CommandLine::CommandLine &commandLine,
                      netcom::Context::Context &context,
                      const netcom::Clock::Clock &clock,
                      netcom::ProgramRunner::ProgramRunner &programRunner)
{
    using namespace netcom;

    // the mirror connects to the snapshot ROUTER and the update XPUB of the registry
    RegistryMirror::RegistryMirror registryMirror(context,
                                                  clock,
                                                  "mirror",
                                                  commandLine.getText("--snapshot"),
                                                  commandLine.getText("--updates"),
                                                  commandLine.getText("--prefix"),
                                                  static_cast<uint32_t>(
                                                      commandLine.getNumber("--seed")));
    if (!registryMirror.start()) {
        Utils::printErrorLine("netcom_fleet_cache: the registry mirror did not start");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("RegistryMirror", commandLine.getText("--snapshot"));

    // serve the control endpoint, print the size and the sequence of the replica when they change
    static constexpr std::chrono::milliseconds printPeriod = std::chrono::milliseconds(1000);
    std::chrono::milliseconds nextPrintTime = std::chrono::milliseconds::zero();
    RegistryMirror::MirrorStatistics printedMirrorStatistics;
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        const RegistryMirror::MirrorStatistics mirrorStatistics = registryMirror
                                                                      .getMirrorStatistics();
        programRunner.setStatistic("sequence", mirrorStatistics.sequence);
        programRunner.setStatistic("entries", mirrorStatistics.entryCount);
        programRunner.setStatistic("synchronised", mirrorStatistics.synchronised ? 1 : 0);
        programRunner.setStatistic("pages", mirrorStatistics.snapshotPageCount);
        programRunner.setStatistic("applied", mirrorStatistics.appliedCount);
        programRunner.setStatistic("stale", mirrorStatistics.staleCount);
        programRunner.setStatistic("resyncs", mirrorStatistics.resyncCount);
        programRunner.setStatistic("expired", mirrorStatistics.expiredCount);

        // a line at most once a second, and only when the replica changed
        const std::chrono::milliseconds currentTime = clock.getTime();
        const bool changed = mirrorStatistics.synchronised != printedMirrorStatistics.synchronised
                             || mirrorStatistics.sequence != printedMirrorStatistics.sequence
                             || mirrorStatistics.entryCount != printedMirrorStatistics.entryCount;
        if (!changed || currentTime < nextPrintTime) {
            continue;
        }
        nextPrintTime = currentTime + printPeriod;
        printedMirrorStatistics = mirrorStatistics;
        Utils::printLine(
            "mirror "
            + std::string(mirrorStatistics.synchronised ? "in step" : "taking the snapshot")
            + " sequence " + std::to_string(mirrorStatistics.sequence) + " entries "
            + std::to_string(mirrorStatistics.entryCount) + " pages "
            + std::to_string(mirrorStatistics.snapshotPageCount) + " resyncs "
            + std::to_string(mirrorStatistics.resyncCount));
    }

    // the counters of the run
    Utils::logDebug("Closing the RegistryMirror");
    const RegistryMirror::MirrorStatistics finalMirrorStatistics = registryMirror
                                                                       .getMirrorStatistics();
    registryMirror.stop();
    Utils::printLine("sequence: " + std::to_string(finalMirrorStatistics.sequence));
    Utils::printLine("entries: " + std::to_string(finalMirrorStatistics.entryCount));
    Utils::printLine("pages: " + std::to_string(finalMirrorStatistics.snapshotPageCount));
    Utils::printLine("applied: " + std::to_string(finalMirrorStatistics.appliedCount));
    Utils::printLine("stale: " + std::to_string(finalMirrorStatistics.staleCount));
    Utils::printLine("resyncs: " + std::to_string(finalMirrorStatistics.resyncCount));
    Utils::printLine("expired: " + std::to_string(finalMirrorStatistics.expiredCount));
    const std::string lastRetryReportText = registryMirror.getLastRetryReportText();
    if (!lastRetryReportText.empty()) {
        Utils::printLine("last retry report: " + lastRetryReportText);
    }
    Utils::printLine("Closed RegistryMirror");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
