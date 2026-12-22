#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../tests/TestSupport.h"

using namespace netcom;

class TestDraftSubscriptions
{
public:
    /*
     * Draft subscription test fixture: topics count, verbose cancels, only first subscribe, manual last value.
     */
    TestDraftSubscriptions() = default;
    ~TestDraftSubscriptions() = default;

    /*
     * Open a socket that closes without waiting and gives up a receive after the receive timeout.
     */
    [[nodiscard]] zmq::socket_t openSocket(const zmq::socket_type socketType)
    {
        // the socket never waits for unsent messages at close
        zmq::socket_t socket(context, socketType);
        socket.set(zmq::sockopt::linger, 0);
        socket.set(zmq::sockopt::rcvtimeo, static_cast<int>(ReceiveTimeout.count()));
        return socket;
    }

    /*
     * Get ZMQ_TOPICS_COUNT of an XPUB or an XSUB, -1 when libzmq refuses the read.
     */
    [[nodiscard]] static int getTopicsCount(zmq::socket_t &socket)
    {
        // read the count through the C API, cppzmq 4.11.0 has no wrapper of it
        int topicsCount = 0;
        size_t topicsCountSize = sizeof(topicsCount);
        if (zmq_getsockopt(socket.handle(), ZMQ_TOPICS_COUNT, &topicsCount, &topicsCountSize) != 0) {
            return -1;
        }
        return topicsCount;
    }

    /*
     * Read every message that waits on the socket within the silence timeout, each as its frames in hexadecimal.
     */
    [[nodiscard]] static std::vector<std::string> readMessages(zmq::socket_t &socket)
    {
        // a message is its frames separated by a slash, each byte as two hexadecimal digits
        socket.set(zmq::sockopt::rcvtimeo, static_cast<int>(SilenceTimeout.count()));
        std::vector<std::string> messages;
        zmq::message_t frame;
        std::string text;
        while (socket.recv(frame).has_value()) {
            text += (text.empty() ? "" : "/") + getHexText(frame);
            if (!frame.more()) {
                messages.push_back(text);
                text.clear();
            }
        }
        socket.set(zmq::sockopt::rcvtimeo, static_cast<int>(ReceiveTimeout.count()));
        return messages;
    }

    /*
     * Get the bytes of a frame as two hexadecimal digits each, separated by spaces.
     */
    [[nodiscard]] static std::string getHexText(const zmq::message_t &frame)
    {
        // write the digits of every byte
        static constexpr std::string_view digits = "0123456789abcdef";
        std::string text;
        const uint8_t *data = frame.data<uint8_t>();
        for (size_t index = 0; index < frame.size(); ++index) {
            text += (index == 0 ? "" : " ");
            text += digits[static_cast<size_t>(data[index] >> 4)];
            text += digits[static_cast<size_t>(data[index] & 0x0F)];
        }
        return text;
    }

    /*
     * Get a subscription frame: the flag byte, 1 to subscribe and 0 to cancel, then the prefix.
     */
    [[nodiscard]] static std::string getSubscription(const uint8_t flag, const std::string &prefix)
    {
        // the flag comes first
        return std::string(1, static_cast<char>(flag)) + prefix;
    }

    /*
     * Send a message of text frames.
     */
    static void sendTexts(zmq::socket_t &socket, const std::vector<std::string> &texts)
    {
        // every frame but the last one carries the more flag
        for (size_t index = 0; index < texts.size(); ++index) {
            const zmq::send_flags sendFlags = index + 1 < texts.size() ? zmq::send_flags::sndmore
                                                                       : zmq::send_flags::none;
            REQUIRE(socket.send(zmq::buffer(texts.at(index)), sendFlags).has_value());
        }
    }

    /*
     * Count the messages that wait on a SUB within the silence timeout.
     */
    [[nodiscard]] static size_t countMessages(zmq::socket_t &socket)
    {
        // every message counts once, whatever its frames
        return readMessages(socket).size();
    }

    // delete copy and move operators
    TestDraftSubscriptions(const TestDraftSubscriptions &other) = delete;
    TestDraftSubscriptions &operator=(const TestDraftSubscriptions &other) = delete;
    TestDraftSubscriptions(TestDraftSubscriptions &&other) noexcept = delete;
    TestDraftSubscriptions &operator=(TestDraftSubscriptions &&other) noexcept = delete;

protected:
    static constexpr std::chrono::milliseconds ReceiveTimeout = std::chrono::milliseconds(2000);
    static constexpr std::chrono::milliseconds SilenceTimeout = std::chrono::milliseconds(200);
    static constexpr std::chrono::milliseconds SettleTime = std::chrono::milliseconds(100);

    zmq::context_t context; // context of the sockets
};

TEST_CASE_METHOD(TestDraftSubscriptions,
                 "Topics count of an XPUB counts prefixes after ZMQ_EVENTS, not subscribers",
                 "[DraftSubscriptions][testTopicsCount]")
{
    // three subscribers of a, b and a
    zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
    publisher.bind(TestSupport::getUniqueInprocEndpoint("topics"));
    const std::string endpoint = publisher.get(zmq::sockopt::last_endpoint);
    const std::vector<std::string> prefixes = {"a", "b", "a"};
    std::vector<zmq::socket_t> subscribers;
    for (size_t index = 0; index < prefixes.size(); ++index) {
        subscribers.push_back(openSocket(zmq::socket_type::sub));
        subscribers.back().connect(endpoint);
        subscribers.back().set(zmq::sockopt::subscribe, prefixes.at(index));
    }
    std::this_thread::sleep_for(SettleTime);

    // the XPUB has not read its pipes yet, ZMQ_EVENTS processes them
    REQUIRE(getTopicsCount(publisher) == 0);
    REQUIRE((publisher.get(zmq::sockopt::events) & ZMQ_POLLOUT) == ZMQ_POLLOUT);
    REQUIRE(getTopicsCount(publisher) == 2);

    // one cancel of a leaves the other subscriber of a
    subscribers.at(0).set(zmq::sockopt::unsubscribe, "a");
    std::this_thread::sleep_for(SettleTime);
    REQUIRE((publisher.get(zmq::sockopt::events) & ZMQ_POLLOUT) == ZMQ_POLLOUT);
    REQUIRE(getTopicsCount(publisher) == 2);

    // a SUB counts its own subscriptions, a PUB is an XPUB inside libzmq, a DEALER refuses the option
    REQUIRE(getTopicsCount(subscribers.at(1)) == 1);
    zmq::socket_t plainPublisher = openSocket(zmq::socket_type::pub);
    REQUIRE(getTopicsCount(plainPublisher) == 0);
    zmq::socket_t dealer = openSocket(zmq::socket_type::dealer);
    REQUIRE(getTopicsCount(dealer) == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(TestDraftSubscriptions,
                 "Verbose unsubscribe of an XSUB passes every cancel upstream",
                 "[DraftSubscriptions][testVerboseUnsubscribe]")
{
    for (int verbose = 0; verbose <= 1; ++verbose) {
        // the upstream reports every subscription and every cancel
        zmq::socket_t upstream = openSocket(zmq::socket_type::xpub);
        REQUIRE(TestSupport::setIntegerOption(upstream.handle(), ZMQ_XPUB_VERBOSER, 1));
        upstream.bind(TestSupport::getUniqueInprocEndpoint("verbose.upstream"));

        // a proxy XSUB passes two subscriptions and two cancels of x
        zmq::socket_t proxy = openSocket(zmq::socket_type::xsub);
        REQUIRE(
            TestSupport::setIntegerOption(proxy.handle(), ZMQ_XSUB_VERBOSE_UNSUBSCRIBE, verbose));
        proxy.connect(upstream.get(zmq::sockopt::last_endpoint));
        sendTexts(proxy, {getSubscription(1, "x")});
        sendTexts(proxy, {getSubscription(1, "x")});
        sendTexts(proxy, {getSubscription(0, "x")});
        sendTexts(proxy, {getSubscription(0, "x")});

        // only the last cancel goes up without the option, both with it
        const std::vector<std::string> expected = verbose == 0
                                                      ? std::vector<std::string>(
                                                            {"01 78", "01 78", "00 78"})
                                                      : std::vector<std::string>(
                                                            {"01 78", "01 78", "00 78", "00 78"});
        REQUIRE(readMessages(upstream) == expected);
    }
}

TEST_CASE_METHOD(
    TestDraftSubscriptions,
    "Only first subscribe processes a message that starts with a subscription as a whole",
    "[DraftSubscriptions][testOnlyFirstSubscribe]")
{
    for (int onlyFirst = 0; onlyFirst <= 1; ++onlyFirst) {
        // an XSUB reads subscriptions from the messages that its owner sends, the option cannot be read back
        zmq::socket_t subscriber = openSocket(zmq::socket_type::xsub);
        subscriber.set(zmq::sockopt::only_first_subscribe, onlyFirst);
        int readValue = 0;
        size_t readValueSize = sizeof(readValue);
        REQUIRE(
            zmq_getsockopt(subscriber.handle(), ZMQ_ONLY_FIRST_SUBSCRIBE, &readValue, &readValueSize)
            == -1);
        REQUIRE(zmq_errno() == EINVAL);
        sendTexts(subscriber, {getSubscription(1, "a"), getSubscription(1, "b")});
        REQUIRE(getTopicsCount(subscriber) == 2);

        // a first part that is no subscription decides for the rest of the message
        zmq::socket_t other = openSocket(zmq::socket_type::xsub);
        REQUIRE(TestSupport::setIntegerOption(other.handle(), ZMQ_ONLY_FIRST_SUBSCRIBE, onlyFirst));
        sendTexts(other, {std::string("hi"), getSubscription(1, "b")});
        REQUIRE(getTopicsCount(other) == (onlyFirst == 0 ? 1 : 0));

        // an XPUB reads the same frames from a subscriber the same way
        zmq::socket_t publisher = openSocket(zmq::socket_type::xpub);
        REQUIRE(
            TestSupport::setIntegerOption(publisher.handle(), ZMQ_ONLY_FIRST_SUBSCRIBE, onlyFirst));
        publisher.bind(TestSupport::getUniqueInprocEndpoint("only-first"));
        zmq::socket_t sender = openSocket(zmq::socket_type::xsub);
        sender.connect(publisher.get(zmq::sockopt::last_endpoint));
        sendTexts(sender, {getSubscription(1, "a"), getSubscription(1, "b")});
        sendTexts(sender, {std::string("hi"), getSubscription(1, "c")});
        std::this_thread::sleep_for(SettleTime);
        REQUIRE((publisher.get(zmq::sockopt::events) & ZMQ_POLLOUT) == ZMQ_POLLOUT);
        REQUIRE(getTopicsCount(publisher) == (onlyFirst == 0 ? 3 : 2));
    }
}

TEST_CASE_METHOD(TestDraftSubscriptions,
                 "Manual last value sends the next message after a read to that subscriber only",
                 "[DraftSubscriptions][testManualLastValue]")
{
    // an XPUB in the last value mode with one subscriber of t
    zmq::socket_t cache = openSocket(zmq::socket_type::xpub);
    cache.set(zmq::sockopt::xpub_manual_last_value, 1);
    cache.bind(TestSupport::getUniqueInprocEndpoint("last-value"));
    const std::string endpoint = cache.get(zmq::sockopt::last_endpoint);
    zmq::socket_t first = openSocket(zmq::socket_type::sub);
    first.connect(endpoint);
    first.set(zmq::sockopt::subscribe, "t");
    zmq::message_t subscription;
    REQUIRE(cache.recv(subscription).has_value());
    cache.set(zmq::sockopt::subscribe, "t");

    // a second subscriber of t gets the first replay alone, the second replay reaches both
    zmq::socket_t second = openSocket(zmq::socket_type::sub);
    second.connect(endpoint);
    second.set(zmq::sockopt::subscribe, "t");
    REQUIRE(cache.recv(subscription).has_value());
    cache.set(zmq::sockopt::subscribe, "t");
    sendTexts(cache, {"t1"});
    sendTexts(cache, {"t2"});
    REQUIRE(countMessages(second) == static_cast<size_t>(2));
    REQUIRE(countMessages(first) == static_cast<size_t>(1));

    // a subscriber of x is read and no replay follows: the next publication of t reaches nobody
    zmq::socket_t third = openSocket(zmq::socket_type::sub);
    third.connect(endpoint);
    third.set(zmq::sockopt::subscribe, "x");
    REQUIRE(cache.recv(subscription).has_value());
    cache.set(zmq::sockopt::subscribe, "x");
    sendTexts(cache, {"t3"});
    sendTexts(cache, {"t4"});
    REQUIRE(countMessages(first) == static_cast<size_t>(1));
    REQUIRE(countMessages(second) == static_cast<size_t>(1));

    // a plain manual XPUB loses nothing after the same read
    REQUIRE(TestSupport::setIntegerOption(cache.handle(), ZMQ_XPUB_MANUAL_LAST_VALUE, 0));
    cache.set(zmq::sockopt::xpub_manual, 1);
    third.set(zmq::sockopt::unsubscribe, "x");
    REQUIRE(cache.recv(subscription).has_value());
    cache.set(zmq::sockopt::unsubscribe, "x");
    sendTexts(cache, {"t5"});
    REQUIRE(countMessages(first) == static_cast<size_t>(1));
    REQUIRE(countMessages(second) == static_cast<size_t>(1));
}
