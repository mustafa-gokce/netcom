#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <functional>
#include <map>
#include <numeric>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zmq.hpp>

#include "../../../core/include/Clock.h"
#include "../../../core/include/Definitions.h"
#include "../../../core/include/Endpoint.h"
#include "../../../core/include/HostClock.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/Envelope.h"
#include "../../../patterns/include/SequenceTracker.h"
#include "../../../transport/include/Context.h"
#include "../../../transport/include/Poller.h"
#include "../../../transport/include/Socket.h"
#include "../../../transport/include/SocketOptions.h"
#include "../../common/include/CommandLine.h"
#include "../../common/include/CommonSettings.h"
#include "../include/DurableIngest.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetMessages.h"
#include "../include/FleetSettings.h"
#include "../include/IngestProxy.h"

/*
 * Add the options of the program to its command line.
 */
void addOptions(netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the program with its parsed command line and get its exit code.
 */
[[nodiscard]] int run(const netcom::CommandLine::CommandLine &commandLine);

/*
 * Run the load of a size with the devices, the proxy, the durable path and the consumers in this process.
 * The driver thread plays the devices, the proxy, the durable path and the consumers run one thread each.
 * Print the invariant and measured lines and get whether every invariant held.
 */
[[nodiscard]] bool runLoad(const std::string &size, uint32_t seed);

/*
 * Receive the public feed, the alerter feed and the recorder batches in one thread until the driver stops it.
 * Every stream is tracked by its sequences, the latency of the public feed lands in a histogram of milliseconds.
 */
void runConsumers(netcom::Context::Context &context,
                  const netcom::Clock::Clock &clock,
                  const std::string &publicEndpoint,
                  const std::string &alerterEndpoint,
                  const std::string &alerterPrefix,
                  const std::string &recorderEndpoint,
                  const std::atomic<bool> &consumersRunning,
                  std::atomic<bool> &consumersReady,
                  std::atomic<uint64_t> &publicReceivedCount,
                  std::atomic<uint64_t> &publicMissingCount,
                  std::atomic<uint64_t> &publicDuplicateCount,
                  std::atomic<uint64_t> &alerterReceivedCount,
                  std::atomic<uint64_t> &alerterMissingCount,
                  std::atomic<uint64_t> &alerterDuplicateCount,
                  std::atomic<uint64_t> &recorderReceivedCount,
                  std::atomic<uint64_t> &recorderMissingCount,
                  std::atomic<uint64_t> &recorderDuplicateCount,
                  std::vector<uint64_t> &latencyCounts);

/*
 * Receive a burst of messages of a socket and track the sequence of every one of them.
 * A histogram that is not empty counts the latency of every message in milliseconds, the last bucket takes the rest.
 */
void receiveBurst(netcom::Socket::Socket &socket,
                  const netcom::Clock::Clock &clock,
                  netcom::SequenceTracker::SequenceTracker &sequenceTracker,
                  std::atomic<uint64_t> &receivedCount,
                  std::atomic<uint64_t> &missingCount,
                  std::atomic<uint64_t> &duplicateCount,
                  std::vector<uint64_t> &latencyCounts);

/*
 * Send publications of the devices round robin over their topics, every topic numbers its own sequence from 1.
 */
void sendPublications(netcom::Socket::Socket &publisherSocket,
                      const netcom::Clock::Clock &clock,
                      const std::vector<std::string> &topics,
                      const std::vector<bool> &alerterTopics,
                      std::vector<uint64_t> &topicSequences,
                      std::mt19937 &randomEngine,
                      uint64_t publicationCount,
                      size_t &topicIndex,
                      uint64_t &sentCount,
                      uint64_t &alerterSentCount);

/*
 * Push the batch that waits and the batches of the devices that are due, a refused batch waits for the next call.
 */
void sendBatches(netcom::Socket::Socket &batchSocket,
                 const netcom::Clock::Clock &clock,
                 const std::vector<std::string> &deviceNames,
                 std::vector<uint64_t> &batchSequences,
                 std::vector<std::chrono::milliseconds> &nextBatchTimes,
                 std::vector<zmq::message_t> &pendingBatchFrames,
                 bool &batchPending,
                 uint64_t &batchSentCount);

/*
 * Wait until a condition holds, checking it every few milliseconds, and get false at the timeout.
 */
[[nodiscard]] bool waitUntil(const std::function<bool()> &condition,
                             std::chrono::milliseconds timeout);

/*
 * Get the latency below which a share of the histogram lies, in milliseconds.
 */
[[nodiscard]] uint64_t getLatencyPercentile(const std::vector<uint64_t> &latencyCounts,
                                            double share);

/*
 * Print an invariant line and get whether it held.
 */
bool printInvariant(const std::string &name, bool held, const std::string &detail);

/*
 * Print a measured line of the size.
 */
void printMeasured(const std::string &size,
                   const std::string &name,
                   const std::string &value,
                   const std::string &unit);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // command line must be valid, the usage text and the version answer on the standard output
    const std::string versionText = std::string(APP_VERSION_STRING) + " (" + APP_GIT_HASH + ")";
    CommandLine::CommandLine commandLine("netcom_fleet_load", versionText);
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

    // the size of the run
    commandLine.addTextOption("--size",
                              "SIZE",
                              "smoke for CI, full for the knee, soak for the memory band",
                              "smoke",
                              {"smoke", "full", "soak"});
    commandLine.addNumberOption("--seed", "N", "seed of the devices", 1, 0, UINT32_MAX);
    commandLine.addNote("prints invariant,fleet,NAME,ok|FAILED,DETAIL and "
                        "measured,fleet,size=SIZE,NAME,VALUE,UNIT lines");
    commandLine.addNote(
        "devices, proxy, durable path and consumers share this process on tcp://127.0.0.1:*");
}

int run(const netcom::CommandLine::CommandLine &commandLine)
{
    using namespace netcom;

    // run the load of the size, every invariant must hold
    const std::string size = commandLine.getText("--size");
    const uint32_t seed = static_cast<uint32_t>(commandLine.getNumber("--seed"));
    return runLoad(size, seed) ? CommonSettings::SUCCEEDED_EXIT_CODE
                               : CommonSettings::FAILED_EXIT_CODE;
}

bool runLoad(const std::string &size, const uint32_t seed)
{
    using namespace netcom;

    // limits of the waits of the driver and the shape of the devices
    static constexpr std::chrono::milliseconds startTimeout = std::chrono::milliseconds(5000);
    static constexpr std::chrono::milliseconds settleTimeout = std::chrono::milliseconds(10000);
    static constexpr std::chrono::milliseconds synchroniseTimeout = std::chrono::milliseconds(2000);
    static constexpr std::chrono::milliseconds drainTimeout = std::chrono::milliseconds(10000);
    static constexpr std::chrono::milliseconds slicePeriod = std::chrono::milliseconds(10);
    static constexpr std::chrono::milliseconds maximumSliceLag = std::chrono::milliseconds(100);
    static constexpr size_t synchroniseAttemptCount = 5;
    static constexpr size_t quietCheckCount = 5;
    static constexpr size_t latencyBucketCount = 10001;
    static constexpr int deviceSendHighWaterMark = 100000;
    static constexpr double millisecondsPerSecond = 1000.0;
    static constexpr double medianShare = 0.5;
    static constexpr double slowShare = 0.99;
    static constexpr int rateDecimalCount = 1;

    // rates of the steps: a geometric ramp, the soak holds the end rate of the smoke load
    const bool soak = size == "soak";
    const bool full = size == "full";
    const uint64_t startRate = FleetSettings::LOAD_START_RATE;
    const uint64_t endRate = full ? FleetSettings::FULL_LOAD_END_RATE
                                  : FleetSettings::SMOKE_LOAD_END_RATE;
    const size_t stepCount = soak ? static_cast<size_t>(FleetSettings::SOAK_DURATION_MSEC
                                                        / FleetSettings::LOAD_STEP_DURATION_MSEC)
                                  : FleetSettings::LOAD_STEP_COUNT;
    std::vector<double> stepRates;
    for (size_t stepIndex = 0; stepIndex < stepCount; ++stepIndex) {
        const double rampShare = stepCount > 1 ? static_cast<double>(stepIndex)
                                                     / static_cast<double>(stepCount - 1)
                                               : 1.0;
        stepRates.push_back(
            soak ? static_cast<double>(endRate)
                 : static_cast<double>(startRate)
                       * std::pow(static_cast<double>(endRate) / static_cast<double>(startRate),
                                  rampShare));
    }

    // one temperature topic per device over the sites, the alerter watches the first site
    std::vector<std::string> deviceNames;
    std::vector<std::string> topics;
    std::vector<bool> alerterTopics;
    for (size_t deviceIndex = 0; deviceIndex < FleetSettings::DEFAULT_DEVICE_COUNT; ++deviceIndex) {
        const size_t siteNumber = deviceIndex % FleetSettings::DEFAULT_SITE_COUNT + 1;
        const size_t deviceNumber = deviceIndex / FleetSettings::DEFAULT_SITE_COUNT + 1;
        deviceNames.push_back(FleetDefinitions::getDeviceName(siteNumber, deviceNumber));
        topics.push_back(FleetDefinitions::getTopic(deviceNames.back(),
                                                    FleetDefinitions::SensorKindType::TEMPERATURE));
        alerterTopics.push_back(siteNumber == 1);
    }
    const std::string alerterPrefix = FleetDefinitions::getTopicPrefix(topics.front(), 1);

    // the proxy and the durable path on ports of the system
    HostClock::HostClock hostClock;
    Context::Context context;
    const std::string wildcardEndpoint = Endpoint::getTcpWildcardEndpoint(
        Settings::LOOPBACK_ADDRESS);
    IngestProxy::IngestProxyConfiguration ingestProxyConfiguration;
    ingestProxyConfiguration.ingestEndpoint = wildcardEndpoint;
    ingestProxyConfiguration.publicEndpoint = wildcardEndpoint;
    ingestProxyConfiguration.alerterEndpoint = wildcardEndpoint;
    IngestProxy::IngestProxy ingestProxy(context,
                                         hostClock,
                                         "load-ingest",
                                         ingestProxyConfiguration);
    DurableIngest::DurableIngest durableIngest(context,
                                               hostClock,
                                               "load-durable",
                                               wildcardEndpoint,
                                               wildcardEndpoint,
                                               SocketOptions::SocketOptions(),
                                               SocketOptions::SocketOptions());
    if (!ingestProxy.start() || !durableIngest.start()) {
        return printInvariant("driver", false, "the proxy or the durable path can not start");
    }

    // the consumers in their own thread: a dashboard, the alerter and a recorder
    const std::string publicEndpoint = ingestProxy.getPublicEndpoint();
    const std::string alerterEndpoint = ingestProxy.getAlerterEndpoint();
    const std::string recorderEndpoint = durableIngest.getOutputEndpoint();
    std::atomic<bool> consumersRunning(true);
    std::atomic<bool> consumersReady(false);
    std::atomic<uint64_t> publicReceivedCount(0);
    std::atomic<uint64_t> publicMissingCount(0);
    std::atomic<uint64_t> publicDuplicateCount(0);
    std::atomic<uint64_t> alerterReceivedCount(0);
    std::atomic<uint64_t> alerterMissingCount(0);
    std::atomic<uint64_t> alerterDuplicateCount(0);
    std::atomic<uint64_t> recorderReceivedCount(0);
    std::atomic<uint64_t> recorderMissingCount(0);
    std::atomic<uint64_t> recorderDuplicateCount(0);
    std::vector<uint64_t> latencyCounts(latencyBucketCount, 0);
    std::thread consumerThread([&context,
                                &hostClock,
                                &publicEndpoint,
                                &alerterEndpoint,
                                &alerterPrefix,
                                &recorderEndpoint,
                                &consumersRunning,
                                &consumersReady,
                                &publicReceivedCount,
                                &publicMissingCount,
                                &publicDuplicateCount,
                                &alerterReceivedCount,
                                &alerterMissingCount,
                                &alerterDuplicateCount,
                                &recorderReceivedCount,
                                &recorderMissingCount,
                                &recorderDuplicateCount,
                                &latencyCounts]() {
        // receive every feed until the driver stops the consumers
        runConsumers(context,
                     hostClock,
                     publicEndpoint,
                     alerterEndpoint,
                     alerterPrefix,
                     recorderEndpoint,
                     consumersRunning,
                     consumersReady,
                     publicReceivedCount,
                     publicMissingCount,
                     publicDuplicateCount,
                     alerterReceivedCount,
                     alerterMissingCount,
                     alerterDuplicateCount,
                     recorderReceivedCount,
                     recorderMissingCount,
                     recorderDuplicateCount,
                     latencyCounts);
    });

    // the devices: a PUB of the live path and a PUSH of the durable path, which blocks instead of dropping
    Socket::Socket publisherSocket(context, Definitions::SocketType::PUB, "load.devices");
    Socket::Socket batchSocket(context, Definitions::SocketType::PUSH, "load.batches");
    SocketOptions::SocketOptions publisherSocketOptions;
    publisherSocketOptions.sendHighWaterMark = deviceSendHighWaterMark;
    SocketOptions::SocketOptions batchSocketOptions = DurableIngest::getDurableSocketOptions(
        SocketOptions::SocketOptions());
    batchSocketOptions.sendHighWaterMark = FleetSettings::DURABLE_HIGH_WATER_MARK;
    const bool devicesConnected = publisherSocket.open(publisherSocketOptions)
                                      == Definitions::SocketStatusType::OPENED
                                  && publisherSocket.connect(ingestProxy.getIngestEndpoint())
                                         == Definitions::SocketStatusType::CONNECTED
                                  && batchSocket.open(batchSocketOptions)
                                         == Definitions::SocketStatusType::OPENED
                                  && batchSocket.connect(durableIngest.getInputEndpoint())
                                         == Definitions::SocketStatusType::CONNECTED;
    std::mt19937 randomEngine(seed);
    std::vector<uint64_t> topicSequences(topics.size(), 0);
    std::vector<uint64_t> batchSequences(deviceNames.size(), 0);
    std::vector<std::chrono::milliseconds> nextBatchTimes;
    std::uniform_int_distribution<std::chrono::milliseconds::rep>
        batchOffsetDistribution(0, FleetSettings::BATCH_PERIOD_MSEC.count() - 1);
    const std::chrono::milliseconds batchStartTime = hostClock.getTime();
    for (size_t deviceIndex = 0; deviceIndex < deviceNames.size(); ++deviceIndex) {
        nextBatchTimes.push_back(
            batchStartTime + std::chrono::milliseconds(batchOffsetDistribution(randomEngine)));
    }
    std::vector<zmq::message_t> pendingBatchFrames;
    bool batchPending = false;
    uint64_t sentCount = 0;
    uint64_t alerterSentCount = 0;
    uint64_t batchSentCount = 0;

    // one publication per topic until the consumers saw the last sequence of every topic, a lost round is retried
    const auto synchronise = [&publisherSocket,
                              &hostClock,
                              &topics,
                              &alerterTopics,
                              &topicSequences,
                              &randomEngine,
                              &sentCount,
                              &alerterSentCount,
                              &publicReceivedCount,
                              &publicMissingCount,
                              &alerterReceivedCount,
                              &alerterMissingCount]() {
        // send rounds until one arrives whole
        for (size_t attemptIndex = 0; attemptIndex < synchroniseAttemptCount; ++attemptIndex) {
            size_t roundTopicIndex = 0;
            sendPublications(publisherSocket,
                             hostClock,
                             topics,
                             alerterTopics,
                             topicSequences,
                             randomEngine,
                             topics.size(),
                             roundTopicIndex,
                             sentCount,
                             alerterSentCount);
            const bool synchronised = waitUntil(
                [&sentCount,
                 &alerterSentCount,
                 &publicReceivedCount,
                 &publicMissingCount,
                 &alerterReceivedCount,
                 &alerterMissingCount]() noexcept {
                    // every sequence is either received or counted missing
                    return publicReceivedCount + publicMissingCount == sentCount
                           && alerterReceivedCount + alerterMissingCount == alerterSentCount;
                },
                synchroniseTimeout);
            if (synchronised) {
                return true;
            }
        }
        return false;
    };

    // wait until the queues of the proxy and the consumers are empty: a few checks in a row without a change
    const auto settle = [&ingestProxy, &publicReceivedCount, &alerterReceivedCount]() {
        // counters of the last check
        uint64_t lastIngestCount = 0;
        uint64_t lastReceivedCount = 0;
        size_t quietCount = 0;
        return waitUntil(
            [&ingestProxy,
             &publicReceivedCount,
             &alerterReceivedCount,
             &lastIngestCount,
             &lastReceivedCount,
             &quietCount]() {
                // proxy and consumers must be quiet and the alerter queue empty
                const IngestProxy::IngestStatistics ingestStatistics = ingestProxy
                                                                           .getIngestStatistics();
                const uint64_t receivedCount = publicReceivedCount + alerterReceivedCount;
                const bool quiet = ingestStatistics.ingestCount == lastIngestCount
                                   && receivedCount == lastReceivedCount
                                   && ingestStatistics.alerterPendingCount == 0;
                quietCount = quiet ? quietCount + 1 : 0;
                lastIngestCount = ingestStatistics.ingestCount;
                lastReceivedCount = receivedCount;
                return quietCount >= quietCheckCount;
            },
            settleTimeout);
    };

    // the consumers must subscribe, the proxy must forward their subscriptions and the first round must arrive
    const bool consumersStarted = devicesConnected
                                  && waitUntil(
                                      [&consumersReady]() noexcept {
                                          // consumer thread opened its sockets
                                          return consumersReady.load();
                                      },
                                      startTimeout)
                                  && waitUntil(
                                      [&ingestProxy]() {
                                          // proxy holds the subscription of the dashboard and the alerter
                                          return ingestProxy.getIngestStatistics().subscriptionCount
                                                 >= 2;
                                      },
                                      startTimeout)
                                  && synchronise();
    bool held = false;
    if (!consumersStarted) {
        held = printInvariant("driver", false, "the consumers did not receive the first round");
    }

    // run the steps
    else {
        // counters at the start of the measurement
        const uint64_t firstSentCount = sentCount;
        const uint64_t firstReceivedCount = publicReceivedCount;
        const uint64_t firstMissingCount = publicMissingCount;
        const uint64_t firstDuplicateCount = publicDuplicateCount;
        const uint64_t firstAlerterReceivedCount = alerterReceivedCount;
        const IngestProxy::IngestStatistics firstIngestStatistics = ingestProxy.getIngestStatistics();
        const std::map<std::string, IngestProxy::PrefixCounter> firstPrefixCounters
            = ingestProxy.getPrefixCounters();
        const std::clock_t firstProcessorTime = std::clock();
        bool everyStepSynchronised = true;
        bool dropSeen = false;
        double kneeRate = 0.0;
        double firstDropRate = 0.0;
        size_t topicIndex = 0;
        for (size_t stepIndex = 0; stepIndex < stepCount; ++stepIndex) {
            // counters at the start of the step
            const double stepRate = stepRates.at(stepIndex);
            const uint64_t stepReceivedCount = publicReceivedCount;
            const uint64_t stepMissingCount = publicMissingCount;
            const std::chrono::milliseconds stepStartTime = hostClock.getTime();
            const std::chrono::milliseconds stepEndTime = stepStartTime
                                                          + FleetSettings::LOAD_STEP_DURATION_MSEC;

            // send the publications of every slice at the rate of the step and the batches that are due
            std::chrono::milliseconds sliceTime = stepStartTime;
            double publicationCredit = 0.0;
            uint64_t stepSentCount = 0;
            while (sliceTime < stepEndTime) {
                publicationCredit += stepRate * static_cast<double>(slicePeriod.count())
                                     / millisecondsPerSecond;
                const uint64_t publicationCount = static_cast<uint64_t>(publicationCredit);
                publicationCredit -= static_cast<double>(publicationCount);
                sendPublications(publisherSocket,
                                 hostClock,
                                 topics,
                                 alerterTopics,
                                 topicSequences,
                                 randomEngine,
                                 publicationCount,
                                 topicIndex,
                                 sentCount,
                                 alerterSentCount);
                stepSentCount += publicationCount;
                sendBatches(batchSocket,
                            hostClock,
                            deviceNames,
                            batchSequences,
                            nextBatchTimes,
                            pendingBatchFrames,
                            batchPending,
                            batchSentCount);

                // wait for the next slice, a driver far behind starts again from now and never bursts
                sliceTime += slicePeriod;
                const std::chrono::milliseconds currentTime = hostClock.getTime();
                if (currentTime < sliceTime) {
                    std::this_thread::sleep_for(sliceTime - currentTime);
                } else if (currentTime - sliceTime > maximumSliceLag) {
                    sliceTime = currentTime;
                }
            }
            const std::chrono::milliseconds sendingTime = hostClock.getTime() - stepStartTime;

            // let the queues drain, then close the gaps at the end of every topic with a round
            [[maybe_unused]] const bool settled = settle();
            everyStepSynchronised = synchronise() && everyStepSynchronised;

            // the drops of the step are the missing sequences that the consumer counted
            const double offeredRate = static_cast<double>(stepSentCount) * millisecondsPerSecond
                                       / static_cast<double>(
                                           std::max(sendingTime.count(),
                                                    static_cast<std::chrono::milliseconds::rep>(1)));
            const uint64_t deliveredCount = publicReceivedCount.load() - stepReceivedCount;
            const uint64_t droppedCount = publicMissingCount.load() - stepMissingCount;
            if (droppedCount > 0 && !dropSeen) {
                dropSeen = true;
                firstDropRate = offeredRate;
            }
            if (!dropSeen) {
                kneeRate = offeredRate;
            }

            // print the step of a ramp
            if (!soak) {
                const std::string stepName = "step_" + std::string(stepIndex < 9 ? "0" : "")
                                             + std::to_string(stepIndex + 1);
                printMeasured(size,
                              stepName + "_offered_rate",
                              Utils::getDecimalText(offeredRate, rateDecimalCount),
                              "msg/s");
                printMeasured(size,
                              stepName + "_delivered",
                              std::to_string(deliveredCount),
                              "messages");
                printMeasured(size, stepName + "_dropped", std::to_string(droppedCount), "messages");
            }
        }
        const std::clock_t lastProcessorTime = std::clock();

        // the durable path must deliver every batch: push the one that waits, then wait for the recorder
        [[maybe_unused]] const bool batchesFlushed = waitUntil(
            [&batchSocket, &pendingBatchFrames, &batchPending, &batchSentCount]() {
                // batch that waits must go out
                if (batchPending
                    && batchSocket.send(pendingBatchFrames, true)
                           == Definitions::SocketStatusType::SENT) {
                    batchPending = false;
                    ++batchSentCount;
                }
                return !batchPending;
            },
            drainTimeout);
        [[maybe_unused]] const bool batchesRecorded = waitUntil(
            [&recorderReceivedCount, &recorderMissingCount, &batchSentCount]() noexcept {
                // every pushed batch is recorded or counted missing
                return recorderReceivedCount + recorderMissingCount >= batchSentCount;
            },
            drainTimeout);
        const DurableIngest::DurableStatistics durableStatistics = durableIngest
                                                                       .getDurableStatistics();
        held = printInvariant("durable loss 0",
                              recorderReceivedCount == batchSentCount && recorderMissingCount == 0
                                  && recorderDuplicateCount == 0,
                              "pushed " + std::to_string(batchSentCount) + ", recorded "
                                  + std::to_string(recorderReceivedCount) + ", missing "
                                  + std::to_string(recorderMissingCount) + ", blocked "
                                  + std::to_string(durableStatistics.blockedCount));

        // every publication is received or counted as a gap, none twice
        const uint64_t measuredSentCount = sentCount - firstSentCount;
        const uint64_t measuredReceivedCount = publicReceivedCount.load() - firstReceivedCount;
        const uint64_t measuredMissingCount = publicMissingCount.load() - firstMissingCount;
        const uint64_t measuredDuplicateCount = publicDuplicateCount.load() - firstDuplicateCount;
        held = printInvariant("gaps equal drops",
                              everyStepSynchronised
                                  && measuredSentCount
                                         == measuredReceivedCount + measuredMissingCount
                                  && measuredDuplicateCount == 0,
                              "sent " + std::to_string(measuredSentCount) + ", received "
                                  + std::to_string(measuredReceivedCount) + ", gaps "
                                  + std::to_string(measuredMissingCount) + ", duplicates "
                                  + std::to_string(measuredDuplicateCount)
                                  + (everyStepSynchronised ? "" : ", a step did not synchronise"))
               && held;

        // the alerter gets every message of its prefix that reached the proxy, unless its queue overflowed
        const IngestProxy::IngestStatistics lastIngestStatistics = ingestProxy.getIngestStatistics();
        const std::map<std::string, IngestProxy::PrefixCounter> lastPrefixCounters
            = ingestProxy.getPrefixCounters();
        const std::map<std::string, IngestProxy::PrefixCounter>::const_iterator firstAlerterCounter
            = firstPrefixCounters.find(alerterPrefix);
        const std::map<std::string, IngestProxy::PrefixCounter>::const_iterator lastAlerterCounter
            = lastPrefixCounters.find(alerterPrefix);
        const uint64_t alerterPrefixCount = (lastAlerterCounter != lastPrefixCounters.cend()
                                                 ? lastAlerterCounter->second.messageCount
                                                 : 0)
                                            - (firstAlerterCounter != firstPrefixCounters.cend()
                                                   ? firstAlerterCounter->second.messageCount
                                                   : 0);
        const uint64_t alerterDroppedCount = lastIngestStatistics.alerterDroppedCount
                                             - firstIngestStatistics.alerterDroppedCount;
        const uint64_t measuredAlerterCount = alerterReceivedCount - firstAlerterReceivedCount;
        held = printInvariant("alerter loss 0 below its queue",
                              measuredAlerterCount + alerterDroppedCount == alerterPrefixCount
                                  && (alerterDroppedCount > 0 || alerterDuplicateCount == 0),
                              "proxy counted " + std::to_string(alerterPrefixCount) + " of "
                                  + alerterPrefix + ", alerter received "
                                  + std::to_string(measuredAlerterCount) + ", queue dropped "
                                  + std::to_string(alerterDroppedCount))
               && held;

        // the knee is the last rate without drops, the first step must have none
        if (!soak) {
            const std::string kneeDetail = dropSeen
                                               ? "drops from "
                                                     + Utils::getDecimalText(firstDropRate,
                                                                             rateDecimalCount)
                                                     + " msg/s"
                                               : "no drops up to the end rate, the knee lies above";
            held = printInvariant("knee found", kneeRate > 0.0, kneeDetail) && held;
            printMeasured(size,
                          "knee_rate",
                          Utils::getDecimalText(kneeRate, rateDecimalCount),
                          "msg/s");
        }

        // the totals of the run
        const double processorSeconds = static_cast<double>(lastProcessorTime - firstProcessorTime)
                                        / static_cast<double>(CLOCKS_PER_SEC);
        printMeasured(size, "sent", std::to_string(measuredSentCount), "messages");
        printMeasured(size, "delivered", std::to_string(measuredReceivedCount), "messages");
        printMeasured(size, "dropped", std::to_string(measuredMissingCount), "messages");
        printMeasured(size, "alerter_received", std::to_string(measuredAlerterCount), "messages");
        printMeasured(size, "alerter_dropped", std::to_string(alerterDroppedCount), "messages");
        printMeasured(size, "durable_batches", std::to_string(batchSentCount), "batches");
        printMeasured(size,
                      "durable_blocked",
                      std::to_string(durableStatistics.blockedCount),
                      "waits");
        printMeasured(size,
                      "prefixes",
                      std::to_string(lastIngestStatistics.prefixCount),
                      "prefixes");
        printMeasured(size, "cpu_time", Utils::getDecimalText(processorSeconds, 2), "s");
    }

    // stop the consumers, then the latency of the whole run is theirs no more
    consumersRunning = false;
    consumerThread.join();
    if (consumersStarted) {
        printMeasured(size,
                      "latency_p50",
                      std::to_string(getLatencyPercentile(latencyCounts, medianShare)),
                      "ms");
        printMeasured(size,
                      "latency_p99",
                      std::to_string(getLatencyPercentile(latencyCounts, slowShare)),
                      "ms");
    }

    // close the devices, the workers stop in their destructors
    publisherSocket.close();
    batchSocket.close();
    return held;
}

void runConsumers(netcom::Context::Context &context,
                  const netcom::Clock::Clock &clock,
                  const std::string &publicEndpoint,
                  const std::string &alerterEndpoint,
                  const std::string &alerterPrefix,
                  const std::string &recorderEndpoint,
                  const std::atomic<bool> &consumersRunning,
                  std::atomic<bool> &consumersReady,
                  std::atomic<uint64_t> &publicReceivedCount,
                  std::atomic<uint64_t> &publicMissingCount,
                  std::atomic<uint64_t> &publicDuplicateCount,
                  std::atomic<uint64_t> &alerterReceivedCount,
                  std::atomic<uint64_t> &alerterMissingCount,
                  std::atomic<uint64_t> &alerterDuplicateCount,
                  std::atomic<uint64_t> &recorderReceivedCount,
                  std::atomic<uint64_t> &recorderMissingCount,
                  std::atomic<uint64_t> &recorderDuplicateCount,
                  std::vector<uint64_t> &latencyCounts)
{
    using namespace netcom;

    // a dashboard of every topic, the alerter of its prefix and a recorder, each with the queue of its class
    Socket::Socket publicSocket(context, Definitions::SocketType::SUB, "load.dashboard");
    Socket::Socket alerterSocket(context, Definitions::SocketType::SUB, "load.alerter");
    Socket::Socket recorderSocket(context, Definitions::SocketType::PULL, "load.recorder");
    SocketOptions::SocketOptions publicSocketOptions;
    publicSocketOptions.receiveHighWaterMark = FleetSettings::DASHBOARD_RECEIVE_HIGH_WATER_MARK;
    SocketOptions::SocketOptions alerterSocketOptions = DurableIngest::getDurableSocketOptions(
        SocketOptions::SocketOptions());
    alerterSocketOptions.receiveHighWaterMark = FleetSettings::ALERTER_RECEIVE_HIGH_WATER_MARK;
    SocketOptions::SocketOptions recorderSocketOptions = DurableIngest::getDurableSocketOptions(
        SocketOptions::SocketOptions());
    recorderSocketOptions.receiveHighWaterMark = FleetSettings::RECORDER_RECEIVE_HIGH_WATER_MARK;
    const bool opened
        = publicSocket.open(publicSocketOptions) == Definitions::SocketStatusType::OPENED
          && publicSocket.subscribe("") == Definitions::SocketStatusType::OPENED
          && publicSocket.connect(publicEndpoint) == Definitions::SocketStatusType::CONNECTED
          && alerterSocket.open(alerterSocketOptions) == Definitions::SocketStatusType::OPENED
          && alerterSocket.subscribe(alerterPrefix) == Definitions::SocketStatusType::OPENED
          && alerterSocket.connect(alerterEndpoint) == Definitions::SocketStatusType::CONNECTED
          && recorderSocket.open(recorderSocketOptions) == Definitions::SocketStatusType::OPENED
          && recorderSocket.connect(recorderEndpoint) == Definitions::SocketStatusType::CONNECTED;
    if (!opened) {
        // warn the user
        Utils::logWarning("The consumers of the load can not open their sockets");

        // do not proceed further
        return;
    }
    consumersReady = true;

    // poll the three feeds, each one gives a burst per poll
    Poller::Poller poller;
    const size_t publicIndex = poller.add(publicSocket, Poller::PollEventType::READABLE);
    const size_t alerterIndex = poller.add(alerterSocket, Poller::PollEventType::READABLE);
    const size_t recorderIndex = poller.add(recorderSocket, Poller::PollEventType::READABLE);
    SequenceTracker::SequenceTracker publicSequenceTracker;
    SequenceTracker::SequenceTracker alerterSequenceTracker;
    SequenceTracker::SequenceTracker recorderSequenceTracker;
    std::vector<uint64_t> noLatencyCounts;
    while (consumersRunning) {
        // poll must not fail, the driver stops the loop by its flag
        const Poller::PollStatusType pollStatusType = poller.poll(Settings::POLL_PERIOD_MSEC);
        if (pollStatusType == Poller::PollStatusType::TERMINATED
            || pollStatusType == Poller::PollStatusType::FAILED) {
            break;
        }
        if (pollStatusType != Poller::PollStatusType::READY) {
            continue;
        }

        // receive a burst of every feed with messages
        if (poller.getReadable(publicIndex)) {
            receiveBurst(publicSocket,
                         clock,
                         publicSequenceTracker,
                         publicReceivedCount,
                         publicMissingCount,
                         publicDuplicateCount,
                         latencyCounts);
        }
        if (poller.getReadable(alerterIndex)) {
            receiveBurst(alerterSocket,
                         clock,
                         alerterSequenceTracker,
                         alerterReceivedCount,
                         alerterMissingCount,
                         alerterDuplicateCount,
                         noLatencyCounts);
        }
        if (poller.getReadable(recorderIndex)) {
            receiveBurst(recorderSocket,
                         clock,
                         recorderSequenceTracker,
                         recorderReceivedCount,
                         recorderMissingCount,
                         recorderDuplicateCount,
                         noLatencyCounts);
        }
    }

    // close the sockets in the thread that owns them
    publicSocket.close();
    alerterSocket.close();
    recorderSocket.close();
}

void receiveBurst(netcom::Socket::Socket &socket,
                  const netcom::Clock::Clock &clock,
                  netcom::SequenceTracker::SequenceTracker &sequenceTracker,
                  std::atomic<uint64_t> &receivedCount,
                  std::atomic<uint64_t> &missingCount,
                  std::atomic<uint64_t> &duplicateCount,
                  std::vector<uint64_t> &latencyCounts)
{
    using namespace netcom;

    // messages of a burst, so that one feed does not starve the others
    static constexpr size_t burstCount = 1000;

    // receive until the socket has no message or the burst is full
    std::vector<zmq::message_t> frames;
    std::string stream;
    Envelope::Envelope envelope;
    for (size_t messageIndex = 0; messageIndex < burstCount; ++messageIndex) {
        // socket must have a message
        if (socket.receive(frames, true) != Definitions::SocketStatusType::RECEIVED) {
            return;
        }

        // message must be a stream name, the topic or the device, and an envelope
        if (frames.size() != 2
            || Envelope::readEnvelope(frames.at(1).data<uint8_t>(), frames.at(1).size(), envelope)
                   != Definitions::MessageStatusType::DECODED) {
            continue;
        }
        stream.assign(frames.at(0).data<char>(), frames.at(0).size());

        // the sequence of the stream tells a received message from a missing or a repeated one
        const uint64_t sequence = envelope.getRequestId();
        SequenceTracker::SequenceGap sequenceGap;
        const SequenceTracker::SequenceStatusType sequenceStatusType
            = sequenceTracker.track(stream, sequence, sequenceGap);
        switch (sequenceStatusType) {
        case SequenceTracker::SequenceStatusType::FIRST: {
            missingCount += sequence - 1;
            ++receivedCount;
            break;
        }
        case SequenceTracker::SequenceStatusType::IN_ORDER: {
            ++receivedCount;
            break;
        }
        case SequenceTracker::SequenceStatusType::GAP: {
            missingCount += sequenceGap.lastMissing - sequenceGap.firstMissing + 1;
            ++receivedCount;
            break;
        }
        case SequenceTracker::SequenceStatusType::DUPLICATE:
        case SequenceTracker::SequenceStatusType::RESTARTED: {
            ++duplicateCount;
            break;
        }
        case SequenceTracker::SequenceStatusType::UNKNOWN:
        default: {
            break;
        }
        }

        // latency from the wall time of the device, a clock step backwards counts as zero
        if (!latencyCounts.empty()) {
            const std::chrono::milliseconds latency = clock.getWallTime() - envelope.getSentTime();
            const size_t bucketIndex
                = std::min(static_cast<size_t>(
                               std::max(latency.count(),
                                        static_cast<std::chrono::milliseconds::rep>(0))),
                           latencyCounts.size() - 1);
            ++latencyCounts.at(bucketIndex);
        }
    }
}

void sendPublications(netcom::Socket::Socket &publisherSocket,
                      const netcom::Clock::Clock &clock,
                      const std::vector<std::string> &topics,
                      const std::vector<bool> &alerterTopics,
                      std::vector<uint64_t> &topicSequences,
                      std::mt19937 &randomEngine,
                      const uint64_t publicationCount,
                      size_t &topicIndex,
                      uint64_t &sentCount,
                      uint64_t &alerterSentCount)
{
    using namespace netcom;

    // temperatures around that of a room
    static constexpr double roomTemperature = 20.0;
    static constexpr double temperatureSpread = 5.0;
    std::uniform_real_distribution<double> temperatureDistribution(roomTemperature
                                                                       - temperatureSpread,
                                                                   roomTemperature
                                                                       + temperatureSpread);

    // one publication per topic in turn
    std::vector<zmq::message_t> frames;
    for (uint64_t publicationIndex = 0; publicationIndex < publicationCount; ++publicationIndex) {
        // the sample of the topic with the next sequence of the topic
        const std::chrono::milliseconds wallTime = clock.getWallTime();
        uint64_t &topicSequence = topicSequences.at(topicIndex);
        ++topicSequence;
        FleetMessages::SampleValue sampleValue;
        sampleValue.sensorKindType = FleetDefinitions::SensorKindType::TEMPERATURE;
        sampleValue.sampleTime = wallTime;
        sampleValue.value = temperatureDistribution(randomEngine);
        const FleetMessages::Sample sample(sampleValue);
        const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                              FleetDefinitions::FleetMessageType::SAMPLE),
                                          topicSequence,
                                          wallTime,
                                          sample.getBytes());

        // a PUB drops at its high water mark, the consumers see the gap in the sequences
        const std::string &topic = topics.at(topicIndex);
        frames.clear();
        frames.emplace_back(topic.data(), topic.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
            = publisherSocket.send(frames, true);
        ++sentCount;
        if (alerterTopics.at(topicIndex)) {
            ++alerterSentCount;
        }

        // next topic
        topicIndex = (topicIndex + 1) % topics.size();
    }
}

void sendBatches(netcom::Socket::Socket &batchSocket,
                 const netcom::Clock::Clock &clock,
                 const std::vector<std::string> &deviceNames,
                 std::vector<uint64_t> &batchSequences,
                 std::vector<std::chrono::milliseconds> &nextBatchTimes,
                 std::vector<zmq::message_t> &pendingBatchFrames,
                 bool &batchPending,
                 uint64_t &batchSentCount)
{
    using namespace netcom;

    // samples of a batch
    static constexpr size_t batchSampleCount = 10;
    static constexpr double batchTemperature = 20.0;

    // the batch that waits goes first, so the batches of a device keep their order
    if (batchPending) {
        if (batchSocket.send(pendingBatchFrames, true) != Definitions::SocketStatusType::SENT) {
            return;
        }
        batchPending = false;
        ++batchSentCount;
    }

    // the batches of the devices that are due
    const std::chrono::milliseconds currentTime = clock.getTime();
    for (size_t deviceIndex = 0; deviceIndex < deviceNames.size(); ++deviceIndex) {
        // device must be due
        if (nextBatchTimes.at(deviceIndex) > currentTime) {
            continue;
        }
        nextBatchTimes.at(deviceIndex) += FleetSettings::BATCH_PERIOD_MSEC;

        // the batch of the device with its next sequence
        const std::chrono::milliseconds wallTime = clock.getWallTime();
        uint64_t &batchSequence = batchSequences.at(deviceIndex);
        ++batchSequence;
        FleetMessages::SampleValue sampleValue;
        sampleValue.sensorKindType = FleetDefinitions::SensorKindType::TEMPERATURE;
        sampleValue.sampleTime = wallTime;
        sampleValue.value = batchTemperature;
        const std::vector<FleetMessages::SampleValue> sampleValues(batchSampleCount, sampleValue);
        const FleetMessages::RowBatch rowBatch(deviceNames.at(deviceIndex),
                                               batchSequence,
                                               sampleValues);
        const Envelope::Envelope envelope(FleetDefinitions::fromFleetMessageType(
                                              FleetDefinitions::FleetMessageType::ROW_BATCH),
                                          batchSequence,
                                          wallTime,
                                          rowBatch.getBytes());
        const std::string &deviceName = deviceNames.at(deviceIndex);
        pendingBatchFrames.clear();
        pendingBatchFrames.emplace_back(deviceName.data(), deviceName.size());
        pendingBatchFrames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());

        // a refused batch waits for the next call
        if (batchSocket.send(pendingBatchFrames, true) != Definitions::SocketStatusType::SENT) {
            batchPending = true;
            return;
        }
        ++batchSentCount;
    }
}

bool waitUntil(const std::function<bool()> &condition, const std::chrono::milliseconds timeout)
{
    // period of the checks
    static constexpr std::chrono::milliseconds checkPeriod = std::chrono::milliseconds(20);

    // check until the condition holds or the time is up
    const std::chrono::steady_clock::time_point endTime = std::chrono::steady_clock::now()
                                                          + timeout;
    while (!condition()) {
        if (std::chrono::steady_clock::now() >= endTime) {
            return false;
        }
        std::this_thread::sleep_for(checkPeriod);
    }

    // condition held successfully
    return true;
}

uint64_t getLatencyPercentile(const std::vector<uint64_t> &latencyCounts, const double share)
{
    // histogram must have messages
    const uint64_t totalCount = std::accumulate(latencyCounts.cbegin(),
                                                latencyCounts.cend(),
                                                static_cast<uint64_t>(0));
    if (totalCount == 0) {
        return 0;
    }

    // the first bucket at which the share of the messages is reached
    const uint64_t targetCount = static_cast<uint64_t>(
        std::ceil(share * static_cast<double>(totalCount)));
    uint64_t runningCount = 0;
    const std::vector<uint64_t>::const_iterator bucket
        = std::find_if(latencyCounts.cbegin(),
                       latencyCounts.cend(),
                       [&runningCount, &targetCount](const uint64_t bucketCount) {
                           // add the bucket to the running count
                           runningCount += bucketCount;
                           return runningCount >= targetCount;
                       });
    return static_cast<uint64_t>(bucket - latencyCounts.cbegin());
}

bool printInvariant(const std::string &name, const bool held, const std::string &detail)
{
    // one line that tools/load_report.py reads
    netcom::Utils::printLine("invariant,fleet," + name + "," + (held ? "ok" : "FAILED") + ","
                             + detail);
    return held;
}

void printMeasured(const std::string &size,
                   const std::string &name,
                   const std::string &value,
                   const std::string &unit)
{
    // one line that tools/load_report.py reads
    netcom::Utils::printLine("measured,fleet,size=" + size + "," + name + "," + value + "," + unit);
}
