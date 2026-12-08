#include "../include/ProgramRunner.h"

#include <algorithm>
#include <iterator>

#include "../../../core/include/Utils.h"
#include "../../../transport/include/Poller.h"
#include "../include/CommonSettings.h"

namespace netcom::ProgramRunner {

void addControlOption(CommandLine::CommandLine &commandLine,
                      const std::string_view defaultControlEndpoint)
{
    // add the option, an empty text switches the control server off
    commandLine.addTextOption(
        CommonSettings::CONTROL_OPTION,
        "ENDPOINT",
        "endpoint of the control server, an empty text has none, tcp://127.0.0.1:* picks a port",
        defaultControlEndpoint);
}

void printStarted(const std::string_view className, const std::string &endpoint)
{
    // print the line that scripts parse
    Utils::printLine(std::string(CommonSettings::STARTED_PREFIX) + std::string(className) + " on "
                     + endpoint);
}

ProgramRunner::ProgramRunner(Context::Context &context,
                             const Clock::Clock &clock,
                             const std::string_view programName)
    : programName(programName)
    , controlServer(context, clock, *this, programName)
    , controlOpened(false)
    , stopRequested(false)
    , statistics()
{}

ProgramRunner::~ProgramRunner()
{
    // invoke clean up procedure
    this->close();
}

bool ProgramRunner::start(const std::string &controlEndpoint)
{
    // a Ctrl-C and a SIGTERM end the run like a STOP request does
    Utils::installStopHandlers();

    // a program without a control endpoint is done
    if (controlEndpoint.empty()) {
        return true;
    }

    // the control server must bind
    if (this->controlServer.open(controlEndpoint) != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "The control endpoint " + controlEndpoint
                                           + " can not be bound";
        Utils::logWarning(warningMessage);
        return false;
    }
    this->controlOpened = true;

    // notify the user
    printStarted("ControlServer", this->controlServer.getEndpoint());

    // runner started successfully
    return true;
}

bool ProgramRunner::serve(const std::chrono::milliseconds timeout)
{
    // without a control server the call only waits, for up to the timeout
    if (!this->controlOpened) {
        Poller::Poller emptyPoller;
        [[maybe_unused]] const Poller::PollStatusType emptyStatusType = emptyPoller.poll(timeout);
        return this->getRunning();
    }

    // wait for a request of the control socket
    Poller::Poller poller;
    const size_t controlIndex = poller.add(this->controlServer.getSocket(),
                                           Poller::PollEventType::READABLE);
    [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(timeout);

    // answer every request that waits
    if (poller.getReadable(controlIndex)) {
        this->serveControlRequests();
    }

    // expose whether the program goes on
    return this->getRunning();
}

void ProgramRunner::onReceivedControlMessage(std::vector<zmq::message_t> &frames)
{
    // the server sends the one reply of the request
    [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
        = this->controlServer.onReceivedMessage(frames);
}

void ProgramRunner::close()
{
    // a closed control server has nothing to close
    if (!this->controlOpened) {
        return;
    }

    // close the control socket
    this->controlServer.close();
    this->controlOpened = false;

    // notify the user
    Utils::printLine("Closed ControlServer");
}

void ProgramRunner::requestStop()
{
    // the loop of the program ends after this flag
    this->stopRequested = true;
}

void ProgramRunner::onReceivedControlRequest(const ControlMessages::ControlRequest &controlRequest,
                                             ControlMessages::ControlResponse &controlResponse)
{
    // keep the command, the response names it
    const ControlMessages::ControlCommandType controlCommandType = controlRequest
                                                                       .getControlCommandType();

    // a STOP request ends the run after its response
    if (controlCommandType == ControlMessages::ControlCommandType::STOP) {
        this->requestStop();
    }

    // statistics are the counters that the program set
    std::vector<ControlMessages::ControlStatistic> controlStatistics;
    if (controlCommandType == ControlMessages::ControlCommandType::STATISTICS) {
        std::for_each(this->statistics.cbegin(),
                      this->statistics.cend(),
                      [&controlStatistics](const std::pair<const std::string, uint64_t> &statistic) {
                          // list the counter
                          controlStatistics.push_back({statistic.first, statistic.second});
                      });
    }

    // fill the response
    controlResponse = ControlMessages::ControlResponse(controlCommandType,
                                                       this->getRunning() ? "running" : "stopping",
                                                       controlStatistics);
}

void ProgramRunner::setStatistic(const std::string_view name, const uint64_t value)
{
    // keep the counter
    this->statistics[std::string(name)] = value;
}

bool ProgramRunner::getRunning() const
{
    // a stop signal and a STOP request both end the run
    return Utils::getRunning() && !this->stopRequested;
}

bool ProgramRunner::getStopRequested() const
{
    // expose the flag
    return this->stopRequested;
}

std::string ProgramRunner::getControlEndpoint() const
{
    // a program without a control server has no endpoint
    if (!this->controlOpened) {
        return {};
    }

    // expose the bound endpoint
    return this->controlServer.getEndpoint();
}

Socket::Socket &ProgramRunner::getControlSocket()
{
    // expose the socket
    return this->controlServer.getSocket();
}

uint64_t ProgramRunner::getControlRequestCount() const
{
    // expose the counter
    return this->controlServer.getRequestCount();
}

void ProgramRunner::serveControlRequests()
{
    // receive until the socket has no request left
    while (true) {
        // a REP that does not answer a dropped request never receives again, so it is answered without frames
        std::vector<zmq::message_t> frames;
        const Definitions::SocketStatusType receiveStatusType = this->controlServer.getSocket()
                                                                    .receive(frames, true);
        if (receiveStatusType != Definitions::SocketStatusType::RECEIVED
            && receiveStatusType != Definitions::SocketStatusType::TOO_MANY_FRAMES) {
            return;
        }

        // the server sends the one reply of the request
        this->onReceivedControlMessage(frames);
    }
}

} // namespace netcom::ProgramRunner
