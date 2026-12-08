#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Clock.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"

/*
 * Timer function of zmq::timers: count one tick in the counter that the argument points to.
 * The function runs inside timers.execute() in the thread of the loop.
 */
void onTimer(int timerId, void *argument);

/*
 * Send the text to the socket as a message of one frame without waiting.
 */
[[nodiscard]] bool sendText(netcom::Socket::Socket &socket, const std::string &text);

/*
 * Receive every message that waits on the socket, until the socket would block, and get their number.
 */
[[nodiscard]] uint32_t drainSocket(netcom::Socket::Socket &socket);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t defaultSeconds = 3;
    static constexpr uint64_t maximumSeconds = 86400;
    CommandLine::CommandLine commandLine("netcom_example_17_poll_and_timers", "");
    commandLine.addNumberOption("--seconds",
                                "N",
                                "run time in seconds, 0 runs until Ctrl-C",
                                defaultSeconds,
                                0,
                                maximumSeconds);
    commandLine.addNote("It polls two sockets and runs three timers.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const uint64_t seconds = commandLine.getNumber("--seconds");

    // settings of the example
    static constexpr std::chrono::milliseconds firstInterval = 100ms;
    static constexpr std::chrono::milliseconds secondInterval = 250ms;
    static constexpr std::chrono::milliseconds reportInterval = 1000ms;
    static constexpr std::chrono::milliseconds fasterInterval = 50ms;

    // a signal clears the running flag, the loop checks it after every poll
    Utils::installStopHandlers();

    // two PULL sockets that the loop polls, each fed by a PUSH socket, all four live in this thread
    Context::Context context;
    const HostClock::HostClock clock;
    Socket::Socket firstPull(context, Definitions::SocketType::PULL, "first pull");
    Socket::Socket secondPull(context, Definitions::SocketType::PULL, "second pull");
    Socket::Socket firstPush(context, Definitions::SocketType::PUSH, "first push");
    Socket::Socket secondPush(context, Definitions::SocketType::PUSH, "second push");
    const std::string firstEndpoint = Endpoint::getInprocEndpoint("poll.first");
    const std::string secondEndpoint = Endpoint::getInprocEndpoint("poll.second");
    if (firstPull.open() != Definitions::SocketStatusType::OPENED
        || firstPull.bind(firstEndpoint) != Definitions::SocketStatusType::BOUND
        || secondPull.open() != Definitions::SocketStatusType::OPENED
        || secondPull.bind(secondEndpoint) != Definitions::SocketStatusType::BOUND
        || firstPush.open() != Definitions::SocketStatusType::OPENED
        || firstPush.connect(firstEndpoint) != Definitions::SocketStatusType::CONNECTED
        || secondPush.open() != Definitions::SocketStatusType::OPENED
        || secondPush.connect(secondEndpoint) != Definitions::SocketStatusType::CONNECTED) {
        Utils::logWarning("Can not open the sockets of the loop");
        return 1;
    }

    // the poll items name the sockets by their libzmq handles and the events to wait for
    std::vector<zmq_pollitem_t> pollItems;
    pollItems.push_back({firstPull.getHandle(), 0, ZMQ_POLLIN, 0});
    pollItems.push_back({secondPull.getHandle(), 0, ZMQ_POLLIN, 0});

    // three timers: two feed the sockets, the third reports; each callback counts its ticks
    uint32_t firstTicks = 0;
    uint32_t secondTicks = 0;
    uint32_t reportTicks = 0;
    zmq::timers timers;
    const zmq::timers::id_t firstTimer = timers.add(firstInterval, onTimer, &firstTicks);
    const zmq::timers::id_t secondTimer = timers.add(secondInterval, onTimer, &secondTicks);
    [[maybe_unused]] const zmq::timers::id_t reportTimer = timers.add(reportInterval,
                                                                      onTimer,
                                                                      &reportTicks);

    // the loop runs for the given seconds, 0 seconds run until Ctrl-C
    const std::chrono::milliseconds endTime = clock.getTime()
                                              + std::chrono::seconds(static_cast<int64_t>(seconds));
    uint32_t firstSent = 0;
    uint32_t secondSent = 0;
    uint32_t firstReceived = 0;
    uint32_t secondReceived = 0;
    uint32_t handledReports = 0;
    bool loopFailed = false;
    Utils::printLine("polling two sockets with three timers, press Ctrl-C to stop");
    while (!loopFailed && Utils::getRunning() && (seconds == 0 || clock.getTime() < endTime)) {
        // sleep in the poll until the next timer is due, but never longer than a poll period
        const std::chrono::milliseconds waitTime = std::min(timers.timeout().value_or(
                                                                Settings::POLL_PERIOD_MSEC),
                                                            Settings::POLL_PERIOD_MSEC);

        // the C function reports an error number, on Linux a signal gives EINTR and the loop goes round again
        const int32_t waitMilliseconds = static_cast<int32_t>(waitTime.count());
        const int readyCount = zmq_poll(pollItems.data(),
                                        static_cast<int>(pollItems.size()),
                                        waitMilliseconds);
        if (readyCount == -1 && zmq_errno() != EINTR) {
            // warn the user
            const std::string warningMessage = "The poll failed ("
                                               + std::string(zmq_strerror(zmq_errno())) + ")";
            Utils::logWarning(warningMessage);
            loopFailed = true;
            continue;
        }

        // drain every socket that has a message, a socket may hold many of them
        if (readyCount > 0 && (pollItems.at(0).revents & ZMQ_POLLIN) != 0) {
            firstReceived += drainSocket(firstPull);
        }
        if (readyCount > 0 && (pollItems.at(1).revents & ZMQ_POLLIN) != 0) {
            secondReceived += drainSocket(secondPull);
        }

        // run the timers that are due
        timers.execute();

        // every tick of a feeding timer sends one message
        while (firstSent < firstTicks) {
            loopFailed = !sendText(firstPush, "first " + std::to_string(firstSent + 1))
                         || loopFailed;
            ++firstSent;
        }
        while (secondSent < secondTicks) {
            loopFailed = !sendText(secondPush, "second " + std::to_string(secondSent + 1))
                         || loopFailed;
            ++secondSent;
        }

        // every tick of the report timer prints the counters, the first two reports change the timers
        while (handledReports < reportTicks) {
            ++handledReports;
            const std::string reportLine = "report " + std::to_string(handledReports) + ": "
                                           + std::to_string(firstReceived)
                                           + " from the first socket, "
                                           + std::to_string(secondReceived)
                                           + " from the second socket";
            Utils::printLine(reportLine);

            // the first report makes the first timer faster
            if (handledReports == 1) {
                timers.set_interval(firstTimer, fasterInterval);
                const std::string fasterLine = "the first timer now ticks every "
                                               + std::to_string(fasterInterval.count()) + " ms";
                Utils::printLine(fasterLine);
            }

            // the second report cancels the second timer
            else if (handledReports == 2) {
                timers.cancel(secondTimer);
                Utils::printLine("the second timer is cancelled");
            }
        }
    }

    // the loop ended by time, by Ctrl-C or by a failure, take the messages that are still queued
    const std::string endText = Utils::getRunning() ? "the time is over" : "stop signal received";
    Utils::printLine(loopFailed ? "the loop failed" : endText);
    const std::chrono::milliseconds drainDeadline = clock.getTime() + Settings::POLL_PERIOD_MSEC;
    while (firstReceived < firstSent && clock.getTime() < drainDeadline) {
        firstReceived += drainSocket(firstPull);
    }
    while (secondReceived < secondSent && clock.getTime() < drainDeadline) {
        secondReceived += drainSocket(secondPull);
    }

    // no message may be lost
    const std::string countLine = "the first socket got " + std::to_string(firstReceived) + " of "
                                  + std::to_string(firstSent) + " messages, the second socket "
                                  + std::to_string(secondReceived) + " of "
                                  + std::to_string(secondSent);
    Utils::printLine(countLine);
    if (loopFailed || firstReceived != firstSent || secondReceived != secondSent) {
        Utils::logWarning("The loop failed or lost messages");
        return 1;
    }

    // close the sockets in this thread, the context terminates when main returns
    Utils::printLine("Closing the sockets");
    firstPush.close();
    secondPush.close();
    firstPull.close();
    secondPull.close();
    Utils::printLine("Closed the sockets");

    // example finished successfully
    return 0;
}

void onTimer([[maybe_unused]] const int timerId, void *argument)
{
    // count the tick in the counter of the timer
    uint32_t *tickCounter = static_cast<uint32_t *>(argument);
    ++(*tickCounter);
}

bool sendText(netcom::Socket::Socket &socket, const std::string &text)
{
    using namespace netcom;

    // send one frame without waiting
    std::vector<zmq::message_t> frames;
    frames.emplace_back(text.data(), text.size());

    // expose whether the message was queued
    return socket.send(frames, true) == Definitions::SocketStatusType::SENT;
}

uint32_t drainSocket(netcom::Socket::Socket &socket)
{
    using namespace netcom;

    // one ready report can stand for many messages, the loop reads until WOULD_BLOCK to take them all
    uint32_t receivedCounter = 0;
    std::vector<zmq::message_t> frames;
    while (socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
        ++receivedCounter;
    }

    // expose the number of messages
    return receivedCounter;
}
