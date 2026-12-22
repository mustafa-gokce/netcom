#include "../include/BrokerPair.h"

#include "../../../core/include/Utils.h"
#include "../include/JobqMessages.h"
#include "../include/JobqSettings.h"

namespace netcom::BrokerPair {

namespace {

/*
 * Get the line "<broker>: <state>" that tells the state of a broker.
 */
[[nodiscard]] std::string getPairStateLine(const std::string &brokerName,
                                           const JobqDefinitions::PairStateType pairStateType)
{
    // the name of the broker and the name of the state
    return brokerName + ": " + std::string(JobqDefinitions::getPairStateTypeText(pairStateType));
}

} // namespace

std::string_view fromPairRoleType(const PairRoleType pairRoleType)
{
    switch (pairRoleType) {
    case PairRoleType::SINGLE: {
        return {"SINGLE"};
    }
    case PairRoleType::PRIMARY: {
        return {"PRIMARY"};
    }
    case PairRoleType::BACKUP: {
        return {"BACKUP"};
    }
    case PairRoleType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

PairRoleType toPairRoleType(const std::string_view pairRoleType)
{
    if (pairRoleType == std::string_view("SINGLE")) {
        return PairRoleType::SINGLE;
    }
    if (pairRoleType == std::string_view("PRIMARY")) {
        return PairRoleType::PRIMARY;
    }
    if (pairRoleType == std::string_view("BACKUP")) {
        return PairRoleType::BACKUP;
    }
    return PairRoleType::UNKNOWN;
}

std::string_view fromPairEventType(const PairEventType pairEventType)
{
    switch (pairEventType) {
    case PairEventType::PEER_PRIMARY: {
        return {"PEER_PRIMARY"};
    }
    case PairEventType::PEER_BACKUP: {
        return {"PEER_BACKUP"};
    }
    case PairEventType::PEER_ACTIVE: {
        return {"PEER_ACTIVE"};
    }
    case PairEventType::PEER_PASSIVE: {
        return {"PEER_PASSIVE"};
    }
    case PairEventType::CLIENT_REQUEST: {
        return {"CLIENT_REQUEST"};
    }
    case PairEventType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

PairEventType toPairEventType(const std::string_view pairEventType)
{
    if (pairEventType == std::string_view("PEER_PRIMARY")) {
        return PairEventType::PEER_PRIMARY;
    }
    if (pairEventType == std::string_view("PEER_BACKUP")) {
        return PairEventType::PEER_BACKUP;
    }
    if (pairEventType == std::string_view("PEER_ACTIVE")) {
        return PairEventType::PEER_ACTIVE;
    }
    if (pairEventType == std::string_view("PEER_PASSIVE")) {
        return PairEventType::PEER_PASSIVE;
    }
    if (pairEventType == std::string_view("CLIENT_REQUEST")) {
        return PairEventType::CLIENT_REQUEST;
    }
    return PairEventType::UNKNOWN;
}

std::string_view fromPairResultType(const PairResultType pairResultType)
{
    switch (pairResultType) {
    case PairResultType::ACCEPTED: {
        return {"ACCEPTED"};
    }
    case PairResultType::REFUSED: {
        return {"REFUSED"};
    }
    case PairResultType::FATAL: {
        return {"FATAL"};
    }
    case PairResultType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

PairResultType toPairResultType(const std::string_view pairResultType)
{
    if (pairResultType == std::string_view("ACCEPTED")) {
        return PairResultType::ACCEPTED;
    }
    if (pairResultType == std::string_view("REFUSED")) {
        return PairResultType::REFUSED;
    }
    if (pairResultType == std::string_view("FATAL")) {
        return PairResultType::FATAL;
    }
    return PairResultType::UNKNOWN;
}

BrokerPair::BrokerPair(Context::Context &context,
                       const Clock::Clock &clock,
                       const PairRoleType pairRoleType,
                       const std::string_view brokerName)
    : SubscriberHandler::SubscriberHandler()
    , clock(clock)
    , pairRoleType(pairRoleType)
    , brokerName(brokerName)
    , publisher(context, clock, "jobq-peer-state", Definitions::SocketType::PUB, false)
    , subscriber(context, *this, "jobq-peer", false)
    , subscriberIndex(0)
    , opened(false)
    , pairStateType(JobqDefinitions::PairStateType::UNKNOWN)
    , fatal(false)
    , peerSeenTime(std::chrono::milliseconds::zero())
    , lastPublishTime(std::chrono::milliseconds::zero())
    , startTime(clock.getTime())
    , peerHeard(false)
    , published(false)
{
    // the role names the first state, a single broker is active from its start
    switch (pairRoleType) {
    case PairRoleType::SINGLE: {
        this->pairStateType = JobqDefinitions::PairStateType::ACTIVE;
        break;
    }
    case PairRoleType::PRIMARY: {
        this->pairStateType = JobqDefinitions::PairStateType::PRIMARY;
        break;
    }
    case PairRoleType::BACKUP: {
        this->pairStateType = JobqDefinitions::PairStateType::BACKUP;
        break;
    }
    case PairRoleType::UNKNOWN:
    default: {
        break;
    }
    }
}

BrokerPair::~BrokerPair()
{
    // invoke clean up procedure
    this->close();
}

bool BrokerPair::open(Reactor::Reactor &reactor,
                      const std::string &stateEndpoint,
                      const std::string &peerEndpoint,
                      const SocketOptions::SocketOptions &publisherOptions,
                      const SocketOptions::SocketOptions &subscriberOptions)
{
    // a pair must have a role
    if (this->pairRoleType == PairRoleType::UNKNOWN) {
        // warn the user
        const std::string warningMessage = "Broker " + this->brokerName + " has no pair role";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // a single broker opens nothing
    if (this->pairRoleType == PairRoleType::SINGLE) {
        Utils::printLine(getPairStateLine(this->brokerName, this->pairStateType));
        return true;
    }

    // an open pair is opened once
    if (this->opened) {
        return false;
    }

    // both endpoints must be given
    if (stateEndpoint.empty() || peerEndpoint.empty()) {
        // warn the user
        const std::string warningMessage = "Broker " + this->brokerName
                                           + " needs a state and a peer endpoint";
        Utils::logWarning(warningMessage);

        // do not proceed further
        return false;
    }

    // the state publisher must bind
    if (this->publisher.open(stateEndpoint, publisherOptions)
        != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // the subscriber must connect to the peer
    if (this->subscriber.open(peerEndpoint, subscriberOptions)
        != Definitions::SocketStatusType::CONNECTED) {
        this->publisher.close();
        return false;
    }

    // the subscriber must take the state topic of the peer
    if (this->subscriber.subscribe(JobqDefinitions::PEER_STATE_TOPIC)
        != Definitions::SocketStatusType::OPENED) {
        this->subscriber.close();
        this->publisher.close();
        return false;
    }

    // the reactor delivers the peer states
    this->subscriberIndex = reactor.addSocket(this->subscriber.getSocket());
    this->opened = true;
    this->startTime = this->clock.getTime();
    this->published = false;

    // notify the user
    Utils::printLine(getPairStateLine(this->brokerName, this->pairStateType));

    // pair opened successfully
    return true;
}

void BrokerPair::close()
{
    // a pair that is not open has nothing to close
    if (!this->opened) {
        return;
    }

    // close the sockets
    this->subscriber.close();
    this->publisher.close();
    this->opened = false;
}

bool BrokerPair::getOwnSocket(const size_t socketIndex) const
{
    // only the subscriber of an open pair has a socket in the reactor
    return this->opened && socketIndex == this->subscriberIndex;
}

void BrokerPair::onReceivedMessage(std::vector<zmq::message_t> &frames)
{
    // a malformed publication is dropped, the next state replaces it
    [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
        = this->subscriber.onReceivedMessage(frames);
}

PairResultType BrokerPair::onClientRequest(const std::chrono::milliseconds currentTime)
{
    // a client request is an event of the state machine
    return this->handleEvent(PairEventType::CLIENT_REQUEST, currentTime);
}

PairResultType BrokerPair::handleEvent(const PairEventType pairEventType,
                                       const std::chrono::milliseconds currentTime)
{
    // the event must be known
    if (pairEventType == PairEventType::UNKNOWN) {
        return PairResultType::UNKNOWN;
    }

    // a single broker is always active and serves everyone
    if (this->pairRoleType == PairRoleType::SINGLE) {
        return PairResultType::ACCEPTED;
    }

    // a pair without a role has no state machine
    if (this->pairRoleType == PairRoleType::UNKNOWN) {
        return PairResultType::UNKNOWN;
    }

    // a fatal pair stays fatal
    if (this->fatal) {
        return PairResultType::FATAL;
    }

    // a peer event proves that the peer lives
    if (pairEventType != PairEventType::CLIENT_REQUEST) {
        this->peerHeard = true;
        this->peerSeenTime = currentTime;
    }

    // run the transition of the state
    PairResultType pairResultType = PairResultType::ACCEPTED;
    bool fatalEvent = false;
    switch (this->pairStateType) {
    case JobqDefinitions::PairStateType::PRIMARY: {
        if (pairEventType == PairEventType::PEER_BACKUP) {
            // the backup waits, the primary serves
            this->setPairStateType(JobqDefinitions::PairStateType::ACTIVE);
        } else if (pairEventType == PairEventType::PEER_ACTIVE) {
            // the peer took over earlier, the primary stands by
            this->setPairStateType(JobqDefinitions::PairStateType::PASSIVE);
        } else if (pairEventType == PairEventType::PEER_PRIMARY) {
            // two primaries are a wrong configuration
            fatalEvent = true;
        } else if (pairEventType == PairEventType::CLIENT_REQUEST) {
            // a client makes the primary active only when the peer is silent, it may be active
            if (this->getPeerSilent(currentTime)) {
                this->setPairStateType(JobqDefinitions::PairStateType::ACTIVE);
            } else {
                pairResultType = PairResultType::REFUSED;
            }
        }
        break;
    }
    case JobqDefinitions::PairStateType::BACKUP: {
        if (pairEventType == PairEventType::PEER_ACTIVE) {
            // the primary serves, the backup stands by
            this->setPairStateType(JobqDefinitions::PairStateType::PASSIVE);
        } else if (pairEventType == PairEventType::PEER_BACKUP) {
            // two backups are a wrong configuration
            fatalEvent = true;
        } else if (pairEventType == PairEventType::CLIENT_REQUEST) {
            // the backup never takes a client before it is passive
            pairResultType = PairResultType::REFUSED;
        }
        break;
    }
    case JobqDefinitions::PairStateType::ACTIVE: {
        if (pairEventType == PairEventType::PEER_ACTIVE) {
            // two active brokers are the split brain
            fatalEvent = true;
        }
        break;
    }
    case JobqDefinitions::PairStateType::PASSIVE: {
        if (pairEventType == PairEventType::PEER_PRIMARY
            || pairEventType == PairEventType::PEER_BACKUP) {
            // the peer restarted and waits, this broker serves
            this->setPairStateType(JobqDefinitions::PairStateType::ACTIVE);
        } else if (pairEventType == PairEventType::PEER_PASSIVE) {
            // two passive brokers serve nobody
            fatalEvent = true;
        } else if (pairEventType == PairEventType::CLIENT_REQUEST) {
            // a client turns the passive broker active only when the peer is silent
            if (this->getPeerSilent(currentTime)) {
                this->setPairStateType(JobqDefinitions::PairStateType::ACTIVE);
            } else {
                pairResultType = PairResultType::REFUSED;
            }
        }
        break;
    }
    case JobqDefinitions::PairStateType::UNKNOWN:
    default: {
        return PairResultType::UNKNOWN;
    }
    }

    // a fatal event stops the broker
    if (fatalEvent) {
        this->fatal = true;

        // warn the user
        const std::string warningMessage = this->brokerName + ": FATAL, "
                                           + std::string(fromPairEventType(pairEventType))
                                           + " in the state "
                                           + std::string(JobqDefinitions::getPairStateTypeText(
                                               this->pairStateType));
        Utils::logWarning(warningMessage);
        return PairResultType::FATAL;
    }

    // the transition is done
    return pairResultType;
}

void BrokerPair::maintain(const std::chrono::milliseconds currentTime)
{
    // only an open pair publishes
    if (!this->opened) {
        return;
    }

    // publish at the first call, at every period and at once after a change
    const bool periodPassed = currentTime - this->lastPublishTime
                              >= JobqSettings::PEER_STATE_PERIOD_MSEC;
    if (this->published && !periodPassed) {
        return;
    }

    // publish the own state
    const JobqMessages::PeerStateMessage peerStateMessage(this->pairStateType, this->brokerName);
    if (!peerStateMessage.getValid()) {
        return;
    }
    [[maybe_unused]] const Definitions::SocketStatusType socketStatusType
        = this->publisher.publish(std::string(JobqDefinitions::PEER_STATE_TOPIC),
                                  JobqDefinitions::fromMessageType(
                                      JobqDefinitions::MessageType::PEER_STATE),
                                  peerStateMessage.getBytes());
    this->published = true;
    this->lastPublishTime = currentTime;
}

void BrokerPair::onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope)
{
    // the publication must be a peer state
    if (topic != JobqDefinitions::PEER_STATE_TOPIC
        || envelope.getMessageType()
               != JobqDefinitions::fromMessageType(JobqDefinitions::MessageType::PEER_STATE)) {
        return;
    }
    const JobqMessages::PeerStateMessage peerStateMessage(envelope.getBody().data(),
                                                          envelope.getBody().size());
    if (!peerStateMessage.getValid()) {
        return;
    }

    // the state of the peer is the event
    PairEventType pairEventType = PairEventType::UNKNOWN;
    switch (peerStateMessage.getPairStateType()) {
    case JobqDefinitions::PairStateType::PRIMARY: {
        pairEventType = PairEventType::PEER_PRIMARY;
        break;
    }
    case JobqDefinitions::PairStateType::BACKUP: {
        pairEventType = PairEventType::PEER_BACKUP;
        break;
    }
    case JobqDefinitions::PairStateType::ACTIVE: {
        pairEventType = PairEventType::PEER_ACTIVE;
        break;
    }
    case JobqDefinitions::PairStateType::PASSIVE: {
        pairEventType = PairEventType::PEER_PASSIVE;
        break;
    }
    case JobqDefinitions::PairStateType::UNKNOWN:
    default: {
        return;
    }
    }

    // run the event at the current time, the result lives on in the fatal flag
    [[maybe_unused]] const PairResultType pairResultType = this->handleEvent(pairEventType,
                                                                             this->clock.getTime());
}

void BrokerPair::onReceivedGap([[maybe_unused]] const std::string &topic,
                               [[maybe_unused]] const uint64_t firstMissing,
                               [[maybe_unused]] const uint64_t lastMissing)
{
    // every state replaces the one before, a gap loses nothing
}

JobqDefinitions::PairStateType BrokerPair::getPairStateType() const
{
    // expose the state
    return this->pairStateType;
}

PairRoleType BrokerPair::getPairRoleType() const
{
    // expose the role
    return this->pairRoleType;
}

bool BrokerPair::getActive() const
{
    // a fatal pair serves nobody
    return !this->fatal && this->pairStateType == JobqDefinitions::PairStateType::ACTIVE;
}

bool BrokerPair::getFatal() const
{
    // expose the fatal flag
    return this->fatal;
}

std::chrono::milliseconds BrokerPair::getPeerSeenTime() const
{
    // a peer that was never heard has time zero
    return this->peerHeard ? this->peerSeenTime : std::chrono::milliseconds::zero();
}

std::string BrokerPair::getStateEndpoint() const
{
    // expose the bound endpoint of the state publisher
    return this->publisher.getEndpoint();
}

void BrokerPair::setPairStateType(const JobqDefinitions::PairStateType pairStateType)
{
    // a state that stays needs no log line and no publication
    if (pairStateType == this->pairStateType) {
        return;
    }
    this->pairStateType = pairStateType;

    // the peer learns the change at once
    this->published = false;

    // notify the user
    Utils::printLine(getPairStateLine(this->brokerName, pairStateType));
}

bool BrokerPair::getPeerSilent(const std::chrono::milliseconds currentTime) const
{
    // a peer that was never heard is silent since the start of this broker
    const std::chrono::milliseconds referenceTime = this->peerHeard ? this->peerSeenTime
                                                                    : this->startTime;
    return currentTime - referenceTime >= JobqSettings::PEER_SILENCE_TIMEOUT_MSEC;
}

} // namespace netcom::BrokerPair
