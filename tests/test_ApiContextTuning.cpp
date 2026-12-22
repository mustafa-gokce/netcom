#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include <dirent.h>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Capability.h"

using namespace netcom;

class TestApiContextTuning
{
public:
    /*
     * Thread and I/O tuning options of a context test fixture.
     */
    TestApiContextTuning() = default;
    ~TestApiContextTuning() = default;

    /*
     * Get the names of the threads of this process from /proc, empty on a system without /proc.
     */
    [[nodiscard]] static std::vector<std::string> getThreadNames()
    {
        // every thread of the process has a directory with its name in the file comm
        std::vector<std::string> names;
        DIR *directory = opendir(std::string(TaskDirectory).c_str());
        if (directory == nullptr) {
            return names;
        }
        for (const dirent *entry = readdir(directory); entry != nullptr;
             entry = readdir(directory)) {
            const std::string threadId(entry->d_name);
            if (threadId.empty() || threadId.front() == '.') {
                continue;
            }
            std::ifstream nameFile(std::string(TaskDirectory) + "/" + threadId + "/comm");
            std::string name;
            if (std::getline(nameFile, name)) {
                names.push_back(name);
            }
        }
        closedir(directory);
        return names;
    }

    /*
     * Connect the PUSH to a PULL over tcp on the loopback address.
     * Get true when one message arrives in time.
     */
    [[nodiscard]] static bool getDelivered(zmq::context_t &context, zmq::socket_t &push)
    {
        // the PULL binds a port of the system, the PUSH connects it
        zmq::socket_t pull(context, zmq::socket_type::pull);
        pull.set(zmq::sockopt::linger, 0);
        pull.set(zmq::sockopt::rcvtimeo, static_cast<int>(ReceiveTimeout.count()));
        pull.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS));
        push.connect(pull.get(zmq::sockopt::last_endpoint));
        push.send(zmq::str_buffer("tuned"), zmq::send_flags::none);
        zmq::message_t message;
        return pull.recv(message).has_value() && message.to_string() == "tuned";
    }

    // delete copy and move operators
    TestApiContextTuning(const TestApiContextTuning &other) = delete;
    TestApiContextTuning &operator=(const TestApiContextTuning &other) = delete;
    TestApiContextTuning(TestApiContextTuning &&other) noexcept = delete;
    TestApiContextTuning &operator=(TestApiContextTuning &&other) noexcept = delete;

protected:
    static constexpr int ZeroCopyOption = 10;         // ZMQ_ZERO_COPY_RECV, named by a draft zmq.h
    static constexpr int LoopbackFastpathOption = 94; // ZMQ_LOOPBACK_FASTPATH, named by a draft zmq.h
    static constexpr int InBatchSizeOption = 101;     // ZMQ_IN_BATCH_SIZE, named by a draft zmq.h
    static constexpr int BusyPollOption = 113;        // ZMQ_BUSY_POLL, named by a draft zmq.h
    static constexpr int FifoPolicy = 1;              // SCHED_FIFO of Linux
    static constexpr int IoThreadCount = 2;           // I/O threads of the affinity cases
    static constexpr int ThreadNumber = 7;            // number prefix of the thread names
    static constexpr int UnlistedCpu = 5;             // CPU that the affinity set never holds
    static constexpr uint64_t SecondIoThread = 2;     // ZMQ_AFFINITY bit of the second I/O thread
    static constexpr std::string_view TaskDirectory = "/proc/self/task";
    static constexpr std::chrono::milliseconds ReceiveTimeout = std::chrono::milliseconds(1000);
};

TEST_CASE_METHOD(TestApiContextTuning,
                 "CPU affinity refuses a negative CPU and the removal of a CPU outside the set",
                 "[ApiContextTuning][testCpuAffinity]")
{
    // a refused value leaves the set as it was
    zmq::context_t context;
    REQUIRE(zmq_ctx_set(context.handle(), ZMQ_THREAD_AFFINITY_CPU_ADD, -1) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_ctx_set(context.handle(), ZMQ_THREAD_AFFINITY_CPU_REMOVE, UnlistedCpu) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // CPU 0 exists on every machine, the I/O thread that the first socket starts runs there
    REQUIRE(zmq_ctx_set(context.handle(), ZMQ_THREAD_AFFINITY_CPU_ADD, 0) == 0);
    zmq::socket_t push(context, zmq::socket_type::push);
    push.set(zmq::sockopt::linger, 0);
    REQUIRE(getDelivered(context, push));
}

TEST_CASE_METHOD(TestApiContextTuning,
                 "ZMQ_AFFINITY pins a socket to the second of two I/O threads",
                 "[ApiContextTuning][testSocketAffinity]")
{
    // the affinity is a 64-bit mask of I/O threads, 0 lets libzmq choose
    zmq::context_t context(IoThreadCount);
    zmq::socket_t push(context, zmq::socket_type::push);
    push.set(zmq::sockopt::linger, 0);
    REQUIRE(push.get(zmq::sockopt::affinity) == static_cast<uint64_t>(0));
    push.set(zmq::sockopt::affinity, SecondIoThread);
    REQUIRE(push.get(zmq::sockopt::affinity) == SecondIoThread);

    // the size of an int is refused, the C API needs a uint64_t
    REQUIRE_FALSE(TestSupport::setIntegerOption(push.handle(), ZMQ_AFFINITY, 1));
    REQUIRE(zmq_errno() == EINVAL);
    uint64_t affinity = 0;
    size_t affinitySize = sizeof(affinity);
    REQUIRE(zmq_getsockopt(push.handle(), ZMQ_AFFINITY, &affinity, &affinitySize) == 0);
    REQUIRE(affinity == SecondIoThread);

    // the pinned socket carries messages
    REQUIRE(getDelivered(context, push));
}

TEST_CASE_METHOD(TestApiContextTuning,
                 "Thread names carry the number prefix of the context",
                 "[ApiContextTuning][testThreadNames]")
{
    // the first socket starts the reaper and the I/O threads with the prefix
    zmq::context_t context;
    context.set(zmq::ctxopt::io_threads, IoThreadCount);
    context.set(zmq::ctxopt::thread_name_prefix, ThreadNumber);
    zmq::socket_t push(context, zmq::socket_type::push);
    push.set(zmq::sockopt::linger, 0);
    if (getThreadNames().empty()) {
        SKIP("this system has no " + std::string(TaskDirectory));
    }

    // a new thread names itself, the names show up a moment after the socket
    REQUIRE(TestSupport::waitFor([]() {
        const std::vector<std::string> names = getThreadNames();
        return std::count(names.cbegin(), names.cend(), "7/ZMQbg/IO/0") == 1
               && std::count(names.cbegin(), names.cend(), "7/ZMQbg/IO/1") == 1
               && std::count(names.cbegin(), names.cend(), "7/ZMQbg/Reaper") == 1;
    }));
}

TEST_CASE_METHOD(
    TestApiContextTuning,
    "Thread priority and SCHED_FIFO are stored without a check until a socket starts the threads",
    "[ApiContextTuning][testThreadPriority]")
{
    // no socket of this context ever starts an I/O thread, so no thread applies the values
    zmq::context_t context;
    REQUIRE(zmq_ctx_set(context.handle(), ZMQ_THREAD_PRIORITY, Settings::TUNED_THREAD_PRIORITY)
            == 0);
    REQUIRE(zmq_ctx_set(context.handle(), ZMQ_THREAD_SCHED_POLICY, FifoPolicy) == 0);
    REQUIRE(zmq_ctx_get(context.handle(), ZMQ_THREAD_SCHED_POLICY) == FifoPolicy);
    REQUIRE(zmq_ctx_set(context.handle(), ZMQ_THREAD_SCHED_POLICY, -1) == -1);
    REQUIRE(zmq_errno() == EINVAL);
}

TEST_CASE_METHOD(
    TestApiContextTuning,
    "Two draft numbers work in every build, the batch and the busy poll only in a draft one",
    "[ApiContextTuning][testDraftNumbers]")
{
    // ZMQ_ZERO_COPY_RECV and ZMQ_LOOPBACK_FASTPATH sit outside the draft guards of libzmq
    zmq::context_t context;
    REQUIRE(zmq_ctx_get(context.handle(), ZeroCopyOption) == 1);
    zmq::socket_t push(context, zmq::socket_type::push);
    push.set(zmq::sockopt::linger, 0);
    REQUIRE(TestSupport::setIntegerOption(push.handle(), LoopbackFastpathOption, 1));
    int fastPath = 0;
    size_t fastPathSize = sizeof(fastPath);
    REQUIRE(zmq_getsockopt(push.handle(), LoopbackFastpathOption, &fastPath, &fastPathSize) == 0);
    REQUIRE(fastPath == 1);

    // a stable libzmq refuses the batch and the busy poll
    const bool draftAvailable = Capability::getCapabilityReport().draftAvailable;
    REQUIRE(
        TestSupport::setIntegerOption(push.handle(), InBatchSizeOption, Settings::ENGINE_BATCH_SIZE)
        == draftAvailable);
    REQUIRE(TestSupport::setIntegerOption(push.handle(), BusyPollOption, Settings::BUSY_POLL_TIME)
            == draftAvailable);
    REQUIRE(getDelivered(context, push));
}
