#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"

using namespace netcom;

class TestCommandLine
{
public:
    /*
     * Command line test fixture.
     */
    TestCommandLine()
        : commandLine("netcom_demo", "1.2.3")
        , reason()
    {
        // initialize the option table
        this->commandLine.addFlag("--verbose", "print every step");
        this->commandLine.addTextOption("--name", "NAME", "name of the run", "demo");
        const std::vector<std::string> modeChoices = {"fast", "slow"};
        this->commandLine.addTextOption("--mode", "MODE", "mode of the run", "fast", modeChoices);
        this->commandLine.addNumberOption("--count", "N", "number of runs", 3, 1, 10);
        this->commandLine.setArguments("[FILE...]", 0, 2);
    }
    ~TestCommandLine() = default;

    /*
     * Get the words of a text that the spaces separate.
     */
    [[nodiscard]] static std::vector<std::string> getWords(const std::string &text)
    {
        // read the words one by one
        std::vector<std::string> words;
        std::istringstream stream(text);
        std::string word;
        while (stream >> word) {
            words.push_back(word);
        }

        // expose the words
        return words;
    }

    // delete copy and move operators
    TestCommandLine(const TestCommandLine &other) = delete;
    TestCommandLine &operator=(const TestCommandLine &other) = delete;
    TestCommandLine(TestCommandLine &&other) noexcept = delete;
    TestCommandLine &operator=(TestCommandLine &&other) noexcept = delete;

protected:
    CommandLine::CommandLine commandLine; // command line under test
    std::string reason;                   // reason of the last invalid command line
};

TEST_CASE_METHOD(TestCommandLine,
                 "Command line without arguments gives the defaults",
                 "[CommandLine][testDefaults]")
{
    // parse an empty command line
    REQUIRE(commandLine.parseArguments({}, reason) == CommandLine::ParseStatusType::PARSED);

    // check the defaults
    REQUIRE_FALSE(commandLine.getFlag("--verbose"));
    REQUIRE(commandLine.getText("--name") == "demo");
    REQUIRE(commandLine.getText("--mode") == "fast");
    REQUIRE(commandLine.getNumber("--count") == static_cast<uint64_t>(3));
    REQUIRE(commandLine.getArguments().empty());
    REQUIRE_FALSE(commandLine.getGiven("--name"));
    REQUIRE(commandLine.getProgramName() == "netcom_demo");
}

TEST_CASE_METHOD(TestCommandLine,
                 "Command line sets flags, texts, numbers and arguments",
                 "[CommandLine][testValues]")
{
    // parse a command line with every kind of option
    const std::vector<std::string> arguments = getWords(
        "first.bin --verbose --name alpha --mode slow --count 0x0A second.bin");
    REQUIRE(commandLine.parseArguments(arguments, reason) == CommandLine::ParseStatusType::PARSED);

    // check the values
    REQUIRE(commandLine.getFlag("--verbose"));
    REQUIRE(commandLine.getText("--name") == "alpha");
    REQUIRE(commandLine.getText("--mode") == "slow");
    REQUIRE(commandLine.getNumber("--count") == static_cast<uint64_t>(10));
    REQUIRE(commandLine.getGiven("--count"));
    REQUIRE(commandLine.getArguments() == std::vector<std::string>({"first.bin", "second.bin"}));
}

TEST_CASE_METHOD(TestCommandLine,
                 "Text option splits at the commas without the empty items",
                 "[CommandLine][testTextList]")
{
    // a list with an empty item and a trailing comma
    REQUIRE(commandLine.parseArguments({"--name", "site1.,,site2.,"}, reason)
            == CommandLine::ParseStatusType::PARSED);
    REQUIRE(commandLine.getTextList("--name") == std::vector<std::string>({"site1.", "site2."}));

    // an empty text and an unknown option give no item, the default gives one
    REQUIRE(commandLine.parseArguments({"--name", ""}, reason)
            == CommandLine::ParseStatusType::PARSED);
    REQUIRE(commandLine.getTextList("--name").empty());
    REQUIRE(commandLine.getTextList("--unknown").empty());
    REQUIRE(commandLine.parseArguments({}, reason) == CommandLine::ParseStatusType::PARSED);
    REQUIRE(commandLine.getTextList("--name") == std::vector<std::string>({"demo"}));
}

TEST_CASE_METHOD(TestCommandLine,
                 "Text that depends on other options holds until the option is given",
                 "[CommandLine][testTextOr]")
{
    // an option that is not on the command line leaves the other text, its own default does not count
    REQUIRE(commandLine.parseArguments({}, reason) == CommandLine::ParseStatusType::PARSED);
    REQUIRE(commandLine.getTextOr("--name", "node2") == "node2");

    // a text of the command line wins, also an empty one
    REQUIRE(commandLine.parseArguments({"--name", "alpha"}, reason)
            == CommandLine::ParseStatusType::PARSED);
    REQUIRE(commandLine.getTextOr("--name", "node2") == "alpha");
    REQUIRE(commandLine.parseArguments({"--name", ""}, reason)
            == CommandLine::ParseStatusType::PARSED);
    REQUIRE(commandLine.getTextOr("--name", "node2").empty());
}

TEST_CASE_METHOD(TestCommandLine, "Second parse forgets the first one", "[CommandLine][testReset]")
{
    // parse a command line with values and then one without
    REQUIRE(
        commandLine.parseArguments({"--verbose", "--name", "alpha", "--count", "7", "file"}, reason)
        == CommandLine::ParseStatusType::PARSED);
    REQUIRE(commandLine.parseArguments({}, reason) == CommandLine::ParseStatusType::PARSED);

    // check that the defaults are back
    REQUIRE_FALSE(commandLine.getFlag("--verbose"));
    REQUIRE(commandLine.getText("--name") == "demo");
    REQUIRE(commandLine.getNumber("--count") == static_cast<uint64_t>(3));
    REQUIRE(commandLine.getArguments().empty());
}

TEST_CASE_METHOD(TestCommandLine,
                 "Help and version win over every other argument",
                 "[CommandLine][testHelpVersion]")
{
    // the help request wins even next to a wrong option
    REQUIRE(commandLine.parseArguments({"--bogus", "--help"}, reason)
            == CommandLine::ParseStatusType::HELP_REQUESTED);
    REQUIRE(commandLine.parseArguments({"--count", "99", "--version"}, reason)
            == CommandLine::ParseStatusType::VERSION_REQUESTED);

    // the arguments after two dashes are no requests
    REQUIRE(commandLine.parseArguments({"--", "--help"}, reason)
            == CommandLine::ParseStatusType::PARSED);
    REQUIRE(commandLine.getArguments() == std::vector<std::string>({"--help"}));
}

TEST_CASE_METHOD(TestCommandLine,
                 "Command line without a version has no version option",
                 "[CommandLine][testWithoutVersion]")
{
    // build a command line with an empty version text
    CommandLine::CommandLine plainCommandLine("netcom_plain", "");
    REQUIRE(plainCommandLine.parseArguments({"--version"}, reason)
            == CommandLine::ParseStatusType::INVALID);
    REQUIRE(reason == "unknown option --version");
    REQUIRE(plainCommandLine.getUsageText().find("--version") == std::string::npos);
}

TEST_CASE_METHOD(TestCommandLine,
                 "Invalid command lines are refused with a reason",
                 "[CommandLine][testInvalid]")
{
    // check every kind of mistake
    struct InvalidCase
    {
        std::vector<std::string> arguments; // wrong command line
        std::string reason;                 // reason that the parse names
    };
    static const std::vector<InvalidCase> invalidCases
        = {{{"--bogus"}, "unknown option --bogus"},
           {{"-v"}, "unknown option -v"},
           {{"--name"}, "option --name needs a value, NAME"},
           {{"--count", "x"}, "option --count needs a number, got x"},
           {{"--count", "0"}, "option --count needs a number from 1 to 10, got 0"},
           {{"--count", "11"}, "option --count needs a number from 1 to 10, got 11"},
           {{"--count", "-1"}, "option --count needs a number, got -1"},
           {{"--count", ""}, "option --count needs a number, got "},
           {{"--mode", "medium"}, "option --mode does not accept medium"},
           {{"a", "b", "c"}, "unexpected argument c"}};
    std::for_each(invalidCases.cbegin(),
                  invalidCases.cend(),
                  [this](const InvalidCase &invalidCase) {
                      // the command line must be invalid and name its reason
                      CAPTURE(invalidCase.arguments);
                      REQUIRE(commandLine.parseArguments(invalidCase.arguments, reason)
                              == CommandLine::ParseStatusType::INVALID);
                      REQUIRE(reason == invalidCase.reason);
                  });
}

TEST_CASE_METHOD(TestCommandLine,
                 "Command line needs its minimum count of arguments",
                 "[CommandLine][testMinimumArguments]")
{
    // ask for one argument at least
    commandLine.setArguments("FILE", 1, 1);
    REQUIRE(commandLine.parseArguments({}, reason) == CommandLine::ParseStatusType::INVALID);
    REQUIRE(reason == "expected FILE, got 0 of at least 1 arguments");
    REQUIRE(commandLine.parseArguments({"file"}, reason) == CommandLine::ParseStatusType::PARSED);
}

TEST_CASE_METHOD(TestCommandLine,
                 "Command line without arguments refuses one",
                 "[CommandLine][testNoArguments]")
{
    // build a command line that takes no argument
    CommandLine::CommandLine plainCommandLine("netcom_plain", "");
    REQUIRE(plainCommandLine.parseArguments({"extra"}, reason)
            == CommandLine::ParseStatusType::INVALID);
    REQUIRE(reason == "unexpected argument extra");
}

TEST_CASE_METHOD(TestCommandLine,
                 "Usage text has the usage line and one line per option",
                 "[CommandLine][testUsageText]")
{
    // check the whole text
    REQUIRE(commandLine.getUsageText()
            == "usage: netcom_demo [options] [FILE...]\n"
               "  --help       print this usage text and exit\n"
               "  --version    print the version and exit\n"
               "  --verbose    print every step\n"
               "  --name NAME  name of the run (default demo)\n"
               "  --mode MODE  mode of the run (fast, slow, default fast)\n"
               "  --count N    number of runs (1 to 10, default 3)");
}

TEST_CASE_METHOD(TestCommandLine,
                 "Usage text of a command line without options names only help",
                 "[CommandLine][testUsageTextPlain]")
{
    // check the common form of a program without options
    CommandLine::CommandLine plainCommandLine("netcom_example_01_hello", "");
    REQUIRE(plainCommandLine.getUsageText()
            == "usage: netcom_example_01_hello [options]\n"
               "  --help  print this usage text and exit");
}

TEST_CASE_METHOD(TestCommandLine, "Notes close the usage text", "[CommandLine][testNotes]")
{
    // add a note and check the last line
    commandLine.addNote("commands: one, two");
    const std::string usageText = commandLine.getUsageText();
    REQUIRE(usageText.substr(usageText.size() - std::string("  commands: one, two").size())
            == "  commands: one, two");
}

TEST_CASE_METHOD(TestCommandLine,
                 "Unknown option names give empty values",
                 "[CommandLine][testUnknownName]")
{
    // ask for options that the table does not hold
    REQUIRE_FALSE(commandLine.getGiven("--missing"));
    REQUIRE_FALSE(commandLine.getFlag("--missing"));
    REQUIRE(commandLine.getText("--missing").empty());
    REQUIRE(commandLine.getNumber("--missing") == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestCommandLine,
                 "Parse of main answers with the exit code",
                 "[CommandLine][testParseMain]")
{
    // a valid command line lets the program go on
    int exitCode = CommonSettings::FAILED_EXIT_CODE;
    char programName[] = "netcom_demo";
    char countOption[] = "--count";
    char countValue[] = "5";
    char *validArguments[] = {programName, countOption, countValue};
    REQUIRE(commandLine.parse(3, validArguments, exitCode));
    REQUIRE(exitCode == CommonSettings::SUCCEEDED_EXIT_CODE);
    REQUIRE(commandLine.getNumber("--count") == static_cast<uint64_t>(5));

    // a request for help ends the program with the exit code 0
    char helpOption[] = "--help";
    char *helpArguments[] = {programName, helpOption};
    exitCode = CommonSettings::FAILED_EXIT_CODE;
    REQUIRE_FALSE(commandLine.parse(2, helpArguments, exitCode));
    REQUIRE(exitCode == CommonSettings::SUCCEEDED_EXIT_CODE);

    // a request for the version ends the program with the exit code 0
    char versionOption[] = "--version";
    char *versionArguments[] = {programName, versionOption};
    exitCode = CommonSettings::FAILED_EXIT_CODE;
    REQUIRE_FALSE(commandLine.parse(2, versionArguments, exitCode));
    REQUIRE(exitCode == CommonSettings::SUCCEEDED_EXIT_CODE);

    // an unknown option ends the program with the exit code 64
    char unknownOption[] = "--bogus";
    char *unknownArguments[] = {programName, unknownOption};
    exitCode = CommonSettings::SUCCEEDED_EXIT_CODE;
    REQUIRE_FALSE(commandLine.parse(2, unknownArguments, exitCode));
    REQUIRE(exitCode == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);
    REQUIRE(exitCode == 64);
}

TEST_CASE_METHOD(TestCommandLine,
                 "Refusal by the program ends with the exit code 64",
                 "[CommandLine][refuse]")
{
    // a reason that only the program can judge gets the exit code of a wrong command line
    std::vector<std::string> arguments = {"input.txt"};
    REQUIRE(commandLine.parseArguments(arguments, reason) == CommandLine::ParseStatusType::PARSED);
    REQUIRE(commandLine.refuse("the file input.txt is not of this program")
            == CommonSettings::INVALID_COMMAND_LINE_EXIT_CODE);

    // the refusal keeps the parsed arguments
    REQUIRE(commandLine.getArguments() == arguments);
}

TEST_CASE_METHOD(TestCommandLine,
                 "Enum converters of the command line round trip",
                 "[CommandLine][testConverters]")
{
    // convert every option kind and parse status
    static const std::vector<CommandLine::OptionKindType> optionKindTypes
        = {CommandLine::OptionKindType::UNKNOWN,
           CommandLine::OptionKindType::FLAG,
           CommandLine::OptionKindType::TEXT,
           CommandLine::OptionKindType::NUMBER};
    std::for_each(optionKindTypes.cbegin(),
                  optionKindTypes.cend(),
                  [](const CommandLine::OptionKindType optionKindType) {
                      // the text names the kind
                      REQUIRE(CommandLine::toOptionKindType(
                                  CommandLine::fromOptionKindType(optionKindType))
                              == optionKindType);
                  });
    static const std::vector<CommandLine::ParseStatusType> parseStatusTypes
        = {CommandLine::ParseStatusType::UNKNOWN,
           CommandLine::ParseStatusType::PARSED,
           CommandLine::ParseStatusType::HELP_REQUESTED,
           CommandLine::ParseStatusType::VERSION_REQUESTED,
           CommandLine::ParseStatusType::INVALID};
    std::for_each(parseStatusTypes.cbegin(),
                  parseStatusTypes.cend(),
                  [](const CommandLine::ParseStatusType parseStatusType) {
                      // the text names the status
                      REQUIRE(CommandLine::toParseStatusType(
                                  CommandLine::fromParseStatusType(parseStatusType))
                              == parseStatusType);
                  });
    REQUIRE(CommandLine::toOptionKindType("bogus") == CommandLine::OptionKindType::UNKNOWN);
    REQUIRE(CommandLine::toParseStatusType("bogus") == CommandLine::ParseStatusType::UNKNOWN);
}
