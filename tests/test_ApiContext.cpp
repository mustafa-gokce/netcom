#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"

using namespace netcom;

class TestApiContext
{
public:
    /*
     * ZeroMQ context API test fixture.
     */
    TestApiContext() = default;
    ~TestApiContext() = default;

    /*
     * Get an integer option of a socket handle.
     * Get false when the call fails.
     */
    [[nodiscard]] static bool getSocketOption(void *socket, const int option, int &value)
    {
        // read the integer option
        size_t valueSize = sizeof(value);
        return zmq_getsockopt(socket, option, &value, &valueSize) == 0;
    }

    /*
     * Set the linger of a socket handle to zero, so closing it never waits for unsent messages.
     */
    [[nodiscard]] static bool setNoLinger(void *socket)
    {
        // a linger of zero drops the unsent messages at close
        const int linger = 0;
        return zmq_setsockopt(socket, ZMQ_LINGER, &linger, sizeof(linger)) == 0;
    }

    // delete copy and move operators
    TestApiContext(const TestApiContext &other) = delete;
    TestApiContext &operator=(const TestApiContext &other) = delete;
    TestApiContext(TestApiContext &&other) noexcept = delete;
    TestApiContext &operator=(TestApiContext &&other) noexcept = delete;

protected:
    static constexpr int SocketLimit = 3;           // sockets that the limit tests allow
    static constexpr int IoThreadCount = 2;         // I/O threads that the option tests ask for
    static constexpr int ThreadNamePrefix = 7;      // thread name prefix number of the option tests
    static constexpr int MaximumMessage = 4096;     // maximum message size of the option tests
    static constexpr int UnknownOption = 424242;    // context option that does not exist
    static constexpr int PendingResult = INT_MIN;   // result of a call that has not returned yet
    static constexpr size_t EndpointSize = 256;     // room for the text of an endpoint
    static constexpr size_t ReceiveBufferSize = 16; // room for a received test message
};

TEST_CASE_METHOD(TestApiContext,
                 "New context has the default options of libzmq and of Settings",
                 "[ApiContext][testDefaults]")
{
    // create a context
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);

    // check the defaults against the constants of the header and the Settings of netcom
    REQUIRE(zmq_ctx_get(context, ZMQ_IO_THREADS) == ZMQ_IO_THREADS_DFLT);
    REQUIRE(zmq_ctx_get(context, ZMQ_MAX_SOCKETS) == ZMQ_MAX_SOCKETS_DFLT);
    REQUIRE(ZMQ_IO_THREADS_DFLT == Settings::IO_THREAD_COUNT);
    REQUIRE(ZMQ_MAX_SOCKETS_DFLT == Settings::MAXIMUM_SOCKET_COUNT);

    // check the other options that a new context starts with
    REQUIRE(zmq_ctx_get(context, ZMQ_IPV6) == 0);
    REQUIRE(zmq_ctx_get(context, ZMQ_BLOCKY) == 1);
    REQUIRE(zmq_ctx_get(context, ZMQ_MAX_MSGSZ) == INT_MAX);
    REQUIRE(zmq_ctx_get(context, ZMQ_THREAD_SCHED_POLICY) == ZMQ_THREAD_SCHED_POLICY_DFLT);
    REQUIRE(zmq_ctx_get(context, ZMQ_THREAD_NAME_PREFIX) == 0);
    REQUIRE(ZMQ_THREAD_PRIORITY_DFLT == -1);

    // the size of a message structure is part of the binary interface
    REQUIRE(zmq_ctx_get(context, ZMQ_MSG_T_SIZE) == static_cast<int>(sizeof(zmq_msg_t)));

    // the socket limit, 65535 cut to what the poller allows, is at least the default
    REQUIRE(zmq_ctx_get(context, ZMQ_SOCKET_LIMIT) >= ZMQ_MAX_SOCKETS_DFLT);
    REQUIRE(zmq_ctx_term(context) == 0);
}

TEST_CASE_METHOD(TestApiContext,
                 "Context option ZMQ_SOCKET_LIMIT shares its number with the thread priority",
                 "[ApiContext][testSocketLimit]")
{
    // the two options have one number, so a get of the thread priority returns the socket limit
    REQUIRE(ZMQ_SOCKET_LIMIT == ZMQ_THREAD_PRIORITY);
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);
    REQUIRE(zmq_ctx_get(context, ZMQ_THREAD_PRIORITY) == zmq_ctx_get(context, ZMQ_SOCKET_LIMIT));

    // a set of the number sets the thread priority, which refuses its default -1 (a priority is never negative)
    REQUIRE(zmq_ctx_set(context, ZMQ_THREAD_PRIORITY, ZMQ_THREAD_PRIORITY_DFLT) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_ctx_term(context) == 0);
}

TEST_CASE_METHOD(TestApiContext,
                 "Context options are set and read back before the first socket",
                 "[ApiContext][testSetGet]")
{
    // create a context
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);

    // set the options that can be read back
    REQUIRE(zmq_ctx_set(context, ZMQ_IO_THREADS, IoThreadCount) == 0);
    REQUIRE(zmq_ctx_set(context, ZMQ_MAX_SOCKETS, SocketLimit) == 0);
    REQUIRE(zmq_ctx_set(context, ZMQ_IPV6, 1) == 0);
    REQUIRE(zmq_ctx_set(context, ZMQ_BLOCKY, 0) == 0);
    REQUIRE(zmq_ctx_set(context, ZMQ_MAX_MSGSZ, MaximumMessage) == 0);
    REQUIRE(zmq_ctx_set(context, ZMQ_THREAD_NAME_PREFIX, ThreadNamePrefix) == 0);
    REQUIRE(zmq_ctx_get(context, ZMQ_IO_THREADS) == IoThreadCount);
    REQUIRE(zmq_ctx_get(context, ZMQ_MAX_SOCKETS) == SocketLimit);
    REQUIRE(zmq_ctx_get(context, ZMQ_IPV6) == 1);
    REQUIRE(zmq_ctx_get(context, ZMQ_BLOCKY) == 0);
    REQUIRE(zmq_ctx_get(context, ZMQ_MAX_MSGSZ) == MaximumMessage);
    REQUIRE(zmq_ctx_get(context, ZMQ_THREAD_NAME_PREFIX) == ThreadNamePrefix);

    // the CPU affinity options only add or remove a CPU and cannot be read (no socket starts a thread here)
    REQUIRE(zmq_ctx_set(context, ZMQ_THREAD_AFFINITY_CPU_ADD, 0) == 0);
    REQUIRE(zmq_ctx_set(context, ZMQ_THREAD_AFFINITY_CPU_REMOVE, 0) == 0);
    REQUIRE(zmq_ctx_get(context, ZMQ_THREAD_AFFINITY_CPU_ADD) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_ctx_get(context, ZMQ_THREAD_AFFINITY_CPU_REMOVE) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_ctx_term(context) == 0);
}

TEST_CASE_METHOD(TestApiContext,
                 "Context options refuse values and numbers that do not exist",
                 "[ApiContext][testOptionErrors]")
{
    // create a context
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);

    // negative counts fail with EINVAL
    REQUIRE(zmq_ctx_set(context, ZMQ_IO_THREADS, -1) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_ctx_set(context, ZMQ_MAX_SOCKETS, -1) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // the scheduling policy of threads cannot be negative, the default -1 is no value to set
    REQUIRE(zmq_ctx_set(context, ZMQ_THREAD_SCHED_POLICY, ZMQ_THREAD_SCHED_POLICY_DFLT) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // the size of the message structure is read only
    REQUIRE(zmq_ctx_set(context, ZMQ_MSG_T_SIZE, 1) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // an unknown option number fails in both directions
    REQUIRE(zmq_ctx_set(context, UnknownOption, 1) == -1);
    REQUIRE(zmq_errno() == EINVAL);
    REQUIRE(zmq_ctx_get(context, UnknownOption) == -1);
    REQUIRE(zmq_errno() == EINVAL);

    // a null context fails with EFAULT
    REQUIRE(zmq_ctx_set(nullptr, ZMQ_IO_THREADS, 1) == -1);
    REQUIRE(zmq_errno() == EFAULT);
    REQUIRE(zmq_ctx_get(nullptr, ZMQ_IO_THREADS) == -1);
    REQUIRE(zmq_errno() == EFAULT);
    REQUIRE(zmq_socket(nullptr, ZMQ_PUSH) == nullptr);
    REQUIRE(zmq_errno() == EFAULT);
    REQUIRE(zmq_ctx_term(context) == 0);
}

TEST_CASE_METHOD(TestApiContext,
                 "Socket limit set after the first socket changes nothing for the running context",
                 "[ApiContext][testOptionsAfterStart]")
{
    // the first socket starts the I/O threads and fixes the socket slots
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);
    REQUIRE(zmq_ctx_set(context, ZMQ_MAX_SOCKETS, SocketLimit) == 0);
    std::vector<void *> sockets;
    for (int socketIndex = 0; socketIndex < SocketLimit; ++socketIndex) {
        void *socket = zmq_socket(context, ZMQ_PUSH);
        REQUIRE_FALSE(socket == nullptr);
        REQUIRE(setNoLinger(socket));
        sockets.push_back(socket);
    }

    // a higher limit is accepted now, but the context does not grow
    REQUIRE(zmq_ctx_set(context, ZMQ_MAX_SOCKETS, SocketLimit * 2) == 0);
    REQUIRE(zmq_socket(context, ZMQ_PUSH) == nullptr);
    REQUIRE(zmq_errno() == EMFILE);

    // close before terminate
    std::for_each(sockets.cbegin(), sockets.cend(), [](void *socket) {
        REQUIRE(zmq_close(socket) == 0);
    });
    REQUIRE(zmq_ctx_term(context) == 0);
}

TEST_CASE_METHOD(TestApiContext,
                 "Socket limit of a context stops the next socket with EMFILE until one closes",
                 "[ApiContext][testSocketCountLimit]")
{
    // allow three sockets
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);
    REQUIRE(zmq_ctx_set(context, ZMQ_MAX_SOCKETS, SocketLimit) == 0);
    std::vector<void *> sockets;
    for (int socketIndex = 0; socketIndex < SocketLimit; ++socketIndex) {
        void *socket = zmq_socket(context, ZMQ_PUSH);
        REQUIRE_FALSE(socket == nullptr);
        REQUIRE(setNoLinger(socket));
        sockets.push_back(socket);
    }

    // the next socket is refused
    REQUIRE(zmq_socket(context, ZMQ_PUSH) == nullptr);
    REQUIRE(zmq_errno() == EMFILE);

    // closing a socket frees its place (the context reaps the slot in its own thread, so wait for it)
    REQUIRE(zmq_close(sockets.back()) == 0);
    sockets.pop_back();
    void *replacement = nullptr;
    REQUIRE(TestSupport::waitFor([context, &replacement]() {
        replacement = zmq_socket(context, ZMQ_PUSH);
        return replacement != nullptr;
    }));
    sockets.push_back(replacement);
    REQUIRE(setNoLinger(replacement));

    // close the sockets before the context
    std::for_each(sockets.cbegin(), sockets.cend(), [](void *socket) {
        REQUIRE(zmq_close(socket) == 0);
    });
    REQUIRE(zmq_ctx_term(context) == 0);
}

TEST_CASE_METHOD(TestApiContext,
                 "Socket gets an infinite linger from libzmq unless the context is not blocky",
                 "[ApiContext][testBlockyLinger]")
{
    // the default linger of 4.3.5 is infinite (-1), the reason of the classic hang at context termination
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);
    void *socket = zmq_socket(context, ZMQ_PUSH);
    REQUIRE_FALSE(socket == nullptr);
    int linger = 0;
    REQUIRE(getSocketOption(socket, ZMQ_LINGER, linger));
    REQUIRE(linger == -1);

    // the test never closes with the infinite linger
    REQUIRE(setNoLinger(socket));
    REQUIRE(zmq_close(socket) == 0);
    REQUIRE(zmq_ctx_term(context) == 0);

    // a context that is not blocky gives its sockets a linger of zero
    void *quickContext = zmq_ctx_new();
    REQUIRE_FALSE(quickContext == nullptr);
    REQUIRE(zmq_ctx_set(quickContext, ZMQ_BLOCKY, 0) == 0);
    void *quickSocket = zmq_socket(quickContext, ZMQ_PUSH);
    REQUIRE_FALSE(quickSocket == nullptr);
    int quickLinger = -1;
    REQUIRE(getSocketOption(quickSocket, ZMQ_LINGER, quickLinger));
    REQUIRE(quickLinger == 0);
    REQUIRE(zmq_close(quickSocket) == 0);
    REQUIRE(zmq_ctx_term(quickContext) == 0);
}

TEST_CASE_METHOD(TestApiContext,
                 "Sockets of a context with IPv6 on start with IPv6 on",
                 "[ApiContext][testIpv6Inheritance]")
{
    // the option of the context is the default of its sockets
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);
    void *plainSocket = zmq_socket(context, ZMQ_PUSH);
    REQUIRE_FALSE(plainSocket == nullptr);
    REQUIRE(setNoLinger(plainSocket));
    int plainIpv6 = -1;
    REQUIRE(getSocketOption(plainSocket, ZMQ_IPV6, plainIpv6));
    REQUIRE(plainIpv6 == 0);
    REQUIRE(zmq_close(plainSocket) == 0);
    REQUIRE(zmq_ctx_term(context) == 0);

    // a second context with the option set
    void *ipv6Context = zmq_ctx_new();
    REQUIRE_FALSE(ipv6Context == nullptr);
    REQUIRE(zmq_ctx_set(ipv6Context, ZMQ_IPV6, 1) == 0);
    void *ipv6Socket = zmq_socket(ipv6Context, ZMQ_PUSH);
    REQUIRE_FALSE(ipv6Socket == nullptr);
    REQUIRE(setNoLinger(ipv6Socket));
    int ipv6 = 0;
    REQUIRE(getSocketOption(ipv6Socket, ZMQ_IPV6, ipv6));
    REQUIRE(ipv6 == 1);
    REQUIRE(zmq_close(ipv6Socket) == 0);
    REQUIRE(zmq_ctx_term(ipv6Context) == 0);
}

TEST_CASE_METHOD(TestApiContext,
                 "Closing the sockets first lets the context terminate with a message in flight",
                 "[ApiContext][testCloseOrder]")
{
    // a socket queues a message for a peer that does not read it
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);
    void *receiver = zmq_socket(context, ZMQ_PULL);
    REQUIRE_FALSE(receiver == nullptr);
    REQUIRE(setNoLinger(receiver));
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("close-order");
    REQUIRE(zmq_bind(receiver, endpoint.c_str()) == 0);
    void *socket = zmq_socket(context, ZMQ_PUSH);
    REQUIRE_FALSE(socket == nullptr);
    REQUIRE(setNoLinger(socket));
    REQUIRE(zmq_connect(socket, endpoint.c_str()) == 0);
    REQUIRE(zmq_send(socket, "queued", 6, ZMQ_DONTWAIT) == 6);

    // a linger of zero drops the message at close, so the termination does not wait
    REQUIRE(zmq_close(socket) == 0);
    REQUIRE(zmq_close(receiver) == 0);
    REQUIRE(zmq_ctx_term(context) == 0);
}

TEST_CASE_METHOD(TestApiContext,
                 "Finite linger makes the context termination wait for the linger and then return",
                 "[ApiContext][testFiniteLinger]")
{
    // reserve a TCP port that nobody listens on after the bind closes
    void *reservingContext = zmq_ctx_new();
    REQUIRE_FALSE(reservingContext == nullptr);
    void *reservingSocket = zmq_socket(reservingContext, ZMQ_PULL);
    REQUIRE_FALSE(reservingSocket == nullptr);
    REQUIRE(setNoLinger(reservingSocket));
    REQUIRE(zmq_bind(reservingSocket, TestSupport::getWildcardEndpoint().c_str()) == 0);
    std::vector<char> endpoint(EndpointSize, '\0');
    size_t endpointSize = endpoint.size();
    REQUIRE(zmq_getsockopt(reservingSocket, ZMQ_LAST_ENDPOINT, endpoint.data(), &endpointSize) == 0);
    REQUIRE(zmq_close(reservingSocket) == 0);

    // NOTE: zmq_close leaves the listener to the reaper, the context termination waits for it
    REQUIRE(zmq_ctx_term(reservingContext) == 0);

    // send to the closed port with the linger of the settings
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);
    void *socket = zmq_socket(context, ZMQ_PUSH);
    REQUIRE_FALSE(socket == nullptr);
    const int linger = static_cast<int>(Settings::SOCKET_LINGER_TIMEOUT_MSEC.count());
    REQUIRE(zmq_setsockopt(socket, ZMQ_LINGER, &linger, sizeof(linger)) == 0);
    int readLinger = 0;
    REQUIRE(getSocketOption(socket, ZMQ_LINGER, readLinger));
    REQUIRE(readLinger == linger);
    REQUIRE(zmq_connect(socket, endpoint.data()) == 0);
    REQUIRE(zmq_send(socket, "unsent", 6, ZMQ_DONTWAIT) == 6);
    REQUIRE(zmq_close(socket) == 0);

    // the termination waits for the linger, which started at the close, and returns, it never hangs
    const std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
    REQUIRE(zmq_ctx_term(context) == 0);
    const std::chrono::milliseconds waitedTime
        = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()
                                                                - startTime);
    REQUIRE(waitedTime >= Settings::SOCKET_LINGER_TIMEOUT_MSEC / 2);
    REQUIRE(waitedTime < Settings::SOCKET_LINGER_TIMEOUT_MSEC + Settings::TEST_WAIT_TIMEOUT_MSEC);
}

TEST_CASE_METHOD(TestApiContext,
                 "Context shutdown makes every call of the context fail with ETERM",
                 "[ApiContext][testShutdown]")
{
    // create a socket and shut the context down
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);
    void *socket = zmq_socket(context, ZMQ_PUSH);
    REQUIRE_FALSE(socket == nullptr);
    REQUIRE(setNoLinger(socket));
    REQUIRE(zmq_ctx_shutdown(context) == 0);

    // calls on the socket fail with ETERM
    REQUIRE(zmq_send(socket, "late", 4, ZMQ_DONTWAIT) == -1);
    REQUIRE(zmq_errno() == ETERM);
    REQUIRE(zmq_bind(socket, TestSupport::getUniqueInprocEndpoint("shutdown").c_str()) == -1);
    REQUIRE(zmq_errno() == ETERM);

    // new sockets are refused with ETERM
    REQUIRE(zmq_socket(context, ZMQ_PUSH) == nullptr);
    REQUIRE(zmq_errno() == ETERM);

    // a second shutdown is harmless, closing still works and the termination finishes the job
    REQUIRE(zmq_ctx_shutdown(context) == 0);
    REQUIRE(zmq_close(socket) == 0);
    REQUIRE(zmq_ctx_term(context) == 0);
}

TEST_CASE_METHOD(TestApiContext,
                 "Receive that blocks in a thread ends with ETERM when the context shuts down",
                 "[ApiContext][testBlockedReceive]")
{
    // create the shared context, the only object that threads share
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);

    // receive in a thread that opens its own socket
    std::atomic<bool> started(false);
    std::atomic<int> receiveResult(PendingResult);
    std::atomic<int> receiveError(0);
    std::thread receiver([context, &started, &receiveResult, &receiveError]() {
        void *socket = zmq_socket(context, ZMQ_PULL);
        if (socket == nullptr) {
            // the main thread sees no start
            return;
        }

        // block in the receive until the shutdown (the start is told once the linger is zero)
        std::vector<char> buffer(ReceiveBufferSize, '\0');
        started.store(setNoLinger(socket));
        receiveResult.store(zmq_recv(socket, buffer.data(), buffer.size(), 0));
        receiveError.store(zmq_errno());
        zmq_close(socket);
    });

    // shut the context down once the thread works, and join it before any check
    const bool threadStarted = TestSupport::waitFor(
        [&started]() noexcept { return started.load(); });
    const int shutdownResult = zmq_ctx_shutdown(context);
    receiver.join();
    REQUIRE(threadStarted);
    REQUIRE(shutdownResult == 0);

    // the receive returned -1 with ETERM and the termination finishes without a wait
    REQUIRE(receiveResult.load() == -1);
    REQUIRE(receiveError.load() == ETERM);
    REQUIRE(zmq_ctx_term(context) == 0);
}

TEST_CASE_METHOD(
    TestApiContext,
    "Context termination waits for the last open socket and shuts the context down first",
    "[ApiContext][testTermination]")
{
    // open a socket in this thread
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);
    void *socket = zmq_socket(context, ZMQ_PULL);
    REQUIRE_FALSE(socket == nullptr);
    REQUIRE(setNoLinger(socket));

    // terminate the context in a second thread, which blocks while the socket stays open
    std::atomic<int> termResult(PendingResult);
    std::thread terminator([context, &termResult]() { termResult.store(zmq_ctx_term(context)); });

    // the termination shut the context down, so the socket calls fail with ETERM
    const bool shutdownSeen = TestSupport::waitFor([socket]() {
        char buffer = 0;
        return zmq_recv(socket, &buffer, 1, ZMQ_DONTWAIT) == -1 && zmq_errno() == ETERM;
    });
    const int earlyResult = termResult.load();

    // closing the last socket lets the termination return, the thread is joined before any check
    const int closeResult = zmq_close(socket);
    terminator.join();
    REQUIRE(shutdownSeen);
    REQUIRE(earlyResult == PendingResult);
    REQUIRE(closeResult == 0);
    REQUIRE(termResult.load() == 0);
}

TEST_CASE_METHOD(TestApiContext,
                 "Sockets are created from a context, bound, unbound and closed with the C API",
                 "[ApiContext][testSocketLifecycle]")
{
    // create a reply socket in a new context
    void *context = zmq_ctx_new();
    REQUIRE_FALSE(context == nullptr);
    void *socket = zmq_socket(context, ZMQ_REP);
    REQUIRE_FALSE(socket == nullptr);
    REQUIRE(setNoLinger(socket));
    int socketType = 0;
    REQUIRE(getSocketOption(socket, ZMQ_TYPE, socketType));
    REQUIRE(socketType == ZMQ_REP);

    // an unknown socket type is refused
    REQUIRE(zmq_socket(context, UnknownOption) == nullptr);
    REQUIRE(zmq_errno() == EINVAL);

    // bind and unbind an in-process endpoint, the unbind needs the bound endpoint text
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket-lifecycle");
    REQUIRE(zmq_bind(socket, endpoint.c_str()) == 0);
    REQUIRE(zmq_unbind(socket, endpoint.c_str()) == 0);

    // close the socket and terminate the context
    REQUIRE(zmq_close(socket) == 0);
    REQUIRE(zmq_ctx_term(context) == 0);
}

TEST_CASE_METHOD(TestApiContext,
                 "Context of cppzmq has the options of its constructor and the ctxopt enumeration",
                 "[ApiContext][testContextOptions]")
{
    // the constructor with counts sets the I/O thread count and the maximum socket count
    zmq::context_t context(IoThreadCount, SocketLimit);
    REQUIRE(context.get(zmq::ctxopt::io_threads) == IoThreadCount);
    REQUIRE(context.get(zmq::ctxopt::max_sockets) == SocketLimit);

    // read the options that the enumeration names
    REQUIRE(context.get(zmq::ctxopt::blocky) == 1);
    REQUIRE(context.get(zmq::ctxopt::ipv6) == 0);
    REQUIRE(context.get(zmq::ctxopt::max_msgsz) == INT_MAX);

    // the scheduling policy is read with the C call, because cppzmq throws on its default -1
    REQUIRE(zmq_ctx_get(context.handle(), static_cast<int>(zmq::ctxopt::thread_sched_policy))
            == ZMQ_THREAD_SCHED_POLICY_DFLT);
    REQUIRE(context.get(zmq::ctxopt::socket_limit) >= SocketLimit);
    REQUIRE(context.get(zmq::ctxopt::thread_priority) == context.get(zmq::ctxopt::socket_limit));
    REQUIRE(context.get(zmq::ctxopt::msg_t_size) == static_cast<int>(sizeof(zmq_msg_t)));

    // set the options that the enumeration names
    context.set(zmq::ctxopt::ipv6, 1);
    context.set(zmq::ctxopt::blocky, 0);
    context.set(zmq::ctxopt::max_msgsz, MaximumMessage);
    context.set(zmq::ctxopt::thread_name_prefix, ThreadNamePrefix);
    context.set(zmq::ctxopt::thread_affinity_cpu_add, 0);
    context.set(zmq::ctxopt::thread_affinity_cpu_remove, 0);
    REQUIRE(context.get(zmq::ctxopt::ipv6) == 1);
    REQUIRE(context.get(zmq::ctxopt::blocky) == 0);
    REQUIRE(context.get(zmq::ctxopt::max_msgsz) == MaximumMessage);
    REQUIRE(context.get(zmq::ctxopt::thread_name_prefix) == ThreadNamePrefix);
}

TEST_CASE_METHOD(TestApiContext,
                 "Context of cppzmq owns its handle, moves it and terminates it on close",
                 "[ApiContext][testContextOwnership]")
{
    // a default context has the handle of the C API
    zmq::context_t context;
    REQUIRE_FALSE(context.handle() == nullptr);
    void *handle = context.handle();
    REQUIRE(static_cast<void *>(context) == handle);
    REQUIRE(zmq_ctx_get(handle, ZMQ_IO_THREADS) == ZMQ_IO_THREADS_DFLT);

    // swap exchanges the handles
    zmq::context_t otherContext;
    void *otherHandle = otherContext.handle();
    REQUIRE_FALSE(otherHandle == handle);
    swap(context, otherContext);
    REQUIRE(context.handle() == otherHandle);
    REQUIRE(otherContext.handle() == handle);

    // a move assignment from a new context terminates the old handle and takes the new one
    context = zmq::context_t();
    REQUIRE_FALSE(context.handle() == nullptr);

    // shutdown refuses new sockets with ETERM, close terminates and clears the handle
    otherContext.shutdown();
    REQUIRE(zmq_socket(otherContext.handle(), ZMQ_PUSH) == nullptr);
    REQUIRE(zmq_errno() == ETERM);
    otherContext.close();
    REQUIRE(otherContext.handle() == nullptr);

    // calls on a closed context do nothing
    otherContext.shutdown();
    otherContext.close();
    REQUIRE(otherContext.handle() == nullptr);
}

TEST_CASE_METHOD(
    TestApiContext,
    "Socket of cppzmq opens from a context, reports its type and closes before the context",
    "[ApiContext][testSocketOwnership]")
{
    // open a socket of the type enumeration
    zmq::context_t context;
    zmq::socket_t socket(context, zmq::socket_type::pull);
    REQUIRE_FALSE(socket.handle() == nullptr);
    socket.set(zmq::sockopt::linger, 0);
    int socketType = 0;
    REQUIRE(getSocketOption(socket.handle(), ZMQ_TYPE, socketType));
    REQUIRE(socketType == ZMQ_PULL);
    REQUIRE(static_cast<int>(zmq::socket_type::pull) == ZMQ_PULL);

    // a socket without a context has no handle
    zmq::socket_t movedSocket;
    REQUIRE(movedSocket.handle() == nullptr);

    // a swap with the empty socket gives the handle away
    void *handle = socket.handle();
    swap(movedSocket, socket);
    REQUIRE(socket.handle() == nullptr);
    REQUIRE(movedSocket.handle() == handle);

    // a move assignment from a new socket takes its handle, and the socket closes before the context
    socket = zmq::socket_t(context, zmq::socket_type::push);
    REQUIRE_FALSE(socket.handle() == nullptr);
    socket.set(zmq::sockopt::linger, 0);
    socket.close();

    // close clears the handle, a second close does nothing
    movedSocket.close();
    REQUIRE(movedSocket.handle() == nullptr);
    movedSocket.close();
    REQUIRE(movedSocket.handle() == nullptr);
}

TEST_CASE_METHOD(TestApiContext,
                 "Socket types of cppzmq have the numbers of the header",
                 "[ApiContext][testSocketTypes]")
{
    // check the numbers of the stable socket types
    REQUIRE(static_cast<int>(zmq::socket_type::pair) == ZMQ_PAIR);
    REQUIRE(static_cast<int>(zmq::socket_type::pub) == ZMQ_PUB);
    REQUIRE(static_cast<int>(zmq::socket_type::sub) == ZMQ_SUB);
    REQUIRE(static_cast<int>(zmq::socket_type::req) == ZMQ_REQ);
    REQUIRE(static_cast<int>(zmq::socket_type::rep) == ZMQ_REP);
    REQUIRE(static_cast<int>(zmq::socket_type::dealer) == ZMQ_DEALER);
    REQUIRE(static_cast<int>(zmq::socket_type::router) == ZMQ_ROUTER);
    REQUIRE(static_cast<int>(zmq::socket_type::pull) == ZMQ_PULL);
    REQUIRE(static_cast<int>(zmq::socket_type::push) == ZMQ_PUSH);
    REQUIRE(static_cast<int>(zmq::socket_type::xpub) == ZMQ_XPUB);
    REQUIRE(static_cast<int>(zmq::socket_type::xsub) == ZMQ_XSUB);
    REQUIRE(static_cast<int>(zmq::socket_type::stream) == ZMQ_STREAM);
}
