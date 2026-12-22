#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Poller.h"
#include "../../../transport/include/Socket.h"
#include "../../../transport/include/SocketOptions.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetSecurity.h"
#include "../include/FleetSettings.h"
#include "../include/Recorder.h"
#include "../include/Replayer.h"
#include "../include/ReplayHandler.h"

/*
 * Add the options of the program to its command line.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the program with its parsed command line and get its exit code.
 */
[[nodiscard]] int run(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Read a size with the optional suffix K or M, such as 10M, and get false with the reason for a wrong one.
 */
[[nodiscard]] bool readSize(const std::string &text, uint64_t &size, std::string &reason);

/*
 * Record the batches of the proxy nodes into the directory until a stop.
 */
[[nodiscard]] int runRecord(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Replay the recording of the directory.
 */
[[nodiscard]] int runReplay(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_fleet_recorder", versionText);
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

    // the mode stands outside the options
    commandLine.setArguments("record|replay", 1, 1);

    // the recording
    commandLine.addTextOption("--directory", "DIR", "directory of the recording, it must exist", "");
    commandLine
        .addTextOption("--source",
                       "ENDPOINTS",
                       "durable outputs of the proxy nodes that record pulls from, comma separated",
                       "tcp://127.0.0.1:"
                           + std::to_string(FleetSettings::PROXY_DURABLE_OUTPUT_PORT));
    commandLine.addTextOption("--rotate",
                              "SIZE",
                              "bytes after which the journal rotates, with K or M",
                              "10M");

    // the replay
    commandLine.addNumberOption("--speed",
                                "N",
                                "replay speed, 1 for the original pace, 0 as fast as possible",
                                1,
                                0,
                                FleetSettings::MAXIMUM_REPLAY_SPEED);
    commandLine
        .addTextOption("--publish",
                       "ENDPOINT",
                       "ingest XSUB that replay publishes the samples to, empty to only count them",
                       "");
    commandLine.addTextOption(
        "--keys",
        "DIR",
        "key pair of the recorder and the public key of the proxy, empty for no CURVE",
        "");
    commandLine.addTextOption("--name",
                              "NAME",
                              "name of the key pair of the recorder in the key directory",
                              "recorder");
    ProgramRunner::addControlOption(commandLine,
                                    "tcp://127.0.0.1:"
                                        + std::to_string(FleetSettings::RECORDER_CONTROL_PORT));
}

bool readSize(const std::string &text, uint64_t &size, std::string &reason)
{
    // a suffix K or M multiplies the number
    static constexpr uint64_t kibibyte = 1024;
    static constexpr uint64_t mebibyte = 1024 * 1024;
    uint64_t multiplier = 1;
    std::string digits = text;
    if (!digits.empty() && (digits.back() == 'K' || digits.back() == 'k')) {
        multiplier = kibibyte;
        digits.pop_back();
    } else if (!digits.empty() && (digits.back() == 'M' || digits.back() == 'm')) {
        multiplier = mebibyte;
        digits.pop_back();
    }

    // the number must fit after the multiplication
    uint64_t number = 0;
    if (!netcom::Utils::parseUint64(digits, number)
        || number > std::numeric_limits<uint64_t>::max() / multiplier) {
        reason = "the size " + text + " is not a number with the suffix K or M";
        return false;
    }

    // size read successfully
    size = number * multiplier;
    return true;
}

int runRecord(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the directory must be named and exist, the recorder never creates one
    const std::string directory = commandLine.getText("--directory");
    if (directory.empty()) {
        return commandLine.refuse("--directory is needed to record");
    }

    // the rotate size is at least the minimum
    uint64_t rotateSize = 0;
    std::string reason;
    if (!readSize(commandLine.getText("--rotate"), rotateSize, reason)) {
        return commandLine.refuse(reason);
    }
    if (rotateSize < FleetSettings::MINIMUM_ROTATE_SIZE) {
        return commandLine.refuse("--rotate is at least "
                                  + std::to_string(FleetSettings::MINIMUM_ROTATE_SIZE) + " bytes");
    }

    // the sources are the durable outputs of the nodes
    const std::vector<std::string> sourceEndpoints = commandLine.getTextList("--source");
    if (sourceEndpoints.empty()) {
        return commandLine.refuse("--source names no endpoint");
    }
    SocketOptions::SocketOptions sourceSocketOptions;
    sourceSocketOptions.receiveHighWaterMark = FleetSettings::RECORDER_RECEIVE_HIGH_WATER_MARK;
    const std::string keyDirectory = commandLine.getText("--keys");
    if (!keyDirectory.empty()
        && !FleetSecurity::setConsumerSecurity(keyDirectory,
                                               commandLine.getText("--name"),
                                               FleetDefinitions::ConsumerClassType::RECORDER,
                                               sourceSocketOptions,
                                               reason)) {
        return commandLine.refuse(reason);
    }

    // the recorder runs in its threads while this one serves the control endpoint
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_fleet_recorder");
    Recorder::Recorder recorder(context,
                                hostClock,
                                "recorder",
                                sourceEndpoints,
                                directory,
                                rotateSize,
                                sourceSocketOptions);
    if (!programRunner.start(commandLine.getText(std::string(CommonSettings::CONTROL_OPTION)))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }
    if (!recorder.start()) {
        Utils::printErrorLine("netcom_fleet_recorder: the recorder did not start, the directory "
                              + directory + " must exist and its index must be readable");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("Recorder", commandLine.getText("--source"));

    // serve the control endpoint and report the counters until a stop
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        programRunner.setStatistic("received", recorder.getReceivedCount());
        programRunner.setStatistic("malformed", recorder.getMalformedCount());
        programRunner.setStatistic("records", recorder.getRecordCount());
        programRunner.setStatistic("failed", recorder.getFailedCount());
        programRunner.setStatistic("files", recorder.getFileCount());
    }

    // the recorder writes what it got, flushes and saves its index
    Utils::logDebug("Closing the Recorder");
    recorder.stop();
    Utils::printLine("recorded: " + std::to_string(recorder.getRecordCount()) + " records in "
                     + std::to_string(recorder.getFileCount()) + " files, "
                     + std::to_string(recorder.getFailedCount()) + " failed, "
                     + std::to_string(recorder.getMalformedCount()) + " malformed");
    Utils::printLine("Closed Recorder");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int runReplay(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the directory must be named
    const std::string directory = commandLine.getText("--directory");
    if (directory.empty()) {
        return commandLine.refuse("--directory is needed to replay");
    }
    const uint32_t speed = static_cast<uint32_t>(commandLine.getNumber("--speed"));

    // the samples go to the ingest XSUB when it is named
    HostClock::HostClock hostClock;
    Context::Context context;
    Socket::Socket publishSocket(context, Definitions::SocketType::XPUB, "replay.publish");
    ReplayHandler::ReplaySummary replaySummary(publishSocket, hostClock);
    const std::string publishEndpoint = commandLine.getText("--publish");
    if (!publishEndpoint.empty()) {
        // the XPUB connects, and the XSUB answers with its subscriptions before the first sample
        if (publishSocket.open() != Definitions::SocketStatusType::OPENED
            || publishSocket.connect(publishEndpoint) != Definitions::SocketStatusType::CONNECTED) {
            Utils::printErrorLine("netcom_fleet_recorder: can not connect to " + publishEndpoint);
            return CommonSettings::FAILED_EXIT_CODE;
        }
        Poller::Poller poller;
        const size_t publishIndex = poller.add(publishSocket, Poller::PollEventType::READABLE);
        std::vector<zmq::message_t> subscriptionFrames;
        if (poller.poll(Settings::REQUEST_TIMEOUT_MSEC) != Poller::PollStatusType::READY
            || !poller.getReadable(publishIndex)
            || publishSocket.receive(subscriptionFrames, true)
                   != Definitions::SocketStatusType::RECEIVED) {
            Utils::printErrorLine("netcom_fleet_recorder: " + publishEndpoint
                                  + " subscribes to nothing");
            return CommonSettings::FAILED_EXIT_CODE;
        }
        replaySummary.setPublishing(true);
    }

    // the index must name a file
    Replayer::Replayer replayer(directory, replaySummary);
    if (!replayer.open()) {
        Utils::printErrorLine("netcom_fleet_recorder: the directory " + directory
                              + " holds no recording");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // replay until the recording ends, the records come at their pace
    Utils::installStopHandlers();
    static constexpr std::chrono::milliseconds waitPeriod = std::chrono::milliseconds(1);
    Poller::Poller waitPoller;
    bool recording = true;
    while (recording && Utils::getRunning()) {
        recording = replayer.replay(hostClock.getTime(), speed);

        // the subscriptions that arrive during the replay are of no use
        std::vector<zmq::message_t> subscriptionFrames;
        Definitions::SocketStatusType receiveStatusType = Definitions::SocketStatusType::RECEIVED;
        while (publishSocket.getOpened()
               && receiveStatusType == Definitions::SocketStatusType::RECEIVED) {
            receiveStatusType = publishSocket.receive(subscriptionFrames, true);
        }

        // wait a moment for the next record to fall due
        if (recording && speed != 0) {
            [[maybe_unused]] const Poller::PollStatusType pollStatusType = waitPoller.poll(
                waitPeriod);
        }
    }

    // the summary names what the recording held
    Utils::printLine("files: " + std::to_string(replayer.getFileCount()));
    Utils::printLine("records: " + std::to_string(replayer.getRecordCount()));
    Utils::printLine("batches: " + std::to_string(replaySummary.getBatchCount()));
    Utils::printLine("samples: " + std::to_string(replaySummary.getSampleCount()));
    Utils::printLine("devices: " + std::to_string(replaySummary.getDeviceCount()));
    Utils::printLine("batch gaps: " + std::to_string(replaySummary.getGapCount()));
    Utils::printLine("repeated batches: " + std::to_string(replaySummary.getRepeatedCount()));
    Utils::printLine("undecoded records: " + std::to_string(replaySummary.getUndecodedCount()));
    Utils::printLine("skipped bytes: " + std::to_string(replayer.getSkippedByteCount()));
    Utils::printLine("skips: " + std::to_string(replayer.getSkipCount()));
    Utils::printLine("published: " + std::to_string(replaySummary.getPublishedCount()));
    Utils::printLine("refused: " + std::to_string(replaySummary.getRefusedCount()));

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the mode word selects the work
    const std::string mode = commandLine.getArguments().at(0);
    if (mode == "record") {
        return runRecord(commandLine);
    }
    if (mode == "replay") {
        return runReplay(commandLine);
    }

    // anything else is a wrong command line
    return commandLine.refuse("the mode is record or replay");
}
