#include "../include/JobqApplication.h"

#include <algorithm>
#include <cstdlib>
#include <numeric>

#include "../../../core/include/CRC32.h"
#include "../../../core/include/Endpoint.h"
#include "../../../core/include/RetryReport.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../patterns/include/Subscriber.h"
#include "../../../patterns/include/WorkerSelector.h"
#include "../../../security/include/Crypto.h"
#include "../../../security/include/CurveKeyPair.h"
#include "../../../security/include/CurveKeys.h"
#include "../../../security/include/KeyStore.h"
#include "../../../transport/include/Poller.h"
#include "../../../transport/include/Proxy.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/Socket.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../../common/include/TextTable.h"
#include "../include/Broker.h"
#include "../include/BrokerPair.h"
#include "../include/JobClient.h"
#include "../include/JobqSettings.h"
#include "../include/QueueProbeHandler.h"
#include "../include/Worker.h"

namespace netcom::JobqApplication {

std::string_view fromClientCommandType(const ClientCommandType clientCommandType)
{
    switch (clientCommandType) {
    case ClientCommandType::SUBMIT: {
        return {"submit"};
    }
    case ClientCommandType::SUBMIT_BATCH: {
        return {"submit-batch"};
    }
    case ClientCommandType::DISCOVER: {
        return {"discover"};
    }
    case ClientCommandType::DEAD_LETTERS: {
        return {"dead-letters"};
    }
    case ClientCommandType::UNKNOWN:
    default: {
        return {};
    }
    }
}

ClientCommandType toClientCommandType(const std::string_view clientCommandType)
{
    if (clientCommandType == std::string_view("submit")) {
        return ClientCommandType::SUBMIT;
    }
    if (clientCommandType == std::string_view("submit-batch")) {
        return ClientCommandType::SUBMIT_BATCH;
    }
    if (clientCommandType == std::string_view("discover")) {
        return ClientCommandType::DISCOVER;
    }
    if (clientCommandType == std::string_view("dead-letters")) {
        return ClientCommandType::DEAD_LETTERS;
    }
    return ClientCommandType::UNKNOWN;
}

std::string_view fromOptionType(const OptionType optionType)
{
    switch (optionType) {
    case OptionType::NAME: {
        return {"--name"};
    }
    case OptionType::PRIMARY: {
        return {"--primary"};
    }
    case OptionType::BACKUP: {
        return {"--backup"};
    }
    case OptionType::CLIENTS: {
        return {"--clients"};
    }
    case OptionType::WORKERS: {
        return {"--workers"};
    }
    case OptionType::STATISTICS: {
        return {"--statistics"};
    }
    case OptionType::STATE: {
        return {"--state"};
    }
    case OptionType::PEER: {
        return {"--peer"};
    }
    case OptionType::JOURNAL: {
        return {"--journal"};
    }
    case OptionType::FLUSH: {
        return {"--flush"};
    }
    case OptionType::STRATEGY: {
        return {"--strategy"};
    }
    case OptionType::KEYS: {
        return {"--keys"};
    }
    case OptionType::TAP: {
        return {"--tap"};
    }
    case OptionType::SERVICE: {
        return {"--service"};
    }
    case OptionType::BROKERS: {
        return {"--brokers"};
    }
    case OptionType::CAPACITY: {
        return {"--capacity"};
    }
    case OptionType::MS: {
        return {"--ms"};
    }
    case OptionType::CRASH_ON: {
        return {"--crash-on"};
    }
    case OptionType::RESULT_SIZE: {
        return {"--result-size"};
    }
    case OptionType::PRIORITY: {
        return {"--priority"};
    }
    case OptionType::DEADLINE: {
        return {"--deadline"};
    }
    case OptionType::TRACE: {
        return {"--trace"};
    }
    case OptionType::TIMEOUT: {
        return {"--timeout"};
    }
    case OptionType::OUTPUT: {
        return {"--output"};
    }
    case OptionType::SEED: {
        return {"--seed"};
    }
    case OptionType::COUNT: {
        return {"--count"};
    }
    case OptionType::SECONDS: {
        return {"--seconds"};
    }
    case OptionType::QUEUE_PROBE: {
        return {"--queue-probe"};
    }
    case OptionType::QUEUES: {
        return {"--queues"};
    }
    case OptionType::UNKNOWN:
    default: {
        return {"--unknown"};
    }
    }
}

OptionType toOptionType(const std::string_view optionType)
{
    if (optionType == std::string_view("--name")) {
        return OptionType::NAME;
    }
    if (optionType == std::string_view("--primary")) {
        return OptionType::PRIMARY;
    }
    if (optionType == std::string_view("--backup")) {
        return OptionType::BACKUP;
    }
    if (optionType == std::string_view("--clients")) {
        return OptionType::CLIENTS;
    }
    if (optionType == std::string_view("--workers")) {
        return OptionType::WORKERS;
    }
    if (optionType == std::string_view("--statistics")) {
        return OptionType::STATISTICS;
    }
    if (optionType == std::string_view("--state")) {
        return OptionType::STATE;
    }
    if (optionType == std::string_view("--peer")) {
        return OptionType::PEER;
    }
    if (optionType == std::string_view("--journal")) {
        return OptionType::JOURNAL;
    }
    if (optionType == std::string_view("--flush")) {
        return OptionType::FLUSH;
    }
    if (optionType == std::string_view("--strategy")) {
        return OptionType::STRATEGY;
    }
    if (optionType == std::string_view("--keys")) {
        return OptionType::KEYS;
    }
    if (optionType == std::string_view("--tap")) {
        return OptionType::TAP;
    }
    if (optionType == std::string_view("--service")) {
        return OptionType::SERVICE;
    }
    if (optionType == std::string_view("--brokers")) {
        return OptionType::BROKERS;
    }
    if (optionType == std::string_view("--capacity")) {
        return OptionType::CAPACITY;
    }
    if (optionType == std::string_view("--ms")) {
        return OptionType::MS;
    }
    if (optionType == std::string_view("--crash-on")) {
        return OptionType::CRASH_ON;
    }
    if (optionType == std::string_view("--result-size")) {
        return OptionType::RESULT_SIZE;
    }
    if (optionType == std::string_view("--priority")) {
        return OptionType::PRIORITY;
    }
    if (optionType == std::string_view("--deadline")) {
        return OptionType::DEADLINE;
    }
    if (optionType == std::string_view("--trace")) {
        return OptionType::TRACE;
    }
    if (optionType == std::string_view("--timeout")) {
        return OptionType::TIMEOUT;
    }
    if (optionType == std::string_view("--output")) {
        return OptionType::OUTPUT;
    }
    if (optionType == std::string_view("--seed")) {
        return OptionType::SEED;
    }
    if (optionType == std::string_view("--count")) {
        return OptionType::COUNT;
    }
    if (optionType == std::string_view("--seconds")) {
        return OptionType::SECONDS;
    }
    if (optionType == std::string_view("--queue-probe")) {
        return OptionType::QUEUE_PROBE;
    }
    if (optionType == std::string_view("--queues")) {
        return OptionType::QUEUES;
    }
    return OptionType::UNKNOWN;
}

void addBrokerOptions(CommandLine::CommandLine &commandLine)
{
    // name and role in a pair
    commandLine.addTextOption(fromOptionType(OptionType::NAME),
                              "NAME",
                              "name of the broker in the logs, the statistics and the peer state",
                              "broker");
    commandLine.addFlag(fromOptionType(OptionType::PRIMARY),
                        "run as the primary of a Binary Star pair");
    commandLine
        .addFlag(fromOptionType(OptionType::BACKUP),
                 "run as the backup of a Binary Star pair, every default port moves up by 10");

    // endpoints, the defaults come from the port table
    const std::string clientEndpoint = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                                JobqSettings::BROKER_CLIENT_PORT);
    const std::string workerEndpoint = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                                JobqSettings::BROKER_WORKER_PORT);
    const std::string statisticsEndpoint
        = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, JobqSettings::BROKER_STATISTICS_PORT);
    const std::string stateEndpoint = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                               JobqSettings::BROKER_PEER_STATE_PORT);
    commandLine.addTextOption(fromOptionType(OptionType::CLIENTS),
                              "ENDPOINT",
                              "endpoint that the client ROUTER binds",
                              clientEndpoint);
    commandLine.addTextOption(fromOptionType(OptionType::WORKERS),
                              "ENDPOINT",
                              "endpoint that the worker ROUTER binds",
                              workerEndpoint);
    commandLine.addTextOption(fromOptionType(OptionType::STATISTICS),
                              "ENDPOINT",
                              "endpoint that the statistics PUB binds",
                              statisticsEndpoint);
    commandLine.addTextOption(fromOptionType(OptionType::STATE),
                              "ENDPOINT",
                              "endpoint that the peer state PUB of a pair binds",
                              stateEndpoint);
    commandLine
        .addTextOption(fromOptionType(OptionType::PEER),
                       "ENDPOINT",
                       "peer state endpoint of the other broker of a pair, by default its port",
                       "");

    // journal and selection
    commandLine
        .addTextOption(fromOptionType(OptionType::JOURNAL),
                       "FILE",
                       "journal of the accepted jobs that a restart replays, none by default",
                       "");
    commandLine.addTextOption(fromOptionType(OptionType::FLUSH),
                              "MODE",
                              "flush of the journal: record after every record, batch per batch",
                              "record",
                              std::vector<std::string>({"record", "batch"}));
    commandLine.addTextOption(fromOptionType(OptionType::STRATEGY),
                              "STRATEGY",
                              "worker selection of every service",
                              "LEAST_RECENTLY_USED",
                              std::vector<std::string>({"ROUND_ROBIN",
                                                        "LEAST_RECENTLY_USED",
                                                        "LEAST_LOADED",
                                                        "POWER_OF_TWO_CHOICES",
                                                        "STICKY_KEY"}));

    // security and operations
    commandLine.addTextOption(fromOptionType(OptionType::KEYS),
                              "DIR",
                              "key directory with broker.key and jobq-policy.txt, turns CURVE on",
                              "");
    commandLine.addTextOption(
        fromOptionType(OptionType::TAP),
        "ENDPOINT",
        "capture PUB of a steerable proxy tap in front of the clients, not with --keys",
        "");
    static constexpr uint64_t maximumSeed = 0xFFFFFFFF;
    commandLine.addNumberOption(fromOptionType(OptionType::SEED),
                                "N",
                                "seed of the worker selection",
                                1,
                                0,
                                maximumSeed);
    if (QueueProbeHandler::getQueueProbeAvailable()) {
        commandLine.addFlag(
            fromOptionType(OptionType::QUEUE_PROBE),
            "watch the worker queues: skip a worker whose pipe is full, publish the depths");
    }
    ProgramRunner::addControlOption(commandLine,
                                    Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                             JobqSettings::BROKER_CONTROL_PORT));
}

void addWorkerOptions(CommandLine::CommandLine &commandLine)
{
    // service and name
    commandLine.addTextOption(fromOptionType(OptionType::SERVICE),
                              "SERVICE",
                              "service of the worker",
                              "checksum",
                              std::vector<std::string>({"checksum", "burn", "render", "echo"}));
    commandLine.addTextOption(fromOptionType(OptionType::NAME),
                              "NAME",
                              "name of the worker, a random one by default",
                              "");

    // brokers, the primary first
    const std::string brokerEndpoints
        = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, JobqSettings::BROKER_WORKER_PORT)
          + ","
          + Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                     static_cast<uint16_t>(JobqSettings::BROKER_WORKER_PORT
                                                           + JobqSettings::BACKUP_PORT_OFFSET));
    commandLine
        .addTextOption(fromOptionType(OptionType::BROKERS),
                       "LIST",
                       "worker endpoints of the brokers, comma-separated, the failover order",
                       brokerEndpoints);

    // work of the services
    static constexpr uint64_t maximumBurnPeriod = 3600000;
    commandLine.addNumberOption(fromOptionType(OptionType::CAPACITY),
                                "N",
                                "jobs that the worker runs at once, its credit",
                                JobqSettings::DEFAULT_WORKER_CREDIT,
                                1,
                                JobqSettings::MAXIMUM_WORKER_CREDIT);
    commandLine.addNumberOption(fromOptionType(OptionType::MS),
                                "MSEC",
                                "busy time of a burn job",
                                static_cast<uint64_t>(
                                    JobqSettings::DEFAULT_BURN_PERIOD_MSEC.count()),
                                0,
                                maximumBurnPeriod);
    commandLine
        .addNumberOption(fromOptionType(OptionType::CRASH_ON),
                         "N",
                         "crash at once on a job whose payload is the decimal text N, 0 for never",
                         0,
                         0,
                         JobqSettings::MAXIMUM_BATCH_COUNT);
    static constexpr uint64_t defaultResultSize = 1024 * 1024;
    commandLine.addNumberOption(fromOptionType(OptionType::RESULT_SIZE),
                                "BYTES",
                                "bytes of a render result, sent in chunks under credit",
                                defaultResultSize,
                                1,
                                JobqSettings::MAXIMUM_RESULT_SIZE);

    // security and the control endpoint
    commandLine
        .addTextOption(fromOptionType(OptionType::KEYS),
                       "DIR/NAME",
                       "key pair NAME of the directory DIR and DIR/broker.key, turns CURVE on",
                       "");
    static constexpr uint64_t maximumSeed = 0xFFFFFFFF;
    commandLine.addNumberOption(fromOptionType(OptionType::SEED),
                                "N",
                                "seed of the reconnect delays and the name, 0 for a random one",
                                0,
                                0,
                                maximumSeed);
    ProgramRunner::addControlOption(commandLine,
                                    Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                             JobqSettings::WORKER_CONTROL_PORT));
}

void addClientOptions(CommandLine::CommandLine &commandLine)
{
    // the command comes first, its arguments follow
    static constexpr size_t minimumArgumentCount = 2;
    static constexpr size_t maximumArgumentCount = 3;
    commandLine.setArguments("COMMAND ARGUMENT...", minimumArgumentCount, maximumArgumentCount);

    // brokers, the primary first
    const std::string brokerEndpoints
        = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, JobqSettings::BROKER_CLIENT_PORT)
          + ","
          + Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                     static_cast<uint16_t>(JobqSettings::BROKER_CLIENT_PORT
                                                           + JobqSettings::BACKUP_PORT_OFFSET));
    commandLine
        .addTextOption(fromOptionType(OptionType::BROKERS),
                       "LIST",
                       "client endpoints of the brokers, comma-separated, the failover order",
                       brokerEndpoints);
    commandLine.addTextOption(fromOptionType(OptionType::NAME),
                              "NAME",
                              "name of the client, the start of its routing name",
                              "client");

    // header of the submitted jobs
    static constexpr uint64_t maximumDeadline = 86400000;
    static constexpr uint64_t maximumTraceId = 0xFFFFFFFFFFFFFFFF;
    commandLine.addTextOption(fromOptionType(OptionType::PRIORITY),
                              "PRIORITY",
                              "priority of the submitted jobs",
                              "normal",
                              std::vector<std::string>({"low", "normal", "high"}));
    commandLine.addNumberOption(fromOptionType(OptionType::DEADLINE),
                                "MSEC",
                                "time from the submission to the deadline of a job, 0 for none",
                                0,
                                0,
                                maximumDeadline);
    commandLine
        .addNumberOption(fromOptionType(OptionType::TRACE),
                         "ID",
                         "trace id of the submitted jobs that the monitor can follow, 0 for none",
                         0,
                         0,
                         maximumTraceId);
    commandLine.addNumberOption(fromOptionType(OptionType::TIMEOUT),
                                "MSEC",
                                "wait for a job without a deadline before the client gives it up",
                                static_cast<uint64_t>(
                                    JobqSettings::DEFAULT_JOB_TIMEOUT_MSEC.count()),
                                1,
                                maximumDeadline);
    commandLine.addTextOption(fromOptionType(OptionType::OUTPUT),
                              "FILE",
                              "file that submit writes the result to, printed as text by default",
                              "");

    // security and the seed
    commandLine
        .addTextOption(fromOptionType(OptionType::KEYS),
                       "DIR/NAME",
                       "key pair NAME of the directory DIR and DIR/broker.key, turns CURVE on",
                       "");
    static constexpr uint64_t maximumSeed = 0xFFFFFFFF;
    commandLine.addNumberOption(
        fromOptionType(OptionType::SEED),
        "N",
        "seed of the job ids, the routing name and the retries, 0 for a random one",
        0,
        0,
        maximumSeed);

    // the commands
    commandLine.addNote("commands:");
    commandLine.addNote(
        "  submit SERVICE FILE           submit the content of FILE and print the result");
    commandLine.addNote(
        "  submit-batch SERVICE COUNT    submit the jobs 1 to COUNT, the payload is the number");
    commandLine.addNote("  discover SERVICE              ask whether the broker serves SERVICE");
    commandLine.addNote("  dead-letters SERVICE          list the dead letters of SERVICE");
}

void addMonitorOptions(CommandLine::CommandLine &commandLine)
{
    // what the monitor reads
    commandLine.addTextOption(fromOptionType(OptionType::STATISTICS),
                              "ENDPOINT",
                              "statistics endpoint of the broker",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                       JobqSettings::BROKER_STATISTICS_PORT));
    static constexpr uint64_t maximumTraceId = 0xFFFFFFFFFFFFFFFF;
    commandLine
        .addNumberOption(fromOptionType(OptionType::TRACE),
                         "ID",
                         "follow the jobs with this trace id instead of the statistics, 0 for none",
                         0,
                         0,
                         maximumTraceId);
    commandLine.addTextOption(fromOptionType(OptionType::TAP),
                              "ENDPOINT",
                              "print the messages of the capture PUB of a broker tap instead",
                              "");
    if (QueueProbeHandler::getQueueProbeAvailable()) {
        commandLine.addFlag(fromOptionType(OptionType::QUEUES),
                            "print the queue depth per worker of a broker with --queue-probe");
    }

    // when the monitor ends
    static constexpr uint64_t maximumCount = 1000000;
    static constexpr uint64_t maximumSeconds = 86400;
    commandLine
        .addNumberOption(fromOptionType(OptionType::COUNT),
                         "N",
                         "publications after which the monitor ends, 0 runs until it is stopped",
                         0,
                         0,
                         maximumCount);
    commandLine.addNumberOption(fromOptionType(OptionType::SECONDS),
                                "N",
                                "seconds after which the monitor ends, 0 runs until it is stopped",
                                0,
                                0,
                                maximumSeconds);

    // security
    commandLine
        .addTextOption(fromOptionType(OptionType::KEYS),
                       "DIR/NAME",
                       "key pair NAME of the directory DIR and DIR/broker.key, turns CURVE on",
                       "");
}

namespace {

/*
 * Get the text of a payload when it is printable, else its size.
 */
[[nodiscard]] std::string getPayloadText(const std::vector<uint8_t> &payload)
{
    // a text of printable characters is shown as it is, the first bytes of a long one
    static constexpr size_t maximumTextSize = 200;
    static constexpr uint8_t firstPrintable = 0x20;
    static constexpr uint8_t lastPrintable = 0x7E;
    const bool printable = std::all_of(payload.cbegin(), payload.cend(), [](const uint8_t byte) {
        return byte >= firstPrintable && byte <= lastPrintable;
    });
    if (!printable) {
        return "<" + std::to_string(payload.size()) + " bytes>";
    }
    const std::string text(payload.cbegin(), payload.cend());
    return text.size() > maximumTextSize ? text.substr(0, maximumTextSize) + "..." : text;
}

/*
 * Get the endpoint of an option, the default of the port table moves by the offset of a backup.
 */
[[nodiscard]] std::string getBrokerEndpoint(const CommandLine::CommandLine &commandLine,
                                            const OptionType optionType,
                                            const uint16_t defaultPort,
                                            const bool backup)
{
    // an endpoint on the command line is taken as it is
    const std::string_view optionName = fromOptionType(optionType);
    if (commandLine.getGiven(optionName)) {
        return commandLine.getText(optionName);
    }

    // a default of a backup moves up by the backup offset
    const uint16_t port = backup ? static_cast<uint16_t>(defaultPort
                                                         + JobqSettings::BACKUP_PORT_OFFSET)
                                 : defaultPort;
    return Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, port);
}

/*
 * Get the seed of a program, a seed of zero asks for a random one.
 */
[[nodiscard]] uint32_t getResolvedSeed(const uint64_t seed)
{
    // a given seed stays as it is
    if (seed != 0) {
        return static_cast<uint32_t>(seed);
    }

    // a random seed is four bytes of the system generator
    static constexpr size_t seedSize = 4;
    static constexpr uint32_t byteShift = 8;
    const std::vector<uint8_t> seedBytes = Crypto::getRandomBytes(seedSize);
    const uint32_t randomSeed = std::accumulate(seedBytes.cbegin(),
                                                seedBytes.cend(),
                                                static_cast<uint32_t>(0),
                                                [](const uint32_t value, const uint8_t seedByte) {
                                                    return (value << byteShift) | seedByte;
                                                });
    return randomSeed == 0 ? 1 : randomSeed;
}

/*
 * Get the percentile of sorted values, the value that this share of them does not exceed.
 */
[[nodiscard]] uint64_t getPercentile(const std::vector<uint64_t> &sortedValues,
                                     const uint32_t percent)
{
    // no value has no percentile
    if (sortedValues.empty()) {
        return 0;
    }

    // the rank of the percentile counted from one
    static constexpr uint64_t percentBase = 100;
    const uint64_t rank = (static_cast<uint64_t>(sortedValues.size()) * percent + percentBase - 1)
                          / percentBase;
    return sortedValues.at(static_cast<size_t>(std::max<uint64_t>(rank, 1) - 1));
}

/*
 * Get the lines of a table or the text when the table can not hold the cells.
 */
[[nodiscard]] std::vector<std::string> getTableLines(
    const std::vector<std::string> &headers, const std::vector<std::vector<std::string>> &rows)
{
    // every column but the first is a number and stands at the right edge
    TextTable::TextTable textTable;
    bool built = true;
    for (size_t index = 0; index < headers.size(); ++index) {
        built = textTable.addColumn(headers.at(index),
                                    index == 0 ? TextTable::AlignmentType::LEFT
                                               : TextTable::AlignmentType::RIGHT)
                && built;
    }
    std::for_each(rows.cbegin(),
                  rows.cend(),
                  [&textTable, &built](const std::vector<std::string> &cells) {
                      built = textTable.addRow(cells) && built;
                  });
    return built ? textTable.getLines() : std::vector<std::string>();
}

} // namespace

bool parseEndpointList(const std::string &text, std::vector<std::string> &endpoints)
{
    // a list of endpoints is not empty and has no empty entry
    endpoints.clear();
    if (text.empty()) {
        return false;
    }

    // split at the commas and check every entry
    size_t start = 0;
    while (start <= text.size()) {
        const size_t end = text.find(',', start);
        const std::string entry = text.substr(start,
                                              end == std::string::npos ? std::string::npos
                                                                       : end - start);
        if (!Endpoint::isTcpEndpoint(entry) && !Endpoint::isInprocEndpoint(entry)) {
            endpoints.clear();
            return false;
        }
        endpoints.push_back(entry);
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }

    // every entry was a TCP or an inproc endpoint
    return true;
}

bool loadClientKeys(const std::string &keyPath,
                    SocketOptions::SocketOptions &socketOptions,
                    std::string &errorText)
{
    // no keys leave the options as they are
    if (keyPath.empty()) {
        return true;
    }

    // the path is the directory and the name of the key pair
    const size_t separatorIndex = keyPath.find_last_of("/\\");
    if (separatorIndex == std::string::npos || separatorIndex + 1 >= keyPath.size()) {
        errorText = "the keys need the form DIR/NAME, not '" + keyPath + "'";
        return false;
    }
    const std::string directory = separatorIndex == 0 ? keyPath.substr(0, 1)
                                                      : keyPath.substr(0, separatorIndex);
    const std::string name = keyPath.substr(separatorIndex + 1);

    // the key pair and the public key of the broker must load
    const KeyStore::KeyStore keyStore(directory);
    CurveKeyPair::CurveKeyPair curveKeyPair;
    const CurveKeys::KeyStatusType pairStatusType = keyStore.loadKeyPair(name, curveKeyPair);
    if (pairStatusType != CurveKeys::KeyStatusType::VALID) {
        errorText = "the key pair " + name + " of " + directory + " can not be loaded: "
                    + std::string(CurveKeys::fromKeyStatusType(pairStatusType));
        return false;
    }
    std::string brokerPublicKey;
    const CurveKeys::KeyStatusType brokerStatusType
        = keyStore.loadPublicKey(std::string(JobqSettings::BROKER_KEY_NAME), brokerPublicKey);
    if (brokerStatusType != CurveKeys::KeyStatusType::VALID) {
        errorText = "the public key " + std::string(JobqSettings::BROKER_KEY_NAME) + " of "
                    + directory + " can not be loaded: "
                    + std::string(CurveKeys::fromKeyStatusType(brokerStatusType));
        return false;
    }

    // the socket is a CURVE client of the broker
    socketOptions.mechanismType = Definitions::MechanismType::CURVE;
    socketOptions.curveServer = false;
    socketOptions.curvePublicKey = curveKeyPair.publicKey;
    socketOptions.curveSecretKey = curveKeyPair.secretKey;
    socketOptions.curveServerKey = brokerPublicKey;
    return true;
}

JobqApplication::JobqApplication(Context::Context &context, const Clock::Clock &clock)
    : JobClientHandler::JobClientHandler()
    , SubscriberHandler::SubscriberHandler()
    , context(context)
    , clock(clock)
    , outputLines()
    , jobNumbers()
    , outputStream()
    , doneCount(0)
    , failedCount(0)
    , statisticsCount(0)
    , traceId(0)
    , queuesShown(false)
    , wrongCount(0)
    , printedFailureCount(0)
    , chunkedResultSize(0)
    , batchRunning(false)
    , outputPath()
    , batchService()
    , commandJobId(0)
    , commandResultText()
    , commandResultPayload()
    , submitTimes()
    , latencies()
{}

JobqApplication::~JobqApplication()
{
    // the output file closes with the stream
    if (this->outputStream.is_open()) {
        this->outputStream.close();
    }
}

int JobqApplication::runBroker(const CommandLine::CommandLine &commandLine)
{
    // a pair has one role, a peer or a state endpoint without a role is a mistake
    const bool primary = commandLine.getFlag(fromOptionType(OptionType::PRIMARY));
    const bool backup = commandLine.getFlag(fromOptionType(OptionType::BACKUP));
    if (primary && backup) {
        return commandLine.refuse("--primary and --backup exclude each other");
    }
    const bool paired = primary || backup;
    if (!paired
        && (commandLine.getGiven(fromOptionType(OptionType::PEER))
            || commandLine.getGiven(fromOptionType(OptionType::STATE)))) {
        return commandLine.refuse("--peer and --state need --primary or --backup");
    }

    // a tap has no CURVE, so it excludes the keys
    const std::string keyDirectory = commandLine.getText(fromOptionType(OptionType::KEYS));
    const std::string tapEndpoint = commandLine.getText(fromOptionType(OptionType::TAP));
    if (!tapEndpoint.empty() && !keyDirectory.empty()) {
        return commandLine.refuse("--tap and --keys exclude each other, the tap has no CURVE");
    }

    // the endpoints of a backup move by the offset unless they are given
    Broker::BrokerConfiguration brokerConfiguration;
    brokerConfiguration.clientEndpoint = getBrokerEndpoint(commandLine,
                                                           OptionType::CLIENTS,
                                                           JobqSettings::BROKER_CLIENT_PORT,
                                                           backup);
    brokerConfiguration.workerEndpoint = getBrokerEndpoint(commandLine,
                                                           OptionType::WORKERS,
                                                           JobqSettings::BROKER_WORKER_PORT,
                                                           backup);
    brokerConfiguration.statisticsEndpoint = getBrokerEndpoint(commandLine,
                                                               OptionType::STATISTICS,
                                                               JobqSettings::BROKER_STATISTICS_PORT,
                                                               backup);
    std::string controlEndpoint = commandLine.getText(CommonSettings::CONTROL_OPTION);
    if (backup && !commandLine.getGiven(CommonSettings::CONTROL_OPTION)) {
        controlEndpoint = Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                   static_cast<uint16_t>(
                                                       JobqSettings::BROKER_CONTROL_PORT
                                                       + JobqSettings::BACKUP_PORT_OFFSET));
    }
    if (paired) {
        brokerConfiguration.stateEndpoint = getBrokerEndpoint(commandLine,
                                                              OptionType::STATE,
                                                              JobqSettings::BROKER_PEER_STATE_PORT,
                                                              backup);

        // the state of the other broker is on the other port of the pair
        brokerConfiguration.peerEndpoint = commandLine.getText(fromOptionType(OptionType::PEER));
        if (brokerConfiguration.peerEndpoint.empty()) {
            brokerConfiguration.peerEndpoint = getBrokerEndpoint(commandLine,
                                                                 OptionType::PEER,
                                                                 JobqSettings::BROKER_PEER_STATE_PORT,
                                                                 primary);
        }
    }

    // every endpoint must be a TCP or an inproc endpoint
    const std::vector<std::string> endpointTexts = {brokerConfiguration.clientEndpoint,
                                                    brokerConfiguration.workerEndpoint,
                                                    brokerConfiguration.statisticsEndpoint,
                                                    brokerConfiguration.stateEndpoint,
                                                    brokerConfiguration.peerEndpoint,
                                                    tapEndpoint};
    const bool endpointsValid = std::all_of(endpointTexts.cbegin(),
                                            endpointTexts.cend(),
                                            [](const std::string &endpoint) {
                                                return endpoint.empty()
                                                       || Endpoint::isTcpEndpoint(endpoint)
                                                       || Endpoint::isInprocEndpoint(endpoint);
                                            });
    if (!endpointsValid) {
        return commandLine.refuse("every endpoint must be a tcp or an inproc endpoint");
    }

    // the other settings of the broker
    brokerConfiguration.brokerName = commandLine.getText(fromOptionType(OptionType::NAME));
    if (!commandLine.getGiven(fromOptionType(OptionType::NAME)) && paired) {
        brokerConfiguration.brokerName = primary ? "primary" : "backup";
    }
    brokerConfiguration.pairRoleType = primary  ? BrokerPair::PairRoleType::PRIMARY
                                       : backup ? BrokerPair::PairRoleType::BACKUP
                                                : BrokerPair::PairRoleType::SINGLE;
    brokerConfiguration.journalPath = commandLine.getText(fromOptionType(OptionType::JOURNAL));
    brokerConfiguration.flushEveryRecord = commandLine.getText(fromOptionType(OptionType::FLUSH))
                                           == "record";
    brokerConfiguration.selectionStrategyType = WorkerSelector::toSelectionStrategyType(
        commandLine.getText(fromOptionType(OptionType::STRATEGY)));
    brokerConfiguration.keyDirectory = keyDirectory;
    brokerConfiguration.seed = static_cast<uint32_t>(
        commandLine.getNumber(fromOptionType(OptionType::SEED)));
    if (brokerConfiguration.selectionStrategyType
        == WorkerSelector::SelectionStrategyType::UNKNOWN) {
        return commandLine.refuse("the strategy is unknown");
    }

    // the control endpoint of the program, stop signals and STOP end the run
    ProgramRunner::ProgramRunner programRunner(this->context, this->clock, "netcom_jobq_broker");
    if (!programRunner.start(controlEndpoint)) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // a steerable proxy with a capture PUB sits in front of the client endpoint
    Proxy::ProxyConfiguration proxyConfiguration;
    proxyConfiguration.frontendSocketType = Definitions::SocketType::ROUTER;
    proxyConfiguration.frontendEndpoint = brokerConfiguration.clientEndpoint;
    proxyConfiguration.backendSocketType = Definitions::SocketType::DEALER;
    proxyConfiguration.backendEndpoint = Endpoint::getInprocEndpoint(
        "jobq-tap-" + brokerConfiguration.brokerName);
    proxyConfiguration.captureEndpoint = tapEndpoint;
    Proxy::Proxy tapProxy(this->context, this->clock, "jobq tap", proxyConfiguration);
    if (!tapEndpoint.empty()) {
        if (!tapProxy.start()) {
            Utils::logWarning("The tap proxy can not be started");
            return CommonSettings::FAILED_EXIT_CODE;
        }
        brokerConfiguration.tapEndpoint = tapProxy.getBackendEndpoint();
    }

    // the probe outlives the broker, whose end lets go of it
    const std::unique_ptr<QueueProbeHandler::QueueProbeHandler> queueProbe
        = QueueProbeHandler::getQueueProbeAvailable()
                  && commandLine.getFlag(fromOptionType(OptionType::QUEUE_PROBE))
              ? QueueProbeHandler::createQueueProbe(this->context,
                                                    "jobq-queue-probe-"
                                                        + brokerConfiguration.brokerName)
              : nullptr;

    // open the broker, it loads the policy and replays the journal
    Broker::Broker broker(this->context, this->clock, brokerConfiguration);
    broker.setQueueProbeHandler(queueProbe.get());
    Reactor::Reactor reactor(broker, this->clock);
    if (!broker.open(reactor)) {
        // warn the user
        const std::string warningMessage = "The broker " + brokerConfiguration.brokerName
                                           + " can not be opened";
        Utils::logWarning(warningMessage);

        // do not proceed further
        tapProxy.stop();
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the lines that scripts parse
    this->addStartedLine("Broker",
                         tapEndpoint.empty() ? broker.getClientEndpoint()
                                             : tapProxy.getFrontendEndpoint());
    this->addStartedLine("BrokerWorkers", broker.getWorkerEndpoint());
    if (!broker.getStatisticsEndpoint().empty()) {
        this->addStartedLine("BrokerStatistics", broker.getStatisticsEndpoint());
    }
    if (!broker.getStateEndpoint().empty()) {
        this->addStartedLine("BrokerPair", broker.getStateEndpoint());
    }
    if (!tapEndpoint.empty()) {
        this->addStartedLine("BrokerTap", tapEndpoint);
    }

    // serve until Ctrl-C, SIGTERM, a STOP request or a fatal pair
    static constexpr std::chrono::milliseconds statisticsPeriod = std::chrono::milliseconds(20);
    std::chrono::milliseconds lastStatisticsTime = std::chrono::milliseconds::zero();
    while (programRunner.getRunning() && !broker.getFatal()) {
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = reactor.runOnce(
            JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC);
        [[maybe_unused]] const bool serving = programRunner.serve(std::chrono::milliseconds::zero());
        const std::chrono::milliseconds currentTime = this->clock.getTime();
        if (currentTime - lastStatisticsTime >= statisticsPeriod) {
            lastStatisticsTime = currentTime;
            const std::vector<ControlMessages::ControlStatistic> controlStatistics
                = broker.getControlStatistics();
            std::for_each(controlStatistics.cbegin(),
                          controlStatistics.cend(),
                          [&programRunner](
                              const ControlMessages::ControlStatistic &controlStatistic) {
                              programRunner.setStatistic(controlStatistic.name,
                                                         controlStatistic.value);
                          });
        }
    }

    // a fatal pair stops at once, a stop drains: refuse new jobs and finish the running ones
    const bool fatal = broker.getFatal();
    if (!fatal) {
        this->addOutputLine("Draining the broker " + brokerConfiguration.brokerName);
        broker.startDrain();

        // the broker drains up to its drain timeout, the program waits one request timeout more
        const std::chrono::milliseconds drainDeadline = this->clock.getTime()
                                                        + JobqSettings::DRAIN_TIMEOUT_MSEC
                                                        + Settings::REQUEST_TIMEOUT_MSEC;
        while (!broker.getDrained() && !broker.getFatal() && this->clock.getTime() < drainDeadline) {
            [[maybe_unused]] const Poller::PollStatusType pollStatusType = reactor.runOnce(
                JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC);
            [[maybe_unused]] const bool serving = programRunner.serve(
                std::chrono::milliseconds::zero());
        }
    }
    const bool failed = fatal || broker.getFatal();
    const bool drained = broker.getDrained();
    broker.close();
    tapProxy.stop();
    programRunner.close();

    // a fatal event ends the broker with a failure
    if (failed) {
        // warn the user
        const std::string warningMessage
            = "The broker " + brokerConfiguration.brokerName
              + " stopped because of a fatal event of its pair or its journal";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // a drain that never flushed its journal ends with a failure, the restart replays the journal
    if (!drained) {
        // warn the user
        const std::string warningMessage = "The broker " + brokerConfiguration.brokerName
                                           + " stopped before its drain ended";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // broker drained and stopped successfully
    this->addOutputLine("The broker " + brokerConfiguration.brokerName + " is drained and stopped");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int JobqApplication::runWorker(const CommandLine::CommandLine &commandLine)
{
    // the service and the endpoints of the brokers
    Worker::WorkerConfiguration workerConfiguration;
    workerConfiguration.serviceType = Worker::toServiceType(
        commandLine.getText(fromOptionType(OptionType::SERVICE)));
    if (workerConfiguration.serviceType == Worker::ServiceType::UNKNOWN) {
        return commandLine.refuse("the service is unknown");
    }
    if (!parseEndpointList(commandLine.getText(fromOptionType(OptionType::BROKERS)),
                           workerConfiguration.brokerEndpoints)) {
        return commandLine.refuse(
            "--brokers needs a comma-separated list of tcp or inproc endpoints");
    }

    // the keys of the worker and the public key of the broker
    std::string errorText;
    if (!loadClientKeys(commandLine.getText(fromOptionType(OptionType::KEYS)),
                        workerConfiguration.socketOptions,
                        errorText)) {
        return commandLine.refuse(errorText);
    }

    // the name and the seed, a seed of zero is a random one that the name shows
    const uint32_t seed = getResolvedSeed(commandLine.getNumber(fromOptionType(OptionType::SEED)));
    workerConfiguration.seed = seed;
    workerConfiguration.workerName = commandLine.getText(fromOptionType(OptionType::NAME));
    if (workerConfiguration.workerName.empty()) {
        workerConfiguration.workerName = "worker-" + Utils::getHexText(seed, 8);
    }
    if (workerConfiguration.workerName.size() > JobqSettings::MAXIMUM_PEER_NAME_SIZE) {
        return commandLine.refuse("the name has more than "
                                  + std::to_string(JobqSettings::MAXIMUM_PEER_NAME_SIZE) + " bytes");
    }

    // the work of the services
    workerConfiguration.credit = static_cast<uint32_t>(
        commandLine.getNumber(fromOptionType(OptionType::CAPACITY)));
    workerConfiguration.burnPeriod = std::chrono::milliseconds(
        static_cast<int64_t>(commandLine.getNumber(fromOptionType(OptionType::MS))));
    workerConfiguration.resultSize = commandLine.getNumber(fromOptionType(OptionType::RESULT_SIZE));
    const uint64_t crashNumber = commandLine.getNumber(fromOptionType(OptionType::CRASH_ON));
    if (crashNumber != 0) {
        workerConfiguration.crashPayload = std::to_string(crashNumber);
    }

    // the control endpoint of the program, stop signals and STOP end the run
    ProgramRunner::ProgramRunner programRunner(this->context, this->clock, "netcom_jobq_worker");
    if (!programRunner.start(commandLine.getText(CommonSettings::CONTROL_OPTION))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // open the worker, it registers at its first broker
    Worker::Worker worker(this->context, this->clock, workerConfiguration);
    Reactor::Reactor reactor(worker, this->clock);
    if (!worker.open(reactor)) {
        // warn the user
        const std::string warningMessage = "The worker " + workerConfiguration.workerName
                                           + " can not be opened";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return CommonSettings::FAILED_EXIT_CODE;
    }
    this->addStartedLine("Worker", worker.getEndpoint());

    // serve until a stop, a crash payload or exhausted reconnects
    static constexpr int crashExitCode = 70;
    while (programRunner.getRunning() && !worker.getExhausted()) {
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = reactor.runOnce(
            JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC);
        [[maybe_unused]] const bool serving = programRunner.serve(std::chrono::milliseconds::zero());
        programRunner.setStatistic("finished", worker.getFinishedCount());
        programRunner.setStatistic("running", worker.getRunningCount());
        programRunner.setStatistic("reconnects", worker.getReconnectCount());

        // a crash payload ends the process at once, nothing is closed or flushed, like a kill -9
        if (worker.getCrashRequested()) {
            this->addOutputLine("The worker " + workerConfiguration.workerName
                                + " got the crash payload and exits at once");
            std::_Exit(crashExitCode);
        }
    }

    // reconnects that ran out end the program with the report of the attempts
    if (worker.getExhausted()) {
        // warn the user
        const std::string warningMessage = "The worker " + workerConfiguration.workerName
                                           + " gave up: "
                                           + RetryReport::getRetryReportText(
                                               worker.getRetryReport());
        Utils::logWarning(warningMessage);

        // do not proceed further
        worker.close();
        programRunner.close();
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // a stop drains: finish the running jobs, then say goodbye to the broker
    this->addOutputLine("Draining the worker " + workerConfiguration.workerName);
    worker.startDrain();

    // the worker drains up to its drain timeout, the program waits one request timeout more
    const std::chrono::milliseconds drainDeadline = this->clock.getTime()
                                                    + JobqSettings::DRAIN_TIMEOUT_MSEC
                                                    + Settings::REQUEST_TIMEOUT_MSEC;
    while (!worker.getDrained() && !worker.getExhausted() && this->clock.getTime() < drainDeadline) {
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = reactor.runOnce(
            JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC);
        [[maybe_unused]] const bool serving = programRunner.serve(std::chrono::milliseconds::zero());
    }
    const bool drained = worker.getDrained();
    worker.close();
    programRunner.close();

    // a drain that ran out of time or reconnects leaves its jobs to the broker to run again
    if (!drained) {
        // warn the user
        const std::string warningMessage = "The worker " + workerConfiguration.workerName
                                           + " stopped before its drain ended";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // worker drained and stopped successfully
    this->addOutputLine("The worker " + workerConfiguration.workerName + " is drained and stopped");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int JobqApplication::runClient(const CommandLine::CommandLine &commandLine)
{
    // the command and its arguments
    const std::vector<std::string> &arguments = commandLine.getArguments();
    const ClientCommandType clientCommandType = toClientCommandType(arguments.at(0));
    if (clientCommandType == ClientCommandType::UNKNOWN) {
        return commandLine.refuse("the command " + arguments.at(0)
                                  + " is unknown, use submit, submit-batch, discover or "
                                    "dead-letters");
    }
    const bool twoArguments = clientCommandType == ClientCommandType::DISCOVER
                              || clientCommandType == ClientCommandType::DEAD_LETTERS;
    if (arguments.size() != (twoArguments ? 2 : 3)) {
        return commandLine.refuse(
            "the command " + arguments.at(0) + " needs "
            + (twoArguments ? "a service" : "a service and a file or a count"));
    }
    const std::string &service = arguments.at(1);
    if (service.empty() || service.size() > JobqSettings::MAXIMUM_SERVICE_NAME_SIZE
        || JobqDefinitions::isInternalService(service)) {
        return commandLine.refuse("the service needs 1 to "
                                  + std::to_string(JobqSettings::MAXIMUM_SERVICE_NAME_SIZE)
                                  + " bytes and no mmi prefix");
    }

    // the argument of the command: the content of a file or the count of a batch
    std::vector<uint8_t> payload;
    uint64_t batchCount = 0;
    if (clientCommandType == ClientCommandType::SUBMIT) {
        std::ifstream inputStream(arguments.at(2), std::ios::binary);
        if (!inputStream.is_open()) {
            return commandLine.refuse("the file " + arguments.at(2) + " can not be read");
        }
        payload.assign(std::istreambuf_iterator<char>(inputStream),
                       std::istreambuf_iterator<char>());
        if (payload.size() > JobqSettings::MaximumPayloadSize) {
            return commandLine.refuse("the payload of " + std::to_string(payload.size())
                                      + " bytes is above the maximum of "
                                      + std::to_string(JobqSettings::MaximumPayloadSize));
        }
    } else if (clientCommandType == ClientCommandType::SUBMIT_BATCH) {
        if (!Utils::parseUint64(arguments.at(2), batchCount) || batchCount < 1
            || batchCount > JobqSettings::MAXIMUM_BATCH_COUNT) {
            return commandLine.refuse("the count must be a number from 1 to "
                                      + std::to_string(JobqSettings::MAXIMUM_BATCH_COUNT));
        }
    }

    // the job client: brokers, keys and the seed
    JobClient::JobClientConfiguration jobClientConfiguration;
    jobClientConfiguration.clientName = commandLine.getText(fromOptionType(OptionType::NAME));
    jobClientConfiguration.jobTimeout = std::chrono::milliseconds(
        static_cast<int64_t>(commandLine.getNumber(fromOptionType(OptionType::TIMEOUT))));
    jobClientConfiguration.seed = static_cast<uint32_t>(
        commandLine.getNumber(fromOptionType(OptionType::SEED)));
    if (!parseEndpointList(commandLine.getText(fromOptionType(OptionType::BROKERS)),
                           jobClientConfiguration.brokerEndpoints)) {
        return commandLine.refuse(
            "--brokers needs a comma-separated list of tcp or inproc endpoints");
    }
    std::string errorText;
    if (!loadClientKeys(commandLine.getText(fromOptionType(OptionType::KEYS)),
                        jobClientConfiguration.socketOptions,
                        errorText)) {
        return commandLine.refuse(errorText);
    }

    // the header of the jobs
    JobqMessages::JobHeader jobHeader;
    jobHeader.service = service;
    const std::string priorityText = commandLine.getText(fromOptionType(OptionType::PRIORITY));
    jobHeader.priorityType = priorityText == "low"    ? JobqDefinitions::PriorityType::LOW
                             : priorityText == "high" ? JobqDefinitions::PriorityType::HIGH
                                                      : JobqDefinitions::PriorityType::NORMAL;
    jobHeader.traceId = commandLine.getNumber(fromOptionType(OptionType::TRACE));
    const std::chrono::milliseconds deadline = std::chrono::milliseconds(
        static_cast<int64_t>(commandLine.getNumber(fromOptionType(OptionType::DEADLINE))));
    if (deadline != std::chrono::milliseconds::zero()) {
        jobHeader.deadline = this->clock.getWallTime() + deadline;
    }

    // the result goes to a file when asked, the file is written chunk by chunk
    this->outputPath = commandLine.getText(fromOptionType(OptionType::OUTPUT));
    if (!this->outputPath.empty()) {
        this->outputStream.open(this->outputPath, std::ios::binary | std::ios::trunc);
        if (!this->outputStream.is_open()) {
            return commandLine.refuse("the output file " + this->outputPath + " can not be written");
        }
    }

    // open the client, it connects to its first broker
    this->doneCount = 0;
    this->failedCount = 0;
    this->wrongCount = 0;
    this->commandJobId = 0;
    this->batchRunning = false;
    JobClient::JobClient jobClient(this->context, this->clock, *this, jobClientConfiguration);
    Reactor::Reactor reactor(jobClient, this->clock);
    if (!jobClient.open(reactor)) {
        Utils::logWarning("The job client can not be opened");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // run the command
    const std::chrono::milliseconds startTime = this->clock.getTime();
    bool submitted = true;
    uint64_t submittedCount = 0;
    if (clientCommandType == ClientCommandType::SUBMIT_BATCH) {
        this->batchService = service;
        this->batchRunning = true;
        submitted = this->runBatch(jobClient, reactor, service, batchCount, jobHeader);
        submittedCount = batchCount;
    } else {
        // one job: the mmi requests answer from the broker itself
        uint64_t jobId = 0;
        JobqDefinitions::JobqStatusType jobqStatusType = JobqDefinitions::JobqStatusType::DONE;
        if (clientCommandType == ClientCommandType::SUBMIT) {
            jobqStatusType = jobClient.submitJob(jobHeader, payload, jobId);
        } else if (clientCommandType == ClientCommandType::DISCOVER) {
            jobqStatusType = jobClient.discoverService(service, jobId);
            this->commandJobId = jobId;
        } else {
            jobqStatusType = jobClient.listDeadLetters(service, jobId);
            this->commandJobId = jobId;
        }
        submittedCount = 1;
        if (jobqStatusType != JobqDefinitions::JobqStatusType::DONE) {
            this->addOutputLine(
                "the job was refused: "
                + std::string(JobqDefinitions::getJobqStatusTypeText(jobqStatusType)));
            ++this->failedCount;
            submitted = false;
        } else {
            this->submitTimes[jobId] = this->clock.getTime();
        }

        // wait until the job ended, the job client gives up at its timeout
        while (submitted && jobClient.getUnfinishedCount() > 0 && Utils::getRunning()) {
            [[maybe_unused]] const Poller::PollStatusType pollStatusType = reactor.runOnce(
                JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC);
        }
    }
    const std::chrono::milliseconds elapsedTime = this->clock.getTime() - startTime;

    // jobs that are still open after a stop count as failed
    const size_t openCount = jobClient.getUnfinishedCount();
    this->failedCount += openCount;

    // the summary of a batch is the line that scripts parse
    if (clientCommandType == ClientCommandType::SUBMIT_BATCH) {
        this->addSummaryLine(jobClient, submittedCount, elapsedTime);
    }

    // the output file must hold the bytes that arrived
    const bool written = this->outputPath.empty()
                         || (this->outputStream.is_open() && !this->outputStream.fail());
    if (!written) {
        this->addOutputLine("the output file " + this->outputPath + " could not be written");
    }
    jobClient.close();
    this->outputStream.close();

    // the answers of the broker itself
    bool answerFound = true;
    if (clientCommandType == ClientCommandType::DISCOVER && this->doneCount == 1) {
        answerFound = this->commandResultText == JobqDefinitions::SERVICE_FOUND_REPLY;
        this->addOutputLine("service " + service + ": " + (answerFound ? "served" : "not served")
                            + " (" + this->commandResultText + ")");
    } else if (clientCommandType == ClientCommandType::DEAD_LETTERS && this->doneCount == 1) {
        this->addDeadLetterLines(this->commandResultPayload);
    }

    // everything done and nothing wrong is a success
    const bool succeeded = submitted && written && this->failedCount == 0 && this->wrongCount == 0
                           && this->doneCount == submittedCount && answerFound;
    return succeeded ? CommonSettings::SUCCEEDED_EXIT_CODE : CommonSettings::FAILED_EXIT_CODE;
}

bool JobqApplication::runBatch(JobClient::JobClient &jobClient,
                               Reactor::Reactor &reactor,
                               const std::string &service,
                               const uint64_t jobCount,
                               const JobqMessages::JobHeader &jobHeader)
{
    // submit the jobs 1 to the count, the payload is the number as decimal text
    this->jobNumbers.clear();
    this->submitTimes.clear();
    this->latencies.clear();
    bool refused = false;
    uint64_t number = 1;
    while (number <= jobCount && !refused && Utils::getRunning()) {
        // a full client waits until a job ends and makes room
        if (jobClient.getUnfinishedCount() >= JobqSettings::MAXIMUM_CLIENT_QUEUED_JOB_COUNT) {
            [[maybe_unused]] const Poller::PollStatusType pollStatusType = reactor.runOnce(
                JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC);
            continue;
        }

        // submit the next job
        const std::string numberText = std::to_string(number);
        const std::vector<uint8_t> payload(numberText.cbegin(), numberText.cend());
        uint64_t jobId = 0;
        const JobqDefinitions::JobqStatusType jobqStatusType = jobClient.submitJob(jobHeader,
                                                                                   payload,
                                                                                   jobId);

        // a client that became full meanwhile waits as well
        if (jobqStatusType == JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED) {
            [[maybe_unused]] const Poller::PollStatusType pollStatusType = reactor.runOnce(
                JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC);
            continue;
        }

        // any other refusal ends the batch, the rest of the jobs never started
        if (jobqStatusType != JobqDefinitions::JobqStatusType::DONE) {
            std::string refusalText = "job " + numberText;
            refusalText += " of the service " + service;
            refusalText += " was refused: ";
            refusalText += JobqDefinitions::getJobqStatusTypeText(jobqStatusType);
            this->addOutputLine(refusalText);
            this->failedCount += jobCount - number + 1;
            refused = true;
            continue;
        }
        this->jobNumbers[jobId] = number;
        this->submitTimes[jobId] = this->clock.getTime();
        ++number;

        // take the answers that arrived, without waiting
        static constexpr uint64_t receiveInterval = 32;
        if (number % receiveInterval == 0) {
            [[maybe_unused]] const Poller::PollStatusType pollStatusType = reactor.runOnce(
                std::chrono::milliseconds::zero());
        }
    }

    // wait until every submitted job ended, the job client gives up at its timeout
    while (jobClient.getUnfinishedCount() > 0 && Utils::getRunning()) {
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = reactor.runOnce(
            JobqSettings::JOURNAL_FLUSH_PERIOD_MSEC);
    }
    return !refused;
}

void JobqApplication::addSummaryLine(const JobClient::JobClient &jobClient,
                                     const uint64_t submittedCount,
                                     const std::chrono::milliseconds elapsedTime)
{
    // the latencies of the done jobs in milliseconds
    std::vector<uint64_t> sortedLatencies = this->latencies;
    std::sort(sortedLatencies.begin(), sortedLatencies.end());
    static constexpr uint32_t medianPercent = 50;
    static constexpr uint32_t tailPercent = 99;
    const uint64_t maximumLatency = sortedLatencies.empty() ? 0 : sortedLatencies.back();

    // one line of key=value pairs in a fixed order
    this->addOutputLine(
        "summary submitted=" + std::to_string(submittedCount) + " done="
        + std::to_string(this->doneCount) + " failed=" + std::to_string(this->failedCount)
        + " duplicates=" + std::to_string(jobClient.getDuplicateCount())
        + " resubmitted=" + std::to_string(jobClient.getResubmittedCount())
        + " failovers=" + std::to_string(jobClient.getFailoverCount()) + " wrong="
        + std::to_string(this->wrongCount) + " elapsed_ms=" + std::to_string(elapsedTime.count())
        + " p50_ms=" + std::to_string(getPercentile(sortedLatencies, medianPercent))
        + " p99_ms=" + std::to_string(getPercentile(sortedLatencies, tailPercent))
        + " max_ms=" + std::to_string(maximumLatency));
}

int JobqApplication::runMonitor(const CommandLine::CommandLine &commandLine)
{
    // the monitor follows the statistics, one trace or the captures of a tap
    this->traceId = commandLine.getNumber(fromOptionType(OptionType::TRACE));
    this->queuesShown = QueueProbeHandler::getQueueProbeAvailable()
                        && commandLine.getFlag(fromOptionType(OptionType::QUEUES));
    this->statisticsCount = 0;
    const std::string tapEndpoint = commandLine.getText(fromOptionType(OptionType::TAP));
    const std::string keyPath = commandLine.getText(fromOptionType(OptionType::KEYS));
    const uint64_t maximumCount = commandLine.getNumber(fromOptionType(OptionType::COUNT));
    const std::chrono::milliseconds maximumTime = std::chrono::seconds(
        static_cast<int64_t>(commandLine.getNumber(fromOptionType(OptionType::SECONDS))));
    if (!tapEndpoint.empty() && (this->traceId != 0 || !keyPath.empty())) {
        return commandLine.refuse("--tap excludes --trace and --keys, the tap has no CURVE");
    }
    if (!tapEndpoint.empty()) {
        if (!Endpoint::isTcpEndpoint(tapEndpoint) && !Endpoint::isInprocEndpoint(tapEndpoint)) {
            return commandLine.refuse("--tap needs a tcp or an inproc endpoint");
        }
        return this->runTapMonitor(tapEndpoint, maximumCount, maximumTime);
    }
    const std::string statisticsEndpoint = commandLine.getText(
        fromOptionType(OptionType::STATISTICS));
    if (!Endpoint::isTcpEndpoint(statisticsEndpoint)
        && !Endpoint::isInprocEndpoint(statisticsEndpoint)) {
        return commandLine.refuse("--statistics needs a tcp or an inproc endpoint");
    }
    SocketOptions::SocketOptions socketOptions;
    std::string errorText;
    if (!loadClientKeys(keyPath, socketOptions, errorText)) {
        return commandLine.refuse(errorText);
    }

    // subscribe to the statistics, or to the trace events
    Subscriber::Subscriber subscriber(this->context, *this, "jobq monitor", false);
    if (subscriber.open(statisticsEndpoint, socketOptions)
        != Definitions::SocketStatusType::CONNECTED) {
        // warn the user
        const std::string warningMessage = "The statistics endpoint " + statisticsEndpoint
                                           + " can not be connected";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return CommonSettings::FAILED_EXIT_CODE;
    }
    const std::string topic = std::string(this->traceId != 0 ? JobqDefinitions::TRACE_TOPIC
                                                             : JobqDefinitions::STATISTICS_TOPIC);
    if (subscriber.subscribe(topic) != Definitions::SocketStatusType::OPENED) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // read until the count, the time or a stop
    Poller::Poller poller;
    const size_t subscriberIndex = poller.add(subscriber.getSocket(),
                                              Poller::PollEventType::READABLE);
    const std::chrono::milliseconds startTime = this->clock.getTime();
    while (Utils::getRunning() && (maximumCount == 0 || this->statisticsCount < maximumCount)
           && (maximumTime == std::chrono::milliseconds::zero()
               || this->clock.getTime() - startTime < maximumTime)) {
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(
            Settings::POLL_PERIOD_MSEC);
        std::vector<zmq::message_t> frames;
        while (poller.getReadable(subscriberIndex)
               && subscriber.getSocket().receive(frames, true)
                      == Definitions::SocketStatusType::RECEIVED) {
            [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                = subscriber.onReceivedMessage(frames);
        }
    }
    subscriber.close();

    // a monitor that heard nothing in its time found no broker
    const bool heard = this->statisticsCount > 0;
    if (!heard) {
        this->addOutputLine("no publication arrived from " + statisticsEndpoint);
    }
    return heard ? CommonSettings::SUCCEEDED_EXIT_CODE : CommonSettings::FAILED_EXIT_CODE;
}

int JobqApplication::runTapMonitor(const std::string &endpoint,
                                   const uint64_t maximumCount,
                                   const std::chrono::milliseconds maximumTime)
{
    // the capture PUB of the proxy sends the frames of every message that passes
    Socket::Socket captureSocket(this->context, Definitions::SocketType::SUB, "jobq tap monitor");
    if (captureSocket.open() != Definitions::SocketStatusType::OPENED
        || captureSocket.connect(endpoint) != Definitions::SocketStatusType::CONNECTED
        || captureSocket.subscribe("") != Definitions::SocketStatusType::OPENED) {
        // warn the user
        const std::string warningMessage = "The tap endpoint " + endpoint + " can not be connected";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // print every captured message: the routing frames, the message type and the request id
    Poller::Poller poller;
    const size_t captureIndex = poller.add(captureSocket, Poller::PollEventType::READABLE);
    const std::chrono::milliseconds startTime = this->clock.getTime();
    while (Utils::getRunning() && (maximumCount == 0 || this->statisticsCount < maximumCount)
           && (maximumTime == std::chrono::milliseconds::zero()
               || this->clock.getTime() - startTime < maximumTime)) {
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(
            Settings::POLL_PERIOD_MSEC);
        std::vector<zmq::message_t> frames;
        while (poller.getReadable(captureIndex)
               && captureSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            ++this->statisticsCount;
            std::string line = "captured " + std::to_string(frames.size()) + " frames";
            Envelope::Envelope envelope;
            if (frames.size() >= 2) {
                const zmq::message_t &routingFrame = frames.at(0);
                line += " from "
                        + Utils::getHexText(routingFrame.data<uint8_t>(), routingFrame.size());
                const zmq::message_t &envelopeFrame = frames.back();
                if (Envelope::readEnvelope(envelopeFrame.data<uint8_t>(),
                                           envelopeFrame.size(),
                                           envelope)
                    == Definitions::MessageStatusType::DECODED) {
                    line += ": "
                            + std::string(JobqDefinitions::getMessageTypeText(
                                JobqDefinitions::toMessageType(envelope.getMessageType())))
                            + " request " + std::to_string(envelope.getRequestId()) + ", "
                            + std::to_string(envelope.getBody().size()) + " body bytes";
                }
            }
            this->addOutputLine(line);
            if (maximumCount != 0 && this->statisticsCount >= maximumCount) {
                break;
            }
        }
    }
    captureSocket.close();

    // a monitor that captured nothing found no traffic
    return this->statisticsCount > 0 ? CommonSettings::SUCCEEDED_EXIT_CODE
                                     : CommonSettings::FAILED_EXIT_CODE;
}

void JobqApplication::onAcceptedJob(const uint64_t jobId, const uint64_t queuedCount)
{
    // a single job tells where it stands, the jobs of a batch are too many to tell
    if (this->batchRunning || jobId == this->commandJobId) {
        return;
    }
    this->addOutputLine("job " + std::to_string(jobId) + " accepted, " + std::to_string(queuedCount)
                        + " queued");
}

void JobqApplication::onReceivedChunk(const uint64_t jobId,
                                      const uint32_t attempt,
                                      const uint64_t chunkIndex,
                                      const uint8_t *data,
                                      const size_t size)
{
    // chunk 0 starts the result again, so an earlier attempt leaves no bytes in the file
    if (chunkIndex == 0) {
        this->chunkedResultSize = 0;
        if (!this->outputPath.empty()) {
            this->outputStream.close();
            this->outputStream.clear();
            this->outputStream.open(this->outputPath, std::ios::binary | std::ios::trunc);
        }

        // notify the user
        const std::string debugMessage = "The result of job " + std::to_string(jobId)
                                         + " starts with attempt " + std::to_string(attempt);
        Utils::logDebug(debugMessage);
    }

    // the chunk goes to the file, or is only counted
    this->chunkedResultSize += size;
    if (this->outputStream.is_open()) {
        this->outputStream.write(reinterpret_cast<const char *>(data),
                                 static_cast<std::streamsize>(size));
    }
}

void JobqApplication::onReceivedResult(const uint64_t jobId,
                                       const JobqMessages::ResultMessage &resultMessage)
{
    // a job of a batch ends once, a second end of the same job is a wrong answer
    if (this->batchRunning && this->jobNumbers.count(jobId) == 0) {
        ++this->wrongCount;
        this->addOutputLine("job id " + std::to_string(jobId) + " ended a second time");
        return;
    }

    // the latency of the job from its submission
    const std::map<uint64_t, std::chrono::milliseconds>::iterator submitIterator = this->submitTimes
                                                                                       .find(jobId);
    if (submitIterator != this->submitTimes.end()) {
        this->latencies.push_back(static_cast<uint64_t>(
            std::max<int64_t>((this->clock.getTime() - submitIterator->second).count(), 0)));
        this->submitTimes.erase(submitIterator);
    }

    // a result with another status than DONE is a job that ended without its work
    if (resultMessage.getJobqStatusType() != JobqDefinitions::JobqStatusType::DONE) {
        this->onFailedJob(jobId,
                          resultMessage.getJobqStatusType(),
                          "the worker reported the status");
        return;
    }
    ++this->doneCount;
    this->addResultLines(jobId, resultMessage);
}

void JobqApplication::addResultLines(const uint64_t jobId,
                                     const JobqMessages::ResultMessage &resultMessage)
{
    // a batch checks the result against the number that it sent
    if (this->batchRunning) {
        const std::map<uint64_t, uint64_t>::const_iterator numberIterator = this->jobNumbers.find(
            jobId);
        if (numberIterator == this->jobNumbers.cend()) {
            return;
        }
        const std::string numberText = std::to_string(numberIterator->second);
        const std::vector<uint8_t> numberBytes(numberText.cbegin(), numberText.cend());
        const std::string resultText(resultMessage.getPayload().cbegin(),
                                     resultMessage.getPayload().cend());
        bool correct = true;
        if (this->batchService == "checksum") {
            correct = resultText
                      == std::to_string(CRC32::getCRC32(numberBytes.data(), numberBytes.size()));
        } else if (this->batchService == "echo") {
            correct = resultMessage.getPayload() == numberBytes;
        } else if (this->batchService == "burn") {
            correct = resultText == std::to_string(numberBytes.size());
        }
        if (!correct) {
            ++this->wrongCount;
            this->addOutputLine("job " + numberText + " got the wrong result " + resultText);
        }

        // the job ended, an answer for it again would be a second end
        this->jobNumbers.erase(jobId);
        return;
    }

    // the answers of the broker itself are kept for the command
    if (jobId == this->commandJobId) {
        this->commandResultPayload = resultMessage.getPayload();
        this->commandResultText = getPayloadText(resultMessage.getPayload());
        return;
    }

    // a streamed result went to the file chunk by chunk
    if (resultMessage.getChunkCount() != 0) {
        this->addOutputLine("result of job " + std::to_string(jobId) + ": "
                            + std::to_string(this->chunkedResultSize) + " bytes in "
                            + std::to_string(resultMessage.getChunkCount()) + " chunks, CRC32 "
                            + std::to_string(resultMessage.getResultChecksum())
                            + (this->outputPath.empty() ? ", not kept, use --output to keep it"
                                                        : ", written to " + this->outputPath));
        return;
    }

    // an inline result is printed and written to the file when there is one
    if (this->outputStream.is_open()) {
        this->outputStream.write(reinterpret_cast<const char *>(resultMessage.getPayload().data()),
                                 static_cast<std::streamsize>(resultMessage.getPayload().size()));
        this->outputStream.flush();
    }
    this->addOutputLine("result of job " + std::to_string(jobId) + ": "
                        + getPayloadText(resultMessage.getPayload()));
}

void JobqApplication::onFailedJob(const uint64_t jobId,
                                  const JobqDefinitions::JobqStatusType jobqStatusType,
                                  const std::string_view reasonText)
{
    // a job of a batch ends once, a second end of the same job is a wrong answer
    const std::map<uint64_t, uint64_t>::const_iterator numberIterator = this->jobNumbers.find(jobId);
    if (this->batchRunning && numberIterator == this->jobNumbers.cend()) {
        ++this->wrongCount;
        this->addOutputLine("job id " + std::to_string(jobId) + " ended a second time");
        return;
    }

    // the job ends without a result
    ++this->failedCount;
    this->submitTimes.erase(jobId);
    const std::string jobText = numberIterator == this->jobNumbers.cend()
                                    ? "job " + std::to_string(jobId)
                                    : "job " + std::to_string(numberIterator->second);
    if (numberIterator != this->jobNumbers.cend()) {
        this->jobNumbers.erase(numberIterator);
    }

    // the first failures are printed one by one, the rest only count
    static constexpr uint64_t maximumPrintedFailures = 20;
    if (this->printedFailureCount >= maximumPrintedFailures) {
        return;
    }
    ++this->printedFailureCount;
    this->addOutputLine(jobText + " failed: "
                        + std::string(JobqDefinitions::getJobqStatusTypeText(jobqStatusType)) + ", "
                        + std::string(reasonText));
}

void JobqApplication::onReceivedPublication(const std::string &topic,
                                            const Envelope::Envelope &envelope)
{
    // the statistics of the broker
    if (topic == JobqDefinitions::STATISTICS_TOPIC
        && envelope.getMessageType()
               == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::STATISTICS)) {
        const JobqMessages::StatisticsMessage statisticsMessage(envelope.getBody().data(),
                                                                envelope.getBody().size());
        if (statisticsMessage.getValid()) {
            ++this->statisticsCount;
            this->addStatisticsLines(statisticsMessage);
        }
        return;
    }

    // the events of a traced job
    if (topic == JobqDefinitions::TRACE_TOPIC
        && envelope.getMessageType()
               == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::TRACE)) {
        const JobqMessages::TraceMessage traceMessage(envelope.getBody().data(),
                                                      envelope.getBody().size());
        if (traceMessage.getValid()) {
            this->addTraceLine(traceMessage);
        }
    }
}

void JobqApplication::onReceivedGap(const std::string &topic,
                                    const uint64_t firstMissing,
                                    const uint64_t lastMissing)
{
    // the next statistics replace the missing ones, a trace has a hole
    this->addOutputLine("missed " + topic + " " + std::to_string(firstMissing) + " to "
                        + std::to_string(lastMissing));
}

const std::vector<std::string> &JobqApplication::getOutputLines() const
{
    // expose the lines
    return this->outputLines;
}

uint64_t JobqApplication::getDoneCount() const
{
    // expose the counter
    return this->doneCount;
}

uint64_t JobqApplication::getFailedCount() const
{
    // expose the counter
    return this->failedCount;
}

void JobqApplication::addOutputLine(const std::string &line)
{
    // keep the line and print it
    this->outputLines.push_back(line);
    Utils::printLine(line);
}

void JobqApplication::addStartedLine(const std::string_view className, const std::string &endpoint)
{
    // the line that scripts parse
    this->addOutputLine(std::string(CommonSettings::STARTED_PREFIX) + std::string(className)
                        + " on " + endpoint);
}

void JobqApplication::addStatisticsLines(const JobqMessages::StatisticsMessage &statisticsMessage)
{
    // the broker and its state
    this->addOutputLine(
        "broker " + statisticsMessage.getBrokerName() + " "
        + std::string(JobqDefinitions::getPairStateTypeText(statisticsMessage.getPairStateType()))
        + (statisticsMessage.getDraining() ? " draining" : ""));

    // the counters of the broker in one line, the rows of a queue probe apart
    std::string counterText = "counters:";
    std::map<std::string, std::vector<std::string>> queueRows;
    std::map<std::string, std::vector<std::string>> pipeRows;
    std::for_each(statisticsMessage.getControlStatistics().cbegin(),
                  statisticsMessage.getControlStatistics().cend(),
                  [&counterText, &queueRows, &pipeRows](
                      const ControlMessages::ControlStatistic &controlStatistic) {
                      // a probe row is its prefix, the name of its worker or pipe, a dot and its column
                      const std::string &name = controlStatistic.name;
                      const bool queueRow = name.rfind(QueueProbeHandler::QUEUE_STATISTIC_PREFIX, 0)
                                            == 0;
                      const bool pipeRow = name.rfind(QueueProbeHandler::PIPE_STATISTIC_PREFIX, 0)
                                           == 0;
                      if (!queueRow && !pipeRow) {
                          counterText += " " + name + "=" + std::to_string(controlStatistic.value);
                          return;
                      }
                      const size_t prefixSize
                          = queueRow ? QueueProbeHandler::QUEUE_STATISTIC_PREFIX.size()
                                     : QueueProbeHandler::PIPE_STATISTIC_PREFIX.size();
                      const size_t columnStart = name.rfind('.');
                      if (columnStart <= prefixSize) {
                          return;
                      }
                      const std::string rowName = name.substr(prefixSize, columnStart - prefixSize);
                      std::vector<std::string> &row = (queueRow ? queueRows : pipeRows)[rowName];
                      if (row.empty()) {
                          row.push_back(rowName);
                      }
                      row.push_back(std::to_string(controlStatistic.value));
                  });
    this->addOutputLine(counterText);

    // the queue depth per worker and per pipe, for --queues only
    if (this->queuesShown) {
        this->addRowLines({"worker", "in flight", "writable", "skipped"}, queueRows);
        this->addRowLines({"pipe", "queued out", "queued in"}, pipeRows);
    }

    // the table of the services
    std::vector<std::vector<std::string>> rows;
    std::for_each(statisticsMessage.getServiceStatistics().cbegin(),
                  statisticsMessage.getServiceStatistics().cend(),
                  [&rows](const JobqMessages::ServiceStatistic &serviceStatistic) {
                      rows.push_back({serviceStatistic.service,
                                      std::to_string(serviceStatistic.queuedCount),
                                      std::to_string(serviceStatistic.runningCount),
                                      std::to_string(serviceStatistic.workerCount),
                                      std::to_string(serviceStatistic.deadLetterCount),
                                      std::to_string(serviceStatistic.medianWaitTime.count()),
                                      std::to_string(serviceStatistic.tailWaitTime.count())});
                  });
    const std::vector<std::string> lines = getTableLines({"service",
                                                          "queued",
                                                          "running",
                                                          "workers",
                                                          "dead letters",
                                                          "median wait ms",
                                                          "p99 wait ms"},
                                                         rows);
    std::for_each(lines.cbegin(), lines.cend(), [this](const std::string &line) {
        this->addOutputLine(line);
    });
}

void JobqApplication::addRowLines(const std::vector<std::string> &header,
                                  const std::map<std::string, std::vector<std::string>> &rows)
{
    // the rows in the order of their names
    std::vector<std::vector<std::string>> lines;
    std::for_each(rows.cbegin(),
                  rows.cend(),
                  [&lines](const std::pair<const std::string, std::vector<std::string>> &row) {
                      lines.push_back(row.second);
                  });
    const std::vector<std::string> tableLines = getTableLines(header, lines);
    std::for_each(tableLines.cbegin(), tableLines.cend(), [this](const std::string &line) {
        this->addOutputLine(line);
    });
}

void JobqApplication::addTraceLine(const JobqMessages::TraceMessage &traceMessage)
{
    // only the followed trace is printed
    if (traceMessage.getTraceId() != this->traceId) {
        return;
    }

    // one line per event
    ++this->statisticsCount;
    this->addOutputLine(
        "trace " + std::to_string(traceMessage.getTraceId()) + " job "
        + std::to_string(traceMessage.getJobId()) + " "
        + std::string(JobqDefinitions::getJobEventTypeText(traceMessage.getJobEventType()))
        + " service=" + traceMessage.getService() + " worker=" + traceMessage.getWorkerName()
        + " attempt=" + std::to_string(traceMessage.getAttempt()) + " status="
        + std::string(JobqDefinitions::getJobqStatusTypeText(traceMessage.getJobqStatusType())));
}

void JobqApplication::addDeadLetterLines(const std::vector<uint8_t> &payload)
{
    // the payload must be a dead letter list
    const JobqMessages::DeadLetterList deadLetterList(payload.data(), payload.size());
    if (!deadLetterList.getValid()) {
        this->addOutputLine("the dead letter list is not valid");
        ++this->failedCount;
        return;
    }
    if (deadLetterList.getDeadLetters().empty()) {
        this->addOutputLine("no dead letters");
        return;
    }

    // one row per quarantined job
    std::vector<std::vector<std::string>> rows;
    std::for_each(deadLetterList.getDeadLetters().cbegin(),
                  deadLetterList.getDeadLetters().cend(),
                  [&rows](const JobqMessages::DeadLetter &deadLetter) {
                      rows.push_back({std::to_string(deadLetter.jobId),
                                      deadLetter.clientName,
                                      deadLetter.service,
                                      std::string(JobqDefinitions::getJobqStatusTypeText(
                                          deadLetter.jobqStatusType)),
                                      std::to_string(deadLetter.attemptCount),
                                      std::to_string(deadLetter.failedTime.count())});
                  });
    const std::vector<std::string> lines
        = getTableLines({"job id", "client", "service", "reason", "attempts", "failed at ms"}, rows);
    std::for_each(lines.cbegin(), lines.cend(), [this](const std::string &line) {
        this->addOutputLine(line);
    });
}

} // namespace netcom::JobqApplication
