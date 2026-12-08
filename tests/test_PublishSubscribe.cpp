#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../message/include/Envelope.h"
#include "../patterns/include/Publisher.h"
#include "../patterns/include/Subscriber.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Publication that the mock handler recorded.
 */
struct ReceivedPublication
{
    std::string topic;         // topic of the publication
    uint64_t sequence = 0;     // request id of the envelope, the sequence of the topic
    uint16_t messageType = 0;  // message type of the envelope
    std::vector<uint8_t> body; // body of the envelope
    std::chrono::milliseconds sentTime
        = std::chrono::milliseconds::zero(); // sent time of the envelope
};

/*
 * Gap that the mock handler recorded.
 */
struct ReceivedGap
{
    std::string topic;         // topic of the gap
    uint64_t firstMissing = 0; // first missing sequence
    uint64_t lastMissing = 0;  // last missing sequence
};

class MockSubscriberHandler final : public SubscriberHandler::SubscriberHandler
{
public:
    /*
     * Mock subscriber handler that records the publications and the gaps in the order of their calls.
     */
    MockSubscriberHandler()
        : SubscriberHandler::SubscriberHandler()
        , publications()
        , gaps()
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
        ReceivedPublication publication;
        publication.topic = topic;
        publication.sequence = envelope.getRequestId();
        publication.messageType = envelope.getMessageType();
        publication.body = envelope.getBody();
        publication.sentTime = envelope.getSentTime();
        this->publications.push_back(publication);
        this->events.push_back("Publication " + topic + " " + std::to_string(publication.sequence));
    }

    /*
     * Record the gap.
     */
    void onReceivedGap(const std::string &topic,
                       const uint64_t firstMissing,
                       const uint64_t lastMissing) final
    {
        // keep track of the gap
        ReceivedGap gap;
        gap.topic = topic;
        gap.firstMissing = firstMissing;
        gap.lastMissing = lastMissing;
        this->gaps.push_back(gap);
        this->events.push_back("Gap " + topic + " " + std::to_string(firstMissing) + "-"
                               + std::to_string(lastMissing));
    }

public:
    /*
     * Get the recorded publications.
     */
    [[nodiscard]] const std::vector<ReceivedPublication> &getPublications() const
    {
        // expose the publications
        return this->publications;
    }

    /*
     * Get the recorded gaps.
     */
    [[nodiscard]] const std::vector<ReceivedGap> &getGaps() const
    {
        // expose the gaps
        return this->gaps;
    }

    /*
     * Get the texts of the calls in their order.
     */
    [[nodiscard]] const std::vector<std::string> &getEvents() const
    {
        // expose the events
        return this->events;
    }

private:
    std::vector<ReceivedPublication> publications; // publications in the order of their calls
    std::vector<ReceivedGap> gaps;                 // gaps in the order of their calls
    std::vector<std::string> events;               // texts of every call
};

} // namespace

class TestPublishSubscribe
{
public:
    /*
     * Publish-subscribe test fixture.
     */
    TestPublishSubscribe()
        : mockClock(1000ms, 1700000000000ms)
        , context(nullptr)
        , handler()
    {
        // initialize context
        this->context.reset(new Context::Context());
    }
    ~TestPublishSubscribe()
    {
        // close context
        this->context.reset(nullptr);
    }

    /*
     * Get an in-process endpoint that no other test uses.
     */
    [[nodiscard]] static std::string getEndpoint()
    {
        // expose the endpoint
        return TestSupport::getUniqueInprocEndpoint("publish");
    }

    /*
     * Get the frames of one publication in the wire form, the request id of the envelope is the sequence.
     */
    [[nodiscard]] static std::vector<zmq::message_t> getFrames(const std::string &topic,
                                                               const uint64_t sequence)
    {
        // build the envelope and the two frames
        const Envelope::Envelope envelope(7, sequence, 5ms, std::vector<uint8_t>({1, 2, 3}));
        REQUIRE(envelope.getValid());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(topic.data(), topic.size());
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        return frames;
    }

    /*
     * Send one publication of the topic for every sequence through a socket that is no publisher.
     */
    static void sendSequences(Socket::Socket &socket,
                              const std::string &topic,
                              const std::vector<uint64_t> &sequences)
    {
        // send the frames of every sequence
        std::for_each(sequences.cbegin(),
                      sequences.cend(),
                      [&socket, &topic](const uint64_t sequence) {
                          std::vector<zmq::message_t> frames = getFrames(topic, sequence);
                          REQUIRE(socket.send(frames, true) == Definitions::SocketStatusType::SENT);
                      });
    }

    /*
     * Receive the subscription messages of an XPUB publisher until it counted the wanted number.
     */
    [[nodiscard]] static bool waitForSubscriptions(Publisher::Publisher &publisher,
                                                   const uint64_t count)
    {
        // hand every subscription message to the publisher
        return TestSupport::waitFor([&publisher, count]() {
            std::vector<zmq::message_t> frames;
            while (publisher.getSocket().receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                publisher.onReceivedMessage(frames);
            }
            return publisher.getSubscriptionCount() == count;
        });
    }

    /*
     * Wait until a raw XPUB socket received a subscription message.
     */
    [[nodiscard]] static bool waitForManualSubscription(Socket::Socket &manualPublisher)
    {
        // take one message and check its flag byte
        return TestSupport::waitFor([&manualPublisher]() {
            std::vector<zmq::message_t> frames;
            return manualPublisher.receive(frames, true) == Definitions::SocketStatusType::RECEIVED
                   && frames.size() == 1 && *frames.at(0).data<uint8_t>() == 1;
        });
    }

    /*
     * Hand the received messages of a subscriber to it until the handler holds the wanted number of events.
     */
    [[nodiscard]] bool waitForEvents(Subscriber::Subscriber &subscriber, const size_t count) const
    {
        // hand every waiting message to the subscriber
        return TestSupport::waitFor([this, &subscriber, count]() {
            std::vector<zmq::message_t> frames;
            while (subscriber.getSocket().receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                    = subscriber.onReceivedMessage(frames);
            }
            return this->handler.getEvents().size() >= count;
        });
    }

    /*
     * Hand the waiting messages to the subscriber until its socket has no more.
     * Use it after a later publication arrived, everything before that one waits in the queue already.
     */
    static void drain(Subscriber::Subscriber &subscriber)
    {
        // hand every waiting message to the subscriber
        std::vector<zmq::message_t> frames;
        while (subscriber.getSocket().receive(frames, true)
               == Definitions::SocketStatusType::RECEIVED) {
            [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                = subscriber.onReceivedMessage(frames);
        }
    }

    // delete copy and move operators
    TestPublishSubscribe(const TestPublishSubscribe &other) = delete;
    TestPublishSubscribe &operator=(const TestPublishSubscribe &other) = delete;
    TestPublishSubscribe(TestPublishSubscribe &&other) noexcept = delete;
    TestPublishSubscribe &operator=(TestPublishSubscribe &&other) noexcept = delete;

protected:
    MockClock::MockClock mockClock;            // clock of the publishers
    std::unique_ptr<Context::Context> context; // context of the sockets
    MockSubscriberHandler handler;             // handler of the subscribers
};

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Publisher that is not open refuses to publish",
                 "[PublishSubscribe][testPublisherNotOpen]")
{
    // a new publisher has nothing
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::PUB, false);
    REQUIRE(publisher.getEndpoint().empty());
    REQUIRE(publisher.getSequence("topic") == static_cast<uint64_t>(0));
    REQUIRE(publisher.getSubscriptionCount() == static_cast<uint64_t>(0));
    REQUIRE(publisher.publish("topic", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(publisher.getSequence("topic") == static_cast<uint64_t>(0));

    // closing a publisher that is not open changes nothing
    publisher.close();
    REQUIRE_FALSE(publisher.getSocket().getOpened());
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Publisher opens only a PUB or an XPUB socket",
                 "[PublishSubscribe][testPublisherSocketType]")
{
    // a SUB socket is refused
    Publisher::Publisher wrongPub(*context, mockClock, "pub", Definitions::SocketType::SUB, false);
    REQUIRE(wrongPub.open(getEndpoint()) == Definitions::SocketStatusType::WRONG_STATE);
    REQUIRE_FALSE(wrongPub.getSocket().getOpened());

    // a PUB socket and an XPUB socket are accepted
    Publisher::Publisher plainPub(*context, mockClock, "pub", Definitions::SocketType::PUB, false);
    REQUIRE(plainPub.open(getEndpoint()) == Definitions::SocketStatusType::BOUND);
    Publisher::Publisher xpubPub(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    REQUIRE(xpubPub.open(getEndpoint()) == Definitions::SocketStatusType::BOUND);
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Publisher reports an endpoint that is taken and one that is wrong",
                 "[PublishSubscribe][testPublisherBindFailed]")
{
    // the first publisher binds
    const std::string endpoint = getEndpoint();
    Publisher::Publisher first(*context, mockClock, "pub", Definitions::SocketType::PUB, false);
    REQUIRE(first.open(endpoint) == Definitions::SocketStatusType::BOUND);

    // the second one finds the endpoint taken and stays closed
    Publisher::Publisher second(*context, mockClock, "pub", Definitions::SocketType::PUB, false);
    REQUIRE(second.open(endpoint) == Definitions::SocketStatusType::BIND_FAILED);
    REQUIRE_FALSE(second.getSocket().getOpened());
    REQUIRE(second.publish("topic", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::NOT_OPENED);

    // an endpoint without a known transport is refused too
    REQUIRE(second.open("bogus://nowhere") == Definitions::SocketStatusType::BIND_FAILED);
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Publisher binds the port of the system and tells its endpoint",
                 "[PublishSubscribe][testPublisherEndpoint]")
{
    // the wildcard port is replaced by the real one
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::PUB, false);
    REQUIRE(publisher.open(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    REQUIRE(publisher.getEndpoint().find('*') == std::string::npos);
    REQUIRE(publisher.getEndpoint().find("tcp://127.0.0.1:") == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Every topic counts its own sequence from 1",
                 "[PublishSubscribe][testTopicSequences]")
{
    // publish to three topics in an interleaved order (nobody listens)
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::PUB, false);
    REQUIRE(publisher.open(getEndpoint()) == Definitions::SocketStatusType::BOUND);
    REQUIRE(publisher.publish("a", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.publish("b", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.publish("a", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.publish("a", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.publish("", 1, std::vector<uint8_t>()) == Definitions::SocketStatusType::SENT);

    // every topic has its own count and an unknown topic has none
    REQUIRE(publisher.getSequence("a") == static_cast<uint64_t>(3));
    REQUIRE(publisher.getSequence("b") == static_cast<uint64_t>(1));
    REQUIRE(publisher.getSequence("") == static_cast<uint64_t>(1));
    REQUIRE(publisher.getSequence("c") == static_cast<uint64_t>(0));

    // a prefix of a topic is another topic
    REQUIRE(publisher.getSequence("a.b") == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Subscriber gets the publications of its prefix with the fields of the envelope",
                 "[PublishSubscribe][testPrefixTopics]")
{
    // publisher on an XPUB so the test knows when the subscriptions arrived
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    const std::string endpoint = getEndpoint();
    REQUIRE(publisher.open(endpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    REQUIRE(subscriber.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("sensor.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 1));

    // publish matching and other topics
    const std::vector<uint8_t> body = {0xC0, 0x01, 0x02};
    REQUIRE(publisher.publish("sensor.temperature", 11, body)
            == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.publish("other.temperature", 12, body) == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.publish("sensor.humidity", 13, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.publish("sensor", 14, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.publish("sensor.temperature", 15, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);

    // the subscriber gets the topics that start with its prefix and not the topic "sensor" itself
    REQUIRE(waitForEvents(subscriber, 3));
    const std::vector<ReceivedPublication> &publications = handler.getPublications();
    REQUIRE(publications.size() == static_cast<size_t>(3));
    REQUIRE(publications.at(0).topic == "sensor.temperature");
    REQUIRE(publications.at(0).sequence == static_cast<uint64_t>(1));
    REQUIRE(publications.at(0).messageType == static_cast<uint16_t>(11));
    REQUIRE(publications.at(0).body == body);
    REQUIRE(publications.at(0).sentTime == 1700000000000ms);
    REQUIRE(publications.at(1).topic == "sensor.humidity");
    REQUIRE(publications.at(1).sequence == static_cast<uint64_t>(1));
    REQUIRE(publications.at(1).messageType == static_cast<uint16_t>(13));
    REQUIRE(publications.at(2).topic == "sensor.temperature");
    REQUIRE(publications.at(2).sequence == static_cast<uint64_t>(2));
    REQUIRE(subscriber.getPublicationCount() == static_cast<uint64_t>(3));
    REQUIRE(handler.getGaps().empty());

    // the sequences of the publisher count the topics that nobody listened to
    REQUIRE(publisher.getSequence("other.temperature") == static_cast<uint64_t>(1));
    REQUIRE(subscriber.getSequenceTracker().getExpectedSequence("sensor.temperature")
            == static_cast<uint64_t>(3));
    REQUIRE(subscriber.getSequenceTracker().getExpectedSequence("other.temperature")
            == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "An empty prefix subscribes to every topic and a subscription is no authorisation",
                 "[PublishSubscribe][testEmptyPrefix]")
{
    // subscribe to everything
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    const std::string endpoint = getEndpoint();
    REQUIRE(publisher.open(endpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    REQUIRE(subscriber.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 1));

    // the publisher sends what matches (it never asks who the subscriber is)
    REQUIRE(publisher.publish("secret.salary", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.publish("", 1, std::vector<uint8_t>()) == Definitions::SocketStatusType::SENT);
    REQUIRE(waitForEvents(subscriber, 2));
    REQUIRE(handler.getPublications().at(0).topic == "secret.salary");
    REQUIRE(handler.getPublications().at(1).topic.empty());
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "A subscriber of some topics sees no false gaps",
                 "[PublishSubscribe][testNoFalseGaps]")
{
    // subscribe to the topic "b." only
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    const std::string endpoint = getEndpoint();
    REQUIRE(publisher.open(endpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    REQUIRE(subscriber.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("b.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 1));

    // interleave the topics (one counter for all topics would leave holes in "b.")
    static constexpr size_t publicationCount = 5;
    for (size_t publicationIndex = 0; publicationIndex < publicationCount; ++publicationIndex) {
        REQUIRE(publisher.publish("a.x", 1, std::vector<uint8_t>())
                == Definitions::SocketStatusType::SENT);
        REQUIRE(publisher.publish("b.x", 1, std::vector<uint8_t>())
                == Definitions::SocketStatusType::SENT);
    }
    REQUIRE(waitForEvents(subscriber, publicationCount));
    drain(subscriber);
    REQUIRE(handler.getGaps().empty());
    REQUIRE(subscriber.getSequenceTracker().getGapCount() == static_cast<uint64_t>(0));
    REQUIRE(handler.getPublications().size() == publicationCount);
    REQUIRE(handler.getPublications().back().sequence == static_cast<uint64_t>(publicationCount));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Unsubscribe stops the topics of a prefix",
                 "[PublishSubscribe][testUnsubscribe]")
{
    // two prefixes
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    const std::string endpoint = getEndpoint();
    REQUIRE(publisher.open(endpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    REQUIRE(subscriber.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("a.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(subscriber.subscribe("b.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 2));

    // the unsubscription reaches the publisher before the next publication
    REQUIRE(subscriber.unsubscribe("a.") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 1));
    REQUIRE(publisher.publish("a.x", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.publish("b.x", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(waitForEvents(subscriber, 1));
    drain(subscriber);
    REQUIRE(handler.getPublications().size() == static_cast<size_t>(1));
    REQUIRE(handler.getPublications().at(0).topic == "b.x");
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "XPUB counts subscriptions and unsubscriptions",
                 "[PublishSubscribe][testSubscriptionCount]")
{
    // verbose XPUB reports every subscription (also the repeated one of a second subscriber)
    SocketOptions::SocketOptions socketOptions;
    socketOptions.xpubVerbose = true;
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    const std::string endpoint = getEndpoint();
    REQUIRE(publisher.open(endpoint, socketOptions) == Definitions::SocketStatusType::BOUND);
    MockSubscriberHandler secondHandler;
    Subscriber::Subscriber first(*context, handler, "first", false);
    Subscriber::Subscriber second(*context, secondHandler, "second", false);
    REQUIRE(first.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(second.open(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // both subscribe to the same prefix and the publisher counts two
    REQUIRE(first.subscribe("a") == Definitions::SocketStatusType::OPENED);
    REQUIRE(second.subscribe("a") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 2));

    // another prefix counts one more and its unsubscription takes it away again
    REQUIRE(first.subscribe("b") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 3));
    REQUIRE(first.unsubscribe("b") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 2));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Publisher ignores subscription messages it can not use",
                 "[PublishSubscribe][testSubscriptionMessages]")
{
    // an XPUB counts the flag byte of a single frame
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    std::vector<zmq::message_t> frames;
    const std::vector<uint8_t> subscribeBytes = {1, 'a'};
    const std::vector<uint8_t> unsubscribeBytes = {0, 'a'};
    frames.emplace_back(subscribeBytes.data(), subscribeBytes.size());
    publisher.onReceivedMessage(frames);
    REQUIRE(publisher.getSubscriptionCount() == static_cast<uint64_t>(1));

    // a frame of the flag byte alone is the empty prefix
    frames.clear();
    frames.emplace_back(subscribeBytes.data(), 1);
    publisher.onReceivedMessage(frames);
    REQUIRE(publisher.getSubscriptionCount() == static_cast<uint64_t>(2));

    // other messages change nothing (no frame, an empty frame, two frames and another flag)
    frames.clear();
    publisher.onReceivedMessage(frames);
    frames.emplace_back();
    publisher.onReceivedMessage(frames);
    frames.clear();
    frames.emplace_back(subscribeBytes.data(), subscribeBytes.size());
    frames.emplace_back(subscribeBytes.data(), subscribeBytes.size());
    publisher.onReceivedMessage(frames);
    frames.clear();
    const std::vector<uint8_t> otherBytes = {2, 'a'};
    frames.emplace_back(otherBytes.data(), otherBytes.size());
    publisher.onReceivedMessage(frames);
    REQUIRE(publisher.getSubscriptionCount() == static_cast<uint64_t>(2));

    // unsubscriptions count down and stop at zero
    static constexpr size_t unsubscriptionCount = 3;
    for (size_t unsubscriptionIndex = 0; unsubscriptionIndex < unsubscriptionCount;
         ++unsubscriptionIndex) {
        frames.clear();
        frames.emplace_back(unsubscribeBytes.data(), unsubscribeBytes.size());
        publisher.onReceivedMessage(frames);
    }
    REQUIRE(publisher.getSubscriptionCount() == static_cast<uint64_t>(0));

    // a PUB counts nothing (it never gets subscription messages)
    Publisher::Publisher plainPub(*context, mockClock, "pub", Definitions::SocketType::PUB, false);
    frames.clear();
    frames.emplace_back(subscribeBytes.data(), subscribeBytes.size());
    plainPub.onReceivedMessage(frames);
    REQUIRE(plainPub.getSubscriptionCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Subscriber reports the gap before the publication that revealed it",
                 "[PublishSubscribe][testGap]")
{
    // raw publisher sends the sequences 1, 2, 5 and 6 (3 and 4 are lost on the way)
    Socket::Socket manualPublisher(*context, Definitions::SocketType::XPUB, "raw");
    const std::string endpoint = getEndpoint();
    REQUIRE(manualPublisher.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(manualPublisher.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    REQUIRE(subscriber.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("t") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForManualSubscription(manualPublisher));
    sendSequences(manualPublisher, "t", std::vector<uint64_t>({1, 2, 5, 6}));

    // the gap comes between the publication 2 and 5
    REQUIRE(waitForEvents(subscriber, 5));
    REQUIRE(handler.getEvents()
            == std::vector<std::string>({"Publication t 1",
                                         "Publication t 2",
                                         "Gap t 3-4",
                                         "Publication t 5",
                                         "Publication t 6"}));
    REQUIRE(handler.getGaps().size() == static_cast<size_t>(1));
    REQUIRE(handler.getGaps().at(0).firstMissing == static_cast<uint64_t>(3));
    REQUIRE(handler.getGaps().at(0).lastMissing == static_cast<uint64_t>(4));
    REQUIRE(subscriber.getSequenceTracker().getGapCount() == static_cast<uint64_t>(1));
    REQUIRE(subscriber.getPublicationCount() == static_cast<uint64_t>(4));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "A gap of one topic leaves the other topics alone",
                 "[PublishSubscribe][testGapPerTopic]")
{
    // raw publisher skips the sequence 2 of the topic "a" only
    Socket::Socket manualPublisher(*context, Definitions::SocketType::XPUB, "raw");
    const std::string endpoint = getEndpoint();
    REQUIRE(manualPublisher.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(manualPublisher.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    REQUIRE(subscriber.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForManualSubscription(manualPublisher));
    sendSequences(manualPublisher, "a", std::vector<uint64_t>({1}));
    sendSequences(manualPublisher, "b", std::vector<uint64_t>({1}));
    sendSequences(manualPublisher, "a", std::vector<uint64_t>({3}));
    sendSequences(manualPublisher, "b", std::vector<uint64_t>({2}));

    // only the topic "a" has a gap
    REQUIRE(waitForEvents(subscriber, 5));
    REQUIRE(handler.getGaps().size() == static_cast<size_t>(1));
    REQUIRE(handler.getGaps().at(0).topic == "a");
    REQUIRE(handler.getGaps().at(0).firstMissing == static_cast<uint64_t>(2));
    REQUIRE(handler.getGaps().at(0).lastMissing == static_cast<uint64_t>(2));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Subscriber drops a duplicate and passes a restarted publisher as a new epoch",
                 "[PublishSubscribe][testDuplicateAndRestart]")
{
    // raw publisher repeats the sequence 2 and then starts again from 1
    Socket::Socket manualPublisher(*context, Definitions::SocketType::XPUB, "raw");
    const std::string endpoint = getEndpoint();
    REQUIRE(manualPublisher.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(manualPublisher.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    REQUIRE(subscriber.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("t") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForManualSubscription(manualPublisher));
    sendSequences(manualPublisher, "t", std::vector<uint64_t>({1, 2, 3, 2, 1, 4, 1, 2}));

    /*
     * 1, 2, 3 are in order and the 2 after them is a duplicate.
     * The next 1 is a restart, the 4 after it is a gap of the new epoch and the last 1 restarts again.
     */
    REQUIRE(waitForEvents(subscriber, 8));
    drain(subscriber);
    REQUIRE(handler.getEvents()
            == std::vector<std::string>({"Publication t 1",
                                         "Publication t 2",
                                         "Publication t 3",
                                         "Publication t 1",
                                         "Gap t 2-3",
                                         "Publication t 4",
                                         "Publication t 1",
                                         "Publication t 2"}));
    REQUIRE(subscriber.getSequenceTracker().getDuplicateCount() == static_cast<uint64_t>(1));
    REQUIRE(subscriber.getSequenceTracker().getRestartCount() == static_cast<uint64_t>(2));
    REQUIRE(subscriber.getPublicationCount() == static_cast<uint64_t>(7));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "A second publisher process that starts again shows as a new epoch",
                 "[PublishSubscribe][testPublisherRestart]")
{
    // subscriber of two publishers of one topic (the second one is the restarted first one)
    Publisher::Publisher first(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    Publisher::Publisher second(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    const std::string firstEndpoint = getEndpoint();
    const std::string secondEndpoint = getEndpoint();
    REQUIRE(first.open(firstEndpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(second.open(secondEndpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    REQUIRE(subscriber.open(firstEndpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.getSocket().connect(secondEndpoint)
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("t") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(first, 1));
    REQUIRE(waitForSubscriptions(second, 1));

    // the first publisher sends three publications and the new one starts from 1
    static constexpr size_t publicationCount = 3;
    for (size_t publicationIndex = 0; publicationIndex < publicationCount; ++publicationIndex) {
        REQUIRE(first.publish("t", 1, std::vector<uint8_t>())
                == Definitions::SocketStatusType::SENT);
    }
    REQUIRE(waitForEvents(subscriber, publicationCount));
    REQUIRE(second.publish("t", 1, std::vector<uint8_t>()) == Definitions::SocketStatusType::SENT);
    REQUIRE(waitForEvents(subscriber, publicationCount + 1));
    REQUIRE(subscriber.getSequenceTracker().getRestartCount() == static_cast<uint64_t>(1));
    REQUIRE(handler.getPublications().back().sequence == static_cast<uint64_t>(1));
    REQUIRE(handler.getGaps().empty());
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Subscriber refuses what is no publication and calls nobody",
                 "[PublishSubscribe][testMalformed]")
{
    // subscriber without a socket connection is enough to feed it frames
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    std::vector<zmq::message_t> frames;

    // refuse no frame, one frame and three frames
    REQUIRE(subscriber.onReceivedMessage(frames)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    frames = getFrames("t", 1);
    frames.pop_back();
    REQUIRE(subscriber.onReceivedMessage(frames)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    frames = getFrames("t", 1);
    frames.emplace_back("x", 1);
    REQUIRE(subscriber.onReceivedMessage(frames)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // refuse an envelope frame that is empty, cut off or no envelope
    frames.clear();
    frames.emplace_back("t", 1);
    frames.emplace_back();
    REQUIRE_FALSE(subscriber.onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);
    frames = getFrames("t", 1);
    const std::vector<uint8_t> cutBytes(static_cast<const uint8_t *>(frames.at(1).data()),
                                        static_cast<const uint8_t *>(frames.at(1).data())
                                            + frames.at(1).size() - 1);
    frames.pop_back();
    frames.emplace_back(cutBytes.data(), cutBytes.size());
    REQUIRE_FALSE(subscriber.onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);
    frames.clear();
    frames.emplace_back("t", 1);
    frames.emplace_back("not an envelope", 15);
    REQUIRE_FALSE(subscriber.onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);

    // sequence zero is no sequence of a publisher
    frames = getFrames("t", 0);
    REQUIRE(subscriber.onReceivedMessage(frames)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // nothing was handed to the handler or tracked
    REQUIRE(handler.getEvents().empty());
    REQUIRE(subscriber.getPublicationCount() == static_cast<uint64_t>(0));
    REQUIRE(subscriber.getSequenceTracker().getExpectedSequence("t") == static_cast<uint64_t>(0));

    // a good publication still works afterwards
    frames = getFrames("t", 1);
    REQUIRE(subscriber.onReceivedMessage(frames) == Definitions::MessageStatusType::DECODED);
    REQUIRE(handler.getEvents() == std::vector<std::string>({"Publication t 1"}));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Subscriber survives random frames",
                 "[PublishSubscribe][testRandomFrames]")
{
    // random frame counts and bytes of a fixed seed
    std::mt19937 generator(20261207);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    Subscriber::Subscriber conflatedSubscriber(*context, handler, "conflated", true);
    for (size_t round = 0; round < 300; ++round) {
        // build the frames
        const size_t frameCount = generator() % 4;
        std::vector<zmq::message_t> frames;
        for (size_t frameIndex = 0; frameIndex < frameCount; ++frameIndex) {
            std::vector<uint8_t> bytes(generator() % 24);
            std::generate(bytes.begin(), bytes.end(), [&generator]() {
                return static_cast<uint8_t>(generator());
            });
            frames.emplace_back(bytes.data(), bytes.size());
        }

        // hand copies to both forms (the calls must not crash)
        std::vector<zmq::message_t> copies;
        std::for_each(frames.cbegin(), frames.cend(), [&copies](const zmq::message_t &frame) {
            copies.emplace_back(frame.data(), frame.size());
        });
        [[maybe_unused]] const Definitions::MessageStatusType plainStatusType
            = subscriber.onReceivedMessage(frames);
        [[maybe_unused]] const Definitions::MessageStatusType conflatedStatusType
            = conflatedSubscriber.onReceivedMessage(copies);
    }

    // random bytes are not an envelope with a known version
    REQUIRE(handler.getEvents().empty());
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Publisher keeps the sequence of a send that failed free",
                 "[PublishSubscribe][testRefusedSend]")
{
    // an envelope above the limit of the body is refused and uses no sequence
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::PUB, false);
    REQUIRE(publisher.open(getEndpoint()) == Definitions::SocketStatusType::BOUND);
    const std::vector<uint8_t> hugeBody(Settings::MaximumBinarySize + 1, 0x55);
    REQUIRE(publisher.publish("t", 1, hugeBody) == Definitions::SocketStatusType::SEND_FAILED);
    REQUIRE(publisher.getSequence("t") == static_cast<uint64_t>(0));

    // the largest body is accepted and gets the sequence 1
    const std::vector<uint8_t> largestBody(Settings::MaximumBinarySize, 0x55);
    REQUIRE(publisher.publish("t", 1, largestBody) == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.getSequence("t") == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "XPUB with no drop refuses at the high-water mark and the subscriber sees no gap",
                 "[PublishSubscribe][testNoDrop]")
{
    // small queues on both sides and an XPUB that refuses instead of dropping
    SocketOptions::SocketOptions publisherOptions;
    publisherOptions.xpubNodrop = true;
    publisherOptions.sendHighWaterMark = 4;
    SocketOptions::SocketOptions subscriberOptions;
    subscriberOptions.receiveHighWaterMark = 4;
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    const std::string endpoint = getEndpoint();
    REQUIRE(publisher.open(endpoint, publisherOptions) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    REQUIRE(subscriber.open(endpoint, subscriberOptions)
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("t") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 1));

    // publish until the queue is full (the subscriber reads nothing)
    size_t sentCount = 0;
    Definitions::SocketStatusType lastStatusType = Definitions::SocketStatusType::SENT;
    while (lastStatusType == Definitions::SocketStatusType::SENT && sentCount < 1000) {
        lastStatusType = publisher.publish("t", 1, std::vector<uint8_t>());
        if (lastStatusType == Definitions::SocketStatusType::SENT) {
            ++sentCount;
        }
    }
    REQUIRE(lastStatusType == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(sentCount > static_cast<size_t>(0));

    // the refused publication used no sequence
    REQUIRE(publisher.getSequence("t") == static_cast<uint64_t>(sentCount));

    // the subscriber gets every sent publication in order without a gap
    REQUIRE(waitForEvents(subscriber, sentCount));
    REQUIRE(handler.getGaps().empty());
    REQUIRE(handler.getPublications().back().sequence == static_cast<uint64_t>(sentCount));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Publisher can close and open again and goes on counting",
                 "[PublishSubscribe][testReopen]")
{
    // publish twice and once more after the close
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::PUB, false);
    REQUIRE(publisher.open(getEndpoint()) == Definitions::SocketStatusType::BOUND);
    REQUIRE(publisher.publish("t", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.publish("t", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    publisher.close();
    REQUIRE(publisher.publish("t", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(publisher.getSequence("t") == static_cast<uint64_t>(2));

    // opening again continues the sequence
    REQUIRE(publisher.open(getEndpoint()) == Definitions::SocketStatusType::BOUND);
    REQUIRE(publisher.publish("t", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.getSequence("t") == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "The reopened XPUB starts counting its subscriptions again",
                 "[PublishSubscribe][testReopenSubscriptionCount]")
{
    // one subscription
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    const std::string endpoint = getEndpoint();
    REQUIRE(publisher.open(endpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    REQUIRE(subscriber.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("a") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 1));

    // the new socket has no subscribers
    publisher.close();
    REQUIRE(publisher.open(getEndpoint()) == Definitions::SocketStatusType::BOUND);
    REQUIRE(publisher.getSubscriptionCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Subscriber reports a socket that is not open or an endpoint that is wrong",
                 "[PublishSubscribe][testSubscriberOpen]")
{
    // nothing works before open
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    REQUIRE(subscriber.subscribe("a") == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(subscriber.unsubscribe("a") == Definitions::SocketStatusType::NOT_OPENED);

    // an endpoint without a known transport can not connect and leaves the socket closed
    REQUIRE(subscriber.open("bogus://nowhere") == Definitions::SocketStatusType::CONNECT_FAILED);
    REQUIRE_FALSE(subscriber.getSocket().getOpened());

    // a connect to a bound endpoint succeeds and the socket stays open
    Publisher::Publisher bound(*context, mockClock, "pub", Definitions::SocketType::PUB, false);
    const std::string endpoint = getEndpoint();
    REQUIRE(bound.open(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(subscriber.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.getSocket().getOpened());
    subscriber.close();
    REQUIRE_FALSE(subscriber.getSocket().getOpened());
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Conflated publication is one frame of topic, a zero byte and the envelope",
                 "[PublishSubscribe][testConflatedFrame]")
{
    // raw SUB socket reads what a conflated publisher sends
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::XPUB, true);
    const std::string endpoint = getEndpoint();
    REQUIRE(publisher.open(endpoint) == Definitions::SocketStatusType::BOUND);
    Socket::Socket manualSubscriber(*context, Definitions::SocketType::SUB, "raw");
    REQUIRE(manualSubscriber.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(manualSubscriber.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(manualSubscriber.subscribe("temp") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 1));
    REQUIRE(publisher.publish("temp.room", 9, std::vector<uint8_t>({1, 2}))
            == Definitions::SocketStatusType::SENT);

    // one frame arrives
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([&manualSubscriber, &frames]() {
        return manualSubscriber.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.size() == static_cast<size_t>(1));

    // the frame holds the topic, the zero byte and an envelope
    const std::string topic = "temp.room";
    const uint8_t *data = frames.at(0).data<uint8_t>();
    REQUIRE(frames.at(0).size() > topic.size() + 1);
    REQUIRE(std::string(data, data + topic.size()) == topic);
    REQUIRE(data[topic.size()] == Definitions::PUBLICATION_TOPIC_SEPARATOR);
    Envelope::Envelope envelope;
    REQUIRE(Envelope::readEnvelope(data + topic.size() + 1,
                                   frames.at(0).size() - topic.size() - 1,
                                   envelope)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(envelope.getRequestId() == static_cast<uint64_t>(1));
    REQUIRE(envelope.getMessageType() == static_cast<uint16_t>(9));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Conflated publisher refuses a topic with a zero byte",
                 "[PublishSubscribe][testConflatedZeroByte]")
{
    // the zero byte would end the topic early
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::PUB, true);
    REQUIRE(publisher.open(getEndpoint()) == Definitions::SocketStatusType::BOUND);
    const std::string badTopic("a\0b", 3);
    REQUIRE(publisher.publish(badTopic, 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::WRONG_STATE);
    REQUIRE(publisher.getSequence(badTopic) == static_cast<uint64_t>(0));

    // a topic without it works
    REQUIRE(publisher.publish("ab", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);

    // the two-frame form has no such limit
    Publisher::Publisher plainPub(*context, mockClock, "pub", Definitions::SocketType::PUB, false);
    REQUIRE(plainPub.open(getEndpoint()) == Definitions::SocketStatusType::BOUND);
    REQUIRE(plainPub.publish(badTopic, 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Conflated subscriber reads the single frame and tracks the sequence",
                 "[PublishSubscribe][testConflatedSubscriber]")
{
    // conflated publisher and subscriber
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::XPUB, true);
    const std::string endpoint = getEndpoint();
    REQUIRE(publisher.open(endpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", true);
    REQUIRE(subscriber.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 1));

    // the publication arrives in the single frame form
    REQUIRE(publisher.publish("state", 21, std::vector<uint8_t>({7}))
            == Definitions::SocketStatusType::SENT);
    REQUIRE(waitForEvents(subscriber, 1));
    REQUIRE(handler.getPublications().at(0).topic == "state");
    REQUIRE(handler.getPublications().at(0).messageType == static_cast<uint16_t>(21));
    REQUIRE(handler.getPublications().at(0).body == std::vector<uint8_t>({7}));
    REQUIRE(handler.getPublications().at(0).sequence == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "A conflated subscriber keeps one message per connection and not one per topic",
                 "[PublishSubscribe][testConflatePerSocket]")
{
    // conflated publisher sends three topics before the subscriber reads
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::PUB, true);
    const std::string endpoint = getEndpoint();
    REQUIRE(publisher.open(endpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", true);
    SocketOptions::SocketOptions subscriberOptions;
    subscriberOptions.conflate = true;
    REQUIRE(subscriber.open(endpoint, subscriberOptions)
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("") == Definitions::SocketStatusType::OPENED);

    // publish until one message got through (a PUB drops what comes before the subscription)
    REQUIRE(TestSupport::waitFor([this, &publisher, &subscriber]() {
        [[maybe_unused]] const Definitions::SocketStatusType publishStatusType
            = publisher.publish("a", 1, std::vector<uint8_t>());
        std::vector<zmq::message_t> frames;
        if (subscriber.getSocket().receive(frames, true)
            == Definitions::SocketStatusType::RECEIVED) {
            [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                = subscriber.onReceivedMessage(frames);
        }
        return !handler.getEvents().empty();
    }));

    // three topics leave the newest message only (the queue of the one connection holds one message of any topic)
    const size_t eventCount = handler.getEvents().size();
    REQUIRE(publisher.publish("x", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.publish("y", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(publisher.publish("z", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(waitForEvents(subscriber, eventCount + 1));
    drain(subscriber);
    const std::vector<ReceivedPublication> &publications = handler.getPublications();
    REQUIRE(publications.back().topic == "z");
    REQUIRE(std::none_of(publications.cbegin() + static_cast<std::ptrdiff_t>(eventCount),
                         publications.cend(),
                         [](const ReceivedPublication &publication) {
                             return publication.topic == "x" || publication.topic == "y";
                         }));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Subscribers of the two forms refuse the frames of the other form",
                 "[PublishSubscribe][testFormMismatch]")
{
    // a conflated subscriber refuses two frames
    Subscriber::Subscriber conflatedSubscriber(*context, handler, "conflated", true);
    std::vector<zmq::message_t> frames = getFrames("t", 1);
    REQUIRE(conflatedSubscriber.onReceivedMessage(frames)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // a plain subscriber refuses one frame
    Subscriber::Subscriber plainSubscriber(*context, handler, "plain", false);
    const Envelope::Envelope envelope(1, 1, 0ms, std::vector<uint8_t>());
    std::vector<uint8_t> singleFrame = {'t', Definitions::PUBLICATION_TOPIC_SEPARATOR};
    singleFrame.insert(singleFrame.end(), envelope.getBytes().cbegin(), envelope.getBytes().cend());
    frames.clear();
    frames.emplace_back(singleFrame.data(), singleFrame.size());
    REQUIRE(plainSubscriber.onReceivedMessage(frames)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);

    // the conflated subscriber accepts it
    frames.clear();
    frames.emplace_back(singleFrame.data(), singleFrame.size());
    REQUIRE(conflatedSubscriber.onReceivedMessage(frames)
            == Definitions::MessageStatusType::DECODED);
    REQUIRE(handler.getEvents() == std::vector<std::string>({"Publication t 1"}));

    // a single frame without the separator is no publication
    frames.clear();
    frames.emplace_back();
    REQUIRE(conflatedSubscriber.onReceivedMessage(frames)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    const std::vector<uint8_t> noSeparator = {'t', 't'};
    frames.clear();
    frames.emplace_back(noSeparator.data(), noSeparator.size());
    REQUIRE(conflatedSubscriber.onReceivedMessage(frames)
            == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Sockets of a publisher and a subscriber belong to their thread",
                 "[PublishSubscribe][testThreadRules]")
{
    // open both in this thread
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    const std::string endpoint = getEndpoint();
    REQUIRE(publisher.open(endpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    REQUIRE(subscriber.open(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // another thread is refused by both
    Definitions::SocketStatusType publishStatusType = Definitions::SocketStatusType::UNKNOWN;
    Definitions::SocketStatusType subscribeStatusType = Definitions::SocketStatusType::UNKNOWN;
    Definitions::SocketStatusType openStatusType = Definitions::SocketStatusType::UNKNOWN;
    std::thread otherThread(
        [&publisher, &subscriber, &publishStatusType, &subscribeStatusType, &openStatusType]() {
            publishStatusType = publisher.publish("t", 1, std::vector<uint8_t>());
            subscribeStatusType = subscriber.subscribe("t");
            openStatusType = publisher.open(getEndpoint());
        });
    otherThread.join();
    REQUIRE(publishStatusType == Definitions::SocketStatusType::WRONG_THREAD);
    REQUIRE(subscribeStatusType == Definitions::SocketStatusType::WRONG_THREAD);
    REQUIRE(openStatusType == Definitions::SocketStatusType::WRONG_THREAD);
    REQUIRE(publisher.getSequence("t") == static_cast<uint64_t>(0));

    // this thread still owns them
    REQUIRE(subscriber.subscribe("t") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 1));
    REQUIRE(publisher.publish("t", 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    REQUIRE(waitForEvents(subscriber, 1));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "A publisher and a subscriber work together inside one other thread",
                 "[PublishSubscribe][testOtherThread]")
{
    // the thread opens and owns both sockets (the assertions stay in the thread of the test)
    static constexpr size_t publicationCount = 10;
    const std::string endpoint = getEndpoint();
    bool opened = false;
    bool subscribed = false;
    bool published = true;
    size_t receivedCount = 0;
    uint64_t lastSequence = 0;
    std::thread worker(
        [this, &endpoint, &opened, &subscribed, &published, &receivedCount, &lastSequence]() {
            // open and subscribe in this thread
            MockSubscriberHandler workerHandler;
            const std::string name = "pub";
            Publisher::Publisher publisher(*context,
                                           mockClock,
                                           name,
                                           Definitions::SocketType::XPUB,
                                           false);
            Subscriber::Subscriber subscriber(*context, workerHandler, "subscriber", false);
            opened = publisher.open(endpoint) == Definitions::SocketStatusType::BOUND
                     && subscriber.open(endpoint) == Definitions::SocketStatusType::CONNECTED;
            subscribed = subscriber.subscribe("") == Definitions::SocketStatusType::OPENED
                         && waitForSubscriptions(publisher, 1);

            // publish and receive in this thread
            for (size_t publicationIndex = 0; publicationIndex < publicationCount;
                 ++publicationIndex) {
                published = published
                            && publisher.publish("t", 1, std::vector<uint8_t>())
                                   == Definitions::SocketStatusType::SENT;
            }
            const bool received = TestSupport::waitFor([&subscriber, &workerHandler]() {
                std::vector<zmq::message_t> frames;
                while (subscriber.getSocket().receive(frames, true)
                       == Definitions::SocketStatusType::RECEIVED) {
                    [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                        = subscriber.onReceivedMessage(frames);
                }
                return workerHandler.getPublications().size() >= publicationCount;
            });

            // keep the results for the thread of the test
            receivedCount = workerHandler.getPublications().size();
            if (received) {
                lastSequence = workerHandler.getPublications().back().sequence;
            }
        });
    worker.join();

    // every step worked in the other thread
    REQUIRE(opened);
    REQUIRE(subscribed);
    REQUIRE(published);
    REQUIRE(receivedCount == publicationCount);
    REQUIRE(lastSequence == static_cast<uint64_t>(publicationCount));
}

TEST_CASE_METHOD(TestPublishSubscribe,
                 "Nine hundred publications of three topics arrive in order",
                 "[PublishSubscribe][testManyPublications]")
{
    // publish three topics (the default high-water mark holds all of them)
    Publisher::Publisher publisher(*context, mockClock, "pub", Definitions::SocketType::XPUB, false);
    const std::string endpoint = getEndpoint();
    REQUIRE(publisher.open(endpoint) == Definitions::SocketStatusType::BOUND);
    Subscriber::Subscriber subscriber(*context, handler, "subscriber", false);
    REQUIRE(subscriber.open(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriber.subscribe("") == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForSubscriptions(publisher, 1));
    const std::vector<std::string> topics = {"alpha", "beta", "gamma"};
    static constexpr size_t publicationCount = 900;
    for (size_t publicationIndex = 0; publicationIndex < publicationCount; ++publicationIndex) {
        REQUIRE(
            publisher.publish(topics.at(publicationIndex % topics.size()), 1, std::vector<uint8_t>())
            == Definitions::SocketStatusType::SENT);
    }

    // every topic got 300 without a gap or a duplicate
    REQUIRE(waitForEvents(subscriber, publicationCount));
    REQUIRE(handler.getGaps().empty());
    REQUIRE(subscriber.getSequenceTracker().getDuplicateCount() == static_cast<uint64_t>(0));
    REQUIRE(subscriber.getPublicationCount() == static_cast<uint64_t>(publicationCount));
    std::for_each(topics.cbegin(),
                  topics.cend(),
                  [&publisher, &subscriber](const std::string &topic) {
                      // publisher and subscriber agree on the topic
                      REQUIRE(publisher.getSequence(topic) == static_cast<uint64_t>(300));
                      REQUIRE(subscriber.getSequenceTracker().getExpectedSequence(topic)
                              == static_cast<uint64_t>(301));
                  });
}
