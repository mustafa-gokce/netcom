#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../apps/jobq/include/Broker.h"
#include "../apps/jobq/include/JobqApplication.h"
#include "../apps/jobq/include/JobqDefinitions.h"
#include "../apps/jobq/include/JobqMessages.h"
#include "../apps/jobq/include/JobqSettings.h"
#include "../apps/jobq/include/Worker.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/ControlClient.h"
#include "../patterns/include/Publisher.h"
#include "../security/include/Crypto.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/KeyStore.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Reactor.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Split a text at the vertical bars, empty parts are kept.
 */
[[nodiscard]] std::vector<std::string> splitText(const std::string &text)
{
    // cut at every bar
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t end = text.find('|', start);
        parts.push_back(
            text.substr(start, end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return parts;
}

/*
 * Endpoints and workers of the in-process job broker that a thread runs.
 */
struct StackPlan
{
    std::string clientEndpoint;                    // client endpoint of the broker
    std::string workerEndpoint;                    // worker endpoint of the broker
    std::vector<Worker::ServiceType> serviceTypes; // service of every worker
    uint64_t resultSize = 0;                       // bytes of a render result
};

/*
 * Run a broker and its workers in the calling thread until the stop flag is set.
 */
void runStack(Context::Context &context,
              const StackPlan &stackPlan,
              std::atomic<size_t> &workerCount,
              const std::atomic<bool> &stopRequested)
{
    // the sockets of the broker and of every worker open in this thread
    static constexpr uint32_t workerCredit = 4;
    const HostClock::HostClock hostClock;
    Broker::BrokerConfiguration brokerConfiguration;
    brokerConfiguration.brokerName = "stack";
    brokerConfiguration.clientEndpoint = stackPlan.clientEndpoint;
    brokerConfiguration.workerEndpoint = stackPlan.workerEndpoint;
    Broker::Broker broker(context, hostClock, brokerConfiguration);
    Reactor::Reactor brokerReactor(broker, hostClock);
    if (!broker.open(brokerReactor)) {
        return;
    }
    std::vector<std::unique_ptr<Worker::Worker>> workers;
    std::vector<std::unique_ptr<Reactor::Reactor>> reactors;
    std::for_each(stackPlan.serviceTypes.cbegin(),
                  stackPlan.serviceTypes.cend(),
                  [&context, &stackPlan, &workers, &reactors, &hostClock](
                      const Worker::ServiceType serviceType) {
                      Worker::WorkerConfiguration workerConfiguration;
                      workerConfiguration.workerName = "stack-" + std::to_string(workers.size());
                      workerConfiguration.serviceType = serviceType;
                      workerConfiguration.seed = static_cast<uint32_t>(workers.size() + 1);
                      workerConfiguration.brokerEndpoints = {stackPlan.workerEndpoint};
                      workerConfiguration.credit = workerCredit;
                      workerConfiguration.burnPeriod = 1ms;
                      workerConfiguration.resultSize = stackPlan.resultSize;
                      workers.emplace_back(
                          new Worker::Worker(context, hostClock, workerConfiguration));
                      reactors.emplace_back(new Reactor::Reactor(*workers.back(), hostClock));

                      // a worker that does not open never registers, so the caller's wait fails
                      [[maybe_unused]] const bool opened = workers.back()->open(*reactors.back());
                  });

    // run every reactor in turn
    while (!stopRequested.load()) {
        [[maybe_unused]] const Poller::PollStatusType brokerStatusType = brokerReactor.runOnce(1ms);
        std::for_each(reactors.begin(),
                      reactors.end(),
                      [](std::unique_ptr<Reactor::Reactor> &reactor) {
                          [[maybe_unused]] const Poller::PollStatusType workerStatusType
                              = reactor->runOnce(0ms);
                      });
        workerCount.store(broker.getWorkerCount());
    }

    // the workers close first, then the broker
    std::for_each(workers.begin(), workers.end(), [](std::unique_ptr<Worker::Worker> &worker) {
        worker->close();
    });
    broker.close();
}

} // namespace

class TestJobqApplication
{
public:
    /*
     * Jobq application test fixture.
     */
    TestJobqApplication()
        : hostClock()
        , context(nullptr)
        , stopRequested(false)
        , workerCount(0)
        , stackThread()
        , names()
    {
        // initialize the context
        this->context.reset(new Context::Context());
    }
    ~TestJobqApplication()
    {
        // stop the stack and remove the files that a test wrote
        this->stopStack();
        std::for_each(this->names.cbegin(), this->names.cend(), [](const std::string &name) {
            [[maybe_unused]] const int result = std::remove(name.c_str());
        });

        // close the context
        this->context.reset(nullptr);
    }

    /*
     * Get the name of the broker that the tests start.
     */
    [[nodiscard]] static std::string alphaName()
    {
        // the text of the name
        return "alpha";
    }

    /*
     * Get the name of the echo service.
     */
    [[nodiscard]] static std::string echoService()
    {
        // the text of the name
        return "echo";
    }

    /*
     * Get the name of the checksum service.
     */
    [[nodiscard]] static std::string checksumService()
    {
        // the text of the name
        return "checksum";
    }

    /*
     * Get the name of the burn service.
     */
    [[nodiscard]] static std::string burnService()
    {
        // the text of the name
        return "burn";
    }

    /*
     * Get the name of the batch command of the client.
     */
    [[nodiscard]] static std::string batchCommand()
    {
        // the text of the name
        return "submit-batch";
    }

    /*
     * Get the name of the discover command of the client.
     */
    [[nodiscard]] static std::string discoverCommand()
    {
        // the text of the name
        return "discover";
    }

    /*
     * Get the name of the first worker of a trace.
     */
    [[nodiscard]] static std::string firstWorkerName()
    {
        // the text of the name
        return "w1";
    }

    /*
     * Get the name of the second worker of a trace.
     */
    [[nodiscard]] static std::string secondWorkerName()
    {
        // the text of the name
        return "w2";
    }

    /*
     * Get the name of the statistics publisher.
     */
    [[nodiscard]] static std::string statisticsSourceName()
    {
        // the text of the name
        return "test statistics";
    }

    /*
     * Get the name of the trace publisher.
     */
    [[nodiscard]] static std::string tracesSourceName()
    {
        // the text of the name
        return "test traces";
    }

    /*
     * Get the name of the capture socket.
     */
    [[nodiscard]] static std::string captureSourceName()
    {
        // the text of the name
        return "test capture";
    }

    /*
     * Get the context of the sockets.
     */
    [[nodiscard]] Context::Context &getContext()
    {
        // expose the context
        return *this->context;
    }

    /*
     * Get the clock of the programs.
     */
    [[nodiscard]] const Clock::Clock &getClock() const
    {
        // expose the clock
        return this->hostClock;
    }

    /*
     * Parse the arguments with the option table that the function fills.
     */
    static CommandLine::ParseStatusType parse(void (*addOptions)(CommandLine::CommandLine &),
                                              CommandLine::CommandLine &commandLine,
                                              const std::vector<std::string> &arguments)
    {
        // fill the table, parse and name the reason of a failure
        addOptions(commandLine);
        std::string reason;
        const CommandLine::ParseStatusType parseStatusType = commandLine.parseArguments(arguments,
                                                                                        reason);
        CAPTURE(reason);
        return parseStatusType;
    }

    /*
     * Start a broker and its workers in a thread and wait until every worker registered.
     */
    void startStack(const std::vector<Worker::ServiceType> &serviceTypes, const uint64_t resultSize)
    {
        // the plan names inproc endpoints that no other test uses
        this->stackPlan.clientEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-clients");
        this->stackPlan.workerEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-workers");
        this->stackPlan.serviceTypes = serviceTypes;
        this->stackPlan.resultSize = resultSize;
        this->stopRequested.store(false);
        this->stackThread = std::thread(runStack,
                                        std::ref(getContext()),
                                        std::cref(this->stackPlan),
                                        std::ref(this->workerCount),
                                        std::cref(this->stopRequested));
        const size_t expectedCount = serviceTypes.size();
        REQUIRE(TestSupport::waitFor([this, expectedCount]() noexcept {
            return this->workerCount.load() >= expectedCount;
        }));
    }

    /*
     * Stop the stack and join its thread.
     */
    void stopStack()
    {
        // a stack that never started has no thread
        this->stopRequested.store(true);
        if (this->stackThread.joinable()) {
            this->stackThread.join();
        }
    }

    /*
     * Run the client program against the stack with the arguments after the brokers option.
     */
    [[nodiscard]] int runClient(JobqApplication::JobqApplication &jobqApplication,
                                const std::vector<std::string> &arguments)
    {
        // the brokers option comes first
        std::vector<std::string> allArguments = {"--brokers", this->stackPlan.clientEndpoint};
        allArguments.insert(allArguments.end(), arguments.cbegin(), arguments.cend());
        CommandLine::CommandLine commandLine("netcom_jobq_client", "");
        REQUIRE(parse(JobqApplication::addClientOptions, commandLine, allArguments)
                == CommandLine::ParseStatusType::PARSED);
        return jobqApplication.runClient(commandLine);
    }

    /*
     * Get a file name that no other test and no earlier run uses, the fixture removes it at the end.
     */
    [[nodiscard]] std::string getUniqueName(const std::string &suffix)
    {
        // name the file after the test class with four random bytes as hex digits
        static constexpr size_t randomSize = 4;
        const std::vector<uint8_t> randomBytes = Crypto::getRandomBytes(randomSize);
        REQUIRE(randomBytes.size() == randomSize);
        std::string name = "netcom-jobq-application-test_";
        std::for_each(randomBytes.cbegin(), randomBytes.cend(), [&name](const uint8_t randomByte) {
            name += Utils::getHexText(randomByte, 2);
        });
        name += suffix;
        this->names.push_back(name);
        return name;
    }

    /*
     * Write a file with the given content, byte for byte.
     */
    static void writeFile(const std::string &path, const std::string &content)
    {
        // write in binary mode
        std::ofstream stream(path, std::ios::out | std::ios::binary | std::ios::trunc);
        REQUIRE(stream.is_open());
        stream << content;
        stream.close();
        REQUIRE_FALSE(stream.fail());
    }

    /*
     * Read a whole file, empty when it does not exist.
     */
    [[nodiscard]] static std::string readFile(const std::string &path)
    {
        // read in binary mode
        std::ifstream stream(path, std::ios::in | std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(stream)),
                           std::istreambuf_iterator<char>());
    }

    /*
     * Get whether a line that starts with the prefix exists.
     */
    [[nodiscard]] static bool getLineStartingWith(const std::vector<std::string> &lines,
                                                  const std::string &prefix)
    {
        // look for the first line
        return std::any_of(lines.cbegin(), lines.cend(), [&prefix](const std::string &line) {
            return line.compare(0, prefix.size(), prefix) == 0;
        });
    }

    /*
     * Get the line that starts with the prefix, empty when there is none.
     */
    [[nodiscard]] static std::string getLineWithPrefix(const std::vector<std::string> &lines,
                                                       const std::string &prefix)
    {
        // find the first line
        const std::vector<std::string>::const_iterator iterator
            = std::find_if(lines.cbegin(), lines.cend(), [&prefix](const std::string &line) {
                  return line.compare(0, prefix.size(), prefix) == 0;
              });
        if (iterator == lines.cend()) {
            return std::string();
        }
        return *iterator;
    }

    /*
     * Get the number after "name=" in a summary line, the missing value when the name is missing.
     */
    [[nodiscard]] static uint64_t getSummaryNumber(const std::string &summary,
                                                   const std::string &name)
    {
        // the name is a word of the line
        const std::string key = " " + name + "=";
        const size_t position = summary.find(key);
        if (position == std::string::npos) {
            return getMissingNumber();
        }
        uint64_t value = 0;
        const std::string rest = summary.substr(position + key.size());
        return Utils::parseUint64(rest.substr(0, rest.find(' ')), value) ? value
                                                                         : getMissingNumber();
    }

    /*
     * Get the value of a summary number that is missing or no number.
     */
    [[nodiscard]] static uint64_t getMissingNumber()
    {
        // the largest value, which no counter reaches
        return std::numeric_limits<uint64_t>::max();
    }

    /*
     * Wait until the broker of a thread created its journal, which it opens after every bind.
     * A client that connects to an inproc endpoint before its bind races with the bind in libzmq.
     */
    [[nodiscard]] static bool waitForJournal(const std::string &journalPath)
    {
        // the file exists once the broker opened its journal
        return TestSupport::waitFor([&journalPath]() {
            const std::ifstream journalStream(journalPath);
            return journalStream.is_open();
        });
    }

    /*
     * Send a control request until the broker answers it, false when it never answered.
     */
    [[nodiscard]] static bool waitForAnswer(ControlClient::ControlClient &controlClient,
                                            const ControlMessages::ControlCommandType commandType,
                                            ControlMessages::ControlResponse &controlResponse)
    {
        // a slow broker answers a later request
        return TestSupport::waitFor([&controlClient, commandType, &controlResponse]() {
            return controlClient.sendControlRequest(commandType, controlResponse, 50ms)
                   == Definitions::RequestStatusType::ANSWERED;
        });
    }

    /*
     * Stop the broker of a thread with STOP and join the thread, false when STOP got no answer.
     * A broker that ended at its open has no control endpoint, and its thread ended by itself.
     */
    [[nodiscard]] static bool stopBroker(ControlClient::ControlClient &controlClient,
                                         std::thread &brokerThread)
    {
        // the broker drains after its answer, the join waits for the end of the drain
        ControlMessages::ControlResponse stopResponse;
        const bool stopped = waitForAnswer(controlClient,
                                           ControlMessages::ControlCommandType::STOP,
                                           stopResponse);
        brokerThread.join();
        return stopped;
    }

    /*
     * Wait until the XPUB of a publisher received the subscription of the monitor.
     */
    [[nodiscard]] static bool waitForSubscription(Publisher::Publisher &publisher)
    {
        // hand every subscription message to the publisher
        return TestSupport::waitFor([&publisher]() {
            std::vector<zmq::message_t> frames;
            while (publisher.getSocket().receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                publisher.onReceivedMessage(frames);
            }
            return publisher.getSubscriptionCount() > 0;
        });
    }

    // delete copy and move operators
    TestJobqApplication(const TestJobqApplication &other) = delete;
    TestJobqApplication &operator=(const TestJobqApplication &other) = delete;
    TestJobqApplication(TestJobqApplication &&other) noexcept = delete;
    TestJobqApplication &operator=(TestJobqApplication &&other) noexcept = delete;

protected:
    HostClock::HostClock hostClock;            // clock of the programs
    std::unique_ptr<Context::Context> context; // context of the sockets
    StackPlan stackPlan;                       // plan of the stack in its thread
    std::atomic<bool> stopRequested;           // the stack must stop
    std::atomic<size_t> workerCount;           // workers that the broker of the stack knows
    std::thread stackThread;                   // thread of the stack
    std::vector<std::string> names;            // files that the test removes
};

TEST_CASE_METHOD(TestJobqApplication,
                 "Converters of the commands and the options are symmetric",
                 "[JobqApplication][testConverters]")
{
    // every command
    const std::vector<JobqApplication::ClientCommandType> commands
        = {JobqApplication::ClientCommandType::SUBMIT,
           JobqApplication::ClientCommandType::SUBMIT_BATCH,
           JobqApplication::ClientCommandType::DISCOVER,
           JobqApplication::ClientCommandType::DEAD_LETTERS};
    std::for_each(commands.cbegin(),
                  commands.cend(),
                  [](const JobqApplication::ClientCommandType clientCommandType) {
                      REQUIRE(JobqApplication::toClientCommandType(
                                  JobqApplication::fromClientCommandType(clientCommandType))
                              == clientCommandType);
                  });
    REQUIRE(
        JobqApplication::fromClientCommandType(JobqApplication::ClientCommandType::UNKNOWN).empty());
    REQUIRE(JobqApplication::toClientCommandType("Submit")
            == JobqApplication::ClientCommandType::UNKNOWN);

    // every option, the numbers of the table run from 1 to the seconds of the monitor
    static constexpr uint8_t lastOptionNumber = static_cast<uint8_t>(
        JobqApplication::OptionType::SECONDS);
    for (uint8_t number = 1; number <= lastOptionNumber; ++number) {
        const JobqApplication::OptionType optionType = static_cast<JobqApplication::OptionType>(
            number);
        REQUIRE(JobqApplication::toOptionType(JobqApplication::fromOptionType(optionType))
                == optionType);
    }
    REQUIRE(JobqApplication::fromOptionType(JobqApplication::OptionType::UNKNOWN) == "--unknown");
    REQUIRE(JobqApplication::toOptionType("--nothing") == JobqApplication::OptionType::UNKNOWN);
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Option tables hold the defaults of the port table",
                 "[JobqApplication][testOptionDefaults]")
{
    // broker
    CommandLine::CommandLine brokerLine("netcom_jobq_broker", "");
    REQUIRE(parse(JobqApplication::addBrokerOptions, brokerLine, std::vector<std::string>())
            == CommandLine::ParseStatusType::PARSED);
    REQUIRE(brokerLine.getText("--clients") == "tcp://127.0.0.1:5520");
    REQUIRE(brokerLine.getText("--workers") == "tcp://127.0.0.1:5521");
    REQUIRE(brokerLine.getText("--statistics") == "tcp://127.0.0.1:5522");
    REQUIRE(brokerLine.getText("--state") == "tcp://127.0.0.1:5523");
    REQUIRE(brokerLine.getText("--control") == "tcp://127.0.0.1:5620");
    REQUIRE(brokerLine.getText("--strategy") == "LEAST_RECENTLY_USED");
    REQUIRE(brokerLine.getText("--flush") == "record");
    REQUIRE_FALSE(brokerLine.getFlag("--primary"));
    REQUIRE_FALSE(brokerLine.getFlag("--backup"));

    // worker, the broker list holds the primary and the backup
    CommandLine::CommandLine workerLine("netcom_jobq_worker", "");
    REQUIRE(parse(JobqApplication::addWorkerOptions, workerLine, std::vector<std::string>())
            == CommandLine::ParseStatusType::PARSED);
    REQUIRE(workerLine.getText("--brokers") == "tcp://127.0.0.1:5521,tcp://127.0.0.1:5531");
    REQUIRE(workerLine.getText("--service") == "checksum");
    REQUIRE(workerLine.getNumber("--capacity") == static_cast<uint64_t>(1));
    REQUIRE(workerLine.getText("--control") == "tcp://127.0.0.1:5621");

    // client
    CommandLine::CommandLine clientLine("netcom_jobq_client", "");
    REQUIRE(parse(JobqApplication::addClientOptions, clientLine, {"discover", "checksum"})
            == CommandLine::ParseStatusType::PARSED);
    REQUIRE(clientLine.getText("--brokers") == "tcp://127.0.0.1:5520,tcp://127.0.0.1:5530");
    REQUIRE(clientLine.getText("--priority") == "normal");
    REQUIRE(clientLine.getNumber("--deadline") == static_cast<uint64_t>(0));

    // monitor
    CommandLine::CommandLine monitorLine("netcom_jobq_monitor", "");
    REQUIRE(parse(JobqApplication::addMonitorOptions, monitorLine, std::vector<std::string>())
            == CommandLine::ParseStatusType::PARSED);
    REQUIRE(monitorLine.getText("--statistics") == "tcp://127.0.0.1:5522");
    REQUIRE(monitorLine.getNumber("--count") == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Option tables refuse wrong values and wrong commands",
                 "[JobqApplication][testOptionLimits]")
{
    // a strategy and a flush mode outside the choices
    CommandLine::CommandLine strategyLine("netcom_jobq_broker", "");
    REQUIRE(parse(JobqApplication::addBrokerOptions, strategyLine, {"--strategy", "RANDOM"})
            == CommandLine::ParseStatusType::INVALID);
    CommandLine::CommandLine flushLine("netcom_jobq_broker", "");
    REQUIRE(parse(JobqApplication::addBrokerOptions, flushLine, {"--flush", "never"})
            == CommandLine::ParseStatusType::INVALID);

    // a service outside the choices, a capacity above the maximum
    CommandLine::CommandLine serviceLine("netcom_jobq_worker", "");
    REQUIRE(parse(JobqApplication::addWorkerOptions, serviceLine, {"--service", "thumbnail"})
            == CommandLine::ParseStatusType::INVALID);
    CommandLine::CommandLine capacityLine("netcom_jobq_worker", "");
    REQUIRE(parse(JobqApplication::addWorkerOptions, capacityLine, {"--capacity", "65"})
            == CommandLine::ParseStatusType::INVALID);
    CommandLine::CommandLine capacityZeroLine("netcom_jobq_worker", "");
    REQUIRE(parse(JobqApplication::addWorkerOptions, capacityZeroLine, {"--capacity", "0"})
            == CommandLine::ParseStatusType::INVALID);

    // the client needs a command with its argument and takes at most three words
    CommandLine::CommandLine oneWordLine("netcom_jobq_client", "");
    REQUIRE(parse(JobqApplication::addClientOptions, oneWordLine, {"discover"})
            == CommandLine::ParseStatusType::INVALID);
    CommandLine::CommandLine fourWordsLine("netcom_jobq_client", "");
    REQUIRE(parse(JobqApplication::addClientOptions, fourWordsLine, {"submit", "a", "b", "c"})
            == CommandLine::ParseStatusType::INVALID);
    CommandLine::CommandLine priorityLine("netcom_jobq_client", "");
    REQUIRE(parse(JobqApplication::addClientOptions,
                  priorityLine,
                  {"--priority", "urgent", "discover", "x"})
            == CommandLine::ParseStatusType::INVALID);

    // the monitor count has a maximum
    CommandLine::CommandLine countLine("netcom_jobq_monitor", "");
    REQUIRE(parse(JobqApplication::addMonitorOptions, countLine, {"--count", "1000001"})
            == CommandLine::ParseStatusType::INVALID);
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Endpoint list takes tcp and inproc endpoints in their order",
                 "[JobqApplication][testEndpointList]")
{
    // a list in the order of the failover
    std::vector<std::string> endpoints;
    REQUIRE(JobqApplication::parseEndpointList("tcp://127.0.0.1:5520,inproc://backup", endpoints));
    REQUIRE(endpoints == std::vector<std::string>({"tcp://127.0.0.1:5520", "inproc://backup"}));
    REQUIRE(JobqApplication::parseEndpointList("tcp://127.0.0.1:5520", endpoints));
    REQUIRE(endpoints.size() == static_cast<size_t>(1));

    // an empty list, an empty entry, an unknown scheme and a bad port refuse the whole list
    const std::vector<std::string> wrongTexts = splitText(
        "|,|tcp://127.0.0.1:5520,|,tcp://127.0.0.1:5520|tcp://127.0.0.1:5520,,tcp://127.0.0.1:5530"
        "|http://127.0.0.1:5520|tcp://127.0.0.1:5520 tcp://127.0.0.1:5530|tcp://127.0.0.1:99999"
        "|127.0.0.1:5520");
    std::for_each(wrongTexts.cbegin(), wrongTexts.cend(), [](const std::string &wrongText) {
        std::vector<std::string> wrongEndpoints = {"stale"};
        const std::string listText = "list '" + wrongText + "'";
        CAPTURE(listText);
        REQUIRE_FALSE(JobqApplication::parseEndpointList(wrongText, wrongEndpoints));
        REQUIRE(wrongEndpoints.empty());
    });
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Client keys load as CURVE options and wrong paths say why",
                 "[JobqApplication][testClientKeys]")
{
    // no keys leave the options alone
    SocketOptions::SocketOptions socketOptions;
    std::string errorText;
    REQUIRE(JobqApplication::loadClientKeys("", socketOptions, errorText));
    REQUIRE(socketOptions.mechanismType == Definitions::MechanismType::NONE);

    // a path needs a directory and a name
    REQUIRE_FALSE(JobqApplication::loadClientKeys("worker", socketOptions, errorText));
    REQUIRE_FALSE(errorText.empty());
    REQUIRE_FALSE(JobqApplication::loadClientKeys("keys/", socketOptions, errorText));

    // a pair that does not exist
    REQUIRE_FALSE(
        JobqApplication::loadClientKeys("./netcom-jobq-no-such-pair", socketOptions, errorText));
    REQUIRE_FALSE(errorText.find("netcom-jobq-no-such-pair") == std::string::npos);
    REQUIRE(socketOptions.mechanismType == Definitions::MechanismType::NONE);

    // the pair of a worker and the public key of the broker in the key directory
    REQUIRE(Crypto::initialize());
    const std::string workerName = getUniqueName("");
    const std::string brokerName = std::string(JobqSettings::BROKER_KEY_NAME);
    const KeyStore::KeyStore keyStore(".");
    CurveKeyPair::CurveKeyPair workerKeys;
    REQUIRE(CurveKeys::generate(workerKeys) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(keyStore.saveKeyPair(workerName, workerKeys) == CurveKeys::KeyStatusType::VALID);
    names.push_back(keyStore.getPublicKeyPath(workerName));
    names.push_back(keyStore.getSecretKeyPath(workerName));

    // the broker key is missing
    REQUIRE_FALSE(JobqApplication::loadClientKeys("./" + workerName, socketOptions, errorText));
    REQUIRE_FALSE(errorText.find(brokerName) == std::string::npos);

    // the broker key is there
    REQUIRE_FALSE(std::ifstream(keyStore.getPublicKeyPath(brokerName)).is_open());
    CurveKeyPair::CurveKeyPair brokerKeys;
    REQUIRE(CurveKeys::generate(brokerKeys) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(keyStore.saveKeyPair(brokerName, brokerKeys) == CurveKeys::KeyStatusType::VALID);
    names.push_back(keyStore.getPublicKeyPath(brokerName));
    names.push_back(keyStore.getSecretKeyPath(brokerName));
    REQUIRE(JobqApplication::loadClientKeys("./" + workerName, socketOptions, errorText));
    REQUIRE(socketOptions.mechanismType == Definitions::MechanismType::CURVE);
    REQUIRE_FALSE(socketOptions.curveServer);
    REQUIRE(socketOptions.curvePublicKey == workerKeys.publicKey);
    REQUIRE(socketOptions.curveSecretKey == workerKeys.secretKey);
    REQUIRE(socketOptions.curveServerKey == brokerKeys.publicKey);
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Broker refuses a wrong command line with the exit code 64",
                 "[JobqApplication][testBrokerMisuse]")
{
    // every row is a wrong combination of valid options
    const std::vector<std::vector<std::string>> rows
        = {{"--primary", "--backup"},
           {"--peer", "tcp://127.0.0.1:5533"},
           {"--state", "tcp://127.0.0.1:5523"},
           {"--tap", "tcp://127.0.0.1:5524", "--keys", "keys"},
           {"--clients", "udp://127.0.0.1:1"},
           {"--primary", "--peer", "ipc://peer"},
           {"--tap", "carrier-pigeon"}};
    std::for_each(rows.cbegin(), rows.cend(), [this](const std::vector<std::string> &arguments) {
        const std::string rowText = "first option " + arguments.at(0);
        CAPTURE(rowText);
        CommandLine::CommandLine commandLine("netcom_jobq_broker", "");
        REQUIRE(parse(JobqApplication::addBrokerOptions, commandLine, arguments)
                == CommandLine::ParseStatusType::PARSED);
        JobqApplication::JobqApplication jobqApplication(getContext(), getClock());
        REQUIRE(jobqApplication.runBroker(commandLine)
                == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
        REQUIRE(jobqApplication.getOutputLines().empty());
    });
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Broker fails with the exit code 1 when its keys or its endpoints are wrong",
                 "[JobqApplication][testBrokerFailures]")
{
    // a key directory without keys
    CommandLine::CommandLine keysLine("netcom_jobq_broker", "");
    REQUIRE(parse(JobqApplication::addBrokerOptions,
                  keysLine,
                  {"--clients",
                   TestSupport::getUniqueInprocEndpoint("jobq-keys-clients"),
                   "--workers",
                   TestSupport::getUniqueInprocEndpoint("jobq-keys-workers"),
                   "--keys",
                   "./netcom-jobq-no-key-directory",
                   "--control",
                   ""})
            == CommandLine::ParseStatusType::PARSED);
    JobqApplication::JobqApplication keysApplication(*context, hostClock);
    REQUIRE(keysApplication.runBroker(keysLine) == CommonSettings::FAILED_EXIT_CODE);

    // a control endpoint that is taken
    const std::string controlEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-taken-control");
    Socket::Socket taker(*context, Definitions::SocketType::REP, "taker");
    REQUIRE(taker.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(taker.bind(controlEndpoint) == Definitions::SocketStatusType::BOUND);
    CommandLine::CommandLine takenLine("netcom_jobq_broker", "");
    REQUIRE(parse(JobqApplication::addBrokerOptions,
                  takenLine,
                  {"--clients",
                   TestSupport::getUniqueInprocEndpoint("jobq-taken-clients"),
                   "--workers",
                   TestSupport::getUniqueInprocEndpoint("jobq-taken-workers"),
                   "--control",
                   controlEndpoint})
            == CommandLine::ParseStatusType::PARSED);
    JobqApplication::JobqApplication takenApplication(*context, hostClock);
    REQUIRE(takenApplication.runBroker(takenLine) == CommonSettings::FAILED_EXIT_CODE);
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Broker serves until STOP, drains and exits with 0",
                 "[JobqApplication][testBrokerStop]")
{
    // the broker runs in a thread of its own with inproc endpoints
    const std::string controlEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-broker-control");
    const std::string journalPath = getUniqueName(".journal");
    CommandLine::CommandLine commandLine("netcom_jobq_broker", "");
    REQUIRE(parse(JobqApplication::addBrokerOptions,
                  commandLine,
                  {"--name",
                   alphaName(),
                   "--clients",
                   TestSupport::getUniqueInprocEndpoint("jobq-stop-clients"),
                   "--workers",
                   TestSupport::getUniqueInprocEndpoint("jobq-stop-workers"),
                   "--statistics",
                   TestSupport::getUniqueInprocEndpoint("jobq-stop-statistics"),
                   "--journal",
                   journalPath,
                   "--control",
                   controlEndpoint})
            == CommandLine::ParseStatusType::PARSED);
    JobqApplication::JobqApplication jobqApplication(*context, hostClock);
    int exitCode = -1;
    std::thread brokerThread([&jobqApplication, &commandLine, &exitCode]() {
        exitCode = jobqApplication.runBroker(commandLine);
    });

    // the control client connects after the binds, even after a failed wait to stop a slow broker
    const bool journaled = waitForJournal(journalPath);
    ControlClient::ControlClient controlClient(*context, hostClock, "test control");
    const bool connected = controlClient.open(controlEndpoint)
                           == Definitions::SocketStatusType::CONNECTED;

    // the control endpoint answers when the broker serves, STATUS names the state
    ControlMessages::ControlResponse statusResponse;
    const bool answered = journaled && connected
                          && waitForAnswer(controlClient,
                                           ControlMessages::ControlCommandType::STATUS,
                                           statusResponse);

    // the broker counters are the control statistics, when the arrays of the build can hold them
    const Broker::Broker unopenedBroker(*context, hostClock, Broker::BrokerConfiguration());
    const bool statisticsFit = unopenedBroker.getControlStatistics().size()
                               <= Settings::MaximumArraySize;
    ControlMessages::ControlResponse statisticsResponse;
    const bool counted = !statisticsFit
                         || (answered
                             && TestSupport::waitFor([&controlClient, &statisticsResponse]() {
                                    return controlClient.sendControlRequest(
                                               ControlMessages::ControlCommandType::STATISTICS,
                                               statisticsResponse,
                                               50ms)
                                               == Definitions::RequestStatusType::ANSWERED
                                           && !statisticsResponse.getControlStatistics().empty();
                                }));

    // STOP ends the run after a drain, the thread ends before any check that could leave the test
    const bool stopped = stopBroker(controlClient, brokerThread);
    REQUIRE(journaled);
    REQUIRE(connected);
    REQUIRE(answered);
    REQUIRE(statusResponse.getStatusText() == "running");
    REQUIRE(counted);
    REQUIRE(stopped);
    REQUIRE(exitCode == CommonSettings::SUCCEEDED_EXIT_CODE);
    const std::vector<std::string> &lines = jobqApplication.getOutputLines();
    REQUIRE(getLineStartingWith(lines, "Started Broker on inproc://"));
    REQUIRE(getLineStartingWith(lines, "Started BrokerWorkers on "));
    REQUIRE(getLineStartingWith(lines, "Started BrokerStatistics on "));
    REQUIRE_FALSE(getLineStartingWith(lines, "Started BrokerPair on "));
    REQUIRE(getLineStartingWith(lines, "Draining the broker alpha"));
    REQUIRE(getLineStartingWith(lines, "The broker alpha is drained and stopped"));
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Backup moves the defaults that were not given by the backup offset",
                 "[JobqApplication][testBackupOffsets]")
{
    // the port 5533, 5523 plus the offset, is held by the test or by another program already
    Socket::Socket holder(*context, Definitions::SocketType::REP, "port holder");
    REQUIRE(holder.open() == Definitions::SocketStatusType::OPENED);
    [[maybe_unused]] const Definitions::SocketStatusType holdStatusType = holder.bind(
        "tcp://127.0.0.1:5533");

    // a backup whose state endpoint is the default binds 5533, so it can not open
    CommandLine::CommandLine defaultLine("netcom_jobq_broker", "");
    REQUIRE(parse(JobqApplication::addBrokerOptions,
                  defaultLine,
                  {"--backup",
                   "--clients",
                   TestSupport::getUniqueInprocEndpoint("jobq-held-clients"),
                   "--workers",
                   TestSupport::getUniqueInprocEndpoint("jobq-held-workers"),
                   "--statistics",
                   TestSupport::getUniqueInprocEndpoint("jobq-held-statistics"),
                   "--control",
                   ""})
            == CommandLine::ParseStatusType::PARSED);
    JobqApplication::JobqApplication defaultApplication(*context, hostClock);
    REQUIRE(defaultApplication.runBroker(defaultLine) == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE_FALSE(getLineStartingWith(defaultApplication.getOutputLines(), "Started "));

    // given endpoints keep their values, the state endpoint included
    const std::string controlEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-backup-control");
    const std::string clientEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-backup-clients");
    const std::string workerEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-backup-workers");
    const std::string statisticsEndpoint = TestSupport::getUniqueInprocEndpoint(
        "jobq-backup-statistics");
    const std::string stateEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-backup-state");
    const std::string journalPath = getUniqueName(".journal");
    CommandLine::CommandLine givenLine("netcom_jobq_broker", "");
    REQUIRE(parse(JobqApplication::addBrokerOptions,
                  givenLine,
                  {"--backup",
                   "--clients",
                   clientEndpoint,
                   "--workers",
                   workerEndpoint,
                   "--statistics",
                   statisticsEndpoint,
                   "--state",
                   stateEndpoint,
                   "--journal",
                   journalPath,
                   "--control",
                   controlEndpoint})
            == CommandLine::ParseStatusType::PARSED);
    JobqApplication::JobqApplication givenApplication(*context, hostClock);
    int exitCode = -1;
    std::thread brokerThread([&givenApplication, &givenLine, &exitCode]() {
        exitCode = givenApplication.runBroker(givenLine);
    });
    const bool journaled = waitForJournal(journalPath);
    ControlClient::ControlClient controlClient(*context, hostClock, "test control");
    const bool connected = controlClient.open(controlEndpoint)
                           == Definitions::SocketStatusType::CONNECTED;
    ControlMessages::ControlResponse controlResponse;
    const bool answered = journaled && connected
                          && waitForAnswer(controlClient,
                                           ControlMessages::ControlCommandType::STATUS,
                                           controlResponse);
    const bool stopped = stopBroker(controlClient, brokerThread);
    REQUIRE(journaled);
    REQUIRE(connected);
    REQUIRE(answered);
    REQUIRE(stopped);

    // the lines name the endpoints that the backup bound
    const std::vector<std::string> &lines = givenApplication.getOutputLines();
    REQUIRE(exitCode == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(getLineStartingWith(lines, "Started Broker on " + clientEndpoint));
    REQUIRE(getLineStartingWith(lines, "Started BrokerWorkers on " + workerEndpoint));
    REQUIRE(getLineStartingWith(lines, "Started BrokerStatistics on " + statisticsEndpoint));
    REQUIRE(getLineStartingWith(lines, "Started BrokerPair on " + stateEndpoint));
    REQUIRE(getLineStartingWith(lines, "The broker backup is drained and stopped"));
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Broker tap captures the requests that a client sends through it",
                 "[JobqApplication][testBrokerTap]")
{
    // the broker with a tap runs in a thread of its own, the proxy has its clients endpoint
    const std::string controlEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-tap-control");
    const std::string clientEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-tap-clients");
    const std::string tapEndpoint = TestSupport::getUniqueInprocEndpoint("jobq-tap-capture");
    const std::string journalPath = getUniqueName(".journal");
    CommandLine::CommandLine brokerLine("netcom_jobq_broker", "");
    REQUIRE(parse(JobqApplication::addBrokerOptions,
                  brokerLine,
                  {"--clients",
                   clientEndpoint,
                   "--workers",
                   TestSupport::getUniqueInprocEndpoint("jobq-tap-workers"),
                   "--statistics",
                   TestSupport::getUniqueInprocEndpoint("jobq-tap-statistics"),
                   "--tap",
                   tapEndpoint,
                   "--journal",
                   journalPath,
                   "--control",
                   controlEndpoint})
            == CommandLine::ParseStatusType::PARSED);
    CommandLine::CommandLine monitorLine("netcom_jobq_monitor", "");
    REQUIRE(parse(JobqApplication::addMonitorOptions,
                  monitorLine,
                  {"--tap", tapEndpoint, "--count", "2", "--seconds", "20"})
            == CommandLine::ParseStatusType::PARSED);
    JobqApplication::JobqApplication brokerApplication(getContext(), getClock());
    JobqApplication::JobqApplication monitorApplication(getContext(), getClock());
    int brokerExitCode = -1;
    std::thread brokerThread([&brokerApplication, &brokerLine, &brokerExitCode]() {
        brokerExitCode = brokerApplication.runBroker(brokerLine);
    });
    const bool journaled = waitForJournal(journalPath);
    ControlClient::ControlClient controlClient(getContext(), getClock(), "test control");
    const bool connected = controlClient.open(controlEndpoint)
                           == Definitions::SocketStatusType::CONNECTED;
    ControlMessages::ControlResponse controlResponse;
    const bool answered = journaled && connected
                          && waitForAnswer(controlClient,
                                           ControlMessages::ControlCommandType::STATUS,
                                           controlResponse);

    // the monitor reads two captured messages in a thread of its own, it ends after 20 s at the latest
    std::atomic<bool> monitorDone(false);
    int monitorExitCode = -1;
    std::thread monitorThread([&monitorApplication, &monitorLine, &monitorExitCode, &monitorDone]() {
        monitorExitCode = monitorApplication.runMonitor(monitorLine);
        monitorDone.store(true);
    });

    // a client asks again until the monitor has two messages, the first may miss the subscription
    bool parsed = true;
    uint32_t seed = 1;
    while (answered && parsed && !monitorDone.load()) {
        const std::vector<std::string> arguments = {"--seed",
                                                    std::to_string(seed),
                                                    "--brokers",
                                                    clientEndpoint,
                                                    "--timeout",
                                                    "2000",
                                                    discoverCommand(),
                                                    echoService()};
        ++seed;
        CommandLine::CommandLine clientLine("netcom_jobq_client", "");
        parsed = parse(JobqApplication::addClientOptions, clientLine, arguments)
                 == CommandLine::ParseStatusType::PARSED;
        JobqApplication::JobqApplication clientApplication(getContext(), getClock());
        [[maybe_unused]] const int clientExitCode = parsed ? clientApplication.runClient(clientLine)
                                                           : CommonSettings::FAILED_EXIT_CODE;
    }

    // both threads end before any check that could leave the test, STOP ends the broker with the proxy
    monitorThread.join();
    const bool stopped = stopBroker(controlClient, brokerThread);
    REQUIRE(journaled);
    REQUIRE(connected);
    REQUIRE(answered);
    REQUIRE(parsed);
    REQUIRE(monitorExitCode == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(getLineStartingWith(monitorApplication.getOutputLines(), "captured 2 frames from "));
    REQUIRE(stopped);
    REQUIRE(brokerExitCode == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(getLineStartingWith(brokerApplication.getOutputLines(), "Started BrokerTap on "));
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Worker refuses a wrong command line with the exit code 64",
                 "[JobqApplication][testWorkerMisuse]")
{
    // every row is a wrong value of a valid option
    const std::vector<std::vector<std::string>> rows
        = {{"--brokers", "tcp://127.0.0.1:5521,"},
           {"--brokers", "nothing"},
           {"--keys", "no-slash"},
           {"--keys", "./netcom-jobq-no-such-worker-keys"},
           {"--name", "a-name-of-more-than-thirty-two-bytes-in-it"}};
    std::for_each(rows.cbegin(), rows.cend(), [this](const std::vector<std::string> &arguments) {
        const std::string rowText = "first option " + arguments.at(0) + " " + arguments.at(1);
        CAPTURE(rowText);
        std::vector<std::string> allArguments = arguments;
        allArguments.push_back("--control");
        allArguments.push_back("");
        CommandLine::CommandLine commandLine("netcom_jobq_worker", "");
        REQUIRE(parse(JobqApplication::addWorkerOptions, commandLine, allArguments)
                == CommandLine::ParseStatusType::PARSED);
        JobqApplication::JobqApplication jobqApplication(getContext(), getClock());
        REQUIRE(jobqApplication.runWorker(commandLine)
                == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
    });
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Client refuses a wrong command line with the exit code 64",
                 "[JobqApplication][testClientMisuse]")
{
    // a payload file that is one byte too large
    const std::string largePath = getUniqueName(".bin");
    writeFile(largePath, std::string(JobqSettings::MaximumPayloadSize + 1, 'x'));
    const std::string emptyEndpoint = "tcp://127.0.0.1:1";

    // every row is a wrong command of a valid option table
    const std::vector<std::vector<std::string>> rows
        = {{"subscribe", "checksum"},
           {"submit", "checksum"},
           {"submit", "checksum", "netcom-jobq-no-such-file"},
           {"submit", "checksum", largePath},
           {"submit", "mmi.service", largePath},
           {"submit-batch", "checksum", "0"},
           {"submit-batch", "checksum", "1000001"},
           {"submit-batch", "checksum", "many"},
           {"submit-batch", "a-service-name-of-more-than-thirty-two-bytes", "5"},
           {"discover", "checksum", "extra"},
           {"dead-letters", "mmi.deadletters"},
           {"--brokers", "udp://127.0.0.1:1", "discover", "checksum"},
           {"--keys", "no-slash", "discover", "checksum"}};
    std::for_each(rows.cbegin(),
                  rows.cend(),
                  [this, &emptyEndpoint](const std::vector<std::string> &arguments) {
                      const std::string rowText = "first word " + arguments.at(0) + " "
                                                  + arguments.at(1);
                      CAPTURE(rowText);
                      std::vector<std::string> allArguments = {"--brokers", emptyEndpoint};
                      allArguments.insert(allArguments.end(), arguments.cbegin(), arguments.cend());
                      CommandLine::CommandLine commandLine("netcom_jobq_client", "");
                      REQUIRE(parse(JobqApplication::addClientOptions, commandLine, allArguments)
                              == CommandLine::ParseStatusType::PARSED);
                      JobqApplication::JobqApplication jobqApplication(getContext(), getClock());
                      REQUIRE(jobqApplication.runClient(commandLine)
                              == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
                      REQUIRE(jobqApplication.getDoneCount() == static_cast<uint64_t>(0));
                  });
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Client batch prints the summary line that the scripts parse",
                 "[JobqApplication][testBatchSummary]")
{
    // an echo, a checksum and a burn worker serve the three services
    startStack({Worker::ServiceType::ECHO, Worker::ServiceType::CHECKSUM, Worker::ServiceType::BURN},
               0);
    const std::vector<std::string> services = {"echo", "checksum", "burn"};
    std::for_each(services.cbegin(), services.cend(), [this](const std::string &service) {
        CAPTURE(service);
        JobqApplication::JobqApplication jobqApplication(getContext(), getClock());
        const std::string seedText = std::to_string(static_cast<int>(service.at(0)));
        const std::vector<std::string> arguments = {"--seed",
                                                    seedText,
                                                    batchCommand(),
                                                    service,
                                                    "40"};
        REQUIRE(runClient(jobqApplication, arguments) == CommonSettings::SUCCEEDED_EXIT_CODE);
        REQUIRE(jobqApplication.getDoneCount() == static_cast<uint64_t>(40));
        REQUIRE(jobqApplication.getFailedCount() == static_cast<uint64_t>(0));

        // one summary line with the counters in a fixed order
        const std::string summary = getLineWithPrefix(jobqApplication.getOutputLines(), "summary ");
        REQUIRE(summary.find("summary submitted=40 done=40 failed=0 duplicates=")
                == static_cast<size_t>(0));
        REQUIRE(getSummaryNumber(summary, "failed") == static_cast<uint64_t>(0));
        REQUIRE(getSummaryNumber(summary, "duplicates") == static_cast<uint64_t>(0));
        REQUIRE(getSummaryNumber(summary, "failovers") == static_cast<uint64_t>(0));
        REQUIRE(getSummaryNumber(summary, "wrong") == static_cast<uint64_t>(0));
        REQUIRE_FALSE(getSummaryNumber(summary, "resubmitted") == getMissingNumber());
        REQUIRE_FALSE(getSummaryNumber(summary, "elapsed_ms") == getMissingNumber());
        REQUIRE(getSummaryNumber(summary, "p50_ms") <= getSummaryNumber(summary, "p99_ms"));
        REQUIRE(getSummaryNumber(summary, "p99_ms") <= getSummaryNumber(summary, "max_ms"));
    });
}

TEST_CASE_METHOD(
    TestJobqApplication,
    "Client batch above the quota burst and the client limit still ends every job once",
    "[JobqApplication][testBatchQuota]")
{
    // the broker takes a burst and then refills, the client waits at its limit of unfinished jobs
    startStack({Worker::ServiceType::ECHO, Worker::ServiceType::ECHO}, 0);
    static constexpr uint64_t extraJobCount = 100;
    const uint64_t jobCount = JobqSettings::MAXIMUM_CLIENT_QUEUED_JOB_COUNT + extraJobCount;
    JobqApplication::JobqApplication jobqApplication(*context, hostClock);
    REQUIRE(runClient(jobqApplication, {"submit-batch", "echo", std::to_string(jobCount)})
            == CommonSettings::SUCCEEDED_EXIT_CODE);
    const std::string summary = getLineWithPrefix(jobqApplication.getOutputLines(), "summary ");
    REQUIRE(getSummaryNumber(summary, "submitted") == jobCount);
    REQUIRE(getSummaryNumber(summary, "done") == jobCount);
    REQUIRE(getSummaryNumber(summary, "failed") == static_cast<uint64_t>(0));
    REQUIRE(getSummaryNumber(summary, "wrong") == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Client submit prints the result and writes it to the output file",
                 "[JobqApplication][testSubmit]")
{
    startStack({Worker::ServiceType::ECHO, Worker::ServiceType::CHECKSUM}, 0);

    // an echo returns the file
    const std::string inputPath = getUniqueName(".txt");
    writeFile(inputPath, "hello jobq");
    JobqApplication::JobqApplication echoApplication(*context, hostClock);
    REQUIRE(runClient(echoApplication, {"submit", "echo", inputPath})
            == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(echoApplication.getDoneCount() == static_cast<uint64_t>(1));
    REQUIRE(getLineStartingWith(echoApplication.getOutputLines(), "job "));
    REQUIRE(std::any_of(echoApplication.getOutputLines().cbegin(),
                        echoApplication.getOutputLines().cend(),
                        [](const std::string &line) {
                            return line.find(": hello jobq") != std::string::npos;
                        }));

    // the result goes to the file as well
    const std::string outputPath = getUniqueName(".out");
    JobqApplication::JobqApplication fileApplication(*context, hostClock);
    REQUIRE(runClient(fileApplication, {"--output", outputPath, "submit", "echo", inputPath})
            == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(readFile(outputPath) == "hello jobq");

    // a checksum is the CRC32 of the file as decimal text, an empty file has the checksum 0
    const std::string emptyPath = getUniqueName(".empty");
    writeFile(emptyPath, "");
    JobqApplication::JobqApplication checksumApplication(*context, hostClock);
    REQUIRE(runClient(checksumApplication, {"--output", outputPath, "submit", "checksum", emptyPath})
            == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(readFile(outputPath) == "0");

    // a file of the maximum size passes
    const std::string largePath = getUniqueName(".max");
    writeFile(largePath, std::string(JobqSettings::MaximumPayloadSize, 'm'));
    JobqApplication::JobqApplication largeApplication(*context, hostClock);
    REQUIRE(runClient(largeApplication, {"--output", outputPath, "submit", "echo", largePath})
            == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(readFile(outputPath).size() == JobqSettings::MaximumPayloadSize);
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Client streams a large result to the output file and a second run truncates it",
                 "[JobqApplication][testLargeResult]")
{
    // a render result of three chunks and a bit
    static constexpr uint64_t fullChunkCount = 3;
    static constexpr uint64_t lastChunkSize = 123;
    static constexpr uint64_t resultSize = JobqSettings::ResultChunkSize * fullChunkCount
                                           + lastChunkSize;
    startStack({Worker::ServiceType::RENDER}, resultSize);
    const std::string inputPath = getUniqueName(".txt");
    writeFile(inputPath, "render me");
    const std::string outputPath = getUniqueName(".out");

    // the file holds the whole result, the run says how many chunks came
    JobqApplication::JobqApplication firstApplication(*context, hostClock);
    REQUIRE(runClient(firstApplication, {"--output", outputPath, "submit", "render", inputPath})
            == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(readFile(outputPath).size() == resultSize);
    REQUIRE(std::any_of(firstApplication.getOutputLines().cbegin(),
                        firstApplication.getOutputLines().cend(),
                        [](const std::string &line) {
                            return line.find(std::to_string(resultSize) + " bytes in 4 chunks")
                                   != std::string::npos;
                        }));

    // the same output file again starts empty and holds one result, not two
    JobqApplication::JobqApplication secondApplication(*context, hostClock);
    REQUIRE(runClient(secondApplication, {"--output", outputPath, "submit", "render", inputPath})
            == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(readFile(outputPath).size() == resultSize);

    // chunk 0 of a later attempt truncates the file again, the chunks of the attempt follow
    const std::string chunkText(10, 'c');
    secondApplication.onReceivedChunk(1,
                                      2,
                                      0,
                                      reinterpret_cast<const uint8_t *>(chunkText.data()),
                                      chunkText.size());
    REQUIRE(readFile(outputPath).empty());

    // without an output file the result is counted and not kept
    JobqApplication::JobqApplication countApplication(*context, hostClock);
    REQUIRE(runClient(countApplication, {"submit", "render", inputPath})
            == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(std::any_of(countApplication.getOutputLines().cbegin(),
                        countApplication.getOutputLines().cend(),
                        [](const std::string &line) {
                            return line.find("not kept, use --output") != std::string::npos;
                        }));
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Client discovers services and lists dead letters",
                 "[JobqApplication][testDiscover]")
{
    startStack({Worker::ServiceType::ECHO}, 0);

    // a served service gets 200 and the exit code 0
    JobqApplication::JobqApplication servedApplication(*context, hostClock);
    REQUIRE(runClient(servedApplication, {"discover", "echo"})
            == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(getLineStartingWith(servedApplication.getOutputLines(), "service echo: served (200)"));

    // an unknown service gets 404 and the exit code 1
    JobqApplication::JobqApplication unknownApplication(*context, hostClock);
    REQUIRE(runClient(unknownApplication, {"discover", "thumbnail"})
            == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE(getLineStartingWith(unknownApplication.getOutputLines(),
                                "service thumbnail: not served (404)"));

    // a service without dead letters has an empty list
    JobqApplication::JobqApplication letterApplication(*context, hostClock);
    REQUIRE(runClient(letterApplication, {"dead-letters", "echo"})
            == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(getLineStartingWith(letterApplication.getOutputLines(), "no dead letters"));
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Client ends a job that nobody serves with a failure after its timeout",
                 "[JobqApplication][testClientTimeout]")
{
    // the broker has no worker for the service, the job waits until the client gives it up
    startStack({Worker::ServiceType::ECHO}, 0);
    const std::string inputPath = getUniqueName(".txt");
    writeFile(inputPath, "nobody serves this");
    JobqApplication::JobqApplication jobqApplication(*context, hostClock);
    REQUIRE(runClient(jobqApplication, {"--timeout", "300", "submit", "orphan", inputPath})
            == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE(jobqApplication.getDoneCount() == static_cast<uint64_t>(0));
    REQUIRE(jobqApplication.getFailedCount() == static_cast<uint64_t>(1));
    REQUIRE(std::any_of(jobqApplication.getOutputLines().cbegin(),
                        jobqApplication.getOutputLines().cend(),
                        [](const std::string &line) {
                            return line.find("failed: ") != std::string::npos;
                        }));

    // a batch without a broker fails every job and prints its summary
    const std::string unusedEndpoint = "tcp://127.0.0.1:1";
    JobqApplication::JobqApplication batchApplication(*context, hostClock);
    CommandLine::CommandLine commandLine("netcom_jobq_client", "");
    REQUIRE(
        parse(JobqApplication::addClientOptions,
              commandLine,
              {"--brokers", unusedEndpoint, "--timeout", "200", batchCommand(), echoService(), "3"})
        == CommandLine::ParseStatusType::PARSED);
    REQUIRE(batchApplication.runClient(commandLine) == CommonSettings::FAILED_EXIT_CODE);
    const std::string summary = getLineWithPrefix(batchApplication.getOutputLines(), "summary ");
    REQUIRE(getSummaryNumber(summary, "done") == static_cast<uint64_t>(0));
    REQUIRE(getSummaryNumber(summary, "failed") == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Monitor prints the statistics table of every publication",
                 "[JobqApplication][testMonitorStatistics]")
{
    // the XPUB of the test publishes once the monitor subscribed, so no publication is lost
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("jobq-monitor-statistics");
    Publisher::Publisher publisher(getContext(),
                                   getClock(),
                                   statisticsSourceName(),
                                   Definitions::SocketType::XPUB,
                                   false);
    REQUIRE(publisher.open(endpoint) == Definitions::SocketStatusType::BOUND);

    // two publications end the monitor, which runs in a thread of its own
    CommandLine::CommandLine commandLine("netcom_jobq_monitor", "");
    REQUIRE(parse(JobqApplication::addMonitorOptions,
                  commandLine,
                  {"--statistics", endpoint, "--count", "2", "--seconds", "20"})
            == CommandLine::ParseStatusType::PARSED);
    JobqApplication::JobqApplication jobqApplication(*context, hostClock);
    int exitCode = -1;
    std::thread monitorThread([&jobqApplication, &commandLine, &exitCode]() {
        exitCode = jobqApplication.runMonitor(commandLine);
    });

    // one statistics message, published twice after the subscription
    JobqMessages::ServiceStatistic serviceStatistic;
    serviceStatistic.service = "checksum";
    serviceStatistic.queuedCount = 7;
    serviceStatistic.runningCount = 2;
    serviceStatistic.workerCount = 3;
    serviceStatistic.deadLetterCount = 1;
    serviceStatistic.medianWaitTime = 20ms;
    serviceStatistic.tailWaitTime = 90ms;
    const JobqMessages::StatisticsMessage statisticsMessage("alpha",
                                                            JobqDefinitions::PairStateType::ACTIVE,
                                                            true,
                                                            {{"submitted", 11}, {"finished", 9}},
                                                            {serviceStatistic});
    const bool subscribed = waitForSubscription(publisher);
    static constexpr size_t publicationCount = 2;
    size_t sentCount = 0;
    for (size_t index = 0; subscribed && index < publicationCount; ++index) {
        if (publisher.publish(std::string(JobqDefinitions::STATISTICS_TOPIC),
                              JobqDefinitions::fromMessageType(
                                  JobqDefinitions::MessageType::STATISTICS),
                              statisticsMessage.getBytes())
            == Definitions::SocketStatusType::SENT) {
            ++sentCount;
        }
    }

    // the monitor thread ends before any check that could leave the test
    monitorThread.join();
    REQUIRE(subscribed);
    REQUIRE(sentCount == publicationCount);
    REQUIRE(exitCode == CommonSettings::SUCCEEDED_EXIT_CODE);

    // the broker line, the counters and the table with its row
    const std::vector<std::string> &lines = jobqApplication.getOutputLines();
    REQUIRE(getLineStartingWith(lines, "broker alpha ACTIVE draining"));
    REQUIRE(getLineStartingWith(lines, "counters: submitted=11 finished=9"));
    REQUIRE(getLineStartingWith(lines, "service "));
    REQUIRE(std::any_of(lines.cbegin(), lines.cend(), [](const std::string &line) {
        return line.compare(0, 8, "checksum") == 0 && line.find(" 7 ") != std::string::npos
               && line.find(" 90") != std::string::npos;
    }));
    REQUIRE(std::count_if(lines.cbegin(),
                          lines.cend(),
                          [](const std::string &line) {
                              return line.compare(0, 13, "broker alpha ") == 0;
                          })
            == static_cast<std::ptrdiff_t>(2));
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Monitor follows only the events of one trace",
                 "[JobqApplication][testMonitorTrace]")
{
    // the XPUB of the test publishes once the monitor subscribed, so no publication is lost
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("jobq-monitor-trace");
    Publisher::Publisher publisher(getContext(),
                                   getClock(),
                                   tracesSourceName(),
                                   Definitions::SocketType::XPUB,
                                   false);
    REQUIRE(publisher.open(endpoint) == Definitions::SocketStatusType::BOUND);

    // three events of the followed trace end the monitor, which runs in a thread of its own
    CommandLine::CommandLine commandLine("netcom_jobq_monitor", "");
    REQUIRE(parse(JobqApplication::addMonitorOptions,
                  commandLine,
                  {"--statistics", endpoint, "--trace", "7", "--count", "3", "--seconds", "20"})
            == CommandLine::ParseStatusType::PARSED);
    JobqApplication::JobqApplication jobqApplication(*context, hostClock);
    int exitCode = -1;
    std::thread monitorThread([&jobqApplication, &commandLine, &exitCode]() {
        exitCode = jobqApplication.runMonitor(commandLine);
    });

    // the publisher alternates two traces after the subscription
    const JobqMessages::TraceMessage followed(41,
                                              7,
                                              JobqDefinitions::JobEventType::DISPATCHED,
                                              checksumService(),
                                              firstWorkerName(),
                                              2,
                                              JobqDefinitions::JobqStatusType::DONE);
    const JobqMessages::TraceMessage other(42,
                                           8,
                                           JobqDefinitions::JobEventType::QUEUED,
                                           burnService(),
                                           secondWorkerName(),
                                           1,
                                           JobqDefinitions::JobqStatusType::DONE);
    const uint16_t messageType = JobqDefinitions::fromMessageType(
        JobqDefinitions::MessageType::TRACE);
    const bool subscribed = waitForSubscription(publisher);
    static constexpr size_t publicationCount = 3;
    size_t sentCount = 0;
    for (size_t index = 0; subscribed && index < publicationCount; ++index) {
        if (publisher.publish(std::string(JobqDefinitions::TRACE_TOPIC),
                              messageType,
                              other.getBytes())
                == Definitions::SocketStatusType::SENT
            && publisher.publish(std::string(JobqDefinitions::TRACE_TOPIC),
                                 messageType,
                                 followed.getBytes())
                   == Definitions::SocketStatusType::SENT) {
            ++sentCount;
        }
    }

    // the monitor thread ends before any check that could leave the test
    monitorThread.join();
    REQUIRE(subscribed);
    REQUIRE(sentCount == publicationCount);
    REQUIRE(exitCode == CommonSettings::SUCCEEDED_EXIT_CODE);

    // three lines of the followed trace and none of the other
    const std::vector<std::string> &lines = jobqApplication.getOutputLines();
    const std::string expected
        = "trace 7 job 41 DISPATCHED service=checksum worker=w1 attempt=2 status=DONE";
    REQUIRE(std::count_if(lines.cbegin(),
                          lines.cend(),
                          [&expected](const std::string &line) { return line.find(expected) == 0; })
            == static_cast<std::ptrdiff_t>(3));
    REQUIRE(std::none_of(lines.cbegin(), lines.cend(), [](const std::string &line) {
        return line.find("trace 8") != std::string::npos;
    }));
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Monitor prints the messages that a tap captured",
                 "[JobqApplication][testMonitorTap]")
{
    // an XPUB stands for the capture socket of a tap and sends once the monitor subscribed
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("jobq-monitor-tap");
    Socket::Socket capture(getContext(), Definitions::SocketType::XPUB, captureSourceName());
    REQUIRE(capture.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(capture.bind(endpoint) == Definitions::SocketStatusType::BOUND);

    // two captured messages end the monitor, which runs in a thread of its own
    CommandLine::CommandLine commandLine("netcom_jobq_monitor", "");
    REQUIRE(parse(JobqApplication::addMonitorOptions,
                  commandLine,
                  {"--tap", endpoint, "--count", "2", "--seconds", "20"})
            == CommandLine::ParseStatusType::PARSED);
    JobqApplication::JobqApplication jobqApplication(*context, hostClock);
    int exitCode = -1;
    std::thread monitorThread([&jobqApplication, &commandLine, &exitCode]() {
        exitCode = jobqApplication.runMonitor(commandLine);
    });

    // the frames of a submission: the routing id of the client and an envelope
    const JobqMessages::SubmitRequest submitRequest(9,
                                                    JobqMessages::JobHeader(),
                                                    std::vector<uint8_t>({1, 2, 3}),
                                                    "");
    const Envelope::Envelope envelope(JobqDefinitions::fromMessageType(
                                          JobqDefinitions::MessageType::SUBMIT),
                                      5,
                                      std::chrono::milliseconds::zero(),
                                      submitRequest.getBytes());
    const std::vector<uint8_t> envelopeBytes = envelope.getBytes();
    const bool subscribed = TestSupport::waitFor([&capture]() {
        std::vector<zmq::message_t> frames;
        return capture.receive(frames, true) == Definitions::SocketStatusType::RECEIVED
               && frames.size() == 1 && *frames.at(0).data<uint8_t>() == 1;
    });
    static constexpr size_t publicationCount = 2;
    size_t sentCount = 0;
    for (size_t index = 0; subscribed && index < publicationCount; ++index) {
        std::vector<zmq::message_t> frames;
        frames.emplace_back("cli1", 4);
        frames.emplace_back(envelopeBytes.data(), envelopeBytes.size());
        if (capture.send(frames, true) == Definitions::SocketStatusType::SENT) {
            ++sentCount;
        }
    }

    // the monitor thread ends before any check that could leave the test
    monitorThread.join();
    REQUIRE(subscribed);
    REQUIRE(sentCount == publicationCount);
    REQUIRE(exitCode == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(jobqApplication.getOutputLines().size() == static_cast<size_t>(2));
    REQUIRE(jobqApplication.getOutputLines().at(0).find(
                "captured 2 frames from 63 6C 69 31: SUBMIT request 5")
            == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestJobqApplication,
                 "Monitor ends with 1 when nothing arrives and refuses a tap with keys or a trace",
                 "[JobqApplication][testMonitorFailures]")
{
    // nobody publishes, the time ends the monitor
    CommandLine::CommandLine silentLine("netcom_jobq_monitor", "");
    REQUIRE(parse(JobqApplication::addMonitorOptions,
                  silentLine,
                  {"--statistics", "tcp://127.0.0.1:1", "--seconds", "1"})
            == CommandLine::ParseStatusType::PARSED);
    JobqApplication::JobqApplication silentApplication(*context, hostClock);
    REQUIRE(silentApplication.runMonitor(silentLine) == CommonSettings::FAILED_EXIT_CODE);
    REQUIRE(getLineStartingWith(silentApplication.getOutputLines(), "no publication arrived from "));

    // a tap has no CURVE and follows no trace
    const std::vector<std::vector<std::string>> rows
        = {{"--tap", "tcp://127.0.0.1:5524", "--keys", "keys/monitor"},
           {"--tap", "tcp://127.0.0.1:5524", "--trace", "5"},
           {"--tap", "carrier-pigeon"},
           {"--statistics", "carrier-pigeon"},
           {"--keys", "no-slash"}};
    std::for_each(rows.cbegin(), rows.cend(), [this](const std::vector<std::string> &arguments) {
        const std::string rowText = "first option " + arguments.at(0);
        CAPTURE(rowText);
        CommandLine::CommandLine commandLine("netcom_jobq_monitor", "");
        REQUIRE(parse(JobqApplication::addMonitorOptions, commandLine, arguments)
                == CommandLine::ParseStatusType::PARSED);
        JobqApplication::JobqApplication jobqApplication(getContext(), getClock());
        REQUIRE(jobqApplication.runMonitor(commandLine)
                == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
    });
}
