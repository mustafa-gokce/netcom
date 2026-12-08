#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Clock.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"

/*
 * Parse the arguments outside the options and get false with the reason on any error.
 */
[[nodiscard]] bool parseArguments(const std::vector<std::string> &arguments,
                                  uint32_t maximumWorkerCount,
                                  uint32_t &workerCount,
                                  std::string &reason);

/*
 * Get whether the poll result lets the loop of the caller go on.
 */
[[nodiscard]] bool getPollUsable(netcom::Poller::PollStatusType pollStatusType);

/*
 * Send the texts as the frames of one message, wait while the socket has no peer or a full queue.
 * Get false when the deadline passes or the send fails.
 */
[[nodiscard]] bool sendTexts(netcom::Socket::Socket &socket,
                             const netcom::Clock::Clock &clock,
                             std::chrono::milliseconds deadline,
                             const std::vector<std::string> &texts);

/*
 * Receive the next message as texts without waiting, WOULD_BLOCK says that none is waiting.
 */
[[nodiscard]] netcom::Definitions::SocketStatusType receiveTexts(netcom::Socket::Socket &socket,
                                                                 std::vector<std::string> &texts);

/*
 * Wait until the socket gives a message or the deadline passes, get false on a timeout or an error.
 */
[[nodiscard]] bool waitForTexts(netcom::Socket::Socket &socket,
                                const netcom::Clock::Clock &clock,
                                std::chrono::milliseconds deadline,
                                std::vector<std::string> &texts);

/*
 * Body of a worker thread: take tasks from the ventilator, send results to the sink, leave on the kill signal.
 * Every worker opens its own sockets in its own thread.
 */
void runWorker(netcom::Context::Context &context,
               const std::string &ventilatorEndpoint,
               const std::string &sinkEndpoint,
               const std::string &killEndpoint,
               uint32_t workerIndex,
               const std::atomic<bool> &abortRequested);

/*
 * Collect one result per task in the sink and check that each task came back once with its square.
 * Get false when a result is missing, unknown, repeated or wrong.
 */
[[nodiscard]] bool collectResults(netcom::Socket::Socket &sink,
                                  const netcom::Clock::Clock &clock,
                                  std::chrono::milliseconds deadline,
                                  uint32_t taskCount,
                                  uint64_t &resultSum);

/*
 * Publish the kill signal again after every wait, until every worker said DONE or the deadline passes.
 * The task count of every worker is stored at its index.
 */
[[nodiscard]] bool stopWorkers(netcom::Socket::Socket &sink,
                               netcom::Socket::Socket &killPublisher,
                               const netcom::Clock::Clock &clock,
                               std::chrono::milliseconds deadline,
                               std::vector<uint32_t> &workerTaskCounts);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_11_pipeline", "");
    commandLine.setArguments("[workers COUNT]", 0, 2);
    commandLine.addNote("workers COUNT sets the number of workers of the pipeline.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // settings of the pipeline
    static constexpr uint32_t defaultWorkerCount = 3;
    static constexpr uint32_t maximumWorkerCount = 16;
    static constexpr uint32_t taskCount = 24;
    static constexpr std::chrono::milliseconds pipelineTimeout = 10 * 1000ms;
    static constexpr std::string_view readyText = "READY";

    // the arguments outside the options must be valid
    uint32_t workerCount = defaultWorkerCount;
    std::string reason;
    if (!parseArguments(commandLine.getArguments(), maximumWorkerCount, workerCount, reason)) {
        return commandLine.refuse(reason);
    }

    // open the three sockets of the ventilator and the sink in this thread, the system picks the ports
    Context::Context context;
    const HostClock::HostClock clock;
    Socket::Socket ventilator(context, Definitions::SocketType::PUSH, "ventilator");
    Socket::Socket sink(context, Definitions::SocketType::PULL, "sink");
    Socket::Socket killPublisher(context, Definitions::SocketType::PUB, "kill");
    const std::string wildcardEndpoint = Endpoint::getTcpWildcardEndpoint(
        Settings::LOOPBACK_ADDRESS);
    if (ventilator.open() != Definitions::SocketStatusType::OPENED
        || ventilator.bind(wildcardEndpoint) != Definitions::SocketStatusType::BOUND
        || sink.open() != Definitions::SocketStatusType::OPENED
        || sink.bind(wildcardEndpoint) != Definitions::SocketStatusType::BOUND
        || killPublisher.open() != Definitions::SocketStatusType::OPENED
        || killPublisher.bind(wildcardEndpoint) != Definitions::SocketStatusType::BOUND) {
        Utils::logWarning("Can not open the sockets of the pipeline");
        return 1;
    }
    const std::string startedLine = "Started the ventilator on " + ventilator.getLastEndpoint()
                                    + ", the sink on " + sink.getLastEndpoint()
                                    + " and the kill signal on " + killPublisher.getLastEndpoint();
    Utils::printLine(startedLine);

    // start the workers, each thread opens its own sockets
    std::atomic<bool> abortRequested(false);
    std::vector<std::thread> workerThreads;
    for (uint32_t workerIndex = 0; workerIndex < workerCount; ++workerIndex) {
        workerThreads.emplace_back(runWorker,
                                   std::ref(context),
                                   ventilator.getLastEndpoint(),
                                   sink.getLastEndpoint(),
                                   killPublisher.getLastEndpoint(),
                                   workerIndex,
                                   std::cref(abortRequested));
    }

    // wait until every worker said READY, else the first to connect gets every task sent before the others do
    const std::chrono::milliseconds deadline = clock.getTime() + pipelineTimeout;
    bool pipelineSucceeded = true;
    std::vector<std::string> texts;
    for (uint32_t readyCounter = 0; pipelineSucceeded && readyCounter < workerCount;
         ++readyCounter) {
        pipelineSucceeded = waitForTexts(sink, clock, deadline, texts) && texts.size() == 1
                            && texts.at(0) == readyText;
    }
    if (pipelineSucceeded) {
        const std::string readyLine = std::to_string(workerCount) + " workers are ready";
        Utils::printLine(readyLine);
    }

    // ventilate the tasks, PUSH deals them to the connected workers in turn
    const std::chrono::milliseconds startTime = clock.getTime();
    for (uint32_t taskId = 1; pipelineSucceeded && taskId <= taskCount; ++taskId) {
        pipelineSucceeded = sendTexts(ventilator, clock, deadline, {std::to_string(taskId)});
    }
    if (pipelineSucceeded) {
        const std::string sentLine = "ventilator sent " + std::to_string(taskCount) + " tasks";
        Utils::printLine(sentLine);
    }

    // collect the results, the PULL socket of the sink takes them from the workers in turn
    uint64_t resultSum = 0;
    if (pipelineSucceeded) {
        pipelineSucceeded = collectResults(sink, clock, deadline, taskCount, resultSum);
    }
    const std::chrono::milliseconds elapsedTime = clock.getTime() - startTime;
    if (pipelineSucceeded) {
        const std::string collectedLine = "sink collected " + std::to_string(taskCount)
                                          + " results, the sum of the squares is "
                                          + std::to_string(resultSum);
        Utils::printLine(collectedLine);
    }

    // send the kill signal and wait for every worker to leave
    std::vector<uint32_t> workerTaskCounts(workerCount, 0);
    if (pipelineSucceeded) {
        pipelineSucceeded = stopWorkers(sink, killPublisher, clock, deadline, workerTaskCounts);
    }

    // let the workers give up when the pipeline failed, then join them
    abortRequested = !pipelineSucceeded;
    std::for_each(workerThreads.begin(), workerThreads.end(), [](std::thread &workerThread) {
        workerThread.join();
    });
    if (!pipelineSucceeded) {
        Utils::logWarning("The pipeline did not finish");
        return 1;
    }

    // print the share of every worker, it varies from run to run
    uint32_t processedCount = 0;
    for (uint32_t workerIndex = 0; workerIndex < workerCount; ++workerIndex) {
        const std::string shareLine = "worker " + std::to_string(workerIndex) + " processed "
                                      + std::to_string(workerTaskCounts.at(workerIndex)) + " tasks";
        Utils::printLine(shareLine);
        processedCount += workerTaskCounts.at(workerIndex);
    }
    const std::string elapsedLine = "elapsed " + std::to_string(elapsedTime.count()) + " ms";
    Utils::printLine(elapsedLine);

    // the workers must report every task
    if (processedCount != taskCount) {
        Utils::logWarning("The task counts of the workers do not add up to the tasks");
        return 1;
    }
    Utils::printLine("every task was done once, the kill signal stopped every worker");

    // example finished successfully
    return 0;
}

bool parseArguments(const std::vector<std::string> &arguments,
                    const uint32_t maximumWorkerCount,
                    uint32_t &workerCount,
                    std::string &reason)
{
    using namespace netcom;

    // no arguments keep the default
    if (arguments.empty()) {
        return true;
    }

    // the only option is the worker count
    if (arguments.size() != 2 || arguments.at(0) != "workers") {
        reason = "expected no argument or workers COUNT";
        return false;
    }

    // worker count must be a number in range
    uint32_t parsedCount = 0;
    if (!Utils::parseUint32(arguments.at(1), parsedCount) || parsedCount < 1
        || parsedCount > maximumWorkerCount) {
        // name the reason
        reason = "the worker count must be a number from 1 to "
                 + std::to_string(maximumWorkerCount);
        return false;
    }

    // set the worker count
    workerCount = parsedCount;

    // arguments parsed successfully
    return true;
}

bool getPollUsable(const netcom::Poller::PollStatusType pollStatusType)
{
    using namespace netcom;

    // a ready, timed out or interrupted poll is polled again
    return pollStatusType == Poller::PollStatusType::READY
           || pollStatusType == Poller::PollStatusType::TIMED_OUT
           || pollStatusType == Poller::PollStatusType::INTERRUPTED;
}

bool sendTexts(netcom::Socket::Socket &socket,
               const netcom::Clock::Clock &clock,
               const std::chrono::milliseconds deadline,
               const std::vector<std::string> &texts)
{
    using namespace netcom;

    // watch the socket until it takes a message
    Poller::Poller poller;
    [[maybe_unused]] const size_t socketIndex = poller.add(socket, Poller::PollEventType::WRITABLE);
    while (clock.getTime() < deadline) {
        // copy every text into a frame and send without waiting
        std::vector<zmq::message_t> frames;
        std::for_each(texts.cbegin(), texts.cend(), [&frames](const std::string &text) {
            frames.emplace_back(text.data(), text.size());
        });
        const Definitions::SocketStatusType sendStatusType = socket.send(frames, true);
        if (sendStatusType == Definitions::SocketStatusType::SENT) {
            return true;
        }

        // a bound PUSH has no peer until a connection is complete, any other result is a failure
        if (sendStatusType != Definitions::SocketStatusType::WOULD_BLOCK) {
            return false;
        }

        // wait until the socket takes a message, a poll that failed is a failure
        if (!getPollUsable(poller.poll(Settings::POLL_PERIOD_MSEC))) {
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
    std::transform(frames.cbegin(),
                   frames.cend(),
                   std::back_inserter(texts),
                   [](const zmq::message_t &frame) {
                       return std::string(frame.data<char>(), frame.size());
                   });
    return receiveStatusType;
}

bool waitForTexts(netcom::Socket::Socket &socket,
                  const netcom::Clock::Clock &clock,
                  const std::chrono::milliseconds deadline,
                  std::vector<std::string> &texts)
{
    using namespace netcom;

    // watch the socket for a message
    Poller::Poller poller;
    [[maybe_unused]] const size_t socketIndex = poller.add(socket, Poller::PollEventType::READABLE);

    // poll until a message arrives or the deadline passes
    while (clock.getTime() < deadline) {
        // a message may wait already
        const Definitions::SocketStatusType receiveStatusType = receiveTexts(socket, texts);
        if (receiveStatusType == Definitions::SocketStatusType::RECEIVED) {
            return true;
        }

        // any other result than an empty socket is a failure
        if (receiveStatusType != Definitions::SocketStatusType::WOULD_BLOCK) {
            return false;
        }

        // wait for the socket, a poll that failed is a failure
        if (!getPollUsable(poller.poll(Settings::POLL_PERIOD_MSEC))) {
            return false;
        }
    }

    // the deadline passed
    return false;
}

void runWorker(netcom::Context::Context &context,
               const std::string &ventilatorEndpoint,
               const std::string &sinkEndpoint,
               const std::string &killEndpoint,
               const uint32_t workerIndex,
               const std::atomic<bool> &abortRequested)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // settings of the worker
    static constexpr std::chrono::milliseconds taskDuration = 3ms;
    static constexpr std::chrono::milliseconds sendTimeout = 5 * 1000ms;
    static constexpr std::string_view readyText = "READY";
    static constexpr std::string_view resultText = "RESULT";
    static constexpr std::string_view doneText = "DONE";

    // open the sockets in this thread, the worker connects where the others bind
    const HostClock::HostClock clock;
    const std::string name = "worker " + std::to_string(workerIndex);
    Socket::Socket taskSocket(context, Definitions::SocketType::PULL, name + " tasks");
    Socket::Socket resultSocket(context, Definitions::SocketType::PUSH, name + " results");
    Socket::Socket killSocket(context, Definitions::SocketType::SUB, name + " kill");
    if (taskSocket.open() != Definitions::SocketStatusType::OPENED
        || taskSocket.connect(ventilatorEndpoint) != Definitions::SocketStatusType::CONNECTED
        || resultSocket.open() != Definitions::SocketStatusType::OPENED
        || resultSocket.connect(sinkEndpoint) != Definitions::SocketStatusType::CONNECTED
        || killSocket.open() != Definitions::SocketStatusType::OPENED
        || killSocket.connect(killEndpoint) != Definitions::SocketStatusType::CONNECTED
        || killSocket.subscribe("") != Definitions::SocketStatusType::OPENED) {
        // warn the user
        const std::string warningMessage = name + " can not open its sockets";
        Utils::logWarning(warningMessage);
        return;
    }

    // tell the sink that the sockets were connected, the connections may still be on their way
    if (!sendTexts(resultSocket, clock, clock.getTime() + sendTimeout, {std::string(readyText)})) {
        // warn the user
        const std::string warningMessage = name + " can not report that it is ready";
        Utils::logWarning(warningMessage);
        return;
    }

    // watch the task socket and the kill socket together
    Poller::Poller poller;
    const size_t taskIndex = poller.add(taskSocket, Poller::PollEventType::READABLE);
    const size_t killIndex = poller.add(killSocket, Poller::PollEventType::READABLE);

    // work until the kill signal arrives
    uint32_t taskCounter = 0;
    bool killed = false;
    std::vector<std::string> texts;
    while (!killed && !abortRequested) {
        // wait for a task or the kill signal
        if (!getPollUsable(poller.poll(Settings::POLL_PERIOD_MSEC))) {
            break;
        }

        // the kill signal wins over the tasks that wait
        if (poller.getReadable(killIndex)
            && receiveTexts(killSocket, texts) == Definitions::SocketStatusType::RECEIVED) {
            killed = true;
            continue;
        }

        // a task must wait and hold a number
        uint64_t taskId = 0;
        if (!poller.getReadable(taskIndex)
            || receiveTexts(taskSocket, texts) != Definitions::SocketStatusType::RECEIVED
            || texts.size() != 1 || !Utils::parseUint64(texts.at(0), taskId)) {
            continue;
        }

        // do the task, the sleep stands for the work and the square is the result
        std::this_thread::sleep_for(taskDuration);
        const std::vector<std::string> resultTexts = {std::string(resultText),
                                                      std::to_string(taskId),
                                                      std::to_string(taskId * taskId)};
        if (!sendTexts(resultSocket, clock, clock.getTime() + sendTimeout, resultTexts)) {
            // warn the user
            const std::string warningMessage = name + " can not send a result";
            Utils::logWarning(warningMessage);
            break;
        }
        ++taskCounter;
    }

    // a worker that was not killed has nothing to report
    if (!killed) {
        return;
    }

    // report the leave and the task count after the kill signal
    const std::vector<std::string> doneTexts = {std::string(doneText),
                                                std::to_string(workerIndex),
                                                std::to_string(taskCounter)};
    if (!sendTexts(resultSocket, clock, clock.getTime() + sendTimeout, doneTexts)) {
        // warn the user
        const std::string warningMessage = name + " can not report that it is done";
        Utils::logWarning(warningMessage);
    }
}

bool collectResults(netcom::Socket::Socket &sink,
                    const netcom::Clock::Clock &clock,
                    const std::chrono::milliseconds deadline,
                    const uint32_t taskCount,
                    uint64_t &resultSum)
{
    using namespace netcom;

    // settings of the results
    static constexpr std::string_view resultText = "RESULT";

    // take one result per task, a task id may come back once only
    std::vector<bool> taskDone(taskCount + 1, false);
    std::vector<std::string> texts;
    for (uint32_t resultCounter = 0; resultCounter < taskCount; ++resultCounter) {
        // a result must arrive and name a task with its square
        uint64_t taskId = 0;
        uint64_t square = 0;
        if (!waitForTexts(sink, clock, deadline, texts) || texts.size() != 3
            || texts.at(0) != resultText || !Utils::parseUint64(texts.at(1), taskId)
            || !Utils::parseUint64(texts.at(2), square)) {
            Utils::logWarning("The sink did not get a complete result in time");
            return false;
        }

        // task must be one of the ventilated tasks and come back the first time
        if (taskId < 1 || taskId > taskCount || taskDone.at(static_cast<size_t>(taskId))) {
            // warn the user
            const std::string warningMessage = "The sink got an unknown or repeated task "
                                               + texts.at(1);
            Utils::logWarning(warningMessage);
            return false;
        }

        // square must be right
        if (square != taskId * taskId) {
            // warn the user
            const std::string warningMessage = "The sink got a wrong square for the task "
                                               + texts.at(1);
            Utils::logWarning(warningMessage);
            return false;
        }

        // keep track of the done tasks
        taskDone.at(static_cast<size_t>(taskId)) = true;
        resultSum += square;
    }

    // results collected successfully
    return true;
}

bool stopWorkers(netcom::Socket::Socket &sink,
                 netcom::Socket::Socket &killPublisher,
                 const netcom::Clock::Clock &clock,
                 const std::chrono::milliseconds deadline,
                 std::vector<uint32_t> &workerTaskCounts)
{
    using namespace netcom;

    // settings of the signal
    static constexpr std::string_view killText = "KILL";
    static constexpr std::string_view doneText = "DONE";

    // publish the signal again after every wait, a subscriber may have joined late
    std::vector<bool> workerDone(workerTaskCounts.size(), false);
    size_t doneCounter = 0;
    std::vector<std::string> texts;
    Poller::Poller poller;
    const size_t sinkIndex = poller.add(sink, Poller::PollEventType::READABLE);
    while (doneCounter < workerTaskCounts.size() && clock.getTime() < deadline) {
        // publish the signal, a PUB socket never waits
        if (!sendTexts(killPublisher, clock, deadline, {std::string(killText)})) {
            return false;
        }

        // wait for the DONE messages of the workers that got the signal
        if (poller.poll(Settings::POLL_PERIOD_MSEC) != Poller::PollStatusType::READY
            || !poller.getReadable(sinkIndex)) {
            continue;
        }
        while (receiveTexts(sink, texts) == Definitions::SocketStatusType::RECEIVED) {
            // a message must be the first DONE of a worker
            uint64_t workerIndex = 0;
            uint64_t taskCounter = 0;
            if (texts.size() != 3 || texts.at(0) != doneText
                || !Utils::parseUint64(texts.at(1), workerIndex)
                || !Utils::parseUint64(texts.at(2), taskCounter)
                || workerIndex >= workerTaskCounts.size()
                || workerDone.at(static_cast<size_t>(workerIndex))) {
                continue;
            }

            // keep the task count of the worker
            workerDone.at(static_cast<size_t>(workerIndex)) = true;
            workerTaskCounts.at(static_cast<size_t>(workerIndex)) = static_cast<uint32_t>(
                taskCounter);
            ++doneCounter;
        }
    }

    // every worker must be done
    return doneCounter == workerTaskCounts.size();
}
