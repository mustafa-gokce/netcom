#include "../include/RecordWriter.h"

#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Poller.h"
#include "../include/FleetSettings.h"

namespace netcom::RecordWriter {

RecordWriter::RecordWriter(Context::Context &context,
                           const Clock::Clock &clock,
                           const std::string_view name,
                           const std::string &inputEndpoint,
                           const std::string &directory,
                           const uint64_t rotateSize)
    : GenericWorker::GenericWorker(context, clock, name)
    , inputEndpoint(inputEndpoint)
    , rotateSize(rotateSize)
    , inputSocket(context, Definitions::SocketType::PULL, std::string(name) + ".input")
    , recordingIndex(directory)
    , journal()
    , openingFileName()
    , fileSize(0)
    , nextFlushTime(std::chrono::milliseconds::zero())
    , recordCount(0)
    , failedCount(0)
    , fileCount(0)
    , stopRequested(false)
{}

RecordWriter::~RecordWriter()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

void RecordWriter::stop()
{
    // ask the loop to end, it reads the flag after every poll of at most the poll period
    this->stopRequested = true;

    // join the thread from the thread that started it
    this->GenericWorker::stop();
}

uint64_t RecordWriter::getRecordCount() const
{
    // expose the number of records written
    return this->recordCount;
}

uint64_t RecordWriter::getFailedCount() const
{
    // expose the number of records that failed
    return this->failedCount;
}

uint64_t RecordWriter::getFileCount() const
{
    // expose the number of journal files of this run
    return this->fileCount;
}

bool RecordWriter::openSockets(Reactor::Reactor &reactor)
{
    // a new run starts without a stop request
    this->stopRequested = false;

    // an index that does not read is never replaced, it holds the recording
    if (!this->recordingIndex.load()) {
        // warn the user
        const std::string warningMessage = "The writer " + this->getName()
                                           + " does not start on an index that it can not read";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // notify the user
    const std::string startingDebugMessage = "Starting the RecordWriter on " + this->inputEndpoint;
    Utils::logDebug(startingDebugMessage);

    // input must open and bind
    SocketOptions::SocketOptions socketOptions;
    socketOptions.receiveHighWaterMark = FleetSettings::DURABLE_HIGH_WATER_MARK;
    if (this->inputSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED
        || this->inputSocket.bind(this->inputEndpoint) != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // the first file of this run must open, a directory that does not exist fails here
    if (!this->rotate()) {
        return false;
    }

    // watch the input
    [[maybe_unused]] const size_t inputIndex = reactor.addSocket(this->inputSocket);

    // the first flush is due after one period
    this->nextFlushTime = this->getClock().getTime() + FleetSettings::RECORDER_FLUSH_PERIOD_MSEC;

    // notify the user
    const std::string startedDebugMessage = "Started the RecordWriter on " + this->inputEndpoint;
    Utils::logDebug(startedDebugMessage);

    // sockets opened successfully
    return true;
}

void RecordWriter::closeSockets()
{
    // the records that the owner handed over before the stop are written first
    this->receiveRecords();

    // flush and close the journal
    if (this->journal != nullptr) {
        this->journal->close();
        this->journal.reset(nullptr);
    }

    // save the index of the files of this run
    if (this->fileCount > 0 && !this->recordingIndex.save()) {
        // warn the user
        const std::string warningMessage = "The writer " + this->getName()
                                           + " could not save its index at the stop";
        Utils::logWarning(warningMessage);
    }

    // free the in-process endpoint before the close
    if (this->inputSocket.getOpened() && !this->getContext().getShutDown()) {
        [[maybe_unused]] const Definitions::SocketStatusType unbindStatusType
            = this->inputSocket.unbind(this->inputEndpoint);
    }

    // close the socket in the thread that owns it
    this->inputSocket.close();

    // notify the user
    const std::string closedDebugMessage = "Closed the RecordWriter on " + this->inputEndpoint;
    Utils::logDebug(closedDebugMessage);
}

void RecordWriter::runLoop(Reactor::Reactor &reactor)
{
    // NOTE: a Ctrl-C clears the stop flag of the process, the writer runs on until its owner stops it
    while (!this->stopRequested) {
        // poll once, the end of the context or a failed poll ends the loop
        const Poller::PollStatusType pollStatusType = reactor.runOnce(Settings::POLL_PERIOD_MSEC);
        if (pollStatusType == Poller::PollStatusType::TERMINATED
            || pollStatusType == Poller::PollStatusType::FAILED) {
            return;
        }
    }
}

void RecordWriter::onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                                     std::vector<zmq::message_t> &frames)
{
    // message must be the record type and the envelope
    static constexpr size_t recordTypeSize = 2;
    static constexpr size_t recordFrameCount = 2;
    static constexpr size_t recordTypeShift = 8;
    static constexpr size_t recordOverheadSize = 32;
    if (frames.size() != recordFrameCount || frames.at(0).size() != recordTypeSize) {
        // keep track of the record and warn the user
        ++this->failedCount;
        const std::string warningMessage = "The writer " + this->getName()
                                           + " got a message that is not a record";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // a journal that is not open loses the record until the next maintenance opens a file
    if (this->journal == nullptr) {
        // keep track of the record and warn the user
        ++this->failedCount;
        const std::string warningMessage = "The writer " + this->getName()
                                           + " has no open journal file, a record is lost";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // read the record type, big-endian
    const uint8_t *typeBytes = frames.at(0).data<uint8_t>();
    const uint16_t recordType = static_cast<uint16_t>((typeBytes[0] << recordTypeShift)
                                                      | typeBytes[1]);

    // append the envelope with the wall time of the clock
    const uint8_t *envelopeBytes = frames.at(1).data<uint8_t>();
    const std::vector<uint8_t> payload(envelopeBytes, envelopeBytes + frames.at(1).size());
    const std::chrono::milliseconds wallTime = this->getClock().getWallTime();
    if (!this->journal->append(recordType, wallTime, payload)) {
        // keep track of the record, warn the user and go on in the next file
        ++this->failedCount;
        const std::string warningMessage = "The writer " + this->getName()
                                           + " could not write a record to "
                                           + this->journal->getPath() + ", the next file follows";
        Utils::logWarning(warningMessage);
        [[maybe_unused]] const bool rotated = this->rotate();
        return;
    }

    // keep track of the record
    this->recordingIndex.addRecord(wallTime);
    ++this->recordCount;
    this->fileSize += payload.size() + recordOverheadSize;

    // the journal rotates when its file passed the rotate size
    if (this->fileSize >= this->rotateSize) {
        [[maybe_unused]] const bool rotated = this->rotate();
    }
}

void RecordWriter::maintain(const std::chrono::milliseconds currentTime)
{
    // the flush is due every period
    if (currentTime < this->nextFlushTime) {
        return;
    }
    this->nextFlushTime = currentTime + FleetSettings::RECORDER_FLUSH_PERIOD_MSEC;

    // a file that did not open is tried again
    if (this->journal == nullptr) {
        [[maybe_unused]] const bool rotated = this->rotate();
        return;
    }

    // hand the records to the system and save the index
    if (!this->journal->flush()) {
        // keep track of the failure and go on in the next file
        ++this->failedCount;
        const std::string warningMessage = "The writer " + this->getName()
                                           + " could not flush its journal, the next file follows";
        Utils::logWarning(warningMessage);
        [[maybe_unused]] const bool rotated = this->rotate();
        return;
    }
    if (!this->recordingIndex.save()) {
        // warn the user
        const std::string warningMessage = "The writer " + this->getName()
                                           + " could not save its index";
        Utils::logWarning(warningMessage);
    }
}

bool RecordWriter::rotate()
{
    // close the current file, which flushes it
    if (this->journal != nullptr) {
        this->journal->close();
        this->journal.reset(nullptr);
    }

    // the next file of the index, the oldest ones beyond the maximum leave the disk and the index
    if (this->openingFileName.empty()) {
        this->openingFileName = this->recordingIndex.addFile();
        [[maybe_unused]] const size_t removedCount = this->recordingIndex.removeOldFiles(
            FleetSettings::MAXIMUM_JOURNAL_FILE_COUNT);
    }

    // the file must open
    const std::string path = this->recordingIndex.getPath(this->openingFileName);
    this->journal.reset(new MessageJournal::MessageJournal(path, false));
    if (!this->journal->open()) {
        // warn the user
        const std::string warningMessage = "The writer " + this->getName() + " can not open "
                                           + path;
        Utils::logWarning(warningMessage);

        // do not proceed further
        this->journal.reset(nullptr);
        return false;
    }

    // keep track of the file and save the index with it
    this->openingFileName.clear();
    this->fileSize = 0;
    ++this->fileCount;
    if (!this->recordingIndex.save()) {
        // warn the user
        const std::string warningMessage = "The writer " + this->getName()
                                           + " could not save its index";
        Utils::logWarning(warningMessage);
    }

    // file opened successfully
    return true;
}

void RecordWriter::receiveRecords()
{
    // input must be open in a context that runs
    if (!this->inputSocket.getOpened() || this->getContext().getShutDown()) {
        return;
    }

    // receive what waits in the queues of the PUSH and of the PULL, the owner sends nothing more
    static constexpr size_t queueCount = 2;
    const size_t maximumRecordCount = static_cast<size_t>(FleetSettings::DURABLE_HIGH_WATER_MARK)
                                      * queueCount;
    size_t receivedRecordCount = 0;
    while (receivedRecordCount < maximumRecordCount) {
        // receive the next record without waiting
        std::vector<zmq::message_t> frames;
        const Definitions::SocketStatusType socketStatusType = this->inputSocket.receive(frames,
                                                                                         true);
        ++receivedRecordCount;

        // a message above the frame count was dropped by the socket, which counts as a failed record
        if (socketStatusType == Definitions::SocketStatusType::TOO_MANY_FRAMES) {
            ++this->failedCount;
            continue;
        }

        // input must have had another record
        if (socketStatusType != Definitions::SocketStatusType::RECEIVED) {
            return;
        }

        // write it like one of the loop
        this->onReceivedMessage(0, frames);
    }
}

} // namespace netcom::RecordWriter
