#include "../include/CliApplication.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/Envelope.h"
#include "../../../message/include/MessageInspector.h"
#include "../../../transport/include/Capability.h"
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
 * Get the usage text of the arguments that follow a command.
 */
[[nodiscard]] std::string getArgumentsText(const CommandType commandType)
{
    switch (commandType) {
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

} // namespace

std::string_view fromCommandType(const CommandType commandType)
{
    switch (commandType) {
    case CommandType::CAPABILITIES: {
        return {"capabilities"};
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
    if (commandType == std::string_view("dump")) {
        return CommandType::DUMP;
    }
    return CommandType::UNKNOWN;
}

std::string_view fromOptionType(const OptionType optionType)
{
    switch (optionType) {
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

    // option of dump
    commandLine.addFlag(fromOptionType(OptionType::ENVELOPE),
                        "read the file of dump as an envelope and print its fields");

    // the commands
    commandLine.addNote("commands:");
    commandLine.addNote("  capabilities                     print what the linked libzmq supports");
    commandLine.addNote("  dump FILE                        print a MessagePack file as text");
}

CliApplication::CliApplication()
    : outputLines()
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
    const size_t argumentCount = arguments.size() - 1;
    const bool countFits = (commandType == CommandType::CAPABILITIES && argumentCount == 0)
                           || (commandType == CommandType::DUMP && argumentCount == 1);
    if (!countFits) {
        return commandLine.refuse("the command " + arguments.front() + " takes "
                                  + getArgumentsText(commandType));
    }

    // run the command with its arguments and options
    switch (commandType) {
    case CommandType::CAPABILITIES: {
        return this->runCapabilities();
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

const std::vector<std::string> &CliApplication::getOutputLines() const
{
    // expose the lines
    return this->outputLines;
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
    const Definitions::MessageType messageType = Definitions::toMessageType(
        envelope.getMessageType());
    const std::string messageTypeText = std::string(Definitions::getMessageTypeText(messageType));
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

} // namespace netcom::CliApplication
