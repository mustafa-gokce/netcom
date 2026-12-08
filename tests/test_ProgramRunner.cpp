#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../apps/common/include/ProgramRunner.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/ControlMessages.h"
#include "../patterns/include/ControlClient.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Ask a control endpoint for a command from a thread of its own and get whether it answered.
 */
[[nodiscard]] bool askControl(Context::Context &context,
                              const Clock::Clock &clock,
                              const std::string &endpoint,
                              ControlMessages::ControlCommandType controlCommandType,
                              ControlMessages::ControlResponse &controlResponse)
{
    // the client connects from the thread that runs this function
    ControlClient::ControlClient controlClient(context, clock, "test client");
    if (controlClient.open(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // ask with the request timeout of the library
    return controlClient.sendControlRequest(controlCommandType, controlResponse)
           == Definitions::RequestStatusType::ANSWERED;
}

} // namespace

class TestProgramRunner
{
public:
    /*
     * Program runner test fixture.
     */
    TestProgramRunner()
        : hostClock()
        , context(nullptr)
        , programRunner(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize program runner
        this->programRunner.reset(
            new ProgramRunner::ProgramRunner(*this->context, this->hostClock, "test program"));
    }
    ~TestProgramRunner()
    {
        // close program runner
        this->programRunner.reset(nullptr);

        // close context
        this->context.reset(nullptr);

        // keep the process running for the next tests
        Utils::setRunning(true);
    }

    /*
     * Send a control command from a thread and serve the control socket until the response is here.
     * Get whether the command was answered.
     */
    [[nodiscard]] bool ask(const ControlMessages::ControlCommandType controlCommandType,
                           ControlMessages::ControlResponse &controlResponse)
    {
        // the client runs in a thread of its own
        std::future<bool> answered = std::async(std::launch::async,
                                                askControl,
                                                std::ref(*this->context),
                                                std::cref(this->hostClock),
                                                this->programRunner->getControlEndpoint(),
                                                controlCommandType,
                                                std::ref(controlResponse));

        // the runner serves the socket in this thread until the client is done
        while (answered.wait_for(0ms) != std::future_status::ready) {
            [[maybe_unused]] const bool running = this->programRunner->serve(
                Settings::POLL_PERIOD_MSEC);
        }

        // expose the answer
        return answered.get();
    }

    // delete copy and move operators
    TestProgramRunner(const TestProgramRunner &other) = delete;
    TestProgramRunner &operator=(const TestProgramRunner &other) = delete;
    TestProgramRunner(TestProgramRunner &&other) noexcept = delete;
    TestProgramRunner &operator=(TestProgramRunner &&other) noexcept = delete;

protected:
    HostClock::HostClock hostClock;                              // clock of the runner
    std::unique_ptr<Context::Context> context;                   // context of the sockets
    std::unique_ptr<ProgramRunner::ProgramRunner> programRunner; // runner under test
};

TEST_CASE_METHOD(TestProgramRunner,
                 "Runner without a control endpoint runs and has no endpoint",
                 "[ProgramRunner][testWithoutControl]")
{
    // start without a control endpoint
    REQUIRE(programRunner->start(std::string()));
    REQUIRE(programRunner->getControlEndpoint().empty());
    REQUIRE(programRunner->getRunning());
    REQUIRE_FALSE(programRunner->getStopRequested());

    // serving only waits
    REQUIRE(programRunner->serve(10ms));
    REQUIRE(programRunner->getControlRequestCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestProgramRunner,
                 "Wildcard control endpoint gets a port of the system",
                 "[ProgramRunner][testWildcardEndpoint]")
{
    // bind the wildcard endpoint
    REQUIRE(programRunner->start(TestSupport::getWildcardEndpoint()));

    // check that the bound endpoint names a real port
    const std::string endpoint = programRunner->getControlEndpoint();
    REQUIRE(endpoint.compare(0, std::string("tcp://127.0.0.1:").size(), "tcp://127.0.0.1:") == 0);
    REQUIRE(endpoint.find('*') == std::string::npos);
    uint16_t port = 0;
    REQUIRE(Utils::parseUint16(endpoint.substr(endpoint.rfind(':') + 1), port));
    REQUIRE(port > static_cast<uint16_t>(0));
}

TEST_CASE_METHOD(TestProgramRunner,
                 "Control server answers status and statistics",
                 "[ProgramRunner][testStatusStatistics]")
{
    // start the runner and set two counters
    REQUIRE(programRunner->start(TestSupport::getWildcardEndpoint()));
    programRunner->setStatistic("received", 7);
    programRunner->setStatistic("dropped", 2);

    // the status is running
    ControlMessages::ControlResponse controlResponse;
    REQUIRE(ask(ControlMessages::ControlCommandType::STATUS, controlResponse));
    REQUIRE(controlResponse.getStatusText() == "running");
    REQUIRE(controlResponse.getControlStatistics().empty());

    // the statistics list the counters by name
    REQUIRE(ask(ControlMessages::ControlCommandType::STATISTICS, controlResponse));
    REQUIRE(controlResponse.getControlStatistics().size() == static_cast<size_t>(2));
    REQUIRE(controlResponse.getControlStatistics().at(0).name == "dropped");
    REQUIRE(controlResponse.getControlStatistics().at(0).value == static_cast<uint64_t>(2));
    REQUIRE(controlResponse.getControlStatistics().at(1).name == "received");
    REQUIRE(controlResponse.getControlStatistics().at(1).value == static_cast<uint64_t>(7));
    REQUIRE(programRunner->getControlRequestCount() == static_cast<uint64_t>(2));

    // a counter that is set again changes its value
    programRunner->setStatistic("received", 9);
    REQUIRE(ask(ControlMessages::ControlCommandType::STATISTICS, controlResponse));
    REQUIRE(controlResponse.getControlStatistics().at(1).value == static_cast<uint64_t>(9));
}

TEST_CASE_METHOD(TestProgramRunner,
                 "Stop request ends the run after its response",
                 "[ProgramRunner][testStopRequest]")
{
    // start the runner
    REQUIRE(programRunner->start(TestSupport::getWildcardEndpoint()));
    REQUIRE(programRunner->getRunning());

    // the STOP request is answered and ends the run
    ControlMessages::ControlResponse controlResponse;
    REQUIRE(ask(ControlMessages::ControlCommandType::STOP, controlResponse));
    REQUIRE(controlResponse.getStatusText() == "stopping");
    REQUIRE(programRunner->getStopRequested());
    REQUIRE_FALSE(programRunner->getRunning());
    REQUIRE_FALSE(programRunner->serve(10ms));
}

TEST_CASE_METHOD(TestProgramRunner,
                 "Stop request of the program and stop signal end the run",
                 "[ProgramRunner][testStopSources]")
{
    // the program asks itself to stop
    REQUIRE(programRunner->start(std::string()));
    programRunner->requestStop();
    REQUIRE(programRunner->getStopRequested());
    REQUIRE_FALSE(programRunner->getRunning());

    // clearing the running flag, as a stop signal does, ends the run of another runner
    ProgramRunner::ProgramRunner signalRunner(*context, hostClock, "signal program");
    REQUIRE(signalRunner.getRunning());
    Utils::setRunning(false);
    REQUIRE_FALSE(signalRunner.getRunning());
    REQUIRE_FALSE(signalRunner.getStopRequested());
}

TEST_CASE_METHOD(TestProgramRunner,
                 "Control endpoint that is taken is refused",
                 "[ProgramRunner][testBindFailure]")
{
    // bind the endpoint with the first runner
    REQUIRE(programRunner->start(TestSupport::getWildcardEndpoint()));

    // the second runner can not bind the same endpoint
    ProgramRunner::ProgramRunner secondRunner(*context, hostClock, "second program");
    REQUIRE_FALSE(secondRunner.start(programRunner->getControlEndpoint()));
    REQUIRE(secondRunner.getControlEndpoint().empty());
}

TEST_CASE_METHOD(TestProgramRunner,
                 "Closed runner has no control endpoint",
                 "[ProgramRunner][testClose]")
{
    // start and close the runner
    REQUIRE(programRunner->start(TestSupport::getWildcardEndpoint()));
    REQUIRE_FALSE(programRunner->getControlEndpoint().empty());
    programRunner->close();
    REQUIRE(programRunner->getControlEndpoint().empty());

    // closing again does nothing
    programRunner->close();
    REQUIRE(programRunner->getControlEndpoint().empty());
}

TEST_CASE_METHOD(TestProgramRunner,
                 "Control option has the default endpoint",
                 "[ProgramRunner][testControlOption]")
{
    // add the option to a command line
    CommandLine::CommandLine commandLine("netcom_demo", "");
    ProgramRunner::addControlOption(commandLine, "tcp://127.0.0.1:5600");
    std::string reason;

    // the default is the endpoint of the program
    REQUIRE(commandLine.parseArguments({}, reason) == CommandLine::ParseStatusType::PARSED);
    REQUIRE(commandLine.getText(CommonSettings::CONTROL_OPTION) == "tcp://127.0.0.1:5600");

    // the wildcard endpoint and an empty text are accepted
    REQUIRE(commandLine.parseArguments({"--control", "tcp://127.0.0.1:*"}, reason)
            == CommandLine::ParseStatusType::PARSED);
    REQUIRE(commandLine.getText(CommonSettings::CONTROL_OPTION) == "tcp://127.0.0.1:*");
    REQUIRE(commandLine.parseArguments({"--control", ""}, reason)
            == CommandLine::ParseStatusType::PARSED);
    REQUIRE(commandLine.getText(CommonSettings::CONTROL_OPTION).empty());
    REQUIRE_FALSE(commandLine.getUsageText().find("--control ENDPOINT") == std::string::npos);
}
