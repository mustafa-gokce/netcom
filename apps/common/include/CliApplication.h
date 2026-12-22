#ifndef NETCOM_CLI_APPLICATION_H
#define NETCOM_CLI_APPLICATION_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../../../core/include/Clock.h"
#include "../../../core/include/Definitions.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../message/include/Envelope.h"
#include "../../../patterns/include/SubscriberHandler.h"
#include "../../../transport/include/Context.h"
#include "../include/CommandLine.h"

namespace netcom::CliApplication {

/*
 * Command type.
 */
enum class CommandType : uint8_t {
    UNKNOWN = 0,      // unknown command
    CAPABILITIES = 1, // print what the linked libzmq supports
    KEYGEN = 2,       // write a CURVE key pair
    PING = 3,         // ask a control endpoint for its status
    CONTROL = 4,      // send a control command to a control endpoint
    SEND = 5,         // send heartbeat messages
    LISTEN = 6,       // print received publications or messages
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
    DIRECTORY = 1, // directory of the key files of keygen
    NAME = 2,      // name of the key pair of keygen
    TOPIC = 3,     // topic of the publications of send
    COUNT = 4,     // messages that send sends
    WAIT = 5,      // wait of send for the first subscription
    ATTEMPTS = 6,  // requests that ping sends
    TIMEOUT = 7,   // wait of ping and control for each answer
    LIMIT = 8,     // publications after which listen ends
    SECONDS = 9,   // run time after which listen ends
    DELAY = 10,    // pause of listen after every publication
    CSV = 11,      // file of the counts of listen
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

/*
 * Options of the listen command.
 */
struct ListenOptions
{
    Definitions::SocketType socketType = Definitions::SocketType::UNKNOWN; // SUB or PULL
    std::string endpoint;    // endpoint that the listener connects to or binds
    std::string prefix;      // topic prefix of a subscriber, empty for every topic
    uint64_t limitCount = 0; // publications after which the listener ends, zero for no limit
    uint64_t seconds = 0;    // run time after which the listener ends, zero for no limit
    std::chrono::milliseconds delay
        = std::chrono::milliseconds::zero(); // pause after every publication
    std::string csvPath;                     // file for the counts per second, empty for none
};

/*
 * Options of the send command.
 */
struct SendOptions
{
    Definitions::SocketType socketType = Definitions::SocketType::UNKNOWN; // PUB or PUSH
    std::string endpoint; // endpoint that the sender binds or connects to
    std::string text;     // name that the heartbeat messages carry
    std::string topic;    // topic of the publications
    uint64_t count = 1;   // messages to send
    std::chrono::milliseconds wait
        = std::chrono::milliseconds::zero(); // wait for the first subscription
};

class CliApplication final : public SubscriberHandler::SubscriberHandler
{
public:
    /*
     * The commands of netcom_cli: capabilities, keygen, ping, control, send, listen and dump.
     * Each command prints its result lines, keeps them for the caller and gets 0 for success, 1 for a failed run and 64 for misuse.
     */
    explicit CliApplication(Context::Context &context, const Clock::Clock &clock);
    ~CliApplication() final;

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
     * Generate a CURVE key pair and store it in the directory, only the public key is printed.
     */
    [[nodiscard]] int runKeygen(const std::string &directory, const std::string &name);

    /*
     * Ask the control endpoint for its status the attempt count of times and print the answer times.
     */
    [[nodiscard]] int runPing(const std::string &endpoint,
                              uint64_t attemptCount,
                              std::chrono::milliseconds timeout);

    /*
     * Send a control command to the control endpoint with bounded retries and print the answer.
     */
    [[nodiscard]] int runControl(const std::string &endpoint,
                                 ControlMessages::ControlCommandType controlCommandType,
                                 std::chrono::milliseconds timeout);

    /*
     * Send heartbeat messages through a publisher or a pusher.
     */
    [[nodiscard]] int runSend(const SendOptions &sendOptions);

    /*
     * Receive publications through a subscriber or messages through a puller and print them with the gaps.
     */
    [[nodiscard]] int runListen(const ListenOptions &listenOptions);

    /*
     * Print a MessagePack file as text, or as an envelope with its fields.
     */
    [[nodiscard]] int runDump(const std::string &path, bool envelopeWanted);

    /*
     * Listen for a publication that the subscriber received.
     */
    void onReceivedPublication(const std::string &topic, const Envelope::Envelope &envelope) final;

    /*
     * Listen for a gap in the sequence of a topic.
     */
    void onReceivedGap(const std::string &topic, uint64_t firstMissing, uint64_t lastMissing) final;

public:
    /*
     * Get the lines that the commands printed, in their order.
     */
    [[nodiscard]] const std::vector<std::string> &getOutputLines() const;

    /*
     * Get the number of publications and messages that the listener received.
     */
    [[nodiscard]] uint64_t getReceivedCount() const;

    /*
     * Get the number of publications that the listener missed.
     */
    [[nodiscard]] uint64_t getMissedCount() const;

private:
    /*
     * Print a line and keep it for the caller.
     */
    void addOutputLine(const std::string &line);

    /*
     * Print the fields of an envelope and the text of its body.
     */
    void addEnvelopeLines(const std::string &prefix, const Envelope::Envelope &envelope);

    /*
     * Count one received publication or message at the second of the run and print it.
     */
    void addReceived(const std::string &topic, const Envelope::Envelope &envelope);

    /*
     * Write the counts per second of the listener to the file.
     */
    [[nodiscard]] bool writeCsv(const std::string &path) const;

private:
    Context::Context &context;            // reference to context
    const Clock::Clock &clock;            // reference for clock
    std::vector<std::string> outputLines; // lines that the commands printed
    uint64_t receivedCount;               // publications and messages that the listener received
    uint64_t missedCount;                 // publications that the listener missed
    std::chrono::milliseconds delay;      // pause of the listener after every publication
    std::chrono::milliseconds listenStartTime;      // steady time at which the listener started
    std::map<uint64_t, uint64_t> receivedPerSecond; // received count of every second of the listener
    std::map<uint64_t, uint64_t> missedPerSecond;   // missed count of every second of the listener
};

} // namespace netcom::CliApplication

#endif // NETCOM_CLI_APPLICATION_H
