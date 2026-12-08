#include <algorithm>
#include <cerrno>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Poller.h"
#include "../transport/include/Socket.h"

using namespace std::chrono_literals;
using namespace netcom;

class TestPoller
{
public:
    /*
     * Poller test fixture.
     */
    TestPoller()
        : context(nullptr)
        , serverSocket(nullptr)
        , clientSocket(nullptr)
        , poller(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize server socket
        this->serverSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PAIR, "server"));

        // initialize client socket
        this->clientSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PAIR, "client"));

        // initialize poller
        this->poller.reset(new Poller::Poller());
    }
    ~TestPoller()
    {
        // close poller
        this->poller.reset(nullptr);

        // close client socket
        this->clientSocket.reset(nullptr);

        // close server socket
        this->serverSocket.reset(nullptr);

        // close context
        this->context.reset(nullptr);
    }

    /*
     * Open the two sockets of the fixture and join them over an in-process endpoint.
     */
    void joinPair()
    {
        // open the sockets
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("poller");
        REQUIRE(this->serverSocket->open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->clientSocket->open() == Definitions::SocketStatusType::OPENED);

        // join the sockets
        REQUIRE(this->serverSocket->bind(endpoint) == Definitions::SocketStatusType::BOUND);
        REQUIRE(this->clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    }

    /*
     * Send a message of one frame without waiting.
     */
    static void sendText(Socket::Socket &socket, const std::string &text)
    {
        // wait until the socket takes the message
        std::vector<zmq::message_t> frames;
        frames.emplace_back(text.data(), text.size());
        REQUIRE(TestSupport::waitFor([&socket, &frames]() {
            return socket.send(frames, true) == Definitions::SocketStatusType::SENT;
        }));
    }

    // delete copy and move operators
    TestPoller(const TestPoller &other) = delete;
    TestPoller &operator=(const TestPoller &other) = delete;
    TestPoller(TestPoller &&other) noexcept = delete;
    TestPoller &operator=(TestPoller &&other) noexcept = delete;

protected:
    std::unique_ptr<Context::Context> context;    // context of the sockets
    std::unique_ptr<Socket::Socket> serverSocket; // PAIR socket that binds
    std::unique_ptr<Socket::Socket> clientSocket; // PAIR socket that connects
    std::unique_ptr<Poller::Poller> poller;       // poller under test
};

TEST_CASE_METHOD(TestPoller,
                 "Poll event type converts to its text and back",
                 "[Poller][testPollEventType]")
{
    // check every poll event type
    REQUIRE(Poller::fromPollEventType(Poller::PollEventType::READABLE) == "READABLE");
    REQUIRE(Poller::fromPollEventType(Poller::PollEventType::WRITABLE) == "WRITABLE");
    REQUIRE(Poller::fromPollEventType(Poller::PollEventType::READABLE_AND_WRITABLE)
            == "READABLE_AND_WRITABLE");
    REQUIRE(Poller::fromPollEventType(Poller::PollEventType::UNKNOWN) == "UNKNOWN");
    REQUIRE(Poller::toPollEventType("READABLE") == Poller::PollEventType::READABLE);
    REQUIRE(Poller::toPollEventType("WRITABLE") == Poller::PollEventType::WRITABLE);
    REQUIRE(Poller::toPollEventType("READABLE_AND_WRITABLE")
            == Poller::PollEventType::READABLE_AND_WRITABLE);
    REQUIRE(Poller::toPollEventType("UNKNOWN") == Poller::PollEventType::UNKNOWN);
    REQUIRE(Poller::toPollEventType("readable") == Poller::PollEventType::UNKNOWN);
    REQUIRE(Poller::toPollEventType("") == Poller::PollEventType::UNKNOWN);
    REQUIRE(Poller::fromPollEventType(static_cast<Poller::PollEventType>(99)) == "UNKNOWN");
}

TEST_CASE_METHOD(TestPoller,
                 "Poll status type converts to its text and back",
                 "[Poller][testPollStatusType]")
{
    // check every poll status type
    REQUIRE(Poller::fromPollStatusType(Poller::PollStatusType::READY) == "READY");
    REQUIRE(Poller::fromPollStatusType(Poller::PollStatusType::TIMED_OUT) == "TIMED_OUT");
    REQUIRE(Poller::fromPollStatusType(Poller::PollStatusType::INTERRUPTED) == "INTERRUPTED");
    REQUIRE(Poller::fromPollStatusType(Poller::PollStatusType::TERMINATED) == "TERMINATED");
    REQUIRE(Poller::fromPollStatusType(Poller::PollStatusType::FAILED) == "FAILED");
    REQUIRE(Poller::fromPollStatusType(Poller::PollStatusType::UNKNOWN) == "UNKNOWN");
    REQUIRE(Poller::toPollStatusType("READY") == Poller::PollStatusType::READY);
    REQUIRE(Poller::toPollStatusType("TIMED_OUT") == Poller::PollStatusType::TIMED_OUT);
    REQUIRE(Poller::toPollStatusType("INTERRUPTED") == Poller::PollStatusType::INTERRUPTED);
    REQUIRE(Poller::toPollStatusType("TERMINATED") == Poller::PollStatusType::TERMINATED);
    REQUIRE(Poller::toPollStatusType("FAILED") == Poller::PollStatusType::FAILED);
    REQUIRE(Poller::toPollStatusType("UNKNOWN") == Poller::PollStatusType::UNKNOWN);
    REQUIRE(Poller::toPollStatusType("ready") == Poller::PollStatusType::UNKNOWN);
    REQUIRE(Poller::toPollStatusType("") == Poller::PollStatusType::UNKNOWN);
    REQUIRE(Poller::fromPollStatusType(static_cast<Poller::PollStatusType>(99)) == "UNKNOWN");
}

TEST_CASE_METHOD(TestPoller,
                 "Error numbers of zmq_poll map to poll statuses without a signal",
                 "[Poller][testGetPollStatusType]")
{
    // check the error numbers that the loop must tell apart
    REQUIRE(Poller::getPollStatusType(EINTR) == Poller::PollStatusType::INTERRUPTED);
    REQUIRE(Poller::getPollStatusType(ETERM) == Poller::PollStatusType::TERMINATED);

    // check the error numbers that count as a failure
    REQUIRE(Poller::getPollStatusType(EFAULT) == Poller::PollStatusType::FAILED);
    REQUIRE(Poller::getPollStatusType(ENOTSOCK) == Poller::PollStatusType::FAILED);
    REQUIRE(Poller::getPollStatusType(EINVAL) == Poller::PollStatusType::FAILED);
    REQUIRE(Poller::getPollStatusType(EAGAIN) == Poller::PollStatusType::FAILED);
    REQUIRE(Poller::getPollStatusType(0) == Poller::PollStatusType::FAILED);
    REQUIRE(Poller::getPollStatusType(-1) == Poller::PollStatusType::FAILED);
}

TEST_CASE_METHOD(TestPoller, "Poller without sockets times out", "[Poller][testEmpty]")
{
    // poll nothing
    REQUIRE(poller->getSocketCount() == static_cast<size_t>(0));
    REQUIRE(poller->poll(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE_FALSE(poller->getReadable(0));
    REQUIRE_FALSE(poller->getWritable(0));
}

TEST_CASE_METHOD(TestPoller, "Added sockets get consecutive indexes", "[Poller][testAdd]")
{
    // add three sockets
    Socket::Socket thirdSocket(*context, Definitions::SocketType::PULL, "third");
    REQUIRE(poller->add(*serverSocket, Poller::PollEventType::READABLE) == static_cast<size_t>(0));
    REQUIRE(poller->add(*clientSocket, Poller::PollEventType::WRITABLE) == static_cast<size_t>(1));
    REQUIRE(poller->add(thirdSocket, Poller::PollEventType::READABLE_AND_WRITABLE)
            == static_cast<size_t>(2));
    REQUIRE(poller->getSocketCount() == static_cast<size_t>(3));

    // clear them
    poller->clear();
    REQUIRE(poller->getSocketCount() == static_cast<size_t>(0));
    REQUIRE_FALSE(poller->getReadable(0));
    REQUIRE(poller->add(*clientSocket, Poller::PollEventType::READABLE) == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestPoller,
                 "Socket is readable when a message waits and not before",
                 "[Poller][testReadable]")
{
    // watch the server socket
    joinPair();
    const size_t serverIndex = poller->add(*serverSocket, Poller::PollEventType::READABLE);
    REQUIRE(poller->poll(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE_FALSE(poller->getReadable(serverIndex));
    REQUIRE_FALSE(poller->getWritable(serverIndex));

    // send a message from the client, the poll reports it as soon as it arrived
    sendText(*clientSocket, "data");
    REQUIRE(TestSupport::waitFor([this, serverIndex]() {
        return poller->poll(0ms) == Poller::PollStatusType::READY
               && poller->getReadable(serverIndex);
    }));
    REQUIRE_FALSE(poller->getWritable(serverIndex));

    // receive the message, the socket is quiet again
    std::vector<zmq::message_t> frames;
    REQUIRE(serverSocket->receive(frames, true) == Definitions::SocketStatusType::RECEIVED);
    REQUIRE(poller->poll(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE_FALSE(poller->getReadable(serverIndex));
}

TEST_CASE_METHOD(TestPoller, "Socket is writable when it takes a message", "[Poller][testWritable]")
{
    // watch both ends of a joined pair and an unconnected push socket for writing
    joinPair();
    Socket::Socket pushSocket(*context, Definitions::SocketType::PUSH, "pusher");
    REQUIRE(pushSocket.open() == Definitions::SocketStatusType::OPENED);
    const size_t serverIndex = poller->add(*serverSocket, Poller::PollEventType::WRITABLE);
    const size_t pushIndex = poller->add(pushSocket, Poller::PollEventType::WRITABLE);

    // the pair takes messages, the push socket that neither binds nor connects does not
    REQUIRE(TestSupport::waitFor([this, serverIndex]() {
        return poller->poll(0ms) == Poller::PollStatusType::READY
               && poller->getWritable(serverIndex);
    }));
    REQUIRE_FALSE(poller->getWritable(pushIndex));
    REQUIRE_FALSE(poller->getReadable(serverIndex));
    pushSocket.close();
}

TEST_CASE_METHOD(TestPoller,
                 "Socket watched for both events reports each of them",
                 "[Poller][testReadableAndWritable]")
{
    // watch the server socket for both events
    joinPair();
    const size_t serverIndex = poller->add(*serverSocket,
                                           Poller::PollEventType::READABLE_AND_WRITABLE);
    REQUIRE(TestSupport::waitFor([this, serverIndex]() {
        return poller->poll(0ms) == Poller::PollStatusType::READY
               && poller->getWritable(serverIndex);
    }));
    REQUIRE_FALSE(poller->getReadable(serverIndex));

    // a message makes it readable too
    sendText(*clientSocket, "data");
    REQUIRE(TestSupport::waitFor([this, serverIndex]() {
        return poller->poll(0ms) == Poller::PollStatusType::READY
               && poller->getReadable(serverIndex);
    }));
    REQUIRE(poller->getWritable(serverIndex));
}

TEST_CASE_METHOD(TestPoller,
                 "Poller tells which of several sockets has the event",
                 "[Poller][testSeveralSockets]")
{
    // watch the server socket and a second pair for reading
    joinPair();
    Socket::Socket otherServerSocket(*context, Definitions::SocketType::PAIR, "other server");
    Socket::Socket otherClientSocket(*context, Definitions::SocketType::PAIR, "other client");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("poller");
    REQUIRE(otherServerSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(otherClientSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(otherServerSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(otherClientSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    const size_t firstIndex = poller->add(*serverSocket, Poller::PollEventType::READABLE);
    const size_t secondIndex = poller->add(otherServerSocket, Poller::PollEventType::READABLE);

    // a message for the second socket only
    sendText(otherClientSocket, "second");
    REQUIRE(TestSupport::waitFor([this, secondIndex]() {
        return poller->poll(0ms) == Poller::PollStatusType::READY
               && poller->getReadable(secondIndex);
    }));
    REQUIRE_FALSE(poller->getReadable(firstIndex));

    // a message for the first socket too
    sendText(*clientSocket, "first");
    REQUIRE(TestSupport::waitFor([this, firstIndex]() {
        return poller->poll(0ms) == Poller::PollStatusType::READY
               && poller->getReadable(firstIndex);
    }));
    REQUIRE(poller->getReadable(secondIndex));
    otherClientSocket.close();
    otherServerSocket.close();
}

TEST_CASE_METHOD(TestPoller,
                 "Socket that is not open is left out of the poll",
                 "[Poller][testUnopenedSocket]")
{
    // watch a socket that was never opened and one that works
    joinPair();
    Socket::Socket unopenedSocket(*context, Definitions::SocketType::PAIR, "unopened");
    const size_t unopenedIndex = poller->add(unopenedSocket, Poller::PollEventType::READABLE);
    const size_t serverIndex = poller->add(*serverSocket, Poller::PollEventType::READABLE);
    REQUIRE(poller->poll(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE_FALSE(poller->getReadable(unopenedIndex));

    // the open socket still reports its message at its own index
    sendText(*clientSocket, "data");
    REQUIRE(TestSupport::waitFor([this, serverIndex]() {
        return poller->poll(0ms) == Poller::PollStatusType::READY
               && poller->getReadable(serverIndex);
    }));
    REQUIRE_FALSE(poller->getReadable(unopenedIndex));
}

TEST_CASE_METHOD(TestPoller,
                 "Poller with only closed sockets times out like an empty one",
                 "[Poller][testOnlyClosedSockets]")
{
    // watch a socket that is closed again
    joinPair();
    const size_t serverIndex = poller->add(*serverSocket, Poller::PollEventType::READABLE);
    serverSocket->close();
    REQUIRE(poller->poll(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE_FALSE(poller->getReadable(serverIndex));
}

TEST_CASE_METHOD(TestPoller,
                 "Poller reads the handle again after its socket was reopened",
                 "[Poller][testReopenedSocket]")
{
    // watch the server socket and close it
    joinPair();
    const size_t serverIndex = poller->add(*serverSocket, Poller::PollEventType::READABLE);
    serverSocket->close();
    REQUIRE(poller->poll(0ms) == Poller::PollStatusType::TIMED_OUT);

    // reopen both ends over a new endpoint
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("poller");
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(clientSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // the poll sees the message of the new socket
    sendText(*clientSocket, "again");
    REQUIRE(TestSupport::waitFor([this, serverIndex]() {
        return poller->poll(0ms) == Poller::PollStatusType::READY
               && poller->getReadable(serverIndex);
    }));
}

TEST_CASE_METHOD(TestPoller,
                 "Socket of another thread is left out of the poll",
                 "[Poller][testSocketOfOtherThread]")
{
    // watch a socket that this thread owns
    joinPair();
    const size_t serverIndex = poller->add(*serverSocket, Poller::PollEventType::READABLE);
    sendText(*clientSocket, "data");

    // poll from another thread, the socket must not be touched there
    Poller::PollStatusType pollStatusType = Poller::PollStatusType::UNKNOWN;
    bool readable = true;
    std::thread pollThread([this, serverIndex, &pollStatusType, &readable]() {
        pollStatusType = poller->poll(0ms);
        readable = poller->getReadable(serverIndex);
    });
    pollThread.join();
    REQUIRE(pollStatusType == Poller::PollStatusType::TIMED_OUT);
    REQUIRE_FALSE(readable);

    // this thread still sees the message
    REQUIRE(TestSupport::waitFor([this, serverIndex]() {
        return poller->poll(0ms) == Poller::PollStatusType::READY
               && poller->getReadable(serverIndex);
    }));
}

TEST_CASE_METHOD(TestPoller, "Poll of a shut down context is TERMINATED", "[Poller][testTerminated]")
{
    // watch an open socket and shut the context down
    joinPair();
    REQUIRE(poller->add(*serverSocket, Poller::PollEventType::READABLE) == static_cast<size_t>(0));
    context->shutdown();

    // check that the poll reports the end of the context
    REQUIRE(poller->poll(0ms) == Poller::PollStatusType::TERMINATED);
    REQUIRE(poller->poll(10ms) == Poller::PollStatusType::TERMINATED);
    REQUIRE_FALSE(poller->getReadable(0));
}

TEST_CASE_METHOD(TestPoller, "Negative timeout never waits forever", "[Poller][testNegativeTimeout]")
{
    // poll with a negative timeout, which would block for ever as a libzmq timeout
    joinPair();
    REQUIRE(poller->add(*serverSocket, Poller::PollEventType::READABLE) == static_cast<size_t>(0));
    REQUIRE(poller->poll(-5ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE(poller->poll(std::chrono::milliseconds::min()) == Poller::PollStatusType::TIMED_OUT);
}

TEST_CASE_METHOD(TestPoller,
                 "Poll with a long timeout returns at once when a message waits",
                 "[Poller][testReturnsBeforeTimeout]")
{
    // let a message arrive before the poll
    joinPair();
    const size_t serverIndex = poller->add(*serverSocket, Poller::PollEventType::READABLE);
    sendText(*clientSocket, "wake");
    REQUIRE(TestSupport::waitFor([this, serverIndex]() {
        return poller->poll(0ms) == Poller::PollStatusType::READY
               && poller->getReadable(serverIndex);
    }));

    // poll with the longest wait of the tests, which returns at once
    const std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
    REQUIRE(poller->poll(Settings::TEST_WAIT_TIMEOUT_MSEC) == Poller::PollStatusType::READY);
    REQUIRE(poller->getReadable(serverIndex));
    REQUIRE(std::chrono::steady_clock::now() - startTime < Settings::TEST_WAIT_TIMEOUT_MSEC);
}
