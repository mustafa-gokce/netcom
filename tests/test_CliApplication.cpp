#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.hpp>

#include "../apps/common/include/CliApplication.h"
#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../apps/common/include/ProgramRunner.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../security/include/Crypto.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Serve a program runner from the thread that opens it until it is asked to stop.
 */
void serveProgramRunner(Context::Context &context,
                        const Clock::Clock &clock,
                        std::promise<std::string> &endpointPromise)
{
    // the runner binds its control endpoint in this thread
    ProgramRunner::ProgramRunner programRunner(context, clock, "test program");
    programRunner.setStatistic("served", 5);
    if (!programRunner.start(TestSupport::getWildcardEndpoint())) {
        endpointPromise.set_value(std::string());
        return;
    }
    endpointPromise.set_value(programRunner.getControlEndpoint());

    // serve until a STOP request arrives
    bool running = true;
    while (running) {
        // answer the requests of one poll period
        running = programRunner.serve(Settings::POLL_PERIOD_MSEC);
    }
}

/*
 * Listen from the thread of its own application and get the exit code.
 */
[[nodiscard]] int listenInThread(CliApplication::CliApplication &cliApplication,
                                 const CliApplication::ListenOptions &listenOptions)
{
    // the sockets of the listener belong to this thread
    return cliApplication.runListen(listenOptions);
}

} // namespace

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
        , serverThread()
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize application
        this->cliApplication.reset(
            new CliApplication::CliApplication(*this->context, this->hostClock));

        // initialize the option table
        CliApplication::addOptions(this->commandLine);

        // the tests need libsodium for the unique names
        REQUIRE(Crypto::initialize());
    }
    ~TestCliApplication()
    {
        // stop the server of the test
        if (this->serverThread.joinable()) {
            this->serverThread.join();
        }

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
        // name the file after the test class with eight random bytes as hex digits
        static constexpr size_t randomSize = 8;
        const std::vector<uint8_t> randomBytes = Crypto::getRandomBytes(randomSize);
        REQUIRE(randomBytes.size() == randomSize);
        std::string path = "netcom-cli-test_";
        std::for_each(randomBytes.cbegin(), randomBytes.cend(), [&path](const uint8_t randomByte) {
            path += Utils::getHexText(randomByte, 2);
        });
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
     * Read a whole text file, empty when it does not exist.
     */
    [[nodiscard]] static std::string readText(const std::string &path)
    {
        // read in binary mode
        std::ifstream stream(path, std::ios::in | std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(stream)),
                           std::istreambuf_iterator<char>());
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
     * Start a program runner in a thread of its own and get its control endpoint.
     */
    [[nodiscard]] std::string startServer()
    {
        // the server thread binds the endpoint and tells it
        std::promise<std::string> endpointPromise;
        std::future<std::string> endpointFuture = endpointPromise.get_future();
        this->serverThread = std::thread(serveProgramRunner,
                                         std::ref(*this->context),
                                         std::cref(this->hostClock),
                                         std::ref(endpointPromise));

        // expose the endpoint, it is empty when the bind failed
        REQUIRE(endpointFuture.wait_for(Settings::TEST_WAIT_TIMEOUT_MSEC)
                == std::future_status::ready);
        return endpointFuture.get();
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
    std::thread serverThread;             // thread of the test server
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
                 "Keygen command writes the key files and prints only the public key",
                 "[CliApplication][testKeygen]")
{
    // generate a key pair in the working directory
    const std::string name = getUniquePath(std::string());
    const std::string publicPath = name + ".key";
    const std::string secretPath = name + ".key_secret";
    paths.push_back(publicPath);
    paths.push_back(secretPath);
    REQUIRE(runCommand({"keygen", "--directory", ".", "--name", name})
            == CommonSettings::SUCCEEDED_EXIT_CODE);

    // check the lines
    const std::vector<std::string> &lines = cliApplication->getOutputLines();
    REQUIRE(lines.size() == static_cast<size_t>(3));
    REQUIRE(lines.at(0).compare(0, std::string("public key: ").size(), "public key: ") == 0);
    const std::string publicKey = lines.at(0).substr(std::string("public key: ").size());
    REQUIRE(publicKey.size() == static_cast<size_t>(40));

    // the files hold the keys and the secret key is not printed
    REQUIRE_FALSE(readText(publicPath).find(publicKey) == std::string::npos);
    const std::string secretText = readText(secretPath);
    const std::string::size_type secretStart = secretText.find('\n') + 1;
    const std::string secretKey = secretText.substr(secretStart, publicKey.size());
    REQUIRE(secretKey.size() == static_cast<size_t>(40));
    REQUIRE_FALSE(secretKey == publicKey);
    std::for_each(lines.cbegin(), lines.cend(), [&secretKey](const std::string &line) {
        // no line holds the secret key
        REQUIRE(line.find(secretKey) == std::string::npos);
    });
}

TEST_CASE_METHOD(TestCliApplication,
                 "Keygen command fails with a name or a directory that is wrong",
                 "[CliApplication][testKeygenFailure]")
{
    // a directory that does not exist
    REQUIRE(runCommand({"keygen", "--directory", "netcom-no-such-directory", "--name", "server"})
            == CommonSettings::FAILED_EXIT_CODE);

    // a name that could leave the directory
    REQUIRE(runCommand({"keygen", "--name", "../server"}) == CommonSettings::FAILED_EXIT_CODE);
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

    // a message type of a case study is printed as its number
    const Envelope::Envelope studyEnvelope(0x0301, 5, 1234ms, heartbeatMessage.getBytes());
    const std::string studyPath = getUniquePath(".envelope");
    writeBytes(studyPath, studyEnvelope.getBytes());
    REQUIRE(runCommand({"dump", studyPath, "--envelope"}) == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(getLineStartsWith(cliApplication->getOutputLines(),
                              "version=1 type=0x0301 request=5 sent=1234 bytes="));

    // bytes that are no envelope are refused
    const std::string wrongPath = getUniquePath(".wrong");
    writeBytes(wrongPath, {0x93, 0x01, 0x02, 0x03});
    REQUIRE(runCommand({"dump", wrongPath, "--envelope"}) == CommonSettings::FAILED_EXIT_CODE);
}

TEST_CASE_METHOD(TestCliApplication,
                 "Ping command asks a control endpoint for its status",
                 "[CliApplication][testPing]")
{
    // start the server and ping it three times
    const std::string endpoint = startServer();
    REQUIRE_FALSE(endpoint.empty());
    REQUIRE(runCommand({"ping", endpoint, "--attempts", "3", "--timeout", "2000"})
            == CommonSettings::SUCCEEDED_EXIT_CODE);

    // check the lines
    const std::vector<std::string> &lines = cliApplication->getOutputLines();
    REQUIRE(lines.size() == static_cast<size_t>(4));
    REQUIRE(lines.at(0).compare(0,
                                ("reply from " + endpoint + ": running time=").size(),
                                "reply from " + endpoint + ": running time=")
            == 0);
    REQUIRE(lines.at(3) == "3 sent, 3 answered");

    // stop the server
    REQUIRE(runCommand({"control", endpoint, "stop"}) == CommonSettings::SUCCEEDED_EXIT_CODE);
}

TEST_CASE_METHOD(TestCliApplication,
                 "Ping command fails when nobody answers",
                 "[CliApplication][testPingNoAnswer]")
{
    // ping an endpoint that nobody serves
    const std::string endpoint = getFreeEndpoint();
    REQUIRE(runCommand({"ping", endpoint, "--attempts", "2", "--timeout", "50"})
            == CommonSettings::FAILED_EXIT_CODE);

    // check the lines
    const std::vector<std::string> &lines = cliApplication->getOutputLines();
    REQUIRE(lines.size() == static_cast<size_t>(3));
    REQUIRE(lines.at(0) == "no reply from " + endpoint + " within 50 ms: TIMED_OUT");
    REQUIRE(lines.at(2) == "2 sent, 0 answered");
}

TEST_CASE_METHOD(TestCliApplication,
                 "Control command prints the answer and the counters as a table",
                 "[CliApplication][testControl]")
{
    // start the server and ask for its statistics
    const std::string endpoint = startServer();
    REQUIRE_FALSE(endpoint.empty());
    REQUIRE(runCommand({"control", endpoint, "statistics"}) == CommonSettings::SUCCEEDED_EXIT_CODE);

    // check the table
    REQUIRE(cliApplication->getOutputLines()
            == std::vector<std::string>(
                {"STATISTICS: running", "counter  value", "-------  -----", "served       5"}));

    // the status has no table
    REQUIRE(runCommand({"control", endpoint, "STATUS"}) == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(cliApplication->getOutputLines().back() == "STATUS: running");
    REQUIRE(cliApplication->getOutputLines().size() == static_cast<size_t>(5));

    // the stop request is answered before the server ends
    REQUIRE(runCommand({"control", endpoint, "stop"}) == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(cliApplication->getOutputLines().back() == "STOP: stopping");
}

TEST_CASE_METHOD(TestCliApplication,
                 "Control command retries a bounded number of times and fails",
                 "[CliApplication][testControlRetries]")
{
    // ask an endpoint that nobody serves, the command ends after its retries
    const std::string endpoint = getFreeEndpoint();
    const std::chrono::milliseconds startTime = hostClock.getTime();
    REQUIRE(runCommand({"control", endpoint, "status", "--timeout", "20"})
            == CommonSettings::FAILED_EXIT_CODE);

    // every attempt waited its timeout, the first attempt and the retries of the settings
    const std::chrono::milliseconds elapsedTime = hostClock.getTime() - startTime;
    REQUIRE(elapsedTime >= (Settings::MAXIMUM_RETRY_COUNT + 1) * 20ms);
    REQUIRE(elapsedTime < Settings::TEST_WAIT_TIMEOUT_MSEC);
    REQUIRE(cliApplication->getOutputLines().empty());
}

TEST_CASE_METHOD(TestCliApplication,
                 "Send pub and listen sub deliver every publication",
                 "[CliApplication][testPublishSubscribe]")
{
    // the listener connects first and waits for three publications
    const std::string endpoint = getFreeEndpoint();
    CliApplication::CliApplication listener(*context, hostClock);
    CliApplication::ListenOptions listenOptions;
    listenOptions.socketType = Definitions::SocketType::SUB;
    listenOptions.endpoint = endpoint;
    listenOptions.limitCount = 3;
    listenOptions.seconds = 20;
    std::future<int> listenResult = std::async(std::launch::async,
                                               listenInThread,
                                               std::ref(listener),
                                               std::cref(listenOptions));

    // the sender waits for the first subscription and then publishes
    REQUIRE(runCommand({"send", "pub", endpoint, "hello", "--count", "3", "--wait", "5000"})
            == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(listenResult.wait_for(Settings::TEST_WAIT_TIMEOUT_MSEC) == std::future_status::ready);
    REQUIRE(listenResult.get() == CommonSettings::SUCCEEDED_EXIT_CODE);

    // the sender started its publisher and counted its subscription
    const std::vector<std::string> &sendLines = cliApplication->getOutputLines();
    REQUIRE(sendLines.at(0) == "Started Publisher on " + endpoint);
    REQUIRE(sendLines.at(1) == "sent 3 publications of cli to 1 subscriptions");

    // the listener received all three in order, none was missed
    REQUIRE(listener.getReceivedCount() == static_cast<uint64_t>(3));
    REQUIRE(listener.getMissedCount() == static_cast<uint64_t>(0));
    const std::vector<std::string> &lines = listener.getOutputLines();
    REQUIRE(lines.at(0) == "Started Subscriber on " + endpoint);
    REQUIRE(
        lines.at(1).compare(0,
                            std::string("topic=cli version=1 type=HEARTBEAT request=1 sent=").size(),
                            "topic=cli version=1 type=HEARTBEAT request=1 sent=")
        == 0);
    REQUIRE(lines.at(2) == "  array 2");
    REQUIRE(lines.at(3) == "    str 5 \"hello\"");
    REQUIRE(lines.at(4) == "    uint 1");
    REQUIRE(getLineStartsWith(lines, "topic=cli version=1 type=HEARTBEAT request=3 sent="));
    REQUIRE(lines.back() == "received 3, missed 0");
}

TEST_CASE_METHOD(TestCliApplication,
                 "Send pub with a topic reaches only the matching prefix",
                 "[CliApplication][testTopicPrefix]")
{
    // the listener subscribes to the prefix of the topic
    const std::string endpoint = getFreeEndpoint();
    CliApplication::CliApplication listener(*context, hostClock);
    CliApplication::ListenOptions listenOptions;
    listenOptions.socketType = Definitions::SocketType::SUB;
    listenOptions.endpoint = endpoint;
    listenOptions.prefix = "site1.";
    listenOptions.limitCount = 1;
    listenOptions.seconds = 20;
    std::future<int> listenResult = std::async(std::launch::async,
                                               listenInThread,
                                               std::ref(listener),
                                               std::cref(listenOptions));

    // the sender publishes to the matching topic, one more topic would be dropped
    REQUIRE(
        runCommand(
            {"send", "pub", endpoint, "temperature", "--topic", "site1.sensor", "--wait", "5000"})
        == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(listenResult.wait_for(Settings::TEST_WAIT_TIMEOUT_MSEC) == std::future_status::ready);
    REQUIRE(listenResult.get() == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(getLineStartsWith(listener.getOutputLines(),
                              "topic=site1.sensor version=1 type=HEARTBEAT"));
}

TEST_CASE_METHOD(TestCliApplication,
                 "Send pub without a subscriber sends nothing and fails",
                 "[CliApplication][testNoSubscriber]")
{
    // wait a short time for a subscription that does not come
    const std::string endpoint = getFreeEndpoint();
    REQUIRE(runCommand({"send", "pub", endpoint, "hello", "--wait", "100"})
            == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE(cliApplication->getOutputLines().size() == static_cast<size_t>(1));
    REQUIRE(cliApplication->getOutputLines().at(0) == "Started Publisher on " + endpoint);
}

TEST_CASE_METHOD(TestCliApplication,
                 "Send push and listen pull deliver the messages",
                 "[CliApplication][testPushPull]")
{
    // the listener binds first and waits for three messages
    const std::string endpoint = getFreeEndpoint();
    CliApplication::CliApplication listener(*context, hostClock);
    CliApplication::ListenOptions listenOptions;
    listenOptions.socketType = Definitions::SocketType::PULL;
    listenOptions.endpoint = endpoint;
    listenOptions.limitCount = 3;
    listenOptions.seconds = 20;
    std::future<int> listenResult = std::async(std::launch::async,
                                               listenInThread,
                                               std::ref(listener),
                                               std::cref(listenOptions));

    // the sender connects and queues the messages
    REQUIRE(runCommand({"send", "push", endpoint, "job", "--count", "3"})
            == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(cliApplication->getOutputLines().back() == "sent 3 messages to " + endpoint);
    REQUIRE(listenResult.wait_for(Settings::TEST_WAIT_TIMEOUT_MSEC) == std::future_status::ready);
    REQUIRE(listenResult.get() == CommonSettings::SUCCEEDED_EXIT_CODE);

    // the listener received them with their counters as request ids
    REQUIRE(listener.getReceivedCount() == static_cast<uint64_t>(3));
    const std::vector<std::string> &lines = listener.getOutputLines();
    REQUIRE(lines.at(0) == "Started Puller on " + endpoint);
    REQUIRE(getLineStartsWith(lines, "version=1 type=HEARTBEAT request=1 sent="));
    REQUIRE(getLineStartsWith(lines, "version=1 type=HEARTBEAT request=3 sent="));
}

TEST_CASE_METHOD(
    TestCliApplication,
    "Listener counts the gap of a missing publication and writes its counts per second",
    "[CliApplication][testGapCsv]")
{
    // the listener waits for two publications and writes its counts
    const std::string endpoint = getFreeEndpoint();
    const std::string csvPath = getUniquePath(".csv");
    CliApplication::CliApplication listener(*context, hostClock);
    CliApplication::ListenOptions listenOptions;
    listenOptions.socketType = Definitions::SocketType::SUB;
    listenOptions.endpoint = endpoint;
    listenOptions.limitCount = 2;
    listenOptions.seconds = 20;
    listenOptions.csvPath = csvPath;
    std::future<int> listenResult = std::async(std::launch::async,
                                               listenInThread,
                                               std::ref(listener),
                                               std::cref(listenOptions));

    // a raw publisher skips the sequence 2
    Socket::Socket publisher(*context, Definitions::SocketType::XPUB, "raw publisher");
    REQUIRE(publisher.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(publisher.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    Poller::Poller poller;
    const size_t publisherIndex = poller.add(publisher, Poller::PollEventType::READABLE);
    std::vector<zmq::message_t> subscription;
    const std::chrono::milliseconds endTime = hostClock.getTime()
                                              + Settings::TEST_WAIT_TIMEOUT_MSEC;
    while (hostClock.getTime() < endTime && subscription.empty()) {
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(
            Settings::POLL_PERIOD_MSEC);
        if (poller.getReadable(publisherIndex)) {
            REQUIRE(publisher.receive(subscription, true)
                    == Definitions::SocketStatusType::RECEIVED);
        }
    }
    REQUIRE_FALSE(subscription.empty());
    const ControlMessages::HeartbeatMessage heartbeatMessage("gap", 1);
    const std::vector<uint64_t> sequences = {1, 3};
    std::for_each(sequences.cbegin(),
                  sequences.cend(),
                  [&publisher, &heartbeatMessage](const uint64_t sequence) {
                      // publish the topic frame and the envelope frame
                      const Envelope::Envelope envelope(Definitions::fromMessageType(
                                                            Definitions::MessageType::HEARTBEAT),
                                                        sequence,
                                                        1ms,
                                                        heartbeatMessage.getBytes());
                      const std::string topic = "cli";
                      std::vector<zmq::message_t> frames;
                      frames.emplace_back(topic.data(), topic.size());
                      frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
                      REQUIRE(publisher.send(frames, true) == Definitions::SocketStatusType::SENT);
                  });
    REQUIRE(listenResult.wait_for(Settings::TEST_WAIT_TIMEOUT_MSEC) == std::future_status::ready);
    REQUIRE(listenResult.get() == CommonSettings::SUCCEEDED_EXIT_CODE);

    // the listener counted two publications and one missing
    REQUIRE(listener.getReceivedCount() == static_cast<uint64_t>(2));
    REQUIRE(listener.getMissedCount() == static_cast<uint64_t>(1));
    REQUIRE(getLineStartsWith(listener.getOutputLines(), "gap topic=cli first=2 last=2"));
    REQUIRE(listener.getOutputLines().back() == "received 2, missed 1");

    // the file has its header and the counts of the seconds add up
    const std::string csvText = readText(csvPath);
    REQUIRE(csvText.compare(0,
                            std::string("second,received,missed\n").size(),
                            "second,received,missed\n")
            == 0);
    uint64_t receivedSum = 0;
    uint64_t missedSum = 0;
    std::string::size_type lineStart = csvText.find('\n') + 1;
    while (lineStart < csvText.size()) {
        const std::string::size_type lineEnd = csvText.find('\n', lineStart);
        const std::string line = csvText.substr(lineStart, lineEnd - lineStart);
        const std::string::size_type firstComma = line.find(',');
        const std::string::size_type secondComma = line.find(',', firstComma + 1);
        uint64_t received = 0;
        uint64_t missed = 0;
        REQUIRE(Utils::parseUint64(line.substr(firstComma + 1, secondComma - firstComma - 1),
                                   received));
        REQUIRE(Utils::parseUint64(line.substr(secondComma + 1), missed));
        receivedSum += received;
        missedSum += missed;
        lineStart = lineEnd + 1;
    }
    REQUIRE(receivedSum == static_cast<uint64_t>(2));
    REQUIRE(missedSum == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestCliApplication,
                 "Slow listener pauses after every publication and ends at its time limit",
                 "[CliApplication][testDelaySeconds]")
{
    // listen for a second to a publisher that never publishes, the file has only its header
    const std::string endpoint = getFreeEndpoint();
    const std::string csvPath = getUniquePath(".csv");
    const std::chrono::milliseconds startTime = hostClock.getTime();
    REQUIRE(
        runCommand({"listen", "sub", endpoint, "--seconds", "1", "--delay", "50", "--csv", csvPath})
        == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(hostClock.getTime() - startTime >= 1000ms);
    REQUIRE(cliApplication->getReceivedCount() == static_cast<uint64_t>(0));
    REQUIRE(cliApplication->getOutputLines().back() == "received 0, missed 0");
    REQUIRE(readText(csvPath) == "second,received,missed\n");
}

TEST_CASE_METHOD(TestCliApplication,
                 "Listen and send refuse endpoints that cannot be used",
                 "[CliApplication][testBadEndpoints]")
{
    // an endpoint without a transport can not be connected or bound
    REQUIRE(runCommand({"listen", "sub", "bogus"}) == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE(runCommand({"listen", "pull", "bogus"}) == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE(runCommand({"send", "pub", "bogus", "text"}) == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE(runCommand({"send", "push", "bogus", "text"}) == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE(runCommand({"ping", "bogus"}) == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE(runCommand({"control", "bogus", "status"}) == CommonSettings::FAILED_EXIT_CODE);

    // the file of the counts must be writable
    REQUIRE(runCommand(
                {"listen", "sub", "tcp://127.0.0.1:1", "--csv", "netcom-no-such-directory/x.csv"})
            == CommonSettings::FAILED_EXIT_CODE);
}

TEST_CASE_METHOD(TestCliApplication,
                 "Run functions refuse a type or a command that netcom_cli does not use",
                 "[CliApplication][testRefusedTypes]")
{
    // send takes a publisher or a pusher only
    CliApplication::SendOptions sendOptions;
    sendOptions.socketType = Definitions::SocketType::REQ;
    sendOptions.endpoint = "tcp://127.0.0.1:1";
    sendOptions.text = "text";
    REQUIRE(cliApplication->runSend(sendOptions) == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);

    // listen takes a subscriber or a puller only
    CliApplication::ListenOptions listenOptions;
    listenOptions.socketType = Definitions::SocketType::PUB;
    listenOptions.endpoint = "tcp://127.0.0.1:1";
    REQUIRE(cliApplication->runListen(listenOptions)
            == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);

    // control takes one of the three control commands
    REQUIRE(cliApplication->runControl("tcp://127.0.0.1:1",
                                       ControlMessages::ControlCommandType::UNKNOWN,
                                       Settings::POLL_PERIOD_MSEC)
            == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
    REQUIRE(cliApplication->getOutputLines().empty());
}

TEST_CASE_METHOD(TestCliApplication,
                 "Socket type words of the command line take any case",
                 "[CliApplication][testTypeCase]")
{
    // an upper case type names the same socket type, a type of another kind is refused
    REQUIRE(runCommand({"send", "PUSH", "bogus", "text"}) == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE(runCommand({"listen", "Sub", "bogus"}) == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE(runCommand({"send", "xpub", "tcp://127.0.0.1:1", "text"})
            == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
    REQUIRE(runCommand({"listen", "xsub", "tcp://127.0.0.1:1"})
            == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
}

TEST_CASE_METHOD(TestCliApplication,
                 "Command types convert to the words of the command line",
                 "[CliApplication][fromCommandType]")
{
    // convert every command type in order
    REQUIRE(CliApplication::fromCommandType(CliApplication::CommandType::UNKNOWN) == "unknown");
    REQUIRE(CliApplication::fromCommandType(CliApplication::CommandType::CAPABILITIES)
            == "capabilities");
    REQUIRE(CliApplication::fromCommandType(CliApplication::CommandType::KEYGEN) == "keygen");
    REQUIRE(CliApplication::fromCommandType(CliApplication::CommandType::PING) == "ping");
    REQUIRE(CliApplication::fromCommandType(CliApplication::CommandType::CONTROL) == "control");
    REQUIRE(CliApplication::fromCommandType(CliApplication::CommandType::SEND) == "send");
    REQUIRE(CliApplication::fromCommandType(CliApplication::CommandType::LISTEN) == "listen");
    REQUIRE(CliApplication::fromCommandType(CliApplication::CommandType::DUMP) == "dump");
}

TEST_CASE_METHOD(TestCliApplication,
                 "Words of the command line convert to command types",
                 "[CliApplication][toCommandType]")
{
    // convert every word in order
    REQUIRE(CliApplication::toCommandType("capabilities")
            == CliApplication::CommandType::CAPABILITIES);
    REQUIRE(CliApplication::toCommandType("keygen") == CliApplication::CommandType::KEYGEN);
    REQUIRE(CliApplication::toCommandType("ping") == CliApplication::CommandType::PING);
    REQUIRE(CliApplication::toCommandType("control") == CliApplication::CommandType::CONTROL);
    REQUIRE(CliApplication::toCommandType("send") == CliApplication::CommandType::SEND);
    REQUIRE(CliApplication::toCommandType("listen") == CliApplication::CommandType::LISTEN);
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
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::DIRECTORY) == "--directory");
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::NAME) == "--name");
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::TOPIC) == "--topic");
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::COUNT) == "--count");
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::WAIT) == "--wait");
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::ATTEMPTS) == "--attempts");
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::TIMEOUT) == "--timeout");
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::LIMIT) == "--limit");
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::SECONDS) == "--seconds");
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::DELAY) == "--delay");
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::CSV) == "--csv");
    REQUIRE(CliApplication::fromOptionType(CliApplication::OptionType::ENVELOPE) == "--envelope");
}

TEST_CASE_METHOD(TestCliApplication,
                 "Option names convert to option types",
                 "[CliApplication][toOptionType]")
{
    // convert every option name in order
    REQUIRE(CliApplication::toOptionType("--directory") == CliApplication::OptionType::DIRECTORY);
    REQUIRE(CliApplication::toOptionType("--name") == CliApplication::OptionType::NAME);
    REQUIRE(CliApplication::toOptionType("--topic") == CliApplication::OptionType::TOPIC);
    REQUIRE(CliApplication::toOptionType("--count") == CliApplication::OptionType::COUNT);
    REQUIRE(CliApplication::toOptionType("--wait") == CliApplication::OptionType::WAIT);
    REQUIRE(CliApplication::toOptionType("--attempts") == CliApplication::OptionType::ATTEMPTS);
    REQUIRE(CliApplication::toOptionType("--timeout") == CliApplication::OptionType::TIMEOUT);
    REQUIRE(CliApplication::toOptionType("--limit") == CliApplication::OptionType::LIMIT);
    REQUIRE(CliApplication::toOptionType("--seconds") == CliApplication::OptionType::SECONDS);
    REQUIRE(CliApplication::toOptionType("--delay") == CliApplication::OptionType::DELAY);
    REQUIRE(CliApplication::toOptionType("--csv") == CliApplication::OptionType::CSV);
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
    static const std::vector<CliApplication::OptionType> optionTypes
        = {CliApplication::OptionType::DIRECTORY,
           CliApplication::OptionType::NAME,
           CliApplication::OptionType::TOPIC,
           CliApplication::OptionType::COUNT,
           CliApplication::OptionType::WAIT,
           CliApplication::OptionType::ATTEMPTS,
           CliApplication::OptionType::TIMEOUT,
           CliApplication::OptionType::LIMIT,
           CliApplication::OptionType::SECONDS,
           CliApplication::OptionType::DELAY,
           CliApplication::OptionType::CSV,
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
