#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "../../../core/include/Clock.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../include/LedgerAdmin.h"
#include "../include/LedgerClient.h"
#include "../include/LedgerDefinitions.h"
#include "../include/LedgerServer.h"
#include "../include/LedgerSettings.h"
#include "../include/Money.h"

/*
 * Option type.
 */
enum class OptionType : uint8_t {
    UNKNOWN = 0,     // unknown option
    SIZE = 1,        // smoke for a quick check
    SEED = 2,        // seed of the accounts
    SHARDS = 3,      // shard counts of the cases such as 1
    WORKERS = 4,     // worker counts of the cases such as 1
    SYNCHRONOUS = 5, // synchronous modes of the cases such as full
    CLIENTS = 6,     // client threads
    TRANSFERS = 7,   // transfers of a case
    DIRECTORY = 8,   // scratch directory of the databases, the directory of the driver by default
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
 * Add the options of netcom_ledger_load to the option table.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the load cases of a size and print the invariant and measured lines, get the exit code.
 */
int run(const netcom::CommandLine::CommandLine &commandLine, const std::string &programPath);

/*
 * Get the directory of a path, the working directory for a bare name.
 */
[[nodiscard]] std::string getDirectory(const std::string &path);

/*
 * Get the microseconds since a time of the steady clock, the clock of the library counts milliseconds only.
 */
[[nodiscard]] uint64_t getElapsedMicroseconds(std::chrono::steady_clock::time_point startTime);

/*
 * Get the text of microseconds in milliseconds with three decimals.
 */
[[nodiscard]] std::string getMillisecondText(uint64_t microseconds);

/*
 * Split a comma list of numbers within a range into counts, false for a part outside the range.
 */
[[nodiscard]] bool getCounts(const std::string &text,
                             size_t minimumCount,
                             size_t maximumCount,
                             std::vector<size_t> &counts);

/*
 * Remove a database file with its WAL and shared memory files.
 */
void removeDatabase(const std::string &path);

/*
 * Send the transfers of one client thread over its own client and keep the latencies in microseconds.
 */
void runClient(const netcom::Clock::Clock &clock,
               size_t clientIndex,
               uint32_t seed,
               const std::vector<std::vector<std::string>> &shardEndpoints,
               const std::vector<std::vector<std::string>> &shardAccounts,
               size_t transferCount,
               std::chrono::milliseconds endTime,
               std::vector<uint64_t> &latencies,
               std::atomic<uint64_t> &acceptedCount,
               std::atomic<uint64_t> &refusedCount,
               std::atomic<uint64_t> &failedCount);

/*
 * Run one case with its servers and clients in this process, print its lines and get whether it passed.
 */
[[nodiscard]] bool runCase(const netcom::Clock::Clock &clock,
                           const std::string &prefix,
                           size_t caseNumber,
                           size_t shardCount,
                           size_t workerCount,
                           netcom::LedgerDefinitions::SynchronousType synchronousType,
                           size_t clientCount,
                           size_t transferCount,
                           std::chrono::milliseconds duration,
                           uint32_t seed);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_ledger_load", versionText);
    addOptions(commandLine);
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // run the program
    return run(commandLine, argv[0]);
}

std::string_view fromOptionType(const OptionType optionType)
{
    switch (optionType) {
    case OptionType::SIZE: {
        return {"--size"};
    }
    case OptionType::SEED: {
        return {"--seed"};
    }
    case OptionType::SHARDS: {
        return {"--shards"};
    }
    case OptionType::WORKERS: {
        return {"--workers"};
    }
    case OptionType::SYNCHRONOUS: {
        return {"--synchronous"};
    }
    case OptionType::CLIENTS: {
        return {"--clients"};
    }
    case OptionType::TRANSFERS: {
        return {"--transfers"};
    }
    case OptionType::DIRECTORY: {
        return {"--directory"};
    }
    case OptionType::UNKNOWN:
    default: {
        return {};
    }
    }
}

OptionType toOptionType(const std::string_view optionType)
{
    if (optionType == std::string_view("--size")) {
        return OptionType::SIZE;
    }
    if (optionType == std::string_view("--seed")) {
        return OptionType::SEED;
    }
    if (optionType == std::string_view("--shards")) {
        return OptionType::SHARDS;
    }
    if (optionType == std::string_view("--workers")) {
        return OptionType::WORKERS;
    }
    if (optionType == std::string_view("--synchronous")) {
        return OptionType::SYNCHRONOUS;
    }
    if (optionType == std::string_view("--clients")) {
        return OptionType::CLIENTS;
    }
    if (optionType == std::string_view("--transfers")) {
        return OptionType::TRANSFERS;
    }
    if (optionType == std::string_view("--directory")) {
        return OptionType::DIRECTORY;
    }
    return OptionType::UNKNOWN;
}

void addOptions(netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // options of the program
    static constexpr uint64_t defaultSeed = 1;
    static constexpr uint64_t minimumSeed = 0;
    static constexpr uint64_t maximumSeed = std::numeric_limits<uint32_t>::max();
    static constexpr uint64_t defaultClients = 0;
    static constexpr uint64_t minimumClients = 0;
    static constexpr uint64_t maximumClients = 256;
    static constexpr uint64_t defaultTransfers = 0;
    static constexpr uint64_t minimumTransfers = 0;
    static constexpr uint64_t maximumTransfers = 10000000;
    commandLine.addTextOption(fromOptionType(OptionType::SIZE),
                              "SIZE",
                              "smoke for a quick check, full and soak for the nightly runs",
                              "smoke",
                              std::vector<std::string>({"smoke", "full", "soak"}));
    commandLine.addNumberOption(fromOptionType(OptionType::SEED),
                                "N",
                                "seed of the accounts and amounts of the run",
                                defaultSeed,
                                minimumSeed,
                                maximumSeed);
    commandLine.addTextOption(fromOptionType(OptionType::SHARDS),
                              "LIST",
                              "shard counts of the cases such as 1,2, the size preset without it",
                              std::string());
    commandLine
        .addTextOption(fromOptionType(OptionType::WORKERS),
                       "LIST",
                       "worker counts of the cases such as 1,2,4,8, the size preset without it",
                       std::string());
    commandLine.addTextOption(
        fromOptionType(OptionType::SYNCHRONOUS),
        "LIST",
        "synchronous modes of the cases such as full,normal, the size preset without it",
        std::string());
    commandLine.addNumberOption(fromOptionType(OptionType::CLIENTS),
                                "N",
                                "client threads, the size preset for 0",
                                defaultClients,
                                minimumClients,
                                maximumClients);
    commandLine.addNumberOption(fromOptionType(OptionType::TRANSFERS),
                                "N",
                                "transfers of a case, the size preset for 0",
                                defaultTransfers,
                                minimumTransfers,
                                maximumTransfers);
    commandLine.addTextOption(fromOptionType(OptionType::DIRECTORY),
                              "DIR",
                              "scratch directory of the databases, the directory of the driver for "
                              "an empty text",
                              "");

    // notes of the usage text
    commandLine.addNote("Every case runs its servers in this process on tcp://127.0.0.1:* and "
                        "prints lines for tools/load_report.py.");
}

bool getCounts(const std::string &text,
               const size_t minimumCount,
               const size_t maximumCount,
               std::vector<size_t> &counts)
{
    // every part of the list must be a number in the range
    counts.clear();
    size_t start = 0;
    while (start <= text.size()) {
        const size_t comma = text.find(',', start);
        const std::string part = text.substr(start,
                                             comma == std::string::npos ? std::string::npos
                                                                        : comma - start);
        uint64_t value = 0;
        if (!netcom::Utils::parseUint64(part, value) || value < minimumCount
            || value > maximumCount) {
            return false;
        }
        counts.push_back(static_cast<size_t>(value));
        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1;
    }

    // list parsed successfully
    return !counts.empty();
}

void removeDatabase(const std::string &path)
{
    // a file that does not exist is not an error here
    static constexpr std::string_view suffixes[] = {"", "-wal", "-shm"};
    std::for_each(std::begin(suffixes), std::end(suffixes), [&path](const std::string_view suffix) {
        [[maybe_unused]] const int removeResult = std::remove((path + std::string(suffix)).c_str());
    });
}

std::string getDirectory(const std::string &path)
{
    // the part before the last separator, a bare name lives in the working directory
    const size_t separator = path.find_last_of("/\\");
    if (separator == std::string::npos) {
        return ".";
    }
    if (separator == 0) {
        return path.substr(0, 1);
    }

    // directory found successfully
    return path.substr(0, separator);
}

uint64_t getElapsedMicroseconds(const std::chrono::steady_clock::time_point startTime)
{
    // measure on the steady clock, the clock of the library counts milliseconds only
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                     std::chrono::steady_clock::now() - startTime)
                                     .count());
}

std::string getMillisecondText(const uint64_t microseconds)
{
    // settings of the text
    static constexpr double microsecondsPerMillisecond = 1000.0;
    static constexpr int decimalCount = 3;

    // expose the text
    return netcom::Utils::getDecimalText(static_cast<double>(microseconds)
                                             / microsecondsPerMillisecond,
                                         decimalCount);
}

void runClient(const netcom::Clock::Clock &clock,
               const size_t clientIndex,
               const uint32_t seed,
               const std::vector<std::vector<std::string>> &shardEndpoints,
               const std::vector<std::vector<std::string>> &shardAccounts,
               const size_t transferCount,
               const std::chrono::milliseconds endTime,
               std::vector<uint64_t> &latencies,
               std::atomic<uint64_t> &acceptedCount,
               std::atomic<uint64_t> &refusedCount,
               std::atomic<uint64_t> &failedCount)
{
    using namespace netcom;

    // every client thread owns its context and its client
    Context::Context context;
    LedgerClient::LedgerClientOptions ledgerClientOptions;
    ledgerClientOptions.shardEndpoints = shardEndpoints;
    ledgerClientOptions.secured = false;
    ledgerClientOptions.seed = seed + static_cast<uint32_t>(clientIndex);
    LedgerClient::LedgerClient ledgerClient(context, clock, ledgerClientOptions);
    const bool timed = endTime > std::chrono::milliseconds::zero();
    if (!ledgerClient.open()) {
        failedCount += timed ? 1 : transferCount;
        return;
    }

    // send transfers between two accounts of one shard until the count or the end time
    std::mt19937 generator(seed * 1000 + static_cast<uint32_t>(clientIndex));
    std::uniform_int_distribution<size_t> shardDistribution(0, shardAccounts.size() - 1);
    std::uniform_int_distribution<int64_t> amountDistribution(1, 100);
    size_t sentCount = 0;
    while (timed ? clock.getTime() < endTime : sentCount < transferCount) {
        ++sentCount;
        const std::vector<std::string> &accounts = shardAccounts.at(shardDistribution(generator));
        std::uniform_int_distribution<size_t> accountDistribution(0, accounts.size() - 1);
        const size_t fromIndex = accountDistribution(generator);
        const size_t toIndex = (fromIndex + 1
                                + accountDistribution(generator) % (accounts.size() - 1))
                               % accounts.size();
        const Money::Money amount(amountDistribution(generator),
                                  LedgerSettings::DEFAULT_CURRENCY_CODE);

        // a request without an answer is sent again with its key, a few times
        static constexpr size_t maximumAttemptCount = 3;
        const std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
        LedgerClient::LedgerResult ledgerResult;
        std::vector<uint8_t> requestKey;
        size_t attemptCount = 0;
        LedgerDefinitions::LedgerStatusType ledgerStatusType
            = LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN;
        while (ledgerStatusType == LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN
               && attemptCount < maximumAttemptCount) {
            ledgerStatusType = ledgerClient.sendTransferRequest(accounts.at(fromIndex),
                                                                accounts.at(toIndex),
                                                                amount,
                                                                requestKey,
                                                                ledgerResult);
            requestKey = ledgerResult.requestKey;
            ++attemptCount;
        }

        // a long run keeps a fixed sample of the latencies, so the memory of a soak stays flat
        static constexpr size_t maximumLatencyCount = 10000;
        const uint64_t latency = getElapsedMicroseconds(startTime);
        if (latencies.size() < maximumLatencyCount) {
            latencies.push_back(latency);
        } else {
            std::uniform_int_distribution<size_t> sampleDistribution(0, sentCount - 1);
            const size_t sampleIndex = sampleDistribution(generator);
            if (sampleIndex < maximumLatencyCount) {
                latencies.at(sampleIndex) = latency;
            }
        }
        if (ledgerStatusType == LedgerDefinitions::LedgerStatusType::ACCEPTED) {
            ++acceptedCount;
        } else if (ledgerStatusType == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS) {
            ++refusedCount;
        } else {
            ++failedCount;
        }
    }
    ledgerClient.close();
}

bool runCase(const netcom::Clock::Clock &clock,
             const std::string &prefix,
             const size_t caseNumber,
             const size_t shardCount,
             const size_t workerCount,
             const netcom::LedgerDefinitions::SynchronousType synchronousType,
             const size_t clientCount,
             const size_t transferCount,
             const std::chrono::milliseconds duration,
             const uint32_t seed)
{
    using namespace netcom;

    // the servers of the shards run in this process, each with its own context and database
    const std::string caseName = "shards=" + std::to_string(shardCount)
                                 + ";workers=" + std::to_string(workerCount) + ";synchronous="
                                 + std::string(
                                     LedgerDefinitions::fromSynchronousType(synchronousType));
    std::vector<std::string> databasePaths;
    std::vector<std::unique_ptr<Context::Context>> contexts;
    std::vector<std::unique_ptr<LedgerServer::LedgerServer>> ledgerServers;
    std::vector<std::vector<std::string>> shardEndpoints;
    size_t shardIndex = 0;
    bool opened = true;
    while (opened && shardIndex < shardCount) {
        LedgerServer::LedgerServerOptions ledgerServerOptions;
        databasePaths.push_back(prefix + "-case" + std::to_string(caseNumber) + "-shard"
                                + std::to_string(shardIndex) + ".db");
        removeDatabase(databasePaths.back());
        ledgerServerOptions.endpoint = "tcp://127.0.0.1:*";
        ledgerServerOptions.databasePath = databasePaths.back();
        ledgerServerOptions.shardIndex = shardIndex;
        ledgerServerOptions.shardCount = shardCount;
        ledgerServerOptions.workerCount = workerCount;
        ledgerServerOptions.synchronousType = synchronousType;
        ledgerServerOptions.secured = false;
        ledgerServerOptions.seed = seed;
        contexts.push_back(std::unique_ptr<Context::Context>(new Context::Context()));
        ledgerServers.push_back(std::unique_ptr<LedgerServer::LedgerServer>(
            new LedgerServer::LedgerServer(*contexts.back(), clock, ledgerServerOptions)));
        opened = ledgerServers.back()->open();
        shardEndpoints.push_back(std::vector<std::string>({ledgerServers.back()->getEndpoint()}));
        ++shardIndex;
    }
    if (!opened) {
        // warn the user
        Utils::logWarning("The load driver can not open the servers of " + caseName);

        // do not proceed further
        ledgerServers.clear();
        std::for_each(databasePaths.cbegin(), databasePaths.cend(), removeDatabase);
        return false;
    }

    // the accounts are opened by one client and sorted by their shard
    std::vector<std::vector<std::string>> shardAccounts(shardCount);
    bool prepared = false;
    {
        Context::Context context;
        LedgerClient::LedgerClientOptions ledgerClientOptions;
        ledgerClientOptions.shardEndpoints = shardEndpoints;
        ledgerClientOptions.secured = false;
        ledgerClientOptions.seed = seed;
        LedgerClient::LedgerClient ledgerClient(context, clock, ledgerClientOptions);
        prepared = ledgerClient.open();
        size_t accountIndex = 0;
        while (prepared && accountIndex < LedgerSettings::LOAD_ACCOUNT_COUNT) {
            const std::string accountName = "load-" + std::to_string(accountIndex + 1000);
            LedgerClient::LedgerResult ledgerResult;
            prepared = ledgerClient.sendOpenAccountRequest(
                           accountName,
                           Money::Money(LedgerSettings::LOAD_OPENING_AMOUNT,
                                        LedgerSettings::DEFAULT_CURRENCY_CODE),
                           std::vector<uint8_t>(),
                           ledgerResult)
                       == LedgerDefinitions::LedgerStatusType::ACCEPTED;
            if (prepared) {
                shardAccounts.at(ledgerClient.getShardIndex(accountName)).push_back(accountName);
            }
            ++accountIndex;
        }
        ledgerClient.close();
    }
    prepared = prepared
               && std::none_of(shardAccounts.cbegin(),
                               shardAccounts.cend(),
                               [](const std::vector<std::string> &accounts) {
                                   return accounts.size() < 2;
                               });

    // the client threads send the transfers, each count is the share of its thread
    std::vector<std::vector<uint64_t>> latencies(clientCount);
    std::atomic<uint64_t> acceptedCount(0);
    std::atomic<uint64_t> refusedCount(0);
    std::atomic<uint64_t> failedCount(0);
    const bool timed = duration > std::chrono::milliseconds::zero();
    const std::chrono::milliseconds startTime = clock.getTime();
    const std::chrono::steady_clock::time_point steadyStartTime = std::chrono::steady_clock::now();
    std::vector<std::unique_ptr<std::thread>> clientThreads;
    size_t clientIndex = 0;
    while (prepared && clientIndex < clientCount) {
        const size_t share = transferCount / clientCount
                             + (clientIndex < transferCount % clientCount ? 1 : 0);
        const std::chrono::milliseconds endTime = timed ? startTime + duration
                                                        : std::chrono::milliseconds::zero();
        clientThreads.push_back(std::unique_ptr<std::thread>(new std::thread([&clock,
                                                                              clientIndex,
                                                                              seed,
                                                                              &shardEndpoints,
                                                                              &shardAccounts,
                                                                              share,
                                                                              endTime,
                                                                              &latencies,
                                                                              &acceptedCount,
                                                                              &refusedCount,
                                                                              &failedCount]() {
            runClient(clock,
                      clientIndex,
                      seed,
                      shardEndpoints,
                      shardAccounts,
                      share,
                      endTime,
                      latencies.at(clientIndex),
                      acceptedCount,
                      refusedCount,
                      failedCount);
        })));
        ++clientIndex;
    }
    std::for_each(clientThreads.begin(),
                  clientThreads.end(),
                  [](std::unique_ptr<std::thread> &clientThread) { clientThread->join(); });
    const uint64_t elapsedMicroseconds = getElapsedMicroseconds(steadyStartTime);

    // the servers stop before the databases are checked
    ledgerServers.clear();
    contexts.clear();

    // the invariant lines come from the check of the admin program over the shard databases
    LedgerAdmin::LedgerAdmin ledgerAdmin(clock);
    const int checkExitCode = ledgerAdmin.runCheck(databasePaths, std::string());
    std::for_each(databasePaths.cbegin(), databasePaths.cend(), removeDatabase);

    // every transfer must end with an answer
    const uint64_t answeredCount = acceptedCount + refusedCount;
    const bool answered = prepared && failedCount == 0 && (timed || answeredCount == transferCount);
    Utils::printLine(std::string("invariant,ledger,every transfer answered,")
                     + (answered ? "ok" : "FAILED") + "," + caseName + ": "
                     + std::to_string(acceptedCount) + " accepted, " + std::to_string(refusedCount)
                     + " refused, " + std::to_string(failedCount) + " without an answer");

    // the numbers of the case, the latencies in microseconds are printed in milliseconds
    static constexpr double microsecondsPerSecond = 1000000.0;
    std::vector<uint64_t> allLatencies;
    std::for_each(latencies.cbegin(),
                  latencies.cend(),
                  [&allLatencies](const std::vector<uint64_t> &clientLatencies) {
                      allLatencies.insert(allLatencies.end(),
                                          clientLatencies.cbegin(),
                                          clientLatencies.cend());
                  });
    std::sort(allLatencies.begin(), allLatencies.end());
    const double seconds = static_cast<double>(std::max<uint64_t>(elapsedMicroseconds, 1))
                           / microsecondsPerSecond;
    const uint64_t medianLatency = allLatencies.empty()
                                       ? 0
                                       : allLatencies.at(allLatencies.size() * 50 / 100);
    const uint64_t slowLatency = allLatencies.empty()
                                     ? 0
                                     : allLatencies.at(std::min(allLatencies.size() - 1,
                                                                allLatencies.size() * 99 / 100));
    Utils::printLine("measured,ledger," + caseName + ",throughput,"
                     + Utils::getDecimalText(static_cast<double>(answeredCount) / seconds, 1)
                     + ",transfers/s");
    Utils::printLine("measured,ledger," + caseName + ",p50_latency,"
                     + getMillisecondText(medianLatency) + ",ms");
    Utils::printLine("measured,ledger," + caseName + ",p99_latency,"
                     + getMillisecondText(slowLatency) + ",ms");

    // case finished
    return answered && checkExitCode == CommonSettings::SUCCEEDED_EXIT_CODE;
}

int run(const netcom::CommandLine::CommandLine &commandLine, const std::string &programPath)
{
    using namespace netcom;

    // the presets of the size give the cases, the options replace them
    const std::string sizeText = commandLine.getText(fromOptionType(OptionType::SIZE));
    const bool soak = sizeText == "soak";
    const bool full = sizeText == "full";
    std::string shardsText = soak ? "1" : "1,2";
    std::string workersText = soak ? "4" : (full ? "1,2,4,8" : "2");
    std::string synchronousText = soak ? "full" : (full ? "full,normal" : "full");
    size_t clientCount = soak || full ? LedgerSettings::FULL_CLIENT_COUNT
                                      : LedgerSettings::SMOKE_CLIENT_COUNT;
    size_t transferCount = full ? LedgerSettings::FULL_TRANSFER_COUNT
                                : LedgerSettings::SMOKE_TRANSFER_COUNT;
    const std::chrono::milliseconds duration = soak ? LedgerSettings::SOAK_DURATION_MSEC
                                                    : std::chrono::milliseconds::zero();
    if (commandLine.getGiven(fromOptionType(OptionType::SHARDS))) {
        shardsText = commandLine.getText(fromOptionType(OptionType::SHARDS));
    }
    if (commandLine.getGiven(fromOptionType(OptionType::WORKERS))) {
        workersText = commandLine.getText(fromOptionType(OptionType::WORKERS));
    }
    if (commandLine.getGiven(fromOptionType(OptionType::SYNCHRONOUS))) {
        synchronousText = commandLine.getText(fromOptionType(OptionType::SYNCHRONOUS));
    }
    if (commandLine.getNumber(fromOptionType(OptionType::CLIENTS)) != 0) {
        clientCount = static_cast<size_t>(
            commandLine.getNumber(fromOptionType(OptionType::CLIENTS)));
    }
    if (commandLine.getNumber(fromOptionType(OptionType::TRANSFERS)) != 0) {
        transferCount = static_cast<size_t>(
            commandLine.getNumber(fromOptionType(OptionType::TRANSFERS)));
    }
    std::vector<size_t> shardCounts;
    std::vector<size_t> workerCounts;
    std::vector<LedgerDefinitions::SynchronousType> synchronousTypes;
    std::string remaining = synchronousText + ",";
    size_t comma = remaining.find(',');
    while (comma != std::string::npos) {
        const LedgerDefinitions::SynchronousType synchronousType
            = LedgerDefinitions::toSynchronousType(remaining.substr(0, comma));
        if (synchronousType == LedgerDefinitions::SynchronousType::UNKNOWN) {
            return commandLine.refuse("--synchronous holds full and normal only");
        }
        synchronousTypes.push_back(synchronousType);
        remaining = remaining.substr(comma + 1);
        comma = remaining.find(',');
    }
    if (!getCounts(shardsText, 1, LedgerSettings::MAXIMUM_SHARD_COUNT, shardCounts)) {
        return commandLine.refuse("--shards needs numbers from 1 to "
                                  + std::to_string(LedgerSettings::MAXIMUM_SHARD_COUNT));
    }
    if (!getCounts(workersText, 1, LedgerSettings::MAXIMUM_WORKER_COUNT, workerCounts)) {
        return commandLine.refuse("--workers needs numbers from 1 to "
                                  + std::to_string(LedgerSettings::MAXIMUM_WORKER_COUNT));
    }

    // the scratch files go to the option or the driver directory, or to the working one when that is not writable
    static constexpr std::string_view scratchName = "ledger-load";
    std::string directory = commandLine.getText(fromOptionType(OptionType::DIRECTORY));
    if (directory.empty()) {
        directory = getDirectory(programPath);
    }
    {
        const std::string probePath = directory + "/" + std::string(scratchName) + "-probe";
        std::ofstream probe(probePath, std::ios::out | std::ios::trunc);
        const bool writable = probe.is_open();
        probe.close();
        [[maybe_unused]] const int removeResult = std::remove(probePath.c_str());
        if (!writable) {
            // warn the user
            const std::string warningMessage = "Scratch directory " + directory
                                               + " is not writable, the working directory is used";
            Utils::logWarning(warningMessage);
            directory = ".";
        }
    }
    const std::string prefix = directory + "/" + std::string(scratchName);

    // run the cases in order and keep whether every one passed
    HostClock::HostClock hostClock;
    const uint32_t seed = static_cast<uint32_t>(
        commandLine.getNumber(fromOptionType(OptionType::SEED)));
    bool passed = true;
    size_t caseNumber = 0;
    size_t shardPosition = 0;
    while (shardPosition < shardCounts.size()) {
        size_t workerPosition = 0;
        while (workerPosition < workerCounts.size()) {
            size_t synchronousPosition = 0;
            while (synchronousPosition < synchronousTypes.size()) {
                ++caseNumber;
                const bool casePassed = runCase(hostClock,
                                                prefix,
                                                caseNumber,
                                                shardCounts.at(shardPosition),
                                                workerCounts.at(workerPosition),
                                                synchronousTypes.at(synchronousPosition),
                                                clientCount,
                                                transferCount,
                                                duration,
                                                seed);
                passed = passed && casePassed;
                ++synchronousPosition;
            }
            ++workerPosition;
        }
        ++shardPosition;
    }

    // the exit code follows the invariants
    return passed ? CommonSettings::SUCCEEDED_EXIT_CODE : CommonSettings::FAILED_EXIT_CODE;
}
