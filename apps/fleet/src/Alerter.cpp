#include "../include/Alerter.h"

#include <algorithm>

#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../include/DurableIngest.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetMessages.h"
#include "../include/FleetSettings.h"

namespace netcom::Alerter {

Alerter::Alerter(Context::Context &context,
                 const Clock::Clock &clock,
                 const std::string_view name,
                 const std::string &feedEndpoint,
                 const std::vector<std::string> &prefixes,
                 const std::string &rulesText,
                 const SocketOptions::SocketOptions &feedSocketOptions,
                 const uint32_t seed)
    : GenericWorker::GenericWorker(context, clock, name)
    , SubscriberHandler::SubscriberHandler()
    , feedEndpoint(feedEndpoint)
    , prefixes(prefixes)
    , rulesText(rulesText)
    , feedSocketOptions(feedSocketOptions)
    , alertRules()
    , subscriber()
    , subscriberIndex(0)
    , lastHeardTime(std::chrono::milliseconds::zero())
    , retryPolicy(seed)
    , resubscribeAttempt(0)
    , firstResubscribeTime(std::chrono::milliseconds::zero())
    , nextResubscribeTime(std::chrono::milliseconds::zero())
    , nextGapLogTime(std::chrono::milliseconds::zero())
    , nextSilenceCheckTime(std::chrono::milliseconds::zero())
    , eventMutex()
    , alertEvents()
    , alerterStatistics()
{}

Alerter::~Alerter()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

std::vector<AlertRules::AlertEvent> Alerter::takeAlertEvents()
{
    // hand the events over and start again
    const std::lock_guard<std::mutex> locker(this->eventMutex);
    std::vector<AlertRules::AlertEvent> takenAlertEvents;
    takenAlertEvents.swap(this->alertEvents);
    return takenAlertEvents;
}

AlerterStatistics Alerter::getAlerterStatistics() const
{
    // expose a copy of the counters with the events that wait
    const std::lock_guard<std::mutex> locker(this->eventMutex);
    AlerterStatistics currentAlerterStatistics = this->alerterStatistics;
    currentAlerterStatistics.pendingEventCount = this->alertEvents.size();
    return currentAlerterStatistics;
}

void Alerter::onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope)
{
    // a message of another type is counted and skipped
    if (envelope.getMessageType()
        != FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::SAMPLE)) {
        const std::lock_guard<std::mutex> locker(this->eventMutex);
        ++this->alerterStatistics.skippedCount;
        return;
    }

    // a body that does not decode is counted and skipped
    const FleetMessages::Sample sample(envelope.getBody().data(), envelope.getBody().size());
    if (!sample.getValid()) {
        const std::lock_guard<std::mutex> locker(this->eventMutex);
        ++this->alerterStatistics.skippedCount;
        return;
    }

    // the rules check the sample
    const uint64_t skippedBefore = this->alertRules.getSkippedCount();
    const std::vector<AlertRules::AlertEvent> checkedAlertEvents
        = this->alertRules.onSample(topic, sample.getSampleValue(), this->getClock().getTime());

    // keep the state changes first, so the events of a counted sample can be read
    if (!checkedAlertEvents.empty()) {
        this->keepAlertEvents(checkedAlertEvents);
    }

    // keep track of the sample and the skips of the rules
    const std::lock_guard<std::mutex> locker(this->eventMutex);
    ++this->alerterStatistics.sampleCount;
    this->alerterStatistics.skippedCount += this->alertRules.getSkippedCount() - skippedBefore;
}

void Alerter::onReceivedGap(const std::string &topic,
                            const uint64_t firstMissing,
                            const uint64_t lastMissing)
{
    // keep track of the missed publications, both ends are included
    {
        const std::lock_guard<std::mutex> locker(this->eventMutex);
        this->alerterStatistics.gapCount += lastMissing - firstMissing + 1;
    }

    // the report of a gap is limited to one a second, a restart gives one gap per topic
    const std::chrono::milliseconds currentTime = this->getClock().getTime();
    if (currentTime < this->nextGapLogTime) {
        return;
    }
    static constexpr std::chrono::milliseconds gapLogPeriod = std::chrono::milliseconds(1000);
    this->nextGapLogTime = currentTime + gapLogPeriod;

    // warn the user
    const std::string warningMessage = "The alerter missed the publications " + topic + " "
                                       + std::to_string(firstMissing) + " to "
                                       + std::to_string(lastMissing);
    Utils::logWarning(warningMessage);
}

bool Alerter::openSockets(Reactor::Reactor &reactor)
{
    // rules must parse
    std::string errorText;
    if (!this->alertRules.parse(this->rulesText, errorText)) {
        // warn the user
        const std::string warningMessage = "The alerter does not start, its rules do not parse: "
                                           + errorText;
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // notify the user
    const std::string startingDebugMessage = "Starting the Alerter on " + this->feedEndpoint;
    Utils::logDebug(startingDebugMessage);

    // the subscriber connects to the feed with the deep queue of the lossless path, which blocks when it is full
    SocketOptions::SocketOptions socketOptions = DurableIngest::getDurableSocketOptions(
        this->feedSocketOptions);
    socketOptions.receiveHighWaterMark = FleetSettings::ALERTER_RECEIVE_HIGH_WATER_MARK;
    this->subscriber.reset(
        new Subscriber::Subscriber(this->getContext(), *this, this->getName() + ".feed", false));
    if (this->subscriber->open(this->feedEndpoint, socketOptions)
        != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // subscribe to the prefixes, an empty list takes every topic
    const std::vector<std::string> subscriptions = this->prefixes.empty()
                                                       ? std::vector<std::string>({std::string()})
                                                       : this->prefixes;
    const bool subscribed = std::all_of(subscriptions.cbegin(),
                                        subscriptions.cend(),
                                        [this](const std::string &prefix) {
                                            return this->subscriber->subscribe(prefix)
                                                   == Definitions::SocketStatusType::OPENED;
                                        });
    if (!subscribed) {
        return false;
    }

    // watch the feed, the silence of it counts from now
    this->subscriberIndex = reactor.addSocket(this->subscriber->getSocket());
    this->lastHeardTime = this->getClock().getTime();
    this->resubscribeAttempt = 0;
    this->nextResubscribeTime = std::chrono::milliseconds::zero();
    this->nextSilenceCheckTime = std::chrono::milliseconds::zero();

    // notify the user
    const std::string startedDebugMessage = "Started the Alerter on " + this->feedEndpoint;
    Utils::logDebug(startedDebugMessage);

    // sockets opened successfully
    return true;
}

void Alerter::closeSockets()
{
    // close the subscriber in the thread that owns it
    if (this->subscriber != nullptr) {
        this->subscriber->close();
        this->subscriber.reset(nullptr);
    }

    // notify the user
    const std::string closedDebugMessage = "Closed the Alerter on " + this->feedEndpoint;
    Utils::logDebug(closedDebugMessage);
}

void Alerter::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // message must come from the feed
    if (this->subscriber == nullptr || socketIndex != this->subscriberIndex) {
        return;
    }

    // the feed lives, so the resubscriptions start again from their first delay
    this->lastHeardTime = this->getClock().getTime();
    this->resubscribeAttempt = 0;
    this->nextResubscribeTime = std::chrono::milliseconds::zero();

    // the subscriber tracks the sequences and hands out the publications
    const Definitions::MessageStatusType messageStatusType = this->subscriber->onReceivedMessage(
        frames);
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        const std::lock_guard<std::mutex> locker(this->eventMutex);
        ++this->alerterStatistics.skippedCount;
    }
}

void Alerter::maintain(const std::chrono::milliseconds currentTime)
{
    // the rules expire the silent devices once per poll period, a flood calls maintain far more often
    if (currentTime >= this->nextSilenceCheckTime) {
        this->nextSilenceCheckTime = currentTime + Settings::POLL_PERIOD_MSEC;
        const std::vector<AlertRules::AlertEvent> expiredAlertEvents
            = this->alertRules.maintain(currentTime, this->getClock().getWallTime());
        if (!expiredAlertEvents.empty()) {
            this->keepAlertEvents(expiredAlertEvents);
        }
    }

    // the feed must be silent for the live silence, the backoff must be over and a retry must be left
    if (this->subscriber == nullptr
        || currentTime - this->lastHeardTime < FleetSettings::LIVE_SILENCE_MSEC
        || currentTime < this->nextResubscribeTime
        || this->resubscribeAttempt > this->retryPolicy.getMaximumRetryCount()) {
        return;
    }

    // subscribe again
    this->resubscribe(currentTime);
}

void Alerter::keepAlertEvents(const std::vector<AlertRules::AlertEvent> &newAlertEvents)
{
    // keep the events in their order
    const std::lock_guard<std::mutex> locker(this->eventMutex);
    this->alerterStatistics.eventCount += newAlertEvents.size();
    this->alertEvents.insert(this->alertEvents.end(),
                             newAlertEvents.cbegin(),
                             newAlertEvents.cend());

    // beyond the bound the oldest events are dropped and counted
    if (this->alertEvents.size() <= FleetSettings::MAXIMUM_ALERTER_PENDING_COUNT) {
        return;
    }
    const size_t excessCount = this->alertEvents.size()
                               - FleetSettings::MAXIMUM_ALERTER_PENDING_COUNT;
    this->alertEvents.erase(this->alertEvents.begin(),
                            this->alertEvents.begin() + static_cast<std::ptrdiff_t>(excessCount));
    this->alerterStatistics.droppedEventCount += excessCount;
}

void Alerter::resubscribe(const std::chrono::milliseconds currentTime)
{
    // subscribe again to every prefix, libzmq keeps reconnecting by itself
    const std::vector<std::string> subscriptions = this->prefixes.empty()
                                                       ? std::vector<std::string>({std::string()})
                                                       : this->prefixes;
    std::for_each(subscriptions.cbegin(), subscriptions.cend(), [this](const std::string &prefix) {
        [[maybe_unused]] const Definitions::SocketStatusType unsubscribeStatusType
            = this->subscriber->unsubscribe(prefix);
        [[maybe_unused]] const Definitions::SocketStatusType subscribeStatusType
            = this->subscriber->subscribe(prefix);
    });

    // keep track of the attempt, the first one of a silence starts the report
    const uint32_t attempt = this->resubscribeAttempt;
    if (attempt == 0) {
        this->firstResubscribeTime = currentTime;
    }
    ++this->resubscribeAttempt;
    {
        const std::lock_guard<std::mutex> locker(this->eventMutex);
        ++this->alerterStatistics.resubscribeCount;
    }

    // the next attempt follows after the backoff
    if (!this->retryPolicy.getExhausted(attempt)) {
        this->nextResubscribeTime = currentTime + this->retryPolicy.getDelay(attempt);

        // warn the user
        const std::string warningMessage = "The alerter heard nothing from " + this->feedEndpoint
                                           + " for "
                                           + std::to_string(
                                               (currentTime - this->lastHeardTime).count())
                                           + " ms, subscription "
                                           + std::to_string(this->resubscribeAttempt) + " sent";
        Utils::logWarning(warningMessage);
        return;
    }

    // the retries are used up, one report names the attempts and the feed
    RetryReport::RetryReport retryReport;
    retryReport.attemptCount = this->resubscribeAttempt;
    retryReport.waitedTime = currentTime - this->firstResubscribeTime;
    retryReport.firstAttemptTime = this->firstResubscribeTime;
    retryReport.lastAttemptTime = currentTime;
    retryReport.lastRequestStatusType = Definitions::RequestStatusType::EXHAUSTED;
    retryReport.endpoints.push_back(this->feedEndpoint);
    const std::string warningMessage = "The alerter stopped subscribing again to "
                                       + this->feedEndpoint
                                       + ", libzmq reconnects and subscribes by itself: "
                                       + RetryReport::getRetryReportText(retryReport);
    Utils::logWarning(warningMessage);
}

} // namespace netcom::Alerter
