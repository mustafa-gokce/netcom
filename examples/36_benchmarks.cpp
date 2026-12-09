#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <new>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <msgpack.hpp>
#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../core/include/Clock.h"
#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/MessageInspector.h"
#include "../message/include/MessageReader.h"
#include "../message/include/MessageWriter.h"
#include "../transport/include/Capability.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

// NOTE: with Clang, ThreadSanitizer brings operators new and delete of its own, a second definition does not link
#if defined(__SANITIZE_THREAD__)
#define NETCOM_EXAMPLE_COUNTS_ALLOCATIONS 0
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define NETCOM_EXAMPLE_COUNTS_ALLOCATIONS 0
#else
#define NETCOM_EXAMPLE_COUNTS_ALLOCATIONS 1
#endif
#else
#define NETCOM_EXAMPLE_COUNTS_ALLOCATIONS 1
#endif

/*
 * Get the counter of the allocations of the whole program, every thread counts into it.
 * The counter is created at its first use, which may come before main.
 */
[[nodiscard]] std::atomic<uint64_t> &getAllocationCounter();

/*
 * Take memory from malloc and count the allocation, the single place where the operators below allocate.
 * Get null when malloc has no memory left.
 */
[[nodiscard]] uint8_t *allocateCounted(std::size_t size) noexcept;

#if NETCOM_EXAMPLE_COUNTS_ALLOCATIONS
/*
 * Replacement of the global operator new that counts every allocation, the benchmarks read the counter.
 * An allocation that fails ends the program, the example has no use for an exception.
 * The aligned forms of C++17 keep their default, the benchmarks allocate no over-aligned type.
 */
void *operator new(const std::size_t size)
{
    // memory must be available
    uint8_t *memory = allocateCounted(size);
    if (memory == nullptr) {
        std::abort();
    }

    // expose the memory
    return memory;
}

/*
 * Replacement of the array form of the operator new, which counts too.
 */
void *operator new[](const std::size_t size)
{
    // memory must be available
    uint8_t *memory = allocateCounted(size);
    if (memory == nullptr) {
        std::abort();
    }

    // expose the memory
    return memory;
}

/*
 * Replacement of the operator new that gives null instead of an exception, libzmq uses it for its pipes.
 * Its memory must come from the same place as the memory of the other forms, so that the operator delete can free it.
 */
void *operator new(const std::size_t size, const std::nothrow_t &) noexcept
{
    // expose the memory, null when there is none
    return allocateCounted(size);
}

/*
 * Replacement of the array form of the operator new that gives null.
 */
void *operator new[](const std::size_t size, const std::nothrow_t &) noexcept
{
    // expose the memory, null when there is none
    return allocateCounted(size);
}

/*
 * Replacement of the global operator delete that pairs with the operators new above.
 */
void operator delete(void *memory) noexcept
{
    // free the memory of malloc
    std::free(memory);
}

/*
 * Replacement of the array form of the operator delete.
 */
void operator delete[](void *memory) noexcept
{
    // free the memory of malloc
    std::free(memory);
}

/*
 * Replacement of the sized operator delete, the size is not needed.
 */
void operator delete(void *memory, [[maybe_unused]] const std::size_t size) noexcept
{
    // free the memory of malloc
    std::free(memory);
}

/*
 * Replacement of the sized array form of the operator delete.
 */
void operator delete[](void *memory, [[maybe_unused]] const std::size_t size) noexcept
{
    // free the memory of malloc
    std::free(memory);
}

/*
 * Replacement of the operator delete that pairs with the operator new that gives null.
 */
void operator delete(void *memory, const std::nothrow_t &) noexcept
{
    // free the memory of malloc
    std::free(memory);
}

/*
 * Replacement of the array form of the operator delete that pairs with the operator new that gives null.
 */
void operator delete[](void *memory, const std::nothrow_t &) noexcept
{
    // free the memory of malloc
    std::free(memory);
}
#endif

/*
 * Split the text at the commas and parse every part as a size from 1 byte to the largest size of the example.
 * Get false when a part is no such size, the sizes stay as they were then.
 */
[[nodiscard]] bool parseSizes(const std::string &text, std::vector<size_t> &sizes);

/*
 * Parse the command line and get false with the reason on any error.
 * An empty list of sizes or transports and a count of 0 mean the defaults of the mode.
 */
[[nodiscard]] bool parseCommandLine(int argc,
                                    char *argv[],
                                    std::string &mode,
                                    std::vector<std::string> &transports,
                                    std::vector<size_t> &sizes,
                                    uint32_t &count,
                                    uint32_t &ioThreadCount,
                                    std::string &reason);

/*
 * Get the endpoint that the benchmark of the transport binds, empty for a transport that this build does not have.
 * The ipc endpoint is a wildcard, libzmq makes a fresh socket file and removes it again when the socket closes.
 */
[[nodiscard]] std::string getBenchmarkEndpoint(const std::string &transport);

/*
 * Get the options of a benchmark socket: the largest incoming frame must hold a message of the size.
 */
[[nodiscard]] netcom::SocketOptions::SocketOptions getBenchmarkOptions(size_t size);

/*
 * Get the time since a start in nanoseconds.
 */
[[nodiscard]] int64_t getElapsedNanoseconds(std::chrono::steady_clock::time_point startTime);

/*
 * Get nanoseconds as microseconds with one decimal.
 */
[[nodiscard]] std::string getMicrosecondText(int64_t nanoseconds);

/*
 * Get the quotient of two counts as text with one decimal, such as the allocations per message.
 */
[[nodiscard]] std::string getRatioText(uint64_t dividend, uint32_t divisor);

/*
 * Send the frames without waiting and poll for room until the deadline, the poller must watch the socket as writable.
 * Get false on a timeout or an error.
 */
[[nodiscard]] bool sendWithin(netcom::Socket::Socket &socket,
                              netcom::Poller::Poller &poller,
                              const netcom::Clock::Clock &clock,
                              std::chrono::milliseconds deadline,
                              std::vector<zmq::message_t> &frames);

/*
 * Receive a message without waiting and poll for it until the deadline, the poller must watch the socket as readable.
 * Get false on a timeout or an error.
 */
[[nodiscard]] bool receiveWithin(netcom::Socket::Socket &socket,
                                 netcom::Poller::Poller &poller,
                                 const netcom::Clock::Clock &clock,
                                 std::chrono::milliseconds deadline,
                                 std::vector<zmq::message_t> &frames);

/*
 * Body of the echo thread of the latency benchmark: answer every request with its own frames until the context stops.
 * The thread opens its own REP socket, and stops the context when it ends, so that nobody waits for it.
 */
void runEcho(netcom::Context::Context &context, const std::string &endpoint, size_t size);

/*
 * Body of the sender thread of the throughput benchmark: send the messages as fast as the peer takes them.
 * The thread opens its own PUSH socket, and stops the context when a send fails, so that nobody waits for it.
 * It keeps the socket open until the receiver stops the context, so that no message depends on the linger time.
 */
void runSender(netcom::Context::Context &context,
               const std::string &endpoint,
               size_t size,
               uint32_t count);

/*
 * Send one request of the given size, wait for its reply and get the time of the round trip.
 * Get false on a timeout, an error or a reply of another size.
 */
[[nodiscard]] bool runRoundTrip(netcom::Socket::Socket &requestSocket,
                                netcom::Poller::Poller &writablePoller,
                                netcom::Poller::Poller &readablePoller,
                                const netcom::Clock::Clock &clock,
                                size_t size,
                                int64_t &roundTripNanoseconds);

/*
 * Measure the round trips of a request and its reply over the transport and print one row.
 */
[[nodiscard]] bool runLatency(const std::string &transport,
                              size_t size,
                              uint32_t count,
                              uint32_t ioThreadCount);

/*
 * Measure the messages per second of a pipeline over the transport and print one row.
 */
[[nodiscard]] bool runThroughput(const std::string &transport,
                                 size_t size,
                                 uint32_t count,
                                 uint32_t ioThreadCount);

/*
 * Write the sample message of the codec benchmark: an array of an id, a name and a blob of the given size.
 */
void writeSample(netcom::MessageWriter::MessageWriter &writer, const std::vector<uint8_t> &blob);

/*
 * Unpack the bytes with msgpack-c into the new zone of an object handle and get whether they hold an array.
 * This is the boundary of the example around msgpack::unpack, which reports broken bytes with an exception.
 */
[[nodiscard]] bool unpackNewZone(const std::vector<uint8_t> &packedBytes);

/*
 * Unpack the bytes with msgpack-c into the zone, which keeps its memory, and get whether they hold an array.
 * This is the boundary of the example around msgpack::unpack, which reports broken bytes with an exception.
 */
[[nodiscard]] bool unpackReusedZone(msgpack::zone &zone, const std::vector<uint8_t> &packedBytes);

/*
 * Run the step the given number of times and print one row with its time and its allocations per message.
 * Get false when a step fails.
 */
[[nodiscard]] bool measureCodec(const std::string &variant,
                                size_t size,
                                uint32_t count,
                                const std::function<bool()> &step);

/*
 * Measure the pack and unpack variants for one blob size and print their rows.
 */
[[nodiscard]] bool runCodec(size_t size, uint32_t count);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    CommandLine::CommandLine commandLine("netcom_example_36_benchmarks", "");
    commandLine.setArguments("[latency | throughput | codec] [inproc | ipc | tcp]", 0, 2);
    commandLine.addTextOption("--size", "BYTES", "one size from 1 to 16777216 bytes", "");
    commandLine.addTextOption("--sizes", "LIST", "sizes separated by commas", "");
    commandLine.addTextOption("--count",
                              "MESSAGES",
                              "messages per measurement from 2 to 10000000",
                              "");
    commandLine.addTextOption("--io-threads", "COUNT", "I/O threads from 1 to 64", "");
    commandLine.addNote("Without arguments every mode runs with small sizes and counts.");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }

    // settings of the example, small counts and sizes so that the examples runner passes quickly
    static constexpr uint32_t defaultLatencyCount = 300;
    static constexpr uint32_t defaultThroughputCount = 3000;
    static constexpr uint32_t defaultCodecCount = 200;
    static constexpr size_t smallMessageSize = 64;
    static constexpr size_t pageMessageSize = 4096;
    static constexpr size_t tinyBlobSize = 16;
    static constexpr size_t orderBlobSize = 1024;
    static constexpr size_t largeBlobSize = 16384;

    // command line must be valid
    std::string mode = "all";
    std::vector<std::string> transports;
    std::vector<size_t> sizes;
    uint32_t count = 0;
    uint32_t ioThreadCount = static_cast<uint32_t>(Settings::IO_THREAD_COUNT);
    std::string reason;
    if (!parseCommandLine(argc, argv, mode, transports, sizes, count, ioThreadCount, reason)) {
        return commandLine.refuse(reason);
    }

    // name the machine and the build, a benchmark without them says little
    const Capability::CapabilityReport capabilityReport = Capability::getCapabilityReport();
#if defined(NDEBUG)
    static constexpr std::string_view buildText = "optimized build";
#else
    static constexpr std::string_view buildText
        = "debug build, run a release build for real numbers";
#endif
    const std::string machineLine = "# " + std::string(buildText) + ", "
                                    + Capability::getCapabilityText(capabilityReport) + ", "
                                    + std::to_string(std::thread::hardware_concurrency())
                                    + " hardware threads, " + std::to_string(ioThreadCount)
                                    + " I/O threads";
    Utils::printLine(machineLine);
    if constexpr (NETCOM_EXAMPLE_COUNTS_ALLOCATIONS == 0) {
        Utils::printLine(
            "# allocations are not counted, the runtime of ThreadSanitizer owns operator new");
    }

    // the transports of the latency and throughput rows, ipc only where libzmq has it
    if (transports.empty()) {
        transports = {"inproc", "tcp"};
        if (capabilityReport.ipcAvailable) {
            transports.push_back("ipc");
        }
    }

    // the sizes of every mode without an own list
    std::vector<size_t> messageSizes = {smallMessageSize, pageMessageSize};
    std::vector<size_t> codecSizes = {tinyBlobSize, orderBlobSize, largeBlobSize};
    if (!sizes.empty()) {
        messageSizes = sizes;
        codecSizes = sizes;
    }
    bool succeeded = true;

    // latency rows, one per transport and size
    if (mode == "all" || mode == "latency") {
        Utils::printLine(
            "mode,transport,size,count,p50_us,p99_us,max_us,allocations_per_round_trip");
        const uint32_t latencyCount = count == 0 ? defaultLatencyCount : count;
        std::for_each(transports.cbegin(),
                      transports.cend(),
                      [&messageSizes, latencyCount, ioThreadCount, &succeeded](
                          const std::string &transport) {
                          std::for_each(messageSizes.cbegin(),
                                        messageSizes.cend(),
                                        [&transport, latencyCount, ioThreadCount, &succeeded](
                                            const size_t size) {
                                            succeeded = runLatency(transport,
                                                                   size,
                                                                   latencyCount,
                                                                   ioThreadCount)
                                                        && succeeded;
                                        });
                      });
    }

    // throughput rows, one per transport and size
    if (mode == "all" || mode == "throughput") {
        Utils::printLine("mode,transport,size,count,messages_per_second,megabytes_per_second,"
                         "allocations_per_message");
        const uint32_t throughputCount = count == 0 ? defaultThroughputCount : count;
        std::for_each(transports.cbegin(),
                      transports.cend(),
                      [&messageSizes, throughputCount, ioThreadCount, &succeeded](
                          const std::string &transport) {
                          std::for_each(messageSizes.cbegin(),
                                        messageSizes.cend(),
                                        [&transport, throughputCount, ioThreadCount, &succeeded](
                                            const size_t size) {
                                            succeeded = runThroughput(transport,
                                                                      size,
                                                                      throughputCount,
                                                                      ioThreadCount)
                                                        && succeeded;
                                        });
                      });
    }

    // codec rows, one per variant and size
    if (mode == "all" || mode == "codec") {
        Utils::printLine("mode,variant,size,count,nanoseconds_per_message,allocations_per_message");
        const uint32_t codecCount = count == 0 ? defaultCodecCount : count;
        std::for_each(codecSizes.cbegin(),
                      codecSizes.cend(),
                      [codecCount, &succeeded](const size_t size) {
                          succeeded = runCodec(size, codecCount) && succeeded;
                      });
    }

    // every benchmark must have run
    if (!succeeded) {
        Utils::logWarning("A benchmark failed");
        return 1;
    }

    // example finished successfully
    return 0;
}

std::atomic<uint64_t> &getAllocationCounter()
{
    // the counter lives until the end of the program
    static std::atomic<uint64_t> allocationCounter(0);

    // expose the counter
    return allocationCounter;
}

uint8_t *allocateCounted(const std::size_t size) noexcept
{
    // count the allocation, a request for no bytes gets one byte so that every pointer is unique
    ++getAllocationCounter();

    // expose the memory of malloc
    return static_cast<uint8_t *>(std::malloc(std::max(size, static_cast<std::size_t>(1))));
}

bool parseSizes(const std::string &text, std::vector<size_t> &sizes)
{
    using namespace netcom;

    // settings of the sizes
    static constexpr uint64_t largestSize = 16777216;

    // split at the commas, a missing comma ends the last part at the end of the text
    std::vector<size_t> parsedSizes;
    size_t partStart = 0;
    while (partStart <= text.size()) {
        // every part must be a size in range
        const size_t partEnd = std::min(text.find(',', partStart), text.size());
        uint64_t size = 0;
        if (!Utils::parseUint64(text.substr(partStart, partEnd - partStart), size) || size == 0
            || size > largestSize) {
            return false;
        }

        // keep the size and go on after the comma
        parsedSizes.push_back(static_cast<size_t>(size));
        partStart = partEnd + 1;
    }

    // sizes parsed successfully
    sizes = parsedSizes;
    return true;
}

bool parseCommandLine(const int argc,
                      char *argv[],
                      std::string &mode,
                      std::vector<std::string> &transports,
                      std::vector<size_t> &sizes,
                      uint32_t &count,
                      uint32_t &ioThreadCount,
                      std::string &reason)
{
    using namespace netcom;

    // settings of the options, a percentile needs at least two measurements
    static constexpr uint32_t smallestCount = 2;
    static constexpr uint32_t largestCount = 10000000;
    static constexpr uint32_t largestIoThreadCount = 64;

    // read the arguments one by one, a word is the mode or the transport and an option takes a value
    const std::vector<std::string> arguments(argv + 1, argv + argc);
    size_t argumentIndex = 0;
    while (argumentIndex < arguments.size()) {
        // a mode stands alone
        const std::string &argument = arguments.at(argumentIndex);
        if (argument == "latency" || argument == "throughput" || argument == "codec") {
            mode = argument;
            ++argumentIndex;
            continue;
        }

        // a transport stands alone too
        if (argument == "inproc" || argument == "ipc" || argument == "tcp") {
            transports.push_back(argument);
            ++argumentIndex;
            continue;
        }

        // every other argument is an option that must have a value
        if (argumentIndex + 1 >= arguments.size()) {
            // name the reason
            reason = "unknown argument or missing value: " + argument;
            return false;
        }
        const std::string &value = arguments.at(argumentIndex + 1);
        argumentIndex += 2;

        // sizes must be in range
        if ((argument == "--size" || argument == "--sizes") && parseSizes(value, sizes)) {
            continue;
        }

        // count must be in range
        if (argument == "--count" && Utils::parseUint32(value, count) && count >= smallestCount
            && count <= largestCount) {
            continue;
        }

        // I/O thread count must be in range
        if (argument == "--io-threads" && Utils::parseUint32(value, ioThreadCount)
            && ioThreadCount != 0 && ioThreadCount <= largestIoThreadCount) {
            continue;
        }

        // name the reason
        reason = "wrong option or value: " + argument + " " + value;
        return false;
    }

    // command line parsed successfully
    return true;
}

std::string getBenchmarkEndpoint(const std::string &transport)
{
    using namespace netcom;

    // each benchmark has a context of its own, so the inproc name never collides
    if (transport == "inproc") {
        return Endpoint::getInprocEndpoint("benchmark");
    }

    // the system picks the TCP port
    if (transport == "tcp") {
        return Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS);
    }

    // libzmq picks the socket file, so that two runs at the same time never share it
    if (transport == "ipc" && Capability::getCapabilityReport().ipcAvailable) {
        return Endpoint::getIpcEndpoint(Definitions::WILDCARD_PORT);
    }

    // expose no endpoint for a missing transport
    return {};
}

netcom::SocketOptions::SocketOptions getBenchmarkOptions(const size_t size)
{
    using namespace netcom;

    // a larger frame than the limit drops the connection on tcp and ipc, so the limit grows with the size
    SocketOptions::SocketOptions socketOptions;
    socketOptions.maximumMessageSize = std::max(size, Settings::MaximumMessageSize);

    // expose the options
    return socketOptions;
}

int64_t getElapsedNanoseconds(const std::chrono::steady_clock::time_point startTime)
{
    // measure on the steady clock, the clock of the library counts milliseconds only
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()
                                                                - startTime)
        .count();
}

std::string getMicrosecondText(const int64_t nanoseconds)
{
    // settings of the text
    static constexpr double nanosecondsPerMicrosecond = 1000.0;

    // expose the microseconds with one decimal
    return netcom::Utils::getDecimalText(static_cast<double>(nanoseconds)
                                             / nanosecondsPerMicrosecond,
                                         1);
}

std::string getRatioText(const uint64_t dividend, const uint32_t divisor)
{
    // expose the quotient with one decimal
    return netcom::Utils::getDecimalText(static_cast<double>(dividend)
                                             / static_cast<double>(divisor),
                                         1);
}

bool sendWithin(netcom::Socket::Socket &socket,
                netcom::Poller::Poller &poller,
                const netcom::Clock::Clock &clock,
                const std::chrono::milliseconds deadline,
                std::vector<zmq::message_t> &frames)
{
    using namespace netcom;

    // try until the deadline passes
    while (clock.getTime() < deadline) {
        // a full queue or a missing peer would block, everything else ends the try
        const Definitions::SocketStatusType sendStatusType = socket.send(frames, true);
        if (sendStatusType != Definitions::SocketStatusType::WOULD_BLOCK) {
            return sendStatusType == Definitions::SocketStatusType::SENT;
        }

        // a stopped context or a failed poll ends the try, a timed out or interrupted poll tries again
        const Poller::PollStatusType pollStatusType = poller.poll(Settings::POLL_PERIOD_MSEC);
        if (pollStatusType == Poller::PollStatusType::TERMINATED
            || pollStatusType == Poller::PollStatusType::FAILED) {
            return false;
        }
    }

    // the deadline passed
    return false;
}

bool receiveWithin(netcom::Socket::Socket &socket,
                   netcom::Poller::Poller &poller,
                   const netcom::Clock::Clock &clock,
                   const std::chrono::milliseconds deadline,
                   std::vector<zmq::message_t> &frames)
{
    using namespace netcom;

    // try until the deadline passes
    while (clock.getTime() < deadline) {
        // an empty socket would block, everything else ends the try
        const Definitions::SocketStatusType receiveStatusType = socket.receive(frames, true);
        if (receiveStatusType != Definitions::SocketStatusType::WOULD_BLOCK) {
            return receiveStatusType == Definitions::SocketStatusType::RECEIVED;
        }

        // a stopped context or a failed poll ends the try, a timed out or interrupted poll tries again
        const Poller::PollStatusType pollStatusType = poller.poll(Settings::POLL_PERIOD_MSEC);
        if (pollStatusType == Poller::PollStatusType::TERMINATED
            || pollStatusType == Poller::PollStatusType::FAILED) {
            return false;
        }
    }

    // the deadline passed
    return false;
}

void runEcho(netcom::Context::Context &context, const std::string &endpoint, const size_t size)
{
    using namespace netcom;

    // open the REP socket in this thread
    const HostClock::HostClock clock;
    Socket::Socket echoSocket(context, Definitions::SocketType::REP, "echo");
    if (echoSocket.open(getBenchmarkOptions(size)) != Definitions::SocketStatusType::OPENED
        || echoSocket.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        context.shutdown();
        return;
    }

    // answer every request with its own frames, the loop ends when the context stops or no request comes in time
    Poller::Poller readablePoller;
    Poller::Poller writablePoller;
    [[maybe_unused]] const size_t readableIndex
        = readablePoller.add(echoSocket, Poller::PollEventType::READABLE);
    [[maybe_unused]] const size_t writableIndex
        = writablePoller.add(echoSocket, Poller::PollEventType::WRITABLE);
    std::vector<zmq::message_t> frames;
    bool answering = true;
    while (answering) {
        // a request must arrive in time and go back
        answering = receiveWithin(echoSocket,
                                  readablePoller,
                                  clock,
                                  clock.getTime() + Settings::TEST_WAIT_TIMEOUT_MSEC,
                                  frames)
                    && sendWithin(echoSocket,
                                  writablePoller,
                                  clock,
                                  clock.getTime() + Settings::TEST_WAIT_TIMEOUT_MSEC,
                                  frames);
    }

    // stop the context, so that a requester that still waits for a reply gives up, a second stop does nothing
    context.shutdown();
}

void runSender(netcom::Context::Context &context,
               const std::string &endpoint,
               const size_t size,
               const uint32_t count)
{
    using namespace netcom;

    // open the PUSH socket in this thread
    const HostClock::HostClock clock;
    Socket::Socket pushSocket(context, Definitions::SocketType::PUSH, "sender");
    if (pushSocket.open(getBenchmarkOptions(size)) != Definitions::SocketStatusType::OPENED
        || pushSocket.connect(endpoint) != Definitions::SocketStatusType::CONNECTED) {
        context.shutdown();
        return;
    }

    // send the messages, a full queue of the peer waits until it has room
    Poller::Poller writablePoller;
    [[maybe_unused]] const size_t writableIndex
        = writablePoller.add(pushSocket, Poller::PollEventType::WRITABLE);
    std::vector<zmq::message_t> frames;
    for (uint32_t messageIndex = 0; messageIndex < count; ++messageIndex) {
        // a failed send stops the context, so that the receiver gives up
        frames.clear();
        frames.emplace_back(size);
        if (!sendWithin(pushSocket,
                        writablePoller,
                        clock,
                        clock.getTime() + Settings::TEST_WAIT_TIMEOUT_MSEC,
                        frames)) {
            context.shutdown();
            return;
        }
    }

    // keep the socket open until the receiver has every message and stops the context, the linger time may be too short
    Poller::Poller stopPoller;
    [[maybe_unused]] const size_t stopIndex = stopPoller.add(pushSocket,
                                                             Poller::PollEventType::READABLE);
    const std::chrono::milliseconds stopDeadline = clock.getTime()
                                                   + Settings::TEST_WAIT_TIMEOUT_MSEC;
    bool waiting = true;
    while (waiting) {
        // a PUSH socket is never readable, so the poll times out until the context stops
        const Poller::PollStatusType pollStatusType = stopPoller.poll(Settings::POLL_PERIOD_MSEC);
        waiting = clock.getTime() < stopDeadline
                  && (pollStatusType == Poller::PollStatusType::TIMED_OUT
                      || pollStatusType == Poller::PollStatusType::INTERRUPTED);
    }
}

bool runRoundTrip(netcom::Socket::Socket &requestSocket,
                  netcom::Poller::Poller &writablePoller,
                  netcom::Poller::Poller &readablePoller,
                  const netcom::Clock::Clock &clock,
                  const size_t size,
                  int64_t &roundTripNanoseconds)
{
    using namespace netcom;

    // send the request and wait for the reply, both within the wait timeout of the tests
    std::vector<zmq::message_t> frames;
    frames.emplace_back(size);
    const std::chrono::milliseconds deadline = clock.getTime() + Settings::TEST_WAIT_TIMEOUT_MSEC;
    const std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
    const bool answered = sendWithin(requestSocket, writablePoller, clock, deadline, frames)
                          && receiveWithin(requestSocket, readablePoller, clock, deadline, frames);
    roundTripNanoseconds = getElapsedNanoseconds(startTime);

    // expose whether the reply came back with the size of the request
    return answered && frames.size() == 1 && frames.at(0).size() == size;
}

bool runLatency(const std::string &transport,
                const size_t size,
                const uint32_t count,
                const uint32_t ioThreadCount)
{
    using namespace netcom;

    // settings of the benchmark
    static constexpr uint32_t warmUpCount = 50;

    // the transport must exist in this build
    const std::string endpoint = getBenchmarkEndpoint(transport);
    if (endpoint.empty()) {
        const std::string skippedLine = "# latency over " + transport
                                        + " skipped, this build has no such transport";
        Utils::printLine(skippedLine);
        return true;
    }

    // the requester binds, the echo thread connects to the endpoint that the bind chose
    Context::Context context(static_cast<int>(ioThreadCount), Settings::MAXIMUM_SOCKET_COUNT);
    const HostClock::HostClock clock;
    Socket::Socket requestSocket(context, Definitions::SocketType::REQ, "requester");
    if (requestSocket.open(getBenchmarkOptions(size)) != Definitions::SocketStatusType::OPENED
        || requestSocket.bind(endpoint) != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "Can not open the requester for " + transport;
        Utils::logWarning(warningMessage);
        return false;
    }
    std::thread echoThread(runEcho, std::ref(context), requestSocket.getLastEndpoint(), size);

    // the pollers are made once, so that a round trip allocates only what the sockets allocate
    Poller::Poller writablePoller;
    Poller::Poller readablePoller;
    [[maybe_unused]] const size_t writableIndex
        = writablePoller.add(requestSocket, Poller::PollEventType::WRITABLE);
    [[maybe_unused]] const size_t readableIndex
        = readablePoller.add(requestSocket, Poller::PollEventType::READABLE);

    // warm up first: the first round trips wait for the connection and fill the caches
    bool succeeded = true;
    int64_t roundTripNanoseconds = 0;
    for (uint32_t requestIndex = 0; succeeded && requestIndex < warmUpCount; ++requestIndex) {
        succeeded = runRoundTrip(requestSocket,
                                 writablePoller,
                                 readablePoller,
                                 clock,
                                 size,
                                 roundTripNanoseconds);
    }

    // send the requests one after the other and keep the time of every round trip
    std::vector<int64_t> roundTripTimes;
    roundTripTimes.reserve(count);
    const uint64_t allocationCounterAtStart = getAllocationCounter();
    for (uint32_t requestIndex = 0; succeeded && requestIndex < count; ++requestIndex) {
        succeeded = runRoundTrip(requestSocket,
                                 writablePoller,
                                 readablePoller,
                                 clock,
                                 size,
                                 roundTripNanoseconds);
        roundTripTimes.push_back(roundTripNanoseconds);
    }
    const uint64_t allocationCount = getAllocationCounter() - allocationCounterAtStart;

    // stop the echo thread, its poll ends with the context
    context.shutdown();
    echoThread.join();
    if (!succeeded) {
        // warn the user
        const std::string warningMessage = "The latency benchmark failed over " + transport;
        Utils::logWarning(warningMessage);
        return false;
    }

    // print the median, the 99th percentile and the maximum of the round trips in microseconds
    std::sort(roundTripTimes.begin(), roundTripTimes.end());
    const size_t medianIndex = roundTripTimes.size() / 2;
    const size_t p99Index = std::min(roundTripTimes.size() - 1, roundTripTimes.size() * 99 / 100);
    const std::string latencyLine = "latency," + transport + "," + std::to_string(size) + ","
                                    + std::to_string(count) + ","
                                    + getMicrosecondText(roundTripTimes.at(medianIndex)) + ","
                                    + getMicrosecondText(roundTripTimes.at(p99Index)) + ","
                                    + getMicrosecondText(roundTripTimes.back()) + ","
                                    + getRatioText(allocationCount, count);
    Utils::printLine(latencyLine);
    return true;
}

bool runThroughput(const std::string &transport,
                   const size_t size,
                   const uint32_t count,
                   const uint32_t ioThreadCount)
{
    using namespace netcom;

    // settings of the benchmark
    static constexpr double nanosecondsPerSecond = 1000000000.0;
    static constexpr double bytesPerMegabyte = 1000000.0;

    // the transport must exist in this build
    const std::string endpoint = getBenchmarkEndpoint(transport);
    if (endpoint.empty()) {
        const std::string skippedLine = "# throughput over " + transport
                                        + " skipped, this build has no such transport";
        Utils::printLine(skippedLine);
        return true;
    }

    // the receiver binds, the sender thread connects and sends without a pause
    Context::Context context(static_cast<int>(ioThreadCount), Settings::MAXIMUM_SOCKET_COUNT);
    const HostClock::HostClock clock;
    Socket::Socket pullSocket(context, Definitions::SocketType::PULL, "receiver");
    if (pullSocket.open(getBenchmarkOptions(size)) != Definitions::SocketStatusType::OPENED
        || pullSocket.bind(endpoint) != Definitions::SocketStatusType::BOUND) {
        // warn the user
        const std::string warningMessage = "Can not open the receiver for " + transport;
        Utils::logWarning(warningMessage);
        return false;
    }
    std::thread senderThread(runSender, std::ref(context), pullSocket.getLastEndpoint(), size, count);

    // the clock and the allocation counter start at the first message, so that the start of the connection is left out
    Poller::Poller readablePoller;
    [[maybe_unused]] const size_t readableIndex
        = readablePoller.add(pullSocket, Poller::PollEventType::READABLE);
    std::chrono::steady_clock::time_point firstTime = std::chrono::steady_clock::now();
    uint64_t allocationCounterAtStart = getAllocationCounter();
    std::vector<zmq::message_t> frames;
    bool succeeded = true;
    for (uint32_t messageIndex = 0; succeeded && messageIndex < count; ++messageIndex) {
        // message must arrive in time with the size that was sent
        succeeded = receiveWithin(pullSocket,
                                  readablePoller,
                                  clock,
                                  clock.getTime() + Settings::TEST_WAIT_TIMEOUT_MSEC,
                                  frames)
                    && frames.size() == 1 && frames.at(0).size() == size;
        if (messageIndex == 0) {
            firstTime = std::chrono::steady_clock::now();
            allocationCounterAtStart = getAllocationCounter();
        }
    }
    const int64_t elapsedNanoseconds = getElapsedNanoseconds(firstTime);
    const uint64_t allocationCount = getAllocationCounter() - allocationCounterAtStart;

    // stop the sender thread, a send that still waits ends with the context
    context.shutdown();
    senderThread.join();
    if (!succeeded || elapsedNanoseconds <= 0) {
        // warn the user
        const std::string warningMessage = "The throughput benchmark failed over " + transport;
        Utils::logWarning(warningMessage);
        return false;
    }

    // the first message starts the clock, so count - 1 messages are measured
    const double seconds = static_cast<double>(elapsedNanoseconds) / nanosecondsPerSecond;
    const double messagesPerSecond = static_cast<double>(count - 1) / seconds;
    const double megabytesPerSecond = messagesPerSecond * static_cast<double>(size)
                                      / bytesPerMegabyte;
    const std::string throughputLine = "throughput," + transport + "," + std::to_string(size) + ","
                                       + std::to_string(count) + ","
                                       + Utils::getDecimalText(messagesPerSecond, 0) + ","
                                       + Utils::getDecimalText(megabytesPerSecond, 1) + ","
                                       + getRatioText(allocationCount, count - 1);
    Utils::printLine(throughputLine);
    return true;
}

void writeSample(netcom::MessageWriter::MessageWriter &writer, const std::vector<uint8_t> &blob)
{
    // an array of an id, a name and a blob, the shape of a small order
    static constexpr uint32_t fieldCount = 3;
    static constexpr uint64_t sampleId = 4711;
    writer.writeArray(fieldCount);
    writer.writeUint(sampleId);
    writer.writeString("sample");
    writer.writeBinary(blob.data(), blob.size());
}

bool unpackNewZone(const std::vector<uint8_t> &packedBytes)
{
    // try to unpack the bytes into the zone of a new object handle
    try {
        const msgpack::object_handle objectHandle = msgpack::unpack(reinterpret_cast<const char *>(
                                                                        packedBytes.data()),
                                                                    packedBytes.size());
        return objectHandle.get().type == msgpack::type::ARRAY;
    }

    // bytes are not a whole MessagePack object, the truncated and the oversized ones included
    catch ([[maybe_unused]] const msgpack::unpack_error &error) {
        return false;
    }

    // memory for the object is not available
    catch ([[maybe_unused]] const std::bad_alloc &error) {
        return false;
    }
}

bool unpackReusedZone(msgpack::zone &zone, const std::vector<uint8_t> &packedBytes)
{
    // try to unpack the bytes into the zone, whose memory is reused
    try {
        bool referenced = false;
        const msgpack::object object = msgpack::unpack(zone,
                                                       reinterpret_cast<const char *>(
                                                           packedBytes.data()),
                                                       packedBytes.size(),
                                                       referenced);
        return object.type == msgpack::type::ARRAY;
    }

    // bytes are not a whole MessagePack object, the truncated and the oversized ones included
    catch ([[maybe_unused]] const msgpack::unpack_error &error) {
        return false;
    }

    // memory for the object is not available
    catch ([[maybe_unused]] const std::bad_alloc &error) {
        return false;
    }
}

bool measureCodec(const std::string &variant,
                  const size_t size,
                  const uint32_t count,
                  const std::function<bool()> &step)
{
    using namespace netcom;

    // settings of the benchmark
    static constexpr uint32_t warmUpCount = 20;

    // warm up the caches and the allocator, the first steps are slower
    bool succeeded = true;
    for (uint32_t stepIndex = 0; succeeded && stepIndex < warmUpCount; ++stepIndex) {
        succeeded = step();
    }

    // run the steps and count the time and the allocations of all of them
    const uint64_t allocationCounterAtStart = getAllocationCounter();
    const std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
    for (uint32_t stepIndex = 0; succeeded && stepIndex < count; ++stepIndex) {
        succeeded = step();
    }
    const int64_t elapsedNanoseconds = getElapsedNanoseconds(startTime);
    const uint64_t allocationCount = getAllocationCounter() - allocationCounterAtStart;
    if (!succeeded) {
        // warn the user
        const std::string warningMessage = "The codec step " + variant + " failed";
        Utils::logWarning(warningMessage);
        return false;
    }

    // print the row
    const double nanosecondsPerMessage = static_cast<double>(elapsedNanoseconds)
                                         / static_cast<double>(count);
    const std::string codecLine = "codec," + variant + "," + std::to_string(size) + ","
                                  + std::to_string(count) + ","
                                  + Utils::getDecimalText(nanosecondsPerMessage, 0) + ","
                                  + getRatioText(allocationCount, count);
    Utils::printLine(codecLine);
    return true;
}

bool runCodec(const size_t size, const uint32_t count)
{
    using namespace netcom;

    // the limits follow the blob: a message may be the blob and 1024 bytes more, a binary the blob
    static constexpr size_t headroomSize = 1024;
    static constexpr uint8_t blobByte = 0x5A;
    MessageInspector::MessageLimits messageLimits;
    messageLimits.maximumMessageSize = size + headroomSize;
    messageLimits.maximumBinarySize = size;
    const std::vector<uint8_t> blob(size, blobByte);

    // pack with a new writer for every message, then with one writer that clear() empties and keeps its memory
    bool succeeded = measureCodec("pack_new_writer", size, count, [&messageLimits, &blob]() {
        MessageWriter::MessageWriter newWriter(messageLimits);
        writeSample(newWriter, blob);
        return newWriter.getValid() && newWriter.getSize() > 0;
    });
    MessageWriter::MessageWriter reusedWriter(messageLimits);
    succeeded = measureCodec("pack_reused_writer",
                             size,
                             count,
                             [&reusedWriter, &blob]() {
                                 reusedWriter.clear();
                                 writeSample(reusedWriter, blob);
                                 return reusedWriter.getValid() && reusedWriter.getSize() > 0;
                             })
                && succeeded;

    // the packed message is the input of the unpack variants
    reusedWriter.clear();
    writeSample(reusedWriter, blob);
    const std::vector<uint8_t> packedBytes = reusedWriter.getBytes();

    // unpack with a new reader for every message, then with one reader that keeps its zone
    succeeded = measureCodec("unpack_new_reader",
                             size,
                             count,
                             [&messageLimits, &packedBytes]() {
                                 MessageReader::MessageReader newReader(messageLimits);
                                 return newReader.open(packedBytes.data(), packedBytes.size())
                                        == Definitions::MessageStatusType::DECODED;
                             })
                && succeeded;
    MessageReader::MessageReader reusedReader(messageLimits);
    succeeded = measureCodec("unpack_reused_reader",
                             size,
                             count,
                             [&reusedReader, &packedBytes]() {
                                 return reusedReader.open(packedBytes.data(), packedBytes.size())
                                        == Definitions::MessageStatusType::DECODED;
                             })
                && succeeded;

    // unpack with msgpack-c directly: a new zone for every message, then one zone that clear() empties
    succeeded = measureCodec("unpack_new_zone",
                             size,
                             count,
                             [&packedBytes]() { return unpackNewZone(packedBytes); })
                && succeeded;
    msgpack::zone reusedZone;
    succeeded = measureCodec("unpack_reused_zone",
                             size,
                             count,
                             [&reusedZone, &packedBytes]() {
                                 reusedZone.clear();
                                 return unpackReusedZone(reusedZone, packedBytes);
                             })
                && succeeded;

    // expose whether every variant ran
    return succeeded;
}
