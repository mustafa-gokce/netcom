#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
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

using namespace std::chrono_literals;
using namespace netcom;

class TestSocket
{
public:
    /*
     * Socket test fixture.
     */
    TestSocket()
        : context(nullptr)
        , serverSocket(nullptr)
        , clientSocket(nullptr)
    {
        // initialize context
        this->context.reset(new Context::Context());

        // initialize server socket
        this->serverSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PAIR, "server"));

        // initialize client socket
        this->clientSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::PAIR, "client"));
    }
    ~TestSocket()
    {
        // close client socket
        this->clientSocket.reset(nullptr);

        // close server socket
        this->serverSocket.reset(nullptr);

        // close context
        this->context.reset(nullptr);
    }

    /*
     * Get frames that hold the texts.
     */
    [[nodiscard]] static std::vector<zmq::message_t> getFrames(const std::vector<std::string> &texts)
    {
        // copy every text into a frame
        std::vector<zmq::message_t> frames;
        std::for_each(texts.cbegin(), texts.cend(), [&frames](const std::string &text) {
            frames.emplace_back(text.data(), text.size());
        });

        // expose the frames
        return frames;
    }

    /*
     * Get the texts that the frames hold.
     */
    [[nodiscard]] static std::vector<std::string> getTexts(const std::vector<zmq::message_t> &frames)
    {
        // copy every frame into a text
        std::vector<std::string> texts;
        std::for_each(frames.cbegin(), frames.cend(), [&texts](const zmq::message_t &frame) {
            texts.push_back(frame.to_string());
        });

        // expose the texts
        return texts;
    }

    /*
     * Open the two sockets of the fixture and join them over an in-process endpoint.
     */
    void joinPair()
    {
        // open the sockets
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
        REQUIRE(this->serverSocket->open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->clientSocket->open() == Definitions::SocketStatusType::OPENED);

        // join the sockets
        REQUIRE(this->serverSocket->bind(endpoint) == Definitions::SocketStatusType::BOUND);
        REQUIRE(this->clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    }

    /*
     * Wait until the socket receives a message.
     */
    [[nodiscard]] static bool receiveMessage(Socket::Socket &socket,
                                             std::vector<zmq::message_t> &frames)
    {
        // poll the socket without blocking until it delivers
        return TestSupport::waitFor([&socket, &frames]() {
            return socket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        });
    }

    /*
     * Wait until the socket takes a message to send.
     */
    [[nodiscard]] static bool sendMessage(Socket::Socket &socket,
                                          std::vector<zmq::message_t> &frames)
    {
        // send without blocking until the socket takes the message
        return TestSupport::waitFor([&socket, &frames]() {
            return socket.send(frames, true) == Definitions::SocketStatusType::SENT;
        });
    }

    /*
     * Run an action in a thread of its own and wait for it.
     */
    static void runInThread(const std::function<void()> &action)
    {
        // run and join
        std::thread actionThread(action);
        actionThread.join();
    }

    /*
     * Get an integer option of the libzmq socket.
     */
    [[nodiscard]] static int getIntegerOption(void *handle, const int option)
    {
        // read the option
        int value = -2;
        size_t valueSize = sizeof(value);
        REQUIRE(zmq_getsockopt(handle, option, &value, &valueSize) == 0);
        return value;
    }

    /*
     * Get a 64 bit integer option of the libzmq socket.
     */
    [[nodiscard]] static int64_t getInt64Option(void *handle, const int option)
    {
        // read the option
        int64_t value = -2;
        size_t valueSize = sizeof(value);
        REQUIRE(zmq_getsockopt(handle, option, &value, &valueSize) == 0);
        return value;
    }

    /*
     * Get a text option of the libzmq socket.
     */
    [[nodiscard]] static std::string getTextOption(void *handle,
                                                   const int option,
                                                   const size_t bufferSize = 256)
    {
        // read the option into a buffer with room for the text
        std::vector<char> text(bufferSize, '\0');
        size_t textSize = text.size();
        REQUIRE(zmq_getsockopt(handle, option, text.data(), &textSize) == 0);

        // expose the text without its terminating zero
        return std::string(text.data());
    }

    /*
     * Get a CURVE key pair as Z85 texts.
     */
    static void getKeyPair(std::string &publicKey, std::string &secretKey)
    {
        // create the pair
        std::vector<char> publicText(Definitions::CURVE_KEY_TEXT_SIZE + 1, '\0');
        std::vector<char> secretText(Definitions::CURVE_KEY_TEXT_SIZE + 1, '\0');
        REQUIRE(zmq_curve_keypair(publicText.data(), secretText.data()) == 0);
        publicKey = std::string(publicText.data());
        secretKey = std::string(secretText.data());
    }

    // delete copy and move operators
    TestSocket(const TestSocket &other) = delete;
    TestSocket &operator=(const TestSocket &other) = delete;
    TestSocket(TestSocket &&other) noexcept = delete;
    TestSocket &operator=(TestSocket &&other) noexcept = delete;

protected:
    std::unique_ptr<Context::Context> context;    // context of the sockets
    std::unique_ptr<Socket::Socket> serverSocket; // PAIR socket that binds
    std::unique_ptr<Socket::Socket> clientSocket; // PAIR socket that connects
};

TEST_CASE_METHOD(TestSocket,
                 "Socket that was never opened refuses every operation with NOT_OPENED",
                 "[Socket][testNotOpened]")
{
    // check the getters of an unopened socket
    REQUIRE_FALSE(serverSocket->getOpened());
    REQUIRE(serverSocket->getSocketType() == Definitions::SocketType::PAIR);
    REQUIRE(serverSocket->getName() == "server");
    REQUIRE(serverSocket->getHandle() == nullptr);
    REQUIRE(serverSocket->getLastEndpoint().empty());
    REQUIRE(serverSocket->getIncomingMessageCounter() == static_cast<uint64_t>(0));
    REQUIRE(serverSocket->getOutgoingMessageCounter() == static_cast<uint64_t>(0));

    // check the operations
    std::vector<zmq::message_t> frames = getFrames({"data"});
    REQUIRE(serverSocket->bind("inproc://nowhere") == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(serverSocket->connect("inproc://nowhere") == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(serverSocket->unbind("inproc://nowhere") == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(serverSocket->disconnect("inproc://nowhere")
            == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(serverSocket->subscribe("topic") == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(serverSocket->unsubscribe("topic") == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(serverSocket->send(frames, true) == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(serverSocket->receive(frames, true) == Definitions::SocketStatusType::NOT_OPENED);

    // closing a socket that is not open does nothing
    serverSocket->close();
    REQUIRE_FALSE(serverSocket->getOpened());
}

TEST_CASE_METHOD(TestSocket, "Open creates the socket with its handle", "[Socket][testOpen]")
{
    // open the socket
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);

    // check the state
    REQUIRE(serverSocket->getOpened());
    REQUIRE_FALSE(serverSocket->getHandle() == nullptr);
    REQUIRE(serverSocket->getLastEndpoint().empty());
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_TYPE) == ZMQ_PAIR);
}

TEST_CASE_METHOD(TestSocket, "Socket of every type opens", "[Socket][testOpenEveryType]")
{
    // open a socket of each type
    static const std::vector<Definitions::SocketType> socketTypes = {
        Definitions::SocketType::PAIR,
        Definitions::SocketType::PUB,
        Definitions::SocketType::SUB,
        Definitions::SocketType::REQ,
        Definitions::SocketType::REP,
        Definitions::SocketType::DEALER,
        Definitions::SocketType::ROUTER,
        Definitions::SocketType::PULL,
        Definitions::SocketType::PUSH,
        Definitions::SocketType::XPUB,
        Definitions::SocketType::XSUB,
        Definitions::SocketType::STREAM,
    };
    std::for_each(socketTypes.cbegin(),
                  socketTypes.cend(),
                  [this](const Definitions::SocketType socketType) {
                      Socket::Socket socket(*context, socketType, "typed");
                      REQUIRE(socket.getSocketType() == socketType);
                      REQUIRE(socket.open() == Definitions::SocketStatusType::OPENED);
                      REQUIRE(socket.getOpened());
                  });
}

TEST_CASE_METHOD(TestSocket, "Unknown socket type does not open", "[Socket][testOpenUnknownType]")
{
    // try to open a socket without a type
    Socket::Socket socket(*context, Definitions::SocketType::UNKNOWN, "unknown");
    REQUIRE(socket.open() == Definitions::SocketStatusType::UNKNOWN);
    REQUIRE_FALSE(socket.getOpened());
    REQUIRE(socket.getHandle() == nullptr);
}

TEST_CASE_METHOD(TestSocket,
                 "Open on an open socket closes it first and frees its endpoint",
                 "[Socket][testReopen]")
{
    // bind the socket and remember its handle
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->bind(endpoint) == Definitions::SocketStatusType::BOUND);
    std::vector<zmq::message_t> frames = getFrames({"x"});
    REQUIRE(serverSocket->send(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);

    // open it again, the old socket is closed so that its endpoint is free
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->getOpened());
    REQUIRE(serverSocket->getLastEndpoint().empty());

    // libzmq frees the endpoint of the closed socket a moment after the close
    REQUIRE(TestSupport::waitFor([this, &endpoint]() {
        return serverSocket->bind(endpoint) == Definitions::SocketStatusType::BOUND;
    }));

    // check that the counters belong to the socket object
    REQUIRE(serverSocket->getOutgoingMessageCounter() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestSocket,
                 "Reopened request client talks to the same reply server again",
                 "[Socket][testReopenTalks]")
{
    // join a request client to a reply server
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    Socket::Socket replySocket(*context, Definitions::SocketType::REP, "reply");
    Socket::Socket requestSocket(*context, Definitions::SocketType::REQ, "request");
    REQUIRE(replySocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(replySocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(requestSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(requestSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // the server takes a request and leaves it unanswered, the client may not send again
    std::vector<zmq::message_t> frames = getFrames({"first"});
    REQUIRE(sendMessage(requestSocket, frames));
    REQUIRE(receiveMessage(replySocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"first"}));
    frames = getFrames({"again"});
    REQUIRE(requestSocket.send(frames, true) == Definitions::SocketStatusType::WRONG_STATE);

    // reopen the client and connect it to the same server, as a lazy pirate client does
    REQUIRE(requestSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(requestSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    frames = getFrames({"second"});
    REQUIRE(sendMessage(requestSocket, frames));

    // the late answer goes to the closed client and is lost
    frames = getFrames({"late answer"});
    REQUIRE(sendMessage(replySocket, frames));

    // the server answers the new request and the reopened client gets that answer
    REQUIRE(receiveMessage(replySocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"second"}));
    frames = getFrames({"answer"});
    REQUIRE(sendMessage(replySocket, frames));
    REQUIRE(receiveMessage(requestSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"answer"}));
    requestSocket.close();
    replySocket.close();
}

TEST_CASE_METHOD(TestSocket, "Close ends the socket and may repeat", "[Socket][testClose]")
{
    // close an open socket
    joinPair();
    serverSocket->close();
    REQUIRE_FALSE(serverSocket->getOpened());
    REQUIRE(serverSocket->getHandle() == nullptr);
    REQUIRE(serverSocket->getLastEndpoint().empty());

    // check that a closed socket refuses its operations and that closing again does nothing
    std::vector<zmq::message_t> frames = getFrames({"data"});
    REQUIRE(serverSocket->send(frames, true) == Definitions::SocketStatusType::NOT_OPENED);
    REQUIRE(serverSocket->receive(frames, true) == Definitions::SocketStatusType::NOT_OPENED);
    serverSocket->close();
    REQUIRE_FALSE(serverSocket->getOpened());
}

TEST_CASE_METHOD(TestSocket,
                 "Every call from another thread is refused with WRONG_THREAD",
                 "[Socket][testWrongThread]")
{
    // open and bind the socket in this thread
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    const std::string boundEndpoint = serverSocket->getLastEndpoint();
    REQUIRE_FALSE(boundEndpoint.empty());

    // call the socket from another thread
    std::vector<Definitions::SocketStatusType> statuses;
    std::string lastEndpoint = "unset";
    void *handle = this;
    runInThread([this, &statuses, &lastEndpoint, &handle]() {
        std::vector<zmq::message_t> frames = getFrames({"data"});
        statuses.push_back(serverSocket->open());
        statuses.push_back(serverSocket->bind("inproc://other"));
        statuses.push_back(serverSocket->connect("inproc://other"));
        statuses.push_back(serverSocket->unbind("inproc://other"));
        statuses.push_back(serverSocket->disconnect("inproc://other"));
        statuses.push_back(serverSocket->subscribe("topic"));
        statuses.push_back(serverSocket->unsubscribe("topic"));
        statuses.push_back(serverSocket->send(frames, true));
        statuses.push_back(serverSocket->receive(frames, true));
        lastEndpoint = serverSocket->getLastEndpoint();
        handle = serverSocket->getHandle();

        // closing from the other thread must not close the socket either
        serverSocket->close();
    });

    // check that every call was refused
    REQUIRE(statuses.size() == static_cast<size_t>(9));
    std::for_each(statuses.cbegin(),
                  statuses.cend(),
                  [](const Definitions::SocketStatusType status) {
                      REQUIRE(status == Definitions::SocketStatusType::WRONG_THREAD);
                  });
    REQUIRE(lastEndpoint.empty());
    REQUIRE(handle == nullptr);

    // check that the socket is still open and bound in its own thread
    REQUIRE(serverSocket->getOpened());
    REQUIRE(serverSocket->getLastEndpoint() == boundEndpoint);
    REQUIRE_FALSE(serverSocket->getHandle() == nullptr);
}

TEST_CASE_METHOD(TestSocket,
                 "Getters that only read state work in every thread",
                 "[Socket][testGettersInOtherThread]")
{
    // open the socket and exchange a message in this thread
    joinPair();
    std::vector<zmq::message_t> frames = getFrames({"data"});
    REQUIRE(sendMessage(*clientSocket, frames));
    REQUIRE(receiveMessage(*serverSocket, frames));

    // read the state from another thread
    bool opened = false;
    std::string name;
    uint64_t incomingCount = 0;
    uint64_t outgoingCount = 0;
    Definitions::SocketType socketType = Definitions::SocketType::UNKNOWN;
    runInThread([this, &opened, &name, &incomingCount, &outgoingCount, &socketType]() {
        opened = serverSocket->getOpened();
        name = serverSocket->getName();
        incomingCount = serverSocket->getIncomingMessageCounter();
        outgoingCount = serverSocket->getOutgoingMessageCounter();
        socketType = serverSocket->getSocketType();
    });

    // check the values
    REQUIRE(opened);
    REQUIRE(name == "server");
    REQUIRE(incomingCount == static_cast<uint64_t>(1));
    REQUIRE(outgoingCount == static_cast<uint64_t>(0));
    REQUIRE(socketType == Definitions::SocketType::PAIR);
}

TEST_CASE_METHOD(TestSocket,
                 "Socket changes its owner when another thread opens it after a close",
                 "[Socket][testOwnerChanges]")
{
    // open the socket in this thread and close it
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    serverSocket->close();

    // open it in another thread, which becomes the owner
    Definitions::SocketStatusType openStatus = Definitions::SocketStatusType::UNKNOWN;
    runInThread([this, &openStatus]() { openStatus = serverSocket->open(); });
    REQUIRE(openStatus == Definitions::SocketStatusType::OPENED);

    // this thread is refused now
    REQUIRE(serverSocket->bind(TestSupport::getUniqueInprocEndpoint("socket"))
            == Definitions::SocketStatusType::WRONG_THREAD);
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::WRONG_THREAD);

    // the socket is closed by the destructor of the fixture, in this thread after the owner ended
    serverSocket.reset(nullptr);
}

TEST_CASE_METHOD(TestSocket,
                 "Single frame travels in both directions and the counters follow",
                 "[Socket][testExchange]")
{
    // join the sockets
    joinPair();

    // send from the client to the server
    std::vector<zmq::message_t> frames = getFrames({"request"});
    REQUIRE(sendMessage(*clientSocket, frames));
    std::vector<zmq::message_t> received;
    REQUIRE(receiveMessage(*serverSocket, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"request"}));

    // send the answer from the server to the client
    frames = getFrames({"answer"});
    REQUIRE(sendMessage(*serverSocket, frames));
    REQUIRE(receiveMessage(*clientSocket, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"answer"}));

    // check the counters of both ends
    REQUIRE(clientSocket->getOutgoingMessageCounter() == static_cast<uint64_t>(1));
    REQUIRE(clientSocket->getIncomingMessageCounter() == static_cast<uint64_t>(1));
    REQUIRE(serverSocket->getOutgoingMessageCounter() == static_cast<uint64_t>(1));
    REQUIRE(serverSocket->getIncomingMessageCounter() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestSocket, "Sent frames are empty after the call", "[Socket][testSentFramesEmpty]")
{
    // send a message
    joinPair();
    std::vector<zmq::message_t> frames = getFrames({"first", "second"});
    REQUIRE(sendMessage(*clientSocket, frames));

    // check that libzmq took the content of the frames
    REQUIRE(frames.size() == static_cast<size_t>(2));
    REQUIRE(frames.at(0).size() == static_cast<size_t>(0));
    REQUIRE(frames.at(1).size() == static_cast<size_t>(0));
}

TEST_CASE_METHOD(TestSocket,
                 "Multipart message arrives whole and in order with its empty frames",
                 "[Socket][testMultipart]")
{
    // send a message with an empty frame in the middle and at the end
    joinPair();
    std::vector<zmq::message_t> frames = getFrames({"head", "", "body", ""});
    REQUIRE(sendMessage(*clientSocket, frames));

    // check the message and the counters
    std::vector<zmq::message_t> received;
    REQUIRE(receiveMessage(*serverSocket, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"head", "", "body", ""}));
    REQUIRE(clientSocket->getOutgoingMessageCounter() == static_cast<uint64_t>(1));
    REQUIRE(serverSocket->getIncomingMessageCounter() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestSocket,
                 "Message of the largest frame count and the largest frame size arrives",
                 "[Socket][testLimits]")
{
    // send the most frames of the largest size that Settings allows
    joinPair();
    const std::string largeText(Settings::MaximumMessageSize, 'z');
    const std::vector<std::string> texts(Settings::MaximumFrameCount, largeText);
    std::vector<zmq::message_t> frames = getFrames(texts);
    REQUIRE(sendMessage(*clientSocket, frames));

    // check the message
    std::vector<zmq::message_t> received;
    REQUIRE(receiveMessage(*serverSocket, received));
    REQUIRE(getTexts(received) == texts);
}

TEST_CASE_METHOD(TestSocket, "Message without a frame is refused", "[Socket][testSendWithoutFrames]")
{
    // send nothing
    joinPair();
    std::vector<zmq::message_t> frames;
    REQUIRE(clientSocket->send(frames, true) == Definitions::SocketStatusType::SEND_FAILED);
    REQUIRE(clientSocket->getOutgoingMessageCounter() == static_cast<uint64_t>(0));

    // check that nothing arrived
    std::vector<zmq::message_t> received;
    REQUIRE(serverSocket->receive(received, true) == Definitions::SocketStatusType::WOULD_BLOCK);
}

TEST_CASE_METHOD(TestSocket,
                 "Message above the frame count is refused whole and the next message is fine",
                 "[Socket][testSendTooManyFrames]")
{
    // send one frame above the limit
    joinPair();
    std::vector<zmq::message_t> frames = getFrames(
        std::vector<std::string>(Settings::MaximumFrameCount + 1, "frame"));
    REQUIRE(clientSocket->send(frames, true) == Definitions::SocketStatusType::TOO_MANY_FRAMES);
    REQUIRE(clientSocket->getOutgoingMessageCounter() == static_cast<uint64_t>(0));

    // check that no frame left the socket and that the frames are intact
    std::vector<zmq::message_t> received;
    REQUIRE(serverSocket->receive(received, true) == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(frames.size() == Settings::MaximumFrameCount + 1);
    REQUIRE(frames.at(0).to_string() == "frame");

    // send a message of the allowed size afterwards
    frames = getFrames({"after"});
    REQUIRE(sendMessage(*clientSocket, frames));
    REQUIRE(receiveMessage(*serverSocket, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"after"}));
}

TEST_CASE_METHOD(
    TestSocket,
    "Receive drops a message above the frame count whole and goes on with the next one",
    "[Socket][testReceiveTooManyFrames]")
{
    // let a plain libzmq socket send a message of one frame above the limit and then a good message
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->bind(endpoint) == Definitions::SocketStatusType::BOUND);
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

    // the long message is dropped whole with TOO_MANY_FRAMES, the frames are empty
    std::vector<zmq::message_t> frames = getFrames({"stale"});
    Definitions::SocketStatusType socketStatusType = Definitions::SocketStatusType::UNKNOWN;
    REQUIRE(TestSupport::waitFor([this, &frames, &socketStatusType]() {
        socketStatusType = serverSocket->receive(frames, true);
        return socketStatusType != Definitions::SocketStatusType::WOULD_BLOCK;
    }));
    REQUIRE(socketStatusType == Definitions::SocketStatusType::TOO_MANY_FRAMES);
    REQUIRE(frames.empty());
    REQUIRE(serverSocket->getIncomingMessageCounter() == static_cast<uint64_t>(0));

    // the good message follows intact
    REQUIRE(receiveMessage(*serverSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({goodText}));
    REQUIRE(serverSocket->getIncomingMessageCounter() == static_cast<uint64_t>(1));
    plainSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Receive without a message is WOULD_BLOCK with empty frames",
                 "[Socket][testReceiveWouldBlock]")
{
    // receive on a joined pair without a message
    joinPair();
    std::vector<zmq::message_t> frames = getFrames({"stale"});
    REQUIRE(serverSocket->receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(frames.empty());
    REQUIRE(serverSocket->getIncomingMessageCounter() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestSocket,
                 "Send that would block keeps the message and counts nothing",
                 "[Socket][testSendWouldBlock]")
{
    // push to nobody, a PUSH socket without a peer blocks
    Socket::Socket pushSocket(*context, Definitions::SocketType::PUSH, "pusher");
    REQUIRE(pushSocket.open() == Definitions::SocketStatusType::OPENED);
    std::vector<zmq::message_t> frames = getFrames({"first", "second"});
    REQUIRE(pushSocket.send(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(pushSocket.getOutgoingMessageCounter() == static_cast<uint64_t>(0));

    // check that the frames still hold their bytes
    REQUIRE(getTexts(frames) == std::vector<std::string>({"first", "second"}));

    // a peer arrives and the same frames go out
    Socket::Socket pullSocket(*context, Definitions::SocketType::PULL, "puller");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    REQUIRE(pullSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(pullSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(pushSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(sendMessage(pushSocket, frames));
    std::vector<zmq::message_t> received;
    REQUIRE(receiveMessage(pullSocket, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"first", "second"}));
    REQUIRE(pushSocket.getOutgoingMessageCounter() == static_cast<uint64_t>(1));
    REQUIRE(pullSocket.getIncomingMessageCounter() == static_cast<uint64_t>(1));
    pushSocket.close();
    pullSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Router with the mandatory option refuses an unknown routing id with UNROUTABLE",
                 "[Socket][testUnroutable]")
{
    // open a router that reports unroutable messages
    SocketOptions::SocketOptions socketOptions;
    socketOptions.routerMandatory = true;
    Socket::Socket routerSocket(*context, Definitions::SocketType::ROUTER, "router");
    REQUIRE(routerSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(routerSocket.bind(TestSupport::getUniqueInprocEndpoint("socket"))
            == Definitions::SocketStatusType::BOUND);

    // send to a routing id that no peer has
    std::vector<zmq::message_t> frames = getFrames({"nobody", "payload"});
    REQUIRE(routerSocket.send(frames, true) == Definitions::SocketStatusType::UNROUTABLE);
    REQUIRE(routerSocket.getOutgoingMessageCounter() == static_cast<uint64_t>(0));
    routerSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Router without the mandatory option drops an unknown routing id silently",
                 "[Socket][testRouterDropsSilently]")
{
    // send to a routing id that no peer has
    Socket::Socket routerSocket(*context, Definitions::SocketType::ROUTER, "router");
    REQUIRE(routerSocket.open() == Definitions::SocketStatusType::OPENED);
    std::vector<zmq::message_t> frames = getFrames({"nobody", "payload"});
    REQUIRE(routerSocket.send(frames, true) == Definitions::SocketStatusType::SENT);
    routerSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Router and dealer exchange a message with the routing id of the dealer",
                 "[Socket][testRouterDealer]")
{
    // open a router and a dealer with a routing id of its own
    SocketOptions::SocketOptions dealerOptions;
    dealerOptions.routingId = {'d', '1'};
    Socket::Socket routerSocket(*context, Definitions::SocketType::ROUTER, "router");
    Socket::Socket dealerSocket(*context, Definitions::SocketType::DEALER, "dealer");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    REQUIRE(routerSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(dealerSocket.open(dealerOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(routerSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(dealerSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // the router sees the routing id in front of the payload
    std::vector<zmq::message_t> frames = getFrames({"request"});
    REQUIRE(sendMessage(dealerSocket, frames));
    REQUIRE(receiveMessage(routerSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"d1", "request"}));

    // the router answers to the same routing id
    frames = getFrames({"d1", "answer"});
    REQUIRE(sendMessage(routerSocket, frames));
    REQUIRE(receiveMessage(dealerSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"answer"}));
    dealerSocket.close();
    routerSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Request socket that sends twice gets WRONG_STATE",
                 "[Socket][testWrongStateRequest]")
{
    // join a request socket and a reply socket
    Socket::Socket requestSocket(*context, Definitions::SocketType::REQ, "request");
    Socket::Socket replySocket(*context, Definitions::SocketType::REP, "reply");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    REQUIRE(replySocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(requestSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(replySocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(requestSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // the second send of the lock-step pattern is out of order
    std::vector<zmq::message_t> frames = getFrames({"first"});
    REQUIRE(sendMessage(requestSocket, frames));
    frames = getFrames({"second"});
    REQUIRE(requestSocket.send(frames, true) == Definitions::SocketStatusType::WRONG_STATE);
    REQUIRE(requestSocket.getOutgoingMessageCounter() == static_cast<uint64_t>(1));

    // the reply socket may not send before it received
    Socket::Socket anotherReplySocket(*context, Definitions::SocketType::REP, "another");
    REQUIRE(anotherReplySocket.open() == Definitions::SocketStatusType::OPENED);
    frames = getFrames({"unasked"});
    REQUIRE(anotherReplySocket.send(frames, true) == Definitions::SocketStatusType::WRONG_STATE);

    // the lock step still works
    REQUIRE(receiveMessage(replySocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"first"}));
    frames = getFrames({"reply"});
    REQUIRE(sendMessage(replySocket, frames));
    REQUIRE(receiveMessage(requestSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"reply"}));
    anotherReplySocket.close();
    requestSocket.close();
    replySocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Bind and connect errors map to their statuses",
                 "[Socket][testBindConnectFailures]")
{
    // bind an endpoint that no transport knows
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(clientSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->bind("nonsense://endpoint") == Definitions::SocketStatusType::BIND_FAILED);
    REQUIRE(clientSocket->connect("nonsense://endpoint")
            == Definitions::SocketStatusType::CONNECT_FAILED);

    // bind a TCP address that is not an address
    REQUIRE(serverSocket->bind("tcp://not-an-address:1")
            == Definitions::SocketStatusType::BIND_FAILED);
    REQUIRE(clientSocket->connect("tcp://missing-port")
            == Definitions::SocketStatusType::CONNECT_FAILED);

    // bind the same in-process endpoint twice
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    REQUIRE(serverSocket->bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(clientSocket->bind(endpoint) == Definitions::SocketStatusType::BIND_FAILED);
    REQUIRE(clientSocket->getOpened());
}

TEST_CASE_METHOD(TestSocket,
                 "Wildcard TCP bind reports the port that the system picked",
                 "[Socket][testWildcardPort]")
{
    // bind two sockets to the wildcard port
    Socket::Socket firstSocket(*context, Definitions::SocketType::PAIR, "first");
    Socket::Socket secondSocket(*context, Definitions::SocketType::PAIR, "second");
    REQUIRE(firstSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(secondSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(firstSocket.bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    REQUIRE(secondSocket.bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);

    // check that the endpoints name real and different ports
    const std::string firstEndpoint = firstSocket.getLastEndpoint();
    const std::string secondEndpoint = secondSocket.getLastEndpoint();
    REQUIRE(Endpoint::isTcpEndpoint(firstEndpoint));
    REQUIRE(Endpoint::isTcpEndpoint(secondEndpoint));
    REQUIRE(firstEndpoint.find('*') == std::string::npos);
    REQUIRE(firstEndpoint.rfind("tcp://127.0.0.1:", 0) == static_cast<size_t>(0));
    REQUIRE_FALSE(firstEndpoint == secondEndpoint);
    firstSocket.close();
    secondSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Two sockets exchange a message over TCP in both directions",
                 "[Socket][testTcpExchange]")
{
    // join the sockets over a wildcard port
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(clientSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    REQUIRE(clientSocket->connect(serverSocket->getLastEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(clientSocket->getLastEndpoint() == serverSocket->getLastEndpoint());

    // exchange the messages
    std::vector<zmq::message_t> frames = getFrames({"over", "tcp"});
    REQUIRE(sendMessage(*clientSocket, frames));
    REQUIRE(receiveMessage(*serverSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"over", "tcp"}));
    frames = getFrames({"back"});
    REQUIRE(sendMessage(*serverSocket, frames));
    REQUIRE(receiveMessage(*clientSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"back"}));
}

TEST_CASE_METHOD(TestSocket,
                 "Connection properties of a frame come from libzmq or are empty",
                 "[Socket][testMessageProperty]")
{
    // receive a frame over TCP
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(clientSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    REQUIRE(clientSocket->connect(serverSocket->getLastEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    std::vector<zmq::message_t> frames = getFrames({"data"});
    REQUIRE(sendMessage(*clientSocket, frames));
    REQUIRE(receiveMessage(*serverSocket, frames));
    REQUIRE(frames.size() == static_cast<size_t>(1));

    // read the properties
    REQUIRE(Socket::getMessageProperty(frames.at(0), "Socket-Type") == "PAIR");
    REQUIRE(Socket::getMessageProperty(frames.at(0), Definitions::USER_ID_PROPERTY).empty());
    REQUIRE(Socket::getMessageProperty(frames.at(0), "No-Such-Property").empty());
    REQUIRE(Socket::getMessageProperty(frames.at(0), "").empty());
}

TEST_CASE_METHOD(TestSocket,
                 "Frame that did not come over a connection has no properties",
                 "[Socket][testMessagePropertyOfLocalFrame]")
{
    // check a frame that was never sent
    const zmq::message_t frame("local", 5);
    REQUIRE(Socket::getMessageProperty(frame, "Socket-Type").empty());
    REQUIRE(Socket::getMessageProperty(frame, Definitions::USER_ID_PROPERTY).empty());
}

TEST_CASE_METHOD(TestSocket,
                 "Unbind and disconnect release their endpoints",
                 "[Socket][testUnbindDisconnect]")
{
    // bind and connect over TCP
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(clientSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    const std::string endpoint = serverSocket->getLastEndpoint();
    REQUIRE(clientSocket->connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // disconnect, an endpoint that was not connected is refused
    REQUIRE(clientSocket->disconnect(endpoint) == Definitions::SocketStatusType::OPENED);
    REQUIRE(clientSocket->disconnect(endpoint) == Definitions::SocketStatusType::CONNECT_FAILED);

    // unbind, an endpoint that was not bound is refused
    REQUIRE(serverSocket->unbind(endpoint) == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->unbind(endpoint) == Definitions::SocketStatusType::BIND_FAILED);
    REQUIRE(serverSocket->getOpened());
    REQUIRE(clientSocket->getOpened());
}

TEST_CASE_METHOD(TestSocket,
                 "Subscriber receives only the messages that match its prefix",
                 "[Socket][testSubscribe]")
{
    // join a publisher that sees the subscriptions and a subscriber
    Socket::Socket publisherSocket(*context, Definitions::SocketType::XPUB, "publisher");
    Socket::Socket subscriberSocket(*context, Definitions::SocketType::SUB, "subscriber");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    REQUIRE(publisherSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(subscriberSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(publisherSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(subscriberSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // subscribe and wait until the publisher saw the subscription
    REQUIRE(subscriberSocket.subscribe("A") == Definitions::SocketStatusType::OPENED);
    std::vector<zmq::message_t> frames;
    REQUIRE(receiveMessage(publisherSocket, frames));
    REQUIRE(frames.size() == static_cast<size_t>(1));
    REQUIRE(frames.at(0).size() == static_cast<size_t>(2));
    REQUIRE(frames.at(0).to_string()
            == std::string("\x01"
                           "A",
                           2));

    // publish a message that does not match, then one that does
    frames = getFrames({"B-first"});
    REQUIRE(publisherSocket.send(frames, true) == Definitions::SocketStatusType::SENT);
    frames = getFrames({"A-second", "part"});
    REQUIRE(publisherSocket.send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(receiveMessage(subscriberSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"A-second", "part"}));
    REQUIRE(subscriberSocket.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);

    // unsubscribe and wait until the publisher saw it
    REQUIRE(subscriberSocket.unsubscribe("A") == Definitions::SocketStatusType::OPENED);
    REQUIRE(receiveMessage(publisherSocket, frames));
    REQUIRE(frames.at(0).to_string()
            == std::string("\x00"
                           "A",
                           2));
    frames = getFrames({"A-third"});
    REQUIRE(publisherSocket.send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(subscriberSocket.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
    subscriberSocket.close();
    publisherSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Empty prefix subscribes to every message",
                 "[Socket][testSubscribeEverything]")
{
    // join a publisher and a subscriber of every message
    Socket::Socket publisherSocket(*context, Definitions::SocketType::XPUB, "publisher");
    Socket::Socket subscriberSocket(*context, Definitions::SocketType::SUB, "subscriber");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    REQUIRE(publisherSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(subscriberSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(publisherSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(subscriberSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(subscriberSocket.subscribe("") == Definitions::SocketStatusType::OPENED);

    // the publisher sees a subscription of one byte
    std::vector<zmq::message_t> frames;
    REQUIRE(receiveMessage(publisherSocket, frames));
    REQUIRE(frames.at(0).size() == static_cast<size_t>(1));

    // any message passes
    frames = getFrames({"anything"});
    REQUIRE(publisherSocket.send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(receiveMessage(subscriberSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"anything"}));
    subscriberSocket.close();
    publisherSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Subscription on a socket that is no subscriber is refused",
                 "[Socket][testSubscribeOnPublisher]")
{
    // subscribe on a PUB socket
    Socket::Socket publisherSocket(*context, Definitions::SocketType::PUB, "publisher");
    REQUIRE(publisherSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(publisherSocket.subscribe("A") == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE(publisherSocket.unsubscribe("A") == Definitions::SocketStatusType::OPTION_FAILED);
    publisherSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Default options come from Settings and the linger is never infinite",
                 "[Socket][testDefaultOptions]")
{
    // open the socket with the default options
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    void *handle = serverSocket->getHandle();
    REQUIRE_FALSE(handle == nullptr);

    // check the values that libzmq holds
    REQUIRE(getIntegerOption(handle, ZMQ_LINGER)
            == static_cast<int>(Settings::SOCKET_LINGER_TIMEOUT_MSEC.count()));
    REQUIRE_FALSE(getIntegerOption(handle, ZMQ_LINGER) == -1);
    REQUIRE(getIntegerOption(handle, ZMQ_SNDHWM) == Settings::SEND_HIGH_WATER_MARK);
    REQUIRE(getIntegerOption(handle, ZMQ_RCVHWM) == Settings::RECEIVE_HIGH_WATER_MARK);
    REQUIRE(getInt64Option(handle, ZMQ_MAXMSGSIZE)
            == static_cast<int64_t>(Settings::MaximumMessageSize));
    REQUIRE(getIntegerOption(handle, ZMQ_HEARTBEAT_IVL)
            == static_cast<int>(Settings::HEARTBEAT_PERIOD_MSEC.count()));
    REQUIRE(getIntegerOption(handle, ZMQ_HEARTBEAT_TIMEOUT)
            == static_cast<int>(Settings::HEARTBEAT_TIMEOUT_MSEC.count()));
    REQUIRE(getIntegerOption(handle, ZMQ_HANDSHAKE_IVL)
            == static_cast<int>(Settings::HANDSHAKE_TIMEOUT_MSEC.count()));
    REQUIRE(getIntegerOption(handle, ZMQ_RECONNECT_IVL)
            == static_cast<int>(Settings::RECONNECT_PERIOD_MSEC.count()));
    REQUIRE(getIntegerOption(handle, ZMQ_RECONNECT_IVL_MAX)
            == static_cast<int>(Settings::RECONNECT_MAXIMUM_PERIOD_MSEC.count()));
    REQUIRE(getIntegerOption(handle, ZMQ_IMMEDIATE) == 0);
    REQUIRE(getIntegerOption(handle, ZMQ_IPV6) == 0);
    REQUIRE(getIntegerOption(handle, ZMQ_MECHANISM) == ZMQ_NULL);

    // the keepalive stays with the system while it is off
    REQUIRE(getIntegerOption(handle, ZMQ_TCP_KEEPALIVE) == -1);
    REQUIRE(getIntegerOption(handle, ZMQ_TCP_KEEPALIVE_IDLE) == -1);
}

TEST_CASE_METHOD(TestSocket,
                 "Keepalive periods round up to whole seconds",
                 "[Socket][testKeepaliveRounding]")
{
    // set periods that are no whole seconds
    SocketOptions::SocketOptions socketOptions;
    socketOptions.tcpKeepalive = true;
    socketOptions.tcpKeepaliveIdlePeriod = 1500ms;
    socketOptions.tcpKeepaliveIntervalPeriod = 1ms;
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);

    // check the seconds that libzmq holds
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_TCP_KEEPALIVE_IDLE) == 2);
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_TCP_KEEPALIVE_INTVL) == 1);
}

TEST_CASE_METHOD(TestSocket,
                 "Keepalive values that are not positive are refused while the keepalive is on",
                 "[Socket][testKeepaliveInvalid]")
{
    // a zero idle period is refused
    SocketOptions::SocketOptions socketOptions;
    socketOptions.tcpKeepalive = true;
    socketOptions.tcpKeepaliveIdlePeriod = 0ms;
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(serverSocket->getOpened());

    // a negative interval is refused
    socketOptions = SocketOptions::SocketOptions();
    socketOptions.tcpKeepalive = true;
    socketOptions.tcpKeepaliveIntervalPeriod = -1ms;
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);

    // a zero probe count is refused
    socketOptions = SocketOptions::SocketOptions();
    socketOptions.tcpKeepalive = true;
    socketOptions.tcpKeepaliveCount = 0;
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(serverSocket->getOpened());

    // the same values are ignored while the keepalive is off
    socketOptions.tcpKeepalive = false;
    socketOptions.tcpKeepaliveIdlePeriod = 0ms;
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_TCP_KEEPALIVE) == -1);
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_TCP_KEEPALIVE_CNT) == -1);
}

TEST_CASE_METHOD(TestSocket,
                 "Every generic option reads back as it was set",
                 "[Socket][testOptionsReadBack]")
{
    // set every option of a router to a value that differs from its default
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = 250ms;
    socketOptions.sendHighWaterMark = 11;
    socketOptions.receiveHighWaterMark = 22;
    socketOptions.maximumMessageSize = 4096;
    socketOptions.routingId = {0x01, 0x02, 0x03};
    socketOptions.immediate = true;
    socketOptions.routerMandatory = true;
    socketOptions.routerHandover = true;
    socketOptions.probeRouter = true;
    socketOptions.heartbeatPeriod = 400ms;
    socketOptions.heartbeatTimeout = 1200ms;
    socketOptions.heartbeatTimeToLive = 2000ms;
    socketOptions.handshakeTimeout = 2500ms;
    socketOptions.reconnectPeriod = 150ms;
    socketOptions.reconnectMaximumPeriod = 3000ms;
    socketOptions.tcpKeepalive = true;
    socketOptions.ipv6 = true;
    socketOptions.tcpKeepaliveIdlePeriod = 30000ms;
    socketOptions.tcpKeepaliveIntervalPeriod = 5000ms;
    socketOptions.tcpKeepaliveCount = 4;
    Socket::Socket routerSocket(*context, Definitions::SocketType::ROUTER, "router");
    REQUIRE(routerSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);

    // read them back from libzmq
    void *handle = routerSocket.getHandle();
    REQUIRE_FALSE(handle == nullptr);
    REQUIRE(getIntegerOption(handle, ZMQ_LINGER) == 250);
    REQUIRE(getIntegerOption(handle, ZMQ_SNDHWM) == 11);
    REQUIRE(getIntegerOption(handle, ZMQ_RCVHWM) == 22);
    REQUIRE(getInt64Option(handle, ZMQ_MAXMSGSIZE) == static_cast<int64_t>(4096));
    REQUIRE(getTextOption(handle, ZMQ_ROUTING_ID) == "\x01\x02\x03");
    REQUIRE(getIntegerOption(handle, ZMQ_IMMEDIATE) == 1);
    REQUIRE(getIntegerOption(handle, ZMQ_HEARTBEAT_IVL) == 400);
    REQUIRE(getIntegerOption(handle, ZMQ_HEARTBEAT_TIMEOUT) == 1200);
    REQUIRE(getIntegerOption(handle, ZMQ_HEARTBEAT_TTL) == 2000);
    REQUIRE(getIntegerOption(handle, ZMQ_HANDSHAKE_IVL) == 2500);
    REQUIRE(getIntegerOption(handle, ZMQ_RECONNECT_IVL) == 150);
    REQUIRE(getIntegerOption(handle, ZMQ_RECONNECT_IVL_MAX) == 3000);
    REQUIRE(getIntegerOption(handle, ZMQ_TCP_KEEPALIVE) == 1);
    REQUIRE(getIntegerOption(handle, ZMQ_IPV6) == 1);
    REQUIRE(getIntegerOption(handle, ZMQ_TCP_KEEPALIVE_IDLE) == 30);
    REQUIRE(getIntegerOption(handle, ZMQ_TCP_KEEPALIVE_INTVL) == 5);
    REQUIRE(getIntegerOption(handle, ZMQ_TCP_KEEPALIVE_CNT) == 4);
    routerSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Options of subscribers read back as they were set",
                 "[Socket][testSubscriberOptions]")
{
    // set the options that a subscriber knows
    SocketOptions::SocketOptions socketOptions;
    socketOptions.conflate = true;
    socketOptions.invertMatching = true;
    Socket::Socket subscriberSocket(*context, Definitions::SocketType::SUB, "subscriber");
    REQUIRE(subscriberSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);

    // read them back
    REQUIRE(getIntegerOption(subscriberSocket.getHandle(), ZMQ_CONFLATE) == 1);
    REQUIRE(getIntegerOption(subscriberSocket.getHandle(), ZMQ_INVERT_MATCHING) == 1);
    subscriberSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Options of publishers are accepted by an XPUB socket",
                 "[Socket][testPublisherOptions]")
{
    // set the stable xpub options of SocketOptions
    SocketOptions::SocketOptions socketOptions;
    socketOptions.xpubVerbose = true;
    socketOptions.xpubManual = true;
    socketOptions.xpubNodrop = true;
    socketOptions.xpubWelcomeMessage = {'h', 'i'};
    Socket::Socket publisherSocket(*context, Definitions::SocketType::XPUB, "publisher");
    REQUIRE(publisherSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(publisherSocket.getOpened());
    publisherSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Verbose XPUB sees a repeated subscription that the plain one hides",
                 "[Socket][testXpubVerbose]")
{
    // open a verbose publisher and two subscribers of the same prefix
    SocketOptions::SocketOptions socketOptions;
    socketOptions.xpubVerbose = true;
    Socket::Socket publisherSocket(*context, Definitions::SocketType::XPUB, "publisher");
    Socket::Socket firstSocket(*context, Definitions::SocketType::SUB, "first");
    Socket::Socket secondSocket(*context, Definitions::SocketType::SUB, "second");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    REQUIRE(publisherSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(firstSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(secondSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(publisherSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(firstSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(secondSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // both subscriptions reach the publisher
    REQUIRE(firstSocket.subscribe("T") == Definitions::SocketStatusType::OPENED);
    std::vector<zmq::message_t> frames;
    REQUIRE(receiveMessage(publisherSocket, frames));
    REQUIRE(secondSocket.subscribe("T") == Definitions::SocketStatusType::OPENED);
    REQUIRE(receiveMessage(publisherSocket, frames));
    REQUIRE(frames.at(0).to_string()
            == std::string("\x01"
                           "T",
                           2));
    secondSocket.close();
    firstSocket.close();
    publisherSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Welcome message of an XPUB reaches a subscriber of the welcome text",
                 "[Socket][testXpubWelcomeMessage]")
{
    // open a publisher with a welcome message and a subscriber of its prefix
    const std::string welcomeText = "welcome";
    SocketOptions::SocketOptions socketOptions;
    socketOptions.xpubWelcomeMessage.assign(welcomeText.cbegin(), welcomeText.cend());
    Socket::Socket publisherSocket(*context, Definitions::SocketType::XPUB, "publisher");
    Socket::Socket subscriberSocket(*context, Definitions::SocketType::SUB, "subscriber");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    REQUIRE(publisherSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(subscriberSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(subscriberSocket.subscribe(welcomeText) == Definitions::SocketStatusType::OPENED);
    REQUIRE(publisherSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(subscriberSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // the publisher attaches the subscriber when it handles the subscription, and greets it then
    std::vector<zmq::message_t> frames;
    REQUIRE(receiveMessage(publisherSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"\x01" + welcomeText}));
    REQUIRE(receiveMessage(subscriberSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({welcomeText}));
    subscriberSocket.close();
    publisherSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Manual XPUB applies a subscription only when it subscribes itself",
                 "[Socket][testXpubManual]")
{
    // open a manual publisher and a subscriber
    SocketOptions::SocketOptions socketOptions;
    socketOptions.xpubManual = true;
    Socket::Socket publisherSocket(*context, Definitions::SocketType::XPUB, "publisher");
    Socket::Socket subscriberSocket(*context, Definitions::SocketType::SUB, "subscriber");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    REQUIRE(publisherSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(subscriberSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(publisherSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(subscriberSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // the subscription reaches the publisher, which applies it for the subscriber by hand
    REQUIRE(subscriberSocket.subscribe("T") == Definitions::SocketStatusType::OPENED);
    std::vector<zmq::message_t> frames;
    REQUIRE(receiveMessage(publisherSocket, frames));
    REQUIRE(publisherSocket.subscribe("T") == Definitions::SocketStatusType::OPENED);

    // a message of the prefix reaches the subscriber
    frames = getFrames({"T data"});
    REQUIRE(sendMessage(publisherSocket, frames));
    REQUIRE(receiveMessage(subscriberSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"T data"}));

    // an XPUB that is not manual refuses to subscribe itself
    Socket::Socket plainPublisherSocket(*context, Definitions::SocketType::XPUB, "plain publisher");
    REQUIRE(plainPublisherSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(plainPublisherSocket.subscribe("T") == Definitions::SocketStatusType::OPTION_FAILED);
    plainPublisherSocket.close();
    subscriberSocket.close();
    publisherSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Probing dealer announces itself to the router with an empty message",
                 "[Socket][testProbeRouter]")
{
    // connect a probing dealer to a router
    const std::vector<uint8_t> routingId = {'p', 'r', 'o', 'b', 'e'};
    SocketOptions::SocketOptions socketOptions;
    socketOptions.probeRouter = true;
    socketOptions.routingId = routingId;
    Socket::Socket routerSocket(*context, Definitions::SocketType::ROUTER, "router");
    Socket::Socket dealerSocket(*context, Definitions::SocketType::DEALER, "dealer");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    REQUIRE(routerSocket.open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(dealerSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(routerSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(dealerSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

    // the router learns the routing id before the dealer sent anything of its own
    std::vector<zmq::message_t> frames;
    REQUIRE(receiveMessage(routerSocket, frames));
    REQUIRE(frames.size() == static_cast<size_t>(2));
    REQUIRE(frames.at(0).to_string() == std::string(routingId.cbegin(), routingId.cend()));
    REQUIRE(frames.at(1).size() == static_cast<size_t>(0));
    dealerSocket.close();
    routerSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Router with the handover option gives a routing id to its newest peer",
                 "[Socket][testRouterHandover]")
{
    // connect a dealer with a fixed routing id to a router with handover
    const std::vector<uint8_t> routingId = {'p', 'e', 'e', 'r'};
    const std::string routingIdText(routingId.cbegin(), routingId.cend());
    SocketOptions::SocketOptions routerOptions;
    routerOptions.routerHandover = true;
    SocketOptions::SocketOptions dealerOptions;
    dealerOptions.routingId = routingId;
    Socket::Socket routerSocket(*context, Definitions::SocketType::ROUTER, "router");
    Socket::Socket firstSocket(*context, Definitions::SocketType::DEALER, "first");
    Socket::Socket secondSocket(*context, Definitions::SocketType::DEALER, "second");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    REQUIRE(routerSocket.open(routerOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(firstSocket.open(dealerOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(routerSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(firstSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    std::vector<zmq::message_t> frames = getFrames({"from first"});
    REQUIRE(sendMessage(firstSocket, frames));
    REQUIRE(receiveMessage(routerSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({routingIdText, "from first"}));

    // a second dealer of the same routing id takes it over, a router without handover ignores it
    REQUIRE(secondSocket.open(dealerOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(secondSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    frames = getFrames({"from second"});
    REQUIRE(sendMessage(secondSocket, frames));
    REQUIRE(receiveMessage(routerSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({routingIdText, "from second"}));

    // the router reaches the second dealer under the routing id
    frames = getFrames({routingIdText, "to second"});
    REQUIRE(sendMessage(routerSocket, frames));
    REQUIRE(receiveMessage(secondSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"to second"}));
    secondSocket.close();
    firstSocket.close();
    routerSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Option that the socket type does not know is OPTION_FAILED",
                 "[Socket][testOptionOfWrongType]")
{
    // a dealer has no router mandatory option
    SocketOptions::SocketOptions socketOptions;
    socketOptions.routerMandatory = true;
    Socket::Socket dealerSocket(*context, Definitions::SocketType::DEALER, "dealer");
    REQUIRE(dealerSocket.open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(dealerSocket.getOpened());
    REQUIRE(dealerSocket.getHandle() == nullptr);

    // the failed open gave its place back and the next open works
    REQUIRE(dealerSocket.open() == Definitions::SocketStatusType::OPENED);
    dealerSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Negative linger and negative or too long timeouts are refused",
                 "[Socket][testInvalidTimeouts]")
{
    // an infinite linger is refused
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = -1ms;
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(serverSocket->getOpened());

    // a negative heartbeat period is refused
    socketOptions = SocketOptions::SocketOptions();
    socketOptions.heartbeatPeriod = -5ms;
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);

    // a timeout above the integer range is refused
    socketOptions = SocketOptions::SocketOptions();
    socketOptions.handshakeTimeout = std::chrono::hours(24 * 365);
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(serverSocket->getOpened());
}

TEST_CASE_METHOD(TestSocket, "Zero linger is allowed and finite", "[Socket][testZeroLinger]")
{
    // open the socket without linger
    SocketOptions::SocketOptions socketOptions;
    socketOptions.lingerTimeout = 0ms;
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_LINGER) == 0);
}

TEST_CASE_METHOD(TestSocket,
                 "Routing id is set only when it is not empty",
                 "[Socket][testRoutingIdEmpty]")
{
    // open a dealer without a routing id
    Socket::Socket dealerSocket(*context, Definitions::SocketType::DEALER, "dealer");
    REQUIRE(dealerSocket.open() == Definitions::SocketStatusType::OPENED);

    // libzmq has none for it, a connection generates one
    void *handle = dealerSocket.getHandle();
    std::vector<char> routingId(256, '\0');
    size_t routingIdSize = routingId.size();
    REQUIRE(zmq_getsockopt(handle, ZMQ_ROUTING_ID, routingId.data(), &routingIdSize) == 0);
    REQUIRE(routingIdSize == static_cast<size_t>(0));
    dealerSocket.close();
}

TEST_CASE_METHOD(TestSocket,
                 "Maximum message size above the range of the option is refused",
                 "[Socket][testMaximumMessageSizeRange]")
{
    // set a size that no int64 holds
    SocketOptions::SocketOptions socketOptions;
    socketOptions.maximumMessageSize = static_cast<size_t>(INT64_MAX) + static_cast<size_t>(1);
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(serverSocket->getOpened());
}

TEST_CASE_METHOD(TestSocket,
                 "CURVE server and client read back their keys and mechanism",
                 "[Socket][testCurveOptions]")
{
    // create the keys of a server and a client
    std::string serverPublicKey;
    std::string serverSecretKey;
    std::string clientPublicKey;
    std::string clientSecretKey;
    getKeyPair(serverPublicKey, serverSecretKey);
    getKeyPair(clientPublicKey, clientSecretKey);

    // open the server
    SocketOptions::SocketOptions serverOptions;
    serverOptions.mechanismType = Definitions::MechanismType::CURVE;
    serverOptions.curveServer = true;
    serverOptions.curveSecretKey = serverSecretKey;
    serverOptions.zapDomain = "global";
    REQUIRE(serverSocket->open(serverOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_MECHANISM) == ZMQ_CURVE);
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_CURVE_SERVER) == 1);
    REQUIRE(getTextOption(serverSocket->getHandle(), ZMQ_ZAP_DOMAIN) == "global");

    // open the client
    SocketOptions::SocketOptions clientOptions;
    clientOptions.mechanismType = Definitions::MechanismType::CURVE;
    clientOptions.curvePublicKey = clientPublicKey;
    clientOptions.curveSecretKey = clientSecretKey;
    clientOptions.curveServerKey = serverPublicKey;
    REQUIRE(clientSocket->open(clientOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(getIntegerOption(clientSocket->getHandle(), ZMQ_MECHANISM) == ZMQ_CURVE);
    REQUIRE(getIntegerOption(clientSocket->getHandle(), ZMQ_CURVE_SERVER) == 0);
    REQUIRE(getTextOption(clientSocket->getHandle(),
                          ZMQ_CURVE_PUBLICKEY,
                          Definitions::CURVE_KEY_TEXT_SIZE + 1)
            == clientPublicKey);
    REQUIRE(getTextOption(clientSocket->getHandle(),
                          ZMQ_CURVE_SECRETKEY,
                          Definitions::CURVE_KEY_TEXT_SIZE + 1)
            == clientSecretKey);
    REQUIRE(getTextOption(clientSocket->getHandle(),
                          ZMQ_CURVE_SERVERKEY,
                          Definitions::CURVE_KEY_TEXT_SIZE + 1)
            == serverPublicKey);
}

TEST_CASE_METHOD(TestSocket,
                 "CURVE sockets exchange a message over TCP",
                 "[Socket][testCurveExchange]")
{
    // create the keys of a server and a client
    std::string serverPublicKey;
    std::string serverSecretKey;
    std::string clientPublicKey;
    std::string clientSecretKey;
    getKeyPair(serverPublicKey, serverSecretKey);
    getKeyPair(clientPublicKey, clientSecretKey);

    // open the sockets with their keys
    SocketOptions::SocketOptions serverOptions;
    serverOptions.mechanismType = Definitions::MechanismType::CURVE;
    serverOptions.curveServer = true;
    serverOptions.curveSecretKey = serverSecretKey;
    SocketOptions::SocketOptions clientOptions;
    clientOptions.mechanismType = Definitions::MechanismType::CURVE;
    clientOptions.curvePublicKey = clientPublicKey;
    clientOptions.curveSecretKey = clientSecretKey;
    clientOptions.curveServerKey = serverPublicKey;
    REQUIRE(serverSocket->open(serverOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(clientSocket->open(clientOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    REQUIRE(clientSocket->connect(serverSocket->getLastEndpoint())
            == Definitions::SocketStatusType::CONNECTED);

    // exchange the messages after the encrypted handshake
    std::vector<zmq::message_t> frames = getFrames({"secret"});
    REQUIRE(sendMessage(*clientSocket, frames));
    REQUIRE(receiveMessage(*serverSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"secret"}));
    frames = getFrames({"reply"});
    REQUIRE(sendMessage(*serverSocket, frames));
    REQUIRE(receiveMessage(*clientSocket, frames));
    REQUIRE(getTexts(frames) == std::vector<std::string>({"reply"}));
}

TEST_CASE_METHOD(TestSocket,
                 "CURVE options without their keys are refused",
                 "[Socket][testCurveIncomplete]")
{
    // a server needs its secret key
    SocketOptions::SocketOptions socketOptions;
    socketOptions.mechanismType = Definitions::MechanismType::CURVE;
    socketOptions.curveServer = true;
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(serverSocket->getOpened());

    // a client needs its own pair and the key of the server
    std::string publicKey;
    std::string secretKey;
    getKeyPair(publicKey, secretKey);
    socketOptions = SocketOptions::SocketOptions();
    socketOptions.mechanismType = Definitions::MechanismType::CURVE;
    socketOptions.curvePublicKey = publicKey;
    socketOptions.curveSecretKey = secretKey;
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(serverSocket->getOpened());

    // a key that is no Z85 text is refused by libzmq
    socketOptions.curveServerKey = "not a key";
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(serverSocket->getOpened());
}

TEST_CASE_METHOD(TestSocket,
                 "PLAIN sockets read back their mechanism and credentials",
                 "[Socket][testPlain]")
{
    // open a PLAIN server and a PLAIN client
    SocketOptions::SocketOptions serverOptions;
    serverOptions.mechanismType = Definitions::MechanismType::PLAIN;
    serverOptions.plainServer = true;
    SocketOptions::SocketOptions clientOptions;
    clientOptions.mechanismType = Definitions::MechanismType::PLAIN;
    clientOptions.plainUserName = "operator";
    clientOptions.plainPassword = "open-sesame";
    REQUIRE(serverSocket->open(serverOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(clientSocket->open(clientOptions) == Definitions::SocketStatusType::OPENED);

    // read the mechanism and the credentials back
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_MECHANISM) == ZMQ_PLAIN);
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_PLAIN_SERVER) == 1);
    REQUIRE(getIntegerOption(clientSocket->getHandle(), ZMQ_MECHANISM) == ZMQ_PLAIN);
    REQUIRE(getTextOption(clientSocket->getHandle(), ZMQ_PLAIN_USERNAME) == "operator");
    REQUIRE(getTextOption(clientSocket->getHandle(), ZMQ_PLAIN_PASSWORD) == "open-sesame");
}

TEST_CASE_METHOD(TestSocket,
                 "PLAIN client without both credentials is refused",
                 "[Socket][testPlainIncomplete]")
{
    // a client needs a user name and a password
    SocketOptions::SocketOptions socketOptions;
    socketOptions.mechanismType = Definitions::MechanismType::PLAIN;
    socketOptions.plainUserName = "operator";
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    socketOptions.plainUserName = "";
    socketOptions.plainPassword = "open-sesame";
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(serverSocket->getOpened());
}

TEST_CASE_METHOD(TestSocket,
                 "Security fields of another mechanism are ignored",
                 "[Socket][testSecurityFieldsIgnored]")
{
    // fill the CURVE and PLAIN fields but choose no mechanism
    std::string publicKey;
    std::string secretKey;
    getKeyPair(publicKey, secretKey);
    SocketOptions::SocketOptions socketOptions;
    socketOptions.mechanismType = Definitions::MechanismType::NONE;
    socketOptions.curveServer = true;
    socketOptions.curvePublicKey = publicKey;
    socketOptions.curveSecretKey = secretKey;
    socketOptions.curveServerKey = publicKey;
    socketOptions.plainServer = true;
    socketOptions.plainUserName = "operator";
    socketOptions.plainPassword = "open-sesame";
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);

    // the socket stays on the NULL mechanism
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_MECHANISM) == ZMQ_NULL);
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_CURVE_SERVER) == 0);
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_PLAIN_SERVER) == 0);

    // the PLAIN fields do not leak into a CURVE socket either
    socketOptions.mechanismType = Definitions::MechanismType::CURVE;
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_MECHANISM) == ZMQ_CURVE);
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_PLAIN_SERVER) == 0);

    // the server key that a client needs does not turn the CURVE server into a client
    REQUIRE(getIntegerOption(serverSocket->getHandle(), ZMQ_CURVE_SERVER) == 1);
}

TEST_CASE_METHOD(TestSocket,
                 "ZAP domain applies to the NULL mechanism too",
                 "[Socket][testZapDomain]")
{
    // set a domain without a mechanism
    SocketOptions::SocketOptions socketOptions;
    socketOptions.zapDomain = "internal";
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
    REQUIRE(getTextOption(serverSocket->getHandle(), ZMQ_ZAP_DOMAIN) == "internal");
}

TEST_CASE_METHOD(TestSocket,
                 "Mechanism that netcom does not build is refused",
                 "[Socket][testUnsupportedMechanism]")
{
    // open with GSSAPI and with an unknown mechanism
    SocketOptions::SocketOptions socketOptions;
    socketOptions.mechanismType = Definitions::MechanismType::GSSAPI;
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    socketOptions.mechanismType = Definitions::MechanismType::UNKNOWN;
    REQUIRE(serverSocket->open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(serverSocket->getOpened());
}

TEST_CASE_METHOD(TestSocket, "Counters count whole messages only", "[Socket][testCounters]")
{
    // exchange three messages of different shapes
    joinPair();
    std::vector<zmq::message_t> frames = getFrames({"a"});
    REQUIRE(sendMessage(*clientSocket, frames));
    frames = getFrames({"b", "c"});
    REQUIRE(sendMessage(*clientSocket, frames));
    frames = getFrames({"d", "e", "f"});
    REQUIRE(sendMessage(*clientSocket, frames));
    std::vector<zmq::message_t> received;
    REQUIRE(receiveMessage(*serverSocket, received));
    REQUIRE(receiveMessage(*serverSocket, received));
    REQUIRE(receiveMessage(*serverSocket, received));
    REQUIRE(getTexts(received) == std::vector<std::string>({"d", "e", "f"}));

    // check the counters of both ends
    REQUIRE(clientSocket->getOutgoingMessageCounter() == static_cast<uint64_t>(3));
    REQUIRE(clientSocket->getIncomingMessageCounter() == static_cast<uint64_t>(0));
    REQUIRE(serverSocket->getIncomingMessageCounter() == static_cast<uint64_t>(3));
    REQUIRE(serverSocket->getOutgoingMessageCounter() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestSocket,
                 "Socket that another thread opened is closed by the destructor in this thread",
                 "[Socket][testDestructorInOtherThread]")
{
    // open and bind the socket in another thread that ends afterwards
    Definitions::SocketStatusType bindStatus = Definitions::SocketStatusType::UNKNOWN;
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("socket");
    runInThread([this, &bindStatus, &endpoint]() {
        if (serverSocket->open() == Definitions::SocketStatusType::OPENED) {
            bindStatus = serverSocket->bind(endpoint);
        }
    });
    REQUIRE(bindStatus == Definitions::SocketStatusType::BOUND);

    // destroy it here, the context could not end if the destructor left the socket open
    serverSocket.reset(nullptr);
    context.reset(nullptr);
    REQUIRE(serverSocket == nullptr);
}

TEST_CASE_METHOD(TestSocket,
                 "Large message of the size limit crosses TCP",
                 "[Socket][testLargeMessageOverTcp]")
{
    // send a frame of the largest size
    REQUIRE(serverSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(clientSocket->open() == Definitions::SocketStatusType::OPENED);
    REQUIRE(serverSocket->bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    REQUIRE(clientSocket->connect(serverSocket->getLastEndpoint())
            == Definitions::SocketStatusType::CONNECTED);
    const std::string largeText(Settings::MaximumMessageSize, 'q');
    std::vector<zmq::message_t> frames = getFrames({largeText});
    REQUIRE(sendMessage(*clientSocket, frames));
    REQUIRE(receiveMessage(*serverSocket, frames));
    REQUIRE(frames.size() == static_cast<size_t>(1));
    REQUIRE(frames.at(0).size() == Settings::MaximumMessageSize);
}

TEST_CASE_METHOD(TestSocket,
                 "Draft option opens in a draft API build and is refused in a stable build",
                 "[Socket][testDraftOptions]")
{
    // the stable hops apply in every build
    SocketOptions::SocketOptions socketOptions;
    socketOptions.multicastHops = 3;
    Socket::Socket hopsSocket(*context, Definitions::SocketType::PUB, "hops");
    REQUIRE(hopsSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
    int hops = 0;
    size_t hopsSize = sizeof(hops);
    REQUIRE(zmq_getsockopt(hopsSocket.getHandle(), ZMQ_MULTICAST_HOPS, &hops, &hopsSize) == 0);
    REQUIRE(hops == 3);

    // the loop is a draft option, a stable build can not turn it off
    socketOptions.multicastLoop = false;
    Socket::Socket loopSocket(*context, Definitions::SocketType::PUB, "loop");
    const Definitions::SocketStatusType expectedStatusType
        = static_cast<bool>(NETCOM_TEST_EXPECTED_DRAFT)
              ? Definitions::SocketStatusType::OPENED
              : Definitions::SocketStatusType::OPTION_FAILED;
    REQUIRE(loopSocket.open(socketOptions) == expectedStatusType);

    // the presence options of a ROUTER are draft options too, a stable zmq.h does not name their values
    static constexpr int notifyConnect = 1;
    static constexpr int reconnectStopConnectionRefused = 1;
    SocketOptions::SocketOptions presenceOptions;
    presenceOptions.routerNotify = notifyConnect;
    presenceOptions.helloMessage = {'h', 'i'};
    presenceOptions.disconnectMessage = {'b', 'y', 'e'};
    presenceOptions.reconnectStop = reconnectStopConnectionRefused;
    Socket::Socket presenceSocket(*context, Definitions::SocketType::ROUTER, "presence");
    REQUIRE(presenceSocket.open(presenceOptions) == expectedStatusType);

    // the subscription options of an XPUB and an XSUB need the draft API as well
    SocketOptions::SocketOptions publisherOptions;
    publisherOptions.xpubManualLastValue = true;
    publisherOptions.onlyFirstSubscribe = true;
    Socket::Socket publisherSocket(*context, Definitions::SocketType::XPUB, "last-value");
    REQUIRE(publisherSocket.open(publisherOptions) == expectedStatusType);
    SocketOptions::SocketOptions subscriberOptions;
    subscriberOptions.xsubVerboseUnsubscribe = true;
    Socket::Socket subscriberSocket(*context, Definitions::SocketType::XSUB, "verbose-cancels");
    REQUIRE(subscriberSocket.open(subscriberOptions) == expectedStatusType);
}

TEST_CASE_METHOD(
    TestSocket,
    "Draft socket types of udp open in a draft API build and are refused in a stable build",
    "[Socket][testDraftSocketTypes]")
{
    // a stable libzmq 4.3.5 creates them all the same, so netcom refuses them as an unknown socket type
    const Definitions::SocketStatusType expectedStatusType
        = static_cast<bool>(NETCOM_TEST_EXPECTED_DRAFT) ? Definitions::SocketStatusType::OPENED
                                                        : Definitions::SocketStatusType::UNKNOWN;
    Socket::Socket radioSocket(*context, Definitions::SocketType::RADIO, "radio");
    Socket::Socket dishSocket(*context, Definitions::SocketType::DISH, "dish");
    Socket::Socket datagramSocket(*context, Definitions::SocketType::DGRAM, "datagram");
    REQUIRE(radioSocket.open(SocketOptions::SocketOptions()) == expectedStatusType);
    REQUIRE(dishSocket.open(SocketOptions::SocketOptions()) == expectedStatusType);
    REQUIRE(datagramSocket.open(SocketOptions::SocketOptions()) == expectedStatusType);
}
