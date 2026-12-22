#include <algorithm>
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
#include "../include/LedgerDefinitions.h"
#include "../include/LedgerServer.h"
#include "../include/LedgerSettings.h"

/*
 * Option type.
 */
enum class OptionType : uint8_t {
    UNKNOWN = 0,        // unknown option
    DATABASE = 1,       // database file of the shard
    ENDPOINT = 2,       // endpoint of the requests
    AUDIT_ENDPOINT = 3, // endpoint of the audit feed
    SHARD = 4,          // index of the shard
    WORKERS = 5,        // worker threads
    SYNCHRONOUS = 6,    // full writes every commit to the disk
    KEYS = 7,           // directory of the key files
    KEY_NAME = 8,       // name of the key pair of the server
    INSECURE = 9,       // lab mode without CURVE
    SEED = 10,          // seed of the retry jitter and the worker selection
    SHARDS = 11,        // number of shards of the service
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
 * Add the options of netcom_ledger_server to the option table.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run one shard of the ledger service until a stop and get the exit code.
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
    CommandLine::CommandLine commandLine("netcom_ledger_server", versionText);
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
    case OptionType::DATABASE: {
        return {"--database"};
    }
    case OptionType::ENDPOINT: {
        return {"--endpoint"};
    }
    case OptionType::AUDIT_ENDPOINT: {
        return {"--audit-endpoint"};
    }
    case OptionType::SHARD: {
        return {"--shard"};
    }
    case OptionType::WORKERS: {
        return {"--workers"};
    }
    case OptionType::SYNCHRONOUS: {
        return {"--synchronous"};
    }
    case OptionType::KEYS: {
        return {"--keys"};
    }
    case OptionType::KEY_NAME: {
        return {"--key-name"};
    }
    case OptionType::INSECURE: {
        return {"--insecure"};
    }
    case OptionType::SEED: {
        return {"--seed"};
    }
    case OptionType::SHARDS: {
        return {"--shards"};
    }
    case OptionType::UNKNOWN:
    default: {
        return {};
    }
    }
}

OptionType toOptionType(const std::string_view optionType)
{
    if (optionType == std::string_view("--database")) {
        return OptionType::DATABASE;
    }
    if (optionType == std::string_view("--endpoint")) {
        return OptionType::ENDPOINT;
    }
    if (optionType == std::string_view("--audit-endpoint")) {
        return OptionType::AUDIT_ENDPOINT;
    }
    if (optionType == std::string_view("--shard")) {
        return OptionType::SHARD;
    }
    if (optionType == std::string_view("--workers")) {
        return OptionType::WORKERS;
    }
    if (optionType == std::string_view("--synchronous")) {
        return OptionType::SYNCHRONOUS;
    }
    if (optionType == std::string_view("--keys")) {
        return OptionType::KEYS;
    }
    if (optionType == std::string_view("--key-name")) {
        return OptionType::KEY_NAME;
    }
    if (optionType == std::string_view("--insecure")) {
        return OptionType::INSECURE;
    }
    if (optionType == std::string_view("--seed")) {
        return OptionType::SEED;
    }
    if (optionType == std::string_view("--shards")) {
        return OptionType::SHARDS;
    }
    return OptionType::UNKNOWN;
}

void addOptions(netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // options of the program
    static constexpr uint64_t defaultShard = 0;
    static constexpr uint64_t minimumShard = 0;
    static constexpr uint64_t maximumShard = LedgerSettings::MAXIMUM_SHARD_COUNT - 1;
    static constexpr uint64_t defaultWorkers = LedgerSettings::DEFAULT_WORKER_COUNT;
    static constexpr uint64_t minimumWorkers = 1;
    static constexpr uint64_t maximumWorkers = LedgerSettings::MAXIMUM_WORKER_COUNT;
    static constexpr uint64_t defaultSeed = 1;
    static constexpr uint64_t minimumSeed = 0;
    static constexpr uint64_t maximumSeed = std::numeric_limits<uint32_t>::max();
    commandLine.addTextOption(fromOptionType(OptionType::DATABASE),
                              "FILE",
                              "database file of the shard",
                              LedgerSettings::DEFAULT_DATABASE_PATH);
    commandLine.addTextOption(fromOptionType(OptionType::ENDPOINT),
                              "ENDPOINT",
                              "endpoint of the requests, port 5570 plus the shard without it",
                              std::string());
    commandLine.addTextOption(
        fromOptionType(OptionType::AUDIT_ENDPOINT),
        "ENDPOINT",
        "endpoint of the audit feed, port 5572 plus the shard without it, none for no feed",
        std::string());
    commandLine.addNumberOption(fromOptionType(OptionType::SHARD),
                                "N",
                                "index of the shard, it also adds N to every default port",
                                defaultShard,
                                minimumShard,
                                maximumShard);
    commandLine.addNumberOption(fromOptionType(OptionType::WORKERS),
                                "N",
                                "worker threads, they share a pool of N + 1 database connections",
                                defaultWorkers,
                                minimumWorkers,
                                maximumWorkers);
    commandLine.addNumberOption(fromOptionType(OptionType::SHARDS),
                                "N",
                                "number of shards of the service, 0 for the shards up to this one",
                                0,
                                0,
                                LedgerSettings::MAXIMUM_SHARD_COUNT);
    commandLine.addTextOption(
        fromOptionType(OptionType::SYNCHRONOUS),
        "MODE",
        "full writes every commit to the disk, normal may lose the last ones on a power loss",
        "full",
        std::vector<std::string>({"full", "normal"}));
    commandLine.addTextOption(fromOptionType(OptionType::KEYS),
                              "DIR",
                              "directory of the key files, the allow-list and the session key",
                              LedgerSettings::DEFAULT_KEY_DIRECTORY);
    commandLine.addTextOption(fromOptionType(OptionType::KEY_NAME),
                              "NAME",
                              "name of the key pair of the server, server-next during a rotation",
                              LedgerSettings::SERVER_KEY_NAME);
    commandLine.addFlag(fromOptionType(OptionType::INSECURE),
                        "lab mode without CURVE, ZAP and sessions, never for real money");
    commandLine.addNumberOption(fromOptionType(OptionType::SEED),
                                "N",
                                "seed of the retry jitter and the worker selection",
                                defaultSeed,
                                minimumSeed,
                                maximumSeed);

    // control endpoint of the program
    ProgramRunner::addControlOption(commandLine, "tcp://127.0.0.1:5600");

    // notes of the usage text
    commandLine.addNote(
        "The control endpoint also moves by the shard when --control is not given.");
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the shard must be one of the shards of the service
    const size_t shardIndex = static_cast<size_t>(
        commandLine.getNumber(fromOptionType(OptionType::SHARD)));
    const size_t shardCount = static_cast<size_t>(
        commandLine.getNumber(fromOptionType(OptionType::SHARDS)));
    if (shardCount > 0 && shardIndex >= shardCount) {
        return commandLine.refuse("--shard must be below --shards");
    }

    // the defaults of the ports move with the shard
    const bool secured = !commandLine.getFlag(fromOptionType(OptionType::INSECURE));
    LedgerServer::LedgerServerOptions ledgerServerOptions;
    ledgerServerOptions.shardIndex = shardIndex;
    ledgerServerOptions.shardCount = shardCount;
    ledgerServerOptions.databasePath = commandLine.getText(fromOptionType(OptionType::DATABASE));
    ledgerServerOptions.workerCount = static_cast<size_t>(
        commandLine.getNumber(fromOptionType(OptionType::WORKERS)));
    ledgerServerOptions.synchronousType = LedgerDefinitions::toSynchronousType(
        commandLine.getText(fromOptionType(OptionType::SYNCHRONOUS)));
    ledgerServerOptions.secured = secured;
    ledgerServerOptions.keyDirectory = commandLine.getText(fromOptionType(OptionType::KEYS));
    ledgerServerOptions.keyName = commandLine.getText(fromOptionType(OptionType::KEY_NAME));
    ledgerServerOptions.seed = static_cast<uint32_t>(
        commandLine.getNumber(fromOptionType(OptionType::SEED)));
    ledgerServerOptions.endpoint = commandLine.getGiven(fromOptionType(OptionType::ENDPOINT))
                                       ? commandLine.getText(fromOptionType(OptionType::ENDPOINT))
                                       : Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                                  static_cast<uint16_t>(
                                                                      LedgerSettings::SERVER_PORT
                                                                      + shardIndex));
    ledgerServerOptions.auditEndpoint
        = commandLine.getGiven(fromOptionType(OptionType::AUDIT_ENDPOINT))
              ? commandLine.getText(fromOptionType(OptionType::AUDIT_ENDPOINT))
              : Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                         static_cast<uint16_t>(LedgerSettings::AUDIT_PORT
                                                               + shardIndex));
    if (ledgerServerOptions.auditEndpoint == "none") {
        ledgerServerOptions.auditEndpoint.clear();
    }
    const std::string controlEndpoint
        = commandLine.getGiven(CommonSettings::CONTROL_OPTION)
              ? commandLine.getText(CommonSettings::CONTROL_OPTION)
              : Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                         static_cast<uint16_t>(LedgerSettings::SERVER_CONTROL_PORT
                                                               + shardIndex));

    // the control endpoint answers STATUS, STATISTICS and STOP
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_ledger_server");
    LedgerServer::LedgerServer ledgerServer(context, hostClock, ledgerServerOptions);
    if (!programRunner.start(controlEndpoint)) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // notify the user, the lab mode is named in the line
    const std::string startingMessage
        = "Starting the LedgerServer " + ledgerServer.getShardName() + " on "
          + ledgerServerOptions.endpoint
          + (secured ? "" : " (--insecure: no CURVE, no ZAP, no sessions, never for real money)");
    Utils::logDebug(startingMessage);
    if (!ledgerServer.open()) {
        Utils::logWarning("The LedgerServer can not start");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("LedgerServer", ledgerServer.getEndpoint());
    if (!ledgerServer.getAuditEndpoint().empty()) {
        ProgramRunner::printStarted("AuditPublisher", ledgerServer.getAuditEndpoint());
    }

    // serve the control endpoint and maintain the server until a stop
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        ledgerServer.maintain();
        const std::vector<ControlMessages::ControlStatistic> controlStatistics
            = ledgerServer.getControlStatistics();
        std::for_each(controlStatistics.cbegin(),
                      controlStatistics.cend(),
                      [&programRunner](const ControlMessages::ControlStatistic &controlStatistic) {
                          programRunner.setStatistic(controlStatistic.name, controlStatistic.value);
                      });
    }

    // close in the reverse order
    Utils::logDebug("Closing the LedgerServer");
    ledgerServer.close();
    Utils::printLine("Closed LedgerServer");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
