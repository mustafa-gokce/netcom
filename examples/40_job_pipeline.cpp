#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <string>
#include <thread>
#include <vector>

#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Clock.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Utils.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Proxy.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

namespace {

/*
 * How a worker behaves.
 */
enum class WorkerBehaviourType : uint8_t {
    NORMAL = 0, // runs every job in its busy time
    SLOW = 1,   // runs every job ten times slower
    MUTE = 2,   // takes its connection and never works, like a worker that hangs or died
};

/*
 * What the program runs: the jobs and the workers.
 */
struct MockFarmPlan
{
    size_t workerCount = 0;          // worker threads
    std::vector<uint32_t> durations; // busy time of every job in milliseconds
    bool slowWorker = false;         // the first worker is ten times slower
    bool streamer = false;           // the jobs pass a PULL to PUSH streamer
    int highWaterMark = 0;           // high-water mark of the queues of the farm
    bool muteWorker = false;         // the last worker never works
};

/*
 * What a run measured.
 */
struct MockFarmReport
{
    std::chrono::milliseconds makespan
        = std::chrono::milliseconds::zero(); // time from the first job to the last result
    std::vector<uint64_t> workerJobCounts;   // results of every worker
    uint64_t completedCount = 0;             // results that arrived
    uint64_t blockedCount = 0;               // sends that found the queue of the ventilator full
    bool stalled = false;                    // the run ended because no result came any more
    uint64_t killedCount = 0;                // workers that stopped on the kill signal of the sink
};

} // namespace

/*
 * Get the options of the sockets: no linger, so a socket full of jobs closes without a wait.
 */
[[nodiscard]] netcom::SocketOptions::SocketOptions getFarmOptions(int highWaterMark);

/*
 * Get whether the poll result lets the loop of the caller go on.
 */
[[nodiscard]] bool getPollUsable(netcom::Poller::PollStatusType pollStatusType);

/*
 * Get whether the job at the index is one of the long jobs of the skew.
 */
[[nodiscard]] bool getLongJob(size_t jobIndex, double skew);

/*
 * Get the busy time of a worker for a job.
 */
[[nodiscard]] std::chrono::milliseconds getBusyTime(uint32_t duration,
                                                    WorkerBehaviourType workerBehaviourType);

/*
 * Get the time without a result after which a run is called stalled, longer than the longest job.
 */
[[nodiscard]] std::chrono::milliseconds getStallTimeout(const MockFarmPlan &farmPlan);

/*
 * Send the texts as the frames of one message without waiting.
 */
[[nodiscard]] netcom::Definitions::SocketStatusType trySendTexts(
    netcom::Socket::Socket &socket, const std::vector<std::string> &texts);

/*
 * Send the texts as the frames of one message, wait while the socket has no peer or a full queue.
 */
[[nodiscard]] bool sendTexts(netcom::Socket::Socket &socket,
                             const netcom::Clock::Clock &clock,
                             const std::vector<std::string> &texts);

/*
 * Receive the next message as texts without waiting, WOULD_BLOCK says that none is waiting.
 */
[[nodiscard]] netcom::Definitions::SocketStatusType receiveTexts(netcom::Socket::Socket &socket,
                                                                 std::vector<std::string> &texts);

/*
 * Receive every message that waits at the socket without waiting and get their number.
 */
[[nodiscard]] uint64_t getDrainedCount(netcom::Socket::Socket &socket);

/*
 * Run a worker of the PUSH and PULL farm until the sink sends KILL or the stop flag is set.
 */
void runFarmWorker(netcom::Context::Context &context,
                   const std::string &jobEndpoint,
                   const std::string &sinkEndpoint,
                   const std::string &controlEndpoint,
                   size_t workerIndex,
                   WorkerBehaviourType workerBehaviourType,
                   int highWaterMark,
                   const std::atomic<bool> &stopRequested,
                   std::atomic<uint64_t> &killedCount);

/*
 * Run a worker of the ROUTER farm until the stop flag is set.
 */
void runBrokerWorker(netcom::Context::Context &context,
                     const std::string &brokerEndpoint,
                     size_t workerIndex,
                     WorkerBehaviourType workerBehaviourType,
                     const std::atomic<bool> &stopRequested);

/*
 * Run the PUSH and PULL farm: a ventilator deals the jobs in turn, a sink collects the results.
 */
[[nodiscard]] bool runRoundRobin(netcom::Context::Context &context,
                                 const MockFarmPlan &farmPlan,
                                 const std::string &name,
                                 MockFarmReport &farmReport);

/*
 * Run the ROUTER farm: a broker that hands a job only to a worker that asked for one.
 */
[[nodiscard]] bool runReadyQueue(netcom::Context::Context &context,
                                 const MockFarmPlan &farmPlan,
                                 const std::string &name,
                                 MockFarmReport &farmReport);

/*
 * Show what a full queue does to a PUSH and to a PUB, the numbers come from the sockets.
 */
[[nodiscard]] bool runBackpressure(netcom::Context::Context &context,
                                   uint64_t &pushAcceptedCount,
                                   uint64_t &pushReceivedCount,
                                   uint64_t &publishReceivedCount,
                                   uint64_t &publishSentCount);

/*
 * Print the report of a run.
 */
void printReport(const std::string &title, const MockFarmReport &farmReport);

/*
 * Print a PASS or FAIL line with the text and count a failure.
 */
void printCheck(const std::string &text, bool correct, size_t &mismatchCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t defaultWorkerCount = 4;
    static constexpr uint64_t maximumWorkerCount = 32;
    static constexpr uint64_t defaultJobCount = 100;
    static constexpr uint64_t maximumJobCount = 100000;
    static constexpr uint64_t defaultJobDuration = 5;
    static constexpr uint64_t maximumJobDuration = 1000;
    static constexpr uint64_t defaultHighWaterMark = 1000;
    static constexpr uint64_t maximumHighWaterMark = 100000;
    CommandLine::CommandLine commandLine("netcom_example_40_job_pipeline", "");
    commandLine.addNumberOption("--workers",
                                "N",
                                "worker threads that pull the jobs",
                                defaultWorkerCount,
                                1,
                                maximumWorkerCount);
    commandLine.addNumberOption("--jobs",
                                "N",
                                "jobs that the ventilator pushes",
                                defaultJobCount,
                                1,
                                maximumJobCount);
    commandLine.addNumberOption("--ms",
                                "MSEC",
                                "busy time of a normal job",
                                defaultJobDuration,
                                0,
                                maximumJobDuration);
    commandLine.addTextOption("--skew",
                              "FRACTION",
                              "share of the jobs, from 0 to 1, that take ten times the busy time",
                              "0");
    commandLine.addFlag("--slow-worker", "the first worker runs every job ten times slower");
    commandLine.addFlag("--streamer",
                        "the jobs pass a PULL to PUSH streamer on their way to the workers");
    commandLine.addNumberOption("--hwm",
                                "N",
                                "high-water mark of the ventilator and of every worker queue",
                                defaultHighWaterMark,
                                1,
                                maximumHighWaterMark);
    commandLine.addNote("It prints the makespan and the jobs of every worker.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // the skew must be a fraction
    const std::string skewText = commandLine.getText("--skew");
    char *skewEnd = nullptr;
    const double skew = std::strtod(skewText.c_str(), &skewEnd);
    if (skewText.empty() || skewEnd == nullptr || *skewEnd != '\0'
        || !(skew >= 0.0 && skew <= 1.0)) {
        return commandLine.refuse("the skew must be a number from 0 to 1");
    }

    // the plan: the busy time of every job, a skewed job takes ten times as long
    static constexpr uint32_t skewFactor = 10;
    MockFarmPlan farmPlan;
    farmPlan.workerCount = static_cast<size_t>(commandLine.getNumber("--workers"));
    farmPlan.slowWorker = commandLine.getFlag("--slow-worker");
    farmPlan.streamer = commandLine.getFlag("--streamer");
    farmPlan.highWaterMark = static_cast<int>(commandLine.getNumber("--hwm"));
    const size_t jobCount = static_cast<size_t>(commandLine.getNumber("--jobs"));
    const uint32_t jobDuration = static_cast<uint32_t>(commandLine.getNumber("--ms"));
    for (size_t jobIndex = 0; jobIndex < jobCount; ++jobIndex) {
        farmPlan.durations.push_back(getLongJob(jobIndex, skew) ? jobDuration * skewFactor
                                                                : jobDuration);
    }
    Utils::printLine("farm of " + std::to_string(farmPlan.workerCount) + " workers and "
                     + std::to_string(jobCount) + " jobs of " + std::to_string(jobDuration)
                     + " ms, skew " + skewText + ", slow worker "
                     + (farmPlan.slowWorker ? "yes" : "no") + ", streamer "
                     + (farmPlan.streamer ? "yes" : "no") + ", high-water mark "
                     + std::to_string(farmPlan.highWaterMark));

    // run the baseline, the jobs are dealt in turn
    Context::Context context;
    size_t mismatchCount = 0;
    MockFarmReport roundRobinReport;
    if (!runRoundRobin(context, farmPlan, "round robin", roundRobinReport)) {
        Utils::logWarning("The round robin farm did not start");
        return 1;
    }
    printReport("round robin, PUSH to PULL", roundRobinReport);
    printCheck("round robin ran every job once",
               roundRobinReport.completedCount == jobCount && !roundRobinReport.stalled,
               mismatchCount);
    printCheck("the KILL of the sink stopped every worker",
               roundRobinReport.killedCount == farmPlan.workerCount,
               mismatchCount);

    // without a streamer and with room in every queue the shares are equal, whatever the workers do
    const size_t fairShare = jobCount / farmPlan.workerCount;
    const bool roomInQueues = static_cast<size_t>(farmPlan.highWaterMark) >= jobCount;
    if (!farmPlan.streamer && roomInQueues) {
        const bool equalShares = std::all_of(roundRobinReport.workerJobCounts.cbegin(),
                                             roundRobinReport.workerJobCounts.cend(),
                                             [fairShare](const uint64_t workerJobCount) {
                                                 return workerJobCount >= fairShare
                                                        && workerJobCount <= fairShare + 1;
                                             });
        printCheck("round robin dealt every worker the same share, a slow one included",
                   equalShares,
                   mismatchCount);
    }

    // run the broker, a worker gets a job when it asked for one
    MockFarmReport readyQueueReport;
    if (!runReadyQueue(context, farmPlan, "ready queue", readyQueueReport)) {
        Utils::logWarning("The ready queue farm did not start");
        return 1;
    }
    printReport("ready queue, ROUTER and DEALER", readyQueueReport);
    printCheck("the ready queue ran every job once",
               readyQueueReport.completedCount == jobCount && !readyQueueReport.stalled,
               mismatchCount);

    // a slow worker holds a full share under round robin and a small one behind the ready queue
    static constexpr size_t minimumJobsPerWorker = 8;
    const bool slowWorkerMatters = farmPlan.slowWorker && farmPlan.workerCount >= 2
                                   && jobDuration >= 1
                                   && jobCount >= minimumJobsPerWorker * farmPlan.workerCount;
    if (slowWorkerMatters && !farmPlan.streamer && roomInQueues) {
        const uint64_t slowShare = readyQueueReport.workerJobCounts.at(0);
        const uint64_t fastShare = (readyQueueReport.completedCount - slowShare)
                                   / (farmPlan.workerCount - 1);
        printCheck("the ready queue gave the slow worker fewer jobs than a fast one",
                   slowShare < fastShare,
                   mismatchCount);
        printCheck("the ready queue finished before round robin",
                   readyQueueReport.makespan < roundRobinReport.makespan,
                   mismatchCount);
    }

    // a worker that hangs: round robin loses its share in its queue, the ready queue loses one job
    if (farmPlan.workerCount >= 2 && jobCount >= farmPlan.workerCount) {
        Utils::printLine("");
        Utils::printLine("now the last worker hangs after it connected, nobody tells the farm");
        MockFarmPlan mutePlan = farmPlan;
        mutePlan.muteWorker = true;
        mutePlan.slowWorker = false;
        mutePlan.streamer = false;
        mutePlan.highWaterMark = std::max(farmPlan.highWaterMark, static_cast<int>(jobCount));
        MockFarmReport muteRoundRobinReport;
        MockFarmReport muteReadyQueueReport;
        if (!runRoundRobin(context, mutePlan, "round robin with a hung worker", muteRoundRobinReport)
            || !runReadyQueue(context,
                              mutePlan,
                              "ready queue with a hung worker",
                              muteReadyQueueReport)) {
            Utils::logWarning("The farms with a hung worker did not start");
            return 1;
        }
        const uint64_t roundRobinLost = jobCount - muteRoundRobinReport.completedCount;
        const uint64_t readyQueueLost = jobCount - muteReadyQueueReport.completedCount;
        Utils::printLine("  round robin lost " + std::to_string(roundRobinLost) + " of "
                         + std::to_string(jobCount) + " jobs in the queue of the hung worker");
        Utils::printLine("  ready queue lost " + std::to_string(readyQueueLost) + " of "
                         + std::to_string(jobCount) + " jobs, the one it had handed over");
        printCheck("round robin stalled with the whole share of the hung worker lost",
                   muteRoundRobinReport.stalled && roundRobinLost >= fairShare,
                   mismatchCount);
        printCheck("the KILL of the sink stopped every worker but the hung one",
                   muteRoundRobinReport.killedCount == farmPlan.workerCount - 1,
                   mismatchCount);
        printCheck("the ready queue stalled with the one job of the hung worker lost",
                   muteReadyQueueReport.stalled && readyQueueLost == 1,
                   mismatchCount);
    }

    // a full queue blocks a PUSH and makes a PUB drop
    Utils::printLine("");
    uint64_t pushAcceptedCount = 0;
    uint64_t pushReceivedCount = 0;
    uint64_t publishReceivedCount = 0;
    uint64_t publishSentCount = 0;
    if (!runBackpressure(context,
                         pushAcceptedCount,
                         pushReceivedCount,
                         publishReceivedCount,
                         publishSentCount)) {
        Utils::logWarning("The backpressure probe did not start");
        return 1;
    }
    Utils::printLine("a PUSH to a worker that does not read took "
                     + std::to_string(pushAcceptedCount) + " jobs and then blocked, the worker got "
                     + std::to_string(pushReceivedCount) + " when it read at last");
    Utils::printLine("a PUB to a subscriber that does not read sent "
                     + std::to_string(publishSentCount) + " messages and the subscriber got "
                     + std::to_string(publishReceivedCount));
    printCheck("PUSH blocked at the high-water mark and lost nothing",
               pushAcceptedCount > 0 && pushAcceptedCount < publishSentCount
                   && pushReceivedCount == pushAcceptedCount,
               mismatchCount);
    printCheck("PUB never blocked and dropped what the subscriber could not hold",
               publishReceivedCount > 0 && publishReceivedCount < publishSentCount,
               mismatchCount);

    // the example ends with its verdict
    if (mismatchCount != 0) {
        Utils::printLine("the example found " + std::to_string(mismatchCount)
                         + " unexpected results");
        return 1;
    }
    Utils::printLine("every step behaved as expected");
    return 0;
}

netcom::SocketOptions::SocketOptions getFarmOptions(const int highWaterMark)
{
    // close at once and keep the queues of the farm at the high-water mark of the plan
    netcom::SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
    socketOptions.sendHighWaterMark = highWaterMark;
    socketOptions.receiveHighWaterMark = highWaterMark;
    return socketOptions;
}

bool getPollUsable(const netcom::Poller::PollStatusType pollStatusType)
{
    using namespace netcom;

    // a ready, timed out or interrupted poll is polled again
    return pollStatusType == Poller::PollStatusType::READY
           || pollStatusType == Poller::PollStatusType::TIMED_OUT
           || pollStatusType == Poller::PollStatusType::INTERRUPTED;
}

bool getLongJob(const size_t jobIndex, const double skew)
{
    // the share of long jobs is spread evenly over the numbers, every 1/skew-th job is long
    const double before = static_cast<double>(jobIndex) * skew;
    const double after = static_cast<double>(jobIndex + 1) * skew;
    return static_cast<uint64_t>(after) > static_cast<uint64_t>(before);
}

std::chrono::milliseconds getBusyTime(const uint32_t duration,
                                      const WorkerBehaviourType workerBehaviourType)
{
    // a slow worker takes ten times as long
    static constexpr uint32_t slowFactor = 10;
    const uint32_t factor = workerBehaviourType == WorkerBehaviourType::SLOW ? slowFactor : 1;
    return std::chrono::milliseconds(static_cast<int64_t>(duration) * factor);
}

std::chrono::milliseconds getStallTimeout(const MockFarmPlan &farmPlan)
{
    // longer than the longest job on the slowest worker
    static constexpr std::chrono::milliseconds idleMargin = std::chrono::milliseconds(500);
    const uint32_t longest = farmPlan.durations.empty()
                                 ? 0
                                 : *std::max_element(farmPlan.durations.cbegin(),
                                                     farmPlan.durations.cend());
    return getBusyTime(longest,
                       farmPlan.slowWorker ? WorkerBehaviourType::SLOW : WorkerBehaviourType::NORMAL)
           + idleMargin;
}

netcom::Definitions::SocketStatusType trySendTexts(netcom::Socket::Socket &socket,
                                                   const std::vector<std::string> &texts)
{
    // copy every text into a frame and send without waiting
    std::vector<zmq::message_t> frames;
    std::for_each(texts.cbegin(), texts.cend(), [&frames](const std::string &text) {
        frames.emplace_back(text.data(), text.size());
    });
    return socket.send(frames, true);
}

bool sendTexts(netcom::Socket::Socket &socket,
               const netcom::Clock::Clock &clock,
               const std::vector<std::string> &texts)
{
    using namespace netcom;

    // watch the socket until it takes the message, a bound PUSH has no peer before a connection
    static constexpr std::chrono::milliseconds sendTimeout = std::chrono::milliseconds(10 * 1000);
    static constexpr std::chrono::milliseconds pollPeriod = std::chrono::milliseconds(10);
    const std::chrono::milliseconds deadline = clock.getTime() + sendTimeout;
    Poller::Poller poller;
    [[maybe_unused]] const size_t socketIndex = poller.add(socket, Poller::PollEventType::WRITABLE);
    while (clock.getTime() < deadline) {
        const Definitions::SocketStatusType sendStatusType = trySendTexts(socket, texts);
        if (sendStatusType == Definitions::SocketStatusType::SENT) {
            return true;
        }
        if (sendStatusType != Definitions::SocketStatusType::WOULD_BLOCK
            || !getPollUsable(poller.poll(pollPeriod))) {
            return false;
        }
    }

    // the deadline passed
    return false;
}

netcom::Definitions::SocketStatusType receiveTexts(netcom::Socket::Socket &socket,
                                                   std::vector<std::string> &texts)
{
    using namespace netcom;

    // receive the frames without waiting
    std::vector<zmq::message_t> frames;
    const Definitions::SocketStatusType receiveStatusType = socket.receive(frames, true);
    if (receiveStatusType != Definitions::SocketStatusType::RECEIVED) {
        return receiveStatusType;
    }

    // copy every frame into a text
    texts.clear();
    std::for_each(frames.cbegin(), frames.cend(), [&texts](const zmq::message_t &frame) {
        texts.emplace_back(frame.data<char>(), frame.size());
    });
    return receiveStatusType;
}

uint64_t getDrainedCount(netcom::Socket::Socket &socket)
{
    using namespace netcom;

    // count the messages until none waits
    uint64_t drainedCount = 0;
    std::vector<std::string> texts;
    while (receiveTexts(socket, texts) == Definitions::SocketStatusType::RECEIVED) {
        ++drainedCount;
    }
    return drainedCount;
}

void runFarmWorker(netcom::Context::Context &context,
                   const std::string &jobEndpoint,
                   const std::string &sinkEndpoint,
                   const std::string &controlEndpoint,
                   const size_t workerIndex,
                   const WorkerBehaviourType workerBehaviourType,
                   const int highWaterMark,
                   const std::atomic<bool> &stopRequested,
                   std::atomic<uint64_t> &killedCount)
{
    using namespace netcom;

    // open the sockets in this thread, the worker connects where the others bind
    const HostClock::HostClock clock;
    const std::string name = "worker " + std::to_string(workerIndex);
    const SocketOptions::SocketOptions socketOptions = getFarmOptions(highWaterMark);
    Socket::Socket jobSocket(context, Definitions::SocketType::PULL, name + " jobs");
    Socket::Socket resultSocket(context, Definitions::SocketType::PUSH, name + " results");
    Socket::Socket controlSocket(context, Definitions::SocketType::SUB, name + " control");
    if (jobSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || jobSocket.connect(jobEndpoint) != Definitions::SocketStatusType::CONNECTED
        || resultSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || resultSocket.connect(sinkEndpoint) != Definitions::SocketStatusType::CONNECTED
        || controlSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || controlSocket.connect(controlEndpoint) != Definitions::SocketStatusType::CONNECTED
        || controlSocket.subscribe("") != Definitions::SocketStatusType::OPENED) {
        // warn the user
        const std::string warningMessage = name + " can not open its sockets";
        Utils::logWarning(warningMessage);
        return;
    }

    // tell the sink that the sockets were connected, the subscription to KILL may still be on its way
    if (!sendTexts(resultSocket, clock, {"READY", std::to_string(workerIndex)})) {
        // warn the user
        const std::string warningMessage = name + " can not report that it is ready";
        Utils::logWarning(warningMessage);
        return;
    }

    // work until the sink sends KILL, a hung worker never reads its queue or the kill signal
    static constexpr std::chrono::milliseconds hangPeriod = std::chrono::milliseconds(10);
    static constexpr std::chrono::milliseconds pollPeriod = std::chrono::milliseconds(20);
    Poller::Poller poller;
    const size_t jobIndex = poller.add(jobSocket, Poller::PollEventType::READABLE);
    const size_t controlIndex = poller.add(controlSocket, Poller::PollEventType::READABLE);
    std::vector<std::string> texts;
    while (!stopRequested.load()) {
        if (workerBehaviourType == WorkerBehaviourType::MUTE) {
            std::this_thread::sleep_for(hangPeriod);
            continue;
        }
        if (!getPollUsable(poller.poll(pollPeriod))) {
            break;
        }

        // the kill signal ends the worker before any job that still waits in its queue
        if (poller.getReadable(controlIndex)
            && receiveTexts(controlSocket, texts) == Definitions::SocketStatusType::RECEIVED
            && texts.size() == 1 && texts.at(0) == "KILL") {
            ++killedCount;
            break;
        }

        // a job holds its number and its busy time, the sleep stands for the work
        uint64_t jobNumber = 0;
        uint32_t duration = 0;
        if (!poller.getReadable(jobIndex)
            || receiveTexts(jobSocket, texts) != Definitions::SocketStatusType::RECEIVED
            || texts.size() != 2 || !Utils::parseUint64(texts.at(0), jobNumber)
            || !Utils::parseUint32(texts.at(1), duration)) {
            continue;
        }
        std::this_thread::sleep_for(getBusyTime(duration, workerBehaviourType));
        if (!sendTexts(resultSocket,
                       clock,
                       {"RESULT", std::to_string(workerIndex), std::to_string(jobNumber)})) {
            break;
        }
    }
}

void runBrokerWorker(netcom::Context::Context &context,
                     const std::string &brokerEndpoint,
                     const size_t workerIndex,
                     const WorkerBehaviourType workerBehaviourType,
                     const std::atomic<bool> &stopRequested)
{
    using namespace netcom;

    // a DEALER that the broker knows by its routing id
    const HostClock::HostClock clock;
    const std::string name = "worker-" + std::to_string(workerIndex);
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
    socketOptions.routingId = std::vector<uint8_t>(name.cbegin(), name.cend());
    Socket::Socket socket(context, Definitions::SocketType::DEALER, name);
    if (socket.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || socket.connect(brokerEndpoint) != Definitions::SocketStatusType::CONNECTED) {
        // warn the user
        const std::string warningMessage = name + " can not open its socket";
        Utils::logWarning(warningMessage);
        return;
    }

    // ask for the first job
    if (!sendTexts(socket, clock, {"READY"})) {
        // warn the user
        const std::string warningMessage = name + " can not report that it is ready";
        Utils::logWarning(warningMessage);
        return;
    }

    // work until the stop flag is set, a hung worker never reads its job
    static constexpr std::chrono::milliseconds hangPeriod = std::chrono::milliseconds(10);
    static constexpr std::chrono::milliseconds pollPeriod = std::chrono::milliseconds(20);
    Poller::Poller poller;
    const size_t socketIndex = poller.add(socket, Poller::PollEventType::READABLE);
    std::vector<std::string> texts;
    while (!stopRequested.load()) {
        if (workerBehaviourType == WorkerBehaviourType::MUTE) {
            std::this_thread::sleep_for(hangPeriod);
            continue;
        }
        if (!getPollUsable(poller.poll(pollPeriod))) {
            break;
        }

        // a job holds its marker, its number and its busy time, the result asks for the next job
        uint64_t jobNumber = 0;
        uint32_t duration = 0;
        if (!poller.getReadable(socketIndex)
            || receiveTexts(socket, texts) != Definitions::SocketStatusType::RECEIVED
            || texts.size() != 3 || texts.at(0) != "JOB"
            || !Utils::parseUint64(texts.at(1), jobNumber)
            || !Utils::parseUint32(texts.at(2), duration)) {
            continue;
        }
        std::this_thread::sleep_for(getBusyTime(duration, workerBehaviourType));
        if (!sendTexts(socket, clock, {"RESULT", std::to_string(jobNumber)})) {
            break;
        }
    }
}

bool runRoundRobin(netcom::Context::Context &context,
                   const MockFarmPlan &farmPlan,
                   const std::string &name,
                   MockFarmReport &farmReport)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the endpoints of this run
    static uint64_t runCounter = 0;
    const std::string tag = "example40.rr." + std::to_string(++runCounter);
    const std::string sinkEndpoint = Endpoint::getInprocEndpoint(tag + ".sink");
    const std::string controlEndpoint = Endpoint::getInprocEndpoint(tag + ".control");
    std::string ventilatorEndpoint = Endpoint::getInprocEndpoint(tag + ".jobs");
    std::string workerJobEndpoint = ventilatorEndpoint;

    // the streamer is a proxy from a PULL to a PUSH that the jobs pass on their way
    const HostClock::HostClock clock;
    Proxy::ProxyConfiguration proxyConfiguration;
    proxyConfiguration.frontendSocketType = Definitions::SocketType::PULL;
    proxyConfiguration.frontendEndpoint = Endpoint::getInprocEndpoint(tag + ".front");
    proxyConfiguration.backendSocketType = Definitions::SocketType::PUSH;
    proxyConfiguration.backendEndpoint = Endpoint::getInprocEndpoint(tag + ".back");
    Proxy::Proxy streamer(context, clock, "streamer", proxyConfiguration);
    if (farmPlan.streamer) {
        if (!streamer.start()) {
            return false;
        }
        ventilatorEndpoint = streamer.getFrontendEndpoint();
        workerJobEndpoint = streamer.getBackendEndpoint();
    }

    // open the ventilator, the sink and the controller that sends the kill signal of the sink
    const SocketOptions::SocketOptions socketOptions = getFarmOptions(farmPlan.highWaterMark);
    Socket::Socket ventilator(context, Definitions::SocketType::PUSH, name + " ventilator");
    Socket::Socket sink(context, Definitions::SocketType::PULL, name + " sink");
    Socket::Socket controller(context, Definitions::SocketType::PUB, name + " controller");
    if (ventilator.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || sink.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || sink.bind(sinkEndpoint) != Definitions::SocketStatusType::BOUND
        || controller.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || controller.bind(controlEndpoint) != Definitions::SocketStatusType::BOUND) {
        return false;
    }
    const Definitions::SocketStatusType ventilatorStatusType = farmPlan.streamer
                                                                   ? ventilator.connect(
                                                                         ventilatorEndpoint)
                                                                   : ventilator.bind(
                                                                         ventilatorEndpoint);
    if (ventilatorStatusType != Definitions::SocketStatusType::BOUND
        && ventilatorStatusType != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // start the workers, each thread opens its own sockets
    std::atomic<bool> stopRequested(false);
    std::atomic<uint64_t> killedCount(0);
    std::vector<std::thread> threads;
    for (size_t workerIndex = 0; workerIndex < farmPlan.workerCount; ++workerIndex) {
        WorkerBehaviourType workerBehaviourType = WorkerBehaviourType::NORMAL;
        if (farmPlan.slowWorker && workerIndex == 0) {
            workerBehaviourType = WorkerBehaviourType::SLOW;
        }
        if (farmPlan.muteWorker && workerIndex + 1 == farmPlan.workerCount) {
            workerBehaviourType = WorkerBehaviourType::MUTE;
        }
        threads.emplace_back(runFarmWorker,
                             std::ref(context),
                             workerJobEndpoint,
                             sinkEndpoint,
                             controlEndpoint,
                             workerIndex,
                             workerBehaviourType,
                             farmPlan.highWaterMark,
                             std::cref(stopRequested),
                             std::ref(killedCount));
    }

    // wait until every worker reported that it is connected
    static constexpr std::chrono::milliseconds startTimeout = 10 * 1000ms;
    static constexpr std::chrono::milliseconds pollPeriod = 20ms;
    Poller::Poller sinkPoller;
    const size_t sinkIndex = sinkPoller.add(sink, Poller::PollEventType::READABLE);
    std::vector<std::string> texts;
    size_t readyCount = 0;
    const std::chrono::milliseconds startDeadline = clock.getTime() + startTimeout;
    while (readyCount < farmPlan.workerCount && clock.getTime() < startDeadline) {
        if (getPollUsable(sinkPoller.poll(pollPeriod)) && sinkPoller.getReadable(sinkIndex)
            && receiveTexts(sink, texts) == Definitions::SocketStatusType::RECEIVED
            && !texts.empty() && texts.at(0) == "READY") {
            ++readyCount;
        }
    }
    bool started = readyCount == farmPlan.workerCount;

    // let the ventilator see its peers, then deal the jobs in turn and collect the results
    Poller::Poller sendPoller;
    const size_t sendSinkIndex = sendPoller.add(sink, Poller::PollEventType::READABLE);
    [[maybe_unused]] const size_t sendIndex = sendPoller.add(ventilator,
                                                             Poller::PollEventType::WRITABLE);
    [[maybe_unused]] const Poller::PollStatusType settleStatusType = sendPoller.poll(pollPeriod);
    farmReport = MockFarmReport();
    farmReport.workerJobCounts.assign(farmPlan.workerCount, 0);
    const std::chrono::milliseconds stallTimeout = getStallTimeout(farmPlan);
    const std::chrono::milliseconds startTime = clock.getTime();
    std::chrono::milliseconds lastResultTime = startTime;
    size_t nextJob = 0;
    while (started && farmReport.completedCount < farmPlan.durations.size()) {
        // push the jobs that the queues take
        while (nextJob < farmPlan.durations.size()) {
            const Definitions::SocketStatusType sendStatusType
                = trySendTexts(ventilator,
                               {std::to_string(nextJob),
                                std::to_string(farmPlan.durations.at(nextJob))});
            if (sendStatusType == Definitions::SocketStatusType::SENT) {
                ++nextJob;
                continue;
            }
            if (sendStatusType == Definitions::SocketStatusType::WOULD_BLOCK) {
                ++farmReport.blockedCount;
            } else {
                started = false;
            }
            break;
        }

        // wait for a result, or for room in the queue of the ventilator while jobs wait
        Poller::Poller &poller = nextJob < farmPlan.durations.size() ? sendPoller : sinkPoller;
        const size_t readIndex = nextJob < farmPlan.durations.size() ? sendSinkIndex : sinkIndex;
        if (!getPollUsable(poller.poll(pollPeriod))) {
            started = false;
        }
        while (poller.getReadable(readIndex)
               && receiveTexts(sink, texts) == Definitions::SocketStatusType::RECEIVED) {
            uint64_t workerIndex = 0;
            if (texts.size() == 3 && texts.at(0) == "RESULT"
                && Utils::parseUint64(texts.at(1), workerIndex)
                && workerIndex < farmPlan.workerCount) {
                ++farmReport.workerJobCounts.at(static_cast<size_t>(workerIndex));
                ++farmReport.completedCount;
                lastResultTime = clock.getTime();
            }
        }

        // a farm that hears nothing any more lost jobs and does not know it, so the run gives up
        if (clock.getTime() - lastResultTime > stallTimeout) {
            farmReport.stalled = true;
            break;
        }
    }
    farmReport.makespan = lastResultTime - startTime;

    // the sink sends KILL and waits until every reading worker stopped, a hung one needs the flag
    static constexpr std::chrono::milliseconds killTimeout = 10 * 1000ms;
    const uint64_t readingCount = farmPlan.muteWorker ? farmPlan.workerCount - 1
                                                      : farmPlan.workerCount;
    if (started && trySendTexts(controller, {"KILL"}) == Definitions::SocketStatusType::SENT) {
        const std::chrono::milliseconds killDeadline = clock.getTime() + killTimeout;
        while (killedCount.load() < readingCount && clock.getTime() < killDeadline) {
            [[maybe_unused]] const Poller::PollStatusType killStatusType = sinkPoller.poll(
                pollPeriod);
            [[maybe_unused]] const uint64_t lateCount = getDrainedCount(sink);
        }
    }
    farmReport.killedCount = killedCount.load();

    // stop the hung worker and wait for every thread
    stopRequested.store(true);
    std::for_each(threads.begin(), threads.end(), [](std::thread &thread) { thread.join(); });
    if (farmPlan.streamer) {
        streamer.stop();
    }
    return started || farmReport.stalled;
}

bool runReadyQueue(netcom::Context::Context &context,
                   const MockFarmPlan &farmPlan,
                   const std::string &name,
                   MockFarmReport &farmReport)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the broker binds a ROUTER where the workers connect their DEALERs
    static uint64_t runCounter = 0;
    const std::string brokerEndpoint = Endpoint::getInprocEndpoint("example40.rq."
                                                                   + std::to_string(++runCounter));
    const HostClock::HostClock clock;
    Socket::Socket router(context, Definitions::SocketType::ROUTER, name + " broker");
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
    if (router.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || router.bind(brokerEndpoint) != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // start the workers, each thread opens its own socket
    std::atomic<bool> stopRequested(false);
    std::vector<std::thread> threads;
    for (size_t workerIndex = 0; workerIndex < farmPlan.workerCount; ++workerIndex) {
        WorkerBehaviourType workerBehaviourType = WorkerBehaviourType::NORMAL;
        if (farmPlan.slowWorker && workerIndex == 0) {
            workerBehaviourType = WorkerBehaviourType::SLOW;
        }
        if (farmPlan.muteWorker && workerIndex + 1 == farmPlan.workerCount) {
            workerBehaviourType = WorkerBehaviourType::MUTE;
        }
        threads.emplace_back(runBrokerWorker,
                             std::ref(context),
                             brokerEndpoint,
                             workerIndex,
                             workerBehaviourType,
                             std::cref(stopRequested));
    }

    // wait until every worker asked for its first job, the ready queue keeps the order of the asks
    static constexpr std::chrono::milliseconds startTimeout = 10 * 1000ms;
    static constexpr std::chrono::milliseconds pollPeriod = 20ms;
    Poller::Poller poller;
    const size_t routerIndex = poller.add(router, Poller::PollEventType::READABLE);
    std::vector<std::string> texts;
    std::deque<std::string> readyQueue;
    const std::chrono::milliseconds startDeadline = clock.getTime() + startTimeout;
    while (readyQueue.size() < farmPlan.workerCount && clock.getTime() < startDeadline) {
        if (getPollUsable(poller.poll(pollPeriod)) && poller.getReadable(routerIndex)
            && receiveTexts(router, texts) == Definitions::SocketStatusType::RECEIVED
            && texts.size() == 2 && texts.at(1) == "READY") {
            readyQueue.push_back(texts.at(0));
        }
    }
    bool started = readyQueue.size() == farmPlan.workerCount;

    // hand a job to the worker that waited longest, a result puts its worker at the end
    farmReport = MockFarmReport();
    farmReport.workerJobCounts.assign(farmPlan.workerCount, 0);
    const std::chrono::milliseconds stallTimeout = getStallTimeout(farmPlan);
    const std::chrono::milliseconds startTime = clock.getTime();
    std::chrono::milliseconds lastResultTime = startTime;
    size_t nextJob = 0;
    static const std::string workerPrefix = "worker-";
    while (started && farmReport.completedCount < farmPlan.durations.size()) {
        // every ready worker gets one job
        while (!readyQueue.empty() && nextJob < farmPlan.durations.size()) {
            const Definitions::SocketStatusType sendStatusType
                = trySendTexts(router,
                               {readyQueue.front(),
                                "JOB",
                                std::to_string(nextJob),
                                std::to_string(farmPlan.durations.at(nextJob))});
            if (sendStatusType != Definitions::SocketStatusType::SENT) {
                break;
            }
            readyQueue.pop_front();
            ++nextJob;
        }

        // wait for the next message of a worker
        if (!getPollUsable(poller.poll(pollPeriod))) {
            started = false;
        }
        while (poller.getReadable(routerIndex)
               && receiveTexts(router, texts) == Definitions::SocketStatusType::RECEIVED) {
            uint64_t workerIndex = 0;
            if (texts.size() == 3 && texts.at(1) == "RESULT"
                && texts.at(0).compare(0, workerPrefix.size(), workerPrefix) == 0
                && Utils::parseUint64(texts.at(0).substr(workerPrefix.size()), workerIndex)
                && workerIndex < farmPlan.workerCount) {
                ++farmReport.workerJobCounts.at(static_cast<size_t>(workerIndex));
                ++farmReport.completedCount;
                lastResultTime = clock.getTime();
                readyQueue.push_back(texts.at(0));
            }
        }

        // a broker that hears nothing any more has lost the job of a hung worker
        if (clock.getTime() - lastResultTime > stallTimeout) {
            farmReport.stalled = true;
            break;
        }
    }
    farmReport.makespan = lastResultTime - startTime;

    // stop the workers and wait for them
    stopRequested.store(true);
    std::for_each(threads.begin(), threads.end(), [](std::thread &thread) { thread.join(); });
    return started || farmReport.stalled;
}

bool runBackpressure(netcom::Context::Context &context,
                     uint64_t &pushAcceptedCount,
                     uint64_t &pushReceivedCount,
                     uint64_t &publishReceivedCount,
                     uint64_t &publishSentCount)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // queues of ten messages on both sides and a peer that never reads
    static constexpr int probeHighWaterMark = 10;
    static constexpr uint64_t probeCount = 50;
    const HostClock::HostClock clock;
    const SocketOptions::SocketOptions socketOptions = getFarmOptions(probeHighWaterMark);

    // a PUSH takes messages until the queues are full and then says that it would block
    Socket::Socket pusher(context, Definitions::SocketType::PUSH, "probe pusher");
    Socket::Socket idlePuller(context, Definitions::SocketType::PULL, "probe puller");
    const std::string pushEndpoint = Endpoint::getInprocEndpoint("example40.probe.push");
    if (pusher.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || pusher.bind(pushEndpoint) != Definitions::SocketStatusType::BOUND
        || idlePuller.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || idlePuller.connect(pushEndpoint) != Definitions::SocketStatusType::CONNECTED
        || !sendTexts(pusher, clock, {"0"})) {
        return false;
    }
    pushAcceptedCount = 1;
    while (pushAcceptedCount < probeCount
           && trySendTexts(pusher, {std::to_string(pushAcceptedCount)})
                  == Definitions::SocketStatusType::SENT) {
        ++pushAcceptedCount;
    }

    // the puller reads at last and finds every message that the PUSH took
    pushReceivedCount = getDrainedCount(idlePuller);

    // a PUB takes every message and drops what the queues of the subscriber can not hold
    Socket::Socket publisher(context, Definitions::SocketType::PUB, "probe publisher");
    Socket::Socket idleSubscriber(context, Definitions::SocketType::SUB, "probe subscriber");
    const std::string publishEndpoint = Endpoint::getInprocEndpoint("example40.probe.pub");
    if (publisher.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || publisher.bind(publishEndpoint) != Definitions::SocketStatusType::BOUND
        || idleSubscriber.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || idleSubscriber.connect(publishEndpoint) != Definitions::SocketStatusType::CONNECTED
        || idleSubscriber.subscribe("") != Definitions::SocketStatusType::OPENED) {
        return false;
    }

    // publish a marker until the subscription has arrived and the subscriber hears it
    Poller::Poller poller;
    const size_t subscriberIndex = poller.add(idleSubscriber, Poller::PollEventType::READABLE);
    static constexpr std::chrono::milliseconds syncTimeout = 10 * 1000ms;
    static constexpr std::chrono::milliseconds pollPeriod = 1ms;
    const std::chrono::milliseconds syncDeadline = clock.getTime() + syncTimeout;
    bool synchronised = false;
    while (!synchronised && clock.getTime() < syncDeadline) {
        [[maybe_unused]] const Definitions::SocketStatusType markerStatusType
            = trySendTexts(publisher, {"marker"});
        synchronised = getPollUsable(poller.poll(pollPeriod))
                       && poller.getReadable(subscriberIndex);
    }
    [[maybe_unused]] const uint64_t markerCount = getDrainedCount(idleSubscriber);

    // publish the probe messages without a pause, then count what the subscriber holds
    publishSentCount = 0;
    while (synchronised && publishSentCount < probeCount
           && trySendTexts(publisher, {std::to_string(publishSentCount)})
                  == Definitions::SocketStatusType::SENT) {
        ++publishSentCount;
    }
    publishReceivedCount = getDrainedCount(idleSubscriber);
    return synchronised && publishSentCount == probeCount;
}

void printReport(const std::string &title, const MockFarmReport &farmReport)
{
    using namespace netcom;

    // the makespan, the blocked sends and the jobs of every worker
    std::string line = title + ": makespan " + std::to_string(farmReport.makespan.count()) + " ms";
    if (farmReport.blockedCount != 0) {
        line += ", the ventilator found a full queue " + std::to_string(farmReport.blockedCount)
                + " times";
    }
    Utils::printLine(line);
    for (size_t workerIndex = 0; workerIndex < farmReport.workerJobCounts.size(); ++workerIndex) {
        Utils::printLine("  worker " + std::to_string(workerIndex) + " ran "
                         + std::to_string(farmReport.workerJobCounts.at(workerIndex)) + " jobs");
    }
}

void printCheck(const std::string &text, const bool correct, size_t &mismatchCount)
{
    // count a failure and print the line
    if (!correct) {
        ++mismatchCount;
    }
    netcom::Utils::printLine(std::string(correct ? "PASS " : "FAIL ") + text);
}
