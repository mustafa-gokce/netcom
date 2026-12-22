#include "../include/DeviceFleet.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../message/include/Envelope.h"
#include "../../../security/include/CurveKeyPair.h"
#include "../../../security/include/CurveKeys.h"
#include "../../../security/include/KeyStore.h"
#include "../../../transport/include/Poller.h"
#include "../include/DurableIngest.h"

namespace netcom::DeviceFleet {

namespace {

/*
 * Get the walk of a simulated sensor kind: its steps per unit, the range of its first value and its largest step.
 * A value moves in whole steps of its resolution, so the same seed gives the same values on every platform.
 */
void getSensorWalk(const FleetDefinitions::SensorKindType sensorKindType,
                   int64_t &stepsPerUnit,
                   int64_t &lowestStartStep,
                   int64_t &highestStartStep,
                   int64_t &largestStep)
{
    // resolution, usual start range and largest change of a round of every kind
    switch (sensorKindType) {
    case FleetDefinitions::SensorKindType::TEMPERATURE: {
        stepsPerUnit = 100;
        lowestStartStep = 1500;
        highestStartStep = 3000;
        largestStep = 5;
        break;
    }
    case FleetDefinitions::SensorKindType::HUMIDITY: {
        stepsPerUnit = 100;
        lowestStartStep = 3000;
        highestStartStep = 7000;
        largestStep = 20;
        break;
    }
    case FleetDefinitions::SensorKindType::PRESSURE: {
        stepsPerUnit = 100;
        lowestStartStep = 99000;
        highestStartStep = 103000;
        largestStep = 5;
        break;
    }
    case FleetDefinitions::SensorKindType::VOLTAGE: {
        stepsPerUnit = 1000;
        lowestStartStep = 11500;
        highestStartStep = 12500;
        largestStep = 10;
        break;
    }
    case FleetDefinitions::SensorKindType::ENERGY: {
        stepsPerUnit = 1000;
        lowestStartStep = 1000000;
        highestStartStep = 100000000;
        largestStep = 20;
        break;
    }
    case FleetDefinitions::SensorKindType::VIBRATION: {
        stepsPerUnit = 100;
        lowestStartStep = 10;
        highestStartStep = 500;
        largestStep = 20;
        break;
    }
    case FleetDefinitions::SensorKindType::BATTERY: {
        stepsPerUnit = 10;
        lowestStartStep = 500;
        highestStartStep = 1000;
        largestStep = 1;
        break;
    }
    case FleetDefinitions::SensorKindType::SIGNAL: {
        stepsPerUnit = 1;
        lowestStartStep = -90;
        highestStartStep = -50;
        largestStep = 2;
        break;
    }
    case FleetDefinitions::SensorKindType::UNKNOWN:
    default: {
        stepsPerUnit = 1;
        lowestStartStep = 0;
        highestStartStep = 0;
        largestStep = 0;
        break;
    }
    }
}

/*
 * Get a draw of the generator from zero to below a range, by the modulo of one 32-bit draw.
 */
[[nodiscard]] uint64_t getDraw(std::mt19937 &generator, const uint64_t range)
{
    // an empty range draws zero
    if (range == 0) {
        return 0;
    }

    // expose the rest of the draw
    const std::mt19937::result_type draw = generator();
    return static_cast<uint64_t>(draw) % range;
}

/*
 * Get whether a draw hits a chance in per mille per second over a period.
 */
[[nodiscard]] bool getChanceHit(std::mt19937 &generator,
                                const uint32_t chancePerMille,
                                const std::chrono::milliseconds period)
{
    // per mille times milliseconds per second is the range of the draw
    static constexpr uint64_t drawRange = 1000 * 1000;
    const uint64_t hitCount = static_cast<uint64_t>(chancePerMille)
                              * static_cast<uint64_t>(period.count());
    return getDraw(generator, drawRange) < hitCount;
}

/*
 * Get the period of a rate in samples per second, at least one millisecond.
 */
[[nodiscard]] std::chrono::milliseconds getRatePeriod(const uint32_t sampleRate)
{
    // a second divided by the rate
    static constexpr int64_t millisecondsPerSecond = 1000;
    const int64_t period = millisecondsPerSecond
                           / std::max(static_cast<int64_t>(sampleRate), static_cast<int64_t>(1));
    return std::chrono::milliseconds(std::max(period, static_cast<int64_t>(1)));
}

/*
 * Get a period moved by a seeded jitter of the jitter percent around its middle, at least one millisecond.
 */
[[nodiscard]] std::chrono::milliseconds getJitteredPeriod(std::mt19937 &generator,
                                                          const std::chrono::milliseconds period)
{
    // the draw spreads the period from minus half to plus half of the jitter percent
    static constexpr int64_t percentCount = 100;
    const int64_t jitterPercent = static_cast<int64_t>(
        getDraw(generator, FleetSettings::JITTER_PERCENT + 1));
    const int64_t jitteredPeriod = period.count()
                                   * (percentCount - FleetSettings::JITTER_PERCENT / 2
                                      + jitterPercent)
                                   / percentCount;
    return std::chrono::milliseconds(std::max(jitteredPeriod, static_cast<int64_t>(1)));
}

/*
 * Set the time of a device in an ordered schedule, the old time of the device leaves the schedule.
 */
void setScheduledTime(std::set<std::pair<std::chrono::milliseconds, size_t>> &scheduledTimes,
                      std::chrono::milliseconds &scheduledTime,
                      const size_t deviceIndex,
                      const std::chrono::milliseconds nextTime)
{
    // move the entry of the device
    scheduledTimes.erase(std::make_pair(scheduledTime, deviceIndex));
    scheduledTime = nextTime;
    scheduledTimes.insert(std::make_pair(nextTime, deviceIndex));
}

/*
 * Remove a device from an ordered schedule.
 */
void removeScheduledTime(std::set<std::pair<std::chrono::milliseconds, size_t>> &scheduledTimes,
                         const std::chrono::milliseconds scheduledTime,
                         const size_t deviceIndex)
{
    // drop the entry of the device
    scheduledTimes.erase(std::make_pair(scheduledTime, deviceIndex));
}

/*
 * Get whether a number type holds the range of a sensor kind, UNKNOWN takes the number type of the kind.
 */
[[nodiscard]] bool getNumberTypeFits(const FleetDefinitions::NumberType numberType,
                                     const FleetDefinitions::SensorKindType sensorKindType)
{
    // floats hold the range of every sensor
    const FleetDefinitions::SensorProperties sensorProperties
        = FleetDefinitions::getSensorProperties(sensorKindType);
    const FleetDefinitions::NumberType columnNumberType
        = numberType == FleetDefinitions::NumberType::UNKNOWN ? sensorProperties.numberType
                                                              : numberType;
    if (columnNumberType != FleetDefinitions::NumberType::INT16
        && columnNumberType != FleetDefinitions::NumberType::INT32) {
        return true;
    }

    // scaled limits of the sensor must fit the integer type
    const bool shortType = columnNumberType == FleetDefinitions::NumberType::INT16;
    const double lowestValue = shortType ? static_cast<double>(std::numeric_limits<int16_t>::min())
                                         : static_cast<double>(std::numeric_limits<int32_t>::min());
    const double highestValue = shortType
                                    ? static_cast<double>(std::numeric_limits<int16_t>::max())
                                    : static_cast<double>(std::numeric_limits<int32_t>::max());
    return sensorProperties.minimumValue * sensorProperties.scale >= lowestValue
           && sensorProperties.maximumValue * sensorProperties.scale <= highestValue;
}

/*
 * Get the number of devices of a site, the first sites take one more when the count does not divide.
 */
[[nodiscard]] size_t getSiteDeviceCount(const DeviceFleetConfiguration &deviceFleetConfiguration,
                                        const size_t siteIndex)
{
    // spread the devices evenly over the sites
    const size_t siteCount = std::max(deviceFleetConfiguration.siteCount, static_cast<size_t>(1));
    const size_t extraCount = siteIndex < deviceFleetConfiguration.deviceCount % siteCount ? 1 : 0;
    return deviceFleetConfiguration.deviceCount / siteCount + extraCount;
}

/*
 * Get the number of proxy nodes of a configuration: the larger endpoint list, one for a bind endpoint alone.
 */
[[nodiscard]] size_t getNodeCount(const DeviceFleetConfiguration &deviceFleetConfiguration)
{
    // every list names one endpoint per node
    const size_t listedCount = std::max(deviceFleetConfiguration.liveEndpoints.size(),
                                        deviceFleetConfiguration.durableEndpoints.size());
    const size_t bindCount = deviceFleetConfiguration.liveBindEndpoint.empty() ? 0 : 1;
    return std::max(listedCount, bindCount);
}

} // namespace

std::string getConfigurationErrorText(const DeviceFleetConfiguration &deviceFleetConfiguration)
{
    // counts must lie inside the fleet settings
    if (deviceFleetConfiguration.deviceCount == 0
        || deviceFleetConfiguration.deviceCount > FleetSettings::MAXIMUM_DEVICE_COUNT) {
        return "the device count must be 1 to "
               + std::to_string(FleetSettings::MAXIMUM_DEVICE_COUNT);
    }
    if (deviceFleetConfiguration.sensorCount == 0
        || deviceFleetConfiguration.sensorCount > FleetSettings::MAXIMUM_SENSOR_COUNT) {
        return "the sensor count must be 1 to "
               + std::to_string(FleetSettings::MAXIMUM_SENSOR_COUNT);
    }
    if (deviceFleetConfiguration.sampleRate == 0
        || deviceFleetConfiguration.sampleRate > FleetSettings::MAXIMUM_SAMPLE_RATE) {
        return "the sample rate must be 1 to " + std::to_string(FleetSettings::MAXIMUM_SAMPLE_RATE);
    }

    // sites and device numbers must have names
    if (deviceFleetConfiguration.siteCount == 0 || deviceFleetConfiguration.firstSiteNumber == 0
        || deviceFleetConfiguration.firstSiteNumber + deviceFleetConfiguration.siteCount - 1
               > FleetSettings::MAXIMUM_SITE_COUNT) {
        return "the sites must lie between site1 and site"
               + std::to_string(FleetSettings::MAXIMUM_SITE_COUNT);
    }
    if (deviceFleetConfiguration.firstDeviceNumber == 0
        || deviceFleetConfiguration.firstDeviceNumber
                   + getSiteDeviceCount(deviceFleetConfiguration, 0) - 1
               > FleetSettings::MAXIMUM_DEVICE_NUMBER) {
        return "the devices of a site must lie between dev0001 and dev"
               + std::to_string(FleetSettings::MAXIMUM_DEVICE_NUMBER);
    }

    // chances are per mille
    static constexpr uint32_t maximumChancePerMille = 1000;
    if (deviceFleetConfiguration.burstChancePerMille > maximumChancePerMille
        || deviceFleetConfiguration.dropoutChancePerMille > maximumChancePerMille) {
        return "a burst or dropout chance must be 0 to " + std::to_string(maximumChancePerMille)
               + " per mille";
    }

    // batch layout and number type must hold every sensor of the devices
    if (deviceFleetConfiguration.batchLayoutType != FleetDefinitions::BatchLayoutType::ROW
        && deviceFleetConfiguration.batchLayoutType != FleetDefinitions::BatchLayoutType::COLUMN) {
        return "the batch layout must be row or column";
    }
    for (size_t sensorIndex = 0; sensorIndex < deviceFleetConfiguration.sensorCount; ++sensorIndex) {
        const FleetDefinitions::SensorKindType sensorKindType
            = FleetDefinitions::getSensorKindTypeOfIndex(sensorIndex);
        if (!getNumberTypeFits(deviceFleetConfiguration.numberType, sensorKindType)) {
            return "the number type can not hold the range of the sensor "
                   + std::string(FleetDefinitions::getSensorProperties(sensorKindType).name);
        }
    }

    // firmware version must fit the messages
    if (deviceFleetConfiguration.firmwareVersion.empty()
        || deviceFleetConfiguration.firmwareVersion.size()
               > FleetDefinitions::MAXIMUM_VERSION_SIZE) {
        return "the firmware version must have 1 to "
               + std::to_string(FleetDefinitions::MAXIMUM_VERSION_SIZE) + " bytes";
    }

    // every proxy node needs an endpoint on every path that exists
    const size_t nodeCount = getNodeCount(deviceFleetConfiguration);
    const bool emptyEndpoint = std::any_of(deviceFleetConfiguration.liveEndpoints.cbegin(),
                                           deviceFleetConfiguration.liveEndpoints.cend(),
                                           [](const std::string &liveEndpoint) {
                                               return liveEndpoint.empty();
                                           })
                               || std::any_of(deviceFleetConfiguration.durableEndpoints.cbegin(),
                                              deviceFleetConfiguration.durableEndpoints.cend(),
                                              [](const std::string &durableEndpoint) {
                                                  return durableEndpoint.empty();
                                              });
    if (emptyEndpoint) {
        return "an endpoint of the live or durable list is empty";
    }
    if ((!deviceFleetConfiguration.liveEndpoints.empty()
         && deviceFleetConfiguration.liveEndpoints.size() != nodeCount)
        || (!deviceFleetConfiguration.durableEndpoints.empty()
            && deviceFleetConfiguration.durableEndpoints.size() != nodeCount)) {
        return "the live and durable lists must name the same number of proxy nodes";
    }
    if (!deviceFleetConfiguration.liveBindEndpoint.empty() && nodeCount > 1) {
        return "a live bind endpoint allows one proxy node only";
    }

    // secured mode has one socket and key per device and binds no plain PUB
    if (!deviceFleetConfiguration.keyDirectory.empty()) {
        if (deviceFleetConfiguration.deviceCount > FleetSettings::MAXIMUM_SECURED_DEVICES) {
            return "the secured mode allows at most "
                   + std::to_string(FleetSettings::MAXIMUM_SECURED_DEVICES) + " devices";
        }
        if (!deviceFleetConfiguration.liveBindEndpoint.empty()) {
            return "the secured mode binds no plain live endpoint";
        }
    }

    // configuration is valid
    return std::string();
}

DeviceFleet::DeviceFleet(Context::Context &context,
                         const Clock::Clock &clock,
                         const std::string_view name,
                         const DeviceFleetConfiguration &deviceFleetConfiguration)
    : GenericWorker::GenericWorker(context, clock, name)
    , ServerHandler::ServerHandler()
    , RequestHandler::RequestHandler()
    , deviceFleetConfiguration(deviceFleetConfiguration)
    , generator(deviceFleetConfiguration.seed)
    , spreadGenerator(~deviceFleetConfiguration.seed)
    , simulatedDevices()
    , deviceIndexes()
    , siteDeviceRanges()
    , shardMap(deviceFleetConfiguration.seed, FleetSettings::SHARD_VIRTUAL_NODE_COUNT)
    , nodeCount(0)
    , configurationErrorText()
    , sampleTimes()
    , presenceTimes()
    , statusTimes()
    , liveSockets()
    , durableSockets()
    , pendingBatches()
    , presenceSocket()
    , commandServer()
    , rolloutClient()
    , announceSocket()
    , deviceRollouts()
    , activeRolloutIndexes()
    , rolloutRequests()
    , retryPolicy(deviceFleetConfiguration.seed)
    , rolloutRetryPolicy(deviceFleetConfiguration.seed,
                         Settings::RETRY_BASE_DELAY_MSEC,
                         FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC,
                         static_cast<uint32_t>(FleetSettings::WAVE_TIMEOUT_MSEC
                                               / FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC))
    , commandIndex(std::numeric_limits<size_t>::max())
    , rolloutIndex(std::numeric_limits<size_t>::max())
    , announceIndex(std::numeric_limits<size_t>::max())
    , lastBatchWarningTime(std::chrono::milliseconds::zero())
    , suppressedBatchWarningCount(0)
    , lastSendWarningTime(std::chrono::milliseconds::zero())
    , suppressedSendWarningCount(0)
    , stateMutex()
    , requestedDropouts()
    , sampleRates()
    , firmwareVersions()
    , rolloutStateTypes()
    , lastRetryReportText()
    , boundCommandEndpoint()
    , boundLiveEndpoint()
    , sampleCount(0)
    , batchCount(0)
    , givenUpBatchCount(0)
    , commandCount(0)
    , dropoutCount(0)
{
    // create the devices, so their names are known before the start
    this->createDevices();
}

DeviceFleet::~DeviceFleet()
{
    // stop the thread while the members still exist
    this->stop();
}

void DeviceFleet::requestDropout(const std::string &deviceName,
                                 const std::chrono::milliseconds duration)
{
    // device must be one of the fleet
    const std::map<std::string, size_t>::const_iterator iterator = this->deviceIndexes.find(
        deviceName);
    if (iterator == this->deviceIndexes.cend()) {
        // warn the user
        const std::string warningMessage = "Device fleet " + this->getName() + " has no device "
                                           + deviceName + " for a dropout";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // the thread of the fleet starts the dropout
    const std::lock_guard<std::mutex> locker(this->stateMutex);
    this->requestedDropouts.emplace_back(iterator->second, duration);
}

std::vector<std::string> DeviceFleet::getDeviceNames() const
{
    // names never change after the constructor
    std::vector<std::string> deviceNames;
    std::transform(this->simulatedDevices.cbegin(),
                   this->simulatedDevices.cend(),
                   std::back_inserter(deviceNames),
                   [](const SimulatedDevice &simulatedDevice) {
                       return simulatedDevice.deviceName;
                   });

    // expose the names
    return deviceNames;
}

uint32_t DeviceFleet::getSampleRate(const std::string &deviceName) const
{
    // device must be one of the fleet
    const std::map<std::string, size_t>::const_iterator iterator = this->deviceIndexes.find(
        deviceName);
    if (iterator == this->deviceIndexes.cend()) {
        return 0;
    }

    // expose the rate
    const std::lock_guard<std::mutex> locker(this->stateMutex);
    return this->sampleRates.at(iterator->second);
}

std::string DeviceFleet::getFirmwareVersion(const std::string &deviceName) const
{
    // device must be one of the fleet
    const std::map<std::string, size_t>::const_iterator iterator = this->deviceIndexes.find(
        deviceName);
    if (iterator == this->deviceIndexes.cend()) {
        return std::string();
    }

    // expose the firmware version
    const std::lock_guard<std::mutex> locker(this->stateMutex);
    return this->firmwareVersions.at(iterator->second);
}

FleetDefinitions::RolloutStateType DeviceFleet::getRolloutStateType(
    const std::string &deviceName) const
{
    // device must be one of the fleet
    const std::map<std::string, size_t>::const_iterator iterator = this->deviceIndexes.find(
        deviceName);
    if (iterator == this->deviceIndexes.cend()) {
        return FleetDefinitions::RolloutStateType::UNKNOWN;
    }

    // expose the rollout state
    const std::lock_guard<std::mutex> locker(this->stateMutex);
    return this->rolloutStateTypes.at(iterator->second);
}

uint64_t DeviceFleet::getSampleCount() const
{
    // expose the sample count
    return this->sampleCount;
}

uint64_t DeviceFleet::getBatchCount() const
{
    // expose the batch count
    return this->batchCount;
}

uint64_t DeviceFleet::getGivenUpBatchCount() const
{
    // expose the given up batch count
    return this->givenUpBatchCount;
}

uint64_t DeviceFleet::getCommandCount() const
{
    // expose the command count
    return this->commandCount;
}

size_t DeviceFleet::getDropoutCount() const
{
    // expose the dropout count
    return this->dropoutCount;
}

std::string DeviceFleet::getLastRetryReportText() const
{
    // expose the text of the last report
    const std::lock_guard<std::mutex> locker(this->stateMutex);
    return this->lastRetryReportText;
}

std::string DeviceFleet::getCommandEndpoint() const
{
    // expose the command endpoint
    const std::lock_guard<std::mutex> locker(this->stateMutex);
    return this->boundCommandEndpoint;
}

std::string DeviceFleet::getLiveEndpoint() const
{
    // expose the live endpoint
    const std::lock_guard<std::mutex> locker(this->stateMutex);
    return this->boundLiveEndpoint;
}

Definitions::MessageStatusType DeviceFleet::onReceivedRequest(
    const netcom::ServerHandler::PeerRequest &peerRequest, std::vector<uint8_t> &response)
{
    // request must be a device command
    const Envelope::Envelope &envelope = peerRequest.envelope;
    if (envelope.getMessageType()
        != FleetDefinitions::fromFleetMessageType(
            FleetDefinitions::FleetMessageType::DEVICE_COMMAND_REQUEST)) {
        return Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE;
    }

    // command must decode
    const std::vector<uint8_t> &body = envelope.getBody();
    const FleetMessages::DeviceCommandRequest deviceCommandRequest(body.data(), body.size());
    if (!deviceCommandRequest.getValid()) {
        return deviceCommandRequest.getMessageStatusType();
    }

    // a device in a dropout can not answer, the caller tries again later
    const std::string deviceName = deviceCommandRequest.getDeviceName();
    const std::map<std::string, size_t>::const_iterator iterator = this->deviceIndexes.find(
        deviceName);
    const bool knownDevice = iterator != this->deviceIndexes.cend();
    if (knownDevice
        && this->simulatedDevices.at(iterator->second).dropoutEndTime
               != std::chrono::milliseconds::zero()) {
        return Definitions::MessageStatusType::BUSY;
    }

    // carry the command out, an unknown device or command and a rate outside the range are refused
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    const FleetDefinitions::DeviceCommandType deviceCommandType = deviceCommandRequest
                                                                      .getDeviceCommandType();
    bool accepted = false;
    uint32_t value = 0;
    if (knownDevice) {
        SimulatedDevice &simulatedDevice = this->simulatedDevices.at(iterator->second);
        const uint32_t requestedRate = deviceCommandRequest.getValue();
        if (deviceCommandType == FleetDefinitions::DeviceCommandType::SET_RATE && requestedRate >= 1
            && requestedRate <= FleetSettings::MAXIMUM_SAMPLE_RATE) {
            // take the rate and start the next round within one new period
            accepted = true;
            simulatedDevice.sampleRate = requestedRate;
            {
                const std::lock_guard<std::mutex> locker(this->stateMutex);
                this->sampleRates.at(iterator->second) = requestedRate;
            }
            setScheduledTime(this->sampleTimes,
                             simulatedDevice.nextSampleTime,
                             iterator->second,
                             currentTime + this->getSamplePeriod(simulatedDevice, currentTime));

            // the registry learns the new rate at once
            if (this->presenceSocket != nullptr) {
                this->sendPresence(iterator->second,
                                   FleetDefinitions::PresenceStateType::ONLINE,
                                   currentTime);
            }
        } else if (deviceCommandType == FleetDefinitions::DeviceCommandType::GET_RATE) {
            accepted = true;
        }
        value = simulatedDevice.sampleRate;
    }

    // answer with the rate afterwards
    const FleetMessages::DeviceCommandResponse deviceCommandResponse(deviceName,
                                                                     deviceCommandType,
                                                                     accepted,
                                                                     value);
    const Envelope::Envelope
        responseEnvelope(FleetDefinitions::fromFleetMessageType(
                             FleetDefinitions::FleetMessageType::DEVICE_COMMAND_RESPONSE),
                         envelope.getRequestId(),
                         this->getClock().getWallTime(),
                         deviceCommandResponse.getBytes());
    if (!deviceCommandResponse.getValid() || !responseEnvelope.getValid()) {
        return Definitions::MessageStatusType::LIMIT_EXCEEDED;
    }
    response = responseEnvelope.getBytes();
    ++this->commandCount;

    // command answered successfully
    return Definitions::MessageStatusType::DECODED;
}

void DeviceFleet::onReceivedResponse(const uint64_t requestId,
                                     const uint16_t messageType,
                                     const std::vector<uint8_t> &body)
{
    // response must belong to a rollout request in flight
    const std::map<uint64_t, RolloutRequest>::const_iterator iterator = this->rolloutRequests.find(
        requestId);
    if (iterator == this->rolloutRequests.cend()) {
        return;
    }
    const RolloutRequest rolloutRequest = iterator->second;
    this->rolloutRequests.erase(iterator);
    const std::map<size_t, DeviceRollout>::iterator rolloutIterator = this->deviceRollouts.find(
        rolloutRequest.deviceIndex);
    if (rolloutIterator != this->deviceRollouts.end()) {
        rolloutIterator->second.requestIds.erase(requestId);
    }

    // a refusal waits for the backoff or fails the download
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    if (messageType == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE)) {
        this->onReceivedRolloutRefusal(rolloutRequest, body, currentTime);
        return;
    }

    // a device in a dropout hears nothing
    const size_t deviceIndex = rolloutRequest.deviceIndex;
    if (this->simulatedDevices.at(deviceIndex).dropoutEndTime != std::chrono::milliseconds::zero()) {
        return;
    }

    // the answer to a status may be the manifest of an open wave
    if (rolloutRequest.fleetMessageType == FleetDefinitions::FleetMessageType::ROLLOUT_STATUS) {
        if (messageType
            == FleetDefinitions::fromFleetMessageType(
                FleetDefinitions::FleetMessageType::MANIFEST)) {
            const FleetMessages::Manifest manifest(body.data(), body.size());
            if (manifest.getValid()) {
                this->takeManifest(deviceIndex, manifest, currentTime);
            }
        }
        return;
    }

    // a chunk request needs the download of its device
    if (rolloutIterator == this->deviceRollouts.end()) {
        return;
    }
    DeviceRollout &deviceRollout = rolloutIterator->second;
    FirmwareDownloader::FirmwareDownloader &firmwareDownloader = *deviceRollout.firmwareDownloader;

    // answer must be the chunk that was asked for
    const std::string chunkText = "chunk " + std::to_string(rolloutRequest.chunkIndex);
    if (messageType
        != FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::CHUNK)) {
        this->failDownload(deviceIndex,
                           chunkText + " answered with the message type "
                               + std::to_string(messageType),
                           currentTime);
        return;
    }
    const FleetMessages::Chunk chunk(body.data(), body.size());
    if (!chunk.getValid() || chunk.getChunkIndex() != rolloutRequest.chunkIndex
        || chunk.getRolloutId() != firmwareDownloader.getRolloutId()) {
        this->failDownload(deviceIndex, chunkText + " answered with another chunk", currentTime);
        return;
    }

    // keep the chunk, the next requests go out in the maintenance after this message
    deviceRollout.busyAttemptCount = 0;
    firmwareDownloader.onReceivedChunk(chunk);
    if (firmwareDownloader.getRolloutStateType() == FleetDefinitions::RolloutStateType::FAILED) {
        this->cancelRolloutRequests(deviceIndex);
        deviceRollout.unsentChunkIndexes.clear();
    }
    this->updateRolloutState(deviceIndex, currentTime);
}

void DeviceFleet::onReceivedRetryReport(const RetryReport::RetryReport &retryReport)
{
    // report must belong to a rollout request in flight
    const std::map<uint64_t, RolloutRequest>::const_iterator iterator = this->rolloutRequests.find(
        retryReport.requestId);
    if (iterator == this->rolloutRequests.cend()) {
        return;
    }
    const RolloutRequest rolloutRequest = iterator->second;
    this->rolloutRequests.erase(iterator);
    const std::map<size_t, DeviceRollout>::iterator rolloutIterator = this->deviceRollouts.find(
        rolloutRequest.deviceIndex);
    if (rolloutIterator != this->deviceRollouts.end()) {
        rolloutIterator->second.requestIds.erase(retryReport.requestId);
    }

    // a request that the fleet gave up itself needs nothing
    if (retryReport.lastRequestStatusType == Definitions::RequestStatusType::CANCELLED) {
        return;
    }

    // keep the report
    const size_t deviceIndex = rolloutRequest.deviceIndex;
    const bool chunkRequest = rolloutRequest.fleetMessageType
                              == FleetDefinitions::FleetMessageType::CHUNK_REQUEST;
    const std::string requestText = chunkRequest
                                        ? "chunk " + std::to_string(rolloutRequest.chunkIndex)
                                        : std::string("status");
    {
        const std::lock_guard<std::mutex> locker(this->stateMutex);
        this->lastRetryReportText = this->simulatedDevices.at(deviceIndex).deviceName + " rollout "
                                    + requestText + ": "
                                    + RetryReport::getRetryReportText(retryReport);
    }

    // an unanswered chunk fails the download of its device
    if (!chunkRequest || rolloutIterator == this->deviceRollouts.end()) {
        return;
    }
    this->failDownload(deviceIndex,
                       requestText + " unanswered after " + std::to_string(retryReport.attemptCount)
                           + " attempts",
                       this->getClock().getTime());
}

bool DeviceFleet::openSockets(Reactor::Reactor &reactor)
{
    // configuration must be valid
    if (!this->configurationErrorText.empty()) {
        // warn the user
        const std::string warningMessage = "Device fleet " + this->getName()
                                           + " can not start: " + this->configurationErrorText;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // notify the user
    const std::string startingDebugMessage = "Starting the device fleet " + this->getName() + " of "
                                             + std::to_string(this->simulatedDevices.size())
                                             + " devices";
    Utils::logDebug(startingDebugMessage);

    // sockets of the paths must open
    if (!this->openDataSockets() || !this->openControlSockets(reactor)) {
        return false;
    }

    // spread the first rounds, renewals and statuses of the devices over their periods
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    for (size_t deviceIndex = 0; deviceIndex < this->simulatedDevices.size(); ++deviceIndex) {
        SimulatedDevice &simulatedDevice = this->simulatedDevices.at(deviceIndex);
        setScheduledTime(this->sampleTimes,
                         simulatedDevice.nextSampleTime,
                         deviceIndex,
                         currentTime
                             + std::chrono::milliseconds(static_cast<int64_t>(
                                 getDraw(this->generator,
                                         static_cast<uint64_t>(
                                             getRatePeriod(simulatedDevice.sampleRate).count())))));
        if (this->presenceSocket != nullptr) {
            setScheduledTime(this->presenceTimes,
                             simulatedDevice.nextPresenceTime,
                             deviceIndex,
                             this->getSpreadTime(currentTime,
                                                 FleetSettings::PRESENCE_RENEW_PERIOD_MSEC));
        }
        if (this->rolloutClient != nullptr && this->activeRolloutIndexes.count(deviceIndex) == 0) {
            setScheduledTime(this->statusTimes,
                             simulatedDevice.nextStatusTime,
                             deviceIndex,
                             this->getSpreadTime(currentTime,
                                                 FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC));
        }
    }

    // notify the user
    const std::string startedDebugMessage = "Started the device fleet " + this->getName();
    Utils::logDebug(startedDebugMessage);

    // sockets opened successfully
    return true;
}

void DeviceFleet::closeSockets()
{
    // notify the user
    const std::string closingDebugMessage = "Closing the device fleet " + this->getName();
    Utils::logDebug(closingDebugMessage);

    // every device that is not in a dropout says goodbye, the linger delivers the updates
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    if (this->presenceSocket != nullptr) {
        for (size_t deviceIndex = 0; deviceIndex < this->simulatedDevices.size(); ++deviceIndex) {
            if (this->simulatedDevices.at(deviceIndex).dropoutEndTime
                == std::chrono::milliseconds::zero()) {
                this->sendPresence(deviceIndex,
                                   FleetDefinitions::PresenceStateType::OFFLINE,
                                   currentTime);
            }
        }
    }

    // batches that never left are given up with a report, never in silence
    std::for_each(this->pendingBatches.begin(),
                  this->pendingBatches.end(),
                  [this, currentTime](std::deque<PendingBatch> &channelBatches) {
                      std::for_each(channelBatches.cbegin(),
                                    channelBatches.cend(),
                                    [this, currentTime](const PendingBatch &pendingBatch) {
                                        this->giveUpBatch(pendingBatch,
                                                          Definitions::RequestStatusType::CANCELLED,
                                                          currentTime);
                                        --this->simulatedDevices.at(pendingBatch.deviceIndex)
                                              .pendingBatchCount;
                                    });
                      channelBatches.clear();
                  });

    // downloads stop as in a dropout, so a new start resumes them
    std::for_each(this->activeRolloutIndexes.cbegin(),
                  this->activeRolloutIndexes.cend(),
                  [this](const size_t deviceIndex) {
                      DeviceRollout &deviceRollout = this->deviceRollouts.at(deviceIndex);
                      deviceRollout.firmwareDownloader->onDropout();
                      deviceRollout.unsentChunkIndexes.clear();
                      deviceRollout.requestIds.clear();
                  });
    this->rolloutRequests.clear();

    // close the rollout client, its cancelled requests need nothing
    if (this->rolloutClient != nullptr) {
        this->rolloutClient->close();
        this->rolloutClient.reset(nullptr);
    }

    // close the command channel and the manifest subscriber
    if (this->commandServer != nullptr) {
        this->commandServer->close();
        this->commandServer.reset(nullptr);
    }
    if (this->announceSocket != nullptr) {
        this->announceSocket->close();
        this->announceSocket.reset(nullptr);
    }

    // close the presence, live and durable sockets
    if (this->presenceSocket != nullptr) {
        this->presenceSocket->close();
        this->presenceSocket.reset(nullptr);
    }
    std::for_each(this->liveSockets.cbegin(),
                  this->liveSockets.cend(),
                  [](const std::unique_ptr<Socket::Socket> &liveSocket) { liveSocket->close(); });
    std::for_each(this->durableSockets.cbegin(),
                  this->durableSockets.cend(),
                  [](const std::unique_ptr<Socket::Socket> &durableSocket) {
                      durableSocket->close();
                  });
    this->liveSockets.clear();
    this->durableSockets.clear();
    this->pendingBatches.clear();

    // forget the schedules and end the dropouts and bursts
    this->sampleTimes.clear();
    this->presenceTimes.clear();
    this->statusTimes.clear();
    std::for_each(this->simulatedDevices.begin(),
                  this->simulatedDevices.end(),
                  [](SimulatedDevice &simulatedDevice) {
                      simulatedDevice.dropoutEndTime = std::chrono::milliseconds::zero();
                      simulatedDevice.burstEndTime = std::chrono::milliseconds::zero();
                  });
    this->dropoutCount = 0;
    this->commandIndex = std::numeric_limits<size_t>::max();
    this->rolloutIndex = std::numeric_limits<size_t>::max();
    this->announceIndex = std::numeric_limits<size_t>::max();
    {
        const std::lock_guard<std::mutex> locker(this->stateMutex);
        this->boundCommandEndpoint.clear();
        this->boundLiveEndpoint.clear();
    }

    // notify the user
    const std::string closedDebugMessage = "Closed the device fleet " + this->getName();
    Utils::logDebug(closedDebugMessage);
}

void DeviceFleet::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // a command for a device
    if (socketIndex == this->commandIndex && this->commandServer != nullptr) {
        [[maybe_unused]] const Definitions::MessageStatusType commandStatusType
            = this->commandServer->onReceivedMessage(frames);
        return;
    }

    // an answer of the rollout server
    if (socketIndex == this->rolloutIndex && this->rolloutClient != nullptr) {
        [[maybe_unused]] const Definitions::MessageStatusType rolloutStatusType
            = this->rolloutClient->onReceivedMessage(frames);
        return;
    }

    // a manifest of a site
    if (socketIndex == this->announceIndex) {
        this->onReceivedAnnouncement(frames, this->getClock().getTime());
    }
}

void DeviceFleet::maintain(const std::chrono::milliseconds currentTime)
{
    // start the dropouts that another thread asked for
    this->updateBurstsAndDropouts(currentTime);

    // sample every device whose round is due, in the order of the due times
    const std::chrono::milliseconds currentWallTime = this->getClock().getWallTime();
    while (!this->sampleTimes.empty() && this->sampleTimes.cbegin()->first <= currentTime) {
        const std::pair<std::chrono::milliseconds, size_t> sampleTime = *this->sampleTimes.cbegin();
        this->sampleTimes.erase(this->sampleTimes.begin());
        this->sampleDevice(sampleTime.second, sampleTime.first, currentTime, currentWallTime);
    }

    // send the batches and the presence updates whose time came
    this->sendPendingBatches(currentTime);
    this->sendDuePresence(currentTime);

    // drive the rollout transfers
    if (this->rolloutClient != nullptr) {
        this->cancelLateStatuses(currentTime);
        this->rolloutClient->maintain(currentTime);
        this->driveDownloads(currentTime);
        this->sendDueStatuses(currentTime);
    }

    // forget the silent peers of the command channel
    if (this->commandServer != nullptr) {
        this->commandServer->maintain(currentTime);
    }
}

void DeviceFleet::createDevices()
{
    // configuration must be valid
    this->configurationErrorText = getConfigurationErrorText(this->deviceFleetConfiguration);
    if (!this->configurationErrorText.empty()) {
        return;
    }

    // one shard per proxy node
    this->nodeCount = getNodeCount(this->deviceFleetConfiguration);
    std::map<std::string, size_t> shardIndexes;
    for (size_t shardIndex = 0; shardIndex < this->nodeCount; ++shardIndex) {
        const std::string shardName = "node" + std::to_string(shardIndex + 1);
        shardIndexes.emplace(shardName, shardIndex);
        [[maybe_unused]] const bool shardAdded = this->shardMap.addShard(shardName);
    }

    // devices in the order of their sites and numbers
    const size_t sensorCount = this->deviceFleetConfiguration.sensorCount;
    for (size_t siteIndex = 0; siteIndex < this->deviceFleetConfiguration.siteCount; ++siteIndex) {
        const size_t siteNumber = this->deviceFleetConfiguration.firstSiteNumber + siteIndex;
        const size_t siteDeviceCount = getSiteDeviceCount(this->deviceFleetConfiguration, siteIndex);
        this->siteDeviceRanges.emplace(FleetDefinitions::getSiteName(siteNumber),
                                       std::make_pair(this->simulatedDevices.size(),
                                                      siteDeviceCount));
        for (size_t number = 0; number < siteDeviceCount; ++number) {
            // name and shard of the device
            SimulatedDevice simulatedDevice;
            simulatedDevice.deviceName
                = FleetDefinitions::getDeviceName(siteNumber,
                                                  this->deviceFleetConfiguration.firstDeviceNumber
                                                      + number);
            std::string shardName;
            if (this->shardMap.getShard(FleetDefinitions::getDevicePrefix(
                                            simulatedDevice.deviceName),
                                        shardName)) {
                simulatedDevice.shardIndex = shardIndexes.at(shardName);
            }

            // rate, firmware and the first value of every sensor
            simulatedDevice.sampleRate = this->deviceFleetConfiguration.sampleRate;
            simulatedDevice.firmwareVersion = this->deviceFleetConfiguration.firmwareVersion;
            simulatedDevice.topicSequences.assign(sensorCount, 0);
            for (size_t sensorIndex = 0; sensorIndex < sensorCount; ++sensorIndex) {
                int64_t stepsPerUnit = 1;
                int64_t lowestStartStep = 0;
                int64_t highestStartStep = 0;
                int64_t largestStep = 0;
                getSensorWalk(FleetDefinitions::getSensorKindTypeOfIndex(sensorIndex),
                              stepsPerUnit,
                              lowestStartStep,
                              highestStartStep,
                              largestStep);
                simulatedDevice.sensorSteps.push_back(
                    lowestStartStep
                    + static_cast<int64_t>(
                        getDraw(this->generator,
                                static_cast<uint64_t>(highestStartStep - lowestStartStep + 1))));
            }

            // keep the device
            this->deviceIndexes.emplace(simulatedDevice.deviceName, this->simulatedDevices.size());
            this->simulatedDevices.push_back(simulatedDevice);
        }
    }

    // the state that other threads read
    const std::lock_guard<std::mutex> locker(this->stateMutex);
    this->sampleRates.assign(this->simulatedDevices.size(),
                             this->deviceFleetConfiguration.sampleRate);
    this->firmwareVersions.assign(this->simulatedDevices.size(),
                                  this->deviceFleetConfiguration.firmwareVersion);
    this->rolloutStateTypes.assign(this->simulatedDevices.size(),
                                   FleetDefinitions::RolloutStateType::IDLE);
}

bool DeviceFleet::openDataSockets()
{
    // the secured mode reads the public key of the proxy once
    const bool secured = !this->deviceFleetConfiguration.keyDirectory.empty();
    std::string serverPublicKey = this->deviceFleetConfiguration.serverPublicKey;
    if (secured && serverPublicKey.empty()) {
        const KeyStore::KeyStore keyStore(this->deviceFleetConfiguration.keyDirectory);
        const CurveKeys::KeyStatusType keyStatusType
            = keyStore.loadPublicKey(std::string(FleetSettings::PROXY_KEY_NAME), serverPublicKey);
        if (keyStatusType != CurveKeys::KeyStatusType::VALID) {
            // warn the user
            const std::string warningMessage = "Device fleet " + this->getName()
                                               + " can not read the public key "
                                               + std::string(FleetSettings::PROXY_KEY_NAME) + ": "
                                               + std::string(
                                                   CurveKeys::fromKeyStatusType(keyStatusType));
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }
    }

    // one socket per proxy node, or one per device with its own key in the secured mode
    const size_t channelCount = secured ? this->simulatedDevices.size() : this->nodeCount;
    const std::vector<std::string> &liveEndpoints = this->deviceFleetConfiguration.liveEndpoints;
    const std::vector<std::string> &durableEndpoints = this->deviceFleetConfiguration
                                                           .durableEndpoints;
    const bool livePath = !liveEndpoints.empty()
                          || !this->deviceFleetConfiguration.liveBindEndpoint.empty();

    // read the key of every device before the first socket, so a missing key leaves no connection behind
    std::vector<SocketOptions::SocketOptions> channelOptions(channelCount);
    if (secured) {
        for (size_t channelIndex = 0; channelIndex < channelCount; ++channelIndex) {
            // a device without its key pair stops the start
            if (!this->getSecuredSocketOptions(this->simulatedDevices.at(channelIndex).deviceName,
                                               serverPublicKey,
                                               channelOptions.at(channelIndex))) {
                return false;
            }
        }
    }

    // open the sockets of every channel
    for (size_t channelIndex = 0; channelIndex < channelCount; ++channelIndex) {
        // options of the channel, a device of the secured mode has its own key
        const size_t shardIndex = secured ? this->simulatedDevices.at(channelIndex).shardIndex
                                          : channelIndex;
        const SocketOptions::SocketOptions &socketOptions = channelOptions.at(channelIndex);

        // live PUB of the channel
        if (livePath) {
            const std::string socketName = "fleet-live-" + std::to_string(channelIndex + 1);
            SocketOptions::SocketOptions liveSocketOptions = socketOptions;
            liveSocketOptions.sendHighWaterMark = FleetSettings::PUBLIC_SEND_HIGH_WATER_MARK;
            this->liveSockets.emplace_back(
                new Socket::Socket(this->getContext(), Definitions::SocketType::PUB, socketName));
            Socket::Socket &liveSocket = *this->liveSockets.back();
            if (liveSocket.open(liveSocketOptions) != Definitions::SocketStatusType::OPENED
                || (!liveEndpoints.empty()
                    && liveSocket.connect(liveEndpoints.at(shardIndex))
                           != Definitions::SocketStatusType::CONNECTED)) {
                return false;
            }
            if (!this->deviceFleetConfiguration.liveBindEndpoint.empty()) {
                if (liveSocket.bind(this->deviceFleetConfiguration.liveBindEndpoint)
                    != Definitions::SocketStatusType::BOUND) {
                    return false;
                }
                const std::lock_guard<std::mutex> locker(this->stateMutex);
                this->boundLiveEndpoint = liveSocket.getLastEndpoint();
            }
        }

        // durable PUSH of the channel, a send to a node that is not connected is refused
        if (!durableEndpoints.empty()) {
            const std::string socketName = "fleet-durable-" + std::to_string(channelIndex + 1);
            SocketOptions::SocketOptions durableSocketOptions
                = DurableIngest::getDurableSocketOptions(socketOptions);
            durableSocketOptions.sendHighWaterMark = FleetSettings::DURABLE_HIGH_WATER_MARK;
            durableSocketOptions.immediate = true;
            this->durableSockets.emplace_back(
                new Socket::Socket(this->getContext(), Definitions::SocketType::PUSH, socketName));
            Socket::Socket &durableSocket = *this->durableSockets.back();
            if (durableSocket.open(durableSocketOptions) != Definitions::SocketStatusType::OPENED
                || durableSocket.connect(durableEndpoints.at(shardIndex))
                       != Definitions::SocketStatusType::CONNECTED) {
                return false;
            }
        }
    }
    this->pendingBatches.resize(this->durableSockets.size());

    // sockets opened successfully
    return true;
}

bool DeviceFleet::openControlSockets(Reactor::Reactor &reactor)
{
    // presence PUSH holds one renewal of every device, a registry that is not connected gets nothing
    if (!this->deviceFleetConfiguration.presenceEndpoint.empty()) {
        SocketOptions::SocketOptions presenceSocketOptions;
        presenceSocketOptions.immediate = true;
        presenceSocketOptions.sendHighWaterMark = static_cast<int>(
            std::max(static_cast<size_t>(Settings::SEND_HIGH_WATER_MARK),
                     this->simulatedDevices.size()));
        this->presenceSocket.reset(
            new Socket::Socket(this->getContext(), Definitions::SocketType::PUSH, "fleet-presence"));
        if (this->presenceSocket->open(presenceSocketOptions)
                != Definitions::SocketStatusType::OPENED
            || this->presenceSocket->connect(this->deviceFleetConfiguration.presenceEndpoint)
                   != Definitions::SocketStatusType::CONNECTED) {
            return false;
        }
    }

    // command ROUTER of the devices
    if (!this->deviceFleetConfiguration.commandEndpoint.empty()) {
        this->commandServer.reset(new RouterServer::RouterServer(this->getContext(),
                                                                 this->getClock(),
                                                                 *this,
                                                                 "fleet-command"));
        if (this->commandServer->open(this->deviceFleetConfiguration.commandEndpoint)
            != Definitions::SocketStatusType::BOUND) {
            return false;
        }
        this->commandIndex = reactor.addSocket(this->commandServer->getSocket());
        const std::lock_guard<std::mutex> locker(this->stateMutex);
        this->boundCommandEndpoint = this->commandServer->getEndpoint();
    }

    // rollout DEALER shared by every device
    if (!this->deviceFleetConfiguration.rolloutEndpoint.empty()) {
        this->rolloutClient.reset(new RequestClient::RequestClient(
            this->getContext(),
            this->getClock(),
            *this,
            "fleet-rollout",
            std::vector<std::string>(1, this->deviceFleetConfiguration.rolloutEndpoint),
            this->deviceFleetConfiguration.seed));
        if (this->rolloutClient->open() != Definitions::SocketStatusType::CONNECTED) {
            return false;
        }
        this->rolloutIndex = reactor.addSocket(this->rolloutClient->getSocket());
    }

    // manifest SUB of every site of the fleet
    if (!this->deviceFleetConfiguration.announceEndpoint.empty()) {
        this->announceSocket.reset(
            new Socket::Socket(this->getContext(), Definitions::SocketType::SUB, "fleet-announce"));
        if (this->announceSocket->open() != Definitions::SocketStatusType::OPENED
            || this->announceSocket->connect(this->deviceFleetConfiguration.announceEndpoint)
                   != Definitions::SocketStatusType::CONNECTED) {
            return false;
        }
        const bool subscribed = std::all_of(
            this->siteDeviceRanges.cbegin(),
            this->siteDeviceRanges.cend(),
            [this](const std::pair<const std::string, std::pair<size_t, size_t>> &siteDeviceRange) {
                return this->announceSocket->subscribe(
                           FleetDefinitions::getRolloutTopic(siteDeviceRange.first))
                       == Definitions::SocketStatusType::OPENED;
            });
        if (!subscribed) {
            return false;
        }
        this->announceIndex = reactor.addSocket(*this->announceSocket);
    }

    // sockets opened successfully
    return true;
}

bool DeviceFleet::getSecuredSocketOptions(const std::string &deviceName,
                                          const std::string &serverPublicKey,
                                          SocketOptions::SocketOptions &socketOptions) const
{
    // key pair of the device must be in its key file
    const KeyStore::KeyStore keyStore(this->deviceFleetConfiguration.keyDirectory);
    CurveKeyPair::CurveKeyPair curveKeyPair;
    const std::string keyName = FleetDefinitions::getKeyName(deviceName);
    const CurveKeys::KeyStatusType keyStatusType = keyStore.loadKeyPair(keyName, curveKeyPair);
    if (keyStatusType != CurveKeys::KeyStatusType::VALID) {
        // warn the user
        const std::string warningMessage = "Device fleet " + this->getName()
                                           + " can not read the key pair " + keyName + ": "
                                           + std::string(
                                               CurveKeys::fromKeyStatusType(keyStatusType));
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // CURVE client of the proxy, the keys are never logged
    socketOptions.mechanismType = Definitions::MechanismType::CURVE;
    socketOptions.curvePublicKey = curveKeyPair.publicKey;
    socketOptions.curveSecretKey = curveKeyPair.secretKey;
    socketOptions.curveServerKey = serverPublicKey;

    // options set successfully
    return true;
}

std::chrono::milliseconds DeviceFleet::getSamplePeriod(const SimulatedDevice &simulatedDevice,
                                                       const std::chrono::milliseconds dueTime)
{
    // a burst multiplies the rate up to the maximum rate
    uint32_t sampleRate = simulatedDevice.sampleRate;
    if (dueTime < simulatedDevice.burstEndTime) {
        sampleRate = std::min(sampleRate * FleetSettings::BURST_RATE_FACTOR,
                              FleetSettings::MAXIMUM_SAMPLE_RATE);
    }

    // expose the jittered period of the rate
    return getJitteredPeriod(this->generator, getRatePeriod(sampleRate));
}

std::chrono::milliseconds DeviceFleet::getSpreadTime(const std::chrono::milliseconds startTime,
                                                     const std::chrono::milliseconds period)
{
    // expose a time drawn evenly over the period
    return startTime
           + std::chrono::milliseconds(static_cast<int64_t>(
               getDraw(this->spreadGenerator, static_cast<uint64_t>(period.count()))));
}

void DeviceFleet::sampleDevice(const size_t deviceIndex,
                               const std::chrono::milliseconds dueTime,
                               const std::chrono::milliseconds currentTime,
                               const std::chrono::milliseconds currentWallTime)
{
    // a round at the end of a dropout brings the device back first
    SimulatedDevice &simulatedDevice = this->simulatedDevices.at(deviceIndex);
    if (simulatedDevice.dropoutEndTime != std::chrono::milliseconds::zero()) {
        this->endDropout(deviceIndex, currentTime);
    }

    // a dropout silences the device from this round on
    const uint32_t effectiveRate = dueTime < simulatedDevice.burstEndTime
                                       ? std::min(simulatedDevice.sampleRate
                                                      * FleetSettings::BURST_RATE_FACTOR,
                                                  FleetSettings::MAXIMUM_SAMPLE_RATE)
                                       : simulatedDevice.sampleRate;
    const std::chrono::milliseconds ratePeriod = getRatePeriod(effectiveRate);
    if (getChanceHit(this->generator,
                     this->deviceFleetConfiguration.dropoutChancePerMille,
                     ratePeriod)) {
        this->startDropout(deviceIndex, dueTime, FleetSettings::DROPOUT_DURATION_MSEC);
        return;
    }

    // a burst raises the rate for its duration
    if (getChanceHit(this->generator, this->deviceFleetConfiguration.burstChancePerMille, ratePeriod)
        && dueTime >= simulatedDevice.burstEndTime) {
        simulatedDevice.burstEndTime = dueTime + FleetSettings::BURST_DURATION_MSEC;
    }

    // stamp the round with the wall clock at its due time
    const std::chrono::milliseconds sampleTime = currentWallTime - (currentTime - dueTime);

    // a round that does not fit the open batch closes it first, so a column delta is never negative
    const bool durablePath = !this->durableSockets.empty();
    const size_t sensorCount = this->deviceFleetConfiguration.sensorCount;
    std::vector<FleetMessages::SampleValue> &batchSamples = simulatedDevice.batchSamples;
    static constexpr int64_t largestTimeDelta = std::numeric_limits<uint32_t>::max();
    if (!batchSamples.empty()
        && (dueTime >= simulatedDevice.nextBatchTime
            || batchSamples.size() + sensorCount > FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT
            || sampleTime < batchSamples.back().sampleTime
            || (sampleTime - batchSamples.front().sampleTime).count() > largestTimeDelta)) {
        this->queueBatch(deviceIndex, currentTime);
    }
    if (durablePath && batchSamples.empty()) {
        simulatedDevice.nextBatchTime = dueTime + FleetSettings::BATCH_PERIOD_MSEC;
    }

    // sample every sensor in whole steps of its resolution
    static constexpr uint64_t estimatedSampleRange = 1000;
    for (size_t sensorIndex = 0; sensorIndex < sensorCount; ++sensorIndex) {
        // walk of the sensor kind
        const FleetDefinitions::SensorKindType sensorKindType
            = FleetDefinitions::getSensorKindTypeOfIndex(sensorIndex);
        const FleetDefinitions::SensorProperties sensorProperties
            = FleetDefinitions::getSensorProperties(sensorKindType);
        int64_t stepsPerUnit = 1;
        int64_t lowestStartStep = 0;
        int64_t highestStartStep = 0;
        int64_t largestStep = 0;
        getSensorWalk(sensorKindType, stepsPerUnit, lowestStartStep, highestStartStep, largestStep);

        // move the value inside the range of the sensor, an energy counter only grows
        const int64_t lowestStep = static_cast<int64_t>(
            std::round(sensorProperties.minimumValue * static_cast<double>(stepsPerUnit)));
        const int64_t highestStep = static_cast<int64_t>(
            std::round(sensorProperties.maximumValue * static_cast<double>(stepsPerUnit)));
        const bool counter = sensorKindType == FleetDefinitions::SensorKindType::ENERGY;
        const int64_t stepDraw = static_cast<int64_t>(
            getDraw(this->generator,
                    static_cast<uint64_t>(counter ? largestStep + 1 : 2 * largestStep + 1)));
        const int64_t stepChange = counter ? stepDraw : stepDraw - largestStep;
        int64_t &sensorStep = simulatedDevice.sensorSteps.at(sensorIndex);
        sensorStep = std::clamp(sensorStep + stepChange, lowestStep, highestStep);

        // a value on the edge of the range is out of range, one in a thousand is estimated
        uint8_t qualityFlags = FleetDefinitions::fromQualityFlagType(
            FleetDefinitions::QualityFlagType::NONE);
        if (sensorStep == lowestStep || sensorStep == highestStep) {
            qualityFlags = static_cast<uint8_t>(
                qualityFlags
                | FleetDefinitions::fromQualityFlagType(
                    FleetDefinitions::QualityFlagType::OUT_OF_RANGE));
        }
        if (getDraw(this->generator, estimatedSampleRange) == 0) {
            qualityFlags = static_cast<uint8_t>(qualityFlags
                                                | FleetDefinitions::fromQualityFlagType(
                                                    FleetDefinitions::QualityFlagType::ESTIMATED));
        }

        // publish the sample and keep it for the batch
        FleetMessages::SampleValue sampleValue;
        sampleValue.sensorKindType = sensorKindType;
        sampleValue.sampleTime = sampleTime;
        sampleValue.value = static_cast<double>(sensorStep) / static_cast<double>(stepsPerUnit);
        sampleValue.qualityFlags = qualityFlags;
        this->sendSample(deviceIndex, sensorIndex, sampleValue, currentTime);
        if (durablePath) {
            batchSamples.push_back(sampleValue);
        }
    }

    // the next round follows the jittered period, a fleet that fell far behind skips the missed rounds
    static constexpr std::chrono::milliseconds maximumLateness = 10
                                                                 * FleetSettings::BATCH_PERIOD_MSEC;
    std::chrono::milliseconds nextSampleTime = dueTime
                                               + this->getSamplePeriod(simulatedDevice, dueTime);
    if (nextSampleTime < currentTime - maximumLateness) {
        nextSampleTime = currentTime;
    }
    setScheduledTime(this->sampleTimes, simulatedDevice.nextSampleTime, deviceIndex, nextSampleTime);
}

void DeviceFleet::sendSample(const size_t deviceIndex,
                             const size_t sensorIndex,
                             const FleetMessages::SampleValue &sampleValue,
                             const std::chrono::milliseconds currentTime)
{
    // live path must exist
    if (this->liveSockets.empty()) {
        return;
    }

    // sample must fit its message
    SimulatedDevice &simulatedDevice = this->simulatedDevices.at(deviceIndex);
    const FleetMessages::Sample sample(sampleValue);
    if (!sample.getValid()) {
        this->warnRefusedSend("Device fleet " + this->getName() + " can not build a sample of "
                                  + simulatedDevice.deviceName,
                              currentTime);
        return;
    }

    // envelope carries the sequence of the topic from 1, as Publisher does
    uint64_t &topicSequence = simulatedDevice.topicSequences.at(sensorIndex);
    ++topicSequence;
    const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                          FleetDefinitions::FleetMessageType::SAMPLE),
                                      topicSequence,
                                      this->getClock().getWallTime(),
                                      sample.getBytes());
    const std::string topic = FleetDefinitions::getTopic(simulatedDevice.deviceName,
                                                         sampleValue.sensorKindType);
    std::vector<zmq::message_t> frames;
    frames.emplace_back(topic.data(), topic.size());
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());

    // PUB of the shard of the device, or of the device itself in the secured mode
    const size_t channelIndex = this->deviceFleetConfiguration.keyDirectory.empty()
                                    ? simulatedDevice.shardIndex
                                    : deviceIndex;
    const Definitions::SocketStatusType socketStatusType = this->liveSockets.at(channelIndex)
                                                               ->send(frames, true);
    if (socketStatusType != Definitions::SocketStatusType::SENT) {
        this->warnRefusedSend("Device fleet " + this->getName() + " can not publish " + topic + ": "
                                  + std::string(Definitions::fromSocketStatusType(socketStatusType)),
                              currentTime);
        return;
    }
    ++this->sampleCount;
}

void DeviceFleet::queueBatch(const size_t deviceIndex, const std::chrono::milliseconds currentTime)
{
    // batch takes the next sequence of the device
    SimulatedDevice &simulatedDevice = this->simulatedDevices.at(deviceIndex);
    ++simulatedDevice.batchSequence;

    // build the batch in its layout
    std::vector<uint8_t> body;
    FleetDefinitions::FleetMessageType fleetMessageType = FleetDefinitions::FleetMessageType::UNKNOWN;
    if (this->deviceFleetConfiguration.batchLayoutType == FleetDefinitions::BatchLayoutType::ROW) {
        const FleetMessages::RowBatch rowBatch(simulatedDevice.deviceName,
                                               simulatedDevice.batchSequence,
                                               simulatedDevice.batchSamples);
        fleetMessageType = FleetDefinitions::FleetMessageType::ROW_BATCH;
        body = rowBatch.getBytes();
    } else {
        const FleetMessages::ColumnBatch columnBatch(simulatedDevice.deviceName,
                                                     simulatedDevice.batchSequence,
                                                     simulatedDevice.batchSamples,
                                                     this->deviceFleetConfiguration.numberType);
        fleetMessageType = FleetDefinitions::FleetMessageType::COLUMN_BATCH;
        body = columnBatch.getBytes();
    }
    simulatedDevice.batchSamples.clear();
    const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(fleetMessageType),
                                      simulatedDevice.batchSequence,
                                      this->getClock().getWallTime(),
                                      body);

    // batch waits for the PUSH of its proxy node
    PendingBatch pendingBatch;
    pendingBatch.deviceName = simulatedDevice.deviceName;
    pendingBatch.deviceIndex = deviceIndex;
    pendingBatch.batchSequence = simulatedDevice.batchSequence;
    pendingBatch.envelopeBytes = envelope.getBytes();
    pendingBatch.firstAttemptTime = currentTime;
    pendingBatch.nextAttemptTime = currentTime;

    // a fleet that fell behind closes several batches in one round, the waiting ones leave before one is given up
    if (simulatedDevice.pendingBatchCount >= FleetSettings::MAXIMUM_PENDING_BATCH_COUNT) {
        this->sendPendingBatches(currentTime);
    }

    // a batch that can not be built or does not fit the pending batches of the device is given up at once
    if (body.empty() || !envelope.getValid()
        || simulatedDevice.pendingBatchCount >= FleetSettings::MAXIMUM_PENDING_BATCH_COUNT) {
        this->giveUpBatch(pendingBatch, Definitions::RequestStatusType::CANCELLED, currentTime);
        return;
    }
    const size_t channelIndex = this->deviceFleetConfiguration.keyDirectory.empty()
                                    ? simulatedDevice.shardIndex
                                    : deviceIndex;
    this->pendingBatches.at(channelIndex).push_back(pendingBatch);
    ++simulatedDevice.pendingBatchCount;
}

void DeviceFleet::sendPendingBatches(const std::chrono::milliseconds currentTime)
{
    // every channel sends its batches in their order
    for (size_t channelIndex = 0; channelIndex < this->pendingBatches.size(); ++channelIndex) {
        std::deque<PendingBatch> &channelBatches = this->pendingBatches.at(channelIndex);
        Socket::Socket &durableSocket = *this->durableSockets.at(channelIndex);
        while (!channelBatches.empty() && channelBatches.front().nextAttemptTime <= currentTime) {
            // the node takes the first batch without blocking, the device name frame and the envelope frame
            std::vector<zmq::message_t> frames;
            frames.emplace_back(channelBatches.front().deviceName.data(),
                                channelBatches.front().deviceName.size());
            frames.emplace_back(channelBatches.front().envelopeBytes.data(),
                                channelBatches.front().envelopeBytes.size());
            if (durableSocket.send(frames, true) == Definitions::SocketStatusType::SENT) {
                --this->simulatedDevices.at(channelBatches.front().deviceIndex).pendingBatchCount;
                ++this->batchCount;
                channelBatches.pop_front();
                continue;
            }

            // the socket refuses, so every batch whose time came counts a refused attempt
            std::for_each(channelBatches.begin(),
                          channelBatches.end(),
                          [this, currentTime](PendingBatch &pendingBatch) {
                              // a batch that waits for its delay keeps waiting
                              if (pendingBatch.nextAttemptTime > currentTime) {
                                  return;
                              }

                              // a batch with a retry left waits for the delay of the policy
                              ++pendingBatch.attemptCount;
                              const uint32_t failedAttempt = pendingBatch.attemptCount - 1;
                              if (!this->retryPolicy.getExhausted(failedAttempt)) {
                                  pendingBatch.nextAttemptTime = currentTime
                                                                 + this->retryPolicy.getDelay(
                                                                     failedAttempt);
                                  return;
                              }

                              // a batch without a retry is given up
                              this->giveUpBatch(pendingBatch,
                                                Definitions::RequestStatusType::EXHAUSTED,
                                                currentTime);
                              --this->simulatedDevices.at(pendingBatch.deviceIndex).pendingBatchCount;
                          });
            channelBatches.erase(std::remove_if(channelBatches.begin(),
                                                channelBatches.end(),
                                                [this](const PendingBatch &pendingBatch) {
                                                    return pendingBatch.attemptCount > 0
                                                           && this->retryPolicy.getExhausted(
                                                               pendingBatch.attemptCount - 1);
                                                }),
                                 channelBatches.end());
            break;
        }
    }
}

void DeviceFleet::giveUpBatch(const PendingBatch &pendingBatch,
                              const Definitions::RequestStatusType requestStatusType,
                              const std::chrono::milliseconds currentTime)
{
    // report of the batch with the endpoint of its node
    const SimulatedDevice &simulatedDevice = this->simulatedDevices.at(pendingBatch.deviceIndex);
    RetryReport::RetryReport retryReport;
    retryReport.requestId = pendingBatch.batchSequence;
    retryReport.attemptCount = pendingBatch.attemptCount;
    retryReport.waitedTime = currentTime - pendingBatch.firstAttemptTime;
    retryReport.firstAttemptTime = pendingBatch.firstAttemptTime;
    retryReport.lastAttemptTime = currentTime;
    retryReport.lastRequestStatusType = requestStatusType;
    if (!this->deviceFleetConfiguration.durableEndpoints.empty()) {
        retryReport.endpoints.push_back(
            this->deviceFleetConfiguration.durableEndpoints.at(simulatedDevice.shardIndex));
    }
    const std::string retryReportText = pendingBatch.deviceName + " batch "
                                        + std::to_string(pendingBatch.batchSequence) + ": "
                                        + RetryReport::getRetryReportText(retryReport);

    // count the batch and keep its report
    ++this->givenUpBatchCount;
    {
        const std::lock_guard<std::mutex> locker(this->stateMutex);
        this->lastRetryReportText = retryReportText;
    }

    // warn at most once a batch period
    if (this->lastBatchWarningTime != std::chrono::milliseconds::zero()
        && currentTime - this->lastBatchWarningTime < FleetSettings::BATCH_PERIOD_MSEC) {
        ++this->suppressedBatchWarningCount;
        return;
    }

    // warn the user
    const std::string suppressedText = this->suppressedBatchWarningCount == 0
                                           ? std::string()
                                           : ", "
                                                 + std::to_string(this->suppressedBatchWarningCount)
                                                 + " more batches given up since the last warning";
    const std::string warningMessage = "Device fleet " + this->getName() + " gave up "
                                       + retryReportText + suppressedText;
    Utils::logWarning(warningMessage);
    this->lastBatchWarningTime = currentTime;
    this->suppressedBatchWarningCount = 0;
}

void DeviceFleet::sendPresence(const size_t deviceIndex,
                               const FleetDefinitions::PresenceStateType presenceStateType,
                               const std::chrono::milliseconds currentTime)
{
    // presence carries the firmware, the rate and the time to live of the device
    SimulatedDevice &simulatedDevice = this->simulatedDevices.at(deviceIndex);
    const FleetMessages::PresenceUpdate presenceUpdate(simulatedDevice.deviceName,
                                                       presenceStateType,
                                                       simulatedDevice.firmwareVersion,
                                                       simulatedDevice.sampleRate,
                                                       FleetSettings::PRESENCE_TIME_TO_LIVE_MSEC);
    ++simulatedDevice.presenceSequence;
    const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                          FleetDefinitions::FleetMessageType::PRESENCE_UPDATE),
                                      simulatedDevice.presenceSequence,
                                      this->getClock().getWallTime(),
                                      presenceUpdate.getBytes());

    // registry takes the update without blocking, the next renewal repairs a refused one
    std::vector<zmq::message_t> frames;
    frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
    const Definitions::SocketStatusType socketStatusType = this->presenceSocket->send(frames, true);
    if (socketStatusType != Definitions::SocketStatusType::SENT) {
        this->warnRefusedSend("Device fleet " + this->getName() + " can not send the presence of "
                                  + simulatedDevice.deviceName + ": "
                                  + std::string(Definitions::fromSocketStatusType(socketStatusType)),
                              currentTime);
    }
}

void DeviceFleet::sendDuePresence(const std::chrono::milliseconds currentTime)
{
    // renew the presence of every device whose time came, the jitter keeps the renewals spread
    while (!this->presenceTimes.empty() && this->presenceTimes.cbegin()->first <= currentTime) {
        const size_t deviceIndex = this->presenceTimes.cbegin()->second;
        SimulatedDevice &simulatedDevice = this->simulatedDevices.at(deviceIndex);
        this->sendPresence(deviceIndex, FleetDefinitions::PresenceStateType::ONLINE, currentTime);
        setScheduledTime(this->presenceTimes,
                         simulatedDevice.nextPresenceTime,
                         deviceIndex,
                         currentTime
                             + getJitteredPeriod(this->spreadGenerator,
                                                 FleetSettings::PRESENCE_RENEW_PERIOD_MSEC));
    }
}

void DeviceFleet::updateBurstsAndDropouts(const std::chrono::milliseconds currentTime)
{
    // take the dropouts that another thread asked for
    std::vector<std::pair<size_t, std::chrono::milliseconds>> myRequestedDropouts;
    {
        const std::lock_guard<std::mutex> locker(this->stateMutex);
        myRequestedDropouts.swap(this->requestedDropouts);
    }

    // start them, a device in a dropout only waits longer
    std::for_each(myRequestedDropouts.cbegin(),
                  myRequestedDropouts.cend(),
                  [this, currentTime](
                      const std::pair<size_t, std::chrono::milliseconds> &requestedDropout) {
                      this->startDropout(requestedDropout.first,
                                         currentTime,
                                         requestedDropout.second);
                  });
}

void DeviceFleet::startDropout(const size_t deviceIndex,
                               const std::chrono::milliseconds startTime,
                               const std::chrono::milliseconds duration)
{
    // the device stays silent until the end of the dropout, a running dropout only grows
    SimulatedDevice &simulatedDevice = this->simulatedDevices.at(deviceIndex);
    const std::chrono::milliseconds dropoutEndTime
        = std::max(startTime + std::max(duration, std::chrono::milliseconds(1)),
                   simulatedDevice.dropoutEndTime);
    if (simulatedDevice.dropoutEndTime == std::chrono::milliseconds::zero()) {
        ++this->dropoutCount;
    }
    simulatedDevice.dropoutEndTime = dropoutEndTime;

    // the round at the end of the dropout brings the device back, it sends nothing before
    setScheduledTime(this->sampleTimes, simulatedDevice.nextSampleTime, deviceIndex, dropoutEndTime);
    removeScheduledTime(this->presenceTimes, simulatedDevice.nextPresenceTime, deviceIndex);
    removeScheduledTime(this->statusTimes, simulatedDevice.nextStatusTime, deviceIndex);

    // the transfer of the device stops and resumes from its first unconfirmed chunk
    if (this->activeRolloutIndexes.count(deviceIndex) > 0) {
        DeviceRollout &deviceRollout = this->deviceRollouts.at(deviceIndex);
        deviceRollout.firmwareDownloader->onDropout();
        this->cancelRolloutRequests(deviceIndex);
        deviceRollout.unsentChunkIndexes.clear();
    }
}

void DeviceFleet::endDropout(const size_t deviceIndex, const std::chrono::milliseconds currentTime)
{
    // the device is back
    SimulatedDevice &simulatedDevice = this->simulatedDevices.at(deviceIndex);
    simulatedDevice.dropoutEndTime = std::chrono::milliseconds::zero();
    --this->dropoutCount;

    // the registry hears of the device at once and the renewals start again
    if (this->presenceSocket != nullptr) {
        this->sendPresence(deviceIndex, FleetDefinitions::PresenceStateType::ONLINE, currentTime);
        setScheduledTime(this->presenceTimes,
                         simulatedDevice.nextPresenceTime,
                         deviceIndex,
                         currentTime + FleetSettings::PRESENCE_RENEW_PERIOD_MSEC);
    }

    // an idle device reports its state again
    if (this->rolloutClient != nullptr && this->activeRolloutIndexes.count(deviceIndex) == 0) {
        setScheduledTime(this->statusTimes,
                         simulatedDevice.nextStatusTime,
                         deviceIndex,
                         this->getSpreadTime(currentTime,
                                             FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC));
    }
}

void DeviceFleet::onReceivedAnnouncement(std::vector<zmq::message_t> &frames,
                                         const std::chrono::milliseconds currentTime)
{
    // announcement must be a topic and an envelope
    if (frames.size() != 2) {
        return;
    }
    const std::string topic(static_cast<const char *>(frames.at(0).data()), frames.at(0).size());
    const Envelope::Envelope envelope(static_cast<const uint8_t *>(frames.at(1).data()),
                                      frames.at(1).size());
    if (!envelope.getValid()
        || envelope.getMessageType()
               != FleetDefinitions::fromFleetMessageType(
                   FleetDefinitions::FleetMessageType::MANIFEST)
        || topic.compare(0,
                         FleetSettings::ROLLOUT_TOPIC_PREFIX.size(),
                         FleetSettings::ROLLOUT_TOPIC_PREFIX)
               != 0) {
        return;
    }

    // manifest must decode
    const FleetMessages::Manifest manifest(envelope.getBody().data(), envelope.getBody().size());
    if (!manifest.getValid()) {
        // warn the user
        const std::string warningMessage = "Device fleet " + this->getName()
                                           + " dropped a manifest on " + topic + ": "
                                           + std::string(Definitions::getMessageStatusTypeText(
                                               manifest.getMessageStatusType()));
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // site must be one of the fleet
    const std::map<std::string, std::pair<size_t, size_t>>::const_iterator iterator
        = this->siteDeviceRanges.find(topic.substr(FleetSettings::ROLLOUT_TOPIC_PREFIX.size()));
    if (iterator == this->siteDeviceRanges.cend()) {
        return;
    }

    // every device of the site that is not in a dropout takes the manifest
    const size_t firstIndex = iterator->second.first;
    for (size_t deviceIndex = firstIndex; deviceIndex < firstIndex + iterator->second.second;
         ++deviceIndex) {
        if (this->simulatedDevices.at(deviceIndex).dropoutEndTime
            == std::chrono::milliseconds::zero()) {
            this->takeManifest(deviceIndex, manifest, currentTime);
        }
    }
}

void DeviceFleet::takeManifest(const size_t deviceIndex,
                               const FleetMessages::Manifest &manifest,
                               const std::chrono::milliseconds currentTime)
{
    // the first manifest of a device creates its downloader
    SimulatedDevice &simulatedDevice = this->simulatedDevices.at(deviceIndex);
    DeviceRollout &deviceRollout = this->deviceRollouts[deviceIndex];
    if (deviceRollout.firmwareDownloader == nullptr) {
        deviceRollout.firmwareDownloader.reset(
            new FirmwareDownloader::FirmwareDownloader(simulatedDevice.deviceName,
                                                       simulatedDevice.firmwareVersion,
                                                       FleetSettings::CREDIT_WINDOW));
    }

    // manifest must start a newer rollout of a newer image
    if (!deviceRollout.firmwareDownloader->onReceivedManifest(manifest)) {
        return;
    }

    // requests of an earlier rollout are forgotten
    this->cancelRolloutRequests(deviceIndex);
    deviceRollout.unsentChunkIndexes.clear();
    deviceRollout.busyAttemptCount = 0;
    deviceRollout.nextRequestTime = std::chrono::milliseconds::zero();
    deviceRollout.finalStatusSent = false;

    // the download runs and the device stops its IDLE statuses
    this->activeRolloutIndexes.insert(deviceIndex);
    removeScheduledTime(this->statusTimes, simulatedDevice.nextStatusTime, deviceIndex);
    this->updateRolloutState(deviceIndex, currentTime);
}

void DeviceFleet::driveDownloads(const std::chrono::milliseconds currentTime)
{
    // a device may leave the set while it is driven
    const std::vector<size_t> activeIndexes(this->activeRolloutIndexes.cbegin(),
                                            this->activeRolloutIndexes.cend());
    std::for_each(activeIndexes.cbegin(),
                  activeIndexes.cend(),
                  [this, currentTime](const size_t deviceIndex) {
                      this->driveDownload(deviceIndex, currentTime);
                  });
}

void DeviceFleet::driveDownload(const size_t deviceIndex,
                                const std::chrono::milliseconds currentTime)
{
    // a device in a dropout or in its backoff waits
    SimulatedDevice &simulatedDevice = this->simulatedDevices.at(deviceIndex);
    DeviceRollout &deviceRollout = this->deviceRollouts.at(deviceIndex);
    if (simulatedDevice.dropoutEndTime != std::chrono::milliseconds::zero()
        || currentTime < deviceRollout.nextRequestTime) {
        return;
    }

    // an ended download reports its end once and the device is idle again
    FirmwareDownloader::FirmwareDownloader &firmwareDownloader = *deviceRollout.firmwareDownloader;
    const FleetDefinitions::RolloutStateType rolloutStateType = firmwareDownloader
                                                                    .getRolloutStateType();
    if (rolloutStateType == FleetDefinitions::RolloutStateType::ACTIVATED
        || rolloutStateType == FleetDefinitions::RolloutStateType::FAILED) {
        RolloutRequest rolloutRequest;
        rolloutRequest.deviceIndex = deviceIndex;
        rolloutRequest.fleetMessageType = FleetDefinitions::FleetMessageType::ROLLOUT_STATUS;
        rolloutRequest.finalStatus = true;
        rolloutRequest.sentTime = currentTime;
        if (!this->sendRolloutRequest(deviceIndex,
                                      rolloutRequest,
                                      firmwareDownloader.getRolloutStatus().getBytes())) {
            return;
        }
        deviceRollout.finalStatusSent = true;
        this->activeRolloutIndexes.erase(deviceIndex);
        setScheduledTime(this->statusTimes,
                         simulatedDevice.nextStatusTime,
                         deviceIndex,
                         currentTime + FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC);
        return;
    }

    // chunks that waited for room in the client go first
    while (!deviceRollout.unsentChunkIndexes.empty()) {
        if (!this->sendChunkRequest(deviceIndex,
                                    deviceRollout.unsentChunkIndexes.front(),
                                    currentTime)) {
            return;
        }
        deviceRollout.unsentChunkIndexes.erase(deviceRollout.unsentChunkIndexes.begin());
    }

    // the downloader names the next chunks within its credit window
    if (this->rolloutClient->getPendingCount() >= Settings::MaximumPendingRequests) {
        return;
    }
    const std::vector<uint32_t> chunkIndexes = firmwareDownloader.getChunkRequests();
    std::for_each(chunkIndexes.cbegin(),
                  chunkIndexes.cend(),
                  [this, deviceIndex, currentTime, &deviceRollout](const uint32_t chunkIndex) {
                      // a chunk without room waits for the next maintenance
                      if (!deviceRollout.unsentChunkIndexes.empty()
                          || !this->sendChunkRequest(deviceIndex, chunkIndex, currentTime)) {
                          deviceRollout.unsentChunkIndexes.push_back(chunkIndex);
                      }
                  });
    this->updateRolloutState(deviceIndex, currentTime);
}

bool DeviceFleet::sendChunkRequest(const size_t deviceIndex,
                                   const uint32_t chunkIndex,
                                   const std::chrono::milliseconds currentTime)
{
    // request carries the confirmed count of the device, its credit grant
    const FirmwareDownloader::FirmwareDownloader &firmwareDownloader
        = *this->deviceRollouts.at(deviceIndex).firmwareDownloader;
    const FleetMessages::ChunkRequest chunkRequest(firmwareDownloader.getRolloutId(),
                                                   this->simulatedDevices.at(deviceIndex).deviceName,
                                                   chunkIndex,
                                                   firmwareDownloader.getConfirmedChunkCount());
    RolloutRequest rolloutRequest;
    rolloutRequest.deviceIndex = deviceIndex;
    rolloutRequest.chunkIndex = chunkIndex;
    rolloutRequest.fleetMessageType = FleetDefinitions::FleetMessageType::CHUNK_REQUEST;
    rolloutRequest.sentTime = currentTime;

    // expose whether the client took the request
    return this->sendRolloutRequest(deviceIndex, rolloutRequest, chunkRequest.getBytes());
}

bool DeviceFleet::sendRolloutRequest(const size_t deviceIndex,
                                     const RolloutRequest &rolloutRequest,
                                     const std::vector<uint8_t> &body)
{
    // client must be open and have room for the request
    if (this->rolloutClient == nullptr || !this->rolloutClient->getSocket().getOpened()
        || this->rolloutClient->getPendingCount() >= Settings::MaximumPendingRequests) {
        return false;
    }

    // client must take the request
    uint64_t requestId = 0;
    if (this->rolloutClient->sendRequest(FleetDefinitions::fromFleetMessageType(
                                             rolloutRequest.fleetMessageType),
                                         body,
                                         requestId)
        != Definitions::RequestStatusType::UNKNOWN) {
        return false;
    }

    // remember the request and its device
    this->rolloutRequests.emplace(requestId, rolloutRequest);
    const std::map<size_t, DeviceRollout>::iterator iterator = this->deviceRollouts.find(
        deviceIndex);
    if (iterator != this->deviceRollouts.end()) {
        iterator->second.requestIds.insert(requestId);
    }

    // request sent successfully
    return true;
}

void DeviceFleet::sendDueStatuses(const std::chrono::milliseconds currentTime)
{
    // half of the room of the client is for the statuses, the chunks keep the rest
    static constexpr size_t statusShare = 2;
    const size_t maximumStatusCount = std::max(Settings::MaximumPendingRequests / statusShare,
                                               static_cast<size_t>(1));

    // report IDLE for every device whose time came
    while (!this->statusTimes.empty() && this->statusTimes.cbegin()->first <= currentTime) {
        const size_t deviceIndex = this->statusTimes.cbegin()->second;
        SimulatedDevice &simulatedDevice = this->simulatedDevices.at(deviceIndex);
        if (this->rolloutClient->getPendingCount() < maximumStatusCount) {
            const FleetMessages::RolloutStatus rolloutStatus(0,
                                                             simulatedDevice.deviceName,
                                                             FleetDefinitions::RolloutStateType::IDLE,
                                                             simulatedDevice.firmwareVersion,
                                                             0,
                                                             0,
                                                             std::string());
            RolloutRequest rolloutRequest;
            rolloutRequest.deviceIndex = deviceIndex;
            rolloutRequest.fleetMessageType = FleetDefinitions::FleetMessageType::ROLLOUT_STATUS;
            rolloutRequest.sentTime = currentTime;
            [[maybe_unused]] const bool sent = this->sendRolloutRequest(deviceIndex,
                                                                        rolloutRequest,
                                                                        rolloutStatus.getBytes());
        }

        // a status without room waits for the next period like a sent one
        setScheduledTime(this->statusTimes,
                         simulatedDevice.nextStatusTime,
                         deviceIndex,
                         currentTime
                             + getJitteredPeriod(this->spreadGenerator,
                                                 FleetSettings::ROLLOUT_STATUS_PERIOD_MSEC));
    }
}

void DeviceFleet::cancelLateStatuses(const std::chrono::milliseconds currentTime)
{
    // an IDLE status ends one poll before the timeout of the client, so it is never sent again
    static constexpr std::chrono::milliseconds statusAnswerTimeout = Settings::REQUEST_TIMEOUT_MSEC
                                                                     - Settings::POLL_PERIOD_MSEC;
    std::vector<uint64_t> lateRequestIds;
    std::for_each(this->rolloutRequests.cbegin(),
                  this->rolloutRequests.cend(),
                  [currentTime, &lateRequestIds](
                      const std::pair<const uint64_t, RolloutRequest> &rolloutRequest) {
                      // only an IDLE status past its answer timeout
                      if (rolloutRequest.second.fleetMessageType
                              == FleetDefinitions::FleetMessageType::ROLLOUT_STATUS
                          && !rolloutRequest.second.finalStatus
                          && currentTime - rolloutRequest.second.sentTime >= statusAnswerTimeout) {
                          lateRequestIds.push_back(rolloutRequest.first);
                      }
                  });

    // forget them without a report
    std::for_each(lateRequestIds.cbegin(), lateRequestIds.cend(), [this](const uint64_t requestId) {
        [[maybe_unused]] const bool cancelled = this->rolloutClient->cancelRequest(requestId);
        this->rolloutRequests.erase(requestId);
    });
}

void DeviceFleet::onReceivedRolloutRefusal(const RolloutRequest &rolloutRequest,
                                           const std::vector<uint8_t> &body,
                                           const std::chrono::milliseconds currentTime)
{
    // an IDLE status needs no answer
    const size_t deviceIndex = rolloutRequest.deviceIndex;
    const std::map<size_t, DeviceRollout>::iterator iterator = this->deviceRollouts.find(
        deviceIndex);
    if ((rolloutRequest.fleetMessageType == FleetDefinitions::FleetMessageType::ROLLOUT_STATUS
         && !rolloutRequest.finalStatus)
        || iterator == this->deviceRollouts.end()) {
        return;
    }

    // refusal names its status
    const ControlMessages::ErrorResponse errorResponse(body.data(), body.size());
    const Definitions::MessageStatusType refusedMessageStatusType
        = errorResponse.getValid() ? errorResponse.getRefusedMessageStatusType()
                                   : Definitions::MessageStatusType::UNKNOWN;
    DeviceRollout &deviceRollout = iterator->second;
    const bool chunkRequest = rolloutRequest.fleetMessageType
                              == FleetDefinitions::FleetMessageType::CHUNK_REQUEST;
    const std::string requestText = chunkRequest
                                        ? "chunk " + std::to_string(rolloutRequest.chunkIndex)
                                        : std::string("final status");

    // another refusal than BUSY fails the download
    if (refusedMessageStatusType != Definitions::MessageStatusType::BUSY) {
        if (chunkRequest) {
            this->failDownload(deviceIndex,
                               requestText + " refused: "
                                   + std::string(Definitions::getMessageStatusTypeText(
                                       refusedMessageStatusType)),
                               currentTime);
        }
        return;
    }

    // BUSY starts one backoff of the device for all its refused requests
    if (currentTime >= deviceRollout.nextRequestTime) {
        ++deviceRollout.busyAttemptCount;
        const uint32_t failedAttempt = deviceRollout.busyAttemptCount - 1;
        if (this->rolloutRetryPolicy.getExhausted(failedAttempt)) {
            if (chunkRequest) {
                this->failDownload(deviceIndex,
                                   requestText + " still busy after "
                                       + std::to_string(deviceRollout.busyAttemptCount)
                                       + " attempts",
                                   currentTime);
            }
            return;
        }
        deviceRollout.nextRequestTime = currentTime
                                        + this->rolloutRetryPolicy.getDelay(failedAttempt);
    }

    // the refused chunk goes out again in its order, a refused final status is sent again
    if (chunkRequest) {
        std::vector<uint32_t> &unsentChunkIndexes = deviceRollout.unsentChunkIndexes;
        unsentChunkIndexes.insert(std::upper_bound(unsentChunkIndexes.begin(),
                                                   unsentChunkIndexes.end(),
                                                   rolloutRequest.chunkIndex),
                                  rolloutRequest.chunkIndex);
        return;
    }
    this->activeRolloutIndexes.insert(deviceIndex);
    removeScheduledTime(this->statusTimes,
                        this->simulatedDevices.at(deviceIndex).nextStatusTime,
                        deviceIndex);
}

void DeviceFleet::failDownload(const size_t deviceIndex,
                               const std::string &detail,
                               const std::chrono::milliseconds currentTime)
{
    // the downloader fails with the detail and the requests of the device are forgotten
    DeviceRollout &deviceRollout = this->deviceRollouts.at(deviceIndex);
    deviceRollout.firmwareDownloader->onRetryExhausted(detail);
    this->cancelRolloutRequests(deviceIndex);
    deviceRollout.unsentChunkIndexes.clear();
    this->updateRolloutState(deviceIndex, currentTime);
}

void DeviceFleet::cancelRolloutRequests(const size_t deviceIndex)
{
    // device must have requests in flight
    const std::map<size_t, DeviceRollout>::iterator iterator = this->deviceRollouts.find(
        deviceIndex);
    if (iterator == this->deviceRollouts.end()) {
        return;
    }

    // forget every request of the device, a late answer is dropped by the client
    std::set<uint64_t> &requestIds = iterator->second.requestIds;
    std::for_each(requestIds.cbegin(), requestIds.cend(), [this](const uint64_t requestId) {
        if (this->rolloutClient != nullptr) {
            [[maybe_unused]] const bool cancelled = this->rolloutClient->cancelRequest(requestId);
        }
        this->rolloutRequests.erase(requestId);
    });
    requestIds.clear();
}

void DeviceFleet::updateRolloutState(const size_t deviceIndex,
                                     const std::chrono::milliseconds currentTime)
{
    // an activated image is the firmware of the device from now on
    SimulatedDevice &simulatedDevice = this->simulatedDevices.at(deviceIndex);
    const FirmwareDownloader::FirmwareDownloader &firmwareDownloader
        = *this->deviceRollouts.at(deviceIndex).firmwareDownloader;
    const FleetDefinitions::RolloutStateType rolloutStateType = firmwareDownloader
                                                                    .getRolloutStateType();
    if (rolloutStateType == FleetDefinitions::RolloutStateType::ACTIVATED
        && simulatedDevice.firmwareVersion != firmwareDownloader.getFirmwareVersion()) {
        simulatedDevice.firmwareVersion = firmwareDownloader.getFirmwareVersion();

        // the registry learns the new firmware at once
        if (this->presenceSocket != nullptr
            && simulatedDevice.dropoutEndTime == std::chrono::milliseconds::zero()) {
            this->sendPresence(deviceIndex,
                               FleetDefinitions::PresenceStateType::ONLINE,
                               currentTime);
        }
    }

    // other threads read the state and the firmware
    const std::lock_guard<std::mutex> locker(this->stateMutex);
    this->rolloutStateTypes.at(deviceIndex) = rolloutStateType;
    this->firmwareVersions.at(deviceIndex) = simulatedDevice.firmwareVersion;
}

void DeviceFleet::warnRefusedSend(const std::string &warningMessage,
                                  const std::chrono::milliseconds currentTime)
{
    // warn at most once a batch period
    if (this->lastSendWarningTime != std::chrono::milliseconds::zero()
        && currentTime - this->lastSendWarningTime < FleetSettings::BATCH_PERIOD_MSEC) {
        ++this->suppressedSendWarningCount;
        return;
    }

    // warn the user
    const std::string suppressedText = this->suppressedSendWarningCount == 0
                                           ? std::string()
                                           : ", " + std::to_string(this->suppressedSendWarningCount)
                                                 + " more refusals since the last warning";
    Utils::logWarning(warningMessage + suppressedText);
    this->lastSendWarningTime = currentTime;
    this->suppressedSendWarningCount = 0;
}

DeviceCommandClient::DeviceCommandClient(Context::Context &context,
                                         const Clock::Clock &clock,
                                         const std::string &commandEndpoint,
                                         const uint32_t seed)
    : RequestHandler::RequestHandler()
    , clock(clock)
    , requestClient(context,
                    clock,
                    *this,
                    "fleet-command-client",
                    std::vector<std::string>(1, commandEndpoint),
                    seed)
    , requestId(0)
    , requestStatusType(Definitions::RequestStatusType::UNKNOWN)
    , responseBody()
    , refusedMessageStatusType(Definitions::MessageStatusType::UNKNOWN)
    , retryReportText()
{}

DeviceCommandClient::~DeviceCommandClient()
{
    // close the socket while the handler still exists
    this->requestClient.close();
}

Definitions::SocketStatusType DeviceCommandClient::open()
{
    // connect the client
    return this->requestClient.open();
}

Definitions::RequestStatusType DeviceCommandClient::sendDeviceCommand(
    const FleetMessages::DeviceCommandRequest &deviceCommandRequest,
    std::vector<uint8_t> &commandResponseBody)
{
    // forget the outcome of an earlier command
    this->requestStatusType = Definitions::RequestStatusType::UNKNOWN;
    this->responseBody.clear();
    this->refusedMessageStatusType = Definitions::MessageStatusType::UNKNOWN;
    this->retryReportText.clear();

    // command must be valid
    if (!deviceCommandRequest.getValid()) {
        this->refusedMessageStatusType = deviceCommandRequest.getMessageStatusType();
        return Definitions::RequestStatusType::REJECTED;
    }

    // client must take the command
    const Definitions::RequestStatusType sentStatusType = this->requestClient.sendRequest(
        FleetDefinitions::fromFleetMessageType(
            FleetDefinitions::FleetMessageType::DEVICE_COMMAND_REQUEST),
        deviceCommandRequest.getBytes(),
        this->requestId);
    if (sentStatusType != Definitions::RequestStatusType::UNKNOWN) {
        return sentStatusType;
    }

    // wait for the outcome, the client sends the command again and reports on its own
    while (this->requestStatusType == Definitions::RequestStatusType::UNKNOWN) {
        // a stop of the process ends the wait
        if (!Utils::getRunning()) {
            [[maybe_unused]] const bool cancelled = this->requestClient.cancelRequest(
                this->requestId);
            return Definitions::RequestStatusType::CANCELLED;
        }

        // wait one poll period for the answer
        Poller::Poller poller;
        const size_t socketIndex = poller.add(this->requestClient.getSocket(),
                                              Poller::PollEventType::READABLE);
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(
            Settings::POLL_PERIOD_MSEC);

        // hand every waiting message to the client
        if (poller.getReadable(socketIndex)) {
            std::vector<zmq::message_t> frames;
            while (this->requestClient.getSocket().receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                    = this->requestClient.onReceivedMessage(frames);
            }
        }

        // let the client send again or report
        this->requestClient.maintain(this->clock.getTime());
    }

    // expose the outcome
    commandResponseBody = this->responseBody;
    return this->requestStatusType;
}

void DeviceCommandClient::close()
{
    // close the client
    this->requestClient.close();
}

Definitions::MessageStatusType DeviceCommandClient::getRefusedMessageStatusType() const
{
    // expose the refused status
    return this->refusedMessageStatusType;
}

std::string DeviceCommandClient::getRetryReportText() const
{
    // expose the retry report text
    return this->retryReportText;
}

void DeviceCommandClient::onReceivedResponse(const uint64_t receivedRequestId,
                                             const uint16_t messageType,
                                             const std::vector<uint8_t> &body)
{
    // response must belong to the command in flight
    if (receivedRequestId != this->requestId) {
        return;
    }

    // a refusal names its status
    if (messageType == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE)) {
        const ControlMessages::ErrorResponse errorResponse(body.data(), body.size());
        this->refusedMessageStatusType = errorResponse.getValid()
                                             ? errorResponse.getRefusedMessageStatusType()
                                             : Definitions::MessageStatusType::UNKNOWN;
        this->requestStatusType = Definitions::RequestStatusType::REJECTED;
        return;
    }

    // keep the answer
    this->responseBody = body;
    this->requestStatusType = Definitions::RequestStatusType::ANSWERED;
}

void DeviceCommandClient::onReceivedRetryReport(const RetryReport::RetryReport &retryReport)
{
    // report must belong to the command in flight
    if (retryReport.requestId != this->requestId) {
        return;
    }

    // keep the report, a report always ends the wait
    this->retryReportText = RetryReport::getRetryReportText(retryReport);
    this->requestStatusType = retryReport.lastRequestStatusType
                                      == Definitions::RequestStatusType::UNKNOWN
                                  ? Definitions::RequestStatusType::EXHAUSTED
                                  : retryReport.lastRequestStatusType;
}

} // namespace netcom::DeviceFleet
