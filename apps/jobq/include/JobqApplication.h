#ifndef NETCOM_JOBQ_APPLICATION_H
#define NETCOM_JOBQ_APPLICATION_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../../../core/include/Clock.h"
#include "../../../message/include/Envelope.h"
#include "../../../patterns/include/SubscriberHandler.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Reactor.h"
#include "../../../transport/include/SocketOptions.h"
#include "../../common/include/CommandLine.h"
#include "../include/JobClient.h"
#include "../include/JobClientHandler.h"
#include "../include/JobqDefinitions.h"
#include "../include/JobqMessages.h"

namespace netcom::JobqApplication {

/*
 * Client command type, the commands of netcom_jobq_client.
 */
enum class ClientCommandType : uint8_t {
    UNKNOWN = 0,      // unknown command
    SUBMIT = 1,       // submit the content of a file to a service
    SUBMIT_BATCH = 2, // submit numbered jobs to a service and wait for all of them
    DISCOVER = 3,     // ask whether the broker serves a service
    DEAD_LETTERS = 4, // list the dead letters of a service
};

/*
 * Client command type to string.
 */
std::string_view fromClientCommandType(ClientCommandType clientCommandType);

/*
 * String to client command type.
 */
ClientCommandType toClientCommandType(std::string_view clientCommandType);

/*
 * Option type.
 */
enum class OptionType : uint8_t {
    UNKNOWN = 0,    // unknown option
    NAME = 1,       // name of the broker, the worker or the client
    PRIMARY = 2,    // broker is the primary of a pair
    BACKUP = 3,     // broker is the backup of a pair, every port moves by the backup offset
    CLIENTS = 4,    // client endpoint of the broker
    WORKERS = 5,    // worker endpoint of the broker
    STATISTICS = 6, // statistics endpoint of the broker, or the one that the monitor reads
    STATE = 7,      // peer state endpoint of a broker of a pair
    PEER = 8,       // peer state endpoint of the other broker of a pair
    JOURNAL = 9,    // journal file of the broker
    FLUSH = 10,     // flush of the journal per record or per batch
    STRATEGY = 11,  // worker selection strategy of the broker
    KEYS = 12,      // key directory of the broker, DIR/NAME key pair of the other programs
    TAP = 13,       // steerable proxy tap in front of the client endpoint
    SERVICE = 14,   // service of the worker
    BROKERS = 15,   // broker endpoints of a worker or a client, comma-separated, the failover order
    CAPACITY = 16,  // jobs that the worker runs at once
    MS = 17,        // busy time of a burn job
    CRASH_ON = 18,  // payload that makes the worker crash
    RESULT_SIZE = 19, // bytes of a render result
    PRIORITY = 20,    // priority of the submitted jobs
    DEADLINE = 21,    // time from submission to the deadline of the submitted jobs
    TRACE = 22,       // trace id of a submitted job, or the one that the monitor follows
    TIMEOUT = 23,     // wait of the client for a job without a deadline
    OUTPUT = 24,      // file of the result of submit
    SEED = 25,        // seed of the job ids, the routing name and the retries
    COUNT = 26,       // statistics after which the monitor ends
    SECONDS = 27,     // run time after which the monitor ends
    QUEUE_PROBE = 28, // probe of the worker queues of the broker, a draft API build only
    QUEUES = 29,      // queue depth per worker in the monitor, a draft API build only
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
 * Add the options of netcom_jobq_broker to the option table.
 */
void addBrokerOptions(CommandLine::CommandLine &commandLine);

/*
 * Add the options of netcom_jobq_worker to the option table.
 */
void addWorkerOptions(CommandLine::CommandLine &commandLine);

/*
 * Add the options and the commands of netcom_jobq_client to the option table.
 */
void addClientOptions(CommandLine::CommandLine &commandLine);

/*
 * Add the options of netcom_jobq_monitor to the option table.
 */
void addMonitorOptions(CommandLine::CommandLine &commandLine);

/*
 * Split a comma-separated endpoint list, false when an entry is not a TCP or inproc endpoint.
 */
[[nodiscard]] bool parseEndpointList(const std::string &text, std::vector<std::string> &endpoints);

/*
 * Load the CURVE options of a client socket from DIR/NAME: the pair NAME and the public key DIR/broker.key.
 */
[[nodiscard]] bool loadClientKeys(const std::string &keyPath,
                                  SocketOptions::SocketOptions &socketOptions,
                                  std::string &errorText);

class JobqApplication final : public JobClientHandler::JobClientHandler,
                              public SubscriberHandler::SubscriberHandler
{
public:
    /*
     * The four jobq programs: broker, worker, client and monitor.
     * Each run method prints its lines, keeps them for the caller and gets 0 for success, 1 for a failed run and 64 for misuse.
     * The broker and the worker run until Ctrl-C or a STOP of their control endpoint, then they drain.
     */
    explicit JobqApplication(Context::Context &context, const Clock::Clock &clock);
    ~JobqApplication() final;

    // delete copy constructor and copy assignment operator
    JobqApplication(const JobqApplication &) = delete;
    JobqApplication &operator=(const JobqApplication &) = delete;

    // delete move constructor and move assignment operator
    JobqApplication(JobqApplication &&) = delete;
    JobqApplication &operator=(JobqApplication &&) = delete;

public:
    /*
     * Run the broker of a parsed command line until it is stopped and drained.
     */
    [[nodiscard]] int runBroker(const CommandLine::CommandLine &commandLine);

    /*
     * Run the worker of a parsed command line until it is stopped and drained, or exits at a crash payload.
     */
    [[nodiscard]] int runWorker(const CommandLine::CommandLine &commandLine);

    /*
     * Run the client command of a parsed command line and print its summary.
     */
    [[nodiscard]] int runClient(const CommandLine::CommandLine &commandLine);

    /*
     * Run the monitor of a parsed command line: the statistics table, one traced job or the tap.
     */
    [[nodiscard]] int runMonitor(const CommandLine::CommandLine &commandLine);

    /*
     * Listen for the acceptance of a job.
     */
    void onAcceptedJob(uint64_t jobId, uint64_t queuedCount) final;

    /*
     * Listen for one chunk of a large result and write it to the output file.
     */
    void onReceivedChunk(uint64_t jobId,
                         uint32_t attempt,
                         uint64_t chunkIndex,
                         const uint8_t *data,
                         size_t size) final;

    /*
     * Listen for the result of a job.
     */
    void onReceivedResult(uint64_t jobId, const JobqMessages::ResultMessage &resultMessage) final;

    /*
     * Listen for the end of a job without a result.
     */
    void onFailedJob(uint64_t jobId,
                     JobqDefinitions::JobqStatusType jobqStatusType,
                     std::string_view reasonText) final;

    /*
     * Listen for a statistics, trace or captured publication.
     */
    void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope) final;

    /*
     * Listen for a gap in the sequence of a topic.
     */
    void onReceivedGap(const std::string &topic, uint64_t firstMissing, uint64_t lastMissing) final;

public:
    /*
     * Get the lines that the programs printed, in their order.
     */
    [[nodiscard]] const std::vector<std::string> &getOutputLines() const;

    /*
     * Get the number of jobs that ended with a result.
     */
    [[nodiscard]] uint64_t getDoneCount() const;

    /*
     * Get the number of jobs that ended without a result.
     */
    [[nodiscard]] uint64_t getFailedCount() const;

private:
    /*
     * Print a line and keep it for the caller.
     */
    void addOutputLine(const std::string &line);

    /*
     * Print the line "Started CLASS on ENDPOINT" that scripts parse and keep it for the caller.
     */
    void addStartedLine(std::string_view className, const std::string &endpoint);

    /*
     * Print the statistics table of a statistics message.
     */
    void addStatisticsLines(const JobqMessages::StatisticsMessage &statisticsMessage);

    /*
     * Print a table of rows by their name, every row holds its name and its columns.
     */
    void addRowLines(const std::vector<std::string> &header,
                     const std::map<std::string, std::vector<std::string>> &rows);

    /*
     * Print the event of a traced job when it belongs to the trace that the monitor follows.
     */
    void addTraceLine(const JobqMessages::TraceMessage &traceMessage);

    /*
     * Print the dead letters of a listing as a table.
     */
    void addDeadLetterLines(const std::vector<uint8_t> &payload);

    /*
     * Print and check the result of a job, an inline result or the end of a streamed one.
     */
    void addResultLines(uint64_t jobId, const JobqMessages::ResultMessage &resultMessage);

    /*
     * Submit the numbered jobs of a batch and wait until every one of them ended.
     */
    [[nodiscard]] bool runBatch(JobClient::JobClient &jobClient,
                                Reactor::Reactor &reactor,
                                const std::string &service,
                                uint64_t jobCount,
                                const JobqMessages::JobHeader &jobHeader);

    /*
     * Print the machine-readable summary line of a client run that the scripts parse.
     */
    void addSummaryLine(const JobClient::JobClient &jobClient,
                        uint64_t submittedCount,
                        std::chrono::milliseconds elapsedTime);

    /*
     * Print the messages that a tap captured until the count, the time or a stop ends the monitor.
     */
    [[nodiscard]] int runTapMonitor(const std::string &endpoint,
                                    uint64_t maximumCount,
                                    std::chrono::milliseconds maximumTime);

private:
    Context::Context &context;                 // reference to context
    const Clock::Clock &clock;                 // reference for clock
    std::vector<std::string> outputLines;      // lines that the programs printed
    std::map<uint64_t, uint64_t> jobNumbers;   // number of every unfinished job id of the batch
    std::ofstream outputStream;                // output file of submit
    uint64_t doneCount;                        // jobs that ended with a result
    uint64_t failedCount;                      // jobs that ended without a result
    uint64_t statisticsCount;                  // statistics publications that the monitor received
    uint64_t traceId;                          // trace id that the monitor follows, zero for none
    bool queuesShown;                          // the monitor prints the rows of the queue probe
    uint64_t wrongCount;                       // results that do not match their payload
    uint64_t printedFailureCount;              // failed jobs that were printed one by one
    uint64_t chunkedResultSize;                // bytes of the chunks of the current result
    bool batchRunning;                         // the run submits a batch, its jobs print no lines
    std::string outputPath;                    // path of the output file, empty for none
    std::string batchService;                  // service of the batch, its results are checked
    uint64_t commandJobId;                     // job id of a discover or dead letter request
    std::string commandResultText;             // text of the result of that request
    std::vector<uint8_t> commandResultPayload; // payload of the result of that request
    std::map<uint64_t, std::chrono::milliseconds> submitTimes; // submit time of every open job
    std::vector<uint64_t> latencies; // time from submit to result of every done job
};

} // namespace netcom::JobqApplication

#endif // NETCOM_JOBQ_APPLICATION_H
