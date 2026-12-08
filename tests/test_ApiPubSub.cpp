#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>
#include <zmq_addon.hpp>

#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

class TestApiPubSub
{
public:
    /*
     * ZeroMQ publish-subscribe API test fixture.
     */
    TestApiPubSub()
    {
        // initialize context
        this->context.reset(new zmq::context_t());
    }
    ~TestApiPubSub()
    {
        // close context (every socket of a test is closed before)
        this->context.reset(nullptr);
    }

    /*
     * Open a socket of the type that drops unsent messages at close.
     */
    [[nodiscard]] zmq::socket_t openSocket(const zmq::socket_type socketType)
    {
        // open the socket with a linger of zero
        zmq::socket_t socket(*this->context, socketType);
        socket.set(zmq::sockopt::linger, 0);

        // expose the socket
        return socket;
    }

    /*
     * Send a text as a message without waiting.
     * Get false when the send would block.
     */
    [[nodiscard]] static bool sendText(zmq::socket_t &socket, const std::string &text)
    {
        // send the one frame
        return socket.send(zmq::buffer(text), zmq::send_flags::dontwait).has_value();
    }

    /*
     * Receive a text with a bounded wait.
     * Get false when no message arrives in time.
     */
    [[nodiscard]] static bool receiveText(zmq::socket_t &socket, std::string &text)
    {
        // wait for one frame
        return TestSupport::waitFor([&socket, &text]() {
            zmq::message_t frame;
            if (!socket.recv(frame, zmq::recv_flags::dontwait).has_value()) {
                return false;
            }
            text = frame.to_string();
            return true;
        });
    }

    /*
     * Check that nothing waits on a socket right now.
     */
    [[nodiscard]] static bool isIdle(zmq::socket_t &socket)
    {
        // a receive without waiting gives nothing
        zmq::message_t frame;
        return !socket.recv(frame, zmq::recv_flags::dontwait).has_value();
    }

    /*
     * Get the message that a publisher receives for a subscription or an unsubscription.
     */
    [[nodiscard]] static std::string getSubscriptionMessage(const bool subscribe,
                                                            const std::string &topic)
    {
        // the first byte tells the direction, the rest is the topic
        return std::string(1, subscribe ? '\x01' : '\x00') + topic;
    }

    /*
     * Receive the next message of a publisher and check that it is the given subscription or unsubscription.
     * Get false when another message comes first or none arrives in time.
     */
    [[nodiscard]] static bool waitForSubscription(zmq::socket_t &publisher,
                                                  const bool subscribe,
                                                  const std::string &topic)
    {
        // receive the message and compare it
        std::string text;
        return receiveText(publisher, text) && text == getSubscriptionMessage(subscribe, topic);
    }

    /*
     * Receive a message of a publisher per topic and check that they are the given ones, in whatever order.
     * Get false when another message comes among them or one does not arrive in time.
     */
    [[nodiscard]] static bool waitForSubscriptions(zmq::socket_t &publisher,
                                                   const bool subscribe,
                                                   const std::vector<std::string> &topics)
    {
        // collect as many messages as there are topics
        std::vector<std::string> received;
        std::string text;
        while (received.size() < topics.size() && receiveText(publisher, text)) {
            received.push_back(text);
        }

        // compare as sets
        std::vector<std::string> expected;
        std::for_each(topics.cbegin(),
                      topics.cend(),
                      [&expected, subscribe](const std::string &topic) {
                          expected.push_back(getSubscriptionMessage(subscribe, topic));
                      });
        std::sort(received.begin(), received.end());
        std::sort(expected.begin(), expected.end());
        return received == expected;
    }

    /*
     * Receive texts until the end marker arrives, the texts before it are the result.
     * Get false when the marker does not arrive in time.
     */
    [[nodiscard]] static bool collectUntil(zmq::socket_t &subscriber,
                                           const std::string &marker,
                                           std::vector<std::string> &texts)
    {
        // read in order, the marker arrives after everything that matched before it
        texts.clear();
        std::string text;
        while (receiveText(subscriber, text)) {
            if (text == marker) {
                return true;
            }
            texts.push_back(text);
        }
        return false;
    }

    /*
     * Send a text with the C API, which reports an error instead of throwing.
     * Get the error number, zero for success.
     */
    [[nodiscard]] static int sendRaw(zmq::socket_t &socket, const std::string &text)
    {
        // send without waiting
        const int result = zmq_send(socket.handle(), text.data(), text.size(), ZMQ_DONTWAIT);
        return result == -1 ? zmq_errno() : 0;
    }

    /*
     * Receive with the C API, which reports an error instead of throwing.
     * Get the error number, zero for success.
     */
    [[nodiscard]] static int receiveRaw(zmq::socket_t &socket)
    {
        // receive without waiting
        std::array<char, ReceiveBufferSize> room = {};
        const int result = zmq_recv(socket.handle(), room.data(), room.size(), ZMQ_DONTWAIT);
        return result == -1 ? zmq_errno() : 0;
    }

    // delete copy and move operators
    TestApiPubSub(const TestApiPubSub &other) = delete;
    TestApiPubSub &operator=(const TestApiPubSub &other) = delete;
    TestApiPubSub(TestApiPubSub &&other) noexcept = delete;
    TestApiPubSub &operator=(TestApiPubSub &&other) noexcept = delete;

protected:
    static constexpr size_t FillLimit = 200; // messages after which a full queue showed itself
    static constexpr size_t ReceiveBufferSize = 16; // room for a received test message

protected:
    std::unique_ptr<zmq::context_t> context; // context of the sockets of the case
};

TEST_CASE_METHOD(TestApiPubSub,
                 "Subscriber gets the messages that start with its topic",
                 "[ApiPubSub][testPrefixTopics]")
{
    // a subscriber for one topic and for the end marker
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("prefix");
    publisher.bind(endpoint);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::subscribe, "weather.");
    subscriber.set(zmq::sockopt::subscribe, "end");
    subscriber.connect(endpoint);
    REQUIRE(waitForSubscriptions(publisher, true, {"weather.", "end"}));

    // only the messages that start with the topic arrive, a topic is a byte prefix of the message
    REQUIRE(sendText(publisher, "weather.rain"));
    REQUIRE(sendText(publisher, "news.sports"));
    REQUIRE(sendText(publisher, "weather"));
    REQUIRE(sendText(publisher, "Weather.rain"));
    REQUIRE(sendText(publisher, " weather.rain"));
    REQUIRE(sendText(publisher, "weather."));
    REQUIRE(sendText(publisher, "weather.snow and more text"));
    REQUIRE(sendText(publisher, "end"));
    std::vector<std::string> texts;
    REQUIRE(collectUntil(subscriber, "end", texts));
    REQUIRE(texts
            == std::vector<std::string>({"weather.rain", "weather.", "weather.snow and more text"}));
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Empty subscription takes every message, even an empty one",
                 "[ApiPubSub][testEmptySubscription]")
{
    // a subscriber for everything
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("empty-subscription");
    publisher.bind(endpoint);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::subscribe, "");
    subscriber.connect(endpoint);
    REQUIRE(waitForSubscription(publisher, true, ""));

    // all arrive in order
    REQUIRE(sendText(publisher, "a"));
    REQUIRE(sendText(publisher, ""));
    REQUIRE(sendText(publisher, "b"));
    std::string text;
    REQUIRE(receiveText(subscriber, text));
    REQUIRE(text == "a");
    REQUIRE(receiveText(subscriber, text));
    REQUIRE(text.empty());
    REQUIRE(receiveText(subscriber, text));
    REQUIRE(text == "b");
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Subscriber gets nothing outside its subscription",
                 "[ApiPubSub][testNoSubscription]")
{
    // a subscriber for the end marker only
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("no-subscription");
    publisher.bind(endpoint);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::subscribe, "end");
    subscriber.connect(endpoint);
    REQUIRE(waitForSubscription(publisher, true, "end"));

    // everything else is filtered
    REQUIRE(sendText(publisher, "anything"));
    REQUIRE(sendText(publisher, "else"));
    REQUIRE(sendText(publisher, "end"));
    std::vector<std::string> texts;
    REQUIRE(collectUntil(subscriber, "end", texts));
    REQUIRE(texts.empty());
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Topics are bytes and may contain zero and high bytes",
                 "[ApiPubSub][testBinaryTopics]")
{
    // a topic that starts with a zero byte and one that starts with a high byte
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("binary");
    publisher.bind(endpoint);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    const std::string zeroTopic("\x00\x01", 2);
    const std::string highTopic("\xFF\xFE", 2);
    subscriber.set(zmq::sockopt::subscribe, zeroTopic);
    subscriber.set(zmq::sockopt::subscribe, highTopic);
    subscriber.set(zmq::sockopt::subscribe, "end");
    subscriber.connect(endpoint);
    REQUIRE(waitForSubscriptions(publisher, true, {zeroTopic, highTopic, "end"}));

    // matching works on bytes
    REQUIRE(sendText(publisher, zeroTopic + "payload"));
    REQUIRE(sendText(publisher, std::string("\x00\x02", 2) + "other"));
    REQUIRE(sendText(publisher, highTopic + "payload"));
    REQUIRE(sendText(publisher, "end"));
    std::vector<std::string> texts;
    REQUIRE(collectUntil(subscriber, "end", texts));
    REQUIRE(texts == std::vector<std::string>({zeroTopic + "payload", highTopic + "payload"}));
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Multipart message is matched on its first frame only",
                 "[ApiPubSub][testMultipartTopic]")
{
    // a subscriber for one topic
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("multipart");
    publisher.bind(endpoint);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::subscribe, "topic");
    subscriber.connect(endpoint);
    REQUIRE(waitForSubscription(publisher, true, "topic"));

    // the body is not matched, the frames stay together
    std::vector<zmq::message_t> hit;
    hit.emplace_back(std::string("topic"));
    hit.emplace_back(std::string("body"));
    std::vector<zmq::message_t> miss;
    miss.emplace_back(std::string("other"));
    miss.emplace_back(std::string("topic"));
    REQUIRE(zmq::send_multipart(publisher, miss).has_value());
    REQUIRE(zmq::send_multipart(publisher, hit).has_value());
    std::vector<zmq::message_t> received;
    REQUIRE(TestSupport::waitFor([&subscriber, &received]() {
        return zmq::recv_multipart(subscriber,
                                   std::back_inserter(received),
                                   zmq::recv_flags::dontwait)
            .has_value();
    }));
    REQUIRE(received.size() == static_cast<size_t>(2));
    REQUIRE(received.at(0).to_string() == "topic");
    REQUIRE(received.at(1).to_string() == "body");
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Message published before the subscription arrived is lost",
                 "[ApiPubSub][testSlowJoiner]")
{
    // a subscriber that is connected but has no subscription yet
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    publisher.bind(TestSupport::getWildcardEndpoint());
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    subscriber.connect(publisher.get(zmq::sockopt::last_endpoint));

    // the early message is dropped by the publisher, which has no subscription to match
    REQUIRE(sendText(publisher, "early"));

    // the fix for the slow joiner is to wait for the subscription message at the publisher
    subscriber.set(zmq::sockopt::subscribe, "");
    REQUIRE(waitForSubscription(publisher, true, ""));
    REQUIRE(sendText(publisher, "late"));

    // the first message that arrives is the late one
    std::string text;
    REQUIRE(receiveText(subscriber, text));
    REQUIRE(text == "late");
    REQUIRE(isIdle(subscriber));
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Publisher sends to every subscriber and a subscriber hears several publishers",
                 "[ApiPubSub][testFanOut]")
{
    // two subscribers on one publisher
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    publisher.set(zmq::sockopt::xpub_verbose, true);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("fan-out");
    publisher.bind(endpoint);
    zmq::socket_t first = openSocket(zmq::socket_type::sub);
    zmq::socket_t second = openSocket(zmq::socket_type::sub);
    first.set(zmq::sockopt::subscribe, "");
    second.set(zmq::sockopt::subscribe, "");
    first.connect(endpoint);
    second.connect(endpoint);
    REQUIRE(waitForSubscription(publisher, true, ""));
    REQUIRE(waitForSubscription(publisher, true, ""));

    // the subscribers each get a copy
    REQUIRE(sendText(publisher, "to all"));
    std::string text;
    REQUIRE(receiveText(first, text));
    REQUIRE(text == "to all");
    REQUIRE(receiveText(second, text));
    REQUIRE(text == "to all");

    // one subscriber on two publishers gets the messages of both
    zmq::socket_t otherPublisher = openSocket(zmq::socket_type::xpub);
    const std::string otherEndpoint = TestSupport::getUniqueInprocEndpoint("fan-out-other");
    otherPublisher.bind(otherEndpoint);
    first.connect(otherEndpoint);
    REQUIRE(waitForSubscription(otherPublisher, true, ""));
    REQUIRE(sendText(otherPublisher, "from the other"));
    REQUIRE(receiveText(first, text));
    REQUIRE(text == "from the other");
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Publisher shows the first subscription of a topic and the last unsubscription",
                 "[ApiPubSub][testSubscriptionMessages]")
{
    // two subscribers for one topic
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("subscription-messages");
    publisher.bind(endpoint);
    zmq::socket_t first = openSocket(zmq::socket_type::sub);
    zmq::socket_t second = openSocket(zmq::socket_type::sub);
    first.connect(endpoint);
    second.connect(endpoint);
    first.set(zmq::sockopt::subscribe, "t");
    REQUIRE(waitForSubscription(publisher, true, "t"));

    // the second subscription of the topic is not shown, the next distinct one comes right after it
    second.set(zmq::sockopt::subscribe, "t");
    second.set(zmq::sockopt::subscribe, "u");
    REQUIRE(waitForSubscription(publisher, true, "u"));

    // an unsubscription is shown when the last subscriber of the topic is gone
    first.set(zmq::sockopt::unsubscribe, "t");
    second.set(zmq::sockopt::unsubscribe, "u");
    REQUIRE(waitForSubscription(publisher, false, "u"));
    second.set(zmq::sockopt::unsubscribe, "t");
    REQUIRE(waitForSubscription(publisher, false, "t"));
    REQUIRE(isIdle(publisher));
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Verbose publisher shows every subscription",
                 "[ApiPubSub][testVerbose]")
{
    // a verbose publisher and two subscribers for one topic
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    publisher.set(zmq::sockopt::xpub_verbose, true);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("verbose");
    publisher.bind(endpoint);
    zmq::socket_t first = openSocket(zmq::socket_type::sub);
    zmq::socket_t second = openSocket(zmq::socket_type::sub);
    first.connect(endpoint);
    second.connect(endpoint);
    first.set(zmq::sockopt::subscribe, "t");
    second.set(zmq::sockopt::subscribe, "t");

    // both subscriptions are shown
    REQUIRE(waitForSubscription(publisher, true, "t"));
    REQUIRE(waitForSubscription(publisher, true, "t"));

    // the first unsubscription is not shown, because the topic is still wanted
    first.set(zmq::sockopt::unsubscribe, "t");
    second.set(zmq::sockopt::subscribe, "u");
    REQUIRE(waitForSubscription(publisher, true, "u"));
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Verboser publisher shows every unsubscription as well",
                 "[ApiPubSub][testVerboser]")
{
    // a verboser publisher and two subscribers for one topic
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    publisher.set(zmq::sockopt::xpub_verboser, true);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("verboser");
    publisher.bind(endpoint);
    zmq::socket_t first = openSocket(zmq::socket_type::sub);
    zmq::socket_t second = openSocket(zmq::socket_type::sub);
    first.connect(endpoint);
    second.connect(endpoint);
    first.set(zmq::sockopt::subscribe, "t");
    second.set(zmq::sockopt::subscribe, "t");
    REQUIRE(waitForSubscription(publisher, true, "t"));
    REQUIRE(waitForSubscription(publisher, true, "t"));

    // both unsubscriptions are shown, though the first leaves the topic wanted
    first.set(zmq::sockopt::unsubscribe, "t");
    REQUIRE(waitForSubscription(publisher, false, "t"));
    second.set(zmq::sockopt::unsubscribe, "t");
    REQUIRE(waitForSubscription(publisher, false, "t"));
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Unsubscribe stops the delivery of a topic",
                 "[ApiPubSub][testUnsubscribe]")
{
    // a subscriber for two topics
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("unsubscribe");
    publisher.bind(endpoint);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::subscribe, "a");
    subscriber.set(zmq::sockopt::subscribe, "b");
    subscriber.set(zmq::sockopt::subscribe, "end");
    subscriber.connect(endpoint);
    REQUIRE(waitForSubscriptions(publisher, true, {"a", "b", "end"}));
    REQUIRE(sendText(publisher, "a1"));
    REQUIRE(sendText(publisher, "b1"));
    REQUIRE(sendText(publisher, "end"));
    std::vector<std::string> texts;
    REQUIRE(collectUntil(subscriber, "end", texts));
    REQUIRE(texts == std::vector<std::string>({"a1", "b1"}));

    // after the unsubscription of a, only b arrives
    subscriber.set(zmq::sockopt::unsubscribe, "a");
    REQUIRE(waitForSubscription(publisher, false, "a"));
    REQUIRE(sendText(publisher, "a2"));
    REQUIRE(sendText(publisher, "b2"));
    REQUIRE(sendText(publisher, "end"));
    REQUIRE(collectUntil(subscriber, "end", texts));
    REQUIRE(texts == std::vector<std::string>({"b2"}));

    // a topic that was never subscribed is no error and sends nothing upstream, the next subscription comes first
    subscriber.set(zmq::sockopt::unsubscribe, "never");
    subscriber.set(zmq::sockopt::subscribe, "c");
    REQUIRE(waitForSubscription(publisher, true, "c"));
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Manual publisher applies the subscriptions that it decides on",
                 "[ApiPubSub][testManual]")
{
    // a manual publisher and a subscriber for a topic
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    publisher.set(zmq::sockopt::xpub_manual, true);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("manual");
    publisher.bind(endpoint);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::subscribe, "a");
    subscriber.connect(endpoint);
    REQUIRE(waitForSubscription(publisher, true, "a"));

    // until the publisher applies the subscription, nothing is sent to the subscriber
    REQUIRE(sendText(publisher, "a1"));
    REQUIRE(isIdle(subscriber));

    // the application of the subscription goes through the subscribe option
    publisher.set(zmq::sockopt::subscribe, "a");
    REQUIRE(sendText(publisher, "a2"));
    std::string text;
    REQUIRE(receiveText(subscriber, text));
    REQUIRE(text == "a2");
    REQUIRE(isIdle(subscriber));
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Welcome message reaches a subscriber that connects",
                 "[ApiPubSub][testWelcomeMessage]")
{
    // the publisher has a welcome message and the subscriber takes everything
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    publisher.set(zmq::sockopt::xpub_welcome_msg, "welcome");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("welcome");
    publisher.bind(endpoint);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::subscribe, "");
    subscriber.connect(endpoint);

    // the welcome message comes before anything that is published
    std::string text;
    REQUIRE(waitForSubscription(publisher, true, ""));
    REQUIRE(sendText(publisher, "first news"));
    REQUIRE(receiveText(subscriber, text));
    REQUIRE(text == "welcome");
    REQUIRE(receiveText(subscriber, text));
    REQUIRE(text == "first news");
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Publisher with the nodrop option reports a full queue instead of dropping",
                 "[ApiPubSub][testNoDrop]")
{
    // a subscriber that never reads, with tiny queues on both sides
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    publisher.set(zmq::sockopt::sndhwm, 1);
    publisher.set(zmq::sockopt::xpub_nodrop, true);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("nodrop");
    publisher.bind(endpoint);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::rcvhwm, 1);
    subscriber.set(zmq::sockopt::subscribe, "");
    subscriber.connect(endpoint);
    REQUIRE(waitForSubscription(publisher, true, ""));

    // with the option the send fails with EAGAIN once the queue is full
    size_t accepted = 0;
    int lastError = sendRaw(publisher, "message");
    while (lastError == 0 && accepted < FillLimit) {
        ++accepted;
        lastError = sendRaw(publisher, "message");
    }
    REQUIRE(lastError == EAGAIN);
    REQUIRE(accepted > static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Publisher drops what does not fit by default and every send succeeds",
                 "[ApiPubSub][testDrop]")
{
    // a subscriber that does not read while the publisher sends, with tiny queues on both sides
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    publisher.set(zmq::sockopt::sndhwm, 1);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("drop");
    publisher.bind(endpoint);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::rcvhwm, 1);
    subscriber.set(zmq::sockopt::subscribe, "");
    subscriber.connect(endpoint);
    REQUIRE(waitForSubscription(publisher, true, ""));

    // the sends never fail
    for (size_t index = 0; index < FillLimit; ++index) {
        REQUIRE(sendRaw(publisher, "message") == 0);
    }

    // the subscriber holds only what fitted into the queue, the rest was dropped
    size_t received = 0;
    zmq::message_t frame;
    while (subscriber.recv(frame, zmq::recv_flags::dontwait).has_value()) {
        ++received;
    }
    REQUIRE(received < FillLimit);
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Inverted matching delivers what the subscription does not match",
                 "[ApiPubSub][testInvertMatching]")
{
    // the publisher and the subscriber both invert, the subscriber for one topic
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    publisher.set(zmq::sockopt::invert_matching, true);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("invert");
    publisher.bind(endpoint);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    subscriber.set(zmq::sockopt::invert_matching, true);
    subscriber.set(zmq::sockopt::subscribe, "skip.");
    subscriber.connect(endpoint);
    REQUIRE(waitForSubscription(publisher, true, "skip."));

    // the subscriber gets everything that does not start with the topic
    REQUIRE(sendText(publisher, "skip.this"));
    REQUIRE(sendText(publisher, "keep.this"));
    REQUIRE(sendText(publisher, "skip."));
    REQUIRE(sendText(publisher, "other"));
    std::string text;
    REQUIRE(receiveText(subscriber, text));
    REQUIRE(text == "keep.this");
    REQUIRE(receiveText(subscriber, text));
    REQUIRE(text == "other");
    REQUIRE(isIdle(subscriber));
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Extended subscriber sends its subscriptions as messages",
                 "[ApiPubSub][testExtendedSubscriber]")
{
    // an extended subscriber and an extended publisher
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("extended");
    publisher.bind(endpoint);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::xsub);
    subscriber.connect(endpoint);

    // without a subscription message nothing is delivered
    REQUIRE(sendText(publisher, "a unheard"));

    // the subscription is a message with a one byte at the front
    REQUIRE(sendText(subscriber, getSubscriptionMessage(true, "a")));
    REQUIRE(waitForSubscription(publisher, true, "a"));
    REQUIRE(sendText(publisher, "a heard"));
    REQUIRE(sendText(publisher, "b unheard"));
    std::string text;
    REQUIRE(receiveText(subscriber, text));
    REQUIRE(text == "a heard");

    // the unsubscription is one with a zero byte, so the next message of the topic is not delivered
    REQUIRE(sendText(subscriber, getSubscriptionMessage(false, "a")));
    REQUIRE(waitForSubscription(publisher, false, "a"));
    REQUIRE(sendText(subscriber, getSubscriptionMessage(true, "b")));
    REQUIRE(waitForSubscription(publisher, true, "b"));
    REQUIRE(sendText(publisher, "a again"));
    REQUIRE(sendText(publisher, "b heard"));
    REQUIRE(receiveText(subscriber, text));
    REQUIRE(text == "b heard");
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Publisher cannot receive and subscriber cannot send",
                 "[ApiPubSub][testDirections]")
{
    // the plain sockets of the pattern are one-way
    zmq::socket_t publisher = openSocket(zmq::socket_type::pub);
    zmq::socket_t subscriber = openSocket(zmq::socket_type::sub);
    REQUIRE(receiveRaw(publisher) == ENOTSUP);
    REQUIRE(sendRaw(subscriber, "no") == ENOTSUP);

    // a publisher without subscribers sends and drops, without blocking
    REQUIRE(sendRaw(publisher, "nobody listens") == 0);
}

TEST_CASE_METHOD(TestApiPubSub,
                 "Socket type constants open the sockets of their types",
                 "[ApiPubSub][testTypeConstants]")
{
    // the numbers of the C API and the enum of cppzmq name the same types
    REQUIRE(static_cast<int>(zmq::socket_type::pub) == ZMQ_PUB);
    REQUIRE(static_cast<int>(zmq::socket_type::sub) == ZMQ_SUB);
    REQUIRE(static_cast<int>(zmq::socket_type::xpub) == ZMQ_XPUB);
    REQUIRE(static_cast<int>(zmq::socket_type::xsub) == ZMQ_XSUB);
    {
        // a publisher from the number
        zmq::socket_t socket(*context, ZMQ_PUB);
        socket.set(zmq::sockopt::linger, 0);
        REQUIRE(socket.get(zmq::sockopt::socket_type) == zmq::socket_type::pub);
    }
    {
        // a subscriber from the number
        zmq::socket_t socket(*context, ZMQ_SUB);
        socket.set(zmq::sockopt::linger, 0);
        REQUIRE(socket.get(zmq::sockopt::socket_type) == zmq::socket_type::sub);
    }
    {
        // an extended publisher from the number
        zmq::socket_t socket(*context, ZMQ_XPUB);
        socket.set(zmq::sockopt::linger, 0);
        REQUIRE(socket.get(zmq::sockopt::socket_type) == zmq::socket_type::xpub);
    }
    {
        // an extended subscriber from the number
        zmq::socket_t socket(*context, ZMQ_XSUB);
        socket.set(zmq::sockopt::linger, 0);
        REQUIRE(socket.get(zmq::sockopt::socket_type) == zmq::socket_type::xsub);
    }
}
