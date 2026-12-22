#include "../include/DurableIngest.h"

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Endpoint.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Poller.h"
#include "../include/FleetDefinitions.h"
#include "../include/IngestProxy.h"

namespace netcom::DurableIngest {

SocketOptions::SocketOptions getDurableSocketOptions(
    const SocketOptions::SocketOptions &socketOptions)
{
    // no ZMTP heartbeats, the TCP keepalive drops the connection of a lost host instead
    SocketOptions::SocketOptions durableSocketOptions = socketOptions;
    durableSocketOptions.heartbeatPeriod = std::chrono::milliseconds(0);
    durableSocketOptions.tcpKeepalive = true;
    return durableSocketOptions;
}

DurableIngest::DurableIngest(Context::Context &context,
                             const Clock::Clock &clock,
                             const std::string_view name,
                             const std::string &inputEndpoint,
                             const std::string &outputEndpoint,
                             const SocketOptions::SocketOptions &inputSocketOptions,
                             const SocketOptions::SocketOptions &outputSocketOptions)
    : GenericWorker::GenericWorker(context, clock, name)
    , inputEndpoint(inputEndpoint)
    , outputEndpoint(outputEndpoint)
    , inputSocketOptions(inputSocketOptions)
    , outputSocketOptions(outputSocketOptions)
    , inputSocket(context, Definitions::SocketType::PULL, std::string(name) + ".input")
    , outputSocket(context, Definitions::SocketType::PUSH, std::string(name) + ".output")
    , pendingFrames()
    , pending(false)
    , stopRequested(false)
    , topicAccessTable(nullptr)
    , threadStatistics()
    , threadStatisticsChanged(false)
    , statisticsMutex()
    , nextTopicAccessTable(nullptr)
    , nextTopicAccessTableSet(false)
    , durableStatistics()
    , blocked(false)
    , boundInputEndpoint()
    , boundOutputEndpoint()
{}

DurableIngest::~DurableIngest()
{
    // stop the thread while the members still exist
    this->stop();
}

void DurableIngest::stop()
{
    // ask the loop to end, it reads the flag after every poll of at most the poll period
    this->stopRequested = true;

    // join the thread from the thread that started it
    this->GenericWorker::stop();
}

void DurableIngest::setTopicAccessTable(
    const std::shared_ptr<const TopicAccessTable::TopicAccessTable> &changedTopicAccessTable)
{
    // hand the table over to the loop, which takes it before its next poll
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->nextTopicAccessTable = changedTopicAccessTable;
    this->nextTopicAccessTableSet = true;
}

DurableStatistics DurableIngest::getDurableStatistics() const
{
    // expose a copy of the counters under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->durableStatistics;
}

bool DurableIngest::getBlocked() const
{
    // expose whether a batch waits
    return this->blocked;
}

std::string DurableIngest::getInputEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundInputEndpoint;
}

std::string DurableIngest::getOutputEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundOutputEndpoint;
}

bool DurableIngest::openSockets([[maybe_unused]] Reactor::Reactor &reactor)
{
    // a new run starts without a stop request and without a waiting batch
    this->stopRequested = false;
    this->pendingFrames.clear();
    this->pending = false;
    this->blocked = false;
    this->threadStatistics = DurableStatistics();
    this->threadStatisticsChanged = false;

    // take the table that the owner handed over before the start
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        if (this->nextTopicAccessTableSet) {
            this->topicAccessTable = this->nextTopicAccessTable;
            this->nextTopicAccessTable = nullptr;
            this->nextTopicAccessTableSet = false;
        }
    }

    // PULL of the devices must open and bind
    if (this->inputSocket.open(getDurableSocketOptions(this->inputSocketOptions))
            != Definitions::SocketStatusType::OPENED
        || this->inputSocket.bind(this->inputEndpoint) != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // PUSH of the recorders opens with immediate as a guard, a bound PUSH queues only to completed connections
    SocketOptions::SocketOptions immediateSocketOptions = getDurableSocketOptions(
        this->outputSocketOptions);
    immediateSocketOptions.immediate = true;
    if (this->outputSocket.open(immediateSocketOptions) != Definitions::SocketStatusType::OPENED
        || this->outputSocket.bind(this->outputEndpoint) != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // keep the endpoints with the ports of the system and clear the counters of an earlier run
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->boundInputEndpoint = this->inputSocket.getLastEndpoint();
    this->boundOutputEndpoint = this->outputSocket.getLastEndpoint();
    this->durableStatistics = DurableStatistics();

    // sockets opened successfully, the loop polls them itself
    return true;
}

void DurableIngest::closeSockets()
{
    // NOTE: the batch that waits and the queue of the PULL end with the run, the recorder sees the missing sequences
    if (this->pending) {
        // warn the user
        const std::string warningMessage = "DurableIngest " + this->getName()
                                           + " stopped while a batch waited for a recorder";
        Utils::logWarning(warningMessage);
    }

    // the counters of the last batches stay readable after the stop
    this->publishStatistics();

    /*
     * Unbind the in-process endpoints before the close, so that a new ingest can bind them at once.
     * NOTE: libzmq frees an in-process endpoint only a moment after the close of its socket.
     */
    const auto unbindInprocEndpoint = [this](Socket::Socket &socket) {
        // socket must be open and bound to an in-process endpoint of a running context
        if (!socket.getOpened() || this->getContext().getShutDown()
            || !Endpoint::isInprocEndpoint(socket.getLastEndpoint())) {
            return;
        }

        // free the endpoint
        [[maybe_unused]] const Definitions::SocketStatusType unbindStatusType = socket.unbind(
            socket.getLastEndpoint());
    };
    unbindInprocEndpoint(this->inputSocket);
    unbindInprocEndpoint(this->outputSocket);

    // close the sockets in the thread that owns them, the linger of the PUSH delivers its queue
    this->inputSocket.close();
    this->outputSocket.close();
    this->pendingFrames.clear();
    this->pending = false;
    this->blocked = false;

    // forget the endpoints under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->boundInputEndpoint.clear();
    this->boundOutputEndpoint.clear();
}

void DurableIngest::runLoop([[maybe_unused]] Reactor::Reactor &reactor)
{
    // one poller reads the devices, the other one waits until a recorder takes the waiting batch
    Poller::Poller inputPoller;
    [[maybe_unused]] const size_t inputIndex = inputPoller.add(this->inputSocket,
                                                               Poller::PollEventType::READABLE);
    Poller::Poller outputPoller;
    [[maybe_unused]] const size_t outputIndex = outputPoller.add(this->outputSocket,
                                                                 Poller::PollEventType::WRITABLE);

    // run until a stop request, the stop flag of the process or the end of the context
    while (!this->stopRequested && Utils::getRunning()) {
        // NOTE: the PULL is not polled while a batch waits, so its queue and those of the devices fill up
        Poller::Poller &poller = this->pending ? outputPoller : inputPoller;
        const Poller::PollStatusType pollStatusType = poller.poll(Settings::POLL_PERIOD_MSEC);

        // poll must not fail, a failed poll would fail again at once
        if (pollStatusType == Poller::PollStatusType::TERMINATED
            || pollStatusType == Poller::PollStatusType::FAILED) {
            break;
        }

        // a recorder that takes the waiting batch lets the loop read the devices again
        if (this->pending && pollStatusType == Poller::PollStatusType::READY) {
            [[maybe_unused]] const bool pendingSent = this->sendPendingBatch();
        }

        // read the devices while no batch waits
        if (!this->pending) {
            this->receiveBatches();
        }

        // take a new table and publish the counters of this poll
        this->maintain(this->getClock().getTime());
    }
}

void DurableIngest::onReceivedMessage([[maybe_unused]] const size_t socketIndex,
                                      [[maybe_unused]] std::vector<zmq::message_t> &frames)
{
    // the loop reads its sockets itself, the reactor watches none of them
}

void DurableIngest::maintain([[maybe_unused]] const std::chrono::milliseconds currentTime)
{
    // take a table that another thread handed over
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        if (this->nextTopicAccessTableSet) {
            this->topicAccessTable = this->nextTopicAccessTable;
            this->nextTopicAccessTable = nullptr;
            this->nextTopicAccessTableSet = false;
        }
    }

    // publish the counters of this poll under one lock
    this->publishStatistics();
}

void DurableIngest::receiveBatches()
{
    // receive at most a full queue of batches, so that a flood does not starve the stop flag
    const size_t maximumBatchCount = static_cast<size_t>(Settings::RECEIVE_HIGH_WATER_MARK);
    size_t receivedBatchCount = 0;
    while (receivedBatchCount < maximumBatchCount) {
        // receive the next batch without waiting
        const Definitions::SocketStatusType socketStatusType
            = this->inputSocket.receive(this->pendingFrames, true);
        ++receivedBatchCount;

        // a message above the frame count was dropped whole by the socket, which counts as malformed
        if (socketStatusType == Definitions::SocketStatusType::TOO_MANY_FRAMES) {
            ++this->threadStatistics.receivedCount;
            ++this->threadStatistics.malformedCount;
            this->threadStatisticsChanged = true;
            continue;
        }

        // socket must have had another batch
        if (socketStatusType != Definitions::SocketStatusType::RECEIVED) {
            return;
        }

        // keep track of messages
        ++this->threadStatistics.receivedCount;
        this->threadStatisticsChanged = true;

        // batch must be well formed and allowed
        if (!this->checkBatch(this->pendingFrames)) {
            this->pendingFrames.clear();
            continue;
        }

        // a batch that no recorder takes waits, and the devices are not read until it went
        this->pending = true;
        if (!this->sendPendingBatch()) {
            return;
        }
    }
}

bool DurableIngest::sendPendingBatch()
{
    // try to hand the batch to a recorder without waiting
    const Definitions::SocketStatusType socketStatusType = this->outputSocket
                                                               .send(this->pendingFrames, true);

    // a full or missing recorder keeps the batch waiting, counted once per wait
    if (socketStatusType == Definitions::SocketStatusType::WOULD_BLOCK) {
        if (!this->blocked) {
            this->blocked = true;
            ++this->threadStatistics.blockedCount;
            this->threadStatisticsChanged = true;
        }
        return false;
    }

    // a socket that can not send at all keeps the batch for the next poll
    if (socketStatusType != Definitions::SocketStatusType::SENT) {
        // warn the user
        const std::string warningMessage = "DurableIngest " + this->getName()
                                           + " can not send a batch, it keeps waiting";
        Utils::logWarning(warningMessage);
        return false;
    }

    // keep track of messages
    ++this->threadStatistics.sentCount;
    this->threadStatisticsChanged = true;
    this->pendingFrames.clear();
    this->pending = false;
    this->blocked = false;

    // batch sent successfully
    return true;
}

bool DurableIngest::checkBatch(const std::vector<zmq::message_t> &frames)
{
    // message must be exactly a device name and an envelope
    if (frames.size() != 2 || !FleetDefinitions::getDeviceNameValid(frames.at(0).to_string_view())
        || !IngestProxy::getEnvelopeHeaderValid(frames.at(1))) {
        ++this->threadStatistics.malformedCount;
        return false;
    }

    // without a table every device may push
    if (this->topicAccessTable == nullptr) {
        return true;
    }

    // device must lie inside the publish prefixes of the User-Id of its connection
    const std::string userId = Socket::getMessageProperty(frames.at(0),
                                                          Definitions::USER_ID_PROPERTY);
    const std::string devicePrefix = FleetDefinitions::getDevicePrefix(
        frames.at(0).to_string_view());
    if (!this->topicAccessTable->getPublishAllowed(userId, devicePrefix)) {
        ++this->threadStatistics.forgedCount;
        return false;
    }

    // batch accepted successfully
    return true;
}

void DurableIngest::publishStatistics()
{
    // nothing changed since the last publication
    if (!this->threadStatisticsChanged) {
        return;
    }

    // copy the counters under one lock
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->durableStatistics = this->threadStatistics;
    }

    // the next publication starts empty
    this->threadStatisticsChanged = false;
}

} // namespace netcom::DurableIngest
