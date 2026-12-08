#include "../include/CliApplication.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <string>
#include <utility>

#include <zmq.hpp>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Endpoint.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../message/include/MessageInspector.h"
#include "../../../patterns/include/Publisher.h"
#include "../../../patterns/include/Subscriber.h"
#include "../../../transport/include/Capability.h"
#include "../../../transport/include/Poller.h"
#include "../../../transport/include/Socket.h"
#include "../include/CommonSettings.h"

namespace netcom::CliApplication {

namespace {

/*
 * Get the lines of a text without its line ends.
 */
[[nodiscard]] std::vector<std::string> getTextLines(const std::string &text)
{
    // split at the line ends
    std::vector<std::string> lines;
    std::string::size_type lineStart = 0;
    while (lineStart < text.size()) {
        const std::string::size_type lineEnd = text.find('\n', lineStart);
        if (lineEnd == std::string::npos) {
            lines.push_back(text.substr(lineStart));
            break;
        }
        lines.push_back(text.substr(lineStart, lineEnd - lineStart));
        lineStart = lineEnd + 1;
    }

    // expose the lines
    return lines;
}

/*
 * Get the text in upper case.
 */
[[nodiscard]] std::string getUpperCaseText(const std::string &text)
{
    // convert the letters one by one
    std::string upperCaseText = text;
    std::transform(upperCaseText.cbegin(),
                   upperCaseText.cend(),
                   upperCaseText.begin(),
                   [](const char character) {
                       // convert one letter of the ASCII range
                       return static_cast<char>(std::toupper(static_cast<uint8_t>(character)));
                   });

    // expose the text
    return upperCaseText;
}

/*
 * Get the socket type that a text of the command line names, the text may be in lower case.
 */
[[nodiscard]] Definitions::SocketType getSocketTypeWithText(const std::string &typeText)
{
    // compare with the names of the socket types
    return Definitions::toSocketType(getUpperCaseText(typeText));
}

/*
 * Get the usage text of the arguments that follow a command.
 */
[[nodiscard]] std::string getArgumentsText(const CommandType commandType)
{
    switch (commandType) {
    case CommandType::SEND: {
        return {"TYPE ENDPOINT TEXT"};
    }
    case CommandType::LISTEN: {
        return {"TYPE ENDPOINT [PREFIX]"};
    }
    case CommandType::DUMP: {
        return {"FILE"};
    }
    case CommandType::CAPABILITIES:
    case CommandType::UNKNOWN:
    default: {
        return {"no argument"};
    }
    }
}

/*
 * Print the reason of a refused command on the standard error.
 */
void printMisuse(const std::string &reason)
{
    // name the reason, the caller ends with the exit code of a wrong command line
    Utils::printErrorLine("netcom_cli: " + reason);
}

} // namespace

std::string_view fromCommandType(const CommandType commandType)
{
    switch (commandType) {
    case CommandType::CAPABILITIES: {
        return {"capabilities"};
    }
    case CommandType::SEND: {
        return {"send"};
    }
    case CommandType::LISTEN: {
        return {"listen"};
    }
    case CommandType::DUMP: {
        return {"dump"};
    }
    case CommandType::UNKNOWN:
    default: {
        return {"unknown"};
    }
    }
}

CommandType toCommandType(const std::string_view commandType)
{
    if (commandType == std::string_view("capabilities")) {
        return CommandType::CAPABILITIES;
    }
    if (commandType == std::string_view("send")) {
        return CommandType::SEND;
    }
    if (commandType == std::string_view("listen")) {
        return CommandType::LISTEN;
    }
    if (commandType == std::string_view("dump")) {
        return CommandType::DUMP;
    }
    return CommandType::UNKNOWN;
}

std::string_view fromOptionType(const OptionType optionType)
{
    switch (optionType) {
    case OptionType::TOPIC: {
        return {"--topic"};
    }
    case OptionType::COUNT: {
        return {"--count"};
    }
    case OptionType::WAIT: {
        return {"--wait"};
    }
    case OptionType::LIMIT: {
        return {"--limit"};
    }
    case OptionType::SECONDS: {
        return {"--seconds"};
    }
    case OptionType::ENVELOPE: {
        return {"--envelope"};
    }
    case OptionType::UNKNOWN:
    default: {
        return {"--unknown"};
    }
    }
}

OptionType toOptionType(const std::string_view optionType)
{
    if (optionType == std::string_view("--topic")) {
        return OptionType::TOPIC;
    }
    if (optionType == std::string_view("--count")) {
        return OptionType::COUNT;
    }
    if (optionType == std::string_view("--wait")) {
        return OptionType::WAIT;
    }
    if (optionType == std::string_view("--limit")) {
        return OptionType::LIMIT;
    }
    if (optionType == std::string_view("--seconds")) {
        return OptionType::SECONDS;
    }
    if (optionType == std::string_view("--envelope")) {
        return OptionType::ENVELOPE;
    }
    return OptionType::UNKNOWN;
}

void addOptions(CommandLine::CommandLine &commandLine)
{
    // the command comes first, its arguments follow
    static constexpr size_t minimumArgumentCount = 1;
    static constexpr size_t maximumArgumentCount = 4;
    commandLine.setArguments("COMMAND [ARGUMENT...]", minimumArgumentCount, maximumArgumentCount);

    // options of send
    static constexpr uint64_t defaultCount = 1;
    static constexpr uint64_t minimumCount = 1;
    static constexpr uint64_t maximumCount = 100000;
    static constexpr uint64_t maximumWait = 60000;
    commandLine.addTextOption(fromOptionType(OptionType::TOPIC),
                              "TOPIC",
                              "topic of the publications of send pub",
                              "cli");
    commandLine.addNumberOption(fromOptionType(OptionType::COUNT),
                                "N",
                                "messages that send sends",
                                defaultCount,
                                minimumCount,
                                maximumCount);
    commandLine.addNumberOption(fromOptionType(OptionType::WAIT),
                                "MSEC",
                                "time that send pub waits for the first subscription",
                                static_cast<uint64_t>(
                                    CommonSettings::DEFAULT_SEND_WAIT_MSEC.count()),
                                0,
                                maximumWait);

    // options of listen
    static constexpr uint64_t maximumLimitCount = 1000000;
    static constexpr uint64_t maximumSeconds = 86400;
    commandLine
        .addNumberOption(fromOptionType(OptionType::LIMIT),
                         "N",
                         "publications after which listen ends, 0 listens until it is stopped",
                         0,
                         0,
                         maximumLimitCount);
    commandLine.addNumberOption(fromOptionType(OptionType::SECONDS),
                                "N",
                                "seconds after which listen ends, 0 listens until it is stopped",
                                0,
                                0,
                                maximumSeconds);

    // option of dump
    commandLine.addFlag(fromOptionType(OptionType::ENVELOPE),
                        "read the file of dump as an envelope and print its fields");

    // the commands
    commandLine.addNote("commands:");
    commandLine.addNote("  capabilities                     print what the linked libzmq supports");
    commandLine.addNote(
        "  send TYPE ENDPOINT TEXT          send heartbeat messages, TYPE is pub or push");
    commandLine.addNote(
        "  listen TYPE ENDPOINT [PREFIX]    print publications or messages, TYPE is sub or pull");
    commandLine.addNote("  dump FILE                        print a MessagePack file as text");
}

CliApplication::CliApplication(Context::Context &context, const Clock::Clock &clock)
    : SubscriberHandler::SubscriberHandler()
    , context(context)
    , clock(clock)
    , outputLines()
    , receivedCount(0)
    , missedCount(0)
    , listenStartTime(std::chrono::milliseconds::zero())
{}

CliApplication::~CliApplication() {}

int CliApplication::run(const CommandLine::CommandLine &commandLine)
{
    // the first argument is the command, the rest are its arguments
    const std::vector<std::string> &arguments = commandLine.getArguments();
    if (arguments.empty()) {
        return commandLine.refuse("a command is needed");
    }
    const CommandType commandType = toCommandType(arguments.front());
    if (commandType == CommandType::UNKNOWN) {
        return commandLine.refuse("unknown command " + arguments.front());
    }

    // the command must have its count of arguments
    static constexpr size_t firstArgumentIndex = 1;
    static constexpr size_t secondArgumentIndex = 2;
    static constexpr size_t thirdArgumentIndex = 3;
    const size_t argumentCount = arguments.size() - 1;
    const bool countFits = (commandType == CommandType::CAPABILITIES && argumentCount == 0)
                           || (commandType == CommandType::DUMP && argumentCount == 1)
                           || (commandType == CommandType::SEND && argumentCount == 3)
                           || (commandType == CommandType::LISTEN
                               && (argumentCount == 2 || argumentCount == 3));
    if (!countFits) {
        return commandLine.refuse("the command " + arguments.front() + " takes "
                                  + getArgumentsText(commandType));
    }

    // run the command with its arguments and options
    switch (commandType) {
    case CommandType::CAPABILITIES: {
        return this->runCapabilities();
    }
    case CommandType::SEND: {
        // the type must be pub or push
        SendOptions sendOptions;
        sendOptions.socketType = getSocketTypeWithText(arguments.at(firstArgumentIndex));
        if (sendOptions.socketType != Definitions::SocketType::PUB
            && sendOptions.socketType != Definitions::SocketType::PUSH) {
            return commandLine.refuse("the send type " + arguments.at(firstArgumentIndex)
                                      + " is unknown, use pub or push");
        }
        sendOptions.endpoint = arguments.at(secondArgumentIndex);
        sendOptions.text = arguments.at(thirdArgumentIndex);
        sendOptions.topic = commandLine.getText(fromOptionType(OptionType::TOPIC));
        sendOptions.count = commandLine.getNumber(fromOptionType(OptionType::COUNT));
        sendOptions.wait = std::chrono::milliseconds(
            commandLine.getNumber(fromOptionType(OptionType::WAIT)));
        return this->runSend(sendOptions);
    }
    case CommandType::LISTEN: {
        // the type must be sub or pull
        ListenOptions listenOptions;
        listenOptions.socketType = getSocketTypeWithText(arguments.at(firstArgumentIndex));
        if (listenOptions.socketType != Definitions::SocketType::SUB
            && listenOptions.socketType != Definitions::SocketType::PULL) {
            return commandLine.refuse("the listen type " + arguments.at(firstArgumentIndex)
                                      + " is unknown, use sub or pull");
        }
        listenOptions.endpoint = arguments.at(secondArgumentIndex);
        listenOptions.prefix = arguments.size() > thirdArgumentIndex
                                   ? arguments.at(thirdArgumentIndex)
                                   : std::string();
        listenOptions.limitCount = commandLine.getNumber(fromOptionType(OptionType::LIMIT));
        listenOptions.seconds = commandLine.getNumber(fromOptionType(OptionType::SECONDS));
        return this->runListen(listenOptions);
    }
    case CommandType::DUMP: {
        return this->runDump(arguments.at(firstArgumentIndex),
                             commandLine.getFlag(fromOptionType(OptionType::ENVELOPE)));
    }
    case CommandType::UNKNOWN:
    default: {
        return commandLine.refuse("unknown command " + arguments.front());
    }
    }
}

int CliApplication::runCapabilities()
{
    // print the capability text of the linked libzmq
    const Capability::CapabilityReport capabilityReport = Capability::getCapabilityReport();
    this->addOutputLine(Capability::getCapabilityText(capabilityReport));

    // command succeeded
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int CliApplication::runSend(const SendOptions &sendOptions)
{
    // the type must be pub or push
    const bool publishing = sendOptions.socketType == Definitions::SocketType::PUB;
    if (!publishing && sendOptions.socketType != Definitions::SocketType::PUSH) {
        printMisuse("the send type "
                    + std::string(Definitions::fromSocketType(sendOptions.socketType))
                    + " is unknown, use pub or push");
        return CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE;
    }

    // a pusher connects and sends
    if (!publishing) {
        Socket::Socket socket(this->context, Definitions::SocketType::PUSH, "cli pusher");
        if (socket.open() != Definitions::SocketStatusType::OPENED
            || socket.connect(sendOptions.endpoint) != Definitions::SocketStatusType::CONNECTED) {
            const std::string warningMessage = "The endpoint " + sendOptions.endpoint
                                               + " can not be connected";
            Utils::logWarning(warningMessage);
            return CommonSettings::FAILED_EXIT_CODE;
        }
        for (uint64_t counter = 1; counter <= sendOptions.count; ++counter) {
            // the envelope carries the counter as its request id and a heartbeat as its body
            const ControlMessages::HeartbeatMessage heartbeatMessage(sendOptions.text, counter);
            const Envelope::Envelope envelope(Definitions::fromMessageType(
                                                  Definitions::MessageType::HEARTBEAT),
                                              counter,
                                              this->clock.getWallTime(),
                                              heartbeatMessage.getBytes());
            std::vector<zmq::message_t> frames;
            frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
            if (socket.send(frames, true) != Definitions::SocketStatusType::SENT) {
                const std::string warningMessage = "Message " + std::to_string(counter)
                                                   + " can not be queued for "
                                                   + sendOptions.endpoint;
                Utils::logWarning(warningMessage);
                return CommonSettings::FAILED_EXIT_CODE;
            }
        }
        this->addOutputLine("sent " + std::to_string(sendOptions.count) + " messages to "
                            + sendOptions.endpoint);
        return CommonSettings::SUCCEEDED_EXIT_CODE;
    }

    // a publisher binds an XPUB socket, so it sees the subscriptions
    Publisher::Publisher publisher(this->context,
                                   this->clock,
                                   "cli publisher",
                                   Definitions::SocketType::XPUB,
                                   false);
    if (publisher.open(sendOptions.endpoint) != Definitions::SocketStatusType::BOUND) {
        const std::string warningMessage = "The endpoint " + sendOptions.endpoint
                                           + " can not be bound";
        Utils::logWarning(warningMessage);
        return CommonSettings::FAILED_EXIT_CODE;
    }
    this->addOutputLine(std::string(CommonSettings::STARTED_PREFIX) + "Publisher on "
                        + publisher.getEndpoint());

    // wait for the first subscription, a message to nobody is lost
    Poller::Poller poller;
    const size_t publisherIndex = poller.add(publisher.getSocket(), Poller::PollEventType::READABLE);
    const std::chrono::milliseconds endTime = this->clock.getTime() + sendOptions.wait;
    while (sendOptions.wait > std::chrono::milliseconds::zero() && Utils::getRunning()
           && publisher.getSubscriptionCount() == 0 && this->clock.getTime() < endTime) {
        // receive the subscription messages for one poll period
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(
            std::min(Settings::POLL_PERIOD_MSEC, endTime - this->clock.getTime()));
        if (!poller.getReadable(publisherIndex)) {
            continue;
        }
        std::vector<zmq::message_t> frames;
        if (publisher.getSocket().receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            publisher.onReceivedMessage(frames);
        }
    }
    if (sendOptions.wait > std::chrono::milliseconds::zero()
        && publisher.getSubscriptionCount() == 0) {
        const std::string warningMessage = "No subscription arrived within "
                                           + std::to_string(sendOptions.wait.count())
                                           + " ms, nothing was sent";
        Utils::logWarning(warningMessage);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // publish the heartbeats
    for (uint64_t counter = 1; counter <= sendOptions.count; ++counter) {
        const ControlMessages::HeartbeatMessage heartbeatMessage(sendOptions.text, counter);
        if (publisher.publish(sendOptions.topic,
                              Definitions::fromMessageType(Definitions::MessageType::HEARTBEAT),
                              heartbeatMessage.getBytes())
            != Definitions::SocketStatusType::SENT) {
            const std::string warningMessage = "Publication " + std::to_string(counter)
                                               + " can not be sent";
            Utils::logWarning(warningMessage);
            return CommonSettings::FAILED_EXIT_CODE;
        }
    }
    this->addOutputLine("sent " + std::to_string(sendOptions.count) + " publications of "
                        + sendOptions.topic + " to "
                        + std::to_string(publisher.getSubscriptionCount()) + " subscriptions");

    // command succeeded
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int CliApplication::runListen(const ListenOptions &listenOptions)
{
    // the type must be sub or pull
    const bool subscribing = listenOptions.socketType == Definitions::SocketType::SUB;
    if (!subscribing && listenOptions.socketType != Definitions::SocketType::PULL) {
        printMisuse("the listen type "
                    + std::string(Definitions::fromSocketType(listenOptions.socketType))
                    + " is unknown, use sub or pull");
        return CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE;
    }

    // start counting
    this->receivedCount = 0;
    this->missedCount = 0;

    // a subscriber connects and a puller binds
    Subscriber::Subscriber subscriber(this->context, *this, "cli subscriber", false);
    Socket::Socket pullSocket(this->context, Definitions::SocketType::PULL, "cli puller");
    Socket::Socket *socket = &pullSocket;
    if (subscribing) {
        if (subscriber.open(listenOptions.endpoint) != Definitions::SocketStatusType::CONNECTED
            || subscriber.subscribe(listenOptions.prefix) != Definitions::SocketStatusType::OPENED) {
            const std::string warningMessage = "The endpoint " + listenOptions.endpoint
                                               + " can not be connected";
            Utils::logWarning(warningMessage);
            return CommonSettings::FAILED_EXIT_CODE;
        }
        socket = &subscriber.getSocket();
        this->addOutputLine(std::string(CommonSettings::STARTED_PREFIX) + "Subscriber on "
                            + listenOptions.endpoint);
    } else {
        if (pullSocket.open() != Definitions::SocketStatusType::OPENED
            || pullSocket.bind(listenOptions.endpoint) != Definitions::SocketStatusType::BOUND) {
            const std::string warningMessage = "The endpoint " + listenOptions.endpoint
                                               + " can not be bound";
            Utils::logWarning(warningMessage);
            return CommonSettings::FAILED_EXIT_CODE;
        }
        this->addOutputLine(std::string(CommonSettings::STARTED_PREFIX) + "Puller on "
                            + pullSocket.getLastEndpoint());
    }

    // receive until the limit, the time or a stop
    Poller::Poller poller;
    const size_t socketIndex = poller.add(*socket, Poller::PollEventType::READABLE);
    this->listenStartTime = this->clock.getTime();
    const std::chrono::milliseconds listenTime = std::chrono::seconds(listenOptions.seconds);
    while (Utils::getRunning()
           && (listenOptions.limitCount == 0 || this->receivedCount < listenOptions.limitCount)
           && (listenOptions.seconds == 0
               || this->clock.getTime() - this->listenStartTime < listenTime)) {
        // wait for a message for one poll period
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(
            Settings::POLL_PERIOD_MSEC);
        if (!poller.getReadable(socketIndex)) {
            continue;
        }

        // hand the waiting messages over
        std::vector<zmq::message_t> frames;
        while (socket->receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
            if (subscribing) {
                [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                    = subscriber.onReceivedMessage(frames);
                continue;
            }

            // a pushed message is one envelope
            Envelope::Envelope envelope;
            const Definitions::MessageStatusType messageStatusType
                = frames.size() == 1 ? Envelope::readEnvelope(frames.at(0).data<uint8_t>(),
                                                              frames.at(0).size(),
                                                              envelope)
                                     : Definitions::MessageStatusType::MALFORMED_PAYLOAD;
            if (messageStatusType != Definitions::MessageStatusType::DECODED) {
                const std::string warningMessage = "A message was dropped: "
                                                   + std::string(
                                                       Definitions::getMessageStatusTypeText(
                                                           messageStatusType));
                Utils::logWarning(warningMessage);
                continue;
            }
            this->addReceived(std::string(), envelope);
        }
    }

    // print the summary
    this->addOutputLine("received " + std::to_string(this->receivedCount) + ", missed "
                        + std::to_string(this->missedCount));

    // command succeeded
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int CliApplication::runDump(const std::string &path, const bool envelopeWanted)
{
    // read the file, at most one byte more than a message of this build holds
    std::ifstream stream(path, std::ios::in | std::ios::binary);
    if (!stream.is_open()) {
        const std::string warningMessage = "The file " + path + " can not be read";
        Utils::logWarning(warningMessage);
        return CommonSettings::FAILED_EXIT_CODE;
    }
    std::vector<char> characters(Settings::MaximumMessageSize + 1);
    stream.read(characters.data(), static_cast<std::streamsize>(characters.size()));
    const size_t readSize = static_cast<size_t>(stream.gcount());
    const std::vector<uint8_t> bytes(characters.cbegin(),
                                     characters.cbegin() + static_cast<std::ptrdiff_t>(readSize));

    // an envelope is printed with its fields
    if (envelopeWanted) {
        Envelope::Envelope envelope;
        const Definitions::MessageStatusType messageStatusType
            = Envelope::readEnvelope(bytes.data(), bytes.size(), envelope);
        if (messageStatusType != Definitions::MessageStatusType::DECODED) {
            this->addOutputLine(
                std::string(Definitions::getMessageStatusTypeText(messageStatusType)));
            return CommonSettings::FAILED_EXIT_CODE;
        }
        this->addEnvelopeLines(std::string(), envelope);
        return CommonSettings::SUCCEEDED_EXIT_CODE;
    }

    // any other file is printed as the text of one MessagePack object
    std::string text;
    const Definitions::MessageStatusType messageStatusType
        = MessageInspector::getMessageText(bytes.data(), bytes.size(), text);
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        this->addOutputLine(std::string(Definitions::getMessageStatusTypeText(messageStatusType)));
        return CommonSettings::FAILED_EXIT_CODE;
    }
    const std::vector<std::string> lines = getTextLines(text);
    std::for_each(lines.cbegin(), lines.cend(), [this](const std::string &line) {
        // print the line of the text
        this->addOutputLine(line);
    });

    // command succeeded
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

void CliApplication::onReceivedPublication(const std::string &topic,
                                           const Envelope::Envelope &envelope)
{
    // count and print the publication
    this->addReceived(topic, envelope);
}

void CliApplication::onReceivedGap(const std::string &topic,
                                   const uint64_t firstMissing,
                                   const uint64_t lastMissing)
{
    // count the missing publications
    const uint64_t missingCount = lastMissing - firstMissing + 1;
    this->missedCount += missingCount;

    // print the gap
    this->addOutputLine("gap topic=" + topic + " first=" + std::to_string(firstMissing)
                        + " last=" + std::to_string(lastMissing));
}

const std::vector<std::string> &CliApplication::getOutputLines() const
{
    // expose the lines
    return this->outputLines;
}

uint64_t CliApplication::getReceivedCount() const
{
    // expose the counter
    return this->receivedCount;
}

uint64_t CliApplication::getMissedCount() const
{
    // expose the counter
    return this->missedCount;
}

void CliApplication::addOutputLine(const std::string &line)
{
    // keep the line and print it
    this->outputLines.push_back(line);
    Utils::printLine(line);
}

void CliApplication::addEnvelopeLines(const std::string &prefix, const Envelope::Envelope &envelope)
{
    // print the fields of the envelope
    this->addOutputLine(prefix + "version=" + std::to_string(envelope.getVersion()) + " type="
                        + std::string(Definitions::getMessageTypeText(
                            Definitions::toMessageType(envelope.getMessageType())))
                        + " request=" + std::to_string(envelope.getRequestId())
                        + " sent=" + std::to_string(envelope.getSentTime().count())
                        + " bytes=" + std::to_string(envelope.getBody().size()));

    // print the body as the text of its MessagePack object
    std::string text;
    const Definitions::MessageStatusType messageStatusType
        = MessageInspector::getMessageText(envelope.getBody().data(),
                                           envelope.getBody().size(),
                                           text);
    if (messageStatusType != Definitions::MessageStatusType::DECODED) {
        this->addOutputLine(
            "  body " + std::string(Definitions::getMessageStatusTypeText(messageStatusType)));
        return;
    }
    const std::vector<std::string> lines = getTextLines(text);
    std::for_each(lines.cbegin(), lines.cend(), [this](const std::string &line) {
        // print the line of the body
        this->addOutputLine("  " + line);
    });
}

void CliApplication::addReceived(const std::string &topic, const Envelope::Envelope &envelope)
{
    // count the publication
    ++this->receivedCount;

    // print the publication with its topic
    this->addEnvelopeLines(topic.empty() ? std::string() : "topic=" + topic + " ", envelope);
}

} // namespace netcom::CliApplication
