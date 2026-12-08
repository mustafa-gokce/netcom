#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Clock.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/RetryPolicy.h"
#include "../core/include/RetryReport.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/RequestClient.h"
#include "../patterns/include/RequestHandler.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"

class MockManualClock final : public netcom::Clock::Clock
{
public:
    /*
     * Clock that stands still until the example moves it, so that seconds of timeouts pass in milliseconds.
     */
    MockManualClock()
        : netcom::Clock::Clock()
        , time(std::chrono::milliseconds::zero())
    {}
    ~MockManualClock() final = default;

    // delete copy constructor and copy assignment operator
    MockManualClock(const MockManualClock &) = delete;
    MockManualClock &operator=(const MockManualClock &) = delete;

    // delete move constructor and move assignment operator
    MockManualClock(MockManualClock &&) = delete;
    MockManualClock &operator=(MockManualClock &&) = delete;

public:
    /*
     * Get the steady time that the example set.
     */
    [[nodiscard]] std::chrono::milliseconds getTime() const final
    {
        // expose the steady time
        return this->time;
    }

    /*
     * Get the wall time, which equals the steady time plus a fixed start.
     */
    [[nodiscard]] std::chrono::milliseconds getWallTime() const final
    {
        // expose the wall time of one fixed day
        return std::chrono::milliseconds(1700000000000) + this->time;
    }

    /*
     * Move the time forward.
     */
    void advanceTime(const std::chrono::milliseconds step)
    {
        // move the time
        this->time += step;
    }

private:
    std::chrono::milliseconds time; // steady time in milliseconds
};

class MockPrintHandler final : public netcom::RequestHandler::RequestHandler
{
public:
    /*
     * Handler that prints every outcome of the client with the time since its start and counts it.
     */
    explicit MockPrintHandler(const netcom::Clock::Clock &clock)
        : netcom::RequestHandler::RequestHandler()
        , clock(clock)
        , startTime(clock.getTime())
        , answeredCount(0)
        , refusedCount(0)
        , reportCount(0)
        , lastRequestStatusType(netcom::Definitions::RequestStatusType::UNKNOWN)
    {}
    ~MockPrintHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockPrintHandler(const MockPrintHandler &) = delete;
    MockPrintHandler &operator=(const MockPrintHandler &) = delete;

    // delete move constructor and move assignment operator
    MockPrintHandler(MockPrintHandler &&) = delete;
    MockPrintHandler &operator=(MockPrintHandler &&) = delete;

public:
    /*
     * Print the response and count it, an error response is the refusal of the server.
     */
    void onReceivedResponse(const uint64_t requestId,
                            const uint16_t messageType,
                            const std::vector<uint8_t> &body) final
    {
        using namespace netcom;

        // print the refusal with its reason
        const std::string timeText = "  t=" + std::to_string(this->getElapsedTime().count())
                                     + " ms ";
        if (messageType == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE)) {
            const ControlMessages::ErrorResponse errorResponse(body.data(), body.size());
            ++this->refusedCount;
            this->lastRequestStatusType = Definitions::RequestStatusType::REJECTED;
            Utils::printLine(timeText + "client got the refusal of request "
                             + std::to_string(requestId) + ": "
                             + std::string(Definitions::getMessageStatusTypeText(
                                 errorResponse.getRefusedMessageStatusType())));
            return;
        }

        // print the response
        ++this->answeredCount;
        this->lastRequestStatusType = Definitions::RequestStatusType::ANSWERED;
        Utils::printLine(timeText + "client got the response to request " + std::to_string(requestId)
                         + " with " + std::to_string(body.size()) + " body bytes");
    }

    /*
     * Print the report and count it.
     */
    void onReceivedRetryReport(const netcom::RetryReport::RetryReport &retryReport) final
    {
        // print the report
        ++this->reportCount;
        this->lastRequestStatusType = retryReport.lastRequestStatusType;
        netcom::Utils::printLine("  t=" + std::to_string(this->getElapsedTime().count())
                                 + " ms client reports: "
                                 + netcom::RetryReport::getRetryReportText(retryReport));
    }

    /*
     * Get the time since the start of the handler.
     */
    [[nodiscard]] std::chrono::milliseconds getElapsedTime() const
    {
        // expose the time since the start
        return this->clock.getTime() - this->startTime;
    }

    /*
     * Get the number of responses.
     */
    [[nodiscard]] size_t getAnsweredCount() const
    {
        // expose the count
        return this->answeredCount;
    }

    /*
     * Get the number of refusals.
     */
    [[nodiscard]] size_t getRefusedCount() const
    {
        // expose the count
        return this->refusedCount;
    }

    /*
     * Get the number of reports.
     */
    [[nodiscard]] size_t getReportCount() const
    {
        // expose the count
        return this->reportCount;
    }

    /*
     * Get the status of the last outcome.
     */
    [[nodiscard]] netcom::Definitions::RequestStatusType getLastRequestStatusType() const
    {
        // expose the status
        return this->lastRequestStatusType;
    }

private:
    const netcom::Clock::Clock &clock;                            // reference for clock
    const std::chrono::milliseconds startTime;                    // steady time of the start
    size_t answeredCount;                                         // responses that arrived
    size_t refusedCount;                                          // error responses that arrived
    size_t reportCount;                                           // reports that arrived
    netcom::Definitions::RequestStatusType lastRequestStatusType; // status of the last outcome
};

/*
 * Parse the command line and get false with the reason for a wrong one.
 */
[[nodiscard]] bool parseCommandLine(int argc,
                                    char *argv[],
                                    bool &scheduleOnly,
                                    uint32_t &seed,
                                    std::vector<std::string> &endpoints,
                                    uint32_t &requestCount,
                                    std::string &reason);

/*
 * Print the delays that the retry policy of the seed draws and the times of the attempts that follow from them.
 */
void printSchedule(uint32_t seed);

/*
 * Wait until the socket has a message, get false when the timeout passes first.
 */
[[nodiscard]] bool waitReadable(netcom::Socket::Socket &socket, std::chrono::milliseconds timeout);

/*
 * Receive the waiting requests of a server socket, print each one and answer it unless the server drops the reply.
 * Get the number of replies that the server sent.
 */
[[nodiscard]] size_t answerRequests(netcom::Socket::Socket &server,
                                    const netcom::Clock::Clock &clock,
                                    size_t &dropCount);

/*
 * Let the server of the endpoint that the client is connected to answer, and hand its response to the client.
 */
void serveClient(netcom::RequestClient::RequestClient &client,
                 const netcom::Clock::Clock &clock,
                 const std::vector<std::unique_ptr<netcom::Socket::Socket>> &servers,
                 const std::vector<std::string> &endpoints,
                 std::vector<size_t> &dropCounts);

/*
 * Run one request against in-process servers on simulated time, each server drops the number of replies given.
 * Get true when the outcome is the expected one: an answer, or a report of exhaustion.
 */
[[nodiscard]] bool runScenario(netcom::Context::Context &context,
                               size_t scenarioNumber,
                               std::string_view title,
                               const std::vector<size_t> &dropCounts,
                               bool expectAnswer,
                               uint32_t seed);

/*
 * Send requests to the servers of the endpoints on the clock of the host and wait for every outcome.
 * Get true when every request is answered.
 */
[[nodiscard]] bool runLiveClient(netcom::Context::Context &context,
                                 const std::vector<std::string> &endpoints,
                                 uint32_t requestCount,
                                 uint32_t seed);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_30_request_client", "");
    commandLine.addFlag("--schedule", "print the retry delays of the seed and end");
    commandLine.addTextOption("--seed", "SEED", "seed of the delays, 3 by default", "");
    commandLine.addTextOption("--endpoint",
                              "ENDPOINT",
                              "real server, the next ones are its failover list",
                              "");
    commandLine.addTextOption("--count", "COUNT", "requests to the real servers, 1 by default", "");
    commandLine.addNote(
        "Without arguments it runs three scenarios in this process on simulated time.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // command line must be valid
    bool scheduleOnly = false;
    uint32_t seed = 3;
    std::vector<std::string> endpoints;
    uint32_t requestCount = 1;
    std::string reason;
    if (!parseCommandLine(argc, argv, scheduleOnly, seed, endpoints, requestCount, reason)) {
        return commandLine.refuse(reason);
    }
    Utils::installStopHandlers();

    // the schedule needs neither a socket nor a clock
    if (scheduleOnly) {
        printSchedule(seed);
        return 0;
    }

    // servers on the command line are real ones, so the client runs on the clock of the host
    Context::Context context;
    if (!endpoints.empty()) {
        return runLiveClient(context, endpoints, requestCount, seed) ? 0 : 1;
    }

    // print the schedule that the three scenarios follow
    printSchedule(seed);

    // the server drops the replies of the first two attempts, the third one is answered
    if (!runScenario(context,
                     1,
                     "scenario 1: a server drops the replies of the first two attempts",
                     {2},
                     true,
                     seed)) {
        Utils::logWarning("The request was not answered after its retries");
        return 1;
    }

    // the server never answers, the request ends with a report
    if (!runScenario(context,
                     2,
                     "scenario 2: a server never answers, the retries are bounded",
                     {std::numeric_limits<size_t>::max()},
                     false,
                     seed)) {
        Utils::logWarning("The request did not end with the report of its exhaustion");
        return 1;
    }

    // the first server never answers, the second one does
    if (!runScenario(context,
                     3,
                     "scenario 3: failover from a server that never answers to a second one",
                     {std::numeric_limits<size_t>::max(), 0},
                     true,
                     seed)) {
        Utils::logWarning("The request was not answered by the second server");
        return 1;
    }

    // example finished successfully
    return 0;
}

bool parseCommandLine(const int argc,
                      char *argv[],
                      bool &scheduleOnly,
                      uint32_t &seed,
                      std::vector<std::string> &endpoints,
                      uint32_t &requestCount,
                      std::string &reason)
{
    using namespace netcom;

    // go through the arguments
    const std::vector<std::string> arguments(argv + 1, argv + argc);
    bool countGiven = false;
    for (size_t index = 0; index < arguments.size(); ++index) {
        const std::string &argument = arguments.at(index);

        // flag without a value
        if (argument == "--schedule") {
            scheduleOnly = true;
            continue;
        }

        // option with a value
        const bool known = argument == "--seed" || argument == "--endpoint"
                           || argument == "--count";
        if (!known || index + 1 >= arguments.size()) {
            reason = "unknown option or missing value: " + argument;
            return false;
        }
        ++index;
        const std::string &value = arguments.at(index);
        if (argument == "--endpoint") {
            endpoints.push_back(value);
        } else if (argument == "--seed" && !Utils::parseUint32(value, seed)) {
            reason = "the seed is no number: " + value;
            return false;
        } else if (argument == "--count") {
            countGiven = true;
            if (!Utils::parseUint32(value, requestCount)) {
                reason = "the count is no number: " + value;
                return false;
            }
        }
    }

    // count must come with the real servers that it is meant for
    if (countGiven && endpoints.empty()) {
        reason = "the option --count needs at least one --endpoint";
        return false;
    }

    // command line parsed successfully
    return true;
}

void printSchedule(const uint32_t seed)
{
    using namespace netcom;

    // the same seed draws the same delays on every platform
    Utils::printLine("retry schedule of seed " + std::to_string(seed) + ": timeout "
                     + std::to_string(Settings::REQUEST_TIMEOUT_MSEC.count()) + " ms, base delay "
                     + std::to_string(Settings::RETRY_BASE_DELAY_MSEC.count())
                     + " ms, maximum delay "
                     + std::to_string(Settings::RETRY_MAXIMUM_DELAY_MSEC.count()) + " ms, "
                     + std::to_string(Settings::MAXIMUM_RETRY_COUNT) + " retries");
    RetryPolicy::RetryPolicy retryPolicy(seed);
    std::chrono::milliseconds attemptTime = std::chrono::milliseconds::zero();
    Utils::printLine("  attempt 1 is sent at 0 ms");
    for (uint32_t attempt = 0; attempt < Settings::MAXIMUM_RETRY_COUNT; ++attempt) {
        // the delay is drawn evenly from zero up to the ceiling of the failed attempt
        const std::chrono::milliseconds ceiling = retryPolicy.getMaximumDelay(attempt);
        const std::chrono::milliseconds delay = retryPolicy.getDelay(attempt);
        attemptTime += Settings::REQUEST_TIMEOUT_MSEC + delay;
        Utils::printLine("  attempt " + std::to_string(attempt + 1) + " times out, delay "
                         + std::to_string(delay.count()) + " ms of at most "
                         + std::to_string(ceiling.count()) + " ms, attempt "
                         + std::to_string(attempt + 2) + " is sent at "
                         + std::to_string(attemptTime.count()) + " ms");
    }
    Utils::printLine("  attempt " + std::to_string(Settings::MAXIMUM_RETRY_COUNT + 1)
                     + " times out at "
                     + std::to_string((attemptTime + Settings::REQUEST_TIMEOUT_MSEC).count())
                     + " ms and the request is exhausted");
}

bool waitReadable(netcom::Socket::Socket &socket, const std::chrono::milliseconds timeout)
{
    using namespace netcom;

    // watch the one socket
    Poller::Poller poller;
    const size_t socketIndex = poller.add(socket, Poller::PollEventType::READABLE);
    if (poller.poll(timeout) != Poller::PollStatusType::READY) {
        return false;
    }

    // expose whether the socket has a message
    return poller.getReadable(socketIndex);
}

size_t answerRequests(netcom::Socket::Socket &server,
                      const netcom::Clock::Clock &clock,
                      size_t &dropCount)
{
    using namespace netcom;

    // answer every waiting request
    size_t replyCount = 0;
    std::vector<zmq::message_t> frames;
    while (server.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
        // request must be a routing id and an envelope
        Envelope::Envelope envelope;
        if (frames.size() != 2
            || Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                      frames.at(1).size(),
                                      envelope)
                   != Definitions::MessageStatusType::DECODED) {
            continue;
        }

        // the server may drop the reply
        const std::string timeText = "  t=" + std::to_string(clock.getTime().count()) + " ms ";
        if (dropCount > 0) {
            --dropCount;
            Utils::printLine(timeText + server.getName() + " got request "
                             + std::to_string(envelope.getRequestId()) + " and drops the reply");
            continue;
        }

        // answer with the same request id
        Utils::printLine(timeText + server.getName() + " got request "
                         + std::to_string(envelope.getRequestId()) + " and answers it");
        const Envelope::Envelope response(envelope.getMessageType(),
                                          envelope.getRequestId(),
                                          clock.getWallTime(),
                                          envelope.getBody());
        std::vector<zmq::message_t> responseFrames;
        responseFrames.emplace_back(frames.at(0).data(), frames.at(0).size());
        responseFrames.emplace_back(response.getBytes().data(), response.getBytes().size());
        if (server.send(responseFrames, true) == Definitions::SocketStatusType::SENT) {
            ++replyCount;
        }
    }

    // expose the replies
    return replyCount;
}

void serveClient(netcom::RequestClient::RequestClient &client,
                 const netcom::Clock::Clock &clock,
                 const std::vector<std::unique_ptr<netcom::Socket::Socket>> &servers,
                 const std::vector<std::string> &endpoints,
                 std::vector<size_t> &dropCounts)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // server of the endpoint that the client is connected to gets the request
    for (size_t index = 0; index < servers.size(); ++index) {
        if (endpoints.at(index) != client.getEndpoint()
            || !waitReadable(*servers.at(index), 1000ms)) {
            continue;
        }
        if (answerRequests(*servers.at(index), clock, dropCounts.at(index)) == 0) {
            continue;
        }

        // the client takes the response
        std::vector<zmq::message_t> frames;
        if (waitReadable(client.getSocket(), 1000ms)
            && client.getSocket().receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                = client.onReceivedMessage(frames);
        }
    }
}

bool runScenario(netcom::Context::Context &context,
                 const size_t scenarioNumber,
                 const std::string_view title,
                 const std::vector<size_t> &dropCounts,
                 const bool expectAnswer,
                 const uint32_t seed)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the servers listen on endpoints of this scenario
    Utils::printLine(std::string(title));
    static constexpr uint16_t exampleMessageType = 0x0100;
    std::vector<std::unique_ptr<Socket::Socket>> servers;
    std::vector<std::string> endpoints;
    std::vector<size_t> remainingDrops = dropCounts;
    for (size_t index = 0; index < dropCounts.size(); ++index) {
        const std::string name = "server" + std::to_string(index);
        const std::string endpoint = Endpoint::getInprocEndpoint(
            "example30." + std::to_string(scenarioNumber) + "." + name);
        servers.emplace_back(new Socket::Socket(context, Definitions::SocketType::ROUTER, name));
        if (servers.back()->open() != Definitions::SocketStatusType::OPENED
            || servers.back()->bind(endpoint) != Definitions::SocketStatusType::BOUND) {
            return false;
        }
        endpoints.push_back(endpoint);
    }

    // the client connects to the first server
    MockManualClock clock;
    MockPrintHandler handler(clock);
    RequestClient::RequestClient client(context, clock, handler, "client", endpoints, seed);
    if (client.open() != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // send the request
    uint64_t requestId = 0;
    const std::vector<uint8_t> body = {1, 2, 3};
    if (client.sendRequest(exampleMessageType, body, requestId)
        != Definitions::RequestStatusType::UNKNOWN) {
        return false;
    }
    Utils::printLine("  t=0 ms client sends request " + std::to_string(requestId) + " to "
                     + client.getEndpoint());

    // let the simulated time pass in steps until the request has an outcome
    static constexpr std::chrono::milliseconds stepPeriod{1};
    static constexpr size_t maximumStepCount = 30000;
    uint64_t reopenCount = 0;
    uint64_t sentCount = std::numeric_limits<uint64_t>::max();
    for (size_t stepCount = 0; client.getPendingCount() > 0 && stepCount < maximumStepCount;
         ++stepCount) {
        // the client checks its deadlines
        client.maintain(clock.getTime());
        if (client.getReopenCount() != reopenCount) {
            reopenCount = client.getReopenCount();
            Utils::printLine("  t=" + std::to_string(clock.getTime().count())
                             + " ms the deadline passed, client reopened its socket on "
                             + client.getEndpoint());
        }

        // the server that the client sent to answers
        if (client.getSocket().getOutgoingMessageCounter() != sentCount) {
            sentCount = client.getSocket().getOutgoingMessageCounter();
            serveClient(client, clock, servers, endpoints, remainingDrops);
        }
        clock.advanceTime(stepPeriod);
    }

    // print the outcome, every send of the socket was an attempt of the one request
    Utils::printLine(
        "  outcome: request " + std::to_string(requestId) + " "
        + std::string(Definitions::fromRequestStatusType(handler.getLastRequestStatusType()))
        + " after " + std::to_string(client.getSocket().getOutgoingMessageCounter()) + " attempts, "
        + std::to_string(client.getReopenCount()) + " reopens");

    // check the outcome
    const Definitions::RequestStatusType expectedRequestStatusType
        = expectAnswer ? Definitions::RequestStatusType::ANSWERED
                       : Definitions::RequestStatusType::EXHAUSTED;
    return handler.getLastRequestStatusType() == expectedRequestStatusType
           && handler.getAnsweredCount() + handler.getReportCount() == 1;
}

bool runLiveClient(netcom::Context::Context &context,
                   const std::vector<std::string> &endpoints,
                   const uint32_t requestCount,
                   const uint32_t seed)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the client connects to the first endpoint of the list
    static constexpr uint16_t exampleMessageType = 0x0100;
    const HostClock::HostClock clock;
    MockPrintHandler handler(clock);
    RequestClient::RequestClient client(context, clock, handler, "client", endpoints, seed);
    if (client.open() != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // keep the pending requests full until every request has an outcome
    uint32_t sentCount = 0;
    while (Utils::getRunning()
           && handler.getAnsweredCount() + handler.getRefusedCount() + handler.getReportCount()
                  < requestCount) {
        // send while the client takes requests
        while (sentCount < requestCount
               && client.getPendingCount() < Settings::MaximumPendingRequests) {
            uint64_t requestId = 0;
            if (client.sendRequest(exampleMessageType, {1, 2, 3}, requestId)
                != Definitions::RequestStatusType::UNKNOWN) {
                return false;
            }
            ++sentCount;
        }

        // hand the responses to the client and check its deadlines
        if (waitReadable(client.getSocket(), 50ms)) {
            std::vector<zmq::message_t> frames;
            while (client.getSocket().receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                    = client.onReceivedMessage(frames);
            }
        }
        client.maintain(clock.getTime());
    }

    // print the summary, a resent request makes more sends than requests
    Utils::printLine("answered " + std::to_string(handler.getAnsweredCount()) + " of "
                     + std::to_string(requestCount) + " requests with "
                     + std::to_string(client.getSocket().getOutgoingMessageCounter()) + " sends, "
                     + std::to_string(handler.getRefusedCount()) + " refused, "
                     + std::to_string(handler.getReportCount()) + " reports, "
                     + std::to_string(client.getReopenCount()) + " reopens");
    return handler.getAnsweredCount() == requestCount;
}
