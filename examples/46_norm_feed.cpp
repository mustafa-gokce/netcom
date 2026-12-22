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
 * Get the value of ZMQ_NORM_MODE for its name on the command line.
 */
[[nodiscard]] int getNormMode(const std::string &modeName);

/*
 * Set the NORM options and the shared ones of the feed, get false when libzmq refuses one.
 * cppzmq has no wrapper of the NORM options, so every one goes through the handle.
 */
[[nodiscard]] bool setFeedOptions(void *socket, int normMode, int rate, int parity, int autoParity);

/*
 * Bind or connect through the C API and print the errno with its text when libzmq refuses it.
 */
[[nodiscard]] bool attachSocket(void *socket, const std::string &endpoint, bool bind);

/*
 * Send one sample of a single frame without waiting, get false when libzmq refuses it.
 */
[[nodiscard]] bool sendSample(void *socket, const std::string &sample);

/*
 * Read every sample that waits in the SUB, keep the sequences of the samples and count the probes.
 */
void readSamples(void *socket, std::set<uint64_t> &sequences, size_t &probeCount);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockNormPlan
{
    // texts and timing of the ship telemetry feed of the example
    static constexpr std::string_view sampleTopic
        = "ship.position "; // topic at the start of every sample
    static constexpr std::string_view probeSample
        = "ship.position probe"; // sample that shows the SUB is ready
    static constexpr std::chrono::milliseconds probePeriod = std::chrono::milliseconds(50);
    static constexpr std::chrono::milliseconds probeTimeout = std::chrono::milliseconds(5000);
    static constexpr std::chrono::milliseconds quietPeriod = std::chrono::milliseconds(10000);
    static constexpr std::chrono::milliseconds readPeriod = std::chrono::milliseconds(1);
};

} // namespace

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t defaultSampleCount = 40;
    static constexpr uint64_t maximumSampleCount = 100000;
    static constexpr uint64_t defaultRate = 100;
    static constexpr uint64_t maximumRate = 1000000;
    static constexpr uint64_t defaultParity = 4;
    static constexpr uint64_t maximumParity = 254;
    static constexpr uint64_t maximumNodeId = 4294967294;
    CommandLine::CommandLine commandLine("netcom_example_46_norm_feed", "");
    commandLine.addTextOption("--interface", "NAME", "interface of the endpoint by name", "lo");
    commandLine.addNumberOption(
        "--node",
        "N",
        "node id of the publisher in its endpoint, 0 leaves it out and NORM picks one",
        0,
        0,
        maximumNodeId);
    commandLine.addNumberOption("--messages",
                                "N",
                                "samples that the PUB sends",
                                defaultSampleCount,
                                1,
                                maximumSampleCount);
    commandLine.addTextOption("--mode",
                              "MODE",
                              "ZMQ_NORM_MODE: a fixed rate or one of the congestion control modes",
                              "cc",
                              {"fixed", "cc", "ccl", "cce", "cce-ecnonly"});
    commandLine.addNumberOption("--rate",
                                "KBITS",
                                "ZMQ_RATE in kilobits per second, read only in the mode fixed",
                                defaultRate,
                                1,
                                maximumRate);
    commandLine
        .addNumberOption("--parity",
                         "N",
                         "ZMQ_NORM_NUM_PARITY, parity segments that a block can send on a NACK",
                         defaultParity,
                         0,
                         maximumParity);
    commandLine.addNumberOption(
        "--autoparity",
        "N",
        "ZMQ_NORM_NUM_AUTOPARITY, parity segments sent with every block before any NACK",
        0,
        0,
        maximumParity);
    commandLine
        .addFlag("--unicast",
                 "send to 127.0.0.1 instead of the group: NORM aborts with both ends on one host");
    commandLine.addNumberOption("--port",
                                "PORT",
                                "UDP port of the group",
                                Settings::NORM_FEED_PORT,
                                1024,
                                65535);
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const uint64_t sampleCount = commandLine.getNumber("--messages");

    // this build must have the NORM transport
    size_t mismatchCount = 0;
    const Capability::CapabilityReport capabilityReport = Capability::getCapabilityReport();
    Utils::printLine(Capability::getCapabilityText(capabilityReport));
    Utils::printLine(Capability::getTransportText(capabilityReport));
    printCheck("zmq_has(\"norm\") is 1 in this build",
               capabilityReport.normAvailable,
               mismatchCount);
    if (!capabilityReport.normAvailable) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // one endpoint for the PUB and the SUB, the unicast form names an address instead of the group
    const std::string group(commandLine.getFlag("--unicast") ? Settings::LOOPBACK_ADDRESS
                                                             : Settings::NORM_FEED_GROUP);
    const std::string endpoint
        = Endpoint::getNormEndpoint(static_cast<uint32_t>(commandLine.getNumber("--node")),
                                    commandLine.getText("--interface"),
                                    group,
                                    static_cast<uint16_t>(commandLine.getNumber("--port")));
    Utils::printLine("endpoint " + endpoint + ", mode " + commandLine.getText("--mode")
                     + ", parity " + std::to_string(commandLine.getNumber("--parity"))
                     + ", autoparity " + std::to_string(commandLine.getNumber("--autoparity")));

    // options on both ends, a bind of norm is a connect, the PUB keeps every sample
    zmq::context_t context(Settings::IO_THREAD_COUNT);
    zmq::socket_t publisher(context, zmq::socket_type::pub);
    zmq::socket_t subscriber(context, zmq::socket_type::sub);
    publisher.set(zmq::sockopt::linger, 0);
    subscriber.set(zmq::sockopt::linger, 0);
    publisher.set(zmq::sockopt::sndhwm, 0);
    const int normMode = getNormMode(commandLine.getText("--mode"));
    const int rate = static_cast<int>(commandLine.getNumber("--rate"));
    const int parity = static_cast<int>(commandLine.getNumber("--parity"));
    const int autoParity = static_cast<int>(commandLine.getNumber("--autoparity"));
    const bool optionsSet = setFeedOptions(publisher.handle(), normMode, rate, parity, autoParity)
                            && setFeedOptions(subscriber.handle(),
                                              normMode,
                                              rate,
                                              parity,
                                              autoParity);
    subscriber.set(zmq::sockopt::subscribe, std::string(MockNormPlan::sampleTopic));
    const bool attached = optionsSet && attachSocket(subscriber.handle(), endpoint, true)
                          && attachSocket(publisher.handle(), endpoint, false);
    printCheck("the SUB bound and the PUB connected the same endpoint", attached, mismatchCount);
    if (!attached) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }

    // the probes show that the SUB hears the PUB, NORM always loops on the sending host
    std::set<uint64_t> sequences;
    size_t probeCount = 0;
    std::chrono::steady_clock::time_point nextProbe = std::chrono::steady_clock::now();
    const bool probeArrived
        = waitUntil(MockNormPlan::probeTimeout,
                    [&publisher, &subscriber, &sequences, &probeCount, &nextProbe]() {
                        if (std::chrono::steady_clock::now() >= nextProbe) {
                            nextProbe += MockNormPlan::probePeriod;
                            [[maybe_unused]] const bool probeSent
                                = sendSample(publisher.handle(),
                                             std::string(MockNormPlan::probeSample));
                        }
                        readSamples(subscriber.handle(), sequences, probeCount);
                        return probeCount > 0;
                    });
    Utils::printLine(std::string("a probe ") + (probeArrived ? "arrived" : "did not arrive")
                     + " at the SUB");

    // the samples go out at the rate of NORM, the SUB reads until it is quiet
    for (uint64_t sequence = 1; sequence <= sampleCount; ++sequence) {
        const std::string sample = std::string(MockNormPlan::sampleTopic) + std::to_string(sequence)
                                   + " 54.32N 10.14E";
        if (!sendSample(publisher.handle(), sample)) {
            Utils::printLine("the PUB refused sample " + std::to_string(sequence));
        }
    }
    std::chrono::steady_clock::time_point lastArrival = std::chrono::steady_clock::now();
    while (sequences.size() < sampleCount
           && std::chrono::steady_clock::now() - lastArrival < MockNormPlan::quietPeriod) {
        const size_t receivedBefore = sequences.size();
        readSamples(subscriber.handle(), sequences, probeCount);
        if (sequences.size() != receivedBefore) {
            lastArrival = std::chrono::steady_clock::now();
        }
        std::this_thread::sleep_for(MockNormPlan::readPeriod);
    }
    Utils::printLine("the SUB received " + std::to_string(sequences.size()) + " of "
                     + std::to_string(sampleCount) + " samples");
    printCheck("the SUB received every sample",
               probeArrived && sequences.size() == sampleCount,
               mismatchCount);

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

int getNormMode(const std::string &modeName)
{
    // the five values of ZMQ_NORM_MODE
    if (modeName == "fixed") {
        return ZMQ_NORM_FIXED;
    }
    if (modeName == "ccl") {
        return ZMQ_NORM_CCL;
    }
    if (modeName == "cce") {
        return ZMQ_NORM_CCE;
    }
    if (modeName == "cce-ecnonly") {
        return ZMQ_NORM_CCE_ECNONLY;
    }
    return ZMQ_NORM_CC;
}

bool setFeedOptions(
    void *socket, const int normMode, const int rate, const int parity, const int autoParity)
{
    // the mode decides whether NORM reads the rate, the parity repairs a NACK, the autoparity comes first
    return setOption(socket, ZMQ_NORM_MODE, "ZMQ_NORM_MODE", normMode)
           && setOption(socket, ZMQ_RATE, "ZMQ_RATE", rate)
           && setOption(socket, ZMQ_NORM_NUM_PARITY, "ZMQ_NORM_NUM_PARITY", parity)
           && setOption(socket, ZMQ_NORM_NUM_AUTOPARITY, "ZMQ_NORM_NUM_AUTOPARITY", autoParity);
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

bool sendSample(void *socket, const std::string &sample)
{
    // one frame per sample, NORM keeps the message whole
    return zmq_send(socket, sample.data(), sample.size(), ZMQ_DONTWAIT)
           == static_cast<int>(sample.size());
}

void readSamples(void *socket, std::set<uint64_t> &sequences, size_t &probeCount)
{
    // read until the SUB is empty, the sequence follows the topic
    static constexpr size_t sampleBufferSize = 256;
    static constexpr int decimalBase = 10;
    std::vector<char> buffer(sampleBufferSize);
    int size = zmq_recv(socket, buffer.data(), buffer.size(), ZMQ_DONTWAIT);
    while (size >= 0) {
        const size_t sampleSize = static_cast<size_t>(size) < buffer.size()
                                      ? static_cast<size_t>(size)
                                      : buffer.size();
        const std::string sample(buffer.data(), sampleSize);
        if (sample == MockNormPlan::probeSample) {
            ++probeCount;
        } else if (sample.size() > MockNormPlan::sampleTopic.size()) {
            sequences.insert(std::strtoull(sample.c_str() + MockNormPlan::sampleTopic.size(),
                                           nullptr,
                                           decimalBase));
        }
        size = zmq_recv(socket, buffer.data(), buffer.size(), ZMQ_DONTWAIT);
    }
}
