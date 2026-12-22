#include <string>

#include "../../../core/include/HostClock.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../../common/include/CommandLine.h"
#include "../include/JobqApplication.h"

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_jobq_monitor", versionText);
    JobqApplication::addMonitorOptions(commandLine);
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // a Ctrl-C ends the monitor like its limit does
    Utils::installStopHandlers();

    // the context is declared first, so it is destroyed after every socket
    Context::Context context;
    HostClock::HostClock clock;
    JobqApplication::JobqApplication jobqApplication(context, clock);

    // run the monitor
    return jobqApplication.runMonitor(commandLine);
}
