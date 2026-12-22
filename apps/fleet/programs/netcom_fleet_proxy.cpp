#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Endpoint.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../security/include/CurveKeyPair.h"
#include "../../../security/include/CurveKeys.h"
#include "../../../security/include/KeyStore.h"
#include "../../../security/include/ZapHandler.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Proxy.h"
#include "../../../transport/include/SocketOptions.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/ProgramRunner.h"
#include "../include/DurableIngest.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetSecurity.h"
#include "../include/FleetSettings.h"
#include "../include/IngestProxy.h"
#include "../include/LegacyGateway.h"
#include "../include/TopicAccessTable.h"

/*
 * Add the options of the program to its command line.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the program with its parsed command line and get its exit code.
 */
[[nodiscard]] int run(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Get the endpoint of an option, a default endpoint moves by the port offset of the node, a given one stays.
 */
[[nodiscard]] std::string getNodeEndpoint(const netcom::CommandLine::CommandLine &commandLine,
                                          std::string_view optionName,
                                          uint16_t defaultPort,
                                          uint16_t portOffset);

/*
 * Get the options of a socket that the clients of a ZAP domain connect to, a CURVE server with the proxy key pair.
 * An empty key pair gives the options of an open socket.
 */
[[nodiscard]] netcom::SocketOptions::SocketOptions getServerSocketOptions(
    const netcom::CurveKeyPair::CurveKeyPair &proxyKeyPair, std::string_view zapDomain);

/*
 * Get the options of a socket that connects to a proxy, a CURVE client with the key pair of the proxy.
 * An empty key pair gives the options of an open socket.
 */
[[nodiscard]] netcom::SocketOptions::SocketOptions getClientSocketOptions(
    const netcom::CurveKeyPair::CurveKeyPair &proxyKeyPair);

/*
 * Start the library Proxy of the steerable mode with its capture socket and print its Started lines.
 */
[[nodiscard]] bool startProxy(const netcom::CommandLine::CommandLine &commandLine,
                              netcom::Context::Context &context,
                              const netcom::Clock::Clock &clock,
                              std::unique_ptr<netcom::Proxy::Proxy> &proxy);

/*
 * Start the IngestProxy of the metrics mode with its table and print its Started lines.
 */
[[nodiscard]] bool startIngestProxy(
    const netcom::CommandLine::CommandLine &commandLine,
    netcom::Context::Context &context,
    const netcom::Clock::Clock &clock,
    const netcom::CurveKeyPair::CurveKeyPair &proxyKeyPair,
    const std::shared_ptr<const netcom::TopicAccessTable::TopicAccessTable> &topicAccessTable,
    std::unique_ptr<netcom::IngestProxy::IngestProxy> &ingestProxy);

/*
 * Start the durable path with its table and print its Started lines, an empty input endpoint starts none.
 */
[[nodiscard]] bool startDurableIngest(
    const netcom::CommandLine::CommandLine &commandLine,
    netcom::Context::Context &context,
    const netcom::Clock::Clock &clock,
    const netcom::CurveKeyPair::CurveKeyPair &proxyKeyPair,
    const std::shared_ptr<const netcom::TopicAccessTable::TopicAccessTable> &topicAccessTable,
    std::unique_ptr<netcom::DurableIngest::DurableIngest> &durableIngest);

/*
 * Start the gateway of the legacy devices into the live and the durable endpoints, an empty endpoint starts none.
 */
[[nodiscard]] bool startLegacyGateway(
    const netcom::CommandLine::CommandLine &commandLine,
    netcom::Context::Context &context,
    const netcom::Clock::Clock &clock,
    const netcom::CurveKeyPair::CurveKeyPair &proxyKeyPair,
    const std::string &liveEndpoint,
    const std::string &durableEndpoint,
    std::unique_ptr<netcom::LegacyGateway::LegacyGateway> &legacyGateway);

/*
 * Get whether a worker runs, a worker that was not started counts as running.
 */
[[nodiscard]] bool getWorkerRunning(const netcom::GenericWorker::GenericWorker *genericWorker);

/*
 * Set the counters of the library Proxy that STATISTICS reports, the Proxy answers them only to its owner thread.
 */
void setProxyStatistics(netcom::ProgramRunner::ProgramRunner &programRunner,
                        netcom::Proxy::Proxy &proxy);

/*
 * Set the counters of the IngestProxy that STATISTICS reports.
 */
void setIngestStatistics(netcom::ProgramRunner::ProgramRunner &programRunner,
                         const netcom::IngestProxy::IngestProxy &ingestProxy);

/*
 * Set the counters of the durable path that STATISTICS reports.
 */
void setDurableStatistics(netcom::ProgramRunner::ProgramRunner &programRunner,
                          const netcom::DurableIngest::DurableIngest &durableIngest);

/*
 * Set the counters of the legacy gateway that STATISTICS reports.
 */
void setGatewayStatistics(netcom::ProgramRunner::ProgramRunner &programRunner,
                          const netcom::LegacyGateway::LegacyGateway &legacyGateway);

/*
 * Set the counters of the ZAP handler that STATISTICS reports.
 */
void setZapStatistics(netcom::ProgramRunner::ProgramRunner &programRunner,
                      const netcom::ZapHandler::ZapHandler &zapHandler);

/*
 * Read the allow-list again and hand a changed configuration to the ZAP handler and the ACLs of the workers.
 */
void reloadAllowList(netcom::FleetSecurity::FleetSecurity &fleetSecurity,
                     netcom::ZapHandler::ZapHandler &zapHandler,
                     netcom::IngestProxy::IngestProxy *ingestProxy,
                     netcom::DurableIngest::DurableIngest *durableIngest);

/*
 * Print the rates of every prefix that had messages since the last counters.
 */
void printPrefixRates(
    const std::map<std::string, netcom::IngestProxy::PrefixCounter> &prefixCounters,
    const std::map<std::string, netcom::IngestProxy::PrefixCounter> &lastPrefixCounters,
    std::chrono::milliseconds elapsedTime);

/*
 * Stop a worker that was started and print its Closed line.
 */
void closeWorker(netcom::GenericWorker::GenericWorker *genericWorker, std::string_view className);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_fleet_proxy", versionText);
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

    // the ingest tier
    commandLine
        .addTextOption("--mode",
                       "MODE",
                       "steerable runs the Proxy of netcom, metrics the IngestProxy with counters",
                       "metrics",
                       {"steerable", "metrics"});
    commandLine.addTextOption("--ingest",
                              "ENDPOINT",
                              "XSUB that the devices publish to",
                              "tcp://127.0.0.1:" + std::to_string(FleetSettings::PROXY_INGEST_PORT));
    commandLine.addTextOption("--public",
                              "ENDPOINT",
                              "XPUB of the dashboards, the cache and the analytics",
                              "tcp://127.0.0.1:" + std::to_string(FleetSettings::PROXY_PUBLIC_PORT));
    commandLine.addTextOption("--alerter",
                              "ENDPOINT",
                              "lossless XPUB of the alerter, empty for none",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::PROXY_ALERTER_PORT));
    commandLine.addTextOption("--capture",
                              "ENDPOINT",
                              "capture PUB of the steerable mode, empty for none",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::PROXY_CAPTURE_PORT));
    commandLine.addTextOption("--durable-input",
                              "ENDPOINT",
                              "PULL that the devices push batches to, empty for no durable path",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::PROXY_DURABLE_INGEST_PORT));
    commandLine.addTextOption("--durable-output",
                              "ENDPOINT",
                              "PUSH that the recorders pull batches from",
                              "tcp://127.0.0.1:"
                                  + std::to_string(FleetSettings::PROXY_DURABLE_OUTPUT_PORT));
    commandLine.addTextOption("--legacy",
                              "ENDPOINT",
                              "STREAM endpoint of the legacy gateway, empty for none",
                              "");
    commandLine.addTextOption(
        "--upstream",
        "ENDPOINT",
        "XSUB of a central proxy that this regional proxy forwards to, empty for none",
        "");
    commandLine.addNumberOption("--node",
                                "N",
                                "proxy node, adds the node port offset times N to every port",
                                0,
                                0,
                                FleetSettings::MAXIMUM_PROXY_NODE);
    commandLine.addNumberOption("--prefix-depth",
                                "N",
                                "topic levels of a counted prefix",
                                FleetSettings::DEFAULT_PREFIX_DEPTH,
                                1,
                                FleetDefinitions::TOPIC_LEVEL_COUNT);
    commandLine
        .addNumberOption("--interval",
                         "SECONDS",
                         "seconds between two lines of the per-prefix rates of the metrics mode",
                         1,
                         1,
                         3600);

    // the secured mode
    commandLine.addTextOption("--keys", "DIR", "key pair of the proxy, empty for no CURVE", "");
    commandLine
        .addTextOption("--allow-list",
                       "FILE",
                       "allow-list of the devices and the consumers, read again when it changes",
                       "");
    ProgramRunner::addControlOption(commandLine,
                                    "tcp://127.0.0.1:"
                                        + std::to_string(FleetSettings::PROXY_CONTROL_PORT));

    // notes of the usage text
    commandLine.addNote("--node moves the default ports only, a given endpoint stays as it is.");
    commandLine.addNote("--mode steerable has no socket options, so it takes no --keys, "
                        "--allow-list, --upstream or --alerter.");
    commandLine.addNote(
        "--keys and --allow-list go together: the proxy key pair is fleet-proxy in DIR.");
    commandLine.addNote("--upstream and --legacy connect with the key pair of the proxy, the "
                        "allow-list names it in a gateway line.");
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // the steerable mode runs the library Proxy, which has no socket options for CURVE, ACLs or a second XPUB
    const bool steerable = commandLine.getText("--mode") == "steerable";
    const std::string keyDirectory = commandLine.getText("--keys");
    const std::string allowListPath = commandLine.getText("--allow-list");
    if (steerable && !keyDirectory.empty()) {
        return commandLine.refuse("--mode steerable takes no --keys, the library Proxy has no "
                                  "socket options, use --mode metrics");
    }
    if (steerable
        && (!allowListPath.empty() || !commandLine.getText("--upstream").empty()
            || (commandLine.getGiven("--alerter") && !commandLine.getText("--alerter").empty()))) {
        return commandLine.refuse("--allow-list, --upstream and --alerter need --mode metrics");
    }

    // the keys and the allow-list secure the proxy together
    if (keyDirectory.empty() != allowListPath.empty()) {
        return commandLine.refuse("--keys and --allow-list go together");
    }

    // key pair of the proxy must load in the secured mode
    CurveKeyPair::CurveKeyPair proxyKeyPair;
    if (!keyDirectory.empty()) {
        const KeyStore::KeyStore keyStore(keyDirectory);
        const CurveKeys::KeyStatusType keyStatusType
            = keyStore.loadKeyPair(std::string(FleetSettings::PROXY_KEY_NAME), proxyKeyPair);
        if (keyStatusType != CurveKeys::KeyStatusType::VALID) {
            // warn the user
            Utils::printErrorLine("netcom_fleet_proxy: can not load the key pair "
                                  + std::string(FleetSettings::PROXY_KEY_NAME) + " of "
                                  + keyDirectory + ": "
                                  + std::string(CurveKeys::fromKeyStatusType(keyStatusType)));

            // do not proceed further
            return CommonSettings::FAILED_EXIT_CODE;
        }
    }

    // allow-list must parse in the secured mode
    std::unique_ptr<FleetSecurity::FleetSecurity> fleetSecurity(nullptr);
    std::shared_ptr<const TopicAccessTable::TopicAccessTable> topicAccessTable(nullptr);
    if (!allowListPath.empty()) {
        fleetSecurity.reset(new FleetSecurity::FleetSecurity(allowListPath));
        bool changed = false;
        std::string errorText;
        if (!fleetSecurity->reload(changed, errorText)) {
            // warn the user
            Utils::printErrorLine("netcom_fleet_proxy: can not read the allow-list " + allowListPath
                                  + ": " + errorText);

            // do not proceed further
            return CommonSettings::FAILED_EXIT_CODE;
        }
        topicAccessTable = fleetSecurity->getTopicAccessTable();
    }

    // the control endpoint answers STATUS, STATISTICS and STOP and moves with the node too
    const uint16_t portOffset = static_cast<uint16_t>(FleetSettings::PROXY_NODE_PORT_OFFSET
                                                      * commandLine.getNumber("--node"));
    const std::string controlEndpoint = getNodeEndpoint(commandLine,
                                                        CommonSettings::CONTROL_OPTION,
                                                        FleetSettings::PROXY_CONTROL_PORT,
                                                        portOffset);
    HostClock::HostClock hostClock;
    Context::Context context;
    ProgramRunner::ProgramRunner programRunner(context, hostClock, "netcom_fleet_proxy");
    if (!programRunner.start(controlEndpoint)) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // ZAP must answer before the first secured bind, without it libzmq lets every client that knows the server key in
    std::unique_ptr<ZapHandler::ZapHandler> zapHandler(nullptr);
    std::unique_ptr<Proxy::Proxy> proxy(nullptr);
    std::unique_ptr<IngestProxy::IngestProxy> ingestProxy(nullptr);
    std::unique_ptr<DurableIngest::DurableIngest> durableIngest(nullptr);
    std::unique_ptr<LegacyGateway::LegacyGateway> legacyGateway(nullptr);
    bool workersStarted = true;
    if (fleetSecurity != nullptr) {
        zapHandler.reset(
            new ZapHandler::ZapHandler(context, hostClock, fleetSecurity->getAccessPolicy()));
        workersStarted = zapHandler->start();
    }

    // the live path of the mode, then the durable path and the gateway that feeds both of them
    if (workersStarted) {
        workersStarted = steerable ? startProxy(commandLine, context, hostClock, proxy)
                                   : startIngestProxy(commandLine,
                                                      context,
                                                      hostClock,
                                                      proxyKeyPair,
                                                      topicAccessTable,
                                                      ingestProxy);
    }
    if (workersStarted) {
        workersStarted = startDurableIngest(commandLine,
                                            context,
                                            hostClock,
                                            proxyKeyPair,
                                            topicAccessTable,
                                            durableIngest);
    }
    if (workersStarted) {
        const std::string liveEndpoint = proxy != nullptr ? proxy->getFrontendEndpoint()
                                                          : ingestProxy->getIngestEndpoint();
        const std::string durableEndpoint = durableIngest != nullptr
                                                ? durableIngest->getInputEndpoint()
                                                : std::string();
        workersStarted = startLegacyGateway(commandLine,
                                            context,
                                            hostClock,
                                            proxyKeyPair,
                                            liveEndpoint,
                                            durableEndpoint,
                                            legacyGateway);
    }

    // serve the control endpoint, reload the allow-list and print the rates until a stop or a failed worker
    const std::chrono::milliseconds rateInterval(
        static_cast<std::chrono::milliseconds::rep>(commandLine.getNumber("--interval") * 1000));
    std::chrono::milliseconds lastReloadTime = hostClock.getTime();
    std::chrono::milliseconds lastRateTime = lastReloadTime;
    std::map<std::string, IngestProxy::PrefixCounter> lastPrefixCounters;
    bool workersRunning = workersStarted;
    while (workersRunning && programRunner.serve(Settings::POLL_PERIOD_MSEC)) {
        // every worker must still run, a worker that ended ends the program
        workersRunning = getWorkerRunning(zapHandler.get()) && getWorkerRunning(proxy.get())
                         && getWorkerRunning(ingestProxy.get())
                         && getWorkerRunning(durableIngest.get())
                         && getWorkerRunning(legacyGateway.get());
        if (!workersRunning) {
            Utils::printErrorLine("netcom_fleet_proxy: a worker ended, the proxy stops");
            break;
        }

        // set the counters of STATISTICS
        if (proxy != nullptr) {
            setProxyStatistics(programRunner, *proxy);
        }
        if (ingestProxy != nullptr) {
            setIngestStatistics(programRunner, *ingestProxy);
        }
        if (durableIngest != nullptr) {
            setDurableStatistics(programRunner, *durableIngest);
        }
        if (legacyGateway != nullptr) {
            setGatewayStatistics(programRunner, *legacyGateway);
        }
        if (zapHandler != nullptr) {
            setZapStatistics(programRunner, *zapHandler);
        }

        // read the allow-list again after its period
        const std::chrono::milliseconds currentTime = hostClock.getTime();
        if (fleetSecurity != nullptr && zapHandler != nullptr
            && currentTime - lastReloadTime >= FleetSettings::ALLOW_LIST_RELOAD_PERIOD_MSEC) {
            lastReloadTime = currentTime;
            reloadAllowList(*fleetSecurity, *zapHandler, ingestProxy.get(), durableIngest.get());
        }

        // print the rates of the prefixes after the interval
        if (ingestProxy != nullptr && currentTime - lastRateTime >= rateInterval) {
            const std::map<std::string, IngestProxy::PrefixCounter> prefixCounters
                = ingestProxy->getPrefixCounters();
            printPrefixRates(prefixCounters, lastPrefixCounters, currentTime - lastRateTime);
            lastPrefixCounters = prefixCounters;
            lastRateTime = currentTime;
        }
    }

    // close in the reverse order, ZAP last when no secured socket is left
    closeWorker(legacyGateway.get(), "LegacyGateway");
    closeWorker(durableIngest.get(), "DurableIngest");
    closeWorker(ingestProxy.get(), "IngestProxy");
    closeWorker(proxy.get(), "Proxy");
    closeWorker(zapHandler.get(), "ZapHandler");
    programRunner.close();

    // program ran successfully unless a worker failed to start or ended on its own
    return workersRunning ? CommonSettings::SUCCEEDED_EXIT_CODE : CommonSettings::FAILED_EXIT_CODE;
}

std::string getNodeEndpoint(const netcom::CommandLine::CommandLine &commandLine,
                            const std::string_view optionName,
                            const uint16_t defaultPort,
                            const uint16_t portOffset)
{
    using namespace netcom;

    // a given endpoint stays as it is
    if (commandLine.getGiven(optionName)) {
        return commandLine.getText(optionName);
    }

    // the default port moves by the offset of the node
    return Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS,
                                    static_cast<uint16_t>(defaultPort + portOffset));
}

netcom::SocketOptions::SocketOptions getServerSocketOptions(
    const netcom::CurveKeyPair::CurveKeyPair &proxyKeyPair, const std::string_view zapDomain)
{
    using namespace netcom;

    // an open socket without a key pair
    SocketOptions::SocketOptions socketOptions;
    if (proxyKeyPair.publicKey.empty()) {
        return socketOptions;
    }

    // CURVE server of the domain, ZAP names the User-Id of every connection
    socketOptions.mechanismType = Definitions::MechanismType::CURVE;
    socketOptions.curveServer = true;
    socketOptions.curvePublicKey = proxyKeyPair.publicKey;
    socketOptions.curveSecretKey = proxyKeyPair.secretKey;
    socketOptions.zapDomain = std::string(zapDomain);
    return socketOptions;
}

netcom::SocketOptions::SocketOptions getClientSocketOptions(
    const netcom::CurveKeyPair::CurveKeyPair &proxyKeyPair)
{
    using namespace netcom;

    // an open socket without a key pair
    SocketOptions::SocketOptions socketOptions;
    if (proxyKeyPair.publicKey.empty()) {
        return socketOptions;
    }

    // CURVE client of a proxy, every proxy of the fleet shares the key pair
    socketOptions.mechanismType = Definitions::MechanismType::CURVE;
    socketOptions.curvePublicKey = proxyKeyPair.publicKey;
    socketOptions.curveSecretKey = proxyKeyPair.secretKey;
    socketOptions.curveServerKey = proxyKeyPair.publicKey;
    return socketOptions;
}

bool startProxy(const netcom::CommandLine::CommandLine &commandLine,
                netcom::Context::Context &context,
                const netcom::Clock::Clock &clock,
                std::unique_ptr<netcom::Proxy::Proxy> &proxy)
{
    using namespace netcom;

    // XSUB of the devices, XPUB of the consumers and the capture PUB of the node
    const uint16_t portOffset = static_cast<uint16_t>(FleetSettings::PROXY_NODE_PORT_OFFSET
                                                      * commandLine.getNumber("--node"));
    Proxy::ProxyConfiguration proxyConfiguration;
    proxyConfiguration.frontendEndpoint = getNodeEndpoint(commandLine,
                                                          "--ingest",
                                                          FleetSettings::PROXY_INGEST_PORT,
                                                          portOffset);
    proxyConfiguration.backendEndpoint = getNodeEndpoint(commandLine,
                                                         "--public",
                                                         FleetSettings::PROXY_PUBLIC_PORT,
                                                         portOffset);
    proxyConfiguration.captureEndpoint = getNodeEndpoint(commandLine,
                                                         "--capture",
                                                         FleetSettings::PROXY_CAPTURE_PORT,
                                                         portOffset);

    // the Proxy must start
    proxy.reset(new Proxy::Proxy(context, clock, "fleet-proxy", proxyConfiguration));
    if (!proxy->start()) {
        Utils::printErrorLine("netcom_fleet_proxy: the Proxy can not start");
        return false;
    }

    // print the bound endpoints
    ProgramRunner::printStarted("Proxy", proxy->getFrontendEndpoint());
    ProgramRunner::printStarted("Proxy", proxy->getBackendEndpoint());
    if (!proxyConfiguration.captureEndpoint.empty()) {
        ProgramRunner::printStarted("Proxy", proxy->getCaptureEndpoint());
    }

    // the Proxy started successfully
    return true;
}

bool startIngestProxy(
    const netcom::CommandLine::CommandLine &commandLine,
    netcom::Context::Context &context,
    const netcom::Clock::Clock &clock,
    const netcom::CurveKeyPair::CurveKeyPair &proxyKeyPair,
    const std::shared_ptr<const netcom::TopicAccessTable::TopicAccessTable> &topicAccessTable,
    std::unique_ptr<netcom::IngestProxy::IngestProxy> &ingestProxy)
{
    using namespace netcom;

    // endpoints of the node, the upstream endpoint is never a default
    const uint16_t portOffset = static_cast<uint16_t>(FleetSettings::PROXY_NODE_PORT_OFFSET
                                                      * commandLine.getNumber("--node"));
    IngestProxy::IngestProxyConfiguration ingestProxyConfiguration;
    ingestProxyConfiguration.ingestEndpoint = getNodeEndpoint(commandLine,
                                                              "--ingest",
                                                              FleetSettings::PROXY_INGEST_PORT,
                                                              portOffset);
    ingestProxyConfiguration.publicEndpoint = getNodeEndpoint(commandLine,
                                                              "--public",
                                                              FleetSettings::PROXY_PUBLIC_PORT,
                                                              portOffset);
    ingestProxyConfiguration.alerterEndpoint = getNodeEndpoint(commandLine,
                                                               "--alerter",
                                                               FleetSettings::PROXY_ALERTER_PORT,
                                                               portOffset);
    ingestProxyConfiguration.upstreamEndpoint = commandLine.getText("--upstream");
    ingestProxyConfiguration.prefixDepth = static_cast<size_t>(
        commandLine.getNumber("--prefix-depth"));

    // every XPUB and the XSUB are CURVE servers of their own ZAP domain in the secured mode
    ingestProxyConfiguration.ingestSocketOptions
        = getServerSocketOptions(proxyKeyPair, FleetSettings::DEVICES_ZAP_DOMAIN);
    ingestProxyConfiguration.publicSocketOptions
        = getServerSocketOptions(proxyKeyPair, FleetSettings::LIVE_ZAP_DOMAIN);
    ingestProxyConfiguration.alerterSocketOptions
        = getServerSocketOptions(proxyKeyPair, FleetSettings::ALERTER_ZAP_DOMAIN);

    // IngestProxy must start with its table, which chooses the mode of the public XPUB
    ingestProxy.reset(
        new IngestProxy::IngestProxy(context, clock, "fleet-ingest", ingestProxyConfiguration));
    ingestProxy->setTopicAccessTable(topicAccessTable);
    if (!ingestProxy->start()) {
        Utils::printErrorLine("netcom_fleet_proxy: the IngestProxy can not start");
        return false;
    }

    // print the bound endpoints
    ProgramRunner::printStarted("IngestProxy", ingestProxy->getIngestEndpoint());
    ProgramRunner::printStarted("IngestProxy", ingestProxy->getPublicEndpoint());
    if (!ingestProxy->getAlerterEndpoint().empty()) {
        ProgramRunner::printStarted("IngestProxy", ingestProxy->getAlerterEndpoint());
    }

    // IngestProxy started successfully
    return true;
}

bool startDurableIngest(
    const netcom::CommandLine::CommandLine &commandLine,
    netcom::Context::Context &context,
    const netcom::Clock::Clock &clock,
    const netcom::CurveKeyPair::CurveKeyPair &proxyKeyPair,
    const std::shared_ptr<const netcom::TopicAccessTable::TopicAccessTable> &topicAccessTable,
    std::unique_ptr<netcom::DurableIngest::DurableIngest> &durableIngest)
{
    using namespace netcom;

    // durable path must be asked for
    const uint16_t portOffset = static_cast<uint16_t>(FleetSettings::PROXY_NODE_PORT_OFFSET
                                                      * commandLine.getNumber("--node"));
    const std::string inputEndpoint = getNodeEndpoint(commandLine,
                                                      "--durable-input",
                                                      FleetSettings::PROXY_DURABLE_INGEST_PORT,
                                                      portOffset);
    const std::string outputEndpoint = getNodeEndpoint(commandLine,
                                                       "--durable-output",
                                                       FleetSettings::PROXY_DURABLE_OUTPUT_PORT,
                                                       portOffset);
    if (inputEndpoint.empty()) {
        return true;
    }

    // DurableIngest must start, the devices push to it and the recorders pull from it
    durableIngest.reset(new DurableIngest::DurableIngest(
        context,
        clock,
        "fleet-durable",
        inputEndpoint,
        outputEndpoint,
        getServerSocketOptions(proxyKeyPair, FleetSettings::DEVICES_ZAP_DOMAIN),
        getServerSocketOptions(proxyKeyPair, FleetSettings::RECORDER_ZAP_DOMAIN)));
    durableIngest->setTopicAccessTable(topicAccessTable);
    if (!durableIngest->start()) {
        Utils::printErrorLine("netcom_fleet_proxy: the DurableIngest can not start");
        return false;
    }

    // print the bound endpoints
    ProgramRunner::printStarted("DurableIngest", durableIngest->getInputEndpoint());
    ProgramRunner::printStarted("DurableIngest", durableIngest->getOutputEndpoint());

    // DurableIngest started successfully
    return true;
}

bool startLegacyGateway(const netcom::CommandLine::CommandLine &commandLine,
                        netcom::Context::Context &context,
                        const netcom::Clock::Clock &clock,
                        const netcom::CurveKeyPair::CurveKeyPair &proxyKeyPair,
                        const std::string &liveEndpoint,
                        const std::string &durableEndpoint,
                        std::unique_ptr<netcom::LegacyGateway::LegacyGateway> &legacyGateway)
{
    using namespace netcom;

    // gateway must be asked for
    const std::string legacyEndpoint = commandLine.getText("--legacy");
    if (legacyEndpoint.empty()) {
        return true;
    }

    // LegacyGateway must start, it connects to this proxy like a device with the key pair of the proxy
    legacyGateway.reset(new LegacyGateway::LegacyGateway(context,
                                                         clock,
                                                         "fleet-legacy",
                                                         legacyEndpoint,
                                                         liveEndpoint,
                                                         durableEndpoint,
                                                         getClientSocketOptions(proxyKeyPair)));
    if (!legacyGateway->start()) {
        Utils::printErrorLine("netcom_fleet_proxy: the LegacyGateway can not start");
        return false;
    }

    // print the bound endpoint
    ProgramRunner::printStarted("LegacyGateway", legacyGateway->getLegacyEndpoint());

    // LegacyGateway started successfully
    return true;
}

bool getWorkerRunning(const netcom::GenericWorker::GenericWorker *genericWorker)
{
    // worker must run when it was started
    return genericWorker == nullptr || genericWorker->getRunning();
}

void setProxyStatistics(netcom::ProgramRunner::ProgramRunner &programRunner,
                        netcom::Proxy::Proxy &proxy)
{
    using namespace netcom;

    // the Proxy must answer its STATISTICS command
    Proxy::ProxyStatistics proxyStatistics;
    if (!proxy.getStatistics(proxyStatistics)) {
        return;
    }

    // the eight counters in their order
    programRunner.setStatistic("frontend_received_messages",
                               proxyStatistics.frontendReceivedMessageCount);
    programRunner.setStatistic("frontend_received_bytes", proxyStatistics.frontendReceivedByteCount);
    programRunner.setStatistic("frontend_sent_messages", proxyStatistics.frontendSentMessageCount);
    programRunner.setStatistic("frontend_sent_bytes", proxyStatistics.frontendSentByteCount);
    programRunner.setStatistic("backend_received_messages",
                               proxyStatistics.backendReceivedMessageCount);
    programRunner.setStatistic("backend_received_bytes", proxyStatistics.backendReceivedByteCount);
    programRunner.setStatistic("backend_sent_messages", proxyStatistics.backendSentMessageCount);
    programRunner.setStatistic("backend_sent_bytes", proxyStatistics.backendSentByteCount);
}

void setIngestStatistics(netcom::ProgramRunner::ProgramRunner &programRunner,
                         const netcom::IngestProxy::IngestProxy &ingestProxy)
{
    using namespace netcom;

    // counters of the IngestProxy
    const IngestProxy::IngestStatistics ingestStatistics = ingestProxy.getIngestStatistics();
    programRunner.setStatistic("ingest_messages", ingestStatistics.ingestCount);
    programRunner.setStatistic("ingest_bytes", ingestStatistics.ingestByteCount);
    programRunner.setStatistic("forwarded", ingestStatistics.forwardedCount);
    programRunner.setStatistic("alerter_sent", ingestStatistics.alerterSentCount);
    programRunner.setStatistic("alerter_pending", ingestStatistics.alerterPendingCount);
    programRunner.setStatistic("alerter_dropped", ingestStatistics.alerterDroppedCount);
    programRunner.setStatistic("upstream_sent", ingestStatistics.upstreamSentCount);
    programRunner.setStatistic("subscriptions", ingestStatistics.subscriptionCount);
    programRunner.setStatistic("unsubscriptions", ingestStatistics.unsubscriptionCount);
    programRunner.setStatistic("forged", ingestStatistics.forgedCount);
    programRunner.setStatistic("refused_subscriptions", ingestStatistics.refusedSubscriptionCount);
    programRunner.setStatistic("malformed", ingestStatistics.malformedCount);
    programRunner.setStatistic("prefixes", ingestStatistics.prefixCount);
    programRunner.setStatistic("other_prefix_messages", ingestStatistics.otherPrefixCount);
}

void setDurableStatistics(netcom::ProgramRunner::ProgramRunner &programRunner,
                          const netcom::DurableIngest::DurableIngest &durableIngest)
{
    using namespace netcom;

    // counters of the durable path
    const DurableIngest::DurableStatistics durableStatistics = durableIngest.getDurableStatistics();
    programRunner.setStatistic("durable_received", durableStatistics.receivedCount);
    programRunner.setStatistic("durable_sent", durableStatistics.sentCount);
    programRunner.setStatistic("durable_blocked", durableStatistics.blockedCount);
    programRunner.setStatistic("durable_forged", durableStatistics.forgedCount);
    programRunner.setStatistic("durable_malformed", durableStatistics.malformedCount);
}

void setGatewayStatistics(netcom::ProgramRunner::ProgramRunner &programRunner,
                          const netcom::LegacyGateway::LegacyGateway &legacyGateway)
{
    using namespace netcom;

    // counters of the legacy gateway
    const LegacyGateway::GatewayStatistics gatewayStatistics = legacyGateway.getGatewayStatistics();
    programRunner.setStatistic("legacy_connections", gatewayStatistics.connectionCount);
    programRunner.setStatistic("legacy_accepted", gatewayStatistics.acceptedCount);
    programRunner.setStatistic("legacy_refused", gatewayStatistics.refusedCount);
    programRunner.setStatistic("legacy_frames", gatewayStatistics.frameCount);
    programRunner.setStatistic("legacy_samples", gatewayStatistics.sampleCount);
    programRunner.setStatistic("legacy_batches", gatewayStatistics.batchCount);
    programRunner.setStatistic("legacy_given_up", gatewayStatistics.givenUpBatchCount);
    programRunner.setStatistic("legacy_crc_errors", gatewayStatistics.crcErrorCount);
    programRunner.setStatistic("legacy_skipped_bytes", gatewayStatistics.skippedByteCount);
    programRunner.setStatistic("legacy_abusive", gatewayStatistics.abusiveCount);
    programRunner.setStatistic("legacy_impostors", gatewayStatistics.impostorCount);
    programRunner.setStatistic("legacy_idle", gatewayStatistics.idleCount);
    programRunner.setStatistic("legacy_invalid", gatewayStatistics.invalidCount);
}

void setZapStatistics(netcom::ProgramRunner::ProgramRunner &programRunner,
                      const netcom::ZapHandler::ZapHandler &zapHandler)
{
    // counters of the ZAP handler, a denial is a key outside the allow-list or the wrong class of a key
    programRunner.setStatistic("zap_allowed", zapHandler.getAllowedCount());
    programRunner.setStatistic("zap_denied", zapHandler.getDeniedCount());
    programRunner.setStatistic("zap_malformed", zapHandler.getMalformedCount());
}

void reloadAllowList(netcom::FleetSecurity::FleetSecurity &fleetSecurity,
                     netcom::ZapHandler::ZapHandler &zapHandler,
                     netcom::IngestProxy::IngestProxy *ingestProxy,
                     netcom::DurableIngest::DurableIngest *durableIngest)
{
    using namespace netcom;

    // allow-list must read and parse, a bad file keeps the last good configuration
    bool changed = false;
    std::string errorText;
    if (!fleetSecurity.reload(changed, errorText)) {
        // warn the user
        const std::string warningMessage = "The allow-list keeps its last configuration: "
                                           + errorText;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return;
    }

    // configuration must have changed
    if (!changed) {
        return;
    }

    // ZAP decides the next handshakes, the tables revoke the rights of the open connections at once
    zapHandler.reloadAccessPolicy(fleetSecurity.getAccessPolicy());
    const std::shared_ptr<const TopicAccessTable::TopicAccessTable> topicAccessTable
        = fleetSecurity.getTopicAccessTable();
    if (ingestProxy != nullptr) {
        ingestProxy->setTopicAccessTable(topicAccessTable);
    }
    if (durableIngest != nullptr) {
        durableIngest->setTopicAccessTable(topicAccessTable);
    }

    // notify the user
    Utils::printLine("Reloaded the allow-list " + fleetSecurity.getAllowListPath());
}

void printPrefixRates(
    const std::map<std::string, netcom::IngestProxy::PrefixCounter> &prefixCounters,
    const std::map<std::string, netcom::IngestProxy::PrefixCounter> &lastPrefixCounters,
    const std::chrono::milliseconds elapsedTime)
{
    using namespace netcom;

    // milliseconds of a second, for the rates per second
    static constexpr double millisecondsPerSecond = 1000.0;
    static constexpr int rateDecimalCount = 1;

    // interval must have a length
    if (elapsedTime <= std::chrono::milliseconds::zero()) {
        return;
    }
    const double elapsedSeconds = static_cast<double>(elapsedTime.count()) / millisecondsPerSecond;

    // one line per prefix with messages in the interval
    std::for_each(
        prefixCounters.cbegin(),
        prefixCounters.cend(),
        [&lastPrefixCounters, &elapsedSeconds](
            const std::pair<const std::string, IngestProxy::PrefixCounter> &prefixCounter) {
            // counters of the last line, zero for a new prefix
            IngestProxy::PrefixCounter lastPrefixCounter;
            const std::map<std::string, IngestProxy::PrefixCounter>::const_iterator lastCounter
                = lastPrefixCounters.find(prefixCounter.first);
            if (lastCounter != lastPrefixCounters.cend()) {
                lastPrefixCounter = lastCounter->second;
            }

            // prefix must have had messages in the interval
            const uint64_t messageCount = prefixCounter.second.messageCount
                                          - lastPrefixCounter.messageCount;
            const uint64_t byteCount = prefixCounter.second.byteCount - lastPrefixCounter.byteCount;
            if (messageCount == 0) {
                return;
            }

            // print the rates
            Utils::printLine(
                "Rate of " + prefixCounter.first + ": "
                + Utils::getDecimalText(static_cast<double>(messageCount) / elapsedSeconds,
                                        rateDecimalCount)
                + " messages/s, "
                + Utils::getDecimalText(static_cast<double>(byteCount) / elapsedSeconds,
                                        rateDecimalCount)
                + " bytes/s");
        });
}

void closeWorker(netcom::GenericWorker::GenericWorker *genericWorker,
                 const std::string_view className)
{
    // worker must have been made
    if (genericWorker == nullptr) {
        return;
    }

    // stop the thread and print the line that scripts wait for
    genericWorker->stop();
    netcom::Utils::printLine("Closed " + std::string(className));
}
