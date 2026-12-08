#ifndef NETCOM_CLI_APPLICATION_H
#define NETCOM_CLI_APPLICATION_H

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "../../../message/include/Envelope.h"
#include "../include/CommandLine.h"

namespace netcom::CliApplication {

/*
 * Command type.
 */
enum class CommandType : uint8_t {
    UNKNOWN = 0,      // unknown command
    CAPABILITIES = 1, // print what the linked libzmq supports
    DUMP = 7,         // print a MessagePack file as text
};

/*
 * Command type to string.
 */
std::string_view fromCommandType(CommandType commandType);

/*
 * String to command type.
 */
CommandType toCommandType(std::string_view commandType);

/*
 * Option type.
 */
enum class OptionType : uint8_t {
    UNKNOWN = 0,   // unknown option
    ENVELOPE = 12, // file of dump is an envelope
};

/*
 * Option type to string.
 */
std::string_view fromOptionType(OptionType optionType);

/*
 * String to option type.
 */
OptionType toOptionType(std::string_view optionType);

/*
 * Add the options of netcom_cli and the list of its commands to the option table.
 */
void addOptions(CommandLine::CommandLine &commandLine);

class CliApplication final
{
public:
    /*
     * The commands of netcom_cli: capabilities, keygen, ping, control, send, listen and dump.
     * Each command prints its result lines, keeps them for the caller and gets 0 for success, 1 for a failed run and 64 for misuse.
     */
    CliApplication();
    ~CliApplication();

    // delete copy constructor and copy assignment operator
    CliApplication(const CliApplication &) = delete;
    CliApplication &operator=(const CliApplication &) = delete;

    // delete move constructor and move assignment operator
    CliApplication(CliApplication &&) = delete;
    CliApplication &operator=(CliApplication &&) = delete;

public:
    /*
     * Run the command of a parsed command line and get the exit code.
     */
    [[nodiscard]] int run(const CommandLine::CommandLine &commandLine);

    /*
     * Print the capabilities of the linked libzmq.
     */
    [[nodiscard]] int runCapabilities();

    /*
     * Print a MessagePack file as text, or as an envelope with its fields.
     */
    [[nodiscard]] int runDump(const std::string &path, bool envelopeWanted);

public:
    /*
     * Get the lines that the commands printed, in their order.
     */
    [[nodiscard]] const std::vector<std::string> &getOutputLines() const;

private:
    /*
     * Print a line and keep it for the caller.
     */
    void addOutputLine(const std::string &line);

    /*
     * Print the fields of an envelope and the text of its body.
     */
    void addEnvelopeLines(const std::string &prefix, const Envelope::Envelope &envelope);

private:
    std::vector<std::string> outputLines; // lines that the commands printed
};

} // namespace netcom::CliApplication

#endif // NETCOM_CLI_APPLICATION_H
