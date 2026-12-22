#include "../include/RolloutServer.h"

#include <algorithm>
#include <iterator>

#include "../../../core/include/Utils.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../message/include/Envelope.h"
#include "../../../security/include/Crypto.h"

namespace netcom::RolloutServer {

namespace {

/*
 * Get whether a rollout state ends the download of a device.
 */
[[nodiscard]] bool getStateFinal(const FleetDefinitions::RolloutStateType rolloutStateType)
{
    // only activation and failure end a download
    return rolloutStateType == FleetDefinitions::RolloutStateType::ACTIVATED
           || rolloutStateType == FleetDefinitions::RolloutStateType::FAILED;
}

/*
 * Get the bytes of a frame.
 */
[[nodiscard]] std::vector<uint8_t> getFrameBytes(const zmq::message_t &frame)
{
    // copy the bytes
    const uint8_t *data = frame.data<uint8_t>();
    return std::vector<uint8_t>(data, data + frame.size());
}

} // namespace

RolloutServer::RolloutServer(Context::Context &context,
                             const Clock::Clock &clock,
                             const std::string_view name,
                             const RolloutConfiguration &rolloutConfiguration,
                             const std::vector<uint8_t> &image)
    : GenericWorker::GenericWorker(context, clock, name)
    , ServerHandler::ServerHandler()
    , rolloutConfiguration(rolloutConfiguration)
    , image(image)
    , rolloutPlan(rolloutConfiguration.haltPercent)
    , manifest(nullptr)
    , routerSocket(context, Definitions::SocketType::ROUTER, std::string(name) + ".rollout")
    , announceSocket(context, Definitions::SocketType::PUB, std::string(name) + ".announce")
    , routerIndex(0)
    , openWaveIndex(0)
    , waveOpen(false)
    , waveStartTime(std::chrono::milliseconds::zero())
    , nextAnnounceTime(std::chrono::milliseconds::zero())
    , deviceStates()
    , transferSlots()
    , servedChunkCounts()
    , resumedDevices()
    , announceSequences()
    , reportMutex()
    , waveReports()
    , rolloutStatistics()
    , complete(false)
    , halted(false)
    , boundRolloutEndpoint()
{}

RolloutServer::~RolloutServer()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

std::vector<WaveReport> RolloutServer::getWaveReports() const
{
    // expose a copy of the reports
    const std::lock_guard<std::mutex> locker(this->reportMutex);
    return this->waveReports;
}

RolloutStatistics RolloutServer::getRolloutStatistics() const
{
    // expose a copy of the counters
    const std::lock_guard<std::mutex> locker(this->reportMutex);
    return this->rolloutStatistics;
}

bool RolloutServer::getComplete() const
{
    // expose whether every wave ended
    const std::lock_guard<std::mutex> locker(this->reportMutex);
    return this->complete;
}

bool RolloutServer::getHalted() const
{
    // expose whether a wave halted the rollout
    const std::lock_guard<std::mutex> locker(this->reportMutex);
    return this->halted;
}

std::string RolloutServer::getRolloutEndpoint() const
{
    // expose the bound endpoint
    const std::lock_guard<std::mutex> locker(this->reportMutex);
    return this->boundRolloutEndpoint;
}

Definitions::MessageStatusType RolloutServer::onReceivedRequest(
    const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response)
{
    // a status or a chunk request, nothing else
    const FleetDefinitions::FleetMessageType fleetMessageType = FleetDefinitions::toFleetMessageType(
        peerRequest.envelope.getMessageType());
    if (fleetMessageType == FleetDefinitions::FleetMessageType::ROLLOUT_STATUS) {
        return this->handleRolloutStatus(peerRequest, response);
    }
    if (fleetMessageType == FleetDefinitions::FleetMessageType::CHUNK_REQUEST) {
        return this->handleChunkRequest(peerRequest, response);
    }
    return Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE;
}

bool RolloutServer::openSockets(Reactor::Reactor &reactor)
{
    // forget the devices, the slots and the reports of an earlier run
    this->waveOpen = false;
    this->deviceStates.clear();
    this->transferSlots.clear();
    this->servedChunkCounts.clear();
    this->resumedDevices.clear();
    this->announceSequences.clear();
    {
        const std::lock_guard<std::mutex> locker(this->reportMutex);
        this->waveReports.clear();
        this->rolloutStatistics = RolloutStatistics();
        this->complete = false;
        this->halted = false;
    }

    // plan must parse
    std::string errorText;
    if (!this->rolloutPlan.parse(this->rolloutConfiguration.planText, errorText)) {
        // warn the user
        const std::string warningMessage = "RolloutServer " + this->getName()
                                           + " refused the plan: " + errorText;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // image must fit a manifest, its hash covers the whole image
    std::vector<uint8_t> hash;
    if (!Crypto::getHash(this->image.data(), this->image.size(), hash)) {
        return false;
    }
    this->manifest.reset(
        new FleetMessages::Manifest(this->rolloutConfiguration.rolloutId,
                                    this->rolloutConfiguration.version,
                                    this->image.size(),
                                    static_cast<uint32_t>(FleetSettings::CHUNK_SIZE),
                                    hash));
    if (this->image.empty() || !this->manifest->getValid()) {
        // warn the user
        const std::string warningMessage = "RolloutServer " + this->getName()
                                           + " can not build the manifest of an image of "
                                           + std::to_string(this->image.size()) + " bytes";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // ROUTER must open and bind, a response to a device that left fails loudly
    SocketOptions::SocketOptions routerSocketOptions = this->rolloutConfiguration
                                                           .rolloutSocketOptions;
    routerSocketOptions.routerMandatory = true;
    if (this->routerSocket.open(routerSocketOptions) != Definitions::SocketStatusType::OPENED
        || this->routerSocket.bind(this->rolloutConfiguration.rolloutEndpoint)
               != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // NOTE: the PUB connects to the ingest XSUB of the proxy like a device, a CURVE server key pair is its client key
    if (!this->rolloutConfiguration.announceEndpoint.empty()) {
        SocketOptions::SocketOptions announceSocketOptions;
        const SocketOptions::SocketOptions &rolloutSocketOptions = this->rolloutConfiguration
                                                                       .rolloutSocketOptions;
        if (rolloutSocketOptions.mechanismType == Definitions::MechanismType::CURVE) {
            announceSocketOptions.mechanismType = Definitions::MechanismType::CURVE;
            announceSocketOptions.curvePublicKey = rolloutSocketOptions.curvePublicKey;
            announceSocketOptions.curveSecretKey = rolloutSocketOptions.curveSecretKey;
            announceSocketOptions.curveServerKey = rolloutSocketOptions.curveServerKey.empty()
                                                       ? rolloutSocketOptions.curvePublicKey
                                                       : rolloutSocketOptions.curveServerKey;
        }
        if (this->announceSocket.open(announceSocketOptions) != Definitions::SocketStatusType::OPENED
            || this->announceSocket.connect(this->rolloutConfiguration.announceEndpoint)
                   != Definitions::SocketStatusType::CONNECTED) {
            return false;
        }
    }

    // keep the endpoint with the port of the system
    {
        const std::lock_guard<std::mutex> locker(this->reportMutex);
        this->boundRolloutEndpoint = this->routerSocket.getLastEndpoint();
    }

    // watch the ROUTER, the PUB only sends
    this->routerIndex = reactor.addSocket(this->routerSocket);

    // the first wave opens at once
    this->openWave(0, this->getClock().getTime());

    // sockets opened successfully
    return true;
}

void RolloutServer::closeSockets()
{
    // close the sockets in the thread that owns them
    this->routerSocket.close();
    this->announceSocket.close();

    // the reports stay readable after the stop, the endpoint goes
    const std::lock_guard<std::mutex> locker(this->reportMutex);
    this->rolloutStatistics.transferCount = 0;
    this->boundRolloutEndpoint.clear();
}

void RolloutServer::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // message must come from the ROUTER as a routing id and an envelope, behind a delimiter for a REQ peer
    static constexpr size_t dealerFrameCount = 2;
    static constexpr size_t requestFrameCount = 3;
    if (socketIndex != this->routerIndex || frames.size() < dealerFrameCount) {
        return;
    }
    const bool delimited = frames.size() == requestFrameCount && frames.at(1).empty();
    if (frames.size() != dealerFrameCount && !delimited) {
        return;
    }
    const std::vector<uint8_t> routingId = getFrameBytes(frames.front());

    // envelope must decode, a refusal carries no request id then
    const zmq::message_t &envelopeFrame = frames.back();
    netcom::ServerHandler::PeerRequest peerRequest;
    const Definitions::MessageStatusType envelopeStatusType
        = Envelope::readEnvelope(envelopeFrame.data<uint8_t>(),
                                 envelopeFrame.size(),
                                 peerRequest.envelope);
    if (envelopeStatusType != Definitions::MessageStatusType::DECODED) {
        this->sendResponse(routingId, delimited, envelopeStatusType, 0, std::vector<uint8_t>());
        return;
    }

    // hand the request to the server, the User-Id proves the device only with ZAP
    peerRequest.routingId = routingId;
    peerRequest.userId = Socket::getMessageProperty(envelopeFrame, Definitions::USER_ID_PROPERTY);
    std::vector<uint8_t> response;
    const Definitions::MessageStatusType messageStatusType = this->onReceivedRequest(peerRequest,
                                                                                     response);
    this->sendResponse(routingId,
                       delimited,
                       messageStatusType,
                       peerRequest.envelope.getRequestId(),
                       response);
}

void RolloutServer::maintain(const std::chrono::milliseconds currentTime)
{
    // free the slots of the vanished devices
    this->releaseIdleSlots(currentTime);

    // an ended rollout opens nothing more
    if (!this->waveOpen) {
        return;
    }

    // announce the manifest of the open wave once a status period
    if (currentTime >= this->nextAnnounceTime) {
        this->announceManifest();
        this->nextAnnounceTime = currentTime + FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC;
    }

    // wave ends when its devices ended after every running device reported once, or at its timeout
    static constexpr std::chrono::milliseconds settleTime
        = 2 * FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC;
    const std::chrono::milliseconds waveTime = currentTime - this->waveStartTime;
    const bool waveEnded = this->countOpenWave(currentTime);
    if (waveTime >= this->rolloutConfiguration.waveTimeout) {
        this->endWave(true, currentTime);
    } else if (waveEnded && waveTime >= settleTime) {
        this->endWave(false, currentTime);
    }
}

Definitions::MessageStatusType RolloutServer::handleRolloutStatus(
    const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response)
{
    // status must decode and its device must be the peer
    const std::vector<uint8_t> &body = peerRequest.envelope.getBody();
    const FleetMessages::RolloutStatus rolloutStatus(body.data(), body.size());
    if (!rolloutStatus.getValid()) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }
    const std::string deviceName = rolloutStatus.getDeviceName();
    if (!this->getUserIdAllowed(peerRequest.userId, deviceName)) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // a device outside the plan or beyond the devices that the server follows gets the view of the server
    const uint64_t requestId = peerRequest.envelope.getRequestId();
    const uint64_t rolloutId = this->rolloutConfiguration.rolloutId;
    size_t waveIndex = 0;
    const bool planned = this->getDeviceWaveIndex(deviceName, waveIndex);
    const bool known = this->deviceStates.count(deviceName) > 0;
    if (!planned
        || (!known && this->deviceStates.size() >= FleetSettings::MAXIMUM_REGISTRY_ENTRY_COUNT)) {
        const FleetMessages::RolloutStatus serverStatus(rolloutId,
                                                        deviceName,
                                                        FleetDefinitions::RolloutStateType::IDLE,
                                                        this->rolloutConfiguration.version,
                                                        0,
                                                        0,
                                                        std::string());
        response = this->getResponse(FleetDefinitions::FleetMessageType::ROLLOUT_STATUS,
                                     requestId,
                                     serverStatus.getBytes());
        return Definitions::MessageStatusType::DECODED;
    }

    // a device that reports is followed from now on, a device of a later wave waits as IDLE
    FleetDefinitions::RolloutStateType &deviceState
        = this->deviceStates.emplace(deviceName, FleetDefinitions::RolloutStateType::IDLE)
              .first->second;
    const bool inOpenWave = this->waveOpen && waveIndex == this->openWaveIndex;
    const bool sameRollout = rolloutStatus.getRolloutId() == rolloutId;
    const FleetDefinitions::RolloutStateType reportedState = rolloutStatus.getRolloutStateType();

    // a status of another rollout, or of this one outside the open wave, changes nothing
    if ((!sameRollout && rolloutStatus.getRolloutId() != 0) || (sameRollout && !inOpenWave)) {
        const std::lock_guard<std::mutex> locker(this->reportMutex);
        ++this->rolloutStatistics.staleCount;
    }

    // a status of this rollout in the open wave moves the device on, an end frees its slot
    else if (sameRollout && inOpenWave && !getStateFinal(deviceState)) {
        deviceState = reportedState;
        if (getStateFinal(reportedState)) {
            this->transferSlots.erase(deviceName);
            if (rolloutStatus.getResumeCount() > 0) {
                this->resumedDevices.insert(deviceName);
            }
        }
    }

    // a device of the open wave that knows no rollout starts, or runs the image already
    else if (!sameRollout && inOpenWave && !getStateFinal(deviceState)) {
        if (rolloutStatus.getVersion() == this->rolloutConfiguration.version) {
            deviceState = FleetDefinitions::RolloutStateType::ACTIVATED;
        } else {
            deviceState = FleetDefinitions::RolloutStateType::ANNOUNCED;
            response = this->getResponse(FleetDefinitions::FleetMessageType::MANIFEST,
                                         requestId,
                                         this->manifest->getBytes());
            const std::lock_guard<std::mutex> locker(this->reportMutex);
            ++this->rolloutStatistics.manifestCount;
            return Definitions::MessageStatusType::DECODED;
        }
    }

    // every other status gets the view of the server
    const FleetMessages::RolloutStatus serverStatus(rolloutId,
                                                    deviceName,
                                                    this->getServerStateType(deviceName, waveIndex),
                                                    this->rolloutConfiguration.version,
                                                    0,
                                                    0,
                                                    std::string());
    response = this->getResponse(FleetDefinitions::FleetMessageType::ROLLOUT_STATUS,
                                 requestId,
                                 serverStatus.getBytes());
    return Definitions::MessageStatusType::DECODED;
}

Definitions::MessageStatusType RolloutServer::handleChunkRequest(
    const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response)
{
    // request must decode and its device must be the peer
    const std::vector<uint8_t> &body = peerRequest.envelope.getBody();
    const FleetMessages::ChunkRequest chunkRequest(body.data(), body.size());
    if (!chunkRequest.getValid()) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }
    const std::string deviceName = chunkRequest.getDeviceName();
    if (!this->getUserIdAllowed(peerRequest.userId, deviceName)) {
        return Definitions::MessageStatusType::MALFORMED_PAYLOAD;
    }

    // a device that took the announced manifest may ask before its first status, the server follows it then
    const uint64_t requestId = peerRequest.envelope.getRequestId();
    const uint64_t rolloutId = this->rolloutConfiguration.rolloutId;
    size_t waveIndex = 0;
    const bool inOpenWave = this->getDeviceWaveIndex(deviceName, waveIndex) && this->waveOpen
                            && waveIndex == this->openWaveIndex;
    if (inOpenWave && chunkRequest.getRolloutId() == rolloutId
        && this->deviceStates.size() < FleetSettings::MAXIMUM_REGISTRY_ENTRY_COUNT) {
        this->deviceStates.emplace(deviceName, FleetDefinitions::RolloutStateType::ANNOUNCED);
    }

    // request must belong to this rollout and to a device of the open wave that has not ended
    const std::map<std::string, FleetDefinitions::RolloutStateType>::iterator deviceState
        = this->deviceStates.find(deviceName);
    if (chunkRequest.getRolloutId() != rolloutId || !inOpenWave
        || deviceState == this->deviceStates.end() || getStateFinal(deviceState->second)) {
        // count the request
        {
            const std::lock_guard<std::mutex> locker(this->reportMutex);
            ++this->rolloutStatistics.staleCount;
        }

        // the view of the server tells the device that its download is over
        const FleetMessages::RolloutStatus serverStatus(rolloutId,
                                                        deviceName,
                                                        this->getServerStateType(deviceName,
                                                                                 waveIndex),
                                                        this->rolloutConfiguration.version,
                                                        0,
                                                        0,
                                                        std::string());
        response = this->getResponse(FleetDefinitions::FleetMessageType::ROLLOUT_STATUS,
                                     requestId,
                                     serverStatus.getBytes());
        return Definitions::MessageStatusType::DECODED;
    }

    // chunk must lie inside the credit window after the confirmed chunks
    const uint32_t chunkIndex = chunkRequest.getChunkIndex();
    const uint64_t confirmedCount = chunkRequest.getConfirmedChunkCount();
    const uint64_t windowEnd = std::min(confirmedCount
                                            + static_cast<uint64_t>(
                                                this->rolloutConfiguration.creditWindow),
                                        static_cast<uint64_t>(this->manifest->getChunkCount()));
    if (chunkIndex < confirmedCount || chunkIndex >= windowEnd) {
        const std::lock_guard<std::mutex> locker(this->reportMutex);
        ++this->rolloutStatistics.creditCount;
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }

    // device must hold a slot or take a free one
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    if (this->transferSlots.count(deviceName) == 0
        && this->transferSlots.size() >= this->rolloutConfiguration.maximumConcurrentTransfers) {
        const std::lock_guard<std::mutex> locker(this->reportMutex);
        ++this->rolloutStatistics.busyCount;
        return Definitions::MessageStatusType::BUSY;
    }
    this->transferSlots[deviceName] = currentTime;
    deviceState->second = FleetDefinitions::RolloutStateType::DOWNLOADING;

    // a chunk below the highest one served is asked again, the device resumed
    uint32_t &servedChunkCount = this->servedChunkCounts[deviceName];
    if (chunkIndex < servedChunkCount) {
        this->resumedDevices.insert(deviceName);
    }
    servedChunkCount = std::max(servedChunkCount, chunkIndex + 1);

    // the bytes of the chunk, the last one may be shorter
    const size_t chunkSize = this->manifest->getChunkSize();
    const size_t chunkStart = static_cast<size_t>(chunkIndex) * chunkSize;
    const size_t chunkEnd = std::min(chunkStart + chunkSize, this->image.size());
    const std::vector<uint8_t> chunkData(this->image.cbegin()
                                             + static_cast<std::ptrdiff_t>(chunkStart),
                                         this->image.cbegin()
                                             + static_cast<std::ptrdiff_t>(chunkEnd));
    const FleetMessages::Chunk chunk(rolloutId, chunkIndex, chunkData);
    response = this->getResponse(FleetDefinitions::FleetMessageType::CHUNK,
                                 requestId,
                                 chunk.getBytes());
    if (response.empty()) {
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }

    // count the chunk for the server and for its wave
    const std::lock_guard<std::mutex> locker(this->reportMutex);
    this->rolloutStatistics.transferCount = this->transferSlots.size();
    ++this->rolloutStatistics.chunkCount;
    this->rolloutStatistics.byteCount += chunkData.size();
    if (!this->waveReports.empty()) {
        this->waveReports.back().byteCount += chunkData.size();
    }
    return Definitions::MessageStatusType::DECODED;
}

bool RolloutServer::getUserIdAllowed(const std::string &userId, const std::string &deviceName)
{
    // an honest peer has no User-Id without ZAP, a set one must name the device of the request
    if (userId.empty() || userId == deviceName) {
        return true;
    }

    // count the request
    {
        const std::lock_guard<std::mutex> locker(this->reportMutex);
        ++this->rolloutStatistics.staleCount;
    }

    // warn the user
    const std::string warningMessage = "RolloutServer " + this->getName() + " refused a request of "
                                       + userId + " for the device " + deviceName;
    Utils::logWarning(warningMessage);
    return false;
}

bool RolloutServer::getDeviceWaveIndex(const std::string &deviceName, size_t &waveIndex) const
{
    // site of the device decides its wave
    const std::string siteName = FleetDefinitions::getSiteNameOfDeviceName(deviceName);
    return !siteName.empty() && this->rolloutPlan.getWaveIndexWithSiteName(siteName, waveIndex);
}

FleetDefinitions::RolloutStateType RolloutServer::getServerStateType(const std::string &deviceName,
                                                                     const size_t waveIndex) const
{
    // a wave behind a halt never opens, only this thread writes the flag
    if (this->halted && waveIndex >= this->openWaveIndex) {
        return FleetDefinitions::RolloutStateType::HALTED;
    }

    // the state that the server holds, IDLE for a device that it does not follow
    const std::map<std::string, FleetDefinitions::RolloutStateType>::const_iterator deviceState
        = this->deviceStates.find(deviceName);
    if (deviceState == this->deviceStates.cend()) {
        return FleetDefinitions::RolloutStateType::IDLE;
    }
    return deviceState->second;
}

std::vector<uint8_t> RolloutServer::getResponse(
    const FleetDefinitions::FleetMessageType fleetMessageType,
    const uint64_t requestId,
    const std::vector<uint8_t> &body) const
{
    // body must be valid, an empty body means a message that could not be built
    if (body.empty()) {
        return {};
    }

    // envelope with the request id of the request
    const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(fleetMessageType),
                                      requestId,
                                      this->getClock().getWallTime(),
                                      body);
    return envelope.getValid() ? envelope.getBytes() : std::vector<uint8_t>();
}

void RolloutServer::sendResponse(const std::vector<uint8_t> &routingId,
                                 const bool delimited,
                                 const Definitions::MessageStatusType messageStatusType,
                                 const uint64_t requestId,
                                 const std::vector<uint8_t> &response)
{
    // a refusal or a response that could not be built becomes an error response
    std::vector<uint8_t> envelopeBytes = response;
    if (messageStatusType != Definitions::MessageStatusType::DECODED || envelopeBytes.empty()) {
        const Definitions::MessageStatusType refusedStatusType
            = messageStatusType == Definitions::MessageStatusType::DECODED
                  ? Definitions::MessageStatusType::LIMIT_EXCEEDED
                  : messageStatusType;
        const ControlMessages::ErrorResponse errorResponse(refusedStatusType, requestId);
        const Envelope::Envelope envelope(Definitions::fromMessageType(
                                              Definitions::MessageType::ERROR_RESPONSE),
                                          requestId,
                                          this->getClock().getWallTime(),
                                          errorResponse.getBytes());
        envelopeBytes = envelope.getBytes();
    }

    // the frames of a DEALER peer, a REQ peer needs its delimiter back
    std::vector<zmq::message_t> frames;
    frames.emplace_back(routingId.data(), routingId.size());
    if (delimited) {
        frames.emplace_back();
    }
    frames.emplace_back(envelopeBytes.data(), envelopeBytes.size());

    // send without waiting, a response to a device that left or does not read is lost and it asks again
    const Definitions::SocketStatusType socketStatusType = this->routerSocket.send(frames, true);
    if (socketStatusType == Definitions::SocketStatusType::WOULD_BLOCK) {
        // warn the user
        const std::string warningMessage = "RolloutServer " + this->getName()
                                           + " dropped a response, the queue of the peer "
                                           + Utils::getHexText(routingId.data(), routingId.size())
                                           + " is full";
        Utils::logWarning(warningMessage);
    }
}

void RolloutServer::openWave(const size_t waveIndex, const std::chrono::milliseconds currentTime)
{
    // wave opens and its manifest goes out at the next maintenance
    this->openWaveIndex = waveIndex;
    this->waveOpen = true;
    this->waveStartTime = currentTime;
    this->nextAnnounceTime = currentTime;
    WaveReport waveReport;
    waveReport.name = this->rolloutPlan.getRolloutWaves().at(waveIndex).name;
    const std::lock_guard<std::mutex> locker(this->reportMutex);
    this->waveReports.push_back(waveReport);
}

void RolloutServer::endWave(const bool timedOut, const std::chrono::milliseconds currentTime)
{
    // silent devices of a timed out wave count as failed and lose their slots
    const size_t endedWaveIndex = this->openWaveIndex;
    std::for_each(this->deviceStates.begin(),
                  this->deviceStates.end(),
                  [this, endedWaveIndex](
                      std::pair<const std::string, FleetDefinitions::RolloutStateType> &deviceState) {
                      // device must belong to the wave and not have ended
                      size_t waveIndex = 0;
                      if (!this->getDeviceWaveIndex(deviceState.first, waveIndex)
                          || waveIndex != endedWaveIndex || getStateFinal(deviceState.second)) {
                          return;
                      }
                      deviceState.second = FleetDefinitions::RolloutStateType::FAILED;
                      this->transferSlots.erase(deviceState.first);
                  });
    [[maybe_unused]] const bool waveEnded = this->countOpenWave(currentTime);

    // halt rule on the final counts of the wave
    const size_t nextWaveIndex = endedWaveIndex + 1;
    const std::lock_guard<std::mutex> locker(this->reportMutex);
    WaveReport &waveReport = this->waveReports.back();
    waveReport.complete = !timedOut;
    waveReport.halted = this->rolloutPlan.getHalted(waveReport.deviceCount, waveReport.failedCount);
    this->rolloutStatistics.transferCount = this->transferSlots.size();
    this->openWaveIndex = nextWaveIndex;
    if (waveReport.halted) {
        this->halted = true;
        this->waveOpen = false;
        return;
    }

    // next wave opens, or the rollout is complete
    if (nextWaveIndex >= this->rolloutPlan.getRolloutWaves().size()) {
        this->complete = true;
        this->waveOpen = false;
        return;
    }
    this->waveStartTime = currentTime;
    this->nextAnnounceTime = currentTime;
    WaveReport nextWaveReport;
    nextWaveReport.name = this->rolloutPlan.getRolloutWaves().at(nextWaveIndex).name;
    this->waveReports.push_back(nextWaveReport);
}

bool RolloutServer::countOpenWave(const std::chrono::milliseconds currentTime)
{
    // count the devices of the open wave by their state
    size_t deviceCount = 0;
    size_t updatedCount = 0;
    size_t resumedCount = 0;
    size_t failedCount = 0;
    std::for_each(this->deviceStates.cbegin(),
                  this->deviceStates.cend(),
                  [this, &deviceCount, &updatedCount, &resumedCount, &failedCount](
                      const std::pair<const std::string, FleetDefinitions::RolloutStateType>
                          &deviceState) {
                      // device must belong to the open wave
                      size_t waveIndex = 0;
                      if (!this->getDeviceWaveIndex(deviceState.first, waveIndex)
                          || waveIndex != this->openWaveIndex) {
                          return;
                      }
                      ++deviceCount;
                      if (deviceState.second == FleetDefinitions::RolloutStateType::ACTIVATED) {
                          ++updatedCount;
                          resumedCount += this->resumedDevices.count(deviceState.first);
                      } else if (deviceState.second == FleetDefinitions::RolloutStateType::FAILED) {
                          ++failedCount;
                      }
                  });

    // report of the open wave follows the counts
    const std::lock_guard<std::mutex> locker(this->reportMutex);
    WaveReport &waveReport = this->waveReports.back();
    waveReport.deviceCount = deviceCount;
    waveReport.updatedCount = updatedCount;
    waveReport.resumedCount = resumedCount;
    waveReport.failedCount = failedCount;
    waveReport.duration = currentTime - this->waveStartTime;
    return deviceCount > 0 && updatedCount + failedCount == deviceCount;
}

void RolloutServer::announceManifest()
{
    // the PUB must be connected
    if (!this->announceSocket.getOpened()) {
        return;
    }

    // one announcement on the topic of every site of the open wave, without waiting
    const std::vector<std::string> &siteNames
        = this->rolloutPlan.getRolloutWaves().at(this->openWaveIndex).siteNames;
    size_t sentCount = 0;
    std::for_each(
        siteNames.cbegin(), siteNames.cend(), [this, &sentCount](const std::string &siteName) {
            // the topic counts its own sequence from 1
            const std::string topic = FleetDefinitions::getRolloutTopic(siteName);
            const uint64_t sequence = this->announceSequences[topic] + 1;
            const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                                  FleetDefinitions::FleetMessageType::MANIFEST),
                                              sequence,
                                              this->getClock().getWallTime(),
                                              this->manifest->getBytes());
            std::vector<zmq::message_t> frames;
            frames.emplace_back(topic.data(), topic.size());
            frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
            if (this->announceSocket.send(frames, true) == Definitions::SocketStatusType::SENT) {
                this->announceSequences[topic] = sequence;
                ++sentCount;
            }
        });

    // count the announcements
    const std::lock_guard<std::mutex> locker(this->reportMutex);
    this->rolloutStatistics.manifestCount += sentCount;
}

void RolloutServer::releaseIdleSlots(const std::chrono::milliseconds currentTime)
{
    // find the slots that were silent for the idle timeout
    std::vector<std::string> idleDeviceNames;
    std::for_each(this->transferSlots.cbegin(),
                  this->transferSlots.cend(),
                  [this, currentTime, &idleDeviceNames](
                      const std::pair<const std::string, std::chrono::milliseconds> &transferSlot) {
                      // slot must be silent for the timeout
                      if (currentTime - transferSlot.second
                          < this->rolloutConfiguration.transferIdleTimeout) {
                          return;
                      }
                      idleDeviceNames.push_back(transferSlot.first);
                  });

    // free them, the device may take a slot again with its next request
    std::for_each(idleDeviceNames.cbegin(),
                  idleDeviceNames.cend(),
                  [this](const std::string &deviceName) {
                      // free the slot
                      this->transferSlots.erase(deviceName);
                  });
    const std::lock_guard<std::mutex> locker(this->reportMutex);
    this->rolloutStatistics.releasedCount += idleDeviceNames.size();
    this->rolloutStatistics.transferCount = this->transferSlots.size();
}

} // namespace netcom::RolloutServer
