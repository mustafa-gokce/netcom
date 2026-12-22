#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.hpp>

#include "../core/include/Definitions.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/LastValueCache.h"
#include "../patterns/include/Publisher.h"
#include "../patterns/include/Subscriber.h"
#include "../patterns/include/SubscriberHandler.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

class MockSubscriberHandler final : public SubscriberHandler::SubscriberHandler
{
public:
    /*
     * Mock subscriber handler that records every call as a text.
     * A publication is "Publication <topic> <sequence>" and a gap is "Gap <topic> <first>-<last>".
     */
    MockSubscriberHandler()
        : SubscriberHandler::SubscriberHandler()
        , events()
    {}
    ~MockSubscriberHandler() final = default;

    // delete copy constructor and copy assignment operator
    MockSubscriberHandler(const MockSubscriberHandler &) = delete;
    MockSubscriberHandler &operator=(const MockSubscriberHandler &) = delete;

    // delete move constructor and move assignment operator
    MockSubscriberHandler(MockSubscriberHandler &&) = delete;
    MockSubscriberHandler &operator=(MockSubscriberHandler &&) = delete;

public:
    /*
     * Record the publication.
     */
    void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope) final
    {
        // keep track of the publication
        this->events.push_back("Publication " + topic + " "
                               + std::to_string(envelope.getRequestId()));
    }

    /*
     * Record the gap.
     */
    void onReceivedGap(const std::string &topic,
                       const uint64_t firstMissing,
                       const uint64_t lastMissing) final
    {
        // keep track of the gap
        this->events.push_back("Gap " + topic + " " + std::to_string(firstMissing) + "-"
                               + std::to_string(lastMissing));
    }

public:
    /*
     * Get the recorded calls.
     */
    [[nodiscard]] const std::vector<std::string> &getEvents() const
    {
        // expose the events
        return this->events;
    }

private:
    std::vector<std::string> events; // texts of the calls
};

} // namespace

class TestLastValueCache
{
public:
    /*
     * Last value cache test fixture.
     */
    TestLastValueCache()
        : mockClock(5000ms, 1700000000000ms)
        , context(nullptr)
        , upstreamEndpoint(TestSupport::getUniqueInprocEndpoint("lvc-upstream"))
        , downstreamEndpoint(TestSupport::getUniqueInprocEndpoint("lvc-downstream"))
        , cacheCounter(0)
        , syncCounter(0)
        , publisher(nullptr)
        , cache(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize publisher (an XPUB that counts every subscription of the cache)
        this->publisher = this->createPublisher("publisher", Definitions::SocketType::XPUB, false);

        // initialize cache
        this->cache = this->createCache(this->upstreamEndpoint, this->downstreamEndpoint);
    }
    ~TestLastValueCache()
    {
        // close cache before the publisher and the context
        this->cache.reset(nullptr);

        // close publisher
        this->publisher.reset(nullptr);

        // close context
        this->context.reset(nullptr);
    }

    /*
     * Create a publisher of the context and the clock of the test.
     */
    [[nodiscard]] std::unique_ptr<Publisher::Publisher> createPublisher(
        const std::string &name, const Definitions::SocketType socketType, const bool conflated)
    {
        // expose the object under test to its owner
        return std::unique_ptr<Publisher::Publisher>(
            new Publisher::Publisher(*this->context, this->mockClock, name, socketType, conflated));
    }

    /*
     * Create a cache with a name that no other cache of the test uses.
     */
    [[nodiscard]] std::unique_ptr<LastValueCache::LastValueCache> createCache(
        const std::string &upstream, const std::string &downstream)
    {
        // expose a cache with room for every topic of the tests and without an age limit
        return this->createBoundedCache(upstream, downstream, MaximumTopicCount, 0ms);
    }

    /*
     * Create a cache with a topic limit and an age limit and a name that no other cache of the test uses.
     */
    [[nodiscard]] std::unique_ptr<LastValueCache::LastValueCache> createBoundedCache(
        const std::string &upstream,
        const std::string &downstream,
        const size_t maximumTopicCount,
        const std::chrono::milliseconds maximumTopicAge)
    {
        // expose the object under test to its owner
        return std::unique_ptr<LastValueCache::LastValueCache>(
            new LastValueCache::LastValueCache(*this->context,
                                               this->mockClock,
                                               "cache" + std::to_string(++this->cacheCounter),
                                               upstream,
                                               downstream,
                                               maximumTopicCount,
                                               maximumTopicAge));
    }

    /*
     * Replace the cache of the fixture by a cache with a topic limit and an age limit.
     */
    void useBoundedCache(const size_t maximumTopicCount,
                         const std::chrono::milliseconds maximumTopicAge)
    {
        // the old cache never started, so the endpoints are free
        this->cache = this->createBoundedCache(this->upstreamEndpoint,
                                               this->downstreamEndpoint,
                                               maximumTopicCount,
                                               maximumTopicAge);
    }

    /*
     * Publish a topic and wait until the cache handled it, seen in the given counter of the cache.
     */
    void publishAndWait(const std::string &topic, const std::function<bool()> &condition)
    {
        // publish and wait for the condition
        this->publish(topic);
        REQUIRE(TestSupport::waitFor(condition));
    }

    /*
     * Bind the publisher with verbose subscriptions and start the cache.
     * Wait until the subscription of the cache to every topic arrived.
     */
    void startAll()
    {
        // publisher reports every subscription (also a repeated one)
        SocketOptions::SocketOptions socketOptions;
        socketOptions.xpubVerbose = true;
        REQUIRE(this->publisher->open(this->upstreamEndpoint, socketOptions)
                == Definitions::SocketStatusType::BOUND);
        REQUIRE(this->cache->start());
        REQUIRE(this->waitForSubscriptions(1));
    }

    /*
     * Hand the subscription messages of the publisher to it until it counted the wanted number.
     */
    [[nodiscard]] bool waitForSubscriptions(const uint64_t count)
    {
        // hand every waiting subscription message to the publisher
        return TestSupport::waitFor([this, count]() {
            std::vector<zmq::message_t> frames;
            while (this->publisher->getSocket().receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                this->publisher->onReceivedMessage(frames);
            }
            return this->publisher->getSubscriptionCount() == count;
        });
    }

    /*
     * Publish and fail the test when the publisher refuses.
     */
    void publish(const std::string &topic)
    {
        // send one publication
        REQUIRE(this->publisher->publish(topic, 5, std::vector<uint8_t>({1, 2, 3}))
                == Definitions::SocketStatusType::SENT);
    }

    /*
     * Publish a topic of its own and wait until the cache holds the wanted number of topics.
     * The cache handles the publications in their order, so it has handled everything before the new topic.
     * The number counts the topics of the test and the topics of every earlier call of this function.
     */
    void syncCache(const size_t expectedTopicCount)
    {
        // publish the topic of this call and wait for the cache
        this->publish("~sync." + std::to_string(++this->syncCounter));
        REQUIRE(TestSupport::waitFor([this, expectedTopicCount]() {
            return this->cache->getTopicCount() == expectedTopicCount;
        }));
    }

    /*
     * Open a subscriber of the cache with its own handler.
     */
    [[nodiscard]] std::unique_ptr<Subscriber::Subscriber> openSubscriber(
        MockSubscriberHandler &subscriberHandler, const std::string &name)
    {
        // connect to the downstream endpoint of the cache
        std::unique_ptr<Subscriber::Subscriber> subscriber(
            new Subscriber::Subscriber(*this->context, subscriberHandler, name, false));
        REQUIRE(subscriber->open(this->downstreamEndpoint)
                == Definitions::SocketStatusType::CONNECTED);
        return subscriber;
    }

    /*
     * Hand the received messages of a subscriber to it until its handler holds the wanted number of events.
     */
    [[nodiscard]] static bool waitForEvents(Subscriber::Subscriber &subscriber,
                                            const MockSubscriberHandler &subscriberHandler,
                                            const size_t count)
    {
        // hand every waiting message to the subscriber
        return TestSupport::waitFor([&subscriber, &subscriberHandler, count]() {
            std::vector<zmq::message_t> frames;
            while (subscriber.getSocket().receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                    = subscriber.onReceivedMessage(frames);
            }
            return subscriberHandler.getEvents().size() >= count;
        });
    }

    // delete copy and move operators
    TestLastValueCache(const TestLastValueCache &other) = delete;
    TestLastValueCache &operator=(const TestLastValueCache &other) = delete;
    TestLastValueCache(TestLastValueCache &&other) noexcept = delete;
    TestLastValueCache &operator=(TestLastValueCache &&other) noexcept = delete;

protected:
    static constexpr size_t MaximumTopicCount = 1000; // topic limit of the unbounded tests

    MockClock::MockClock mockClock;                  // clock of the publisher and the cache
    std::unique_ptr<Context::Context> context;       // context of the sockets
    std::string upstreamEndpoint;                    // endpoint of the publisher
    std::string downstreamEndpoint;                  // endpoint of the cache
    size_t cacheCounter;                             // caches named so far
    size_t syncCounter;                              // synchronization topics published so far
    std::unique_ptr<Publisher::Publisher> publisher; // publisher that the cache listens to
    std::unique_ptr<LastValueCache::LastValueCache> cache; // cache under test
};

TEST_CASE_METHOD(TestLastValueCache,
                 "Cache that was not started holds nothing",
                 "[LastValueCache][testNotStarted]")
{
    REQUIRE_FALSE(cache->getRunning());
    REQUIRE(cache->getDownstreamEndpoint().empty());
    REQUIRE(cache->getTopicCount() == static_cast<size_t>(0));
    REQUIRE(cache->getReplayCount() == static_cast<uint64_t>(0));

    // stopping a cache that never ran does nothing
    cache->stop();
    REQUIRE_FALSE(cache->getRunning());
}

TEST_CASE_METHOD(
    TestLastValueCache,
    "Start binds the downstream in the thread of the cache and stop frees it with the topics",
    "[LastValueCache][testStartStop]")
{
    // the endpoint is the one that the cache was given
    startAll();
    REQUIRE(cache->getRunning());
    REQUIRE(cache->getDownstreamEndpoint() == downstreamEndpoint);
    publish("a");
    syncCache(2);

    // a second start is refused
    REQUIRE_FALSE(cache->start());

    // stop ends the thread and empties the endpoint and the cache
    cache->stop();
    REQUIRE_FALSE(cache->getRunning());
    REQUIRE(cache->getDownstreamEndpoint().empty());
    REQUIRE(cache->getTopicCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestLastValueCache,
                 "The cache tells the port of the system and starts again",
                 "[LastValueCache][testWildcardEndpoint]")
{
    // bind the downstream to a port of the system
    cache = createCache(upstreamEndpoint, TestSupport::getWildcardEndpoint());
    startAll();
    const std::string firstEndpoint = cache->getDownstreamEndpoint();
    REQUIRE(firstEndpoint.find("tcp://127.0.0.1:") == static_cast<size_t>(0));
    REQUIRE(firstEndpoint.find('*') == std::string::npos);

    // a subscriber reaches it over TCP
    MockSubscriberHandler subscriberHandler;
    Subscriber::Subscriber subscriber(*context, subscriberHandler, "subscriber", false);
    REQUIRE(subscriber.open(firstEndpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("a") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(2));
    publish("a.1");
    REQUIRE(waitForEvents(subscriber, subscriberHandler, 1));
    REQUIRE(subscriberHandler.getEvents() == std::vector<std::string>({"Publication a.1 1"}));

    // the cache starts again on another port
    subscriber.close();
    cache->stop();
    REQUIRE(cache->getDownstreamEndpoint().empty());
    REQUIRE(cache->start());
    REQUIRE(cache->getDownstreamEndpoint().find("tcp://127.0.0.1:") == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestLastValueCache,
                 "Start fails when an endpoint is wrong or taken",
                 "[LastValueCache][testStartFailures]")
{
    // bind a publisher to the upstream endpoint of the caches below
    REQUIRE(publisher->open(upstreamEndpoint) == Definitions::SocketStatusType::BOUND);

    // upstream without a transport
    cache = createCache("bogus://nowhere", downstreamEndpoint);
    REQUIRE_FALSE(cache->start());
    REQUIRE_FALSE(cache->getRunning());

    // downstream without a transport
    cache = createCache(upstreamEndpoint, "bogus://nowhere");
    REQUIRE_FALSE(cache->start());

    // downstream that another socket holds
    std::unique_ptr<Socket::Socket> holder(
        new Socket::Socket(*context, Definitions::SocketType::PULL, "holder"));
    REQUIRE(holder->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(holder->bind(downstreamEndpoint) == Definitions::SocketStatusType::BOUND);
    cache = createCache(upstreamEndpoint, downstreamEndpoint);
    REQUIRE_FALSE(cache->start());
    REQUIRE(cache->getDownstreamEndpoint().empty());

    // after the holder left the same cache starts
    REQUIRE(holder->unbind(downstreamEndpoint) == Definitions::SocketStatusType::OPENED);
    holder->close();
    REQUIRE(cache->start());
    REQUIRE(cache->getDownstreamEndpoint() == downstreamEndpoint);
}

TEST_CASE_METHOD(TestLastValueCache,
                 "A late subscriber gets the newest value of every matching topic at once",
                 "[LastValueCache][testLateJoiner]")
{
    // values before any subscriber exists
    startAll();
    publish("site1.temp");
    publish("site1.hum");
    publish("site2.temp");
    publish("site1.temp");
    syncCache(4);
    REQUIRE(cache->getTopicCount() == static_cast<size_t>(4));

    // the late subscriber gets the newest value of every topic of its prefix (in the order of the names)
    MockSubscriberHandler subscriberHandler;
    std::unique_ptr<Subscriber::Subscriber> subscriber = openSubscriber(subscriberHandler, "late");
    REQUIRE(subscriber->subscribe("site1.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForEvents(*subscriber, subscriberHandler, 2));
    REQUIRE(subscriberHandler.getEvents()
            == std::vector<std::string>({"Publication site1.hum 1", "Publication site1.temp 2"}));
    REQUIRE(cache->getReplayCount() == static_cast<uint64_t>(2));

    // the live stream goes on without a gap or a duplicate
    publish("site1.temp");
    publish("site2.temp");
    publish("site1.hum");
    REQUIRE(waitForEvents(*subscriber, subscriberHandler, 4));
    REQUIRE(subscriberHandler.getEvents()
            == std::vector<std::string>({"Publication site1.hum 1",
                                         "Publication site1.temp 2",
                                         "Publication site1.temp 3",
                                         "Publication site1.hum 2"}));
    REQUIRE(subscriber->getSequenceTracker().getGapCount() == static_cast<uint64_t>(0));
    REQUIRE(subscriber->getSequenceTracker().getDuplicateCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestLastValueCache,
                 "The replay is the envelope of the publisher byte for byte",
                 "[LastValueCache][testReplayBytes]")
{
    // one publication
    startAll();
    publish("site1.temp");
    syncCache(2);

    // raw XSUB subscribes and reads the frames
    Socket::Socket manualSubscriber(*context, Definitions::SocketType::XSUB, "raw");
    REQUIRE(manualSubscriber.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(manualSubscriber.connect(downstreamEndpoint)
            == Definitions::SocketStatusType::CONNECTED);
    const std::string subscription("\x01site1.", 7);
    std::vector<zmq::message_t> frames;
    frames.emplace_back(subscription.data(), subscription.size());
    REQUIRE(manualSubscriber.send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(TestSupport::waitFor([&manualSubscriber, &frames]() {
        return manualSubscriber.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));

    // topic frame and the envelope that the publisher built
    REQUIRE(frames.size() == static_cast<size_t>(2));
    REQUIRE(frames.at(0).to_string() == "site1.temp");
    Envelope::Envelope envelope;
    REQUIRE(Envelope::readEnvelope(frames.at(1).data<uint8_t>(), frames.at(1).size(), envelope)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(1));
    REQUIRE(envelope.getMessageType() == static_cast<uint16_t>(5));
    REQUIRE(envelope.getBody() == std::vector<uint8_t>({1, 2, 3}));
    REQUIRE(envelope.getSentTime() == 1700000000000ms);
}

TEST_CASE_METHOD(TestLastValueCache,
                 "The newest publication of a topic replaces the older one",
                 "[LastValueCache][testNewestWins]")
{
    // five publications of one topic
    startAll();
    static constexpr size_t publicationCount = 5;
    for (size_t publicationIndex = 0; publicationIndex < publicationCount; ++publicationIndex) {
        publish("k");
    }
    syncCache(2);
    REQUIRE(cache->getTopicCount() == static_cast<size_t>(2));

    // the late subscriber starts at the sequence 5 and reports no gap for the numbers before
    MockSubscriberHandler subscriberHandler;
    std::unique_ptr<Subscriber::Subscriber> subscriber = openSubscriber(subscriberHandler, "late");
    REQUIRE(subscriber->subscribe("k") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForEvents(*subscriber, subscriberHandler, 1));
    REQUIRE(subscriberHandler.getEvents() == std::vector<std::string>({"Publication k 5"}));
    publish("k");
    REQUIRE(waitForEvents(*subscriber, subscriberHandler, 2));
    REQUIRE(subscriberHandler.getEvents()
            == std::vector<std::string>({"Publication k 5", "Publication k 6"}));
}

TEST_CASE_METHOD(TestLastValueCache,
                 "Existing subscribers of a topic get the replay again and drop it as a duplicate",
                 "[LastValueCache][testExistingSubscriberDuplicate]")
{
    // the first subscriber got the value 2 of the topic
    startAll();
    MockSubscriberHandler firstHandler;
    std::unique_ptr<Subscriber::Subscriber> first = openSubscriber(firstHandler, "first");
    REQUIRE(first->subscribe("site1.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(2));
    publish("site1.temp");
    publish("site1.temp");
    REQUIRE(waitForEvents(*first, firstHandler, 2));

    // a second subscriber joins (the cache sends the value to every subscriber of the topic)
    MockSubscriberHandler secondHandler;
    std::unique_ptr<Subscriber::Subscriber> second = openSubscriber(secondHandler, "second");
    REQUIRE(second->subscribe("site1.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForEvents(*second, secondHandler, 1));
    REQUIRE(secondHandler.getEvents() == std::vector<std::string>({"Publication site1.temp 2"}));

    // the tracker of the first subscriber drops the value that came again
    REQUIRE(TestSupport::waitFor([&first]() {
        std::vector<zmq::message_t> frames;
        while (first->getSocket().receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                = first->onReceivedMessage(frames);
        }
        return first->getSequenceTracker().getDuplicateCount() == 1;
    }));
    REQUIRE(firstHandler.getEvents()
            == std::vector<std::string>({"Publication site1.temp 1", "Publication site1.temp 2"}));
    REQUIRE(first->getSequenceTracker().getGapCount() == static_cast<uint64_t>(0));
    REQUIRE(second->getSequenceTracker().getDuplicateCount() == static_cast<uint64_t>(0));

    // both get the next live publication once
    publish("site1.temp");
    REQUIRE(waitForEvents(*first, firstHandler, 3));
    REQUIRE(waitForEvents(*second, secondHandler, 2));
    REQUIRE(firstHandler.getEvents().back() == "Publication site1.temp 3");
    REQUIRE(secondHandler.getEvents().back() == "Publication site1.temp 3");
}

TEST_CASE_METHOD(TestLastValueCache,
                 "Prefixes decide which cached topics are replayed",
                 "[LastValueCache][testPrefixes]")
{
    // three topics and the sync topic (two of them share a prefix)
    startAll();
    publish("alpha");
    publish("alpha.one");
    publish("beta");
    syncCache(4);

    // a prefix that matches nothing gets nothing
    MockSubscriberHandler noneHandler;
    std::unique_ptr<Subscriber::Subscriber> none = openSubscriber(noneHandler, "none");
    REQUIRE(none->subscribe("gamma") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(2));

    // the exact name of a topic matches it and the topics that start with it
    MockSubscriberHandler alphaHandler;
    std::unique_ptr<Subscriber::Subscriber> alpha = openSubscriber(alphaHandler, "alpha");
    REQUIRE(alpha->subscribe("alpha") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForEvents(*alpha, alphaHandler, 2));
    REQUIRE(alphaHandler.getEvents()
            == std::vector<std::string>({"Publication alpha 1", "Publication alpha.one 1"}));

    // the empty prefix matches everything (a subscription is no authorisation)
    MockSubscriberHandler allHandler;
    std::unique_ptr<Subscriber::Subscriber> all = openSubscriber(allHandler, "all");
    REQUIRE(all->subscribe("") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForEvents(*all, allHandler, 4));
    REQUIRE(allHandler.getEvents().size() == static_cast<size_t>(4));
    REQUIRE(allHandler.getEvents().at(0) == "Publication alpha 1");
    REQUIRE(allHandler.getEvents().at(1) == "Publication alpha.one 1");
    REQUIRE(allHandler.getEvents().at(2) == "Publication beta 1");

    // the subscriber of the other prefix heard nothing before its live publication
    publish("gamma.live");
    REQUIRE(waitForEvents(*none, noneHandler, 1));
    REQUIRE(noneHandler.getEvents() == std::vector<std::string>({"Publication gamma.live 1"}));
}

TEST_CASE_METHOD(TestLastValueCache,
                 "A subscriber that is there first gets live publications and no replay",
                 "[LastValueCache][testLiveForward]")
{
    // subscriber before any value
    startAll();
    MockSubscriberHandler subscriberHandler;
    std::unique_ptr<Subscriber::Subscriber> subscriber = openSubscriber(subscriberHandler, "early");
    REQUIRE(subscriber->subscribe("t") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(2));
    REQUIRE(cache->getReplayCount() == static_cast<uint64_t>(0));

    // publications are cached and forwarded
    publish("t.a");
    publish("t.b");
    publish("t.a");
    REQUIRE(waitForEvents(*subscriber, subscriberHandler, 3));
    REQUIRE(subscriberHandler.getEvents()
            == std::vector<std::string>(
                {"Publication t.a 1", "Publication t.b 1", "Publication t.a 2"}));
    REQUIRE(cache->getTopicCount() == static_cast<size_t>(2));
    REQUIRE(cache->getReplayCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestLastValueCache,
                 "Unsubscribe is applied and forwarded to the publisher",
                 "[LastValueCache][testUnsubscribe]")
{
    // two prefixes of one subscriber (the publisher counts them and the subscription of the cache)
    startAll();
    MockSubscriberHandler subscriberHandler;
    std::unique_ptr<Subscriber::Subscriber> subscriber = openSubscriber(subscriberHandler,
                                                                        "subscriber");
    REQUIRE(subscriber->subscribe("site1.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(subscriber->subscribe("marker.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(3));
    publish("site1.a");
    REQUIRE(waitForEvents(*subscriber, subscriberHandler, 1));

    // the unsubscription reaches the publisher after the cache applied it
    REQUIRE(subscriber->unsubscribe("site1.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(2));
    publish("site1.b");
    publish("marker.a");
    REQUIRE(waitForEvents(*subscriber, subscriberHandler, 2));
    REQUIRE(subscriberHandler.getEvents()
            == std::vector<std::string>({"Publication site1.a 1", "Publication marker.a 1"}));

    // the cache still holds the topic and replays it to a new subscription
    REQUIRE(subscriber->subscribe("site1.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForEvents(*subscriber, subscriberHandler, 3));
    REQUIRE(subscriberHandler.getEvents().back() == "Publication site1.b 1");
}

TEST_CASE_METHOD(TestLastValueCache,
                 "A subscriber that leaves takes its subscription back from the publisher",
                 "[LastValueCache][testSubscriberLeaves]")
{
    // one subscriber of a cached topic (the publisher counts it and the subscription of the cache)
    startAll();
    publish("site1.temp");
    syncCache(2);
    MockSubscriberHandler leavingHandler;
    std::unique_ptr<Subscriber::Subscriber> leaving = openSubscriber(leavingHandler, "leaving");
    REQUIRE(leaving->subscribe("site1.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForEvents(*leaving, leavingHandler, 1));
    REQUIRE(waitForSubscriptions(2));

    // the close reaches the publisher as an unsubscription of a pipe that is gone
    leaving->close();
    REQUIRE(waitForSubscriptions(1));
    REQUIRE(cache->getRunning());

    // the next subscriber of the topic still gets the replay
    MockSubscriberHandler nextHandler;
    std::unique_ptr<Subscriber::Subscriber> next = openSubscriber(nextHandler, "next");
    REQUIRE(next->subscribe("site1.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForEvents(*next, nextHandler, 1));
    REQUIRE(nextHandler.getEvents() == std::vector<std::string>({"Publication site1.temp 1"}));
    REQUIRE(waitForSubscriptions(2));
}

TEST_CASE_METHOD(TestLastValueCache,
                 "The cache forwards single frame publications and caches none of them",
                 "[LastValueCache][testConflatedForward]")
{
    // conflated publisher sends the topic, a zero byte and the envelope in one frame
    publisher = createPublisher("conflated", Definitions::SocketType::XPUB, true);
    startAll();
    MockSubscriberHandler subscriberHandler;
    Subscriber::Subscriber subscriber(*context, subscriberHandler, "conflated", true);
    REQUIRE(subscriber.open(downstreamEndpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("c") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(2));
    publish("c.one");
    REQUIRE(waitForEvents(subscriber, subscriberHandler, 1));
    REQUIRE(subscriberHandler.getEvents() == std::vector<std::string>({"Publication c.one 1"}));
    REQUIRE(cache->getTopicCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestLastValueCache,
                 "Messages that are no subscriptions are ignored by the downstream",
                 "[LastValueCache][testDownstreamNoise]")
{
    // raw XSUB can send any message to the XPUB of the cache
    startAll();
    publish("a.1");
    syncCache(2);
    Socket::Socket manualSubscriber(*context, Definitions::SocketType::XSUB, "raw");
    REQUIRE(manualSubscriber.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(manualSubscriber.connect(downstreamEndpoint)
            == Definitions::SocketStatusType::CONNECTED);

    // send data with another first byte, a multipart message and then a real subscription
    const std::vector<uint8_t> noise = {7, 'a'};
    std::vector<zmq::message_t> frames;
    frames.emplace_back(noise.data(), noise.size());
    REQUIRE(manualSubscriber.send(frames, true) == Definitions::SocketStatusType::SENT);
    frames.clear();
    frames.emplace_back(noise.data(), noise.size());
    frames.emplace_back(noise.data(), noise.size());
    REQUIRE(manualSubscriber.send(frames, true) == Definitions::SocketStatusType::SENT);
    const std::string subscription = std::string(1, '\x01') + "a";
    frames.clear();
    frames.emplace_back(subscription.data(), subscription.size());
    REQUIRE(manualSubscriber.send(frames, true) == Definitions::SocketStatusType::SENT);

    // the cache ignored the noise and answers the subscription
    REQUIRE(TestSupport::waitFor([&manualSubscriber, &frames]() {
        return manualSubscriber.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.at(0).to_string() == "a.1");
    REQUIRE(cache->getRunning());
}

TEST_CASE_METHOD(
    TestLastValueCache,
    "Cancel of everything from a peer that never subscribed does not end the live feed",
    "[LastValueCache][testCancelOfEverything]")
{
    // in-process endpoints compare no socket types, so a DEALER can send any frame to the XPUB of the cache
    startAll();
    Socket::Socket foreignPeer(*context, Definitions::SocketType::DEALER, "foreign");
    REQUIRE(foreignPeer.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(foreignPeer.connect(downstreamEndpoint) == Definitions::SocketStatusType::CONNECTED);

    // send the cancel and then a subscription that shows that the cache has read both
    const std::string subscription = std::string(1, '\x01') + "a";
    std::vector<zmq::message_t> frames;
    frames.emplace_back(std::string(1, '\x00'));
    REQUIRE(foreignPeer.send(frames, true) == Definitions::SocketStatusType::SENT);
    frames.clear();
    frames.emplace_back(subscription);
    REQUIRE(foreignPeer.send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(waitForSubscriptions(2));

    // the cache still gets a topic that no subscriber asked for
    syncCache(1);
}

TEST_CASE_METHOD(TestLastValueCache,
                 "A hundred topics are replayed to a late subscriber",
                 "[LastValueCache][testManyTopics]")
{
    // a hundred topics
    startAll();
    static constexpr size_t topicCount = 100;
    for (size_t topicIndex = 0; topicIndex < topicCount; ++topicIndex) {
        publish("t." + std::to_string(topicIndex));
    }
    syncCache(topicCount + 1);
    REQUIRE(cache->getTopicCount() == topicCount + 1);

    // all of them come at once
    MockSubscriberHandler subscriberHandler;
    std::unique_ptr<Subscriber::Subscriber> subscriber = openSubscriber(subscriberHandler, "late");
    REQUIRE(subscriber->subscribe("t.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForEvents(*subscriber, subscriberHandler, topicCount));
    REQUIRE(subscriber->getPublicationCount() == static_cast<uint64_t>(topicCount));
    REQUIRE(cache->getReplayCount() == static_cast<uint64_t>(topicCount));
    REQUIRE(subscriber->getSequenceTracker().getGapCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestLastValueCache,
                 "The counters can be read from another thread while the cache runs",
                 "[LastValueCache][testCountersThread]")
{
    // a few publications
    startAll();
    publish("a");
    publish("b");
    syncCache(3);

    // another thread reads the counters and the endpoint (they hold a lock or are atomic)
    size_t topicCount = 0;
    uint64_t replayCount = 1;
    std::string endpoint;
    std::thread otherThread([this, &topicCount, &replayCount, &endpoint]() {
        topicCount = cache->getTopicCount();
        replayCount = cache->getReplayCount();
        endpoint = cache->getDownstreamEndpoint();
    });
    otherThread.join();
    REQUIRE(topicCount == static_cast<size_t>(3));
    REQUIRE(replayCount == static_cast<uint64_t>(0));
    REQUIRE(endpoint == downstreamEndpoint);
}

TEST_CASE_METHOD(TestLastValueCache,
                 "The cache stops from its destructor and its endpoint is free for the next one",
                 "[LastValueCache][testDestructor]")
{
    // the cache goes out of scope while it runs
    startAll();
    publish("a");
    syncCache(2);
    cache.reset(nullptr);

    // a new cache of another name binds the same downstream at once
    cache = createCache(upstreamEndpoint, downstreamEndpoint);
    REQUIRE(cache->start());
    REQUIRE(cache->getDownstreamEndpoint() == downstreamEndpoint);
    REQUIRE(cache->getTopicCount() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestLastValueCache,
                 "The limits of a cache are kept and a zero topic limit becomes one",
                 "[LastValueCache][testLimits]")
{
    // the limits of the constructor
    useBoundedCache(3, 2000ms);
    REQUIRE(cache->getMaximumTopicCount() == static_cast<size_t>(3));
    REQUIRE(cache->getMaximumTopicAge() == 2000ms);
    REQUIRE(cache->getEvictedCount() == static_cast<uint64_t>(0));
    REQUIRE(cache->getExpiredCount() == static_cast<uint64_t>(0));

    // a zero topic limit holds one topic and a negative age is no age limit
    useBoundedCache(0, -5ms);
    REQUIRE(cache->getMaximumTopicCount() == static_cast<size_t>(1));
    REQUIRE(cache->getMaximumTopicAge() == 0ms);
}

TEST_CASE_METHOD(TestLastValueCache,
                 "A new topic at the topic limit replaces the topic updated longest ago",
                 "[LastValueCache][testTopicLimit]")
{
    // three topics fill a cache of three, each one a step later than the one before
    useBoundedCache(3, 0ms);
    startAll();
    publishAndWait("a", [this]() { return cache->getTopicCount() == static_cast<size_t>(1); });
    mockClock.advanceTime(10ms);
    publishAndWait("b", [this]() { return cache->getTopicCount() == static_cast<size_t>(2); });
    mockClock.advanceTime(10ms);
    publishAndWait("c", [this]() { return cache->getTopicCount() == static_cast<size_t>(3); });

    // a newer value of "a" makes "b" the oldest topic, so the new topic "d" replaces it
    mockClock.advanceTime(10ms);
    publish("a");
    mockClock.advanceTime(10ms);
    publishAndWait("d", [this]() { return cache->getEvictedCount() == static_cast<uint64_t>(1); });
    REQUIRE(cache->getTopicCount() == static_cast<size_t>(3));
    REQUIRE(cache->getExpiredCount() == static_cast<uint64_t>(0));

    // a late subscriber gets the three topics that stayed (in the order of the names)
    MockSubscriberHandler subscriberHandler;
    std::unique_ptr<Subscriber::Subscriber> subscriber = openSubscriber(subscriberHandler, "late");
    REQUIRE(subscriber->subscribe("") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForEvents(*subscriber, subscriberHandler, 3));
    REQUIRE(subscriberHandler.getEvents()
            == std::vector<std::string>({"Publication a 2", "Publication c 1", "Publication d 1"}));
    REQUIRE(cache->getReplayCount() == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestLastValueCache,
                 "A topic without a publication for the maximum age is forgotten and not replayed",
                 "[LastValueCache][testTopicAge]")
{
    // two topics at the start time
    useBoundedCache(MaximumTopicCount, 1000ms);
    startAll();
    publish("old");
    publishAndWait("young", [this]() { return cache->getTopicCount() == static_cast<size_t>(2); });

    // "young" gets a new value half way, a third topic shows that the cache handled it, then "old" ages out
    mockClock.advanceTime(600ms);
    publish("young");
    publishAndWait("sync", [this]() { return cache->getTopicCount() == static_cast<size_t>(3); });
    mockClock.advanceTime(400ms);
    REQUIRE(TestSupport::waitFor(
        [this]() { return cache->getExpiredCount() == static_cast<uint64_t>(1); }));
    REQUIRE(cache->getTopicCount() == static_cast<size_t>(2));
    REQUIRE(cache->getEvictedCount() == static_cast<uint64_t>(0));

    // a late subscriber gets the young topic and nothing of the old one
    MockSubscriberHandler subscriberHandler;
    std::unique_ptr<Subscriber::Subscriber> subscriber = openSubscriber(subscriberHandler, "late");
    REQUIRE(subscriber->subscribe("old") == Definitions::SocketStatusType::OPENED);
    REQUIRE(subscriber->subscribe("young") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForEvents(*subscriber, subscriberHandler, 1));
    REQUIRE(subscriberHandler.getEvents() == std::vector<std::string>({"Publication young 2"}));

    // the other topics expire too once their own age passes, and a new value caches a topic again
    mockClock.advanceTime(600ms);
    REQUIRE(TestSupport::waitFor(
        [this]() { return cache->getExpiredCount() == static_cast<uint64_t>(3); }));
    REQUIRE(cache->getTopicCount() == static_cast<size_t>(0));
    publishAndWait("old", [this]() { return cache->getTopicCount() == static_cast<size_t>(1); });
}

TEST_CASE_METHOD(TestLastValueCache,
                 "A cache without an age limit keeps a topic however old it is",
                 "[LastValueCache][testNoAgeLimit]")
{
    // one topic and a long time
    useBoundedCache(MaximumTopicCount, 0ms);
    startAll();
    publishAndWait("a", [this]() { return cache->getTopicCount() == static_cast<size_t>(1); });
    mockClock.advanceTime(24 * 3600 * 1000ms);

    // the cache still holds the topic after a few maintain calls, seen through a later topic
    publishAndWait("b", [this]() { return cache->getTopicCount() == static_cast<size_t>(2); });
    REQUIRE(cache->getExpiredCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestLastValueCache,
                 "A stopped cache forgets the counters of the limits with its topics",
                 "[LastValueCache][testLimitCountersRestart]")
{
    // one replaced topic
    useBoundedCache(1, 0ms);
    startAll();
    publishAndWait("a", [this]() { return cache->getTopicCount() == static_cast<size_t>(1); });
    mockClock.advanceTime(10ms);
    publishAndWait("b", [this]() { return cache->getEvictedCount() == static_cast<uint64_t>(1); });

    // the next run starts with empty counters
    cache->stop();
    REQUIRE(cache->getTopicCount() == static_cast<size_t>(0));
    REQUIRE(cache->start());
    REQUIRE(cache->getEvictedCount() == static_cast<uint64_t>(0));
    REQUIRE(cache->getExpiredCount() == static_cast<uint64_t>(0));
}
