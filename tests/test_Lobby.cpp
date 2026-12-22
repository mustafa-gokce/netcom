#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <unistd.h>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/Lobby.h"
#include "../apps/arena/include/RoomServer.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/KeyStore.h"
#include "../security/include/TokenAuthority.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"

using namespace netcom;
using namespace std::chrono_literals;

namespace {

/*
 * Clock that the test moves while the lobby thread reads it, so both times are atomic.
 */
class SteppedClock final : public Clock::Clock
{
public:
    /*
     * Clock of the lobby tests, the steady time and the wall time move together.
     */
    explicit SteppedClock(const std::chrono::milliseconds time,
                          const std::chrono::milliseconds wallTime)
        : Clock::Clock()
        , time(time.count())
        , wallTime(wallTime.count())
    {}
    ~SteppedClock() final = default;

    // delete copy constructor and copy assignment operator
    SteppedClock(const SteppedClock &) = delete;
    SteppedClock &operator=(const SteppedClock &) = delete;

    // delete move constructor and move assignment operator
    SteppedClock(SteppedClock &&) = delete;
    SteppedClock &operator=(SteppedClock &&) = delete;

public:
    /*
     * Get the steady time.
     */
    [[nodiscard]] std::chrono::milliseconds getTime() const final
    {
        // expose the steady time
        return std::chrono::milliseconds(this->time.load());
    }

    /*
     * Get the wall time.
     */
    [[nodiscard]] std::chrono::milliseconds getWallTime() const final
    {
        // expose the wall time
        return std::chrono::milliseconds(this->wallTime.load());
    }

    /*
     * Move both times forward.
     */
    void advanceTime(const std::chrono::milliseconds step)
    {
        // move both times
        this->time += step.count();
        this->wallTime += step.count();
    }

private:
    std::atomic<int64_t> time;     // steady time in milliseconds
    std::atomic<int64_t> wallTime; // wall time in milliseconds
};

/*
 * Peer of the lobby, a DEALER of the test thread.
 */
class TestPeer final
{
public:
    /*
     * Player or node of a test that talks to the ROUTER of the lobby.
     */
    explicit TestPeer(
        Context::Context &context,
        const Clock::Clock &clock,
        const std::string &name,
        const std::string &endpoint,
        const SocketOptions::SocketOptions &socketOptions = SocketOptions::SocketOptions())
        : clock(clock)
        , socket(context, Definitions::SocketType::DEALER, name)
        , nextRequestId(1)
    {
        // open and connect
        REQUIRE(this->socket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->socket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    }
    ~TestPeer() = default;

    // delete copy constructor and copy assignment operator
    TestPeer(const TestPeer &) = delete;
    TestPeer &operator=(const TestPeer &) = delete;

    // delete move constructor and move assignment operator
    TestPeer(TestPeer &&) = delete;
    TestPeer &operator=(TestPeer &&) = delete;

public:
    /*
     * Send a message of a type with a body and get its request id.
     */
    uint64_t send(const uint16_t messageType, const std::vector<uint8_t> &body)
    {
        // build the envelope
        const uint64_t requestId = this->nextRequestId;
        ++this->nextRequestId;
        const Envelope::Envelope envelope(messageType, requestId, this->clock.getWallTime(), body);
        std::vector<zmq::message_t> frames;
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(this->socket.send(frames, true) == Definitions::SocketStatusType::SENT);
        return requestId;
    }

    /*
     * Send raw frames.
     */
    void sendFrames(const std::vector<std::vector<uint8_t>> &frameBytes)
    {
        // build the frames
        std::vector<zmq::message_t> frames;
        std::for_each(frameBytes.cbegin(),
                      frameBytes.cend(),
                      [&frames](const std::vector<uint8_t> &bytes) {
                          frames.emplace_back(bytes.data(), bytes.size());
                      });
        REQUIRE(this->socket.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Send a match request and get its request id.
     */
    uint64_t sendMatchRequest(const std::string &name,
                              const uint8_t version = ArenaDefinitions::ARENA_PROTOCOL_VERSION,
                              const uint32_t previousRoomId = 0)
    {
        // send the request
        const ArenaMessages::MatchRequest matchRequest(version, name, previousRoomId);
        REQUIRE(matchRequest.getValid());
        return this->send(ArenaDefinitions::fromArenaMessageType(
                              ArenaDefinitions::ArenaMessageType::MATCH_REQUEST),
                          matchRequest.getBytes());
    }

    /*
     * Send a node report.
     */
    void sendNodeReport(const ArenaMessages::NodeStatus &nodeStatus)
    {
        // send the report
        const ArenaMessages::NodeReport nodeReport(nodeStatus);
        REQUIRE(nodeReport.getValid());
        [[maybe_unused]] const uint64_t requestId
            = this->send(ArenaDefinitions::fromArenaMessageType(
                             ArenaDefinitions::ArenaMessageType::NODE_REPORT),
                         nodeReport.getBytes());
    }

    /*
     * Receive the next envelope within the wait timeout of the tests.
     */
    [[nodiscard]] bool receive(Envelope::Envelope &envelope)
    {
        // wait for a message with one frame
        std::vector<zmq::message_t> frames;
        const bool received = TestSupport::waitFor([this, &frames]() {
            return this->socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        });
        if (!received || frames.size() != 1) {
            return false;
        }
        return Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(0).data()),
                                      frames.at(0).size(),
                                      envelope)
               == Definitions::MessageStatusType::DECODED;
    }

    /*
     * Get whether a message waits, without waiting for one.
     */
    [[nodiscard]] bool getMessageWaiting()
    {
        // receive one message
        std::vector<zmq::message_t> frames;
        return this->socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }

    /*
     * Send a match request and receive its answer.
     */
    [[nodiscard]] bool match(const std::string &name,
                             ArenaMessages::MatchResult &matchResult,
                             const uint8_t version = ArenaDefinitions::ARENA_PROTOCOL_VERSION,
                             const uint32_t previousRoomId = 0)
    {
        // send and wait for the response of the request
        const uint64_t requestId = this->sendMatchRequest(name, version, previousRoomId);
        Envelope::Envelope envelope;
        do {
            // answers of older requests are skipped
            if (!this->receive(envelope)) {
                return false;
            }
        } while (envelope.getRequestId() != requestId);
        if (envelope.getMessageType()
            != ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::MATCH_RESPONSE)) {
            return false;
        }
        const ArenaMessages::MatchResponse matchResponse(envelope.getBody().data(),
                                                         envelope.getBody().size());
        if (!matchResponse.getValid()) {
            return false;
        }
        matchResult = matchResponse.getMatchResult();
        return true;
    }

private:
    const Clock::Clock &clock; // reference for clock
    Socket::Socket socket;     // DEALER of the peer
    uint64_t nextRequestId;    // request id of the next message
};

} // namespace

class TestLobby
{
public:
    /*
     * Lobby test fixture.
     */
    TestLobby()
        : clock(4000ms, 1700000000000ms)
        , context(nullptr)
        , ticketKey(ArenaSettings::TICKET_KEY_SIZE, 0x5A)
        , lobbyConfiguration()
        , lobby(nullptr)
        , savedErrorHandle(-1)
        , logFile(nullptr)
        , logPath()
        , logVisible(false)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // the lobby binds the wildcard port of the loopback address
        this->lobbyConfiguration.endpoint = TestSupport::getWildcardEndpoint();
        this->lobbyConfiguration.ticketKey = this->ticketKey;
        this->lobbyConfiguration.roomPlayerCount = 3;
    }
    ~TestLobby()
    {
        // stop the lobby before its context and give the error stream back
        this->lobby.reset(nullptr);
        if (this->logFile != nullptr) {
            [[maybe_unused]] const std::string lines = this->stopCapture();
        }
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestLobby(const TestLobby &other) = delete;
    TestLobby &operator=(const TestLobby &other) = delete;
    TestLobby(TestLobby &&other) noexcept = delete;
    TestLobby &operator=(TestLobby &&other) noexcept = delete;

    /*
     * Start a lobby with the configuration of the fixture, the log lines go to a buffer meanwhile.
     */
    void startLobby()
    {
        // keep the log lines of the lobby thread in a file
        this->startCapture();
        this->lobby.reset(
            new Lobby::Lobby(*this->context, this->clock, "lobby", this->lobbyConfiguration));
        REQUIRE(this->lobby->start());
        REQUIRE_FALSE(this->lobby->getEndpoint().empty());
    }

    /*
     * Stop the lobby and get its log lines.
     */
    [[nodiscard]] std::string stopLobby()
    {
        // the thread must end before the file is read
        this->lobby.reset(nullptr);
        return this->stopCapture();
    }

    /*
     * Send the standard error stream to a file, the log functions write there.
     */
    void startCapture()
    {
        // the file is named after the process-wide counter of the unique endpoints
        std::string name = TestSupport::getUniqueInprocEndpoint("lobby-log");
        this->logPath = name.substr(name.find("//") + 2) + ".txt";
        this->logFile = std::fopen(this->logPath.c_str(), "w+");
        REQUIRE_FALSE(this->logFile == nullptr);
        REQUIRE(std::fflush(stderr) == 0);
        this->savedErrorHandle = ::dup(STDERR_FILENO);
        REQUIRE(this->savedErrorHandle >= 0);
        REQUIRE(::dup2(::fileno(this->logFile), STDERR_FILENO) >= 0);

        // a probe line tells whether the log lines reach the file, a reporter of the runner may keep them in memory
        Utils::logDebug(getProbeLine(this->logPath));
    }

    /*
     * Give the standard error stream back and get what was written to it meanwhile.
     */
    [[nodiscard]] std::string stopCapture()
    {
        // restore the stream, then read the file from its start
        REQUIRE(std::fflush(stderr) == 0);
        REQUIRE(::dup2(this->savedErrorHandle, STDERR_FILENO) >= 0);
        REQUIRE(::close(this->savedErrorHandle) == 0);
        this->savedErrorHandle = -1;
        std::rewind(this->logFile);
        std::string lines;
        std::vector<char> chunk(4096);
        size_t readSize = std::fread(chunk.data(), 1, chunk.size(), this->logFile);
        while (readSize > 0) {
            lines.append(chunk.data(), readSize);
            readSize = std::fread(chunk.data(), 1, chunk.size(), this->logFile);
        }
        REQUIRE(std::fclose(this->logFile) == 0);
        this->logFile = nullptr;
        REQUIRE(std::remove(this->logPath.c_str()) == 0);

        // the log lines are visible when the probe line reached the file
        this->logVisible = lines.find(getProbeLine(this->logPath)) != std::string::npos;
        return lines;
    }

    /*
     * Get the probe line of a capture into a file.
     */
    [[nodiscard]] static std::string getProbeLine(const std::string &path)
    {
        // name the file of the capture
        return "Capture of the log lines into " + path;
    }

    /*
     * Get a node report with the endpoints of a node number and rooms of players.
     */
    [[nodiscard]] static ArenaMessages::NodeStatus getNodeStatus(
        const uint32_t nodeId,
        const uint32_t capacity,
        const std::vector<ArenaMessages::NodeRoom> &nodeRooms
        = std::vector<ArenaMessages::NodeRoom>())
    {
        // endpoints of the node
        ArenaMessages::NodeStatus nodeStatus;
        nodeStatus.nodeId = nodeId;
        nodeStatus.commandEndpoint = "tcp://127.0.0.1:" + std::to_string(5580 + nodeId);
        nodeStatus.snapshotEndpoint = "tcp://127.0.0.1:" + std::to_string(5590 + nodeId);
        nodeStatus.spectatorEndpoint = "tcp://127.0.0.1:" + std::to_string(5600 + nodeId);
        nodeStatus.capacity = capacity;
        nodeStatus.nodeRooms = nodeRooms;
        std::for_each(nodeRooms.cbegin(),
                      nodeRooms.cend(),
                      [&nodeStatus](const ArenaMessages::NodeRoom &nodeRoom) {
                          nodeStatus.playerCount += static_cast<uint32_t>(
                              nodeRoom.playerNames.size());
                      });
        return nodeStatus;
    }

    /*
     * Get a node token of a key for a node and its command endpoint.
     */
    [[nodiscard]] std::vector<uint8_t> getNodeToken(const std::vector<uint8_t> &key,
                                                    const uint32_t nodeId,
                                                    const std::string &commandEndpoint) const
    {
        // issue the token as a node does
        const TokenAuthority::TokenAuthority tokenAuthority(this->clock,
                                                            key,
                                                            ArenaSettings::TICKET_LIFETIME_MSEC);
        TokenAuthority::Token token;
        REQUIRE(tokenAuthority.issue(ArenaMessages::getNodeSubject(nodeId),
                                     ArenaDefinitions::NODE_TOKEN_AUDIENCE,
                                     std::vector<uint8_t>(commandEndpoint.cbegin(),
                                                          commandEndpoint.cend()),
                                     token)
                == TokenAuthority::TokenStatusType::VALID);
        return TokenAuthority::getTokenBytes(token);
    }

    /*
     * Send the report of a node with its own valid token.
     */
    void report(TestPeer &node, ArenaMessages::NodeStatus nodeStatus)
    {
        // sign the report with the ticket key
        nodeStatus.token = this->getNodeToken(this->ticketKey,
                                              nodeStatus.nodeId,
                                              nodeStatus.commandEndpoint);
        node.sendNodeReport(nodeStatus);
    }

    /*
     * Wait until the counters of the lobby satisfy a condition.
     */
    [[nodiscard]] bool waitForStatistics(
        const std::function<bool(const Lobby::LobbyStatistics &)> &condition) const
    {
        // the lobby publishes its counters after every message and every poll
        return TestSupport::waitFor(
            [this, &condition]() { return condition(this->lobby->getLobbyStatistics()); });
    }

    /*
     * Wait until the lobby counts nodes.
     */
    [[nodiscard]] bool waitForNodes(const uint64_t nodeCount) const
    {
        // wait for the count
        return this->waitForStatistics(
            [nodeCount](const Lobby::LobbyStatistics &lobbyStatistics) noexcept {
                return lobbyStatistics.nodeCount == nodeCount;
            });
    }

    /*
     * Move the clock in steps until the condition holds, the keep-alive runs before every step.
     */
    [[nodiscard]] bool stepUntil(const std::chrono::milliseconds step,
                                 const std::function<void()> &keepAlive,
                                 const std::function<bool()> &condition)
    {
        // the lobby needs real time to read the clock, so the steps are short
        const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                               + Settings::TEST_WAIT_TIMEOUT_MSEC;
        while (!condition()) {
            if (std::chrono::steady_clock::now() >= deadline) {
                return false;
            }
            keepAlive();
            this->clock.advanceTime(step);
            std::this_thread::sleep_for(5ms);
        }
        return true;
    }

    /*
     * Count the lines of the log that hold a text.
     */
    [[nodiscard]] static size_t getLineCount(const std::string &log, const std::string &text)
    {
        // count the lines
        size_t lineCount = 0;
        size_t position = log.find(text);
        while (position != std::string::npos) {
            ++lineCount;
            position = log.find(text, position + text.size());
        }
        return lineCount;
    }

    /*
     * Get the sum of the player counts of the re-placement lines of a log.
     */
    [[nodiscard]] static size_t getReplacedPlayerCount(const std::string &log)
    {
        // every line has the form re-placed N players of room R on node M (match state lost)
        size_t playerCount = 0;
        size_t position = log.find("re-placed ");
        while (position != std::string::npos) {
            playerCount += static_cast<size_t>(std::stoul(log.substr(position + 10)));
            position = log.find("re-placed ", position + 10);
        }
        return playerCount;
    }

protected:
    SteppedClock clock;                           // clock of the lobby
    std::unique_ptr<Context::Context> context;    // context of the sockets
    std::vector<uint8_t> ticketKey;               // key of the tickets and node tokens
    Lobby::LobbyConfiguration lobbyConfiguration; // configuration of the lobby
    std::unique_ptr<Lobby::Lobby> lobby;          // lobby under test
    int savedErrorHandle; // handle of the standard error stream before the capture
    std::FILE *logFile;   // file that gets the log lines while the lobby runs
    std::string logPath;  // path of the file of the log lines
    bool logVisible;      // whether the log lines of the last capture reached the file
};

TEST_CASE_METHOD(TestLobby,
                 "Lobby binds its endpoint and counts nothing before the first message",
                 "[Lobby][testStart]")
{
    // start the lobby
    startLobby();
    REQUIRE(lobby->getRunning());
    REQUIRE(lobby->getEndpoint().rfind("tcp://127.0.0.1:", 0) == static_cast<size_t>(0));
    REQUIRE(lobby->getSpectatorEndpoint().empty());
    REQUIRE(lobby->getServerKey().empty());

    // the counters are zero
    const Lobby::LobbyStatistics lobbyStatistics = lobby->getLobbyStatistics();
    REQUIRE(lobbyStatistics.nodeCount == static_cast<size_t>(0));
    REQUIRE(lobbyStatistics.roomCount == static_cast<size_t>(0));
    REQUIRE(lobbyStatistics.matchCount == static_cast<size_t>(0));
    REQUIRE(lobbyStatistics.refusedMatchCount == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestLobby,
                 "Lobby refuses a ticket key of the wrong size and an endpoint in use",
                 "[Lobby][testStartFailures]")
{
    // a key of 16 bytes is no ticket key
    lobbyConfiguration.ticketKey = std::vector<uint8_t>(16, 1);
    Lobby::Lobby wrongKeyLobby(*context, clock, "lobby wrong key", lobbyConfiguration);
    REQUIRE_FALSE(wrongKeyLobby.start());
    REQUIRE_FALSE(wrongKeyLobby.getRunning());

    // a second lobby on the endpoint of the first fails and the first goes on
    lobbyConfiguration.ticketKey = ticketKey;
    startLobby();
    Lobby::LobbyConfiguration otherConfiguration = lobbyConfiguration;
    otherConfiguration.endpoint = lobby->getEndpoint();
    Lobby::Lobby otherLobby(*context, clock, "lobby other", otherConfiguration);
    REQUIRE_FALSE(otherLobby.start());
    REQUIRE(lobby->getRunning());

    // a missing key directory fails as well
    Lobby::LobbyConfiguration keyConfiguration = lobbyConfiguration;
    keyConfiguration.endpoint = TestSupport::getWildcardEndpoint();
    keyConfiguration.keyDirectory = "no-such-directory-of-the-lobby-test";
    Lobby::Lobby keyLobby(*context, clock, "lobby keys", keyConfiguration);
    REQUIRE_FALSE(keyLobby.start());
}

TEST_CASE_METHOD(TestLobby,
                 "Lobby without a ticket key warns and accepts reports without a token",
                 "[Lobby][testOpenRooms]")
{
    // start without a ticket key
    lobbyConfiguration.ticketKey.clear();
    startLobby();
    TestPeer node(*context, clock, "node", lobby->getEndpoint());
    node.sendNodeReport(getNodeStatus(1, 4));
    REQUIRE(waitForNodes(1));

    // a match answers a room without a ticket
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    ArenaMessages::MatchResult matchResult;
    REQUIRE(player.match("ada", matchResult));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(matchResult.nodeId == static_cast<size_t>(1));
    REQUIRE(matchResult.ticket.empty());
    REQUIRE(matchResult.commandEndpoint == "tcp://127.0.0.1:5581");
    REQUIRE(lobby->getLobbyStatistics().ticketCount == static_cast<size_t>(0));
    REQUIRE(lobby->getLobbyStatistics().refusedReportCount == static_cast<size_t>(0));

    // the warning of the start is in the log
    const std::string log = stopLobby();
    if (!logVisible) {
        SKIP("A reporter of the test runner keeps the log lines in memory");
    }
    REQUIRE(getLineCount(log, "has no ticket key") == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestLobby,
                 "Match request goes to the least loaded of three nodes",
                 "[Lobby][testLeastLoaded]")
{
    // three nodes with room for four rooms each
    lobbyConfiguration.roomPlayerCount = 1;
    startLobby();
    std::vector<std::unique_ptr<TestPeer>> nodes;
    for (uint32_t nodeId = 1; nodeId <= 3; ++nodeId) {
        nodes.emplace_back(new TestPeer(*context, clock, "node", lobby->getEndpoint()));
        report(*nodes.back(), getNodeStatus(nodeId, 4));
    }
    REQUIRE(waitForNodes(3));

    // three players with a room each fill the three nodes evenly
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    std::set<uint32_t> nodeIds;
    std::set<uint32_t> roomIds;
    const std::vector<std::string> firstNames({"ada", "bob", "cyd"});
    std::for_each(firstNames.cbegin(),
                  firstNames.cend(),
                  [&player, &nodeIds, &roomIds](const std::string &name) {
                      ArenaMessages::MatchResult matchResult;
                      REQUIRE(player.match(name, matchResult));
                      REQUIRE(matchResult.arenaStatusType
                              == ArenaDefinitions::ArenaStatusType::ACCEPTED);
                      nodeIds.insert(matchResult.nodeId);
                      roomIds.insert(matchResult.roomId);
                  });
    REQUIRE(nodeIds == std::set<uint32_t>({1, 2, 3}));
    REQUIRE(roomIds.size() == static_cast<size_t>(3));

    // the next three go to the nodes again, one each
    std::set<uint32_t> secondNodeIds;
    const std::vector<std::string> secondNames({"dan", "eve", "fay"});
    std::for_each(secondNames.cbegin(),
                  secondNames.cend(),
                  [&player, &secondNodeIds](const std::string &name) {
                      ArenaMessages::MatchResult matchResult;
                      REQUIRE(player.match(name, matchResult));
                      secondNodeIds.insert(matchResult.nodeId);
                  });
    REQUIRE(secondNodeIds == std::set<uint32_t>({1, 2, 3}));
    REQUIRE(lobby->getLobbyStatistics().matchCount == static_cast<size_t>(6));
    REQUIRE(lobby->getLobbyStatistics().roomCount == static_cast<size_t>(6));

    // a fourth node without rooms takes the next two rooms, it stays the least loaded one
    nodes.emplace_back(new TestPeer(*context, clock, "node", lobby->getEndpoint()));
    report(*nodes.back(), getNodeStatus(4, 4));
    REQUIRE(waitForNodes(4));
    ArenaMessages::MatchResult seventh;
    REQUIRE(player.match("gus", seventh));
    REQUIRE(seventh.nodeId == static_cast<size_t>(4));
    ArenaMessages::MatchResult eighth;
    REQUIRE(player.match("hal", eighth));
    REQUIRE(eighth.nodeId == static_cast<size_t>(4));

    // with two rooms on every node the next room goes back to one of the first three
    ArenaMessages::MatchResult ninth;
    REQUIRE(player.match("ivy", ninth));
    REQUIRE(ninth.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE_FALSE(ninth.nodeId == static_cast<size_t>(4));
}

TEST_CASE_METHOD(
    TestLobby,
    "Match request fills the open rooms first and counts the tickets that the node did not report",
    "[Lobby][testOpenRoomsFirst]")
{
    // one node, three players to a room
    startLobby();
    TestPeer node(*context, clock, "node", lobby->getEndpoint());
    report(node, getNodeStatus(1, 8));
    REQUIRE(waitForNodes(1));

    // three players share the first room before the node reports anybody
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    std::vector<ArenaMessages::MatchResult> results;
    const std::vector<std::string> names({"ada", "bob", "cyd", "dan"});
    std::for_each(names.cbegin(), names.cend(), [&player, &results](const std::string &name) {
        ArenaMessages::MatchResult matchResult;
        REQUIRE(player.match(name, matchResult));
        REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
        results.push_back(matchResult);
    });
    REQUIRE(results.at(0).roomId == results.at(1).roomId);
    REQUIRE(results.at(0).roomId == results.at(2).roomId);
    REQUIRE_FALSE(results.at(3).roomId == results.at(0).roomId);

    // the node reports the first two players, the third ticket still counts as a seat
    ArenaMessages::NodeRoom nodeRoom;
    nodeRoom.roomId = results.at(0).roomId;
    nodeRoom.playerNames = {"ada", "bob"};
    report(node, getNodeStatus(1, 6, {nodeRoom}));
    REQUIRE(waitForStatistics([](const Lobby::LobbyStatistics &lobbyStatistics) noexcept {
        return lobbyStatistics.playerCount == 2;
    }));
    ArenaMessages::MatchResult fifth;
    REQUIRE(player.match("eve", fifth));
    REQUIRE(fifth.roomId == results.at(3).roomId);

    // a player that asks again gets the same room and does not take a second seat
    ArenaMessages::MatchResult again;
    REQUIRE(player.match("eve", again));
    REQUIRE(again.roomId == fifth.roomId);
    ArenaMessages::MatchResult sixth;
    REQUIRE(player.match("fay", sixth));
    REQUIRE(sixth.roomId == results.at(3).roomId);
    ArenaMessages::MatchResult seventh;
    REQUIRE(player.match("gus", seventh));
    REQUIRE_FALSE(seventh.roomId == results.at(3).roomId);
    REQUIRE(lobby->getLobbyStatistics().roomCount == static_cast<size_t>(3));
}

TEST_CASE_METHOD(TestLobby,
                 "Match request without a node or without capacity gets NO_NODE",
                 "[Lobby][testNoNode]")
{
    // without a node
    startLobby();
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    ArenaMessages::MatchResult matchResult;
    REQUIRE(player.match("ada", matchResult));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::NO_NODE);
    REQUIRE(matchResult.ticket.empty());

    // a node that can open no room is as good as none
    TestPeer node(*context, clock, "node", lobby->getEndpoint());
    report(node, getNodeStatus(1, 0));
    REQUIRE(waitForNodes(1));
    REQUIRE(player.match("ada", matchResult));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::NO_NODE);

    // capacity for one room of three players: the report travels on its own connection, so ada asks until it is in
    report(node, getNodeStatus(1, 1));
    ArenaMessages::MatchResult first;
    REQUIRE(TestSupport::waitFor([&player, &first]() {
        return player.match("ada", first)
               && first.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED;
    }));

    // the room takes two more players, the fourth one needs a second room that no node has
    ArenaMessages::MatchResult second;
    REQUIRE(player.match("bob", second));
    REQUIRE(second.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(second.roomId == first.roomId);
    ArenaMessages::MatchResult third;
    REQUIRE(player.match("cyd", third));
    REQUIRE(third.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(third.roomId == first.roomId);
    ArenaMessages::MatchResult fourth;
    REQUIRE(player.match("dan", fourth));
    REQUIRE(fourth.arenaStatusType == ArenaDefinitions::ArenaStatusType::NO_NODE);
    REQUIRE(fourth.ticket.empty());

    // every refusal was a NO_NODE, at least the two before the capacity and the one of dan
    const Lobby::LobbyStatistics lobbyStatistics = lobby->getLobbyStatistics();
    REQUIRE(lobbyStatistics.matchCount == static_cast<size_t>(3));
    REQUIRE(lobbyStatistics.roomCount == static_cast<size_t>(1));
    REQUIRE(lobbyStatistics.noNodeCount >= static_cast<size_t>(3));
    REQUIRE(lobbyStatistics.refusedMatchCount == lobbyStatistics.noNodeCount);
}

TEST_CASE_METHOD(TestLobby,
                 "Credit of a node never drifts over many rooms that open and close",
                 "[Lobby][testCreditDrift]")
{
    // a node with room for two rooms, one player to a room
    lobbyConfiguration.roomPlayerCount = 1;
    startLobby();
    TestPeer node(*context, clock, "node", lobby->getEndpoint());
    report(node, getNodeStatus(1, 2));
    REQUIRE(waitForNodes(1));
    TestPeer player(*context, clock, "player", lobby->getEndpoint());

    // five rounds: two rooms open, the third match finds no credit, the node reports and closes them
    for (uint32_t round = 0; round < 5; ++round) {
        const std::string suffix = std::to_string(round);
        ArenaMessages::MatchResult first;
        ArenaMessages::MatchResult second;
        ArenaMessages::MatchResult third;
        REQUIRE(player.match("ada" + suffix, first));
        REQUIRE(player.match("bob" + suffix, second));
        REQUIRE(player.match("cyd" + suffix, third));
        REQUIRE(first.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
        REQUIRE(second.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
        REQUIRE(third.arenaStatusType == ArenaDefinitions::ArenaStatusType::NO_NODE);

        // the node opens both rooms, reports them with the capacity zero and a repeated report adds nothing
        ArenaMessages::NodeRoom firstRoom;
        firstRoom.roomId = first.roomId;
        firstRoom.playerNames = {"ada" + suffix};
        ArenaMessages::NodeRoom secondRoom;
        secondRoom.roomId = second.roomId;
        secondRoom.playerNames = {"bob" + suffix};
        const uint64_t reportedBefore = lobby->getLobbyStatistics().playerCount;
        for (uint32_t repeat = 0; repeat < 3; ++repeat) {
            report(node, getNodeStatus(1, 0, {firstRoom, secondRoom}));
        }
        REQUIRE(TestSupport::waitFor([this, reportedBefore]() {
            return lobby->getLobbyStatistics().playerCount == 2 && reportedBefore != 2;
        }));
        REQUIRE(player.match("dan" + suffix, third));
        REQUIRE(third.arenaStatusType == ArenaDefinitions::ArenaStatusType::NO_NODE);

        // the node closes both rooms and reports its capacity again
        report(node, getNodeStatus(1, 2));
        REQUIRE(
            TestSupport::waitFor([this]() { return lobby->getLobbyStatistics().roomCount == 0; }));
    }
    REQUIRE(lobby->getLobbyStatistics().matchCount == static_cast<size_t>(10));
}

TEST_CASE_METHOD(TestLobby,
                 "Match request of another arena version gets UNSUPPORTED_VERSION",
                 "[Lobby][testUnsupportedVersion]")
{
    // a node and a player of version 2 and one of version 0
    startLobby();
    TestPeer node(*context, clock, "node", lobby->getEndpoint());
    report(node, getNodeStatus(1, 4));
    REQUIRE(waitForNodes(1));
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    ArenaMessages::MatchResult matchResult;
    REQUIRE(player.match("ada", matchResult, ArenaDefinitions::ARENA_PROTOCOL_VERSION + 1));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::UNSUPPORTED_VERSION);
    REQUIRE(player.match("ada", matchResult, 0));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::UNSUPPORTED_VERSION);
    REQUIRE(lobby->getLobbyStatistics().refusedMatchCount == static_cast<size_t>(2));
    REQUIRE(lobby->getLobbyStatistics().roomCount == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestLobby,
                 "Match request with an invalid name gets NAME_INVALID",
                 "[Lobby][testInvalidName]")
{
    // names that the arena does not allow
    startLobby();
    TestPeer node(*context, clock, "node", lobby->getEndpoint());
    report(node, getNodeStatus(1, 4));
    REQUIRE(waitForNodes(1));
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    const std::vector<std::string> names(
        {"", "has space", "this-name-is-longer-than-sixteen", "a/b"});
    std::for_each(names.cbegin(), names.cend(), [&player](const std::string &name) {
        const uint64_t requestId = player.sendMatchRequest(name);
        Envelope::Envelope envelope;
        REQUIRE(player.receive(envelope));
        REQUIRE(envelope.getRequestId() == requestId);

        // a request that does not even decode is an error response, a name is a match response
        if (envelope.getMessageType()
            == ArenaDefinitions::fromArenaMessageType(
                ArenaDefinitions::ArenaMessageType::MATCH_RESPONSE)) {
            const ArenaMessages::MatchResponse matchResponse(envelope.getBody().data(),
                                                             envelope.getBody().size());
            REQUIRE(matchResponse.getMatchResult().arenaStatusType
                    == ArenaDefinitions::ArenaStatusType::NAME_INVALID);
        } else {
            REQUIRE(envelope.getMessageType()
                    == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE));
        }
    });
    REQUIRE(lobby->getLobbyStatistics().matchCount == static_cast<size_t>(0));
    REQUIRE(lobby->getLobbyStatistics().roomCount == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestLobby,
                 "Lobby answers an unknown type, garbage and a wrong frame count",
                 "[Lobby][testUnknownAndMalformed]")
{
    // an unknown type gets an ERROR_RESPONSE with the request id
    startLobby();
    TestPeer peer(*context, clock, "peer", lobby->getEndpoint());
    const uint64_t requestId = peer.send(0x0499, {1, 2, 3});
    Envelope::Envelope envelope;
    REQUIRE(peer.receive(envelope));
    REQUIRE(envelope.getMessageType()
            == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE));
    REQUIRE(envelope.getRequestId() == requestId);
    const ControlMessages::ErrorResponse errorResponse(envelope.getBody().data(),
                                                       envelope.getBody().size());
    REQUIRE(errorResponse.getRefusedMessageStatusType()
            == Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
    REQUIRE(TestSupport::waitFor(
        [this]() { return lobby->getLobbyStatistics().unsupportedCount == 1; }));

    // bytes that are no envelope get an ERROR_RESPONSE as well
    peer.sendFrames({{0xC1, 0xC1, 0xC1}});
    REQUIRE(peer.receive(envelope));
    REQUIRE(envelope.getMessageType()
            == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE));

    // a match request with a broken body is malformed
    const uint64_t brokenId = peer.send(ArenaDefinitions::fromArenaMessageType(
                                            ArenaDefinitions::ArenaMessageType::MATCH_REQUEST),
                                        {0x91, 0x01});
    REQUIRE(peer.receive(envelope));
    REQUIRE(envelope.getRequestId() == brokenId);
    REQUIRE(envelope.getMessageType()
            == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE));

    // a message of three frames is counted and dropped, the peer is still served
    peer.sendFrames({{}, {1}, {2}});
    ArenaMessages::MatchResult matchResult;
    REQUIRE(peer.match("ada", matchResult));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::NO_NODE);
    REQUIRE(lobby->getLobbyStatistics().malformedCount >= static_cast<size_t>(3));
}

TEST_CASE_METHOD(TestLobby,
                 "Ticket of the lobby holds for its name, its node and its room only",
                 "[Lobby][testTicket]")
{
    // a node and a match
    startLobby();
    TestPeer node(*context, clock, "node", lobby->getEndpoint());
    report(node, getNodeStatus(1, 4));
    REQUIRE(waitForNodes(1));
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    ArenaMessages::MatchResult matchResult;
    REQUIRE(player.match("ada", matchResult));
    REQUIRE_FALSE(matchResult.ticket.empty());
    REQUIRE(lobby->getLobbyStatistics().ticketCount == static_cast<size_t>(1));

    // the ticket verifies for the audience of its node and room and the bytes of its name
    const TokenAuthority::TokenAuthority tokenAuthority(clock,
                                                        ticketKey,
                                                        ArenaSettings::TICKET_LIFETIME_MSEC);
    TokenAuthority::Token token;
    REQUIRE(TokenAuthority::readToken(matchResult.ticket.data(), matchResult.ticket.size(), token));
    REQUIRE(token.subject == "ada");
    const std::string audience = ArenaMessages::getTicketAudience(matchResult.nodeId,
                                                                  matchResult.roomId);
    const std::vector<uint8_t> nameBytes({'a', 'd', 'a'});
    REQUIRE(tokenAuthority.verify(token, audience, nameBytes)
            == TokenAuthority::TokenStatusType::VALID);

    // another room, another node and another name are refused
    REQUIRE(tokenAuthority.verify(token,
                                  ArenaMessages::getTicketAudience(matchResult.nodeId,
                                                                   matchResult.roomId + 1),
                                  nameBytes)
            == TokenAuthority::TokenStatusType::WRONG_AUDIENCE);
    REQUIRE(tokenAuthority.verify(token,
                                  ArenaMessages::getTicketAudience(matchResult.nodeId + 1,
                                                                   matchResult.roomId),
                                  nameBytes)
            == TokenAuthority::TokenStatusType::WRONG_AUDIENCE);
    REQUIRE(tokenAuthority.verify(token, audience, std::vector<uint8_t>({'b', 'o', 'b'}))
            == TokenAuthority::TokenStatusType::WRONG_AUTHENTICATOR);

    // the ticket expires after its lifetime
    clock.advanceTime(ArenaSettings::TICKET_LIFETIME_MSEC + 1ms);
    REQUIRE(tokenAuthority.verify(token, audience, nameBytes)
            == TokenAuthority::TokenStatusType::EXPIRED);

    // a second ticket of the same name has another nonce
    ArenaMessages::MatchResult second;
    REQUIRE(player.match("ada", second));
    TokenAuthority::Token secondToken;
    REQUIRE(TokenAuthority::readToken(second.ticket.data(), second.ticket.size(), secondToken));
    REQUIRE_FALSE(TestSupport::getHexText(secondToken.nonce)
                  == TestSupport::getHexText(token.nonce));
}

TEST_CASE_METHOD(
    TestLobby,
    "Ticket of the lobby is accepted by a real node and refused by another node or room",
    "[Lobby][testTicketRoomServer]")
{
    // the lobby with a key and two room nodes that report to it
    startLobby();
    RoomSimulation::RoomNodeConfiguration firstConfiguration;
    firstConfiguration.nodeId = 1;
    firstConfiguration.commandEndpoint = TestSupport::getWildcardEndpoint();
    firstConfiguration.snapshotEndpoint = TestSupport::getWildcardEndpoint();
    firstConfiguration.spectatorEndpoint = TestSupport::getWildcardEndpoint();
    firstConfiguration.advertisedAddress = "127.0.0.1";
    firstConfiguration.lobbyEndpoint = lobby->getEndpoint();
    firstConfiguration.ticketKey = ticketKey;
    firstConfiguration.roomCapacity = 3;
    RoomSimulation::RoomNodeConfiguration secondConfiguration = firstConfiguration;
    secondConfiguration.nodeId = 2;
    secondConfiguration.commandEndpoint = TestSupport::getWildcardEndpoint();
    secondConfiguration.snapshotEndpoint = TestSupport::getWildcardEndpoint();
    secondConfiguration.spectatorEndpoint = TestSupport::getWildcardEndpoint();
    RoomServer::RoomServer firstNode(*context, clock, "node one", firstConfiguration);
    RoomServer::RoomServer secondNode(*context, clock, "node two", secondConfiguration);
    REQUIRE(firstNode.start());
    REQUIRE(secondNode.start());

    // both nodes report, the lobby needs a clock step for the report period of the nodes
    REQUIRE(stepUntil(
        ArenaSettings::NODE_REPORT_PERIOD_MSEC,
        []() noexcept {},
        [this]() { return lobby->getLobbyStatistics().nodeCount == 2; }));

    // a player asks for a room and joins the node of the answer with its ticket
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    ArenaMessages::MatchResult matchResult;
    REQUIRE(player.match("ada", matchResult));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    const std::string sameNode = matchResult.nodeId == 1 ? firstNode.getCommandEndpoint()
                                                         : secondNode.getCommandEndpoint();
    const std::string otherNode = matchResult.nodeId == 1 ? secondNode.getCommandEndpoint()
                                                          : firstNode.getCommandEndpoint();
    REQUIRE(sameNode == matchResult.commandEndpoint);

    // join with a session id
    const auto join = [this](const std::string &endpoint,
                             const uint32_t roomId,
                             const std::string &name,
                             const std::vector<uint8_t> &ticket,
                             const uint8_t sessionByte) {
        SocketOptions::SocketOptions socketOptions;
        TestPeer session(*context, clock, "session", endpoint, socketOptions);
        const ArenaMessages::JoinRequest
            joinRequest(ArenaDefinitions::ARENA_PROTOCOL_VERSION,
                        roomId,
                        name,
                        ticket,
                        std::vector<uint8_t>(ArenaSettings::SESSION_ID_SIZE, sessionByte));
        [[maybe_unused]] const uint64_t requestId
            = session.send(ArenaDefinitions::fromArenaMessageType(
                               ArenaDefinitions::ArenaMessageType::JOIN_REQUEST),
                           joinRequest.getBytes());
        Envelope::Envelope envelope;

        // sessions of a node send keyframes as well, wait for the join response
        for (uint32_t attempt = 0; attempt < 50; ++attempt) {
            if (!session.receive(envelope)) {
                return ArenaDefinitions::ArenaStatusType::UNKNOWN;
            }
            if (envelope.getMessageType()
                == ArenaDefinitions::fromArenaMessageType(
                    ArenaDefinitions::ArenaMessageType::JOIN_RESPONSE)) {
                const ArenaMessages::JoinResponse joinResponse(envelope.getBody().data(),
                                                               envelope.getBody().size());
                return joinResponse.getJoinResult().arenaStatusType;
            }
        }
        return ArenaDefinitions::ArenaStatusType::UNKNOWN;
    };

    // the other node, the other room and another name refuse the ticket, the right join is accepted
    REQUIRE(join(otherNode, matchResult.roomId, "ada", matchResult.ticket, 1)
            == ArenaDefinitions::ArenaStatusType::TICKET_INVALID);
    REQUIRE(join(sameNode, matchResult.roomId + 1, "ada", matchResult.ticket, 2)
            == ArenaDefinitions::ArenaStatusType::TICKET_INVALID);
    REQUIRE(join(sameNode, matchResult.roomId, "bob", matchResult.ticket, 3)
            == ArenaDefinitions::ArenaStatusType::TICKET_INVALID);
    REQUIRE(join(sameNode, matchResult.roomId, "ada", {}, 4)
            == ArenaDefinitions::ArenaStatusType::TICKET_REQUIRED);
    REQUIRE(join(sameNode, matchResult.roomId, "ada", matchResult.ticket, 5)
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);

    // the nonce of a ticket is used once
    REQUIRE(join(sameNode, matchResult.roomId, "ada", matchResult.ticket, 6)
            == ArenaDefinitions::ArenaStatusType::TICKET_REUSED);
    REQUIRE(stepUntil(
        ArenaSettings::NODE_REPORT_PERIOD_MSEC,
        []() noexcept {},
        [this]() { return lobby->getLobbyStatistics().playerCount == 1; }));
    secondNode.stop();
    firstNode.stop();
}

TEST_CASE_METHOD(TestLobby, "Forged node report is refused and counted", "[Lobby][testForgedReport]")
{
    // a lobby with a key knows no node yet
    startLobby();
    TestPeer rogue(*context, clock, "rogue", lobby->getEndpoint());
    const ArenaMessages::NodeStatus nodeStatus = getNodeStatus(1, 4);

    // a report without a token
    rogue.sendNodeReport(nodeStatus);

    // a token of another key
    ArenaMessages::NodeStatus wrongKeyStatus = nodeStatus;
    wrongKeyStatus.token = getNodeToken(std::vector<uint8_t>(ArenaSettings::TICKET_KEY_SIZE, 0x11),
                                        1,
                                        nodeStatus.commandEndpoint);
    rogue.sendNodeReport(wrongKeyStatus);

    // a token of another node
    ArenaMessages::NodeStatus otherNodeStatus = nodeStatus;
    otherNodeStatus.token = getNodeToken(ticketKey, 2, nodeStatus.commandEndpoint);
    rogue.sendNodeReport(otherNodeStatus);

    // a token bound to another command endpoint, such as one taken from a real node
    ArenaMessages::NodeStatus otherEndpointStatus = nodeStatus;
    otherEndpointStatus.token = getNodeToken(ticketKey, 1, "tcp://127.0.0.1:9999");
    rogue.sendNodeReport(otherEndpointStatus);

    // a token of bytes that are no token
    ArenaMessages::NodeStatus garbageStatus = nodeStatus;
    garbageStatus.token = {1, 2, 3, 4};
    rogue.sendNodeReport(garbageStatus);

    // all five are refused and no node exists
    REQUIRE(waitForStatistics([](const Lobby::LobbyStatistics &lobbyStatistics) noexcept {
        return lobbyStatistics.refusedReportCount == 5;
    }));
    REQUIRE(lobby->getLobbyStatistics().nodeCount == static_cast<size_t>(0));
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    ArenaMessages::MatchResult matchResult;
    REQUIRE(player.match("ada", matchResult));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::NO_NODE);

    // a genuine report is accepted
    TestPeer node(*context, clock, "node", lobby->getEndpoint());
    report(node, nodeStatus);
    REQUIRE(waitForNodes(1));
    REQUIRE(lobby->getLobbyStatistics().refusedReportCount == static_cast<size_t>(5));
}

TEST_CASE_METHOD(
    TestLobby,
    "Dead node gets its players re-placed once with reservations and one log line a room",
    "[Lobby][testNodeDeath]")
{
    // two nodes, node 1 holds two rooms with five players
    startLobby();
    TestPeer firstNode(*context, clock, "node one", lobby->getEndpoint());
    TestPeer secondNode(*context, clock, "node two", lobby->getEndpoint());
    ArenaMessages::NodeRoom bigRoom;
    bigRoom.roomId = 41;
    bigRoom.playerNames = {"ada", "bob", "cyd"};
    ArenaMessages::NodeRoom smallRoom;
    smallRoom.roomId = 42;
    smallRoom.playerNames = {"dan", "eve"};
    report(firstNode, getNodeStatus(1, 2, {bigRoom, smallRoom}));
    report(secondNode, getNodeStatus(2, 8));
    REQUIRE(waitForNodes(2));
    REQUIRE(waitForStatistics([](const Lobby::LobbyStatistics &lobbyStatistics) noexcept {
        return lobbyStatistics.playerCount == 5 && lobbyStatistics.roomCount == 2;
    }));

    // node 2 stays alive, node 1 falls silent
    REQUIRE(stepUntil(
        500ms,
        [this, &secondNode]() { report(secondNode, getNodeStatus(2, 8)); },
        [this]() { return lobby->getLobbyStatistics().deadNodeCount == 1; }));
    REQUIRE(waitForStatistics([](const Lobby::LobbyStatistics &lobbyStatistics) noexcept {
        return lobbyStatistics.nodeCount == 1 && lobbyStatistics.reservationCount == 5;
    }));
    Lobby::LobbyStatistics lobbyStatistics = lobby->getLobbyStatistics();
    REQUIRE(lobbyStatistics.replacedPlayerCount == static_cast<size_t>(5));
    REQUIRE(lobbyStatistics.unplacedPlayerCount == static_cast<size_t>(0));
    REQUIRE(lobbyStatistics.roomCount == static_cast<size_t>(2));

    // every player claims a seat in a new room of node 2 and is told that it replaces one
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    std::set<uint32_t> roomIds;
    const std::vector<std::string> names({"ada", "bob", "cyd", "dan", "eve"});
    std::for_each(names.cbegin(), names.cend(), [&player, &roomIds](const std::string &name) {
        ArenaMessages::MatchResult matchResult;
        REQUIRE(player.match(name, matchResult, ArenaDefinitions::ARENA_PROTOCOL_VERSION, 41));
        REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
        REQUIRE(matchResult.nodeId == static_cast<size_t>(2));
        REQUIRE(matchResult.replaced);
        REQUIRE_FALSE(matchResult.ticket.empty());
        roomIds.insert(matchResult.roomId);
    });
    REQUIRE(roomIds.size() == static_cast<size_t>(2));
    REQUIRE(roomIds.count(41) == static_cast<size_t>(0));
    REQUIRE(roomIds.count(42) == static_cast<size_t>(0));
    REQUIRE(waitForStatistics([](const Lobby::LobbyStatistics &statistics) noexcept {
        return statistics.reservationCount == 0;
    }));

    // the node that was declared dead is not declared dead again while it stays silent
    REQUIRE(stepUntil(
        500ms,
        [this, &secondNode]() { report(secondNode, getNodeStatus(2, 8)); },
        [this]() { return clock.getTime() > 20000ms; }));
    REQUIRE(lobby->getLobbyStatistics().deadNodeCount == static_cast<size_t>(1));

    // one line for each room, and the players of the lines are the players of the node
    const std::string log = stopLobby();
    if (!logVisible) {
        SKIP("A reporter of the test runner keeps the log lines in memory");
    }
    REQUIRE(getLineCount(log, "re-placed ") == static_cast<size_t>(2));
    REQUIRE(getLineCount(log, " players of room 41 on node 2 (match state lost)")
            == static_cast<size_t>(1));
    REQUIRE(getLineCount(log, " players of room 42 on node 2 (match state lost)")
            == static_cast<size_t>(1));
    REQUIRE(getReplacedPlayerCount(log) == static_cast<size_t>(5));
    REQUIRE(getLineCount(log, "re-placed 3 players of room 41 on node 2 (match state lost)")
            == static_cast<size_t>(1));
    REQUIRE(getLineCount(log, "re-placed 2 players of room 42 on node 2 (match state lost)")
            == static_cast<size_t>(1));
}

TEST_CASE_METHOD(
    TestLobby,
    "Dead node without a living node leaves no reservation and a node that returns is new",
    "[Lobby][testNodeDeathAlone]")
{
    // a single node with players
    startLobby();
    TestPeer node(*context, clock, "node", lobby->getEndpoint());
    ArenaMessages::NodeRoom room;
    room.roomId = 7;
    room.playerNames = {"ada", "bob"};
    report(node, getNodeStatus(1, 2, {room}));
    REQUIRE(waitForNodes(1));

    // the node dies and nobody can take its players
    REQUIRE(stepUntil(
        500ms,
        []() noexcept {},
        [this]() { return lobby->getLobbyStatistics().deadNodeCount == 1; }));
    Lobby::LobbyStatistics lobbyStatistics = lobby->getLobbyStatistics();
    REQUIRE(lobbyStatistics.nodeCount == static_cast<size_t>(0));
    REQUIRE(lobbyStatistics.reservationCount == static_cast<size_t>(0));
    REQUIRE(lobbyStatistics.replacedPlayerCount == static_cast<size_t>(0));
    REQUIRE(lobbyStatistics.unplacedPlayerCount == static_cast<size_t>(2));
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    ArenaMessages::MatchResult matchResult;
    REQUIRE(player.match("ada", matchResult, ArenaDefinitions::ARENA_PROTOCOL_VERSION, 7));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::NO_NODE);

    // the node restarts and reports an empty room list, it is a new node and nothing is re-placed
    report(node, getNodeStatus(1, 4));
    REQUIRE(waitForNodes(1));
    REQUIRE(player.match("ada", matchResult, ArenaDefinitions::ARENA_PROTOCOL_VERSION, 7));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE_FALSE(matchResult.replaced);
    const std::string log = stopLobby();
    if (!logVisible) {
        SKIP("A reporter of the test runner keeps the log lines in memory");
    }
    REQUIRE(getLineCount(log, "re-placed ") == static_cast<size_t>(0));
    REQUIRE(getLineCount(log, "found no node with space for the 2 players of room 7")
            == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestLobby,
                 "Players of a re-placed room that never claimed are not re-placed a second time",
                 "[Lobby][testNoSecondReplacement]")
{
    // three nodes, node 1 dies with a room of two players
    startLobby();
    TestPeer firstNode(*context, clock, "node one", lobby->getEndpoint());
    TestPeer secondNode(*context, clock, "node two", lobby->getEndpoint());
    ArenaMessages::NodeRoom room;
    room.roomId = 50;
    room.playerNames = {"ada", "bob"};
    report(firstNode, getNodeStatus(1, 2, {room}));
    report(secondNode, getNodeStatus(2, 4));
    REQUIRE(waitForNodes(2));
    REQUIRE(stepUntil(
        500ms,
        [this, &secondNode]() { report(secondNode, getNodeStatus(2, 4)); },
        [this]() { return lobby->getLobbyStatistics().reservationCount == 2; }));

    // the node that took the players dies before they claim
    REQUIRE(stepUntil(
        500ms,
        []() noexcept {},
        [this]() { return lobby->getLobbyStatistics().deadNodeCount == 2; }));
    const Lobby::LobbyStatistics lobbyStatistics = lobby->getLobbyStatistics();
    REQUIRE(lobbyStatistics.replacedPlayerCount == static_cast<size_t>(2));
    REQUIRE(lobbyStatistics.reservationCount == static_cast<size_t>(0));
    const std::string log = stopLobby();
    if (!logVisible) {
        SKIP("A reporter of the test runner keeps the log lines in memory");
    }
    REQUIRE(getLineCount(log, "re-placed ") == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestLobby,
                 "Reservation expires after the reservation timeout and the player starts afresh",
                 "[Lobby][testReservationExpiry]")
{
    // node 1 dies with one player
    startLobby();
    TestPeer firstNode(*context, clock, "node one", lobby->getEndpoint());
    TestPeer secondNode(*context, clock, "node two", lobby->getEndpoint());
    ArenaMessages::NodeRoom room;
    room.roomId = 9;
    room.playerNames = {"ada"};
    report(firstNode, getNodeStatus(1, 2, {room}));
    report(secondNode, getNodeStatus(2, 4));
    REQUIRE(waitForNodes(2));
    REQUIRE(stepUntil(
        500ms,
        [this, &secondNode]() { report(secondNode, getNodeStatus(2, 4)); },
        [this]() { return lobby->getLobbyStatistics().reservationCount == 1; }));

    // nobody claims it, node 2 keeps reporting
    REQUIRE(stepUntil(
        1000ms,
        [this, &secondNode]() { report(secondNode, getNodeStatus(2, 4)); },
        [this]() { return lobby->getLobbyStatistics().reservationCount == 0; }));

    // the player gets a seat that is no replacement
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    ArenaMessages::MatchResult matchResult;
    REQUIRE(player.match("ada", matchResult, ArenaDefinitions::ARENA_PROTOCOL_VERSION, 9));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE_FALSE(matchResult.replaced);
}

TEST_CASE_METHOD(TestLobby,
                 "Seat of a ticket that nobody used is freed after the ticket lifetime",
                 "[Lobby][testPendingExpiry]")
{
    // one node, one player to a room, one room of capacity
    lobbyConfiguration.roomPlayerCount = 1;
    startLobby();
    TestPeer node(*context, clock, "node", lobby->getEndpoint());
    report(node, getNodeStatus(1, 1));
    REQUIRE(waitForNodes(1));
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    ArenaMessages::MatchResult matchResult;
    REQUIRE(player.match("ada", matchResult));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(player.match("bob", matchResult));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::NO_NODE);

    // after the lifetime of the ticket the room is gone, its credit is back and another player may take it
    REQUIRE(stepUntil(
        1000ms,
        [this, &node]() { report(node, getNodeStatus(1, 1)); },
        [this]() { return lobby->getLobbyStatistics().roomCount == 0; }));
    REQUIRE(player.match("bob", matchResult));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
}

TEST_CASE_METHOD(
    TestLobby,
    "Peer that sends faster than its rate limit is dropped and counted, other peers are served",
    "[Lobby][testRateLimit]")
{
    // the clock stands still, so the bucket of a peer does not refill
    startLobby();
    TestPeer flooder(*context, clock, "flooder", lobby->getEndpoint());
    static constexpr size_t burstCount = Settings::MAXIMUM_PEER_BURST_COUNT;
    for (size_t index = 0; index < burstCount + 20; ++index) {
        [[maybe_unused]] const uint64_t requestId = flooder.sendMatchRequest("ada");
    }
    REQUIRE(waitForStatistics([](const Lobby::LobbyStatistics &lobbyStatistics) noexcept {
        return lobbyStatistics.rateLimitedCount == 20
               && lobbyStatistics.refusedMatchCount == burstCount;
    }));

    // another peer has a bucket of its own
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    ArenaMessages::MatchResult matchResult;
    REQUIRE(player.match("bob", matchResult));
    REQUIRE(lobby->getLobbyStatistics().rateLimitedCount == static_cast<size_t>(20));

    // the flooder is served again after its bucket refilled
    clock.advanceTime(Settings::PEER_REFILL_PERIOD_MSEC * 5);
    REQUIRE(flooder.match("ada", matchResult));
}

TEST_CASE_METHOD(TestLobby,
                 "Lobby on CURVE publishes its key and serves a client that pins it",
                 "[Lobby][testCurve]")
{
    // write a key pair of the lobby
    CurveKeyPair::CurveKeyPair curveKeyPair;
    REQUIRE(CurveKeys::generate(curveKeyPair) == CurveKeys::KeyStatusType::VALID);
    const KeyStore::KeyStore keyStore(".");
    REQUIRE(keyStore.saveKeyPair(std::string(ArenaDefinitions::LOBBY_KEY_NAME), curveKeyPair)
            == CurveKeys::KeyStatusType::VALID);
    lobbyConfiguration.keyDirectory = ".";
    startLobby();
    REQUIRE(lobby->getServerKey() == curveKeyPair.publicKey);

    // a client with the key of the lobby gets an answer
    CurveKeyPair::CurveKeyPair clientKeyPair;
    REQUIRE(CurveKeys::generate(clientKeyPair) == CurveKeys::KeyStatusType::VALID);
    SocketOptions::SocketOptions clientOptions;
    clientOptions.mechanismType = Definitions::MechanismType::CURVE;
    clientOptions.curvePublicKey = clientKeyPair.publicKey;
    clientOptions.curveSecretKey = clientKeyPair.secretKey;
    clientOptions.curveServerKey = curveKeyPair.publicKey;
    TestPeer player(*context, clock, "player", lobby->getEndpoint(), clientOptions);
    ArenaMessages::MatchResult matchResult;
    REQUIRE(player.match("ada", matchResult));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::NO_NODE);

    // remove the key files again
    const std::string name(ArenaDefinitions::LOBBY_KEY_NAME);
    [[maybe_unused]] const int publicResult = std::remove(keyStore.getPublicKeyPath(name).c_str());
    [[maybe_unused]] const int secretResult = std::remove(keyStore.getSecretKeyPath(name).c_str());
}

TEST_CASE_METHOD(TestLobby,
                 "Lobby on CURVE counts a real node that pins its key",
                 "[Lobby][testCurveNode]")
{
    // key pairs of the lobby and of the node, the node directory holds the public key of the lobby
    CurveKeyPair::CurveKeyPair lobbyKeyPair;
    CurveKeyPair::CurveKeyPair nodeKeyPair;
    REQUIRE(CurveKeys::generate(lobbyKeyPair) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(CurveKeys::generate(nodeKeyPair) == CurveKeys::KeyStatusType::VALID);
    const KeyStore::KeyStore keyStore(".");
    REQUIRE(keyStore.saveKeyPair(std::string(ArenaDefinitions::LOBBY_KEY_NAME), lobbyKeyPair)
            == CurveKeys::KeyStatusType::VALID);
    REQUIRE(keyStore.saveKeyPair(std::string(ArenaDefinitions::ROOM_KEY_NAME), nodeKeyPair)
            == CurveKeys::KeyStatusType::VALID);
    lobbyConfiguration.keyDirectory = ".";
    startLobby();

    // the node reports over CURVE and the lobby counts it
    RoomSimulation::RoomNodeConfiguration nodeConfiguration;
    nodeConfiguration.nodeId = 1;
    nodeConfiguration.commandEndpoint = TestSupport::getWildcardEndpoint();
    nodeConfiguration.snapshotEndpoint = TestSupport::getWildcardEndpoint();
    nodeConfiguration.spectatorEndpoint = TestSupport::getWildcardEndpoint();
    nodeConfiguration.advertisedAddress = "127.0.0.1";
    nodeConfiguration.lobbyEndpoint = lobby->getEndpoint();
    nodeConfiguration.ticketKey = ticketKey;
    nodeConfiguration.keyDirectory = ".";
    RoomServer::RoomServer node(*context, clock, "node", nodeConfiguration);
    REQUIRE(node.start());
    REQUIRE(stepUntil(
        ArenaSettings::NODE_REPORT_PERIOD_MSEC,
        []() noexcept {},
        [this]() { return lobby->getLobbyStatistics().nodeCount == 1; }));
    node.stop();

    // remove the key files again
    for (const std::string_view keyName :
         {ArenaDefinitions::LOBBY_KEY_NAME, ArenaDefinitions::ROOM_KEY_NAME}) {
        const std::string name(keyName);
        [[maybe_unused]] const int publicResult = std::remove(
            keyStore.getPublicKeyPath(name).c_str());
        [[maybe_unused]] const int secretResult = std::remove(
            keyStore.getSecretKeyPath(name).c_str());
    }
}

TEST_CASE_METHOD(TestLobby,
                 "Lobby starts again after a stop with empty tables",
                 "[Lobby][testRestart]")
{
    // a lobby with a node and a room
    startLobby();
    TestPeer node(*context, clock, "node", lobby->getEndpoint());
    report(node, getNodeStatus(1, 4));
    REQUIRE(waitForNodes(1));
    lobby->stop();
    REQUIRE_FALSE(lobby->getRunning());

    // after the restart it knows nothing
    REQUIRE(lobby->start());
    REQUIRE(lobby->getLobbyStatistics().nodeCount == static_cast<size_t>(0));
    TestPeer second(*context, clock, "second node", lobby->getEndpoint());
    report(second, getNodeStatus(1, 4));
    REQUIRE(waitForNodes(1));
    TestPeer player(*context, clock, "player", lobby->getEndpoint());
    ArenaMessages::MatchResult matchResult;
    REQUIRE(player.match("ada", matchResult));
    REQUIRE(matchResult.arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED);
}

TEST_CASE_METHOD(TestLobby,
                 "Lobby tells its spectator proxy about the nodes and their death",
                 "[Lobby][testSpectatorNodes]")
{
    // a lobby with a proxy
    lobbyConfiguration.spectatorEndpoint = TestSupport::getWildcardEndpoint();
    startLobby();
    REQUIRE(lobby->getSpectatorEndpoint().rfind("tcp://127.0.0.1:", 0) == static_cast<size_t>(0));
    TestPeer firstNode(*context, clock, "node one", lobby->getEndpoint());
    TestPeer secondNode(*context, clock, "node two", lobby->getEndpoint());
    report(firstNode, getNodeStatus(1, 4));
    report(secondNode, getNodeStatus(2, 4));
    REQUIRE(waitForStatistics([](const Lobby::LobbyStatistics &lobbyStatistics) noexcept {
        return lobbyStatistics.spectatorStatistics.nodeCount == 2;
    }));

    // node 1 dies, its feed is dropped
    REQUIRE(stepUntil(
        500ms,
        [this, &secondNode]() { report(secondNode, getNodeStatus(2, 4)); },
        [this]() { return lobby->getLobbyStatistics().spectatorStatistics.nodeCount == 1; }));
    REQUIRE(lobby->getLobbyStatistics().deadNodeCount == static_cast<size_t>(1));
}
