#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../transport/include/Capability.h"

/*
 * Wait up to the timeout for the condition and get false when it still fails.
 */
[[nodiscard]] bool waitUntil(std::chrono::milliseconds timeout,
                             const std::function<bool()> &condition);

/*
 * Print a PASS or FAIL line with the text and count a failure.
 */
void printCheck(const std::string &text, bool correct, size_t &mismatchCount);

/*
 * Set an integer option through the C API and print the reason when libzmq refuses it.
 */
[[nodiscard]] bool setOption(void *socket, int option, const char *optionName, int value);

/*
 * Set the rate, the recovery window and the hops of a PGM socket, get false when libzmq refuses one.
 */
[[nodiscard]] bool setFeedOptions(void *socket, int rate, int recoveryInterval, int hops);

/*
 * Bind or connect through the C API and print the errno with its text when libzmq refuses it.
 */
[[nodiscard]] bool attachSocket(void *socket, const std::string &endpoint, bool bind);

/*
 * Send one quote of a single frame without waiting, get false when libzmq refuses it.
 */
[[nodiscard]] bool sendQuote(void *socket, const std::string &quote);

/*
 * Read every quote that waits in the SUB, keep the sequences of the quotes and count the probes.
 */
void readQuotes(void *socket, std::set<uint64_t> &sequences, size_t &probeCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockFeedPlan
{
    // texts and timing of the market data feed of the example
    static constexpr std::string_view quoteTopic = "md.EURUSD "; // topic at the start of every quote
    static constexpr std::string_view probeQuote
        = "md.EURUSD probe";                                   // quote that shows the SUB is ready
    static constexpr std::string_view loopbackPrefix = "127."; // start of a loopback address
    static constexpr std::chrono::milliseconds probePeriod = std::chrono::milliseconds(50);
    static constexpr std::chrono::milliseconds probeTimeout = std::chrono::milliseconds(5000);
    static constexpr std::chrono::milliseconds quietPeriod = std::chrono::milliseconds(3000);
    static constexpr std::chrono::milliseconds readPeriod = std::chrono::milliseconds(1);
};

} // namespace

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t defaultQuoteCount = 40;
    static constexpr uint64_t maximumQuoteCount = 100000;
    static constexpr uint64_t defaultRate = 100;
    static constexpr uint64_t maximumRate = 1000000;
    static constexpr uint64_t defaultRecoveryInterval = 10000;
    static constexpr uint64_t maximumRecoveryInterval = 600000;
    static constexpr uint64_t maximumHops = 255;
    CommandLine::CommandLine commandLine("netcom_example_45_pgm_feed", "");
    commandLine.addTextOption("--interface",
                              "NAME",
                              "interface of the endpoint by address; a name such as lo is refused "
                              "with EINVAL",
                              Settings::LOOPBACK_ADDRESS);
    commandLine.addFlag("--raw",
                        "pgm:// instead of epgm://, needs CAP_NET_RAW: outside the multicast lab "
                        "the process aborts");
    commandLine.addNumberOption("--messages",
                                "N",
                                "quotes that the PUB sends",
                                defaultQuoteCount,
                                1,
                                maximumQuoteCount);
    commandLine.addNumberOption("--rate",
                                "KBITS",
                                "ZMQ_RATE in kilobits per second, the send rate of PGM, below 12 "
                                "OpenPGM aborts",
                                defaultRate,
                                1,
                                maximumRate);
    commandLine.addNumberOption("--recovery",
                                "MSEC",
                                "ZMQ_RECOVERY_IVL in milliseconds, the window that repairs a NAK",
                                defaultRecoveryInterval,
                                1,
                                maximumRecoveryInterval);
    commandLine.addNumberOption("--hops",
                                "N",
                                "ZMQ_MULTICAST_HOPS, the TTL of the PGM packets",
                                Settings::MULTICAST_HOPS,
                                1,
                                maximumHops);
    commandLine.addNumberOption("--port",
                                "PORT",
                                "port of the group, the UDP port of epgm",
                                Settings::PGM_FEED_PORT,
                                1024,
                                65535);
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const std::string interface = commandLine.getText("--interface");
    const uint64_t quoteCount = commandLine.getNumber("--messages");
    const bool loopbackInterface = interface.compare(0,
                                                     MockFeedPlan::loopbackPrefix.size(),
                                                     MockFeedPlan::loopbackPrefix)
                                   == 0;

    // this build must have the PGM transports
    size_t mismatchCount = 0;
    const Capability::CapabilityReport capabilityReport = Capability::getCapabilityReport();
    Utils::printLine(Capability::getCapabilityText(capabilityReport));
    Utils::printLine(Capability::getTransportText(capabilityReport));
    printCheck("zmq_has(\"pgm\") is 1 in this build", capabilityReport.pgmAvailable, mismatchCount);
    if (!capabilityReport.pgmAvailable) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // one endpoint for the PUB and the SUB: epgm, or raw pgm with --raw
    const Definitions::TransportType transportType = commandLine.getFlag("--raw")
                                                         ? Definitions::TransportType::PGM
                                                         : Definitions::TransportType::EPGM;
    const std::string builtEndpoint
        = Endpoint::getMulticastEndpoint(transportType,
                                         interface,
                                         Settings::PGM_FEED_GROUP,
                                         static_cast<uint16_t>(commandLine.getNumber("--port")));

    // the builder refuses a name, the endpoint is then written by hand to show what libzmq says
    std::string endpoint = builtEndpoint;
    if (endpoint.empty()) {
        endpoint = std::string(commandLine.getFlag("--raw") ? "pgm://" : "epgm://")
                   + interface + ";" + std::string(Settings::PGM_FEED_GROUP) + ":"
                   + std::to_string(commandLine.getNumber("--port"));
        Utils::printLine(
            "Endpoint::getMulticastEndpoint refuses an interface by name, the hand-written "
            + endpoint + " goes to libzmq");
    }
    Utils::printLine("endpoint " + endpoint + ", rate "
                     + std::to_string(commandLine.getNumber("--rate")) + " kbit/s, recovery "
                     + std::to_string(commandLine.getNumber("--recovery")) + " ms, hops "
                     + std::to_string(commandLine.getNumber("--hops")));

    /*
     * Rate and recovery window on both ends, a bind of pgm is a connect, the PUB keeps every quote.
     * NOTE: On one host both sockets share the UDP port, and the NAKs reach the one that joined last: the PUB.
     */
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    zmq::socket_t publisher(context, zmq::socket_type::pub);
    zmq::socket_t subscriber(context, zmq::socket_type::sub);
    publisher.set(zmq::sockopt::linger, 0);
    subscriber.set(zmq::sockopt::linger, 0);
    publisher.set(zmq::sockopt::sndhwm, 0);
    const int rate = static_cast<int>(commandLine.getNumber("--rate"));
    const int recoveryInterval = static_cast<int>(commandLine.getNumber("--recovery"));
    const int hops = static_cast<int>(commandLine.getNumber("--hops"));
    const bool optionsSet = setFeedOptions(publisher.handle(), rate, recoveryInterval, hops)
                            && setFeedOptions(subscriber.handle(), rate, recoveryInterval, hops);
    subscriber.set(zmq::sockopt::subscribe, std::string(MockFeedPlan::quoteTopic));
    const bool attached = optionsSet && attachSocket(subscriber.handle(), endpoint, true)
                          && attachSocket(publisher.handle(), endpoint, false);
    printCheck("the SUB bound and the PUB connected the same endpoint", attached, mismatchCount);
    if (!attached) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the probes show that the SUB hears the PUB, pgm sends with the loop off
    std::set<uint64_t> sequences;
    size_t probeCount = 0;
    std::chrono::steady_clock::time_point nextProbe = std::chrono::steady_clock::now();
    const bool probeArrived
        = waitUntil(MockFeedPlan::probeTimeout,
                    [&publisher, &subscriber, &sequences, &probeCount, &nextProbe]() {
                        if (std::chrono::steady_clock::now() >= nextProbe) {
                            nextProbe += MockFeedPlan::probePeriod;
                            [[maybe_unused]] const bool probeSent
                                = sendQuote(publisher.handle(),
                                            std::string(MockFeedPlan::probeQuote));
                        }
                        readQuotes(subscriber.handle(), sequences, probeCount);
                        return probeCount > 0;
                    });
    Utils::printLine(std::string("a probe ") + (probeArrived ? "arrived" : "did not arrive")
                     + " at the SUB");

    // the quotes go out at the rate of the PUB, the SUB reads until it is quiet
    for (uint64_t sequence = 1; sequence <= quoteCount; ++sequence) {
        const std::string quote = std::string(MockFeedPlan::quoteTopic) + std::to_string(sequence)
                                  + " 1.0812";
        if (!sendQuote(publisher.handle(), quote)) {
            Utils::printLine("the PUB refused quote " + std::to_string(sequence));
        }
    }
    std::chrono::steady_clock::time_point lastArrival = std::chrono::steady_clock::now();
    while (sequences.size() < quoteCount
           && std::chrono::steady_clock::now() - lastArrival < MockFeedPlan::quietPeriod) {
        const size_t receivedBefore = sequences.size();
        readQuotes(subscriber.handle(), sequences, probeCount);
        if (sequences.size() != receivedBefore) {
            lastArrival = std::chrono::steady_clock::now();
        }
        std::this_thread::sleep_for(MockFeedPlan::readPeriod);
    }
    Utils::printLine("the SUB received " + std::to_string(sequences.size()) + " of "
                     + std::to_string(quoteCount) + " quotes");

    // a loopback interface loops every packet, any other interface keeps them from the sending host
    if (loopbackInterface) {
        printCheck("the SUB received every quote on the loopback interface",
                   probeArrived && sequences.size() == quoteCount,
                   mismatchCount);
    } else {
        printCheck("the SUB on the sending host received nothing on "
                       + interface + ": pgm turns the multicast loop off",
                   !probeArrived && sequences.empty(),
                   mismatchCount);
    }

    // report the result
    if (mismatchCount != 0) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("every step behaved as expected");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}

bool waitUntil(const std::chrono::milliseconds timeout, const std::function<bool()> &condition)
{
    // check the condition until the deadline
    static constexpr std::chrono::milliseconds checkPeriod = std::chrono::milliseconds(1);
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now()
                                                           + timeout;
    while (!condition()) {
        // do not wait beyond the deadline
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }

        // wait for the next check
        std::this_thread::sleep_for(checkPeriod);
    }

    // condition held successfully
    return true;
}

void printCheck(const std::string &text, const bool correct, size_t &mismatchCount)
{
    using namespace netcom;

    // print the line
    Utils::printLine(std::string(correct ? "PASS " : "FAIL ") + text);

    // count a failure
    if (!correct) {
        ++mismatchCount;
    }
}

bool setOption(void *socket, const int option, const char *optionName, const int value)
{
    using namespace netcom;

    // the C API gives the errno instead of an exception
    if (zmq_setsockopt(socket, option, &value, sizeof(value)) != 0) {
        const int error = zmq_errno();
        Utils::printLine(std::string(optionName) + " " + std::to_string(value) + " failed: errno "
                         + std::to_string(error) + " " + zmq_strerror(error));
        return false;
    }
    return true;
}

bool setFeedOptions(void *socket, const int rate, const int recoveryInterval, const int hops)
{
    // the three options of the feed, each with its name for the reason of a refusal
    return setOption(socket, ZMQ_RATE, "ZMQ_RATE", rate)
           && setOption(socket, ZMQ_RECOVERY_IVL, "ZMQ_RECOVERY_IVL", recoveryInterval)
           && setOption(socket, ZMQ_MULTICAST_HOPS, "ZMQ_MULTICAST_HOPS", hops);
}

bool attachSocket(void *socket, const std::string &endpoint, const bool bind)
{
    using namespace netcom;

    // the C API gives the errno instead of an exception
    const int result = bind ? zmq_bind(socket, endpoint.c_str())
                            : zmq_connect(socket, endpoint.c_str());
    if (result != 0) {
        const int error = zmq_errno();
        Utils::printLine(std::string(bind ? "zmq_bind(" : "zmq_connect(") + endpoint
                         + ") failed: errno " + std::to_string(error) + " " + zmq_strerror(error));
        return false;
    }
    return true;
}

bool sendQuote(void *socket, const std::string &quote)
{
    // one frame per quote, PGM keeps the message whole
    return zmq_send(socket, quote.data(), quote.size(), ZMQ_DONTWAIT)
           == static_cast<int>(quote.size());
}

void readQuotes(void *socket, std::set<uint64_t> &sequences, size_t &probeCount)
{
    // read until the SUB is empty, the sequence follows the topic
    static constexpr size_t quoteBufferSize = 256;
    static constexpr int decimalBase = 10;
    std::vector<char> buffer(quoteBufferSize);
    int size = zmq_recv(socket, buffer.data(), buffer.size(), ZMQ_DONTWAIT);
    while (size >= 0) {
        const size_t quoteSize = static_cast<size_t>(size) < buffer.size()
                                     ? static_cast<size_t>(size)
                                     : buffer.size();
        const std::string quote(buffer.data(), quoteSize);
        if (quote == MockFeedPlan::probeQuote) {
            ++probeCount;
        } else if (quote.size() > MockFeedPlan::quoteTopic.size()) {
            sequences.insert(std::strtoull(quote.c_str() + MockFeedPlan::quoteTopic.size(),
                                           nullptr,
                                           decimalBase));
        }
        size = zmq_recv(socket, buffer.data(), buffer.size(), ZMQ_DONTWAIT);
    }
}
