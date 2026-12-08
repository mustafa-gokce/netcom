#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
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
#include "../transport/include/GenericWorker.h"
#include "../transport/include/Reactor.h"
#include "../transport/include/Socket.h"

class MockEchoWorker final : public netcom::GenericWorker::GenericWorker
{
public:
    /*
     * Mock worker that echoes every message of its PULL socket on its PUSH socket.
     * Its thread binds the endpoint of the ticks and connects to the endpoint of the acknowledgements.
     * Its destructor stops the thread, as every leaf worker must do.
     */
    explicit MockEchoWorker(netcom::Context::Context &context,
                            const netcom::Clock::Clock &clock,
                            const std::string_view name,
                            const std::string &tickEndpoint,
                            const std::string &acknowledgementEndpoint)
        : netcom::GenericWorker::GenericWorker(context, clock, name)
        , tickEndpoint(tickEndpoint)
        , acknowledgementEndpoint(acknowledgementEndpoint)
        , tickSocket(context, netcom::Definitions::SocketType::PULL, std::string(name) + " ticks")
        , acknowledgementSocket(context,
                                netcom::Definitions::SocketType::PUSH,
                                std::string(name) + " acknowledgements")
        , echoCounter(0)
    {}
    ~MockEchoWorker() final
    {
        // NOTE: the thread uses the members of this class, so it must end before they are destroyed
        this->stop();
    }

    // delete copy constructor and copy assignment operator
    MockEchoWorker(const MockEchoWorker &) = delete;
    MockEchoWorker &operator=(const MockEchoWorker &) = delete;

    // delete move constructor and move assignment operator
    MockEchoWorker(MockEchoWorker &&) = delete;
    MockEchoWorker &operator=(MockEchoWorker &&) = delete;

public:
    /*
     * Listen for a tick and send it back as it is.
     */
    void onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                           std::vector<zmq::message_t> &frames) final
    {
        using namespace netcom;

        // the frames of the tick go back to the ticker without a change
        ++this->echoCounter;
        if (this->acknowledgementSocket.send(frames, true) != Definitions::SocketStatusType::SENT) {
            Utils::logWarning("The echo worker can not send an acknowledgement");
        }
    }

    /*
     * Check the timers, the echo worker has none.
     */
    void maintain([[maybe_unused]] const std::chrono::milliseconds currentTime) final {}

public:
    /*
     * Get the number of ticks that the worker echoed.
     */
    [[nodiscard]] uint32_t getEchoCounter() const { return this->echoCounter; }

protected:
    /*
     * Open the sockets in the thread of the worker and let the reactor watch the PULL socket.
     */
    [[nodiscard]] bool openSockets(netcom::Reactor::Reactor &reactor) final
    {
        using namespace netcom;

        // the sockets belong to the thread that opens them
        if (this->tickSocket.open() != Definitions::SocketStatusType::OPENED
            || this->tickSocket.bind(this->tickEndpoint) != Definitions::SocketStatusType::BOUND
            || this->acknowledgementSocket.open() != Definitions::SocketStatusType::OPENED
            || this->acknowledgementSocket.connect(this->acknowledgementEndpoint)
                   != Definitions::SocketStatusType::CONNECTED) {
            return false;
        }

        // the reactor hands the ticks to onReceivedMessage
        [[maybe_unused]] const size_t socketIndex = reactor.addSocket(this->tickSocket);
        return true;
    }

    /*
     * Close the sockets in the thread of the worker.
     */
    void closeSockets() final
    {
        // close both sockets, closing a socket that is not open does nothing
        this->acknowledgementSocket.close();
        this->tickSocket.close();
    }

private:
    const std::string tickEndpoint;               // endpoint that the worker binds
    const std::string acknowledgementEndpoint;    // endpoint that the worker connects to
    netcom::Socket::Socket tickSocket;            // PULL socket of the ticks
    netcom::Socket::Socket acknowledgementSocket; // PUSH socket of the acknowledgements
    std::atomic<uint32_t> echoCounter;            // echoed ticks
};

class MockTickerWorker final : public netcom::GenericWorker::GenericWorker
{
public:
    /*
     * Mock worker that sends a tick on its PUSH socket once per tick period of the clock and counts the replies.
     * Its timer is checked in maintain, which the reactor calls after every poll.
     * Its destructor stops the thread, as every leaf worker must do.
     */
    explicit MockTickerWorker(netcom::Context::Context &context,
                              const netcom::Clock::Clock &clock,
                              const std::string_view name,
                              const std::string &tickEndpoint,
                              const std::string &acknowledgementEndpoint,
                              const std::chrono::milliseconds tickPeriod)
        : netcom::GenericWorker::GenericWorker(context, clock, name)
        , tickEndpoint(tickEndpoint)
        , acknowledgementEndpoint(acknowledgementEndpoint)
        , tickPeriod(tickPeriod)
        , tickSocket(context, netcom::Definitions::SocketType::PUSH, std::string(name) + " ticks")
        , acknowledgementSocket(context,
                                netcom::Definitions::SocketType::PULL,
                                std::string(name) + " acknowledgements")
        , ticking(true)
        , tickingStopped(false)
        , tickCounter(0)
        , acknowledgementCounter(0)
        , lastTickTime(0)
    {}
    ~MockTickerWorker() final
    {
        // NOTE: the thread uses the members of this class, so it must end before they are destroyed
        this->stop();
    }

    // delete copy constructor and copy assignment operator
    MockTickerWorker(const MockTickerWorker &) = delete;
    MockTickerWorker &operator=(const MockTickerWorker &) = delete;

    // delete move constructor and move assignment operator
    MockTickerWorker(MockTickerWorker &&) = delete;
    MockTickerWorker &operator=(MockTickerWorker &&) = delete;

public:
    /*
     * Listen for an acknowledgement and print the round trip time of the tick, measured on the clock.
     */
    void onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                           [[maybe_unused]] std::vector<zmq::message_t> &frames) final
    {
        using namespace netcom;

        // count the acknowledgement and print its round trip, the ticks never overlap
        ++this->acknowledgementCounter;
        const std::chrono::milliseconds roundTripTime = this->getClock().getTime()
                                                        - this->lastTickTime;
        const std::string echoedLine = "tick " + std::to_string(this->acknowledgementCounter)
                                       + " was echoed by the other thread after "
                                       + std::to_string(roundTripTime.count()) + " ms";
        Utils::printLine(echoedLine);
    }

    /*
     * Check the timer against the current time and send a tick when the tick period has passed.
     */
    void maintain(const std::chrono::milliseconds currentTime) final
    {
        using namespace netcom;

        // the ticker may be asked to stop ticking, it confirms in its own thread that no tick follows
        if (!this->ticking) {
            this->tickingStopped = true;
            return;
        }

        // a tick is due once per tick period
        if (currentTime - this->lastTickTime < this->tickPeriod) {
            return;
        }

        // send the number of the tick without waiting, a full queue gives WOULD_BLOCK and the next call tries again
        std::vector<zmq::message_t> frames;
        const std::string text = std::to_string(this->tickCounter + 1);
        frames.emplace_back(text.data(), text.size());
        if (this->tickSocket.send(frames, true) != Definitions::SocketStatusType::SENT) {
            return;
        }

        // keep the time of the tick, the acknowledgement measures from it
        this->lastTickTime = currentTime;
        ++this->tickCounter;
    }

public:
    /*
     * Ask the worker to stop its ticks, any thread may call it.
     * The ticks stop at the next maintain, getTickingStopped tells when.
     */
    void stopTicking() { this->ticking = false; }

    /*
     * Get whether the thread of the worker saw the request to stop the ticks, no tick follows then.
     */
    [[nodiscard]] bool getTickingStopped() const { return this->tickingStopped; }

    /*
     * Get the number of ticks that the worker sent.
     */
    [[nodiscard]] uint32_t getTickCounter() const { return this->tickCounter; }

    /*
     * Get the number of acknowledgements that the worker received.
     */
    [[nodiscard]] uint32_t getAcknowledgementCounter() const
    {
        return this->acknowledgementCounter;
    }

protected:
    /*
     * Open the sockets in the thread of the worker and let the reactor watch the PULL socket.
     */
    [[nodiscard]] bool openSockets(netcom::Reactor::Reactor &reactor) final
    {
        using namespace netcom;

        // the sockets belong to the thread that opens them
        if (this->tickSocket.open() != Definitions::SocketStatusType::OPENED
            || this->tickSocket.connect(this->tickEndpoint)
                   != Definitions::SocketStatusType::CONNECTED
            || this->acknowledgementSocket.open() != Definitions::SocketStatusType::OPENED
            || this->acknowledgementSocket.bind(this->acknowledgementEndpoint)
                   != Definitions::SocketStatusType::BOUND) {
            return false;
        }

        // the first tick is due one tick period after the start
        this->lastTickTime = this->getClock().getTime();

        // the reactor hands the acknowledgements to onReceivedMessage
        [[maybe_unused]] const size_t socketIndex = reactor.addSocket(this->acknowledgementSocket);
        return true;
    }

    /*
     * Close the sockets in the thread of the worker.
     */
    void closeSockets() final
    {
        // close both sockets, closing a socket that is not open does nothing
        this->tickSocket.close();
        this->acknowledgementSocket.close();
    }

private:
    const std::string tickEndpoint;               // endpoint that the worker connects to
    const std::string acknowledgementEndpoint;    // endpoint that the worker binds
    const std::chrono::milliseconds tickPeriod;   // time between two ticks
    netcom::Socket::Socket tickSocket;            // PUSH socket of the ticks
    netcom::Socket::Socket acknowledgementSocket; // PULL socket of the acknowledgements
    std::atomic<bool> ticking;                    // worker may send ticks
    std::atomic<bool> tickingStopped;             // thread of the worker sends no more ticks
    std::atomic<uint32_t> tickCounter;            // sent ticks
    std::atomic<uint32_t> acknowledgementCounter; // received acknowledgements
    std::chrono::milliseconds lastTickTime;       // time of the last tick in the worker thread
};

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
    CommandLine::CommandLine commandLine("netcom_example_18_reactor", "");
    commandLine.addNumberOption("--seconds",
                                "N",
                                "run time in seconds, 0 runs until Ctrl-C",
                                defaultSeconds,
                                0,
                                maximumSeconds);
    commandLine.addNote("It runs two workers, each on its own reactor.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const uint64_t seconds = commandLine.getNumber("--seconds");

    // settings of the example
    static constexpr std::chrono::milliseconds tickPeriod = 200ms;
    static constexpr std::chrono::milliseconds settleTimeout = 2 * 1000ms;
    static constexpr std::chrono::milliseconds settlePeriod = 10ms;

    // a signal clears the running flag, the wait loop of this thread checks it
    Utils::installStopHandlers();

    // two workers that talk only over inproc, each binds one endpoint and connects to the other
    Context::Context context;
    const HostClock::HostClock clock;
    const std::string tickEndpoint = Endpoint::getInprocEndpoint("reactor.ticks");
    const std::string acknowledgementEndpoint = Endpoint::getInprocEndpoint(
        "reactor.acknowledgements");
    MockEchoWorker echoWorker(context, clock, "echo", tickEndpoint, acknowledgementEndpoint);
    MockTickerWorker tickerWorker(context,
                                  clock,
                                  "ticker",
                                  tickEndpoint,
                                  acknowledgementEndpoint,
                                  tickPeriod);
    if (!echoWorker.start() || !tickerWorker.start()) {
        Utils::logWarning("Can not start the workers");
        return 1;
    }
    const std::string startedLine = "Started the workers " + echoWorker.getName() + " and "
                                    + tickerWorker.getName();
    Utils::printLine(startedLine);

    // let the workers run for the given seconds, 0 seconds run until Ctrl-C
    const std::chrono::milliseconds endTime = clock.getTime()
                                              + std::chrono::seconds(static_cast<int64_t>(seconds));
    while (Utils::getRunning() && (seconds == 0 || clock.getTime() < endTime)) {
        std::this_thread::sleep_for(Settings::POLL_PERIOD_MSEC);
    }

    // stop the ticks, wait up to the settle timeout for the confirmation and every tick back, a signal ends the wait
    tickerWorker.stopTicking();
    const std::chrono::milliseconds settleDeadline = clock.getTime() + settleTimeout;
    while (Utils::getRunning()
           && (!tickerWorker.getTickingStopped()
               || tickerWorker.getAcknowledgementCounter() < tickerWorker.getTickCounter())
           && clock.getTime() < settleDeadline) {
        std::this_thread::sleep_for(settlePeriod);
    }

    // after a stop signal main does not wait for the acknowledgements, so the last tick may be lost on its way
    const bool signalled = !Utils::getRunning();
    const uint32_t allowedLoss = signalled ? 1 : 0;

    // stop the workers, the thread of each one closes its own sockets
    tickerWorker.stop();
    echoWorker.stop();
    Utils::printLine("Stopped the Reactors of both workers");

    // every tick must have made the round trip
    const uint32_t tickCounter = tickerWorker.getTickCounter();
    const uint32_t echoCounter = echoWorker.getEchoCounter();
    const uint32_t acknowledgementCounter = tickerWorker.getAcknowledgementCounter();
    const std::string countLine = std::to_string(tickCounter) + " ticks sent, "
                                  + std::to_string(echoCounter) + " echoed, "
                                  + std::to_string(acknowledgementCounter) + " acknowledged";
    Utils::printLine(countLine);
    if ((!signalled && tickCounter == 0) || echoCounter > tickCounter
        || acknowledgementCounter > echoCounter
        || tickCounter - acknowledgementCounter > allowedLoss) {
        Utils::logWarning("Some ticks did not make the round trip");
        return 1;
    }

    // example finished successfully
    return 0;
}
