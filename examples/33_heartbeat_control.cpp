#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <future>
#include <string>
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
#include "../message/include/ControlMessages.h"
#include "../patterns/include/ControlClient.h"
#include "../patterns/include/ControlHandler.h"
#include "../patterns/include/ControlServer.h"
#include "../patterns/include/HeartbeatTracker.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"

using namespace std::chrono_literals;

class MockControlHandler final : public netcom::ControlHandler::ControlHandler
{
public:
    /*
     * Control handler of the example that answers STATUS, STATISTICS and STOP from the state of the program.
     * It runs in the thread that serves the control server.
     */
    explicit MockControlHandler(const netcom::HeartbeatTracker::HeartbeatTracker &heartbeatTracker)
        : netcom::ControlHandler::ControlHandler()
        , heartbeatTracker(heartbeatTracker)
        , expiredPeerCount(0)
        , stopRequested(false)
    {}
    ~MockControlHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockControlHandler(const MockControlHandler &) = delete;
    MockControlHandler &operator=(const MockControlHandler &) = delete;

    // delete move constructor and move assignment operator
    MockControlHandler(MockControlHandler &&) = delete;
    MockControlHandler &operator=(MockControlHandler &&) = delete;

public:
    /*
     * Fill the response of a control request, a STOP request asks the program to end after its response.
     */
    void onReceivedControlRequest(const netcom::ControlMessages::ControlRequest &controlRequest,
                                  netcom::ControlMessages::ControlResponse &controlResponse) final
    {
        // keep the command, the response names it
        const netcom::ControlMessages::ControlCommandType controlCommandType
            = controlRequest.getControlCommandType();

        // statistics are the counters of the program
        std::vector<netcom::ControlMessages::ControlStatistic> controlStatistics;
        if (controlCommandType == netcom::ControlMessages::ControlCommandType::STATISTICS) {
            controlStatistics.push_back({"expired_peers", this->expiredPeerCount});
            controlStatistics.push_back({"known_peers", this->heartbeatTracker.getPeerCount()});
        }

        // stop is acted on by the loop of the program, after this response is sent
        if (controlCommandType == netcom::ControlMessages::ControlCommandType::STOP) {
            this->stopRequested = true;
        }

        // fill the response
        controlResponse = netcom::ControlMessages::ControlResponse(controlCommandType,
                                                                   this->stopRequested ? "stopping"
                                                                                       : "running",
                                                                   controlStatistics);
    }

public:
    /*
     * Count a peer that the tracker expired.
     */
    void setPeerExpired()
    {
        // count the peer
        ++this->expiredPeerCount;
    }

    /*
     * Get whether a STOP request arrived.
     */
    [[nodiscard]] bool getStopRequested() const
    {
        // expose the flag
        return this->stopRequested;
    }

private:
    const netcom::HeartbeatTracker::HeartbeatTracker
        &heartbeatTracker;           // reference for heartbeat tracker
    uint64_t expiredPeerCount;       // peers that expired
    std::atomic<bool> stopRequested; // STOP request arrived
};

/*
 * Answer every waiting request of the control server, also a request that its socket dropped for its frame count.
 */
void serveControlRequests(netcom::ControlServer::ControlServer &controlServer);

/*
 * Ask the control server for its status, wait until the run time is over, ask for its statistics and stop it.
 * Get true when every request was answered, the sockets belong to the thread that runs this function.
 */
[[nodiscard]] bool runControlClient(netcom::Context::Context &context,
                                    const netcom::Clock::Clock &clock,
                                    const std::string &endpoint,
                                    std::chrono::milliseconds runTime,
                                    const std::atomic<bool> &serverEnded);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t defaultSeconds = 2;
    static constexpr uint64_t maximumSeconds = 3600;
    static constexpr uint16_t controlPort = 5590;
    CommandLine::CommandLine commandLine("netcom_example_33_heartbeat_control", "");
    commandLine.addNumberOption("--seconds",
                                "N",
                                "run time in seconds",
                                defaultSeconds,
                                1,
                                maximumSeconds);
    commandLine.addTextOption("--endpoint",
                              "ENDPOINT",
                              "control endpoint of the server, tcp://127.0.0.1:* picks a port",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, controlPort));
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const std::chrono::milliseconds runTime = std::chrono::seconds(
        static_cast<int64_t>(commandLine.getNumber("--seconds")));
    const std::string endpoint = commandLine.getText("--endpoint");

    // a Ctrl-C ends the loop like a STOP request does
    Utils::installStopHandlers();

    // the context is declared first, so it is destroyed after every socket
    Context::Context context;
    HostClock::HostClock clock;
    static constexpr std::chrono::milliseconds heartbeatTimeout = 300ms;
    HeartbeatTracker::HeartbeatTracker heartbeatTracker(heartbeatTimeout);
    MockControlHandler controlHandler(heartbeatTracker);

    // the control server answers on its endpoint, scripts read the Started line
    ControlServer::ControlServer controlServer(context, clock, controlHandler, "example control");
    if (controlServer.open(endpoint) != Definitions::SocketStatusType::BOUND) {
        const std::string warningMessage = "The control endpoint " + endpoint + " can not be bound";
        Utils::logWarning(warningMessage);
        return 1;
    }
    Utils::printLine("Started ControlServer on " + controlServer.getEndpoint());

    // a control client in a thread of its own stops the server when the run time is over
    std::atomic<bool> serverEnded(false);
    std::future<bool> controlClientResult = std::async(std::launch::async,
                                                       runControlClient,
                                                       std::ref(context),
                                                       std::cref(clock),
                                                       controlServer.getEndpoint(),
                                                       runTime,
                                                       std::cref(serverEnded));

    // the peers are only names, the loop marks them as seen, the second one only in the first third of the run time
    Utils::printLine("Peers alpha and beta are marked as seen, a peer that is silent for "
                     + std::to_string(heartbeatTimeout.count()) + " ms expires");
    const std::chrono::milliseconds silentTime = runTime / 3;
    std::vector<std::string> expiredPeers;
    Poller::Poller poller;
    const size_t controlIndex = poller.add(controlServer.getSocket(),
                                           Poller::PollEventType::READABLE);
    const std::chrono::milliseconds startTime = clock.getTime();
    std::chrono::milliseconds elapsedTime = std::chrono::milliseconds::zero();
    static constexpr std::chrono::milliseconds graceTime = 5000ms;
    while (Utils::getRunning() && !controlHandler.getStopRequested()
           && elapsedTime < runTime + graceTime) {
        // serve the control endpoint for up to one poll period
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(
            Settings::POLL_PERIOD_MSEC);
        if (poller.getReadable(controlIndex)) {
            serveControlRequests(controlServer);
        }

        // mark both peers as seen, the second one only until a third of the run time
        elapsedTime = clock.getTime() - startTime;
        heartbeatTracker.setSeen("alpha", elapsedTime);
        if (elapsedTime < silentTime) {
            heartbeatTracker.setSeen("beta", elapsedTime);
        }

        // the tracker names the peers that were silent for too long
        const std::vector<std::string> newlyExpiredPeers = heartbeatTracker.getExpiredPeers(
            elapsedTime);
        std::for_each(newlyExpiredPeers.cbegin(),
                      newlyExpiredPeers.cend(),
                      [&expiredPeers, &controlHandler](const std::string &peerName) {
                          // print and count the peer
                          Utils::printLine("Peer " + peerName + " expired");
                          expiredPeers.push_back(peerName);
                          controlHandler.setPeerExpired();
                      });
    }

    // the client has no server to ask once the loop ended, it answers when its last response arrived
    serverEnded = true;
    const bool controlClientAnswered = controlClientResult.get();
    controlServer.close();
    Utils::printLine("Closed ControlServer");

    // a run that was stopped early has nothing to check, a complete run must show the silent peer expired
    if (elapsedTime < runTime) {
        Utils::printLine("Stopped before the run time was over");
        return controlClientAnswered ? 0 : 1;
    }
    const bool expectedPeers = expiredPeers == std::vector<std::string>({"beta"})
                               && heartbeatTracker.getAlive("alpha", elapsedTime);
    Utils::printLine(std::string("silent peer expired and the other lives: ")
                     + (expectedPeers ? "yes" : "no"));

    // example finished successfully
    return controlClientAnswered && expectedPeers ? 0 : 1;
}

void serveControlRequests(netcom::ControlServer::ControlServer &controlServer)
{
    using namespace netcom;

    // receive until the socket has no request left
    while (true) {
        // a REP that does not answer a dropped request never receives again, so it is answered without frames
        std::vector<zmq::message_t> frames;
        const Definitions::SocketStatusType receiveStatusType = controlServer.getSocket()
                                                                    .receive(frames, true);
        if (receiveStatusType != Definitions::SocketStatusType::RECEIVED
            && receiveStatusType != Definitions::SocketStatusType::TOO_MANY_FRAMES) {
            return;
        }

        // the server sends the one reply of the request
        [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
            = controlServer.onReceivedMessage(frames);
    }
}

bool runControlClient(netcom::Context::Context &context,
                      const netcom::Clock::Clock &clock,
                      const std::string &endpoint,
                      const std::chrono::milliseconds runTime,
                      const std::atomic<bool> &serverEnded)
{
    using namespace netcom;

    // the client connects from its own thread
    ControlClient::ControlClient controlClient(context, clock, "example client");
    if (controlClient.open(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // ask for the status
    ControlMessages::ControlResponse controlResponse;
    if (controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATUS,
                                         controlResponse)
        != Definitions::RequestStatusType::ANSWERED) {
        return false;
    }
    Utils::printLine("STATUS: " + controlResponse.getStatusText());

    // wait until the run time is over, a STOP request or a Ctrl-C from outside ends the wait too
    const std::chrono::milliseconds endTime = clock.getTime() + runTime;
    while (Utils::getRunning() && !serverEnded && clock.getTime() < endTime) {
        std::this_thread::sleep_for(Settings::POLL_PERIOD_MSEC / 2);
    }
    if (serverEnded || !Utils::getRunning()) {
        Utils::printLine("The server was stopped from outside");
        return true;
    }

    // ask for the statistics
    if (controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATISTICS,
                                         controlResponse)
        != Definitions::RequestStatusType::ANSWERED) {
        return false;
    }
    const std::vector<ControlMessages::ControlStatistic> &controlStatistics
        = controlResponse.getControlStatistics();
    std::for_each(controlStatistics.cbegin(),
                  controlStatistics.cend(),
                  [](const ControlMessages::ControlStatistic &controlStatistic) {
                      // print the counter
                      Utils::printLine("STATISTICS: " + controlStatistic.name + "="
                                       + std::to_string(controlStatistic.value));
                  });

    // ask the server to stop, its response comes before it ends
    if (controlClient.sendControlRequest(ControlMessages::ControlCommandType::STOP, controlResponse)
        != Definitions::RequestStatusType::ANSWERED) {
        return false;
    }
    Utils::printLine("STOP: " + controlResponse.getStatusText());

    // every request was answered
    return true;
}
