#include "../include/IngestProxy.h"

#include <algorithm>
#include <numeric>
#include <utility>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Endpoint.h"
#include "../../../core/include/RetryReport.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../include/DurableIngest.h"
#include "../include/FleetDefinitions.h"

namespace netcom::IngestProxy {

namespace {

/*
 * Get whether a frame is a topic of the fleet: not empty and within the topic size.
 */
bool getTopicValid(const zmq::message_t &frame)
{
    // topic must have a byte and fit its limit
    return !frame.empty() && frame.size() <= FleetDefinitions::MAXIMUM_TOPIC_SIZE;
}

/*
 * Get the size of the prefix of the first levels of a topic, the whole topic for fewer levels.
 * It measures the prefix of FleetDefinitions::getTopicPrefix without building the text for every message.
 */
size_t getTopicPrefixSize(const std::string_view topic, const size_t levelCount)
{
    // walk over the separators of the levels
    size_t prefixSize = 0;
    for (size_t levelIndex = 0; levelIndex < levelCount; ++levelIndex) {
        const size_t separatorIndex = topic.find(FleetDefinitions::TOPIC_SEPARATOR, prefixSize);
        if (separatorIndex == std::string_view::npos) {
            return topic.size();
        }
        prefixSize = separatorIndex + 1;
    }

    // levels with the separator at their end
    return prefixSize;
}

/*
 * Get whether a table lets a user id subscribe to a prefix, no table allows every subscription.
 */
bool getSubscriptionAllowed(
    const std::shared_ptr<const TopicAccessTable::TopicAccessTable> &topicAccessTable,
    const std::string &userId,
    const std::string &prefix)
{
    // without a table every subscription is applied
    if (topicAccessTable == nullptr) {
        return true;
    }

    // the table decides by the User-Id
    return topicAccessTable->getSubscribeAllowed(userId, prefix);
}

/*
 * Get whether a topic starts with one of the prefixes.
 */
bool getTopicMatched(const std::set<std::string> &prefixes, const std::string_view topic)
{
    // compare the bytes of every prefix
    return std::any_of(prefixes.cbegin(), prefixes.cend(), [&topic](const std::string &prefix) {
        // topic must start with the prefix
        return topic.size() >= prefix.size() && topic.compare(0, prefix.size(), prefix) == 0;
    });
}

/*
 * Copy the frames of a message into the frames of another one, a long frame shares its bytes.
 */
void copyFrames(std::vector<zmq::message_t> &frames, std::vector<zmq::message_t> &copiedFrames)
{
    // replace the copy of the last message
    copiedFrames.clear();
    std::for_each(frames.begin(), frames.end(), [&copiedFrames](zmq::message_t &frame) {
        // copy the frame without its bytes when libzmq shares them
        copiedFrames.emplace_back();
        copiedFrames.back().copy(frame);
    });
}

} // namespace

bool getEnvelopeHeaderValid(const zmq::message_t &frame)
{
    // MessagePack bytes of the array header and of the version
    static constexpr uint8_t fixArrayFirst = 0x90;
    static constexpr uint8_t fixArrayLast = 0x9F;
    static constexpr uint8_t fixArrayCountMask = 0x0F;
    static constexpr uint8_t array16 = 0xDC;
    static constexpr uint8_t array32 = 0xDD;
    static constexpr size_t array16HeaderSize = 3;
    static constexpr size_t array32HeaderSize = 5;
    static constexpr uint8_t positiveFixIntLast = 0x7F;

    // frame must hold an array header and a version
    const uint8_t *data = frame.data<uint8_t>();
    const size_t size = frame.size();
    if (size < 2) {
        return false;
    }

    // array must hold at least the fields of the envelope
    size_t headerSize = 1;
    if (data[0] >= fixArrayFirst && data[0] <= fixArrayLast) {
        const size_t elementCount = static_cast<size_t>(data[0] & fixArrayCountMask);
        if (elementCount < Definitions::ENVELOPE_FIELD_COUNT) {
            return false;
        }
    }

    // a longer array of a newer version has a header of 16 or 32 bits
    else if (data[0] == array16) {
        headerSize = array16HeaderSize;
    } else if (data[0] == array32) {
        headerSize = array32HeaderSize;
    } else {
        return false;
    }

    // version must be a positive integer of one byte, the protocol version or a newer one
    if (size <= headerSize) {
        return false;
    }
    const uint8_t version = data[headerSize];
    return version >= Definitions::PROTOCOL_VERSION && version <= positiveFixIntLast;
}

IngestProxy::IngestProxy(Context::Context &context,
                         const Clock::Clock &clock,
                         const std::string_view name,
                         const IngestProxyConfiguration &ingestProxyConfiguration)
    : GenericWorker::GenericWorker(context, clock, name)
    , ingestProxyConfiguration(ingestProxyConfiguration)
    , ingestSocket(context, Definitions::SocketType::XSUB, std::string(name) + ".ingest")
    , publicSocket(context, Definitions::SocketType::XPUB, std::string(name) + ".public")
    , alerterSocket(nullptr)
    , upstreamSocket(nullptr)
    , ingestIndex(0)
    , publicIndex(0)
    , alerterIndex(0)
    , upstreamIndex(0)
    , reactor(nullptr)
    , subscriptionCounts()
    , publicPrefixes()
    , alerterPrefixes()
    , upstreamPrefixes()
    , appliedCounts()
    , refusedCounts()
    , userSubscriptionCounts()
    , alerterPending()
    , copiedFrames()
    , topicAccessTable(nullptr)
    , accessControlled(false)
    , reopenRetryPolicy(nullptr)
    , reopenPending(false)
    , reopenAttempt(0)
    , reopenTime(std::chrono::milliseconds::zero())
    , reopenStartTime(std::chrono::milliseconds::zero())
    , threadStatistics()
    , threadStatisticsChanged(false)
    , threadPrefixCounters()
    , changedPrefixCounters()
    , statisticsMutex()
    , nextTopicAccessTable(nullptr)
    , nextTopicAccessTableSet(false)
    , ingestStatistics()
    , prefixCounters()
    , boundIngestEndpoint()
    , boundPublicEndpoint()
    , boundAlerterEndpoint()
{}

IngestProxy::~IngestProxy()
{
    // stop the thread while the members still exist
    this->stop();
}

void IngestProxy::setTopicAccessTable(
    const std::shared_ptr<const TopicAccessTable::TopicAccessTable> &changedTopicAccessTable)
{
    // hand the table over to the thread of the proxy, which takes it at its next maintain
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->nextTopicAccessTable = changedTopicAccessTable;
    this->nextTopicAccessTableSet = true;
}

IngestStatistics IngestProxy::getIngestStatistics() const
{
    // expose a copy of the counters under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->ingestStatistics;
}

std::map<std::string, PrefixCounter> IngestProxy::getPrefixCounters() const
{
    // expose a copy of the prefix counters under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->prefixCounters;
}

std::string IngestProxy::getIngestEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundIngestEndpoint;
}

std::string IngestProxy::getPublicEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundPublicEndpoint;
}

std::string IngestProxy::getAlerterEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    return this->boundAlerterEndpoint;
}

bool IngestProxy::openSockets(Reactor::Reactor &reactor)
{
    // keep the reactor, a reopen that gives up stops it
    this->reactor = &reactor;

    // take the table that the owner handed over before the start, it chooses the mode of the public XPUB
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        if (this->nextTopicAccessTableSet) {
            this->topicAccessTable = this->nextTopicAccessTable;
            this->nextTopicAccessTable = nullptr;
            this->nextTopicAccessTableSet = false;
        }
    }
    this->accessControlled = this->topicAccessTable != nullptr;

    // forget the subscriptions, the queue and the counters of an earlier run
    this->subscriptionCounts.clear();
    this->publicPrefixes.clear();
    this->alerterPrefixes.clear();
    this->upstreamPrefixes.clear();
    this->appliedCounts.clear();
    this->refusedCounts.clear();
    this->userSubscriptionCounts.clear();
    this->alerterPending.clear();
    this->threadStatistics = IngestStatistics();
    this->threadStatisticsChanged = false;
    this->threadPrefixCounters.clear();
    this->changedPrefixCounters.clear();
    this->reopenPending = false;
    this->reopenAttempt = 0;

    // the jitter of a rebind comes from the start time, a mock clock makes it repeatable
    const uint32_t reopenSeed = static_cast<uint32_t>(this->getClock().getTime().count());
    this->reopenRetryPolicy.reset(new RetryPolicy::RetryPolicy(reopenSeed));

    // XSUB of the devices must open and bind
    if (this->ingestSocket.open(this->ingestProxyConfiguration.ingestSocketOptions)
            != Definitions::SocketStatusType::OPENED
        || this->ingestSocket.bind(this->ingestProxyConfiguration.ingestEndpoint)
               != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // public XPUB must open with its high water mark and, under the ACLs, the manual mode
    SocketOptions::SocketOptions publicSocketOptions = this->ingestProxyConfiguration
                                                           .publicSocketOptions;
    publicSocketOptions.sendHighWaterMark = FleetSettings::PUBLIC_SEND_HIGH_WATER_MARK;
    publicSocketOptions.xpubManual = this->accessControlled;
    publicSocketOptions.xpubVerbose = false;
    if (this->publicSocket.open(publicSocketOptions) != Definitions::SocketStatusType::OPENED
        || this->publicSocket.bind(this->ingestProxyConfiguration.publicEndpoint)
               != Definitions::SocketStatusType::BOUND) {
        return false;
    }

    // alerter XPUB must open lossless with its high water mark and bind
    if (!this->ingestProxyConfiguration.alerterEndpoint.empty()) {
        this->alerterSocket.reset(new Socket::Socket(this->getContext(),
                                                     Definitions::SocketType::XPUB,
                                                     this->getName() + ".alerter"));
        SocketOptions::SocketOptions alerterSocketOptions = DurableIngest::getDurableSocketOptions(
            this->ingestProxyConfiguration.alerterSocketOptions);
        alerterSocketOptions.sendHighWaterMark = FleetSettings::ALERTER_SEND_HIGH_WATER_MARK;
        alerterSocketOptions.xpubNodrop = true;
        alerterSocketOptions.xpubManual = false;
        alerterSocketOptions.xpubVerbose = false;
        if (this->alerterSocket->open(alerterSocketOptions) != Definitions::SocketStatusType::OPENED
            || this->alerterSocket->bind(this->ingestProxyConfiguration.alerterEndpoint)
                   != Definitions::SocketStatusType::BOUND) {
            return false;
        }
    }

    // upstream XPUB must open and connect to the XSUB of the central proxy
    if (!this->ingestProxyConfiguration.upstreamEndpoint.empty()) {
        this->upstreamSocket.reset(new Socket::Socket(this->getContext(),
                                                      Definitions::SocketType::XPUB,
                                                      this->getName() + ".upstream"));
        SocketOptions::SocketOptions upstreamSocketOptions;
        upstreamSocketOptions.sendHighWaterMark = FleetSettings::PUBLIC_SEND_HIGH_WATER_MARK;

        // NOTE: the central proxy is a CURVE server of the device domain, the regional proxy is its client
        const SocketOptions::SocketOptions &ingestSocketOptions = this->ingestProxyConfiguration
                                                                      .ingestSocketOptions;
        if (ingestSocketOptions.mechanismType == Definitions::MechanismType::CURVE) {
            upstreamSocketOptions.mechanismType = Definitions::MechanismType::CURVE;
            upstreamSocketOptions.curvePublicKey = ingestSocketOptions.curvePublicKey;
            upstreamSocketOptions.curveSecretKey = ingestSocketOptions.curveSecretKey;
            upstreamSocketOptions.curveServerKey = ingestSocketOptions.curveServerKey.empty()
                                                       ? ingestSocketOptions.curvePublicKey
                                                       : ingestSocketOptions.curveServerKey;
        }
        if (this->upstreamSocket->open(upstreamSocketOptions)
                != Definitions::SocketStatusType::OPENED
            || this->upstreamSocket->connect(this->ingestProxyConfiguration.upstreamEndpoint)
                   != Definitions::SocketStatusType::CONNECTED) {
            return false;
        }
    }

    // keep the endpoints with the ports of the system and clear the counters of an earlier run
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->boundIngestEndpoint = this->ingestSocket.getLastEndpoint();
        this->boundPublicEndpoint = this->publicSocket.getLastEndpoint();
        this->boundAlerterEndpoint = this->alerterSocket != nullptr
                                         ? this->alerterSocket->getLastEndpoint()
                                         : std::string();
        this->ingestStatistics = IngestStatistics();
        this->prefixCounters.clear();
    }

    // watch every socket
    this->ingestIndex = reactor.addSocket(this->ingestSocket);
    this->publicIndex = reactor.addSocket(this->publicSocket);
    if (this->alerterSocket != nullptr) {
        this->alerterIndex = reactor.addSocket(*this->alerterSocket);
    }
    if (this->upstreamSocket != nullptr) {
        this->upstreamIndex = reactor.addSocket(*this->upstreamSocket);
    }

    // sockets opened successfully
    return true;
}

void IngestProxy::closeSockets()
{
    // the counters of the last messages stay readable after the stop
    this->publishStatistics();

    /*
     * Unbind the in-process endpoints before the close, so that a new proxy can bind them at once.
     * NOTE: libzmq frees an in-process endpoint only a moment after the close of its socket.
     */
    const auto unbindInprocEndpoint = [this](Socket::Socket &socket) {
        // socket must be open and bound to an in-process endpoint of a running context
        if (!socket.getOpened() || this->getContext().getShutDown()
            || !Endpoint::isInprocEndpoint(socket.getLastEndpoint())) {
            return;
        }

        // free the endpoint
        [[maybe_unused]] const Definitions::SocketStatusType unbindStatusType = socket.unbind(
            socket.getLastEndpoint());
    };
    unbindInprocEndpoint(this->ingestSocket);
    unbindInprocEndpoint(this->publicSocket);
    if (this->alerterSocket != nullptr) {
        unbindInprocEndpoint(*this->alerterSocket);
    }

    // close the sockets in the thread that owns them
    this->ingestSocket.close();
    this->publicSocket.close();
    if (this->alerterSocket != nullptr) {
        this->alerterSocket->close();
    }
    if (this->upstreamSocket != nullptr) {
        this->upstreamSocket->close();
    }

    // forget the messages that wait for the alerter and the reactor of the thread
    this->alerterPending.clear();
    this->copiedFrames.clear();
    this->reactor = nullptr;

    // forget the endpoints under the lock
    const std::lock_guard<std::mutex> locker(this->statisticsMutex);
    this->boundIngestEndpoint.clear();
    this->boundPublicEndpoint.clear();
    this->boundAlerterEndpoint.clear();
    this->ingestStatistics.alerterPendingCount = 0;
}

void IngestProxy::onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames)
{
    // publications come from the XSUB of the devices
    if (socketIndex == this->ingestIndex) {
        this->onReceivedPublication(frames);
        return;
    }

    // subscriptions come from the XPUBs
    this->onReceivedSubscription(socketIndex, frames);
}

void IngestProxy::maintain(const std::chrono::milliseconds currentTime)
{
    // take a table that another thread handed over
    std::shared_ptr<const TopicAccessTable::TopicAccessTable> newTopicAccessTable(nullptr);
    bool newTopicAccessTableSet = false;
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        if (this->nextTopicAccessTableSet) {
            newTopicAccessTable = this->nextTopicAccessTable;
            newTopicAccessTableSet = true;
            this->nextTopicAccessTable = nullptr;
            this->nextTopicAccessTableSet = false;
        }
    }
    if (newTopicAccessTableSet) {
        this->takeTopicAccessTable(newTopicAccessTable);
    }

    // bind the public XPUB again when its next attempt is due
    if (this->reopenPending && currentTime >= this->reopenTime) {
        this->reopenPublicSocket(currentTime);
    }

    // send the messages that wait for the alerter before any newer one
    if (!this->alerterPending.empty()) {
        this->sendPendingAlerterMessages();
    }

    // publish the counters of this poll under one lock
    this->publishStatistics();
}

void IngestProxy::onReceivedPublication(std::vector<zmq::message_t> &frames)
{
    // keep track of messages, every byte of every frame counts
    const uint64_t byteCount = std::accumulate(frames.cbegin(),
                                               frames.cend(),
                                               static_cast<uint64_t>(0),
                                               [](const uint64_t sum, const zmq::message_t &frame) {
                                                   return sum + frame.size();
                                               });
    ++this->threadStatistics.ingestCount;
    this->threadStatistics.ingestByteCount += byteCount;
    this->threadStatisticsChanged = true;

    // message must be exactly a topic and an envelope
    if (frames.size() != 2 || !getTopicValid(frames.at(0))
        || !getEnvelopeHeaderValid(frames.at(1))) {
        ++this->threadStatistics.malformedCount;
        return;
    }
    const std::string_view topic = frames.at(0).to_string_view();

    // publisher must be allowed to publish the topic under the User-Id of its connection
    if (this->topicAccessTable != nullptr) {
        const std::string userId = Socket::getMessageProperty(frames.at(0),
                                                              Definitions::USER_ID_PROPERTY);
        if (!this->topicAccessTable->getPublishAllowed(userId, topic)) {
            ++this->threadStatistics.forgedCount;
            return;
        }
    }

    // count the publication under its prefix
    this->countPublication(topic, byteCount);

    // send a copy to the alerter when it subscribed to the topic, the alerter is lossless up to its queue
    if (this->alerterSocket != nullptr && getTopicMatched(this->alerterPrefixes, topic)) {
        this->sendToAlerter(frames);
    }

    // send a copy to the central proxy when its XSUB subscribed to the topic
    if (this->upstreamSocket != nullptr && getTopicMatched(this->upstreamPrefixes, topic)) {
        copyFrames(frames, this->copiedFrames);
        if (this->upstreamSocket->send(this->copiedFrames, true)
            == Definitions::SocketStatusType::SENT) {
            ++this->threadStatistics.upstreamSentCount;
        }
    }

    // send the publication itself to the public XPUB, a slow consumer drops at its high water mark
    if (this->publicSocket.send(frames, true) == Definitions::SocketStatusType::SENT) {
        ++this->threadStatistics.forwardedCount;
    }
}

void IngestProxy::onReceivedSubscription(const size_t socketIndex,
                                         std::vector<zmq::message_t> &frames)
{
    // the flag byte of a subscription message
    static constexpr uint8_t subscribeFlag = 1;
    static constexpr uint8_t unsubscribeFlag = 0;

    // keep track of messages
    this->threadStatisticsChanged = true;

    // message must be one frame of a flag byte and a prefix, an XSUB peer may send anything upstream
    if (frames.size() != 1 || frames.at(0).empty()) {
        ++this->threadStatistics.malformedCount;
        return;
    }
    const uint8_t flag = *frames.at(0).data<uint8_t>();
    if (flag != subscribeFlag && flag != unsubscribeFlag) {
        ++this->threadStatistics.malformedCount;
        return;
    }
    const bool subscribed = flag == subscribeFlag;
    const std::string prefix(frames.at(0).data<char>() + 1, frames.at(0).size() - 1);
    if (subscribed) {
        ++this->threadStatistics.subscriptionCount;
    } else {
        ++this->threadStatistics.unsubscriptionCount;
    }

    // manual public XPUB checks every subscription against its User-Id
    if (socketIndex == this->publicIndex && this->accessControlled) {
        const std::string userId = Socket::getMessageProperty(frames.at(0),
                                                              Definitions::USER_ID_PROPERTY);
        this->onReceivedManualSubscription(subscribed, prefix, userId);
        return;
    }

    // an XPUB without the manual mode reports the first subscribe and the last unsubscribe of a prefix
    std::set<std::string> *heldPrefixes = nullptr;
    if (socketIndex == this->publicIndex) {
        heldPrefixes = &this->publicPrefixes;
    } else if (this->alerterSocket != nullptr && socketIndex == this->alerterIndex) {
        heldPrefixes = &this->alerterPrefixes;
    } else if (this->upstreamSocket != nullptr && socketIndex == this->upstreamIndex) {
        heldPrefixes = &this->upstreamPrefixes;
    }

    // socket must be one of the XPUBs
    if (heldPrefixes == nullptr) {
        return;
    }

    // hold or release the prefix for the XPUB
    if (subscribed) {
        this->holdPrefix(*heldPrefixes, prefix);
    } else {
        this->releasePrefix(*heldPrefixes, prefix);
    }
}

void IngestProxy::onReceivedManualSubscription(const bool subscribed,
                                               const std::string &prefix,
                                               const std::string &userId)
{
    // decide by the table, which stays the same until a new table reopens the XPUB
    const bool allowed = getSubscriptionAllowed(this->topicAccessTable, userId, prefix);

    // a subscription is applied to the pipe of the consumer only when the table allows it
    if (subscribed) {
        ++this->userSubscriptionCounts[prefix][userId];
        if (!allowed) {
            ++this->threadStatistics.refusedSubscriptionCount;
            ++this->refusedCounts[prefix];
            return;
        }

        // NOTE: a manual XPUB applies the subscription to the pipe of the message read last
        if (this->publicSocket.subscribe(prefix) != Definitions::SocketStatusType::OPENED) {
            return;
        }
        ++this->appliedCounts[prefix];
        this->holdPrefix(this->publicPrefixes, prefix);
        return;
    }

    /*
     * Take an applied subscription back from the pipe of the consumer.
     * NOTE: libzmq ignores it for a refused subscription and for a peer that left, which has no pipe any more.
     */
    if (allowed) {
        [[maybe_unused]] const Definitions::SocketStatusType unsubscribeStatusType
            = this->publicSocket.unsubscribe(prefix);
    }

    // forget the subscription in the counts
    this->removeManualSubscription(prefix, userId, allowed);
}

void IngestProxy::removeManualSubscription(const std::string &prefix,
                                           const std::string &userId,
                                           const bool allowed)
{
    // subscriptions of the prefix by User-Id
    const std::map<std::string, std::map<std::string, uint64_t>>::iterator userCounts
        = this->userSubscriptionCounts.find(prefix);
    std::map<std::string, uint64_t>::iterator userCount;
    bool userCountFound = false;
    if (userCounts != this->userSubscriptionCounts.end()) {
        userCount = userId.empty() && userCounts->second.size() == 1
                        ? userCounts->second.begin()
                        : userCounts->second.find(userId);
        userCountFound = userCount != userCounts->second.end();
    }

    // a consumer with a User-Id takes back only what it subscribed to
    if (!userId.empty() && !userCountFound) {
        return;
    }

    // forget one subscription of the User-Id, a peer that left is known only when one User-Id holds the prefix
    if (userCountFound) {
        --userCount->second;
        if (userCount->second == 0) {
            userCounts->second.erase(userCount);
        }
        if (userCounts->second.empty()) {
            this->userSubscriptionCounts.erase(userCounts);
        }
    }

    /*
     * Choose whether the unsubscription takes a refused or an applied subscription.
     * A consumer with a User-Id takes back what the table decided for it.
     * NOTE: libzmq 4.3.5 sends one unsubscription without metadata per subscription of a peer that left.
     * Those cover refused subscriptions too, so a refused one goes first and a held prefix is never released early.
     */
    const std::map<std::string, uint64_t>::iterator refusedCount = this->refusedCounts.find(prefix);
    const bool refusedTaken = userId.empty() ? refusedCount != this->refusedCounts.end() : !allowed;
    if (refusedTaken) {
        if (refusedCount != this->refusedCounts.end()) {
            --refusedCount->second;
            if (refusedCount->second == 0) {
                this->refusedCounts.erase(refusedCount);
            }
        }
        return;
    }

    // applied subscription must be counted
    const std::map<std::string, uint64_t>::iterator appliedCount = this->appliedCounts.find(prefix);
    if (appliedCount == this->appliedCounts.end()) {
        return;
    }

    // forget one applied subscription, the last one releases the prefix of the public XPUB
    --appliedCount->second;
    if (appliedCount->second == 0) {
        this->appliedCounts.erase(appliedCount);
        this->releasePrefix(this->publicPrefixes, prefix);
    }
}

void IngestProxy::holdPrefix(std::set<std::string> &heldPrefixes, const std::string &prefix)
{
    // XPUB must not hold the prefix yet
    if (!heldPrefixes.insert(prefix).second) {
        return;
    }

    // the first XPUB that holds the prefix subscribes the devices to it
    uint64_t &subscriptionCount = this->subscriptionCounts[prefix];
    ++subscriptionCount;
    if (subscriptionCount == 1) {
        this->sendSubscription(true, prefix);
    }
}

void IngestProxy::releasePrefix(std::set<std::string> &heldPrefixes, const std::string &prefix)
{
    // XPUB must hold the prefix
    if (heldPrefixes.erase(prefix) == 0) {
        return;
    }

    // prefix must be counted
    const std::map<std::string, uint64_t>::iterator subscriptionCount = this->subscriptionCounts
                                                                            .find(prefix);
    if (subscriptionCount == this->subscriptionCounts.end()) {
        return;
    }

    // the last XPUB that held the prefix unsubscribes the devices from it
    --subscriptionCount->second;
    if (subscriptionCount->second == 0) {
        this->subscriptionCounts.erase(subscriptionCount);
        this->sendSubscription(false, prefix);
    }
}

void IngestProxy::sendSubscription(const bool subscribed, const std::string &prefix)
{
    // the flag byte of a subscription message
    static constexpr uint8_t subscribeFlag = 1;
    static constexpr uint8_t unsubscribeFlag = 0;

    // build the flag and the prefix in one frame
    std::vector<zmq::message_t> subscriptionFrames;
    subscriptionFrames.emplace_back(prefix.size() + 1);
    uint8_t *data = subscriptionFrames.back().data<uint8_t>();
    data[0] = subscribed ? subscribeFlag : unsubscribeFlag;
    std::copy(prefix.cbegin(), prefix.cend(), data + 1);

    // XSUB sends the subscription to every device and to every device that connects later
    if (this->ingestSocket.send(subscriptionFrames, true) != Definitions::SocketStatusType::SENT) {
        // warn the user
        const std::string warningMessage = "IngestProxy " + this->getName()
                                           + " can not forward the subscription of " + prefix;
        Utils::logWarning(warningMessage);
    }
}

void IngestProxy::sendToAlerter(std::vector<zmq::message_t> &frames)
{
    // the oldest waiting messages go first, so the alerter sees every topic in its order
    if (!this->alerterPending.empty()) {
        this->sendPendingAlerterMessages();
    }

    // send the copy at once when nothing waits
    copyFrames(frames, this->copiedFrames);
    if (this->alerterPending.empty()) {
        const Definitions::SocketStatusType socketStatusType = this->alerterSocket
                                                                   ->send(this->copiedFrames, true);
        if (socketStatusType == Definitions::SocketStatusType::SENT) {
            ++this->threadStatistics.alerterSentCount;
            return;
        }

        // a refusal other than the high water mark loses the message
        if (socketStatusType != Definitions::SocketStatusType::WOULD_BLOCK) {
            ++this->threadStatistics.alerterDroppedCount;
            return;
        }
    }

    // queue must have room, a full queue drops and counts
    if (this->alerterPending.size() >= FleetSettings::MAXIMUM_ALERTER_PENDING_COUNT) {
        ++this->threadStatistics.alerterDroppedCount;
        return;
    }

    // keep the copy at the end of the queue
    this->alerterPending.emplace_back();
    this->alerterPending.back().swap(this->copiedFrames);
    this->threadStatistics.alerterPendingCount = this->alerterPending.size();
}

void IngestProxy::sendPendingAlerterMessages()
{
    // send from the front until the alerter XPUB refuses
    while (!this->alerterPending.empty()) {
        const Definitions::SocketStatusType socketStatusType
            = this->alerterSocket->send(this->alerterPending.front(), true);

        // a full alerter keeps the rest of the queue
        if (socketStatusType == Definitions::SocketStatusType::WOULD_BLOCK) {
            break;
        }

        // count a sent message, any other refusal loses it
        if (socketStatusType == Definitions::SocketStatusType::SENT) {
            ++this->threadStatistics.alerterSentCount;
        } else {
            ++this->threadStatistics.alerterDroppedCount;
        }
        this->alerterPending.pop_front();
    }

    // keep track of the queue
    this->threadStatistics.alerterPendingCount = this->alerterPending.size();
    this->threadStatisticsChanged = true;
}

void IngestProxy::countPublication(const std::string_view topic, const uint64_t byteCount)
{
    // prefix of the topic at the prefix depth, without building its text
    const std::string_view prefix
        = topic.substr(0, getTopicPrefixSize(topic, this->ingestProxyConfiguration.prefixDepth));

    // a known prefix counts the publication
    std::map<std::string, PrefixCounter, std::less<>>::iterator prefixCounter
        = this->threadPrefixCounters.find(prefix);
    if (prefixCounter == this->threadPrefixCounters.end()) {
        // prefixes beyond the maximum count only their messages
        if (this->threadPrefixCounters.size() >= FleetSettings::MAXIMUM_PREFIX_COUNTER_COUNT) {
            ++this->threadStatistics.otherPrefixCount;
            return;
        }

        // count a new prefix
        prefixCounter = this->threadPrefixCounters.emplace(std::string(prefix), PrefixCounter())
                            .first;
        this->threadStatistics.prefixCount = this->threadPrefixCounters.size();
    }
    ++prefixCounter->second.messageCount;
    prefixCounter->second.byteCount += byteCount;

    // remember the counter for the next publication of the counters
    if (this->changedPrefixCounters.empty() || this->changedPrefixCounters.back() != prefixCounter) {
        this->changedPrefixCounters.push_back(prefixCounter);
    }
}

void IngestProxy::takeTopicAccessTable(
    const std::shared_ptr<const TopicAccessTable::TopicAccessTable> &newTopicAccessTable)
{
    // a table of a proxy without the manual mode applies to the publications only
    if (newTopicAccessTable != nullptr && !this->accessControlled) {
        // warn the user
        const std::string warningMessage
            = "IngestProxy " + this->getName()
              + " started without a table, its subscribe ACL needs a restart";
        Utils::logWarning(warningMessage);
    }

    // find a subscription whose decision the new table changes
    const bool decisionChanged = std::any_of(
        this->userSubscriptionCounts.cbegin(),
        this->userSubscriptionCounts.cend(),
        [this, &newTopicAccessTable](
            const std::pair<const std::string, std::map<std::string, uint64_t>> &userCounts) {
            // compare the decisions of every User-Id of the prefix
            return std::any_of(userCounts.second.cbegin(),
                               userCounts.second.cend(),
                               [this, &newTopicAccessTable, &userCounts](
                                   const std::pair<const std::string, uint64_t> &userCount) {
                                   // decision of the old table against the decision of the new one
                                   return getSubscriptionAllowed(this->topicAccessTable,
                                                                 userCount.first,
                                                                 userCounts.first)
                                          != getSubscriptionAllowed(newTopicAccessTable,
                                                                    userCount.first,
                                                                    userCounts.first);
                               });
        });

    // take the table, the publications are checked against it from now on
    this->topicAccessTable = newTopicAccessTable;

    // NOTE: a manual XPUB can take back a subscription only from the pipe of the message read last
    if (this->accessControlled && decisionChanged) {
        this->reopenPending = true;
        this->reopenAttempt = 0;
        this->reopenTime = std::chrono::milliseconds::zero();
    }
}

void IngestProxy::reopenPublicSocket(const std::chrono::milliseconds currentTime)
{
    // the first attempt starts the report
    if (this->reopenAttempt == 0) {
        this->reopenStartTime = currentTime;
    }

    // the public XPUB of this run must be known
    const std::string publicEndpoint = this->publicSocket.getOpened()
                                           ? this->publicSocket.getLastEndpoint()
                                           : this->getPublicEndpoint();
    if (publicEndpoint.empty()) {
        this->reopenPending = false;
        return;
    }

    // close the XPUB, every connection and every subscription of it ends with it
    if (this->publicSocket.getOpened()) {
        // notify the user
        const std::string debugMessage = "IngestProxy " + this->getName()
                                         + " reopens its public XPUB after a new table";
        Utils::logDebug(debugMessage);

        // free the endpoint, then close the socket
        [[maybe_unused]] const Definitions::SocketStatusType unbindStatusType
            = this->publicSocket.unbind(publicEndpoint);
        this->publicSocket.close();

        // forget the subscriptions of the closed XPUB and release its prefixes
        const std::set<std::string> heldPrefixes = this->publicPrefixes;
        std::for_each(heldPrefixes.cbegin(), heldPrefixes.cend(), [this](const std::string &prefix) {
            // release the prefix of the closed XPUB
            this->releasePrefix(this->publicPrefixes, prefix);
        });
        this->appliedCounts.clear();
        this->refusedCounts.clear();
        this->userSubscriptionCounts.clear();
    }

    // XPUB must open in the manual mode again
    SocketOptions::SocketOptions publicSocketOptions = this->ingestProxyConfiguration
                                                           .publicSocketOptions;
    publicSocketOptions.sendHighWaterMark = FleetSettings::PUBLIC_SEND_HIGH_WATER_MARK;
    publicSocketOptions.xpubManual = true;
    publicSocketOptions.xpubVerbose = false;
    if (this->publicSocket.open(publicSocketOptions) == Definitions::SocketStatusType::OPENED
        && this->publicSocket.bind(publicEndpoint) == Definitions::SocketStatusType::BOUND) {
        // notify the user
        const std::string debugMessage = "IngestProxy " + this->getName()
                                         + " bound its public XPUB again on " + publicEndpoint;
        Utils::logDebug(debugMessage);

        // XPUB reopened successfully
        this->reopenPending = false;
        this->reopenAttempt = 0;
        return;
    }

    // a closed XPUB waits for its next attempt, the system may still hold the port of the old one
    this->publicSocket.close();
    if (!this->reopenRetryPolicy->getExhausted(this->reopenAttempt)) {
        this->reopenTime = currentTime + this->reopenRetryPolicy->getDelay(this->reopenAttempt);
        ++this->reopenAttempt;
        return;
    }

    // warn the user with the report of the attempts
    RetryReport::RetryReport retryReport;
    retryReport.attemptCount = this->reopenAttempt + 1;
    retryReport.firstAttemptTime = this->reopenStartTime;
    retryReport.lastAttemptTime = currentTime;
    retryReport.waitedTime = currentTime - this->reopenStartTime;
    retryReport.lastRequestStatusType = Definitions::RequestStatusType::EXHAUSTED;
    retryReport.endpoints.assign(retryReport.attemptCount, publicEndpoint);
    const std::string warningMessage = "IngestProxy " + this->getName()
                                       + " can not bind its public XPUB again and stops: "
                                       + RetryReport::getRetryReportText(retryReport);
    Utils::logWarning(warningMessage);

    // stop the proxy, its owner sees it end
    this->reopenPending = false;
    if (this->reactor != nullptr) {
        this->reactor->stop();
    }
}

void IngestProxy::publishStatistics()
{
    // nothing changed since the last publication
    if (!this->threadStatisticsChanged && this->changedPrefixCounters.empty()) {
        return;
    }

    // copy the counters and the changed prefix counters under one lock
    {
        const std::lock_guard<std::mutex> locker(this->statisticsMutex);
        this->ingestStatistics = this->threadStatistics;
        std::for_each(this->changedPrefixCounters.cbegin(),
                      this->changedPrefixCounters.cend(),
                      [this](const std::map<std::string, PrefixCounter, std::less<>>::const_iterator
                                 &prefixCounter) {
                          // copy the counter of the prefix
                          this->prefixCounters[prefixCounter->first] = prefixCounter->second;
                      });
    }

    // the next publication starts empty
    this->changedPrefixCounters.clear();
    this->threadStatisticsChanged = false;
}

} // namespace netcom::IngestProxy
