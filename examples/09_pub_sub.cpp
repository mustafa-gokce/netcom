#include <algorithm>
#include <chrono>
#include <cstddef>
#include <iterator>
#include <numeric>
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
 * Set the linger and the receive timeout of a socket, so no context termination and no receive waits forever.
 */
void applyOptions(zmq::socket_t &socket, std::chrono::milliseconds receiveTimeout);

/*
 * Set the receive timeout of every subscriber.
 */
void setReceiveTimeout(std::vector<zmq::socket_t> &subscribers,
                       std::chrono::milliseconds receiveTimeout);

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
 * Receive a message as a text within the receive timeout of the socket, get false for none.
 */
[[nodiscard]] bool receiveText(zmq::socket_t &socket, std::string &text);

/*
 * Print a yes or no line and get the answer, so the program can check it.
 */
[[nodiscard]] bool printAnswer(const std::string &question, bool answer);

/*
 * Get the texts joined with a semicolon and a space, none for an empty list.
 */
[[nodiscard]] std::string getJoinedText(const std::vector<std::string> &texts);

/*
 * Publish probes until every subscriber has received one, so every subscription has arrived.
 */
[[nodiscard]] bool synchronizeSubscribers(zmq::socket_t &publisher,
                                          std::vector<zmq::socket_t> &subscribers);

/*
 * Collect what a subscriber received before the end marker, get false when no marker comes.
 */
[[nodiscard]] bool collectUntilMarker(zmq::socket_t &subscriber, std::vector<std::string> &texts);

/*
 * Publish weather updates to subscribers with different prefixes and see who receives what.
 */
[[nodiscard]] bool checkTopics(zmq::context_t &context);

/*
 * Join a subscriber after the first updates and see that it misses them.
 */
[[nodiscard]] bool checkLateJoiner(zmq::context_t &context);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_09_pub_sub", "");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // run the checks, the context is declared before the sockets that the checks create
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    const bool topicsChecked = checkTopics(context);
    const bool lateJoinerChecked = checkLateJoiner(context);

    // expose whether every check ended as expected
    return topicsChecked && lateJoinerChecked ? 0 : 1;
}

void applyOptions(zmq::socket_t &socket, const std::chrono::milliseconds receiveTimeout)
{
    // set the linger of Settings and the receive timeout
    socket.set(zmq::sockopt::linger,
               static_cast<int>(netcom::Settings::SOCKET_LINGER_TIMEOUT_MSEC.count()));
    socket.set(zmq::sockopt::rcvtimeo, static_cast<int>(receiveTimeout.count()));
}

void setReceiveTimeout(std::vector<zmq::socket_t> &subscribers,
                       const std::chrono::milliseconds receiveTimeout)
{
    // set the receive timeout of every subscriber
    std::for_each(subscribers.begin(),
                  subscribers.end(),
                  [receiveTimeout](zmq::socket_t &subscriber) {
                      subscriber.set(zmq::sockopt::rcvtimeo,
                                     static_cast<int>(receiveTimeout.count()));
                  });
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

bool receiveText(zmq::socket_t &socket, std::string &text)
{
    // message must arrive before the receive timeout of the socket
    zmq::message_t message;
    const zmq::recv_result_t receivedSize = socket.recv(message, zmq::recv_flags::none);
    if (!receivedSize.has_value()) {
        return false;
    }

    // set the text
    text = message.to_string();

    // text received successfully
    return true;
}

bool printAnswer(const std::string &question, const bool answer)
{
    // print the answer
    netcom::Utils::printLine(question + ": " + (answer ? "yes" : "no"));

    // expose the answer
    return answer;
}

std::string getJoinedText(const std::vector<std::string> &texts)
{
    // an empty list is none
    if (texts.empty()) {
        return "none";
    }

    // join every further text to the first one
    const auto joinText = [](const std::string &joinedText, const std::string &text) {
        // add the separator and the text
        return joinedText + "; " + text;
    };
    return std::accumulate(std::next(texts.cbegin()), texts.cend(), texts.front(), joinText);
}

bool synchronizeSubscribers(zmq::socket_t &publisher, std::vector<zmq::socket_t> &subscribers)
{
    using namespace netcom;

    // let a receive wait only a short probe period, a probe that is not there yet comes again
    static constexpr std::chrono::milliseconds probePeriod = std::chrono::milliseconds(10);
    setReceiveTimeout(subscribers, probePeriod);

    // publish one probe per round and let every subscriber that has none yet try to receive it
    std::vector<bool> readyFlags(subscribers.size(), false);
    size_t readyCount = 0;
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                           + Settings::REQUEST_TIMEOUT_MSEC;
    while (readyCount < subscribers.size() && std::chrono::steady_clock::now() < deadline) {
        // probe must be published
        if (!publishText(publisher, "probe")) {
            return false;
        }

        // mark every subscriber that receives a probe, the index pairs a subscriber with its flag
        for (size_t index = 0; index < subscribers.size(); ++index) {
            std::string text;
            if (!readyFlags.at(index) && receiveText(subscribers.at(index), text)) {
                readyFlags.at(index) = true;
                ++readyCount;
            }
        }
    }

    // give the subscribers the receive timeout of Settings back
    setReceiveTimeout(subscribers, Settings::REQUEST_TIMEOUT_MSEC);

    // every subscriber must have received a probe
    if (readyCount != subscribers.size()) {
        Utils::logWarning("A subscription did not reach the publisher in time");
        return false;
    }

    // synchronized successfully, the probes that are still queued are read by collectUntilMarker
    return true;
}

bool collectUntilMarker(zmq::socket_t &subscriber, std::vector<std::string> &texts)
{
    // read until the end marker, the probes before the first update are not updates
    texts.clear();
    std::string text;
    while (receiveText(subscriber, text)) {
        // end marker ends the collection
        if (text == "probe end") {
            return true;
        }

        // keep every update, a probe is no update
        if (text != "probe") {
            texts.push_back(text);
        }
    }

    // the marker did not come
    netcom::Utils::logWarning("The end marker did not arrive");
    return false;
}

bool checkTopics(zmq::context_t &context)
{
    using namespace netcom;

    // bind the publisher, nobody subscribes yet
    zmq::socket_t publisher(context, zmq::socket_type::pub);
    applyOptions(publisher, Settings::REQUEST_TIMEOUT_MSEC);
    static constexpr std::string_view endpointName = "pub-sub-topics";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (!bindEndpoint(publisher, endpoint)) {
        return false;
    }

    // a message without a subscriber is dropped by the publisher, and the send still succeeds
    const bool droppedChecked
        = printAnswer("publish without a subscriber succeeds and drops the message",
                      publishText(publisher, "weather.london lost"));

    // three subscribers with their prefixes also take the probes, a fourth subscribes to nothing
    std::vector<zmq::socket_t> subscribers;
    std::vector<std::string> prefixes;
    prefixes.emplace_back("weather.london");
    prefixes.emplace_back("weather.");
    prefixes.emplace_back("");
    const auto addSubscriber = [&context, &endpoint, &subscribers](const std::string &prefix) {
        // subscribe to the prefix and to the probes, then connect
        subscribers.emplace_back(context, zmq::socket_type::sub);
        applyOptions(subscribers.back(), Settings::REQUEST_TIMEOUT_MSEC);
        subscribers.back().set(zmq::sockopt::subscribe, prefix);
        subscribers.back().set(zmq::sockopt::subscribe, "probe");
        return connectEndpoint(subscribers.back(), endpoint);
    };
    if (!std::all_of(prefixes.cbegin(), prefixes.cend(), addSubscriber)) {
        return false;
    }
    zmq::socket_t silentSubscriber(context, zmq::socket_type::sub);
    applyOptions(silentSubscriber, Settings::POLL_PERIOD_MSEC);
    if (!connectEndpoint(silentSubscriber, endpoint)) {
        return false;
    }
    Utils::printLine("subscribers: \"weather.london\", \"weather.\", \"\" (everything) and none");

    // wait until the publisher knows every subscription, then publish the updates
    if (!synchronizeSubscribers(publisher, subscribers)) {
        return false;
    }
    const bool published = publishText(publisher, "weather.london rain")
                           && publishText(publisher, "weather.paris sun")
                           && publishText(publisher, "weather.london.heathrow fog")
                           && publishText(publisher, "sports.football 2-1")
                           && publishText(publisher, "probe end");

    // every subscriber collects what its prefixes let through, in the order of the publisher
    std::vector<std::string> londonTexts;
    std::vector<std::string> weatherTexts;
    std::vector<std::string> everythingTexts;
    const bool collected = published && collectUntilMarker(subscribers.at(0), londonTexts)
                           && collectUntilMarker(subscribers.at(1), weatherTexts)
                           && collectUntilMarker(subscribers.at(2), everythingTexts);
    Utils::printLine("prefix \"weather.london\" received: " + getJoinedText(londonTexts));
    Utils::printLine("prefix \"weather.\" received: " + getJoinedText(weatherTexts));
    Utils::printLine("prefix \"\" received: " + getJoinedText(everythingTexts));
    const bool londonChecked = printAnswer("a prefix matches the first bytes of the topic",
                                           collected && londonTexts.size() == 2
                                               && londonTexts.at(0) == "weather.london rain"
                                               && londonTexts.at(1)
                                                      == "weather.london.heathrow fog");
    const bool weatherChecked = printAnswer("a shorter prefix lets more topics through",
                                            collected && weatherTexts.size() == 3);
    const bool everythingChecked = printAnswer("the empty prefix lets everything through",
                                               collected && everythingTexts.size() == 4);

    // a subscriber without a subscription receives nothing, not even a probe
    std::string silentText;
    const bool silentChecked = printAnswer("a subscriber without a subscription received nothing",
                                           !receiveText(silentSubscriber, silentText));
    return droppedChecked && londonChecked && weatherChecked && everythingChecked && silentChecked;
}

bool checkLateJoiner(zmq::context_t &context)
{
    using namespace netcom;

    // bind the publisher and publish a few updates before anyone subscribes
    zmq::socket_t publisher(context, zmq::socket_type::pub);
    applyOptions(publisher, Settings::REQUEST_TIMEOUT_MSEC);
    static constexpr std::string_view endpointName = "pub-sub-late";
    const std::string endpoint = Endpoint::getInprocEndpoint(endpointName);
    if (!bindEndpoint(publisher, endpoint) || !publishText(publisher, "weather.oslo 1")
        || !publishText(publisher, "weather.oslo 2") || !publishText(publisher, "weather.oslo 3")) {
        return false;
    }
    Utils::printLine("three updates were published before the subscriber joined");

    // the late subscriber joins and subscribes to everything
    std::vector<zmq::socket_t> subscribers;
    subscribers.emplace_back(context, zmq::socket_type::sub);
    applyOptions(subscribers.back(), Settings::REQUEST_TIMEOUT_MSEC);
    subscribers.back().set(zmq::sockopt::subscribe, "");
    if (!connectEndpoint(subscribers.back(), endpoint)
        || !synchronizeSubscribers(publisher, subscribers)) {
        return false;
    }

    // only the updates after the subscription arrive, a publisher keeps no history
    const bool published = publishText(publisher, "weather.oslo 4")
                           && publishText(publisher, "probe end");
    std::vector<std::string> texts;
    const bool collected = published && collectUntilMarker(subscribers.back(), texts);
    Utils::printLine("late subscriber received: " + getJoinedText(texts));
    return printAnswer("the late subscriber missed the first three updates",
                       collected && texts.size() == 1 && texts.at(0) == "weather.oslo 4");
}
