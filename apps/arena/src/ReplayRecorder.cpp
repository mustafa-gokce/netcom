#include "../include/ReplayRecorder.h"

#include <algorithm>
#include <fstream>

#include "../../../core/include/Utils.h"
#include "../../../message/include/MessageWriter.h"
#include "../include/ArenaSettings.h"

namespace netcom::ReplayRecorder {

std::string getReplayFileName(const uint32_t roomId, const uint64_t seed)
{
    // room and seed name the match
    return "room-" + std::to_string(roomId) + "-" + std::to_string(seed) + ".replay";
}

ReplayRecorder::ReplayRecorder(const std::string &path)
    : path(path)
    , journal(nullptr)
    , recordCount(0)
{}

ReplayRecorder::~ReplayRecorder()
{
    // close the journal, a match that was not closed has no end record, like a crash
    this->journal.reset(nullptr);
}

bool ReplayRecorder::open(const uint32_t roomId,
                          const uint64_t seed,
                          const std::chrono::milliseconds tickPeriod,
                          const std::chrono::milliseconds wallTime)
{
    // recorder must not be open already
    if (this->journal != nullptr) {
        return false;
    }

    // file must not exist, a journal would append a second match to the first
    {
        const std::ifstream existingFile(this->path, std::ios::in | std::ios::binary);
        if (existingFile.is_open()) {
            // warn the user
            const std::string warningMessage = "Replay recorder refuses the existing file "
                                               + this->path;
            Utils::logWarning(warningMessage);
            return false;
        }
    }

    // create the file
    this->journal.reset(new MessageJournal::MessageJournal(this->path, true));
    if (!this->journal->open()) {
        this->journal.reset(nullptr);
        return false;
    }

    // write the header: arena version, room id, seed and tick period
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(4);
    messageWriter.writeUint(ArenaDefinitions::ARENA_PROTOCOL_VERSION);
    messageWriter.writeUint(roomId);
    messageWriter.writeUint(seed);
    messageWriter.writeUint(static_cast<uint64_t>(std::max<int64_t>(tickPeriod.count(), 0)));
    if (!messageWriter.getValid()) {
        this->journal.reset(nullptr);
        return false;
    }

    // recorder is opened successfully
    return this->append(ArenaDefinitions::ReplayRecordType::HEADER,
                        wallTime,
                        messageWriter.getBytes());
}

bool ReplayRecorder::addPlayerJoined(const uint64_t tick,
                                     const uint16_t entityId,
                                     const std::string &name,
                                     const std::chrono::milliseconds wallTime)
{
    // tick, entity id and name
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(3);
    messageWriter.writeUint(tick);
    messageWriter.writeUint(entityId);
    messageWriter.writeString(name);
    return this->append(ArenaDefinitions::ReplayRecordType::PLAYER_JOINED,
                        wallTime,
                        messageWriter.getBytes());
}

bool ReplayRecorder::addPlayerLeft(const uint64_t tick,
                                   const uint16_t entityId,
                                   const std::chrono::milliseconds wallTime)
{
    // tick and entity id
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(2);
    messageWriter.writeUint(tick);
    messageWriter.writeUint(entityId);
    return this->append(ArenaDefinitions::ReplayRecordType::PLAYER_LEFT,
                        wallTime,
                        messageWriter.getBytes());
}

bool ReplayRecorder::addTickInputs(const uint64_t tick,
                                   const std::vector<World::PlayerInput> &playerInputs,
                                   const std::chrono::milliseconds wallTime)
{
    // tick and the array of entity id, input sequence and input flags
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(2);
    messageWriter.writeUint(tick);
    messageWriter.writeArray(static_cast<uint32_t>(playerInputs.size()));
    std::for_each(playerInputs.cbegin(),
                  playerInputs.cend(),
                  [&messageWriter](const World::PlayerInput &playerInput) {
                      messageWriter.writeArray(3);
                      messageWriter.writeUint(playerInput.entityId);
                      messageWriter.writeUint(playerInput.sequence);
                      messageWriter.writeUint(playerInput.inputFlags);
                  });
    return this->append(ArenaDefinitions::ReplayRecordType::TICK_INPUTS,
                        wallTime,
                        messageWriter.getBytes());
}

bool ReplayRecorder::addChecksum(const uint64_t tick,
                                 const uint32_t checksum,
                                 const std::chrono::milliseconds wallTime)
{
    // tick and checksum
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(2);
    messageWriter.writeUint(tick);
    messageWriter.writeUint(checksum);
    return this->append(ArenaDefinitions::ReplayRecordType::CHECKSUM,
                        wallTime,
                        messageWriter.getBytes());
}

bool ReplayRecorder::close(const uint64_t tick, const std::chrono::milliseconds wallTime)
{
    // recorder must be open
    if (this->journal == nullptr) {
        return false;
    }

    // write the end record with the last tick
    MessageWriter::MessageWriter messageWriter;
    messageWriter.writeArray(1);
    messageWriter.writeUint(tick);
    const bool written = this->append(ArenaDefinitions::ReplayRecordType::END,
                                      wallTime,
                                      messageWriter.getBytes());

    // flush and close the file
    this->journal.reset(nullptr);
    return written;
}

bool ReplayRecorder::getOpened() const
{
    // expose whether the recorder writes
    return this->journal != nullptr;
}

std::string ReplayRecorder::getPath() const
{
    // expose the path
    return this->path;
}

uint64_t ReplayRecorder::getRecordCount() const
{
    // expose the records written
    return this->recordCount;
}

bool ReplayRecorder::append(const ArenaDefinitions::ReplayRecordType replayRecordType,
                            const std::chrono::milliseconds wallTime,
                            const std::vector<uint8_t> &payload)
{
    // recorder must be open
    if (this->journal == nullptr) {
        return false;
    }

    // a failed write closes the recorder with one warning, the room goes on without its replay
    if (payload.empty()
        || !this->journal->append(ArenaDefinitions::fromReplayRecordType(replayRecordType),
                                  wallTime,
                                  payload)) {
        // warn the user
        const std::string warningMessage = "Replay recorder closes " + this->path
                                           + " after a failed write of a "
                                           + std::string(ArenaDefinitions::getReplayRecordTypeText(
                                               replayRecordType))
                                           + " record";
        Utils::logWarning(warningMessage);
        this->journal.reset(nullptr);
        return false;
    }

    // record is written successfully
    ++this->recordCount;
    return true;
}

} // namespace netcom::ReplayRecorder
