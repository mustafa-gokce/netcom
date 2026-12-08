#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/ThreadPipe.h"

using namespace netcom;

class TestThreadPipe
{
public:
    /*
     * Thread pipe test fixture.
     */
    TestThreadPipe()
        : endpoint(TestSupport::getUniqueInprocEndpoint("pipe"))
        , context(nullptr)
        , ownerPipe(nullptr)
        , workerPipe(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize owner pipe, the end that binds
        this->ownerPipe.reset(new ThreadPipe::ThreadPipe(*this->context, this->endpoint, true));

        // initialize worker pipe, the end that connects
        this->workerPipe.reset(new ThreadPipe::ThreadPipe(*this->context, this->endpoint, false));
    }
    ~TestThreadPipe()
    {
        // close worker pipe
        this->workerPipe.reset(nullptr);

        // close owner pipe
        this->ownerPipe.reset(nullptr);

        // close context
        this->context.reset(nullptr);
    }

    /*
     * Open both ends of the pipe in this thread.
     */
    void openBothEnds()
    {
        // open the ends
        REQUIRE(this->ownerPipe->open() == Definitions::SocketStatusType::BOUND);
        REQUIRE(this->workerPipe->open() == Definitions::SocketStatusType::CONNECTED);
    }

    /*
     * Wait until the end receives a command.
     */
    [[nodiscard]] static bool receiveCommand(ThreadPipe::ThreadPipe &threadPipe,
                                             Definitions::ThreadCommandType &threadCommandType)
    {
        // poll the pipe without blocking until a command arrives
        return TestSupport::waitFor([&threadPipe, &threadCommandType]() {
            return threadPipe.receiveCommand(threadCommandType, true)
                   == Definitions::SocketStatusType::RECEIVED;
        });
    }

    /*
     * Wait until the end takes a command to send.
     */
    [[nodiscard]] static bool sendCommand(ThreadPipe::ThreadPipe &threadPipe,
                                          const Definitions::ThreadCommandType threadCommandType)
    {
        // send without blocking until the pipe has a peer
        return TestSupport::waitFor([&threadPipe, threadCommandType]() {
            return threadPipe.sendCommand(threadCommandType) == Definitions::SocketStatusType::SENT;
        });
    }

    /*
     * Send a message of the frames through the socket of an end, whatever it holds.
     */
    static void sendFrames(ThreadPipe::ThreadPipe &threadPipe, std::vector<zmq::message_t> &frames)
    {
        // send without blocking until the pipe has a peer
        REQUIRE(TestSupport::waitFor([&threadPipe, &frames]() {
            return threadPipe.getSocket().send(frames, true) == Definitions::SocketStatusType::SENT;
        }));
    }

    // delete copy and move operators
    TestThreadPipe(const TestThreadPipe &other) = delete;
    TestThreadPipe &operator=(const TestThreadPipe &other) = delete;
    TestThreadPipe(TestThreadPipe &&other) noexcept = delete;
    TestThreadPipe &operator=(TestThreadPipe &&other) noexcept = delete;

protected:
    const std::string endpoint;                         // in-process endpoint of the pipe
    std::unique_ptr<Context::Context> context;          // context of the pipe
    std::unique_ptr<ThreadPipe::ThreadPipe> ownerPipe;  // end that binds
    std::unique_ptr<ThreadPipe::ThreadPipe> workerPipe; // end that connects
};

TEST_CASE_METHOD(TestThreadPipe,
                 "Ends of the pipe tell their endpoint and side",
                 "[ThreadPipe][testGetters]")
{
    // check the values of both ends
    REQUIRE(ownerPipe->getEndpoint() == endpoint);
    REQUIRE(workerPipe->getEndpoint() == endpoint);
    REQUIRE(ownerPipe->getBound());
    REQUIRE_FALSE(workerPipe->getBound());
    REQUIRE(ownerPipe->getSocket().getSocketType() == Definitions::SocketType::PAIR);
    REQUIRE(ownerPipe->getSocket().getName() == "bound pipe");
    REQUIRE(workerPipe->getSocket().getName() == "connected pipe");
    REQUIRE_FALSE(ownerPipe->getSocket().getOpened());
}

TEST_CASE_METHOD(TestThreadPipe,
                 "Open binds one end and connects the other",
                 "[ThreadPipe][testOpen]")
{
    // open the ends
    openBothEnds();

    // check the sockets
    REQUIRE(ownerPipe->getSocket().getOpened());
    REQUIRE(workerPipe->getSocket().getOpened());
    REQUIRE(ownerPipe->getSocket().getLastEndpoint() == endpoint);
    REQUIRE(workerPipe->getSocket().getLastEndpoint() == endpoint);
}

TEST_CASE_METHOD(TestThreadPipe,
                 "Connecting end may open before the binding end",
                 "[ThreadPipe][testConnectBeforeBind]")
{
    // connect first, then bind
    REQUIRE(workerPipe->open() == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(ownerPipe->open() == Definitions::SocketStatusType::BOUND);

    // the commands go through all the same
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
    REQUIRE(sendCommand(*ownerPipe, Definitions::ThreadCommandType::STOP));
    REQUIRE(receiveCommand(*workerPipe, threadCommandType));
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::STOP);
}

TEST_CASE_METHOD(TestThreadPipe, "Commands travel in both directions", "[ThreadPipe][testExchange]")
{
    // send a command from the owner to the worker
    openBothEnds();
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
    REQUIRE(sendCommand(*ownerPipe, Definitions::ThreadCommandType::STATUS));
    REQUIRE(receiveCommand(*workerPipe, threadCommandType));
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::STATUS);

    // answer from the worker to the owner
    REQUIRE(sendCommand(*workerPipe, Definitions::ThreadCommandType::STOP));
    REQUIRE(receiveCommand(*ownerPipe, threadCommandType));
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::STOP);

    // check the counters of the sockets
    REQUIRE(ownerPipe->getSocket().getOutgoingMessageCounter() == static_cast<uint64_t>(1));
    REQUIRE(ownerPipe->getSocket().getIncomingMessageCounter() == static_cast<uint64_t>(1));
    REQUIRE(workerPipe->getSocket().getOutgoingMessageCounter() == static_cast<uint64_t>(1));
    REQUIRE(workerPipe->getSocket().getIncomingMessageCounter() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestThreadPipe,
                 "Commands arrive in the order they were sent",
                 "[ThreadPipe][testOrder]")
{
    // send three commands
    openBothEnds();
    REQUIRE(sendCommand(*ownerPipe, Definitions::ThreadCommandType::STATUS));
    REQUIRE(sendCommand(*ownerPipe, Definitions::ThreadCommandType::STOP));
    REQUIRE(sendCommand(*ownerPipe, Definitions::ThreadCommandType::STATUS));

    // receive them in order
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
    REQUIRE(receiveCommand(*workerPipe, threadCommandType));
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::STATUS);
    REQUIRE(receiveCommand(*workerPipe, threadCommandType));
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::STOP);
    REQUIRE(receiveCommand(*workerPipe, threadCommandType));
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::STATUS);
}

TEST_CASE_METHOD(TestThreadPipe,
                 "Command is one frame of one byte that holds its number",
                 "[ThreadPipe][testWireFormat]")
{
    // send a command and read the bare frame at the other end
    openBothEnds();
    REQUIRE(sendCommand(*ownerPipe, Definitions::ThreadCommandType::STOP));
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([this, &frames]() {
        return workerPipe->getSocket().receive(frames, true)
               == Definitions::SocketStatusType::RECEIVED;
    }));

    // check the frame
    REQUIRE(frames.size() == static_cast<size_t>(1));
    REQUIRE(frames.at(0).size() == static_cast<size_t>(1));
    REQUIRE(*frames.at(0).data<uint8_t>()
            == Definitions::fromThreadCommandType(Definitions::ThreadCommandType::STOP));
}

TEST_CASE_METHOD(TestThreadPipe,
                 "Receive without a command is WOULD_BLOCK and leaves UNKNOWN",
                 "[ThreadPipe][testReceiveWouldBlock]")
{
    // receive on a pipe that is quiet
    openBothEnds();
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::STOP;
    REQUIRE(workerPipe->receiveCommand(threadCommandType, true)
            == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::UNKNOWN);
}

TEST_CASE_METHOD(TestThreadPipe, "Command UNKNOWN is never sent", "[ThreadPipe][testSendUnknown]")
{
    // send the unknown command
    openBothEnds();
    REQUIRE(ownerPipe->sendCommand(Definitions::ThreadCommandType::UNKNOWN)
            == Definitions::SocketStatusType::SEND_FAILED);

    // nothing arrived
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::STOP;
    REQUIRE(workerPipe->receiveCommand(threadCommandType, true)
            == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(ownerPipe->getSocket().getOutgoingMessageCounter() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestThreadPipe,
                 "Frames that hold no known command arrive as UNKNOWN",
                 "[ThreadPipe][testMalformedCommands]")
{
    // send frames that no sender of netcom produces
    openBothEnds();
    static constexpr uint8_t undefinedCommandByte = 0x7F;
    static constexpr size_t malformedMessageCount = 5;
    const uint8_t stopCommandByte = Definitions::fromThreadCommandType(
        Definitions::ThreadCommandType::STOP);
    const uint8_t unknownCommandByte = Definitions::fromThreadCommandType(
        Definitions::ThreadCommandType::UNKNOWN);
    const std::vector<uint8_t> twoCommandBytes = {stopCommandByte, stopCommandByte};
    std::vector<zmq::message_t> frames;

    // a byte that is no command
    frames.emplace_back(&undefinedCommandByte, sizeof(undefinedCommandByte));
    sendFrames(*ownerPipe, frames);

    // two command bytes in one frame
    frames.clear();
    frames.emplace_back(twoCommandBytes.data(), twoCommandBytes.size());
    sendFrames(*ownerPipe, frames);

    // an empty frame
    frames.clear();
    frames.emplace_back();
    sendFrames(*ownerPipe, frames);

    // two frames of one command byte each
    frames.clear();
    frames.emplace_back(&stopCommandByte, sizeof(stopCommandByte));
    frames.emplace_back(&stopCommandByte, sizeof(stopCommandByte));
    sendFrames(*ownerPipe, frames);

    // the byte of the command UNKNOWN
    frames.clear();
    frames.emplace_back(&unknownCommandByte, sizeof(unknownCommandByte));
    sendFrames(*ownerPipe, frames);

    // each one is a received message with the command UNKNOWN
    size_t messageIndex = 0;
    while (messageIndex < malformedMessageCount) {
        // receive the next message
        Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::STOP;
        REQUIRE(TestSupport::waitFor([this, &threadCommandType]() {
            return workerPipe->receiveCommand(threadCommandType, true)
                   == Definitions::SocketStatusType::RECEIVED;
        }));
        REQUIRE(threadCommandType == Definitions::ThreadCommandType::UNKNOWN);
        ++messageIndex;
    }

    // a good command still works afterwards
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
    REQUIRE(sendCommand(*ownerPipe, Definitions::ThreadCommandType::STOP));
    REQUIRE(receiveCommand(*workerPipe, threadCommandType));
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::STOP);
}

TEST_CASE_METHOD(TestThreadPipe,
                 "Send without a peer is WOULD_BLOCK instead of a hang",
                 "[ThreadPipe][testSendWithoutPeer]")
{
    // open only the binding end
    REQUIRE(ownerPipe->open() == Definitions::SocketStatusType::BOUND);
    REQUIRE(ownerPipe->sendCommand(Definitions::ThreadCommandType::STOP)
            == Definitions::SocketStatusType::WOULD_BLOCK);

    // the peer arrives and the same command goes out
    REQUIRE(workerPipe->open() == Definitions::SocketStatusType::CONNECTED);
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
    REQUIRE(sendCommand(*ownerPipe, Definitions::ThreadCommandType::STOP));
    REQUIRE(receiveCommand(*workerPipe, threadCommandType));
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::STOP);
}

TEST_CASE_METHOD(TestThreadPipe,
                 "Pipe that is not open refuses its operations",
                 "[ThreadPipe][testNotOpened]")
{
    // use a pipe that was never opened
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::STOP;
    REQUIRE(ownerPipe->sendCommand(Definitions::ThreadCommandType::STOP)
            == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(ownerPipe->receiveCommand(threadCommandType, true)
            == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::UNKNOWN);

    // close an open pipe and use it again
    openBothEnds();
    ownerPipe->close();
    REQUIRE_FALSE(ownerPipe->getSocket().getOpened());
    REQUIRE(ownerPipe->sendCommand(Definitions::ThreadCommandType::STOP)
            == Definitions::SocketStatusType::NOT_OPENED);
}

TEST_CASE_METHOD(TestThreadPipe,
                 "Second binding end of one endpoint fails and stays closed",
                 "[ThreadPipe][testDuplicateEndpoint]")
{
    // bind the endpoint twice
    ThreadPipe::ThreadPipe anotherOwnerPipe(*context, endpoint, true);
    REQUIRE(ownerPipe->open() == Definitions::SocketStatusType::BOUND);
    REQUIRE(anotherOwnerPipe.open() == Definitions::SocketStatusType::BIND_FAILED);
    REQUIRE_FALSE(anotherOwnerPipe.getSocket().getOpened());
    REQUIRE(ownerPipe->getSocket().getOpened());
}

TEST_CASE_METHOD(TestThreadPipe, "Pipe that was closed may open again", "[ThreadPipe][testReopen]")
{
    // close both ends
    openBothEnds();
    workerPipe->close();
    ownerPipe->close();
    REQUIRE_FALSE(workerPipe->getSocket().getOpened());
    REQUIRE_FALSE(ownerPipe->getSocket().getOpened());

    // open them again at once, the closed binding end unbound its endpoint
    REQUIRE(ownerPipe->open() == Definitions::SocketStatusType::BOUND);
    REQUIRE(workerPipe->open() == Definitions::SocketStatusType::CONNECTED);

    // the commands go through the new connection
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
    REQUIRE(sendCommand(*workerPipe, Definitions::ThreadCommandType::STATUS));
    REQUIRE(receiveCommand(*ownerPipe, threadCommandType));
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::STATUS);
}

TEST_CASE_METHOD(TestThreadPipe,
                 "Closed binding end frees its endpoint for another pipe at once",
                 "[ThreadPipe][testCloseFreesEndpoint]")
{
    // bind the endpoint and close the end again
    REQUIRE(ownerPipe->open() == Definitions::SocketStatusType::BOUND);
    ownerPipe->close();

    // another binding end takes the endpoint without waiting
    ThreadPipe::ThreadPipe anotherOwnerPipe(*context, endpoint, true);
    REQUIRE(anotherOwnerPipe.open() == Definitions::SocketStatusType::BOUND);
    REQUIRE(workerPipe->open() == Definitions::SocketStatusType::CONNECTED);

    // the commands go to the new end
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
    REQUIRE(sendCommand(*workerPipe, Definitions::ThreadCommandType::STATUS));
    REQUIRE(receiveCommand(anotherOwnerPipe, threadCommandType));
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::STATUS);
}

TEST_CASE_METHOD(TestThreadPipe,
                 "Pipe of a shut down context reports TERMINATED and still closes",
                 "[ThreadPipe][testShutdown]")
{
    // shut the context down under the open ends
    openBothEnds();
    context->shutdown();

    // the ends report the end of the context
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::STOP;
    REQUIRE(ownerPipe->sendCommand(Definitions::ThreadCommandType::STOP)
            == Definitions::SocketStatusType::TERMINATED);
    REQUIRE(workerPipe->receiveCommand(threadCommandType, true)
            == Definitions::SocketStatusType::TERMINATED);
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::UNKNOWN);

    // the ends close, so that the context can terminate
    ownerPipe->close();
    workerPipe->close();
    REQUIRE_FALSE(ownerPipe->getSocket().getOpened());
    REQUIRE_FALSE(workerPipe->getSocket().getOpened());
}

TEST_CASE_METHOD(TestThreadPipe,
                 "Two threads hand commands to each other, each end in its own thread",
                 "[ThreadPipe][testTwoThreads]")
{
    // bind the owner end first, then let the other thread open and read its end and answer
    REQUIRE(ownerPipe->open() == Definitions::SocketStatusType::BOUND);
    std::atomic<bool> opened(false);
    std::atomic<uint8_t> receivedCommand(
        static_cast<uint8_t>(Definitions::ThreadCommandType::UNKNOWN));
    std::atomic<bool> answered(false);
    std::thread workerThread([this, &opened, &receivedCommand, &answered]() {
        // open the end in this thread
        Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
        if (workerPipe->open() == Definitions::SocketStatusType::CONNECTED) {
            opened = true;

            // answer the command with STATUS
            if (receiveCommand(*workerPipe, threadCommandType)) {
                receivedCommand = Definitions::fromThreadCommandType(threadCommandType);
                answered = sendCommand(*workerPipe, Definitions::ThreadCommandType::STATUS);
            }
        }

        // close the end in the thread that opened it
        workerPipe->close();
    });

    // send the command from this thread, which owns the binding end
    REQUIRE(TestSupport::waitFor([&opened]() noexcept { return opened.load(); }));
    REQUIRE(sendCommand(*ownerPipe, Definitions::ThreadCommandType::STOP));
    Definitions::ThreadCommandType answer = Definitions::ThreadCommandType::UNKNOWN;
    REQUIRE(receiveCommand(*ownerPipe, answer));
    workerThread.join();

    // check what each thread saw
    REQUIRE(receivedCommand.load()
            == Definitions::fromThreadCommandType(Definitions::ThreadCommandType::STOP));
    REQUIRE(answered.load());
    REQUIRE(answer == Definitions::ThreadCommandType::STATUS);
}

TEST_CASE_METHOD(TestThreadPipe,
                 "End refuses a thread that does not own it",
                 "[ThreadPipe][testWrongThread]")
{
    // open the ends in this thread
    openBothEnds();

    // use them from another thread
    Definitions::SocketStatusType sendStatus = Definitions::SocketStatusType::UNKNOWN;
    Definitions::SocketStatusType receiveStatus = Definitions::SocketStatusType::UNKNOWN;
    Definitions::SocketStatusType openStatus = Definitions::SocketStatusType::UNKNOWN;
    std::thread otherThread([this, &sendStatus, &receiveStatus, &openStatus]() {
        // try every operation of the end
        Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
        sendStatus = ownerPipe->sendCommand(Definitions::ThreadCommandType::STOP);
        receiveStatus = ownerPipe->receiveCommand(threadCommandType, true);
        openStatus = ownerPipe->open();
    });
    otherThread.join();

    // check that nothing went through and that the end still belongs to this thread
    REQUIRE(sendStatus == Definitions::SocketStatusType::WRONG_THREAD);
    REQUIRE(receiveStatus == Definitions::SocketStatusType::WRONG_THREAD);
    REQUIRE(openStatus == Definitions::SocketStatusType::WRONG_THREAD);
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::STOP;
    REQUIRE(workerPipe->receiveCommand(threadCommandType, true)
            == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(sendCommand(*ownerPipe, Definitions::ThreadCommandType::STATUS));
}
