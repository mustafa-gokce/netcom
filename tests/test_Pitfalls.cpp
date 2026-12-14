#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <future>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.h>
#include <zmq.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../patterns/include/ControlClient.h"
#include "../security/include/AccessPolicy.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/ZapHandler.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

/*
 * Index of the thirty pitfalls of lecture L056 with the test cases that assert them.
 * ZP01 slow joiner: [ApiPubSub][testSlowJoiner].
 * ZP02 empty subscription and byte prefixes: [ApiPubSub][testEmptySubscription], [PublishSubscribe][testPrefixTopics].
 * ZP03 high-water marks drop or block: [ApiPubSub][testDrop], [ApiPipeline][testHighWaterMark].
 * ZP04 linger and loss at exit: [Delivery][testLingerZero], [Socket][testDefaultOptions].
 * ZP05 REQ state machine and the lost reply: [ApiRequestReply][testStateMachine], [ControlServer][testClientStaleResponse].
 * ZP06 routing ids, delimiter and handover: [ApiDealerRouter][testHandover], [ApiMultipart][testRequestEnvelope].
 * ZP07 threads and sockets: [Socket][testWrongThread], [GenericWorker][testSocketOfOtherThread].
 * ZP08 blocking calls and shutdown: [ApiContext][testBlockedReceive], [Context][testShutdownTerminates].
 * ZP09 context destruction order: [ApiContext][testCloseOrder], [Context][testDestructionWithLinger].
 * ZP10 ignored send and receive results: [ApiMessage][testResults], [Socket][testSendWouldBlock].
 * ZP11 message_t copy, move and lifetime: [Pitfalls][testZp11MessageOwnership].
 * ZP12 multipart atomicity and the receive loop: [Socket][testMultipart], [Socket][testReceiveTooManyFrames].
 * ZP13 bind twice and TIME_WAIT: [Socket][testBindConnectFailures], [ApiMonitor][testBindFailed].
 * ZP14 wrong address hangs quietly: [Pitfalls][testZp14QuietWrongAddress].
 * ZP15 inproc needs one context: [ApiTransport][testInprocScope], [ApiTransport][testInprocConnectBeforeBind].
 * ZP16 mismatched socket types: [ApiSocketPairs][testWrongTypeDiagnosis].
 * ZP17 publish and subscribe guarantees: [Delivery][testPublisherWithoutSubscriber], [ApiPubSub][testDrop].
 * ZP18 large messages and memory: [Pitfalls][testZp18LargeMessage].
 * ZP19 Windows and MinGW: [Capability][testIpc], [ApiTransport][testIpc].
 * ZP20 sanitizer noise at shutdown: [Context][testDestructionWithLinger], [ApiContext][testCloseOrder].
 * ZP21 sleeps in tests: [SleepFree][testWaitForFlag], [SleepFree][testSynchronizedStart].
 * ZP22 time-dependent tests: [Reactor][testMockClockTimer], [ApiHeartbeat][testDeadPeerDetected].
 * ZP23: slide, fork is POSIX only, the tests hold no platform code and netcom never forks.
 * ZP24 EINTR: [Poller][testGetPollStatusType].
 * ZP25 deprecated names: [ApiOptions][testDeprecatedNames].
 * ZP26 C API and cppzmq lifetimes mixed: [Pitfalls][testZp26RawHandle].
 * ZP27 endpoint typos: [Pitfalls][testZp27EndpointTypos].
 * ZP28 DNS names on connect: [ApiTransport][testDnsNames].
 * ZP29 ZAP order and domains: [Pitfalls][testZp29NoHandler], [Pitfalls][testZp29EmptyDomain].
 * ZP29 swapped CURVE keys and key text: [Pitfalls][testZp29SwappedKeys], [Pitfalls][testZp29KeyText].
 * ZP30 draft define mismatch: [Capability][testDraft].
 */
class TestPitfalls
{
public:
    /*
     * Pitfalls test fixture.
     */
    TestPitfalls()
        : hostClock()
        , context(nullptr)
        , serverKeys()
        , allowedKeys()
        , strangerKeys()
        , accessPolicy()
    {
        // generate the keys, the policy allows one of the clients
        REQUIRE(CurveKeys::generate(this->serverKeys) == CurveKeys::KeyStatusType::VALID);
        REQUIRE(CurveKeys::generate(this->allowedKeys) == CurveKeys::KeyStatusType::VALID);
        REQUIRE(CurveKeys::generate(this->strangerKeys) == CurveKeys::KeyStatusType::VALID);
        this->accessPolicy.addDomain(this->getDomain());
        this->accessPolicy.allowCurveKey(this->getDomain(), "alice", this->allowedKeys.publicKey);

        // initialize context
        this->context.reset(new Context::Context());
    }
    ~TestPitfalls()
    {
        // close context
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestPitfalls(const TestPitfalls &other) = delete;
    TestPitfalls &operator=(const TestPitfalls &other) = delete;
    TestPitfalls(TestPitfalls &&other) noexcept = delete;
    TestPitfalls &operator=(TestPitfalls &&other) noexcept = delete;

    /*
     * Get the ZAP domain of the secured server and of its policy.
     */
    [[nodiscard]] static std::string getDomain()
    {
        // expose the domain
        return "pitfalls";
    }

    /*
     * Skip a test whose ZAP requests do not fit into the frame count of this build, such as the small-limit build.
     */
    static void skipWithoutZapFrames()
    {
        // a CURVE request has seven frames, the handler gets none of them in a smaller build
        static constexpr size_t zapRequestFrameCount = 7;
        if (Settings::MaximumFrameCount < zapRequestFrameCount) {
            SKIP("The maximum frame count of this build is below the frames of a ZAP request");
        }
    }

    /*
     * Get the options of a socket that drops its unsent messages at once on close.
     */
    [[nodiscard]] static SocketOptions::SocketOptions getQuickOptions()
    {
        // never wait for unsent messages on close, and wait long before a reconnect
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        socketOptions.reconnectPeriod = 5000ms;
        socketOptions.reconnectMaximumPeriod = 5000ms;
        return socketOptions;
    }

    /*
     * Get the options of the CURVE server socket that asks ZAP in the domain of the policy.
     */
    [[nodiscard]] SocketOptions::SocketOptions getCurveServerOptions() const
    {
        // the server holds its secret key
        SocketOptions::SocketOptions socketOptions = this->getQuickOptions();
        socketOptions.mechanismType = Definitions::MechanismType::CURVE;
        socketOptions.curveServer = true;
        socketOptions.curvePublicKey = this->serverKeys.publicKey;
        socketOptions.curveSecretKey = this->serverKeys.secretKey;
        socketOptions.zapDomain = this->getDomain();
        return socketOptions;
    }

    /*
     * Get the options of a CURVE client socket with its own keys and the key that it takes for the key of the server.
     */
    [[nodiscard]] static SocketOptions::SocketOptions getCurveClientOptions(
        const CurveKeyPair::CurveKeyPair &clientKeys, const std::string &serverKey)
    {
        // the client pins one key
        SocketOptions::SocketOptions socketOptions = getQuickOptions();
        socketOptions.mechanismType = Definitions::MechanismType::CURVE;
        socketOptions.curvePublicKey = clientKeys.publicKey;
        socketOptions.curveSecretKey = clientKeys.secretKey;
        socketOptions.curveServerKey = serverKey;
        return socketOptions;
    }

    /*
     * Bind a PULL server to a wildcard endpoint and get the endpoint with the port of the system.
     */
    [[nodiscard]] static std::string bindServer(Socket::Socket &serverSocket,
                                                const SocketOptions::SocketOptions &socketOptions)
    {
        // open and bind
        REQUIRE(serverSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(serverSocket.bind(TestSupport::getWildcardEndpoint())
                == Definitions::SocketStatusType::BOUND);
        return serverSocket.getLastEndpoint();
    }

    /*
     * Open a PUSH client, connect it and queue a message of one frame.
     */
    static void connectAndSend(Socket::Socket &clientSocket,
                               const SocketOptions::SocketOptions &socketOptions,
                               const std::string &endpoint,
                               const std::string &text)
    {
        // open and connect
        REQUIRE(clientSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(clientSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);

        // queue the message, it leaves when the handshake passed
        std::vector<zmq::message_t> frames;
        frames.emplace_back(text.data(), text.size());
        REQUIRE(TestSupport::waitFor([&clientSocket, &frames]() {
            return clientSocket.send(frames, true) == Definitions::SocketStatusType::SENT;
        }));
    }

    /*
     * Wait for a message of the server socket and get its first frame as text and its User-Id.
     */
    static void receiveText(Socket::Socket &serverSocket, std::string &text, std::string &userId)
    {
        // wait for the message
        std::vector<zmq::message_t> frames;
        REQUIRE(TestSupport::waitFor([&serverSocket, &frames]() {
            return serverSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        }));
        REQUIRE(frames.size() == static_cast<size_t>(1));
        text = std::string(frames.at(0).data<char>(), frames.at(0).size());
        userId = Socket::getMessageProperty(frames.at(0), Definitions::USER_ID_PROPERTY);
    }

    /*
     * Watch the failed handshakes of a socket through a monitor socket of the same thread.
     */
    static void startMonitor(Socket::Socket &watchedSocket, Socket::Socket &monitorSocket)
    {
        // report the events of the failed handshakes only
        const std::string endpoint = TestSupport::getUniqueInprocEndpoint("pitfall-monitor");
        const int eventMask = ZMQ_EVENT_HANDSHAKE_FAILED_NO_DETAIL
                              | ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL
                              | ZMQ_EVENT_HANDSHAKE_FAILED_AUTH;
        REQUIRE(zmq_socket_monitor(watchedSocket.getHandle(), endpoint.c_str(), eventMask) == 0);

        // read the events through a PAIR socket
        REQUIRE(monitorSocket.open(getQuickOptions()) == Definitions::SocketStatusType::OPENED);
        REQUIRE(monitorSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    }

    /*
     * Stop the monitor of a socket while the socket that reads its events is still open.
     */
    static void stopMonitor(Socket::Socket &watchedSocket)
    {
        // a running monitor whose reader is gone can block the thread of its next event, often the I/O thread
        REQUIRE(zmq_socket_monitor(watchedSocket.getHandle(), nullptr, 0) == 0);
    }

    /*
     * Wait until the monitor socket reads an event of an id.
     */
    [[nodiscard]] static bool waitForEvent(Socket::Socket &monitorSocket, const uint16_t eventId)
    {
        // read events until the id shows up
        return TestSupport::waitFor([&monitorSocket, eventId]() {
            std::vector<zmq::message_t> frames;
            while (monitorSocket.receive(frames, true) == Definitions::SocketStatusType::RECEIVED) {
                // the first frame holds the id in 16 bits and the value in 32 bits
                uint16_t readEventId = 0;
                if (frames.at(0).size() >= sizeof(readEventId)) {
                    std::memcpy(&readEventId, frames.at(0).data(), sizeof(readEventId));
                }
                if (readEventId == eventId) {
                    return true;
                }
            }
            return false;
        });
    }

protected:
    HostClock::HostClock hostClock;            // clock of the handler and the clients
    std::unique_ptr<Context::Context> context; // context of the sockets
    CurveKeyPair::CurveKeyPair serverKeys;     // keys of the secured server
    CurveKeyPair::CurveKeyPair allowedKeys;    // keys of the client that the policy allows
    CurveKeyPair::CurveKeyPair strangerKeys;   // keys of a client that the policy does not know
    AccessPolicy::AccessPolicy accessPolicy;   // policy of the secured server
};

TEST_CASE_METHOD(
    TestPitfalls,
    "Message is not copyable, a move keeps the bytes and a copy of a text is independent",
    "[Pitfalls][testZp11MessageOwnership]")
{
    // the copy constructor and the copy assignment are deleted, so a frame has one owner
    static_assert(!std::is_copy_constructible<zmq::message_t>::value, "message_t must not copy");
    static_assert(!std::is_copy_assignable<zmq::message_t>::value, "message_t must not copy");
    static_assert(std::is_move_constructible<zmq::message_t>::value, "message_t must move");

    // a frame made from a text holds a copy of its bytes
    std::string text = "original";
    zmq::message_t frame(text.data(), text.size());
    text.assign("changed!");
    REQUIRE(std::string(frame.data<char>(), frame.size()) == "original");

    // a frame in a vector moves with the vector and the bytes stay
    static constexpr size_t frameCapacity = 64;
    const std::string secondText = "second";
    std::vector<zmq::message_t> frames;
    frames.push_back(zmq::message_t(frame.data(), frame.size()));
    frames.emplace_back(secondText.data(), secondText.size());
    frames.reserve(frameCapacity);
    REQUIRE(std::string(frames.at(0).data<char>(), frames.at(0).size()) == "original");
    REQUIRE(std::string(frames.at(1).data<char>(), frames.at(1).size()) == "second");

    // a send hands the bytes of each frame to libzmq and leaves the frames empty, so the bytes are never sent twice
    Socket::Socket pullSocket(*context, Definitions::SocketType::PULL, "puller");
    Socket::Socket pushSocket(*context, Definitions::SocketType::PUSH, "pusher");
    const std::string endpoint = TestSupport::getUniqueInprocEndpoint("zp11");
    REQUIRE(pullSocket.open(getQuickOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(pullSocket.bind(endpoint) == Definitions::SocketStatusType::BOUND);
    REQUIRE(pushSocket.open(getQuickOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(pushSocket.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    REQUIRE(pushSocket.send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(frames.at(0).size() == static_cast<size_t>(0));
    REQUIRE(frames.at(1).size() == static_cast<size_t>(0));

    // the receiver owns the bytes that it got, the sender's memory is not shared
    std::vector<zmq::message_t> receivedFrames;
    REQUIRE(TestSupport::waitFor([&pullSocket, &receivedFrames]() {
        return pullSocket.receive(receivedFrames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(receivedFrames.size() == static_cast<size_t>(2));
    REQUIRE(std::string(receivedFrames.at(0).data<char>(), receivedFrames.at(0).size())
            == "original");
}

TEST_CASE_METHOD(TestPitfalls,
                 "Connect to an address that nobody serves succeeds and the failure stays quiet",
                 "[Pitfalls][testZp14QuietWrongAddress]")
{
    // take a free port and give it back, so nobody serves it
    Socket::Socket bindSocket(*context, Definitions::SocketType::PULL, "binder");
    REQUIRE(bindSocket.open(getQuickOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(bindSocket.bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    const std::string unusedEndpoint = bindSocket.getLastEndpoint();
    REQUIRE(bindSocket.unbind(unusedEndpoint) == Definitions::SocketStatusType::OPENED);
    bindSocket.close();

    // connect says CONNECTED and the send says SENT, the message waits in the queue
    Socket::Socket pushSocket(*context, Definitions::SocketType::PUSH, "pusher");
    REQUIRE(pushSocket.open(getQuickOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(pushSocket.connect(unusedEndpoint) == Definitions::SocketStatusType::CONNECTED);
    const std::string text = "hello";
    std::vector<zmq::message_t> frames;
    frames.emplace_back(text.data(), text.size());
    REQUIRE(pushSocket.send(frames, true) == Definitions::SocketStatusType::SENT);
    REQUIRE(pushSocket.getOutgoingMessageCounter() == static_cast<uint64_t>(1));

    // of these calls none tells, a timeout does: the control client of the library reports TIMED_OUT and never hangs
    static constexpr std::chrono::milliseconds requestTimeout = 100ms;
    ControlClient::ControlClient controlClient(*context, hostClock, "control client");
    REQUIRE(controlClient.open(unusedEndpoint) == Definitions::SocketStatusType::CONNECTED);
    ControlMessages::ControlResponse controlResponse;
    REQUIRE(controlClient.sendControlRequest(ControlMessages::ControlCommandType::STATUS,
                                             controlResponse,
                                             requestTimeout)
            == Definitions::RequestStatusType::TIMED_OUT);
}

TEST_CASE_METHOD(TestPitfalls,
                 "Message above the size limit never arrives and the server goes on",
                 "[Pitfalls][testZp18LargeMessage]")
{
    // a server with the default limit of the build
    Socket::Socket serverSocket(*context, Definitions::SocketType::PULL, "limited server");
    const std::string endpoint = bindServer(serverSocket, getQuickOptions());

    // a client sends one byte more than the limit
    Socket::Socket largeSocket(*context, Definitions::SocketType::PUSH, "large client");
    connectAndSend(largeSocket,
                   getQuickOptions(),
                   endpoint,
                   std::string(Settings::MaximumMessageSize + 1, 'x'));

    // a second client sends a small message, which is the first one that the server receives
    Socket::Socket smallSocket(*context, Definitions::SocketType::PUSH, "small client");
    connectAndSend(smallSocket, getQuickOptions(), endpoint, "small");
    std::string text;
    std::string userId;
    receiveText(serverSocket, text, userId);
    REQUIRE(text == "small");

    // the large message did not follow, the limit applies before the bytes are kept
    std::vector<zmq::message_t> frames;
    REQUIRE(serverSocket.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
}

TEST_CASE_METHOD(TestPitfalls,
                 "Raw handle of a socket is null once the socket closed and for every other thread",
                 "[Pitfalls][testZp26RawHandle]")
{
    // an open socket gives its handle to the thread that owns it
    Socket::Socket pullSocket(*context, Definitions::SocketType::PULL, "puller");
    REQUIRE(pullSocket.open(getQuickOptions()) == Definitions::SocketStatusType::OPENED);
    void *handle = pullSocket.getHandle();
    REQUIRE_FALSE(handle == nullptr);

    // the C API works on it for what the class does not offer
    int socketType = 0;
    size_t socketTypeSize = sizeof(socketType);
    REQUIRE(zmq_getsockopt(handle, ZMQ_TYPE, &socketType, &socketTypeSize) == 0);
    REQUIRE(socketType == ZMQ_PULL);

    // another thread gets null, so it can not close or poll a socket that is not its own
    std::future<bool> otherThreadHandle = std::async(std::launch::async, [&pullSocket]() {
        return pullSocket.getHandle() == nullptr;
    });
    REQUIRE(otherThreadHandle.get());

    // a closed socket gives null, so a second zmq_close on the old handle is never needed
    pullSocket.close();
    REQUIRE(pullSocket.getHandle() == nullptr);
    pullSocket.close();
    REQUIRE(pullSocket.getHandle() == nullptr);
}

TEST_CASE_METHOD(TestPitfalls,
                 "Typos in an endpoint are refused and a name that does not resolve fails to bind",
                 "[Pitfalls][testZp27EndpointTypos]")
{
    // typos of the scheme and the separators are no endpoints
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tpc://127.0.0.1:5555"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp:/127.0.0.1:5555"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://127.0.0.1"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://127.0.0.1:55555x"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://:5555"));
    REQUIRE_FALSE(Endpoint::isTcpEndpoint("tcp://127.0.0.1:70000"));

    // libzmq refuses these three too, and the socket says which call failed
    Socket::Socket bindSocket(*context, Definitions::SocketType::PULL, "binder");
    REQUIRE(bindSocket.open(getQuickOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(bindSocket.bind("tpc://127.0.0.1:5555") == Definitions::SocketStatusType::BIND_FAILED);
    REQUIRE(bindSocket.bind("tcp://127.0.0.1") == Definitions::SocketStatusType::BIND_FAILED);
    REQUIRE(bindSocket.bind("tcp://no-such-computer.invalid:*")
            == Definitions::SocketStatusType::BIND_FAILED);

    // a typo of the scheme fails on connect too
    Socket::Socket connectSocket(*context, Definitions::SocketType::PUSH, "connector");
    REQUIRE(connectSocket.open(getQuickOptions()) == Definitions::SocketStatusType::OPENED);
    REQUIRE(connectSocket.connect("tpc://127.0.0.1:5555")
            == Definitions::SocketStatusType::CONNECT_FAILED);

    // a bind to the IP address works and so does a connect by the name localhost
    REQUIRE(bindSocket.bind(TestSupport::getWildcardEndpoint())
            == Definitions::SocketStatusType::BOUND);
    const std::string boundEndpoint = bindSocket.getLastEndpoint();
    const std::string port = boundEndpoint.substr(boundEndpoint.rfind(':') + 1);
    REQUIRE(connectSocket.connect("tcp://localhost:" + port)
            == Definitions::SocketStatusType::CONNECTED);
}

TEST_CASE_METHOD(
    TestPitfalls,
    "Secured server lets every client that knows its key in until a ZAP handler starts",
    "[Pitfalls][testZp29NoHandler]")
{
    // the server binds before any handler runs, the policy would allow only alice
    skipWithoutZapFrames();
    Socket::Socket serverSocket(*context, Definitions::SocketType::PULL, "secured server");
    const std::string endpoint = bindServer(serverSocket, getCurveServerOptions());

    // a stranger that knows the key of the server gets in, and nobody names it
    Socket::Socket firstSocket(*context, Definitions::SocketType::PUSH, "first stranger");
    connectAndSend(firstSocket,
                   getCurveClientOptions(strangerKeys, serverKeys.publicKey),
                   endpoint,
                   "in");
    std::string text;
    std::string userId = "unset";
    receiveText(serverSocket, text, userId);
    REQUIRE(text == "in");
    REQUIRE(userId.empty());

    // the handler starts and the next stranger is denied at its handshake
    Socket::Socket monitorSocket(*context, Definitions::SocketType::PAIR, "monitor");
    startMonitor(serverSocket, monitorSocket);
    ZapHandler::ZapHandler zapHandler(*context, hostClock, accessPolicy);
    REQUIRE(zapHandler.start());
    Socket::Socket secondSocket(*context, Definitions::SocketType::PUSH, "second stranger");
    connectAndSend(secondSocket,
                   getCurveClientOptions(strangerKeys, serverKeys.publicKey),
                   endpoint,
                   "out");
    REQUIRE(waitForEvent(monitorSocket, ZMQ_EVENT_HANDSHAKE_FAILED_AUTH));
    REQUIRE(zapHandler.getDeniedCount() >= static_cast<uint64_t>(1));
    std::vector<zmq::message_t> frames;
    REQUIRE(serverSocket.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);

    // alice gets in and has her name
    Socket::Socket aliceSocket(*context, Definitions::SocketType::PUSH, "alice");
    connectAndSend(aliceSocket,
                   getCurveClientOptions(allowedKeys, serverKeys.publicKey),
                   endpoint,
                   "alice here");
    receiveText(serverSocket, text, userId);
    REQUIRE(text == "alice here");
    REQUIRE(userId == "alice");
    stopMonitor(serverSocket);
}

TEST_CASE_METHOD(
    TestPitfalls,
    "Client that pins its own key instead of the key of the server fails the handshake",
    "[Pitfalls][testZp29SwappedKeys]")
{
    // the handler runs, the server is secured
    ZapHandler::ZapHandler zapHandler(*context, hostClock, accessPolicy);
    REQUIRE(zapHandler.start());
    Socket::Socket serverSocket(*context, Definitions::SocketType::PULL, "secured server");
    const std::string endpoint = bindServer(serverSocket, getCurveServerOptions());
    Socket::Socket monitorSocket(*context, Definitions::SocketType::PAIR, "monitor");
    startMonitor(serverSocket, monitorSocket);

    // alice pins her own public key as the server key, the server can not open her HELLO
    Socket::Socket swappedSocket(*context, Definitions::SocketType::PUSH, "swapped client");
    connectAndSend(swappedSocket,
                   getCurveClientOptions(allowedKeys, allowedKeys.publicKey),
                   endpoint,
                   "never");
    REQUIRE(waitForEvent(monitorSocket, ZMQ_EVENT_HANDSHAKE_FAILED_PROTOCOL));

    // the handshake failed before ZAP was asked, nobody was decided
    REQUIRE(zapHandler.getAllowedCount() == static_cast<uint64_t>(0));
    REQUIRE(zapHandler.getDeniedCount() == static_cast<uint64_t>(0));
    std::vector<zmq::message_t> frames;
    REQUIRE(serverSocket.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
    stopMonitor(serverSocket);
}

TEST_CASE_METHOD(TestPitfalls,
                 "Key text with a newline or of the wrong length is refused before any connection",
                 "[Pitfalls][testZp29KeyText]")
{
    // a key that was read from a file with its newline has 41 characters
    const std::string keyWithNewline = allowedKeys.publicKey + "\n";
    REQUIRE(CurveKeys::getKeyStatusType(allowedKeys.publicKey) == CurveKeys::KeyStatusType::VALID);
    REQUIRE(CurveKeys::getKeyStatusType(keyWithNewline) == CurveKeys::KeyStatusType::WRONG_SIZE);

    // the 32 bytes of a key are no 40 characters of text
    std::vector<uint8_t> keyBytes;
    REQUIRE(CurveKeys::getZ85Bytes(allowedKeys.publicKey, keyBytes)
            == CurveKeys::KeyStatusType::VALID);
    REQUIRE(keyBytes.size() == Definitions::CURVE_KEY_SIZE);
    const std::string binaryKey(keyBytes.begin(), keyBytes.end());
    REQUIRE(CurveKeys::getKeyStatusType(binaryKey) == CurveKeys::KeyStatusType::WRONG_SIZE);

    // a socket refuses the text with the newline as the server key before it connects
    Socket::Socket clientSocket(*context, Definitions::SocketType::PUSH, "client");
    SocketOptions::SocketOptions socketOptions = getCurveClientOptions(allowedKeys, keyWithNewline);
    REQUIRE(clientSocket.open(socketOptions) == Definitions::SocketStatusType::OPTION_FAILED);
    REQUIRE_FALSE(clientSocket.getOpened());

    // the key of the server as text of 40 characters opens
    socketOptions.curveServerKey = serverKeys.publicKey;
    REQUIRE(clientSocket.open(socketOptions) == Definitions::SocketStatusType::OPENED);
}

TEST_CASE_METHOD(
    TestPitfalls,
    "Secured server without a ZAP domain is still asked and the policy denies the empty domain",
    "[Pitfalls][testZp29EmptyDomain]")
{
    // the handler runs and the server sets no domain
    skipWithoutZapFrames();
    ZapHandler::ZapHandler zapHandler(*context, hostClock, accessPolicy);
    REQUIRE(zapHandler.start());
    SocketOptions::SocketOptions serverOptions = getCurveServerOptions();
    serverOptions.zapDomain.clear();
    Socket::Socket serverSocket(*context, Definitions::SocketType::PULL, "secured server");
    const std::string endpoint = bindServer(serverSocket, serverOptions);

    // a stranger tries to get in
    Socket::Socket clientSocket(*context, Definitions::SocketType::PUSH, "stranger");
    connectAndSend(clientSocket,
                   getCurveClientOptions(strangerKeys, serverKeys.publicKey),
                   endpoint,
                   "hello");
    REQUIRE(TestSupport::waitFor([&zapHandler]() { return zapHandler.getDeniedCount() >= 1; }));
    std::vector<zmq::message_t> frames;
    REQUIRE(serverSocket.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(zapHandler.getAllowedCount() == static_cast<uint64_t>(0));
}
