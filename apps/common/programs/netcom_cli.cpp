#include <string>

#include "../../../core/include/HostClock.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../include/CliApplication.h"
#include "../include/CommandLine.h"

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the help and the version answer on standard output, a misuse on standard error
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_cli", versionText);
    CliApplication::addOptions(commandLine);
    int exitCode = 0;
    if (!commandLine.parse(argc, argv, exitCode)) {
        return exitCode;
    }

    // a Ctrl-C ends a listener like its limit does
    Utils::installStopHandlers();

    // the context is declared first, so it is destroyed after every socket
    Context::Context context;
    HostClock::HostClock clock;
    CliApplication::CliApplication cliApplication(context, clock);

    // run the command
    return cliApplication.run(commandLine);
}
