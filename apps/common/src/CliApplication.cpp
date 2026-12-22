#include "../include/CliApplication.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <numeric>
#include <string>
#include <thread>
#include <utility>

#include <zmq.hpp>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Endpoint.h"
#include "../../../core/include/RetryPolicy.h"
#include "../../../core/include/RetryReport.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../message/include/MessageInspector.h"
#include "../../../patterns/include/ControlClient.h"
#include "../../../patterns/include/Publisher.h"
#include "../../../patterns/include/Subscriber.h"
#include "../../../security/include/Crypto.h"
#include "../../../security/include/CurveKeyPair.h"
#include "../../../security/include/CurveKeys.h"
#include "../../../security/include/KeyStore.h"
#include "../../../transport/include/Capability.h"
#include "../../../transport/include/Poller.h"
#include "../../../transport/include/Socket.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/CommonSettings.h"
#include "../include/TextTable.h"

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
 * Get the control command that a text names, the text may be in lower case.
 */
[[nodiscard]] ControlMessages::ControlCommandType getControlCommandTypeWithText(
    const std::string &commandText)
{
    // compare with the names of the commands
    static const std::vector<ControlMessages::ControlCommandType> controlCommandTypes
        = {ControlMessages::ControlCommandType::STATUS,
           ControlMessages::ControlCommandType::STATISTICS,
           ControlMessages::ControlCommandType::STOP};
    const std::string upperCaseText = getUpperCaseText(commandText);
    const std::vector<ControlMessages::ControlCommandType>::const_iterator iterator
        = std::find_if(controlCommandTypes.cbegin(),
                       controlCommandTypes.cend(),
                       [&upperCaseText](
                           const ControlMessages::ControlCommandType controlCommandType) {
                           // compare with the name of the command
                           return ControlMessages::getControlCommandTypeText(controlCommandType)
                                  == upperCaseText;
                       });

    // a text that names no command gets the unknown command
    if (iterator == controlCommandTypes.cend()) {
        return ControlMessages::ControlCommandType::UNKNOWN;
    }

    // expose the command
    return *iterator;
}

/*
 * Get the count of a second, zero for a second without a count.
 */
[[nodiscard]] uint64_t getCountWithSecond(const std::map<uint64_t, uint64_t> &counts,
                                          const uint64_t second)
{
    // the second must have a count
    const std::map<uint64_t, uint64_t>::const_iterator iterator = counts.find(second);
    if (iterator == counts.cend()) {
        return 0;
    }

    // expose the count
    return iterator->second;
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
    case CommandType::PING: {
        return {"ENDPOINT"};
    }
    case CommandType::CONTROL: {
        return {"ENDPOINT COMMAND"};
    }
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
    case CommandType::KEYGEN:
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

/*
 * Get the second of a run at which a steady time lies.
 */
[[nodiscard]] uint64_t getRunSecond(const std::chrono::milliseconds startTime,
                                    const std::chrono::milliseconds currentTime)
{
    // whole seconds since the start
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(currentTime - startTime).count());
}

} // namespace

std::string_view fromCommandType(const CommandType commandType)
{
    switch (commandType) {
    case CommandType::CAPABILITIES: {
        return {"capabilities"};
    }
    case CommandType::KEYGEN: {
        return {"keygen"};
    }
    case CommandType::PING: {
        return {"ping"};
    }
    case CommandType::CONTROL: {
        return {"control"};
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
    if (commandType == std::string_view("keygen")) {
        return CommandType::KEYGEN;
    }
    if (commandType == std::string_view("ping")) {
        return CommandType::PING;
    }
    if (commandType == std::string_view("control")) {
        return CommandType::CONTROL;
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
    case OptionType::DIRECTORY: {
        return {"--directory"};
    }
    case OptionType::NAME: {
        return {"--name"};
    }
    case OptionType::TOPIC: {
        return {"--topic"};
    }
    case OptionType::COUNT: {
        return {"--count"};
    }
    case OptionType::WAIT: {
        return {"--wait"};
    }
    case OptionType::ATTEMPTS: {
        return {"--attempts"};
    }
    case OptionType::TIMEOUT: {
        return {"--timeout"};
    }
    case OptionType::LIMIT: {
        return {"--limit"};
    }
    case OptionType::SECONDS: {
        return {"--seconds"};
    }
    case OptionType::DELAY: {
        return {"--delay"};
    }
    case OptionType::CSV: {
        return {"--csv"};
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
    if (optionType == std::string_view("--directory")) {
        return OptionType::DIRECTORY;
    }
    if (optionType == std::string_view("--name")) {
        return OptionType::NAME;
    }
    if (optionType == std::string_view("--topic")) {
        return OptionType::TOPIC;
    }
    if (optionType == std::string_view("--count")) {
        return OptionType::COUNT;
    }
    if (optionType == std::string_view("--wait")) {
        return OptionType::WAIT;
    }
    if (optionType == std::string_view("--attempts")) {
        return OptionType::ATTEMPTS;
    }
    if (optionType == std::string_view("--timeout")) {
        return OptionType::TIMEOUT;
    }
    if (optionType == std::string_view("--limit")) {
        return OptionType::LIMIT;
    }
    if (optionType == std::string_view("--seconds")) {
        return OptionType::SECONDS;
    }
    if (optionType == std::string_view("--delay")) {
        return OptionType::DELAY;
    }
    if (optionType == std::string_view("--csv")) {
        return OptionType::CSV;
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

    // options of keygen
    commandLine.addTextOption(fromOptionType(OptionType::DIRECTORY),
                              "DIR",
                              "directory of the key files that keygen writes, it must exist",
                              ".");
    commandLine
        .addTextOption(fromOptionType(OptionType::NAME),
                       "NAME",
                       "name of the key pair that keygen writes, NAME.key and NAME.key_secret",
                       "netcom");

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

    // options of ping and control
    static constexpr uint64_t defaultAttemptCount = 3;
    static constexpr uint64_t minimumAttemptCount = 1;
    static constexpr uint64_t maximumAttemptCount = 100;
    static constexpr uint64_t minimumTimeout = 1;
    commandLine.addNumberOption(fromOptionType(OptionType::ATTEMPTS),
                                "N",
                                "requests that ping sends",
                                defaultAttemptCount,
                                minimumAttemptCount,
                                maximumAttemptCount);
    commandLine.addNumberOption(fromOptionType(OptionType::TIMEOUT),
                                "MSEC",
                                "time that ping and control wait for each answer",
                                static_cast<uint64_t>(
                                    CommonSettings::DEFAULT_CONTROL_TIMEOUT_MSEC.count()),
                                minimumTimeout,
                                maximumWait);

    // options of listen
    static constexpr uint64_t maximumLimitCount = 1000000;
    static constexpr uint64_t maximumSeconds = 86400;
    static constexpr uint64_t maximumDelay = 10000;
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
    commandLine.addNumberOption(fromOptionType(OptionType::DELAY),
                                "MSEC",
                                "pause of listen after every publication, a slow consumer",
                                0,
                                0,
                                maximumDelay);
    commandLine.addTextOption(fromOptionType(OptionType::CSV),
                              "FILE",
                              "file that listen writes with the counts of every second",
                              "");

    // option of dump
    commandLine.addFlag(fromOptionType(OptionType::ENVELOPE),
                        "read the file of dump as an envelope and print its fields");

    // the commands
    commandLine.addNote("commands:");
    commandLine.addNote("  capabilities                     print what the linked libzmq supports");
    commandLine.addNote(
        "  keygen                           write a CURVE key pair, print its public key");
    commandLine.addNote("  ping ENDPOINT                    ask a control endpoint for its status");
    commandLine.addNote(
        "  control ENDPOINT COMMAND         send status, statistics or stop to a control endpoint");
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
    , delay(std::chrono::milliseconds::zero())
    , listenStartTime(std::chrono::milliseconds::zero())
    , receivedPerSecond()
    , missedPerSecond()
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
    const bool countFits
        = ((commandType == CommandType::CAPABILITIES || commandType == CommandType::KEYGEN)
           && argumentCount == 0)
          || ((commandType == CommandType::PING || commandType == CommandType::DUMP)
              && argumentCount == 1)
          || (commandType == CommandType::CONTROL && argumentCount == 2)
          || (commandType == CommandType::SEND && argumentCount == 3)
          || (commandType == CommandType::LISTEN && (argumentCount == 2 || argumentCount == 3));
    if (!countFits) {
        return commandLine.refuse("the command " + arguments.front() + " takes "
                                  + getArgumentsText(commandType));
    }

    // run the command with its arguments and options
    switch (commandType) {
    case CommandType::CAPABILITIES: {
        return this->runCapabilities();
    }
    case CommandType::KEYGEN: {
        return this->runKeygen(commandLine.getText(fromOptionType(OptionType::DIRECTORY)),
                               commandLine.getText(fromOptionType(OptionType::NAME)));
    }
    case CommandType::PING: {
        return this->runPing(arguments.at(firstArgumentIndex),
                             commandLine.getNumber(fromOptionType(OptionType::ATTEMPTS)),
                             std::chrono::milliseconds(
                                 commandLine.getNumber(fromOptionType(OptionType::TIMEOUT))));
    }
    case CommandType::CONTROL: {
        // the control command must be one of the three
        const ControlMessages::ControlCommandType controlCommandType = getControlCommandTypeWithText(
            arguments.at(secondArgumentIndex));
        if (controlCommandType == ControlMessages::ControlCommandType::UNKNOWN) {
            return commandLine.refuse("the control command " + arguments.at(secondArgumentIndex)
                                      + " is unknown, use status, statistics or stop");
        }
        return this->runControl(arguments.at(firstArgumentIndex),
                                controlCommandType,
                                std::chrono::milliseconds(
                                    commandLine.getNumber(fromOptionType(OptionType::TIMEOUT))));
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
        listenOptions.delay = std::chrono::milliseconds(
            commandLine.getNumber(fromOptionType(OptionType::DELAY)));
        listenOptions.csvPath = commandLine.getText(fromOptionType(OptionType::CSV));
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

int CliApplication::runKeygen(const std::string &directory, const std::string &name)
{
    // generate the key pair
    CurveKeyPair::CurveKeyPair curveKeyPair;
    const CurveKeys::KeyStatusType generateStatusType = CurveKeys::generate(curveKeyPair);
    if (generateStatusType != CurveKeys::KeyStatusType::VALID) {
        const std::string warningMessage = "The key pair can not be generated: "
                                           + std::string(
                                               CurveKeys::fromKeyStatusType(generateStatusType));
        Utils::logWarning(warningMessage);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // store it in the directory, the directory must exist
    const KeyStore::KeyStore keyStore(directory);
    const CurveKeys::KeyStatusType saveStatusType = keyStore.saveKeyPair(name, curveKeyPair);
    if (saveStatusType != CurveKeys::KeyStatusType::VALID) {
        const std::string warningMessage = "The key pair " + name + " can not be stored in "
                                           + directory + ": "
                                           + std::string(
                                               CurveKeys::fromKeyStatusType(saveStatusType))
                                           + ", the directory must exist";
        Utils::logWarning(warningMessage);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // print the public key and the files, the secret key is never printed
    this->addOutputLine("public key: " + curveKeyPair.publicKey);
    this->addOutputLine("wrote " + keyStore.getPublicKeyPath(name));
    this->addOutputLine("wrote " + keyStore.getSecretKeyPath(name));

    // command succeeded
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

int CliApplication::runPing(const std::string &endpoint,
                            const uint64_t attemptCount,
                            const std::chrono::milliseconds timeout)
{
    // the control client connects from this thread
    ControlClient::ControlClient controlClient(this->context, this->clock, "cli ping");
    if (controlClient.open(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        const std::string warningMessage = "The endpoint " + endpoint + " can not be connected";
        Utils::logWarning(warningMessage);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // ask for the status the attempt count of times
    uint64_t answeredCount = 0;
    uint64_t sentCount = 0;
    while (sentCount < attemptCount && Utils::getRunning()) {
        ControlMessages::ControlResponse controlResponse;
        const std::chrono::milliseconds startTime = this->clock.getTime();
        const Definitions::RequestStatusType requestStatusType
            = controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATUS,
                                               controlResponse,
                                               timeout);
        ++sentCount;
        if (requestStatusType == Definitions::RequestStatusType::ANSWERED) {
            const std::chrono::milliseconds elapsedTime = this->clock.getTime() - startTime;
            ++answeredCount;
            this->addOutputLine("reply from " + endpoint + ": " + controlResponse.getStatusText()
                                + " time=" + std::to_string(elapsedTime.count()) + " ms");
            continue;
        }
        this->addOutputLine("no reply from " + endpoint + " within "
                            + std::to_string(timeout.count()) + " ms: "
                            + std::string(Definitions::fromRequestStatusType(requestStatusType)));
    }

    // print the summary
    this->addOutputLine(std::to_string(sentCount) + " sent, " + std::to_string(answeredCount)
                        + " answered");

    // every request must be answered
    return answeredCount == attemptCount ? CommonSettings::SUCCEEDED_EXIT_CODE
                                         : CommonSettings::FAILED_EXIT_CODE;
}

int CliApplication::runControl(const std::string &endpoint,
                               const ControlMessages::ControlCommandType controlCommandType,
                               const std::chrono::milliseconds timeout)
{
    // the command must be one of the three
    if (controlCommandType == ControlMessages::ControlCommandType::UNKNOWN) {
        printMisuse("the control command is unknown, use status, statistics or stop");
        return CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE;
    }

    // the control client connects from this thread
    ControlClient::ControlClient controlClient(this->context, this->clock, "cli control");
    if (controlClient.open(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        const std::string warningMessage = "The endpoint " + endpoint + " can not be connected";
        Utils::logWarning(warningMessage);
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the delays of the retries get their seed from the system generator, so two programs differ
    const std::vector<uint8_t> seedBytes = Crypto::getRandomBytes(sizeof(uint32_t));
    const uint32_t seed = std::accumulate(seedBytes.cbegin(),
                                          seedBytes.cend(),
                                          static_cast<uint32_t>(0),
                                          [](const uint32_t value, const uint8_t seedByte) {
                                              // shift the byte in
                                              return (value << 8) | seedByte;
                                          });

    // send the request with bounded retries and an exponential backoff, the first attempt is attempt 0 and request 1
    RetryPolicy::RetryPolicy retryPolicy(seed);
    RetryReport::RetryReport retryReport;
    retryReport.firstAttemptTime = this->clock.getTime();
    retryReport.endpoints.push_back(endpoint);
    ControlMessages::ControlResponse controlResponse;
    Definitions::RequestStatusType requestStatusType = Definitions::RequestStatusType::UNKNOWN;
    uint32_t attempt = 0;
    while (Utils::getRunning()) {
        requestStatusType = controlClient.sendControlRequest(controlCommandType,
                                                             controlResponse,
                                                             timeout);
        retryReport.requestId = ++retryReport.attemptCount;
        retryReport.lastAttemptTime = this->clock.getTime();
        if (requestStatusType == Definitions::RequestStatusType::ANSWERED
            || retryPolicy.getExhausted(attempt)) {
            break;
        }

        // wait before the next attempt
        std::this_thread::sleep_for(retryPolicy.getDelay(attempt));
        ++attempt;
    }

    // an unanswered request ends with one report
    if (requestStatusType != Definitions::RequestStatusType::ANSWERED) {
        retryReport.waitedTime = this->clock.getTime() - retryReport.firstAttemptTime;
        retryReport.lastRequestStatusType = requestStatusType
                                                    == Definitions::RequestStatusType::TIMED_OUT
                                                ? Definitions::RequestStatusType::EXHAUSTED
                                                : requestStatusType;
        Utils::logWarning(RetryReport::getRetryReportText(retryReport));
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // print the answer with its counters as a table
    this->addOutputLine(std::string(ControlMessages::getControlCommandTypeText(controlCommandType))
                        + ": " + controlResponse.getStatusText());
    const std::vector<ControlMessages::ControlStatistic> &controlStatistics
        = controlResponse.getControlStatistics();
    if (!controlStatistics.empty()) {
        TextTable::TextTable textTable;
        [[maybe_unused]] const bool counterAdded
            = textTable.addColumn("counter", TextTable::AlignmentType::LEFT);
        [[maybe_unused]] const bool valueAdded
            = textTable.addColumn("value", TextTable::AlignmentType::RIGHT);
        std::for_each(controlStatistics.cbegin(),
                      controlStatistics.cend(),
                      [&textTable](const ControlMessages::ControlStatistic &controlStatistic) {
                          // add a row for the counter
                          [[maybe_unused]] const bool rowAdded = textTable.addRow(
                              {controlStatistic.name, std::to_string(controlStatistic.value)});
                      });
        const std::vector<std::string> tableLines = textTable.getLines();
        std::for_each(tableLines.cbegin(), tableLines.cend(), [this](const std::string &line) {
            // print the line of the table
            this->addOutputLine(line);
        });
    }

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
    this->receivedPerSecond.clear();
    this->missedPerSecond.clear();
    this->delay = listenOptions.delay;

    // the file of the counts must be writable before the listener runs
    if (!listenOptions.csvPath.empty() && !this->writeCsv(listenOptions.csvPath)) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // a slow listener has no heartbeats of its own, it stalls on purpose (see the note of SocketOptions)
    SocketOptions::SocketOptions listenSocketOptions;
    if (listenOptions.delay.count() > 0) {
        listenSocketOptions.heartbeatPeriod = std::chrono::milliseconds(0);
        listenSocketOptions.tcpKeepalive = true;
    }

    // a subscriber connects and a puller binds
    Subscriber::Subscriber subscriber(this->context, *this, "cli subscriber", false);
    Socket::Socket pullSocket(this->context, Definitions::SocketType::PULL, "cli puller");
    Socket::Socket *socket = &pullSocket;
    if (subscribing) {
        if (subscriber.open(listenOptions.endpoint, listenSocketOptions)
                != Definitions::SocketStatusType::CONNECTED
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
        if (pullSocket.open(listenSocketOptions) != Definitions::SocketStatusType::OPENED
            || pullSocket.bind(listenOptions.endpoint) != Definitions::SocketStatusType::BOUND) {
            const std::string warningMessage = "The endpoint " + listenOptions.endpoint
                                               + " can not be bound";
            Utils::logWarning(warningMessage);
            return CommonSettings::FAILED_EXIT_CODE;
        }
        this->addOutputLine(std::string(CommonSettings::STARTED_PREFIX) + "Puller on "
                            + pullSocket.getLastEndpoint());
    }

    // receive until the limit, the time or a stop, checked before every message, so a slow listener stops too
    Poller::Poller poller;
    const size_t socketIndex = poller.add(*socket, Poller::PollEventType::READABLE);
    this->listenStartTime = this->clock.getTime();
    const std::chrono::milliseconds listenTime = std::chrono::seconds(listenOptions.seconds);
    const auto getListening = [this, &listenOptions, listenTime]() {
        // no stop, the limit and the time not reached
        return Utils::getRunning()
               && (listenOptions.limitCount == 0 || this->receivedCount < listenOptions.limitCount)
               && (listenOptions.seconds == 0
                   || this->clock.getTime() - this->listenStartTime < listenTime);
    };
    while (getListening()) {
        // wait for a message for one poll period
        [[maybe_unused]] const Poller::PollStatusType pollStatusType = poller.poll(
            Settings::POLL_PERIOD_MSEC);
        if (!poller.getReadable(socketIndex)) {
            continue;
        }

        // hand the waiting messages over
        std::vector<zmq::message_t> frames;
        while (getListening()
               && socket->receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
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

    // print the summary and write the counts of every second
    this->addOutputLine("received " + std::to_string(this->receivedCount) + ", missed "
                        + std::to_string(this->missedCount));
    if (!listenOptions.csvPath.empty() && !this->writeCsv(listenOptions.csvPath)) {
        return CommonSettings::FAILED_EXIT_CODE;
    }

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
    // count the missing publications at the second of the run
    const uint64_t second = getRunSecond(this->listenStartTime, this->clock.getTime());
    const uint64_t missingCount = lastMissing - firstMissing + 1;
    this->missedCount += missingCount;
    this->missedPerSecond[second] += missingCount;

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
    // print the fields of the envelope, a type of a case study by its number
    static constexpr size_t messageTypeDigitCount = 4;
    const Definitions::MessageType messageType = Definitions::toMessageType(
        envelope.getMessageType());
    const std::string messageTypeText
        = messageType == Definitions::MessageType::UNKNOWN && envelope.getMessageType() != 0
              ? "0x" + Utils::getHexText(envelope.getMessageType(), messageTypeDigitCount)
              : std::string(Definitions::getMessageTypeText(messageType));
    this->addOutputLine(prefix + "version=" + std::to_string(envelope.getVersion()) + " type="
                        + messageTypeText + " request=" + std::to_string(envelope.getRequestId())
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
    // count the publication at the second of the run
    const uint64_t second = getRunSecond(this->listenStartTime, this->clock.getTime());
    ++this->receivedCount;
    ++this->receivedPerSecond[second];

    // print the publication with its topic
    this->addEnvelopeLines(topic.empty() ? std::string() : "topic=" + topic + " ", envelope);

    // a slow consumer pauses after every publication or message
    if (this->delay > std::chrono::milliseconds::zero()) {
        std::this_thread::sleep_for(this->delay);
    }
}

bool CliApplication::writeCsv(const std::string &path) const
{
    // open the file in binary mode, so its lines end with the same byte on every platform
    std::ofstream stream(path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!stream.is_open()) {
        const std::string warningMessage = "The file " + path + " can not be written";
        Utils::logWarning(warningMessage);
        return false;
    }

    // write one line per second from the first to the last second that counted something
    stream << "second,received,missed\n";
    uint64_t lastSecond = 0;
    if (!this->receivedPerSecond.empty()) {
        lastSecond = this->receivedPerSecond.crbegin()->first;
    }
    if (!this->missedPerSecond.empty()) {
        lastSecond = std::max(lastSecond, this->missedPerSecond.crbegin()->first);
    }
    const bool counted = !this->receivedPerSecond.empty() || !this->missedPerSecond.empty();
    for (uint64_t second = 0; counted && second <= lastSecond; ++second) {
        const std::string line = std::to_string(second) + ","
                                 + std::to_string(
                                     getCountWithSecond(this->receivedPerSecond, second))
                                 + ","
                                 + std::to_string(getCountWithSecond(this->missedPerSecond, second))
                                 + "\n";
        stream << line;
    }

    // every buffered byte must reach the file
    stream.close();
    if (stream.fail()) {
        const std::string warningMessage = "The file " + path + " can not be written";
        Utils::logWarning(warningMessage);
        return false;
    }

    // file written successfully
    return true;
}

} // namespace netcom::CliApplication
