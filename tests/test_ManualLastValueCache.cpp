#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Definitions.h"
#include "../patterns/include/ManualLastValueCache.h"
#include "../patterns/include/Publisher.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestManualLastValueCache
{
public:
    /*
     * Manual last value cache test fixture: a publisher upstream, the cache and raw subscribers downstream.
     */
    TestManualLastValueCache()
        : mockClock(5000ms, 1700000000000ms)
        , context(nullptr)
        , upstreamEndpoint(TestSupport::getUniqueInprocEndpoint("manual-lvc-upstream"))
        , downstreamEndpoint(TestSupport::getUniqueInprocEndpoint("manual-lvc-downstream"))
        , syncCounter(0)
        , publisher(nullptr)
        , cache(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize publisher
        this->publisher.reset(new Publisher::Publisher(*this->context,
                                                       this->mockClock,
                                                       std::string("publisher"),
                                                       Definitions::SocketType::XPUB,
                                                       false));

        // initialize cache
        this->useBoundedCache(MaximumTopicCount, 0ms);
    }
    ~TestManualLastValueCache()
    {
        // close cache before the publisher and the context
        this->cache.reset(nullptr);

        // close publisher
        this->publisher.reset(nullptr);

        // close context
        this->context.reset(nullptr);
    }

    /*
     * Replace the cache of the fixture by a cache with a topic limit and an age limit.
     */
    void useBoundedCache(const size_t maximumTopicCount,
                         const std::chrono::milliseconds maximumTopicAge)
    {
        // the old cache never started, so the endpoints are free
        this->cache.reset(
            new ManualLastValueCache::ManualLastValueCache(*this->context,
                                                           this->mockClock,
                                                           std::string("manual-cache"),
                                                           this->upstreamEndpoint,
                                                           this->downstreamEndpoint,
                                                           maximumTopicCount,
                                                           maximumTopicAge));
    }

    /*
     * Bind the publisher with verbose subscriptions and cancels and start the cache.
     */
    void startAll()
    {
        // publisher reports every subscription and every cancel
        SocketOptions::SocketOptions socketOptions;
        socketOptions.xpubVerbose = true;
        REQUIRE(this->publisher->open(this->upstreamEndpoint, socketOptions)
                == Definitions::SocketStatusType::BOUND);
        static constexpr int verboser = 1;
        REQUIRE(zmq_setsockopt(this->publisher->getSocket().getHandle(),
                               ZMQ_XPUB_VERBOSER,
                               &verboser,
                               sizeof(verboser))
                == 0);
        REQUIRE(this->cache->start());

        // the cache subscribes to every topic before the first publication
        REQUIRE(this->readUpstream() == std::vector<std::string>({std::string(1, '\x01')}));
    }

    /*
     * Read the subscriptions and the cancels that reach the publisher within the silence timeout.
     */
    [[nodiscard]] std::vector<std::string> readUpstream()
    {
        // every message is one frame of a flag and a prefix
        std::vector<std::string> messages;
        std::vector<zmq::message_t> frames;
        const std::chrono::steady_clock::time_point endTime = std::chrono::steady_clock::now()
                                                              + SilenceTimeout;
        while (std::chrono::steady_clock::now() < endTime) {
            if (this->publisher->getSocket().receive(frames, true)
                != Definitions::SocketStatusType::RECEIVED) {
                std::this_thread::sleep_for(PollPeriod);
                continue;
            }
            messages.push_back(frames.at(0).to_string());
        }
        return messages;
    }

    /*
     * Publish a topic and fail the test when the publisher refuses.
     */
    void publish(const std::string &topic)
    {
        // send one publication
        REQUIRE(this->publisher->publish(topic, 5, std::vector<uint8_t>({1, 2, 3}))
                == Definitions::SocketStatusType::SENT);
    }

    /*
     * Publish a topic of its own and wait until the cache holds the wanted number of topics.
     */
    void syncCache(const size_t expectedTopicCount)
    {
        // the cache handles the publications in their order
        this->publish("~sync." + std::to_string(++this->syncCounter));
        REQUIRE(TestSupport::waitFor([this, expectedTopicCount]() {
            return this->cache->getTopicCount() == expectedTopicCount;
        }));
    }

    /*
     * Open a raw subscriber of the cache with one prefix.
     */
    [[nodiscard]] zmq::socket_t openSubscriber(const std::string &prefix)
    {
        // a SUB of cppzmq counts every message, a duplicate too
        zmq::socket_t subscriber(this->context->getContext(), zmq::socket_type::sub);
        subscriber.set(zmq::sockopt::linger, 0);
        subscriber.set(zmq::sockopt::rcvtimeo, static_cast<int>(SilenceTimeout.count()));
        subscriber.connect(this->downstreamEndpoint);
        subscriber.set(zmq::sockopt::subscribe, prefix);
        return subscriber;
    }

    /*
     * Read the topics of the messages that reach a subscriber within the silence timeout.
     */
    [[nodiscard]] static std::vector<std::string> readTopics(zmq::socket_t &subscriber)
    {
        // the topic is the first frame, the envelope the second
        std::vector<std::string> topics;
        zmq::message_t topic;
        zmq::message_t envelope;
        while (subscriber.recv(topic).has_value()) {
            REQUIRE(topic.more());
            REQUIRE(subscriber.recv(envelope).has_value());
            topics.push_back(topic.to_string());
        }
        return topics;
    }

    // delete copy and move operators
    TestManualLastValueCache(const TestManualLastValueCache &other) = delete;
    TestManualLastValueCache &operator=(const TestManualLastValueCache &other) = delete;
    TestManualLastValueCache(TestManualLastValueCache &&other) noexcept = delete;
    TestManualLastValueCache &operator=(TestManualLastValueCache &&other) noexcept = delete;

protected:
    static constexpr size_t MaximumTopicCount = 1000; // topic limit of the unbounded tests
    static constexpr std::chrono::milliseconds SilenceTimeout = 300ms;
    static constexpr std::chrono::milliseconds PollPeriod = 5ms;

    MockClock::MockClock mockClock;                  // clock of the publisher and the cache
    std::unique_ptr<Context::Context> context;       // context of the sockets
    std::string upstreamEndpoint;                    // endpoint of the publisher
    std::string downstreamEndpoint;                  // endpoint of the cache
    size_t syncCounter;                              // synchronization topics published so far
    std::unique_ptr<Publisher::Publisher> publisher; // publisher that the cache listens to
    std::unique_ptr<ManualLastValueCache::ManualLastValueCache> cache; // cache under test
};

TEST_CASE_METHOD(TestManualLastValueCache,
                 "Cache that was not started holds nothing",
                 "[ManualLastValueCache][testNotStarted]")
{
    REQUIRE_FALSE(cache->getRunning());
    REQUIRE(cache->getDownstreamEndpoint().empty());
    REQUIRE(cache->getTopicCount() == static_cast<size_t>(0));
    REQUIRE(cache->getSubscribedTopicCount() == static_cast<size_t>(0));
    REQUIRE(cache->getReplayCount() == static_cast<uint64_t>(0));
    REQUIRE(cache->getExclusiveReplayCount() == static_cast<uint64_t>(0));
    REQUIRE(cache->getMaximumTopicCount() == MaximumTopicCount);
    REQUIRE(cache->getMaximumTopicAge() == 0ms);

    // a maximum topic count of zero becomes one
    useBoundedCache(0, 0ms);
    REQUIRE(cache->getMaximumTopicCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestManualLastValueCache,
                 "First replay of a topic reaches the new subscriber only",
                 "[ManualLastValueCache][testExclusiveReplay]")
{
    // the cache holds the newest value of a
    startAll();
    publish("a");
    syncCache(2);

    // the first subscriber gets the replay, the subscription goes upstream after it
    zmq::socket_t first = openSubscriber("a");
    REQUIRE(readTopics(first) == std::vector<std::string>({"a"}));
    REQUIRE(readUpstream() == std::vector<std::string>({std::string({'\x01', 'a'})}));

    // the second subscriber gets its replay alone, the first one sees no duplicate
    zmq::socket_t second = openSubscriber("a");
    REQUIRE(readTopics(second) == std::vector<std::string>({"a"}));
    REQUIRE(readTopics(first).empty());
    REQUIRE(cache->getReplayCount() == static_cast<uint64_t>(2));
    REQUIRE(cache->getExclusiveReplayCount() == static_cast<uint64_t>(2));

    // a live publication reaches both
    publish("a");
    REQUIRE(readTopics(first) == std::vector<std::string>({"a"}));
    REQUIRE(readTopics(second) == std::vector<std::string>({"a"}));
}

TEST_CASE_METHOD(TestManualLastValueCache,
                 "Later replays of a wide prefix reach every subscriber of their topic",
                 "[ManualLastValueCache][testWidePrefix]")
{
    // two topics under one prefix
    startAll();
    publish("site1.a");
    publish("site1.b");
    syncCache(3);

    // the first subscriber of the prefix gets both replays
    zmq::socket_t first = openSubscriber("site1.");
    REQUIRE(readTopics(first) == std::vector<std::string>({"site1.a", "site1.b"}));

    // the second one gets both too, the first one the second replay again
    zmq::socket_t second = openSubscriber("site1.");
    REQUIRE(readTopics(second) == std::vector<std::string>({"site1.a", "site1.b"}));
    REQUIRE(readTopics(first) == std::vector<std::string>({"site1.b"}));
    REQUIRE(cache->getReplayCount() == static_cast<uint64_t>(4));
    REQUIRE(cache->getExclusiveReplayCount() == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(
    TestManualLastValueCache,
    "Live publications reach every subscriber after a subscription without a replay and a cancel",
    "[ManualLastValueCache][testNoLossAfterRead]")
{
    // one subscriber of a with its replay
    startAll();
    publish("a");
    syncCache(2);
    zmq::socket_t first = openSubscriber("a");
    REQUIRE(readTopics(first) == std::vector<std::string>({"a"}));

    // a subscriber of x has no replay, the cache leaves the last value mode before the next publication
    zmq::socket_t other = openSubscriber("x");
    REQUIRE(readUpstream()
            == std::vector<std::string>({std::string({'\x01', 'a'}), std::string({'\x01', 'x'})}));
    publish("a");
    publish("a");
    REQUIRE(readTopics(first) == std::vector<std::string>({"a", "a"}));

    // a cancel is read the same way and loses nothing
    other.set(zmq::sockopt::unsubscribe, "x");
    REQUIRE(readUpstream() == std::vector<std::string>({std::string({'\x00', 'x'})}));
    publish("a");
    REQUIRE(readTopics(first) == std::vector<std::string>({"a"}));
    REQUIRE(readTopics(other).empty());
}

TEST_CASE_METHOD(
    TestManualLastValueCache,
    "Subscribed topic count counts the prefixes and the last cancel of a prefix goes upstream",
    "[ManualLastValueCache][testSubscribedTopics]")
{
    // three subscribers of a, b and a
    startAll();
    zmq::socket_t first = openSubscriber("a");
    zmq::socket_t second = openSubscriber("b");
    zmq::socket_t third = openSubscriber("a");
    REQUIRE(TestSupport::waitFor(
        [this]() { return cache->getSubscribedTopicCount() == static_cast<size_t>(2); }));
    REQUIRE(readUpstream().size() == static_cast<size_t>(3));

    // of the two cancels of a only the last one reaches the publisher
    first.set(zmq::sockopt::unsubscribe, "a");
    third.set(zmq::sockopt::unsubscribe, "a");
    REQUIRE(readUpstream() == std::vector<std::string>({std::string({'\x00', 'a'})}));
    REQUIRE(TestSupport::waitFor(
        [this]() { return cache->getSubscribedTopicCount() == static_cast<size_t>(1); }));
}

TEST_CASE_METHOD(TestManualLastValueCache,
                 "Cancel of everything, held or not, does not end the live feed",
                 "[ManualLastValueCache][testCancelOfEverything]")
{
    // the subscription of everything goes upstream, its cancel stays in the cache
    startAll();
    zmq::socket_t subscriber = openSubscriber("");
    REQUIRE(readUpstream() == std::vector<std::string>({std::string(1, '\x01')}));
    subscriber.set(zmq::sockopt::unsubscribe, "");
    REQUIRE(readUpstream().empty());
    syncCache(1);

    // the cancel of a peer that never subscribed stays there too
    zmq::socket_t foreignPeer(context->getContext(), zmq::socket_type::xsub);
    foreignPeer.set(zmq::sockopt::linger, 0);
    static constexpr int verboseUnsubscribe = 1;
    REQUIRE(zmq_setsockopt(foreignPeer.handle(),
                           ZMQ_XSUB_VERBOSE_UNSUBSCRIBE,
                           &verboseUnsubscribe,
                           sizeof(verboseUnsubscribe))
            == 0);
    foreignPeer.connect(downstreamEndpoint);
    REQUIRE(
        foreignPeer.send(zmq::message_t(std::string(1, '\x00')), zmq::send_flags::none).has_value());
    REQUIRE(readUpstream().empty());
    syncCache(2);
}

TEST_CASE_METHOD(TestManualLastValueCache,
                 "Cache replaces the oldest topic at its limit and forgets a topic after its age",
                 "[ManualLastValueCache][testBounds]")
{
    // room for two topics, a topic lives for a second without a new value
    useBoundedCache(2, 1000ms);
    startAll();
    publish("a");
    publish("b");
    publish("c");
    REQUIRE(TestSupport::waitFor([this]() { return cache->getEvictedCount() == 1; }));

    // the oldest topic went to make room for c
    zmq::socket_t subscriber = openSubscriber("");
    REQUIRE(readTopics(subscriber) == std::vector<std::string>({"b", "c"}));

    // after the age every topic is forgotten
    mockClock.advanceTime(1000ms);
    REQUIRE(TestSupport::waitFor([this]() { return cache->getTopicCount() == 0; }));
    REQUIRE(cache->getExpiredCount() == static_cast<uint64_t>(2));

    // stop forgets the endpoint
    cache->stop();
    REQUIRE(cache->getDownstreamEndpoint().empty());
}
