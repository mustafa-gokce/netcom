#include <cstddef>
#include <cstdint>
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
#include "../include/ClearingService.h"
#include "../include/LedgerClient.h"
#include "../include/LedgerSettings.h"

/*
 * Option type.
 */
enum class OptionType : uint8_t {
    UNKNOWN = 0,    // unknown option
    ENDPOINT = 1,   // endpoint of the transfer requests of the clients
    SERVER = 2,     // endpoints of the shards as ENDPOINT
    SHARDS = 3,     // number of shards of the ledger
    JOURNAL = 4,    // saga log
    KEYS = 5,       // directory of the key files
    NAME = 6,       // name of the key pair of the clearing service
    SERVER_KEY = 7, // name of the public key of the servers
    INSECURE = 8,   // lab mode without CURVE
    SEED = 9,       // seed of the retry jitter
};

/*
 * Option type to string.
 */
std::string_view fromOptionType(OptionType optionType);

/*
 * String to option type.
 */
OptionType toOptionType(std::string_view optionType);

/*
 * Add the options of netcom_ledger_clearing to the option table.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the clearing service until a stop and get the exit code.
 */
int run(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_ledger_clearing", versionText);
    addOptions(commandLine);
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // run the program
    return run(commandLine);
}

std::string_view fromOptionType(const OptionType optionType)
{
    switch (optionType) {
    case OptionType::ENDPOINT: {
        return {"--endpoint"};
    }
    case OptionType::SERVER: {
        return {"--server"};
    }
    case OptionType::SHARDS: {
        return {"--shards"};
    }
    case OptionType::JOURNAL: {
        return {"--journal"};
    }
    case OptionType::KEYS: {
        return {"--keys"};
    }
    case OptionType::NAME: {
        return {"--name"};
    }
    case OptionType::SERVER_KEY: {
        return {"--server-key"};
    }
    case OptionType::INSECURE: {
        return {"--insecure"};
    }
    case OptionType::SEED: {
        return {"--seed"};
    }
    case OptionType::UNKNOWN:
    default: {
        return {};
    }
    }
}

OptionType toOptionType(const std::string_view optionType)
{
    if (optionType == std::string_view("--endpoint")) {
        return OptionType::ENDPOINT;
    }
    if (optionType == std::string_view("--server")) {
        return OptionType::SERVER;
    }
    if (optionType == std::string_view("--shards")) {
        return OptionType::SHARDS;
    }
    if (optionType == std::string_view("--journal")) {
        return OptionType::JOURNAL;
    }
    if (optionType == std::string_view("--keys")) {
        return OptionType::KEYS;
    }
    if (optionType == std::string_view("--name")) {
        return OptionType::NAME;
    }
    if (optionType == std::string_view("--server-key")) {
        return OptionType::SERVER_KEY;
    }
    if (optionType == std::string_view("--insecure")) {
        return OptionType::INSECURE;
    }
    if (optionType == std::string_view("--seed")) {
        return OptionType::SEED;
    }
    return OptionType::UNKNOWN;
}

void addOptions(netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // options of the program
    static constexpr uint64_t defaultShards = LedgerSettings::MAXIMUM_SHARD_COUNT;
    static constexpr uint64_t minimumShards = 1;
    static constexpr uint64_t maximumShards = LedgerSettings::MAXIMUM_SHARD_COUNT;
    static constexpr uint64_t defaultSeed = 1;
    static constexpr uint64_t minimumSeed = 0;
    static constexpr uint64_t maximumSeed = std::numeric_limits<uint32_t>::max();
    commandLine.addTextOption(fromOptionType(OptionType::ENDPOINT),
                              "ENDPOINT",
                              "endpoint of the transfer requests of the clients",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                       LedgerSettings::CLEARING_PORT));
    commandLine.addTextOption(
        fromOptionType(OptionType::SERVER),
        "LIST",
        "endpoints of the shards as ENDPOINT,... or N=ENDPOINT,..., the port table without it",
        std::string());
    commandLine.addNumberOption(fromOptionType(OptionType::SHARDS),
                                "N",
                                "number of shards of the ledger",
                                defaultShards,
                                minimumShards,
                                maximumShards);
    commandLine.addTextOption(fromOptionType(OptionType::JOURNAL),
                              "FILE",
                              "saga log, read at the start to resume the open sagas",
                              LedgerSettings::DEFAULT_CLEARING_JOURNAL_PATH);
    commandLine.addTextOption(fromOptionType(OptionType::KEYS),
                              "DIR",
                              "directory of the key files, the allow-list and the session key",
                              LedgerSettings::DEFAULT_KEY_DIRECTORY);
    commandLine.addTextOption(fromOptionType(OptionType::NAME),
                              "NAME",
                              "name of the key pair of the clearing service",
                              LedgerSettings::CLEARING_KEY_NAME);
    commandLine
        .addTextOption(fromOptionType(OptionType::SERVER_KEY),
                       "NAME",
                       "name of the public key of the servers, server-next during a rotation",
                       LedgerSettings::SERVER_KEY_NAME);
    commandLine.addFlag(fromOptionType(OptionType::INSECURE),
                        "lab mode without CURVE, ZAP and sessions, never for real money");
    commandLine.addNumberOption(fromOptionType(OptionType::SEED),
                                "N",
                                "seed of the retry jitter",
                                defaultSeed,
                                minimumSeed,
                                maximumSeed);

    // control endpoint of the program
    ProgramRunner::addControlOption(commandLine,
                                    Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                             LedgerSettings::CLEARING_CONTROL_PORT));
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // shards of the ledger, the port table without a list
    const size_t shardCount = static_cast<size_t>(
        commandLine.getNumber(fromOptionType(OptionType::SHARDS)));
    ClearingService::ClearingServiceOptions clearingServiceOptions;
    clearingServiceOptions.shardEndpoints = LedgerClient::getDefaultShardEndpoints(shardCount);
    const std::string serverList = commandLine.getText(fromOptionType(OptionType::SERVER));
    if (!serverList.empty()) {
        std::string reason;
        if (!LedgerClient::parseShardEndpoints(serverList,
                                               shardCount,
                                               clearingServiceOptions.shardEndpoints,
                                               reason)) {
            return commandLine.refuse(std::string(fromOptionType(OptionType::SERVER)) + ": "
                                      + reason);
        }
    }

    // options of the service
    clearingServiceOptions.endpoint = commandLine.getText(fromOptionType(OptionType::ENDPOINT));
    clearingServiceOptions.journalPath = commandLine.getText(fromOptionType(OptionType::JOURNAL));
    clearingServiceOptions.secured = !commandLine.getFlag(fromOptionType(OptionType::INSECURE));
    clearingServiceOptions.keyDirectory = commandLine.getText(fromOptionType(OptionType::KEYS));
    clearingServiceOptions.keyName = commandLine.getText(fromOptionType(OptionType::NAME));
    clearingServiceOptions.serverKeyName = commandLine.getText(
        fromOptionType(OptionType::SERVER_KEY));
    clearingServiceOptions.seed = static_cast<uint32_t>(
        commandLine.getNumber(fromOptionType(OptionType::SEED)));

    // the lab mode is named in the start line, it is never a default
    if (!clearingServiceOptions.secured) {
        Utils::logWarning(
            "The clearing service runs with --insecure: no CURVE, no ZAP, no sessions");
    }

    // the control endpoint stops the program, the clearing service has a thread of its own
    HostClock::HostClock clock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, clock, "netcom_ledger_clearing");
    if (!programRunner.start(commandLine.getText(CommonSettings::CONTROL_OPTION))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ClearingService::ClearingService clearingService(context, clock, clearingServiceOptions);
    if (!clearingService.start()) {
        // warn the user
        Utils::logWarning("The clearing service did not start");

        // do not proceed further
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("ClearingService", clearingService.getEndpoint());

    // serve the control endpoint until a stop signal or a STOP request
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        programRunner.setStatistic("open_sagas", clearingService.getOpenSagaCount());
        programRunner.setStatistic("resumed_sagas", clearingService.getResumedCount());
        programRunner.setStatistic("settled_sagas", clearingService.getSettledCount());
        programRunner.setStatistic("failed_sagas", clearingService.getFailedCount());
        programRunner.setStatistic("stuck_sagas", clearingService.getStuckCount());
    }

    // the service ends first, its final answers leave with the linger of its socket
    clearingService.stop();
    programRunner.close();

    // program ended successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
