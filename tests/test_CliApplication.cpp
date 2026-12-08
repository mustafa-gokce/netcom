#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/common/include/CliApplication.h"
#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"

using namespace netcom;

class TestCliApplication
{
public:
    /*
     * Command line application test fixture.
     */
    TestCliApplication()
        : cliApplication(nullptr)
        , commandLine("netcom_cli", "1.0.0")
    {
        // initialize application
        this->cliApplication.reset(new CliApplication::CliApplication());

        // initialize the option table
        CliApplication::addOptions(this->commandLine);
    }
    ~TestCliApplication()
    {
        // close application
        this->cliApplication.reset(nullptr);
    }

    /*
     * Parse the arguments and run the command of the application.
     */
    [[nodiscard]] int runCommand(const std::vector<std::string> &arguments)
    {
        // the arguments must parse
        std::string reason;
        REQUIRE(this->commandLine.parseArguments(arguments, reason)
                == CommandLine::ParseStatusType::PARSED);

        // run the command
        return this->cliApplication->run(this->commandLine);
    }

    // delete copy and move operators
    TestCliApplication(const TestCliApplication &other) = delete;
    TestCliApplication &operator=(const TestCliApplication &other) = delete;
    TestCliApplication(TestCliApplication &&other) noexcept = delete;
    TestCliApplication &operator=(TestCliApplication &&other) noexcept = delete;

protected:
    std::unique_ptr<CliApplication::CliApplication> cliApplication; // application under test
    CommandLine::CommandLine commandLine; // option table of the application
};

TEST_CASE_METHOD(TestCliApplication,
                 "Capabilities command prints the capability line",
                 "[CliApplication][testCapabilities]")
{
    // run the command
    REQUIRE(runCommand({"capabilities"}) == CommonSettings::SUCCEEDED_EXIT_CODE);

    // check the one line
    const std::vector<std::string> &lines = cliApplication->getOutputLines();
    REQUIRE(lines.size() == static_cast<size_t>(1));
    REQUIRE(lines.at(0).compare(0, std::string("libzmq ").size(), "libzmq ") == 0);
    REQUIRE_FALSE(lines.at(0).find("curve=1") == std::string::npos);
}

TEST_CASE_METHOD(TestCliApplication,
                 "Wrong command lines end with the exit code 64",
                 "[CliApplication][testMisuse]")
{
    // an unknown command
    REQUIRE(runCommand({"bogus"}) == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);

    // arguments that do not fit the command
    REQUIRE(runCommand({"capabilities", "extra"}) == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
    REQUIRE(runCommand({"ping"}) == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
    REQUIRE(runCommand({"control", "tcp://127.0.0.1:1"})
            == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
    REQUIRE(runCommand({"send", "pub", "tcp://127.0.0.1:1"})
            == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
    REQUIRE(runCommand({"listen", "sub"}) == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
    REQUIRE(runCommand({"dump"}) == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);

    // a type or a control command that does not exist
    REQUIRE(runCommand({"send", "req", "tcp://127.0.0.1:1", "text"})
            == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
    REQUIRE(runCommand({"listen", "rep", "tcp://127.0.0.1:1"})
            == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
    REQUIRE(runCommand({"control", "tcp://127.0.0.1:1", "restart"})
            == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
    REQUIRE(cliApplication->getOutputLines().empty());
}

TEST_CASE_METHOD(TestCliApplication,
                 "Command types convert to the words of the command line",
                 "[CliApplication][fromCommandType]")
{
    // convert every command type in order
    REQUIRE(CliApplication::fromCommandType(CliApplication::CommandType::UNKNOWN) == "unknown");
    REQUIRE(CliApplication::fromCommandType(CliApplication::CommandType::CAPABILITIES)
            == "capabilities");
}

TEST_CASE_METHOD(TestCliApplication,
                 "Words of the command line convert to command types",
                 "[CliApplication][toCommandType]")
{
    // convert every word in order
    REQUIRE(CliApplication::toCommandType("capabilities")
            == CliApplication::CommandType::CAPABILITIES);

    // junk and other cases give the unknown command
    REQUIRE(CliApplication::toCommandType("unknown") == CliApplication::CommandType::UNKNOWN);
    REQUIRE(CliApplication::toCommandType("PING") == CliApplication::CommandType::UNKNOWN);
    REQUIRE(CliApplication::toCommandType("") == CliApplication::CommandType::UNKNOWN);
}
