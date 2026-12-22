#include <algorithm>
#include <fcntl.h>
#include <unistd.h>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/arena/include/ArenaDefinitions.h"
#include "../apps/arena/include/ArenaSettings.h"
#include "../apps/arena/include/ReplayPlayer.h"
#include "../apps/arena/include/ReplayRecorder.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/MessageJournal.h"
#include "../message/include/MessageWriter.h"

using namespace netcom;
using namespace std::chrono_literals;

class TestReplayRecorder
{
public:
    /*
     * Replay recorder and replay player test fixture.
     */
    TestReplayRecorder()
        : path("netcom_test_replay_recorder.replay")
        , otherPath("netcom_test_replay_recorder_other.replay")
        , captureFile()
        , savedDescriptor(-1)
        , captureVisible(false)
        , replayRecorder(nullptr)
        , replayPlayer(nullptr)
    {
        // start without files of an earlier run
        this->removeFiles();

        // initialize replay recorder on the file of the test and replay player
        this->replayRecorder.reset(new ReplayRecorder::ReplayRecorder(this->path));
        this->replayPlayer.reset(new ReplayPlayer::ReplayPlayer());
    }
    ~TestReplayRecorder()
    {
        // give standard error back after a test that failed during a capture
        if (this->savedDescriptor >= 0) {
            [[maybe_unused]] const int restored = dup2(this->savedDescriptor, STDERR_FILENO);
            close(this->savedDescriptor);
            [[maybe_unused]] const int removed = std::remove(this->captureFile.c_str());
        }

        // close replay player and replay recorder, then remove the files
        this->replayPlayer.reset(nullptr);
        this->replayRecorder.reset(nullptr);
        this->removeFiles();
    }

    /*
     * Remove the files of the fixture.
     */
    void removeFiles() const
    {
        // a file that does not exist is not an error here
        [[maybe_unused]] const int firstResult = std::remove(this->path.c_str());
        [[maybe_unused]] const int secondResult = std::remove(this->otherPath.c_str());
    }

    /*
     * Start to capture what the process writes to standard error into a file.
     */
    void startCapture()
    {
        // keep the old descriptor and point standard error to the capture file
        this->captureFile = this->path + ".stderr";
        REQUIRE(std::fflush(stderr) == 0);
        this->savedDescriptor = dup(STDERR_FILENO);
        REQUIRE(this->savedDescriptor >= 0);
        const int fileDescriptor = open(this->captureFile.c_str(),
                                        O_WRONLY | O_CREAT | O_TRUNC,
                                        0600);
        REQUIRE(fileDescriptor >= 0);
        REQUIRE(dup2(fileDescriptor, STDERR_FILENO) >= 0);
        close(fileDescriptor);

        // a probe line tells whether the warnings reach the file, a reporter of the runner may keep them in memory
        Utils::logDebug(getProbeLine(this->captureFile));
    }

    /*
     * Stop the capture, get the text that was written after the probe line.
     */
    [[nodiscard]] std::string stopCapture()
    {
        // restore standard error and read the file
        REQUIRE(std::fflush(stderr) == 0);
        REQUIRE(dup2(this->savedDescriptor, STDERR_FILENO) >= 0);
        close(this->savedDescriptor);
        this->savedDescriptor = -1;
        const std::vector<uint8_t> bytes = readBytes(this->captureFile);
        [[maybe_unused]] const int result = std::remove(this->captureFile.c_str());
        const std::string text(bytes.cbegin(), bytes.cend());

        // the warnings are visible when the probe line reached the file, the lines after it are theirs
        const size_t probePosition = text.find(getProbeLine(this->captureFile));
        this->captureVisible = probePosition != std::string::npos;
        const size_t probeEnd = this->captureVisible ? text.find('\n', probePosition)
                                                     : std::string::npos;
        return probeEnd == std::string::npos ? std::string() : text.substr(probeEnd + 1);
    }

    /*
     * Get the probe line of a capture into a file.
     */
    [[nodiscard]] static std::string getProbeLine(const std::string &filePath)
    {
        // name the file of the capture
        return "Capture of the warnings into " + filePath;
    }

    /*
     * Get the bytes of a file, empty when it does not exist.
     */
    [[nodiscard]] static std::vector<uint8_t> readBytes(const std::string &filePath)
    {
        // read in binary mode
        std::ifstream file(filePath, std::ios::in | std::ios::binary);
        return std::vector<uint8_t>(std::istreambuf_iterator<char>(file),
                                    std::istreambuf_iterator<char>());
    }

    /*
     * Write bytes to a file, the old content goes.
     */
    static void writeBytes(const std::string &filePath, const std::vector<uint8_t> &bytes)
    {
        // write in binary mode
        std::ofstream file(filePath, std::ios::out | std::ios::trunc | std::ios::binary);
        file.write(reinterpret_cast<const char *>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    }

    /*
     * Get the intact records of a file.
     */
    [[nodiscard]] static std::vector<MessageJournal::JournalRecord> readRecords(
        const std::string &filePath)
    {
        // read them all
        std::vector<MessageJournal::JournalRecord> journalRecords;
        size_t skippedByteCount = 0;
        REQUIRE(MessageJournal::readJournalRecords(filePath, journalRecords, skippedByteCount));
        return journalRecords;
    }

    /*
     * Get the payload of a header record.
     */
    [[nodiscard]] static std::vector<uint8_t> getHeaderPayload(
        const uint8_t version,
        const uint32_t roomId,
        const uint64_t seed,
        const std::chrono::milliseconds tickPeriod)
    {
        // version, room, seed and tick period
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeArray(4);
        messageWriter.writeUint(version);
        messageWriter.writeUint(roomId);
        messageWriter.writeUint(seed);
        messageWriter.writeUint(static_cast<uint64_t>(tickPeriod.count()));
        return messageWriter.getBytes();
    }

    /*
     * Get the payload of a record of two numbers.
     */
    [[nodiscard]] static std::vector<uint8_t> getPairPayload(const uint64_t first,
                                                             const uint64_t second)
    {
        // two numbers
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeArray(2);
        messageWriter.writeUint(first);
        messageWriter.writeUint(second);
        return messageWriter.getBytes();
    }

    /*
     * Get the payload of a join record.
     */
    [[nodiscard]] static std::vector<uint8_t> getJoinPayload(const uint64_t tick,
                                                             const uint16_t entityId,
                                                             const std::string &name)
    {
        // the tick, the id and the name
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeArray(3);
        messageWriter.writeUint(tick);
        messageWriter.writeUint(entityId);
        messageWriter.writeString(name);
        return messageWriter.getBytes();
    }

    /*
     * Get the payload of the end record.
     */
    [[nodiscard]] static std::vector<uint8_t> getEndPayload(const uint64_t tick)
    {
        // the last tick
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeArray(1);
        messageWriter.writeUint(tick);
        return messageWriter.getBytes();
    }

    /*
     * Get the payload of an inputs record without inputs.
     */
    [[nodiscard]] static std::vector<uint8_t> getEmptyInputsPayload(const uint64_t tick)
    {
        // the tick and an empty array
        MessageWriter::MessageWriter messageWriter;
        messageWriter.writeArray(2);
        messageWriter.writeUint(tick);
        messageWriter.writeArray(0);
        return messageWriter.getBytes();
    }

    /*
     * Write a journal of records that the recorder would never write.
     */
    void writeJournal(const std::vector<std::pair<uint16_t, std::vector<uint8_t>>> &records) const
    {
        // one record after the other
        MessageJournal::MessageJournal messageJournal(this->path, true);
        REQUIRE(messageJournal.open());
        for (size_t index = 0; index < records.size(); ++index) {
            REQUIRE(
                messageJournal.append(records.at(index).first, 1000ms, records.at(index).second));
        }
        messageJournal.close();
    }

    /*
     * Get a record type as a number.
     */
    [[nodiscard]] static uint16_t getType(const ArenaDefinitions::ReplayRecordType replayRecordType)
    {
        // the number of the type
        return ArenaDefinitions::fromReplayRecordType(replayRecordType);
    }

    /*
     * Record a scripted match of three players with a leave and a join, get its final tick and checksum.
     * The tick of a record is the tick that the world reaches, the joins and leaves come before the inputs of it.
     */
    void recordMatch(const uint64_t seed,
                     const uint32_t tickCount,
                     uint64_t &lastTick,
                     uint32_t &finalChecksum,
                     uint64_t &checksumCount)
    {
        // open the recorder, the room has the id nine
        World::World world(seed);
        std::mt19937 random(static_cast<uint32_t>(seed) * 31 + 7);
        REQUIRE(replayRecorder->open(9, seed, 50ms, 1000ms));
        std::vector<uint16_t> playerIds;
        checksumCount = 0;
        for (uint32_t tick = 1; tick <= tickCount; ++tick) {
            const std::chrono::milliseconds wallTime = 1000ms
                                                       + std::chrono::milliseconds(tick * 50);

            // three players join before the first tick, one leaves at tick 200 and another joins at 300
            if (tick == 1 || tick == 300) {
                const uint32_t joinCount = (tick == 1) ? 3 : 1;
                for (uint32_t index = 0; index < joinCount; ++index) {
                    const uint16_t entityId = world.addPlayer();
                    REQUIRE_FALSE(entityId == 0);
                    playerIds.push_back(entityId);
                    REQUIRE(replayRecorder->addPlayerJoined(tick,
                                                            entityId,
                                                            "player" + std::to_string(entityId),
                                                            wallTime));
                }
            }
            if (tick == 200) {
                REQUIRE(world.removePlayer(playerIds.at(1)));
                REQUIRE(replayRecorder->addPlayerLeft(tick, playerIds.at(1), wallTime));
                playerIds.erase(playerIds.begin() + 1);
            }

            // the inputs of the tick, a fire in one of three
            std::vector<World::PlayerInput> playerInputs;
            for (size_t index = 0; index < playerIds.size(); ++index) {
                World::PlayerInput playerInput;
                playerInput.entityId = playerIds.at(index);
                playerInput.sequence = tick;
                playerInput.inputFlags = static_cast<uint8_t>(random() % 16);
                if (random() % 3 == 0) {
                    playerInput.inputFlags |= ArenaDefinitions::INPUT_FIRE;
                }
                playerInputs.push_back(playerInput);
            }
            REQUIRE(replayRecorder->addTickInputs(tick, playerInputs, wallTime));
            world.step(playerInputs);

            // a checksum after every keyframe interval
            if (tick % ArenaSettings::KEYFRAME_INTERVAL_TICKS == 0) {
                REQUIRE(replayRecorder->addChecksum(world.getTick(), world.getChecksum(), wallTime));
                ++checksumCount;
            }
        }
        REQUIRE(replayRecorder->close(world.getTick(), 5000ms));
        lastTick = world.getTick();
        finalChecksum = world.getChecksum();
    }

    // delete copy and move operators
    TestReplayRecorder(const TestReplayRecorder &other) = delete;
    TestReplayRecorder &operator=(const TestReplayRecorder &other) = delete;
    TestReplayRecorder(TestReplayRecorder &&other) noexcept = delete;
    TestReplayRecorder &operator=(TestReplayRecorder &&other) noexcept = delete;

protected:
    const std::string path;      // replay file of a test
    const std::string otherPath; // second replay file of a test
    std::string captureFile;     // file that holds captured standard error
    int savedDescriptor;         // standard error before a capture, -1 outside of one
    bool captureVisible;         // whether the warnings of the last capture reached the file
    std::unique_ptr<ReplayRecorder::ReplayRecorder> replayRecorder; // replay recorder under test
    std::unique_ptr<ReplayPlayer::ReplayPlayer> replayPlayer;       // replay player under test
};

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay recorder names the file after the room and the seed",
                 "[ReplayRecorder][testFileName]")
{
    // two matches never share a file
    REQUIRE(ReplayRecorder::getReplayFileName(9, 2) == "room-9-2.replay");
    REQUIRE(ReplayRecorder::getReplayFileName(4294967295, 18446744073709551615ULL)
            == "room-4294967295-18446744073709551615.replay");
    REQUIRE_FALSE(ReplayRecorder::getReplayFileName(1, 23)
                  == ReplayRecorder::getReplayFileName(12, 3));
    REQUIRE_FALSE(ReplayRecorder::getReplayFileName(9, 2)
                  == ReplayRecorder::getReplayFileName(9, 3));
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay recorder writes the header when it opens the file",
                 "[ReplayRecorder][testOpen]")
{
    // nothing before the open
    REQUIRE_FALSE(replayRecorder->getOpened());
    REQUIRE(replayRecorder->getPath() == path);
    REQUIRE(replayRecorder->getRecordCount() == static_cast<uint64_t>(0));
    REQUIRE(readBytes(path).empty());

    // the open creates the file with one header record
    REQUIRE(replayRecorder->open(9, 2, 50ms, 1700000000000ms));
    REQUIRE(replayRecorder->getOpened());
    REQUIRE(replayRecorder->getRecordCount() == static_cast<uint64_t>(1));
    const std::vector<MessageJournal::JournalRecord> journalRecords = readRecords(path);
    REQUIRE(journalRecords.size() == static_cast<size_t>(1));
    REQUIRE(journalRecords.at(0).recordType == getType(ArenaDefinitions::ReplayRecordType::HEADER));
    REQUIRE(journalRecords.at(0).sequence == static_cast<uint64_t>(1));
    REQUIRE(journalRecords.at(0).wallTime == 1700000000000ms);

    // arena version, room 9, seed 2, period 50 ms
    REQUIRE(journalRecords.at(0).payload == std::vector<uint8_t>({0x94, 0x01, 0x09, 0x02, 0x32}));

    // a second open of an open recorder is refused and writes nothing
    REQUIRE_FALSE(replayRecorder->open(9, 2, 50ms, 1700000000000ms));
    REQUIRE(readRecords(path).size() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay recorder refuses a file that exists",
                 "[ReplayRecorder][testExistingFile]")
{
    // a file of an earlier match
    const std::vector<uint8_t> oldBytes = {1, 2, 3, 4, 5};
    writeBytes(path, oldBytes);

    // the open is refused and leaves the file as it was
    REQUIRE_FALSE(replayRecorder->open(9, 2, 50ms, 1000ms));
    REQUIRE_FALSE(replayRecorder->getOpened());
    REQUIRE(replayRecorder->getRecordCount() == static_cast<uint64_t>(0));
    REQUIRE(readBytes(path) == oldBytes);

    // nothing can be added to a recorder that is not open
    REQUIRE_FALSE(replayRecorder->addPlayerJoined(1, 7, "ann", 1000ms));
    REQUIRE_FALSE(replayRecorder->addTickInputs(1, std::vector<World::PlayerInput>(), 1000ms));
    REQUIRE_FALSE(replayRecorder->close(1, 1000ms));
    REQUIRE(readBytes(path) == oldBytes);

    // the file of a finished match is refused too
    std::remove(path.c_str());
    REQUIRE(replayRecorder->open(9, 2, 50ms, 1000ms));
    REQUIRE(replayRecorder->close(0, 1000ms));
    const std::vector<uint8_t> finishedBytes = readBytes(path);
    ReplayRecorder::ReplayRecorder secondRecorder(path);
    REQUIRE_FALSE(secondRecorder.open(9, 2, 50ms, 1000ms));
    REQUIRE(readBytes(path) == finishedBytes);
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay recorder refuses a path that can not be created",
                 "[ReplayRecorder][testBadPath]")
{
    // the directory does not exist
    ReplayRecorder::ReplayRecorder badRecorder("netcom_test_no_such_directory/room-1-1.replay");
    REQUIRE_FALSE(badRecorder.open(1, 1, 50ms, 1000ms));
    REQUIRE_FALSE(badRecorder.getOpened());
    REQUIRE_FALSE(badRecorder.addChecksum(1, 2, 1000ms));
    REQUIRE(badRecorder.getRecordCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay recorder writes the records as MessagePack arrays",
                 "[ReplayRecorder][testRecords]")
{
    // one record of every kind
    REQUIRE(replayRecorder->open(9, 2, 50ms, 1000ms));
    REQUIRE(replayRecorder->addPlayerJoined(5, 7, "ann", 1100ms));
    REQUIRE(replayRecorder->addPlayerLeft(6, 7, 1200ms));
    World::PlayerInput playerInput;
    playerInput.entityId = 7;
    playerInput.sequence = 1;
    playerInput.inputFlags = ArenaDefinitions::INPUT_UP | ArenaDefinitions::INPUT_FIRE;
    REQUIRE(
        replayRecorder->addTickInputs(3, std::vector<World::PlayerInput>(1, playerInput), 1300ms));
    REQUIRE(replayRecorder->addTickInputs(4, std::vector<World::PlayerInput>(), 1350ms));
    REQUIRE(replayRecorder->addChecksum(4, 0xDEADBEEF, 1400ms));
    REQUIRE(replayRecorder->getRecordCount() == static_cast<uint64_t>(6));
    REQUIRE(replayRecorder->close(10, 1500ms));
    REQUIRE(replayRecorder->getRecordCount() == static_cast<uint64_t>(7));

    // the records have rising sequences, their wall times and their types
    const std::vector<MessageJournal::JournalRecord> journalRecords = readRecords(path);
    REQUIRE(journalRecords.size() == static_cast<size_t>(7));
    const std::vector<ArenaDefinitions::ReplayRecordType> expectedTypes
        = {ArenaDefinitions::ReplayRecordType::HEADER,
           ArenaDefinitions::ReplayRecordType::PLAYER_JOINED,
           ArenaDefinitions::ReplayRecordType::PLAYER_LEFT,
           ArenaDefinitions::ReplayRecordType::TICK_INPUTS,
           ArenaDefinitions::ReplayRecordType::TICK_INPUTS,
           ArenaDefinitions::ReplayRecordType::CHECKSUM,
           ArenaDefinitions::ReplayRecordType::END};
    for (size_t index = 0; index < journalRecords.size(); ++index) {
        CAPTURE(index);
        REQUIRE(journalRecords.at(index).sequence == static_cast<uint64_t>(index + 1));
        REQUIRE(journalRecords.at(index).recordType == getType(expectedTypes.at(index)));
    }
    REQUIRE(journalRecords.at(1).wallTime == 1100ms);
    REQUIRE(journalRecords.at(6).wallTime == 1500ms);

    // the payloads: [tick, id, name], [tick, id], [tick, [[id, sequence, flags]]], [tick, checksum], [tick]
    REQUIRE(journalRecords.at(1).payload
            == std::vector<uint8_t>({0x93, 0x05, 0x07, 0xA3, 'a', 'n', 'n'}));
    REQUIRE(journalRecords.at(2).payload == std::vector<uint8_t>({0x92, 0x06, 0x07}));
    REQUIRE(journalRecords.at(3).payload
            == std::vector<uint8_t>({0x92, 0x03, 0x91, 0x93, 0x07, 0x01, 0x11}));
    REQUIRE(journalRecords.at(4).payload == std::vector<uint8_t>({0x92, 0x04, 0x90}));
    REQUIRE(journalRecords.at(5).payload
            == std::vector<uint8_t>({0x92, 0x04, 0xCE, 0xDE, 0xAD, 0xBE, 0xEF}));
    REQUIRE(journalRecords.at(6).payload == std::vector<uint8_t>({0x91, 0x0A}));
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay recorder writes the end record and closes the file",
                 "[ReplayRecorder][testClose]")
{
    // close writes the end record
    REQUIRE(replayRecorder->open(9, 2, 50ms, 1000ms));
    REQUIRE(replayRecorder->close(600, 2000ms));
    REQUIRE_FALSE(replayRecorder->getOpened());
    const std::vector<MessageJournal::JournalRecord> journalRecords = readRecords(path);
    REQUIRE(journalRecords.size() == static_cast<size_t>(2));
    REQUIRE(journalRecords.at(1).recordType == getType(ArenaDefinitions::ReplayRecordType::END));

    // nothing is added after the close and a second close does nothing
    REQUIRE_FALSE(replayRecorder->addChecksum(601, 1, 2100ms));
    REQUIRE_FALSE(replayRecorder->close(601, 2100ms));
    REQUIRE(readRecords(path).size() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay recorder leaves a match without its end record when it is dropped",
                 "[ReplayRecorder][testDropped]")
{
    // the recorder goes out of scope like a room that crashed
    {
        ReplayRecorder::ReplayRecorder droppedRecorder(otherPath);
        REQUIRE(droppedRecorder.open(3, 4, 50ms, 1000ms));
        REQUIRE(droppedRecorder.addTickInputs(1, std::vector<World::PlayerInput>(), 1050ms));
    }

    // the two records are on disk, the match did not end
    REQUIRE(readRecords(otherPath).size() == static_cast<size_t>(2));
    REQUIRE(replayPlayer->load(otherPath));
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE(replayPlayer->play(replayResult));
    REQUIRE_FALSE(replayResult.ended);
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(
    TestReplayRecorder,
    "Replay recorder closes with one warning after a failed write and the room goes on",
    "[ReplayRecorder][testFailedWrite]")
{
    // a match that is open and has recorded a tick
    REQUIRE(replayRecorder->open(9, 2, 50ms, 1000ms));
    REQUIRE(replayRecorder->addTickInputs(1, std::vector<World::PlayerInput>(), 1050ms));

    // capture what the recorder says on the error stream
    startCapture();

    // a record that does not fit the limits of the message can not be written
    const std::vector<World::PlayerInput> tooManyInputs(Settings::MaximumArraySize + 1,
                                                        World::PlayerInput());
    const bool failedWrite = replayRecorder->addTickInputs(2, tooManyInputs, 1100ms);

    // the following calls fail without another warning
    const bool secondResult = replayRecorder->addChecksum(2, 5, 1150ms);
    const bool thirdResult = replayRecorder->addPlayerLeft(3, 7, 1200ms);
    const bool closeResult = replayRecorder->close(3, 1250ms);
    const std::string warningText = stopCapture();
    REQUIRE_FALSE(failedWrite);
    REQUIRE_FALSE(secondResult);
    REQUIRE_FALSE(thirdResult);
    REQUIRE_FALSE(closeResult);

    // the recorder is closed, the file holds what was written before
    REQUIRE_FALSE(replayRecorder->getOpened());
    REQUIRE(replayRecorder->getRecordCount() == static_cast<uint64_t>(2));
    REQUIRE(readRecords(path).size() == static_cast<size_t>(2));

    // the part that was written replays without an end record
    REQUIRE(replayPlayer->load(path));
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE(replayPlayer->play(replayResult));
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(1));
    REQUIRE_FALSE(replayResult.ended);

    // one warning line names the file
    if (!captureVisible) {
        SKIP("A reporter of the test runner keeps the warnings in memory");
    }
    CAPTURE(warningText);
    REQUIRE(std::count(warningText.cbegin(), warningText.cend(), '\n') == 1);
    REQUIRE_FALSE(warningText.find("WARNING") == std::string::npos);
    REQUIRE_FALSE(warningText.find(path) == std::string::npos);
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay recorder refuses a name that does not fit the limits of the message",
                 "[ReplayRecorder][testNameTooLong]")
{
    // a name above the string limit makes the write fail
    REQUIRE(replayRecorder->open(9, 2, 50ms, 1000ms));
    startCapture();
    const bool joined = replayRecorder->addPlayerJoined(1,
                                                        7,
                                                        std::string(Settings::MaximumStringSize + 1,
                                                                    'x'),
                                                        1050ms);
    const std::string warningText = stopCapture();
    REQUIRE_FALSE(joined);
    REQUIRE_FALSE(replayRecorder->getOpened());

    // one warning line
    if (!captureVisible) {
        SKIP("A reporter of the test runner keeps the warnings in memory");
    }
    REQUIRE(std::count(warningText.cbegin(), warningText.cend(), '\n') == 1);
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay player replays a recorded match of 600 ticks to the same state",
                 "[ReplayRecorder][testReplayMatch]")
{
    // record 600 ticks with joins, a leave and shots
    uint64_t lastTick = 0;
    uint32_t finalChecksum = 0;
    uint64_t checksumCount = 0;
    recordMatch(2, 600, lastTick, finalChecksum, checksumCount);
    REQUIRE(lastTick == static_cast<uint64_t>(600));
    REQUIRE(checksumCount == static_cast<uint64_t>(30));

    // the replay rebuilds the world from the header and reaches every checksum
    REQUIRE(replayPlayer->load(path));
    REQUIRE(replayPlayer->getTickPeriod() == 50ms);
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE(replayPlayer->play(replayResult));
    REQUIRE(replayResult.roomId == static_cast<uint32_t>(9));
    REQUIRE(replayResult.seed == static_cast<uint64_t>(2));
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(600));
    REQUIRE(replayResult.checksumCount == static_cast<uint64_t>(30));
    REQUIRE(replayResult.mismatchCount == static_cast<uint64_t>(0));
    REQUIRE(replayResult.firstMismatchTick == static_cast<uint64_t>(0));
    REQUIRE(replayResult.finalChecksum == finalChecksum);
    REQUIRE(replayResult.skippedByteCount == static_cast<size_t>(0));
    REQUIRE(replayResult.ended);
    REQUIRE(replayPlayer->getEnded());
    REQUIRE(replayPlayer->getWorld().getChecksum() == finalChecksum);
    REQUIRE(replayPlayer->getWorld().getTick() == static_cast<uint64_t>(600));
    REQUIRE(ReplayPlayer::getReplayResultText(replayResult)
            == "replay: room 9 seed 2 ticks 600 checksums 30 mismatches 0");

    // the result so far is the same after the play
    REQUIRE(replayPlayer->getReplayResult().finalChecksum == finalChecksum);

    // the same file replays to the same result a second time
    ReplayPlayer::ReplayPlayer secondPlayer;
    REQUIRE(secondPlayer.load(path));
    ReplayPlayer::ReplayResult secondResult;
    REQUIRE(secondPlayer.play(secondResult));
    REQUIRE(secondResult.finalChecksum == replayResult.finalChecksum);
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay player steps one tick at a time",
                 "[ReplayRecorder][testStepTick]")
{
    // a match of 100 ticks
    uint64_t lastTick = 0;
    uint32_t finalChecksum = 0;
    uint64_t checksumCount = 0;
    recordMatch(5, 100, lastTick, finalChecksum, checksumCount);
    REQUIRE(replayPlayer->load(path));

    // nothing is replayed before the first step
    REQUIRE(replayPlayer->getWorld().getTick() == static_cast<uint64_t>(0));
    REQUIRE_FALSE(replayPlayer->getEnded());

    // every step runs one tick, the checksums that follow it are compared with it
    for (uint64_t tick = 1; tick <= 100; ++tick) {
        CAPTURE(tick);
        REQUIRE(replayPlayer->stepTick());
        REQUIRE(replayPlayer->getWorld().getTick() == tick);
        REQUIRE(replayPlayer->getReplayResult().tickCount == tick);
        REQUIRE(replayPlayer->getReplayResult().checksumCount == tick / 20);
    }

    // the end record is the last, then there is nothing left
    REQUIRE_FALSE(replayPlayer->stepTick());
    REQUIRE(replayPlayer->getEnded());
    REQUIRE(replayPlayer->getReplayResult().ended);
    REQUIRE(replayPlayer->getReplayResult().mismatchCount == static_cast<uint64_t>(0));
    REQUIRE(replayPlayer->getWorld().getChecksum() == finalChecksum);
    REQUIRE_FALSE(replayPlayer->stepTick());
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay player writes the result as one line",
                 "[ReplayRecorder][testResultText]")
{
    // without skipped bytes
    ReplayPlayer::ReplayResult replayResult;
    replayResult.roomId = 9;
    replayResult.seed = 2;
    replayResult.tickCount = 600;
    replayResult.checksumCount = 30;
    replayResult.mismatchCount = 0;
    REQUIRE(ReplayPlayer::getReplayResultText(replayResult)
            == "replay: room 9 seed 2 ticks 600 checksums 30 mismatches 0");

    // with mismatches and skipped bytes the text is longer by the skipped bytes only
    replayResult.mismatchCount = 3;
    replayResult.skippedByteCount = 17;
    REQUIRE(ReplayPlayer::getReplayResultText(replayResult)
            == "replay: room 9 seed 2 ticks 600 checksums 30 mismatches 3 skipped 17 bytes");

    // the default result and the largest numbers
    REQUIRE(ReplayPlayer::getReplayResultText(ReplayPlayer::ReplayResult())
            == "replay: room 0 seed 0 ticks 0 checksums 0 mismatches 0");
    replayResult.seed = 18446744073709551615ULL;
    replayResult.skippedByteCount = 0;
    REQUIRE(ReplayPlayer::getReplayResultText(replayResult)
            == "replay: room 9 seed 18446744073709551615 ticks 600 checksums 30 mismatches 3");
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay player skips a damaged record or sees a mismatch",
                 "[ReplayRecorder][testFlippedByte]")
{
    // a match of 200 ticks
    uint64_t lastTick = 0;
    uint32_t finalChecksum = 0;
    uint64_t checksumCount = 0;
    recordMatch(2, 200, lastTick, finalChecksum, checksumCount);
    const std::vector<uint8_t> goodBytes = readBytes(path);
    const std::vector<MessageJournal::JournalRecord> goodRecords = readRecords(path);
    const size_t headerSize = MessageJournal::getJournalRecordBytes(goodRecords.front()).size();
    REQUIRE(goodBytes.size() > headerSize);

    // one byte of the records after the header is flipped, at 60 places over the file
    size_t mismatchedFiles = 0;
    size_t skippedFiles = 0;
    const size_t stride = (goodBytes.size() - headerSize) / 60 + 1;
    for (size_t offset = headerSize; offset < goodBytes.size(); offset += stride) {
        CAPTURE(offset);
        std::vector<uint8_t> flippedBytes = goodBytes;
        flippedBytes.at(offset) = static_cast<uint8_t>(flippedBytes.at(offset) ^ 0x40);
        writeBytes(otherPath, flippedBytes);

        // the replay does not fail, it counts what it skipped and what it did not reach
        ReplayPlayer::ReplayPlayer flippedPlayer;
        REQUIRE(flippedPlayer.load(otherPath));
        ReplayPlayer::ReplayResult replayResult;
        REQUIRE(flippedPlayer.play(replayResult));
        REQUIRE(replayResult.skippedByteCount > static_cast<size_t>(0));
        REQUIRE(replayResult.checksumCount <= checksumCount);
        REQUIRE(replayResult.tickCount <= lastTick);
        skippedFiles += (replayResult.skippedByteCount > 0) ? 1 : 0;
        if (replayResult.mismatchCount > 0) {
            ++mismatchedFiles;

            // the first mismatch names a tick of the match
            REQUIRE(replayResult.firstMismatchTick >= static_cast<uint64_t>(1));
            REQUIRE(replayResult.firstMismatchTick <= lastTick);
        }
        REQUIRE_FALSE(ReplayPlayer::getReplayResultText(replayResult).find(" skipped ")
                      == std::string::npos);
    }
    REQUIRE(skippedFiles > static_cast<size_t>(10));
    REQUIRE(mismatchedFiles > static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay player refuses a file whose header is damaged",
                 "[ReplayRecorder][testFlippedHeader]")
{
    // a flipped byte in the header record, the first record is lost and the file has no valid header
    uint64_t lastTick = 0;
    uint32_t finalChecksum = 0;
    uint64_t checksumCount = 0;
    recordMatch(2, 40, lastTick, finalChecksum, checksumCount);
    std::vector<uint8_t> flippedBytes = readBytes(path);
    flippedBytes.at(5) = static_cast<uint8_t>(flippedBytes.at(5) ^ 0x01);
    writeBytes(path, flippedBytes);
    REQUIRE_FALSE(replayPlayer->load(path));
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE_FALSE(replayPlayer->play(replayResult));
    REQUIRE_FALSE(replayPlayer->stepTick());
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay player replays a match that was cut by a crash up to the cut",
                 "[ReplayRecorder][testCutFile]")
{
    // a match of 200 ticks
    uint64_t lastTick = 0;
    uint32_t finalChecksum = 0;
    uint64_t checksumCount = 0;
    recordMatch(2, 200, lastTick, finalChecksum, checksumCount);
    const std::vector<uint8_t> goodBytes = readBytes(path);
    const std::vector<MessageJournal::JournalRecord> goodRecords = readRecords(path);

    // the file is cut inside a record, in the middle of the file
    writeBytes(otherPath,
               std::vector<uint8_t>(goodBytes.begin(),
                                    goodBytes.begin()
                                        + static_cast<std::ptrdiff_t>(goodBytes.size() / 2)));
    ReplayPlayer::ReplayPlayer cutPlayer;
    REQUIRE(cutPlayer.load(otherPath));
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE(cutPlayer.play(replayResult));
    REQUIRE_FALSE(replayResult.ended);
    REQUIRE(replayResult.tickCount > static_cast<uint64_t>(50));
    REQUIRE(replayResult.tickCount < static_cast<uint64_t>(150));
    REQUIRE(replayResult.mismatchCount == static_cast<uint64_t>(0));
    REQUIRE(replayResult.checksumCount > static_cast<uint64_t>(0));
    REQUIRE(replayResult.checksumCount < checksumCount);
    REQUIRE(replayResult.skippedByteCount > static_cast<size_t>(0));

    // a cut at a record boundary has no torn tail and still no end
    size_t boundary = 0;
    for (size_t index = 0; index < goodRecords.size() / 2; ++index) {
        boundary += MessageJournal::getJournalRecordBytes(goodRecords.at(index)).size();
    }
    writeBytes(otherPath,
               std::vector<uint8_t>(goodBytes.begin(),
                                    goodBytes.begin() + static_cast<std::ptrdiff_t>(boundary)));
    ReplayPlayer::ReplayPlayer boundaryPlayer;
    REQUIRE(boundaryPlayer.load(otherPath));
    ReplayPlayer::ReplayResult boundaryResult;
    REQUIRE(boundaryPlayer.play(boundaryResult));
    REQUIRE_FALSE(boundaryResult.ended);
    REQUIRE(boundaryResult.skippedByteCount == static_cast<size_t>(0));
    REQUIRE(boundaryResult.mismatchCount == static_cast<uint64_t>(0));
    REQUIRE(boundaryPlayer.getEnded());

    // every cut of the file replays what is whole before it, never more than the match
    const size_t stride = goodBytes.size() / 40 + 1;
    for (size_t cut = 1; cut < goodBytes.size(); cut += stride) {
        CAPTURE(cut);
        writeBytes(otherPath,
                   std::vector<uint8_t>(goodBytes.begin(),
                                        goodBytes.begin() + static_cast<std::ptrdiff_t>(cut)));
        ReplayPlayer::ReplayPlayer anyCutPlayer;
        if (anyCutPlayer.load(otherPath)) {
            ReplayPlayer::ReplayResult anyCutResult;
            REQUIRE(anyCutPlayer.play(anyCutResult));
            REQUIRE_FALSE(anyCutResult.ended);
            REQUIRE(anyCutResult.mismatchCount == static_cast<uint64_t>(0));
            REQUIRE(anyCutResult.tickCount <= lastTick);
        }
    }
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay player refuses files without a valid header",
                 "[ReplayRecorder][testBadFiles]")
{
    // a file that does not exist and an empty file
    REQUIRE_FALSE(replayPlayer->load("netcom_test_no_such_file.replay"));
    writeBytes(path, std::vector<uint8_t>());
    REQUIRE_FALSE(replayPlayer->load(path));
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE_FALSE(replayPlayer->play(replayResult));
    REQUIRE_FALSE(replayPlayer->stepTick());
    REQUIRE_FALSE(replayPlayer->getEnded());

    // garbage
    writeBytes(path, std::vector<uint8_t>(300, 0xAB));
    REQUIRE_FALSE(replayPlayer->load(path));

    // a journal that starts with another record
    writeJournal(
        {{getType(ArenaDefinitions::ReplayRecordType::TICK_INPUTS), getEmptyInputsPayload(1)}});
    REQUIRE_FALSE(replayPlayer->load(path));
    std::remove(path.c_str());

    // a header of a version that this build does not know, below and above
    writeJournal(
        {{getType(ArenaDefinitions::ReplayRecordType::HEADER), getHeaderPayload(2, 9, 2, 50ms)}});
    REQUIRE_FALSE(replayPlayer->load(path));
    std::remove(path.c_str());
    writeJournal(
        {{getType(ArenaDefinitions::ReplayRecordType::HEADER), getHeaderPayload(0, 9, 2, 50ms)}});
    REQUIRE_FALSE(replayPlayer->load(path));
    std::remove(path.c_str());

    // a header with a tick period of zero and a header that is no array of four
    writeJournal(
        {{getType(ArenaDefinitions::ReplayRecordType::HEADER), getHeaderPayload(1, 9, 2, 0ms)}});
    REQUIRE_FALSE(replayPlayer->load(path));
    std::remove(path.c_str());
    writeJournal({{getType(ArenaDefinitions::ReplayRecordType::HEADER), getEndPayload(1)}});
    REQUIRE_FALSE(replayPlayer->load(path));
    std::remove(path.c_str());

    // a good header is fine, the file is replayed up to its end
    writeJournal(
        {{getType(ArenaDefinitions::ReplayRecordType::HEADER), getHeaderPayload(1, 9, 2, 50ms)}});
    REQUIRE(replayPlayer->load(path));
    REQUIRE(replayPlayer->getEnded());
    REQUIRE(replayPlayer->play(replayResult));
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(0));
    REQUIRE_FALSE(replayResult.ended);
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay player refuses records of an unknown type or in a wrong place",
                 "[ReplayRecorder][testRefusedRecords]")
{
    // a record of an unknown type after two good ticks ends the replay with false and keeps the ticks
    const uint16_t headerType = getType(ArenaDefinitions::ReplayRecordType::HEADER);
    const uint16_t inputsType = getType(ArenaDefinitions::ReplayRecordType::TICK_INPUTS);
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)},
                  {inputsType, getEmptyInputsPayload(1)},
                  {inputsType, getEmptyInputsPayload(2)},
                  {99, getEmptyInputsPayload(3)},
                  {inputsType, getEmptyInputsPayload(3)}});
    REQUIRE(replayPlayer->load(path));
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE_FALSE(replayPlayer->play(replayResult));
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(2));
    REQUIRE_FALSE(replayPlayer->stepTick());
    std::remove(path.c_str());

    // the type zero is unknown too, and a second header
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)}, {0, getEmptyInputsPayload(1)}});
    REQUIRE(replayPlayer->load(path));
    REQUIRE_FALSE(replayPlayer->play(replayResult));
    std::remove(path.c_str());
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)},
                  {inputsType, getEmptyInputsPayload(1)},
                  {headerType, getHeaderPayload(1, 9, 2, 50ms)}});
    REQUIRE(replayPlayer->load(path));
    REQUIRE_FALSE(replayPlayer->play(replayResult));
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(1));
    std::remove(path.c_str());

    // a record behind the end record
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)},
                  {inputsType, getEmptyInputsPayload(1)},
                  {getType(ArenaDefinitions::ReplayRecordType::END), getEndPayload(1)},
                  {inputsType, getEmptyInputsPayload(2)}});
    REQUIRE(replayPlayer->load(path));
    REQUIRE_FALSE(replayPlayer->play(replayResult));
    REQUIRE(replayResult.ended);
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(1));
    std::remove(path.c_str());

    // a payload that is no array, and an array that is too short
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)},
                  {inputsType, std::vector<uint8_t>({0xC0})}});
    REQUIRE(replayPlayer->load(path));
    REQUIRE_FALSE(replayPlayer->play(replayResult));
    std::remove(path.c_str());
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)},
                  {inputsType, std::vector<uint8_t>({0x91, 0x01})}});
    REQUIRE(replayPlayer->load(path));
    REQUIRE_FALSE(replayPlayer->play(replayResult));
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay player counts a checksum that the world did not reach",
                 "[ReplayRecorder][testMismatch]")
{
    // checksums after tick 1, 2 and 3, the one of tick 2 is wrong, and one after a tick that was not run
    const uint16_t headerType = getType(ArenaDefinitions::ReplayRecordType::HEADER);
    const uint16_t inputsType = getType(ArenaDefinitions::ReplayRecordType::TICK_INPUTS);
    const uint16_t checksumType = getType(ArenaDefinitions::ReplayRecordType::CHECKSUM);
    World::World referenceWorld(2);
    referenceWorld.step(std::vector<World::PlayerInput>());
    const uint32_t checksumOne = referenceWorld.getChecksum();
    referenceWorld.step(std::vector<World::PlayerInput>());
    referenceWorld.step(std::vector<World::PlayerInput>());
    const uint32_t checksumThree = referenceWorld.getChecksum();
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)},
                  {inputsType, getEmptyInputsPayload(1)},
                  {checksumType, getPairPayload(1, checksumOne)},
                  {inputsType, getEmptyInputsPayload(2)},
                  {checksumType, getPairPayload(2, 12345)},
                  {inputsType, getEmptyInputsPayload(3)},
                  {checksumType, getPairPayload(3, checksumThree)},
                  {checksumType, getPairPayload(9, checksumThree)},
                  {getType(ArenaDefinitions::ReplayRecordType::END), getEndPayload(3)}});
    REQUIRE(replayPlayer->load(path));
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE(replayPlayer->play(replayResult));

    // four checksums, two of them did not match, the first one at tick 2
    REQUIRE(replayResult.checksumCount == static_cast<uint64_t>(4));
    REQUIRE(replayResult.mismatchCount == static_cast<uint64_t>(2));
    REQUIRE(replayResult.firstMismatchTick == static_cast<uint64_t>(2));
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(3));
    REQUIRE(replayResult.ended);
    REQUIRE(ReplayPlayer::getReplayResultText(replayResult)
            == "replay: room 9 seed 2 ticks 3 checksums 4 mismatches 2");
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay player counts a join or a leave that the world does not give",
                 "[ReplayRecorder][testJoinMismatch]")
{
    // the first player of the world gets id 7, a join that says 8 and a leave of a player that is not there
    const uint16_t headerType = getType(ArenaDefinitions::ReplayRecordType::HEADER);
    const uint16_t inputsType = getType(ArenaDefinitions::ReplayRecordType::TICK_INPUTS);
    MessageWriter::MessageWriter joinWriter;
    joinWriter.writeArray(3);
    joinWriter.writeUint(1);
    joinWriter.writeUint(8);
    joinWriter.writeString("ann");
    MessageWriter::MessageWriter goodJoinWriter;
    goodJoinWriter.writeArray(3);
    goodJoinWriter.writeUint(2);
    goodJoinWriter.writeUint(8);
    goodJoinWriter.writeString("bob");
    writeJournal(
        {{headerType, getHeaderPayload(1, 9, 2, 50ms)},
         {getType(ArenaDefinitions::ReplayRecordType::PLAYER_JOINED), joinWriter.getBytes()},
         {inputsType, getEmptyInputsPayload(1)},
         {getType(ArenaDefinitions::ReplayRecordType::PLAYER_JOINED), goodJoinWriter.getBytes()},
         {getType(ArenaDefinitions::ReplayRecordType::PLAYER_LEFT), getPairPayload(2, 40)},
         {inputsType, getEmptyInputsPayload(2)}});
    REQUIRE(replayPlayer->load(path));
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE(replayPlayer->play(replayResult));
    REQUIRE(replayResult.mismatchCount == static_cast<uint64_t>(2));
    REQUIRE(replayResult.firstMismatchTick == static_cast<uint64_t>(1));
    REQUIRE(replayPlayer->getWorld().getPlayerCount() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay player runs the lost ticks before a join and refuses a past join",
                 "[ReplayRecorder][testJoinTicks]")
{
    // the match: tick 1, ticks 2 and 3 lost, a join before tick 4 and its checksum
    const uint16_t headerType = getType(ArenaDefinitions::ReplayRecordType::HEADER);
    const uint16_t inputsType = getType(ArenaDefinitions::ReplayRecordType::TICK_INPUTS);
    const uint16_t joinedType = getType(ArenaDefinitions::ReplayRecordType::PLAYER_JOINED);
    World::World referenceWorld(2);
    referenceWorld.step(std::vector<World::PlayerInput>());
    referenceWorld.step(std::vector<World::PlayerInput>());
    referenceWorld.step(std::vector<World::PlayerInput>());
    const uint16_t playerId = referenceWorld.addPlayer();
    REQUIRE_FALSE(playerId == 0);
    referenceWorld.step(std::vector<World::PlayerInput>());
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)},
                  {inputsType, getEmptyInputsPayload(1)},
                  {joinedType, getJoinPayload(4, playerId, "ann")},
                  {inputsType, getEmptyInputsPayload(4)},
                  {getType(ArenaDefinitions::ReplayRecordType::CHECKSUM),
                   getPairPayload(4, referenceWorld.getChecksum())},
                  {getType(ArenaDefinitions::ReplayRecordType::END), getEndPayload(4)}});

    // the lost ticks run before the join
    REQUIRE(replayPlayer->load(path));
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE(replayPlayer->play(replayResult));
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(4));
    REQUIRE(replayResult.checksumCount == static_cast<uint64_t>(1));
    REQUIRE(replayResult.mismatchCount == static_cast<uint64_t>(0));
    REQUIRE(replayResult.finalChecksum == referenceWorld.getChecksum());
    REQUIRE(replayPlayer->getWorld().getPlayerCount() == static_cast<size_t>(1));
    std::remove(path.c_str());

    // a join of a tick that the world has run is refused
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)},
                  {inputsType, getEmptyInputsPayload(1)},
                  {inputsType, getEmptyInputsPayload(2)},
                  {joinedType, getJoinPayload(2, playerId, "bob")}});
    REQUIRE(replayPlayer->load(path));
    REQUIRE_FALSE(replayPlayer->play(replayResult));
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(2));
    REQUIRE(replayPlayer->getWorld().getPlayerCount() == static_cast<size_t>(0));
    std::remove(path.c_str());

    // a leave of a past tick and an end behind the world are refused too
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)},
                  {inputsType, getEmptyInputsPayload(1)},
                  {getType(ArenaDefinitions::ReplayRecordType::PLAYER_LEFT), getPairPayload(1, 7)}});
    REQUIRE(replayPlayer->load(path));
    REQUIRE_FALSE(replayPlayer->play(replayResult));
    std::remove(path.c_str());
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)},
                  {inputsType, getEmptyInputsPayload(2)},
                  {getType(ArenaDefinitions::ReplayRecordType::END), getEndPayload(1)}});
    REQUIRE(replayPlayer->load(path));
    REQUIRE_FALSE(replayPlayer->play(replayResult));
    REQUIRE_FALSE(replayResult.ended);
}

TEST_CASE_METHOD(
    TestReplayRecorder,
    "Replay player runs the ticks of lost records without inputs and refuses a tick that goes back",
    "[ReplayRecorder][testTickGaps]")
{
    // inputs of tick 1, then tick 4: ticks 2 and 3 are lost and run empty
    const uint16_t headerType = getType(ArenaDefinitions::ReplayRecordType::HEADER);
    const uint16_t inputsType = getType(ArenaDefinitions::ReplayRecordType::TICK_INPUTS);
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)},
                  {inputsType, getEmptyInputsPayload(1)},
                  {inputsType, getEmptyInputsPayload(4)},
                  {getType(ArenaDefinitions::ReplayRecordType::END), getEndPayload(6)}});
    REQUIRE(replayPlayer->load(path));
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE(replayPlayer->play(replayResult));
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(6));
    REQUIRE(replayResult.ended);
    std::remove(path.c_str());

    // a tick that does not rise is refused
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)},
                  {inputsType, getEmptyInputsPayload(3)},
                  {inputsType, getEmptyInputsPayload(3)}});
    REQUIRE(replayPlayer->load(path));
    REQUIRE_FALSE(replayPlayer->play(replayResult));
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(3));
    std::remove(path.c_str());

    // a gap of a million ticks is no lost record
    writeJournal({{headerType, getHeaderPayload(1, 9, 2, 50ms)},
                  {inputsType, getEmptyInputsPayload(1000000)}});
    REQUIRE(replayPlayer->load(path));
    REQUIRE_FALSE(replayPlayer->play(replayResult));
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestReplayRecorder,
                 "Replay player starts again when it loads a second file",
                 "[ReplayRecorder][testReload]")
{
    // a match of 60 ticks is replayed
    uint64_t lastTick = 0;
    uint32_t finalChecksum = 0;
    uint64_t checksumCount = 0;
    recordMatch(2, 60, lastTick, finalChecksum, checksumCount);
    REQUIRE(replayPlayer->load(path));
    ReplayPlayer::ReplayResult replayResult;
    REQUIRE(replayPlayer->play(replayResult));
    REQUIRE(replayResult.tickCount == static_cast<uint64_t>(60));

    // the next load of the same file gives the same result from the start
    REQUIRE(replayPlayer->load(path));
    REQUIRE(replayPlayer->getWorld().getTick() == static_cast<uint64_t>(0));
    REQUIRE_FALSE(replayPlayer->getReplayResult().ended);
    ReplayPlayer::ReplayResult secondResult;
    REQUIRE(replayPlayer->play(secondResult));
    REQUIRE(secondResult.finalChecksum == replayResult.finalChecksum);
    REQUIRE(secondResult.checksumCount == replayResult.checksumCount);

    // a file that fails to load leaves nothing of the match before
    REQUIRE_FALSE(replayPlayer->load("netcom_test_no_such_file.replay"));
    REQUIRE(replayPlayer->getWorld().getTick() == static_cast<uint64_t>(0));
    REQUIRE(replayPlayer->getReplayResult().roomId == static_cast<uint32_t>(0));
}
