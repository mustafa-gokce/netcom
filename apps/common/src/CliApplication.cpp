#include "../include/CliApplication.h"

#include <string>

#include "../../../core/include/Utils.h"
#include "../../../transport/include/Capability.h"
#include "../include/CommonSettings.h"

namespace netcom::CliApplication {

namespace {

/*
 * Get the usage text of the arguments that follow a command.
 */
[[nodiscard]] std::string getArgumentsText(const CommandType commandType)
{
    switch (commandType) {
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
    return CommandType::UNKNOWN;
}

void addOptions(CommandLine::CommandLine &commandLine)
{
    // the command comes first, its arguments follow
    static constexpr size_t minimumArgumentCount = 1;
    static constexpr size_t maximumArgumentCount = 4;
    commandLine.setArguments("COMMAND [ARGUMENT...]", minimumArgumentCount, maximumArgumentCount);

    // the commands
    commandLine.addNote("commands:");
    commandLine.addNote("  capabilities                     print what the linked libzmq supports");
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
    const size_t argumentCount = arguments.size() - 1;
    const bool countFits = commandType == CommandType::CAPABILITIES && argumentCount == 0;
    if (!countFits) {
        return commandLine.refuse("the command " + arguments.front() + " takes "
                                  + getArgumentsText(commandType));
    }

    // run the command with its arguments and options
    switch (commandType) {
    case CommandType::CAPABILITIES: {
        return this->runCapabilities();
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

} // namespace netcom::CliApplication
