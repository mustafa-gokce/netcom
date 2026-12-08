#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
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
#include "../transport/include/ThreadPipe.h"

/*
 * Get whether the poll result lets the loop of the caller go on.
 */
[[nodiscard]] bool getPollUsable(netcom::Poller::PollStatusType pollStatusType);

/*
 * Send the text as a message of one frame, wait until the PAIR has a peer or the deadline passes.
 * Get false on a timeout or an error.
 */
[[nodiscard]] bool sendTextWithin(netcom::Socket::Socket &socket,
                                  const netcom::Clock::Clock &clock,
                                  std::chrono::milliseconds deadline,
                                  const std::string &text);

/*
 * Receive a message of one frame as text, wait until it arrives or the deadline passes.
 * Get false on a timeout or an error.
 */
[[nodiscard]] bool receiveTextWithin(netcom::Socket::Socket &socket,
                                     const netcom::Clock::Clock &clock,
                                     std::chrono::milliseconds deadline,
                                     std::string &text);

/*
 * Wait until the counter of the bound legs has the given value or the deadline passes, get false on a timeout.
 */
[[nodiscard]] bool waitForBoundLegs(const std::atomic<uint32_t> &boundCounter,
                                    const netcom::Clock::Clock &clock,
                                    uint32_t legCount,
                                    std::chrono::milliseconds deadline);

/*
 * Body of a runner thread of the relay: take the baton from the previous leg, write the name on it and pass it on.
 * The runner opens both of its sockets in its own thread.
 * It binds the next leg first and connects the previous leg after every leg is bound.
 */
void runRunner(netcom::Context::Context &context,
               const std::string &previousEndpoint,
               const std::string &nextEndpoint,
               const std::string &name,
               uint32_t legCount,
               std::atomic<uint32_t> &boundCounter,
               std::atomic<bool> &passed);

/*
 * Send a command through the thread pipe, wait until the pipe has a peer or the deadline passes.
 * Get false on a timeout or an error.
 */
[[nodiscard]] bool sendCommandWithin(netcom::ThreadPipe::ThreadPipe &threadPipe,
                                     const netcom::Clock::Clock &clock,
                                     std::chrono::milliseconds deadline,
                                     netcom::Definitions::ThreadCommandType threadCommandType);

/*
 * Wait for a command of the thread pipe and get the status of the last receive.
 * WOULD_BLOCK says that no command came before the deadline.
 */
[[nodiscard]] netcom::Definitions::SocketStatusType receiveCommandWithin(
    netcom::ThreadPipe::ThreadPipe &threadPipe,
    const netcom::Clock::Clock &clock,
    std::chrono::milliseconds deadline,
    netcom::Definitions::ThreadCommandType &threadCommandType);

/*
 * Body of the worker thread of the thread pipe: answer STATUS with STATUS and stop on STOP.
 * The worker opens its end of the pipe in its own thread and gives up at the deadline.
 */
void runPipeWorker(netcom::ThreadPipe::ThreadPipe &workerPipe,
                   std::chrono::milliseconds deadline,
                   std::atomic<uint32_t> &statusCounter);

/*
 * Run the relay race of three threads over three pairs of PAIR sockets, the baton is a text that every runner extends.
 */
[[nodiscard]] bool runRelay(netcom::Context::Context &context,
                            const netcom::Clock::Clock &clock,
                            std::chrono::milliseconds deadline);

/*
 * Run the commands STATUS, UNKNOWN and STOP over a thread pipe between this thread and a worker thread.
 */
[[nodiscard]] bool runThreadPipe(netcom::Context::Context &context,
                                 const netcom::Clock::Clock &clock,
                                 std::chrono::milliseconds deadline);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_12_pair_threads", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // settings of the example
    static constexpr std::chrono::milliseconds exampleTimeout = 10 * 1000ms;

    // both parts share one context and one deadline
    Context::Context context;
    const HostClock::HostClock clock;
    const std::chrono::milliseconds deadline = clock.getTime() + exampleTimeout;

    // the relay race passes a baton through three threads
    Utils::printLine("part 1: a relay race over PAIR sockets");
    if (!runRelay(context, clock, deadline)) {
        Utils::logWarning("The relay race did not finish");
        return 1;
    }

    // the thread pipe sends commands between two threads
    Utils::printLine("part 2: commands over a thread pipe");
    if (!runThreadPipe(context, clock, deadline)) {
        Utils::logWarning("The thread pipe did not work as expected");
        return 1;
    }

    // example finished successfully
    return 0;
}

bool getPollUsable(const netcom::Poller::PollStatusType pollStatusType)
{
    using namespace netcom;

    // a ready, timed out or interrupted poll is polled again
    return pollStatusType == Poller::PollStatusType::READY
           || pollStatusType == Poller::PollStatusType::TIMED_OUT
           || pollStatusType == Poller::PollStatusType::INTERRUPTED;
}

bool sendTextWithin(netcom::Socket::Socket &socket,
                    const netcom::Clock::Clock &clock,
                    const std::chrono::milliseconds deadline,
                    const std::string &text)
{
    using namespace netcom;

    // watch the socket until it takes a message
    Poller::Poller poller;
    [[maybe_unused]] const size_t socketIndex = poller.add(socket, Poller::PollEventType::WRITABLE);
    while (clock.getTime() < deadline) {
        // try to send, a PAIR without a peer would block
        std::vector<zmq::message_t> frames;
        frames.emplace_back(text.data(), text.size());
        const Definitions::SocketStatusType sendStatusType = socket.send(frames, true);
        if (sendStatusType == Definitions::SocketStatusType::SENT) {
            return true;
        }

        // any other result than a missing peer is a failure
        if (sendStatusType != Definitions::SocketStatusType::WOULD_BLOCK) {
            return false;
        }

        // wait for the peer
        if (!getPollUsable(poller.poll(Settings::POLL_PERIOD_MSEC))) {
            return false;
        }
    }

    // the deadline passed
    return false;
}

bool receiveTextWithin(netcom::Socket::Socket &socket,
                       const netcom::Clock::Clock &clock,
                       const std::chrono::milliseconds deadline,
                       std::string &text)
{
    using namespace netcom;

    // watch the socket until it has a message
    Poller::Poller poller;
    [[maybe_unused]] const size_t socketIndex = poller.add(socket, Poller::PollEventType::READABLE);
    while (clock.getTime() < deadline) {
        // try to receive
        std::vector<zmq::message_t> frames;
        const Definitions::SocketStatusType receiveStatusType = socket.receive(frames, true);
        if (receiveStatusType == Definitions::SocketStatusType::RECEIVED) {
            text = frames.at(0).to_string();
            return true;
        }

        // any other result than an empty socket is a failure
        if (receiveStatusType != Definitions::SocketStatusType::WOULD_BLOCK) {
            return false;
        }

        // wait for the message
        if (!getPollUsable(poller.poll(Settings::POLL_PERIOD_MSEC))) {
            return false;
        }
    }

    // the deadline passed
    return false;
}

bool waitForBoundLegs(const std::atomic<uint32_t> &boundCounter,
                      const netcom::Clock::Clock &clock,
                      const uint32_t legCount,
                      const std::chrono::milliseconds deadline)
{
    // give the other threads the processor until every leg is bound
    while (boundCounter < legCount && clock.getTime() < deadline) {
        std::this_thread::yield();
    }

    // expose whether every leg is bound
    return boundCounter >= legCount;
}

void runRunner(netcom::Context::Context &context,
               const std::string &previousEndpoint,
               const std::string &nextEndpoint,
               const std::string &name,
               const uint32_t legCount,
               std::atomic<uint32_t> &boundCounter,
               std::atomic<bool> &passed)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // settings of the runner
    static constexpr std::chrono::milliseconds legTimeout = 5 * 1000ms;

    // the runner binds the leg in front of it first and tells that it is bound
    const HostClock::HostClock clock;
    const std::chrono::milliseconds deadline = clock.getTime() + legTimeout;
    Socket::Socket previousSocket(context, Definitions::SocketType::PAIR, name + " behind");
    Socket::Socket nextSocket(context, Definitions::SocketType::PAIR, name + " ahead");
    if (nextSocket.open() != Definitions::SocketStatusType::OPENED
        || nextSocket.bind(nextEndpoint) != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = name + " can not bind its leg";
        Utils::logWarning(warningMessage);
        return;
    }
    ++boundCounter;

    // connect the leg behind it after every leg is bound
    if (!waitForBoundLegs(boundCounter, clock, legCount, deadline)
        || previousSocket.open() != Definitions::SocketStatusType::OPENED
        || previousSocket.connect(previousEndpoint) != Definitions::SocketStatusType::CONNECTED) {
        // warn the user
        const std::string warningMessage = name + " can not connect its leg";
        Utils::logWarning(warningMessage);
        return;
    }

    // baton must arrive from the leg behind
    std::string baton;
    if (!receiveTextWithin(previousSocket, clock, deadline, baton)) {
        // warn the user
        const std::string warningMessage = name + " got no baton";
        Utils::logWarning(warningMessage);
        return;
    }

    // write the name on the baton and pass it on
    const std::string holdLine = name + " holds the baton \"" + baton + "\"";
    Utils::printLine(holdLine);
    passed = sendTextWithin(nextSocket, clock, deadline, baton + " > " + name);
}

bool sendCommandWithin(netcom::ThreadPipe::ThreadPipe &threadPipe,
                       const netcom::Clock::Clock &clock,
                       const std::chrono::milliseconds deadline,
                       const netcom::Definitions::ThreadCommandType threadCommandType)
{
    using namespace netcom;

    // watch the socket of the pipe until it takes a command
    Poller::Poller poller;
    [[maybe_unused]] const size_t socketIndex = poller.add(threadPipe.getSocket(),
                                                           Poller::PollEventType::WRITABLE);
    while (clock.getTime() < deadline) {
        // try to send, a pipe whose other end is not connected yet gives WOULD_BLOCK
        const Definitions::SocketStatusType sendStatusType = threadPipe.sendCommand(
            threadCommandType);
        if (sendStatusType == Definitions::SocketStatusType::SENT) {
            return true;
        }

        // any other result than a missing peer is a failure
        if (sendStatusType != Definitions::SocketStatusType::WOULD_BLOCK) {
            return false;
        }

        // wait for the other end
        if (!getPollUsable(poller.poll(Settings::POLL_PERIOD_MSEC))) {
            return false;
        }
    }

    // the deadline passed
    return false;
}

netcom::Definitions::SocketStatusType receiveCommandWithin(
    netcom::ThreadPipe::ThreadPipe &threadPipe,
    const netcom::Clock::Clock &clock,
    const std::chrono::milliseconds deadline,
    netcom::Definitions::ThreadCommandType &threadCommandType)
{
    using namespace netcom;

    // watch the socket of the pipe until it has a command
    Poller::Poller poller;
    [[maybe_unused]] const size_t socketIndex = poller.add(threadPipe.getSocket(),
                                                           Poller::PollEventType::READABLE);
    Definitions::SocketStatusType receiveStatusType = Definitions::SocketStatusType::WOULD_BLOCK;
    while (clock.getTime() < deadline) {
        // try to receive, any other result than an empty pipe ends the wait
        receiveStatusType = threadPipe.receiveCommand(threadCommandType, true);
        if (receiveStatusType != Definitions::SocketStatusType::WOULD_BLOCK) {
            return receiveStatusType;
        }

        // wait for the command, a poll that failed ends the wait
        const Poller::PollStatusType pollStatusType = poller.poll(Settings::POLL_PERIOD_MSEC);
        if (!getPollUsable(pollStatusType)) {
            return Definitions::SocketStatusType::RECEIVE_FAILED;
        }
    }

    // the deadline passed
    return receiveStatusType;
}

void runPipeWorker(netcom::ThreadPipe::ThreadPipe &workerPipe,
                   const std::chrono::milliseconds deadline,
                   std::atomic<uint32_t> &statusCounter)
{
    using namespace netcom;

    // the worker opens its end in this thread, which becomes its owner
    if (workerPipe.open() != Definitions::SocketStatusType::CONNECTED) {
        Utils::logWarning("The worker can not open its end of the thread pipe");
        return;
    }

    // answer every STATUS command until STOP or the deadline
    const HostClock::HostClock clock;
    bool stopped = false;
    while (!stopped && clock.getTime() < deadline) {
        // a command must arrive, an empty pipe at the deadline or a failure ends the loop
        Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
        if (receiveCommandWithin(workerPipe, clock, deadline, threadCommandType)
            != Definitions::SocketStatusType::RECEIVED) {
            break;
        }

        // STOP ends the loop
        if (threadCommandType == Definitions::ThreadCommandType::STOP) {
            stopped = true;
            continue;
        }

        // a command other than STATUS has no answer
        if (threadCommandType != Definitions::ThreadCommandType::STATUS) {
            continue;
        }

        // answer STATUS with STATUS, the answer says that the worker is alive
        ++statusCounter;
        if (!sendCommandWithin(workerPipe, clock, deadline, Definitions::ThreadCommandType::STATUS)) {
            Utils::logWarning("The worker can not answer a status command");
        }
    }

    // close the end in the thread that opened it
    workerPipe.close();
}

bool runRelay(netcom::Context::Context &context,
              const netcom::Clock::Clock &clock,
              const std::chrono::milliseconds deadline)
{
    using namespace netcom;

    // three legs: main to one, one to two, two to main, each leg is bound by the thread that sends on it
    static constexpr uint32_t legCount = 3;
    static constexpr std::string_view expectedBaton = "main > runner one > runner two";
    const std::string firstLeg = Endpoint::getInprocEndpoint("relay.first");
    const std::string secondLeg = Endpoint::getInprocEndpoint("relay.second");
    const std::string thirdLeg = Endpoint::getInprocEndpoint("relay.third");

    // this thread starts and ends the race, so it binds the first leg and connects the third
    Socket::Socket startSocket(context, Definitions::SocketType::PAIR, "main start");
    Socket::Socket finishSocket(context, Definitions::SocketType::PAIR, "main finish");
    if (startSocket.open() != Definitions::SocketStatusType::OPENED
        || startSocket.bind(firstLeg) != Definitions::SocketStatusType::BOUND) {
        Utils::logWarning("Main can not bind the first leg");
        return false;
    }

    // start the runners, every thread binds its leg before any thread connects, see the guide for the reason
    std::atomic<uint32_t> boundCounter(1);
    std::atomic<bool> firstPassed(false);
    std::atomic<bool> secondPassed(false);
    std::thread firstRunner(runRunner,
                            std::ref(context),
                            firstLeg,
                            secondLeg,
                            "runner one",
                            legCount,
                            std::ref(boundCounter),
                            std::ref(firstPassed));
    std::thread secondRunner(runRunner,
                             std::ref(context),
                             secondLeg,
                             thirdLeg,
                             "runner two",
                             legCount,
                             std::ref(boundCounter),
                             std::ref(secondPassed));

    // connect the third leg after every leg is bound, hand over the baton and wait until it comes back
    std::string baton;
    const bool batonReturned = waitForBoundLegs(boundCounter, clock, legCount, deadline)
                               && finishSocket.open() == Definitions::SocketStatusType::OPENED
                               && finishSocket.connect(thirdLeg)
                                      == Definitions::SocketStatusType::CONNECTED
                               && sendTextWithin(startSocket, clock, deadline, "main")
                               && receiveTextWithin(finishSocket, clock, deadline, baton);
    firstRunner.join();
    secondRunner.join();

    // baton must have passed every runner
    if (!batonReturned || !firstPassed || !secondPassed) {
        return false;
    }
    const std::string returnedLine = "main got the baton back: \"" + baton + "\"";
    Utils::printLine(returnedLine);

    // expose whether the baton carries every name in the order of the legs
    return baton == expectedBaton;
}

bool runThreadPipe(netcom::Context::Context &context,
                   const netcom::Clock::Clock &clock,
                   const std::chrono::milliseconds deadline)
{
    using namespace netcom;

    // settings of the thread pipe part
    static constexpr uint32_t statusRequestCount = 3;

    // this thread owns the bound end, the worker thread opens the connected end
    const std::string pipeEndpoint = Endpoint::getInprocEndpoint("pair.pipe");
    ThreadPipe::ThreadPipe ownerPipe(context, pipeEndpoint, true);
    ThreadPipe::ThreadPipe workerPipe(context, pipeEndpoint, false);
    if (ownerPipe.open() != Definitions::SocketStatusType::BOUND) {
        Utils::logWarning("Main can not open the bound end of the thread pipe");
        return false;
    }
    std::atomic<uint32_t> statusCounter(0);
    std::thread workerThread(runPipeWorker, std::ref(workerPipe), deadline, std::ref(statusCounter));

    // ask for the status, every answer proves that the worker is alive, the first send waits for its connect
    bool pipeWorked = true;
    for (uint32_t askCounter = 1; pipeWorked && askCounter <= statusRequestCount; ++askCounter) {
        Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
        pipeWorked = sendCommandWithin(ownerPipe,
                                       clock,
                                       deadline,
                                       Definitions::ThreadCommandType::STATUS)
                     && receiveCommandWithin(ownerPipe, clock, deadline, threadCommandType)
                            == Definitions::SocketStatusType::RECEIVED
                     && threadCommandType == Definitions::ThreadCommandType::STATUS;
        if (pipeWorked) {
            const std::string answeredLine = "status " + std::to_string(askCounter)
                                             + " answered by the worker";
            Utils::printLine(answeredLine);
        }
    }

    // the command UNKNOWN is never sent
    const Definitions::SocketStatusType unknownStatusType = ownerPipe.sendCommand(
        Definitions::ThreadCommandType::UNKNOWN);
    const std::string unknownLine = "sending UNKNOWN gives "
                                    + std::string(
                                        Definitions::fromSocketStatusType(unknownStatusType));
    Utils::printLine(unknownLine);

    // the end of the worker belongs to the worker thread, this thread is refused
    const Definitions::SocketStatusType wrongThreadStatusType = workerPipe.sendCommand(
        Definitions::ThreadCommandType::STOP);
    const std::string wrongThreadLine = "using the worker end in this thread gives "
                                        + std::string(Definitions::fromSocketStatusType(
                                            wrongThreadStatusType));
    Utils::printLine(wrongThreadLine);

    // stop the worker and wait until its thread ends, a worker that got no STOP ends at the deadline
    const bool stopSent = sendCommandWithin(ownerPipe,
                                            clock,
                                            deadline,
                                            Definitions::ThreadCommandType::STOP);
    workerThread.join();
    ownerPipe.close();
    const std::string stoppedLine = "the worker answered " + std::to_string(statusCounter)
                                    + " status commands and stopped";
    Utils::printLine(stoppedLine);

    // expose whether every step had the expected result
    return pipeWorked && unknownStatusType == Definitions::SocketStatusType::SEND_FAILED
           && wrongThreadStatusType == Definitions::SocketStatusType::WRONG_THREAD && stopSent
           && statusCounter == statusRequestCount;
}
