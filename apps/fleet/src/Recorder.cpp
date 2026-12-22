#include "../include/Recorder.h"

#include <algorithm>

#include "../../../core/include/Endpoint.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/Envelope.h"
#include "../include/DurableIngest.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetSettings.h"

namespace netcom::Recorder {

Recorder::Recorder(Context::Context &context,
                   const Clock::Clock &clock,
                   const std::string_view name,
                   const std::vector<std::string> &sourceEndpoints,
                   const std::string &directory,
                   const uint64_t rotateSize,
                   const SocketOptions::SocketOptions &sourceSocketOptions)
    : GenericWorker::GenericWorker(context, clock, name)
    , sourceEndpoints(sourceEndpoints)
    , sourceSocketOptions(sourceSocketOptions)
    , writerEndpoint(Endpoint::getInprocEndpoint(std::string(name) + ".writer"))
    , recordWriter(context,
                   clock,
                   std::string(name) + ".writer",
                   this->writerEndpoint,
                   directory,
                   rotateSize)
    , sourceSocket(context, Definitions::SocketType::PULL, std::string(name) + ".source")
    , writerSocket(context, Definitions::SocketType::PUSH, std::string(name) + ".push")
    , pendingFrames()
    , pending(false)
    , stopRequested(false)
    , receivedCount(0)
    , malformedCount(0)
    , refusedCount(0)
{}

Recorder::~Recorder()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

void Recorder::stop()
{
    // ask the loop to end, it reads the flag after every poll of at most the poll period
    this->stopRequested = true;

    // join the thread from the thread that started it, its close stops the writer
    this->GenericWorker::stop();
}

uint64_t Recorder::getReceivedCount() const
{
    // expose the number of batches received
    return this->receivedCount;
}

uint64_t Recorder::getMalformedCount() const
{
    // expose the number of messages dropped
    return this->malformedCount;
}

uint64_t Recorder::getRecordCount() const
{
    // expose the number of records that the writer wrote
    return this->recordWriter.getRecordCount();
}

uint64_t Recorder::getFailedCount() const
{
    // expose the records that failed in the writer and those that it did not take
    return this->recordWriter.getFailedCount() + this->refusedCount;
}

uint64_t Recorder::getFileCount() const
{
    // expose the number of journal files of this run
    return this->recordWriter.getFileCount();
}

bool Recorder::openSockets([[maybe_unused]] Reactor::Reactor &reactor)
{
    // a new run starts without a stop request and without a waiting record
    this->stopRequested = false;
    this->pendingFrames.clear();
    this->pending = false;

    // the writer runs before the PUSH connects to it
    if (!this->recordWriter.start()) {
        return false;
    }

    // notify the user
    const std::string startingDebugMessage = "Starting the Recorder on "
                                             + std::to_string(this->sourceEndpoints.size())
                                             + " sources";
    Utils::logDebug(startingDebugMessage);

    // the inproc PUSH holds the records that wait for the writer
    SocketOptions::SocketOptions writerSocketOptions;
    writerSocketOptions.sendHighWaterMark = FleetSettings::DURABLE_HIGH_WATER_MARK;
    if (this->writerSocket.open(writerSocketOptions) != Definitions::SocketStatusType::OPENED
        || this->writerSocket.connect(this->writerEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // the PULL connects to the durable output of every node
    if (this->sourceSocket.open(DurableIngest::getDurableSocketOptions(this->sourceSocketOptions))
        != Definitions::SocketStatusType::OPENED) {
        return false;
    }
    const bool connected = std::all_of(this->sourceEndpoints.cbegin(),
                                       this->sourceEndpoints.cend(),
                                       [this](const std::string &sourceEndpoint) {
                                           return this->sourceSocket.connect(sourceEndpoint)
                                                  == Definitions::SocketStatusType::CONNECTED;
                                       });
    if (!connected) {
        return false;
    }

    // notify the user
    const std::string startedDebugMessage = "Started the Recorder on "
                                            + std::to_string(this->sourceEndpoints.size())
                                            + " sources";
    Utils::logDebug(startedDebugMessage);

    // sockets opened successfully, the loop polls them itself
    return true;
}

void Recorder::closeSockets()
{
    // the record that waits and the batches in the queue of the PULL still go to the writer
    this->drainBatches();

    // close the sockets in the thread that owns them, the records in the pipe of the writer stay readable
    this->sourceSocket.close();
    this->writerSocket.close();

    // the writer writes every record that it got, flushes and saves its index
    this->recordWriter.stop();

    // notify the user
    const std::string closedDebugMessage = "Closed the Recorder after "
                                           + std::to_string(this->receivedCount.load())
                                           + " batches";
    Utils::logDebug(closedDebugMessage);
}

void Recorder::runLoop([[maybe_unused]] Reactor::Reactor &reactor)
{
    // one poller waits for room in the writer, the other one for the batches of the proxy nodes
    Poller::Poller writerPoller;
    [[maybe_unused]] const size_t writerIndex = writerPoller.add(this->writerSocket,
                                                                 Poller::PollEventType::WRITABLE);
    Poller::Poller sourcePoller;
    [[maybe_unused]] const size_t sourceIndex = sourcePoller.add(this->sourceSocket,
                                                                 Poller::PollEventType::READABLE);

    // run until a stop request, the stop flag of the process or the end of the context
    while (!this->stopRequested && Utils::getRunning()) {
        // NOTE: the PULL is not polled while the writer is full, so its queue and those up to the devices fill up
        Poller::PollStatusType pollStatusType = writerPoller.poll(Settings::POLL_PERIOD_MSEC);
        if (pollStatusType == Poller::PollStatusType::TERMINATED
            || pollStatusType == Poller::PollStatusType::FAILED) {
            break;
        }

        // the writer with room takes the record that waits first
        if (pollStatusType != Poller::PollStatusType::READY
            || (this->pending && !this->sendPendingRecord())) {
            continue;
        }

        // then the batches of the proxy nodes, poll must not fail in a context that runs
        pollStatusType = sourcePoller.poll(Settings::POLL_PERIOD_MSEC);
        if (pollStatusType == Poller::PollStatusType::TERMINATED
            || pollStatusType == Poller::PollStatusType::FAILED) {
            break;
        }
        if (pollStatusType == Poller::PollStatusType::READY) {
            [[maybe_unused]] const bool batchesLeft = this->receiveBatches(writerPoller);
        }
    }
}

void Recorder::onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                                 [[maybe_unused]] std::vector<zmq::message_t> &frames)
{
    // the loop reads its sockets itself, the reactor watches none of them
}

void Recorder::maintain([[maybe_unused]] const std::chrono::milliseconds currentTime)
{
    // the recorder has no timers, its writer keeps the flush period
}

bool Recorder::receiveBatches(Poller::Poller &writerPoller)
{
    // receive at most a full queue of batches, so that a flood does not starve the stop flag
    const size_t maximumBatchCount = static_cast<size_t>(
        FleetSettings::RECORDER_RECEIVE_HIGH_WATER_MARK);
    size_t receivedBatchCount = 0;
    while (receivedBatchCount < maximumBatchCount) {
        // the writer must have room before the next batch is taken
        if (writerPoller.poll(std::chrono::milliseconds::zero()) != Poller::PollStatusType::READY) {
            return true;
        }

        // receive the next batch without waiting
        std::vector<zmq::message_t> frames;
        const Definitions::SocketStatusType socketStatusType = this->sourceSocket.receive(frames,
                                                                                          true);
        ++receivedBatchCount;

        // a message above the frame count was dropped whole by the socket, which counts as malformed
        if (socketStatusType == Definitions::SocketStatusType::TOO_MANY_FRAMES) {
            ++this->malformedCount;
            continue;
        }

        // the PULL must have had another batch
        if (socketStatusType != Definitions::SocketStatusType::RECEIVED) {
            return false;
        }

        // a batch becomes the record that waits, and the writer with room takes it at once
        if (this->takeBatch(frames) && !this->sendPendingRecord()) {
            return true;
        }
    }

    // a full queue was taken, more may wait
    return true;
}

bool Recorder::takeBatch(const std::vector<zmq::message_t> &frames)
{
    // message must be the device frame and the envelope frame of a batch
    static constexpr size_t batchFrameCount = 2;
    static constexpr uint64_t warningInterval = 1000;
    bool batch = frames.size() == batchFrameCount && !frames.at(0).empty()
                 && frames.at(0).size() <= FleetDefinitions::MAXIMUM_DEVICE_NAME_SIZE;
    Envelope::Envelope envelope;
    if (batch) {
        batch = Envelope::readEnvelope(frames.at(1).data<uint8_t>(), frames.at(1).size(), envelope)
                    == Definitions::MessageStatusType::DECODED
                && (envelope.getMessageType()
                        == FleetDefinitions::fromFleetMessageType(
                            FleetDefinitions::FleetMessageType::ROW_BATCH)
                    || envelope.getMessageType()
                           == FleetDefinitions::fromFleetMessageType(
                               FleetDefinitions::FleetMessageType::COLUMN_BATCH));
    }
    if (!batch) {
        // keep track of the message, the first one and then one in every thousand is reported
        const uint64_t currentMalformedCount = ++this->malformedCount;
        if (currentMalformedCount % warningInterval == 1) {
            const std::string warningMessage
                = "The Recorder dropped a message that is not a batch, "
                  + std::to_string(currentMalformedCount) + " so far";
            Utils::logWarning(warningMessage);
        }

        // do not proceed further
        return false;
    }

    // the record is its type, big-endian, and the bytes of the envelope
    static constexpr uint16_t byteMask = 0xFF;
    static constexpr uint16_t byteShift = 8;
    const uint16_t recordType = envelope.getMessageType();
    const std::vector<uint8_t> recordTypeBytes({static_cast<uint8_t>(recordType >> byteShift),
                                                static_cast<uint8_t>(recordType & byteMask)});
    this->pendingFrames.clear();
    this->pendingFrames.emplace_back(recordTypeBytes.data(), recordTypeBytes.size());
    this->pendingFrames.emplace_back(frames.at(1).data(), frames.at(1).size());
    this->pending = true;

    // keep track of the batch
    ++this->receivedCount;
    return true;
}

bool Recorder::sendPendingRecord()
{
    // try to hand the record to the writer without waiting
    const Definitions::SocketStatusType socketStatusType = this->writerSocket
                                                               .send(this->pendingFrames, true);

    // a full writer keeps the record waiting, a socket that can not send at all too
    if (socketStatusType != Definitions::SocketStatusType::SENT) {
        if (socketStatusType != Definitions::SocketStatusType::WOULD_BLOCK) {
            // warn the user
            const std::string warningMessage = "The Recorder can not hand a batch to its writer, "
                                               "it keeps waiting";
            Utils::logWarning(warningMessage);
        }
        return false;
    }

    // record handed over successfully
    this->pendingFrames.clear();
    this->pending = false;
    return true;
}

void Recorder::drainBatches()
{
    // sockets must be open and the writer must run in a context that runs
    const bool drainable = this->writerSocket.getOpened() && this->sourceSocket.getOpened()
                           && this->recordWriter.getRunning() && !this->getContext().getShutDown();
    if (drainable) {
        // the stop waits for room in the writer in poll periods up to the request timeout
        const size_t sliceCount = static_cast<size_t>(Settings::REQUEST_TIMEOUT_MSEC
                                                      / Settings::POLL_PERIOD_MSEC);
        Poller::Poller writerPoller;
        [[maybe_unused]] const size_t writerIndex
            = writerPoller.add(this->writerSocket, Poller::PollEventType::WRITABLE);
        for (size_t slice = 0; slice < sliceCount; ++slice) {
            // poll must not fail in a context that runs
            const Poller::PollStatusType pollStatusType = writerPoller.poll(
                Settings::POLL_PERIOD_MSEC);
            if (pollStatusType == Poller::PollStatusType::TERMINATED
                || pollStatusType == Poller::PollStatusType::FAILED) {
                break;
            }

            // the writer with room takes the record that waits first
            if (pollStatusType != Poller::PollStatusType::READY
                || (this->pending && !this->sendPendingRecord())) {
                continue;
            }

            // then the batches, the drain ends when the queue of the PULL is empty
            if (!this->receiveBatches(writerPoller)) {
                return;
            }
        }
    }

    // a record that the writer did not take in time is counted, never lost in silence
    if (this->pending) {
        // keep track of the record and warn the user
        ++this->refusedCount;
        this->pendingFrames.clear();
        this->pending = false;
        const std::string warningMessage = "The Recorder stopped with a batch that its writer did "
                                           "not take";
        Utils::logWarning(warningMessage);
    }
}

} // namespace netcom::Recorder
