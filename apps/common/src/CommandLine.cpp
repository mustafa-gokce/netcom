#include "../include/CommandLine.h"

#include <algorithm>
#include <iterator>
#include <sstream>
#include <string>

#include "../../../core/include/Utils.h"
#include "../include/CommonSettings.h"

namespace netcom::CommandLine {

namespace {

/*
 * Get the text of the allowed values and the default of an option for its usage line.
 */
[[nodiscard]] std::string getLimitsText(const CommandOption &commandOption)
{
    // a number has its range and its default
    if (commandOption.optionKindType == OptionKindType::NUMBER) {
        return " (" + std::to_string(commandOption.minimum) + " to "
               + std::to_string(commandOption.maximum) + ", default "
               + std::to_string(commandOption.defaultNumber) + ")";
    }

    // a text with choices names them and its default
    if (commandOption.optionKindType == OptionKindType::TEXT && !commandOption.choices.empty()) {
        std::string choicesText;
        std::for_each(commandOption.choices.cbegin(),
                      commandOption.choices.cend(),
                      [&choicesText](const std::string &choice) {
                          // separate the choices
                          choicesText += choicesText.empty() ? choice : ", " + choice;
                      });
        return " (" + choicesText + ", default " + commandOption.defaultText + ")";
    }

    // a text with a default names it
    if (commandOption.optionKindType == OptionKindType::TEXT && !commandOption.defaultText.empty()) {
        return " (default " + commandOption.defaultText + ")";
    }

    // the other options have no limits to show
    return {};
}

/*
 * Get the text of an option in the left column of the usage text.
 */
[[nodiscard]] std::string getLabelText(const CommandOption &commandOption)
{
    // an option with a value shows the name of its value
    if (commandOption.optionKindType == OptionKindType::FLAG) {
        return commandOption.name;
    }
    return commandOption.name + " " + commandOption.valueName;
}

/*
 * Parse the value of an option into the option and get false with the reason when the value is wrong.
 */
[[nodiscard]] bool parseValue(CommandOption &commandOption,
                              const std::string &value,
                              std::string &reason)
{
    // a text must be one of the choices when there are any
    if (commandOption.optionKindType == OptionKindType::TEXT) {
        const bool allowed = commandOption.choices.empty()
                             || std::find(commandOption.choices.cbegin(),
                                          commandOption.choices.cend(),
                                          value)
                                    != commandOption.choices.cend();
        if (!allowed) {
            reason = "option " + commandOption.name + " does not accept " + value;
            return false;
        }
        commandOption.text = value;
        return true;
    }

    // a number must be a number of its range
    uint64_t number = 0;
    if (!Utils::parseUint64(value, number)) {
        reason = "option " + commandOption.name + " needs a number, got " + value;
        return false;
    }
    if (number < commandOption.minimum || number > commandOption.maximum) {
        reason = "option " + commandOption.name + " needs a number from "
                 + std::to_string(commandOption.minimum) + " to "
                 + std::to_string(commandOption.maximum) + ", got " + value;
        return false;
    }
    commandOption.number = number;

    // value parsed successfully
    return true;
}

} // namespace

std::string_view fromOptionKindType(const OptionKindType optionKindType)
{
    switch (optionKindType) {
    case OptionKindType::FLAG: {
        return {"FLAG"};
    }
    case OptionKindType::TEXT: {
        return {"TEXT"};
    }
    case OptionKindType::NUMBER: {
        return {"NUMBER"};
    }
    case OptionKindType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

OptionKindType toOptionKindType(const std::string_view optionKindType)
{
    if (optionKindType == std::string_view("FLAG")) {
        return OptionKindType::FLAG;
    }
    if (optionKindType == std::string_view("TEXT")) {
        return OptionKindType::TEXT;
    }
    if (optionKindType == std::string_view("NUMBER")) {
        return OptionKindType::NUMBER;
    }
    return OptionKindType::UNKNOWN;
}

std::string_view fromParseStatusType(const ParseStatusType parseStatusType)
{
    switch (parseStatusType) {
    case ParseStatusType::PARSED: {
        return {"PARSED"};
    }
    case ParseStatusType::HELP_REQUESTED: {
        return {"HELP_REQUESTED"};
    }
    case ParseStatusType::VERSION_REQUESTED: {
        return {"VERSION_REQUESTED"};
    }
    case ParseStatusType::INVALID: {
        return {"INVALID"};
    }
    case ParseStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

ParseStatusType toParseStatusType(const std::string_view parseStatusType)
{
    if (parseStatusType == std::string_view("PARSED")) {
        return ParseStatusType::PARSED;
    }
    if (parseStatusType == std::string_view("HELP_REQUESTED")) {
        return ParseStatusType::HELP_REQUESTED;
    }
    if (parseStatusType == std::string_view("VERSION_REQUESTED")) {
        return ParseStatusType::VERSION_REQUESTED;
    }
    if (parseStatusType == std::string_view("INVALID")) {
        return ParseStatusType::INVALID;
    }
    return ParseStatusType::UNKNOWN;
}

CommandLine::CommandLine(const std::string_view programName, const std::string_view versionText)
    : programName(programName)
    , versionText(versionText)
    , commandOptions()
    , notes()
    , argumentsUsageText()
    , minimumArgumentCount(0)
    , maximumArgumentCount(0)
    , arguments()
{
    // every program answers --help and a program with a version answers --version
    this->addFlag(CommonSettings::HELP_OPTION, "print this usage text and exit");
    if (!this->versionText.empty()) {
        this->addFlag(CommonSettings::VERSION_OPTION, "print the version and exit");
    }
}

CommandLine::~CommandLine() {}

void CommandLine::addFlag(const std::string_view name, const std::string_view description)
{
    // add the option to the table
    CommandOption commandOption;
    commandOption.name = std::string(name);
    commandOption.optionKindType = OptionKindType::FLAG;
    commandOption.description = std::string(description);
    this->commandOptions.push_back(commandOption);
}

void CommandLine::addTextOption(const std::string_view name,
                                const std::string_view valueName,
                                const std::string_view description,
                                const std::string_view defaultText,
                                const std::vector<std::string> &choices)
{
    // add the option to the table
    CommandOption commandOption;
    commandOption.name = std::string(name);
    commandOption.optionKindType = OptionKindType::TEXT;
    commandOption.valueName = std::string(valueName);
    commandOption.description = std::string(description);
    commandOption.choices = choices;
    commandOption.defaultText = std::string(defaultText);
    commandOption.text = commandOption.defaultText;
    this->commandOptions.push_back(commandOption);
}

void CommandLine::addNumberOption(const std::string_view name,
                                  const std::string_view valueName,
                                  const std::string_view description,
                                  const uint64_t defaultNumber,
                                  const uint64_t minimum,
                                  const uint64_t maximum)
{
    // add the option to the table
    CommandOption commandOption;
    commandOption.name = std::string(name);
    commandOption.optionKindType = OptionKindType::NUMBER;
    commandOption.valueName = std::string(valueName);
    commandOption.description = std::string(description);
    commandOption.minimum = minimum;
    commandOption.maximum = maximum;
    commandOption.defaultNumber = defaultNumber;
    commandOption.number = defaultNumber;
    this->commandOptions.push_back(commandOption);
}

void CommandLine::setArguments(const std::string_view usageText,
                               const size_t minimumCount,
                               const size_t maximumCount)
{
    // keep the usage text and the allowed count
    this->argumentsUsageText = std::string(usageText);
    this->minimumArgumentCount = minimumCount;
    this->maximumArgumentCount = std::max(minimumCount, maximumCount);
}

void CommandLine::addNote(const std::string_view note)
{
    // add the line to the usage text
    this->notes.push_back(std::string(note));
}

ParseStatusType CommandLine::parseArguments(const std::vector<std::string> &givenArguments,
                                            std::string &reason)
{
    // start from the defaults
    this->reset();

    // a request for help or the version wins over every other argument
    const std::vector<std::string>::const_iterator optionsEnd
        = std::find(givenArguments.cbegin(),
                    givenArguments.cend(),
                    std::string(CommonSettings::OPTIONS_END));
    if (std::find(givenArguments.cbegin(), optionsEnd, std::string(CommonSettings::HELP_OPTION))
        != optionsEnd) {
        return ParseStatusType::HELP_REQUESTED;
    }
    if (!this->versionText.empty()
        && std::find(givenArguments.cbegin(),
                     optionsEnd,
                     std::string(CommonSettings::VERSION_OPTION))
               != optionsEnd) {
        return ParseStatusType::VERSION_REQUESTED;
    }

    // read the arguments one by one, an option takes the next argument as its value
    size_t argumentIndex = 0;
    bool optionsEnded = false;
    while (argumentIndex < givenArguments.size()) {
        const std::string &argument = givenArguments[argumentIndex];
        ++argumentIndex;

        // an argument after the end of the options is kept
        if (optionsEnded) {
            this->arguments.push_back(argument);
            continue;
        }

        // two dashes end the options
        if (argument == CommonSettings::OPTIONS_END) {
            optionsEnded = true;
            continue;
        }

        // an argument that is no option is kept
        const bool optionLike = argument.size() > CommonSettings::OPTION_PREFIX.size()
                                && argument.compare(0,
                                                    CommonSettings::OPTION_PREFIX.size(),
                                                    CommonSettings::OPTION_PREFIX)
                                       == 0;
        if (!optionLike) {
            this->arguments.push_back(argument);
            continue;
        }

        // the option must be in the table
        size_t optionIndex = 0;
        if (!this->getOptionIndexWithName(argument, optionIndex)) {
            reason = "unknown option " + argument;
            return ParseStatusType::INVALID;
        }
        CommandOption &commandOption = this->commandOptions[optionIndex];

        // a flag has no value
        commandOption.given = true;
        if (commandOption.optionKindType == OptionKindType::FLAG) {
            continue;
        }

        // the option must have a value
        if (argumentIndex >= givenArguments.size()) {
            reason = "option " + argument + " needs a value, " + commandOption.valueName;
            return ParseStatusType::INVALID;
        }
        const std::string &value = givenArguments[argumentIndex];
        ++argumentIndex;
        if (!parseValue(commandOption, value, reason)) {
            return ParseStatusType::INVALID;
        }
    }

    // the count of the arguments outside the options must fit
    if (this->arguments.size() < this->minimumArgumentCount) {
        reason = "expected " + this->argumentsUsageText + ", got "
                 + std::to_string(this->arguments.size()) + " of at least "
                 + std::to_string(this->minimumArgumentCount) + " arguments";
        return ParseStatusType::INVALID;
    }
    if (this->arguments.size() > this->maximumArgumentCount) {
        reason = "unexpected argument " + this->arguments[this->maximumArgumentCount];
        return ParseStatusType::INVALID;
    }

    // command line parsed successfully
    return ParseStatusType::PARSED;
}

bool CommandLine::parse(const int argc, char *argv[], int &exitCode)
{
    // collect the arguments without the program name
    std::vector<std::string> currentArguments;
    for (int argumentIndex = 1; argumentIndex < argc; ++argumentIndex) {
        currentArguments.push_back(argv[argumentIndex] != nullptr ? argv[argumentIndex] : "");
    }

    // parse them
    std::string reason;
    const ParseStatusType parseStatusType = this->parseArguments(currentArguments, reason);

    // a parsed command line lets the program go on
    exitCode = CommonSettings::SUCCEEDED_EXIT_CODE;
    if (parseStatusType == ParseStatusType::PARSED) {
        return true;
    }

    // the usage text answers a request for help on the standard output
    if (parseStatusType == ParseStatusType::HELP_REQUESTED) {
        Utils::printLine(this->getUsageText());
        return false;
    }

    // the version answers a request for the version on the standard output
    if (parseStatusType == ParseStatusType::VERSION_REQUESTED) {
        Utils::printLine(this->programName + " " + this->versionText);
        return false;
    }

    // the reason and the usage text answer a wrong command line on the standard error
    exitCode = this->refuse(reason);
    return false;
}

int CommandLine::refuse(const std::string &reason) const
{
    // name the reason and show the usage on the standard error
    Utils::printErrorLine(this->programName + ": " + reason);
    Utils::printErrorLine(this->getUsageText());

    // expose the exit code of a wrong command line
    return CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE;
}

std::string CommandLine::getUsageText() const
{
    // the usage line names the program and the arguments outside the options
    std::string usageText = "usage: " + this->programName + " [options]";
    if (!this->argumentsUsageText.empty()) {
        usageText += " " + this->argumentsUsageText;
    }

    // the left column is as wide as its longest label
    size_t labelWidth = 0;
    std::for_each(this->commandOptions.cbegin(),
                  this->commandOptions.cend(),
                  [&labelWidth](const CommandOption &commandOption) {
                      // keep the longest label
                      labelWidth = std::max(labelWidth, getLabelText(commandOption).size());
                  });

    // one line per option
    const std::string indentText(CommonSettings::USAGE_INDENT_SIZE, ' ');
    std::for_each(this->commandOptions.cbegin(),
                  this->commandOptions.cend(),
                  [&usageText, &indentText, labelWidth](const CommandOption &commandOption) {
                      // pad the label to the width of the column
                      const std::string labelText = getLabelText(commandOption);
                      const std::string paddingText(labelWidth - labelText.size()
                                                        + CommonSettings::OPTION_GAP_SIZE,
                                                    ' ');
                      usageText += "\n" + indentText + labelText + paddingText
                                   + commandOption.description + getLimitsText(commandOption);
                  });

    // the notes close the text
    std::for_each(this->notes.cbegin(),
                  this->notes.cend(),
                  [&usageText, &indentText](const std::string &note) {
                      // add the note
                      usageText += "\n" + indentText + note;
                  });

    // expose the usage text
    return usageText;
}

bool CommandLine::getGiven(const std::string_view name) const
{
    // the option must be in the table
    size_t optionIndex = 0;
    if (!this->getOptionIndexWithName(name, optionIndex)) {
        return false;
    }

    // expose the flag of the option
    return this->commandOptions[optionIndex].given;
}

bool CommandLine::getFlag(const std::string_view name) const
{
    // a flag is true when it is on the command line
    return this->getGiven(name);
}

std::string CommandLine::getText(const std::string_view name) const
{
    // the option must be in the table
    size_t optionIndex = 0;
    if (!this->getOptionIndexWithName(name, optionIndex)) {
        return {};
    }

    // expose the text
    return this->commandOptions[optionIndex].text;
}

std::string CommandLine::getTextOr(const std::string_view name, const std::string &text) const
{
    // a text of the command line wins
    return this->getGiven(name) ? this->getText(name) : text;
}

std::vector<std::string> CommandLine::getTextList(const std::string_view name) const
{
    // split the text at the commas, an empty item is no item
    std::vector<std::string> items;
    std::istringstream stream(this->getText(name));
    std::string item;
    while (std::getline(stream, item, ',')) {
        if (!item.empty()) {
            items.push_back(item);
        }
    }

    // expose the items
    return items;
}

uint64_t CommandLine::getNumber(const std::string_view name) const
{
    // the option must be in the table
    size_t optionIndex = 0;
    if (!this->getOptionIndexWithName(name, optionIndex)) {
        return 0;
    }

    // expose the number
    return this->commandOptions[optionIndex].number;
}

const std::vector<std::string> &CommandLine::getArguments() const
{
    // expose the arguments
    return this->arguments;
}

std::string CommandLine::getProgramName() const
{
    // expose the program name
    return this->programName;
}

bool CommandLine::getOptionIndexWithName(const std::string_view name, size_t &optionIndex) const
{
    // search the table
    const std::vector<CommandOption>::const_iterator iterator
        = std::find_if(this->commandOptions.cbegin(),
                       this->commandOptions.cend(),
                       [name](const CommandOption &commandOption) {
                           // compare the names
                           return commandOption.name == name;
                       });

    // the table must hold the option
    if (iterator == this->commandOptions.cend()) {
        return false;
    }

    // expose the index
    optionIndex = static_cast<size_t>(std::distance(this->commandOptions.cbegin(), iterator));

    // option found successfully
    return true;
}

void CommandLine::reset()
{
    // forget the last parse, the defaults stay
    this->arguments.clear();
    std::for_each(this->commandOptions.begin(),
                  this->commandOptions.end(),
                  [](CommandOption &commandOption) {
                      // the option is not given and has its default
                      commandOption.given = false;
                      commandOption.text = commandOption.defaultText;
                      commandOption.number = commandOption.defaultNumber;
                  });
}

} // namespace netcom::CommandLine
