#include <cstdint>
#include <string>

#include "../../../core/include/Endpoint.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../include/AuditFollower.h"
#include "../include/LedgerSettings.h"

/*
 * Add the options of netcom_ledger_audit to the option table.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the audit follower until a stop and get the exit code.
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
    CommandLine::CommandLine commandLine("netcom_ledger_audit", versionText);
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

    // options of the follower
    AuditFollower::addAuditOptions(commandLine, LedgerSettings::DEFAULT_AUDIT_STORE_PATH);

    // control endpoint of the program
    ProgramRunner::addControlOption(commandLine,
                                    Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                             LedgerSettings::AUDIT_CONTROL_PORT));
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
    const size_t shardCount = auditFollowerOptions.followEndpoints.size();
    const bool secured = auditFollowerOptions.secured;

    // the control endpoint answers STATUS, STATISTICS and STOP
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_ledger_audit");
    AuditFollower::AuditFollower auditFollower(context, hostClock, auditFollowerOptions);
    if (!programRunner.start(commandLine.getText(CommonSettings::CONTROL_OPTION))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // notify the user, the lab mode is named in the line
    const std::string startingMessage = "Starting the AuditFollower of "
                                        + std::to_string(shardCount) + " shards"
                                        + (secured
                                               ? ""
                                               : " (--insecure: no CURVE, never for real money)");
    Utils::logDebug(startingMessage);
    if (!auditFollower.start()) {
        Utils::logWarning("The AuditFollower can not start");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("AuditFollower", auditFollowerOptions.followEndpoints.front());

    // serve the control endpoint and publish the counters until a stop
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        programRunner.setStatistic("stored", auditFollower.getStoredCount());
        programRunner.setStatistic("filled", auditFollower.getFilledCount());
        programRunner.setStatistic("broken", auditFollower.getBrokenCount());
        size_t headIndex = 0;
        while (headIndex < shardCount) {
            programRunner.setStatistic("head." + std::string(LedgerSettings::SHARD_NAME_PREFIX)
                                           + std::to_string(headIndex),
                                       auditFollower.getHeadSequence(headIndex));
            ++headIndex;
        }
    }

    // close in the reverse order
    Utils::logDebug("Closing the AuditFollower");
    auditFollower.stop();
    Utils::printLine("Closed AuditFollower");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
