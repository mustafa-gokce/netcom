#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>

#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../patterns/include/ManualLastValueCache.h"
#include "../../../transport/include/Context.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../include/FleetSettings.h"

/*
 * Add the options of the program to its command line.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the last value cache of the draft API until a stop and get the exit code.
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
    CommandLine::CommandLine commandLine("netcom_fleet_lvc", versionText);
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

    // the endpoints and the bounds, the same as those of the lvc mode of netcom_fleet_cache
    commandLine.addTextOption("--upstream",
                              "ENDPOINT",
                              "public XPUB of the proxy that the cache subscribes to",
                              "tcp://127.0.0.1:" + std::to_string(FleetSettings::PROXY_PUBLIC_PORT));
    commandLine.addTextOption("--downstream",
                              "ENDPOINT",
                              "XPUB of the cache for the late subscribers",
                              "tcp://127.0.0.1:" + std::to_string(Settings::MANUAL_LAST_VALUE_PORT));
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
    ProgramRunner::addControlOption(commandLine,
                                    "tcp://127.0.0.1:"
                                        + std::to_string(Settings::LAST_VALUE_CACHE_CONTROL_PORT));
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the cache runs in its thread while this one serves the control endpoint
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_fleet_lvc");
    if (!programRunner.start(commandLine.getText(std::string(CommonSettings::CONTROL_OPTION)))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the cache is bounded in topics and in their age, an age of zero keeps a topic until it is replaced
    static constexpr uint64_t millisecondsPerSecond = 1000;
    const std::chrono::milliseconds maximumTopicAge(static_cast<std::chrono::milliseconds::rep>(
        commandLine.getNumber("--max-age") * millisecondsPerSecond));
    ManualLastValueCache::ManualLastValueCache
        manualLastValueCache(context,
                             hostClock,
                             "lvc",
                             commandLine.getText("--upstream"),
                             commandLine.getText("--downstream"),
                             static_cast<size_t>(commandLine.getNumber("--max-topics")),
                             maximumTopicAge);
    if (!manualLastValueCache.start()) {
        Utils::printErrorLine("netcom_fleet_lvc: the last value cache did not start");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("ManualLastValueCache",
                                manualLastValueCache.getDownstreamEndpoint());

    // serve the control endpoint and report the counters until a stop
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        programRunner.setStatistic("topics", manualLastValueCache.getTopicCount());
        programRunner.setStatistic("subscribed", manualLastValueCache.getSubscribedTopicCount());
        programRunner.setStatistic("replays", manualLastValueCache.getReplayCount());
        programRunner.setStatistic("exclusive", manualLastValueCache.getExclusiveReplayCount());
        programRunner.setStatistic("evicted", manualLastValueCache.getEvictedCount());
        programRunner.setStatistic("expired", manualLastValueCache.getExpiredCount());
    }

    // the counters of the run, the topics are counted before the stop forgets them
    Utils::logDebug("Closing the ManualLastValueCache");
    const size_t topicCount = manualLastValueCache.getTopicCount();
    const size_t subscribedTopicCount = manualLastValueCache.getSubscribedTopicCount();
    manualLastValueCache.stop();
    Utils::printLine("topics: " + std::to_string(topicCount));
    Utils::printLine("subscribed: " + std::to_string(subscribedTopicCount));
    Utils::printLine("replays: " + std::to_string(manualLastValueCache.getReplayCount()));
    Utils::printLine("exclusive: " + std::to_string(manualLastValueCache.getExclusiveReplayCount()));
    Utils::printLine("evicted: " + std::to_string(manualLastValueCache.getEvictedCount()));
    Utils::printLine("expired: " + std::to_string(manualLastValueCache.getExpiredCount()));
    Utils::printLine("Closed ManualLastValueCache");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
