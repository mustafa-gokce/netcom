#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"

/*
 * Parse the arguments outside the options and get false with the reason on any error.
 */
[[nodiscard]] bool parseArguments(const std::vector<std::string> &arguments,
                                  uint32_t maximumSubscriberCount,
                                  uint32_t &subscriberCount,
                                  std::string &reason);

/*
 * Set the linger and the receive timeout of a socket, so no context termination and no receive waits forever.
 */
void applyOptions(zmq::socket_t &socket, std::chrono::milliseconds receiveTimeout);

/*
 * Bind a socket to an endpoint through the C API, get false when libzmq refuses it.
 */
[[nodiscard]] bool bindEndpoint(zmq::socket_t &socket, const std::string &endpoint);

/*
 * Connect a socket to an endpoint through the C API, get false when libzmq refuses it.
 */
[[nodiscard]] bool connectEndpoint(zmq::socket_t &socket, const std::string &endpoint);

/*
 * Publish a text as one message, get false when libzmq reports an empty result.
 */
[[nodiscard]] bool publishText(zmq::socket_t &publisher, const std::string &text);

/*
 * Receive a message as bytes within the receive timeout of the socket, get false for none.
 */
[[nodiscard]] bool receiveBytes(zmq::socket_t &socket, std::string &bytes);

/*
 * Print a yes or no line and get the answer, so the program can check it.
 */
[[nodiscard]] bool printAnswer(const std::string &question, bool answer);

/*
 * Print a subscription message of an XPUB socket as hex and in words.
 */
void printSubscriptionMessage(const std::string &bytes);

/*
 * Get whether a subscription message is a subscription, which is the byte 1 and then the prefix.
 */
[[nodiscard]] bool isSubscription(const std::string &bytes, std::string_view prefix);

/*
 * Get whether a subscription message is an unsubscription, which is the byte 0 and then the prefix.
 */
[[nodiscard]] bool isUnsubscription(const std::string &bytes, std::string_view prefix);

/*
 * Add subscribers until there are as many as the count, each subscribes to the prefix and connects.
 */
[[nodiscard]] bool addSubscribers(zmq::context_t &context,
                                  const std::string &endpoint,
                                  std::string_view prefix,
                                  size_t subscriberCount,
                                  std::vector<zmq::socket_t> &subscribers);

/*
 * Subscribe several subscribers to one prefix and see that a default XPUB reports only the first.
 */
[[nodiscard]] bool checkFirstSubscription(zmq::context_t &context, size_t subscriberCount);

/*
 * Publish only after the publisher has seen the subscription of every subscriber.
 * Then every subscriber receives every update.
 */
[[nodiscard]] bool checkSynchronizedStart(zmq::context_t &context, size_t subscriberCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_10_xpub_sync_start", "");
    commandLine.setArguments("[subscribers COUNT]", 0, 2);
    commandLine.addNote(
        "subscribers COUNT sets the number of subscribers, the publisher waits for each.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // settings of the example
    static constexpr uint32_t defaultSubscriberCount = 3;
    static constexpr uint32_t maximumSubscriberCount = 16;

    // the arguments outside the options must be valid
    uint32_t subscriberCount = defaultSubscriberCount;
    std::string reason;
    if (!parseArguments(commandLine.getArguments(),
                        maximumSubscriberCount,
                        subscriberCount,
                        reason)) {
        return commandLine.refuse(reason);
    }

    // run the checks, the context is declared before the sockets that the checks create
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    const bool firstChecked = checkFirstSubscription(context, subscriberCount);
    const bool synchronizedChecked = checkSynchronizedStart(context, subscriberCount);

    // expose whether every check ended as expected
    return firstChecked && synchronizedChecked ? 0 : 1;
}

bool parseArguments(const std::vector<std::string> &arguments,
                    const uint32_t maximumSubscriberCount,
                    uint32_t &subscriberCount,
                    std::string &reason)
{
    using namespace netcom;

    // no arguments keep the default
    if (arguments.empty()) {
        return true;
    }

    // the only option is the subscriber count
    if (arguments.size() != 2 || arguments.at(0) != "subscribers") {
        reason = "expected no argument or subscribers COUNT";
        return false;
    }

    // subscriber count must be a number in range
    uint32_t parsedCount = 0;
    if (!Utils::parseUint32(arguments.at(1), parsedCount) || parsedCount < 1
        || parsedCount > maximumSubscriberCount) {
        reason = "the subscriber count must be a number from 1 to "
                 + std::to_string(maximumSubscriberCount);
        return false;
    }

    // set the subscriber count
    subscriberCount = parsedCount;

    // arguments parsed successfully
    return true;
}

void applyOptions(zmq::socket_t &socket, const std::chrono::milliseconds receiveTimeout)
{
    // set the linger of Settings and the receive timeout
    socket.set(zmq::sockopt::linger,
               static_cast<int>(netcom::Settings::SOCKET_LINGER_TIMEOUT_MSEC.count()));
    socket.set(zmq::sockopt::rcvtimeo, static_cast<int>(receiveTimeout.count()));
}

bool bindEndpoint(zmq::socket_t &socket, const std::string &endpoint)
{
    // endpoint must be bound
    if (zmq_bind(socket.handle(), endpoint.c_str()) == -1) {
        netcom::Utils::logWarning("zmq_bind " + endpoint + " failed with "
                                  + zmq_strerror(zmq_errno()));
        return false;
    }

    // endpoint bound successfully
    return true;
}

bool connectEndpoint(zmq::socket_t &socket, const std::string &endpoint)
{
    // endpoint must be connected
    if (zmq_connect(socket.handle(), endpoint.c_str()) == -1) {
        netcom::Utils::logWarning("zmq_connect " + endpoint + " failed with "
                                  + zmq_strerror(zmq_errno()));
        return false;
    }

    // endpoint connected successfully
    return true;
}

bool publishText(zmq::socket_t &publisher, const std::string &text)
{
    // message must be accepted, a publisher accepts it even when nobody wants it
    const zmq::send_result_t sentSize = publisher.send(zmq::buffer(text), zmq::send_flags::none);
    if (!sentSize.has_value()) {
        netcom::Utils::logWarning("The send returned an empty result");
        return false;
    }

    // text published successfully
    return true;
}

bool receiveBytes(zmq::socket_t &socket, std::string &bytes)
{
    // message must arrive before the receive timeout of the socket
    zmq::message_t message;
    const zmq::recv_result_t receivedSize = socket.recv(message, zmq::recv_flags::none);
    if (!receivedSize.has_value()) {
        return false;
    }

    // set the bytes
    bytes = message.to_string();

    // bytes received successfully
    return true;
}

bool printAnswer(const std::string &question, const bool answer)
{
    // print the answer
    netcom::Utils::printLine(question + ": " + (answer ? "yes" : "no"));

    // expose the answer
    return answer;
}

void printSubscriptionMessage(const std::string &bytes)
{
    using namespace netcom;

    // an empty message has no meaning here
    if (bytes.empty()) {
        Utils::printLine("subscription message: empty");
        return;
    }

    // print the bytes as hex and the first byte as the kind of the message
    const std::string hexText = Utils::getHexText(reinterpret_cast<const uint8_t *>(bytes.data()),
                                                  bytes.size());
    const std::string kindText = bytes.front() == 1 ? "subscribe to" : "unsubscribe from";
    Utils::printLine("subscription message " + hexText + ": " + kindText + " the prefix \""
                     + bytes.substr(1) + "\"");
}

bool isSubscription(const std::string &bytes, const std::string_view prefix)
{
    // expose whether the message is the byte 1 and the prefix
    return !bytes.empty() && bytes.front() == 1 && bytes.substr(1) == prefix;
}

bool isUnsubscription(const std::string &bytes, const std::string_view prefix)
{
    // expose whether the message is the byte 0 and the prefix
    return !bytes.empty() && bytes.front() == 0 && bytes.substr(1) == prefix;
}

bool addSubscribers(zmq::context_t &context,
                    const std::string &endpoint,
                    const std::string_view prefix,
                    const size_t subscriberCount,
                    std::vector<zmq::socket_t> &subscribers)
{
    // add subscribers until the count is reached
    while (subscribers.size() < subscriberCount) {
        // subscribe to the prefix before the connect
        subscribers.emplace_back(context, zmq::socket_type::sub);
        applyOptions(subscribers.back(), netcom::Settings::REQUEST_TIMEOUT_MSEC);
        subscribers.back().set(zmq::sockopt::subscribe, std::string(prefix));
        if (!connectEndpoint(subscribers.back(), endpoint)) {
            return false;
        }
    }

    // subscribers added successfully
    return true;
}

bool checkFirstSubscription(zmq::context_t &context, const size_t subscriberCount)
{
    using namespace netcom;

    // bind a default XPUB socket, which reports a subscription only when its prefix is new
    zmq::socket_t publisher(context, zmq::socket_type::xpub);
    applyOptions(publisher, Settings::POLL_PERIOD_MSEC);
    static constexpr std::string_view endpointName = "xpub-first";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (!bindEndpoint(publisher, endpoint)) {
        return false;
    }

    // every subscriber subscribes to the same prefix
    static constexpr std::string_view prefix = "news";
    std::vector<zmq::socket_t> subscribers;
    if (!addSubscribers(context, endpoint, prefix, subscriberCount, subscribers)) {
        return false;
    }
    Utils::printLine("subscriber count " + std::to_string(subscriberCount)
                     + ", all subscribed to the same prefix");

    // the publisher receives one subscription message, however many subscribers there are
    std::string firstMessage;
    const bool received = receiveBytes(publisher, firstMessage);
    if (received) {
        printSubscriptionMessage(firstMessage);
    }
    std::string secondMessage;
    const bool oneOnly = !receiveBytes(publisher, secondMessage);
    return printAnswer("the publisher saw one subscription message for the shared prefix",
                       received && isSubscription(firstMessage, prefix) && oneOnly);
}

bool checkSynchronizedStart(zmq::context_t &context, const size_t subscriberCount)
{
    using namespace netcom;

    // bind an XPUB socket that reports every subscription and unsubscription, repeated ones too
    zmq::socket_t publisher(context, zmq::socket_type::xpub);
    applyOptions(publisher, Settings::REQUEST_TIMEOUT_MSEC);
    publisher.set(zmq::sockopt::xpub_verboser, 1);
    static constexpr std::string_view endpointName = "xpub-synchronized";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (!bindEndpoint(publisher, endpoint)) {
        return false;
    }

    // the subscribers subscribe and connect, the publisher has not published anything yet
    static constexpr std::string_view prefix = "news";
    std::vector<zmq::socket_t> subscribers;
    if (!addSubscribers(context, endpoint, prefix, subscriberCount, subscribers)) {
        return false;
    }

    // the publisher waits for one subscription message per subscriber, which needs no sleep
    size_t subscriptionCount = 0;
    while (subscriptionCount < subscriberCount) {
        // subscription message must arrive before the receive timeout
        std::string message;
        if (!receiveBytes(publisher, message) || !isSubscription(message, prefix)) {
            Utils::logWarning("The publisher did not receive a subscription in time");
            return false;
        }
        ++subscriptionCount;
    }
    const bool allSubscribed
        = printAnswer("the publisher received a subscription message from every subscriber",
                      subscriptionCount == subscriberCount);

    // now every subscription is active, so nothing is lost
    static constexpr size_t updateCount = 3;
    for (size_t update = 1; update <= updateCount; ++update) {
        // publish the update with its number
        if (!publishText(publisher, std::string(prefix) + " " + std::to_string(update))) {
            return false;
        }
    }
    const std::string lastUpdate = std::string(prefix) + " " + std::to_string(updateCount);
    const auto receiveUpdates = [&lastUpdate](zmq::socket_t &subscriber) {
        // receive every update, the last one must be the last update that was published
        size_t receivedCount = 0;
        std::string text;
        std::string lastText;
        while (receivedCount < updateCount && receiveBytes(subscriber, text)) {
            lastText = text;
            ++receivedCount;
        }
        return receivedCount == updateCount && lastText == lastUpdate;
    };
    const bool allReceived = std::all_of(subscribers.begin(), subscribers.end(), receiveUpdates);
    const bool receivedChecked = printAnswer("every subscriber received all "
                                                 + std::to_string(updateCount) + " updates",
                                             allReceived);

    // an unsubscription is a message to the publisher as well, it starts with the byte 0
    subscribers.back().set(zmq::sockopt::unsubscribe, std::string(prefix));
    std::string unsubscribeMessage;
    const bool unsubscribeReceived = receiveBytes(publisher, unsubscribeMessage);
    if (unsubscribeReceived) {
        printSubscriptionMessage(unsubscribeMessage);
    }
    const bool unsubscribeChecked = printAnswer("the publisher saw the unsubscription",
                                                unsubscribeReceived
                                                    && isUnsubscription(unsubscribeMessage, prefix));
    return allSubscribed && receivedChecked && unsubscribeChecked;
}
