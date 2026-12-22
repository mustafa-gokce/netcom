#include "../include/Broker.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <numeric>
#include <set>
#include <tuple>
#include <utility>

#include "../../../core/include/Endpoint.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../security/include/CurveKeys.h"
#include "../../../security/include/KeyStore.h"
#include "../include/JobqSettings.h"

namespace netcom::Broker {

namespace {

/*
 * Get the bytes of a frame.
 */
[[nodiscard]] std::vector<uint8_t> getFrameBytes(const zmq::message_t &frame)
{
    // expose a copy of the bytes
    const uint8_t *data = static_cast<const uint8_t *>(frame.data());
    return std::vector<uint8_t>(data, data + frame.size());
}

/*
 * Get the hash of a client identity that names the worker of STICKY_KEY, FNV-1a so that every platform agrees.
 */
[[nodiscard]] uint64_t getStickyKey(const std::string &clientName)
{
    // fold every byte into the hash
    static constexpr uint64_t FNV_OFFSET = 0xCBF29CE484222325;
    static constexpr uint64_t FNV_PRIME = 0x100000001B3;
    uint64_t hash = FNV_OFFSET;
    std::for_each(clientName.cbegin(), clientName.cend(), [&hash](const char character) {
        hash ^= static_cast<uint8_t>(character);
        hash *= FNV_PRIME;
    });

    // expose the hash
    return hash;
}

/*
 * Get the identity of a client from its routing id: the text of a printable id, or a hash mark and the hex digits.
 * ZeroMQ generates binary routing ids, the hex digits keep the journal, the dead letters and the logs in text.
 */
[[nodiscard]] std::string getClientIdentity(const std::vector<uint8_t> &routingId)
{
    // a printable id that does not start with the mark is its own identity
    static constexpr uint8_t firstPrintable = '!';
    static constexpr uint8_t lastPrintable = '~';
    static constexpr uint8_t hexMark = '#';
    const bool printable = std::all_of(routingId.cbegin(), routingId.cend(), [](const uint8_t byte) {
        return byte >= firstPrintable && byte <= lastPrintable;
    });
    if (printable && !routingId.empty() && routingId.front() != hexMark) {
        return std::string(routingId.cbegin(), routingId.cend());
    }

    // any other id is the mark and two hex digits per byte
    static constexpr size_t byteDigitCount = 2;
    std::string identity(1, static_cast<char>(hexMark));
    std::for_each(routingId.cbegin(), routingId.cend(), [&identity](const uint8_t byte) {
        identity += Utils::getHexText(byte, byteDigitCount);
    });

    // expose the identity
    return identity;
}

/*
 * Get the entry of a queue for a job.
 */
[[nodiscard]] ServiceQueue::QueuedJob getQueuedJob(const JobTable::Job &job,
                                                   const std::chrono::milliseconds currentTime)
{
    // the queue needs the identity, the lane and the deadline of the job
    ServiceQueue::QueuedJob queuedJob;
    queuedJob.jobKey = {job.clientName, job.jobId};
    queuedJob.priorityType = job.jobHeader.priorityType;
    queuedJob.deadlineTime = job.deadlineTime;
    queuedJob.queuedTime = currentTime;
    return queuedJob;
}

/*
 * Get the text of a routing id for the logs.
 */
[[nodiscard]] std::string getRoutingText(const std::vector<uint8_t> &routingId)
{
    // routing ids of ZeroMQ are binary
    return Utils::getHexText(routingId.data(), routingId.size());
}

} // namespace

Broker::Broker(Context::Context &context,
               const Clock::Clock &clock,
               const BrokerConfiguration &brokerConfiguration)
    : ReactorHandler::ReactorHandler()
    , context(context)
    , clock(clock)
    , brokerConfiguration(brokerConfiguration)
    , clientSocket(context, Definitions::SocketType::ROUTER, "jobq-clients")
    , workerSocket(context, Definitions::SocketType::ROUTER, "jobq-workers")
    , statisticsPublisher(context, clock, "jobq-statistics", Definitions::SocketType::PUB, false)
    , brokerPair(context, clock, brokerConfiguration.pairRoleType, brokerConfiguration.brokerName)
    , zapHandler(context, clock, AccessPolicy::AccessPolicy())
    , brokerSecurity(JobqSettings::CLIENT_BURST_COUNT,
                     JobqSettings::CLIENT_REFILL_PERIOD_MSEC,
                     JobqSettings::MAXIMUM_CLIENT_QUEUED_JOB_COUNT)
    , brokerStatistics(brokerConfiguration.brokerName, JobqSettings::WAIT_SAMPLE_COUNT)
    , brokerJournal(clock, brokerConfiguration.journalPath, brokerConfiguration.flushEveryRecord)
    , jobTable(JobqSettings::MAXIMUM_RETAINED_JOB_COUNT,
               JobqSettings::RESULT_RETENTION_PERIOD_MSEC,
               static_cast<uint64_t>(clock.getWallTime().count()) << 20)
    , heartbeatTracker(JobqSettings::WORKER_EXPIRY_TIMEOUT_MSEC)
    , serviceQueues()
    , workerSelectors()
    , workerRecords()
    , clientRecords()
    , clientSocketIndex(0)
    , workerSocketIndex(0)
    , opened(false)
    , draining(false)
    , fatal(false)
    , drainStartTime(std::chrono::milliseconds::zero())
    , lastHeartbeatTime(std::chrono::milliseconds::zero())
    , heartbeatCounter(0)
    , lastTableTime(std::chrono::milliseconds::zero())
    , workerNames()
    , selectorWorkers()
    , outstandingDispatchIds()
    , workerSeenTimes()
    , runningDeadlines()
    , connectionClients()
    , userClients()
    , pendingResponses()
    , heldJobIds()
    , queueProbeHandler(nullptr)
    , queueStatisticsRefused(false)
{}

Broker::~Broker()
{
    // invoke clean up procedure
    this->cleanUp();
}

void Broker::setQueueProbeHandler(QueueProbeHandler::QueueProbeHandler *queueProbeHandler)
{
    // the probe is used from the next open on
    this->queueProbeHandler = queueProbeHandler;
}

bool Broker::open(Reactor::Reactor &reactor)
{
    // broker must not be open already
    if (this->opened) {
        // warn the user
        const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                           + " is open already";
        Utils::logWarning(warningMessage);
        return false;
    }

    // keys and a tap exclude each other, the proxy of the tap has no CURVE
    const bool secured = !this->brokerConfiguration.keyDirectory.empty();
    if (secured && !this->brokerConfiguration.tapEndpoint.empty()) {
        // warn the user
        const std::string warningMessage
            = "Broker " + this->brokerConfiguration.brokerName
              + " refuses a tap together with keys, the tap has no CURVE";
        Utils::logWarning(warningMessage);
        return false;
    }

    // the endpoints of the two ROUTERs must be given
    const std::string clientEndpoint = this->brokerConfiguration.tapEndpoint.empty()
                                           ? this->brokerConfiguration.clientEndpoint
                                           : this->brokerConfiguration.tapEndpoint;
    if (clientEndpoint.empty() || this->brokerConfiguration.workerEndpoint.empty()) {
        // warn the user
        const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                           + " needs a client endpoint and a worker endpoint";
        Utils::logWarning(warningMessage);
        return false;
    }

    // the policy and the ZAP handler come before the first secured socket
    CurveKeyPair::CurveKeyPair brokerKeys;
    if (!this->openSecurity(brokerKeys)) {
        this->cleanUp();
        return false;
    }

    // notify the user
    const std::string startingDebugMessage = "Starting the Broker "
                                             + this->brokerConfiguration.brokerName + " on "
                                             + clientEndpoint + " and "
                                             + this->brokerConfiguration.workerEndpoint;
    Utils::logDebug(startingDebugMessage);

    // the sockets bind next
    if (!this->openSockets(reactor, brokerKeys)) {
        this->cleanUp();
        return false;
    }

    // the journal replays into the table and the queues
    if (!this->openJournal()) {
        this->cleanUp();
        return false;
    }

    // broker opened successfully
    this->opened = true;
    this->lastHeartbeatTime = this->clock.getTime();
    this->lastTableTime = this->clock.getTime();

    // notify the user
    const std::string startedDebugMessage = "Started the Broker "
                                            + this->brokerConfiguration.brokerName;
    Utils::logDebug(startedDebugMessage);
    return true;
}

void Broker::close()
{
    // notify the user
    const std::string closingDebugMessage = "Closing the Broker "
                                            + this->brokerConfiguration.brokerName;
    Utils::logDebug(closingDebugMessage);

    // close everything that is open
    this->cleanUp();

    // notify the user
    const std::string closedDebugMessage = "Closed the Broker "
                                           + this->brokerConfiguration.brokerName;
    Utils::logDebug(closedDebugMessage);
}

void Broker::startDrain()
{
    // a drain starts once
    if (this->draining) {
        return;
    }
    this->draining = true;
    this->drainStartTime = this->clock.getTime();

    // notify the user
    const std::string debugMessage = "Broker " + this->brokerConfiguration.brokerName + " drains";
    Utils::logDebug(debugMessage);

    // without a journal the queued jobs could not survive the stop, their clients resubmit elsewhere
    if (this->brokerConfiguration.journalPath.empty()) {
        const std::chrono::milliseconds currentTime = this->clock.getTime();
        std::for_each(this->serviceQueues.begin(),
                      this->serviceQueues.end(),
                      [this, currentTime](
                          std::pair<const std::string, ServiceQueue::ServiceQueue> &entry) {
                          // take every queued job out of the queue and fail it
                          ServiceQueue::QueuedJob queuedJob;
                          while (entry.second.takeJob(queuedJob)) {
                              JobTable::Job job;
                              if (!this->jobTable.getJob(queuedJob.jobKey, job)) {
                                  continue;
                              }
                              this->failJob(job,
                                            JobqDefinitions::JobqStatusType::DRAINING,
                                            "the broker drains",
                                            currentTime);
                          }
                      });
    }

    // the journal holds every record before the drain is done
    this->flushJournal(this->clock.getTime(), true);
}

void Broker::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // a closed broker has no sockets, a fatal one takes nothing more until its program stops it
    if (!this->opened || this->getFatal()) {
        return;
    }

    // the subscriber of the pair has its own messages
    if (this->brokerPair.getOwnSocket(socketIndex)) {
        this->brokerPair.onReceivedMessage(frames);
        return;
    }

    // route the message to its side
    if (socketIndex == this->clientSocketIndex) {
        this->onClientMessage(frames);
    } else if (socketIndex == this->workerSocketIndex) {
        this->onWorkerMessage(frames);
    }
}

void Broker::maintain(const std::chrono::milliseconds currentTime)
{
    // a closed broker has nothing to maintain, a fatal one changes nothing more until its program stops it
    if (!this->opened || this->getFatal()) {
        return;
    }

    // the pair publishes its state and may meet a fatal event
    if (this->brokerConfiguration.pairRoleType != BrokerPair::PairRoleType::SINGLE) {
        this->brokerPair.maintain(currentTime);
    }

    // the journal batch goes to disk before the responses that wait for it
    this->flushJournal(currentTime, this->draining);

    // workers get heartbeats, silent ones are marked and expired ones are forgotten
    this->maintainWorkers(currentTime);

    // deadlines are checked every time through their sorted indexes
    this->expireJobs(currentTime);

    // retained jobs, idle clients, idle services and the compaction walk the tables once per statistics period
    if (currentTime - this->lastTableTime >= JobqSettings::STATISTICS_PERIOD_MSEC) {
        this->lastTableTime = currentTime;
        this->maintainTables(currentTime);
    }

    // the probe reads the depth of the pipes before the jobs go out
    if (this->queueProbeHandler != nullptr) {
        this->queueProbeHandler->maintain(currentTime);
    }

    // queued jobs go to the workers with credit
    this->dispatchJobs(currentTime);

    // the statistics go out every period
    this->publishStatistics(currentTime);
}

bool Broker::getDrained() const
{
    // a drain must have started
    if (!this->draining) {
        return false;
    }

    // the journal must be flushed and no response may wait for it
    const bool flushed = this->brokerJournal.getUnflushedCount() == 0
                         && this->pendingResponses.empty();
    if (!flushed) {
        return false;
    }

    // nothing runs any more, or the drain timeout passed
    const bool timedOut = this->clock.getTime() - this->drainStartTime
                          >= JobqSettings::DRAIN_TIMEOUT_MSEC;
    return this->jobTable.getStateCount(JobqDefinitions::JobStateType::RUNNING) == 0 || timedOut;
}

bool Broker::getFatal() const
{
    // a journal that can not be written or a fatal event of the pair stops the broker
    const bool paired = this->brokerConfiguration.pairRoleType != BrokerPair::PairRoleType::SINGLE;
    return this->fatal || (paired && this->brokerPair.getFatal());
}

JobqDefinitions::PairStateType Broker::getPairStateType() const
{
    // a single broker is always active
    if (this->brokerConfiguration.pairRoleType == BrokerPair::PairRoleType::SINGLE) {
        return JobqDefinitions::PairStateType::ACTIVE;
    }

    // expose the state of the pair
    return this->brokerPair.getPairStateType();
}

std::vector<ControlMessages::ControlStatistic> Broker::getControlStatistics() const
{
    // the counters come first
    std::vector<ControlMessages::ControlStatistic> controlStatistics = this->brokerStatistics
                                                                           .getControlStatistics();

    // the gauges follow
    ControlMessages::ControlStatistic queued;
    queued.name = "queued_jobs";
    queued.value = this->jobTable.getStateCount(JobqDefinitions::JobStateType::QUEUED);
    controlStatistics.push_back(queued);
    ControlMessages::ControlStatistic running;
    running.name = "running_jobs";
    running.value = this->jobTable.getStateCount(JobqDefinitions::JobStateType::RUNNING);
    controlStatistics.push_back(running);
    ControlMessages::ControlStatistic workers;
    workers.name = "workers";
    workers.value = this->workerRecords.size();
    controlStatistics.push_back(workers);
    ControlMessages::ControlStatistic suspectWorkers;
    suspectWorkers.name = "suspect_workers";
    suspectWorkers.value = static_cast<uint64_t>(
        std::count_if(this->workerRecords.cbegin(),
                      this->workerRecords.cend(),
                      [](const std::pair<const std::string, WorkerRecord> &entry) {
                          return entry.second.workerStateType
                                 == JobqDefinitions::WorkerStateType::SUSPECT;
                      }));
    controlStatistics.push_back(suspectWorkers);
    ControlMessages::ControlStatistic services;
    services.name = "services";
    services.value = this->serviceQueues.size();
    controlStatistics.push_back(services);
    ControlMessages::ControlStatistic clients;
    clients.name = "clients";
    clients.value = this->clientRecords.size();
    controlStatistics.push_back(clients);

    // the counters of ZAP, only a broker with keys has them
    if (!this->brokerConfiguration.keyDirectory.empty()) {
        controlStatistics.push_back({"zap_allowed", this->zapHandler.getAllowedCount()});
        controlStatistics.push_back({"zap_denied", this->zapHandler.getDeniedCount()});
        controlStatistics.push_back({"zap_malformed", this->zapHandler.getMalformedCount()});
    }

    // expose the statistics
    return controlStatistics;
}

std::vector<JobqMessages::ServiceStatistic> Broker::getServiceStatistics() const
{
    // one row per service
    std::vector<JobqMessages::ServiceStatistic> serviceStatistics;
    std::for_each(
        this->serviceQueues.cbegin(),
        this->serviceQueues.cend(),
        [this, &serviceStatistics](
            const std::pair<const std::string, ServiceQueue::ServiceQueue> &entry) {
            // the queue gives the waiting and the dead letters
            JobqMessages::ServiceStatistic serviceStatistic;
            serviceStatistic.service = entry.first;
            serviceStatistic.queuedCount = entry.second.getQueuedCount();
            serviceStatistic.deadLetterCount = entry.second.getDeadLetterCount();

            // the selector gives the workers and the jobs in flight
            const std::map<std::string, WorkerSelector::WorkerSelector>::const_iterator selector
                = this->workerSelectors.find(entry.first);
            const std::map<std::string, std::map<size_t, std::string>>::const_iterator workers
                = this->selectorWorkers.find(entry.first);
            if (selector != this->workerSelectors.cend()) {
                serviceStatistic.workerCount = selector->second.getWorkerCount();
            }
            if (selector != this->workerSelectors.cend()
                && workers != this->selectorWorkers.cend()) {
                serviceStatistic.runningCount = std::accumulate(
                    workers->second.cbegin(),
                    workers->second.cend(),
                    static_cast<uint64_t>(0),
                    [&selector](const uint64_t sum,
                                const std::pair<const size_t, std::string> &worker) {
                        return sum + selector->second.getWorkerLoad(worker.first).loadCount;
                    });
            }

            // the samples give the median and the tail of the waiting times
            static constexpr uint32_t medianPercentile = 50;
            static constexpr uint32_t tailPercentile = 99;
            serviceStatistic.medianWaitTime = this->brokerStatistics
                                                  .getWaitPercentile(entry.first, medianPercentile);
            serviceStatistic.tailWaitTime = this->brokerStatistics.getWaitPercentile(entry.first,
                                                                                     tailPercentile);
            serviceStatistics.push_back(serviceStatistic);
        });

    // expose the rows
    return serviceStatistics;
}

size_t Broker::getJobCount(const JobqDefinitions::JobStateType jobStateType) const
{
    // expose the number of jobs in the state
    return this->jobTable.getStateCount(jobStateType);
}

size_t Broker::getWorkerCount() const
{
    // expose the number of live workers
    return this->workerRecords.size();
}

uint64_t Broker::getCount(const BrokerStatistics::CounterType counterType) const
{
    // expose the value of the counter
    return this->brokerStatistics.getCount(counterType);
}

std::string Broker::getClientEndpoint() const
{
    // expose the bound endpoint, the tap endpoint when a tap is in front
    return this->clientSocket.getLastEndpoint();
}

std::string Broker::getWorkerEndpoint() const
{
    // expose the bound endpoint
    return this->workerSocket.getLastEndpoint();
}

std::string Broker::getStatisticsEndpoint() const
{
    // expose the bound endpoint
    return this->statisticsPublisher.getEndpoint();
}

std::string Broker::getStateEndpoint() const
{
    // expose the bound endpoint of the pair
    return this->brokerPair.getStateEndpoint();
}

void Broker::onClientMessage(std::vector<zmq::message_t> &frames)
{
    // message must be the routing frames of the client and one envelope
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    const size_t routingFrameCount = this->brokerConfiguration.tapEndpoint.empty()
                                         ? JobqDefinitions::CLIENT_ROUTING_FRAME_COUNT
                                         : JobqDefinitions::TAP_ROUTING_FRAME_COUNT;
    if (frames.size() != routingFrameCount + 1) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);

        // notify the user
        const std::string debugMessage = "Broker " + this->brokerConfiguration.brokerName
                                         + " dropped a client message of "
                                         + std::to_string(frames.size()) + " frames";
        Utils::logDebug(debugMessage);
        return;
    }

    // the last routing frame is the identity of the client, also behind a tap
    std::vector<std::vector<uint8_t>> routingFrames;
    std::for_each(frames.cbegin(),
                  frames.cbegin() + static_cast<std::ptrdiff_t>(routingFrameCount),
                  [&routingFrames](const zmq::message_t &frame) {
                      routingFrames.push_back(getFrameBytes(frame));
                  });
    const std::vector<uint8_t> &clientId = routingFrames.back();

    // envelope is read first, a SUBMIT and a HEARTBEAT name their client
    const zmq::message_t &envelopeFrame = frames.back();
    const std::string userId = Socket::getMessageProperty(envelopeFrame,
                                                          Definitions::USER_ID_PROPERTY);
    Envelope::Envelope envelope;
    const Definitions::MessageStatusType messageStatusType
        = Envelope::readEnvelope(static_cast<const uint8_t *>(envelopeFrame.data()),
                                 envelopeFrame.size(),
                                 envelope);
    const bool decoded = messageStatusType == Definitions::MessageStatusType::DECODED;
    const uint16_t messageType = envelope.getMessageType();
    const bool submit = decoded
                        && messageType
                               == JobqDefinitions::fromMessageType(
                                   JobqDefinitions::MessageType::SUBMIT);
    const JobqMessages::SubmitRequest submitRequest
        = submit ? JobqMessages::SubmitRequest(envelope.getBody().data(), envelope.getBody().size())
                 : JobqMessages::SubmitRequest(nullptr, 0);
    std::string claimedName = submitRequest.getClientName();
    if (decoded
        && messageType == Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT)) {
        const ControlMessages::HeartbeatMessage heartbeatMessage(envelope.getBody().data(),
                                                                 envelope.getBody().size());
        claimedName = heartbeatMessage.getName();
    }

    // a claimed name, else the client of the connection, else the routing id names the client
    const std::map<std::vector<uint8_t>, std::string>::const_iterator connectionIterator
        = this->connectionClients.find(clientId);
    std::string clientName = getClientIdentity(clientId);
    if (!claimedName.empty()) {
        clientName = getClientIdentity(
            std::vector<uint8_t>(claimedName.cbegin(), claimedName.cend()));
    } else if (connectionIterator != this->connectionClients.cend()) {
        clientName = connectionIterator->second;
    }

    // the identity names the client everywhere and must fit a peer name, a claimed one is never a hex identity
    if (clientId.empty() || clientName.size() > JobqSettings::MAXIMUM_PEER_NAME_SIZE
        || (!claimedName.empty() && clientName != claimedName)) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        return;
    }

    // a client is bound to the user id of its first message
    static constexpr size_t maximumClientRecordCount = 65536;
    std::map<std::string, ClientRecord>::iterator iterator = this->clientRecords.find(clientName);
    if (iterator == this->clientRecords.end()) {
        // the table of clients is bounded
        if (this->clientRecords.size() >= maximumClientRecordCount) {
            this->brokerStatistics.addCount(BrokerStatistics::CounterType::REJECTED, 1);
            return;
        }

        // keep track of the new client
        ClientRecord clientRecord;
        clientRecord.userId = userId;
        clientRecord.seenTime = currentTime;
        iterator = this->clientRecords.emplace(clientName, clientRecord).first;
        if (!userId.empty()) {
            this->userClients[userId].insert(clientName);
        }
    } else if (iterator->second.userId != userId) {
        // another key claims the name, the connection of the owner keeps the results
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::REJECTED, 1);

        // warn the user
        const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                           + " dropped a message of the client " + clientName
                                           + " from a key that does not own the client name";
        Utils::logWarning(warningMessage);
        return;
    } else {
        // the owner is back
        iterator->second.seenTime = currentTime;
    }

    // the latest connection of the client gets its messages, the path of its connection may have changed
    this->setClientConnection(clientName, routingFrames);

    // the results that did not reach the client go out now that it can be reached
    this->sendHeldResults(clientName);

    // envelope must decode
    if (!decoded) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        const ControlMessages::ErrorResponse errorResponse(messageStatusType, 0);
        [[maybe_unused]] const bool sent
            = this->sendClientMessage(clientName,
                                      Definitions::fromMessageType(
                                          Definitions::MessageType::ERROR_RESPONSE),
                                      0,
                                      errorResponse.getBytes());
        return;
    }

    // a heartbeat request is answered at once
    if (messageType == Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT)) {
        this->onHeartbeatRequest(clientName, envelope);
        return;
    }

    // jobq messages of a client
    switch (JobqDefinitions::toMessageType(messageType)) {
    case JobqDefinitions::MessageType::SUBMIT: {
        this->onSubmitRequest(clientName, envelope, submitRequest, currentTime);
        break;
    }
    case JobqDefinitions::MessageType::CREDIT: {
        this->onCreditRequest(clientName, envelope);
        break;
    }
    default: {
        // every other message type is an error of the client
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        const ControlMessages::ErrorResponse
            errorResponse(Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE,
                          envelope.getRequestId());
        [[maybe_unused]] const bool sent
            = this->sendClientMessage(clientName,
                                      Definitions::fromMessageType(
                                          Definitions::MessageType::ERROR_RESPONSE),
                                      envelope.getRequestId(),
                                      errorResponse.getBytes());
        break;
    }
    }
}

void Broker::onWorkerMessage(std::vector<zmq::message_t> &frames)
{
    // message is the routing id and one envelope, a chunk has its data frame too
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    static constexpr size_t chunkFrameCount = 3;
    const bool frameCountValid = frames.size() == JobqDefinitions::WORKER_ROUTING_FRAME_COUNT + 1
                                 || frames.size() == chunkFrameCount;
    if (!frameCountValid) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        return;
    }

    // envelope must decode
    const std::vector<uint8_t> routingId = getFrameBytes(frames.at(0));
    const zmq::message_t &envelopeFrame = frames.at(1);
    Envelope::Envelope envelope;
    const Definitions::MessageStatusType messageStatusType
        = Envelope::readEnvelope(static_cast<const uint8_t *>(envelopeFrame.data()),
                                 envelopeFrame.size(),
                                 envelope);
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        return;
    }

    // the data frame belongs to a chunk only
    const uint16_t messageType = envelope.getMessageType();
    const bool chunk = messageType
                       == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::CHUNK);
    if (frames.size() == chunkFrameCount && !chunk) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        return;
    }

    // a registration is checked in its own function
    const std::string userId = Socket::getMessageProperty(envelopeFrame,
                                                          Definitions::USER_ID_PROPERTY);
    if (messageType == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::READY)) {
        this->onReadyMessage(routingId, userId, envelope, currentTime);
        return;
    }

    // an unknown routing id registers again, a result of its earlier run still counts
    const std::map<std::vector<uint8_t>, std::string>::const_iterator nameIterator
        = this->workerNames.find(routingId);
    if (nameIterator == this->workerNames.cend()) {
        if (messageType == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT)) {
            this->onResultMessage(std::string(), envelope, currentTime);
        }
        if (messageType
            != JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::DISCONNECT)) {
            this->sendDisconnect(routingId,
                                 JobqDefinitions::JobqStatusType::UNKNOWN_WORKER,
                                 "register again with READY");
        }
        return;
    }

    // a worker is bound to the user id of its registration
    const std::string workerName = nameIterator->second;
    const WorkerRecord &workerRecord = this->workerRecords.at(workerName);
    if (workerRecord.userId != userId) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::REJECTED, 1);

        // warn the user
        const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                           + " dropped a message of the worker " + workerName
                                           + " from a key that does not own the worker name";
        Utils::logWarning(warningMessage);
        return;
    }

    // any message shows that the worker lives
    this->heartbeatTracker.setSeen(workerName, currentTime);
    this->workerSeenTimes[workerName] = currentTime;

    // handle the message by its type
    if (messageType == Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT)) {
        return;
    }
    switch (JobqDefinitions::toMessageType(messageType)) {
    case JobqDefinitions::MessageType::RESULT: {
        this->onResultMessage(workerName, envelope, currentTime);
        this->dispatchJobs(currentTime);
        break;
    }
    case JobqDefinitions::MessageType::CHUNK: {
        this->onChunkMessage(workerName, envelope, frames);
        break;
    }
    case JobqDefinitions::MessageType::DISCONNECT: {
        // the worker leaves, its jobs go back
        const size_t requeuedCount = this->removeWorker(workerName, currentTime);

        // notify the user
        const std::string debugMessage = "Broker " + this->brokerConfiguration.brokerName
                                         + " got DISCONNECT of the worker " + workerName
                                         + ", requeued " + std::to_string(requeuedCount) + " jobs";
        Utils::logDebug(debugMessage);
        this->dispatchJobs(currentTime);
        break;
    }
    default: {
        // every other message type is an error of the worker
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        break;
    }
    }
}

void Broker::onSubmitRequest(const std::string &clientName,
                             const Envelope::Envelope &envelope,
                             const JobqMessages::SubmitRequest &submitRequest,
                             const std::chrono::milliseconds currentTime)
{
    // submission must decode, a refusal can name the job only when it does
    const uint64_t requestId = envelope.getRequestId();
    if (!submitRequest.getValid()) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        const ControlMessages::ErrorResponse
            errorResponse(Definitions::MessageStatusType::MALFORMED_PAYLOAD, requestId);
        [[maybe_unused]] const bool sent
            = this->sendClientMessage(clientName,
                                      Definitions::fromMessageType(
                                          Definitions::MessageType::ERROR_RESPONSE),
                                      requestId,
                                      errorResponse.getBytes());
        return;
    }
    const uint64_t jobId = submitRequest.getJobId();
    const JobqMessages::JobHeader &jobHeader = submitRequest.getJobHeader();
    const std::string userId = this->clientRecords.at(clientName).userId;
    this->brokerStatistics.addCount(BrokerStatistics::CounterType::SUBMITTED, 1);

    // a traced job shows its arrival
    JobTable::Job arrivedJob;
    arrivedJob.clientName = clientName;
    arrivedJob.jobId = jobId;
    arrivedJob.jobHeader = jobHeader;
    this->publishTrace(arrivedJob,
                       JobqDefinitions::JobEventType::SUBMITTED,
                       JobqDefinitions::JobqStatusType::UNKNOWN);

    // a draining broker takes no new job
    if (this->draining) {
        this->sendRejected(clientName,
                           requestId,
                           jobId,
                           JobqDefinitions::JobqStatusType::DRAINING,
                           0);
        return;
    }

    // the pair decides whether this broker serves, a refused request is dropped so the client fails over
    if (!this->getClientAdmitted(currentTime)) {
        return;
    }

    // header must name a service and a known priority
    const bool headerValid = !jobHeader.service.empty()
                             && jobHeader.service.size() <= JobqSettings::MAXIMUM_SERVICE_NAME_SIZE
                             && jobHeader.priorityType != JobqDefinitions::PriorityType::UNKNOWN;
    if (!headerValid) {
        this->sendRejected(clientName,
                           requestId,
                           jobId,
                           JobqDefinitions::JobqStatusType::INVALID_HEADER,
                           0);
        return;
    }

    // the broker answers its own services at once
    if (JobqDefinitions::isInternalService(jobHeader.service)) {
        this->onMmiRequest(clientName, userId, requestId, submitRequest);
        return;
    }

    // policy, size, rate and unfinished jobs of the client
    uint64_t limit = 0;
    const JobqDefinitions::JobqStatusType checkStatusType
        = this->brokerSecurity.checkSubmission(clientName,
                                               userId,
                                               jobHeader.service,
                                               submitRequest.getPayload().size(),
                                               this->getUnfinishedCount(clientName, userId),
                                               currentTime,
                                               limit);
    if (checkStatusType != JobqDefinitions::JobqStatusType::DONE) {
        this->sendRejected(clientName, requestId, jobId, checkStatusType, limit);
        return;
    }

    // a job that the broker knows is answered from its state
    const JobTable::JobKey jobKey = {clientName, jobId};
    JobTable::Job knownJob;
    if (this->jobTable.getJob(jobKey, knownJob)) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::DUPLICATED, 1);
        const JobqDefinitions::JobStateType knownState = knownJob.jobStateType;

        // an unfinished job is accepted again
        if (knownState == JobqDefinitions::JobStateType::QUEUED
            || knownState == JobqDefinitions::JobStateType::RUNNING) {
            const std::map<std::string, ServiceQueue::ServiceQueue>::const_iterator queue
                = this->serviceQueues.find(knownJob.jobHeader.service);
            const uint64_t queuedCount = queue == this->serviceQueues.cend()
                                             ? 0
                                             : queue->second.getQueuedCount();
            this->sendAccepted(clientName, requestId, jobId, queuedCount);
            return;
        }

        // a job that ended without a result is failed again
        if (knownState != JobqDefinitions::JobStateType::DONE) {
            const JobqMessages::FailedMessage failedMessage(jobId,
                                                            knownJob.jobqStatusType,
                                                            knownJob.attemptCount,
                                                            "the job ended earlier");
            [[maybe_unused]] const bool sent
                = this->sendClientMessage(clientName,
                                          JobqDefinitions::fromMessageType(
                                              JobqDefinitions::MessageType::FAILED),
                                          requestId,
                                          failedMessage.getBytes());
            return;
        }

        // an inline result is sent again
        if (!knownJob.resultBytes.empty()) {
            [[maybe_unused]] const bool sent
                = this->sendClientMessage(clientName,
                                          JobqDefinitions::fromMessageType(
                                              JobqDefinitions::MessageType::RESULT),
                                          requestId,
                                          knownJob.resultBytes);
            return;
        }

        // a chunked result is gone, the retained job and the older ones leave and the job runs again
        [[maybe_unused]] const size_t removedCount = this->jobTable.removeRetainedJobs(
            knownJob.finishedTime + JobqSettings::RESULT_RETENTION_PERIOD_MSEC);
    }

    // a deadline that passed is refused, the wall time of the client becomes the steady time of the broker
    std::chrono::milliseconds deadlineTime = std::chrono::milliseconds::zero();
    if (jobHeader.deadline != std::chrono::milliseconds::zero()) {
        const std::chrono::milliseconds wallTime = this->clock.getWallTime();
        if (jobHeader.deadline <= wallTime) {
            this->sendRejected(clientName,
                               requestId,
                               jobId,
                               JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED,
                               0);
            return;
        }

        // the time that is left is cut to a century as in the journal, so that no sum overflows
        static constexpr std::chrono::milliseconds century = std::chrono::hours(100 * 365 * 24);
        deadlineTime = currentTime + std::min(jobHeader.deadline - wallTime, century);
    }

    // the service needs its queue and its selector
    if (!this->addService(jobHeader.service)) {
        this->sendRejected(clientName,
                           requestId,
                           jobId,
                           JobqDefinitions::JobqStatusType::TOO_MANY_SERVICES,
                           JobqSettings::MAXIMUM_SERVICE_COUNT);
        return;
    }

    // a full queue refuses the job
    ServiceQueue::ServiceQueue &serviceQueue = this->serviceQueues.at(jobHeader.service);
    if (serviceQueue.getQueuedCount() >= JobqSettings::MAXIMUM_QUEUED_JOB_COUNT) {
        this->sendRejected(clientName,
                           requestId,
                           jobId,
                           JobqDefinitions::JobqStatusType::QUEUE_FULL,
                           JobqSettings::MAXIMUM_QUEUED_JOB_COUNT);
        return;
    }

    // the job is in the journal before its ACCEPTED
    if (this->brokerJournal.getOpened()
        && !this->brokerJournal.appendAccepted(clientName, envelope.getBody())) {
        // warn the user
        const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                           + " can not write its journal and stops";
        Utils::logWarning(warningMessage);
        this->fatal = true;
        return;
    }

    // the job enters the table and the queue
    JobTable::Job job;
    job.clientName = clientName;
    job.jobId = jobId;
    job.jobHeader = jobHeader;
    job.payload = submitRequest.getPayload();
    job.jobStateType = JobqDefinitions::JobStateType::QUEUED;
    job.acceptedTime = currentTime;
    job.deadlineTime = deadlineTime;
    if (!this->jobTable.addJob(job)) {
        // the journal holds the refused job, its end keeps it out of the next replay
        this->journalFinished(jobKey, JobqDefinitions::JobqStatusType::QUEUE_FULL);
        this->sendRejected(clientName,
                           requestId,
                           jobId,
                           JobqDefinitions::JobqStatusType::QUEUE_FULL,
                           0);
        return;
    }
    this->publishTrace(job,
                       JobqDefinitions::JobEventType::JOURNALED,
                       JobqDefinitions::JobqStatusType::UNKNOWN);
    const JobqDefinitions::JobqStatusType queueStatusType = serviceQueue.addJob(
        getQueuedJob(job, currentTime));
    if (queueStatusType != JobqDefinitions::JobqStatusType::DONE) {
        // the queue refused a job that the table holds, end it so that it leaves the journal
        this->failJob(job, queueStatusType, "the queue refused the job", currentTime);
        return;
    }
    this->brokerStatistics.addCount(BrokerStatistics::CounterType::ACCEPTED, 1);
    this->publishTrace(job,
                       JobqDefinitions::JobEventType::QUEUED,
                       JobqDefinitions::JobqStatusType::UNKNOWN);

    // accept the job, a batch holds the response until its flush
    this->sendAccepted(clientName, requestId, jobId, serviceQueue.getQueuedCount());

    // hand the job to a worker
    this->dispatchJobs(currentTime);
}

void Broker::setClientConnection(const std::string &clientName,
                                 const std::vector<std::vector<uint8_t>> &routingFrames)
{
    // client must not have the connection already
    ClientRecord &clientRecord = this->clientRecords.at(clientName);
    if (clientRecord.routingFrames == routingFrames) {
        this->connectionClients[routingFrames.back()] = clientName;
        return;
    }

    // the old connection of the client speaks for it no more
    if (!clientRecord.routingFrames.empty()) {
        const std::map<std::vector<uint8_t>, std::string>::iterator connectionIterator
            = this->connectionClients.find(clientRecord.routingFrames.back());
        if (connectionIterator != this->connectionClients.end()
            && connectionIterator->second == clientName) {
            this->connectionClients.erase(connectionIterator);
        }
    }

    // the new connection speaks for this client from now on
    clientRecord.routingFrames = routingFrames;
    this->connectionClients[routingFrames.back()] = clientName;
}

void Broker::onReadyMessage(const std::vector<uint8_t> &routingId,
                            const std::string &userId,
                            const Envelope::Envelope &envelope,
                            const std::chrono::milliseconds currentTime)
{
    // registration must decode
    const JobqMessages::ReadyMessage readyMessage(envelope.getBody().data(),
                                                  envelope.getBody().size());
    if (!readyMessage.getValid()) {
        // the worker learns that its registration was not understood, a name or a credit out of range ends here
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        this->sendDisconnect(routingId,
                             JobqDefinitions::JobqStatusType::INVALID_HEADER,
                             "the registration is not valid");
        return;
    }
    const std::string workerName = readyMessage.getWorkerName();
    const std::string service = readyMessage.getService();

    // a passive broker does not take workers
    if (!this->getWorkersAdmitted()) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::REFUSED_WORKERS, 1);
        this->sendDisconnect(routingId,
                             JobqDefinitions::JobqStatusType::NOT_ACTIVE,
                             "the broker is passive");
        return;
    }

    // a draining broker takes no new worker either
    if (this->draining) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::REFUSED_WORKERS, 1);
        this->sendDisconnect(routingId,
                             JobqDefinitions::JobqStatusType::DRAINING,
                             "the broker drains");
        return;
    }

    // protocol version must be one that the broker speaks
    if (readyMessage.getProtocolVersion() < JobqDefinitions::MINIMUM_JOBQ_PROTOCOL_VERSION
        || readyMessage.getProtocolVersion() > JobqDefinitions::JOBQ_PROTOCOL_VERSION) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::REFUSED_WORKERS, 1);
        this->sendDisconnect(routingId,
                             JobqDefinitions::JobqStatusType::UNSUPPORTED_VERSION,
                             "the protocol version "
                                 + std::to_string(readyMessage.getProtocolVersion())
                                 + " is not accepted");
        return;
    }

    // names and credit must be in their ranges
    const bool serviceValid = !service.empty()
                              && service.size() <= JobqSettings::MAXIMUM_SERVICE_NAME_SIZE
                              && !JobqDefinitions::isInternalService(service);
    if (!serviceValid) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::REFUSED_WORKERS, 1);
        this->sendDisconnect(routingId,
                             JobqDefinitions::JobqStatusType::INVALID_HEADER,
                             "the service name is not valid");
        return;
    }
    const bool workerValid = !workerName.empty()
                             && workerName.size() <= JobqSettings::MAXIMUM_PEER_NAME_SIZE
                             && readyMessage.getCredit() >= 1
                             && readyMessage.getCredit() <= JobqSettings::MAXIMUM_WORKER_CREDIT;
    if (!workerValid) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::REFUSED_WORKERS, 1);
        this->sendDisconnect(routingId,
                             JobqDefinitions::JobqStatusType::INVALID_HEADER,
                             "the worker name or the credit is not valid");
        return;
    }

    // the key of the worker must serve the service
    if (this->brokerSecurity.checkWorker(userId, service) != JobqDefinitions::JobqStatusType::DONE) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::REFUSED_WORKERS, 1);

        // warn the user
        const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                           + " refused the worker " + workerName + " of the key "
                                           + userId + " for the service " + service;
        Utils::logWarning(warningMessage);
        this->sendDisconnect(routingId,
                             JobqDefinitions::JobqStatusType::NOT_AUTHORISED,
                             "the key may not serve the service " + service);
        return;
    }

    // the name of a worker of another key stays with that worker, the same key takes it over after a restart
    const std::map<std::string, WorkerRecord>::const_iterator namedWorker = this->workerRecords.find(
        workerName);
    if (namedWorker != this->workerRecords.cend() && namedWorker->second.userId != userId) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::REFUSED_WORKERS, 1);

        // warn the user
        const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                           + " refused the worker " + workerName + " of the key "
                                           + userId + ", the name belongs to another key";
        Utils::logWarning(warningMessage);
        this->sendDisconnect(routingId,
                             JobqDefinitions::JobqStatusType::NOT_AUTHORISED,
                             "the worker name belongs to another key");
        return;
    }

    // a worker that registers again leaves first, its jobs go back
    const std::map<std::vector<uint8_t>, std::string>::const_iterator oldRouting
        = this->workerNames.find(routingId);
    if (oldRouting != this->workerNames.cend()) {
        const std::string oldName = oldRouting->second;
        const size_t requeuedCount = this->removeWorker(oldName, currentTime);

        // notify the user
        const std::string debugMessage = "Broker " + this->brokerConfiguration.brokerName
                                         + " replaced the worker " + oldName + ", requeued "
                                         + std::to_string(requeuedCount) + " jobs";
        Utils::logDebug(debugMessage);
    }
    if (this->workerRecords.count(workerName) > 0) {
        const size_t requeuedCount = this->removeWorker(workerName, currentTime);

        // notify the user
        const std::string debugMessage = "Broker " + this->brokerConfiguration.brokerName
                                         + " replaced the worker " + workerName + ", requeued "
                                         + std::to_string(requeuedCount) + " jobs";
        Utils::logDebug(debugMessage);
    }

    // the number of services and workers is bounded
    if (this->workerRecords.size() >= JobqSettings::MAXIMUM_WORKER_COUNT
        || !this->addService(service)) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::REFUSED_WORKERS, 1);
        this->sendDisconnect(routingId,
                             JobqDefinitions::JobqStatusType::TOO_MANY_SERVICES,
                             "the broker serves its maximum of workers or services");
        return;
    }

    // register the worker in the selector of its service with its credit
    WorkerSelector::WorkerSelector &workerSelector = this->workerSelectors.at(service);
    WorkerRecord workerRecord;
    workerRecord.routingId = routingId;
    workerRecord.workerName = workerName;
    workerRecord.service = service;
    workerRecord.userId = userId;
    workerRecord.protocolVersion = readyMessage.getProtocolVersion();
    workerRecord.credit = readyMessage.getCredit();
    workerRecord.selectorIndex = workerSelector.addWorker();
    workerRecord.workerStateType = JobqDefinitions::WorkerStateType::READY;
    workerSelector.addCredit(workerRecord.selectorIndex, workerRecord.credit);
    this->workerRecords.emplace(workerName, workerRecord);
    this->workerNames[routingId] = workerName;
    this->selectorWorkers[service][workerRecord.selectorIndex] = workerName;
    this->outstandingDispatchIds[workerName] = std::set<uint64_t>();
    this->heartbeatTracker.setSeen(workerName, currentTime);
    this->workerSeenTimes[workerName] = currentTime;

    // notify the user
    const std::string debugMessage = "Broker " + this->brokerConfiguration.brokerName
                                     + " registered the worker " + workerName + " for the service "
                                     + service + " with credit "
                                     + std::to_string(workerRecord.credit);
    Utils::logDebug(debugMessage);

    // the new credit may take queued jobs
    this->dispatchJobs(currentTime);
}

void Broker::onResultMessage(const std::string &workerName,
                             const Envelope::Envelope &envelope,
                             const std::chrono::milliseconds currentTime)
{
    // result must decode
    const JobqMessages::ResultMessage resultMessage(envelope.getBody().data(),
                                                    envelope.getBody().size());
    if (!resultMessage.getValid()) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        return;
    }

    // the dispatch id must be one of this run, an older run or the other broker of a pair may have sent it
    JobTable::JobKey jobKey;
    JobTable::Job job;
    if (!this->jobTable.getJobKeyWithDispatchId(resultMessage.getJobId(), jobKey)
        || !this->jobTable.getJob(jobKey, job)) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);

        // notify the user
        const std::string debugMessage = "Broker " + this->brokerConfiguration.brokerName
                                         + " dropped a result of the unknown dispatch id "
                                         + std::to_string(resultMessage.getJobId());
        Utils::logDebug(debugMessage);
        return;
    }

    // the worker has its credit back whatever happens to the result
    this->returnCredit(workerName, job.dispatchId);

    // a job that ended already drops the result, a late result of an older attempt finishes an open job
    const bool unfinished = job.jobStateType == JobqDefinitions::JobStateType::QUEUED
                            || job.jobStateType == JobqDefinitions::JobStateType::RUNNING;
    const bool attemptValid = resultMessage.getAttempt() >= 1
                              && resultMessage.getAttempt() <= job.attemptCount;
    if (!unfinished || !attemptValid) {
        // notify the user
        const std::string debugMessage = "Broker " + this->brokerConfiguration.brokerName
                                         + " dropped a late result of the job "
                                         + std::to_string(job.jobId);
        Utils::logDebug(debugMessage);

        // the credit that came back may take a queued job
        this->dispatchJobs(currentTime);
        return;
    }

    // a queued job leaves its queue, a running job leaves the deadlines
    if (job.jobStateType == JobqDefinitions::JobStateType::QUEUED) {
        const std::map<std::string, ServiceQueue::ServiceQueue>::iterator queue
            = this->serviceQueues.find(job.jobHeader.service);
        if (queue != this->serviceQueues.end()) {
            [[maybe_unused]] const bool removed = queue->second.removeJob(jobKey);
        }
    } else {
        this->removeRunningDeadline(job);
    }

    // a result that is not DONE ends the job with FAILED
    if (resultMessage.getJobqStatusType() != JobqDefinitions::JobqStatusType::DONE) {
        this->failJob(job,
                      JobqDefinitions::JobqStatusType::WORKER_FAILED,
                      "the worker failed the job",
                      currentTime);
        return;
    }

    // the result goes on with the job id of the client, an inline one stays for duplicates
    const JobqMessages::ResultMessage forwardedResult(job.jobId,
                                                      resultMessage.getAttempt(),
                                                      JobqDefinitions::JobqStatusType::DONE,
                                                      resultMessage.getPayload(),
                                                      resultMessage.getChunkCount(),
                                                      resultMessage.getResultSize(),
                                                      resultMessage.getResultChecksum());
    if (!forwardedResult.getValid()) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        return;
    }
    const bool inlineResult = resultMessage.getChunkCount() == 0;
    const std::vector<uint8_t> resultBytes = inlineResult ? forwardedResult.getBytes()
                                                          : std::vector<uint8_t>();
    if (!this->jobTable.finishJob(jobKey, resultBytes, currentTime)) {
        return;
    }
    this->journalFinished(jobKey, JobqDefinitions::JobqStatusType::DONE);
    this->brokerStatistics.addCount(BrokerStatistics::CounterType::FINISHED, 1);
    this->publishTrace(job,
                       JobqDefinitions::JobEventType::FINISHED,
                       JobqDefinitions::JobqStatusType::DONE);

    // the client of the job gets the result, an unroutable inline one waits for the next message of the client
    const bool delivered = this->sendClientMessage(job.clientName,
                                                   JobqDefinitions::fromMessageType(
                                                       JobqDefinitions::MessageType::RESULT),
                                                   0,
                                                   forwardedResult.getBytes());
    if (!delivered) {
        if (inlineResult) {
            this->holdResult(job.clientName, job.jobId);
        }
        return;
    }
    this->publishTrace(job,
                       JobqDefinitions::JobEventType::DELIVERED,
                       JobqDefinitions::JobqStatusType::DONE);
}

void Broker::dispatchJobs(const std::chrono::milliseconds currentTime)
{
    // a broker that drains or stands by hands out nothing
    if (this->draining || !this->getWorkersAdmitted()) {
        return;
    }

    // one call hands out a bounded number of jobs so that the reactor stays responsive
    static constexpr size_t maximumDispatchCount = 1000;
    static constexpr size_t maximumBlockedCount = 64;
    size_t budget = maximumDispatchCount;
    std::map<std::string, ServiceQueue::ServiceQueue>::iterator iterator = this->serviceQueues
                                                                               .begin();
    while (iterator != this->serviceQueues.end() && budget > 0) {
        const std::string &service = iterator->first;
        ServiceQueue::ServiceQueue &serviceQueue = iterator->second;
        WorkerSelector::WorkerSelector &workerSelector = this->workerSelectors.at(service);
        ++iterator;

        // jobs that wait for the worker of their key stay in order at the front
        std::vector<ServiceQueue::QueuedJob> blockedJobs;
        std::vector<size_t> fullWorkerIndexes;
        while (budget > 0 && serviceQueue.getQueuedCount() > 0 && workerSelector.getCredit() > 0
               && blockedJobs.size() < maximumBlockedCount) {
            // take the next job by lane and turn
            ServiceQueue::QueuedJob queuedJob;
            if (!serviceQueue.takeJob(queuedJob)) {
                break;
            }
            JobTable::Job job;
            if (!this->jobTable.getJob(queuedJob.jobKey, job)
                || job.jobStateType != JobqDefinitions::JobStateType::QUEUED) {
                continue;
            }

            // select a worker with credit, one with a full pipe is passed over and its credit stays taken in this call
            const uint64_t stickyKey = getStickyKey(job.clientName);
            size_t workerIndex = 0;
            bool selected = workerSelector.select(stickyKey, workerIndex);
            while (selected && !this->getWorkerWritable(service, workerIndex)) {
                fullWorkerIndexes.push_back(workerIndex);
                selected = workerSelector.select(stickyKey, workerIndex);
            }

            // no worker may be free, a sticky key may find its worker busy
            if (!selected) {
                blockedJobs.push_back(queuedJob);
                continue;
            }
            const std::string workerName = this->selectorWorkers.at(service).at(workerIndex);
            const std::vector<uint8_t> routingId = this->workerRecords.at(workerName).routingId;

            // the job runs on the worker with one more attempt
            if (!this->jobTable.dispatchJob(queuedJob.jobKey, workerName, currentTime)) {
                workerSelector.setCompleted(workerIndex);
                continue;
            }
            --budget;
            JobTable::Job dispatchedJob;
            if (!this->jobTable.getJob(queuedJob.jobKey, dispatchedJob)) {
                continue;
            }
            this->outstandingDispatchIds[workerName].insert(dispatchedJob.dispatchId);
            this->addRunningDeadline(dispatchedJob);
            this->journalDispatched(queuedJob.jobKey, dispatchedJob.attemptCount, workerName);
            this->brokerStatistics.addCount(BrokerStatistics::CounterType::DISPATCHED, 1);
            if (dispatchedJob.attemptCount == 1) {
                this->brokerStatistics.addWaitTime(service,
                                                   currentTime - dispatchedJob.acceptedTime);
            }
            this->publishTrace(dispatchedJob,
                               JobqDefinitions::JobEventType::DISPATCHED,
                               JobqDefinitions::JobqStatusType::UNKNOWN);

            // the job message carries the dispatch id and the attempt
            JobqMessages::JobHeader jobHeader = dispatchedJob.jobHeader;
            jobHeader.attempt = dispatchedJob.attemptCount;
            const JobqMessages::JobMessage jobMessage(dispatchedJob.dispatchId,
                                                      jobHeader,
                                                      dispatchedJob.payload);
            const bool sent = jobMessage.getValid()
                              && this->sendWorkerMessage(routingId,
                                                         JobqDefinitions::fromMessageType(
                                                             JobqDefinitions::MessageType::JOB),
                                                         jobMessage.getBytes());
            if (sent) {
                continue;
            }

            // a worker that can not be reached is lost at once, so that its credit takes no more jobs
            const size_t requeuedCount = this->removeWorker(workerName, currentTime);

            // warn the user
            const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                               + " lost the worker " + workerName + ", requeued "
                                               + std::to_string(requeuedCount) + " jobs";
            Utils::logWarning(warningMessage);
        }

        // the credit of the full workers returns, their pipes may have room at the next call
        std::for_each(fullWorkerIndexes.cbegin(),
                      fullWorkerIndexes.cend(),
                      [&workerSelector](const size_t fullWorkerIndex) {
                          if (workerSelector.getWorkerLoad(fullWorkerIndex).active) {
                              workerSelector.setCompleted(fullWorkerIndex);
                          }
                      });

        // the blocked jobs go back, the last one taken first so that their order stays
        std::for_each(blockedJobs.crbegin(),
                      blockedJobs.crend(),
                      [&serviceQueue](const ServiceQueue::QueuedJob &blockedJob) {
                          serviceQueue.addRequeuedJob(blockedJob);
                      });
    }
}

size_t Broker::removeWorker(const std::string &workerName,
                            const std::chrono::milliseconds currentTime)
{
    // worker must be known
    const std::map<std::string, WorkerRecord>::iterator iterator = this->workerRecords.find(
        workerName);
    if (iterator == this->workerRecords.end()) {
        return 0;
    }
    const WorkerRecord workerRecord = iterator->second;

    // the jobs of the worker go back to the queue, or into quarantine at their last attempt
    const std::vector<JobTable::JobKey> jobKeys = this->jobTable.getWorkerJobs(workerName);
    size_t requeuedCount = 0;
    std::for_each(jobKeys.crbegin(),
                  jobKeys.crend(),
                  [this, currentTime, &requeuedCount](const JobTable::JobKey &jobKey) {
                      // the job must still run
                      JobTable::Job job;
                      if (!this->jobTable.getJob(jobKey, job)
                          || job.jobStateType != JobqDefinitions::JobStateType::RUNNING) {
                          return;
                      }

                      // the attempts decide
                      if (job.attemptCount >= JobqSettings::MAXIMUM_ATTEMPT_COUNT) {
                          this->removeRunningDeadline(job);
                          this->quarantineJob(job, currentTime);
                          return;
                      }

                      // a draining broker without a journal can not keep the job, its client resubmits elsewhere
                      if (this->draining && !this->brokerJournal.getOpened()) {
                          this->failJob(job,
                                        JobqDefinitions::JobqStatusType::DRAINING,
                                        "the broker drains",
                                        currentTime);
                          return;
                      }
                      this->removeRunningDeadline(job);
                      if (!this->jobTable.requeueJob(jobKey)) {
                          return;
                      }
                      const std::map<std::string, ServiceQueue::ServiceQueue>::iterator queue
                          = this->serviceQueues.find(job.jobHeader.service);
                      if (queue != this->serviceQueues.end()) {
                          queue->second.addRequeuedJob(getQueuedJob(job, currentTime));
                      }
                      this->journalRequeued(jobKey, job.attemptCount);
                      this->brokerStatistics.addCount(BrokerStatistics::CounterType::REQUEUED, 1);
                      this->publishTrace(job,
                                         JobqDefinitions::JobEventType::REQUEUED,
                                         JobqDefinitions::JobqStatusType::UNKNOWN);
                      ++requeuedCount;
                  });

    // forget the worker in the selector and the tables
    const std::map<std::string, WorkerSelector::WorkerSelector>::iterator selector
        = this->workerSelectors.find(workerRecord.service);
    if (selector != this->workerSelectors.end()) {
        selector->second.removeWorker(workerRecord.selectorIndex);
    }
    const std::map<std::string, std::map<size_t, std::string>>::iterator selectorEntry
        = this->selectorWorkers.find(workerRecord.service);
    if (selectorEntry != this->selectorWorkers.end()) {
        selectorEntry->second.erase(workerRecord.selectorIndex);
    }
    this->workerNames.erase(workerRecord.routingId);
    this->outstandingDispatchIds.erase(workerName);
    this->workerSeenTimes.erase(workerName);
    this->heartbeatTracker.removePeer(workerName);
    this->workerRecords.erase(workerName);

    // expose the number of jobs that went back
    return requeuedCount;
}

void Broker::expireJobs(const std::chrono::milliseconds currentTime)
{
    // queued jobs whose deadline passed leave their queues
    std::for_each(
        this->serviceQueues.begin(),
        this->serviceQueues.end(),
        [this, currentTime](std::pair<const std::string, ServiceQueue::ServiceQueue> &entry) {
            const std::vector<ServiceQueue::QueuedJob> expiredJobs = entry.second.removeExpiredJobs(
                currentTime);
            std::for_each(expiredJobs.cbegin(),
                          expiredJobs.cend(),
                          [this, currentTime](const ServiceQueue::QueuedJob &queuedJob) {
                              JobTable::Job job;
                              if (!this->jobTable.getJob(queuedJob.jobKey, job)
                                  || job.jobStateType != JobqDefinitions::JobStateType::QUEUED) {
                                  return;
                              }
                              this->brokerStatistics
                                  .addCount(BrokerStatistics::CounterType::EXPIRED_JOBS, 1);
                              this->failJob(job,
                                            JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED,
                                            "the deadline passed in the queue",
                                            currentTime);
                          });
        });

    // running jobs whose deadline passed end too, the later result of their worker is dropped
    while (!this->runningDeadlines.empty() && this->runningDeadlines.begin()->first <= currentTime) {
        const JobTable::JobKey jobKey = this->runningDeadlines.begin()->second;
        this->runningDeadlines.erase(this->runningDeadlines.begin());
        JobTable::Job job;
        if (!this->jobTable.getJob(jobKey, job)
            || job.jobStateType != JobqDefinitions::JobStateType::RUNNING) {
            continue;
        }
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::EXPIRED_JOBS, 1);
        this->failJob(job,
                      JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED,
                      "the deadline passed on the worker",
                      currentTime);
    }
}

bool Broker::sendToClient(const std::string &clientName, std::vector<zmq::message_t> &frames)
{
    // client must be known
    const std::map<std::string, ClientRecord>::const_iterator iterator = this->clientRecords.find(
        clientName);
    if (iterator == this->clientRecords.cend()) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::UNROUTABLE, 1);
        return false;
    }

    // the routing frames of the client come first
    std::vector<zmq::message_t> outgoing;
    std::for_each(iterator->second.routingFrames.cbegin(),
                  iterator->second.routingFrames.cend(),
                  [&outgoing](const std::vector<uint8_t> &routingFrame) {
                      outgoing.emplace_back(routingFrame.data(), routingFrame.size());
                  });
    std::for_each(frames.begin(), frames.end(), [&outgoing](zmq::message_t &frame) {
        outgoing.emplace_back();
        outgoing.back().move(frame);
    });

    // send without waiting, a gone client or a full queue is counted
    const Definitions::SocketStatusType socketStatusType = this->clientSocket.send(outgoing, true);
    if (socketStatusType == Definitions::SocketStatusType::SENT) {
        return true;
    }
    if (socketStatusType != Definitions::SocketStatusType::TERMINATED) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::UNROUTABLE, 1);
    }
    return false;
}

bool Broker::sendToWorker(const std::vector<uint8_t> &routingId, std::vector<zmq::message_t> &frames)
{
    // the routing id of the worker comes first
    std::vector<zmq::message_t> outgoing;
    outgoing.emplace_back(routingId.data(), routingId.size());
    std::for_each(frames.begin(), frames.end(), [&outgoing](zmq::message_t &frame) {
        outgoing.emplace_back();
        outgoing.back().move(frame);
    });

    // send without waiting, a gone worker or a full queue is counted
    const Definitions::SocketStatusType socketStatusType = this->workerSocket.send(outgoing, true);
    if (socketStatusType == Definitions::SocketStatusType::SENT) {
        return true;
    }
    if (socketStatusType != Definitions::SocketStatusType::TERMINATED) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::UNROUTABLE, 1);
    }
    return false;
}

void Broker::publishTrace(const JobTable::Job &job,
                          const JobqDefinitions::JobEventType jobEventType,
                          const JobqDefinitions::JobqStatusType jobqStatusType)
{
    // only a traced job publishes, and only while the feed is open
    if (job.jobHeader.traceId == 0 || !this->statisticsPublisher.getSocket().getOpened()) {
        return;
    }

    // publish the step of the job without its payload
    const JobqMessages::TraceMessage traceMessage(job.jobId,
                                                  job.jobHeader.traceId,
                                                  jobEventType,
                                                  job.jobHeader.service,
                                                  job.workerName,
                                                  job.attemptCount,
                                                  jobqStatusType);
    if (!traceMessage.getValid()) {
        return;
    }
    [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
        = this->statisticsPublisher.publish(std::string(JobqDefinitions::TRACE_TOPIC),
                                            JobqDefinitions::fromMessageType(
                                                JobqDefinitions::MessageType::TRACE),
                                            traceMessage.getBytes());
}

bool Broker::openSecurity(CurveKeyPair::CurveKeyPair &brokerKeys)
{
    // without keys every peer is allowed
    if (this->brokerConfiguration.keyDirectory.empty()) {
        return true;
    }

    // the policy file and the public keys must load, a wrong line refuses the start
    std::string errorText;
    if (!this->brokerSecurity.loadPolicy(this->brokerConfiguration.keyDirectory, errorText)) {
        // warn the user
        const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                           + " refuses to start: " + errorText;
        Utils::logWarning(warningMessage);
        return false;
    }

    // the key pair of the broker must load
    const KeyStore::KeyStore keyStore(this->brokerConfiguration.keyDirectory);
    const CurveKeys::KeyStatusType keyStatusType
        = keyStore.loadKeyPair(std::string(JobqSettings::BROKER_KEY_NAME), brokerKeys);
    if (keyStatusType != CurveKeys::KeyStatusType::VALID) {
        // warn the user
        const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                           + " refuses to start: its key pair is "
                                           + std::string(
                                               CurveKeys::fromKeyStatusType(keyStatusType));
        Utils::logWarning(warningMessage);
        return false;
    }

    // the ZAP handler runs before anything binds
    this->zapHandler.reloadAccessPolicy(this->brokerSecurity.getAccessPolicy());
    if (!this->zapHandler.start()) {
        // warn the user
        const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                           + " refuses to start: the ZAP handler did not start";
        Utils::logWarning(warningMessage);
        return false;
    }

    // security opened successfully
    return true;
}

bool Broker::openSockets(Reactor::Reactor &reactor, const CurveKeyPair::CurveKeyPair &brokerKeys)
{
    // the client ROUTER binds, or connects to the tap in front of the broker
    const bool tapped = !this->brokerConfiguration.tapEndpoint.empty();
    SocketOptions::SocketOptions clientOptions
        = this->getServerOptions(std::string(JobqSettings::CLIENT_ZAP_DOMAIN), brokerKeys);
    clientOptions.routerMandatory = true;
    if (this->clientSocket.open(clientOptions) != Definitions::SocketStatusType::OPENED) {
        return false;
    }
    const Definitions::SocketStatusType clientStatusType
        = tapped ? this->clientSocket.connect(this->brokerConfiguration.tapEndpoint)
                 : this->clientSocket.bind(this->brokerConfiguration.clientEndpoint);
    if (clientStatusType != Definitions::SocketStatusType::BOUND
        && clientStatusType != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // the worker ROUTER binds
    SocketOptions::SocketOptions workerOptions
        = this->getServerOptions(std::string(JobqSettings::WORKER_ZAP_DOMAIN), brokerKeys);
    workerOptions.routerMandatory = true;
    if (this->workerSocket.open(workerOptions) != Definitions::SocketStatusType::OPENED
        || this->workerSocket.bind(this->brokerConfiguration.workerEndpoint)
               != Definitions::SocketStatusType::BOUND) {
        return false;
    }
    if (this->queueProbeHandler != nullptr
        && !this->queueProbeHandler->onWorkerSocketOpened(this->workerSocket)) {
        Utils::logWarning("The queue probe can not watch the worker socket");
        return false;
    }

    // the statistics PUB binds when it has an endpoint
    if (!this->brokerConfiguration.statisticsEndpoint.empty()
        && this->statisticsPublisher
                   .open(this->brokerConfiguration.statisticsEndpoint,
                         this->getServerOptions(std::string(JobqSettings::MONITOR_ZAP_DOMAIN),
                                                brokerKeys))
               != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // the pair of a primary or a backup opens its state PUB and SUB
    if (this->brokerConfiguration.pairRoleType != BrokerPair::PairRoleType::SINGLE) {
        SocketOptions::SocketOptions subscriberOptions;
        if (!this->brokerConfiguration.keyDirectory.empty()) {
            subscriberOptions.mechanismType = Definitions::MechanismType::CURVE;
            subscriberOptions.curvePublicKey = brokerKeys.publicKey;
            subscriberOptions.curveSecretKey = brokerKeys.secretKey;
            subscriberOptions.curveServerKey = brokerKeys.publicKey;
        }
        if (!this->brokerPair.open(reactor,
                                   this->brokerConfiguration.stateEndpoint,
                                   this->brokerConfiguration.peerEndpoint,
                                   this->getServerOptions(std::string(JobqSettings::PEER_ZAP_DOMAIN),
                                                          brokerKeys),
                                   subscriberOptions)) {
            return false;
        }
    }

    // the reactor watches the two ROUTERs
    this->clientSocketIndex = reactor.addSocket(this->clientSocket);
    this->workerSocketIndex = reactor.addSocket(this->workerSocket);
    return true;
}

bool Broker::openJournal()
{
    // without a path the broker keeps no journal
    if (this->brokerConfiguration.journalPath.empty()) {
        return true;
    }

    // replay the journal
    BrokerJournal::JournalReplay journalReplay;
    if (!this->brokerJournal.open(journalReplay)) {
        // warn the user
        const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                           + " can not open its journal "
                                           + this->brokerConfiguration.journalPath;
        Utils::logWarning(warningMessage);
        return false;
    }

    // the unfinished jobs come back
    this->recoverJobs(journalReplay, this->clock.getTime());
    return true;
}

SocketOptions::SocketOptions Broker::getServerOptions(
    const std::string &zapDomain, const CurveKeyPair::CurveKeyPair &brokerKeys) const
{
    // the defaults of the library bound the frames and the queues
    SocketOptions::SocketOptions socketOptions;

    // keys turn CURVE on, every secured socket has its ZAP domain
    if (!this->brokerConfiguration.keyDirectory.empty()) {
        socketOptions.mechanismType = Definitions::MechanismType::CURVE;
        socketOptions.curveServer = true;
        socketOptions.curvePublicKey = brokerKeys.publicKey;
        socketOptions.curveSecretKey = brokerKeys.secretKey;
        socketOptions.zapDomain = zapDomain;
    }

    // expose the options
    return socketOptions;
}

void Broker::recoverJobs(const BrokerJournal::JournalReplay &journalReplay,
                         const std::chrono::milliseconds currentTime)
{
    // every unfinished job goes back to the front of its queue, the last accepted first so the order stays
    std::for_each(journalReplay.unfinishedJobs.crbegin(),
                  journalReplay.unfinishedJobs.crend(),
                  [this, currentTime](const JobTable::Job &replayedJob) {
                      // the job waits again with its attempt count
                      JobTable::Job job = replayedJob;
                      job.jobStateType = JobqDefinitions::JobStateType::QUEUED;
                      job.acceptedTime = currentTime;
                      job.workerName.clear();
                      const JobTable::JobKey jobKey = {job.clientName, job.jobId};
                      if (!this->addService(job.jobHeader.service)) {
                          this->journalFinished(jobKey,
                                                JobqDefinitions::JobqStatusType::TOO_MANY_SERVICES);
                          this->brokerStatistics.addCount(BrokerStatistics::CounterType::FAILED, 1);
                          return;
                      }
                      if (!this->jobTable.addJob(job)) {
                          return;
                      }
                      JobTable::Job recoveredJob;
                      if (!this->jobTable.getJob(jobKey, recoveredJob)) {
                          return;
                      }
                      this->brokerStatistics.addCount(BrokerStatistics::CounterType::RECOVERED, 1);
                      this->publishTrace(recoveredJob,
                                         JobqDefinitions::JobEventType::RECOVERED,
                                         JobqDefinitions::JobqStatusType::UNKNOWN);

                      // a job that used its attempts goes into quarantine
                      if (recoveredJob.attemptCount >= JobqSettings::MAXIMUM_ATTEMPT_COUNT) {
                          this->quarantineJob(recoveredJob, currentTime);
                          return;
                      }
                      this->serviceQueues.at(recoveredJob.jobHeader.service)
                          .addRequeuedJob(getQueuedJob(recoveredJob, currentTime));
                  });

    // notify the user
    const std::string debugMessage = "Broker " + this->brokerConfiguration.brokerName
                                     + " recovered "
                                     + std::to_string(this->jobTable.getStateCount(
                                         JobqDefinitions::JobStateType::QUEUED))
                                     + " jobs from its journal";
    Utils::logDebug(debugMessage);
}

void Broker::onHeartbeatRequest(const std::string &clientName, const Envelope::Envelope &envelope)
{
    // the pair decides whether this broker serves
    if (!this->getClientAdmitted(this->clock.getTime())) {
        return;
    }

    // answer with a heartbeat of the same request id
    ++this->heartbeatCounter;
    const ControlMessages::HeartbeatMessage heartbeatMessage(this->brokerConfiguration.brokerName,
                                                             this->heartbeatCounter);
    [[maybe_unused]] const bool sent
        = this->sendClientMessage(clientName,
                                  Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                                  envelope.getRequestId(),
                                  heartbeatMessage.getBytes());
}

void Broker::onCreditRequest(const std::string &clientName, const Envelope::Envelope &envelope)
{
    // the pair decides whether this broker serves
    if (!this->getClientAdmitted(this->clock.getTime())) {
        return;
    }

    // credit must decode
    const JobqMessages::CreditMessage creditMessage(envelope.getBody().data(),
                                                    envelope.getBody().size());
    if (!creditMessage.getValid()) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        return;
    }

    // the job of the client must run, its attempt must be the credited one
    JobTable::Job job;
    const JobTable::JobKey jobKey = {clientName, creditMessage.getJobId()};
    if (!this->jobTable.getJob(jobKey, job)
        || job.jobStateType != JobqDefinitions::JobStateType::RUNNING
        || job.attemptCount != creditMessage.getAttempt()) {
        // notify the user
        const std::string debugMessage = "Broker " + this->brokerConfiguration.brokerName
                                         + " dropped a credit for a job that does not run";
        Utils::logDebug(debugMessage);
        return;
    }

    // the worker of the job gets the credit with the dispatch id
    const std::map<std::string, WorkerRecord>::const_iterator workerRecord
        = this->workerRecords.find(job.workerName);
    if (workerRecord == this->workerRecords.cend()) {
        return;
    }
    const JobqMessages::CreditMessage forwardedCredit(job.dispatchId,
                                                      creditMessage.getAttempt(),
                                                      creditMessage.getCredit());
    [[maybe_unused]] const bool sent
        = this->sendWorkerMessage(workerRecord->second.routingId,
                                  JobqDefinitions::fromMessageType(
                                      JobqDefinitions::MessageType::CREDIT),
                                  forwardedCredit.getBytes());
}

void Broker::onMmiRequest(const std::string &clientName,
                          const std::string &userId,
                          const uint64_t requestId,
                          const JobqMessages::SubmitRequest &submitRequest)
{
    // the payload names a service
    const std::string &serviceName = submitRequest.getJobHeader().service;
    const std::vector<uint8_t> &payload = submitRequest.getPayload();
    const std::string subject(payload.cbegin(), payload.cend());
    std::vector<uint8_t> resultPayload;

    // the discovery answers 200 for a service with a worker and 404 for any other
    if (serviceName == JobqDefinitions::MMI_SERVICE) {
        const std::map<std::string, WorkerSelector::WorkerSelector>::const_iterator selector
            = this->workerSelectors.find(subject);
        const bool served = selector != this->workerSelectors.cend()
                            && selector->second.getWorkerCount() > 0;
        const std::string_view reply = served ? JobqDefinitions::SERVICE_FOUND_REPLY
                                              : JobqDefinitions::SERVICE_NOT_FOUND_REPLY;
        resultPayload.assign(reply.cbegin(), reply.cend());
    }

    // the dead letters are for an operator only, they name the clients of other keys
    else if (serviceName == JobqDefinitions::MMI_DEAD_LETTERS) {
        if (!this->brokerSecurity.checkOperator(userId)) {
            this->sendRejected(clientName,
                               requestId,
                               submitRequest.getJobId(),
                               JobqDefinitions::JobqStatusType::NOT_AUTHORISED,
                               0);
            return;
        }
        std::vector<JobqMessages::DeadLetter> deadLetters;
        const std::map<std::string, ServiceQueue::ServiceQueue>::const_iterator queue
            = this->serviceQueues.find(subject);
        if (queue != this->serviceQueues.cend()) {
            deadLetters = queue->second.getDeadLetters(
                JobqSettings::MAXIMUM_LISTED_DEAD_LETTER_COUNT);
        }
        const JobqMessages::DeadLetterList deadLetterList(deadLetters);
        resultPayload = deadLetterList.getBytes();
    }

    // any other name of the namespace is no service
    else {
        this->sendRejected(clientName,
                           requestId,
                           submitRequest.getJobId(),
                           JobqDefinitions::JobqStatusType::INVALID_HEADER,
                           0);
        return;
    }

    // the result carries the request id of the submission
    const JobqMessages::ResultMessage resultMessage(submitRequest.getJobId(),
                                                    1,
                                                    JobqDefinitions::JobqStatusType::DONE,
                                                    resultPayload,
                                                    0,
                                                    0,
                                                    0);
    if (!resultMessage.getValid()) {
        this->sendRejected(clientName,
                           requestId,
                           submitRequest.getJobId(),
                           JobqDefinitions::JobqStatusType::PAYLOAD_TOO_LARGE,
                           JobqSettings::MaximumPayloadSize);
        return;
    }
    [[maybe_unused]] const bool sent
        = this->sendClientMessage(clientName,
                                  JobqDefinitions::fromMessageType(
                                      JobqDefinitions::MessageType::RESULT),
                                  requestId,
                                  resultMessage.getBytes());
}

void Broker::onChunkMessage(const std::string &workerName,
                            const Envelope::Envelope &envelope,
                            std::vector<zmq::message_t> &frames)
{
    // chunk must decode and bring its data frame
    static constexpr size_t chunkFrameCount = 3;
    const JobqMessages::ChunkMessage chunkMessage(envelope.getBody().data(),
                                                  envelope.getBody().size());
    if (!chunkMessage.getValid() || frames.size() != chunkFrameCount) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        return;
    }

    // the dispatch id must name a job that runs on this worker with this attempt
    JobTable::JobKey jobKey;
    JobTable::Job job;
    if (!this->jobTable.getJobKeyWithDispatchId(chunkMessage.getJobId(), jobKey)
        || !this->jobTable.getJob(jobKey, job)
        || job.jobStateType != JobqDefinitions::JobStateType::RUNNING
        || job.workerName != workerName || job.attemptCount != chunkMessage.getAttempt()) {
        // notify the user
        const std::string debugMessage
            = "Broker " + this->brokerConfiguration.brokerName
              + " dropped a chunk of a job that does not run on its sender";
        Utils::logDebug(debugMessage);
        return;
    }

    // the chunk goes on with the job id of the client, its data frame is moved and not copied
    const JobqMessages::ChunkMessage forwardedChunk(job.jobId,
                                                    chunkMessage.getAttempt(),
                                                    chunkMessage.getChunkIndex(),
                                                    chunkMessage.getChunkCount());
    if (!forwardedChunk.getValid()) {
        this->brokerStatistics.addCount(BrokerStatistics::CounterType::MALFORMED, 1);
        return;
    }
    const Envelope::Envelope forwardedEnvelope(JobqDefinitions::fromMessageType(
                                                   JobqDefinitions::MessageType::CHUNK),
                                               0,
                                               this->clock.getWallTime(),
                                               forwardedChunk.getBytes());
    if (!forwardedEnvelope.getValid()) {
        return;
    }
    std::vector<zmq::message_t> outgoing;
    outgoing.emplace_back(forwardedEnvelope.getBytes().data(), forwardedEnvelope.getBytes().size());
    outgoing.emplace_back();
    outgoing.back().move(frames.at(2));
    [[maybe_unused]] const bool sent = this->sendToClient(job.clientName, outgoing);
}

bool Broker::sendClientMessage(const std::string &clientName,
                               const uint16_t messageType,
                               const uint64_t requestId,
                               const std::vector<uint8_t> &body)
{
    // the envelope must be valid
    const Envelope::Envelope envelope(messageType, requestId, this->clock.getWallTime(), body);
    if (!envelope.getValid()) {
        return false;
    }

    // send the envelope frame
    std::vector<zmq::message_t> frames;
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    return this->sendToClient(clientName, frames);
}

bool Broker::getWorkerWritable(const std::string &service, const size_t selectorIndex) const
{
    // a broker without a probe learns it from the send
    if (this->queueProbeHandler == nullptr) {
        return true;
    }

    // ask the probe with the routing id of the worker
    const std::string &workerName = this->selectorWorkers.at(service).at(selectorIndex);
    return this->queueProbeHandler->getWorkerWritable(workerName,
                                                      this->workerRecords.at(workerName).routingId);
}

bool Broker::sendWorkerMessage(const std::vector<uint8_t> &routingId,
                               const uint16_t messageType,
                               const std::vector<uint8_t> &body)
{
    // the envelope must be valid
    const Envelope::Envelope envelope(messageType, 0, this->clock.getWallTime(), body);
    if (!envelope.getValid()) {
        return false;
    }

    // send the envelope frame
    std::vector<zmq::message_t> frames;
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    return this->sendToWorker(routingId, frames);
}

void Broker::sendRejected(const std::string &clientName,
                          const uint64_t requestId,
                          const uint64_t jobId,
                          const JobqDefinitions::JobqStatusType jobqStatusType,
                          const uint64_t limit)
{
    // count the refusal and tell the client
    this->brokerStatistics.addCount(BrokerStatistics::CounterType::REJECTED, 1);
    const JobqMessages::RejectedResponse rejectedResponse(jobId, jobqStatusType, limit);
    [[maybe_unused]] const bool sent
        = this->sendClientMessage(clientName,
                                  JobqDefinitions::fromMessageType(
                                      JobqDefinitions::MessageType::REJECTED),
                                  requestId,
                                  rejectedResponse.getBytes());
}

void Broker::sendAccepted(const std::string &clientName,
                          const uint64_t requestId,
                          const uint64_t jobId,
                          const uint64_t queuedCount)
{
    // the response of an accepted job
    const JobqMessages::AcceptedResponse acceptedResponse(jobId, queuedCount);
    const Envelope::Envelope envelope(JobqDefinitions::fromMessageType(
                                          JobqDefinitions::MessageType::ACCEPTED),
                                      requestId,
                                      this->clock.getWallTime(),
                                      acceptedResponse.getBytes());
    if (!envelope.getValid()) {
        return;
    }

    // a batch journal holds the response until its flush, a flushed record goes out at once
    if (this->brokerJournal.getOpened() && this->brokerJournal.getUnflushedCount() > 0) {
        PendingResponse pendingResponse;
        pendingResponse.clientName = clientName;
        pendingResponse.envelopeBytes = envelope.getBytes();
        this->pendingResponses.push_back(pendingResponse);
        return;
    }
    [[maybe_unused]] const bool sent
        = this->sendClientMessage(clientName,
                                  JobqDefinitions::fromMessageType(
                                      JobqDefinitions::MessageType::ACCEPTED),
                                  requestId,
                                  acceptedResponse.getBytes());
}

void Broker::sendPendingResponses()
{
    // every response that waited goes out in its order
    std::vector<PendingResponse> waitingResponses;
    waitingResponses.swap(this->pendingResponses);
    std::for_each(waitingResponses.cbegin(),
                  waitingResponses.cend(),
                  [this](const PendingResponse &pendingResponse) {
                      std::vector<zmq::message_t> frames;
                      frames.emplace_back(pendingResponse.envelopeBytes.data(),
                                          pendingResponse.envelopeBytes.size());
                      [[maybe_unused]] const bool sent
                          = this->sendToClient(pendingResponse.clientName, frames);
                  });
}

void Broker::sendDisconnect(const std::vector<uint8_t> &routingId,
                            const JobqDefinitions::JobqStatusType jobqStatusType,
                            const std::string_view reasonText)
{
    // tell the worker why it is out
    const JobqMessages::DisconnectMessage disconnectMessage(jobqStatusType, reasonText);
    [[maybe_unused]] const bool sent
        = this->sendWorkerMessage(routingId,
                                  JobqDefinitions::fromMessageType(
                                      JobqDefinitions::MessageType::DISCONNECT),
                                  disconnectMessage.getBytes());

    // notify the user
    const std::string debugMessage = "Broker " + this->brokerConfiguration.brokerName
                                     + " sent DISCONNECT "
                                     + std::string(
                                         JobqDefinitions::getJobqStatusTypeText(jobqStatusType))
                                     + " to the worker " + getRoutingText(routingId);
    Utils::logDebug(debugMessage);
}

bool Broker::getClientAdmitted(const std::chrono::milliseconds currentTime)
{
    // a single broker serves every client
    if (this->brokerConfiguration.pairRoleType == BrokerPair::PairRoleType::SINGLE) {
        return true;
    }

    // the pair votes: a refused request is dropped so that the client fails over, FATAL stops the broker
    const BrokerPair::PairResultType pairResultType = this->brokerPair.onClientRequest(currentTime);
    if (pairResultType == BrokerPair::PairResultType::FATAL) {
        this->fatal = true;
        return false;
    }
    return pairResultType == BrokerPair::PairResultType::ACCEPTED;
}

bool Broker::getWorkersAdmitted() const
{
    // a single broker is always active
    if (this->brokerConfiguration.pairRoleType == BrokerPair::PairRoleType::SINGLE) {
        return true;
    }

    // a passive broker and a backup that waits for its peer take no worker
    const JobqDefinitions::PairStateType pairStateType = this->brokerPair.getPairStateType();
    return pairStateType != JobqDefinitions::PairStateType::PASSIVE
           && pairStateType != JobqDefinitions::PairStateType::BACKUP;
}

bool Broker::addService(const std::string &service)
{
    // a known service has its queue and selector
    if (this->serviceQueues.count(service) > 0) {
        return true;
    }

    // the number of services is bounded
    if (this->serviceQueues.size() >= JobqSettings::MAXIMUM_SERVICE_COUNT) {
        return false;
    }

    // make the queue and the selector of the service
    this->serviceQueues.emplace(std::piecewise_construct,
                                std::forward_as_tuple(service),
                                std::forward_as_tuple(service,
                                                      JobqSettings::MAXIMUM_QUEUED_JOB_COUNT,
                                                      JobqSettings::MAXIMUM_DEAD_LETTER_COUNT));
    this->workerSelectors
        .emplace(std::piecewise_construct,
                 std::forward_as_tuple(service),
                 std::forward_as_tuple(this->brokerConfiguration.selectionStrategyType,
                                       this->brokerConfiguration.seed));
    return true;
}

void Broker::failJob(const JobTable::Job &job,
                     const JobqDefinitions::JobqStatusType jobqStatusType,
                     const std::string_view reasonText,
                     const std::chrono::milliseconds currentTime)
{
    // the job ends in the table
    const JobTable::JobKey jobKey = {job.clientName, job.jobId};
    if (job.jobStateType == JobqDefinitions::JobStateType::RUNNING) {
        this->removeRunningDeadline(job);
    }
    if (!this->jobTable.failJob(jobKey, jobqStatusType, currentTime)) {
        return;
    }

    // the journal forgets the job and the client learns the reason
    this->journalFinished(jobKey, jobqStatusType);
    this->brokerStatistics.addCount(BrokerStatistics::CounterType::FAILED, 1);
    this->publishTrace(job, JobqDefinitions::JobEventType::FAILED, jobqStatusType);
    const JobqMessages::FailedMessage failedMessage(job.jobId,
                                                    jobqStatusType,
                                                    job.attemptCount,
                                                    reasonText);
    const bool delivered = this->sendClientMessage(job.clientName,
                                                   JobqDefinitions::fromMessageType(
                                                       JobqDefinitions::MessageType::FAILED),
                                                   0,
                                                   failedMessage.getBytes());
    if (!delivered) {
        this->holdResult(job.clientName, job.jobId);
    }
}

void Broker::quarantineJob(const JobTable::Job &job, const std::chrono::milliseconds currentTime)
{
    // the job is quarantined in the table
    const JobTable::JobKey jobKey = {job.clientName, job.jobId};
    if (!this->jobTable.deadLetterJob(jobKey, currentTime)) {
        return;
    }

    // the service keeps a dead letter without the payload
    const std::map<std::string, ServiceQueue::ServiceQueue>::iterator queue
        = this->serviceQueues.find(job.jobHeader.service);
    if (queue != this->serviceQueues.end()) {
        JobqMessages::DeadLetter deadLetter;
        deadLetter.jobId = job.jobId;
        deadLetter.clientName = job.clientName;
        deadLetter.service = job.jobHeader.service;
        deadLetter.jobqStatusType = JobqDefinitions::JobqStatusType::DEAD_LETTERED;
        deadLetter.attemptCount = job.attemptCount;
        deadLetter.failedTime = this->clock.getWallTime();
        queue->second.addDeadLetter(deadLetter);
    }

    // the journal forgets the job and the client learns the reason
    this->journalFinished(jobKey, JobqDefinitions::JobqStatusType::DEAD_LETTERED);
    this->brokerStatistics.addCount(BrokerStatistics::CounterType::DEAD_LETTERED, 1);
    this->publishTrace(job,
                       JobqDefinitions::JobEventType::DEAD_LETTERED,
                       JobqDefinitions::JobqStatusType::DEAD_LETTERED);
    const JobqMessages::FailedMessage failedMessage(job.jobId,
                                                    JobqDefinitions::JobqStatusType::DEAD_LETTERED,
                                                    job.attemptCount,
                                                    "the job failed every attempt");
    const bool delivered = this->sendClientMessage(job.clientName,
                                                   JobqDefinitions::fromMessageType(
                                                       JobqDefinitions::MessageType::FAILED),
                                                   0,
                                                   failedMessage.getBytes());
    if (!delivered) {
        this->holdResult(job.clientName, job.jobId);
    }

    // warn the user
    const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                       + " quarantined the job " + std::to_string(job.jobId)
                                       + " of the client " + job.clientName + " and the service "
                                       + job.jobHeader.service + " after "
                                       + std::to_string(job.attemptCount) + " attempts";
    Utils::logWarning(warningMessage);
}

void Broker::holdResult(const std::string &clientName, const uint64_t jobId)
{
    // the table keeps the finished job for its retention period, the held result goes out from there
    this->heldJobIds[clientName].insert(jobId);
}

void Broker::sendHeldResults(const std::string &clientName)
{
    // client must have held results
    const std::map<std::string, std::set<uint64_t>>::iterator held = this->heldJobIds.find(
        clientName);
    if (held == this->heldJobIds.end()) {
        return;
    }
    const std::set<uint64_t> jobIds = held->second;
    this->heldJobIds.erase(held);

    // a retained job answers with its result or its failure, a send that fails holds it again
    std::for_each(jobIds.cbegin(), jobIds.cend(), [this, &clientName](const uint64_t jobId) {
        // the job must still be retained, finished and inline
        JobTable::Job job;
        const bool retained = this->jobTable.getJob({clientName, jobId}, job)
                              && job.jobStateType != JobqDefinitions::JobStateType::QUEUED
                              && job.jobStateType != JobqDefinitions::JobStateType::RUNNING;
        const bool resultLost = job.jobStateType == JobqDefinitions::JobStateType::DONE
                                && job.resultBytes.empty();
        if (!retained || resultLost) {
            return;
        }

        // a job that ended without a result answers with FAILED, the others with their RESULT
        bool delivered = false;
        if (job.jobStateType != JobqDefinitions::JobStateType::DONE) {
            const JobqMessages::FailedMessage
                failedMessage(jobId,
                              job.jobqStatusType,
                              job.attemptCount,
                              "the job ended while the client was away");
            delivered = this->sendClientMessage(clientName,
                                                JobqDefinitions::fromMessageType(
                                                    JobqDefinitions::MessageType::FAILED),
                                                0,
                                                failedMessage.getBytes());
        } else {
            delivered = this->sendClientMessage(clientName,
                                                JobqDefinitions::fromMessageType(
                                                    JobqDefinitions::MessageType::RESULT),
                                                0,
                                                job.resultBytes);
        }
        if (!delivered) {
            this->holdResult(clientName, jobId);
            return;
        }
        this->publishTrace(job, JobqDefinitions::JobEventType::DELIVERED, job.jobqStatusType);
    });
}

void Broker::removeHeldResults()
{
    // a held job id stays only while the table retains its job
    std::map<std::string, std::set<uint64_t>> retainedJobIds;
    std::for_each(this->heldJobIds.cbegin(),
                  this->heldJobIds.cend(),
                  [this,
                   &retainedJobIds](const std::pair<const std::string, std::set<uint64_t>> &entry) {
                      std::for_each(entry.second.cbegin(),
                                    entry.second.cend(),
                                    [this, &entry, &retainedJobIds](const uint64_t jobId) {
                                        // job must still be in the table
                                        const JobqDefinitions::JobStateType jobStateType
                                            = this->jobTable.getJobStateType({entry.first, jobId});
                                        if (jobStateType == JobqDefinitions::JobStateType::UNKNOWN) {
                                            return;
                                        }
                                        retainedJobIds[entry.first].insert(jobId);
                                    });
                  });

    // a client without held jobs leaves the map
    this->heldJobIds.swap(retainedJobIds);
}

void Broker::returnCredit(const std::string &workerName, const uint64_t dispatchId)
{
    // the worker must be known and must hold the credit of the dispatch
    const std::map<std::string, std::set<uint64_t>>::iterator outstanding
        = this->outstandingDispatchIds.find(workerName);
    if (outstanding == this->outstandingDispatchIds.end()
        || outstanding->second.erase(dispatchId) == 0) {
        return;
    }

    // the credit goes back to the selector of the service
    const WorkerRecord &workerRecord = this->workerRecords.at(workerName);
    const std::map<std::string, WorkerSelector::WorkerSelector>::iterator selector
        = this->workerSelectors.find(workerRecord.service);
    if (selector != this->workerSelectors.end()) {
        selector->second.setCompleted(workerRecord.selectorIndex);
    }
}

void Broker::addRunningDeadline(const JobTable::Job &job)
{
    // only a job with a deadline needs an entry
    if (job.deadlineTime == std::chrono::milliseconds::zero()) {
        return;
    }
    this->runningDeadlines.emplace(job.deadlineTime, JobTable::JobKey{job.clientName, job.jobId});
}

void Broker::removeRunningDeadline(const JobTable::Job &job)
{
    // only a job with a deadline has an entry
    if (job.deadlineTime == std::chrono::milliseconds::zero()) {
        return;
    }

    // find the entry of the job among the ones of its deadline
    std::multimap<std::chrono::milliseconds, JobTable::JobKey>::iterator iterator
        = this->runningDeadlines.lower_bound(job.deadlineTime);
    while (iterator != this->runningDeadlines.end() && iterator->first == job.deadlineTime) {
        if (iterator->second.clientName == job.clientName && iterator->second.jobId == job.jobId) {
            this->runningDeadlines.erase(iterator);
            return;
        }
        ++iterator;
    }
}

void Broker::journalDispatched(const JobTable::JobKey &jobKey,
                               const uint32_t attempt,
                               const std::string &workerName)
{
    // a broker without a journal has nothing to write
    if (!this->brokerJournal.getOpened()) {
        return;
    }

    // a journal that can not be written stops the broker
    if (!this->brokerJournal.appendDispatched(jobKey, attempt, workerName)) {
        this->fatal = true;
    }
}

void Broker::journalRequeued(const JobTable::JobKey &jobKey, const uint32_t attempt)
{
    // a broker without a journal has nothing to write
    if (!this->brokerJournal.getOpened()) {
        return;
    }

    // a journal that can not be written stops the broker
    if (!this->brokerJournal.appendRequeued(jobKey, attempt)) {
        this->fatal = true;
    }
}

void Broker::journalFinished(const JobTable::JobKey &jobKey,
                             const JobqDefinitions::JobqStatusType jobqStatusType)
{
    // a broker without a journal has nothing to write
    if (!this->brokerJournal.getOpened()) {
        return;
    }

    // a journal that can not be written stops the broker
    if (!this->brokerJournal.appendFinished(jobKey, jobqStatusType)) {
        this->fatal = true;
    }
}

void Broker::flushJournal(const std::chrono::milliseconds currentTime, const bool forced)
{
    // a broker without a journal sends its responses at once
    if (!this->brokerJournal.getOpened()) {
        this->sendPendingResponses();
        return;
    }

    // a batch flushes when it waited long enough or a drain needs it
    const bool flushNeeded = this->brokerJournal.getUnflushedCount() > 0
                             && (forced || this->brokerJournal.getFlushDue(currentTime));
    if (flushNeeded && !this->brokerJournal.flush()) {
        // warn the user
        const std::string warningMessage = "Broker " + this->brokerConfiguration.brokerName
                                           + " can not flush its journal and stops";
        Utils::logWarning(warningMessage);
        this->fatal = true;
        return;
    }

    // the responses of the flushed batch go out
    if (this->brokerJournal.getUnflushedCount() == 0) {
        this->sendPendingResponses();
    }
}

void Broker::maintainWorkers(const std::chrono::milliseconds currentTime)
{
    // heartbeats go to every worker once per period
    if (currentTime - this->lastHeartbeatTime >= JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC) {
        this->lastHeartbeatTime = currentTime;
        ++this->heartbeatCounter;
        const ControlMessages::HeartbeatMessage heartbeatMessage(this->brokerConfiguration.brokerName,
                                                                 this->heartbeatCounter);
        std::for_each(this->workerRecords.cbegin(),
                      this->workerRecords.cend(),
                      [this,
                       &heartbeatMessage](const std::pair<const std::string, WorkerRecord> &entry) {
                          [[maybe_unused]] const bool sent
                              = this->sendWorkerMessage(entry.second.routingId,
                                                        Definitions::fromMessageType(
                                                            Definitions::MessageType::HEARTBEAT),
                                                        heartbeatMessage.getBytes());
                      });
    }

    // a worker silent for one period is suspect, with credit it is ready and without it busy
    std::for_each(this->workerRecords.begin(),
                  this->workerRecords.end(),
                  [this, currentTime](std::pair<const std::string, WorkerRecord> &entry) {
                      const std::map<std::string, std::chrono::milliseconds>::const_iterator seen
                          = this->workerSeenTimes.find(entry.first);
                      const bool silent = seen != this->workerSeenTimes.cend()
                                          && currentTime - seen->second
                                                 >= JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC;
                      if (silent) {
                          entry.second.workerStateType = JobqDefinitions::WorkerStateType::SUSPECT;
                          return;
                      }
                      const WorkerSelector::WorkerLoad workerLoad
                          = this->workerSelectors.at(entry.second.service)
                                .getWorkerLoad(entry.second.selectorIndex);
                      entry.second.workerStateType = workerLoad.credit > 0
                                                         ? JobqDefinitions::WorkerStateType::READY
                                                         : JobqDefinitions::WorkerStateType::BUSY;
                  });

    // a worker silent for the liveness count of periods is forgotten and its jobs go back
    const std::vector<std::string> expiredWorkers = this->heartbeatTracker.getExpiredPeers(
        currentTime);
    std::for_each(expiredWorkers.cbegin(),
                  expiredWorkers.cend(),
                  [this, currentTime](const std::string &workerName) {
                      this->brokerStatistics.addCount(BrokerStatistics::CounterType::EXPIRED_WORKERS,
                                                      1);
                      const size_t requeuedCount = this->removeWorker(workerName, currentTime);

                      // warn the user
                      const std::string warningMessage = "Broker "
                                                         + this->brokerConfiguration.brokerName
                                                         + " expired the worker " + workerName
                                                         + ", requeued "
                                                         + std::to_string(requeuedCount) + " jobs";
                      Utils::logWarning(warningMessage);
                  });
}

void Broker::maintainTables(const std::chrono::milliseconds currentTime)
{
    // retained results, the held results of their jobs and the quotas of idle clients leave
    [[maybe_unused]] const size_t removedJobCount = this->jobTable.removeRetainedJobs(currentTime);
    this->removeHeldResults();
    [[maybe_unused]] const size_t removedQuotaCount = this->brokerSecurity.removeIdleClients(
        currentTime);

    // clients without unfinished jobs that were silent for the retention period leave
    std::vector<std::string> idleClients;
    std::for_each(this->clientRecords.cbegin(),
                  this->clientRecords.cend(),
                  [this, currentTime, &idleClients](
                      const std::pair<const std::string, ClientRecord> &entry) {
                      const bool idle = currentTime - entry.second.seenTime
                                        >= JobqSettings::RESULT_RETENTION_PERIOD_MSEC;
                      if (idle && this->jobTable.getClientUnfinishedCount(entry.first) == 0) {
                          idleClients.push_back(entry.first);
                      }
                  });
    std::for_each(idleClients.cbegin(), idleClients.cend(), [this](const std::string &clientName) {
        const std::string userId = this->clientRecords.at(clientName).userId;
        const std::map<std::string, std::set<std::string>>::iterator users = this->userClients.find(
            userId);
        if (users != this->userClients.end()) {
            users->second.erase(clientName);
            if (users->second.empty()) {
                this->userClients.erase(users);
            }
        }
        const std::vector<std::vector<uint8_t>> &routingFrames = this->clientRecords.at(clientName)
                                                                     .routingFrames;
        const std::map<std::vector<uint8_t>, std::string>::iterator connectionIterator
            = routingFrames.empty() ? this->connectionClients.end()
                                    : this->connectionClients.find(routingFrames.back());
        if (connectionIterator != this->connectionClients.end()
            && connectionIterator->second == clientName) {
            this->connectionClients.erase(connectionIterator);
        }
        this->clientRecords.erase(clientName);
    });

    // a service without queued jobs, workers and dead letters frees its place among the services
    std::vector<std::string> idleServices;
    std::for_each(this->serviceQueues.cbegin(),
                  this->serviceQueues.cend(),
                  [this, &idleServices](
                      const std::pair<const std::string, ServiceQueue::ServiceQueue> &entry) {
                      const bool idle = entry.second.getQueuedCount() == 0
                                        && entry.second.getDeadLetterCount() == 0
                                        && this->workerSelectors.at(entry.first).getWorkerCount()
                                               == 0;
                      if (idle) {
                          idleServices.push_back(entry.first);
                      }
                  });
    std::for_each(idleServices.cbegin(), idleServices.cend(), [this](const std::string &service) {
        this->serviceQueues.erase(service);
        this->workerSelectors.erase(service);
        this->selectorWorkers.erase(service);
    });

    // a long journal is compacted to the unfinished jobs
    if (this->brokerJournal.getOpened()
        && this->brokerJournal.getRecordCount() >= JobqSettings::JOURNAL_COMPACTION_RECORD_COUNT) {
        std::vector<JobTable::Job> unfinishedJobs;
        const std::vector<JobTable::JobKey> jobKeys = this->jobTable.getUnfinishedJobs();
        std::for_each(jobKeys.cbegin(),
                      jobKeys.cend(),
                      [this, &unfinishedJobs](const JobTable::JobKey &jobKey) {
                          JobTable::Job job;
                          if (this->jobTable.getJob(jobKey, job)) {
                              unfinishedJobs.push_back(job);
                          }
                      });
        if (!this->brokerJournal.compact(unfinishedJobs)) {
            // warn the user, a journal that is not open any more stops the broker
            Utils::logWarning("Broker " + this->brokerConfiguration.brokerName
                              + " can not compact its journal");
            this->fatal = this->fatal || !this->brokerJournal.getOpened();
        }
    }
}

void Broker::publishStatistics(const std::chrono::milliseconds currentTime)
{
    // the feed must be open and its period must have passed
    if (!this->statisticsPublisher.getSocket().getOpened()
        || !this->brokerStatistics.getPublishDue(currentTime)) {
        return;
    }

    // publish the counters and the rows of the services
    JobqMessages::StatisticsMessage statisticsMessage
        = this->brokerStatistics.getStatisticsMessage(this->getPairStateType(),
                                                      this->draining,
                                                      this->getServiceStatistics());

    // a probe adds the jobs in flight of every worker and its rows to the counters
    if (this->queueProbeHandler != nullptr) {
        std::for_each(this->workerRecords.cbegin(),
                      this->workerRecords.cend(),
                      [this](const std::pair<const std::string, WorkerRecord> &workerRecord) {
                          const std::map<std::string, std::set<uint64_t>>::const_iterator dispatchIds
                              = this->outstandingDispatchIds.find(workerRecord.first);
                          this->queueProbeHandler
                              ->onQueueDepth(workerRecord.first,
                                             dispatchIds == this->outstandingDispatchIds.cend()
                                                 ? 0
                                                 : dispatchIds->second.size());
                      });
        std::vector<ControlMessages::ControlStatistic> controlStatistics
            = statisticsMessage.getControlStatistics();
        const std::vector<ControlMessages::ControlStatistic> queueStatistics
            = this->queueProbeHandler->takeQueueStatistics();
        controlStatistics.insert(controlStatistics.end(),
                                 queueStatistics.cbegin(),
                                 queueStatistics.cend());
        const JobqMessages::StatisticsMessage
            queueStatisticsMessage(statisticsMessage.getBrokerName(),
                                   statisticsMessage.getPairStateType(),
                                   statisticsMessage.getDraining(),
                                   controlStatistics,
                                   statisticsMessage.getServiceStatistics());

        // the rows of many workers can exceed the size of a message, the counters go out without them then
        if (queueStatisticsMessage.getValid()) {
            statisticsMessage = queueStatisticsMessage;
        } else if (!this->queueStatisticsRefused) {
            this->queueStatisticsRefused = true;

            // warn the user
            const std::string warningMessage = "The statistics of the broker "
                                               + this->brokerConfiguration.brokerName
                                               + " go out without the "
                                               + std::to_string(queueStatistics.size())
                                               + " rows of its queue probe, they do not fit";
            Utils::logWarning(warningMessage);
        }
    }
    if (!statisticsMessage.getValid()) {
        return;
    }
    [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
        = this->statisticsPublisher.publish(std::string(JobqDefinitions::STATISTICS_TOPIC),
                                            JobqDefinitions::fromMessageType(
                                                JobqDefinitions::MessageType::STATISTICS),
                                            statisticsMessage.getBytes());
}

size_t Broker::getUnfinishedCount(const std::string &clientName, const std::string &userId) const
{
    // a client without a key stands alone
    const std::map<std::string, std::set<std::string>>::const_iterator users = this->userClients
                                                                                   .find(userId);
    if (userId.empty() || users == this->userClients.cend()) {
        return this->jobTable.getClientUnfinishedCount(clientName);
    }

    // the identities of a key share its cap
    return std::accumulate(users->second.cbegin(),
                           users->second.cend(),
                           static_cast<size_t>(0),
                           [this](const size_t sum, const std::string &name) {
                               return sum + this->jobTable.getClientUnfinishedCount(name);
                           });
}

void Broker::cleanUp()
{
    // the journal goes to disk first, the responses that waited for it go out only when it got there
    if (this->brokerJournal.getOpened()) {
        const bool flushed = this->brokerJournal.getUnflushedCount() == 0
                             || this->brokerJournal.flush();
        if (flushed) {
            this->sendPendingResponses();
        }
        this->brokerJournal.close();
    }
    this->pendingResponses.clear();

    // free the in-process endpoints before the sockets close, libzmq frees them late otherwise
    if (!this->context.getShutDown()) {
        const std::string clientEndpoint = this->clientSocket.getLastEndpoint();
        if (this->brokerConfiguration.tapEndpoint.empty()
            && Endpoint::isInprocEndpoint(clientEndpoint)) {
            [[maybe_unused]] const Definitions::SocketStatusType unbound = this->clientSocket.unbind(
                clientEndpoint);
        }
        const std::string workerEndpoint = this->workerSocket.getLastEndpoint();
        if (Endpoint::isInprocEndpoint(workerEndpoint)) {
            [[maybe_unused]] const Definitions::SocketStatusType unbound = this->workerSocket.unbind(
                workerEndpoint);
        }
    }

    // close the sockets, the pair and the ZAP handler, the probe lets go of the worker socket first
    if (this->queueProbeHandler != nullptr) {
        this->queueProbeHandler->onWorkerSocketClosed();
    }
    this->clientSocket.close();
    this->workerSocket.close();
    this->statisticsPublisher.close();
    this->brokerPair.close();
    if (this->zapHandler.getRunning()) {
        this->zapHandler.stop();
    }
    this->opened = false;
}

} // namespace netcom::Broker
