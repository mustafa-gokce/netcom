#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iomanip>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaMessages.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/BotClient.h"
#include "../apps/arena/include/ReplayPlayer.h"
#include "../apps/arena/include/Room.h"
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

class MockRoom final
{
public:
    /*
     * ROUTER of the tests that plays a room: it answers every join with a seat and keeps the inputs it receives.
     */
    explicit MockRoom(Context::Context &context)
        : socket(context, Definitions::SocketType::ROUTER, "mock room")
        , endpoint(TestSupport::getUniqueInprocEndpoint("bot-client-room"))
        , answering(true)
        , inputFlags()
        , joinCount(0)
    {}
    ~MockRoom() = default;

    // delete copy constructor and copy assignment operator
    MockRoom(const MockRoom &) = delete;
    MockRoom &operator=(const MockRoom &) = delete;

    // delete move constructor and move assignment operator
    MockRoom(MockRoom &&) = delete;
    MockRoom &operator=(MockRoom &&) = delete;

public:
    /*
     * Bind the ROUTER to its endpoint.
     */
    [[nodiscard]] bool open(const bool answering)
    {
        // bind
        this->answering = answering;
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
     * Get the flags of the inputs in the order of their arrival.
     */
    [[nodiscard]] const std::vector<uint8_t> &getInputFlags() const
    {
        // expose the flags
        return this->inputFlags;
    }

    /*
     * Get the joins that arrived.
     */
    [[nodiscard]] size_t getJoinCount() const
    {
        // expose the count
        return this->joinCount;
    }

    /*
     * Receive every waiting message, answer the joins, keep the flags of the inputs and acknowledge each with a keyframe.
     */
    void serve()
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
            const std::vector<uint8_t> &body = envelope.getBody();
            if (envelope.getMessageType()
                == ArenaDefinitions::fromArenaMessageType(
                    ArenaDefinitions::ArenaMessageType::INPUT)) {
                const ArenaMessages::InputMessage inputMessage(body.data(), body.size());
                this->inputFlags.push_back(inputMessage.getInputFlags());
                this->acknowledge(frames.at(0), inputMessage);
            } else if (envelope.getMessageType()
                       == ArenaDefinitions::fromArenaMessageType(
                           ArenaDefinitions::ArenaMessageType::JOIN_REQUEST)) {
                ++this->joinCount;
                if (this->answering) {
                    this->answer(frames.at(0), envelope.getRequestId());
                }
            }
        }
    }

private:
    /*
     * Answer an input with the keyframe of its tick, as a room does each tick.
     */
    void acknowledge(const zmq::message_t &identity, const ArenaMessages::InputMessage &inputMessage)
    {
        // the keyframe holds no entity, its tick moves the lead window of the bot
        const ArenaMessages::KeyframeMessage keyframeMessage(inputMessage.getTick(),
                                                             inputMessage.getSequence(),
                                                             {});
        const Envelope::Envelope envelope(ArenaDefinitions::fromArenaMessageType(
                                              ArenaDefinitions::ArenaMessageType::PLAYER_KEYFRAME),
                                          0,
                                          1700000000000ms,
                                          keyframeMessage.getBytes());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(identity.data(), identity.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(this->socket.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

    /*
     * Answer a join with a seat in room 5 at tick 100.
     */
    void answer(const zmq::message_t &identity, const uint64_t requestId)
    {
        // seat of the player
        ArenaMessages::JoinResult joinResult;
        joinResult.arenaStatusType = ArenaDefinitions::ArenaStatusType::ACCEPTED;
        joinResult.roomId = 5;
        joinResult.entityId = 3;
        joinResult.tick = 100;
        joinResult.tickPeriod = ArenaSettings::TICK_PERIOD_MSEC;
        joinResult.seed = 1;
        const ArenaMessages::JoinResponse joinResponse(joinResult);
        const Envelope::Envelope envelope(ArenaDefinitions::fromArenaMessageType(
                                              ArenaDefinitions::ArenaMessageType::JOIN_RESPONSE),
                                          requestId,
                                          1700000000000ms,
                                          joinResponse.getBytes());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(identity.data(), identity.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(this->socket.send(frames, true) == Definitions::SocketStatusType::SENT);
    }

private:
    Socket::Socket socket;           // ROUTER of the test
    std::string endpoint;            // in-process endpoint
    bool answering;                  // seats every join
    std::vector<uint8_t> inputFlags; // flags of the inputs
    size_t joinCount;                // joins that arrived
};

} // namespace

class TestBotClient
{
public:
    /*
     * Bot client test fixture.
     */
    TestBotClient()
        : context()
        , mockClock(1000ms, 1700000000000ms)
        , nodeClock(1000ms, 1700000000000ms)
        , roomNodeConfiguration()
        , roomServer(nullptr)
    {
        // node of the real room tests
        this->roomNodeConfiguration.nodeId = 1;
        this->roomNodeConfiguration.commandEndpoint = TestSupport::getUniqueInprocEndpoint(
            "bot-command");
        this->roomNodeConfiguration.snapshotEndpoint = TestSupport::getUniqueInprocEndpoint(
            "bot-snapshot");
        this->roomNodeConfiguration.spectatorEndpoint = TestSupport::getUniqueInprocEndpoint(
            "bot-spectator");
        this->roomNodeConfiguration.advertisedAddress = "127.0.0.1";
        this->roomNodeConfiguration.seed = 11;
        this->roomNodeConfiguration.roomCapacity = 4;
        this->roomNodeConfiguration.maximumRoomCount = 2;
    }
    ~TestBotClient()
    {
        // close the node before the context goes
        this->roomServer.reset(nullptr);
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
    }

    /*
     * Get the configuration of a bot of a behaviour that joins the endpoint.
     */
    [[nodiscard]] static BotClient::BotConfiguration getConfiguration(
        const ArenaDefinitions::BotBehaviourType botBehaviourType,
        const std::string &endpoint,
        const uint32_t seed)
    {
        // a bot has no terminal and no key directory
        BotClient::BotConfiguration botConfiguration;
        botConfiguration.botBehaviourType = botBehaviourType;
        botConfiguration.seed = seed;
        botConfiguration.playerConfiguration.roomEndpoint = endpoint;
        botConfiguration.playerConfiguration.seed = seed;
        return botConfiguration;
    }

    /*
     * Run a bot on the mock clock against the mock room for the ticks and get the flags of its inputs.
     */
    [[nodiscard]] std::vector<uint8_t> getFlagsOfRun(
        const BotClient::BotConfiguration &botConfiguration, const size_t tickCount)
    {
        // a room that seats the bot
        MockRoom mockRoom(context);
        REQUIRE(mockRoom.open(true));
        BotClient::BotConfiguration configuration = botConfiguration;
        configuration.playerConfiguration.roomEndpoint = mockRoom.getEndpoint();
        BotClient::BotClient bot(context, mockClock, "bot-1", configuration);
        REQUIRE(bot.start());
        REQUIRE(TestSupport::waitFor([this, &bot, &mockRoom]() {
            mockClock.advanceTime(1ms);
            REQUIRE_FALSE(bot.runOnce(0ms) == Poller::PollStatusType::FAILED);
            mockRoom.serve();
            return bot.getPlayerClient().getClientStateType()
                   == ArenaDefinitions::ClientStateType::PLAYING;
        }));

        // one tick period at a time
        for (size_t index = 0; index < tickCount; ++index) {
            mockClock.advanceTime(ArenaSettings::TICK_PERIOD_MSEC);
            REQUIRE_FALSE(bot.runOnce(0ms) == Poller::PollStatusType::FAILED);
            mockRoom.serve();
        }
        REQUIRE(TestSupport::waitFor([&mockRoom]() {
            mockRoom.serve();
            return true;
        }));
        return mockRoom.getInputFlags();
    }

    /*
     * Move the clock of the real room by a tick period and let the bot work, until the condition holds.
     */
    [[nodiscard]] bool runRealUntil(BotClient::BotClient &bot,
                                    const std::function<bool()> &condition)
    {
        // bounded by the test wait timeout
        return TestSupport::waitFor([this, &bot, &condition]() {
            if (condition()) {
                return true;
            }
            nodeClock.advanceTime(ArenaSettings::TICK_PERIOD_MSEC);
            REQUIRE_FALSE(bot.runOnce(1ms) == Poller::PollStatusType::FAILED);
            return false;
        });
    }

    /*
     * Get the bytes of a file, empty when it can not be read.
     */
    [[nodiscard]] static std::vector<uint8_t> readFile(const std::string &path)
    {
        // read everything
        std::ifstream stream(path, std::ios::binary);
        return std::vector<uint8_t>((std::istreambuf_iterator<char>(stream)),
                                    std::istreambuf_iterator<char>());
    }

    /*
     * Get the directory of the golden files in the source tree, with the slash at its end.
     */
    [[nodiscard]] static std::string getSourceDirectory()
    {
        // directory of this file
        const std::string sourcePath = __FILE__;
        return sourcePath.substr(0, sourcePath.find_last_of("/\\") + 1) + "test_data/arena/";
    }

    /*
     * Get the bytes of a golden file from the copy next to the executable or from the source tree.
     */
    [[nodiscard]] static std::vector<uint8_t> readGoldenFile(const std::string &name)
    {
        // try the copy that CMake put next to the test executable
        std::vector<uint8_t> content = readFile("tests/test_data/arena/" + name);
        if (!content.empty()) {
            return content;
        }

        // try the source tree
        return readFile(getSourceDirectory() + name);
    }

    /*
     * Get the path of the golden file that exists, the copy next to the executable first.
     */
    [[nodiscard]] static std::string getGoldenPath(const std::string &name)
    {
        // the copy first
        const std::string copyPath = "tests/test_data/arena/" + name;
        if (!readFile(copyPath).empty()) {
            return copyPath;
        }
        return getSourceDirectory() + name;
    }

    /*
     * Play the match of the golden file into the working directory and get the bytes of its replay, empty on failure.
     * Three bots walk and fire by their scripts for 600 ticks of a room of the seed, one of them leaves at the tick 300.
     * Every wall time is fixed, so the bytes are the same on every run: the seed 7 makes the golden file.
     */
    [[nodiscard]] static std::vector<uint8_t> getGoldenMatchBytes(const uint64_t seed)
    {
        // the replay of this room id must not exist yet
        static constexpr uint32_t roomId = 9001;
        static constexpr size_t tickCount = 600;
        static constexpr size_t leaveTick = 300;
        const std::chrono::milliseconds startWallTime = 1700000000000ms;
        Room::Room room(roomId, seed, 4);
        [[maybe_unused]] const int removed = std::remove(room.getReplayPath().c_str());
        if (!room.startRecording(".", ArenaSettings::TICK_PERIOD_MSEC, startWallTime)) {
            return std::vector<uint8_t>();
        }

        // three players with the scripts of the bots
        static const std::vector<std::string> scripts = {"20 d\n10 s\n20 dw\n10 f\n",
                                                         "15 a\n15 w\n15 -\n25 sf\n",
                                                         "30 wd\n5 f\n10 s\n"};
        std::vector<uint16_t> entityIds;
        std::vector<std::vector<BotClient::ScriptStep>> steps;
        for (size_t index = 0; index < scripts.size(); ++index) {
            uint16_t entityId = 0;
            if (room.addPlayer("golden-" + std::to_string(index), startWallTime, entityId)
                != ArenaDefinitions::ArenaStatusType::ACCEPTED) {
                return std::vector<uint8_t>();
            }
            entityIds.push_back(entityId);
            std::vector<BotClient::ScriptStep> scriptSteps;
            if (!BotClient::readBotScript(scripts.at(index), scriptSteps)) {
                return std::vector<uint8_t>();
            }
            steps.push_back(scriptSteps);
        }

        // every tick takes the input of each player from its repeating script
        std::vector<size_t> stepIndexes(scripts.size(), 0);
        std::vector<uint32_t> ticksLeft(scripts.size(), 0);
        std::vector<uint8_t> flags(scripts.size(), 0);
        std::vector<uint64_t> sequences(scripts.size(), 0);
        std::vector<Room::RoomPacket> roomPackets;
        for (size_t tick = 1; tick <= tickCount; ++tick) {
            const std::chrono::milliseconds wallTime = startWallTime
                                                       + ArenaSettings::TICK_PERIOD_MSEC
                                                             * static_cast<int64_t>(tick);
            for (size_t index = 0; index < entityIds.size(); ++index) {
                // a player that left sends nothing
                if (tick > leaveTick && index == 2) {
                    continue;
                }
                if (ticksLeft.at(index) == 0) {
                    const BotClient::ScriptStep &scriptStep = steps.at(index).at(
                        stepIndexes.at(index));
                    flags.at(index) = scriptStep.inputFlags;
                    ticksLeft.at(index) = scriptStep.tickCount;
                    stepIndexes.at(index) = (stepIndexes.at(index) + 1) % steps.at(index).size();
                }
                --ticksLeft.at(index);
                ++sequences.at(index);
                [[maybe_unused]] const ArenaDefinitions::InputVerdictType verdict
                    = room.addInput(entityIds.at(index),
                                    ArenaMessages::InputMessage(sequences.at(index),
                                                                room.getTick() + 1,
                                                                flags.at(index)));
            }
            if (tick == leaveTick + 1 && !room.removePlayer(entityIds.at(2), wallTime)) {
                return std::vector<uint8_t>();
            }
            roomPackets.clear();
            room.step(wallTime, roomPackets);
        }
        room.close(startWallTime + ArenaSettings::TICK_PERIOD_MSEC * (tickCount + 1));

        // take the bytes and leave no file behind
        const std::string path = room.getReplayPath();
        const std::vector<uint8_t> content = readFile(path);
        REQUIRE(std::remove(path.c_str()) == 0);
        return content;
    }

    /*
     * Get the final checksum of a replay file as the eight digits of a golden checksum file.
     */
    [[nodiscard]] static std::string getChecksumText(const std::string &path)
    {
        // replay the file
        ReplayPlayer::ReplayPlayer replayPlayer;
        ReplayPlayer::ReplayResult replayResult;
        if (!replayPlayer.load(path) || !replayPlayer.play(replayResult)
            || replayResult.mismatchCount != 0) {
            return std::string();
        }
        std::ostringstream stream;
        stream << std::uppercase << std::hex << std::setw(8) << std::setfill('0')
               << replayResult.finalChecksum;
        return stream.str();
    }

    // delete copy and move operators
    TestBotClient(const TestBotClient &other) = delete;
    TestBotClient &operator=(const TestBotClient &other) = delete;
    TestBotClient(TestBotClient &&other) noexcept = delete;
    TestBotClient &operator=(TestBotClient &&other) noexcept = delete;

protected:
    Context::Context context;                                    // context of the bots and the node
    MockClock::MockClock mockClock;                              // clock of the scripted cases
    MockClock::MockClock nodeClock;                              // clock of the real node
    RoomSimulation::RoomNodeConfiguration roomNodeConfiguration; // configuration of the real node
    std::unique_ptr<RoomServer::RoomServer> roomServer;          // real node
};

TEST_CASE_METHOD(TestBotClient,
                 "Bot script reads steps, comments and Windows line ends",
                 "[BotClient][testScript]")
{
    // comments and empty lines are skipped, keys are in any order
    std::vector<BotClient::ScriptStep> scriptSteps;
    REQUIRE(BotClient::readBotScript("# walk\n\n20 dw\r\n5 -\n3 f\n", scriptSteps));
    REQUIRE(scriptSteps.size() == static_cast<size_t>(3));
    REQUIRE(scriptSteps.at(0).tickCount == static_cast<uint64_t>(20));
    REQUIRE(scriptSteps.at(0).inputFlags
            == (ArenaDefinitions::INPUT_RIGHT | ArenaDefinitions::INPUT_UP));
    REQUIRE(scriptSteps.at(1).tickCount == static_cast<uint64_t>(5));
    REQUIRE(scriptSteps.at(1).inputFlags == 0);
    REQUIRE(scriptSteps.at(2).inputFlags == ArenaDefinitions::INPUT_FIRE);
}

TEST_CASE_METHOD(TestBotClient,
                 "Bot script refuses every malformed line and keeps the steps",
                 "[BotClient][testScript]")
{
    // each text is wrong in one way
    static const std::vector<std::string> badScripts = {
        "",
        "# only a comment\n",
        "0 d\n",
        "-5 d\n",
        "X d\n",
        "20\n",
        "20 \n",
        "20  d\n",
        "20 dd\n",
        "20 dx\n",
        "20 -d\n",
        "20\td\n",
        "1234567 d\n",
        "99999999999999999999 d\n",
        "20 d\n20 q\n",
    };
    std::vector<BotClient::ScriptStep> scriptSteps(1);
    for (size_t index = 0; index < badScripts.size(); ++index) {
        INFO("script " << index);
        REQUIRE_FALSE(BotClient::readBotScript(badScripts.at(index), scriptSteps));
        REQUIRE(scriptSteps.size() == static_cast<size_t>(1));
    }
}

TEST_CASE_METHOD(TestBotClient,
                 "Bot script refuses more steps than the limit",
                 "[BotClient][testScript]")
{
    // 1024 steps pass, one more does not
    std::string text;
    for (size_t index = 0; index < 1024; ++index) {
        text += "1 d\n";
    }
    std::vector<BotClient::ScriptStep> scriptSteps;
    REQUIRE(BotClient::readBotScript(text, scriptSteps));
    REQUIRE(scriptSteps.size() == static_cast<size_t>(1024));
    text += "1 d\n";
    REQUIRE_FALSE(BotClient::readBotScript(text, scriptSteps));
}

TEST_CASE_METHOD(TestBotClient,
                 "Bot does not start with an unknown behaviour or a bad script",
                 "[BotClient][testStart]")
{
    // behaviour must be known
    MockRoom mockRoom(context);
    REQUIRE(mockRoom.open(true));
    BotClient::BotConfiguration botConfiguration
        = getConfiguration(ArenaDefinitions::BotBehaviourType::UNKNOWN, mockRoom.getEndpoint(), 1);
    BotClient::BotClient unknownBot(context, mockClock, "bot-1", botConfiguration);
    REQUIRE_FALSE(unknownBot.start());

    // a scripted bot needs a script that reads
    botConfiguration.botBehaviourType = ArenaDefinitions::BotBehaviourType::SCRIPTED;
    BotClient::BotClient emptyBot(context, mockClock, "bot-2", botConfiguration);
    REQUIRE_FALSE(emptyBot.start());
    botConfiguration.scriptText = "20 z\n";
    BotClient::BotClient badBot(context, mockClock, "bot-3", botConfiguration);
    REQUIRE_FALSE(badBot.start());
    botConfiguration.scriptText = "20 d\n";
    BotClient::BotClient goodBot(context, mockClock, "bot-4", botConfiguration);
    REQUIRE(goodBot.start());
}

TEST_CASE_METHOD(TestBotClient,
                 "Scripted bot sends the flags of its script for the ticks of the script",
                 "[BotClient][testScripted]")
{
    // four ticks right, two ticks up, again
    BotClient::BotConfiguration botConfiguration
        = getConfiguration(ArenaDefinitions::BotBehaviourType::SCRIPTED, std::string(), 1);
    botConfiguration.scriptText = "4 d\n2 w\n";
    const std::vector<uint8_t> flags = getFlagsOfRun(botConfiguration, 30);
    REQUIRE(flags.size() >= static_cast<uint64_t>(20));

    // after the first input the flags repeat the six ticks of the script exactly
    static constexpr size_t scriptTickCount = 6;
    const std::vector<uint8_t> firstRound(flags.cbegin() + 1, flags.cbegin() + 1 + scriptTickCount);
    REQUIRE(std::count(firstRound.cbegin(), firstRound.cend(), ArenaDefinitions::INPUT_RIGHT) == 4);
    REQUIRE(std::count(firstRound.cbegin(), firstRound.cend(), ArenaDefinitions::INPUT_UP) == 2);
    for (size_t index = 1; index + scriptTickCount < flags.size(); ++index) {
        CAPTURE(index);
        REQUIRE(flags.at(index) == flags.at(index + scriptTickCount));
    }

    // the four ticks to the right are one run, so the two ups follow each other in the round
    const std::string roundText(firstRound.cbegin(), firstRound.cend());
    const std::string upRun(2, static_cast<char>(ArenaDefinitions::INPUT_UP));
    const bool upsFollow = roundText.find(upRun) != std::string::npos
                           || (roundText.front() == static_cast<char>(ArenaDefinitions::INPUT_UP)
                               && roundText.back() == static_cast<char>(ArenaDefinitions::INPUT_UP));
    REQUIRE(upsFollow);
}

TEST_CASE_METHOD(TestBotClient,
                 "Random bot walks the same way for the same seed and another way for another seed",
                 "[BotClient][testRandom]")
{
    // two runs with one seed and one with another
    const BotClient::BotConfiguration first
        = getConfiguration(ArenaDefinitions::BotBehaviourType::RANDOM, std::string(), 3);
    const BotClient::BotConfiguration other
        = getConfiguration(ArenaDefinitions::BotBehaviourType::RANDOM, std::string(), 4);
    const std::vector<uint8_t> firstFlags = getFlagsOfRun(first, 60);
    const std::vector<uint8_t> secondFlags = getFlagsOfRun(first, 60);
    const std::vector<uint8_t> otherFlags = getFlagsOfRun(other, 60);
    REQUIRE(firstFlags.size() >= static_cast<uint64_t>(50));
    REQUIRE(firstFlags == secondFlags);
    REQUIRE_FALSE(firstFlags == otherFlags);
}

TEST_CASE_METHOD(TestBotClient, "Idle bot plays and sends no input", "[BotClient][testIdle]")
{
    // the idle bot only keeps its session
    MockRoom mockRoom(context);
    REQUIRE(mockRoom.open(true));
    BotClient::BotConfiguration botConfiguration
        = getConfiguration(ArenaDefinitions::BotBehaviourType::IDLE, mockRoom.getEndpoint(), 1);
    BotClient::BotClient bot(context, mockClock, "bot-1", botConfiguration);
    REQUIRE(bot.start());
    REQUIRE(TestSupport::waitFor([this, &bot, &mockRoom]() {
        mockClock.advanceTime(10ms);
        REQUIRE_FALSE(bot.runOnce(0ms) == Poller::PollStatusType::FAILED);
        mockRoom.serve();
        return bot.getPlayerClient().getClientStateType()
               == ArenaDefinitions::ClientStateType::PLAYING;
    }));
    for (size_t index = 0; index < 20; ++index) {
        mockClock.advanceTime(ArenaSettings::TICK_PERIOD_MSEC);
        REQUIRE_FALSE(bot.runOnce(0ms) == Poller::PollStatusType::FAILED);
    }
    REQUIRE(bot.getPlayerClient().getPlayerStatistics().sentInputCount == static_cast<uint64_t>(0));
    REQUIRE(bot.getPlayerClient().getClientStateType()
            == ArenaDefinitions::ClientStateType::PLAYING);
    REQUIRE(bot.getBotBehaviourType() == ArenaDefinitions::BotBehaviourType::IDLE);
}

TEST_CASE_METHOD(TestBotClient,
                 "Bot that finds no room gives up and reports its attempts",
                 "[BotClient][testGiveUp]")
{
    // a room that never answers
    MockRoom mockRoom(context);
    REQUIRE(mockRoom.open(false));
    BotClient::BotConfiguration botConfiguration
        = getConfiguration(ArenaDefinitions::BotBehaviourType::RANDOM, mockRoom.getEndpoint(), 1);
    BotClient::BotClient bot(context, mockClock, "bot-1", botConfiguration);
    REQUIRE(bot.start());
    bool gaveUp = false;
    for (size_t turn = 0; turn < 2000 && !gaveUp; ++turn) {
        mockClock.advanceTime(100ms);
        REQUIRE_FALSE(bot.runOnce(0ms) == Poller::PollStatusType::FAILED);
        mockRoom.serve();
        gaveUp = bot.getPlayerClient().getClientStateType()
                 == ArenaDefinitions::ClientStateType::GAVE_UP;
    }
    REQUIRE(gaveUp);
    RetryReport::RetryReport retryReport;
    REQUIRE(bot.getPlayerClient().getRetryReport(retryReport));
    REQUIRE(retryReport.attemptCount == Settings::MAXIMUM_RETRY_COUNT + static_cast<uint64_t>(1));
    REQUIRE(mockRoom.getJoinCount()
            == static_cast<size_t>(Settings::MAXIMUM_RETRY_COUNT + static_cast<uint64_t>(1)));
}

TEST_CASE_METHOD(TestBotClient,
                 "Scripted bot walks in a real room and the room acknowledges its inputs",
                 "[BotClient][testRealRoom]")
{
    // the bot walks east
    startServer();
    BotClient::BotConfiguration botConfiguration
        = getConfiguration(ArenaDefinitions::BotBehaviourType::SCRIPTED,
                           roomServer->getCommandEndpoint(),
                           1);
    botConfiguration.scriptText = "10 d\n10 s\n";
    BotClient::BotClient bot(context, nodeClock, "bot-1", botConfiguration);
    REQUIRE(bot.start());
    REQUIRE(runRealUntil(bot, [&bot]() {
        return bot.getPlayerClient().getPlayerStatistics().acknowledgedSequence
               >= static_cast<uint64_t>(30);
    }));
    REQUIRE(bot.getPlayerClient().getClientStateType()
            == ArenaDefinitions::ClientStateType::PLAYING);
    REQUIRE(bot.getChosenInputCount() >= static_cast<uint64_t>(30));
    bot.leave();
    REQUIRE(bot.getPlayerClient().getClientStateType() == ArenaDefinitions::ClientStateType::LEFT);
}

TEST_CASE_METHOD(TestBotClient,
                 "Speed hack bot is kicked by the room for cheating",
                 "[BotClient][testCheat]")
{
    // inputs beyond the lead window are rejected until the room kicks
    startServer();
    const BotClient::BotConfiguration botConfiguration
        = getConfiguration(ArenaDefinitions::BotBehaviourType::SPEED_HACK,
                           roomServer->getCommandEndpoint(),
                           1);
    BotClient::BotClient bot(context, nodeClock, "bot-cheat", botConfiguration);
    REQUIRE(bot.start());
    REQUIRE(runRealUntil(bot, [&bot]() {
        return bot.getPlayerClient().getClientStateType()
               == ArenaDefinitions::ClientStateType::KICKED;
    }));
    REQUIRE(bot.getPlayerClient().getPlayerStatistics().kickReasonType
            == ArenaDefinitions::KickReasonType::CHEATING);
}

TEST_CASE_METHOD(TestBotClient, "Input flood bot is kicked by the room", "[BotClient][testCheat]")
{
    // many inputs for one tick are refused until the room kicks
    startServer();
    const BotClient::BotConfiguration botConfiguration
        = getConfiguration(ArenaDefinitions::BotBehaviourType::INPUT_FLOOD,
                           roomServer->getCommandEndpoint(),
                           1);
    BotClient::BotClient bot(context, nodeClock, "bot-flood", botConfiguration);
    REQUIRE(bot.start());
    REQUIRE(runRealUntil(bot, [&bot]() {
        return bot.getPlayerClient().getClientStateType()
               == ArenaDefinitions::ClientStateType::KICKED;
    }));
}

TEST_CASE_METHOD(TestBotClient,
                 "Golden match is made again byte for byte",
                 "[BotClient][testGolden]")
{
    // the generator makes the file of the repository again
    const std::vector<uint8_t> golden = readGoldenFile("golden_match.replay");
    REQUIRE_FALSE(golden.empty());
    static constexpr uint64_t goldenSeed = 7;
    const std::vector<uint8_t> generated = getGoldenMatchBytes(goldenSeed);
    REQUIRE_FALSE(generated.empty());
    REQUIRE(generated.size() == golden.size());
    const bool identical = generated == golden;
    REQUIRE(identical);
}

TEST_CASE_METHOD(TestBotClient,
                 "Golden match replays to the checksum of its checksum file",
                 "[BotClient][testGolden]")
{
    // the replay reaches every recorded keyframe checksum and the final one
    const std::vector<uint8_t> checksumBytes = readGoldenFile("golden_match.checksum");
    REQUIRE(checksumBytes.size() == static_cast<size_t>(9));
    const std::string expected(checksumBytes.begin(), checksumBytes.end() - 1);
    REQUIRE(checksumBytes.back() == '\n');
    const std::string path = getGoldenPath("golden_match.replay");
    REQUIRE(getChecksumText(path) == expected);

    // the numbers of the match
    ReplayPlayer::ReplayPlayer replayPlayer;
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE(replayPlayer.load(path));
    REQUIRE(replayPlayer.play(replayResult));
    REQUIRE(replayResult.roomId == static_cast<uint64_t>(9001));
    REQUIRE(replayResult.seed == static_cast<uint64_t>(7));
    REQUIRE(replayResult.tickCount >= static_cast<uint64_t>(600));
    REQUIRE(replayResult.checksumCount >= static_cast<uint64_t>(20));
    REQUIRE(replayResult.mismatchCount == static_cast<uint64_t>(0));
    REQUIRE(replayResult.ended);
}

TEST_CASE_METHOD(TestBotClient,
                 "Golden match is not the replay of another seed",
                 "[BotClient][testGolden]")
{
    // the same scripts on the seed 8 play another match to another checksum
    static constexpr uint64_t goldenSeed = 7;
    static constexpr uint64_t otherSeed = goldenSeed + 1;
    const std::vector<uint8_t> other = getGoldenMatchBytes(otherSeed);
    REQUIRE_FALSE(other.empty());
    const bool sameBytes = other == readGoldenFile("golden_match.replay");
    REQUIRE_FALSE(sameBytes);
    const std::string otherPath = "golden_match_other_seed.replay";
    {
        std::ofstream stream(otherPath, std::ios::binary | std::ios::trunc);
        REQUIRE(stream.is_open());
        stream.write(reinterpret_cast<const char *>(other.data()),
                     static_cast<std::streamsize>(other.size()));
    }
    const std::string otherChecksumText = getChecksumText(otherPath);
    REQUIRE(std::remove(otherPath.c_str()) == 0);

    // the other match replays to its own checksum, not to the golden one
    const std::vector<uint8_t> goldenChecksum = readGoldenFile("golden_match.checksum");
    REQUIRE(goldenChecksum.size() >= static_cast<size_t>(8));
    const std::string goldenChecksumText(goldenChecksum.cbegin(), goldenChecksum.cbegin() + 8);
    REQUIRE(otherChecksumText.size() == static_cast<size_t>(8));
    REQUIRE_FALSE(otherChecksumText == goldenChecksumText);
}

TEST_CASE_METHOD(TestBotClient,
                 "Golden match files are written again from the generator",
                 "[BotClient][testRegenerateGolden]")
{
    // only a run that asks for it writes the files, run it after a change of the format and review the new files
    if (std::getenv("NETCOM_TEST_REGENERATE_GOLDEN") == nullptr) {
        return;
    }
    static constexpr uint64_t goldenSeed = 7;
    const std::vector<uint8_t> generated = getGoldenMatchBytes(goldenSeed);
    REQUIRE_FALSE(generated.empty());
    const std::string replayPath = getSourceDirectory() + "golden_match.replay";
    {
        std::ofstream stream(replayPath, std::ios::binary | std::ios::trunc);
        REQUIRE(stream.is_open());
        stream.write(reinterpret_cast<const char *>(generated.data()),
                     static_cast<std::streamsize>(generated.size()));
    }
    const std::string checksumText = getChecksumText(replayPath);
    REQUIRE(checksumText.size() == static_cast<size_t>(8));
    std::ofstream checksumStream(getSourceDirectory() + "golden_match.checksum", std::ios::trunc);
    REQUIRE(checksumStream.is_open());
    checksumStream << checksumText << "\n";
}
