#include "../include/JobClient.h"

#include <algorithm>
#include <limits>
#include <numeric>
#include <random>
#include <string>
#include <utility>

#include "../../../core/include/CRC32.h"
#include "../../../core/include/Definitions.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../message/include/Envelope.h"
#include "../../../security/include/Crypto.h"
#include "../include/JobqSettings.h"

namespace netcom::JobClient {

namespace {

/*
 * Get the seed of the client, a seed of zero asks for a random one.
 */
[[nodiscard]] uint32_t getResolvedSeed(const uint32_t seed)
{
    // a fixed seed stays as it is
    if (seed != 0) {
        return seed;
    }

    // a random seed is four bytes of the system generator
    static constexpr size_t seedSize = 4;
    static constexpr uint32_t byteShift = 8;
    const std::vector<uint8_t> seedBytes = Crypto::getRandomBytes(seedSize);
    const uint32_t randomSeed = std::accumulate(seedBytes.cbegin(),
                                                seedBytes.cend(),
                                                static_cast<uint32_t>(0),
                                                [](const uint32_t value, const uint8_t seedByte) {
                                                    return (value << byteShift) | seedByte;
                                                });

    // expose a seed that is never zero
    return randomSeed == 0 ? 1 : randomSeed;
}

/*
 * Get the routing name of a client, its name with a suffix of eight hexadecimal digits of the seed.
 */
[[nodiscard]] std::string getRoutingNameWith(const std::string &clientName, const uint32_t seed)
{
    // the first draw of the generator is the suffix
    static constexpr size_t suffixDigitCount = 8;
    std::mt19937 generator(seed);
    const uint64_t suffix = generator();

    // expose the name with its suffix
    return clientName + "-" + Utils::getHexText(suffix, suffixDigitCount);
}

/*
 * Get the epoch of the job ids, the second draw of the generator of the seed and never zero.
 */
[[nodiscard]] uint32_t getJobIdEpoch(const uint32_t seed)
{
    // the first draw is the suffix of the routing name
    std::mt19937 generator(seed);
    [[maybe_unused]] const uint32_t suffix = static_cast<uint32_t>(generator());
    const uint32_t epoch = static_cast<uint32_t>(generator());

    // expose the epoch
    return epoch == 0 ? 1 : epoch;
}

/*
 * Get the text of the bytes of a reason or a result.
 */
[[nodiscard]] std::string getBytesText(const std::vector<uint8_t> &bytes)
{
    // expose the bytes as text
    return std::string(bytes.cbegin(), bytes.cend());
}

} // namespace

JobClient::JobClient(Context::Context &context,
                     const Clock::Clock &clock,
                     JobClientHandler::JobClientHandler &jobClientHandler,
                     const JobClientConfiguration &jobClientConfiguration)
    : ReactorHandler::ReactorHandler()
    , RequestHandler::RequestHandler()
    , clock(clock)
    , jobClientHandler(jobClientHandler)
    , jobClientConfiguration(jobClientConfiguration)
    , resolvedSeed(getResolvedSeed(jobClientConfiguration.seed))
    , routingName(getRoutingNameWith(jobClientConfiguration.clientName, this->resolvedSeed))
    , requestClient(context,
                    clock,
                    *this,
                    jobClientConfiguration.clientName,
                    jobClientConfiguration.brokerEndpoints,
                    this->resolvedSeed)
    , reactor(nullptr)
    , dealerIndex(0)
    , jobIdEpoch(getJobIdEpoch(this->resolvedSeed))
    , jobIdCounter(1)
    , unfinishedJobs()
    , requestJobs()
    , waitingJobs()
    , submissionTimes()
    , retryPolicy(this->resolvedSeed)
    , finishedJobIds()
    , finishedOrder()
    , lastReopenCount(0)
    , heartbeatRequestId(0)
    , heartbeatCounter(0)
    , lastSentTime(std::chrono::milliseconds::zero())
    , lastHeardTime(std::chrono::milliseconds::zero())
    , duplicateCount(0)
    , resubmittedCount(0)
    , failoverCount(0)
{}

JobClient::~JobClient()
{
    // invoke clean up procedure, the handler may be gone so no job is reported
    this->requestJobs.clear();
    this->heartbeatRequestId = 0;
    this->requestClient.close();
}

bool JobClient::open(Reactor::Reactor &reactor)
{
    // client must not be open already, the reactor would watch its socket twice
    if (this->reactor != nullptr) {
        // warn the user
        const std::string warningMessage = "JobClient " + this->routingName + " is open already";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // name must leave room for the suffix in the routing name
    if (this->jobClientConfiguration.clientName.empty()
        || this->routingName.size() > JobqSettings::MAXIMUM_PEER_NAME_SIZE) {
        // warn the user
        const std::string warningMessage = "Client name '" + this->jobClientConfiguration.clientName
                                           + "' must have 1 to "
                                           + std::to_string(
                                               JobqSettings::MAXIMUM_PEER_NAME_SIZE
                                               - (this->routingName.size()
                                                  - this->jobClientConfiguration.clientName.size()))
                                           + " bytes";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // notify the user
    const std::string startingMessage = "Starting the JobClient " + this->routingName;
    Utils::logDebug(startingMessage);

    // libzmq gives the routing id of every reopen, the messages carry the routing name
    const Definitions::SocketStatusType socketStatusType = this->requestClient.open(
        this->jobClientConfiguration.socketOptions);
    if (socketStatusType != Definitions::SocketStatusType::CONNECTED) {
        // warn the user
        const std::string warningMessage = "JobClient " + this->routingName + " can not connect: "
                                           + std::string(
                                               Definitions::fromSocketStatusType(socketStatusType));
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // watch the socket of the request client
    this->reactor = &reactor;
    this->dealerIndex = reactor.addSocket(this->requestClient.getSocket());
    this->lastReopenCount = this->requestClient.getReopenCount();
    this->lastSentTime = this->clock.getTime();
    this->lastHeardTime = this->lastSentTime;

    // notify the user
    const std::string startedMessage = "Started the JobClient " + this->routingName + " on "
                                       + this->requestClient.getEndpoint();
    Utils::logDebug(startedMessage);

    // client opened successfully
    return true;
}

void JobClient::close()
{
    // notify the user
    const std::string closingMessage = "Closing the JobClient " + this->routingName;
    Utils::logDebug(closingMessage);

    // forget every job, the handler is told after the state is clean
    std::vector<uint64_t> jobIds;
    jobIds.reserve(this->unfinishedJobs.size());
    std::for_each(this->unfinishedJobs.cbegin(),
                  this->unfinishedJobs.cend(),
                  [&jobIds](const std::pair<const uint64_t, UnfinishedJob> &entry) {
                      jobIds.push_back(entry.first);
                  });
    std::for_each(jobIds.cbegin(), jobIds.cend(), [this](const uint64_t jobId) {
        this->finishJob(jobId);
    });
    this->requestJobs.clear();
    this->waitingJobs.clear();
    this->submissionTimes.clear();
    this->heartbeatRequestId = 0;

    // close the socket, the reports of its pending requests find no job
    this->requestClient.close();

    // notify listeners about the jobs that will not be answered
    std::for_each(jobIds.cbegin(), jobIds.cend(), [this](const uint64_t jobId) {
        this->jobClientHandler.onFailedJob(jobId,
                                           JobqDefinitions::JobqStatusType::CANCELLED,
                                           "client closed");
    });

    // notify the user
    const std::string closedMessage = "Closed the JobClient " + this->routingName;
    Utils::logDebug(closedMessage);
}

JobqDefinitions::JobqStatusType JobClient::submitJob(const JobqMessages::JobHeader &jobHeader,
                                                     const std::vector<uint8_t> &payload,
                                                     uint64_t &jobId)
{
    // service must be a name of 1 to 32 bytes and not one of the broker itself
    const size_t serviceSize = jobHeader.service.size();
    if (serviceSize < 1 || serviceSize > JobqSettings::MAXIMUM_SERVICE_NAME_SIZE
        || JobqDefinitions::isInternalService(jobHeader.service)) {
        // warn the user
        const std::string warningMessage = "JobClient " + this->routingName
                                           + " refuses the service '" + jobHeader.service
                                           + "', it needs 1 to "
                                           + std::to_string(JobqSettings::MAXIMUM_SERVICE_NAME_SIZE)
                                           + " bytes and no mmi prefix";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return JobqDefinitions::JobqStatusType::INVALID_HEADER;
    }

    // priority must be a known lane
    if (jobHeader.priorityType == JobqDefinitions::PriorityType::UNKNOWN) {
        // warn the user
        const std::string warningMessage = "JobClient " + this->routingName
                                           + " refuses a job with an unknown priority";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return JobqDefinitions::JobqStatusType::INVALID_HEADER;
    }

    // payload must fit the message
    if (payload.size() > JobqSettings::MaximumPayloadSize) {
        // warn the user
        const std::string warningMessage = "JobClient " + this->routingName
                                           + " refuses a payload of "
                                           + std::to_string(payload.size())
                                           + " bytes, the maximum is "
                                           + std::to_string(JobqSettings::MaximumPayloadSize);
        Utils::logWarning(warningMessage);

        // do not proceed further
        return JobqDefinitions::JobqStatusType::PAYLOAD_TOO_LARGE;
    }

    // expose the status of the new job
    return this->addJob(jobHeader, payload, jobId);
}

JobqDefinitions::JobqStatusType JobClient::discoverService(const std::string_view service,
                                                           uint64_t &jobId)
{
    // the broker answers its own service with the name of the service in the payload
    JobqMessages::JobHeader jobHeader;
    jobHeader.service = std::string(JobqDefinitions::MMI_SERVICE);

    // expose the status of the new job
    return this->addJob(jobHeader, std::vector<uint8_t>(service.cbegin(), service.cend()), jobId);
}

JobqDefinitions::JobqStatusType JobClient::listDeadLetters(const std::string_view service,
                                                           uint64_t &jobId)
{
    // the broker answers its own service with the name of the service in the payload
    JobqMessages::JobHeader jobHeader;
    jobHeader.service = std::string(JobqDefinitions::MMI_DEAD_LETTERS);

    // expose the status of the new job
    return this->addJob(jobHeader, std::vector<uint8_t>(service.cbegin(), service.cend()), jobId);
}

void JobClient::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // message must come from the socket of the request client
    if (socketIndex != this->dealerIndex || frames.empty()) {
        return;
    }

    // the broker is alive
    this->lastHeardTime = this->clock.getTime();

    // the first frame decides who takes the message
    Envelope::Envelope envelope;
    const Definitions::MessageStatusType messageStatusType
        = Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(0).data()),
                                 frames.at(0).size(),
                                 envelope);
    const JobqDefinitions::MessageType messageType
        = messageStatusType == Definitions::MessageStatusType::DECODED
              ? JobqDefinitions::toMessageType(envelope.getMessageType())
              : JobqDefinitions::MessageType::UNKNOWN;

    // a result, a failure or a chunk belongs to a job and not to a request
    switch (messageType) {
    case JobqDefinitions::MessageType::RESULT: {
        const JobqMessages::ResultMessage resultMessage(envelope.getBody().data(),
                                                        envelope.getBody().size());
        if (frames.size() != 1 || !resultMessage.getValid()) {
            // warn the user
            const std::string warningMessage = "JobClient " + this->routingName
                                               + " dropped a malformed RESULT";
            Utils::logWarning(warningMessage);
            return;
        }
        this->onResultMessage(resultMessage, envelope.getRequestId());
        return;
    }
    case JobqDefinitions::MessageType::FAILED: {
        const JobqMessages::FailedMessage failedMessage(envelope.getBody().data(),
                                                        envelope.getBody().size());
        if (frames.size() != 1 || !failedMessage.getValid()) {
            // warn the user
            const std::string warningMessage = "JobClient " + this->routingName
                                               + " dropped a malformed FAILED";
            Utils::logWarning(warningMessage);
            return;
        }
        this->onFailedMessage(failedMessage);
        return;
    }
    case JobqDefinitions::MessageType::CHUNK: {
        const JobqMessages::ChunkMessage chunkMessage(envelope.getBody().data(),
                                                      envelope.getBody().size());
        if (frames.size() != 2 || !chunkMessage.getValid()) {
            // warn the user
            const std::string warningMessage = "JobClient " + this->routingName
                                               + " dropped a malformed CHUNK";
            Utils::logWarning(warningMessage);
            return;
        }
        this->onChunkMessage(chunkMessage, frames.at(1));
        return;
    }
    default: {
        break;
    }
    }

    // the request client pairs every other message with its request
    [[maybe_unused]] const Definitions::MessageStatusType receivedStatusType
        = this->requestClient.onReceivedMessage(frames);
}

void JobClient::maintain(const std::chrono::milliseconds currentTime)
{
    // run the timers of the request client, a timeout reopens its socket
    this->requestClient.maintain(currentTime);

    // a reopen is a failover, the new broker does not know the jobs
    const uint64_t currentReopenCount = this->requestClient.getReopenCount();
    if (currentReopenCount != this->lastReopenCount) {
        this->failoverCount += currentReopenCount - this->lastReopenCount;
        this->lastReopenCount = currentReopenCount;
        this->resubmitJobs(currentTime);
    }

    // send the jobs that wait
    this->submitWaitingJobs(currentTime);

    // grant the credit that a failed send left open
    std::vector<uint64_t> jobIds;
    std::for_each(this->unfinishedJobs.cbegin(),
                  this->unfinishedJobs.cend(),
                  [&jobIds](const std::pair<const uint64_t, UnfinishedJob> &entry) {
                      if (entry.second.chunkAttempt != 0) {
                          jobIds.push_back(entry.first);
                      }
                  });
    std::for_each(jobIds.cbegin(), jobIds.cend(), [this](const uint64_t jobId) {
        this->sendCredit(this->unfinishedJobs.at(jobId));
    });

    // end the jobs that waited long enough
    this->giveUpJobs(currentTime);

    // ask the broker when it is quiet
    this->sendPing(currentTime);
}

void JobClient::onReceivedResponse(const uint64_t requestId,
                                   const uint16_t messageType,
                                   const std::vector<uint8_t> &body)
{
    // the answer of a heartbeat only proves the broker
    if (requestId == this->heartbeatRequestId) {
        this->heartbeatRequestId = 0;
        return;
    }

    // response must belong to the submission of a job
    std::map<uint64_t, uint64_t>::iterator requestIterator = this->requestJobs.find(requestId);
    if (requestIterator == this->requestJobs.end()) {
        return;
    }
    const uint64_t jobId = requestIterator->second;
    this->requestJobs.erase(requestIterator);
    std::map<uint64_t, UnfinishedJob>::iterator jobIterator = this->unfinishedJobs.find(jobId);
    if (jobIterator == this->unfinishedJobs.end()) {
        return;
    }
    UnfinishedJob &unfinishedJob = jobIterator->second;
    unfinishedJob.requestId = 0;

    // the broker stored the job
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    if (messageType == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::ACCEPTED)) {
        const JobqMessages::AcceptedResponse acceptedResponse(body.data(), body.size());
        if (!acceptedResponse.getValid()) {
            // warn the user
            const std::string warningMessage = "JobClient " + this->routingName
                                               + " dropped a malformed ACCEPTED of the job "
                                               + std::to_string(jobId);
            Utils::logWarning(warningMessage);
            return;
        }
        unfinishedJob.accepted = true;
        this->jobClientHandler.onAcceptedJob(jobId, acceptedResponse.getQueuedCount());
        return;
    }

    // the broker refused the job
    if (messageType == JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::REJECTED)) {
        const JobqMessages::RejectedResponse rejectedResponse(body.data(), body.size());
        if (!rejectedResponse.getValid()) {
            // warn the user
            const std::string warningMessage = "JobClient " + this->routingName
                                               + " dropped a malformed REJECTED of the job "
                                               + std::to_string(jobId);
            Utils::logWarning(warningMessage);
            return;
        }

        // a full queue or a busy client may recover, so the job waits and goes out again
        const JobqDefinitions::JobqStatusType jobqStatusType = rejectedResponse.getJobqStatusType();
        if (jobqStatusType == JobqDefinitions::JobqStatusType::QUEUE_FULL
            || jobqStatusType == JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED) {
            // notify the user
            const std::string debugMessage = "JobClient " + this->routingName + " got "
                                             + std::string(JobqDefinitions::getJobqStatusTypeText(
                                                 jobqStatusType))
                                             + " with the limit "
                                             + std::to_string(rejectedResponse.getLimit())
                                             + " for the job " + std::to_string(jobId)
                                             + ", it tries again later";
            Utils::logDebug(debugMessage);
            this->scheduleSubmission(jobId, currentTime, true);
            return;
        }

        // every other refusal is final
        const std::string reasonText = "the broker refused the job: "
                                       + std::string(
                                           JobqDefinitions::getJobqStatusTypeText(jobqStatusType));
        this->finishJob(jobId);
        this->jobClientHandler.onFailedJob(jobId, jobqStatusType, reasonText);
        return;
    }

    // the broker could not read the submission
    const std::string warningMessage = "JobClient " + this->routingName + " got the message type "
                                       + std::to_string(messageType)
                                       + " to the submission of the job " + std::to_string(jobId);
    Utils::logWarning(warningMessage);
    this->finishJob(jobId);
    this->jobClientHandler.onFailedJob(jobId,
                                       JobqDefinitions::JobqStatusType::INVALID_HEADER,
                                       "the broker could not read the submission");
}

void JobClient::onReceivedRetryReport(const RetryReport::RetryReport &retryReport)
{
    // report of the heartbeat only ends the ping
    if (retryReport.requestId == this->heartbeatRequestId) {
        this->heartbeatRequestId = 0;
        return;
    }

    // report must belong to the submission of a job
    std::map<uint64_t, uint64_t>::iterator requestIterator = this->requestJobs.find(
        retryReport.requestId);
    if (requestIterator == this->requestJobs.end()) {
        return;
    }
    const uint64_t jobId = requestIterator->second;
    this->requestJobs.erase(requestIterator);
    std::map<uint64_t, UnfinishedJob>::iterator jobIterator = this->unfinishedJobs.find(jobId);
    if (jobIterator == this->unfinishedJobs.end()) {
        return;
    }
    jobIterator->second.requestId = 0;

    // warn the user
    const std::string warningMessage = "JobClient " + this->routingName + " reports the job "
                                       + std::to_string(jobId) + " unanswered: "
                                       + RetryReport::getRetryReportText(retryReport);
    Utils::logWarning(warningMessage);

    // the job waits for its delay and goes out again, until its give-up time ends it
    this->scheduleSubmission(jobId, this->clock.getTime(), true);
}

size_t JobClient::getUnfinishedCount() const
{
    // expose the number of unfinished jobs
    return this->unfinishedJobs.size();
}

uint64_t JobClient::getDuplicateCount() const
{
    // expose the number of duplicate results
    return this->duplicateCount;
}

uint64_t JobClient::getResubmittedCount() const
{
    // expose the number of resubmitted jobs
    return this->resubmittedCount;
}

uint64_t JobClient::getFailoverCount() const
{
    // expose the number of failovers
    return this->failoverCount;
}

std::string JobClient::getRoutingName() const
{
    // expose the routing name
    return this->routingName;
}

std::string JobClient::getEndpoint() const
{
    // expose the endpoint of the request client
    return this->requestClient.getEndpoint();
}

bool JobClient::sendSubmission(UnfinishedJob &unfinishedJob)
{
    // build the submission of the job
    const JobqMessages::SubmitRequest submitRequest(unfinishedJob.jobId,
                                                    unfinishedJob.jobHeader,
                                                    unfinishedJob.payload,
                                                    this->routingName);
    if (!submitRequest.getValid()) {
        // warn the user
        const std::string warningMessage = "JobClient " + this->routingName
                                           + " can not build the submission of the job "
                                           + std::to_string(unfinishedJob.jobId);
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // the request client keeps the submission until its answer
    uint64_t requestId = 0;
    const Definitions::RequestStatusType requestStatusType
        = this->requestClient.sendRequest(JobqDefinitions::fromMessageType(
                                              JobqDefinitions::MessageType::SUBMIT),
                                          submitRequest.getBytes(),
                                          requestId);
    if (requestStatusType != Definitions::RequestStatusType::UNKNOWN) {
        return false;
    }

    // keep track of the request of the job
    unfinishedJob.requestId = requestId;
    this->requestJobs[requestId] = unfinishedJob.jobId;
    this->lastSentTime = this->clock.getTime();

    // submission sent successfully
    return true;
}

void JobClient::onChunkMessage(const JobqMessages::ChunkMessage &chunkMessage,
                               const zmq::message_t &dataFrame)
{
    // chunk must belong to an unfinished job
    std::map<uint64_t, UnfinishedJob>::iterator jobIterator = this->unfinishedJobs.find(
        chunkMessage.getJobId());
    if (jobIterator == this->unfinishedJobs.end()) {
        // notify the user
        const std::string debugMessage = "JobClient " + this->routingName
                                         + " dropped a chunk of the job "
                                         + std::to_string(chunkMessage.getJobId())
                                         + " that no one waits for";
        Utils::logDebug(debugMessage);

        // do not proceed further
        return;
    }
    UnfinishedJob &unfinishedJob = jobIterator->second;

    // chunk must be within the sizes of a result
    static constexpr uint64_t maximumChunkCount = JobqSettings::MAXIMUM_RESULT_SIZE
                                                      / JobqSettings::ResultChunkSize
                                                  + 1;
    if (dataFrame.size() > JobqSettings::ResultChunkSize
        || chunkMessage.getChunkCount() > maximumChunkCount
        || chunkMessage.getChunkIndex() >= chunkMessage.getChunkCount()) {
        // warn the user
        const std::string warningMessage = "JobClient " + this->routingName + " dropped the chunk "
                                           + std::to_string(chunkMessage.getChunkIndex()) + " of "
                                           + std::to_string(chunkMessage.getChunkCount())
                                           + " of the job " + std::to_string(unfinishedJob.jobId)
                                           + ", its size or its index is out of range";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // chunk of an older attempt is dropped, the trailer check decides about the result
    const uint32_t attempt = chunkMessage.getAttempt();
    if (attempt < unfinishedJob.chunkAttempt) {
        // notify the user
        const std::string debugMessage = "JobClient " + this->routingName
                                         + " dropped a chunk of the old attempt "
                                         + std::to_string(attempt) + " of the job "
                                         + std::to_string(unfinishedJob.jobId);
        Utils::logDebug(debugMessage);

        // do not proceed further
        return;
    }

    // chunk of a newer attempt starts the result again, the handler gets chunk zero again
    if (attempt > unfinishedJob.chunkAttempt) {
        unfinishedJob.chunkAttempt = attempt;
        unfinishedJob.nextChunkIndex = 0;
        unfinishedJob.receivedSize = 0;
        unfinishedJob.receivedChecksum = 0;
        unfinishedJob.grantedCredit = JobqSettings::CHUNK_CREDIT_WINDOW;
    }

    // chunk out of order is dropped, the gap makes the trailer check fail
    if (chunkMessage.getChunkIndex() != unfinishedJob.nextChunkIndex) {
        // warn the user
        const std::string warningMessage = "JobClient " + this->routingName + " expected the chunk "
                                           + std::to_string(unfinishedJob.nextChunkIndex)
                                           + " of the job " + std::to_string(unfinishedJob.jobId)
                                           + " and dropped the chunk "
                                           + std::to_string(chunkMessage.getChunkIndex());
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // hand the chunk over, it is valid only during the call and is never kept
    const uint8_t *chunkData = static_cast<const uint8_t *>(dataFrame.data());
    const uint64_t jobId = unfinishedJob.jobId;
    unfinishedJob.receivedSize += dataFrame.size();
    unfinishedJob.receivedChecksum = CRC32::getCRC32(unfinishedJob.receivedChecksum,
                                                     chunkData,
                                                     dataFrame.size());
    ++unfinishedJob.nextChunkIndex;
    if (unfinishedJob.grantedCredit > 0) {
        --unfinishedJob.grantedCredit;
    }
    this->jobClientHandler.onReceivedChunk(jobId,
                                           attempt,
                                           chunkMessage.getChunkIndex(),
                                           chunkData,
                                           dataFrame.size());

    // the handler may have ended the job, a job that goes on grants its credit
    std::map<uint64_t, UnfinishedJob>::iterator currentIterator = this->unfinishedJobs.find(jobId);
    if (currentIterator != this->unfinishedJobs.end()) {
        this->sendCredit(currentIterator->second);
    }
}

void JobClient::finishJob(const uint64_t jobId)
{
    // job must be unfinished
    std::map<uint64_t, UnfinishedJob>::iterator jobIterator = this->unfinishedJobs.find(jobId);
    if (jobIterator == this->unfinishedJobs.end()) {
        return;
    }

    // forget the submission that waits for its answer
    const uint64_t requestId = jobIterator->second.requestId;
    if (requestId != 0) {
        [[maybe_unused]] const bool cancelled = this->requestClient.cancelRequest(requestId);
        this->requestJobs.erase(requestId);
    }
    this->unfinishedJobs.erase(jobIterator);
    this->submissionTimes.erase(jobId);

    // remember the id against duplicates, the oldest ids make room
    if (this->finishedJobIds.insert(jobId).second) {
        this->finishedOrder.push_back(jobId);
    }
    while (this->finishedOrder.size() > JobqSettings::MAXIMUM_RETAINED_JOB_COUNT) {
        this->finishedJobIds.erase(this->finishedOrder.front());
        this->finishedOrder.pop_front();
    }
}

uint64_t JobClient::getNextJobId()
{
    // the epoch is the upper half and the counter the lower half
    static constexpr uint32_t epochShift = 32;
    const uint64_t jobId = (static_cast<uint64_t>(this->jobIdEpoch) << epochShift)
                           | this->jobIdCounter;

    // the counter never becomes zero
    ++this->jobIdCounter;
    if (this->jobIdCounter == 0) {
        this->jobIdCounter = 1;
    }

    // expose the job id
    return jobId;
}

JobqDefinitions::JobqStatusType JobClient::addJob(const JobqMessages::JobHeader &jobHeader,
                                                  const std::vector<uint8_t> &payload,
                                                  uint64_t &jobId)
{
    // client must be open
    if (!this->requestClient.getSocket().getOpened()) {
        // warn the user
        const std::string warningMessage = "JobClient " + this->routingName
                                           + " is not open and refuses the job";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return JobqDefinitions::JobqStatusType::CANCELLED;
    }

    // job must make a submission within the message limits, one that can never go out would block the others
    static constexpr uint64_t largestJobId = std::numeric_limits<uint64_t>::max();
    const JobqMessages::SubmitRequest submitRequest(largestJobId,
                                                    jobHeader,
                                                    payload,
                                                    this->routingName);
    if (!submitRequest.getValid()) {
        // warn the user
        const std::string warningMessage = "JobClient " + this->routingName
                                           + " refuses a job whose submission exceeds the "
                                             "message limits";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return JobqDefinitions::JobqStatusType::PAYLOAD_TOO_LARGE;
    }

    // client must have room for another job
    if (this->unfinishedJobs.size() >= JobqSettings::MAXIMUM_CLIENT_QUEUED_JOB_COUNT) {
        // warn the user
        const std::string warningMessage = "JobClient " + this->routingName + " holds "
                                           + std::to_string(this->unfinishedJobs.size())
                                           + " unfinished jobs and refuses another one";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return JobqDefinitions::JobqStatusType::QUOTA_EXCEEDED;
    }

    // the job gives up at its deadline, or after the job timeout when it has none
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    std::chrono::milliseconds giveUpTime = currentTime + JobqSettings::DEFAULT_JOB_TIMEOUT_MSEC;
    if (jobHeader.deadline != std::chrono::milliseconds::zero()) {
        giveUpTime = currentTime
                     + std::max(jobHeader.deadline - this->clock.getWallTime(),
                                std::chrono::milliseconds::zero());
    } else if (this->jobClientConfiguration.jobTimeout > std::chrono::milliseconds::zero()) {
        giveUpTime = currentTime + this->jobClientConfiguration.jobTimeout;
    }

    // keep the job until it ends
    UnfinishedJob unfinishedJob;
    unfinishedJob.jobId = this->getNextJobId();
    unfinishedJob.jobHeader = jobHeader;
    unfinishedJob.payload = payload;
    unfinishedJob.giveUpTime = giveUpTime;
    this->unfinishedJobs.emplace(unfinishedJob.jobId, unfinishedJob);
    this->waitingJobs.push_back(unfinishedJob.jobId);
    jobId = unfinishedJob.jobId;

    // send it at once, a full request client lets it wait
    this->submitWaitingJobs(currentTime);

    // job is on its way
    return JobqDefinitions::JobqStatusType::DONE;
}

void JobClient::onResultMessage(const JobqMessages::ResultMessage &resultMessage,
                                const uint64_t requestId)
{
    // an answer of the broker itself carries the request id of its submission, which it settles
    const uint64_t jobId = resultMessage.getJobId();
    std::map<uint64_t, uint64_t>::iterator requestIterator = this->requestJobs.find(requestId);
    if (requestId != 0 && requestIterator != this->requestJobs.end()) {
        [[maybe_unused]] const bool cancelled = this->requestClient.cancelRequest(requestId);
        const uint64_t submittedJobId = requestIterator->second;
        this->requestJobs.erase(requestIterator);
        std::map<uint64_t, UnfinishedJob>::iterator submittedIterator = this->unfinishedJobs.find(
            submittedJobId);
        if (submittedIterator != this->unfinishedJobs.end()) {
            submittedIterator->second.requestId = 0;
        }
    }

    // result must belong to an unfinished job, one of an ended job is a duplicate
    std::map<uint64_t, UnfinishedJob>::iterator jobIterator = this->unfinishedJobs.find(jobId);
    if (jobIterator == this->unfinishedJobs.end()) {
        if (this->finishedJobIds.count(jobId) > 0) {
            ++this->duplicateCount;

            // notify the user
            const std::string debugMessage = "JobClient " + this->routingName
                                             + " dropped a second result of the job "
                                             + std::to_string(jobId);
            Utils::logDebug(debugMessage);
        }
        return;
    }
    const UnfinishedJob &unfinishedJob = jobIterator->second;

    // a worker that could not run the job ends it without a result
    if (resultMessage.getJobqStatusType() != JobqDefinitions::JobqStatusType::DONE) {
        const std::string reasonText = getBytesText(resultMessage.getPayload());
        const JobqDefinitions::JobqStatusType jobqStatusType = resultMessage.getJobqStatusType();
        this->finishJob(jobId);
        this->jobClientHandler.onFailedJob(jobId, jobqStatusType, reasonText);
        return;
    }

    // an inline result is complete
    if (resultMessage.getChunkCount() == 0) {
        this->finishJob(jobId);
        this->jobClientHandler.onReceivedResult(jobId, resultMessage);
        return;
    }

    // the trailer of an older attempt is stale, the newer attempt delivers its own
    if (resultMessage.getAttempt() < unfinishedJob.chunkAttempt) {
        // notify the user
        const std::string debugMessage = "JobClient " + this->routingName
                                         + " dropped the trailer of the old attempt "
                                         + std::to_string(resultMessage.getAttempt())
                                         + " of the job " + std::to_string(jobId);
        Utils::logDebug(debugMessage);

        // do not proceed further
        return;
    }

    // the trailer must match what the chunks of its attempt delivered
    const bool matching = resultMessage.getAttempt() == unfinishedJob.chunkAttempt
                          && unfinishedJob.nextChunkIndex == resultMessage.getChunkCount()
                          && unfinishedJob.receivedSize == resultMessage.getResultSize()
                          && unfinishedJob.receivedChecksum == resultMessage.getResultChecksum();
    this->finishJob(jobId);
    if (matching) {
        this->jobClientHandler.onReceivedResult(jobId, resultMessage);
        return;
    }

    // warn the user
    const std::string warningMessage = "JobClient " + this->routingName
                                       + " found the result of the job " + std::to_string(jobId)
                                       + " corrupt";
    Utils::logWarning(warningMessage);
    this->jobClientHandler.onFailedJob(jobId,
                                       JobqDefinitions::JobqStatusType::CORRUPT_RESULT,
                                       "the chunks do not match the count, size or CRC32");
}

void JobClient::onFailedMessage(const JobqMessages::FailedMessage &failedMessage)
{
    // failure must belong to an unfinished job, one of an ended job is a duplicate
    const uint64_t jobId = failedMessage.getJobId();
    if (this->unfinishedJobs.count(jobId) == 0) {
        if (this->finishedJobIds.count(jobId) > 0) {
            ++this->duplicateCount;

            // notify the user
            const std::string debugMessage = "JobClient " + this->routingName
                                             + " dropped a second failure of the job "
                                             + std::to_string(jobId);
            Utils::logDebug(debugMessage);
        }
        return;
    }

    // the job ends with the reason of the broker
    const JobqDefinitions::JobqStatusType jobqStatusType = failedMessage.getJobqStatusType();
    const std::string reasonText = failedMessage.getReasonText();
    this->finishJob(jobId);
    this->jobClientHandler.onFailedJob(jobId, jobqStatusType, reasonText);
}

void JobClient::sendCredit(UnfinishedJob &unfinishedJob)
{
    // the client grants the next chunks when a step of the window is used up
    while (unfinishedJob.grantedCredit + JobqSettings::CHUNK_CREDIT_STEP
           <= JobqSettings::CHUNK_CREDIT_WINDOW) {
        // credit goes to the broker as a message without a request id
        const JobqMessages::CreditMessage creditMessage(unfinishedJob.jobId,
                                                        unfinishedJob.chunkAttempt,
                                                        JobqSettings::CHUNK_CREDIT_STEP);
        const Envelope::Envelope envelope(JobqDefinitions::fromMessageType(
                                              JobqDefinitions::MessageType::CREDIT),
                                          0,
                                          this->clock.getWallTime(),
                                          creditMessage.getBytes());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        const Definitions::SocketStatusType socketStatusType = this->requestClient.getSocket()
                                                                   .send(frames, true);
        if (socketStatusType != Definitions::SocketStatusType::SENT) {
            // notify the user
            const std::string debugMessage = "JobClient " + this->routingName
                                             + " can not send the credit of the job "
                                             + std::to_string(unfinishedJob.jobId) + ": "
                                             + std::string(Definitions::fromSocketStatusType(
                                                 socketStatusType));
            Utils::logDebug(debugMessage);

            // do not proceed further
            return;
        }

        // the broker passes the credit to the worker
        unfinishedJob.grantedCredit += JobqSettings::CHUNK_CREDIT_STEP;
        this->lastSentTime = this->clock.getTime();
    }
}

void JobClient::submitWaitingJobs(const std::chrono::milliseconds currentTime)
{
    // walk through the jobs that wait, a job that is not due or finds no room stays
    std::deque<uint64_t> remainingJobs;
    bool full = this->requestClient.getPendingCount() >= Settings::MaximumPendingRequests;
    while (!this->waitingJobs.empty()) {
        const uint64_t jobId = this->waitingJobs.front();
        this->waitingJobs.pop_front();

        // job must be unfinished, and not wait for its answer
        std::map<uint64_t, UnfinishedJob>::iterator jobIterator = this->unfinishedJobs.find(jobId);
        if (jobIterator == this->unfinishedJobs.end() || jobIterator->second.requestId != 0) {
            continue;
        }

        // job must be due
        std::map<uint64_t, std::chrono::milliseconds>::const_iterator timeIterator
            = this->submissionTimes.find(jobId);
        if (full
            || (timeIterator != this->submissionTimes.cend()
                && currentTime < timeIterator->second)) {
            remainingJobs.push_back(jobId);
            continue;
        }

        // job goes out, a request client without room keeps it waiting
        if (this->sendSubmission(jobIterator->second)) {
            this->submissionTimes.erase(jobId);
            full = this->requestClient.getPendingCount() >= Settings::MaximumPendingRequests;
        } else {
            full = true;
            remainingJobs.push_back(jobId);
        }
    }
    this->waitingJobs = remainingJobs;
}

void JobClient::scheduleSubmission(const uint64_t jobId,
                                   const std::chrono::milliseconds currentTime,
                                   const bool delayed)
{
    // job must be unfinished
    std::map<uint64_t, UnfinishedJob>::iterator jobIterator = this->unfinishedJobs.find(jobId);
    if (jobIterator == this->unfinishedJobs.end()) {
        return;
    }
    UnfinishedJob &unfinishedJob = jobIterator->second;
    unfinishedJob.accepted = false;
    ++unfinishedJob.resubmitCount;
    ++this->resubmittedCount;

    // the large result of the old submission starts again
    unfinishedJob.chunkAttempt = 0;
    unfinishedJob.nextChunkIndex = 0;
    unfinishedJob.receivedSize = 0;
    unfinishedJob.receivedChecksum = 0;
    unfinishedJob.grantedCredit = 0;

    // a refused or unanswered job waits for the delay of the retry policy, the delays stay bounded
    if (delayed) {
        const uint32_t attempt = std::min(unfinishedJob.resubmitCount - 1,
                                          this->retryPolicy.getMaximumRetryCount());
        this->submissionTimes[jobId] = currentTime + this->retryPolicy.getDelay(attempt);
    }

    // job waits once
    if (std::find(this->waitingJobs.cbegin(), this->waitingJobs.cend(), jobId)
        == this->waitingJobs.cend()) {
        this->waitingJobs.push_back(jobId);
    }
}

void JobClient::resubmitJobs(const std::chrono::milliseconds currentTime)
{
    // collect the jobs first, scheduling changes the lists
    std::vector<uint64_t> jobIds;
    std::for_each(this->unfinishedJobs.cbegin(),
                  this->unfinishedJobs.cend(),
                  [this, &jobIds](const std::pair<const uint64_t, UnfinishedJob> &entry) {
                      // a pending submission is sent again by the request client itself
                      const bool waiting = std::find(this->waitingJobs.cbegin(),
                                                     this->waitingJobs.cend(),
                                                     entry.first)
                                           != this->waitingJobs.cend();
                      if (entry.second.requestId == 0 && !waiting) {
                          jobIds.push_back(entry.first);
                      }
                  });

    // submit them again with their job ids
    std::for_each(jobIds.cbegin(), jobIds.cend(), [this, currentTime](const uint64_t jobId) {
        this->scheduleSubmission(jobId, currentTime, false);
    });

    // notify the user
    const std::string debugMessage = "JobClient " + this->routingName + " submits "
                                     + std::to_string(jobIds.size())
                                     + " jobs again after a failover to "
                                     + this->requestClient.getEndpoint();
    Utils::logDebug(debugMessage);
}

void JobClient::giveUpJobs(const std::chrono::milliseconds currentTime)
{
    // collect the jobs that waited long enough
    std::vector<uint64_t> jobIds;
    std::for_each(this->unfinishedJobs.cbegin(),
                  this->unfinishedJobs.cend(),
                  [currentTime, &jobIds](const std::pair<const uint64_t, UnfinishedJob> &entry) {
                      if (currentTime >= entry.second.giveUpTime) {
                          jobIds.push_back(entry.first);
                      }
                  });

    // end them one by one, a handler may end the others
    std::for_each(jobIds.cbegin(), jobIds.cend(), [this](const uint64_t jobId) {
        // job must still be unfinished
        std::map<uint64_t, UnfinishedJob>::const_iterator jobIterator = this->unfinishedJobs.find(
            jobId);
        if (jobIterator == this->unfinishedJobs.cend()) {
            return;
        }

        // a job with a deadline expired, one without waited for its timeout
        const bool hasDeadline = jobIterator->second.jobHeader.deadline
                                 != std::chrono::milliseconds::zero();
        const JobqDefinitions::JobqStatusType jobqStatusType
            = hasDeadline ? JobqDefinitions::JobqStatusType::DEADLINE_EXPIRED
                          : JobqDefinitions::JobqStatusType::CANCELLED;
        const std::string reasonText = hasDeadline ? "the deadline passed before the result"
                                                   : "no result within the job timeout";

        // warn the user
        const std::string warningMessage = "JobClient " + this->routingName + " gives up the job "
                                           + std::to_string(jobId) + ": " + reasonText;
        Utils::logWarning(warningMessage);
        this->finishJob(jobId);
        this->jobClientHandler.onFailedJob(jobId, jobqStatusType, reasonText);
    });
}

void JobClient::sendPing(const std::chrono::milliseconds currentTime)
{
    // client must wait for a job, and no ping may be open
    if (this->unfinishedJobs.empty() || this->heartbeatRequestId != 0) {
        return;
    }

    // the broker must have been quiet for the ping period, in both directions
    const std::chrono::milliseconds lastTime = std::max(this->lastSentTime, this->lastHeardTime);
    if (currentTime - lastTime < JobqSettings::CLIENT_PING_PERIOD_MSEC) {
        return;
    }

    // its timeout makes the request client move to the next broker
    ++this->heartbeatCounter;
    const ControlMessages::HeartbeatMessage heartbeatMessage(this->routingName,
                                                             this->heartbeatCounter);
    uint64_t requestId = 0;
    const Definitions::RequestStatusType requestStatusType
        = this->requestClient.sendRequest(Definitions::fromMessageType(
                                              Definitions::MessageType::HEARTBEAT),
                                          heartbeatMessage.getBytes(),
                                          requestId);
    if (requestStatusType == Definitions::RequestStatusType::UNKNOWN) {
        this->heartbeatRequestId = requestId;
    }

    // a refused ping is tried again after the next period
    this->lastSentTime = currentTime;
}

} // namespace netcom::JobClient
