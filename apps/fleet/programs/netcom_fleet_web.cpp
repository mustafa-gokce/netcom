#include <cstddef>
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
#include "../include/FleetDefinitions.h"
#include "../include/FleetSecurity.h"
#include "../include/FleetSettings.h"
#include "../include/WebRelay.h"

/*
 * Add the options of the program to its command line.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the relay of the browser dashboard until a stop and get the exit code.
 */
[[nodiscard]] int run(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_fleet_web", versionText);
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

    // the feed of the proxy and the endpoint of the browsers
    commandLine.addTextOption("--upstream",
                              "ENDPOINT",
                              "public XPUB of the proxy that the relay subscribes to",
                              Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                       FleetSettings::PROXY_PUBLIC_PORT));
    commandLine.addTextOption("--web",
                              "ENDPOINT",
                              "WebSocket endpoint of the browsers",
                              Endpoint::getWebSocketEndpoint(Settings::LOOPBACK_ADDRESS,
                                                             Settings::FLEET_WEB_PORT,
                                                             Settings::FLEET_WEB_PATH));
    commandLine.addTextOption("--public",
                              "PREFIXES",
                              "topic prefixes that browsers may see, comma separated",
                              "site1.");

    // the bounds of the browsers
    commandLine.addNumberOption("--max-frame",
                                "BYTES",
                                "largest relayed publication, topic and envelope",
                                FleetSettings::WEB_MAXIMUM_FRAME_SIZE,
                                1,
                                Settings::MaximumMessageSize);
    commandLine
        .addNumberOption("--max-connections",
                         "N",
                         "browsers at once, one more is shut down when it connects, on Windows "
                         "it stays open with a warning",
                         FleetSettings::WEB_MAXIMUM_CONNECTION_COUNT,
                         1,
                         static_cast<uint64_t>(Settings::MAXIMUM_SOCKET_COUNT));

    // the keys of the relay as a consumer of the proxy
    commandLine
        .addTextOption("--keys",
                       "DIR",
                       "key pair of the relay and the public key of the proxy, empty for no CURVE",
                       "");
    commandLine.addTextOption("--name",
                              "NAME",
                              "name of the key pair of the relay in the key directory",
                              "web-relay");
    ProgramRunner::addControlOption(commandLine,
                                    Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                                             Settings::FLEET_WEB_CONTROL_PORT));

    // notes of the usage text
    commandLine.addNote(
        "An empty prefix makes every topic public, so --public needs at least one item.");
    commandLine.addNote(
        "The page apps/fleet/web/dashboard.html connects to ws://127.0.0.1:5550/fleet, "
        "another endpoint goes after ?endpoint= in its address.");
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the public prefixes must name at least one prefix, the empty one would publish everything
    WebRelay::WebRelayConfiguration webRelayConfiguration;
    webRelayConfiguration.upstreamEndpoint = commandLine.getText("--upstream");
    webRelayConfiguration.webEndpoint = commandLine.getText("--web");
    webRelayConfiguration.publicPrefixes = commandLine.getTextList("--public");
    webRelayConfiguration.maximumFrameSize = static_cast<size_t>(
        commandLine.getNumber("--max-frame"));
    webRelayConfiguration.maximumConnectionCount = static_cast<size_t>(
        commandLine.getNumber("--max-connections"));
    if (webRelayConfiguration.publicPrefixes.empty()) {
        return commandLine.refuse("--public needs at least one topic prefix");
    }

    // the relay is a CURVE client of the public XPUB with keys, a consumer of the dashboard class
    std::string reason;
    const std::string keyDirectory = commandLine.getText("--keys");
    if (!keyDirectory.empty()
        && !FleetSecurity::setConsumerSecurity(keyDirectory,
                                               commandLine.getText("--name"),
                                               FleetDefinitions::ConsumerClassType::DASHBOARD,
                                               webRelayConfiguration.upstreamSocketOptions,
                                               reason)) {
        return commandLine.refuse(reason);
    }

    // the relay runs in its thread while this one serves the control endpoint
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_fleet_web");
    if (!programRunner.start(commandLine.getText(std::string(CommonSettings::CONTROL_OPTION)))) {
        return CommonSettings::FAILED_EXIT_CODE;
    }
    WebRelay::WebRelay webRelay(context, hostClock, "web", webRelayConfiguration);
    if (!webRelay.start()) {
        Utils::printErrorLine("netcom_fleet_web: the web relay did not start on "
                              + webRelayConfiguration.webEndpoint);
        return CommonSettings::FAILED_EXIT_CODE;
    }
    ProgramRunner::printStarted("WebRelay", webRelay.getWebEndpoint());

    // serve the control endpoint and report the counters until a stop
    while (programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        const WebRelay::WebRelayStatistics webRelayStatistics = webRelay.getWebRelayStatistics();
        programRunner.setStatistic("received", webRelayStatistics.receivedCount);
        programRunner.setStatistic("relayed", webRelayStatistics.relayedCount);
        programRunner.setStatistic("oversize", webRelayStatistics.oversizeCount);
        programRunner.setStatistic("dropped", webRelayStatistics.droppedCount);
        programRunner.setStatistic("subscriptions", webRelayStatistics.subscriptionCount);
        programRunner.setStatistic("unsubscriptions", webRelayStatistics.unsubscriptionCount);
        programRunner.setStatistic("accepted", webRelayStatistics.acceptedCount);
        programRunner.setStatistic("refused", webRelayStatistics.refusedCount);
        programRunner.setStatistic("connections", webRelayStatistics.connectionCount);
    }

    // the counters of the run
    Utils::logDebug("Closing the WebRelay");
    webRelay.stop();
    const WebRelay::WebRelayStatistics finalWebRelayStatistics = webRelay.getWebRelayStatistics();
    Utils::printLine("received: " + std::to_string(finalWebRelayStatistics.receivedCount));
    Utils::printLine("relayed: " + std::to_string(finalWebRelayStatistics.relayedCount));
    Utils::printLine("oversize: " + std::to_string(finalWebRelayStatistics.oversizeCount));
    Utils::printLine("dropped: " + std::to_string(finalWebRelayStatistics.droppedCount));
    Utils::printLine("subscriptions: " + std::to_string(finalWebRelayStatistics.subscriptionCount));
    Utils::printLine("unsubscriptions: "
                     + std::to_string(finalWebRelayStatistics.unsubscriptionCount));
    Utils::printLine("accepted: " + std::to_string(finalWebRelayStatistics.acceptedCount));
    Utils::printLine("refused: " + std::to_string(finalWebRelayStatistics.refusedCount));
    Utils::printLine("Closed WebRelay");
    programRunner.close();

    // program ran successfully
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
