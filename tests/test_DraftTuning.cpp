#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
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

using namespace netcom;

class TestDraftTuning
{
public:
    /*
     * Draft I/O tuning options test fixture: batches, busy poll, zero-copy receive, loopback fast path, text prefix.
     */
    TestDraftTuning()
        : push(context, zmq::socket_type::push)
        , pull(context, zmq::socket_type::pull)
    {
        // the sockets never wait for unsent messages at close
        push.set(zmq::sockopt::linger, 0);
        pull.set(zmq::sockopt::linger, 0);
    }
    ~TestDraftTuning() = default;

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
     * Connect the sender to the receiver over tcp and send the messages of the size.
     * Get the count of the messages that arrived in time.
     */
    [[nodiscard]] static size_t getDeliveredCount(zmq::socket_t &sender,
                                                  zmq::socket_t &receiver,
                                                  const size_t messageCount,
                                                  const size_t messageSize)
    {
        // the receiver binds a port of the system, the sender connects it
        receiver.set(zmq::sockopt::rcvtimeo, static_cast<int>(ReceiveTimeout.count()));
        receiver.bind(Endpoint::getTcpWildcardEndpoint(Settings::LOOPBACK_ADDRESS));
        sender.connect(receiver.get(zmq::sockopt::last_endpoint));
        const std::string body(messageSize, 'b');
        size_t deliveredCount = 0;
        for (size_t index = 0; index < messageCount; ++index) {
            sender.send(zmq::buffer(body), zmq::send_flags::none);
        }
        for (size_t index = 0; index < messageCount; ++index) {
            zmq::message_t message;
            if (!receiver.recv(message).has_value() || message.size() != messageSize) {
                return deliveredCount;
            }
            ++deliveredCount;
        }
        return deliveredCount;
    }

    // delete copy and move operators
    TestDraftTuning(const TestDraftTuning &other) = delete;
    TestDraftTuning &operator=(const TestDraftTuning &other) = delete;
    TestDraftTuning(TestDraftTuning &&other) noexcept = delete;
    TestDraftTuning &operator=(TestDraftTuning &&other) noexcept = delete;

protected:
    static constexpr int SmallBatchSize = 64;    // batch far below one message
    static constexpr int LargeBatchSize = 65536; // batch of eight times the default
    static constexpr size_t MessageCount = 100;  // messages of the delivery checks
    static constexpr size_t MessageSize = 1000;  // bytes of one message of the delivery checks
    static constexpr std::string_view ThreadPrefix = "netcom"; // text prefix of the thread names
    static constexpr std::string_view TaskDirectory = "/proc/self/task";
    static constexpr std::chrono::milliseconds ReceiveTimeout = std::chrono::milliseconds(2000);

    zmq::context_t context; // context of the sockets
    zmq::socket_t push;     // sender of the delivery checks
    zmq::socket_t pull;     // receiver of the delivery checks
};

TEST_CASE_METHOD(
    TestDraftTuning,
    "Batches are 8192 bytes by default, refuse 0 and carry messages larger than a batch",
    "[DraftTuning][testBatchSizes]")
{
    // both batches start at the default of libzmq
    int inBatchSize = 0;
    int outBatchSize = 0;
    REQUIRE(TestSupport::getIntegerOption(push.handle(), ZMQ_IN_BATCH_SIZE, inBatchSize));
    REQUIRE(TestSupport::getIntegerOption(push.handle(), ZMQ_OUT_BATCH_SIZE, outBatchSize));
    REQUIRE(inBatchSize == Settings::ENGINE_BATCH_SIZE);
    REQUIRE(outBatchSize == Settings::ENGINE_BATCH_SIZE);

    // a batch must hold at least one byte
    REQUIRE_FALSE(TestSupport::setIntegerOption(push.handle(), ZMQ_IN_BATCH_SIZE, 0));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE_FALSE(TestSupport::setIntegerOption(push.handle(), ZMQ_OUT_BATCH_SIZE, 0));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(TestSupport::setIntegerOption(push.handle(), ZMQ_OUT_BATCH_SIZE, LargeBatchSize));
    REQUIRE(TestSupport::getIntegerOption(push.handle(), ZMQ_OUT_BATCH_SIZE, outBatchSize));
    REQUIRE(outBatchSize == LargeBatchSize);

    // batches of 64 bytes still carry messages of 1000 bytes
    REQUIRE(TestSupport::setIntegerOption(push.handle(), ZMQ_OUT_BATCH_SIZE, SmallBatchSize));
    REQUIRE(TestSupport::setIntegerOption(pull.handle(), ZMQ_IN_BATCH_SIZE, SmallBatchSize));
    REQUIRE(getDeliveredCount(push, pull, MessageCount, MessageSize) == MessageCount);
}

TEST_CASE_METHOD(TestDraftTuning,
                 "Zero-copy receive is on by default and messages arrive with it off",
                 "[DraftTuning][testZeroCopyRecv]")
{
    // the context option reads the same through the C API and cppzmq
    REQUIRE(zmq_ctx_get(context.handle(), ZMQ_ZERO_COPY_RECV) == 1);
    REQUIRE(context.get(zmq::ctxopt::zero_copy_recv) == 1);

    // a socket reads the flag when it is created, so the copying sockets need a context of their own
    zmq::context_t copyingContext;
    copyingContext.set(zmq::ctxopt::zero_copy_recv, 0);
    REQUIRE(copyingContext.get(zmq::ctxopt::zero_copy_recv) == 0);
    REQUIRE(zmq_ctx_set(copyingContext.handle(), ZMQ_ZERO_COPY_RECV, -1) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    zmq::socket_t copyingPush(copyingContext, zmq::socket_type::push);
    zmq::socket_t copyingPull(copyingContext, zmq::socket_type::pull);
    copyingPush.set(zmq::sockopt::linger, 0);
    copyingPull.set(zmq::sockopt::linger, 0);
    REQUIRE(getDeliveredCount(copyingPush, copyingPull, MessageCount, MessageSize) == MessageCount);
}

TEST_CASE_METHOD(
    TestDraftTuning,
    "Busy poll is stored but not readable and messages arrive whatever the kernel answered",
    "[DraftTuning][testBusyPoll]")
{
    // libzmq writes the value of a read but misses its return 0, so the read fails
    REQUIRE(TestSupport::setIntegerOption(push.handle(), ZMQ_BUSY_POLL, Settings::BUSY_POLL_TIME));
    int busyPoll = 0;
    REQUIRE_FALSE(TestSupport::getIntegerOption(push.handle(), ZMQ_BUSY_POLL, busyPoll));
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(busyPoll == Settings::BUSY_POLL_TIME);

    // cppzmq sets the option as a flag, 1 microsecond
    pull.set(zmq::sockopt::busy_poll, true);

    // a plain user gets EPERM for SO_BUSY_POLL, libzmq goes on without it
    REQUIRE(getDeliveredCount(push, pull, MessageCount, MessageSize) == MessageCount);
}

TEST_CASE_METHOD(TestDraftTuning,
                 "Loopback fast path is off by default and accepted on every platform",
                 "[DraftTuning][testLoopbackFastpath]")
{
    // only Windows asks for SIO_LOOPBACK_FAST_PATH, the other platforms store the flag
    int fastPath = -1;
    REQUIRE(TestSupport::getIntegerOption(push.handle(), ZMQ_LOOPBACK_FASTPATH, fastPath));
    REQUIRE(fastPath == 0);
    REQUIRE(TestSupport::setIntegerOption(push.handle(), ZMQ_LOOPBACK_FASTPATH, 1));
    REQUIRE(TestSupport::setIntegerOption(pull.handle(), ZMQ_LOOPBACK_FASTPATH, 1));
    REQUIRE(TestSupport::getIntegerOption(push.handle(), ZMQ_LOOPBACK_FASTPATH, fastPath));
    REQUIRE(fastPath == 1);
    REQUIRE(getDeliveredCount(push, pull, MessageCount, MessageSize) == MessageCount);
}

TEST_CASE_METHOD(
    TestDraftTuning,
    "A text prefix of the thread names goes through zmq_ctx_set_ext and zmq_ctx_get_ext",
    "[DraftTuning][testThreadNamePrefix]")
{
    // the context of the fixture has sockets already, a fresh one takes the prefix before its first socket
    zmq::context_t namedContext;
    const std::string threadPrefix(ThreadPrefix);
    REQUIRE(zmq_ctx_set_ext(namedContext.handle(),
                            ZMQ_THREAD_NAME_PREFIX,
                            threadPrefix.data(),
                            threadPrefix.size())
            == 0);

    // the read copies the text without a zero byte and leaves the size as it was
    std::string readPrefix(Settings::MAXIMUM_THREAD_NAME_PREFIX_SIZE, '\0');
    size_t readSize = readPrefix.size();
    REQUIRE(zmq_ctx_get_ext(namedContext.handle(), ZMQ_THREAD_NAME_PREFIX, &readPrefix[0], &readSize)
            == 0);
    REQUIRE(readPrefix.substr(0, threadPrefix.size()) == threadPrefix);
    REQUIRE(readSize == Settings::MAXIMUM_THREAD_NAME_PREFIX_SIZE);

    // a buffer smaller than the prefix and a prefix of 17 bytes are refused, the number read is atoi of the text
    std::string shortBuffer(2, '\0');
    size_t shortSize = shortBuffer.size();
    REQUIRE(
        zmq_ctx_get_ext(namedContext.handle(), ZMQ_THREAD_NAME_PREFIX, &shortBuffer[0], &shortSize)
        == -1);
    REQUIRE(zmq_errno() == EINVAL);
    const std::string longPrefix(Settings::MAXIMUM_THREAD_NAME_PREFIX_SIZE + 1, 'n');
    REQUIRE(zmq_ctx_set_ext(namedContext.handle(),
                            ZMQ_THREAD_NAME_PREFIX,
                            longPrefix.data(),
                            longPrefix.size())
            == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_ctx_get(namedContext.handle(), ZMQ_THREAD_NAME_PREFIX) == 0);

    // libzmq cuts a thread name at 15 characters, a new thread names itself after the socket
    zmq::socket_t namedSocket(namedContext, zmq::socket_type::push);
    namedSocket.set(zmq::sockopt::linger, 0);
    if (getThreadNames().empty()) {
        SKIP("this system has no " + std::string(TaskDirectory));
    }
    REQUIRE(TestSupport::waitFor([]() {
        const std::vector<std::string> names = getThreadNames();
        return std::count(names.cbegin(), names.cend(), "netcom/ZMQbg/IO") == 1
               && std::count(names.cbegin(), names.cend(), "netcom/ZMQbg/Re") == 1;
    }));
}
