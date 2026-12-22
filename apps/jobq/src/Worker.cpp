#include "../include/Worker.h"

#include <algorithm>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <zmq.h>

#include "../../../core/include/CRC32.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../message/include/Envelope.h"
#include "../include/JobqSettings.h"

namespace netcom::Worker {

namespace {

/*
 * Get the byte of a render result at a position, derived from the CRC32 of the payload of the job.
 */
[[nodiscard]] uint8_t getRenderByte(const uint32_t seed, const uint64_t position)
{
    // mix the seed byte of the position with the position itself
    static constexpr uint64_t seedByteCount = 4;
    static constexpr uint64_t bitsPerByte = 8;
    static constexpr uint64_t positionFactor = 167;
    static constexpr uint64_t byteMask = 0xFF;
    const uint64_t seedByte = (seed >> ((position % seedByteCount) * bitsPerByte)) & byteMask;

    // expose the byte
    return static_cast<uint8_t>((seedByte ^ (position * positionFactor)) & byteMask);
}

/*
 * Fill a buffer with the bytes of a render result from the offset on.
 */
void fillRenderBytes(const uint32_t seed, const uint64_t offset, uint8_t *data, const size_t size)
{
    // write the bytes one by one into the frame that is sent
    for (size_t index = 0; index < size; ++index) {
        data[index] = getRenderByte(seed, offset + index);
    }
}

/*
 * Get the text of a number as the bytes of a result.
 */
[[nodiscard]] std::vector<uint8_t> getTextBytes(const std::string &text)
{
    // expose the bytes of the text
    return std::vector<uint8_t>(text.cbegin(), text.cend());
}

/*
 * Set a zero linger on an open socket, so that closing it drops its unsent messages at once.
 */
void setZeroLinger(const Socket::Socket &socket, const std::string &workerName)
{
    // socket must be open
    if (!socket.getOpened()) {
        return;
    }

    // the option goes through the C API on the handle of the socket
    static constexpr int zeroLinger = 0;
    if (zmq_setsockopt(socket.getHandle(), ZMQ_LINGER, &zeroLinger, sizeof(zeroLinger)) == -1) {
        // warn the user
        const std::string warningMessage = "Worker " + workerName + " can not set a zero linger ("
                                           + std::string(zmq_strerror(zmq_errno())) + ")";
        Utils::logWarning(warningMessage);
    }
}

} // namespace

std::string_view fromServiceType(const ServiceType serviceType)
{
    switch (serviceType) {
    case ServiceType::CHECKSUM: {
        return {"checksum"};
    }
    case ServiceType::BURN: {
        return {"burn"};
    }
    case ServiceType::RENDER: {
        return {"render"};
    }
    case ServiceType::ECHO: {
        return {"echo"};
    }
    case ServiceType::UNKNOWN:
    default: {
        return {"unknown"};
    }
    }
}

ServiceType toServiceType(const std::string_view serviceType)
{
    if (serviceType == std::string_view("checksum")) {
        return ServiceType::CHECKSUM;
    }
    if (serviceType == std::string_view("burn")) {
        return ServiceType::BURN;
    }
    if (serviceType == std::string_view("render")) {
        return ServiceType::RENDER;
    }
    if (serviceType == std::string_view("echo")) {
        return ServiceType::ECHO;
    }
    return ServiceType::UNKNOWN;
}

Worker::Worker(Context::Context &context,
               const Clock::Clock &clock,
               const WorkerConfiguration &workerConfiguration)
    : ReactorHandler::ReactorHandler()
    , context(context)
    , clock(clock)
    , workerConfiguration(workerConfiguration)
    , socket(context, Definitions::SocketType::DEALER, "jobq-worker")
    , retryPolicy(workerConfiguration.seed)
    , retryReport()
    , reactor(nullptr)
    , dealerIndex(0)
    , endpointIndex(0)
    , workerStateType(JobqDefinitions::WorkerStateType::UNKNOWN)
    , runningJobs()
    , draining(false)
    , drained(false)
    , crashRequested(false)
    , exhausted(false)
    , reconnectAttempt(0)
    , reconnectCount(0)
    , finishedCount(0)
    , heartbeatCounter(0)
    , brokerSeenTime(std::chrono::milliseconds::zero())
    , lastHeartbeatTime(std::chrono::milliseconds::zero())
    , reconnectTime(std::chrono::milliseconds::zero())
    , drainStartTime(std::chrono::milliseconds::zero())
    , sessionStartTime(std::chrono::milliseconds::zero())
    , readyTime(std::chrono::milliseconds::zero())
    , reconnecting(false)
    , suspect(false)
    , registered(false)
{}

Worker::~Worker()
{
    // close the device
    this->socket.close();
}

bool Worker::open(Reactor::Reactor &reactor)
{
    // worker must not be open already
    if (this->reactor != nullptr) {
        // warn the user
        const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                           + " is open already";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // name must fit a peer name of the broker
    const std::string &workerName = this->workerConfiguration.workerName;
    if (workerName.empty() || workerName.size() > JobqSettings::MAXIMUM_PEER_NAME_SIZE) {
        // warn the user
        const std::string warningMessage = "Worker name '" + workerName + "' must have 1 to "
                                           + std::to_string(JobqSettings::MAXIMUM_PEER_NAME_SIZE)
                                           + " bytes";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // service must be one that the worker serves
    if (this->workerConfiguration.serviceType == ServiceType::UNKNOWN) {
        // warn the user
        const std::string warningMessage = "Worker " + workerName + " has no known service";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // worker must have a broker to connect to
    if (this->workerConfiguration.brokerEndpoints.empty()) {
        // warn the user
        const std::string warningMessage = "Worker " + workerName
                                           + " has no broker endpoint to connect to";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // credit must be one that the broker accepts
    if (this->workerConfiguration.credit < 1
        || this->workerConfiguration.credit > JobqSettings::MAXIMUM_WORKER_CREDIT) {
        // warn the user
        const std::string warningMessage = "Worker " + workerName + " has the credit "
                                           + std::to_string(this->workerConfiguration.credit)
                                           + ", the broker accepts 1 to "
                                           + std::to_string(JobqSettings::MAXIMUM_WORKER_CREDIT);
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // burn period and result size must stay within their maximum
    if (this->workerConfiguration.burnPeriod > JobqSettings::MAXIMUM_BURN_PERIOD_MSEC
        || this->workerConfiguration.burnPeriod < std::chrono::milliseconds::zero()
        || this->workerConfiguration.resultSize > JobqSettings::MAXIMUM_RESULT_SIZE) {
        // warn the user
        const std::string warningMessage
            = "Worker " + workerName + " has a burn period or a result size above its maximum";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // notify the user
    const std::string startingMessage = "Starting the Worker " + workerName + " on "
                                        + this->workerConfiguration.brokerEndpoints.at(0);
    Utils::logDebug(startingMessage);

    // connect to the first endpoint
    this->endpointIndex = 0;
    if (!this->connectSocket()) {
        return false;
    }

    // watch the socket and register for the service
    this->reactor = &reactor;
    this->dealerIndex = reactor.addSocket(this->socket);
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    this->brokerSeenTime = currentTime;
    this->lastHeartbeatTime = currentTime;
    this->sessionStartTime = currentTime;
    this->workerStateType = JobqDefinitions::WorkerStateType::CONNECTING;
    if (!this->sendReady()) {
        return false;
    }

    // notify the user
    const std::string startedMessage = "Started the Worker " + workerName + " on "
                                       + this->workerConfiguration.brokerEndpoints.at(0);
    Utils::logDebug(startedMessage);

    // worker opened successfully
    this->updateWorkerStateType();
    return true;
}

void Worker::close()
{
    // notify the user
    const std::string closingMessage = "Closing the Worker " + this->workerConfiguration.workerName;
    Utils::logDebug(closingMessage);

    // a crashed worker leaves without waiting for its unsent messages
    if (this->crashRequested) {
        setZeroLinger(this->socket, this->workerConfiguration.workerName);
    }

    // close the socket and forget the jobs
    this->socket.close();
    this->runningJobs.clear();

    // notify the user
    const std::string closedMessage = "Closed the Worker " + this->workerConfiguration.workerName;
    Utils::logDebug(closedMessage);
}

void Worker::startDrain()
{
    // drain must not start twice
    if (this->draining) {
        return;
    }

    // take no new jobs from now on
    this->draining = true;
    this->drainStartTime = this->clock.getTime();

    // notify the user
    const std::string debugMessage = "Worker " + this->workerConfiguration.workerName
                                     + " drains with " + std::to_string(this->runningJobs.size())
                                     + " running jobs";
    Utils::logDebug(debugMessage);

    // nothing to wait for when no job runs
    this->finishDrain(this->drainStartTime);
}

void Worker::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // message must come from the socket of the worker, and a crashed or drained worker is deaf
    if (socketIndex != this->dealerIndex || this->crashRequested || this->exhausted
        || this->drained) {
        return;
    }

    // message must be one envelope frame
    if (frames.size() != 1) {
        // warn the user
        const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                           + " dropped a message of "
                                           + std::to_string(frames.size())
                                           + " frames, the broker sends one";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // envelope must decode
    Envelope::Envelope envelope;
    const Definitions::MessageStatusType messageStatusType
        = Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(0).data()),
                                 frames.at(0).size(),
                                 envelope);
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        // warn the user
        const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                           + " dropped a message: "
                                           + std::string(Definitions::getMessageStatusTypeText(
                                               messageStatusType));
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // the broker is alive
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    this->brokerSeenTime = currentTime;
    this->suspect = false;

    // the heartbeat of the broker is the generic one, it goes only to registered workers
    const uint16_t messageType = envelope.getMessageType();
    if (messageType == Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT)) {
        this->confirmRegistration();
        this->updateWorkerStateType();
        return;
    }

    // act on the jobq message
    switch (JobqDefinitions::toMessageType(messageType)) {
    case JobqDefinitions::MessageType::JOB: {
        const JobqMessages::JobMessage jobMessage(envelope.getBody().data(),
                                                  envelope.getBody().size());
        if (!jobMessage.getValid()) {
            // warn the user
            const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                               + " dropped a JOB: "
                                               + std::string(Definitions::getMessageStatusTypeText(
                                                   jobMessage.getMessageStatusType()));
            Utils::logWarning(warningMessage);
            break;
        }
        this->confirmRegistration();
        this->onJobMessage(jobMessage, currentTime);
        break;
    }
    case JobqDefinitions::MessageType::CREDIT: {
        const JobqMessages::CreditMessage creditMessage(envelope.getBody().data(),
                                                        envelope.getBody().size());
        if (!creditMessage.getValid()) {
            // warn the user
            const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                               + " dropped a CREDIT: "
                                               + std::string(Definitions::getMessageStatusTypeText(
                                                   creditMessage.getMessageStatusType()));
            Utils::logWarning(warningMessage);
            break;
        }
        this->confirmRegistration();
        this->onCreditMessage(creditMessage);
        break;
    }
    case JobqDefinitions::MessageType::DISCONNECT: {
        const JobqMessages::DisconnectMessage disconnectMessage(envelope.getBody().data(),
                                                                envelope.getBody().size());
        if (!disconnectMessage.getValid()) {
            // warn the user
            const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                               + " dropped a DISCONNECT: "
                                               + std::string(Definitions::getMessageStatusTypeText(
                                                   disconnectMessage.getMessageStatusType()));
            Utils::logWarning(warningMessage);
            break;
        }
        this->onDisconnectMessage(disconnectMessage, currentTime);
        break;
    }
    default: {
        // warn the user
        const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                           + " ignored the message type "
                                           + std::to_string(messageType);
        Utils::logWarning(warningMessage);
        break;
    }
    }

    // the state follows the message
    this->updateWorkerStateType();
}

void Worker::maintain(const std::chrono::milliseconds currentTime)
{
    // worker must be open and running, and the context must not be shut down
    if (this->reactor == nullptr || this->crashRequested || this->exhausted
        || this->context.getShutDown()) {
        return;
    }

    // reconnect waits for its delay
    if (this->reconnecting) {
        if (currentTime >= this->reconnectTime && !this->reconnect(currentTime)) {
            this->scheduleReconnect(currentTime);
        }
        this->updateWorkerStateType();
        return;
    }

    // a drained worker has said goodbye
    if (this->drained) {
        return;
    }

    // silent broker is lost, the next one may live
    const std::chrono::milliseconds silence = currentTime - this->brokerSeenTime;
    if (silence > JobqSettings::BROKER_SILENCE_TIMEOUT_MSEC) {
        // warn the user
        const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                           + " heard nothing from the broker for "
                                           + std::to_string(silence.count()) + " ms";
        Utils::logWarning(warningMessage);
        this->scheduleReconnect(currentTime);
        this->updateWorkerStateType();
        return;
    }
    this->suspect = silence > JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC;

    // keep the broker informed
    this->sendHeartbeat(currentTime);

    // finish what is done and send what waits
    this->finishJobs(currentTime);

    // a draining worker leaves when it is idle
    this->finishDrain(currentTime);
    this->updateWorkerStateType();
}

JobqDefinitions::WorkerStateType Worker::getWorkerStateType() const
{
    // expose the state of the worker
    return this->workerStateType;
}

bool Worker::getDrained() const
{
    // expose whether the drain finished
    return this->drained;
}

bool Worker::getCrashRequested() const
{
    // expose whether the crash payload arrived
    return this->crashRequested;
}

bool Worker::getExhausted() const
{
    // expose whether the reconnects are exhausted
    return this->exhausted;
}

RetryReport::RetryReport Worker::getRetryReport() const
{
    // expose the report of the reconnect attempts
    return this->retryReport;
}

uint64_t Worker::getFinishedCount() const
{
    // expose the number of finished jobs
    return this->finishedCount;
}

size_t Worker::getRunningCount() const
{
    // expose the number of running jobs
    return this->runningJobs.size();
}

uint64_t Worker::getReconnectCount() const
{
    // expose the number of reconnects
    return this->reconnectCount;
}

std::string Worker::getEndpoint() const
{
    // worker without an open socket is connected to nothing
    if (this->workerConfiguration.brokerEndpoints.empty() || !this->socket.getOpened()) {
        return std::string();
    }

    // expose the endpoint of the current index
    return this->workerConfiguration.brokerEndpoints.at(this->endpointIndex);
}

void Worker::onJobMessage(const JobqMessages::JobMessage &jobMessage,
                          const std::chrono::milliseconds currentTime)
{
    // draining worker takes no new job
    if (this->draining) {
        // notify the user
        const std::string debugMessage = "Worker " + this->workerConfiguration.workerName
                                         + " drains and ignores the job "
                                         + std::to_string(jobMessage.getJobId());
        Utils::logDebug(debugMessage);

        // do not proceed further
        return;
    }

    // crash payload makes the worker die without an answer
    const std::vector<uint8_t> crashBytes = getTextBytes(this->workerConfiguration.crashPayload);
    if (!crashBytes.empty() && jobMessage.getPayload() == crashBytes) {
        // warn the user
        const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                           + " got its crash payload in the job "
                                           + std::to_string(jobMessage.getJobId());
        Utils::logWarning(warningMessage);

        // do not proceed further
        this->crashRequested = true;
        return;
    }

    // job must fit the credit of the worker
    if (this->runningJobs.size() >= this->workerConfiguration.credit
        || this->runningJobs.count(jobMessage.getJobId()) > 0) {
        // warn the user
        const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                           + " dropped the job "
                                           + std::to_string(jobMessage.getJobId())
                                           + ", it has no credit or runs it already";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // keep the job until it is answered
    RunningJob runningJob;
    runningJob.jobId = jobMessage.getJobId();
    runningJob.attempt = jobMessage.getJobHeader().attempt;
    runningJob.payload = jobMessage.getPayload();
    runningJob.finishTime = currentTime;
    runningJob.chunkCredit = JobqSettings::CHUNK_CREDIT_WINDOW;

    // a job of another service can not run here and a retry would fail again
    const std::string service = std::string(fromServiceType(this->workerConfiguration.serviceType));
    if (jobMessage.getJobHeader().service != service) {
        // warn the user
        const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                           + " serves " + service + " and refuses the job "
                                           + std::to_string(runningJob.jobId) + " of "
                                           + jobMessage.getJobHeader().service;
        Utils::logWarning(warningMessage);
        if (this->sendResult(runningJob,
                             JobqDefinitions::JobqStatusType::WORKER_FAILED,
                             getTextBytes("wrong service"))) {
            ++this->finishedCount;
        }
        return;
    }

    // start the job of the service
    switch (this->workerConfiguration.serviceType) {
    case ServiceType::BURN: {
        runningJob.finishTime = currentTime + this->workerConfiguration.burnPeriod;
        break;
    }
    case ServiceType::RENDER: {
        const uint64_t resultSize = this->workerConfiguration.resultSize;
        runningJob.chunkCount = (resultSize + JobqSettings::ResultChunkSize - 1)
                                / JobqSettings::ResultChunkSize;
        runningJob.finishTime = currentTime + JobqSettings::DEFAULT_JOB_TIMEOUT_MSEC;
        break;
    }
    case ServiceType::CHECKSUM:
    case ServiceType::ECHO:
    case ServiceType::UNKNOWN:
    default: {
        break;
    }
    }
    this->runningJobs.emplace(runningJob.jobId, runningJob);

    // checksum and echo jobs are done at once, render jobs send their first chunks
    this->finishJobs(currentTime);
}

bool Worker::sendResult(const RunningJob &runningJob,
                        const JobqDefinitions::JobqStatusType jobqStatusType,
                        const std::vector<uint8_t> &payload)
{
    // build the inline result of the dispatch id
    const JobqMessages::ResultMessage resultMessage(runningJob.jobId,
                                                    runningJob.attempt,
                                                    jobqStatusType,
                                                    payload,
                                                    0,
                                                    payload.size(),
                                                    CRC32::getCRC32(payload.data(), payload.size()));

    // expose whether the result is on its way
    return this->sendEnvelope(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT),
                              resultMessage.getBytes(),
                              nullptr);
}

void Worker::sendChunks(RunningJob &runningJob)
{
    // send the chunks that the credit allows, each one built in its own frame
    const uint64_t resultSize = this->workerConfiguration.resultSize;
    const uint32_t seed = CRC32::getCRC32(runningJob.payload.data(), runningJob.payload.size());
    while (runningJob.nextChunkIndex < runningJob.chunkCount && runningJob.chunkCredit > 0) {
        // the last chunk may be shorter
        const uint64_t offset = runningJob.nextChunkIndex * JobqSettings::ResultChunkSize;
        const size_t chunkSize = static_cast<size_t>(
            std::min<uint64_t>(JobqSettings::ResultChunkSize, resultSize - offset));
        zmq::message_t dataFrame(chunkSize);
        uint8_t *chunkData = static_cast<uint8_t *>(dataFrame.data());
        fillRenderBytes(seed, offset, chunkData, chunkSize);
        const uint32_t nextChecksum = CRC32::getCRC32(runningJob.resultChecksum,
                                                      chunkData,
                                                      chunkSize);

        // chunk goes out as its header and its data frame, the frame is handed over without a copy
        const JobqMessages::ChunkMessage chunkMessage(runningJob.jobId,
                                                      runningJob.attempt,
                                                      runningJob.nextChunkIndex,
                                                      runningJob.chunkCount);
        if (!this->sendEnvelope(JobqDefinitions::fromMessageType(
                                    JobqDefinitions::MessageType::CHUNK),
                                chunkMessage.getBytes(),
                                &dataFrame)) {
            return;
        }

        // the chunk used one credit
        runningJob.resultChecksum = nextChecksum;
        ++runningJob.nextChunkIndex;
        --runningJob.chunkCredit;
        runningJob.finishTime = this->clock.getTime() + JobqSettings::DEFAULT_JOB_TIMEOUT_MSEC;
    }

    // the trailer follows the last chunk and carries what the client checks
    if (runningJob.nextChunkIndex < runningJob.chunkCount) {
        return;
    }
    const JobqMessages::ResultMessage resultMessage(runningJob.jobId,
                                                    runningJob.attempt,
                                                    JobqDefinitions::JobqStatusType::DONE,
                                                    std::vector<uint8_t>(),
                                                    runningJob.chunkCount,
                                                    resultSize,
                                                    runningJob.resultChecksum);
    if (!this->sendEnvelope(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::RESULT),
                            resultMessage.getBytes(),
                            nullptr)) {
        return;
    }

    // the job is done and gives its credit back
    const uint64_t jobId = runningJob.jobId;
    ++this->finishedCount;
    this->runningJobs.erase(jobId);
}

bool Worker::reconnect(const std::chrono::milliseconds currentTime)
{
    // next endpoint of the list, the last one is followed by the first
    this->reconnecting = false;
    ++this->reconnectAttempt;
    this->endpointIndex = (this->endpointIndex + 1)
                          % this->workerConfiguration.brokerEndpoints.size();
    const std::string endpoint = this->workerConfiguration.brokerEndpoints.at(this->endpointIndex);

    // notify the user
    const std::string debugMessage = "Worker " + this->workerConfiguration.workerName
                                     + " reconnects to " + endpoint + " as attempt "
                                     + std::to_string(this->reconnectAttempt + 1);
    Utils::logDebug(debugMessage);

    // keep track of the attempt
    ++this->retryReport.attemptCount;
    this->retryReport.lastAttemptTime = currentTime;
    this->retryReport.endpoints.push_back(endpoint);

    // the old socket went without a wait for its unsent messages, the new one keeps the configured linger for its goodbye
    if (!this->connectSocket()) {
        return false;
    }

    // register again, the new broker does not know the worker
    ++this->reconnectCount;
    this->brokerSeenTime = currentTime;
    this->lastHeartbeatTime = currentTime;
    this->sessionStartTime = currentTime;
    this->suspect = false;
    this->workerStateType = JobqDefinitions::WorkerStateType::CONNECTING;
    return this->sendReady();
}

bool Worker::sendEnvelope(const uint16_t messageType,
                          const std::vector<uint8_t> &body,
                          zmq::message_t *dataFrame)
{
    // socket must be open
    if (!this->socket.getOpened()) {
        return false;
    }

    // envelope must be valid
    const Envelope::Envelope envelope(messageType, 0, this->clock.getWallTime(), body);
    if (!envelope.getValid()) {
        // warn the user
        const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                           + " can not build a message of the type "
                                           + std::to_string(messageType) + ": "
                                           + std::string(Definitions::getMessageStatusTypeText(
                                               envelope.getMessageStatusType()));
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // build the frames in place, the data frame changes its owner without a copy
    std::vector<zmq::message_t> frames;
    frames.reserve(2);
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    if (dataFrame != nullptr) {
        frames.emplace_back();
        frames.at(1).move(*dataFrame);
    }

    // the broker may be slow, a full queue is tried again later
    const Definitions::SocketStatusType socketStatusType = this->socket.send(frames, true);
    if (socketStatusType != Definitions::SocketStatusType::SENT) {
        // notify the user
        const std::string debugMessage = "Worker " + this->workerConfiguration.workerName
                                         + " can not send the message type "
                                         + std::to_string(messageType) + ": "
                                         + std::string(
                                             Definitions::fromSocketStatusType(socketStatusType));
        Utils::logDebug(debugMessage);

        // do not proceed further
        return false;
    }

    // message sent successfully
    return true;
}

void Worker::onCreditMessage(const JobqMessages::CreditMessage &creditMessage)
{
    // credit must belong to a running job of the same attempt, an older attempt is dropped
    std::map<uint64_t, RunningJob>::iterator jobIterator = this->runningJobs.find(
        creditMessage.getJobId());
    if (jobIterator == this->runningJobs.end()
        || jobIterator->second.attempt != creditMessage.getAttempt()) {
        // notify the user
        const std::string debugMessage = "Worker " + this->workerConfiguration.workerName
                                         + " dropped the credit of the job "
                                         + std::to_string(creditMessage.getJobId());
        Utils::logDebug(debugMessage);

        // do not proceed further
        return;
    }

    // add the credit without overflow and send the chunks that it allows
    RunningJob &runningJob = jobIterator->second;
    const uint64_t totalCredit = static_cast<uint64_t>(runningJob.chunkCredit)
                                 + creditMessage.getCredit();
    runningJob.chunkCredit = static_cast<uint32_t>(
        std::min<uint64_t>(totalCredit, std::numeric_limits<uint32_t>::max()));
    runningJob.finishTime = this->clock.getTime() + JobqSettings::DEFAULT_JOB_TIMEOUT_MSEC;
    this->sendChunks(runningJob);
}

void Worker::onDisconnectMessage(const JobqMessages::DisconnectMessage &disconnectMessage,
                                 const std::chrono::milliseconds currentTime)
{
    // warn the user
    const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                       + " got DISCONNECT "
                                       + std::string(JobqDefinitions::getJobqStatusTypeText(
                                           disconnectMessage.getJobqStatusType()))
                                       + " from the broker: " + disconnectMessage.getReasonText();
    Utils::logWarning(warningMessage);

    // act on the reason
    switch (disconnectMessage.getJobqStatusType()) {
    case JobqDefinitions::JobqStatusType::UNKNOWN_WORKER: {
        // messages sent before the new READY are refused too, and a second READY would requeue the jobs of the first, so a READY waits one heartbeat period for its confirmation
        if (!this->registered
            && currentTime - this->readyTime < JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC) {
            // notify the user
            const std::string debugMessage = "Worker " + this->workerConfiguration.workerName
                                             + " waits for the broker to take its READY";
            Utils::logDebug(debugMessage);
            break;
        }

        // the broker forgot the worker, so its jobs are requeued and the worker registers again
        this->runningJobs.clear();
        if (!this->sendReady()) {
            this->scheduleReconnect(currentTime);
        }
        break;
    }
    case JobqDefinitions::JobqStatusType::NOT_AUTHORISED:
    case JobqDefinitions::JobqStatusType::UNSUPPORTED_VERSION:
    case JobqDefinitions::JobqStatusType::TOO_MANY_SERVICES:
    case JobqDefinitions::JobqStatusType::INVALID_HEADER: {
        // the broker will refuse the worker again, so it never retries
        this->stopWorker(currentTime, Definitions::RequestStatusType::REJECTED);
        break;
    }
    case JobqDefinitions::JobqStatusType::NOT_ACTIVE:
    case JobqDefinitions::JobqStatusType::DRAINING:
    default: {
        // the broker is passive or leaves, so the next one may serve
        this->scheduleReconnect(currentTime);
        break;
    }
    }
}

bool Worker::sendReady()
{
    // register for the service with the credit of the worker
    const JobqMessages::ReadyMessage readyMessage(this->workerConfiguration.protocolVersion,
                                                  this->workerConfiguration.workerName,
                                                  fromServiceType(
                                                      this->workerConfiguration.serviceType),
                                                  this->workerConfiguration.credit);

    // READY must leave
    if (!this->sendEnvelope(JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::READY),
                            readyMessage.getBytes(),
                            nullptr)) {
        return false;
    }

    // the broker has to confirm the registration again
    this->readyTime = this->clock.getTime();
    this->registered = false;

    // READY sent successfully
    return true;
}

bool Worker::sendDisconnect(const JobqDefinitions::JobqStatusType jobqStatusType,
                            const std::string_view reasonText)
{
    // say goodbye with the reason
    const JobqMessages::DisconnectMessage disconnectMessage(jobqStatusType, reasonText);

    // expose whether DISCONNECT is on its way
    return this->sendEnvelope(JobqDefinitions::fromMessageType(
                                  JobqDefinitions::MessageType::DISCONNECT),
                              disconnectMessage.getBytes(),
                              nullptr);
}

void Worker::sendHeartbeat(const std::chrono::milliseconds currentTime)
{
    // period must have passed
    if (currentTime - this->lastHeartbeatTime < JobqSettings::WORKER_HEARTBEAT_PERIOD_MSEC) {
        return;
    }

    // tell the broker that the worker lives
    const ControlMessages::HeartbeatMessage heartbeatMessage(this->workerConfiguration.workerName,
                                                             this->heartbeatCounter + 1);
    if (this->sendEnvelope(Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                           heartbeatMessage.getBytes(),
                           nullptr)) {
        ++this->heartbeatCounter;
    }

    // a heartbeat that did not leave is tried again after the next period
    this->lastHeartbeatTime = currentTime;
}

void Worker::finishJobs(const std::chrono::milliseconds currentTime)
{
    // collect the jobs first, answering a job changes the map
    std::vector<uint64_t> jobIds;
    jobIds.reserve(this->runningJobs.size());
    std::for_each(this->runningJobs.cbegin(),
                  this->runningJobs.cend(),
                  [&jobIds](const std::pair<const uint64_t, RunningJob> &entry) {
                      jobIds.push_back(entry.first);
                  });

    // answer the jobs one by one
    std::for_each(jobIds.cbegin(), jobIds.cend(), [this, currentTime](const uint64_t jobId) {
        // job must still run
        std::map<uint64_t, RunningJob>::iterator jobIterator = this->runningJobs.find(jobId);
        if (jobIterator == this->runningJobs.end()) {
            return;
        }
        RunningJob &runningJob = jobIterator->second;

        // render job sends its chunks, and gives up when the client grants no credit for too long
        if (this->workerConfiguration.serviceType == ServiceType::RENDER) {
            if (runningJob.chunkCount == 0) {
                if (this->sendResult(runningJob,
                                     JobqDefinitions::JobqStatusType::DONE,
                                     std::vector<uint8_t>())) {
                    ++this->finishedCount;
                    this->runningJobs.erase(jobId);
                }
                return;
            }
            if (currentTime >= runningJob.finishTime
                && runningJob.nextChunkIndex < runningJob.chunkCount
                && runningJob.chunkCredit == 0) {
                // warn the user
                const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                                   + " gives up the job " + std::to_string(jobId)
                                                   + ", the client granted no credit";
                Utils::logWarning(warningMessage);
                if (this->sendResult(runningJob,
                                     JobqDefinitions::JobqStatusType::WORKER_FAILED,
                                     getTextBytes("no credit"))) {
                    ++this->finishedCount;
                    this->runningJobs.erase(jobId);
                }
                return;
            }
            this->sendChunks(runningJob);
            return;
        }

        // other jobs wait for their finish time
        if (currentTime < runningJob.finishTime) {
            return;
        }

        // the checksum is the CRC32 as decimal text, a burn answers the size of its payload
        std::vector<uint8_t> resultPayload;
        if (this->workerConfiguration.serviceType == ServiceType::CHECKSUM) {
            resultPayload = getTextBytes(std::to_string(
                CRC32::getCRC32(runningJob.payload.data(), runningJob.payload.size())));
        } else if (this->workerConfiguration.serviceType == ServiceType::BURN) {
            resultPayload = getTextBytes(std::to_string(runningJob.payload.size()));
        } else {
            resultPayload = runningJob.payload;
        }

        // a result that did not leave is tried again at the next maintain
        if (this->sendResult(runningJob, JobqDefinitions::JobqStatusType::DONE, resultPayload)) {
            ++this->finishedCount;
            this->runningJobs.erase(jobId);
        }
    });
}

void Worker::finishDrain(const std::chrono::milliseconds currentTime)
{
    // worker must drain and not have said goodbye yet
    if (!this->draining || this->drained || this->reconnecting) {
        return;
    }

    // the running jobs get the drain timeout to finish
    const bool timedOut = currentTime - this->drainStartTime >= JobqSettings::DRAIN_TIMEOUT_MSEC;
    if (!this->runningJobs.empty() && !timedOut) {
        return;
    }
    if (!this->runningJobs.empty()) {
        // warn the user
        const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                           + " drops " + std::to_string(this->runningJobs.size())
                                           + " jobs at the end of its drain timeout";
        Utils::logWarning(warningMessage);
        this->runningJobs.clear();
    }

    // say goodbye, the broker requeues what is left
    if (this->sendDisconnect(JobqDefinitions::JobqStatusType::DRAINING, "worker drains")) {
        this->drained = true;
    }
}

void Worker::scheduleReconnect(const std::chrono::milliseconds currentTime)
{
    // the first failure of a cycle starts the report with the attempt that failed
    const uint32_t failedAttempt = this->reconnectAttempt;
    if (failedAttempt == 0) {
        this->retryReport = RetryReport::RetryReport();
        this->retryReport.attemptCount = 1;
        this->retryReport.firstAttemptTime = this->sessionStartTime;
        this->retryReport.lastAttemptTime = this->sessionStartTime;
        this->retryReport.endpoints.push_back(
            this->workerConfiguration.brokerEndpoints.at(this->endpointIndex));
    }

    // no retry left ends the worker with its report
    if (this->retryPolicy.getExhausted(failedAttempt)) {
        this->stopWorker(currentTime, Definitions::RequestStatusType::EXHAUSTED);
        return;
    }

    // jobs of the lost broker are requeued by it, a new broker does not know their dispatch ids
    this->runningJobs.clear();

    // the old socket goes without a wait for its unsent messages
    setZeroLinger(this->socket, this->workerConfiguration.workerName);
    this->socket.close();

    // wait for the delay of the retry policy
    this->reconnecting = true;
    this->reconnectTime = currentTime + this->retryPolicy.getDelay(failedAttempt);
    this->workerStateType = JobqDefinitions::WorkerStateType::CONNECTING;
}

void Worker::stopWorker(const std::chrono::milliseconds currentTime,
                        const Definitions::RequestStatusType requestStatusType)
{
    // the report of a refusal has the attempt that the broker refused
    if (this->retryReport.attemptCount == 0) {
        this->retryReport.attemptCount = 1;
        this->retryReport.firstAttemptTime = this->sessionStartTime;
        this->retryReport.lastAttemptTime = this->sessionStartTime;
        this->retryReport.endpoints.push_back(
            this->workerConfiguration.brokerEndpoints.at(this->endpointIndex));
    }

    // finish the report
    this->retryReport.waitedTime = currentTime - this->retryReport.firstAttemptTime;
    this->retryReport.lastRequestStatusType = requestStatusType;

    // warn the user
    const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                       + " stops and reports "
                                       + RetryReport::getRetryReportText(this->retryReport);
    Utils::logWarning(warningMessage);

    // the worker never retries, and nothing that waits in the socket would be taken
    this->exhausted = true;
    this->reconnecting = false;
    this->runningJobs.clear();
    setZeroLinger(this->socket, this->workerConfiguration.workerName);
    this->socket.close();
    this->workerStateType = JobqDefinitions::WorkerStateType::EXPIRED;
}

bool Worker::connectSocket()
{
    // libzmq gives the routing id, the READY names the worker, open closes the old socket first
    const Definitions::SocketStatusType openStatusType = this->socket.open(
        this->workerConfiguration.socketOptions);
    if (openStatusType != Definitions::SocketStatusType::OPENED) {
        // warn the user
        const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                           + " can not open its socket: "
                                           + std::string(
                                               Definitions::fromSocketStatusType(openStatusType));
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // endpoint must be one that libzmq takes
    const std::string endpoint = this->workerConfiguration.brokerEndpoints.at(this->endpointIndex);
    const Definitions::SocketStatusType connectStatusType = this->socket.connect(endpoint);
    if (connectStatusType != Definitions::SocketStatusType::CONNECTED) {
        // warn the user
        const std::string warningMessage = "Worker " + this->workerConfiguration.workerName
                                           + " can not connect to " + endpoint + ": "
                                           + std::string(Definitions::fromSocketStatusType(
                                               connectStatusType));
        Utils::logWarning(warningMessage);
        this->socket.close();

        // do not proceed further
        return false;
    }

    // socket connected successfully
    return true;
}

void Worker::updateWorkerStateType()
{
    // worker that stopped is expired
    if (this->exhausted) {
        this->workerStateType = JobqDefinitions::WorkerStateType::EXPIRED;
        return;
    }

    // worker without a connection or a registration is connecting
    if (this->reconnecting || !this->socket.getOpened()) {
        this->workerStateType = JobqDefinitions::WorkerStateType::CONNECTING;
        return;
    }

    // silent broker makes the worker suspicious
    if (this->suspect) {
        this->workerStateType = JobqDefinitions::WorkerStateType::SUSPECT;
        return;
    }

    // worker with all its credit in use is busy
    if (this->runningJobs.size() >= this->workerConfiguration.credit) {
        this->workerStateType = JobqDefinitions::WorkerStateType::BUSY;
        return;
    }

    // worker has credit left
    this->workerStateType = JobqDefinitions::WorkerStateType::READY;
}

void Worker::confirmRegistration()
{
    // the broker knows the worker, so the reconnect cycle ended
    this->registered = true;
    this->reconnectAttempt = 0;
}

} // namespace netcom::Worker
