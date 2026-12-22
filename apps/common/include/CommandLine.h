#ifndef NETCOM_COMMAND_LINE_H
#define NETCOM_COMMAND_LINE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace netcom::CommandLine {

/*
 * Option kind type.
 */
enum class OptionKindType : uint8_t {
    UNKNOWN = 0, // unknown option kind
    FLAG = 1,    // option without a value
    TEXT = 2,    // option with a text value
    NUMBER = 3,  // option with a decimal or 0x prefixed hexadecimal number
};

/*
 * Option kind type to string.
 */
std::string_view fromOptionKindType(OptionKindType optionKindType);

/*
 * String to option kind type.
 */
OptionKindType toOptionKindType(std::string_view optionKindType);

/*
 * Parse status type.
 */
enum class ParseStatusType : uint8_t {
    UNKNOWN = 0,           // unknown parse status
    PARSED = 1,            // command line is valid and the program goes on
    HELP_REQUESTED = 2,    // command line asks for the usage text
    VERSION_REQUESTED = 3, // command line asks for the version
    INVALID = 4,           // command line is wrong
};

/*
 * Parse status type to string.
 */
std::string_view fromParseStatusType(ParseStatusType parseStatusType);

/*
 * String to parse status type.
 */
ParseStatusType toParseStatusType(std::string_view parseStatusType);

/*
 * Option of a command line with its description, its limits and the value that the parse found.
 */
struct CommandOption
{
    std::string name;                                        // option name with its two dashes
    OptionKindType optionKindType = OptionKindType::UNKNOWN; // kind of the value
    std::string valueName;            // placeholder of the value in the usage text
    std::string description;          // description in the usage text
    std::vector<std::string> choices; // allowed texts of a text option, empty for any text
    uint64_t minimum = 0;             // smallest number of a number option
    uint64_t maximum = 0;             // largest number of a number option
    bool given = false;               // option is on the command line
    std::string defaultText;          // text of a text option that is not on the command line
    uint64_t defaultNumber = 0;       // number of a number option that is not on the command line
    std::string text;                 // text value, the default before a parse
    uint64_t number = 0;              // number value, the default before a parse
};

class CommandLine final
{
public:
    /*
     * Command line of a program with an option table, its usage text, --help and --version.
     * The usage text has the one common form: the usage line and one line per option.
     * An empty version text leaves --version out of the table.
     */
    explicit CommandLine(std::string_view programName, std::string_view versionText);
    ~CommandLine();

    // delete copy constructor and copy assignment operator
    CommandLine(const CommandLine &) = delete;
    CommandLine &operator=(const CommandLine &) = delete;

    // delete move constructor and move assignment operator
    CommandLine(CommandLine &&) = delete;
    CommandLine &operator=(CommandLine &&) = delete;

public:
    /*
     * Add an option without a value.
     */
    void addFlag(std::string_view name, std::string_view description);

    /*
     * Add an option with a text value, the choices limit the text unless they are empty.
     */
    void addTextOption(std::string_view name,
                       std::string_view valueName,
                       std::string_view description,
                       std::string_view defaultText,
                       const std::vector<std::string> &choices = std::vector<std::string>());

    /*
     * Add an option with a number from the minimum to the maximum.
     */
    void addNumberOption(std::string_view name,
                         std::string_view valueName,
                         std::string_view description,
                         uint64_t defaultNumber,
                         uint64_t minimum,
                         uint64_t maximum);

    /*
     * Set the arguments that stand outside the options, their usage text and the count that is allowed.
     */
    void setArguments(std::string_view usageText, size_t minimumCount, size_t maximumCount);

    /*
     * Add a line to the end of the usage text, such as the description of a command.
     */
    void addNote(std::string_view note);

    /*
     * Parse the arguments without the program name and get what they ask for.
     * The reason of an invalid command line goes to the text, the option values are set only for a parsed one.
     */
    [[nodiscard]] ParseStatusType parseArguments(const std::vector<std::string> &givenArguments,
                                                 std::string &reason);

    /*
     * Parse the command line of main and get true when the program goes on.
     * A request for the usage text or the version is answered on the standard output with the exit code 0.
     * A wrong command line gets the reason and the usage text on the standard error with the exit code 64.
     */
    [[nodiscard]] bool parse(int argc, char *argv[], int &exitCode);

    /*
     * Refuse a command line for a reason that only the program can judge, such as an unknown command word.
     * The reason and the usage text go to the standard error, the exit code is 64.
     */
    [[nodiscard]] int refuse(const std::string &reason) const;

public:
    /*
     * Get the usage text, the usage line and one line per option.
     */
    [[nodiscard]] std::string getUsageText() const;

    /*
     * Get whether the option is on the command line.
     */
    [[nodiscard]] bool getGiven(std::string_view name) const;

    /*
     * Get whether the flag is on the command line.
     */
    [[nodiscard]] bool getFlag(std::string_view name) const;

    /*
     * Get the text of a text option, its default when the option is not on the command line.
     */
    [[nodiscard]] std::string getText(std::string_view name) const;

    /*
     * Get the text of a text option that is on the command line, otherwise a text that depends on other options.
     */
    [[nodiscard]] std::string getTextOr(std::string_view name, const std::string &text) const;

    /*
     * Get the comma separated items of a text option without the empty ones, none for an empty text.
     */
    [[nodiscard]] std::vector<std::string> getTextList(std::string_view name) const;

    /*
     * Get the number of a number option, its default when the option is not on the command line.
     */
    [[nodiscard]] uint64_t getNumber(std::string_view name) const;

    /*
     * Get the arguments that stand outside the options.
     */
    [[nodiscard]] const std::vector<std::string> &getArguments() const;

    /*
     * Get the name of the program.
     */
    [[nodiscard]] std::string getProgramName() const;

private:
    /*
     * Find the option with the name and get false when the table has none.
     */
    [[nodiscard]] bool getOptionIndexWithName(std::string_view name, size_t &optionIndex) const;

    /*
     * Reset the options to their defaults before a parse.
     */
    void reset();

private:
    const std::string programName;             // name of the program in the usage line
    const std::string versionText;             // version of the program, empty for none
    std::vector<CommandOption> commandOptions; // option table in the order of its usage lines
    std::vector<std::string> notes;            // lines at the end of the usage text
    std::string argumentsUsageText;            // usage text of the arguments outside the options
    size_t minimumArgumentCount;               // fewest arguments outside the options
    size_t maximumArgumentCount;               // most arguments outside the options
    std::vector<std::string> arguments;        // arguments outside the options of the last parse
};

} // namespace netcom::CommandLine

#endif // NETCOM_COMMAND_LINE_H
