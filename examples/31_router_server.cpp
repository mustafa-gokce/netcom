#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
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
#include "../message/include/Envelope.h"
#include "../patterns/include/RouterServer.h"
#include "../patterns/include/ServerHandler.h"
#include "../patterns/include/WorkerPool.h"
#include "../patterns/include/WorkerSelector.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"

class MockManualClock final : public netcom::Clock::Clock
{
public:
    /*
     * Clock that stands still until the example moves it, so that the refill of a rate limit takes no time.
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

class MockLaterHandler final : public netcom::ServerHandler::ServerHandler
{
public:
    /*
     * Handler of the router server in the main thread that answers at once or keeps the requests for later.
     */
    explicit MockLaterHandler(const netcom::Clock::Clock &clock)
        : netcom::ServerHandler::ServerHandler()
        , clock(clock)
        , answerLater(false)
        , waitingRequests()
    {}
    ~MockLaterHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockLaterHandler(const MockLaterHandler &) = delete;
    MockLaterHandler &operator=(const MockLaterHandler &) = delete;

    // delete move constructor and move assignment operator
    MockLaterHandler(MockLaterHandler &&) = delete;
    MockLaterHandler &operator=(MockLaterHandler &&) = delete;

public:
    /*
     * Answer with the echo of the request, or keep the request and answer through the server later.
     */
    [[nodiscard]] netcom::Definitions::MessageStatusType onReceivedRequest(
        const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response) final
    {
        // keep the request for later
        if (this->answerLater) {
            this->waitingRequests.push_back(peerRequest);
            return netcom::Definitions::MessageStatusType::DECODED;
        }

        // answer at once
        response = this->getEchoBytes(peerRequest);
        return netcom::Definitions::MessageStatusType::DECODED;
    }

    /*
     * Get the bytes of the response to a request, its echo.
     */
    [[nodiscard]] std::vector<uint8_t> getEchoBytes(
        const netcom::ServerHandler::PeerRequest &peerRequest) const
    {
        // build the envelope of the echo with the request id of the request
        const netcom::Envelope::Envelope envelope(peerRequest.envelope.getMessageType(),
                                                  peerRequest.envelope.getRequestId(),
                                                  this->clock.getWallTime(),
                                                  peerRequest.envelope.getBody());
        return envelope.getBytes();
    }

    /*
     * Set whether the handler keeps the next requests.
     */
    void setAnswerLater(const bool answerLater)
    {
        // set the flag
        this->answerLater = answerLater;
    }

    /*
     * Get the requests that wait for an answer.
     */
    [[nodiscard]] const std::vector<netcom::ServerHandler::PeerRequest> &getWaitingRequests() const
    {
        // expose the requests
        return this->waitingRequests;
    }

private:
    const netcom::Clock::Clock &clock;                               // reference for clock
    bool answerLater;                                                // handler keeps the requests
    std::vector<netcom::ServerHandler::PeerRequest> waitingRequests; // requests that wait
};

class MockBarrierHandler final : public netcom::ServerHandler::ServerHandler
{
public:
    /*
     * Handler of the workers of a pool that answers with the echo, and lets the first requests wait for each other.
     * It runs in several threads at once, so every field has the lock.
     * The first requests wait until as many have arrived as there are workers, so each worker has one of them.
     */
    explicit MockBarrierHandler(const netcom::Clock::Clock &clock, const size_t partyCount)
        : netcom::ServerHandler::ServerHandler()
        , clock(clock)
        , partyCount(partyCount)
        , lock()
        , barrierCondition()
        , arrivedCount(0)
        , threadIds()
    {}
    ~MockBarrierHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockBarrierHandler(const MockBarrierHandler &) = delete;
    MockBarrierHandler &operator=(const MockBarrierHandler &) = delete;

    // delete move constructor and move assignment operator
    MockBarrierHandler(MockBarrierHandler &&) = delete;
    MockBarrierHandler &operator=(MockBarrierHandler &&) = delete;

public:
    /*
     * Wait at the barrier until every party has a request, then answer with the echo.
     */
    [[nodiscard]] netcom::Definitions::MessageStatusType onReceivedRequest(
        const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response) final
    {
        // keep track of the thread and wait for the other parties, a party that never comes ends the wait
        static constexpr std::chrono::milliseconds barrierTimeout{5000};
        {
            std::unique_lock<std::mutex> locker(this->lock);
            ++this->arrivedCount;
            this->threadIds.insert(std::this_thread::get_id());
            this->barrierCondition.notify_all();
            this->barrierCondition.wait_for(locker, barrierTimeout, [this]() {
                return this->arrivedCount >= this->partyCount;
            });
        }

        // answer with the echo
        const netcom::Envelope::Envelope envelope(peerRequest.envelope.getMessageType(),
                                                  peerRequest.envelope.getRequestId(),
                                                  this->clock.getWallTime(),
                                                  peerRequest.envelope.getBody());
        response = envelope.getBytes();
        return netcom::Definitions::MessageStatusType::DECODED;
    }

    /*
     * Get the number of different threads that ran the handler.
     */
    [[nodiscard]] size_t getThreadCount() const
    {
        // expose the count under the lock
        const std::lock_guard<std::mutex> locker(this->lock);
        return this->threadIds.size();
    }

private:
    const netcom::Clock::Clock &clock;        // reference for clock
    const size_t partyCount;                  // requests that the barrier waits for
    mutable std::mutex lock;                  // lock of the fields below
    std::condition_variable barrierCondition; // signal of an arrival
    size_t arrivedCount;                      // requests that arrived
    std::set<std::thread::id> threadIds;      // threads that ran the handler
};

/*
 * Parse the command line and get false with the reason for a wrong one.
 */
[[nodiscard]] bool parseCommandLine(
    int argc,
    char *argv[],
    std::string &endpoint,
    uint32_t &workerCount,
    uint32_t &requestCount,
    netcom::WorkerSelector::SelectionStrategyType &selectionStrategyType,
    std::string &reason);

/*
 * Wait until the socket has a message, get false when the timeout passes first.
 */
[[nodiscard]] bool waitReadable(netcom::Socket::Socket &socket, std::chrono::milliseconds timeout);

/*
 * Send a request envelope with the request id as the only frame of a message.
 */
[[nodiscard]] bool sendRequest(netcom::Socket::Socket &client,
                               const netcom::Clock::Clock &clock,
                               uint64_t requestId);

/*
 * Wait for a message of one envelope frame and decode it, serve the router server meanwhile when there is one.
 * Get false when nothing arrives within the timeout.
 */
[[nodiscard]] bool receiveEnvelope(netcom::Socket::Socket &client,
                                   netcom::RouterServer::RouterServer *routerServer,
                                   netcom::Envelope::Envelope &envelope);

/*
 * Get the status that an error response carries, UNKNOWN for another message.
 */
[[nodiscard]] netcom::Definitions::MessageStatusType getErrorStatus(
    const netcom::Envelope::Envelope &envelope);

/*
 * Hand every waiting message of the socket of the router server to the server.
 */
void serveRequests(netcom::RouterServer::RouterServer &routerServer);

/*
 * Get the counts as text such as [5, 5, 5, 5].
 */
[[nodiscard]] std::string getCountsText(const std::vector<uint64_t> &counts);

/*
 * Run a router server with its peer limits: the rate limit, the pending cap and a response to nobody.
 * Get true when every limit worked as expected.
 */
[[nodiscard]] bool runPeerLimits(netcom::Context::Context &context);

/*
 * Run a worker pool of four workers for every selection strategy and print how the requests spread.
 * Get true when every request was answered.
 */
[[nodiscard]] bool runStrategies(netcom::Context::Context &context);

/*
 * Serve the endpoint with a worker pool until the number of requests is answered or the process is asked to stop.
 */
[[nodiscard]] bool runServer(netcom::Context::Context &context,
                             const std::string &endpoint,
                             uint32_t workerCount,
                             uint32_t requestCount,
                             netcom::WorkerSelector::SelectionStrategyType selectionStrategyType);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_31_router_server", "");
    commandLine.addTextOption("--serve",
                              "ENDPOINT",
                              "bind the endpoint with a pool that echoes every request",
                              "");
    commandLine.addTextOption("--workers", "COUNT", "workers of the pool, 4 by default", "");
    commandLine.addTextOption("--requests",
                              "COUNT",
                              "end the server after that many answers, else Ctrl-C ends it",
                              "");
    commandLine.addTextOption("--strategy",
                              "NAME",
                              "ROUND_ROBIN, LEAST_RECENTLY_USED (default), LEAST_LOADED, "
                              "POWER_OF_TWO_CHOICES or STICKY_KEY",
                              "");
    commandLine.addNote(
        "Without arguments it runs the peer limits and every selection strategy in this process.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // command line must be valid
    std::string endpoint;
    uint32_t workerCount = 4;
    uint32_t requestCount = 0;
    WorkerSelector::SelectionStrategyType selectionStrategyType
        = WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED;
    std::string reason;
    if (!parseCommandLine(
            argc, argv, endpoint, workerCount, requestCount, selectionStrategyType, reason)) {
        return commandLine.refuse(reason);
    }
    Utils::installStopHandlers();

    // an endpoint on the command line makes this program a server for the client of example 30
    Context::Context context;
    if (!endpoint.empty()) {
        return runServer(context, endpoint, workerCount, requestCount, selectionStrategyType) ? 0
                                                                                              : 1;
    }

    // part 1 shows the limits of one peer
    Utils::printLine("part 1: a router server with limits for every peer");
    if (!runPeerLimits(context)) {
        Utils::logWarning("The peer limits did not work as expected");
        return 1;
    }

    // part 2 shows how a pool spreads the requests
    Utils::printLine("part 2: a pool of four workers under every selection strategy");
    if (!runStrategies(context)) {
        Utils::logWarning("The pool did not answer every request");
        return 1;
    }

    // example finished successfully
    return 0;
}

bool parseCommandLine(const int argc,
                      char *argv[],
                      std::string &endpoint,
                      uint32_t &workerCount,
                      uint32_t &requestCount,
                      netcom::WorkerSelector::SelectionStrategyType &selectionStrategyType,
                      std::string &reason)
{
    using namespace netcom;

    // go through the arguments, each one takes a value
    const std::vector<std::string> arguments(argv + 1, argv + argc);
    for (size_t index = 0; index < arguments.size(); index += 2) {
        const std::string &argument = arguments.at(index);
        const bool known = argument == "--serve" || argument == "--workers"
                           || argument == "--requests" || argument == "--strategy";
        if (!known || index + 1 >= arguments.size()) {
            reason = "unknown option or missing value: " + argument;
            return false;
        }
        const std::string &value = arguments.at(index + 1);

        // take the value
        if (argument == "--serve") {
            endpoint = value;
        } else if (argument == "--workers") {
            if (!Utils::parseUint32(value, workerCount) || workerCount == 0) {
                reason = "the worker count is no number above zero: " + value;
                return false;
            }
        } else if (argument == "--requests") {
            if (!Utils::parseUint32(value, requestCount)) {
                reason = "the request count is no number: " + value;
                return false;
            }
        } else {
            selectionStrategyType = WorkerSelector::toSelectionStrategyType(value);
            if (selectionStrategyType == WorkerSelector::SelectionStrategyType::UNKNOWN) {
                reason = "the selection strategy is unknown: " + value;
                return false;
            }
        }
    }

    // options must come with the endpoint of the server that they are meant for
    if (endpoint.empty() && !arguments.empty()) {
        reason = "the options --workers, --requests and --strategy need --serve";
        return false;
    }

    // command line parsed successfully
    return true;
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

bool sendRequest(netcom::Socket::Socket &client,
                 const netcom::Clock::Clock &clock,
                 const uint64_t requestId)
{
    using namespace netcom;

    // build the envelope of the request and send it as the only frame
    static constexpr uint16_t exampleMessageType = 0x0100;
    const Envelope::Envelope envelope(exampleMessageType,
                                      requestId,
                                      clock.getWallTime(),
                                      std::vector<uint8_t>({1, 2, 3}));
    std::vector<zmq::message_t> frames;
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    return client.send(frames, true) == Definitions::SocketStatusType::SENT;
}

bool receiveEnvelope(netcom::Socket::Socket &client,
                     netcom::RouterServer::RouterServer *routerServer,
                     netcom::Envelope::Envelope &envelope)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // serve and wait in short turns until the deadline of five seconds
    static constexpr size_t maximumTurnCount = 500;
    for (size_t turnCount = 0; turnCount < maximumTurnCount; ++turnCount) {
        if (routerServer != nullptr) {
            serveRequests(*routerServer);
        }
        if (!waitReadable(client, 10ms)) {
            continue;
        }

        // message must be one envelope
        std::vector<zmq::message_t> frames;
        if (client.receive(frames, true) != Definitions::SocketStatusType::RECEIVED
            || frames.size() != 1) {
            return false;
        }
        return Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(0).data()),
                                      frames.at(0).size(),
                                      envelope)
               == Definitions::MessageStatusType::DECODED;
    }

    // nothing arrived
    return false;
}

netcom::Definitions::MessageStatusType getErrorStatus(const netcom::Envelope::Envelope &envelope)
{
    using namespace netcom;

    // envelope must be an error response
    if (envelope.getMessageType()
        != Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE)) {
        return Definitions::MessageStatusType::UNKNOWN;
    }

    // expose the status of the refusal
    const ControlMessages::ErrorResponse errorResponse(envelope.getBody().data(),
                                                       envelope.getBody().size());
    return errorResponse.getRefusedMessageStatusType();
}

void serveRequests(netcom::RouterServer::RouterServer &routerServer)
{
    using namespace netcom;

    // hand every waiting message to the server
    std::vector<zmq::message_t> frames;
    while (routerServer.getSocket().receive(frames, true)
           == Definitions::SocketStatusType::RECEIVED) {
        [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
            = routerServer.onReceivedMessage(frames);
    }
}

std::string getCountsText(const std::vector<uint64_t> &counts)
{
    // join the counts
    std::string text = "[";
    for (size_t index = 0; index < counts.size(); ++index) {
        text += (index == 0 ? "" : ", ") + std::to_string(counts.at(index));
    }
    return text + "]";
}

bool runPeerLimits(netcom::Context::Context &context)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the server binds an in-process endpoint
    MockManualClock clock;
    MockLaterHandler handler(clock);
    RouterServer::RouterServer routerServer(context, clock, handler, "router");
    const std::string endpoint = Endpoint::getInprocEndpoint("example31.router");
    if (routerServer.open(endpoint) != Definitions::SocketStatusType::BOUND) {
        return false;
    }
    Utils::printLine("  server listens on " + routerServer.getEndpoint());

    // a DEALER sends a burst of one more request than its bucket holds, the clock stands still
    Socket::Socket burstClient(context, Definitions::SocketType::DEALER, "burst");
    if (burstClient.open() != Definitions::SocketStatusType::OPENED
        || burstClient.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }
    const size_t burstCount = Settings::MAXIMUM_PEER_BURST_COUNT + 1;
    for (size_t count = 0; count < burstCount; ++count) {
        if (!sendRequest(burstClient, clock, 1 + count)) {
            return false;
        }
    }
    size_t answeredCount = 0;
    size_t refusedCount = 0;
    for (size_t count = 0; count < burstCount; ++count) {
        Envelope::Envelope response;
        if (!receiveEnvelope(burstClient, &routerServer, response)) {
            return false;
        }
        if (getErrorStatus(response) == Definitions::MessageStatusType::BUSY) {
            ++refusedCount;
        } else {
            ++answeredCount;
        }
    }
    Utils::printLine("  rate limit: a burst of " + std::to_string(burstCount) + " requests, "
                     + std::to_string(answeredCount) + " answered, " + std::to_string(refusedCount)
                     + " refused with BUSY");

    // one refill period of the settings gives the peer one more request
    clock.advanceTime(Settings::PEER_REFILL_PERIOD_MSEC);
    Envelope::Envelope response;
    if (!sendRequest(burstClient, clock, 1000)
        || !receiveEnvelope(burstClient, &routerServer, response)
        || getErrorStatus(response) != Definitions::MessageStatusType::UNKNOWN) {
        return false;
    }
    Utils::printLine("  after " + std::to_string(Settings::PEER_REFILL_PERIOD_MSEC.count())
                     + " ms the peer got one request back, the server counts "
                     + std::to_string(routerServer.getRequestCount()) + " handled and "
                     + std::to_string(routerServer.getRejectedCount()) + " refused");

    // a second peer has its own bucket and its own pending cap, the handler keeps its requests
    handler.setAnswerLater(true);
    Socket::Socket waitingClient(context, Definitions::SocketType::DEALER, "waiting");
    if (waitingClient.open() != Definitions::SocketStatusType::OPENED
        || waitingClient.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }
    for (size_t count = 0; count < Settings::MaximumPendingRequests + 1; ++count) {
        if (!sendRequest(waitingClient, clock, 1 + count)) {
            return false;
        }
    }
    if (!receiveEnvelope(waitingClient, &routerServer, response)
        || getErrorStatus(response) != Definitions::MessageStatusType::BUSY) {
        return false;
    }
    Utils::printLine("  pending cap: " + std::to_string(handler.getWaitingRequests().size())
                     + " requests wait for an answer, request "
                     + std::to_string(response.getRequestId()) + " was refused with BUSY");

    // the handler answers later through the server, which frees the places of the peer
    const std::vector<ServerHandler::PeerRequest> &waitingRequests = handler.getWaitingRequests();
    const bool allSent = std::all_of(waitingRequests.cbegin(),
                                     waitingRequests.cend(),
                                     [&routerServer,
                                      &handler](const ServerHandler::PeerRequest &peerRequest) {
                                         return routerServer.sendResponse(peerRequest.routingId,
                                                                          handler.getEchoBytes(
                                                                              peerRequest))
                                                == Definitions::SocketStatusType::SENT;
                                     });
    if (!allSent) {
        return false;
    }
    const size_t laterCount = waitingRequests.size();
    for (size_t count = 0; count < laterCount; ++count) {
        if (!receiveEnvelope(waitingClient, &routerServer, response)) {
            return false;
        }
    }
    Utils::printLine("  answered later through sendResponse: " + std::to_string(laterCount)
                     + " responses");

    // a response to a routing id that no peer has is counted, never lost in silence
    const std::vector<uint8_t> goneRoutingId = {0, 0, 0, 0, 99};
    if (routerServer.sendResponse(goneRoutingId, std::vector<uint8_t>({0xC0}))
        != Definitions::SocketStatusType::UNROUTABLE) {
        return false;
    }
    Utils::printLine("  router mandatory: the response to an unknown peer is counted, unroutable "
                     + std::to_string(routerServer.getUnroutableCount()));

    // a request that is no envelope gets an error response with the status of the reader
    Socket::Socket garbageClient(context, Definitions::SocketType::DEALER, "garbage");
    if (garbageClient.open() != Definitions::SocketStatusType::OPENED
        || garbageClient.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }
    const std::vector<uint8_t> garbage = {0xC1};
    std::vector<zmq::message_t> garbageFrames;
    garbageFrames.emplace_back(garbage.data(), garbage.size());
    if (garbageClient.send(garbageFrames, true) != Definitions::SocketStatusType::SENT
        || !receiveEnvelope(garbageClient, &routerServer, response)) {
        return false;
    }
    const Definitions::MessageStatusType refusedStatusType = getErrorStatus(response);
    Utils::printLine("  malformed request: the peer got an error response with "
                     + std::string(Definitions::getMessageStatusTypeText(refusedStatusType)));

    // the socket counts the traffic, the unroutable response never left
    Utils::printLine("  traffic: the server socket received "
                     + std::to_string(routerServer.getSocket().getIncomingMessageCounter())
                     + " messages and sent "
                     + std::to_string(routerServer.getSocket().getOutgoingMessageCounter()));

    // the peers go when they are silent for the deactivation period
    clock.advanceTime(Settings::PEER_DEACTIVATION_PERIOD_MSEC);
    routerServer.maintain(clock.getTime());
    Utils::printLine("  after " + std::to_string(Settings::PEER_DEACTIVATION_PERIOD_MSEC.count())
                     + " ms of silence the server knows "
                     + std::to_string(routerServer.getPeerCount()) + " peers");

    // every limit worked
    return answeredCount == Settings::MAXIMUM_PEER_BURST_COUNT && refusedCount == 1
           && routerServer.getUnroutableCount() == 1
           && refusedStatusType == Definitions::MessageStatusType::MALFORMED_PAYLOAD
           && routerServer.getPeerCount() == 0;
}

bool runStrategies(netcom::Context::Context &context)
{
    using namespace netcom;

    // every strategy of the selector
    static constexpr size_t workerCount = 4;
    static constexpr size_t sequentialCount = 20;
    const std::vector<WorkerSelector::SelectionStrategyType> strategies
        = {WorkerSelector::SelectionStrategyType::ROUND_ROBIN,
           WorkerSelector::SelectionStrategyType::LEAST_RECENTLY_USED,
           WorkerSelector::SelectionStrategyType::LEAST_LOADED,
           WorkerSelector::SelectionStrategyType::POWER_OF_TWO_CHOICES,
           WorkerSelector::SelectionStrategyType::STICKY_KEY};
    for (size_t index = 0; index < strategies.size(); ++index) {
        // pool of four workers with the barrier handler
        const MockManualClock clock;
        MockBarrierHandler handler(clock, workerCount);
        const std::string poolName = "example31.pool" + std::to_string(index);
        const std::string endpoint = Endpoint::getInprocEndpoint(poolName + ".frontend");
        WorkerPool::WorkerPool workerPool(context,
                                          clock,
                                          poolName,
                                          handler,
                                          endpoint,
                                          workerCount,
                                          strategies.at(index),
                                          3);
        if (!workerPool.start()) {
            return false;
        }
        Socket::Socket client(context, Definitions::SocketType::DEALER, "client");
        if (client.open() != Definitions::SocketStatusType::OPENED
            || client.connect(workerPool.getFrontendEndpoint())
                   != Definitions::SocketStatusType::CONNECTED) {
            return false;
        }

        // four requests at once reach four workers, each worker takes one at a time
        for (size_t count = 0; count < workerCount; ++count) {
            if (!sendRequest(client, clock, 1 + count)) {
                return false;
            }
        }
        Envelope::Envelope response;
        for (size_t count = 0; count < workerCount; ++count) {
            if (!receiveEnvelope(client, nullptr, response)) {
                return false;
            }
        }

        // twenty more requests one after the other
        for (size_t count = 0; count < sequentialCount; ++count) {
            if (!sendRequest(client, clock, 1 + workerCount + count)
                || !receiveEnvelope(client, nullptr, response)) {
                return false;
            }
        }

        // the counts of the answers show how the strategy chose
        const std::vector<uint64_t> answeredCounts = workerPool.getAnsweredCounts();
        Utils::printLine(
            "  " + std::string(WorkerSelector::fromSelectionStrategyType(strategies.at(index)))
            + ": answered " + getCountsText(answeredCounts) + " by "
            + std::to_string(handler.getThreadCount()) + " threads");
        uint64_t answeredSum = 0;
        for (size_t workerIndex = 0; workerIndex < answeredCounts.size(); ++workerIndex) {
            answeredSum += answeredCounts.at(workerIndex);
        }
        if (answeredSum != workerCount + sequentialCount
            || handler.getThreadCount() != workerCount) {
            return false;
        }
    }

    // every strategy answered every request
    return true;
}

bool runServer(netcom::Context::Context &context,
               const std::string &endpoint,
               const uint32_t workerCount,
               const uint32_t requestCount,
               const netcom::WorkerSelector::SelectionStrategyType selectionStrategyType)
{
    using namespace netcom;
    using namespace std::chrono_literals;

    // the pool answers with the echo, the barrier of one party never waits
    const HostClock::HostClock clock;
    MockBarrierHandler handler(clock, 1);
    WorkerPool::WorkerPool workerPool(context,
                                      clock,
                                      "example31.server",
                                      handler,
                                      endpoint,
                                      workerCount,
                                      selectionStrategyType,
                                      3);
    if (!workerPool.start()) {
        return false;
    }
    Utils::printLine(
        "listening on " + workerPool.getFrontendEndpoint() + " with " + std::to_string(workerCount)
        + " workers, strategy "
        + std::string(WorkerSelector::fromSelectionStrategyType(selectionStrategyType)));

    // wait on a poller without sockets, it waits for its timeout
    Poller::Poller poller;
    uint64_t answeredSum = 0;
    while (Utils::getRunning() && (requestCount == 0 || answeredSum < requestCount)) {
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(100ms);
        const std::vector<uint64_t> answeredCounts = workerPool.getAnsweredCounts();
        answeredSum = 0;
        for (size_t workerIndex = 0; workerIndex < answeredCounts.size(); ++workerIndex) {
            answeredSum += answeredCounts.at(workerIndex);
        }
    }

    // print the share of every worker
    Utils::printLine("answered " + std::to_string(answeredSum) + " requests, per worker "
                     + getCountsText(workerPool.getAnsweredCounts()));
    workerPool.stop();
    return true;
}
