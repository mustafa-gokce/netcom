#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>

#include <zmq.h>
#include <zmq.hpp>

#include "../apps/common/include/CommandLine.h"
#include "../apps/common/include/CommonSettings.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../transport/include/Capability.h"

/*
 * Print a PASS or FAIL line with the text and count a failure.
 */
void printCheck(const std::string &text, bool correct, size_t &mismatchCount);

/*
 * Get an integer option of a socket, false when libzmq refuses the read.
 */
[[nodiscard]] bool getIntegerOption(zmq::socket_t &socket, int option, int &value);

/*
 * Set an integer option of a socket, false when libzmq refuses the value.
 */
[[nodiscard]] bool setIntegerOption(zmq::socket_t &socket, int option, int value);

/*
 * Connect the PUSH to a PULL over tcp on the loopback address and check that one message arrives.
 */
[[nodiscard]] bool isMessageDelivered(zmq::context_t &context, zmq::socket_t &push);

/*
 * Pin the I/O threads to CPU 0, name them by a number and pin a PUSH to the second I/O thread.
 */
void runThreadSteps(size_t &mismatchCount);

/*
 * Set a thread priority and SCHED_FIFO on a context that never starts its threads.
 */
void runPrioritySetStep(size_t &mismatchCount);

/*
 * Use the numbers of the draft options, of which a stable libzmq accepts two and refuses the others.
 */
void runOptionNumberSteps(bool draftAvailable, size_t &mismatchCount);

/*
 * Set the batches, the busy poll and the text prefix of the thread names of the draft API.
 * Get the count of the steps that did not behave as expected.
 */
[[nodiscard]] size_t runDraftSteps(int busyPollTime);

/*
 * Start the threads of a context with a thread priority and, if asked, SCHED_FIFO, which aborts without CAP_SYS_NICE.
 */
[[nodiscard]] int startWithThreadPriority(int threadPriority, bool fifo);

/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);

namespace {

struct MockTuningPlan
{
    // numbers of the draft options, which a stable zmq.h does not name
    static constexpr int zeroCopyOption = 10;         // ZMQ_ZERO_COPY_RECV of a context
    static constexpr int loopbackFastpathOption = 94; // ZMQ_LOOPBACK_FASTPATH
    static constexpr int inBatchSizeOption = 101;     // ZMQ_IN_BATCH_SIZE
    static constexpr int busyPollOption = 113;        // ZMQ_BUSY_POLL
    static constexpr int fifoPolicy = 1;              // SCHED_FIFO of Linux
    static constexpr int ioThreadCount = 2;           // I/O threads of the affinity steps
    static constexpr int threadNumber = 7;            // number prefix of the thread names
    static constexpr int unlistedCpu = 5;             // CPU that the affinity set never holds
    static constexpr uint64_t secondIoThread = 2;     // ZMQ_AFFINITY bit of the second I/O thread
    static constexpr std::chrono::milliseconds receiveTimeout = std::chrono::milliseconds(1000);
    static constexpr std::chrono::milliseconds threadStartTime = std::chrono::milliseconds(500);
};

} // namespace

int main(int argc, char *argv[])
{
    using namespace netcom;

    // the command line answers --help and a wrong command line by itself
    static constexpr uint64_t maximumBusyPollTime = 1000000;
    static constexpr uint64_t maximumThreadPriority = 99;
    CommandLine::CommandLine commandLine("netcom_example_52_io_tuning", "");
    commandLine.addNumberOption("--busy-poll",
                                "MICROSECONDS",
                                "ZMQ_BUSY_POLL of the draft step",
                                static_cast<uint64_t>(Settings::BUSY_POLL_TIME),
                                1,
                                maximumBusyPollTime);
    commandLine.addNumberOption(
        "--thread-priority",
        "N",
        "ZMQ_THREAD_PRIORITY for one socket instead of the checks, aborts without CAP_SYS_NICE",
        static_cast<uint64_t>(Settings::TUNED_THREAD_PRIORITY),
        1,
        maximumThreadPriority);
    commandLine.addFlag("--fifo", "with --thread-priority: ZMQ_THREAD_SCHED_POLICY SCHED_FIFO too");
    int commandLineExitCode = 0;
    if (!commandLine.parse(argc, argv, commandLineExitCode)) {
        return commandLineExitCode;
    }
    const Capability::CapabilityReport capabilityReport = Capability::getCapabilityReport();
    Utils::printLine(Capability::getCapabilityText(capabilityReport));

    // the priority mode shows the abort that the set of the option does not report
    if (commandLine.getGiven("--thread-priority")) {
        return startWithThreadPriority(static_cast<int>(commandLine.getNumber("--thread-priority")),
                                       commandLine.getFlag("--fifo"));
    }

    // the steps of the stable API, then the numbers and the names of the draft API
    size_t mismatchCount = 0;
    runThreadSteps(mismatchCount);
    runPrioritySetStep(mismatchCount);
    runOptionNumberSteps(capabilityReport.draftAvailable, mismatchCount);
    mismatchCount += runDraftSteps(static_cast<int>(commandLine.getNumber("--busy-poll")));

    // report the result
    if (mismatchCount != 0) {
        Utils::printLine("at least one step did not behave as expected");
        return CommonSettings::FAILED_EXIT_CODE;
    }
    Utils::printLine("every step behaved as expected");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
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

bool getIntegerOption(zmq::socket_t &socket, const int option, int &value)
{
    // read the option through the C API
    size_t valueSize = sizeof(value);
    return zmq_getsockopt(socket.handle(), option, &value, &valueSize) == 0;
}

bool setIntegerOption(zmq::socket_t &socket, const int option, const int value)
{
    // write the option through the C API
    return zmq_setsockopt(socket.handle(), option, &value, sizeof(value)) == 0;
}

bool isMessageDelivered(zmq::context_t &context, zmq::socket_t &push)
{
    using namespace netcom;

    // the PULL binds a port of the system, the PUSH connects it
    zmq::socket_t pull(context, zmq::socket_type::pull);
    pull.set(zmq::sockopt::linger, 0);
    pull.set(zmq::sockopt::rcvtimeo, static_cast<int>(MockTuningPlan::receiveTimeout.count()));
    pull.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS));
    push.connect(pull.get(zmq::sockopt::last_endpoint));
    push.send(zmq::str_buffer("tuned"), zmq::send_flags::none);
    zmq::message_t message;
    return pull.recv(message).has_value() && message.to_string() == "tuned";
}

void runThreadSteps(size_t &mismatchCount)
{
    using namespace netcom;

    // a CPU that the set does not hold can not be removed, CPU 0 exists on every machine
    zmq::context_t context;
    const int negativeResult = zmq_ctx_set(context.handle(), ZMQ_THREAD_AFFINITY_CPU_ADD, -1);
    const int negativeError = zmq_errno();
    const int removeResult = zmq_ctx_set(context.handle(),
                                         ZMQ_THREAD_AFFINITY_CPU_REMOVE,
                                         MockTuningPlan::unlistedCpu);
    const int removeError = zmq_errno();
    printCheck(
        "ZMQ_THREAD_AFFINITY_CPU_ADD -1 and a REMOVE of a CPU outside the set fail with EINVAL",
        negativeResult == -1 && negativeError == EINVAL && removeResult == -1
            && removeError == EINVAL,
        mismatchCount);
    printCheck("ZMQ_THREAD_AFFINITY_CPU_ADD 0 pins the threads that the first socket starts",
               zmq_ctx_set(context.handle(), ZMQ_THREAD_AFFINITY_CPU_ADD, 0) == 0,
               mismatchCount);

    // two I/O threads with a number as the prefix of their names
    context.set(zmq::ctxopt::io_threads, MockTuningPlan::ioThreadCount);
    context.set(zmq::ctxopt::thread_name_prefix, MockTuningPlan::threadNumber);
    printCheck("ZMQ_THREAD_NAME_PREFIX " + std::to_string(MockTuningPlan::threadNumber)
                   + " reads back as a number",
               context.get(zmq::ctxopt::thread_name_prefix) == MockTuningPlan::threadNumber,
               mismatchCount);

    // the PUSH goes to the second I/O thread, the affinity is a 64-bit mask of threads
    zmq::socket_t push(context, zmq::socket_type::push);
    push.set(zmq::sockopt::linger, 0);
    const uint64_t defaultAffinity = push.get(zmq::sockopt::affinity);
    push.set(zmq::sockopt::affinity, MockTuningPlan::secondIoThread);
    printCheck("ZMQ_AFFINITY is 0 by default and reads back as "
                   + std::to_string(MockTuningPlan::secondIoThread) + " after the set",
               defaultAffinity == 0
                   && push.get(zmq::sockopt::affinity) == MockTuningPlan::secondIoThread,
               mismatchCount);
    printCheck("ZMQ_AFFINITY refuses the size of an int with EINVAL",
               !setIntegerOption(push, ZMQ_AFFINITY, 1) && zmq_errno() == EINVAL,
               mismatchCount);
    printCheck("a message over tcp travels on the pinned I/O thread",
               isMessageDelivered(context, push),
               mismatchCount);

    // the reaper and the I/O threads carry the number, tests/test_ApiContextTuning.cpp reads their names
    Utils::printLine(
        "the threads of this context are named 7/ZMQbg/Reaper, 7/ZMQbg/IO/0 and 7/ZMQbg/IO/1");
}

void runPrioritySetStep(size_t &mismatchCount)
{
    // the values are stored, only the start of the threads applies them
    zmq::context_t context;
    printCheck("ZMQ_THREAD_PRIORITY " + std::to_string(netcom::Settings::TUNED_THREAD_PRIORITY)
                   + " and SCHED_FIFO return 0 on a context without sockets",
               zmq_ctx_set(context.handle(),
                           ZMQ_THREAD_PRIORITY,
                           netcom::Settings::TUNED_THREAD_PRIORITY)
                       == 0
                   && zmq_ctx_set(context.handle(),
                                  ZMQ_THREAD_SCHED_POLICY,
                                  MockTuningPlan::fifoPolicy)
                          == 0,
               mismatchCount);
}

void runOptionNumberSteps(const bool draftAvailable, size_t &mismatchCount)
{
    // ZMQ_ZERO_COPY_RECV and ZMQ_LOOPBACK_FASTPATH work in every build, only Windows uses the fast path
    zmq::context_t context;
    printCheck("the context option " + std::to_string(MockTuningPlan::zeroCopyOption)
                   + ", ZMQ_ZERO_COPY_RECV, reads 1 in every build",
               zmq_ctx_get(context.handle(), MockTuningPlan::zeroCopyOption) == 1,
               mismatchCount);
    zmq::socket_t push(context, zmq::socket_type::push);
    push.set(zmq::sockopt::linger, 0);
    int fastPath = 0;
    printCheck("the option " + std::to_string(MockTuningPlan::loopbackFastpathOption)
                   + ", ZMQ_LOOPBACK_FASTPATH, is set to 1 and reads back in every build",
               setIntegerOption(push, MockTuningPlan::loopbackFastpathOption, 1)
                   && getIntegerOption(push, MockTuningPlan::loopbackFastpathOption, fastPath)
                   && fastPath == 1,
               mismatchCount);

    // the batch and the busy poll exist in a draft libzmq only
    const bool batchSet = setIntegerOption(push,
                                           MockTuningPlan::inBatchSizeOption,
                                           netcom::Settings::ENGINE_BATCH_SIZE);
    const bool busyPollSet = setIntegerOption(push,
                                              MockTuningPlan::busyPollOption,
                                              netcom::Settings::BUSY_POLL_TIME);
    printCheck(std::string("the options ") + std::to_string(MockTuningPlan::inBatchSizeOption)
                   + " and " + std::to_string(MockTuningPlan::busyPollOption)
                   + (draftAvailable ? " are accepted by the draft build"
                                     : " fail with EINVAL in a stable build"),
               batchSet == draftAvailable && busyPollSet == draftAvailable,
               mismatchCount);
}

size_t runDraftSteps(const int busyPollTime)
{
    using namespace netcom;

#if defined(ZMQ_BUILD_DRAFT_API)
    // values of the draft steps, which a stable build never uses
    static constexpr int largeBatchSize = 65536;
    static constexpr std::string_view prefixText = "netcom";

    // the batches are 8192 bytes by default, a batch of 0 is refused
    size_t mismatchCount = 0;
    zmq::context_t context;
    zmq::socket_t push(context, zmq::socket_type::push);
    push.set(zmq::sockopt::linger, 0);
    int inBatchSize = 0;
    int outBatchSize = 0;
    printCheck("ZMQ_IN_BATCH_SIZE and ZMQ_OUT_BATCH_SIZE read "
                   + std::to_string(Settings::ENGINE_BATCH_SIZE) + " by default",
               getIntegerOption(push, ZMQ_IN_BATCH_SIZE, inBatchSize)
                   && getIntegerOption(push, ZMQ_OUT_BATCH_SIZE, outBatchSize)
                   && inBatchSize == Settings::ENGINE_BATCH_SIZE
                   && outBatchSize == Settings::ENGINE_BATCH_SIZE,
               mismatchCount);
    printCheck("ZMQ_OUT_BATCH_SIZE 0 fails with EINVAL, " + std::to_string(largeBatchSize)
                   + " reads back",
               !setIntegerOption(push, ZMQ_OUT_BATCH_SIZE, 0) && zmq_errno() == EINVAL
                   && setIntegerOption(push, ZMQ_OUT_BATCH_SIZE, largeBatchSize)
                   && getIntegerOption(push, ZMQ_OUT_BATCH_SIZE, outBatchSize)
                   && outBatchSize == largeBatchSize,
               mismatchCount);
    printCheck("ZMQ_ZERO_COPY_RECV of the context reads 1",
               context.get(zmq::ctxopt::zero_copy_recv) == 1,
               mismatchCount);

    // the busy poll is stored but not readable, the kernel refuses SO_BUSY_POLL to a plain user
    int busyPoll = 0;
    const bool busyPollSet = setIntegerOption(push, ZMQ_BUSY_POLL, busyPollTime);
    const bool busyPollRead = getIntegerOption(push, ZMQ_BUSY_POLL, busyPoll);
    printCheck("ZMQ_BUSY_POLL " + std::to_string(busyPollTime)
                   + " is set and its read fails with EINVAL",
               busyPollSet && !busyPollRead && zmq_errno() == EINVAL,
               mismatchCount);
    printCheck("a message over tcp arrives whatever the kernel answered to SO_BUSY_POLL",
               isMessageDelivered(context, push),
               mismatchCount);

    // a text prefix of the thread names goes through zmq_ctx_set_ext before the first socket
    zmq::context_t namedContext;
    const std::string threadPrefix(prefixText);
    const std::string longPrefix(Settings::MAXIMUM_THREAD_NAME_PREFIX_SIZE + 1, 'n');
    std::string readPrefix(Settings::MAXIMUM_THREAD_NAME_PREFIX_SIZE, '\0');
    size_t readSize = readPrefix.size();
    printCheck("zmq_ctx_set_ext refuses a prefix of " + std::to_string(longPrefix.size())
                   + " bytes with EINVAL",
               zmq_ctx_set_ext(namedContext.handle(),
                               ZMQ_THREAD_NAME_PREFIX,
                               longPrefix.data(),
                               longPrefix.size())
                       == -1
                   && zmq_errno() == EINVAL,
               mismatchCount);
    printCheck("zmq_ctx_set_ext sets the prefix " + threadPrefix
                   + " and zmq_ctx_get_ext reads it back",
               zmq_ctx_set_ext(namedContext.handle(),
                               ZMQ_THREAD_NAME_PREFIX,
                               threadPrefix.data(),
                               threadPrefix.size())
                       == 0
                   && zmq_ctx_get_ext(namedContext.handle(),
                                      ZMQ_THREAD_NAME_PREFIX,
                                      &readPrefix[0],
                                      &readSize)
                          == 0
                   && readPrefix.compare(0, threadPrefix.size(), threadPrefix) == 0,
               mismatchCount);
    Utils::printLine("libzmq cuts the names at 15 characters: netcom/ZMQbg/IO, netcom/ZMQbg/Re");
    return mismatchCount;
#else
    // a stable zmq.h names neither the options nor zmq_ctx_set_ext
    Utils::printLine("skip the batches, ZMQ_BUSY_POLL " + std::to_string(busyPollTime)
                     + " and the text prefix: they need the draft API");
    return 0;
#endif
}

int startWithThreadPriority(const int threadPriority, const bool fifo)
{
    using namespace netcom;

    // the sets return 0, the first socket starts the threads of the context, which apply the values
    zmq::context_t context;
    const int priorityResult = zmq_ctx_set(context.handle(), ZMQ_THREAD_PRIORITY, threadPriority);
    const int policyResult = fifo ? zmq_ctx_set(context.handle(),
                                                ZMQ_THREAD_SCHED_POLICY,
                                                MockTuningPlan::fifoPolicy)
                                  : 0;
    Utils::printLine("zmq_ctx_set returned " + std::to_string(priorityResult)
                     + " for ZMQ_THREAD_PRIORITY " + std::to_string(threadPriority)
                     + (fifo ? " and " + std::to_string(policyResult) + " for SCHED_FIFO" : ""));
    Utils::printLine(
        "the first socket starts the threads of the context, which abort without CAP_SYS_NICE");
    zmq::socket_t push(context, zmq::socket_type::push);
    push.set(zmq::sockopt::linger, 0);
    std::this_thread::sleep_for(MockTuningPlan::threadStartTime);
    Utils::printLine("the threads run with the priority, this process may raise it");
    return CommonSettings::SUCCEEDED_EXIT_CODE;
}
