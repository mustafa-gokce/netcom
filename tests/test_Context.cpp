#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>

#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace netcom;

class TestContext
{
public:
    /*
     * Context test fixture.
     */
    TestContext()
        : context(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());
    }
    ~TestContext()
    {
        // close context
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestContext(const TestContext &other) = delete;
    TestContext &operator=(const TestContext &other) = delete;
    TestContext(TestContext &&other) noexcept = delete;
    TestContext &operator=(TestContext &&other) noexcept = delete;

protected:
    std::unique_ptr<Context::Context> context; // context under test
};

TEST_CASE_METHOD(TestContext,
                 "Default context takes the counts of Settings",
                 "[Context][testDefaults]")
{
    // check the values of the context
    REQUIRE(context->getConfigured());
    REQUIRE_FALSE(context->getShutDown());
    REQUIRE(context->getIoThreadCount() == Settings::IO_THREAD_COUNT);
    REQUIRE(context->getMaximumSocketCount() == Settings::MAXIMUM_SOCKET_COUNT);

    // check that libzmq holds the same values
    REQUIRE(context->getContext().get(zmq::ctxopt::io_threads) == Settings::IO_THREAD_COUNT);
    REQUIRE(context->getContext().get(zmq::ctxopt::max_sockets) == Settings::MAXIMUM_SOCKET_COUNT);
}

TEST_CASE_METHOD(TestContext,
                 "Context applies the counts of its arguments",
                 "[Context][testArguments]")
{
    // create a context with its own counts
    static constexpr int ioThreadCount = 3;
    static constexpr int maximumSocketCount = 77;
    context.reset(new Context::Context(ioThreadCount, maximumSocketCount));

    // check the values of the context and of libzmq
    REQUIRE(context->getConfigured());
    REQUIRE(context->getIoThreadCount() == ioThreadCount);
    REQUIRE(context->getMaximumSocketCount() == maximumSocketCount);
    REQUIRE(context->getContext().get(zmq::ctxopt::io_threads) == ioThreadCount);
    REQUIRE(context->getContext().get(zmq::ctxopt::max_sockets) == maximumSocketCount);
}

TEST_CASE_METHOD(TestContext,
                 "Context takes zero I/O threads for in-process sockets only",
                 "[Context][testZeroIoThreads]")
{
    // create a context without I/O threads
    context.reset(new Context::Context(0, Settings::MAXIMUM_SOCKET_COUNT));
    REQUIRE(context->getConfigured());
    REQUIRE(context->getContext().get(zmq::ctxopt::io_threads) == 0);

    // in-process sockets still work
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("context");
    Socket::Socket serverSocket(*context, Definitions::SocketType::PAIR, "server");
    Socket::Socket clientSocket(*context, Definitions::SocketType::PAIR, "client");
    REQUIRE(serverSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(clientSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(clientSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // close the sockets before the context goes
    clientSocket.close();
    serverSocket.close();
}

TEST_CASE_METHOD(TestContext,
                 "Context with a negative I/O thread count is not configured but usable",
                 "[Context][testNegativeIoThreads]")
{
    // create a context whose I/O thread count libzmq refuses
    static constexpr int maximumSocketCount = 77;
    context.reset(new Context::Context(-1, maximumSocketCount));

    // check that the context reports the failure and keeps the default of libzmq
    REQUIRE_FALSE(context->getConfigured());
    REQUIRE(context->getIoThreadCount() == -1);
    REQUIRE(context->getContext().get(zmq::ctxopt::io_threads) == ZMQ_IO_THREADS_DFLT);

    // check that the other count was applied all the same
    REQUIRE(context->getContext().get(zmq::ctxopt::max_sockets) == maximumSocketCount);

    // check that the context still opens sockets
    Socket::Socket socket(*context, Definitions::SocketType::PAIR, "socket");
    REQUIRE(socket.open() == Definitions::SocketStatusType::OPENED);
    socket.close();
}

TEST_CASE_METHOD(TestContext,
                 "Context with a negative maximum socket count is not configured",
                 "[Context][testNegativeMaximumSockets]")
{
    // create a context whose maximum socket count libzmq refuses
    static constexpr int ioThreadCount = 2;
    context.reset(new Context::Context(ioThreadCount, -1));

    // check that the context reports the failure and keeps the default of libzmq
    REQUIRE_FALSE(context->getConfigured());
    REQUIRE(context->getMaximumSocketCount() == -1);
    REQUIRE(context->getContext().get(zmq::ctxopt::max_sockets) == ZMQ_MAX_SOCKETS_DFLT);

    // check that the other count was applied all the same
    REQUIRE(context->getIoThreadCount() == ioThreadCount);
    REQUIRE(context->getContext().get(zmq::ctxopt::io_threads) == ioThreadCount);
}

TEST_CASE_METHOD(TestContext,
                 "Context refuses a socket above its maximum socket count",
                 "[Context][testMaximumSockets]")
{
    // create a context for two sockets
    static constexpr int maximumSocketCount = 2;
    context.reset(new Context::Context(Settings::IO_THREAD_COUNT, maximumSocketCount));
    Socket::Socket firstSocket(*context, Definitions::SocketType::PAIR, "first");
    Socket::Socket secondSocket(*context, Definitions::SocketType::PAIR, "second");
    Socket::Socket thirdSocket(*context, Definitions::SocketType::PAIR, "third");

    // open the sockets, the third one does not fit
    REQUIRE(firstSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(secondSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(thirdSocket.open() == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(thirdSocket.getOpened());

    // a closed socket gives its place back as soon as libzmq reaped it
    secondSocket.close();
    REQUIRE(TestSupport::waitFor(
        [&thirdSocket]() { return thirdSocket.open() == Definitions::SocketStatusType::OPENED; }));
    thirdSocket.close();
    firstSocket.close();
}

TEST_CASE_METHOD(TestContext,
                 "Shutdown marks the context and twice without harm",
                 "[Context][testShutdown]")
{
    // shut the context down twice
    REQUIRE_FALSE(context->getShutDown());
    context->shutdown();
    REQUIRE(context->getShutDown());
    context->shutdown();
    REQUIRE(context->getShutDown());
}

TEST_CASE_METHOD(TestContext,
                 "Sockets of a shut down context report TERMINATED",
                 "[Context][testShutdownTerminates]")
{
    // open a socket that listens
    Socket::Socket socket(*context, Definitions::SocketType::PULL, "socket");
    REQUIRE(socket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(socket.bind(TestSupport::getUniqueInprocEndpoint("context"))
            == Definitions::SocketStatusType::BOUND);

    // shut the context down
    context->shutdown();

    // check the calls that touch the context
    std::vector<zmq::message_t> frames;
    REQUIRE(socket.receive(frames, true) == Definitions::SocketStatusType::TERMINATED);
    REQUIRE(socket.receive(frames, false) == Definitions::SocketStatusType::TERMINATED);
    REQUIRE(socket.bind(TestSupport::getUniqueInprocEndpoint("context"))
            == Definitions::SocketStatusType::TERMINATED);

    // a new socket can not be created
    Socket::Socket anotherSocket(*context, Definitions::SocketType::PULL, "another");
    REQUIRE(anotherSocket.open() == Definitions::SocketStatusType::TERMINATED);
    REQUIRE_FALSE(anotherSocket.getOpened());

    // the socket is closed so that the context can end
    socket.close();
    REQUIRE_FALSE(socket.getOpened());
}

TEST_CASE_METHOD(TestContext,
                 "Shutdown unblocks a receive that waits in another thread",
                 "[Context][testShutdownUnblocks]")
{
    // wait for a message that never comes in a thread that owns the socket
    Socket::Socket socket(*context, Definitions::SocketType::PULL, "receiver");
    std::atomic<bool> waiting(false);
    std::atomic<bool> finished(false);
    std::atomic<Definitions::SocketStatusType> receiveStatus(Definitions::SocketStatusType::UNKNOWN);
    std::thread receiverThread([&socket, &waiting, &finished, &receiveStatus]() {
        // open the socket in this thread and wait for a message
        std::vector<zmq::message_t> frames;
        if (socket.open() == Definitions::SocketStatusType::OPENED) {
            waiting = true;
            receiveStatus = socket.receive(frames, false);
        }

        // close the socket in the thread that opened it
        socket.close();
        finished = true;
    });

    // shut the context down while the thread waits or is about to wait
    REQUIRE(TestSupport::waitFor([&waiting]() noexcept { return waiting.load(); }));
    context->shutdown();
    REQUIRE(TestSupport::waitFor([&finished]() noexcept { return finished.load(); }));
    receiverThread.join();

    // check what the thread got
    REQUIRE(receiveStatus.load() == Definitions::SocketStatusType::TERMINATED);
}

TEST_CASE_METHOD(TestContext,
                 "Context ends in time when its sockets are closed with a finite linger",
                 "[Context][testDestructionWithLinger]")
{
    // queue a message that nobody takes, because nothing listens on the port
    static constexpr std::chrono::milliseconds lingerTimeout = std::chrono::milliseconds(50);
    static constexpr uint16_t unusedPort = 1;
    const std::string text = "unsent";
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = lingerTimeout;
    Socket::Socket socket(*context, Definitions::SocketType::PUSH, "pusher");
    REQUIRE(socket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(socket.connect(Endpoint::getTcpEndpoint(Settings::LOOPBACK_ADDRESS, unusedPort))
            == Definitions::SocketStatusType::CONNECTED);
    std::vector<zmq::message_t> frames;
    frames.emplace_back(text.data(), text.size());
    REQUIRE(socket.send(frames, true) == Definitions::SocketStatusType::SENT);

    // close the socket and end the context, which waits for the linger timeout at most
    const std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
    socket.close();
    context.reset(nullptr);
    const std::chrono::milliseconds elapsedTime
        = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()
                                                                - startTime);

    // check that the end did not hang
    REQUIRE(elapsedTime < Settings::TEST_WAIT_TIMEOUT_MSEC);
}
