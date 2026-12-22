#include "../include/ReplayPlayer.h"

#include <array>
#include <vector>

#include "../../../message/include/MessageReader.h"
#include "../include/ArenaSettings.h"

namespace netcom::ReplayPlayer {

std::string getReplayResultText(const ReplayResult &replayResult)
{
    // the one line of the replay tool
    std::string replayResultText = "replay: room " + std::to_string(replayResult.roomId) + " seed "
                                   + std::to_string(replayResult.seed) + " ticks "
                                   + std::to_string(replayResult.tickCount) + " checksums "
                                   + std::to_string(replayResult.checksumCount) + " mismatches "
                                   + std::to_string(replayResult.mismatchCount);

    // damaged bytes that were skipped
    if (replayResult.skippedByteCount > 0) {
        replayResultText += " skipped " + std::to_string(replayResult.skippedByteCount) + " bytes";
    }

    // expose the text
    return replayResultText;
}

ReplayPlayer::ReplayPlayer()
    : file()
    , messageStreamReader()
    , nextRecord()
    , nextRecordHeld(false)
    , fileEnded(false)
    , world(0)
    , tickPeriod(ArenaSettings::TICK_PERIOD_MSEC)
    , replayResult()
    , loaded(false)
    , failed(false)
{}

ReplayPlayer::~ReplayPlayer() {}

bool ReplayPlayer::load(const std::string &path)
{
    // start without a match
    if (this->file.is_open()) {
        this->file.close();
    }
    this->file.clear();
    this->messageStreamReader.clear();
    this->nextRecord = MessageJournal::JournalRecord();
    this->nextRecordHeld = false;
    this->fileEnded = false;
    this->world = World::World(0);
    this->tickPeriod = ArenaSettings::TICK_PERIOD_MSEC;
    this->replayResult = ReplayResult();
    this->loaded = false;
    this->failed = false;

    // file must be opened as binary, the text mode of Windows changes bytes
    this->file.open(path, std::ios::in | std::ios::binary);
    if (!this->file.is_open()) {
        return false;
    }

    // the first intact record must be a valid header and the record after it must be readable
    if (!this->readNextRecord() || !this->nextRecordHeld
        || ArenaDefinitions::toReplayRecordType(this->nextRecord.recordType)
               != ArenaDefinitions::ReplayRecordType::HEADER
        || !this->readHeader(this->nextRecord) || !this->readNextRecord()) {
        this->file.close();
        this->messageStreamReader.clear();
        this->nextRecordHeld = false;
        this->world = World::World(0);
        this->tickPeriod = ArenaSettings::TICK_PERIOD_MSEC;
        this->replayResult = ReplayResult();
        return false;
    }

    // the records after the header are replayed
    this->loaded = true;

    // file is loaded successfully
    return true;
}

bool ReplayPlayer::stepTick()
{
    // file must be loaded and the replay must not have failed
    if (!this->loaded || this->failed) {
        return false;
    }

    // apply records until one of them ran a tick
    bool tickRun = false;
    while (!tickRun && this->nextRecordHeld) {
        if (!this->applyNextRecord(tickRun)) {
            this->failed = true;
            return false;
        }
    }

    // the checksums of the tick follow its inputs
    while (tickRun && this->nextRecordHeld
           && ArenaDefinitions::toReplayRecordType(this->nextRecord.recordType)
                  == ArenaDefinitions::ReplayRecordType::CHECKSUM) {
        bool checksumRun = false;
        if (!this->applyNextRecord(checksumRun)) {
            this->failed = true;
            return false;
        }
    }

    // expose whether a tick ran
    return tickRun;
}

bool ReplayPlayer::play(ReplayResult &playedResult)
{
    // replay every tick, a malformed record ends it
    bool tickRun = this->stepTick();
    while (tickRun) {
        tickRun = this->stepTick();
    }

    // expose the result so far
    playedResult = this->getReplayResult();
    return this->loaded && !this->failed;
}

const World::World &ReplayPlayer::getWorld() const
{
    // expose the world
    return this->world;
}

ReplayResult ReplayPlayer::getReplayResult() const
{
    // the world knows the ticks and the final checksum
    ReplayResult currentResult = this->replayResult;
    currentResult.tickCount = this->world.getTick();
    currentResult.finalChecksum = this->world.getChecksum();

    // expose the result
    return currentResult;
}

std::chrono::milliseconds ReplayPlayer::getTickPeriod() const
{
    // expose the tick period
    return this->tickPeriod;
}

bool ReplayPlayer::getEnded() const
{
    // expose whether every record of the file is replayed
    return this->loaded && !this->nextRecordHeld;
}

bool ReplayPlayer::readNextRecord()
{
    // nothing is held until a record is whole
    this->nextRecordHeld = false;

    // feed chunks until a record is whole or the file has ended
    static constexpr size_t chunkSize = 4096;
    Definitions::MessageStatusType messageStatusType = this->messageStreamReader.next(
        this->nextRecord);
    while (messageStatusType == Definitions::MessageStatusType::TRUNCATED && !this->fileEnded) {
        // a short chunk ends the file
        std::array<char, chunkSize> chunk = {};
        this->file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        this->messageStreamReader.feed(reinterpret_cast<const uint8_t *>(chunk.data()),
                                       static_cast<size_t>(this->file.gcount()));
        if (!this->file.good()) {
            // file must not fail
            if (this->file.bad()) {
                return false;
            }

            // the reader holds the rest, the file closes so that it can be removed or moved, also on Windows
            this->fileEnded = true;
            this->file.close();
            this->messageStreamReader.endStream();
        }
        messageStatusType = this->messageStreamReader.next(this->nextRecord);
    }

    // count the skipped bytes, memory must suffice
    this->replayResult.skippedByteCount = this->messageStreamReader.getSkippedByteCount();
    if (messageStatusType == Definitions::MessageStatusType::OUT_OF_MEMORY) {
        return false;
    }

    // a record is held unless the file has ended
    this->nextRecordHeld = messageStatusType == Definitions::MessageStatusType::DECODED;

    // file is read successfully
    return true;
}

bool ReplayPlayer::applyNextRecord(bool &tickRun)
{
    // record must be applied, then the one after it is read ahead
    return this->applyRecord(this->nextRecord, tickRun) && this->readNextRecord();
}

bool ReplayPlayer::readHeader(const MessageJournal::JournalRecord &journalRecord)
{
    // payload must be an array of arena version, room id, seed and tick period
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    if (messageReader.open(journalRecord.payload.data(), journalRecord.payload.size())
            != Definitions::MessageStatusType::DECODED
        || !MessageReader::readArray(messageReader.getObject(), 4, elements)) {
        return false;
    }

    // get header arguments
    uint8_t version = 0;
    uint32_t roomId = 0;
    uint64_t seed = 0;
    uint32_t tickPeriodCount = 0;
    if (!MessageReader::readUint8(elements.at(0), version)
        || !MessageReader::readUint32(elements.at(1), roomId)
        || !MessageReader::readUint64(elements.at(2), seed)
        || !MessageReader::readUint32(elements.at(3), tickPeriodCount)) {
        return false;
    }

    // version must be one that this build knows, the tick period must be positive
    if (version < ArenaDefinitions::MINIMUM_ARENA_PROTOCOL_VERSION
        || version > ArenaDefinitions::ARENA_PROTOCOL_VERSION || tickPeriodCount == 0) {
        return false;
    }

    // rebuild the world from the seed
    this->world = World::World(seed);
    this->tickPeriod = std::chrono::milliseconds(tickPeriodCount);
    this->replayResult.roomId = roomId;
    this->replayResult.seed = seed;

    // header is read successfully
    return true;
}

bool ReplayPlayer::applyRecord(const MessageJournal::JournalRecord &journalRecord, bool &tickRun)
{
    // the end record is the last one
    if (this->replayResult.ended) {
        return false;
    }

    // payload must be an array
    MessageReader::MessageReader messageReader;
    std::vector<msgpack::object> elements;
    const ArenaDefinitions::ReplayRecordType replayRecordType = ArenaDefinitions::toReplayRecordType(
        journalRecord.recordType);
    if (messageReader.open(journalRecord.payload.data(), journalRecord.payload.size())
            != Definitions::MessageStatusType::DECODED
        || !MessageReader::readArray(messageReader.getObject(), 1, elements)) {
        return false;
    }

    // a join and a leave happen before the inputs of their tick
    uint64_t tick = 0;
    if (replayRecordType == ArenaDefinitions::ReplayRecordType::PLAYER_JOINED
        || replayRecordType == ArenaDefinitions::ReplayRecordType::PLAYER_LEFT) {
        // get join or leave arguments
        uint16_t entityId = 0;
        std::string name;
        const bool joined = replayRecordType == ArenaDefinitions::ReplayRecordType::PLAYER_JOINED;
        const size_t minimumCount = joined ? 3 : 2;
        if (elements.size() < minimumCount || !MessageReader::readUint64(elements.at(0), tick)
            || !MessageReader::readUint16(elements.at(1), entityId)
            || (joined
                && !MessageReader::readString(elements.at(2),
                                              ArenaSettings::MAXIMUM_NAME_SIZE,
                                              name))) {
            return false;
        }

        // tick must follow the world, lost ticks run without inputs
        if (tick <= this->world.getTick() || !this->catchUp(tick - 1)) {
            return false;
        }

        // the world must give the recorded id or remove it, otherwise the replay parted from the match
        const bool matched = joined ? this->world.addPlayer() == entityId
                                    : this->world.removePlayer(entityId);
        if (!matched) {
            this->addMismatch(tick);
        }
        return true;
    }

    // inputs of a tick, the world runs it
    if (replayRecordType == ArenaDefinitions::ReplayRecordType::TICK_INPUTS) {
        // get tick arguments
        std::vector<msgpack::object> inputElements;
        if (elements.size() < 2 || !MessageReader::readUint64(elements.at(0), tick)
            || !MessageReader::readArray(elements.at(1), 0, inputElements)) {
            return false;
        }
        std::vector<World::PlayerInput> playerInputs;
        for (size_t index = 0; index < inputElements.size(); ++index) {
            std::vector<msgpack::object> fieldElements;
            World::PlayerInput playerInput;
            if (!MessageReader::readArray(inputElements.at(index), 3, fieldElements)
                || !MessageReader::readUint16(fieldElements.at(0), playerInput.entityId)
                || !MessageReader::readUint64(fieldElements.at(1), playerInput.sequence)
                || !MessageReader::readUint8(fieldElements.at(2), playerInput.inputFlags)) {
                return false;
            }
            playerInputs.push_back(playerInput);
        }

        // tick must follow the world, the ticks of lost records run without inputs
        if (tick <= this->world.getTick() || !this->catchUp(tick - 1)) {
            return false;
        }
        this->world.step(playerInputs);
        tickRun = true;
        return true;
    }

    // checksum after a tick
    if (replayRecordType == ArenaDefinitions::ReplayRecordType::CHECKSUM) {
        // get checksum arguments
        uint32_t checksum = 0;
        if (elements.size() < 2 || !MessageReader::readUint64(elements.at(0), tick)
            || !MessageReader::readUint32(elements.at(1), checksum)) {
            return false;
        }

        // the world must stand at the tick and reach the checksum
        ++this->replayResult.checksumCount;
        if (this->world.getTick() != tick || this->world.getChecksum() != checksum) {
            this->addMismatch(tick);
        }
        return true;
    }

    // end of the match with its last tick
    if (replayRecordType == ArenaDefinitions::ReplayRecordType::END) {
        // get end arguments, the tick must not lie behind the world
        if (!MessageReader::readUint64(elements.at(0), tick) || tick < this->world.getTick()
            || !this->catchUp(tick)) {
            return false;
        }
        this->replayResult.ended = true;
        return true;
    }

    // a record of an unknown type or a second header ends the replay
    return false;
}

bool ReplayPlayer::catchUp(const uint64_t tick)
{
    // a gap longer than ten minutes of the tick period is no lost record
    static constexpr uint64_t maximumGapTicks = 12000;
    if (tick > this->world.getTick() && tick - this->world.getTick() > maximumGapTicks) {
        return false;
    }

    // run the ticks of the lost records without inputs
    while (this->world.getTick() < tick) {
        this->world.step(std::vector<World::PlayerInput>());
    }

    // world is caught up successfully
    return true;
}

void ReplayPlayer::addMismatch(const uint64_t tick)
{
    // the first one names the tick where the builds parted
    if (this->replayResult.mismatchCount == 0) {
        this->replayResult.firstMismatchTick = tick;
    }
    ++this->replayResult.mismatchCount;
}

} // namespace netcom::ReplayPlayer
