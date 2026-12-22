#include "../include/LegacyGateway.h"

#include <algorithm>
#include <iterator>

#include "../../../core/include/RetryReport.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/Envelope.h"
#include "../include/DurableIngest.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetSettings.h"

namespace netcom::LegacyGateway {

LegacyGateway::LegacyGateway(Context::Context &context,
                             const Clock::Clock &clock,
                             const std::string_view name,
                             const std::string &legacyEndpoint,
                             const std::string &liveEndpoint,
                             const std::string &durableEndpoint,
                             const SocketOptions::SocketOptions &upstreamSocketOptions)
    : GenericWorker::GenericWorker(context, clock, name)
    , legacyEndpoint(legacyEndpoint)
    , liveEndpoint(liveEndpoint)
    , durableEndpoint(durableEndpoint)
    , upstreamSocketOptions(upstreamSocketOptions)
    , streamSocket(context, Definitions::SocketType::STREAM, std::string(name) + ".stream")
    , liveSocket(context, Definitions::SocketType::PUB, std::string(name) + ".live")
    , durableSocket(context, Definitions::SocketType::PUSH, std::string(name) + ".durable")
    , streamIndex(0)
    , legacyConnections()
    , pendingBatches()
    , retryPolicy(nullptr)
    , nextWarningTime(std::chrono::milliseconds::zero())
    , threadStatistics()
    , statisticsMutex()
    , gatewayStatistics()
    , boundLegacyEndpoint()
{}

LegacyGateway::~LegacyGateway()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

GatewayStatistics LegacyGateway::getGatewayStatistics() const
{
    // expose a copy of the counters
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->gatewayStatistics;
}

std::string LegacyGateway::getLegacyEndpoint() const
{
    // expose the bound endpoint
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundLegacyEndpoint;
}

bool LegacyGateway::openSockets(Reactor::Reactor &reactor)
{
    // forget the connections, the batches and the counters of an earlier run
    this->legacyConnections.clear();
    this->pendingBatches.clear();
    this->threadStatistics = GatewayStatistics();
    this->nextWarningTime = std::chrono::milliseconds::zero();

    // the jitter of the retries comes from the start time, a mock clock makes it repeatable
    const uint32_t retrySeed = static_cast<uint32_t>(this->getClock().getTime().count());
    this->retryPolicy.reset(new RetryPolicy::RetryPolicy(retrySeed));

    // STREAM must open and bind, it speaks plain TCP and never a security mechanism
    if (this->streamSocket.open() != Definitions::SocketStatusType::OPENED
        || this->streamSocket.bind(this->legacyEndpoint) != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // live PUB must open and connect to the ingest XSUB of the proxy, like a device
    if (this->liveSocket.open(this->upstreamSocketOptions) != Definitions::SocketStatusType::OPENED
        || this->liveSocket.connect(this->liveEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // durable PUSH must open and connect, a send to a proxy that is not connected is refused
    if (!this->durableEndpoint.empty()) {
        SocketOptions::SocketOptions durableSocketOptions = DurableIngest::getDurableSocketOptions(
            this->upstreamSocketOptions);
        durableSocketOptions.sendHighWaterMark = FleetSettings::DURABLE_HIGH_WATER_MARK;
        durableSocketOptions.immediate = true;
        if (this->durableSocket.open(durableSocketOptions) != Definitions::SocketStatusType::OPENED
            || this->durableSocket.connect(this->durableEndpoint)
                   != Definitions::SocketStatusType::CONNECTED) {
            return false;
        }
    }

    // keep the endpoint with the port of the system and clear the counters of an earlier run
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundLegacyEndpoint = this->streamSocket.getLastEndpoint();
        this->gatewayStatistics = GatewayStatistics();
    }

    // watch the STREAM socket, the PUB and the PUSH only send
    this->streamIndex = reactor.addSocket(this->streamSocket);

    // sockets opened successfully
    return true;
}

void LegacyGateway::closeSockets()
{
    // the samples of every open connection go into a last batch
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    std::for_each(this->legacyConnections.begin(),
                  this->legacyConnections.end(),
                  [this, currentTime](std::pair<const std::string, LegacyConnection> &connection) {
                      // queue the samples that wait
                      this->queueBatch(connection.second, currentTime);
                  });
    this->legacyConnections.clear();

    // send what the PUSH takes now, the rest is given up and counted
    if (this->durableSocket.getOpened()) {
        this->sendPendingBatches(currentTime);
    }
    if (!this->pendingBatches.empty()) {
        // warn the user
        const std::string warningMessage = "LegacyGateway " + this->getName() + " gave up "
                                           + std::to_string(this->pendingBatches.size())
                                           + " batches at its stop";
        Utils::logWarning(warningMessage);
        this->threadStatistics.givenUpBatchCount += this->pendingBatches.size();
        this->pendingBatches.clear();
    }

    // close the sockets in the thread that owns them
    this->streamSocket.close();
    this->liveSocket.close();
    this->durableSocket.close();

    // the counters stay readable after the stop, the endpoint goes
    this->threadStatistics.connectionCount = 0;
    this->publishStatistics();
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->boundLegacyEndpoint.clear();
}

void LegacyGateway::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // message must come from the STREAM socket as a routing id and its data
    static constexpr size_t streamFrameCount = 2;
    if (socketIndex != this->streamIndex || frames.size() != streamFrameCount) {
        return;
    }
    const std::string routingId = frames.front().to_string();
    const zmq::message_t &data = frames.back();
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    const std::map<std::string, LegacyConnection>::iterator connection = this->legacyConnections
                                                                             .find(routingId);

    // a zero-length frame of a new routing id is a connection, of a known one its end
    if (data.empty()) {
        if (connection == this->legacyConnections.end()) {
            this->acceptConnection(routingId, currentTime);
        } else {
            this->forgetConnection(routingId, currentTime);
        }
        this->publishStatistics();
        return;
    }

    // bytes must belong to a connection, the bytes of a closed one are dropped
    if (connection == this->legacyConnections.end()) {
        return;
    }

    // an abusive or impostor connection is closed
    if (!this->handleBytes(connection->second, data.data<uint8_t>(), data.size(), currentTime)) {
        this->closeConnection(routingId);
    }
    this->publishStatistics();
}

void LegacyGateway::maintain(const std::chrono::milliseconds currentTime)
{
    // close every connection without a frame for the idle timeout
    std::vector<std::string> idleRoutingIds;
    std::for_each(this->legacyConnections.cbegin(),
                  this->legacyConnections.cend(),
                  [currentTime, &idleRoutingIds](
                      const std::pair<const std::string, LegacyConnection> &connection) {
                      // connection must be silent for the timeout
                      if (currentTime - connection.second.lastSeenTime
                          < FleetSettings::LEGACY_IDLE_TIMEOUT_MSEC) {
                          return;
                      }
                      idleRoutingIds.push_back(connection.first);
                  });
    this->threadStatistics.idleCount += idleRoutingIds.size();
    std::for_each(idleRoutingIds.cbegin(),
                  idleRoutingIds.cend(),
                  [this](const std::string &routingId) {
                      // close the idle connection
                      this->closeConnection(routingId);
                  });

    // batch the samples of every connection whose batch time came
    std::for_each(this->legacyConnections.begin(),
                  this->legacyConnections.end(),
                  [this, currentTime](std::pair<const std::string, LegacyConnection> &connection) {
                      // batch must hold samples and be due
                      if (connection.second.batchSamples.empty()
                          || currentTime < connection.second.nextBatchTime) {
                          return;
                      }
                      this->queueBatch(connection.second, currentTime);
                  });

    // send the batches that wait
    this->sendPendingBatches(currentTime);
    this->publishStatistics();
}

void LegacyGateway::acceptConnection(const std::string &routingId,
                                     const std::chrono::milliseconds currentTime)
{
    // a connection beyond the maximum is closed at once and never kept
    if (this->legacyConnections.size() >= FleetSettings::MAXIMUM_LEGACY_CONNECTION_COUNT) {
        ++this->threadStatistics.refusedCount;
        std::vector<zmq::message_t> frames;
        frames.emplace_back(routingId.data(), routingId.size());
        frames.emplace_back();
        [[maybe_unused]] const Definitions::SocketStatusType sendStatusType
            = this->streamSocket.send(frames, true);
        return;
    }

    // a new connection starts with its decoder, its full rate bucket and its idle time
    LegacyConnection &legacyConnection = this->legacyConnections[routingId];
    legacyConnection.frameDecoder.reset(
        new LegacyFrameDecoder::LegacyFrameDecoder(FleetSettings::MAXIMUM_LEGACY_BUFFER_SIZE));
    legacyConnection.rateLimiter.reset(
        new RateLimiter::RateLimiter(FleetSettings::LEGACY_FRAME_BURST_COUNT,
                                     FleetSettings::LEGACY_FRAME_REFILL_PERIOD_MSEC));
    legacyConnection.lastSeenTime = currentTime;
    ++this->threadStatistics.acceptedCount;
    this->threadStatistics.connectionCount = this->legacyConnections.size();
}

bool LegacyGateway::handleBytes(LegacyConnection &legacyConnection,
                                const uint8_t *data,
                                const size_t size,
                                const std::chrono::milliseconds currentTime)
{
    // bytes must fit into the buffer, a read that does not fit comes only from an abusive peer
    LegacyFrameDecoder::LegacyFrameDecoder &frameDecoder = *legacyConnection.frameDecoder;
    const uint64_t skippedByteCount = frameDecoder.getSkippedByteCount();
    const uint64_t crcErrorCount = frameDecoder.getCrcErrorCount();
    bool keepConnection = frameDecoder.feed(data, size);

    // decode every whole frame of the buffer
    LegacyFrameDecoder::LegacyFrame legacyFrame;
    bool impostor = false;
    while (keepConnection) {
        // a payload length above the maximum closes the connection, a part of a frame waits
        const Definitions::MessageStatusType messageStatusType = frameDecoder.next(legacyFrame);
        if (messageStatusType != Definitions::MessageStatusType::DECODED) {
            keepConnection = messageStatusType == Definitions::MessageStatusType::TRUNCATED;
            break;
        }

        // every frame takes a token, a flood beyond the burst closes the connection
        ++this->threadStatistics.frameCount;
        if (!legacyConnection.rateLimiter->getAllowed(currentTime)) {
            keepConnection = false;
            break;
        }
        legacyConnection.lastSeenTime = currentTime;

        // frame must be a sample of the version of the gateway
        if (legacyFrame.version != FleetDefinitions::LEGACY_VERSION
            || legacyFrame.messageType != FleetDefinitions::LEGACY_SAMPLE_MESSAGE_TYPE) {
            ++this->threadStatistics.invalidCount;
            continue;
        }

        // sample of a second device closes the connection
        if (!this->handleSample(legacyConnection, legacyFrame, currentTime)) {
            impostor = true;
            keepConnection = false;
        }
    }

    // count the skipped bytes, the CRC32 errors and the reason of a close
    this->threadStatistics.skippedByteCount += frameDecoder.getSkippedByteCount()
                                               - skippedByteCount;
    this->threadStatistics.crcErrorCount += frameDecoder.getCrcErrorCount() - crcErrorCount;
    if (impostor) {
        ++this->threadStatistics.impostorCount;
    } else if (!keepConnection) {
        ++this->threadStatistics.abusiveCount;
    }
    return keepConnection;
}

bool LegacyGateway::handleSample(LegacyConnection &legacyConnection,
                                 const LegacyFrameDecoder::LegacyFrame &legacyFrame,
                                 const std::chrono::milliseconds currentTime)
{
    // payload must be a sample of a device name and a known sensor
    LegacyFrameDecoder::LegacySample legacySample;
    if (!LegacyFrameDecoder::readLegacySample(legacyFrame.payload, legacySample)
        || legacySample.sensorKindType == FleetDefinitions::SensorKindType::UNKNOWN
        || legacySample.siteNumber == 0
        || legacySample.deviceNumber > FleetSettings::MAXIMUM_DEVICE_NUMBER) {
        ++this->threadStatistics.invalidCount;
        return true;
    }
    const std::string sampleDeviceName = FleetDefinitions::getDeviceName(legacySample.siteNumber,
                                                                         legacySample.deviceNumber);
    if (!FleetDefinitions::getDeviceNameValid(sampleDeviceName)) {
        ++this->threadStatistics.invalidCount;
        return true;
    }

    // the first sample binds the connection to its device, another device is an impostor
    if (legacyConnection.deviceName.empty()) {
        legacyConnection.deviceName = sampleDeviceName;
    } else if (legacyConnection.deviceName != sampleDeviceName) {
        return false;
    }

    // NOTE: a legacy device has no clock, so the sample gets the wall time of its arrival and says so
    const FleetDefinitions::SensorProperties sensorProperties
        = FleetDefinitions::getSensorProperties(legacySample.sensorKindType);
    FleetMessages::SampleValue sampleValue;
    sampleValue.sensorKindType = legacySample.sensorKindType;
    sampleValue.sampleTime = this->getClock().getWallTime();
    sampleValue.value = static_cast<double>(legacySample.scaledValue)
                        / static_cast<double>(FleetDefinitions::LEGACY_VALUE_SCALE);
    sampleValue.qualityFlags = FleetDefinitions::fromQualityFlagType(
        FleetDefinitions::QualityFlagType::CLOCK_UNSYNCED);
    if (sampleValue.value < sensorProperties.minimumValue
        || sampleValue.value > sensorProperties.maximumValue) {
        sampleValue.qualityFlags = static_cast<uint8_t>(
            sampleValue.qualityFlags
            | FleetDefinitions::fromQualityFlagType(
                FleetDefinitions::QualityFlagType::OUT_OF_RANGE));
    }

    // sample must fit the encoding of its sensor kind
    const FleetMessages::Sample sample(sampleValue);
    if (!sample.getValid()) {
        ++this->threadStatistics.invalidCount;
        return true;
    }

    // live path: the topic of the sensor with the next sequence of the topic, never waiting
    const std::string topic = FleetDefinitions::getTopic(sampleDeviceName,
                                                         legacySample.sensorKindType);
    const uint64_t sequence = legacyConnection.topicSequences[topic] + 1;
    const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                          FleetDefinitions::FleetMessageType::SAMPLE),
                                      sequence,
                                      sampleValue.sampleTime,
                                      sample.getBytes());
    std::vector<zmq::message_t> frames;
    frames.emplace_back(topic.data(), topic.size());
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    if (this->liveSocket.send(frames, true) == Definitions::SocketStatusType::SENT) {
        legacyConnection.topicSequences[topic] = sequence;
        ++this->threadStatistics.sampleCount;
    }

    // durable path: the sample joins the batch of the device, a full batch goes at once
    if (!this->durableSocket.getOpened()) {
        return true;
    }
    if (legacyConnection.batchSamples.empty()) {
        legacyConnection.nextBatchTime = currentTime + FleetSettings::BATCH_PERIOD_MSEC;
    }
    legacyConnection.batchSamples.push_back(sampleValue);
    if (legacyConnection.batchSamples.size() >= FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT) {
        this->queueBatch(legacyConnection, currentTime);
        this->sendPendingBatches(currentTime);
    }

    // sample handled successfully
    return true;
}

void LegacyGateway::closeConnection(const std::string &routingId)
{
    // a routing id and a zero-length frame close the TCP connection, libzmq sends no end notification then
    std::vector<zmq::message_t> frames;
    frames.emplace_back(routingId.data(), routingId.size());
    frames.emplace_back();
    [[maybe_unused]] const Definitions::SocketStatusType sendStatusType = this->streamSocket
                                                                              .send(frames, true);

    // forget the connection after its samples went into a batch
    this->forgetConnection(routingId, this->getClock().getTime());
}

void LegacyGateway::forgetConnection(const std::string &routingId,
                                     const std::chrono::milliseconds currentTime)
{
    // connection must be known
    const std::map<std::string, LegacyConnection>::iterator connection = this->legacyConnections
                                                                             .find(routingId);
    if (connection == this->legacyConnections.end()) {
        return;
    }

    // the samples that it sent are kept in a last batch
    this->queueBatch(connection->second, currentTime);
    this->legacyConnections.erase(connection);
    this->threadStatistics.connectionCount = this->legacyConnections.size();
}

void LegacyGateway::queueBatch(LegacyConnection &legacyConnection,
                               const std::chrono::milliseconds currentTime)
{
    // batch must hold samples
    if (legacyConnection.batchSamples.empty()) {
        return;
    }

    // build the batch with the next sequence of the device
    ++legacyConnection.batchSequence;
    LegacyBatch legacyBatch;
    legacyBatch.deviceName = legacyConnection.deviceName;
    legacyBatch.batchSequence = legacyConnection.batchSequence;
    legacyBatch.firstAttemptTime = currentTime;
    legacyBatch.nextAttemptTime = currentTime;
    const FleetMessages::RowBatch rowBatch(legacyConnection.deviceName,
                                           legacyConnection.batchSequence,
                                           legacyConnection.batchSamples);
    legacyConnection.batchSamples.clear();
    const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                          FleetDefinitions::FleetMessageType::ROW_BATCH),
                                      legacyBatch.batchSequence,
                                      this->getClock().getWallTime(),
                                      rowBatch.getBytes());
    if (!rowBatch.getValid() || !envelope.getValid()) {
        this->giveUpBatch(legacyBatch, currentTime);
        return;
    }
    legacyBatch.envelopeBytes = envelope.getBytes();

    // the queue holds at most one batch per connection that the gateway may have, a new one beyond goes
    if (this->pendingBatches.size() >= FleetSettings::MAXIMUM_LEGACY_CONNECTION_COUNT) {
        this->giveUpBatch(legacyBatch, currentTime);
        return;
    }
    this->pendingBatches.push_back(legacyBatch);
}

void LegacyGateway::sendPendingBatches(const std::chrono::milliseconds currentTime)
{
    // send in the order of the queue, so the batches of a device keep their order
    while (!this->pendingBatches.empty()) {
        // first batch must be due
        LegacyBatch &legacyBatch = this->pendingBatches.front();
        if (currentTime < legacyBatch.nextAttemptTime) {
            return;
        }

        // the device name frame and the envelope frame, never waiting
        std::vector<zmq::message_t> frames;
        frames.emplace_back(legacyBatch.deviceName.data(), legacyBatch.deviceName.size());
        frames.emplace_back(legacyBatch.envelopeBytes.data(), legacyBatch.envelopeBytes.size());
        if (this->durableSocket.send(frames, true) == Definitions::SocketStatusType::SENT) {
            ++this->threadStatistics.batchCount;
            this->pendingBatches.pop_front();
            continue;
        }

        // a refused batch waits for its next attempt or is given up after its last one
        if (this->retryPolicy->getExhausted(legacyBatch.attemptCount)) {
            this->giveUpBatch(legacyBatch, currentTime);
            this->pendingBatches.pop_front();
            continue;
        }
        legacyBatch.nextAttemptTime = currentTime
                                      + this->retryPolicy->getDelay(legacyBatch.attemptCount);
        ++legacyBatch.attemptCount;
        return;
    }
}

void LegacyGateway::giveUpBatch(const LegacyBatch &legacyBatch,
                                const std::chrono::milliseconds currentTime)
{
    // count every batch
    ++this->threadStatistics.givenUpBatchCount;

    // warn the user at most once a second, a stalled proxy would flood the log otherwise
    if (currentTime < this->nextWarningTime) {
        return;
    }
    static constexpr std::chrono::milliseconds warningPeriod = std::chrono::milliseconds(1000);
    this->nextWarningTime = currentTime + warningPeriod;
    RetryReport::RetryReport retryReport;
    retryReport.requestId = legacyBatch.batchSequence;
    retryReport.attemptCount = legacyBatch.attemptCount + 1;
    retryReport.waitedTime = currentTime - legacyBatch.firstAttemptTime;
    retryReport.firstAttemptTime = legacyBatch.firstAttemptTime;
    retryReport.lastAttemptTime = currentTime;
    retryReport.lastRequestStatusType = Definitions::RequestStatusType::EXHAUSTED;
    retryReport.endpoints.push_back(this->durableEndpoint);
    const std::string warningMessage = "LegacyGateway " + this->getName() + " gave up batch "
                                       + std::to_string(legacyBatch.batchSequence) + " of "
                                       + legacyBatch.deviceName + ": "
                                       + RetryReport::getRetryReportText(retryReport);
    Utils::logWarning(warningMessage);
}

void LegacyGateway::publishStatistics()
{
    // copy the counters of the thread under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->gatewayStatistics = this->threadStatistics;
}

} // namespace netcom::LegacyGateway
