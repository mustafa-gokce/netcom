#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_all.hpp>

#include <zmq.hpp>
#include <zmq_addon.hpp>

#include "../core/include/Definitions.h"
#include "../core/include/Endpoint.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../security/include/AccessPolicy.h"
#include "../security/include/Crypto.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/ZapHandler.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

/*
 * Get the domain of the secured sockets of the tests.
 */
[[nodiscard]] std::string getTestDomain()
{
    // expose the domain
    return "global";
}

/*
 * Get the name that the policy gives to the allowed client key.
 */
[[nodiscard]] std::string getAllowedKeyName()
{
    // expose the name
    return "alice";
}

/*
 * Get the bytes of a text as a string for a frame, the first characters of a key are not text.
 */
[[nodiscard]] std::string getBinaryKey(const std::string &z85Key)
{
    // decode the key
    std::vector<uint8_t> keyBytes;
    REQUIRE(CurveKeys::getZ85Bytes(z85Key, keyBytes) == CurveKeys::KeyStatusType::VALID);
    return std::string(keyBytes.begin(), keyBytes.end());
}

/*
 * Get the frames of a ZAP request with the credentials of a mechanism.
 */
[[nodiscard]] std::vector<std::string> getRequestTexts(
    const std::string &mechanism,
    const std::vector<std::string> &credentials,
    const std::string &domain = getTestDomain(),
    const std::string &address = std::string(Settings::LOOPBACK_ADDRESS))
{
    // the fixed frames of ZAP 1.0 and then the credentials
    std::vector<std::string> texts = {"1.0", "request-1", domain, address, "", mechanism};
    texts.insert(texts.end(), credentials.begin(), credentials.end());
    return texts;
}

/*
 * Get the frames of a list of texts.
 */
[[nodiscard]] std::vector<zmq::message_t> getFrames(const std::vector<std::string> &texts)
{
    // copy every text into a frame
    std::vector<zmq::message_t> frames;
    std::for_each(texts.cbegin(), texts.cend(), [&frames](const std::string &text) {
        // copy the text
        frames.emplace_back(text.data(), text.size());
    });
    return frames;
}

/*
 * Get the texts of the frames.
 */
[[nodiscard]] std::vector<std::string> getTexts(const std::vector<zmq::message_t> &frames)
{
    // copy every frame into a text
    std::vector<std::string> texts;
    std::for_each(frames.cbegin(), frames.cend(), [&texts](const zmq::message_t &frame) {
        // copy the frame
        texts.emplace_back(frame.data<char>(), frame.size());
    });
    return texts;
}

} // namespace

class TestZapHandler
{
public:
    /*
     * ZAP handler test fixture.
     */
    TestZapHandler()
        : hostClock()
        , context(nullptr)
        , accessPolicy()
        , serverKeys()
        , allowedKeys()
        , strangerKeys()
        , password()
        , passwordHash()
        , zapHandler(nullptr)
        , zapSocket(nullptr)
    {
        // the tests need libsodium for the PLAIN passwords
        REQUIRE(Crypto::initialize());

        // generate the keys and the password, a secret is never a constant of a test
        static constexpr size_t passwordSize = 8;
        REQUIRE(CurveKeys::generate(this->serverKeys) == CurveKeys::KeyStatusType::VALID);
        REQUIRE(CurveKeys::generate(this->allowedKeys) == CurveKeys::KeyStatusType::VALID);
        REQUIRE(CurveKeys::generate(this->strangerKeys) == CurveKeys::KeyStatusType::VALID);
        const std::vector<uint8_t> passwordBytes = Crypto::getRandomBytes(passwordSize);
        REQUIRE(passwordBytes.size() == passwordSize);
        this->password = Utils::getHexText(passwordBytes.data(), passwordBytes.size());
        REQUIRE(Crypto::hashPassword(this->password, this->passwordHash));

        // the policy of the domain allows one key and one PLAIN user
        this->accessPolicy.addDomain(getTestDomain());
        this->accessPolicy.allowCurveKey(getTestDomain(),
                                         getAllowedKeyName(),
                                         this->allowedKeys.publicKey);
        this->accessPolicy.allowPlainUser(getTestDomain(), "bob", this->passwordHash);

        // initialize context and handler
        this->context.reset(new Context::Context());
        this->zapHandler.reset(
            new ZapHandler::ZapHandler(*this->context, this->hostClock, this->accessPolicy));
    }
    ~TestZapHandler()
    {
        // close the sockets and the handler before the context
        this->zapSocket.reset(nullptr);
        this->zapHandler.reset(nullptr);
        this->context.reset(nullptr);
    }

    // delete copy and move operators
    TestZapHandler(const TestZapHandler &other) = delete;
    TestZapHandler &operator=(const TestZapHandler &other) = delete;
    TestZapHandler(TestZapHandler &&other) noexcept = delete;
    TestZapHandler &operator=(TestZapHandler &&other) noexcept = delete;

    /*
     * Skip a test whose requests do not fit into the frame count of this build, such as the small-limit build.
     */
    static void skipWithoutZapFrames()
    {
        // a PLAIN request has the most frames
        static constexpr size_t zapRequestFrameCount = 8;
        if (Settings::MaximumFrameCount < zapRequestFrameCount) {
            SKIP("The maximum frame count of this build is below the frames of a ZAP request");
        }
    }

    /*
     * Start the handler and connect the socket that plays libzmq.
     */
    void startHandler()
    {
        // the requests must fit into the frame count of the build
        this->skipWithoutZapFrames();

        // handler must bind the ZAP endpoint
        REQUIRE(this->zapHandler->start());

        // the REQ socket adds the delimiter that the REP socket of the handler takes away
        this->zapSocket.reset(
            new Socket::Socket(*this->context, Definitions::SocketType::REQ, "zap client"));
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        REQUIRE(this->zapSocket->open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(this->zapSocket->connect(Endpoint::getInprocEndpoint(Definitions::ZAP_ENDPOINT_NAME))
                == Definitions::SocketStatusType::CONNECTED);
    }

    /*
     * Send the texts as a ZAP request and get the texts of the reply.
     */
    [[nodiscard]] std::vector<std::string> ask(const std::vector<std::string> &texts)
    {
        // send the request
        std::vector<zmq::message_t> frames = getFrames(texts);
        REQUIRE(this->zapSocket->send(frames, false) == Definitions::SocketStatusType::SENT);

        // wait for the reply
        std::vector<zmq::message_t> replyFrames;
        REQUIRE(TestSupport::waitFor([this, &replyFrames]() {
            return this->zapSocket->receive(replyFrames, true)
                   == Definitions::SocketStatusType::RECEIVED;
        }));
        return getTexts(replyFrames);
    }

    /*
     * Ask the CURVE request of a key in a domain and get the status code of the reply.
     */
    [[nodiscard]] std::string askCurve(const std::string &z85Key,
                                       const std::string &domain = getTestDomain())
    {
        // the credential of CURVE is the key in binary
        const std::vector<std::string> reply = this->ask(
            getRequestTexts("CURVE", {getBinaryKey(z85Key)}, domain));
        REQUIRE(reply.size() == static_cast<size_t>(6));
        return reply.at(2);
    }

    /*
     * Get the options of the CURVE server socket of a test.
     */
    [[nodiscard]] SocketOptions::SocketOptions getCurveServerOptions(
        const std::string &domain = getTestDomain()) const
    {
        // the server holds its secret key and asks ZAP in its domain
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        socketOptions.mechanismType = Definitions::MechanismType::CURVE;
        socketOptions.curveServer = true;
        socketOptions.curvePublicKey = this->serverKeys.publicKey;
        socketOptions.curveSecretKey = this->serverKeys.secretKey;
        socketOptions.zapDomain = domain;
        return socketOptions;
    }

    /*
     * Get the options of a CURVE client socket that pins the key of the server.
     */
    [[nodiscard]] SocketOptions::SocketOptions getCurveClientOptions(
        const CurveKeyPair::CurveKeyPair &clientKeys) const
    {
        // a denied client waits long before it connects again, so a test counts one denial
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        socketOptions.mechanismType = Definitions::MechanismType::CURVE;
        socketOptions.curvePublicKey = clientKeys.publicKey;
        socketOptions.curveSecretKey = clientKeys.secretKey;
        socketOptions.curveServerKey = this->serverKeys.publicKey;
        socketOptions.reconnectPeriod = 5000ms;
        socketOptions.reconnectMaximumPeriod = 5000ms;
        return socketOptions;
    }

    /*
     * Open a PULL server with the options and bind it to a wildcard endpoint, get the endpoint.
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
     * Open a PUSH client with the options, connect it and queue a message of one frame.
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

protected:
    HostClock::HostClock hostClock;            // clock of the handler
    std::unique_ptr<Context::Context> context; // context of the sockets and of the handler
    AccessPolicy::AccessPolicy accessPolicy;   // policy of the tests
    CurveKeyPair::CurveKeyPair serverKeys;     // keys of the secured server
    CurveKeyPair::CurveKeyPair allowedKeys;    // keys of the client that the policy allows
    CurveKeyPair::CurveKeyPair strangerKeys;   // keys of a client that the policy does not know
    std::string password;                      // password of the PLAIN user, generated at run time
    std::string passwordHash;                  // hash of the password of the PLAIN user
    std::unique_ptr<ZapHandler::ZapHandler> zapHandler; // handler under test
    std::unique_ptr<Socket::Socket> zapSocket;          // REQ socket that plays libzmq
};

TEST_CASE_METHOD(TestZapHandler, "Request of NULL has no credentials", "[ZapHandler][testReadNull]")
{
    // read the frames
    std::string requestId;
    AccessPolicy::ZapRequest zapRequest;
    REQUIRE(
        ZapHandler::readZapRequest(getFrames(getRequestTexts("NULL", {}, "domain-a", "10.0.0.7")),
                                   requestId,
                                   zapRequest));
    REQUIRE(requestId == "request-1");
    REQUIRE(zapRequest.domain == "domain-a");
    REQUIRE(zapRequest.address == "10.0.0.7");
    REQUIRE(zapRequest.mechanismType == Definitions::MechanismType::NONE);
    REQUIRE(zapRequest.clientPublicKey.empty());
    REQUIRE(zapRequest.userName.empty());
    REQUIRE(zapRequest.password.empty());

    // a credential that NULL does not have is refused
    REQUIRE_FALSE(ZapHandler::readZapRequest(getFrames(getRequestTexts("NULL", {"extra"})),
                                             requestId,
                                             zapRequest));
}

TEST_CASE_METHOD(TestZapHandler,
                 "Request of PLAIN has a user name and a password",
                 "[ZapHandler][testReadPlain]")
{
    // read the frames
    std::string requestId;
    AccessPolicy::ZapRequest zapRequest;
    REQUIRE(ZapHandler::readZapRequest(getFrames(getRequestTexts("PLAIN", {"bob", password})),
                                       requestId,
                                       zapRequest));
    REQUIRE(zapRequest.mechanismType == Definitions::MechanismType::PLAIN);
    REQUIRE(zapRequest.userName == "bob");
    REQUIRE(zapRequest.password == password);

    // an empty password is a password of no bytes, not a missing frame
    REQUIRE(ZapHandler::readZapRequest(getFrames(getRequestTexts("PLAIN", {"bob", ""})),
                                       requestId,
                                       zapRequest));
    REQUIRE(zapRequest.password.empty());

    // one credential or three are refused
    REQUIRE_FALSE(ZapHandler::readZapRequest(getFrames(getRequestTexts("PLAIN", {"bob"})),
                                             requestId,
                                             zapRequest));
    REQUIRE_FALSE(ZapHandler::readZapRequest(getFrames(getRequestTexts("PLAIN", {"bob", "a", "b"})),
                                             requestId,
                                             zapRequest));
}

TEST_CASE_METHOD(TestZapHandler,
                 "Request of CURVE has the key in 32 bytes that becomes Z85 text",
                 "[ZapHandler][testReadCurve]")
{
    // read the frames
    std::string requestId;
    AccessPolicy::ZapRequest zapRequest;
    REQUIRE(ZapHandler::readZapRequest(getFrames(
                                           getRequestTexts("CURVE",
                                                           {getBinaryKey(allowedKeys.publicKey)})),
                                       requestId,
                                       zapRequest));
    REQUIRE(zapRequest.mechanismType == Definitions::MechanismType::CURVE);
    REQUIRE(zapRequest.clientPublicKey == allowedKeys.publicKey);
    REQUIRE(zapRequest.clientPublicKey.size() == Definitions::CURVE_KEY_TEXT_SIZE);

    // a key of 31 bytes, 33 bytes or the text of the key is refused
    const std::string binaryKey = getBinaryKey(allowedKeys.publicKey);
    REQUIRE_FALSE(
        ZapHandler::readZapRequest(getFrames(getRequestTexts("CURVE", {binaryKey.substr(1)})),
                                   requestId,
                                   zapRequest));
    REQUIRE_FALSE(ZapHandler::readZapRequest(getFrames(getRequestTexts("CURVE", {binaryKey + "x"})),
                                             requestId,
                                             zapRequest));
    REQUIRE_FALSE(
        ZapHandler::readZapRequest(getFrames(getRequestTexts("CURVE", {allowedKeys.publicKey})),
                                   requestId,
                                   zapRequest));
    REQUIRE_FALSE(
        ZapHandler::readZapRequest(getFrames(getRequestTexts("CURVE", std::vector<std::string>())),
                                   requestId,
                                   zapRequest));
}

TEST_CASE_METHOD(TestZapHandler,
                 "Request that is not ZAP 1.0 is refused and keeps its request id",
                 "[ZapHandler][testReadRefused]")
{
    // a version other than 1.0
    std::string requestId;
    AccessPolicy::ZapRequest zapRequest;
    std::vector<std::string> texts = getRequestTexts("NULL", std::vector<std::string>());
    texts.at(0) = "2.0";
    REQUIRE_FALSE(ZapHandler::readZapRequest(getFrames(texts), requestId, zapRequest));
    REQUIRE(requestId == "request-1");
    REQUIRE(zapRequest.domain.empty());

    // a request without its mechanism frame
    texts = getRequestTexts("NULL", std::vector<std::string>());
    texts.pop_back();
    REQUIRE_FALSE(ZapHandler::readZapRequest(getFrames(texts), requestId, zapRequest));
    REQUIRE(requestId == "request-1");

    // a request that has the version only has no request id
    texts.resize(1);
    REQUIRE_FALSE(ZapHandler::readZapRequest(getFrames(texts), requestId, zapRequest));
    REQUIRE(requestId.empty());

    // no frame at all
    REQUIRE_FALSE(ZapHandler::readZapRequest(std::vector<zmq::message_t>(), requestId, zapRequest));

    // GSSAPI and a mechanism that nobody knows are not served, the case matters
    REQUIRE_FALSE(ZapHandler::readZapRequest(getFrames(getRequestTexts("GSSAPI", {"principal"})),
                                             requestId,
                                             zapRequest));
    REQUIRE_FALSE(
        ZapHandler::readZapRequest(getFrames(getRequestTexts("curve", std::vector<std::string>())),
                                   requestId,
                                   zapRequest));
    REQUIRE_FALSE(ZapHandler::readZapRequest(getFrames(getRequestTexts("TELEPATHY",
                                                                       std::vector<std::string>())),
                                             requestId,
                                             zapRequest));

    // a refused request leaves no half read fields, even after a good one
    REQUIRE(ZapHandler::readZapRequest(getFrames(getRequestTexts("PLAIN", {"bob", password})),
                                       requestId,
                                       zapRequest));
    REQUIRE_FALSE(ZapHandler::readZapRequest(getFrames(getRequestTexts("TELEPATHY",
                                                                       std::vector<std::string>())),
                                             requestId,
                                             zapRequest));
    REQUIRE(zapRequest.userName.empty());
    REQUIRE(zapRequest.mechanismType == Definitions::MechanismType::UNKNOWN);
}

TEST_CASE_METHOD(TestZapHandler,
                 "Reply has the six frames of ZAP 1.0",
                 "[ZapHandler][testReplyFrames]")
{
    // an allowed peer gets its user id
    const std::vector<std::string> allowed = getTexts(
        ZapHandler::getZapReplyFrames("id-7", AccessPolicy::ZapStatusType::SUCCESS, "alice"));
    REQUIRE(allowed.size() == static_cast<size_t>(6));
    REQUIRE(allowed.at(0) == "1.0");
    REQUIRE(allowed.at(1) == "id-7");
    REQUIRE(allowed.at(2) == "200");
    REQUIRE(allowed.at(3) == "OK");
    REQUIRE(allowed.at(4) == "alice");
    REQUIRE(allowed.at(5).empty());

    // a denied peer has no user id
    const std::vector<std::string> denied = getTexts(
        ZapHandler::getZapReplyFrames("id-8", AccessPolicy::ZapStatusType::FAILURE, ""));
    REQUIRE(denied.at(1) == "id-8");
    REQUIRE(denied.at(2) == "400");
    REQUIRE(denied.at(3) == "Access denied");
    REQUIRE(denied.at(4).empty());

    // the other statuses
    REQUIRE(
        getTexts(ZapHandler::getZapReplyFrames("", AccessPolicy::ZapStatusType::INTERNAL_ERROR, ""))
            .at(2)
        == "500");
    REQUIRE(getTexts(
                ZapHandler::getZapReplyFrames("", AccessPolicy::ZapStatusType::TEMPORARY_ERROR, ""))
                .at(2)
            == "300");
    REQUIRE(
        getTexts(ZapHandler::getZapReplyFrames("", AccessPolicy::ZapStatusType::UNKNOWN, "")).at(2)
        == "0");

    // a request id of any bytes is repeated, the empty one too
    REQUIRE(getTexts(ZapHandler::getZapReplyFrames("", AccessPolicy::ZapStatusType::SUCCESS, "x"))
                .at(1)
                .empty());
}

TEST_CASE_METHOD(TestZapHandler,
                 "Handler binds the ZAP endpoint in its thread and a second handler can not",
                 "[ZapHandler][testStartStop]")
{
    // a new handler does nothing yet
    REQUIRE_FALSE(zapHandler->getRunning());
    REQUIRE(zapHandler->getName() == "zap");
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(0));
    REQUIRE(zapHandler->getDeniedCount() == static_cast<uint64_t>(0));
    REQUIRE(zapHandler->getMalformedCount() == static_cast<uint64_t>(0));

    // start binds
    REQUIRE(zapHandler->start());
    REQUIRE(zapHandler->getRunning());

    // the context has one ZAP endpoint, a second handler in it fails to bind and is not running
    {
        ZapHandler::ZapHandler secondHandler(*context, hostClock, accessPolicy);
        REQUIRE_FALSE(secondHandler.start());
        REQUIRE_FALSE(secondHandler.getRunning());
    }
    REQUIRE(zapHandler->getRunning());

    // stop frees the endpoint at once, so the handler starts again right away
    zapHandler->stop();
    REQUIRE_FALSE(zapHandler->getRunning());
    REQUIRE(zapHandler->start());
    REQUIRE(zapHandler->getRunning());
    zapHandler->stop();
    zapHandler->stop();
}

TEST_CASE_METHOD(TestZapHandler,
                 "Destructor of a running handler stops its thread",
                 "[ZapHandler][testDestructor]")
{
    // a handler that is destroyed while it runs frees its endpoint for the next one
    {
        ZapHandler::ZapHandler temporaryHandler(*context, hostClock, accessPolicy);
        REQUIRE(temporaryHandler.start());
    }
    REQUIRE(zapHandler->start());
}

TEST_CASE_METHOD(TestZapHandler,
                 "Allowed key gets 200 and its name as user id",
                 "[ZapHandler][testAllow]")
{
    // ask for the allowed key
    startHandler();
    const std::vector<std::string> reply = ask(
        getRequestTexts("CURVE", {getBinaryKey(allowedKeys.publicKey)}));
    REQUIRE(reply.size() == static_cast<size_t>(6));
    REQUIRE(reply.at(0) == "1.0");
    REQUIRE(reply.at(1) == "request-1");
    REQUIRE(reply.at(2) == "200");
    REQUIRE(reply.at(4) == getAllowedKeyName());
    REQUIRE(reply.at(5).empty());
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(1));
    REQUIRE(zapHandler->getDeniedCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestZapHandler, "Unknown key gets 400 without a user id", "[ZapHandler][testDeny]")
{
    // ask for a key that the policy does not know
    startHandler();
    const std::vector<std::string> reply = ask(
        getRequestTexts("CURVE", {getBinaryKey(strangerKeys.publicKey)}));
    REQUIRE(reply.at(1) == "request-1");
    REQUIRE(reply.at(2) == "400");
    REQUIRE(reply.at(4).empty());
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(0));
    REQUIRE(zapHandler->getDeniedCount() == static_cast<uint64_t>(1));

    // the handler goes on and still allows the right key
    REQUIRE(askCurve(allowedKeys.publicKey) == "200");
}

TEST_CASE_METHOD(TestZapHandler,
                 "Allowed key of an unknown domain gets 400",
                 "[ZapHandler][testUnknownDomain]")
{
    // the key is right but the domain is not one of the policy
    startHandler();
    REQUIRE(askCurve(allowedKeys.publicKey, "elsewhere") == "400");
    REQUIRE(askCurve(allowedKeys.publicKey, "") == "400");
    REQUIRE(askCurve(allowedKeys.publicKey, getTestDomain()) == "200");
    REQUIRE(zapHandler->getDeniedCount() == static_cast<uint64_t>(2));
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestZapHandler,
                 "PLAIN with the right password gets 200 and the user name as user id",
                 "[ZapHandler][testPlainGood]")
{
    // ask with the password of bob
    startHandler();
    const std::vector<std::string> reply = ask(getRequestTexts("PLAIN", {"bob", password}));
    REQUIRE(reply.at(2) == "200");
    REQUIRE(reply.at(4) == "bob");
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestZapHandler,
                 "PLAIN with a wrong password or an unknown user gets 400",
                 "[ZapHandler][testPlainBad]")
{
    // wrong password, a password without its first character, an unknown user and an empty user
    startHandler();
    REQUIRE(ask(getRequestTexts("PLAIN", {"bob", "wrong"})).at(2) == "400");
    REQUIRE(ask(getRequestTexts("PLAIN", {"bob", password.substr(1)})).at(2) == "400");
    REQUIRE(ask(getRequestTexts("PLAIN", {"mallory", password})).at(2) == "400");
    REQUIRE(ask(getRequestTexts("PLAIN", {"", ""})).at(2) == "400");
    REQUIRE(zapHandler->getDeniedCount() == static_cast<uint64_t>(4));
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestZapHandler,
                 "NULL is allowed only where the policy says so",
                 "[ZapHandler][testNull]")
{
    // the policy has no NULL rule
    startHandler();
    REQUIRE(ask(getRequestTexts("NULL", std::vector<std::string>())).at(2) == "400");

    // a reload with a NULL rule in another domain
    AccessPolicy::AccessPolicy reloadedPolicy = accessPolicy;
    reloadedPolicy.addDomain("open");
    reloadedPolicy.allowNull("open");
    zapHandler->reloadAccessPolicy(reloadedPolicy);
    REQUIRE(ask(getRequestTexts("NULL", {}, "open")).at(2) == "200");
    REQUIRE(ask(getRequestTexts("NULL", {}, getTestDomain())).at(2) == "400");
}

TEST_CASE_METHOD(TestZapHandler,
                 "Address lists of the policy decide before the credentials",
                 "[ZapHandler][testAddresses]")
{
    // deny one address and allow only two
    accessPolicy.denyAddress(getTestDomain(), "10.0.0.66");
    accessPolicy.allowAddress(getTestDomain(), std::string(Settings::LOOPBACK_ADDRESS));
    accessPolicy.allowAddress(getTestDomain(), "10.0.0.66");
    zapHandler.reset(new ZapHandler::ZapHandler(*context, hostClock, accessPolicy));
    startHandler();
    const std::vector<std::string> keyCredential = {getBinaryKey(allowedKeys.publicKey)};
    REQUIRE(ask(getRequestTexts("CURVE",
                                keyCredential,
                                getTestDomain(),
                                std::string(Settings::LOOPBACK_ADDRESS)))
                .at(2)
            == "200");
    REQUIRE(ask(getRequestTexts("CURVE", keyCredential, getTestDomain(), "10.0.0.66")).at(2)
            == "400");
    REQUIRE(ask(getRequestTexts("CURVE", keyCredential, getTestDomain(), "10.0.0.67")).at(2)
            == "400");
}

TEST_CASE_METHOD(TestZapHandler,
                 "Malformed requests get 500 with their request id and are counted",
                 "[ZapHandler][testMalformed]")
{
    // a version that is not 1.0
    startHandler();
    std::vector<std::string> texts = getRequestTexts("NULL", std::vector<std::string>());
    texts.at(0) = "2.0";
    std::vector<std::string> reply = ask(texts);
    REQUIRE(reply.size() == static_cast<size_t>(6));
    REQUIRE(reply.at(0) == "1.0");
    REQUIRE(reply.at(1) == "request-1");
    REQUIRE(reply.at(2) == "500");
    REQUIRE(reply.at(4).empty());
    REQUIRE(zapHandler->getMalformedCount() == static_cast<uint64_t>(1));

    // a request of four frames
    texts = getRequestTexts("NULL", std::vector<std::string>());
    texts.resize(4);
    REQUIRE(ask(texts).at(2) == "500");
    REQUIRE(zapHandler->getMalformedCount() == static_cast<uint64_t>(2));

    // one frame only, the REP socket must still answer with an empty request id
    reply = ask({"x"});
    REQUIRE(reply.at(1).empty());
    REQUIRE(reply.at(2) == "500");

    // a CURVE request without its key and a mechanism that is not served
    REQUIRE(ask(getRequestTexts("CURVE", std::vector<std::string>())).at(2) == "500");
    REQUIRE(ask(getRequestTexts("GSSAPI", {"principal"})).at(2) == "500");
    REQUIRE(zapHandler->getMalformedCount() == static_cast<uint64_t>(5));

    // malformed requests are no decisions
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(0));
    REQUIRE(zapHandler->getDeniedCount() == static_cast<uint64_t>(0));

    // the handler goes on
    REQUIRE(askCurve(allowedKeys.publicKey) == "200");
}

TEST_CASE_METHOD(TestZapHandler,
                 "Request above the frame count gets 500 and the handler goes on",
                 "[ZapHandler][testTooManyFrames]")
{
    // a plain libzmq REQ sends one frame more than the frame count of the build
    startHandler();
    zmq::socket_t plainSocket(context->getContext(), zmq::socket_type::req);
    plainSocket.set(zmq::sockopt::linger, 0);
    plainSocket.connect(Endpoint::getInprocEndpoint(Definitions::ZAP_ENDPOINT_NAME));
    std::vector<std::string> texts = getRequestTexts("PLAIN", {"bob", password});
    texts.resize(Settings::MaximumFrameCount + 1, "padding");
    REQUIRE(zmq::send_multipart(plainSocket, getFrames(texts)).has_value());

    // the REP socket of the handler dropped the request and still answers it, without a request id
    std::vector<zmq::message_t> replyFrames;
    REQUIRE(TestSupport::waitFor([&plainSocket, &replyFrames]() {
        return zmq::recv_multipart(plainSocket,
                                   std::back_inserter(replyFrames),
                                   zmq::recv_flags::dontwait)
            .has_value();
    }));
    const std::vector<std::string> reply = getTexts(replyFrames);
    REQUIRE(reply.size() == static_cast<size_t>(6));
    REQUIRE(reply.at(1).empty());
    REQUIRE(reply.at(2) == "500");
    REQUIRE(zapHandler->getMalformedCount() == static_cast<uint64_t>(1));
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(0));
    plainSocket.close();

    // the handler answers the next request
    REQUIRE(askCurve(allowedKeys.publicKey) == "200");
}

TEST_CASE_METHOD(TestZapHandler,
                 "Reload revokes a key for the next request and allows it again",
                 "[ZapHandler][testReload]")
{
    // the key is allowed
    startHandler();
    REQUIRE(askCurve(allowedKeys.publicKey) == "200");

    // revoke it
    AccessPolicy::AccessPolicy revokedPolicy = accessPolicy;
    revokedPolicy.removeCurveKey(getTestDomain(), allowedKeys.publicKey);
    zapHandler->reloadAccessPolicy(revokedPolicy);
    REQUIRE(askCurve(allowedKeys.publicKey) == "400");

    // the caller keeps its own policy, the handler holds a copy
    REQUIRE(revokedPolicy.getCurveKeyCount(getTestDomain()) == static_cast<size_t>(0));
    REQUIRE(accessPolicy.getCurveKeyCount(getTestDomain()) == static_cast<size_t>(1));

    // allow it again together with a new key
    AccessPolicy::AccessPolicy newPolicy = revokedPolicy;
    newPolicy.allowCurveKey(getTestDomain(), "carol", strangerKeys.publicKey);
    newPolicy.allowCurveKey(getTestDomain(), getAllowedKeyName(), allowedKeys.publicKey);
    zapHandler->reloadAccessPolicy(newPolicy);
    REQUIRE(askCurve(allowedKeys.publicKey) == "200");
    REQUIRE(ask(getRequestTexts("CURVE", {getBinaryKey(strangerKeys.publicKey)})).at(4) == "carol");
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(3));
    REQUIRE(zapHandler->getDeniedCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestZapHandler,
                 "Reload before the start is used by the first request",
                 "[ZapHandler][testReloadBeforeStart]")
{
    // an empty policy replaces the one of the constructor
    zapHandler->reloadAccessPolicy(AccessPolicy::AccessPolicy());
    startHandler();
    REQUIRE(askCurve(allowedKeys.publicKey) == "400");
}

TEST_CASE_METHOD(TestZapHandler,
                 "Reload while another thread asks keeps every answer a decision",
                 "[ZapHandler][testReloadWhileAsking]")
{
    // a thread of its own asks with its own socket, the test thread reloads the policy
    startHandler();
    static constexpr size_t askCount = 100;
    const std::vector<std::string> requestTexts = getRequestTexts("CURVE",
                                                                  {getBinaryKey(
                                                                      allowedKeys.publicKey)});
    std::atomic<bool> asking(true);
    std::future<size_t> answers = std::async(std::launch::async, [this, &requestTexts, &asking]() {
        // open the socket in this thread
        Socket::Socket askSocket(*context, Definitions::SocketType::REQ, "asking thread");
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        if (askSocket.open(socketOptions) != Definitions::SocketStatusType::OPENED
            || askSocket.connect(Endpoint::getInprocEndpoint(Definitions::ZAP_ENDPOINT_NAME))
                   != Definitions::SocketStatusType::CONNECTED) {
            asking = false;
            return static_cast<size_t>(0);
        }

        // count the replies of status 200 or 400, a reply that does not come ends the thread
        size_t decisionCount = 0;
        for (size_t index = 0; index < askCount; ++index) {
            std::vector<zmq::message_t> frames = getFrames(requestTexts);
            std::vector<zmq::message_t> replyFrames;
            if (askSocket.send(frames, false) != Definitions::SocketStatusType::SENT
                || !TestSupport::waitFor([&askSocket, &replyFrames]() {
                       return askSocket.receive(replyFrames, true)
                              == Definitions::SocketStatusType::RECEIVED;
                   })) {
                break;
            }
            const std::vector<std::string> reply = getTexts(replyFrames);
            if (reply.at(2) == "200" || reply.at(2) == "400") {
                ++decisionCount;
            }
        }
        asking = false;
        return decisionCount;
    });

    // reload between the requests until the thread is done, the yield lets the handler decide
    AccessPolicy::AccessPolicy revokedPolicy = accessPolicy;
    revokedPolicy.removeCurveKey(getTestDomain(), allowedKeys.publicKey);
    bool revoked = false;
    while (asking) {
        zapHandler->reloadAccessPolicy(revoked ? accessPolicy : revokedPolicy);
        revoked = !revoked;
        std::this_thread::yield();
    }
    REQUIRE(answers.get() == askCount);
    REQUIRE(zapHandler->getAllowedCount() + zapHandler->getDeniedCount() == askCount);
}

TEST_CASE_METHOD(TestZapHandler,
                 "Secured server lets the allowed key in and names it in the User-Id property",
                 "[ZapHandler][testCurveAllowed]")
{
    // the handler starts before the secured socket binds
    startHandler();
    Socket::Socket serverSocket(*context, Definitions::SocketType::PULL, "secured server");
    const std::string endpoint = bindServer(serverSocket, getCurveServerOptions());

    // the allowed client sends a message
    Socket::Socket clientSocket(*context, Definitions::SocketType::PUSH, "allowed client");
    connectAndSend(clientSocket, getCurveClientOptions(allowedKeys), endpoint, "hello");

    // the server receives it, with the name of the key as user id
    std::string text;
    std::string userId;
    receiveText(serverSocket, text, userId);
    REQUIRE(text == "hello");
    REQUIRE(userId == getAllowedKeyName());
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(1));
    REQUIRE(zapHandler->getDeniedCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestZapHandler,
                 "Secured server keeps a client with a key outside the policy out",
                 "[ZapHandler][testCurveDenied]")
{
    // the stranger knows the key of the server but is not in the policy
    startHandler();
    Socket::Socket serverSocket(*context, Definitions::SocketType::PULL, "secured server");
    const std::string endpoint = bindServer(serverSocket, getCurveServerOptions());
    Socket::Socket clientSocket(*context, Definitions::SocketType::PUSH, "stranger client");
    connectAndSend(clientSocket, getCurveClientOptions(strangerKeys), endpoint, "let me in");

    // the handler denies the handshake
    REQUIRE(TestSupport::waitFor([this]() { return zapHandler->getDeniedCount() >= 1; }));
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(0));

    // no message came through
    std::vector<zmq::message_t> frames;
    REQUIRE(serverSocket.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);

    // an allowed client still gets through the same server
    Socket::Socket allowedSocket(*context, Definitions::SocketType::PUSH, "allowed client");
    connectAndSend(allowedSocket, getCurveClientOptions(allowedKeys), endpoint, "hello");
    std::string text;
    std::string userId;
    receiveText(serverSocket, text, userId);
    REQUIRE(text == "hello");
}

TEST_CASE_METHOD(TestZapHandler,
                 "Secured server of an unknown domain lets nobody in",
                 "[ZapHandler][testCurveUnknownDomain]")
{
    // the allowed key does not help in a domain that the policy does not know
    startHandler();
    Socket::Socket serverSocket(*context, Definitions::SocketType::PULL, "secured server");
    const std::string endpoint = bindServer(serverSocket, getCurveServerOptions("elsewhere"));
    Socket::Socket clientSocket(*context, Definitions::SocketType::PUSH, "allowed client");
    connectAndSend(clientSocket, getCurveClientOptions(allowedKeys), endpoint, "hello");
    REQUIRE(TestSupport::waitFor([this]() { return zapHandler->getDeniedCount() >= 1; }));
    std::vector<zmq::message_t> frames;
    REQUIRE(serverSocket.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(0));
}

TEST_CASE_METHOD(TestZapHandler,
                 "Reload revokes a key at its next connection and leaves the open one alone",
                 "[ZapHandler][testCurveRevoked]")
{
    // the allowed client connects and talks
    startHandler();
    Socket::Socket serverSocket(*context, Definitions::SocketType::PULL, "secured server");
    const std::string endpoint = bindServer(serverSocket, getCurveServerOptions());
    Socket::Socket firstSocket(*context, Definitions::SocketType::PUSH, "first client");
    connectAndSend(firstSocket, getCurveClientOptions(allowedKeys), endpoint, "first");
    std::string text;
    std::string userId;
    receiveText(serverSocket, text, userId);
    REQUIRE(text == "first");

    // revoke the key
    AccessPolicy::AccessPolicy revokedPolicy = accessPolicy;
    revokedPolicy.removeCurveKey(getTestDomain(), allowedKeys.publicKey);
    zapHandler->reloadAccessPolicy(revokedPolicy);

    // a new connection with the key is denied
    Socket::Socket secondSocket(*context, Definitions::SocketType::PUSH, "second client");
    connectAndSend(secondSocket, getCurveClientOptions(allowedKeys), endpoint, "second");
    REQUIRE(TestSupport::waitFor([this]() { return zapHandler->getDeniedCount() >= 1; }));
    std::vector<zmq::message_t> frames;
    REQUIRE(serverSocket.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);

    // ZAP decides at the handshake, so the open connection stays until it closes
    std::vector<zmq::message_t> thirdFrames;
    thirdFrames.emplace_back("third", 5);
    REQUIRE(firstSocket.send(thirdFrames, true) == Definitions::SocketStatusType::SENT);
    receiveText(serverSocket, text, userId);
    REQUIRE(text == "third");
}

TEST_CASE_METHOD(TestZapHandler,
                 "Address list of the policy keeps a client of the loopback address out",
                 "[ZapHandler][testCurveAddressDenied]")
{
    // the policy denies the address that the client connects from
    accessPolicy.denyAddress(getTestDomain(), std::string(Settings::LOOPBACK_ADDRESS));
    zapHandler.reset(new ZapHandler::ZapHandler(*context, hostClock, accessPolicy));
    startHandler();
    Socket::Socket serverSocket(*context, Definitions::SocketType::PULL, "secured server");
    const std::string endpoint = bindServer(serverSocket, getCurveServerOptions());
    Socket::Socket clientSocket(*context, Definitions::SocketType::PUSH, "allowed client");
    connectAndSend(clientSocket, getCurveClientOptions(allowedKeys), endpoint, "hello");
    REQUIRE(TestSupport::waitFor([this]() { return zapHandler->getDeniedCount() >= 1; }));
    std::vector<zmq::message_t> frames;
    REQUIRE(serverSocket.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
}

TEST_CASE_METHOD(TestZapHandler,
                 "Secured server with PLAIN lets the right password in and names the user",
                 "[ZapHandler][testPlainEndToEnd]")
{
    // PLAIN server and client
    startHandler();
    SocketOptions::SocketOptions serverOptions;
    serverOptions.lingerTimeout = std::chrono::milliseconds::zero();
    serverOptions.mechanismType = Definitions::MechanismType::PLAIN;
    serverOptions.plainServer = true;
    serverOptions.zapDomain = getTestDomain();
    Socket::Socket serverSocket(*context, Definitions::SocketType::PULL, "plain server");
    const std::string endpoint = bindServer(serverSocket, serverOptions);

    // the right password
    SocketOptions::SocketOptions clientOptions;
    clientOptions.lingerTimeout = std::chrono::milliseconds::zero();
    clientOptions.mechanismType = Definitions::MechanismType::PLAIN;
    clientOptions.plainUserName = "bob";
    clientOptions.plainPassword = password;
    clientOptions.reconnectPeriod = 5000ms;
    clientOptions.reconnectMaximumPeriod = 5000ms;
    Socket::Socket goodSocket(*context, Definitions::SocketType::PUSH, "good client");
    connectAndSend(goodSocket, clientOptions, endpoint, "hello");
    std::string text;
    std::string userId;
    receiveText(serverSocket, text, userId);
    REQUIRE(text == "hello");
    REQUIRE(userId == "bob");

    // the wrong password
    clientOptions.plainPassword = "wrong";
    Socket::Socket badSocket(*context, Definitions::SocketType::PUSH, "bad client");
    connectAndSend(badSocket, clientOptions, endpoint, "let me in");
    REQUIRE(TestSupport::waitFor([this]() { return zapHandler->getDeniedCount() >= 1; }));
    std::vector<zmq::message_t> frames;
    REQUIRE(serverSocket.receive(frames, true) == Definitions::SocketStatusType::WOULD_BLOCK);
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestZapHandler,
                 "Several clients at once get their own user ids",
                 "[ZapHandler][testSeveralClients]")
{
    // two allowed keys with two names
    const CurveKeyPair::CurveKeyPair secondKeys = strangerKeys;
    accessPolicy.allowCurveKey(getTestDomain(), "dave", secondKeys.publicKey);
    zapHandler.reset(new ZapHandler::ZapHandler(*context, hostClock, accessPolicy));
    startHandler();
    Socket::Socket serverSocket(*context, Definitions::SocketType::PULL, "secured server");
    const std::string endpoint = bindServer(serverSocket, getCurveServerOptions());
    Socket::Socket firstSocket(*context, Definitions::SocketType::PUSH, "first client");
    Socket::Socket secondSocket(*context, Definitions::SocketType::PUSH, "second client");
    connectAndSend(firstSocket, getCurveClientOptions(allowedKeys), endpoint, "from alice");
    connectAndSend(secondSocket, getCurveClientOptions(secondKeys), endpoint, "from dave");

    // each message carries the name of its own key
    static constexpr size_t clientCount = 2;
    std::vector<std::string> pairs;
    for (size_t index = 0; index < clientCount; ++index) {
        CAPTURE(index);
        std::string text;
        std::string userId;
        receiveText(serverSocket, text, userId);
        pairs.push_back(text + ":" + userId);
    }
    REQUIRE(((pairs.at(0) == "from alice:alice" && pairs.at(1) == "from dave:dave")
             || (pairs.at(0) == "from dave:dave" && pairs.at(1) == "from alice:alice")));
    REQUIRE(zapHandler->getAllowedCount() == static_cast<uint64_t>(clientCount));
}
