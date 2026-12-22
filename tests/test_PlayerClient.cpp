#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/PlayerClient.h"
#include "../apps/arena/include/RoomServer.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"

using namespace netcom;
using namespace std::chrono_literals;

namespace {

class MockRouter final
{
public:
    /*
     * ROUTER of the tests that plays the room or the lobby: it keeps the identity of the sender of each message.
     */
    explicit MockRouter(Context::Context &context)
        : socket(context, Definitions::SocketType::ROUTER, "mock router")
        , endpoint(TestSupport::getUniqueInprocEndpoint("player-client-router"))
        , identity()
        , received()
    {}
    ~MockRouter() = default;

    // delete copy constructor and copy assignment operator
    MockRouter(const MockRouter &) = delete;
    MockRouter &operator=(const MockRouter &) = delete;

    // delete move constructor and move assignment operator
    MockRouter(MockRouter &&) = delete;
    MockRouter &operator=(MockRouter &&) = delete;

public:
    /*
     * Bind the ROUTER to its endpoint.
     */
    [[nodiscard]] bool open()
    {
        // bind
        SocketOptions::SocketOptions socketOptions;
        return this->socket.open(socketOptions) == Definitions::SocketStatusType::OPENED
               && this->socket.bind(this->endpoint) == Definitions::SocketStatusType::BOUND;
    }

    /*
     * Get the endpoint of the ROUTER.
     */
    [[nodiscard]] const std::string &getEndpoint() const
    {
        // expose the endpoint
        return this->endpoint;
    }

    /*
     * Get the identity of the latest sender.
     */
    [[nodiscard]] const std::string &getIdentity() const
    {
        // expose the identity
        return this->identity;
    }

    /*
     * Get the envelopes that arrived and were not taken yet.
     */
    [[nodiscard]] const std::vector<Envelope::Envelope> &getReceived() const
    {
        // expose the envelopes
        return this->received;
    }

    /*
     * Receive every waiting message, keep the identity of the sender and the envelope.
     */
    void receiveAll()
    {
        // receive without blocking
        std::vector<zmq::message_t> frames;
        while (this->socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            if (frames.size() != 2) {
                continue;
            }
            Envelope::Envelope envelope;
            if (Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                       frames.at(1).size(),
                                       envelope)
                != Definitions::MessageStatusType::DECODED) {
                continue;
            }
            this->identity.assign(static_cast<const char *>(frames.at(0).data()),
                                  frames.at(0).size());
            this->received.push_back(envelope);
        }
    }

    /*
     * Get the number of received envelopes of the type, after the waiting messages.
     */
    [[nodiscard]] size_t getCount(const ArenaDefinitions::ArenaMessageType arenaMessageType)
    {
        // count the type
        this->receiveAll();
        const uint16_t messageType = ArenaDefinitions::fromArenaMessageType(arenaMessageType);
        return static_cast<size_t>(std::count_if(this->received.cbegin(),
                                                 this->received.cend(),
                                                 [messageType](const Envelope::Envelope &envelope) {
                                                     // envelope must be of the type
                                                     return envelope.getMessageType()
                                                            == messageType;
                                                 }));
    }

    /*
     * Get the envelopes of the type in the order of their arrival.
     */
    [[nodiscard]] std::vector<Envelope::Envelope> getEnvelopes(
        const ArenaDefinitions::ArenaMessageType arenaMessageType)
    {
        // collect the type
        this->receiveAll();
        const uint16_t messageType = ArenaDefinitions::fromArenaMessageType(arenaMessageType);
        std::vector<Envelope::Envelope> envelopes;
        std::copy_if(this->received.cbegin(),
                     this->received.cend(),
                     std::back_inserter(envelopes),
                     [messageType](const Envelope::Envelope &envelope) {
                         // envelope must be of the type
                         return envelope.getMessageType() == messageType;
                     });
        return envelopes;
    }

    /*
     * Forget the received envelopes.
     */
    void clear()
    {
        // drop what arrived
        this->received.clear();
    }

    /*
     * Send an envelope of a type to the latest sender.
     */
    void reply(const uint16_t messageType,
               const uint64_t requestId,
               const std::vector<uint8_t> &body)
    {
        // build the envelope
        const Envelope::Envelope envelope(messageType, requestId, 1700000000000ms, body);
        REQUIRE(envelope.getValid());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(this->identity.data(), this->identity.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(this->socket.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

private:
    Socket::Socket socket;                    // ROUTER of the test
    std::string endpoint;                     // in-process endpoint
    std::string identity;                     // identity of the latest sender
    std::vector<Envelope::Envelope> received; // envelopes that arrived
};

} // namespace

class TestPlayerClient
{
public:
    /*
     * Player client test fixture.
     */
    TestPlayerClient()
        : context()
        , mockClock(1000ms, 1700000000000ms)
        , router(context)
        , playerConfiguration()
        , playerClient(nullptr)
        , roomNodeConfiguration()
        , roomServer(nullptr)
        , nodeClock(1000ms, 1700000000000ms)
        , snapshotPublishers()
    {
        // a player without terminal that joins the mock room directly
        REQUIRE(router.open());
        this->playerConfiguration.name = "ada";
        this->playerConfiguration.roomEndpoint = router.getEndpoint();

        // node of the real room tests
        this->roomNodeConfiguration.nodeId = 1;
        this->roomNodeConfiguration.commandEndpoint = TestSupport::getUniqueInprocEndpoint(
            "pc-command");
        this->roomNodeConfiguration.snapshotEndpoint = TestSupport::getUniqueInprocEndpoint(
            "pc-snapshot");
        this->roomNodeConfiguration.spectatorEndpoint = TestSupport::getUniqueInprocEndpoint(
            "pc-spectator");
        this->roomNodeConfiguration.advertisedAddress = "127.0.0.1";
        this->roomNodeConfiguration.seed = 11;
        this->roomNodeConfiguration.roomCapacity = 4;
        this->roomNodeConfiguration.maximumRoomCount = 2;
    }
    ~TestPlayerClient()
    {
        // close the client before the node and the context go
        this->playerClient.reset(nullptr);
        this->roomServer.reset(nullptr);
    }

    /*
     * Create the client with the configuration of the fixture on the mock clock.
     */
    void createClient(const std::string &name = "ada")
    {
        // the client stays idle until it starts
        this->playerClient.reset(
            new PlayerClient::PlayerClient(context, mockClock, name, playerConfiguration));
    }

    /*
     * Move the mock clock by a step and run the client and the router once.
     */
    void step(const std::chrono::milliseconds step)
    {
        // move the time, then let the client work and read what it sent
        mockClock.advanceTime(step);
        REQUIRE_FALSE(playerClient->runOnce(0ms) == Poller::PollStatusType::FAILED);
        router.receiveAll();
    }

    /*
     * Answer the latest join of the router with a seat at a tick.
     */
    void answerJoin(const ArenaDefinitions::ArenaStatusType arenaStatusType,
                    const uint64_t tick = 100,
                    const bool resumed = false)
    {
        // the answer carries the request id of the join
        const std::vector<Envelope::Envelope> joins = router.getEnvelopes(
            ArenaDefinitions::ArenaMessageType::JOIN_REQUEST);
        REQUIRE_FALSE(joins.empty());
        ArenaMessages::JoinResult joinResult;
        joinResult.arenaStatusType = arenaStatusType;
        joinResult.roomId = 5;
        joinResult.entityId = arenaStatusType == ArenaDefinitions::ArenaStatusType::ACCEPTED
                                      || arenaStatusType
                                             == ArenaDefinitions::ArenaStatusType::RESUMED
                                  ? 3
                                  : 0;
        joinResult.tick = tick;
        joinResult.tickPeriod = ArenaSettings::TICK_PERIOD_MSEC;
        joinResult.seed = 1;
        joinResult.resumed = resumed;
        const ArenaMessages::JoinResponse joinResponse(joinResult);
        router.reply(ArenaDefinitions::fromArenaMessageType(
                         ArenaDefinitions::ArenaMessageType::JOIN_RESPONSE),
                     joins.back().getRequestId(),
                     joinResponse.getBytes());
    }

    /*
     * Run the client until the condition holds, moving the clock by the step, at most for a whole retry budget.
     */
    [[nodiscard]] bool runUntil(const std::function<bool()> &condition,
                                const std::chrono::milliseconds stepTime = 10ms)
    {
        // the budget holds every attempt of the retry policy with its longest delay
        static constexpr std::chrono::milliseconds budgetTime
            = (Settings::REQUEST_TIMEOUT_MSEC + Settings::RETRY_MAXIMUM_DELAY_MSEC)
              * (Settings::MAXIMUM_RETRY_COUNT + 1);
        std::chrono::milliseconds waitedTime = 0ms;
        while (!condition() && waitedTime < budgetTime) {
            step(stepTime);
            waitedTime += stepTime;
        }
        return condition();
    }

    /*
     * Run the client until its state is the wanted one, moving the clock by the step.
     */
    [[nodiscard]] bool runUntilState(const ArenaDefinitions::ClientStateType clientStateType,
                                     const std::chrono::milliseconds stepTime = 10ms)
    {
        // the state of the client is the condition
        return runUntil(
            [this, clientStateType]() {
                return playerClient->getClientStateType() == clientStateType;
            },
            stepTime);
    }

    /*
     * Answer the latest match request of the lobby with the room of the mock router.
     */
    void answerMatch(MockRouter &lobby)
    {
        // the answer carries the request id of the match request
        const std::vector<Envelope::Envelope> requests = lobby.getEnvelopes(
            ArenaDefinitions::ArenaMessageType::MATCH_REQUEST);
        REQUIRE_FALSE(requests.empty());
        ArenaMessages::MatchResult matchResult;
        matchResult.arenaStatusType = ArenaDefinitions::ArenaStatusType::ACCEPTED;
        matchResult.roomId = 5;
        matchResult.nodeId = 1;
        matchResult.commandEndpoint = router.getEndpoint();
        matchResult.snapshotEndpoint = getSnapshotEndpoint();
        const ArenaMessages::MatchResponse matchResponse(matchResult);
        lobby.reply(ArenaDefinitions::fromArenaMessageType(
                        ArenaDefinitions::ArenaMessageType::MATCH_RESPONSE),
                    requests.back().getRequestId(),
                    matchResponse.getBytes());
    }

    /*
     * Bind a PUB socket on a new in-process endpoint for the snapshot topic of a lobby answer.
     * A connect to an in-process endpoint that nobody binds stays pending until the context ends.
     * Ending a pending connect races with the reaper thread of libzmq 4.3.5, so every endpoint of these tests is bound.
     */
    [[nodiscard]] std::string getSnapshotEndpoint()
    {
        // the publisher lives until the fixture ends
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("pc-lobby-snapshot");
        this->snapshotPublishers.emplace_back(
            new Socket::Socket(this->context, Definitions::SocketType::PUB, "lobby snapshot"));
        REQUIRE(this->snapshotPublishers.back()->open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->snapshotPublishers.back()->bind(endpoint)
                == Definitions::SocketStatusType::BOUND);
        return endpoint;
    }

    /*
     * Start the client with the lobby, answer its match and its join, and get it to the playing state.
     */
    void getPlayingThroughLobby(MockRouter &lobby)
    {
        // the client asks the lobby first
        playerConfiguration.roomEndpoint.clear();
        playerConfiguration.lobbyEndpoint = lobby.getEndpoint();
        createClient();
        REQUIRE(playerClient->start());
        REQUIRE(playerClient->getClientStateType() == ArenaDefinitions::ClientStateType::MATCHING);
        REQUIRE(TestSupport::waitFor([&lobby]() {
            return lobby.getCount(ArenaDefinitions::ArenaMessageType::MATCH_REQUEST)
                   == static_cast<uint64_t>(1);
        }));

        // the lobby sends the client to the room, which seats it
        answerMatch(lobby);
        REQUIRE(runUntil([this]() {
            return router.getCount(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST)
                   >= static_cast<uint64_t>(1);
        }));
        answerJoin(ArenaDefinitions::ArenaStatusType::ACCEPTED, 100);
        REQUIRE(runUntilState(ArenaDefinitions::ClientStateType::PLAYING));
    }

    /*
     * Start the client, answer its join and get it to the playing state.
     */
    void getPlaying(const uint64_t tick = 100)
    {
        // the client sends its join at the start
        createClient();
        REQUIRE(playerClient->start());
        REQUIRE(TestSupport::waitFor([this]() {
            router.receiveAll();
            return router.getCount(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST) > 0;
        }));
        answerJoin(ArenaDefinitions::ArenaStatusType::ACCEPTED, tick);
        REQUIRE(runUntilState(ArenaDefinitions::ClientStateType::PLAYING));
    }

    /*
     * Get the session id of the latest join that the room received.
     */
    [[nodiscard]] std::vector<uint8_t> getJoinedSessionId()
    {
        // the latest join request
        const std::vector<Envelope::Envelope> joins = router.getEnvelopes(
            ArenaDefinitions::ArenaMessageType::JOIN_REQUEST);
        REQUIRE_FALSE(joins.empty());
        const ArenaMessages::JoinRequest joinRequest(joins.back().getBody().data(),
                                                     joins.back().getBody().size());
        REQUIRE(joinRequest.getValid());
        return joinRequest.getSessionId();
    }

    /*
     * Send a keyframe of the player channel to the client.
     */
    void sendKeyframe(const uint64_t tick,
                      const uint64_t acknowledgedSequence,
                      const std::vector<ArenaMessages::EntityState> &entityStates)
    {
        // the keyframe goes through the session
        const ArenaMessages::KeyframeMessage keyframeMessage(tick,
                                                             acknowledgedSequence,
                                                             entityStates);
        router.reply(ArenaDefinitions::fromArenaMessageType(
                         ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME),
                     0,
                     keyframeMessage.getBytes());
        REQUIRE(TestSupport::waitFor([this, tick]() {
            step(0ms);
            return playerClient->getPlayerStatistics().serverTick >= tick;
        }));
    }

    /*
     * Get the state of a player at a cell of the map, the cell centre in quantised positions.
     */
    [[nodiscard]] static ArenaMessages::EntityState getStateAtCell(const uint16_t entityId,
                                                                   const int32_t column,
                                                                   const int32_t row)
    {
        // a living player facing east
        ArenaMessages::EntityState entityState;
        entityState.entityId = entityId;
        entityState.entityKindType = ArenaDefinitions::EntityKindType::PLAYER;
        entityState.positionX = ArenaMessages::getQuantisedPosition(
            column * ArenaSettings::CELL_SIZE + ArenaSettings::CELL_SIZE / 2);
        entityState.positionY = ArenaMessages::getQuantisedPosition(row * ArenaSettings::CELL_SIZE
                                                                    + ArenaSettings::CELL_SIZE / 2);
        entityState.directionType = ArenaDefinitions::DirectionType::EAST;
        entityState.health = 100;
        entityState.entityFlags = ArenaDefinitions::ENTITY_ALIVE;
        return entityState;
    }

    /*
     * Start the real room node on the atomic clock.
     */
    void startServer()
    {
        // the node starts its simulation
        this->roomServer.reset(
            new RoomServer::RoomServer(context, nodeClock, "room", roomNodeConfiguration));
        REQUIRE(this->roomServer->start());
        this->playerConfiguration.roomEndpoint = this->roomServer->getCommandEndpoint();
    }

    /*
     * Create a client on the atomic clock for the real room.
     */
    [[nodiscard]] std::unique_ptr<PlayerClient::PlayerClient> getRealClient(
        const std::string &name, const PlayerClient::PlayerConfiguration &configuration)
    {
        // the client runs on the clock of the node
        return std::unique_ptr<PlayerClient::PlayerClient>(
            new PlayerClient::PlayerClient(context, nodeClock, name, configuration));
    }

    /*
     * Move the clock of the real room by a tick period and let the client work, until the condition holds.
     */
    [[nodiscard]] bool runRealUntil(PlayerClient::PlayerClient &client,
                                    const std::function<bool()> &condition)
    {
        // bounded by the test wait timeout
        return TestSupport::waitFor([this, &client, &condition]() {
            if (condition()) {
                return true;
            }
            nodeClock.advanceTime(ArenaSettings::TICK_PERIOD_MSEC);
            REQUIRE_FALSE(client.runOnce(1ms) == Poller::PollStatusType::FAILED);
            return false;
        });
    }

    // delete copy and move operators
    TestPlayerClient(const TestPlayerClient &other) = delete;
    TestPlayerClient &operator=(const TestPlayerClient &other) = delete;
    TestPlayerClient(TestPlayerClient &&other) noexcept = delete;
    TestPlayerClient &operator=(TestPlayerClient &&other) noexcept = delete;

protected:
    Context::Context context;                                 // context of the clients and the node
    MockClock::MockClock mockClock;                           // clock of the scripted cases
    MockRouter router;                                        // room or lobby of the scripted cases
    PlayerClient::PlayerConfiguration playerConfiguration;    // configuration of the client
    std::unique_ptr<PlayerClient::PlayerClient> playerClient; // client under test
    RoomSimulation::RoomNodeConfiguration roomNodeConfiguration; // configuration of the real node
    std::unique_ptr<RoomServer::RoomServer> roomServer;          // real node
    MockClock::MockClock nodeClock;                              // clock of the real node
    std::vector<std::unique_ptr<Socket::Socket>> snapshotPublishers; // PUBs of the lobby answers
};

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client sends its join with a session id and plays after the seat",
                 "[PlayerClient][testJoin]")
{
    // the join carries a random session id of sixteen bytes
    createClient();
    REQUIRE(playerClient->start());
    REQUIRE(playerClient->getClientStateType() == ArenaDefinitions::ClientStateType::JOINING);
    REQUIRE(TestSupport::waitFor([this]() {
        return router.getCount(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST) == 1;
    }));
    const std::vector<Envelope::Envelope> joins = router.getEnvelopes(
        ArenaDefinitions::ArenaMessageType::JOIN_REQUEST);
    const ArenaMessages::JoinRequest joinRequest(joins.at(0).getBody().data(),
                                                 joins.at(0).getBody().size());
    REQUIRE(joinRequest.getValid());
    REQUIRE(joinRequest.getSessionId().size() == ArenaSettings::SESSION_ID_SIZE);

    // counted, not printed: a byte 0xFF of the random id stops the line wrapping of Catch2 in an assertion
    const std::vector<uint8_t> sessionId = joinRequest.getSessionId();
    REQUIRE(std::count(sessionId.begin(), sessionId.end(), 0)
            < static_cast<std::ptrdiff_t>(ArenaSettings::SESSION_ID_SIZE));
    REQUIRE(joinRequest.getName() == "ada");
    REQUIRE(joinRequest.getVersion() == ArenaDefinitions::ARENA_PROTOCOL_VERSION);

    // the seat makes the client play
    answerJoin(ArenaDefinitions::ArenaStatusType::ACCEPTED, 100);
    REQUIRE(runUntilState(ArenaDefinitions::ClientStateType::PLAYING));
    REQUIRE(playerClient->getPlayerStatistics().roomId == static_cast<uint64_t>(5));
    REQUIRE(playerClient->getPlayerStatistics().entityId == static_cast<uint64_t>(3));
    REQUIRE(playerClient->getPlayerStatistics().arenaStatusType
            == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(playerClient->getActive());
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client refuses to start with a bad name or without an endpoint",
                 "[PlayerClient][testStart]")
{
    // a name with a space is not one that the room accepts
    createClient("bad name");
    REQUIRE_FALSE(playerClient->start());

    // neither a room nor a lobby
    playerConfiguration.roomEndpoint.clear();
    createClient();
    REQUIRE_FALSE(playerClient->start());

    // a key directory without keys
    playerConfiguration.roomEndpoint = router.getEndpoint();
    playerConfiguration.keyDirectory = "no-such-directory-of-keys";
    createClient();
    REQUIRE_FALSE(playerClient->start());

    // a trace file that can not be opened
    playerConfiguration.keyDirectory.clear();
    playerConfiguration.tracePath = "no-such-directory-of-traces/trace.csv";
    createClient();
    REQUIRE_FALSE(playerClient->start());
    REQUIRE(playerClient->getClientStateType() == ArenaDefinitions::ClientStateType::IDLE);

    // a client starts once
    playerConfiguration.tracePath.clear();
    createClient();
    REQUIRE(playerClient->start());
    REQUIRE_FALSE(playerClient->start());
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client ends refused when the room has no seat",
                 "[PlayerClient][testRefusal]")
{
    // the room answers that it is full
    createClient();
    REQUIRE(playerClient->start());
    REQUIRE(TestSupport::waitFor([this]() {
        return router.getCount(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST) == 1;
    }));
    answerJoin(ArenaDefinitions::ArenaStatusType::ROOM_FULL);
    REQUIRE(runUntilState(ArenaDefinitions::ClientStateType::REFUSED));
    REQUIRE(playerClient->getPlayerStatistics().arenaStatusType
            == ArenaDefinitions::ArenaStatusType::ROOM_FULL);
    REQUIRE_FALSE(playerClient->getActive());

    // a refusal is no give-up
    RetryReport::RetryReport retryReport;
    REQUIRE_FALSE(playerClient->getRetryReport(retryReport));
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client asks a busy room again after the delay of the retry policy",
                 "[PlayerClient][testRefusal]")
{
    // the room answers the first join with its rate limit
    createClient();
    REQUIRE(playerClient->start());
    REQUIRE(TestSupport::waitFor([this]() {
        return router.getCount(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST) == 1;
    }));
    answerJoin(ArenaDefinitions::ArenaStatusType::RATE_LIMITED);
    REQUIRE(runUntil([this]() {
        return playerClient->getPlayerStatistics().arenaStatusType
               == ArenaDefinitions::ArenaStatusType::RATE_LIMITED;
    }));
    REQUIRE(playerClient->getClientStateType() == ArenaDefinitions::ClientStateType::JOINING);

    // the second join gets the seat
    REQUIRE(runUntil([this]() {
        return router.getCount(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST) == 2;
    }));
    answerJoin(ArenaDefinitions::ArenaStatusType::ACCEPTED);
    REQUIRE(runUntilState(ArenaDefinitions::ClientStateType::PLAYING));
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client ends kicked with the reason of the room",
                 "[PlayerClient][testKick]")
{
    // the room kicks the player for cheating
    getPlaying();
    const ArenaMessages::KickMessage kickMessage(ArenaDefinitions::KickReasonType::CHEATING,
                                                 "too many rejected inputs");
    router.reply(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::KICK),
                 0,
                 kickMessage.getBytes());
    REQUIRE(runUntilState(ArenaDefinitions::ClientStateType::KICKED));
    REQUIRE(playerClient->getPlayerStatistics().kickReasonType
            == ArenaDefinitions::KickReasonType::CHEATING);
    REQUIRE_FALSE(playerClient->getActive());
}

TEST_CASE_METHOD(
    TestPlayerClient,
    "Player client joins again with its session id when the room forgot its connection",
    "[PlayerClient][testKickExpired]")
{
    // the room does not know the connection of the player any more
    getPlaying();
    const std::vector<uint8_t> firstSessionId = getJoinedSessionId();
    router.clear();
    const ArenaMessages::KickMessage kickMessage(ArenaDefinitions::KickReasonType::EXPIRED,
                                                 "the session is unknown, join again");
    router.reply(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::KICK),
                 0,
                 kickMessage.getBytes());

    // the client rejoins with the same session id and gets its seat back
    REQUIRE(runUntil([this]() {
        return router.getCount(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST) >= 1;
    }));
    REQUIRE(playerClient->getClientStateType() == ArenaDefinitions::ClientStateType::REJOINING);
    REQUIRE(TestSupport::getHexText(getJoinedSessionId())
            == TestSupport::getHexText(firstSessionId));
    answerJoin(ArenaDefinitions::ArenaStatusType::RESUMED, 130, true);
    REQUIRE(runUntilState(ArenaDefinitions::ClientStateType::PLAYING));
    REQUIRE(playerClient->getPlayerStatistics().rejoinCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client sends one input for each tick with rising sequence and tick",
                 "[PlayerClient][testInput]")
{
    // twenty ticks of the clock after the seat, the room sends the keyframe of each tick
    getPlaying(100);
    router.clear();
    playerClient->setInputFlags(ArenaDefinitions::INPUT_RIGHT);
    for (size_t index = 0; index < 20; ++index) {
        step(ArenaSettings::TICK_PERIOD_MSEC);
        sendKeyframe(playerClient->getEstimatedTick(mockClock.getTime()),
                     0,
                     std::vector<ArenaMessages::EntityState>());
    }

    // every input is for a later tick than the one before and carries the next sequence
    const std::vector<Envelope::Envelope> inputs = router.getEnvelopes(
        ArenaDefinitions::ArenaMessageType::INPUT);
    REQUIRE(inputs.size() >= static_cast<size_t>(15));
    REQUIRE(inputs.size() <= static_cast<size_t>(25));
    uint64_t lastTick = 0;
    uint64_t lastSequence = ArenaMessages::InputMessage(inputs.at(0).getBody().data(),
                                                        inputs.at(0).getBody().size())
                                .getSequence()
                            - 1;
    for (size_t index = 0; index < inputs.size(); ++index) {
        const ArenaMessages::InputMessage inputMessage(inputs.at(index).getBody().data(),
                                                       inputs.at(index).getBody().size());
        REQUIRE(inputMessage.getValid());
        REQUIRE(inputMessage.getTick() > lastTick);
        REQUIRE(inputMessage.getSequence() == lastSequence + 1);
        REQUIRE(inputMessage.getInputFlags() == ArenaDefinitions::INPUT_RIGHT);
        lastTick = inputMessage.getTick();
        lastSequence = inputMessage.getSequence();
    }
    REQUIRE(playerClient->getPlayerStatistics().sentInputCount >= inputs.size());
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client sends nothing by itself without automatic input",
                 "[PlayerClient][testInput]")
{
    // an input for a chosen tick goes out, the clock alone sends none
    playerConfiguration.automaticInput = false;
    getPlaying(100);
    router.clear();
    for (size_t index = 0; index < 10; ++index) {
        step(ArenaSettings::TICK_PERIOD_MSEC);
    }
    REQUIRE(router.getCount(ArenaDefinitions::ArenaMessageType::INPUT) == static_cast<size_t>(0));
    REQUIRE(playerClient->sendInputForTick(500, ArenaDefinitions::INPUT_FIRE));
    router.receiveAll();
    REQUIRE(TestSupport::waitFor(
        [this]() { return router.getCount(ArenaDefinitions::ArenaMessageType::INPUT) == 1; }));
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client sends no input beyond the lead window of the newest snapshot",
                 "[PlayerClient][testInput]")
{
    // a room that sends no snapshot for twenty ticks gets inputs up to its lead window only
    getPlaying(100);
    router.clear();
    for (size_t index = 0; index < 20; ++index) {
        step(ArenaSettings::TICK_PERIOD_MSEC);
    }
    std::vector<Envelope::Envelope> inputs = router.getEnvelopes(
        ArenaDefinitions::ArenaMessageType::INPUT);
    REQUIRE_FALSE(inputs.empty());
    const ArenaMessages::InputMessage lastInput(inputs.back().getBody().data(),
                                                inputs.back().getBody().size());
    REQUIRE(lastInput.getTick()
            == 100 + static_cast<uint64_t>(ArenaSettings::MAXIMUM_INPUT_LEAD_TICKS));

    // the snapshot of a later tick lets the inputs go on
    sendKeyframe(105, 0, std::vector<ArenaMessages::EntityState>());
    step(ArenaSettings::TICK_PERIOD_MSEC);
    inputs = router.getEnvelopes(ArenaDefinitions::ArenaMessageType::INPUT);
    const ArenaMessages::InputMessage nextInput(inputs.back().getBody().data(),
                                                inputs.back().getBody().size());
    REQUIRE(nextInput.getTick() > lastInput.getTick());
    REQUIRE(nextInput.getTick()
            <= 105 + static_cast<uint64_t>(ArenaSettings::MAXIMUM_INPUT_LEAD_TICKS));
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client sends a heartbeat when it has sent nothing for a period",
                 "[PlayerClient][testHeartbeat]")
{
    // no automatic input, so only the heartbeat keeps the session alive
    playerConfiguration.automaticInput = false;
    getPlaying(100);
    router.clear();
    for (size_t index = 0; index < 8; ++index) {
        step(ArenaSettings::SESSION_HEARTBEAT_PERIOD_MSEC);
    }
    REQUIRE(TestSupport::waitFor([this]() {
        router.receiveAll();
        return router.getReceived().size() >= static_cast<size_t>(2);
    }));
    REQUIRE(router.getReceived().at(0).getMessageType()
            == Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT));
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client asks for a keyframe once per keyframe interval",
                 "[PlayerClient][testNack]")
{
    // a delta against a keyframe that never arrived
    getPlaying(100);
    router.clear();
    const ArenaMessages::DeltaMessage deltaMessage(110,
                                                   100,
                                                   0,
                                                   std::vector<ArenaMessages::EntityChange>());
    router.reply(ArenaDefinitions::fromArenaMessageType(
                     ArenaDefinitions::ArenaMessageType::PLAYER_DELTA),
                 0,
                 deltaMessage.getBytes());
    REQUIRE(TestSupport::waitFor([this]() {
        step(0ms);
        return playerClient->getPlayerStatistics().nackCount == 1;
    }));
    const std::vector<Envelope::Envelope> nacks = router.getEnvelopes(
        ArenaDefinitions::ArenaMessageType::NACK);
    REQUIRE(nacks.size() == static_cast<size_t>(1));
    const ArenaMessages::NackMessage nackMessage(nacks.at(0).getBody().data(),
                                                 nacks.at(0).getBody().size());
    REQUIRE(nackMessage.getValid());
    REQUIRE(nackMessage.getChannelType() == ArenaDefinitions::ChannelType::PLAYER);

    // more deltas inside the interval send no second NACK
    for (size_t index = 0; index < 3; ++index) {
        router.reply(ArenaDefinitions::fromArenaMessageType(
                         ArenaDefinitions::ArenaMessageType::PLAYER_DELTA),
                     0,
                     deltaMessage.getBytes());
        step(ArenaSettings::TICK_PERIOD_MSEC);
    }
    REQUIRE(playerClient->getPlayerStatistics().nackCount == static_cast<uint64_t>(1));

    // after the interval the next delta asks again
    mockClock.advanceTime(ArenaSettings::TICK_PERIOD_MSEC * ArenaSettings::KEYFRAME_INTERVAL_TICKS);
    router.reply(ArenaDefinitions::fromArenaMessageType(
                     ArenaDefinitions::ArenaMessageType::PLAYER_DELTA),
                 0,
                 deltaMessage.getBytes());
    REQUIRE(TestSupport::waitFor([this]() {
        step(0ms);
        return playerClient->getPlayerStatistics().nackCount == 2;
    }));
}

TEST_CASE_METHOD(
    TestPlayerClient,
    "Player client counts a correction only when the room moved the player far from the prediction",
    "[PlayerClient][testReconciliation]")
{
    // the first keyframe places the player, it is no correction
    getPlaying(100);
    sendKeyframe(100, 0, {getStateAtCell(3, 10, 9)});
    REQUIRE(playerClient->getPlayerStatistics().correctionCount == static_cast<uint64_t>(0));
    World::Entity ownEntity;
    REQUIRE(playerClient->getOwnEntity(ownEntity));

    // a keyframe at the same place after the inputs is no correction either
    sendKeyframe(101, 0, {getStateAtCell(3, 10, 9)});
    REQUIRE(playerClient->getPlayerStatistics().correctionCount == static_cast<uint64_t>(0));

    // the room puts the player five cells away: the client follows and counts it
    sendKeyframe(102, 0, {getStateAtCell(3, 15, 9)});
    REQUIRE(playerClient->getPlayerStatistics().correctionCount == static_cast<uint64_t>(1));
    REQUIRE(playerClient->getPlayerStatistics().correctionDistance
            > ArenaSettings::RECONCILIATION_TOLERANCE);
    REQUIRE(playerClient->getOwnEntity(ownEntity));
    REQUIRE(ownEntity.positionX / ArenaSettings::CELL_SIZE == 15);
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client does not reconcile with a snapshot older than the newest one",
                 "[PlayerClient][testReconciliation]")
{
    // the newest snapshot puts the player at column 15, a late one of an older tick at column 10
    playerConfiguration.prediction = false;
    getPlaying(100);
    sendKeyframe(104, 0, {getStateAtCell(3, 15, 9)});
    const ArenaMessages::KeyframeMessage lateMessage(102, 0, {getStateAtCell(3, 10, 9)});
    router.reply(ArenaDefinitions::fromArenaMessageType(
                     ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME),
                 0,
                 lateMessage.getBytes());
    REQUIRE(TestSupport::waitFor([this]() {
        step(0ms);
        return playerClient->getPlayerStatistics().keyframeCount == 2;
    }));

    // the player stays where the newest snapshot put it
    World::Entity ownEntity;
    REQUIRE(playerClient->getOwnEntity(ownEntity));
    REQUIRE(ownEntity.positionX / ArenaSettings::CELL_SIZE == 15);
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client without prediction draws the player where the room put it",
                 "[PlayerClient][testReconciliation]")
{
    // inputs do not move the player
    playerConfiguration.prediction = false;
    getPlaying(100);
    sendKeyframe(100, 0, {getStateAtCell(3, 10, 9)});
    playerClient->setInputFlags(ArenaDefinitions::INPUT_RIGHT);
    for (size_t index = 0; index < 6; ++index) {
        step(ArenaSettings::TICK_PERIOD_MSEC);
    }
    World::Entity ownEntity;
    REQUIRE(playerClient->getOwnEntity(ownEntity));
    REQUIRE(ownEntity.positionX / ArenaSettings::CELL_SIZE == 10);
    REQUIRE(playerClient->getPlayerStatistics().correctionCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client with prediction moves the player at once with its inputs",
                 "[PlayerClient][testReconciliation]")
{
    // inputs move the predicted player east
    getPlaying(100);
    sendKeyframe(100, 0, {getStateAtCell(3, 10, 9)});
    World::Entity before;
    REQUIRE(playerClient->getOwnEntity(before));
    playerClient->setInputFlags(ArenaDefinitions::INPUT_RIGHT);
    for (size_t index = 0; index < 6; ++index) {
        step(ArenaSettings::TICK_PERIOD_MSEC);
    }
    World::Entity after;
    REQUIRE(playerClient->getOwnEntity(after));
    REQUIRE(after.positionX > before.positionX);
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client draws the others between two snapshots 100 ms in the past",
                 "[PlayerClient][testInterpolation]")
{
    // the other player moves from cell 10 to cell 12 between the ticks 100 and 102
    getPlaying(100);
    sendKeyframe(100, 0, {getStateAtCell(3, 5, 5), getStateAtCell(7, 10, 9)});
    mockClock.advanceTime(2 * ArenaSettings::TICK_PERIOD_MSEC);
    sendKeyframe(102, 0, {getStateAtCell(3, 5, 5), getStateAtCell(7, 12, 9)});
    const std::chrono::milliseconds joinTime = 1000ms;
    const int64_t period = ArenaSettings::TICK_PERIOD_MSEC.count();

    // render time of tick 101 is the room time minus the delay
    const std::chrono::milliseconds midTime
        = joinTime
          + std::chrono::milliseconds(period + ArenaSettings::INTERPOLATION_DELAY_MSEC.count());
    const std::vector<ArenaMessages::EntityState> mixedStates = playerClient->getRenderedStates(
        midTime);
    ArenaMessages::EntityState other;
    for (size_t index = 0; index < mixedStates.size(); ++index) {
        if (mixedStates.at(index).entityId == static_cast<uint64_t>(7)) {
            other = mixedStates.at(index);
        }
    }
    const int32_t middle = ArenaMessages::getPosition(other.positionX) / ArenaSettings::CELL_SIZE;
    REQUIRE(middle == 11);

    // a render time before the oldest snapshot shows the oldest one
    const std::vector<ArenaMessages::EntityState> oldStates = playerClient->getRenderedStates(
        joinTime);
    for (size_t index = 0; index < oldStates.size(); ++index) {
        if (oldStates.at(index).entityId == static_cast<uint64_t>(7)) {
            REQUIRE(ArenaMessages::getPosition(oldStates.at(index).positionX)
                        / ArenaSettings::CELL_SIZE
                    == 10);
        }
    }

    // a render time long after the newest snapshot extrapolates one tick at most
    const std::vector<ArenaMessages::EntityState> lateStates = playerClient->getRenderedStates(
        joinTime + 10s);
    for (size_t index = 0; index < lateStates.size(); ++index) {
        if (lateStates.at(index).entityId == static_cast<uint64_t>(7)) {
            REQUIRE(ArenaMessages::getPosition(lateStates.at(index).positionX)
                        / ArenaSettings::CELL_SIZE
                    <= 13);
        }
    }
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client draws the newest snapshot without interpolation",
                 "[PlayerClient][testInterpolation]")
{
    // the newest state shows at any time
    playerConfiguration.interpolation = false;
    getPlaying(100);
    sendKeyframe(100, 0, {getStateAtCell(3, 5, 5), getStateAtCell(7, 10, 9)});
    mockClock.advanceTime(2 * ArenaSettings::TICK_PERIOD_MSEC);
    sendKeyframe(102, 0, {getStateAtCell(3, 5, 5), getStateAtCell(7, 12, 9)});
    const std::vector<ArenaMessages::EntityState> states = playerClient->getRenderedStates(
        mockClock.getTime());
    for (size_t index = 0; index < states.size(); ++index) {
        if (states.at(index).entityId == static_cast<uint64_t>(7)) {
            REQUIRE(ArenaMessages::getPosition(states.at(index).positionX) / ArenaSettings::CELL_SIZE
                    == 12);
        }
    }
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client gives up after five attempts and reports them",
                 "[PlayerClient][testGiveUp]")
{
    // the room never answers
    createClient();
    REQUIRE(playerClient->start());
    REQUIRE(runUntilState(ArenaDefinitions::ClientStateType::GAVE_UP, 100ms));

    // the report counts the attempts and names the endpoint
    RetryReport::RetryReport retryReport;
    REQUIRE(playerClient->getRetryReport(retryReport));
    REQUIRE(retryReport.attemptCount == Settings::MAXIMUM_RETRY_COUNT + static_cast<uint64_t>(1));
    REQUIRE(retryReport.lastRequestStatusType == Definitions::RequestStatusType::EXHAUSTED);
    REQUIRE(retryReport.waitedTime > Settings::REQUEST_TIMEOUT_MSEC);
    REQUIRE_FALSE(retryReport.endpoints.empty());
    REQUIRE(retryReport.endpoints.at(0) == router.getEndpoint());
    REQUIRE(TestSupport::waitFor([this]() {
        return router.getCount(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST) >= 5;
    }));
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client gives up after the room stops and reports the attempts",
                 "[PlayerClient][testGiveUp]")
{
    // the room stops answering a client that plays
    getPlaying(100);
    router.clear();
    mockClock.advanceTime(ArenaSettings::SESSION_TIMEOUT_MSEC);
    REQUIRE_FALSE(playerClient->runOnce(0ms) == Poller::PollStatusType::FAILED);
    REQUIRE(playerClient->getClientStateType() == ArenaDefinitions::ClientStateType::REJOINING);
    REQUIRE(runUntilState(ArenaDefinitions::ClientStateType::GAVE_UP, 100ms));

    // the report counts every attempt of the rejoin
    RetryReport::RetryReport retryReport;
    REQUIRE(playerClient->getRetryReport(retryReport));
    REQUIRE(retryReport.attemptCount == Settings::MAXIMUM_RETRY_COUNT + static_cast<uint64_t>(1));
    REQUIRE(retryReport.lastRequestStatusType == Definitions::RequestStatusType::EXHAUSTED);
    REQUIRE(retryReport.endpoints.size() == retryReport.attemptCount);
    REQUIRE_FALSE(playerClient->getActive());
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client resumes its seat with the same session id after silence",
                 "[PlayerClient][testRejoin]")
{
    // the room falls silent for the session timeout
    getPlaying(100);
    const std::string firstIdentity = router.getIdentity();
    const std::vector<uint8_t> firstSessionId = getJoinedSessionId();
    router.clear();
    mockClock.advanceTime(ArenaSettings::SESSION_TIMEOUT_MSEC);
    REQUIRE_FALSE(playerClient->runOnce(0ms) == Poller::PollStatusType::FAILED);
    REQUIRE(playerClient->getClientStateType() == ArenaDefinitions::ClientStateType::REJOINING);

    // the first attempt is a join on a new connection with the same session id
    REQUIRE(TestSupport::waitFor([this]() {
        return router.getCount(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST) >= 1;
    }));
    REQUIRE_FALSE(router.getIdentity() == firstIdentity);
    REQUIRE(TestSupport::getHexText(getJoinedSessionId())
            == TestSupport::getHexText(firstSessionId));

    // the room hands the seat back
    answerJoin(ArenaDefinitions::ArenaStatusType::RESUMED, 130, true);
    REQUIRE(runUntilState(ArenaDefinitions::ClientStateType::PLAYING));
    REQUIRE(playerClient->getPlayerStatistics().rejoinCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client draws frame lines with the map and the overlay",
                 "[PlayerClient][testFrame]")
{
    // twenty map rows, the status and the network line
    getPlaying(100);
    sendKeyframe(100, 0, {getStateAtCell(3, 10, 9)});
    const std::vector<std::string> lines = playerClient->getFrameLines();
    REQUIRE(lines.size() >= static_cast<size_t>(22));
    REQUIRE(lines.at(0) == std::string(60, '#'));
    REQUIRE(lines.at(9).at(10) == '@');
    REQUIRE(lines.at(20).find("playing room 5") == static_cast<size_t>(0));
}

TEST_CASE_METHOD(
    TestPlayerClient,
    "Player client writes a trace with the true, received, predicted and rendered positions",
    "[PlayerClient][testTrace]")
{
    // a trace file in the working directory
    std::string tracePath = TestSupport::getUniqueInprocEndpoint("trace");
    tracePath = tracePath.substr(tracePath.find("//") + 2) + ".csv";
    playerConfiguration.tracePath = tracePath;
    getPlaying(100);
    sendKeyframe(100, 0, {getStateAtCell(3, 10, 9), getStateAtCell(7, 12, 9)});
    for (size_t index = 0; index < 5; ++index) {
        step(ArenaSettings::RENDER_PERIOD_MSEC);
    }
    playerClient->close();

    // read it back
    std::ifstream stream(tracePath);
    std::stringstream buffer;
    buffer << stream.rdbuf();
    const std::string text = buffer.str();
    stream.close();
    REQUIRE(std::remove(tracePath.c_str()) == 0);
    REQUIRE(text.find("time_ms,kind,entity,tick,x,y\n") == static_cast<size_t>(0));
    REQUIRE_FALSE(text.find(",true,") == std::string::npos);
    REQUIRE_FALSE(text.find(",received,") == std::string::npos);
    REQUIRE_FALSE(text.find(",predicted,") == std::string::npos);
    REQUIRE_FALSE(text.find(",rendered,") == std::string::npos);
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client leaves the room and tells it",
                 "[PlayerClient][testLeave]")
{
    // the leave goes out once and ends the session
    getPlaying(100);
    router.clear();
    playerClient->leave();
    REQUIRE(playerClient->getClientStateType() == ArenaDefinitions::ClientStateType::LEFT);
    REQUIRE(TestSupport::waitFor(
        [this]() { return router.getCount(ArenaDefinitions::ArenaMessageType::LEAVE) == 1; }));
    playerClient->leave();
    REQUIRE(playerClient->getClientStateType() == ArenaDefinitions::ClientStateType::LEFT);
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client follows a real room, moves with its inputs and leaves",
                 "[PlayerClient][testRealRoom]")
{
    // a real node, one client that walks east
    startServer();
    std::unique_ptr<PlayerClient::PlayerClient> client = getRealClient("ada", playerConfiguration);
    REQUIRE(client->start());
    REQUIRE(runRealUntil(*client, [&client]() {
        return client->getClientStateType() == ArenaDefinitions::ClientStateType::PLAYING;
    }));
    REQUIRE(runRealUntil(*client, [&client]() {
        World::Entity startEntity;
        return client->getOwnEntity(startEntity);
    }));
    World::Entity startEntity;
    REQUIRE(client->getOwnEntity(startEntity));
    client->setInputFlags(ArenaDefinitions::INPUT_RIGHT);
    REQUIRE(runRealUntil(*client, [&client]() {
        return client->getPlayerStatistics().acknowledgedSequence >= 20
               && client->getPlayerStatistics().keyframeCount >= 2
               && client->getPlayerStatistics().deltaCount >= 2;
    }));

    // the room acknowledged the inputs and moved the own player east
    World::Entity ownEntity;
    REQUIRE(client->getOwnEntity(ownEntity));
    REQUIRE(ownEntity.entityId == client->getPlayerStatistics().entityId);
    CAPTURE(startEntity.positionX, ownEntity.positionX);
    REQUIRE(ownEntity.positionX > startEntity.positionX);
    client->leave();
    REQUIRE(client->getClientStateType() == ArenaDefinitions::ClientStateType::LEFT);
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client follows the public pickups of the room topic",
                 "[PlayerClient][testRealRoom]")
{
    // the room topic reaches the client through its subscription
    startServer();
    std::unique_ptr<PlayerClient::PlayerClient> client = getRealClient("ada", playerConfiguration);
    REQUIRE(client->start());
    REQUIRE(runRealUntil(*client, [&client]() {
        return client->getClientStateType() == ArenaDefinitions::ClientStateType::PLAYING;
    }));
    REQUIRE(runRealUntil(*client, [&client]() {
        const std::vector<ArenaMessages::EntityState> states = client->getRenderedStates(
            client->getPlayerStatistics().serverTick > 0 ? std::chrono::milliseconds(1000)
                                                         : std::chrono::milliseconds(0));
        return std::any_of(states.cbegin(),
                           states.cend(),
                           [](const ArenaMessages::EntityState &entityState) {
                               // entity must be a pickup
                               return entityState.entityKindType
                                      == ArenaDefinitions::EntityKindType::PICKUP;
                           });
    }));
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client ends refused when a real room is full",
                 "[PlayerClient][testRealRoom]")
{
    // one room of one seat on a node of one room
    roomNodeConfiguration.roomCapacity = 1;
    roomNodeConfiguration.maximumRoomCount = 1;
    startServer();
    std::unique_ptr<PlayerClient::PlayerClient> first = getRealClient("ada", playerConfiguration);
    std::unique_ptr<PlayerClient::PlayerClient> second = getRealClient("bob", playerConfiguration);
    REQUIRE(first->start());
    REQUIRE(runRealUntil(*first, [&first]() {
        return first->getClientStateType() == ArenaDefinitions::ClientStateType::PLAYING;
    }));
    REQUIRE(second->start());
    REQUIRE(runRealUntil(*second, [&second]() {
        return second->getClientStateType() == ArenaDefinitions::ClientStateType::REFUSED;
    }));
    REQUIRE_FALSE(second->getPlayerStatistics().arenaStatusType
                  == ArenaDefinitions::ArenaStatusType::ACCEPTED);
    first->leave();
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client ends kicked when it floods a real room with inputs for the future",
                 "[PlayerClient][testRealRoom]")
{
    // inputs far beyond the lead window are rejected until the room kicks
    playerConfiguration.automaticInput = false;
    startServer();
    std::unique_ptr<PlayerClient::PlayerClient> client = getRealClient("eve", playerConfiguration);
    REQUIRE(client->start());
    REQUIRE(runRealUntil(*client, [&client]() {
        return client->getClientStateType() == ArenaDefinitions::ClientStateType::PLAYING;
    }));
    REQUIRE(runRealUntil(*client, [&client]() {
        if (client->getClientStateType() == ArenaDefinitions::ClientStateType::PLAYING) {
            const uint64_t tick = client->getEstimatedTick(std::chrono::milliseconds(0));
            [[maybe_unused]] const bool sent
                = client->sendInputForTick(tick + ArenaSettings::MAXIMUM_INPUT_LEAD_TICKS + 50,
                                           ArenaDefinitions::INPUT_RIGHT);
        }
        return client->getClientStateType() == ArenaDefinitions::ClientStateType::KICKED;
    }));
    REQUIRE(client->getPlayerStatistics().kickReasonType
            == ArenaDefinitions::KickReasonType::CHEATING);
}

TEST_CASE_METHOD(
    TestPlayerClient,
    "Player client asks the lobby for a room and again with the previous room after a loss",
    "[PlayerClient][testLobby]")
{
    // the lobby is a second mock ROUTER, the room is the first one
    MockRouter lobby(context);
    REQUIRE(lobby.open());
    playerConfiguration.roomEndpoint.clear();
    playerConfiguration.lobbyEndpoint = lobby.getEndpoint();
    createClient();
    REQUIRE(playerClient->start());
    REQUIRE(playerClient->getClientStateType() == ArenaDefinitions::ClientStateType::MATCHING);
    REQUIRE(TestSupport::waitFor([&lobby]() {
        return lobby.getCount(ArenaDefinitions::ArenaMessageType::MATCH_REQUEST)
               == static_cast<uint64_t>(1);
    }));

    // the lobby sends the client to the room
    const std::vector<Envelope::Envelope> requests = lobby.getEnvelopes(
        ArenaDefinitions::ArenaMessageType::MATCH_REQUEST);
    const ArenaMessages::MatchRequest firstRequest(requests.at(0).getBody().data(),
                                                   requests.at(0).getBody().size());
    REQUIRE(firstRequest.getValid());
    REQUIRE(firstRequest.getName() == "ada");
    REQUIRE(firstRequest.getPreviousRoomId() == static_cast<uint64_t>(0));
    ArenaMessages::MatchResult matchResult;
    matchResult.arenaStatusType = ArenaDefinitions::ArenaStatusType::ACCEPTED;
    matchResult.roomId = 5;
    matchResult.nodeId = 1;
    matchResult.commandEndpoint = router.getEndpoint();
    matchResult.snapshotEndpoint = getSnapshotEndpoint();
    const ArenaMessages::MatchResponse matchResponse(matchResult);
    lobby.reply(ArenaDefinitions::fromArenaMessageType(
                    ArenaDefinitions::ArenaMessageType::MATCH_RESPONSE),
                requests.at(0).getRequestId(),
                matchResponse.getBytes());
    REQUIRE(TestSupport::waitFor([this]() {
        step(10ms);
        return router.getCount(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST)
               >= static_cast<uint64_t>(1);
    }));
    answerJoin(ArenaDefinitions::ArenaStatusType::ACCEPTED, 100);
    REQUIRE(runUntilState(ArenaDefinitions::ClientStateType::PLAYING));

    // the room falls silent: the first attempt resumes, the second one asks the lobby with the room
    mockClock.advanceTime(ArenaSettings::SESSION_TIMEOUT_MSEC);
    REQUIRE_FALSE(playerClient->runOnce(0ms) == Poller::PollStatusType::FAILED);
    REQUIRE(playerClient->getClientStateType() == ArenaDefinitions::ClientStateType::REJOINING);
    REQUIRE(runUntil(
        [&lobby]() {
            return lobby.getCount(ArenaDefinitions::ArenaMessageType::MATCH_REQUEST)
                   >= static_cast<uint64_t>(2);
        },
        50ms));
    const std::vector<Envelope::Envelope> secondRequests = lobby.getEnvelopes(
        ArenaDefinitions::ArenaMessageType::MATCH_REQUEST);
    const ArenaMessages::MatchRequest secondRequest(secondRequests.back().getBody().data(),
                                                    secondRequests.back().getBody().size());
    REQUIRE(secondRequest.getPreviousRoomId() == static_cast<uint64_t>(5));
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client asks the lobby at once when its room closes",
                 "[PlayerClient][testLobby]")
{
    // a client of the lobby plays in room 5
    MockRouter lobby(context);
    REQUIRE(lobby.open());
    getPlayingThroughLobby(lobby);

    // the room node stops and kicks its players
    const ArenaMessages::KickMessage kickMessage(ArenaDefinitions::KickReasonType::ROOM_CLOSED,
                                                 "the room node stops");
    router.reply(ArenaDefinitions::fromArenaMessageType(ArenaDefinitions::ArenaMessageType::KICK),
                 0,
                 kickMessage.getBytes());
    REQUIRE(runUntilState(ArenaDefinitions::ClientStateType::REJOINING));

    // the first attempt is a match request with the room that closed
    REQUIRE(TestSupport::waitFor([&lobby]() {
        return lobby.getCount(ArenaDefinitions::ArenaMessageType::MATCH_REQUEST)
               == static_cast<uint64_t>(2);
    }));
    const std::vector<Envelope::Envelope> requests = lobby.getEnvelopes(
        ArenaDefinitions::ArenaMessageType::MATCH_REQUEST);
    const ArenaMessages::MatchRequest matchRequest(requests.back().getBody().data(),
                                                   requests.back().getBody().size());
    REQUIRE(matchRequest.getPreviousRoomId() == static_cast<uint64_t>(5));

    // the new room seats the player again
    router.clear();
    answerMatch(lobby);
    REQUIRE(runUntil([this]() {
        return router.getCount(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST)
               >= static_cast<uint64_t>(1);
    }));
    answerJoin(ArenaDefinitions::ArenaStatusType::ACCEPTED, 300);
    REQUIRE(runUntilState(ArenaDefinitions::ClientStateType::PLAYING));
    REQUIRE(playerClient->getPlayerStatistics().rejoinCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestPlayerClient,
                 "Player client asks the lobby for a new ticket when the room refuses its ticket",
                 "[PlayerClient][testLobby]")
{
    // the lobby sends the client to the room
    MockRouter lobby(context);
    REQUIRE(lobby.open());
    playerConfiguration.roomEndpoint.clear();
    playerConfiguration.lobbyEndpoint = lobby.getEndpoint();
    createClient();
    REQUIRE(playerClient->start());
    REQUIRE(TestSupport::waitFor([&lobby]() {
        return lobby.getCount(ArenaDefinitions::ArenaMessageType::MATCH_REQUEST)
               == static_cast<uint64_t>(1);
    }));
    answerMatch(lobby);
    REQUIRE(runUntil([this]() {
        return router.getCount(ArenaDefinitions::ArenaMessageType::JOIN_REQUEST)
               >= static_cast<uint64_t>(1);
    }));

    // the ticket expired on the way, so the client goes back to the lobby and stays in the join
    answerJoin(ArenaDefinitions::ArenaStatusType::TICKET_EXPIRED);
    REQUIRE(runUntil(
        [&lobby]() {
            return lobby.getCount(ArenaDefinitions::ArenaMessageType::MATCH_REQUEST)
                   == static_cast<uint64_t>(2);
        },
        50ms));
    REQUIRE(playerClient->getClientStateType() == ArenaDefinitions::ClientStateType::JOINING);
    REQUIRE(playerClient->getActive());
}
