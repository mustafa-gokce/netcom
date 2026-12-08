#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../tests/MockClock.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Reactor.h"
#include "../transport/include/ReactorHandler.h"
#include "../transport/include/Socket.h"
#include "../transport/include/ThreadPipe.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

class MockReactorHandler final : public ReactorHandler::ReactorHandler
{
public:
    /*
     * Mock reactor handler that records everything it is told and may stop the reactor.
     */
    MockReactorHandler()
        : ReactorHandler::ReactorHandler()
        , reactor(nullptr)
        , socketIndexes()
        , messages()
        , maintainTimes()
        , events()
        , runningAtMaintain()
        , stopAtMessageCount(0)
        , stopAtMaintainCount(0)
        , stopProcessAtMaintainCount(0)
        , receivedCount(0)
        , timerPeriod(0ms)
        , timerStartTime(0ms)
        , timerTickCount(0)
    {}
    ~MockReactorHandler() final {}

    // delete copy constructor and copy assignment operator
    MockReactorHandler(const MockReactorHandler &) = delete;
    MockReactorHandler &operator=(const MockReactorHandler &) = delete;

    // delete move constructor and move assignment operator
    MockReactorHandler(MockReactorHandler &&) = delete;
    MockReactorHandler &operator=(MockReactorHandler &&) = delete;

public:
    /*
     * Record the message and stop the reactor when the test asked for it.
     */
    void onReceivedMessage(const size_t socketIndex, std::vector<zmq::message_t> &frames) final
    {
        // keep track of the message
        std::vector<std::string> texts;
        std::for_each(frames.cbegin(), frames.cend(), [&texts](const zmq::message_t &frame) {
            texts.push_back(frame.to_string());
        });
        this->socketIndexes.push_back(socketIndex);
        this->messages.push_back(texts);
        this->events.push_back("message " + std::to_string(socketIndex));
        ++this->receivedCount;

        // stop the reactor at the wanted message
        if (this->reactor != nullptr && this->stopAtMessageCount > 0
            && this->messages.size() >= this->stopAtMessageCount) {
            this->reactor->stop();
        }
    }

    /*
     * Record the time, count the ticks of the timer and stop the reactor when the test asks.
     */
    void maintain(const std::chrono::milliseconds currentTime) final
    {
        // keep track of the call
        this->maintainTimes.push_back(currentTime);
        this->events.push_back("maintain " + std::to_string(currentTime.count()));
        if (this->reactor != nullptr) {
            this->runningAtMaintain.push_back(this->reactor->getRunning());
        }

        // tick when the period of the timer passed since the last tick
        if (this->timerPeriod > 0ms && currentTime - this->timerStartTime >= this->timerPeriod) {
            this->timerStartTime = currentTime;
            ++this->timerTickCount;
        }

        // ask the process to stop at the wanted call
        if (this->stopProcessAtMaintainCount > 0
            && this->maintainTimes.size() >= this->stopProcessAtMaintainCount) {
            Utils::setRunning(false);
        }

        // stop the reactor at the wanted call
        if (this->reactor != nullptr && this->stopAtMaintainCount > 0
            && this->maintainTimes.size() >= this->stopAtMaintainCount) {
            this->reactor->stop();
        }
    }

public:
    /*
     * Get the socket index of every message.
     */
    [[nodiscard]] std::vector<size_t> getSocketIndexes() const
    {
        // expose the socket indexes
        return this->socketIndexes;
    }

    /*
     * Get the frames of every message as texts.
     */
    [[nodiscard]] std::vector<std::vector<std::string>> getMessages() const
    {
        // expose the messages
        return this->messages;
    }

    /*
     * Get the number of received messages.
     */
    [[nodiscard]] size_t getMessageCount() const
    {
        // expose the number of messages
        return this->messages.size();
    }

    /*
     * Get the time of every maintain call.
     */
    [[nodiscard]] std::vector<std::chrono::milliseconds> getMaintainTimes() const
    {
        // expose the maintain times
        return this->maintainTimes;
    }

    /*
     * Get the number of maintain calls.
     */
    [[nodiscard]] size_t getMaintainCount() const
    {
        // expose the number of maintain calls
        return this->maintainTimes.size();
    }

    /*
     * Get the messages and maintain calls in their order.
     */
    [[nodiscard]] std::vector<std::string> getEvents() const
    {
        // expose the events
        return this->events;
    }

    /*
     * Get the running flag of the reactor at every maintain call.
     */
    [[nodiscard]] std::vector<bool> getRunningAtMaintain() const
    {
        // expose the running flags
        return this->runningAtMaintain;
    }

    /*
     * Get the received messages, readable from every thread.
     */
    [[nodiscard]] size_t getReceivedCount() const
    {
        // expose the received messages
        return this->receivedCount;
    }

    /*
     * Get the ticks of the timer.
     */
    [[nodiscard]] size_t getTimerTickCount() const
    {
        // expose the ticks
        return this->timerTickCount;
    }

    /*
     * Set the reactor that the handler may stop, null for none.
     */
    void setReactor(Reactor::Reactor *reactor)
    {
        // set the reactor
        this->reactor = reactor;
    }

    /*
     * Set the message count at which the handler stops the reactor, 0 for never.
     */
    void setStopAtMessageCount(const size_t stopAtMessageCount)
    {
        // set the message count
        this->stopAtMessageCount = stopAtMessageCount;
    }

    /*
     * Set the maintain count at which the handler stops the reactor, 0 for never.
     */
    void setStopAtMaintainCount(const size_t stopAtMaintainCount)
    {
        // set the maintain count
        this->stopAtMaintainCount = stopAtMaintainCount;
    }

    /*
     * Set the maintain count at which the handler asks the process to stop, 0 for never.
     */
    void setStopProcessAtMaintainCount(const size_t stopProcessAtMaintainCount)
    {
        // set the maintain count
        this->stopProcessAtMaintainCount = stopProcessAtMaintainCount;
    }

    /*
     * Set the period of the timer and the time that it starts from.
     */
    void setTimer(const std::chrono::milliseconds timerPeriod,
                  const std::chrono::milliseconds timerStartTime)
    {
        // set the timer
        this->timerPeriod = timerPeriod;
        this->timerStartTime = timerStartTime;
    }

private:
    Reactor::Reactor *reactor;                            // reactor that the handler may stop
    std::vector<size_t> socketIndexes;                    // socket index of every message
    std::vector<std::vector<std::string>> messages;       // frames of every message
    std::vector<std::chrono::milliseconds> maintainTimes; // time of every maintain call
    std::vector<std::string> events;                      // messages and maintain calls in order
    std::vector<bool> runningAtMaintain;      // running flag of the reactor at every maintain call
    size_t stopAtMessageCount;                // message count of the stop, 0 for never
    size_t stopAtMaintainCount;               // maintain count of the stop, 0 for never
    size_t stopProcessAtMaintainCount;        // maintain count of the process stop, 0 for never
    std::atomic<size_t> receivedCount;        // messages received, readable from every thread
    std::chrono::milliseconds timerPeriod;    // period of the timer, zero for none
    std::chrono::milliseconds timerStartTime; // time of the last tick of the timer
    size_t timerTickCount;                    // ticks of the timer
};

} // namespace

class TestReactor
{
public:
    /*
     * Reactor test fixture.
     */
    TestReactor()
        : mockClock(1000ms)
        , context(nullptr)
        , serverSocket(nullptr)
        , clientSocket(nullptr)
        , ownerPipe(nullptr)
        , workerPipe(nullptr)
        , reactor(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize server socket, the one that the reactor watches
        this->serverSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PAIR, "server"));

        // initialize client socket, the peer of the tests
        this->clientSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PAIR, "client"));

        // initialize thread pipes, the owner binds and the reactor watches the worker end
        const std::string pipeEndpoint = TestSupport::getUniqueInprocEndpoint("reactor-pipe");
        this->ownerPipe.reset(new ThreadPipe::ThreadPipe(*this->context, pipeEndpoint, true));
        this->workerPipe.reset(new ThreadPipe::ThreadPipe(*this->context, pipeEndpoint, false));

        // initialize reactor
        this->reactor.reset(new Reactor::Reactor(this->handler, this->mockClock));
        this->handler.setReactor(this->reactor.get());
    }
    ~TestReactor()
    {
        // close reactor
        this->handler.setReactor(nullptr);
        this->reactor.reset(nullptr);

        // close thread pipes
        this->workerPipe.reset(nullptr);
        this->ownerPipe.reset(nullptr);

        // close client socket
        this->clientSocket.reset(nullptr);

        // close server socket
        this->serverSocket.reset(nullptr);

        // close context
        this->context.reset(nullptr);

        // keep the process running for the next tests
        Utils::setRunning(true);
    }

    /*
     * Open the two sockets of the fixture, join them in-process and watch the server socket.
     */
    [[nodiscard]] size_t joinPair()
    {
        // open the sockets
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("reactor");
        REQUIRE(this->serverSocket->open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->clientSocket->open() == Definitions::SocketStatusType::OPENED);

        // join the sockets
        REQUIRE(this->serverSocket->bind(endpoint) == Definitions::SocketStatusType::BOUND);
        REQUIRE(this->clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

        // watch the server socket
        return this->reactor->addSocket(*this->serverSocket);
    }

    /*
     * Open both ends of the thread pipe in this thread and let the reactor watch the worker end.
     */
    [[nodiscard]] size_t joinPipe()
    {
        // open the ends
        REQUIRE(this->ownerPipe->open() == Definitions::SocketStatusType::BOUND);
        REQUIRE(this->workerPipe->open() == Definitions::SocketStatusType::CONNECTED);

        // watch the worker end
        const size_t socketCount = this->reactor->getSocketCount();
        this->reactor->addThreadPipe(*this->workerPipe);
        return socketCount;
    }

    /*
     * Send a message of the texts from the client socket, waiting until the socket takes it.
     */
    void sendTexts(const std::vector<std::string> &texts)
    {
        // copy the texts into frames
        std::vector<zmq::message_t> frames;
        std::for_each(texts.cbegin(), texts.cend(), [&frames](const std::string &text) {
            frames.emplace_back(text.data(), text.size());
        });

        // wait until the socket takes the message
        REQUIRE(TestSupport::waitFor([this, &frames]() {
            return clientSocket->send(frames, true) == Definitions::SocketStatusType::SENT;
        }));
    }

    /*
     * Poll the reactor until the handler has seen the number of messages.
     */
    [[nodiscard]] bool runUntilMessages(const size_t messageCount)
    {
        // poll without waiting
        return TestSupport::waitFor([this, messageCount]() {
            return this->reactor->runOnce(0ms) != Poller::PollStatusType::FAILED
                   && this->handler.getMessageCount() >= messageCount;
        });
    }

    // delete copy and move operators
    TestReactor(const TestReactor &other) = delete;
    TestReactor &operator=(const TestReactor &other) = delete;
    TestReactor(TestReactor &&other) noexcept = delete;
    TestReactor &operator=(TestReactor &&other) noexcept = delete;

protected:
    MockClock::MockClock mockClock;                    // clock that the test moves
    MockReactorHandler handler;                        // handler that records
    std::unique_ptr<Context::Context> context;         // context of the sockets
    std::unique_ptr<Socket::Socket> serverSocket;      // PAIR socket that the reactor watches
    std::unique_ptr<Socket::Socket> clientSocket;      // PAIR socket of the test
    std::unique_ptr<ThreadPipe::ThreadPipe> ownerPipe; // end of the thread pipe that the test owns
    std::unique_ptr<ThreadPipe::ThreadPipe>
        workerPipe;                            // end of the thread pipe that the reactor watches
    std::unique_ptr<Reactor::Reactor> reactor; // reactor under test
};

TEST_CASE_METHOD(TestReactor,
                 "Reactor without events maintains with the time of the clock",
                 "[Reactor][testMaintain]")
{
    // poll a reactor with a quiet socket
    const size_t serverIndex = joinPair();
    REQUIRE(serverIndex == static_cast<size_t>(0));
    REQUIRE(reactor->runOnce(0ms) == Poller::PollStatusType::TIMED_OUT);

    // check that maintain saw the time of the clock
    REQUIRE(handler.getMaintainCount() == static_cast<size_t>(1));
    REQUIRE(handler.getMaintainTimes().at(0) == 1000ms);
    REQUIRE(handler.getMessages().empty());

    // move the clock and poll again
    mockClock.advanceTime(250ms);
    REQUIRE(reactor->runOnce(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE(handler.getMaintainCount() == static_cast<size_t>(2));
    REQUIRE(handler.getMaintainTimes().at(1) == 1250ms);
}

TEST_CASE_METHOD(TestReactor,
                 "Reactor without any socket still maintains",
                 "[Reactor][testMaintainWithoutSockets]")
{
    // poll an empty reactor
    REQUIRE(reactor->getSocketCount() == static_cast<size_t>(0));
    REQUIRE(reactor->runOnce(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE(handler.getMaintainCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestReactor,
                 "Reactor hands a received message to the handler with the index of its socket",
                 "[Reactor][testDispatch]")
{
    // send a multipart message to the watched socket
    const size_t serverIndex = joinPair();
    sendTexts({"head", "", "body"});

    // poll until it arrives
    REQUIRE(runUntilMessages(1));

    // check the message, its socket index and the order of the calls
    REQUIRE(handler.getSocketIndexes() == std::vector<size_t>({serverIndex}));
    REQUIRE(handler.getMessages().at(0) == std::vector<std::string>({"head", "", "body"}));
    REQUIRE(handler.getEvents().at(handler.getEvents().size() - 2) == "message 0");
    REQUIRE(handler.getEvents().back() == "maintain 1000");
    REQUIRE(serverSocket->getIncomingMessageCounter() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestReactor,
                 "Reactor tells the sockets apart by their indexes",
                 "[Reactor][testTwoSockets]")
{
    // watch two sockets
    const size_t firstIndex = joinPair();
    Socket::Socket otherServerSocket(*context, Definitions::SocketType::PAIR, "other server");
    Socket::Socket otherClientSocket(*context, Definitions::SocketType::PAIR, "other client");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("reactor");
    REQUIRE(otherServerSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(otherClientSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(otherServerSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(otherClientSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    const size_t secondIndex = reactor->addSocket(otherServerSocket);
    REQUIRE(firstIndex == static_cast<size_t>(0));
    REQUIRE(secondIndex == static_cast<size_t>(1));
    REQUIRE(reactor->getSocketCount() == static_cast<size_t>(2));

    // send one message to each
    const std::string secondText = "second";
    std::vector<zmq::message_t> frames;
    frames.emplace_back(secondText.data(), secondText.size());
    REQUIRE(TestSupport::waitFor([&otherClientSocket, &frames]() {
        return otherClientSocket.send(frames, true) == Definitions::SocketStatusType::SENT;
    }));
    sendTexts({"first"});
    REQUIRE(runUntilMessages(2));

    // check which message came from which socket
    REQUIRE(handler.getMessageCount() == static_cast<size_t>(2));
    REQUIRE(handler.getSocketIndexes().size() == static_cast<size_t>(2));
    const size_t firstMessageIndex = handler.getMessages().at(0).at(0) == "first" ? 0 : 1;
    const size_t secondMessageIndex = handler.getMessages().at(0).at(0) == "first" ? 1 : 0;
    REQUIRE(handler.getMessages().at(firstMessageIndex) == std::vector<std::string>({"first"}));
    REQUIRE(handler.getSocketIndexes().at(firstMessageIndex) == firstIndex);
    REQUIRE(handler.getMessages().at(secondMessageIndex) == std::vector<std::string>({"second"}));
    REQUIRE(handler.getSocketIndexes().at(secondMessageIndex) == secondIndex);
    otherClientSocket.close();
    otherServerSocket.close();
}

TEST_CASE_METHOD(TestReactor,
                 "Reactor drains every waiting message of a socket in order",
                 "[Reactor][testDrain]")
{
    // queue five messages before the first poll
    const size_t serverIndex = joinPair();
    REQUIRE(serverIndex == static_cast<size_t>(0));
    sendTexts({"one"});
    sendTexts({"two"});
    sendTexts({"three"});
    sendTexts({"four"});
    sendTexts({"five"});
    REQUIRE(runUntilMessages(1));
    REQUIRE(runUntilMessages(5));

    // check the order and that maintain ran after each poll
    REQUIRE(handler.getMessageCount() == static_cast<size_t>(5));
    REQUIRE(handler.getMessages().at(0).at(0) == "one");
    REQUIRE(handler.getMessages().at(1).at(0) == "two");
    REQUIRE(handler.getMessages().at(2).at(0) == "three");
    REQUIRE(handler.getMessages().at(3).at(0) == "four");
    REQUIRE(handler.getMessages().at(4).at(0) == "five");
}

TEST_CASE_METHOD(TestReactor,
                 "Reactor limits the messages of one socket per poll so that timers keep running",
                 "[Reactor][testDrainLimit]")
{
    // queue more messages than one poll takes
    const size_t serverIndex = joinPair();
    REQUIRE(serverIndex == static_cast<size_t>(0));
    static constexpr size_t messageCount = static_cast<size_t>(Settings::RECEIVE_HIGH_WATER_MARK)
                                           + 500;
    size_t sentCount = 0;
    while (sentCount < messageCount) {
        sendTexts({"flood"});
        ++sentCount;
    }

    // the first poll takes the limit, the next one the rest
    REQUIRE(reactor->runOnce(0ms) == Poller::PollStatusType::READY);
    REQUIRE(handler.getMessageCount() == static_cast<size_t>(Settings::RECEIVE_HIGH_WATER_MARK));
    REQUIRE(handler.getMaintainCount() == static_cast<size_t>(1));
    REQUIRE(reactor->runOnce(0ms) == Poller::PollStatusType::READY);
    REQUIRE(handler.getMessageCount() == messageCount);
    REQUIRE(handler.getMaintainCount() == static_cast<size_t>(2));
    REQUIRE(reactor->runOnce(0ms) == Poller::PollStatusType::TIMED_OUT);
}

TEST_CASE_METHOD(TestReactor,
                 "Reactor drops a message above the frame count and goes on",
                 "[Reactor][testTooManyFrames]")
{
    // let a plain libzmq socket send a message above the limit and a good one
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("reactor");
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(reactor->addSocket(*serverSocket) == static_cast<size_t>(0));
    const std::string frameText = "frame";
    const std::string goodText = "good";
    zmq::socket_t plainSocket(context->getContext(), zmq::socket_type::pair);
    plainSocket.connect(endpoint);
    size_t frameIndex = 0;
    while (frameIndex <= Settings::MaximumFrameCount) {
        // every frame but the last one announces another frame
        const bool lastFrame = frameIndex == Settings::MaximumFrameCount;
        const zmq::send_result_t result = plainSocket.send(zmq::message_t(frameText),
                                                           lastFrame ? zmq::send_flags::none
                                                                     : zmq::send_flags::sndmore);
        REQUIRE(result.has_value());
        ++frameIndex;
    }
    const zmq::send_result_t goodResult = plainSocket.send(zmq::message_t(goodText),
                                                           zmq::send_flags::none);
    REQUIRE(goodResult.has_value());

    // only the good message reaches the handler
    REQUIRE(runUntilMessages(1));
    REQUIRE(handler.getMessageCount() == static_cast<size_t>(1));
    REQUIRE(handler.getMessages().at(0) == std::vector<std::string>({"good"}));
    plainSocket.close();
}

TEST_CASE_METHOD(TestReactor,
                 "Reactor skips a socket that is not open",
                 "[Reactor][testUnopenedSocket]")
{
    // watch a socket that was never opened
    REQUIRE(reactor->addSocket(*serverSocket) == static_cast<size_t>(0));
    REQUIRE(reactor->runOnce(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE(handler.getMaintainCount() == static_cast<size_t>(1));
    REQUIRE(handler.getMessages().empty());
}

TEST_CASE_METHOD(TestReactor,
                 "Reactor counts the thread pipe among its sockets",
                 "[Reactor][testThreadPipeCount]")
{
    // watch a socket and a pipe
    REQUIRE(joinPair() == static_cast<size_t>(0));
    REQUIRE(joinPipe() == static_cast<size_t>(1));
    REQUIRE(reactor->getSocketCount() == static_cast<size_t>(2));

    // a second pipe is not added
    ThreadPipe::ThreadPipe anotherPipe(*context,
                                       TestSupport::getUniqueInprocEndpoint("reactor-pipe"),
                                       true);
    reactor->addThreadPipe(anotherPipe);
    REQUIRE(reactor->getSocketCount() == static_cast<size_t>(2));
}

TEST_CASE_METHOD(TestReactor,
                 "STOP command of the thread pipe stops the loop",
                 "[Reactor][testStopCommand]")
{
    // send STOP before the loop starts
    REQUIRE(joinPipe() == static_cast<size_t>(0));
    REQUIRE(ownerPipe->sendCommand(Definitions::ThreadCommandType::STOP)
            == Definitions::SocketStatusType::SENT);

    // the loop ends after its first poll
    REQUIRE_FALSE(reactor->getRunning());
    reactor->run();
    REQUIRE_FALSE(reactor->getRunning());
    REQUIRE(handler.getMaintainCount() == static_cast<size_t>(1));
    REQUIRE_FALSE(handler.getRunningAtMaintain().at(0));
}

TEST_CASE_METHOD(TestReactor,
                 "STATUS command of the thread pipe is answered with STATUS",
                 "[Reactor][testStatusCommand]")
{
    // ask for the status
    REQUIRE(joinPipe() == static_cast<size_t>(0));
    REQUIRE(ownerPipe->sendCommand(Definitions::ThreadCommandType::STATUS)
            == Definitions::SocketStatusType::SENT);

    // the reactor answers in its poll
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
    REQUIRE(TestSupport::waitFor([this, &threadCommandType]() {
        const Poller::PollStatusType pollStatusType = reactor->runOnce(0ms);
        return pollStatusType != Poller::PollStatusType::FAILED
               && ownerPipe->receiveCommand(threadCommandType, true)
                      == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::STATUS);
}

TEST_CASE_METHOD(TestReactor,
                 "Commands of the thread pipe arrive in order and STOP is acted on",
                 "[Reactor][testCommandOrder]")
{
    // send STATUS twice and then STOP
    REQUIRE(joinPipe() == static_cast<size_t>(0));
    REQUIRE(TestSupport::waitFor([this]() {
        return ownerPipe->sendCommand(Definitions::ThreadCommandType::STATUS)
               == Definitions::SocketStatusType::SENT;
    }));
    REQUIRE(ownerPipe->sendCommand(Definitions::ThreadCommandType::STATUS)
            == Definitions::SocketStatusType::SENT);
    REQUIRE(ownerPipe->sendCommand(Definitions::ThreadCommandType::STOP)
            == Definitions::SocketStatusType::SENT);

    // run the loop, it answers both requests and ends
    reactor->run();
    REQUIRE_FALSE(reactor->getRunning());
    Definitions::ThreadCommandType threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
    REQUIRE(TestSupport::waitFor([this, &threadCommandType]() {
        return ownerPipe->receiveCommand(threadCommandType, true)
               == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::STATUS);
    threadCommandType = Definitions::ThreadCommandType::UNKNOWN;
    REQUIRE(TestSupport::waitFor([this, &threadCommandType]() {
        return ownerPipe->receiveCommand(threadCommandType, true)
               == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(threadCommandType == Definitions::ThreadCommandType::STATUS);
}

TEST_CASE_METHOD(TestReactor,
                 "Unknown command of the thread pipe is ignored and the loop goes on",
                 "[Reactor][testUnknownCommand]")
{
    // send a frame that is no command and let the handler stop at the second maintain call
    REQUIRE(joinPipe() == static_cast<size_t>(0));
    static constexpr uint8_t undefinedCommandByte = 0x7F;
    std::vector<zmq::message_t> frames;
    frames.emplace_back(&undefinedCommandByte, sizeof(undefinedCommandByte));
    REQUIRE(TestSupport::waitFor([this, &frames]() {
        return ownerPipe->getSocket().send(frames, true) == Definitions::SocketStatusType::SENT;
    }));
    handler.setStopAtMaintainCount(2);

    // the loop polls twice, the second poll waits for the poll period
    reactor->run();
    REQUIRE(handler.getMaintainCount() == static_cast<size_t>(2));
    REQUIRE(handler.getRunningAtMaintain().at(0));
}

TEST_CASE_METHOD(TestReactor,
                 "Handler stops the loop from a message",
                 "[Reactor][testStopFromMessage]")
{
    // stop at the first message
    REQUIRE(joinPair() == static_cast<size_t>(0));
    handler.setStopAtMessageCount(1);
    sendTexts({"stop now"});

    // the loop ends after the poll that delivered the message
    reactor->run();
    REQUIRE_FALSE(reactor->getRunning());
    REQUIRE(handler.getMessageCount() == static_cast<size_t>(1));
    REQUIRE(handler.getMaintainCount() == static_cast<size_t>(1));
}

TEST_CASE_METHOD(TestReactor,
                 "Loop runs while it is not stopped and reports that it runs",
                 "[Reactor][testRunning]")
{
    // stop at the third maintain call, each poll waits for the poll period when nothing happens
    REQUIRE(joinPair() == static_cast<size_t>(0));
    handler.setStopAtMaintainCount(3);
    REQUIRE_FALSE(reactor->getRunning());
    sendTexts({"first poll"});
    reactor->run();

    // check the calls
    REQUIRE(handler.getMaintainCount() == static_cast<size_t>(3));
    REQUIRE(handler.getRunningAtMaintain().at(0));
    REQUIRE(handler.getRunningAtMaintain().at(1));
    REQUIRE_FALSE(reactor->getRunning());
}

TEST_CASE_METHOD(TestReactor,
                 "Loop does not start when the process was asked to stop",
                 "[Reactor][testProcessStopFlag]")
{
    // clear the stop flag of the process
    REQUIRE(joinPair() == static_cast<size_t>(0));
    Utils::setRunning(false);

    // the loop ends before it polls
    reactor->run();
    REQUIRE(handler.getMaintainTimes().empty());
    REQUIRE_FALSE(reactor->getRunning());
}

TEST_CASE_METHOD(TestReactor,
                 "Loop ends when the process is asked to stop while it runs",
                 "[Reactor][testProcessStopFlagWhileRunning]")
{
    // let the handler clear the flag in its second maintain call
    REQUIRE(joinPair() == static_cast<size_t>(0));
    handler.setStopProcessAtMaintainCount(2);

    // the loop checks the flag before its third poll
    reactor->run();
    REQUIRE(handler.getMaintainCount() == static_cast<size_t>(2));
    REQUIRE_FALSE(Utils::getRunning());
    REQUIRE_FALSE(reactor->getRunning());
}

TEST_CASE_METHOD(TestReactor,
                 "Shut down context ends the loop and skips maintain",
                 "[Reactor][testTerminated]")
{
    // watch a socket of a context that shuts down
    REQUIRE(joinPair() == static_cast<size_t>(0));
    context->shutdown();

    // a single poll reports the end
    REQUIRE(reactor->runOnce(0ms) == Poller::PollStatusType::TERMINATED);
    REQUIRE(handler.getMaintainTimes().empty());

    // the loop ends at once
    reactor->run();
    REQUIRE_FALSE(reactor->getRunning());
    REQUIRE(handler.getMaintainTimes().empty());
}

TEST_CASE_METHOD(TestReactor,
                 "Reactor drives the timer of the handler with the mock clock only",
                 "[Reactor][testMockClockTimer]")
{
    // let the handler tick every second
    REQUIRE(joinPair() == static_cast<size_t>(0));
    handler.setTimer(1000ms, mockClock.getTime());
    REQUIRE(reactor->runOnce(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE(handler.getTimerTickCount() == static_cast<size_t>(0));

    // move the clock by a period minus a millisecond, the timer does not tick
    mockClock.advanceTime(999ms);
    REQUIRE(reactor->runOnce(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE(handler.getTimerTickCount() == static_cast<size_t>(0));

    // one more millisecond and it ticks once
    mockClock.advanceTime(1ms);
    REQUIRE(reactor->runOnce(0ms) == Poller::PollStatusType::TIMED_OUT);
    REQUIRE(handler.getTimerTickCount() == static_cast<size_t>(1));

    // move the clock until five ticks happened
    REQUIRE(TestSupport::waitFor(mockClock, 100ms, [this]() {
        return reactor->runOnce(0ms) != Poller::PollStatusType::FAILED
               && handler.getTimerTickCount() >= 5;
    }));
    REQUIRE(handler.getTimerTickCount() == static_cast<size_t>(5));
    REQUIRE(mockClock.getTime() == 6000ms);
}

TEST_CASE_METHOD(TestReactor,
                 "Reactor of another thread stops on STOP from the owner of the pipe",
                 "[Reactor][testRunInThread]")
{
    // bind the owner end first as GenericWorker does, then let a thread run a reactor of its own
    std::atomic<bool> ready(false);
    std::atomic<bool> stopped(false);
    MockReactorHandler threadHandler;
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("reactor-thread");
    const std::string pipeEndpoint = TestSupport::getUniqueInprocEndpoint("reactor-thread-pipe");
    ThreadPipe::ThreadPipe threadOwnerPipe(*context, pipeEndpoint, true);
    REQUIRE(threadOwnerPipe.open() == Definitions::SocketStatusType::BOUND);
    std::thread reactorThread([this, &ready, &stopped, &threadHandler, &endpoint, &pipeEndpoint]() {
        // open the sockets in this thread and run the loop until STOP
        Socket::Socket pullSocket(*context, Definitions::SocketType::PULL, "puller");
        ThreadPipe::ThreadPipe threadWorkerPipe(*context, pipeEndpoint, false);
        Reactor::Reactor threadReactor(threadHandler, mockClock);
        if (pullSocket.open() == Definitions::SocketStatusType::OPENED
            && pullSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND
            && threadWorkerPipe.open() == Definitions::SocketStatusType::CONNECTED) {
            [[maybe_unused]] const size_t pullIndex = threadReactor.addSocket(pullSocket);
            threadReactor.addThreadPipe(threadWorkerPipe);
            ready = true;
            threadReactor.run();
        }

        // close the sockets in the thread that opened them
        pullSocket.close();
        threadWorkerPipe.close();
        stopped = true;
    });

    // push one message into the thread and wait until it was handled there
    REQUIRE(TestSupport::waitFor([&ready]() noexcept { return ready.load(); }));
    Socket::Socket pushSocket(*context, Definitions::SocketType::PUSH, "pusher");
    REQUIRE(pushSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(pushSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    const std::string text = "to the thread";
    std::vector<zmq::message_t> frames;
    frames.emplace_back(text.data(), text.size());
    REQUIRE(TestSupport::waitFor([&pushSocket, &frames]() {
        return pushSocket.send(frames, true) == Definitions::SocketStatusType::SENT;
    }));
    REQUIRE(TestSupport::waitFor(
        [&threadHandler]() noexcept { return threadHandler.getReceivedCount() > 0; }));

    // stop the thread through the pipe
    REQUIRE(TestSupport::waitFor([&threadOwnerPipe]() {
        return threadOwnerPipe.sendCommand(Definitions::ThreadCommandType::STOP)
               == Definitions::SocketStatusType::SENT;
    }));
    REQUIRE(TestSupport::waitFor([&stopped]() noexcept { return stopped.load(); }));
    reactorThread.join();

    // check that the thread ran its loop and handled the message
    REQUIRE(threadHandler.getMessageCount() == static_cast<size_t>(1));
    REQUIRE(threadHandler.getMessages().at(0) == std::vector<std::string>({text}));
    REQUIRE(threadHandler.getMaintainCount() > static_cast<size_t>(0));
    REQUIRE(threadHandler.getMaintainTimes().at(0) == 1000ms);
    pushSocket.close();
    threadOwnerPipe.close();
}
