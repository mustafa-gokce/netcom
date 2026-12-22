#include "../include/Replayer.h"

#include <algorithm>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Utils.h"

namespace netcom::Replayer {

Replayer::Replayer(const std::string &directory, ReplayHandler::ReplayHandler &replayHandler)
    : replayHandler(replayHandler)
    , recordingIndex(directory)
    , streamReader()
    , stream()
    , fileIndex(0)
    , fileOffset(0)
    , consumedOffset(0)
    , reportedSkippedByteCount(0)
    , fileOpened(false)
    , streamEnded(false)
    , waitingRecord()
    , recordWaiting(false)
    , started(false)
    , startTime(std::chrono::milliseconds::zero())
    , firstWallTime(std::chrono::milliseconds::zero())
    , recordCount(0)
    , skippedByteCount(0)
    , skipCount(0)
{}

bool Replayer::open()
{
    // index must read
    if (!this->recordingIndex.load()) {
        return false;
    }

    // index must name a file
    return !this->recordingIndex.getIndexEntries().empty();
}

bool Replayer::replay(const std::chrono::milliseconds currentTime, const uint32_t speed)
{
    // the first call sets the start and reads the first record, its time is the origin
    if (!this->started) {
        this->started = true;
        this->startTime = currentTime;
        if (!this->readNextRecord()) {
            return false;
        }
        this->firstWallTime = this->waitingRecord.wallTime;
    }

    // hand the records that are due, up to the end of the recording
    while (true) {
        // record must be read
        if (!this->recordWaiting && !this->readNextRecord()) {
            return false;
        }

        // record is due when the time since the start reached its time divided by the speed
        if (speed != 0) {
            const std::chrono::milliseconds dueTime = (this->waitingRecord.wallTime
                                                       - this->firstWallTime)
                                                      / static_cast<int64_t>(speed);
            if (currentTime - this->startTime < dueTime) {
                return true;
            }
        }

        // notify the handler about the record
        this->replayHandler.onReplayedRecord(this->waitingRecord);
        this->recordWaiting = false;
        ++this->recordCount;
    }
}

uint64_t Replayer::getRecordCount() const
{
    // expose the number of records replayed
    return this->recordCount;
}

uint64_t Replayer::getSkippedByteCount() const
{
    // expose the number of corrupt bytes skipped
    return this->skippedByteCount;
}

uint64_t Replayer::getSkipCount() const
{
    // expose the number of skips
    return this->skipCount;
}

size_t Replayer::getFileCount() const
{
    // expose the number of files of the recording
    return this->recordingIndex.getIndexEntries().size();
}

bool Replayer::readNextRecord()
{
    // read until a record is found or the files end
    static constexpr size_t chunkSize = 65536;
    while (true) {
        // the next file of the index opens when none is open
        if (!this->fileOpened) {
            // files must be left
            if (this->fileIndex >= this->recordingIndex.getIndexEntries().size()) {
                return false;
            }

            // a file that does not open is reported and skipped
            if (!this->openFile()) {
                const std::string fileName
                    = this->recordingIndex.getIndexEntries().at(this->fileIndex).fileName;
                ++this->skipCount;
                this->replayHandler.onSkippedBytes(fileName, 0, 0);
                ++this->fileIndex;
                continue;
            }
        }

        // an intact record is handed out with the skip that came before it
        const Definitions::MessageStatusType messageStatusType = this->streamReader.next(
            this->waitingRecord);
        if (messageStatusType == Definitions::MessageStatusType::DECODED) {
            this->reportSkippedBytes();
            this->consumedOffset = this->fileOffset - this->streamReader.getBufferedSize();
            this->recordWaiting = true;
            return true;
        }

        // the reader needs the next chunk of the file, or the end of the stream
        if (messageStatusType == Definitions::MessageStatusType::TRUNCATED && !this->streamEnded) {
            std::vector<char> chunk(chunkSize);
            this->stream.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            const size_t readSize = static_cast<size_t>(this->stream.gcount());
            if (readSize > 0) {
                this->streamReader.feed(reinterpret_cast<const uint8_t *>(chunk.data()), readSize);
                this->fileOffset += readSize;
            } else {
                this->streamReader.endStream();
                this->streamEnded = true;
            }
            continue;
        }

        // a reader that can not go on leaves the rest of the file, which is reported as skipped
        if (messageStatusType != Definitions::MessageStatusType::TRUNCATED) {
            const std::string fileName
                = this->recordingIndex.getIndexEntries().at(this->fileIndex).fileName;
            this->stream.clear();
            this->stream.seekg(0, std::ios::end);
            const uint64_t fileSize = static_cast<uint64_t>(
                std::max(static_cast<std::streamoff>(this->stream.tellg()),
                         static_cast<std::streamoff>(this->fileOffset)));
            const uint64_t restSize = fileSize - this->consumedOffset;
            this->reportedSkippedByteCount = this->streamReader.getSkippedByteCount();
            this->skippedByteCount += restSize;
            ++this->skipCount;
            const std::string warningMessage = "The replay left " + std::to_string(restSize)
                                               + " bytes of " + fileName + " at offset "
                                               + std::to_string(this->consumedOffset) + ": "
                                               + std::string(Definitions::getMessageStatusTypeText(
                                                   messageStatusType));
            Utils::logWarning(warningMessage);
            this->replayHandler.onSkippedBytes(fileName, this->consumedOffset, restSize);
        }

        // the bytes of a torn tail count as skipped, then the next file follows
        this->reportSkippedBytes();
        this->stream.close();
        this->fileOpened = false;
        ++this->fileIndex;
    }
}

void Replayer::reportSkippedBytes()
{
    // the reader must have skipped bytes since the last report
    const size_t skippedSize = this->streamReader.getSkippedByteCount()
                               - this->reportedSkippedByteCount;
    if (skippedSize == 0) {
        return;
    }

    // keep track of the skip and warn the user
    const std::string fileName = this->recordingIndex.getIndexEntries().at(this->fileIndex).fileName;
    this->reportedSkippedByteCount += skippedSize;
    this->skippedByteCount += skippedSize;
    ++this->skipCount;
    const std::string warningMessage = "The replay skipped " + std::to_string(skippedSize)
                                       + " corrupt bytes of " + fileName + " at offset "
                                       + std::to_string(this->consumedOffset);
    Utils::logWarning(warningMessage);

    // notify the handler about the skip
    this->replayHandler.onSkippedBytes(fileName, this->consumedOffset, skippedSize);
}

bool Replayer::openFile()
{
    // the file of the index must open
    const std::string path = this->recordingIndex.getPath(
        this->recordingIndex.getIndexEntries().at(this->fileIndex).fileName);
    this->stream.close();
    this->stream.clear();
    this->stream.open(path, std::ios::in | std::ios::binary);
    if (!this->stream.is_open()) {
        // warn the user
        const std::string warningMessage = "The replay can not open " + path;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // the reader starts at the first byte
    this->streamReader.clear();
    this->fileOffset = 0;
    this->consumedOffset = 0;
    this->reportedSkippedByteCount = 0;
    this->streamEnded = false;
    this->fileOpened = true;

    // file opened successfully
    return true;
}

} // namespace netcom::Replayer
