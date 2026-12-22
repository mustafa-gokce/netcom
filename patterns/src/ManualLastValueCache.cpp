#include "../include/ManualLastValueCache.h"

#include <algorithm>
#include <utility>

#include <zmq.h>

#include "../../core/include/Endpoint.h"
#include "../../core/include/Utils.h"

namespace netcom::ManualLastValueCache {

ManualLastValueCache::ManualLastValueCache(Context::Context &context,
                                           const Clock::Clock &clock,
                                           const std::string_view name,
                                           const std::string &upstreamEndpoint,
                                           const std::string &downstreamEndpoint,
                                           const size_t maximumTopicCount,
                                           const std::chrono::milliseconds maximumTopicAge)
    : GenericWorker::GenericWorker(context, clock, name)
    , upstreamEndpoint(upstreamEndpoint)
    , downstreamEndpoint(downstreamEndpoint)
    , maximumTopicCount(std::max(maximumTopicCount, static_cast<size_t>(1)))
    , maximumTopicAge(std::max(maximumTopicAge, std::chrono::milliseconds::zero()))
    , upstreamSocket(context, Definitions::SocketType::XSUB, std::string(name) + ".upstream")
    , downstreamSocket(context, Definitions::SocketType::XPUB, std::string(name) + ".downstream")
    , lastPublications()
    , updateOrder()
    , upstreamIndex(0)
    , downstreamIndex(0)
    , lastValueMode(false)
    , endpointMutex()
    , boundDownstreamEndpoint()
    , topicCount(0)
    , subscribedTopicCount(0)
    , replayCount(0)
    , exclusiveReplayCount(0)
    , evictedCount(0)
    , expiredCount(0)
{}

ManualLastValueCache::~ManualLastValueCache()
{
    // NOTE: the thread uses the members of this class, so it must end before they are destroyed
    this->stop();
}

std::string ManualLastValueCache::getDownstreamEndpoint() const
{
    // expose the endpoint under the lock
    const std::lock_guard<std::mutex> locker(this->endpointMutex);
    return this->boundDownstreamEndpoint;
}

size_t ManualLastValueCache::getTopicCount() const
{
    // expose the count under the lock
    const std::lock_guard<std::mutex> locker(this->endpointMutex);
    return this->topicCount;
}

size_t ManualLastValueCache::getSubscribedTopicCount() const
{
    // expose the count
    return this->subscribedTopicCount;
}

uint64_t ManualLastValueCache::getReplayCount() const
{
    // expose the count
    return this->replayCount;
}

uint64_t ManualLastValueCache::getExclusiveReplayCount() const
{
    // expose the count
    return this->exclusiveReplayCount;
}

uint64_t ManualLastValueCache::getEvictedCount() const
{
    // expose the count
    return this->evictedCount;
}

uint64_t ManualLastValueCache::getExpiredCount() const
{
    // expose the count
    return this->expiredCount;
}

size_t ManualLastValueCache::getMaximumTopicCount() const
{
    // expose the maximum topic count
    return this->maximumTopicCount;
}

std::chrono::milliseconds ManualLastValueCache::getMaximumTopicAge() const
{
    // expose the maximum topic age
    return this->maximumTopicAge;
}

bool ManualLastValueCache::openSockets(Reactor::Reactor &reactor)
{
    // upstream must open and connect
    if (this->upstreamSocket.open() != Definitions::SocketStatusType::OPENED
        || this->upstreamSocket.connect(this->upstreamEndpoint)
               != Definitions::SocketStatusType::CONNECTED) {
        return false;
    }

    // upstream must subscribe to every topic
    static constexpr uint8_t subscribeFlag = 1;
    std::vector<zmq::message_t> subscriptionFrames;
    subscriptionFrames.emplace_back(&subscribeFlag, sizeof(subscribeFlag));
    if (this->upstreamSocket.send(subscriptionFrames, true) != Definitions::SocketStatusType::SENT) {
        return false;
    }

    // downstream must open in the last value mode and bind
    SocketOptions::SocketOptions downstreamOptions;
    downstreamOptions.xpubManualLastValue = true;
    if (this->downstreamSocket.open(downstreamOptions) != Definitions::SocketStatusType::OPENED
        || this->downstreamSocket.bind(this->downstreamEndpoint)
               != Definitions::SocketStatusType::BOUND) {
        return false;
    }
    this->lastValueMode = true;

    // keep the endpoint with the port of the system
    {
        const std::lock_guard<std::mutex> locker(this->endpointMutex);
        this->boundDownstreamEndpoint = this->downstreamSocket.getLastEndpoint();
    }

    // count the replays, the replaced and the forgotten topics of this run
    this->subscribedTopicCount = 0;
    this->replayCount = 0;
    this->exclusiveReplayCount = 0;
    this->evictedCount = 0;
    this->expiredCount = 0;

    // watch both sockets
    this->upstreamIndex = reactor.addSocket(this->upstreamSocket);
    this->downstreamIndex = reactor.addSocket(this->downstreamSocket);

    // sockets opened successfully
    return true;
}

void ManualLastValueCache::closeSockets()
{
    /*
     * Unbind an in-process downstream endpoint before the close.
     * NOTE: libzmq frees an in-process endpoint only a moment after the close of its socket.
     */
    if (this->downstreamSocket.getOpened() && !this->getContext().getShutDown()
        && Endpoint::isInprocEndpoint(this->downstreamSocket.getLastEndpoint())) {
        [[maybe_unused]] const Definitions::SocketStatusType unbindStatusType
            = this->downstreamSocket.unbind(this->downstreamSocket.getLastEndpoint());
    }

    // close the sockets in the thread that owns them
    this->upstreamSocket.close();
    this->downstreamSocket.close();
    this->lastValueMode = false;

    // forget the cached topics
    this->lastPublications.clear();
    this->updateOrder.clear();

    // forget the endpoint and the count under the lock
    const std::lock_guard<std::mutex> locker(this->endpointMutex);
    this->boundDownstreamEndpoint.clear();
    this->topicCount = 0;
}

void ManualLastValueCache::onReceivedMessage(const size_t socketIndex,
                                             std::vector<zmq::message_t> &frames)
{
    // cache and forward a publication of the upstream
    if (socketIndex == this->upstreamIndex) {
        // keep the newest envelope of the topic of a two-frame publication
        if (frames.size() == 2) {
            this->cachePublication(frames.at(0).to_string(),
                                   frames.at(1).data<uint8_t>(),
                                   frames.at(1).size(),
                                   this->getClock().getTime());
        }

        // forward the publication to the matching subscribers
        [[maybe_unused]] const Definitions::SocketStatusType sendStatusType
            = this->downstreamSocket.send(frames, true);
        return;
    }

    // message must come from the downstream
    if (socketIndex != this->downstreamIndex) {
        return;
    }

    // message must be one frame of a subscribe or an unsubscribe flag and a prefix
    static constexpr uint8_t subscribeFlag = 1;
    static constexpr uint8_t unsubscribeFlag = 0;
    const bool subscription = frames.size() == 1 && !frames.at(0).empty()
                              && *frames.at(0).data<uint8_t>() == subscribeFlag;
    const bool cancel = frames.size() == 1 && !frames.at(0).empty()
                        && *frames.at(0).data<uint8_t>() == unsubscribeFlag;
    const std::string prefix = subscription || cancel ? std::string(frames.at(0).data<char>() + 1,
                                                                    frames.at(0).size() - 1)
                                                      : std::string();

    // apply a subscription to the pipe of the subscriber, the read set that pipe as the last one
    const bool subscribed = subscription
                            && this->downstreamSocket.subscribe(prefix)
                                   == Definitions::SocketStatusType::OPENED;
    const bool hasReplay
        = subscribed
          && std::any_of(this->lastPublications.cbegin(),
                         this->lastPublications.cend(),
                         [&prefix](
                             const std::pair<const std::string, LastValueCache::CachedPublication>
                                 &lastPublication) {
                             return lastPublication.first.compare(0, prefix.size(), prefix) == 0;
                         });

    /*
     * Turn the last value mode on for a first replay and off after a read without one.
     * NOTE: in the last value mode the next message reaches the last subscriber only, a live publication included.
     */
    if (!this->setLastValueMode(hasReplay)) {
        return;
    }

    // replay the newest envelope of every matching topic, the first one only to the new subscriber
    if (hasReplay) {
        const uint64_t sentCount = this->replayTopics(prefix);
        this->replayCount += sentCount;
        if (sentCount > 0) {
            ++this->exclusiveReplayCount;
        }
    }

    // apply a cancel to the pipe of the subscriber
    if (cancel) {
        [[maybe_unused]] const Definitions::SocketStatusType unsubscribeStatusType
            = this->downstreamSocket.unsubscribe(prefix);
    }

    /*
     * Forward a subscription or a cancel upstream after the replay.
     * NOTE: a cancel of everything from a peer that never subscribed would end the live feed, so it stays here.
     */
    if (subscribed || (cancel && !prefix.empty())) {
        [[maybe_unused]] const Definitions::SocketStatusType forwardStatusType
            = this->upstreamSocket.send(frames, true);
    }
}

void ManualLastValueCache::maintain(const std::chrono::milliseconds currentTime)
{
    /*
     * Read the count of the prefixes after ZMQ_EVENTS has processed the pipes.
     * NOTE: a manual XPUB counts a subscription once its owner has read it and applied it with ZMQ_SUBSCRIBE.
     */
    int events = 0;
    size_t eventsSize = sizeof(events);
    int subscribedTopics = 0;
    size_t subscribedTopicsSize = sizeof(subscribedTopics);
    if (zmq_getsockopt(this->downstreamSocket.getHandle(), ZMQ_EVENTS, &events, &eventsSize) == 0
        && zmq_getsockopt(this->downstreamSocket.getHandle(),
                          ZMQ_TOPICS_COUNT,
                          &subscribedTopics,
                          &subscribedTopicsSize)
               == 0) {
        this->subscribedTopicCount = static_cast<size_t>(std::max(subscribedTopics, 0));
    }

    // topics must have a maximum age
    if (this->maximumTopicAge == std::chrono::milliseconds::zero()) {
        return;
    }

    // forget the topics that were updated longest ago until the oldest one is young enough
    const size_t knownTopicCount = this->lastPublications.size();
    while (!this->updateOrder.empty()
           && currentTime - this->updateOrder.cbegin()->first >= this->maximumTopicAge) {
        const std::string topic = this->updateOrder.cbegin()->second;
        this->removeTopic(topic);
        ++this->expiredCount;
    }

    // count the forgotten topics under the lock
    if (this->lastPublications.size() != knownTopicCount) {
        this->setTopicCount(this->lastPublications.size());
    }
}

bool ManualLastValueCache::setLastValueMode(const bool lastValueMode)
{
    // mode must change
    if (lastValueMode == this->lastValueMode) {
        return true;
    }

    // the last value mode on, or off with the manual subscriptions kept
    const int lastValueValue = lastValueMode ? 1 : 0;
    const int manualValue = 1;
    if (zmq_setsockopt(this->downstreamSocket.getHandle(),
                       ZMQ_XPUB_MANUAL_LAST_VALUE,
                       &lastValueValue,
                       sizeof(lastValueValue))
            != 0
        || (!lastValueMode
            && zmq_setsockopt(this->downstreamSocket.getHandle(),
                              ZMQ_XPUB_MANUAL,
                              &manualValue,
                              sizeof(manualValue))
                   != 0)) {
        // warn the user
        Utils::logWarning("ManualLastValueCache " + this->getName()
                          + " can not change the last value mode of its XPUB");

        // do not proceed further
        return false;
    }

    // keep the mode
    this->lastValueMode = lastValueMode;
    return true;
}

uint64_t ManualLastValueCache::replayTopics(const std::string &prefix)
{
    // send the cached publication of every matching topic
    uint64_t sentCount = 0;
    std::for_each(this->lastPublications.cbegin(),
                  this->lastPublications.cend(),
                  [this, &prefix, &sentCount](
                      const std::pair<const std::string, LastValueCache::CachedPublication>
                          &lastPublication) {
                      // topic must start with the prefix
                      if (lastPublication.first.compare(0, prefix.size(), prefix) != 0) {
                          return;
                      }

                      // the first send reaches the last subscriber only, the others every subscriber
                      std::vector<zmq::message_t> replayFrames;
                      replayFrames.emplace_back(lastPublication.first.data(),
                                                lastPublication.first.size());
                      replayFrames.emplace_back(lastPublication.second.envelopeBytes.data(),
                                                lastPublication.second.envelopeBytes.size());
                      if (this->downstreamSocket.send(replayFrames, true)
                          == Definitions::SocketStatusType::SENT) {
                          ++sentCount;
                      }
                  });
    return sentCount;
}

void ManualLastValueCache::cachePublication(const std::string &topic,
                                            const uint8_t *envelopeData,
                                            const size_t envelopeSize,
                                            const std::chrono::milliseconds currentTime)
{
    // make room for a new topic by forgetting the topic updated longest ago
    const size_t knownTopicCount = this->lastPublications.size();
    const bool topicKnown = this->lastPublications.find(topic) != this->lastPublications.end();
    if (!topicKnown && this->lastPublications.size() >= this->maximumTopicCount
        && !this->updateOrder.empty()) {
        const std::string evictedTopic = this->updateOrder.cbegin()->second;
        this->removeTopic(evictedTopic);
        ++this->evictedCount;
    }

    // move the topic to the end of the update order
    LastValueCache::CachedPublication &cachedPublication = this->lastPublications[topic];
    if (topicKnown) {
        this->updateOrder.erase(std::make_pair(cachedPublication.updateTime, topic));
    }
    cachedPublication.envelopeBytes.assign(envelopeData, envelopeData + envelopeSize);
    cachedPublication.updateTime = currentTime;
    this->updateOrder.insert(std::make_pair(currentTime, topic));

    // count a new topic under the lock
    if (this->lastPublications.size() != knownTopicCount) {
        this->setTopicCount(this->lastPublications.size());
    }
}

void ManualLastValueCache::removeTopic(const std::string &topic)
{
    // topic must be cached
    const std::map<std::string, LastValueCache::CachedPublication>::iterator lastPublication
        = this->lastPublications.find(topic);
    if (lastPublication == this->lastPublications.end()) {
        return;
    }

    // forget the topic and its place in the update order
    this->updateOrder.erase(std::make_pair(lastPublication->second.updateTime, topic));
    this->lastPublications.erase(lastPublication);
}

void ManualLastValueCache::setTopicCount(const size_t topicCount)
{
    // set the count under the lock
    const std::lock_guard<std::mutex> locker(this->endpointMutex);
    this->topicCount = topicCount;
}

} // namespace netcom::ManualLastValueCache
