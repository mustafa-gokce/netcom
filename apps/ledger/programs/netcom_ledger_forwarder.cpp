#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../../../core/include/Endpoint.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../include/AuditFollower.h"
#include "../include/AuditForwarder.h"
#include "../include/FluentForward.h"
#include "../include/LedgerSettings.h"

/*
 * Option type.
 */
enum class OptionType : uint8_t {
    UNKNOWN = 0,     // unknown option
    FLUENTD = 1,     // endpoint of Fluentd over TCP
    MODE = 2,        // message form of the chunks
    CHECKPOINT = 3,  // journal of the acknowledged sequences
    BATCH = 4,       // most records of one chunk
    TAG = 5,         // tag of the records in Fluentd
    ACK_TIMEOUT = 6, // wait for an ack before a resend
};

/*
 * Option type to string.
 */
std::string_view fromOptionType(OptionType optionType);

/*
 * Add the options of netcom_ledger_forwarder to the option table.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the audit follower and the forwarder until a stop and get the exit code.
 */
int run(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_ledger_forwarder", versionText);
    addOptions(commandLine);
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // run the program
    return run(commandLine);
}

std::string_view fromOptionType(const OptionType optionType)
{
    switch (optionType) {
    case OptionType::FLUENTD: {
        return {"--fluentd"};
    }
    case OptionType::MODE: {
        return {"--mode"};
    }
    case OptionType::CHECKPOINT: {
        return {"--checkpoint"};
    }
    case OptionType::BATCH: {
        return {"--batch"};
    }
    case OptionType::TAG: {
        return {"--tag"};
    }
    case OptionType::ACK_TIMEOUT: {
        return {"--ack-timeout"};
    }
    case OptionType::UNKNOWN:
    default: {
        return {};
    }
    }
}

void addOptions(netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the follower verifies the records before they leave, it keeps them in a store of its own
    AuditFollower::addAuditOptions(commandLine, LedgerSettings::DEFAULT_FORWARD_STORE_PATH);

    // options of the forwarder
    static constexpr uint64_t minimumBatch = 1;
    static constexpr uint64_t maximumBatch = 10000;
    static constexpr uint64_t minimumAckTimeout = 100;
    static constexpr uint64_t maximumAckTimeout = 600000;
    const std::vector<std::string> modes = {
        std::string(FluentForward::fromForwardModeType(FluentForward::ForwardModeType::MESSAGE)),
        std::string(FluentForward::fromForwardModeType(FluentForward::ForwardModeType::FORWARD)),
        std::string(
            FluentForward::fromForwardModeType(FluentForward::ForwardModeType::PACKED_FORWARD)),
        std::string(FluentForward::fromForwardModeType(
            FluentForward::ForwardModeType::COMPRESSED_PACKED_FORWARD)),
    };
    commandLine.addTextOption(fromOptionType(OptionType::FLUENTD),
                              "ENDPOINT",
                              "TCP endpoint of Fluentd or Fluent Bit",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                       Settings::FLUENTD_FORWARD_PORT));
    commandLine.addTextOption(fromOptionType(OptionType::MODE),
                              "MODE",
                              "message form of the chunks",
                              FluentForward::fromForwardModeType(
                                  FluentForward::ForwardModeType::PACKED_FORWARD),
                              modes);
    commandLine.addTextOption(fromOptionType(OptionType::CHECKPOINT),
                              "FILE",
                              "journal of the acknowledged sequences of every shard",
                              LedgerSettings::DEFAULT_FORWARD_CHECKPOINT_PATH);
    commandLine.addNumberOption(fromOptionType(OptionType::BATCH),
                                "N",
                                "most records of one chunk",
                                LedgerSettings::FORWARD_BATCH_COUNT,
                                minimumBatch,
                                maximumBatch);
    commandLine.addTextOption(fromOptionType(OptionType::TAG),
                              "TAG",
                              "Fluentd tag of the records",
                              LedgerSettings::FORWARD_TAG);
    commandLine.addNumberOption(fromOptionType(OptionType::ACK_TIMEOUT),
                                "MS",
                                "wait for the ack of a chunk before its resend in milliseconds",
                                static_cast<uint64_t>(
                                    LedgerSettings::FORWARD_ACK_TIMEOUT_MSEC.count()),
                                minimumAckTimeout,
                                maximumAckTimeout);

    // control endpoint of the program
    ProgramRunner::addControlOption(commandLine,
                                    Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                             Settings::FORWARDER_CONTROL_PORT));
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the options of the follower must be consistent
    AuditFollower::AuditFollowerOptions auditFollowerOptions;
    std::string reason;
    if (!AuditFollower::getAuditFollowerOptions(commandLine, auditFollowerOptions, reason)) {
        return commandLine.refuse(reason);
    }

    // the forwarder reads the store of the follower, the tag must be a short one
    AuditForwarder::AuditForwarderOptions auditForwarderOptions;
    auditForwarderOptions.storePath = auditFollowerOptions.storePath;
    auditForwarderOptions.checkpointPath = commandLine.getText(
        fromOptionType(OptionType::CHECKPOINT));
    auditForwarderOptions.fluentdEndpoint = commandLine.getText(fromOptionType(OptionType::FLUENTD));
    auditForwarderOptions.tag = commandLine.getText(fromOptionType(OptionType::TAG));
    auditForwarderOptions.forwardModeType = FluentForward::toForwardModeType(
        commandLine.getText(fromOptionType(OptionType::MODE)));
    auditForwarderOptions.batchCount = static_cast<size_t>(
        commandLine.getNumber(fromOptionType(OptionType::BATCH)));
    auditForwarderOptions.ackTimeout = std::chrono::milliseconds(
        commandLine.getNumber(fromOptionType(OptionType::ACK_TIMEOUT)));
    auditForwarderOptions.seed = auditFollowerOptions.seed;
    if (auditForwarderOptions.tag.empty()
        || auditForwarderOptions.tag.size() > FluentForward::MAXIMUM_TAG_LENGTH) {
        return commandLine.refuse("--tag must have 1 to "
                                  + std::to_string(FluentForward::MAXIMUM_TAG_LENGTH)
                                  + " characters");
    }
    if (auditForwarderOptions.checkpointPath == auditForwarderOptions.storePath) {
        return commandLine.refuse("--checkpoint must be another file than --store");
    }

    // the control endpoint answers STATUS, STATISTICS and STOP
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_ledger_forwarder");
    AuditFollower::AuditFollower auditFollower(context, hostClock, auditFollowerOptions);
    AuditForwarder::AuditForwarder auditForwarder(context, hostClock, auditForwarderOptions);
    if (!programRunner.start(commandLine.getText(CommonSettings::CONTROL_OPTION))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the follower fills the store, the forwarder ships it
    const std::string startingMessage = "Starting the AuditForwarder of "
                                        + std::to_string(auditFollowerOptions.followEndpoints.size())
                                        + " shards to " + auditForwarderOptions.fluentdEndpoint
                                        + (auditFollowerOptions.secured
                                               ? ""
                                               : " (--insecure: no CURVE, never for real money)");
    Utils::logDebug(startingMessage);
    if (!auditFollower.start()) {
        Utils::logWarning("The AuditFollower can not start");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    if (!auditForwarder.start()) {
        Utils::logWarning("The AuditForwarder can not start");
        auditFollower.stop();
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("AuditForwarder", auditForwarderOptions.fluentdEndpoint);

    // serve the control endpoint and publish the counters until a stop
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        programRunner.setStatistic("stored", auditFollower.getStoredCount());
        programRunner.setStatistic("broken", auditFollower.getBrokenCount());
        programRunner.setStatistic("read", auditForwarder.getReadCount());
        programRunner.setStatistic("sent", auditForwarder.getSentCount());
        programRunner.setStatistic("resent", auditForwarder.getResentCount());
        programRunner.setStatistic("acknowledged", auditForwarder.getAcknowledgedCount());
        programRunner.setStatistic("exhausted", auditForwarder.getExhaustedCount());
        programRunner.setStatistic("connected", auditForwarder.getConnected() ? 1 : 0);
    }

    // close in the reverse order, the summary is the line that scripts parse
    Utils::logDebug("Closing the AuditForwarder");
    auditForwarder.stop();
    auditFollower.stop();
    Utils::printLine("summary stored=" + std::to_string(auditFollower.getStoredCount())
                     + " read=" + std::to_string(auditForwarder.getReadCount())
                     + " sent=" + std::to_string(auditForwarder.getSentCount())
                     + " resent=" + std::to_string(auditForwarder.getResentCount())
                     + " acknowledged=" + std::to_string(auditForwarder.getAcknowledgedCount())
                     + " exhausted=" + std::to_string(auditForwarder.getExhaustedCount()));
    Utils::printLine("Closed AuditForwarder");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
