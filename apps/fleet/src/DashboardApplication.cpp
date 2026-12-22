#include "../include/DashboardApplication.h"

#include <algorithm>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Utils.h"
#include "../../../transport/include/SocketOptions.h"
#include "../../common/include/CommonSettings.h"
#include "../../common/include/TerminalSequence.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetMessages.h"
#include "../include/FleetSettings.h"

namespace netcom::DashboardApplication {

namespace {

/*
 * Get the prefix of the device names of a topic prefix: the registry topics are device names without a sensor level.
 * A prefix such as site1. stays as it is, site1.dev0042.temp becomes site1.dev0042.
 */
[[nodiscard]] std::string getDevicePrefix(const std::string &prefix)
{
    // the device level ends at the second separator
    const size_t firstSeparator = prefix.find(FleetDefinitions::TOPIC_SEPARATOR);
    if (firstSeparator == std::string::npos) {
        return prefix;
    }
    const size_t secondSeparator = prefix.find(FleetDefinitions::TOPIC_SEPARATOR,
                                               firstSeparator + 1);
    return secondSeparator == std::string::npos ? prefix : prefix.substr(0, secondSeparator);
}

} // namespace

DashboardApplication::DashboardApplication(Context::Context &context,
                                           const Clock::Clock &clock,
                                           const DashboardConfiguration &dashboardConfiguration)
    : ReactorHandler::ReactorHandler()
    , SubscriberHandler::SubscriberHandler()
    , context(context)
    , clock(clock)
    , dashboardConfiguration(dashboardConfiguration)
    , dashboard(dashboardConfiguration.prefix, FleetSettings::MAXIMUM_DASHBOARD_ROW_COUNT)
    , terminal()
    , registryMirror()
    , subscriber()
    , reactor()
    , retryPolicy(dashboardConfiguration.seed)
    , subscriberIndex(0)
    , firstRow(0)
    , resubscribeAttempt(0)
    , lastHeardTime(std::chrono::milliseconds::zero())
    , nextResubscribeTime(std::chrono::milliseconds::zero())
    , nextDrawTime(std::chrono::milliseconds::zero())
    , lagStartTime(std::chrono::milliseconds::zero())
    , lagCount(0)
    , sampleCount(0)
    , gapCount(0)
    , resubscribeCount(0)
    , resyncCount(0)
    , resyncRequested(false)
    , quitRequested(false)
{}

DashboardApplication::~DashboardApplication()
{
    // the reactor watches the socket of the subscriber, so it goes first
    this->reactor.reset(nullptr);
    this->subscriber.reset(nullptr);

    // stop the mirror and give the terminal back its modes on every way out
    this->registryMirror.reset(nullptr);
    this->terminal.close();
}

int DashboardApplication::run()
{
    // a drawing dashboard needs a terminal, a plain one prints lines anywhere
    if (this->dashboardConfiguration.drawing && !this->terminal.open()) {
        Utils::printErrorLine("netcom_fleet_dashboard: the output is no terminal, use --plain");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    if (this->dashboardConfiguration.drawing) {
        [[maybe_unused]] const bool cleared = this->terminal.write(
            TerminalSequence::getClearScreenText() + TerminalSequence::getHideCursorText());
    }

    // the mirror of the registry counts the devices of the prefix in its own thread
    bool succeeded = true;
    if (!this->dashboardConfiguration.snapshotEndpoint.empty()) {
        this->registryMirror.reset(
            new RegistryMirror::RegistryMirror(this->context,
                                               this->clock,
                                               "dashboard.mirror",
                                               this->dashboardConfiguration.snapshotEndpoint,
                                               this->dashboardConfiguration.updateEndpoint,
                                               getDevicePrefix(this->dashboardConfiguration.prefix),
                                               this->dashboardConfiguration.seed));
        succeeded = this->registryMirror->start();
    }

    // subscribe until the user ends the run, a subscriber that was given up for its lag starts again
    bool subscribing = succeeded;
    while (subscribing) {
        succeeded = this->runSubscription();
        subscribing = succeeded && this->resyncRequested && !this->quitRequested
                      && Utils::getRunning();
    }

    // stop the mirror and leave the cursor below the last frame
    this->registryMirror.reset(nullptr);
    if (this->dashboardConfiguration.drawing) {
        [[maybe_unused]] const bool written = this->terminal.write("\r\n");
    }
    this->terminal.close();

    // a run that the user ended succeeded, the reactor ends by itself only on a failure
    const bool userEnded = this->quitRequested || !Utils::getRunning();
    return succeeded && userEnded ? CommonSettings::SUCCEEDED_EXIT_CODE
                                  : CommonSettings::FAILED_EXIT_CODE;
}

void DashboardApplication::onReceivedPublication(const std::string &topic,
                                                 const Envelope::Envelope &envelope)
{
    // message must be a sample
    if (envelope.getMessageType()
        != FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::SAMPLE)) {
        this->dashboard.onSkipped();
        return;
    }

    // body must decode, an unknown sensor kind is counted by the model
    const FleetMessages::Sample sample(envelope.getBody().data(), envelope.getBody().size());
    if (!sample.getValid()) {
        this->dashboard.onSkipped();
        return;
    }
    this->dashboard.onSample(topic, sample.getSampleValue());
    ++this->sampleCount;
}

void DashboardApplication::onReceivedGap(const std::string &topic,
                                         const uint64_t firstMissing,
                                         const uint64_t lastMissing)
{
    // count the missed samples, both ends are included
    const uint64_t missingCount = lastMissing - firstMissing + 1;
    this->dashboard.onGap(topic, missingCount);
    this->gapCount += missingCount;
    this->lagCount += missingCount;

    /*
     * A dashboard that misses this much is too slow for the stream, its queue holds only old samples.
     * It gives the subscriber up after this poll and subscribes anew, the cache sends the current values.
     */
    if (this->resyncRequested || this->lagCount <= FleetSettings::MAXIMUM_SUBSCRIBER_LAG_COUNT) {
        return;
    }
    this->resyncRequested = true;
    ++this->resyncCount;
    if (this->reactor != nullptr) {
        this->reactor->stop();
    }

    // warn the user of a plain dashboard, a drawing one shows it in the status line
    if (!this->dashboardConfiguration.drawing) {
        const std::string warningMessage = "The dashboard missed " + std::to_string(this->lagCount)
                                           + " samples within "
                                           + std::to_string(FleetSettings::LIVE_SILENCE_MSEC.count())
                                           + " ms and subscribes anew";
        Utils::logWarning(warningMessage);
    }
}

void DashboardApplication::onReceivedMessage(const size_t socketIndex,
                                             std::vector<zmq::message_t> &frames)
{
    // message must come from the stream
    if (this->subscriber == nullptr || socketIndex != this->subscriberIndex) {
        return;
    }

    // the stream lives, so the resubscriptions start again from their first delay
    this->lastHeardTime = this->clock.getTime();
    this->resubscribeAttempt = 0;
    this->nextResubscribeTime = std::chrono::milliseconds::zero();

    // the subscriber tracks the sequences and hands out the samples
    const Definitions::MessageStatusType messageStatusType = this->subscriber->onReceivedMessage(
        frames);
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        this->dashboard.onSkipped();
    }
}

void DashboardApplication::maintain(const std::chrono::milliseconds currentTime)
{
    // keys come from the terminal here, a console handle is no poll item on Windows
    this->readKeys();

    // the lag counts the samples missed within one live silence
    if (currentTime - this->lagStartTime >= FleetSettings::LIVE_SILENCE_MSEC) {
        this->lagStartTime = currentTime;
        this->lagCount = 0;
    }

    // a silent stream is subscribed again after the backoff
    if (currentTime - this->lastHeardTime >= FleetSettings::LIVE_SILENCE_MSEC
        && currentTime >= this->nextResubscribeTime) {
        this->resubscribe(currentTime);
    }

    // draw at the refresh period whatever arrived
    if (currentTime >= this->nextDrawTime) {
        this->draw(currentTime);
        this->nextDrawTime = currentTime + FleetSettings::DASHBOARD_REFRESH_PERIOD_MSEC;
    }
}

bool DashboardApplication::runSubscription()
{
    // the subscriber connects to the stream with the queue of a dashboard
    this->subscriber.reset(
        new Subscriber::Subscriber(this->context, *this, "dashboard.values", false));
    SocketOptions::SocketOptions valueOptions;
    valueOptions.receiveHighWaterMark = FleetSettings::DASHBOARD_RECEIVE_HIGH_WATER_MARK;
    if (this->subscriber->open(this->dashboardConfiguration.valueEndpoint, valueOptions)
            != Definitions::SocketStatusType::CONNECTED
        || this->subscriber->subscribe(this->dashboardConfiguration.prefix)
               != Definitions::SocketStatusType::OPENED) {
        Utils::printErrorLine("netcom_fleet_dashboard: the values of "
                              + this->dashboardConfiguration.valueEndpoint
                              + " can not be subscribed to");
        this->subscriber->close();
        this->subscriber.reset(nullptr);
        return false;
    }

    // the reactor of this thread watches the stream, the silence and the lag count from now
    this->reactor.reset(new Reactor::Reactor(*this, this->clock));
    this->subscriberIndex = this->reactor->addSocket(this->subscriber->getSocket());
    const std::chrono::milliseconds currentTime = this->clock.getTime();
    this->lastHeardTime = currentTime;
    this->resubscribeAttempt = 0;
    this->nextResubscribeTime = std::chrono::milliseconds::zero();
    this->lagStartTime = currentTime;
    this->lagCount = 0;
    this->resyncRequested = false;

    // run until q, Ctrl-C, a lag or a failed poll
    this->reactor->run();

    // close the subscriber with the queue behind it, the reactor that watches it goes first
    this->reactor.reset(nullptr);
    this->subscriber->close();
    this->subscriber.reset(nullptr);

    // subscription ran successfully
    return true;
}

void DashboardApplication::readKeys()
{
    // act on every key that waits
    TerminalSequence::KeyType keyType = TerminalSequence::KeyType::UNKNOWN;
    char character = '\0';
    while (this->terminal.readKey(keyType, character)) {
        // q quits after this poll
        if (keyType == TerminalSequence::KeyType::CHARACTER
            && (character == 'q' || character == 'Q')) {
            this->quitRequested = true;
            if (this->reactor != nullptr) {
                this->reactor->stop();
            }
            continue;
        }

        // the cursor keys scroll the rows, the frame keeps the last rows on the screen
        const size_t rowCount = this->dashboard.getRowCount();
        if (keyType == TerminalSequence::KeyType::UP && this->firstRow > 0) {
            --this->firstRow;
        } else if (keyType == TerminalSequence::KeyType::DOWN && this->firstRow + 1 < rowCount) {
            ++this->firstRow;
        } else if (keyType == TerminalSequence::KeyType::HOME) {
            this->firstRow = 0;
        } else if (keyType == TerminalSequence::KeyType::END) {
            this->firstRow = rowCount > 0 ? rowCount - 1 : 0;
        }
    }
}

void DashboardApplication::resubscribe(const std::chrono::milliseconds currentTime)
{
    // subscriber must be open
    if (this->subscriber == nullptr) {
        return;
    }

    // subscribe again, so the cache sends the current values, libzmq keeps reconnecting by itself
    [[maybe_unused]] const Definitions::SocketStatusType unsubscribeStatusType
        = this->subscriber->unsubscribe(this->dashboardConfiguration.prefix);
    [[maybe_unused]] const Definitions::SocketStatusType subscribeStatusType
        = this->subscriber->subscribe(this->dashboardConfiguration.prefix);

    // the next attempt follows after the backoff, beyond the last retry it stays at the longest delay
    const uint32_t attempt = std::min(this->resubscribeAttempt,
                                      this->retryPolicy.getMaximumRetryCount());
    const std::chrono::milliseconds delay = std::max(this->retryPolicy.getDelay(attempt),
                                                     this->retryPolicy.getBaseDelay());
    this->nextResubscribeTime = currentTime + delay;
    ++this->resubscribeAttempt;
    ++this->resubscribeCount;

    // warn the user of a plain dashboard, a drawing one shows it in the status line
    if (!this->dashboardConfiguration.drawing) {
        const std::string warningMessage
            = "The dashboard heard nothing from " + this->dashboardConfiguration.valueEndpoint
              + " for " + std::to_string((currentTime - this->lastHeardTime).count())
              + " ms, subscription " + std::to_string(this->resubscribeAttempt) + " sent"
              + (this->retryPolicy.getExhausted(attempt) ? ", the retries are used up" : "");
        Utils::logWarning(warningMessage);
    }
}

void DashboardApplication::draw(const std::chrono::milliseconds currentTime)
{
    // the mirror gives the devices of the registry
    if (this->registryMirror != nullptr) {
        this->dashboard.setDeviceCount(this->registryMirror->getMirrorStatistics().entryCount);
    }
    const std::string statusText = this->getStatusText(currentTime);
    this->dashboard.setStatusText(statusText);

    // a plain dashboard prints one summary line that a script can read
    if (!this->dashboardConfiguration.drawing) {
        const std::string deviceText
            = this->registryMirror != nullptr
                  ? std::to_string(this->registryMirror->getMirrorStatistics().entryCount)
                  : std::string("-");
        Utils::printLine("dashboard rows " + std::to_string(this->dashboard.getRowCount())
                         + " samples " + std::to_string(this->sampleCount) + " gaps "
                         + std::to_string(this->gapCount) + " skipped "
                         + std::to_string(this->dashboard.getSkippedCount()) + " overflow "
                         + std::to_string(this->dashboard.getOverflowCount()) + " devices "
                         + deviceText + " resubscribes " + std::to_string(this->resubscribeCount)
                         + " resyncs " + std::to_string(this->resyncCount) + " | " + statusText);
        return;
    }

    // the frame is cut to the terminal of this moment, which the user may resize
    size_t rowCount = 0;
    size_t columnCount = 0;
    [[maybe_unused]] const bool sizeKnown = this->terminal.getSize(rowCount, columnCount);
    [[maybe_unused]] const bool written = this->terminal.write(
        this->dashboard.getFrameText(rowCount,
                                     columnCount,
                                     this->firstRow,
                                     this->clock.getWallTime()));
}

std::string DashboardApplication::getStatusText(const std::chrono::milliseconds currentTime) const
{
    // the stream: live or silent with the resubscriptions
    std::string statusText = "values live";
    const std::chrono::milliseconds silence = currentTime - this->lastHeardTime;
    if (silence >= FleetSettings::LIVE_SILENCE_MSEC) {
        const std::chrono::seconds silentSeconds = std::chrono::duration_cast<std::chrono::seconds>(
            silence);
        statusText = "values silent for " + std::to_string(silentSeconds.count())
                     + " s, subscription " + std::to_string(this->resubscribeAttempt) + " sent";
    }

    // the subscribers given up for their lag
    if (this->resyncCount > 0) {
        statusText += ", subscribed anew " + std::to_string(this->resyncCount)
                      + " times after a lag";
    }

    // the registry mirror and its last retry report
    if (this->registryMirror == nullptr) {
        return statusText;
    }
    const RegistryMirror::MirrorStatistics mirrorStatistics = this->registryMirror
                                                                  ->getMirrorStatistics();
    statusText += mirrorStatistics.synchronised
                      ? " | registry at sequence " + std::to_string(mirrorStatistics.sequence)
                      : std::string(" | registry snapshot in progress");
    const std::string retryReportText = this->registryMirror->getLastRetryReportText();
    if (!retryReportText.empty()) {
        statusText += " | last retry: " + retryReportText;
    }

    // expose the status text
    return statusText;
}

} // namespace netcom::DashboardApplication
