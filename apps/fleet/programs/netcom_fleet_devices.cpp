#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/Envelope.h"
#include "../../../transport/include/Context.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../../common/include/TextTable.h"
#include "../include/DeviceFleet.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetMessages.h"
#include "../include/FleetSettings.h"

/*
 * Add the options of the program to its command line.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the program with its parsed command line and get its exit code.
 */
[[nodiscard]] int run(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Send a rate command to a running fleet, print the answer and get the exit code.
 * The arguments are control DEVICE rate N to set the rate, or control DEVICE rate to read it.
 */
[[nodiscard]] int runControl(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Print the bytes per sample of the live sample, the row, map and JSON forms and the columns of every number type.
 * The batch is one batch period of one device with the seeded values of the fleet, nothing goes on the network.
 */
void printSizes(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the fleet until a stop or the end of its duration and print its counters.
 */
[[nodiscard]] int runFleet(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Get the configuration of the fleet from the options.
 * The default bind endpoint applies to a plain fleet with one proxy node only, a given one is always taken.
 */
[[nodiscard]] netcom::DeviceFleet::DeviceFleetConfiguration getDeviceFleetConfiguration(
    const netcom::CommandLine::CommandLine &commandLine);

/*
 * Get the endpoints of a comma separated list, an empty text has none.
 */
[[nodiscard]] std::vector<std::string> getEndpointList(const std::string &endpointsText);

/*
 * Get the number type of a --number value, auto gives UNKNOWN for the type of each sensor.
 */
[[nodiscard]] netcom::FleetDefinitions::NumberType getNumberTypeOfOption(
    const std::string &numberText);

/*
 * Get the samples of one batch period of one device with seeded values inside the range of every sensor.
 */
[[nodiscard]] std::vector<netcom::FleetMessages::SampleValue> getSizeSamples(
    size_t sensorCount, uint32_t sampleRate, uint32_t seed, std::chrono::milliseconds startTime);

/*
 * Get the bytes per sample of a size with two decimals, n/a for a form that can not hold the samples.
 */
[[nodiscard]] std::string getPerSampleText(size_t byteCount, size_t sampleCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_fleet_devices", versionText);
    addOptions(commandLine);
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // run the program
    return run(commandLine);
}

void addOptions(netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the control command of a running fleet stands outside the options
    static constexpr size_t maximumArgumentCount = 4;
    commandLine.setArguments("[control DEVICE rate N]", 0, maximumArgumentCount);

    // the simulated fleet
    commandLine.addNumberOption("--devices",
                                "N",
                                "simulated devices of the process",
                                FleetSettings::DEFAULT_DEVICE_COUNT,
                                1,
                                FleetSettings::MAXIMUM_DEVICE_COUNT);
    commandLine.addNumberOption("--sensors",
                                "N",
                                "sensors of every device",
                                FleetSettings::DEFAULT_SENSOR_COUNT,
                                1,
                                FleetSettings::MAXIMUM_SENSOR_COUNT);
    commandLine.addNumberOption("--sites",
                                "N",
                                "sites that the devices spread over",
                                FleetSettings::DEFAULT_SITE_COUNT,
                                1,
                                FleetSettings::MAXIMUM_SITE_COUNT);
    commandLine.addNumberOption("--first-site",
                                "N",
                                "number of the first site, so that several processes share a fleet",
                                1,
                                1,
                                FleetSettings::MAXIMUM_SITE_COUNT);
    commandLine.addNumberOption("--rate",
                                "N",
                                "samples per second of every sensor",
                                FleetSettings::DEFAULT_SAMPLE_RATE,
                                1,
                                FleetSettings::MAXIMUM_SAMPLE_RATE);
    commandLine.addNumberOption("--seed",
                                "N",
                                "seed of the jitter, the bursts and the dropouts",
                                1,
                                0,
                                UINT32_MAX);
    commandLine.addNumberOption("--burst-chance",
                                "N",
                                "chance of a burst per device and second in per mille",
                                FleetSettings::BURST_CHANCE_PER_MILLE,
                                0,
                                1000);
    commandLine.addNumberOption("--dropout-chance",
                                "N",
                                "chance of a dropout per device and second in per mille",
                                FleetSettings::DROPOUT_CHANCE_PER_MILLE,
                                0,
                                1000);
    commandLine.addTextOption("--firmware",
                              "VERSION",
                              "firmware version that every device starts with",
                              "1.0.0");

    // the live and durable paths
    commandLine.addTextOption(
        "--live",
        "ENDPOINTS",
        "ingest XSUB of every proxy node, comma separated, a device uses one by shard, "
        "empty for none",
        "tcp://127.0.0.1:" + std::to_string(FleetSettings::PROXY_INGEST_PORT));
    commandLine.addTextOption(
        "--bind",
        "ENDPOINT",
        "endpoint that the live PUB binds as well, for subscribers without a proxy, only "
        "with one proxy node, empty for none",
        "tcp://127.0.0.1:" + std::to_string(FleetSettings::DEVICES_LIVE_PORT));
    commandLine.addTextOption("--durable",
                              "ENDPOINTS",
                              "durable PULL of every proxy node, comma separated, empty for none",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::PROXY_DURABLE_INGEST_PORT));
    commandLine.addTextOption("--layout",
                              "LAYOUT",
                              "layout of the durable batches",
                              "column",
                              {"row", "column"});
    commandLine.addTextOption("--number",
                              "TYPE",
                              "number type of the columns, auto takes that of each sensor",
                              "auto",
                              {"auto", "float32", "float64", "int16", "int32"});
    commandLine.addFlag("--print-sizes",
                        "print the bytes per sample of every layout and number type, then run");

    // the registry, the commands and the rollout
    commandLine.addTextOption("--presence",
                              "ENDPOINT",
                              "presence PULL of the registry, empty for none",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::CACHE_PRESENCE_PORT));
    commandLine.addTextOption(
        "--command",
        "ENDPOINT",
        "endpoint that the command ROUTER binds, and that the control command connects to",
        "tcp://127.0.0.1:" + std::to_string(FleetSettings::DEVICES_COMMAND_PORT));
    commandLine.addTextOption("--rollout",
                              "ENDPOINT",
                              "ROUTER of the rollout server, empty for none",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::ADMIN_ROLLOUT_PORT));
    commandLine.addTextOption("--announce",
                              "ENDPOINT",
                              "public XPUB of the proxy for the manifests, empty for none",
                              "tcp://127.0.0.1:" + std::to_string(FleetSettings::PROXY_PUBLIC_PORT));

    // the secured mode
    commandLine.addTextOption(
        "--keys",
        "DIR",
        "key files of every device and the public key of the proxy, one socket and key "
        "per device",
        "");
    commandLine.addNumberOption("--duration",
                                "SECONDS",
                                "seconds to run, 0 until a stop",
                                0,
                                0,
                                UINT32_MAX);
    ProgramRunner::addControlOption(commandLine,
                                    "tcp://127.0.0.1:"
                                        + std::to_string(FleetSettings::DEVICES_CONTROL_PORT));
    commandLine.addNote("a control command sends a rate change to a running fleet, such as:");
    commandLine.addNote("  netcom_fleet_devices control site1.dev0007 rate 10");
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // a control command talks to a running fleet
    if (!commandLine.getArguments().empty()) {
        return runControl(commandLine);
    }

    // the sizes need no network, the fleet runs after them
    if (commandLine.getFlag("--print-sizes")) {
        printSizes(commandLine);
    }

    // run the fleet
    return runFleet(commandLine);
}

int runControl(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // arguments must be control DEVICE rate [N]
    static constexpr size_t readArgumentCount = 3;
    static constexpr size_t setArgumentCount = 4;
    const std::vector<std::string> &arguments = commandLine.getArguments();
    if ((arguments.size() != readArgumentCount && arguments.size() != setArgumentCount)
        || arguments.at(0) != "control" || arguments.at(2) != "rate") {
        return commandLine.refuse("the arguments must be control DEVICE rate [N]");
    }
    const std::string &deviceName = arguments.at(1);
    if (!FleetDefinitions::getDeviceNameValid(deviceName)) {
        return commandLine.refuse("the device name " + deviceName
                                  + " is not a name such as site1.dev0007");
    }
    uint32_t sampleRate = 0;
    if (arguments.size() == setArgumentCount && !Utils::parseUint32(arguments.at(3), sampleRate)) {
        return commandLine.refuse("the rate " + arguments.at(3) + " is not a number");
    }
    const FleetDefinitions::DeviceCommandType deviceCommandType
        = arguments.size() == setArgumentCount ? FleetDefinitions::DeviceCommandType::SET_RATE
                                               : FleetDefinitions::DeviceCommandType::GET_RATE;

    // one command with the bounded retries of the client, a Ctrl-C ends the wait
    Utils::installStopHandlers();
    HostClock::HostClock hostClock;
    Context::Context context;
    DeviceFleet::DeviceCommandClient deviceCommandClient(context,
                                                         hostClock,
                                                         commandLine.getText("--command"),
                                                         static_cast<uint32_t>(
                                                             commandLine.getNumber("--seed")));
    if (deviceCommandClient.open() != Definitions::SocketStatusType::CONNECTED) {
        Utils::printErrorLine("netcom_fleet_devices: can not connect to "
                              + commandLine.getText("--command"));
        return CommonSettings::FAILED_EXIT_CODE;
    }
    const FleetMessages::DeviceCommandRequest deviceCommandRequest(deviceName,
                                                                   deviceCommandType,
                                                                   sampleRate);
    std::vector<uint8_t> responseBody;
    const Definitions::RequestStatusType requestStatusType
        = deviceCommandClient.sendDeviceCommand(deviceCommandRequest, responseBody);
    deviceCommandClient.close();

    // a refusal of the channel names its status, an unanswered command its retry report
    if (requestStatusType == Definitions::RequestStatusType::REJECTED) {
        Utils::printErrorLine("netcom_fleet_devices: the command was refused: "
                              + std::string(Definitions::getMessageStatusTypeText(
                                  deviceCommandClient.getRefusedMessageStatusType())));
        return CommonSettings::FAILED_EXIT_CODE;
    }
    if (requestStatusType != Definitions::RequestStatusType::ANSWERED) {
        const std::string retryReportText = deviceCommandClient.getRetryReportText();
        Utils::printErrorLine(
            "netcom_fleet_devices: the command was not answered: "
            + (retryReportText.empty()
                   ? std::string(Definitions::fromRequestStatusType(requestStatusType))
                   : retryReportText));
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // answer must decode
    const FleetMessages::DeviceCommandResponse deviceCommandResponse(responseBody.data(),
                                                                     responseBody.size());
    if (!deviceCommandResponse.getValid()) {
        Utils::printErrorLine("netcom_fleet_devices: the answer does not decode: "
                              + std::string(Definitions::getMessageStatusTypeText(
                                  deviceCommandResponse.getMessageStatusType())));
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // print the rate afterwards, a refused rate keeps the old one
    const std::string rateText = std::to_string(deviceCommandResponse.getValue());
    if (!deviceCommandResponse.getAccepted()) {
        Utils::printLine(deviceName + " refused the command, rate " + rateText);
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine(deviceName + " rate " + rateText);

    // command carried out successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

void printSizes(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // one batch period of the first device of the fleet
    HostClock::HostClock hostClock;
    const size_t sensorCount = static_cast<size_t>(commandLine.getNumber("--sensors"));
    const uint32_t sampleRate = static_cast<uint32_t>(commandLine.getNumber("--rate"));
    const std::vector<FleetMessages::SampleValue> sampleValues
        = getSizeSamples(sensorCount,
                         sampleRate,
                         static_cast<uint32_t>(commandLine.getNumber("--seed")),
                         hostClock.getWallTime());
    const std::string deviceName = FleetDefinitions::getDeviceName(static_cast<size_t>(
                                                                       commandLine.getNumber(
                                                                           "--first-site")),
                                                                   1);
    const size_t sampleCount = sampleValues.size();

    // a live sample is a topic and an envelope of its own
    size_t liveByteCount = 0;
    std::for_each(sampleValues.cbegin(),
                  sampleValues.cend(),
                  [&liveByteCount, &deviceName](const FleetMessages::SampleValue &sampleValue) {
                      const FleetMessages::Sample sample(sampleValue);
                      const Envelope::Envelope
                          envelope(FleetDefinitions::fromFleetMessageType(
                                       FleetDefinitions::FleetMessageType::SAMPLE),
                                   1,
                                   sampleValue.sampleTime,
                                   sample.getBytes());
                      liveByteCount += FleetDefinitions::getTopic(deviceName,
                                                                  sampleValue.sensorKindType)
                                           .size()
                                       + envelope.getBytes().size();
                  });

    // the batch forms of the durable path
    const FleetMessages::RowBatch rowBatch(deviceName, 1, sampleValues);
    TextTable::TextTable textTable;
    [[maybe_unused]] const bool formAdded = textTable.addColumn("form",
                                                                TextTable::AlignmentType::LEFT);
    [[maybe_unused]] const bool bytesAdded = textTable.addColumn("bytes",
                                                                 TextTable::AlignmentType::RIGHT);
    [[maybe_unused]] const bool perSampleAdded
        = textTable.addColumn("bytes per sample", TextTable::AlignmentType::RIGHT);
    const std::vector<std::pair<std::string, size_t>> formSizes = {
        {"live sample", liveByteCount},
        {"row", rowBatch.getBytes().size()},
        {"row as map", FleetMessages::getRowBatchMapSize(deviceName, 1, sampleValues)},
        {"row as JSON", FleetMessages::getRowBatchJsonSize(deviceName, 1, sampleValues)},
        {"column auto",
         FleetMessages::ColumnBatch(deviceName, 1, sampleValues, FleetDefinitions::NumberType::UNKNOWN)
             .getBytes()
             .size()},
        {"column float32",
         FleetMessages::ColumnBatch(deviceName, 1, sampleValues, FleetDefinitions::NumberType::FLOAT32)
             .getBytes()
             .size()},
        {"column float64",
         FleetMessages::ColumnBatch(deviceName, 1, sampleValues, FleetDefinitions::NumberType::FLOAT64)
             .getBytes()
             .size()},
        {"column int16",
         FleetMessages::ColumnBatch(deviceName, 1, sampleValues, FleetDefinitions::NumberType::INT16)
             .getBytes()
             .size()},
        {"column int32",
         FleetMessages::ColumnBatch(deviceName, 1, sampleValues, FleetDefinitions::NumberType::INT32)
             .getBytes()
             .size()}};
    std::for_each(formSizes.cbegin(),
                  formSizes.cend(),
                  [&textTable, sampleCount](const std::pair<std::string, size_t> &formSize) {
                      // a form that can not hold the samples has no size
                      const std::string byteText = formSize.second == 0
                                                       ? std::string("n/a")
                                                       : std::to_string(formSize.second);
                      [[maybe_unused]] const bool rowAdded = textTable.addRow(
                          {formSize.first,
                           byteText,
                           getPerSampleText(formSize.second, sampleCount)});
                  });

    // print the batch and the table
    Utils::printLine("batch of " + deviceName + ": " + std::to_string(sampleCount) + " samples of "
                     + std::to_string(sensorCount) + " sensors at " + std::to_string(sampleRate)
                     + " per second");
    const std::vector<std::string> lines = textTable.getLines();
    std::for_each(lines.cbegin(), lines.cend(), [](const std::string &line) {
        Utils::printLine(line);
    });
}

int runFleet(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // configuration must be valid
    const DeviceFleet::DeviceFleetConfiguration deviceFleetConfiguration
        = getDeviceFleetConfiguration(commandLine);
    const std::string configurationErrorText = DeviceFleet::getConfigurationErrorText(
        deviceFleetConfiguration);
    if (!configurationErrorText.empty()) {
        return commandLine.refuse(configurationErrorText);
    }

    // the fleet runs in its thread while this one serves the control endpoint
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_fleet_devices");
    if (!programRunner.start(commandLine.getText(std::string(CommonSettings::CONTROL_OPTION)))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }
    DeviceFleet::DeviceFleet deviceFleet(context, hostClock, "fleet", deviceFleetConfiguration);
    if (!deviceFleet.start()) {
        Utils::printErrorLine("netcom_fleet_devices: the device fleet did not start");
        programRunner.close();
        return CommonSettings::FAILED_EXIT_CODE;
    }
    if (!deviceFleet.getLiveEndpoint().empty()) {
        ProgramRunner::printStarted("DeviceFleet", deviceFleet.getLiveEndpoint());
    }
    if (!deviceFleet.getCommandEndpoint().empty()) {
        ProgramRunner::printStarted("DeviceFleet", deviceFleet.getCommandEndpoint());
    }

    // serve the control endpoint and report the counters until a stop or the end of the duration
    static constexpr uint64_t millisecondsPerSecond = 1000;
    const std::chrono::milliseconds duration(static_cast<std::chrono::milliseconds::rep>(
        commandLine.getNumber("--duration") * millisecondsPerSecond));
    const std::chrono::milliseconds endTime = hostClock.getTime() + duration;
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        programRunner.setStatistic("devices", deviceFleet.getDeviceNames().size());
        programRunner.setStatistic("samples", deviceFleet.getSampleCount());
        programRunner.setStatistic("batches", deviceFleet.getBatchCount());
        programRunner.setStatistic("given_up", deviceFleet.getGivenUpBatchCount());
        programRunner.setStatistic("commands", deviceFleet.getCommandCount());
        programRunner.setStatistic("dropouts", deviceFleet.getDropoutCount());
        if (duration != std::chrono::milliseconds::zero() && hostClock.getTime() >= endTime) {
            break;
        }
    }

    // the counters of the run, the stop sends OFFLINE and gives up the waiting batches
    Utils::logDebug("Closing the DeviceFleet");
    deviceFleet.stop();
    Utils::printLine("samples: " + std::to_string(deviceFleet.getSampleCount()));
    Utils::printLine("batches: " + std::to_string(deviceFleet.getBatchCount()));
    Utils::printLine("given up: " + std::to_string(deviceFleet.getGivenUpBatchCount()));
    Utils::printLine("commands: " + std::to_string(deviceFleet.getCommandCount()));
    const std::string lastRetryReportText = deviceFleet.getLastRetryReportText();
    if (!lastRetryReportText.empty()) {
        Utils::printLine("last retry report: " + lastRetryReportText);
    }
    Utils::printLine("Closed DeviceFleet");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

netcom::DeviceFleet::DeviceFleetConfiguration getDeviceFleetConfiguration(
    const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // devices, sensors and randomness
    DeviceFleet::DeviceFleetConfiguration deviceFleetConfiguration;
    deviceFleetConfiguration.firstSiteNumber = static_cast<size_t>(
        commandLine.getNumber("--first-site"));
    deviceFleetConfiguration.siteCount = static_cast<size_t>(commandLine.getNumber("--sites"));
    deviceFleetConfiguration.deviceCount = static_cast<size_t>(commandLine.getNumber("--devices"));
    deviceFleetConfiguration.sensorCount = static_cast<size_t>(commandLine.getNumber("--sensors"));
    deviceFleetConfiguration.sampleRate = static_cast<uint32_t>(commandLine.getNumber("--rate"));
    deviceFleetConfiguration.seed = static_cast<uint32_t>(commandLine.getNumber("--seed"));
    deviceFleetConfiguration.burstChancePerMille = static_cast<uint32_t>(
        commandLine.getNumber("--burst-chance"));
    deviceFleetConfiguration.dropoutChancePerMille = static_cast<uint32_t>(
        commandLine.getNumber("--dropout-chance"));
    deviceFleetConfiguration.firmwareVersion = commandLine.getText("--firmware");

    // paths of the samples
    deviceFleetConfiguration.liveEndpoints = getEndpointList(commandLine.getText("--live"));
    deviceFleetConfiguration.durableEndpoints = getEndpointList(commandLine.getText("--durable"));
    deviceFleetConfiguration.batchLayoutType = commandLine.getText("--layout") == "row"
                                                   ? FleetDefinitions::BatchLayoutType::ROW
                                                   : FleetDefinitions::BatchLayoutType::COLUMN;
    deviceFleetConfiguration.numberType = getNumberTypeOfOption(commandLine.getText("--number"));

    // registry, commands and rollout
    deviceFleetConfiguration.presenceEndpoint = commandLine.getText("--presence");
    deviceFleetConfiguration.commandEndpoint = commandLine.getText("--command");
    deviceFleetConfiguration.rolloutEndpoint = commandLine.getText("--rollout");
    deviceFleetConfiguration.announceEndpoint = commandLine.getText("--announce");
    deviceFleetConfiguration.keyDirectory = commandLine.getText("--keys");

    // the default bind serves a plain fleet of one proxy node, a given bind is checked as it is
    const bool oneNode = deviceFleetConfiguration.liveEndpoints.size() <= 1
                         && deviceFleetConfiguration.durableEndpoints.size() <= 1;
    if (commandLine.getGiven("--bind")
        || (oneNode && deviceFleetConfiguration.keyDirectory.empty())) {
        deviceFleetConfiguration.liveBindEndpoint = commandLine.getText("--bind");
    }

    // expose the configuration
    return deviceFleetConfiguration;
}

std::vector<std::string> getEndpointList(const std::string &endpointsText)
{
    // an empty text has no endpoint
    std::vector<std::string> endpoints;
    if (endpointsText.empty()) {
        return endpoints;
    }

    // cut the text at every comma
    size_t endpointStart = 0;
    while (true) {
        const size_t commaIndex = endpointsText.find(',', endpointStart);
        if (commaIndex == std::string::npos) {
            endpoints.push_back(endpointsText.substr(endpointStart));
            return endpoints;
        }
        endpoints.push_back(endpointsText.substr(endpointStart, commaIndex - endpointStart));
        endpointStart = commaIndex + 1;
    }
}

netcom::FleetDefinitions::NumberType getNumberTypeOfOption(const std::string &numberText)
{
    using namespace netcom;

    // the choices of the option
    if (numberText == "float32") {
        return FleetDefinitions::NumberType::FLOAT32;
    }
    if (numberText == "float64") {
        return FleetDefinitions::NumberType::FLOAT64;
    }
    if (numberText == "int16") {
        return FleetDefinitions::NumberType::INT16;
    }
    if (numberText == "int32") {
        return FleetDefinitions::NumberType::INT32;
    }

    // auto takes the number type of each sensor
    return FleetDefinitions::NumberType::UNKNOWN;
}

std::vector<netcom::FleetMessages::SampleValue> getSizeSamples(
    const size_t sensorCount,
    const uint32_t sampleRate,
    const uint32_t seed,
    const std::chrono::milliseconds startTime)
{
    using namespace netcom;

    // rounds of one batch period, as many as one batch holds
    static constexpr int64_t millisecondsPerSecond = 1000;
    const int64_t period = std::max(millisecondsPerSecond
                                        / std::max(static_cast<int64_t>(sampleRate),
                                                   static_cast<int64_t>(1)),
                                    static_cast<int64_t>(1));
    const size_t roundCount = std::min(static_cast<size_t>(FleetSettings::BATCH_PERIOD_MSEC.count()
                                                           / period),
                                       FleetSettings::MAXIMUM_BATCH_SAMPLE_COUNT
                                           / std::max(sensorCount, static_cast<size_t>(1)));

    // every value lies inside the range of its sensor on the resolution of its scale
    static constexpr uint32_t stepCount = 1000;
    std::mt19937 generator(seed);
    std::vector<FleetMessages::SampleValue> sampleValues;
    for (size_t roundIndex = 0; roundIndex < roundCount; ++roundIndex) {
        for (size_t sensorIndex = 0; sensorIndex < sensorCount; ++sensorIndex) {
            FleetMessages::SampleValue sampleValue;
            sampleValue.sensorKindType = FleetDefinitions::getSensorKindTypeOfIndex(sensorIndex);
            const FleetDefinitions::SensorProperties sensorProperties
                = FleetDefinitions::getSensorProperties(sampleValue.sensorKindType);
            const double fraction = static_cast<double>(generator() % (stepCount + 1))
                                    / static_cast<double>(stepCount);
            const double scale = sensorProperties.scale > 0.0 ? sensorProperties.scale : 1.0;
            sampleValue.value = std::round((sensorProperties.minimumValue
                                            + fraction
                                                  * (sensorProperties.maximumValue
                                                     - sensorProperties.minimumValue))
                                           * scale)
                                / scale;
            sampleValue.sampleTime = startTime
                                     + std::chrono::milliseconds(static_cast<int64_t>(roundIndex)
                                                                 * period);
            sampleValues.push_back(sampleValue);
        }
    }

    // expose the samples
    return sampleValues;
}

std::string getPerSampleText(const size_t byteCount, const size_t sampleCount)
{
    using namespace netcom;

    // a form without a size or a batch without samples has no value
    if (byteCount == 0 || sampleCount == 0) {
        return "n/a";
    }

    // expose the bytes per sample with two decimals
    static constexpr int decimalCount = 2;
    return Utils::getDecimalText(static_cast<double>(byteCount) / static_cast<double>(sampleCount),
                                 decimalCount);
}
