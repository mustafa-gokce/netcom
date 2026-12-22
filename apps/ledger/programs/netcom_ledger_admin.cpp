#include <string>

#include "../../../core/include/HostClock.h"
#include "../../common/include/CommandLine.h"
#include "../include/LedgerAdmin.h"

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_ledger_admin", versionText);
    LedgerAdmin::addOptions(commandLine);
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // run the command
    HostClock::HostClock clock;
    LedgerAdmin::LedgerAdmin ledgerAdmin(clock);
    return ledgerAdmin.run(commandLine);
}
