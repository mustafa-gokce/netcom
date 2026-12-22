#include "../include/FloorPanel.h"

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Utils.h"
#include "../include/FleetDefinitions.h"
#include "../include/FleetMessages.h"
#include "../include/FleetSettings.h"
#include "../include/FloorRelay.h"

namespace netcom::FloorPanel {

FloorPanel::FloorPanel(Context::Context &context,
                       const Clock::Clock &clock,
                       const std::string_view name,
                       const FloorPanelConfiguration &floorPanelConfiguration)
    : GenericWorker::GenericWorker(context, clock, name)
    , SubscriberHandler::SubscriberHandler()
    , floorPanelConfiguration(floorPanelConfiguration)
    , subscriber()
    , subscriberIndex(0)
    , statisticsMutex()
    , floorPanelStatistics()
    , dashboard(floorPanelConfiguration.prefix, FleetSettings::MAXIMUM_DASHBOARD_ROW_COUNT)
{}

FloorPanel::~FloorPanel()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

FloorPanelStatistics FloorPanel::getFloorPanelStatistics() const
{
    // expose a copy of the counters
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->floorPanelStatistics;
}

std::vector<Dashboard::DashboardRow> FloorPanel::getDashboardRows() const
{
    // expose a copy of the rows
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->dashboard.getDashboardRows();
}

void FloorPanel::onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope)
{
    // message must be a sample
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    if (envelope.getMessageType()
        != FleetDefinitions::fromFleetMessageType(FleetDefinitions::FleetMessageType::SAMPLE)) {
        this->dashboard.onSkipped();
        ++this->floorPanelStatistics.skippedCount;
        return;
    }

    // body must decode, an unknown sensor kind is counted by the model
    const FleetMessages::Sample sample(envelope.getBody().data(), envelope.getBody().size());
    if (!sample.getValid()) {
        this->dashboard.onSkipped();
        ++this->floorPanelStatistics.skippedCount;
        return;
    }
    this->dashboard.onSample(topic, sample.getSampleValue());
    ++this->floorPanelStatistics.acceptedCount;
    this->floorPanelStatistics.topicCount = this->dashboard.getRowCount();
}

void FloorPanel::onReceivedGap(const std::string &topic,
                               const uint64_t firstMissing,
                               const uint64_t lastMissing)
{
    // count the missed samples, both ends are included
    const uint64_t missingCount = lastMissing - firstMissing + 1;
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->dashboard.onGap(topic, missingCount);
    this->floorPanelStatistics.gapCount += missingCount;
}

bool FloorPanel::openSockets(Reactor::Reactor &reactor)
{
    // notify the user
    const std::string startingDebugMessage = "Starting the FloorPanel on "
                                             + this->floorPanelConfiguration.feedEndpoint;
    Utils::logDebug(startingDebugMessage);

    // the subscriber connects, a connect of epgm joins the group
    this->subscriber.reset(
        new Subscriber::Subscriber(this->getContext(), *this, this->getName(), false));
    if (this->subscriber->open(this->floorPanelConfiguration.feedEndpoint,
                               this->floorPanelConfiguration.socketOptions)
            != Definitions::SocketStatusType::CONNECTED
        || this->subscriber->subscribe(this->floorPanelConfiguration.prefix)
               != Definitions::SocketStatusType::OPENED) {
        return false;
    }
    this->subscriberIndex = reactor.addSocket(this->subscriber->getSocket());

    // sockets opened successfully
    return true;
}

void FloorPanel::closeSockets()
{
    // close the subscriber in the thread that owns it
    if (this->subscriber != nullptr) {
        this->subscriber->close();
        this->subscriber.reset(nullptr);
    }

    // notify the user
    const std::string closedDebugMessage = "Closed the FloorPanel on "
                                           + this->floorPanelConfiguration.feedEndpoint;
    Utils::logDebug(closedDebugMessage);
}

void FloorPanel::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // message must come from the feed
    if (this->subscriber == nullptr || socketIndex != this->subscriberIndex) {
        return;
    }
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        ++this->floorPanelStatistics.receivedCount;
    }

    // a record of the floor needs its tag under the floor key, the tag frame goes before the subscriber reads it
    if (!this->floorPanelConfiguration.floorKey.empty()) {
        if (frames.size() != 3
            || !FloorRelay::getRecordTagValid(frames.at(0),
                                              frames.at(1),
                                              this->floorPanelConfiguration.floorKey,
                                              frames.at(2))) {
            const std::lock_guard<std::mutex> locker(this->statisticsMutex);
            ++this->floorPanelStatistics.badTagCount;
            return;
        }
        frames.pop_back();
    }

    // the subscriber tracks the sequence and calls the handler, it drops a duplicate itself
    if (this->subscriber->onReceivedMessage(frames) != Definitions::MessageStatusType::DECODED) {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->dashboard.onSkipped();
        ++this->floorPanelStatistics.skippedCount;
    }
}

void FloorPanel::maintain([[maybe_unused]] const std::chrono::milliseconds currentTime) {}

} // namespace netcom::FloorPanel
