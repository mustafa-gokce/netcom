#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/common/include/CliApplication.h"
#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestCliApplication
{
public:
    /*
     * Command line application test fixture.
     */
    TestCliApplication()
        : hostClock()
        , context(nullptr)
        , cliApplication(nullptr)
        , commandLine("netcom_cli", "1.0.0")
        , paths()
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize application
        this->cliApplication.reset(
            new CliApplication::CliApplication(*this->context, this->hostClock));

        // initialize the option table
        CliApplication::addOptions(this->commandLine);
    }
    ~TestCliApplication()
    {
        // remove every file that a test wrote
        std::for_each(this->paths.cbegin(), this->paths.cend(), [](const std::string &path) {
            [[maybe_unused]] const int result = std::remove(path.c_str());
        });

        // close application
        this->cliApplication.reset(nullptr);

        // close context
        this->context.reset(nullptr);

        // keep the process running for the next tests
        Utils::setRunning(true);
    }

    /*
     * Get a file name in the working directory that no other test and no earlier run uses and remove it at the end.
     */
    [[nodiscard]] std::string getUniquePath(const std::string &suffix)
    {
        // name the file after the test class with the wall time in nanoseconds and the number of the file
        static constexpr size_t timeDigitCount = 16;
        const std::chrono::nanoseconds wallTime = std::chrono::system_clock::now().time_since_epoch();
        std::string path = "netcom-cli-test_"
                           + Utils::getHexText(static_cast<uint64_t>(wallTime.count()),
                                               timeDigitCount)
                           + std::to_string(this->paths.size());
        path += suffix;
        this->paths.push_back(path);

        // expose the path
        return path;
    }

    /*
     * Write bytes to a file.
     */
    static void writeBytes(const std::string &path, const std::vector<uint8_t> &bytes)
    {
        // write in binary mode
        std::ofstream stream(path, std::ios::out | std::ios::binary | std::ios::trunc);
        REQUIRE(stream.is_open());
        stream.write(reinterpret_cast<const char *>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
        stream.close();
        REQUIRE_FALSE(stream.fail());
    }

    /*
     * Get a TCP endpoint with a port that the system gave and that was given back.
     */
    [[nodiscard]] std::string getFreeEndpoint()
    {
        // bind the wildcard endpoint in a context of its own and read the port
        Context::Context reserverContext;
        Socket::Socket socket(reserverContext, Definitions::SocketType::PULL, "port reserver");
        REQUIRE(socket.open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(socket.bind(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);
        const std::string endpoint = socket.getLastEndpoint();

        // the endpoint is free again when the context is terminated
        socket.close();
        reserverContext.shutdown();

        // expose the endpoint
        return endpoint;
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

    /*
     * Get whether a line of the output starts with the text.
     */
    [[nodiscard]] static bool getLineStartsWith(const std::vector<std::string> &lines,
                                                const std::string &text)
    {
        // search the lines
        return std::any_of(lines.cbegin(), lines.cend(), [&text](const std::string &line) {
            // compare the start of the line
            return line.compare(0, text.size(), text) == 0;
        });
    }

    // delete copy and move operators
    TestCliApplication(const TestCliApplication &other) = delete;
    TestCliApplication &operator=(const TestCliApplication &other) = delete;
    TestCliApplication(TestCliApplication &&other) noexcept = delete;
    TestCliApplication &operator=(TestCliApplication &&other) noexcept = delete;

protected:
    HostClock::HostClock hostClock;                                 // clock of the application
    std::unique_ptr<Context::Context> context;                      // context of the sockets
    std::unique_ptr<CliApplication::CliApplication> cliApplication; // application under test
    CommandLine::CommandLine commandLine; // option table of the application
    std::vector<std::string> paths;       // files that the test removes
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
                 "Dump command prints a MessagePack file as text",
                 "[CliApplication][testDump]")
{
    // write an array of three numbers
    const std::string path = getUniquePath(".msgpack");
    writeBytes(path, {0x93, 0x01, 0x02, 0x03});
    REQUIRE(runCommand({"dump", path}) == CommonSettings::SUCCEEDED_EXIT_CODE);

    // check the text lines
    REQUIRE(cliApplication->getOutputLines()
            == std::vector<std::string>({"array 3", "  uint 1", "  uint 2", "  uint 3"}));
}

TEST_CASE_METHOD(TestCliApplication,
                 "Dump command names the status of a file that it refuses",
                 "[CliApplication][testDumpRefusal]")
{
    // a declared array of four billion elements, nothing may be allocated for it
    const std::string bombPath = getUniquePath(".bomb");
    writeBytes(bombPath, {0xDD, 0xFF, 0xFF, 0xFF, 0xFF});
    REQUIRE(runCommand({"dump", bombPath}) == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE(cliApplication->getOutputLines() == std::vector<std::string>({"LIMIT_EXCEEDED"}));

    // a file that ends inside an object
    const std::string truncatedPath = getUniquePath(".truncated");
    writeBytes(truncatedPath, {0x93, 0x01});
    REQUIRE(runCommand({"dump", truncatedPath}) == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE(cliApplication->getOutputLines().back() == "TRUNCATED");

    // a file that does not exist
    REQUIRE(runCommand({"dump", "netcom-no-such-file.msgpack"}) == CommonSettings::FAILED_EXIT_CODE);
}

TEST_CASE_METHOD(TestCliApplication,
                 "Dump command prints the fields of an envelope",
                 "[CliApplication][testDumpEnvelope]")
{
    // write the envelope of a heartbeat
    const ControlMessages::HeartbeatMessage heartbeatMessage("alpha", 7);
    const Envelope::Envelope envelope(Definitions::fromMessageType(
                                          Definitions::MessageType::HEARTBEAT),
                                      42,
                                      1234ms,
                                      heartbeatMessage.getBytes());
    const std::string path = getUniquePath(".envelope");
    writeBytes(path, envelope.getBytes());
    REQUIRE(runCommand({"dump", path, "--envelope"}) == CommonSettings::SUCCEEDED_EXIT_CODE);

    // check the fields and the body
    const std::vector<std::string> &lines = cliApplication->getOutputLines();
    REQUIRE(lines.at(0)
            == "version=1 type=HEARTBEAT request=42 sent=1234 bytes="
                   + std::to_string(heartbeatMessage.getBytes().size()));
    REQUIRE(lines.at(1) == "  array 2");
    REQUIRE(lines.at(2) == "    str 5 \"alpha\"");
    REQUIRE(lines.at(3) == "    uint 7");

    // bytes that are no envelope are refused
    const std::string wrongPath = getUniquePath(".wrong");
    writeBytes(wrongPath, {0x93, 0x01, 0x02, 0x03});
    REQUIRE(runCommand({"dump", wrongPath, "--envelope"}) == CommonSettings::FAILED_EXIT_CODE);
}

TEST_CASE_METHOD(TestCliApplication,
                 "Command types convert to the words of the command line",
                 "[CliApplication][fromCommandType]")
{
    // convert every command type in order
    REQUIRE(CliApplication::fromCommandType(CliApplication::CommandType::UNKNOWN) == "unknown");
    REQUIRE(CliApplication::fromCommandType(CliApplication::CommandType::CAPABILITIES)
            == "capabilities");
    REQUIRE(CliApplication::fromCommandType(CliApplication::CommandType::DUMP) == "dump");
}

TEST_CASE_METHOD(TestCliApplication,
                 "Words of the command line convert to command types",
                 "[CliApplication][toCommandType]")
{
    // convert every word in order
    REQUIRE(CliApplication::toCommandType("capabilities")
            == CliApplication::CommandType::CAPABILITIES);
    REQUIRE(CliApplication::toCommandType("dump") == CliApplication::CommandType::DUMP);

    // junk and other cases give the unknown command
    REQUIRE(CliApplication::toCommandType("unknown") == CliApplication::CommandType::UNKNOWN);
    REQUIRE(CliApplication::toCommandType("PING") == CliApplication::CommandType::UNKNOWN);
    REQUIRE(CliApplication::toCommandType("") == CliApplication::CommandType::UNKNOWN);
}

TEST_CASE_METHOD(TestCliApplication,
                 "Option types convert to the option names",
                 "[CliApplication][fromOptionType]")
{
    // convert every option type in order
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::UNKNOWN) == "--unknown");
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::ENVELOPE) == "--envelope");
}

TEST_CASE_METHOD(TestCliApplication,
                 "Option names convert to option types",
                 "[CliApplication][toOptionType]")
{
    // convert every option name in order
    REQUIRE(CliApplication::toOptionType("--envelope") == CliApplication::OptionType::ENVELOPE);

    // junk and names without the dashes give the unknown option
    REQUIRE(CliApplication::toOptionType("--unknown") == CliApplication::OptionType::UNKNOWN);
    REQUIRE(CliApplication::toOptionType("directory") == CliApplication::OptionType::UNKNOWN);
    REQUIRE(CliApplication::toOptionType("") == CliApplication::OptionType::UNKNOWN);
}

TEST_CASE_METHOD(TestCliApplication,
                 "Every option of the table has its option type",
                 "[CliApplication][testOptionTable]")
{
    // every option of netcom_cli reads back through its type
    static const std::vector<CliApplication::OptionType> optionTypes = {
        CliApplication::OptionType::ENVELOPE};
    const std::string usageText = commandLine.getUsageText();
    std::for_each(optionTypes.cbegin(),
                  optionTypes.cend(),
                  [&usageText](const CliApplication::OptionType optionType) {
                      // the usage text has a line for the option
                      const std::string optionLine = "\n  "
                                                     + std::string(
                                                         CliApplication::fromOptionType(optionType))
                                                     + " ";
                      CAPTURE(optionLine);
                      REQUIRE_FALSE(usageText.find(optionLine) == std::string::npos);
                  });
}
