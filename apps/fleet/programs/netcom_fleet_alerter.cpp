#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/SocketOptions.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../include/Alerter.h"
#include "../include/AlertRules.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetSecurity.h"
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
 * Read the text of a file and get false when it can not be read.
 */
[[nodiscard]] bool readTextFile(const std::string &path, std::string &text);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_fleet_alerter", versionText);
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

    // the rules and the feed
    commandLine.addTextOption("--rules",
                              "FILE",
                              "rules file of the alerter",
                              "apps/fleet/rules.txt");
    commandLine.addTextOption("--feed",
                              "ENDPOINT",
                              "lossless alerter XPUB of the proxy",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::PROXY_ALERTER_PORT));
    commandLine
        .addTextOption("--prefix",
                       "PREFIXES",
                       "prefixes of the subscription, comma separated, empty for every topic",
                       "");
    commandLine.addTextOption(
        "--keys",
        "DIR",
        "key pair of the alerter and the public key of the proxy, empty for no CURVE",
        "");
    commandLine.addTextOption("--name",
                              "NAME",
                              "name of the key pair of the alerter in the key directory",
                              "alerter");
    commandLine.addNumberOption("--seed", "N", "seed of the backoff", 1, 0, UINT32_MAX);
    ProgramRunner::addControlOption(commandLine,
                                    "tcp://127.0.0.1:"
                                        + std::to_string(FleetSettings::ALERTER_CONTROL_PORT));
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the rules must read and parse as a whole before anything starts
    const std::string rulesPath = commandLine.getText("--rules");
    std::string rulesText;
    if (!readTextFile(rulesPath, rulesText)) {
        Utils::printErrorLine("netcom_fleet_alerter: the rules file " + rulesPath
                              + " can not be read");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    AlertRules::AlertRules alertRules;
    std::string reason;
    if (!alertRules.parse(rulesText, reason)) {
        Utils::printErrorLine("netcom_fleet_alerter: " + rulesPath + " " + reason);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the feed is a CURVE client with keys, the alerter gives it the deep queue of the lossless path
    SocketOptions::SocketOptions feedSocketOptions;
    const std::string keyDirectory = commandLine.getText("--keys");
    if (!keyDirectory.empty()
        && !FleetSecurity::setConsumerSecurity(keyDirectory,
                                               commandLine.getText("--name"),
                                               FleetDefinitions::ConsumerClassType::ALERTER,
                                               feedSocketOptions,
                                               reason)) {
        return commandLine.refuse(reason);
    }

    // the alerter runs in its thread while this one serves the control endpoint and prints the events
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_fleet_alerter");
    Alerter::Alerter alerter(context,
                             hostClock,
                             "alerter",
                             commandLine.getText("--feed"),
                             commandLine.getTextList("--prefix"),
                             rulesText,
                             feedSocketOptions,
                             static_cast<uint32_t>(commandLine.getNumber("--seed")));
    if (!programRunner.start(commandLine.getText(std::string(CommonSettings::CONTROL_OPTION)))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }
    if (!alerter.start()) {
        Utils::printErrorLine("netcom_fleet_alerter: the alerter did not start");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("Alerter", commandLine.getText("--feed"));

    // serve the control endpoint, print the state changes and report the counters until a stop
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        const std::vector<AlertRules::AlertEvent> alertEvents = alerter.takeAlertEvents();
        std::for_each(alertEvents.cbegin(),
                      alertEvents.cend(),
                      [](const AlertRules::AlertEvent &alertEvent) {
                          Utils::printLine(AlertRules::getAlertEventText(alertEvent));
                      });
        const Alerter::AlerterStatistics alerterStatistics = alerter.getAlerterStatistics();
        programRunner.setStatistic("samples", alerterStatistics.sampleCount);
        programRunner.setStatistic("gaps", alerterStatistics.gapCount);
        programRunner.setStatistic("skipped", alerterStatistics.skippedCount);
        programRunner.setStatistic("events", alerterStatistics.eventCount);
        programRunner.setStatistic("resubscribes", alerterStatistics.resubscribeCount);
        programRunner.setStatistic("dropped_events", alerterStatistics.droppedEventCount);
    }

    // the last events and the counters of the run
    Utils::logDebug("Closing the Alerter");
    alerter.stop();
    const std::vector<AlertRules::AlertEvent> lastAlertEvents = alerter.takeAlertEvents();
    std::for_each(lastAlertEvents.cbegin(),
                  lastAlertEvents.cend(),
                  [](const AlertRules::AlertEvent &alertEvent) {
                      Utils::printLine(AlertRules::getAlertEventText(alertEvent));
                  });
    const Alerter::AlerterStatistics finalAlerterStatistics = alerter.getAlerterStatistics();
    Utils::printLine("samples: " + std::to_string(finalAlerterStatistics.sampleCount));
    Utils::printLine("gaps: " + std::to_string(finalAlerterStatistics.gapCount));
    Utils::printLine("skipped: " + std::to_string(finalAlerterStatistics.skippedCount));
    Utils::printLine("events: " + std::to_string(finalAlerterStatistics.eventCount));
    Utils::printLine("dropped events: " + std::to_string(finalAlerterStatistics.droppedEventCount));
    Utils::printLine("resubscribes: " + std::to_string(finalAlerterStatistics.resubscribeCount));
    Utils::printLine("Closed Alerter");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

bool readTextFile(const std::string &path, std::string &text)
{
    // file must open
    std::ifstream stream(path, std::ios::in | std::ios::binary);
    if (!stream.is_open()) {
        return false;
    }

    // read every byte
    const std::string fileText((std::istreambuf_iterator<char>(stream)),
                               std::istreambuf_iterator<char>());
    if (stream.bad()) {
        return false;
    }

    // text read successfully
    text = fileText;
    return true;
}
