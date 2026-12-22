#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>
#include <zmq.hpp>

#include "../apps/ledger/include/LedgerAccess.h"
#include "../apps/ledger/include/LedgerDatabase.h"
#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/LedgerMessages.h"
#include "../apps/ledger/include/LedgerServer.h"
#include "../apps/ledger/include/Money.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../core/include/Utils.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../security/include/Crypto.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/KeyStore.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Monitor.h"
#include "../transport/include/MonitorHandler.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace std::chrono_literals;
using namespace netcom;

namespace {

class MockMonitorHandler final : public MonitorHandler::MonitorHandler
{
public:
    /*
     * Mock listener of the monitor of a client socket that counts the handshakes and the broken connections.
     */
    MockMonitorHandler()
        : MonitorHandler::MonitorHandler()
        , succeededCount(0)
        , authenticationFailedCount(0)
        , protocolFailedCount(0)
        , disconnectedCount(0)
    {}
    ~MockMonitorHandler() final {}

    // delete copy constructor and copy assignment operator
    MockMonitorHandler(const MockMonitorHandler &) = delete;
    MockMonitorHandler &operator=(const MockMonitorHandler &) = delete;

    // delete move constructor and move assignment operator
    MockMonitorHandler(MockMonitorHandler &&) = delete;
    MockMonitorHandler &operator=(MockMonitorHandler &&) = delete;

public:
    /*
     * Listen for an event of the client socket and count it.
     */
    void onReceivedSocketEvent(const netcom::MonitorHandler::SocketEvent &socketEvent) final
    {
        // count the events of the handshake and of the connection
        switch (socketEvent.socketEventType) {
        case Definitions::SocketEventType::HANDSHAKE_SUCCEEDED: {
            ++this->succeededCount;
            break;
        }
        case Definitions::SocketEventType::HANDSHAKE_FAILED_AUTH: {
            ++this->authenticationFailedCount;
            break;
        }
        case Definitions::SocketEventType::HANDSHAKE_FAILED_PROTOCOL:
        case Definitions::SocketEventType::HANDSHAKE_FAILED_NO_DETAIL: {
            ++this->protocolFailedCount;
            break;
        }
        case Definitions::SocketEventType::DISCONNECTED: {
            ++this->disconnectedCount;
            break;
        }
        case Definitions::SocketEventType::UNKNOWN:
        default: {
            break;
        }
        }
    }

    /*
     * Get the number of handshakes that succeeded.
     */
    [[nodiscard]] uint64_t getSucceededCount() const
    {
        // expose the counter
        return this->succeededCount;
    }

    /*
     * Get the number of handshakes that the server refused for the key.
     */
    [[nodiscard]] uint64_t getAuthenticationFailedCount() const
    {
        // expose the counter
        return this->authenticationFailedCount;
    }

    /*
     * Get the number of handshakes that failed without an answer of ZAP, such as for another security mechanism.
     */
    [[nodiscard]] uint64_t getProtocolFailedCount() const
    {
        // expose the counter
        return this->protocolFailedCount;
    }

    /*
     * Get the number of connections that broke.
     */
    [[nodiscard]] uint64_t getDisconnectedCount() const
    {
        // expose the counter
        return this->disconnectedCount;
    }

private:
    uint64_t succeededCount;            // handshakes that succeeded
    uint64_t authenticationFailedCount; // handshakes refused for the key
    uint64_t protocolFailedCount;       // handshakes that failed without an answer of ZAP
    uint64_t disconnectedCount;         // connections that broke
};

} // namespace

class TestLedgerServer
{
public:
    /*
     * Ledger server test fixture.
     */
    TestLedgerServer()
        : hostClock()
        , databasePath("netcom_test_ledger_server.db")
        , otherDatabasePath("netcom_test_ledger_server_other.db")
        , password("a password of the test")
        , carolAccount("acarol")
        , shardName("shard-0")
        , keyStore(".")
        , keyNames()
        , keyPairs()
        , serverKeyName()
        , clientKeyName()
        , auditorKeyName()
        , context(nullptr)
        , ledgerServer(nullptr)
        , clientContext(nullptr)
        , requestIdCounter(0)
        , requestKeyCounter(0)
    {
        // the tests need libsodium for the keys and the hashes
        REQUIRE(Crypto::initialize());
        this->clientContext.reset(new Context::Context());

        // start without files of an earlier run
        this->removeFiles();
    }
    ~TestLedgerServer()
    {
        // the server ends before its context, the files go last
        this->ledgerServer.reset(nullptr);
        this->context.reset(nullptr);
        this->clientContext.reset(nullptr);
        this->removeFiles();
    }

    /*
     * Remove the files of the fixture: the databases with their WAL and shared memory files, the keys, the allow-list and the session key.
     */
    void removeFiles() const
    {
        // a file that does not exist is not an error here
        std::vector<std::string> paths(
            {this->databasePath,
             this->databasePath + "-wal",
             this->databasePath + "-shm",
             this->otherDatabasePath,
             this->otherDatabasePath + "-wal",
             this->otherDatabasePath + "-shm",
             LedgerAccess::getAccessListPath(this->keyStore.getDirectory()),
             LedgerAccess::getAccessListPath(this->keyStore.getDirectory()) + ".tmp",
             LedgerAccess::getSessionKeyPath(this->keyStore.getDirectory())});
        std::for_each(this->keyNames.cbegin(),
                      this->keyNames.cend(),
                      [this, &paths](const std::string &keyName) {
                          paths.push_back(this->keyStore.getPublicKeyPath(keyName));
                          paths.push_back(this->keyStore.getSecretKeyPath(keyName));
                      });
        std::for_each(paths.cbegin(), paths.cend(), [](const std::string &path) {
            [[maybe_unused]] const int result = std::remove(path.c_str());
        });
    }

    /*
     * Generate a key pair under a unique name, store it in the working directory when asked and get the name.
     */
    [[nodiscard]] std::string addKey(const std::string &keyName, const bool stored)
    {
        // the name carries random digits so that no other test and no earlier run shares it
        const std::vector<uint8_t> randomBytes = Crypto::getRandomBytes(4);
        const uint64_t randomValue = (static_cast<uint64_t>(randomBytes.at(0)) << 24)
                                     + (static_cast<uint64_t>(randomBytes.at(1)) << 16)
                                     + (static_cast<uint64_t>(randomBytes.at(2)) << 8)
                                     + static_cast<uint64_t>(randomBytes.at(3));
        const std::string uniqueName = keyName + "-" + Utils::getHexText(randomValue, 8);
        CurveKeyPair::CurveKeyPair curveKeyPair;
        REQUIRE(CurveKeys::generate(curveKeyPair) == CurveKeys::KeyStatusType::VALID);
        if (stored) {
            REQUIRE(this->keyStore.saveKeyPair(uniqueName, curveKeyPair)
                    == CurveKeys::KeyStatusType::VALID);
        }
        this->keyNames.push_back(uniqueName);
        this->keyPairs[uniqueName] = curveKeyPair;

        // expose the name
        return uniqueName;
    }

    /*
     * Write the key directory of a secured server: its key pair, an allow-list of a client, the clearing service and an auditor, and the session key.
     */
    void writeKeyDirectory()
    {
        // the server and every listed peer have a key pair
        this->serverKeyName = this->addKey("server", true);
        std::vector<LedgerAccess::AccessEntry> accessEntries(3);
        accessEntries.at(0).ledgerRoleType = LedgerDefinitions::LedgerRoleType::CLIENT;
        this->clientKeyName = this->addKey("alice", true);
        this->auditorKeyName = this->addKey("auditor", true);
        accessEntries.at(0).keyName = this->clientKeyName;
        accessEntries.at(1).ledgerRoleType = LedgerDefinitions::LedgerRoleType::CLEARING;
        accessEntries.at(1).keyName = this->addKey("clearing", true);
        accessEntries.at(2).ledgerRoleType = LedgerDefinitions::LedgerRoleType::AUDITOR;
        accessEntries.at(2).keyName = this->auditorKeyName;
        REQUIRE(LedgerAccess::writeAccessList(LedgerAccess::getAccessListPath(
                                                  this->keyStore.getDirectory()),
                                              accessEntries));

        // the session key signs the tokens
        REQUIRE(LedgerAccess::writeSessionKey(LedgerAccess::getSessionKeyPath(
                                                  this->keyStore.getDirectory()),
                                              Crypto::getRandomBytes(
                                                  LedgerDefinitions::SESSION_KEY_SIZE)));
    }

    /*
     * Get the options of a server on a free port with the key directory of the fixture.
     */
    [[nodiscard]] LedgerServer::LedgerServerOptions getServerOptions(const bool secured) const
    {
        // one worker, no audit feed unless a test asks for it
        LedgerServer::LedgerServerOptions ledgerServerOptions;
        ledgerServerOptions.endpoint = TestSupport::getWildcardEndpoint();
        ledgerServerOptions.databasePath = this->databasePath;
        ledgerServerOptions.workerCount = 1;
        ledgerServerOptions.synchronousType = LedgerDefinitions::SynchronousType::NORMAL;
        ledgerServerOptions.secured = secured;
        ledgerServerOptions.keyDirectory = this->keyStore.getDirectory();
        ledgerServerOptions.keyName = this->serverKeyName;

        // expose the options
        return ledgerServerOptions;
    }

    /*
     * Create a server in a context of its own, the ZAP endpoint is bound once per context, and get whether it opened.
     */
    [[nodiscard]] bool openServer(const LedgerServer::LedgerServerOptions &ledgerServerOptions)
    {
        // the old server ends before its context
        this->ledgerServer.reset(nullptr);
        this->context.reset(nullptr);
        this->context.reset(new Context::Context());
        this->ledgerServer.reset(
            new LedgerServer::LedgerServer(*this->context, this->hostClock, ledgerServerOptions));

        // expose the result of the open
        return this->ledgerServer->open();
    }

    /*
     * Skip a test whose clients pass ZAP, a build with fewer frames than a ZAP request refuses every handshake.
     */
    static void skipWithoutZapFrames()
    {
        // a CURVE request has seven frames
        static constexpr size_t zapRequestFrameCount = 7;
        if (Settings::MaximumFrameCount < zapRequestFrameCount) {
            SKIP("The maximum frame count of this build is below the frames of a ZAP request");
        }
    }

    /*
     * Store a user with the hash of the password of the tests through a connection of its own.
     */
    void addUser(const std::string &userName) const
    {
        // hash first, the transaction is short
        std::string passwordHash;
        REQUIRE(Crypto::hashPassword(this->password, passwordHash));
        LedgerDatabase::LedgerDatabase ledgerDatabase(this->databasePath,
                                                      this->shardName,
                                                      LedgerDefinitions::SynchronousType::NORMAL,
                                                      0);
        REQUIRE(ledgerDatabase.open() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        REQUIRE(ledgerDatabase.beginTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        REQUIRE(ledgerDatabase.storeUser(userName, passwordHash)
                == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        REQUIRE(ledgerDatabase.commitTransaction() == LedgerDatabase::DatabaseStatusType::SUCCEEDED);
        ledgerDatabase.close();
    }

    /*
     * Get the options of a CURVE client with the key pair of a name that pins the key of the server.
     */
    [[nodiscard]] SocketOptions::SocketOptions getClientOptions(const std::string &keyName) const
    {
        // the client sends its own key pair and checks the key of the server
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = 0ms;
        socketOptions.mechanismType = Definitions::MechanismType::CURVE;
        socketOptions.curvePublicKey = this->keyPairs.at(keyName).publicKey;
        socketOptions.curveSecretKey = this->keyPairs.at(keyName).secretKey;
        socketOptions.curveServerKey = this->keyPairs.at(this->serverKeyName).publicKey;

        // expose the options
        return socketOptions;
    }

    /*
     * Open a client socket with its monitor and connect it, the monitor starts first so it misses no event.
     */
    static void connectClient(Socket::Socket &client,
                              Monitor::Monitor &monitor,
                              const SocketOptions::SocketOptions &socketOptions,
                              const std::string &endpoint)
    {
        // open, monitor, connect
        REQUIRE(client.open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(monitor.open(client));
        REQUIRE(client.connect(endpoint) == Definitions::SocketStatusType::CONNECTED);
    }

    /*
     * Wait until the monitor of a client counts a value that the condition accepts, reading its events meanwhile.
     */
    [[nodiscard]] static bool waitForEvent(Monitor::Monitor &monitor,
                                           const std::function<bool()> &condition)
    {
        // read the PAIR of the monitor without waiting until the condition holds
        return TestSupport::waitFor([&monitor, &condition]() {
            std::vector<zmq::message_t> frames;
            while (monitor.getSocket().receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                REQUIRE(monitor.onReceivedMessage(frames));
            }
            return condition();
        });
    }

    /*
     * Send a ledger request with the wall time of the host and get its request id.
     */
    [[nodiscard]] uint64_t sendRequest(Socket::Socket &client,
                                       const LedgerDefinitions::LedgerMessageType ledgerMessageType,
                                       const std::vector<uint8_t> &body)
    {
        // build the envelope and send it
        ++this->requestIdCounter;
        const Envelope::Envelope envelope(LedgerDefinitions::fromLedgerMessageType(
                                              ledgerMessageType),
                                          this->requestIdCounter,
                                          this->hostClock.getWallTime(),
                                          body);
        REQUIRE(envelope.getValid());
        std::vector<zmq::message_t> frames;
        frames.emplace_back(envelope.getBytes().data(), envelope.getBytes().size());
        REQUIRE(client.send(frames, true) == Definitions::SocketStatusType::SENT);

        // expose the id
        return this->requestIdCounter;
    }

    /*
     * Send raw bytes as the only frame of a request without waiting and get the status of the send.
     */
    [[nodiscard]] static Definitions::SocketStatusType sendBytes(Socket::Socket &client,
                                                                 const std::vector<uint8_t> &bytes)
    {
        // one frame
        std::vector<zmq::message_t> frames;
        frames.emplace_back(bytes.data(), bytes.size());
        return client.send(frames, true);
    }

    /*
     * Get the bytes of a balance request without a token, the request of a peer that has no session.
     */
    [[nodiscard]] std::vector<uint8_t> getAnonymousBalanceBytes()
    {
        // envelope with the wall time of the host
        ++this->requestIdCounter;
        const Envelope::Envelope envelope(LedgerDefinitions::fromLedgerMessageType(
                                              LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST),
                                          this->requestIdCounter,
                                          this->hostClock.getWallTime(),
                                          LedgerMessages::BalanceRequest(this->carolAccount,
                                                                         std::vector<uint8_t>())
                                              .getBytes());
        return envelope.getBytes();
    }

    /*
     * Wait until the client receives a message, get its last frame as an envelope.
     */
    [[nodiscard]] static bool receiveEnvelope(Socket::Socket &client, Envelope::Envelope &envelope)
    {
        // receive
        std::vector<zmq::message_t> frames;
        const bool received = TestSupport::waitFor([&client, &frames]() {
            return client.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
        });

        // message must be one envelope
        if (!received || frames.size() != 1) {
            return false;
        }
        return Envelope::readEnvelope(static_cast<const uint8_t *>(frames.at(0).data()),
                                      frames.at(0).size(),
                                      envelope)
               == Definitions::MessageStatusType::DECODED;
    }

    /*
     * Get the status that an error response carries, UNKNOWN for another message.
     */
    [[nodiscard]] static Definitions::MessageStatusType getErrorStatus(
        const Envelope::Envelope &envelope)
    {
        // envelope must be an error response
        if (envelope.getMessageType()
            != Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE)) {
            return Definitions::MessageStatusType::UNKNOWN;
        }
        const ControlMessages::ErrorResponse errorResponse(envelope.getBody().data(),
                                                           envelope.getBody().size());
        return errorResponse.getRefusedMessageStatusType();
    }

    /*
     * Log a user in on a client and get the token, which must be issued.
     */
    [[nodiscard]] std::vector<uint8_t> login(Socket::Socket &client, const std::string &userName)
    {
        // the answer carries the id of the request and the token
        const uint64_t requestId
            = this->sendRequest(client,
                                LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST,
                                LedgerMessages::LoginRequest(userName, this->password).getBytes());
        Envelope::Envelope envelope;
        REQUIRE(receiveEnvelope(client, envelope));
        REQUIRE(envelope.getRequestId() == requestId);
        const LedgerMessages::LoginResponse loginResponse(envelope.getBody().data(),
                                                          envelope.getBody().size());
        REQUIRE(loginResponse.getValid());
        REQUIRE(loginResponse.getLedgerStatusType()
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        REQUIRE_FALSE(loginResponse.getToken().empty());
        return loginResponse.getToken();
    }

    /*
     * Open an account on a client and get the status of the answer.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType openAccount(Socket::Socket &client,
                                                                  const std::string &accountName,
                                                                  const int64_t amount,
                                                                  const std::vector<uint8_t> &token)
    {
        // every opening has a request key of its own
        ++this->requestKeyCounter;
        std::vector<uint8_t> requestKey(LedgerDefinitions::REQUEST_KEY_SIZE, 0x11);
        requestKey.at(0) = this->requestKeyCounter;
        const uint64_t requestId
            = this->sendRequest(client,
                                LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
                                LedgerMessages::OpenAccountRequest(requestKey,
                                                                   accountName,
                                                                   Money::Money(amount, "EUR"),
                                                                   token)
                                    .getBytes());

        // the answer is an entry response of the request
        Envelope::Envelope envelope;
        REQUIRE(receiveEnvelope(client, envelope));
        REQUIRE(envelope.getRequestId() == requestId);
        const LedgerMessages::EntryResponse entryResponse(envelope.getBody().data(),
                                                          envelope.getBody().size());
        REQUIRE(entryResponse.getValid());
        return entryResponse.getLedgerStatusType();
    }

    /*
     * Ask for a balance on a client and get the answer, which must be a balance response.
     */
    [[nodiscard]] LedgerMessages::BalanceResponse getBalance(Socket::Socket &client,
                                                             const std::string &accountName,
                                                             const std::vector<uint8_t> &token)
    {
        // the answer carries the id of the request
        const uint64_t requestId
            = this->sendRequest(client,
                                LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST,
                                LedgerMessages::BalanceRequest(accountName, token).getBytes());
        Envelope::Envelope envelope;
        REQUIRE(receiveEnvelope(client, envelope));
        REQUIRE(envelope.getRequestId() == requestId);
        const LedgerMessages::BalanceResponse balanceResponse(envelope.getBody().data(),
                                                              envelope.getBody().size());
        REQUIRE(balanceResponse.getValid());
        return balanceResponse;
    }

    /*
     * Get a counter of the statistics of the server, which must be there.
     */
    [[nodiscard]] uint64_t getStatistic(const std::string &name) const
    {
        // look the counter up by its name
        const std::vector<ControlMessages::ControlStatistic> controlStatistics
            = this->ledgerServer->getControlStatistics();
        const std::vector<ControlMessages::ControlStatistic>::const_iterator iterator
            = std::find_if(controlStatistics.cbegin(),
                           controlStatistics.cend(),
                           [&name](const ControlMessages::ControlStatistic &controlStatistic) {
                               return controlStatistic.name == name;
                           });
        CAPTURE(name);
        REQUIRE_FALSE(iterator == controlStatistics.cend());
        return iterator->value;
    }

    // delete copy and move operators
    TestLedgerServer(const TestLedgerServer &other) = delete;
    TestLedgerServer &operator=(const TestLedgerServer &other) = delete;
    TestLedgerServer(TestLedgerServer &&other) noexcept = delete;
    TestLedgerServer &operator=(TestLedgerServer &&other) noexcept = delete;

protected:
    HostClock::HostClock hostClock;      // clock of the server, the threads read it
    const std::string databasePath;      // database file of a test
    const std::string otherDatabasePath; // database file of a second server
    const std::string password;          // password of every user of the tests
    const std::string carolAccount;      // account of carol
    const std::string shardName;         // name of the shard of the tests
    const KeyStore::KeyStore keyStore;   // key files of the working directory
    std::vector<std::string> keyNames;   // names of the keys that a test generated
    std::map<std::string, CurveKeyPair::CurveKeyPair> keyPairs; // key pair of every name
    std::string serverKeyName;                 // name of the key pair of the server
    std::string clientKeyName;                 // name of the key pair of the listed client
    std::string auditorKeyName;                // name of the key pair of the listed auditor
    std::unique_ptr<Context::Context> context; // context of the server
    std::unique_ptr<LedgerServer::LedgerServer> ledgerServer; // server under test
    std::unique_ptr<Context::Context> clientContext;          // context of the clients
    uint64_t requestIdCounter;                                // request id of the last request
    uint8_t requestKeyCounter;                                // counter of the request keys
};

TEST_CASE_METHOD(TestLedgerServer,
                 "Secured server opens only with its key pair, the allow-list and the session key",
                 "[LedgerServer][testKeyDirectory]")
{
    // without any file the key pair is missing
    serverKeyName = "server-missing";
    REQUIRE_FALSE(openServer(getServerOptions(true)));
    REQUIRE(ledgerServer->getEndpoint().empty());

    // with the key pair the allow-list is missing
    serverKeyName = addKey("server", true);
    REQUIRE_FALSE(openServer(getServerOptions(true)));

    // an allow-list that names a key without its file does not start half open
    const std::string missingName = addKey("missing", false);
    std::vector<LedgerAccess::AccessEntry> accessEntries(1);
    accessEntries.at(0).ledgerRoleType = LedgerDefinitions::LedgerRoleType::CLIENT;
    accessEntries.at(0).keyName = missingName;
    REQUIRE(LedgerAccess::writeAccessList(LedgerAccess::getAccessListPath(keyStore.getDirectory()),
                                          accessEntries));
    REQUIRE(
        LedgerAccess::writeSessionKey(LedgerAccess::getSessionKeyPath(keyStore.getDirectory()),
                                      Crypto::getRandomBytes(LedgerDefinitions::SESSION_KEY_SIZE)));
    REQUIRE_FALSE(openServer(getServerOptions(true)));

    // a malformed allow-list fails as a whole
    std::ofstream stream(LedgerAccess::getAccessListPath(keyStore.getDirectory()),
                         std::ios::binary | std::ios::trunc);
    stream << "client\n";
    stream.close();
    REQUIRE_FALSE(stream.fail());
    REQUIRE_FALSE(openServer(getServerOptions(true)));

    // a good allow-list without the session key is still refused
    accessEntries.at(0).keyName = addKey("alice", true);
    REQUIRE(LedgerAccess::writeAccessList(LedgerAccess::getAccessListPath(keyStore.getDirectory()),
                                          accessEntries));
    REQUIRE(std::remove(LedgerAccess::getSessionKeyPath(keyStore.getDirectory()).c_str()) == 0);
    REQUIRE_FALSE(openServer(getServerOptions(true)));

    // with every file the server opens on a port of its own
    REQUIRE(
        LedgerAccess::writeSessionKey(LedgerAccess::getSessionKeyPath(keyStore.getDirectory()),
                                      Crypto::getRandomBytes(LedgerDefinitions::SESSION_KEY_SIZE)));
    REQUIRE(openServer(getServerOptions(true)));
    REQUIRE_FALSE(ledgerServer->getEndpoint().empty());
    REQUIRE(ledgerServer->getAuditEndpoint().empty());
    REQUIRE(ledgerServer->getShardName() == shardName);

    // a second close does nothing
    ledgerServer->close();
    ledgerServer->close();
    REQUIRE(ledgerServer->getEndpoint().empty());
    REQUIRE(ledgerServer->getControlStatistics().empty());
}

TEST_CASE_METHOD(TestLedgerServer,
                 "Listed key logs in over CURVE and reaches its own account",
                 "[LedgerServer][testAllowedClient]")
{
    // the server runs with the key directory of the fixture
    skipWithoutZapFrames();
    writeKeyDirectory();
    REQUIRE(openServer(getServerOptions(true)));
    addUser("carol");

    // the client of the allow-list completes its handshake
    Socket::Socket client(*clientContext, Definitions::SocketType::DEALER, "client");
    MockMonitorHandler monitorHandler;
    Monitor::Monitor monitor(*clientContext, monitorHandler, "client");
    connectClient(client, monitor, getClientOptions(clientKeyName), ledgerServer->getEndpoint());
    REQUIRE(waitForEvent(monitor, [&monitorHandler]() noexcept {
        return monitorHandler.getSucceededCount() == 1;
    }));
    REQUIRE(ledgerServer->getAllowedCount() == static_cast<uint64_t>(1));
    REQUIRE(ledgerServer->getDeniedCount() == static_cast<uint64_t>(0));

    // the session opens the account of carol and reads it back
    const std::vector<uint8_t> token = login(client, "carol");
    REQUIRE(openAccount(client, carolAccount, 1000, token)
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    const LedgerMessages::BalanceResponse balanceResponse = getBalance(client, carolAccount, token);
    REQUIRE(balanceResponse.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(balanceResponse.getBalance().getAmount() == static_cast<int64_t>(1000));

    // the statistics merge the worker, ZAP and the pool
    REQUIRE(getStatistic("requests") == static_cast<uint64_t>(3));
    REQUIRE(getStatistic("posted") == static_cast<uint64_t>(1));
    REQUIRE(getStatistic("replayed") == static_cast<uint64_t>(0));
    REQUIRE(getStatistic("stale") == static_cast<uint64_t>(0));
    REQUIRE(getStatistic("unauthorised") == static_cast<uint64_t>(0));
    REQUIRE(getStatistic("malformed") == static_cast<uint64_t>(0));
    REQUIRE(getStatistic("storage_full") == static_cast<uint64_t>(0));
    REQUIRE(getStatistic("zap_allowed") == static_cast<uint64_t>(1));
    REQUIRE(getStatistic("zap_denied") == static_cast<uint64_t>(0));
    REQUIRE(getStatistic("zap_malformed") == static_cast<uint64_t>(0));
    REQUIRE(getStatistic("answered") == static_cast<uint64_t>(3));
}

TEST_CASE_METHOD(TestLedgerServer,
                 "Unlisted key and missing key are refused before a worker sees a byte",
                 "[LedgerServer][testDeniedClients]")
{
    // the server runs with the key directory of the fixture
    skipWithoutZapFrames();
    writeKeyDirectory();
    REQUIRE(openServer(getServerOptions(true)));

    // a key that is not on the allow-list is denied by ZAP and counted
    const std::string strangerName = addKey("mallory", true);
    Socket::Socket stranger(*clientContext, Definitions::SocketType::DEALER, "stranger");
    MockMonitorHandler strangerHandler;
    Monitor::Monitor strangerMonitor(*clientContext, strangerHandler, "stranger");
    connectClient(stranger,
                  strangerMonitor,
                  getClientOptions(strangerName),
                  ledgerServer->getEndpoint());
    REQUIRE(waitForEvent(strangerMonitor, [&strangerHandler]() noexcept {
        return strangerHandler.getAuthenticationFailedCount() >= 1;
    }));
    REQUIRE(ledgerServer->getDeniedCount() >= static_cast<uint64_t>(1));
    REQUIRE(strangerHandler.getSucceededCount() == static_cast<uint64_t>(0));

    // a client without CURVE fails at the mechanism before ZAP, seen as a failed handshake or a broken connection
    SocketOptions::SocketOptions plainOptions;
    plainOptions.lingerTimeout = 0ms;
    Socket::Socket plain(*clientContext, Definitions::SocketType::DEALER, "plain");
    MockMonitorHandler plainHandler;
    Monitor::Monitor plainMonitor(*clientContext, plainHandler, "plain");
    connectClient(plain, plainMonitor, plainOptions, ledgerServer->getEndpoint());
    REQUIRE(waitForEvent(plainMonitor, [&plainHandler]() noexcept {
        return plainHandler.getProtocolFailedCount() + plainHandler.getDisconnectedCount() >= 1;
    }));
    REQUIRE(plainHandler.getSucceededCount() == static_cast<uint64_t>(0));

    // both offer a request and garbage, which libzmq queues at most and never hands to the server
    const std::vector<uint8_t> garbage({0xFF, 0x00, 0xFF});
    [[maybe_unused]] const Definitions::SocketStatusType strangerRequestStatus
        = sendBytes(stranger, getAnonymousBalanceBytes());
    [[maybe_unused]] const Definitions::SocketStatusType strangerGarbageStatus = sendBytes(stranger,
                                                                                           garbage);
    [[maybe_unused]] const Definitions::SocketStatusType plainRequestStatus
        = sendBytes(plain, getAnonymousBalanceBytes());
    [[maybe_unused]] const Definitions::SocketStatusType plainGarbageStatus = sendBytes(plain,
                                                                                        garbage);

    // a listed client still gets its answer, and its request is the only one that the worker saw
    Socket::Socket client(*clientContext, Definitions::SocketType::DEALER, "client");
    MockMonitorHandler clientHandler;
    Monitor::Monitor clientMonitor(*clientContext, clientHandler, "client");
    connectClient(client,
                  clientMonitor,
                  getClientOptions(clientKeyName),
                  ledgerServer->getEndpoint());
    const LedgerMessages::BalanceResponse balanceResponse = getBalance(client,
                                                                       carolAccount,
                                                                       std::vector<uint8_t>());
    REQUIRE(balanceResponse.getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    REQUIRE(getStatistic("requests") == static_cast<uint64_t>(1));
    REQUIRE(getStatistic("malformed") == static_cast<uint64_t>(0));
    REQUIRE(getStatistic("zap_allowed") == static_cast<uint64_t>(1));
    REQUIRE(getStatistic("zap_denied") >= static_cast<uint64_t>(1));

    // the refused clients got nothing back
    std::vector<zmq::message_t> frames;
    REQUIRE_FALSE(stranger.receive(frames, true) == Definitions::SocketStatusType::RECEIVED);
    REQUIRE_FALSE(plain.receive(frames, true) == Definitions::SocketStatusType::RECEIVED);
}

TEST_CASE_METHOD(TestLedgerServer,
                 "Lab mode serves a plain client without keys and without ZAP",
                 "[LedgerServer][testInsecure]")
{
    // the lab server needs no key directory
    REQUIRE(openServer(getServerOptions(false)));

    // a plain client opens an account without a session
    Socket::Socket client(*clientContext, Definitions::SocketType::DEALER, "client");
    MockMonitorHandler monitorHandler;
    Monitor::Monitor monitor(*clientContext, monitorHandler, "client");
    SocketOptions::SocketOptions plainOptions;
    plainOptions.lingerTimeout = 0ms;
    connectClient(client, monitor, plainOptions, ledgerServer->getEndpoint());
    REQUIRE(openAccount(client, carolAccount, 250, std::vector<uint8_t>())
            == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    REQUIRE(getBalance(client, carolAccount, std::vector<uint8_t>()).getBalance().getAmount()
            == static_cast<int64_t>(250));

    // nothing was authenticated, so the statistics have no ZAP counters
    REQUIRE(ledgerServer->getAllowedCount() == static_cast<uint64_t>(0));
    REQUIRE(ledgerServer->getDeniedCount() == static_cast<uint64_t>(0));
    const std::vector<ControlMessages::ControlStatistic> controlStatistics
        = ledgerServer->getControlStatistics();
    REQUIRE(std::none_of(controlStatistics.cbegin(),
                         controlStatistics.cend(),
                         [](const ControlMessages::ControlStatistic &controlStatistic) {
                             return controlStatistic.name.compare(0, 4, "zap_") == 0;
                         }));
    REQUIRE(getStatistic("posted") == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(
    TestLedgerServer,
    "Hardening limits drop an oversized frame, refuse garbage and answer a burst with BUSY",
    "[LedgerServer][testHardeningLimits]")
{
    // a listed client
    skipWithoutZapFrames();
    writeKeyDirectory();
    REQUIRE(openServer(getServerOptions(true)));
    Socket::Socket client(*clientContext, Definitions::SocketType::DEALER, "client");
    MockMonitorHandler monitorHandler;
    Monitor::Monitor monitor(*clientContext, monitorHandler, "client");
    connectClient(client, monitor, getClientOptions(clientKeyName), ledgerServer->getEndpoint());
    REQUIRE(waitForEvent(monitor, [&monitorHandler]() noexcept {
        return monitorHandler.getSucceededCount() == 1;
    }));

    // a frame above the largest message drops the connection before the server reads it
    REQUIRE(sendBytes(client, std::vector<uint8_t>(Settings::MaximumMessageSize + 1, 0x5A))
            == Definitions::SocketStatusType::SENT);
    REQUIRE(waitForEvent(monitor, [&monitorHandler]() noexcept {
        return monitorHandler.getDisconnectedCount() >= 1
               && monitorHandler.getSucceededCount() >= 2;
    }));
    REQUIRE(getStatistic("requests") == static_cast<uint64_t>(0));

    // bytes that are no envelope are refused by the frontend, a body that does not decode by the worker
    REQUIRE(sendBytes(client, std::vector<uint8_t>({0xFF, 0x00, 0xFF}))
            == Definitions::SocketStatusType::SENT);
    Envelope::Envelope envelope;
    REQUIRE(receiveEnvelope(client, envelope));
    REQUIRE_FALSE(getErrorStatus(envelope) == Definitions::MessageStatusType::UNKNOWN);
    REQUIRE(getStatistic("requests") == static_cast<uint64_t>(0));
    const uint64_t malformedId = sendRequest(client,
                                             LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST,
                                             std::vector<uint8_t>({0xC1}));
    REQUIRE(receiveEnvelope(client, envelope));
    REQUIRE(envelope.getRequestId() == malformedId);
    REQUIRE(getErrorStatus(envelope) == Definitions::MessageStatusType::MALFORMED_PAYLOAD);
    REQUIRE(getStatistic("malformed") == static_cast<uint64_t>(1));

    // a burst far above the bucket of a peer gets an answer for every request, the excess is BUSY
    static constexpr size_t burstCount = Settings::MAXIMUM_PEER_BURST_COUNT * 4;
    for (size_t index = 0; index < burstCount; ++index) {
        [[maybe_unused]] const uint64_t requestId = sendRequest(
            client,
            LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST,
            LedgerMessages::BalanceRequest(carolAccount, std::vector<uint8_t>()).getBytes());
    }
    size_t busyCount = 0;
    size_t answeredCount = 0;
    for (size_t index = 0; index < burstCount; ++index) {
        REQUIRE(receiveEnvelope(client, envelope));
        if (getErrorStatus(envelope) == Definitions::MessageStatusType::BUSY) {
            ++busyCount;
        } else {
            const LedgerMessages::BalanceResponse balanceResponse(envelope.getBody().data(),
                                                                  envelope.getBody().size());
            REQUIRE(balanceResponse.getValid());
            REQUIRE(balanceResponse.getLedgerStatusType()
                    == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
            ++answeredCount;
        }
    }
    CAPTURE(busyCount);
    REQUIRE(busyCount >= static_cast<size_t>(1));
    REQUIRE(busyCount + answeredCount == burstCount);
    REQUIRE(getStatistic("requests") == static_cast<uint64_t>(answeredCount + 1));
}

TEST_CASE_METHOD(TestLedgerServer,
                 "Second secured server in the same context fails while the first keeps serving",
                 "[LedgerServer][testZapPerContext]")
{
    // the first server owns the ZAP endpoint of the context
    skipWithoutZapFrames();
    writeKeyDirectory();
    REQUIRE(openServer(getServerOptions(true)));

    // a second one in the same context can not bind it and stops what it started
    LedgerServer::LedgerServerOptions otherOptions = getServerOptions(true);
    otherOptions.databasePath = otherDatabasePath;
    LedgerServer::LedgerServer otherServer(*context, hostClock, otherOptions);
    REQUIRE_FALSE(otherServer.open());
    REQUIRE(otherServer.getEndpoint().empty());

    // the first one still authenticates and answers
    Socket::Socket client(*clientContext, Definitions::SocketType::DEALER, "client");
    MockMonitorHandler monitorHandler;
    Monitor::Monitor monitor(*clientContext, monitorHandler, "client");
    connectClient(client, monitor, getClientOptions(clientKeyName), ledgerServer->getEndpoint());
    REQUIRE(getBalance(client, carolAccount, std::vector<uint8_t>()).getLedgerStatusType()
            == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
    REQUIRE(ledgerServer->getAllowedCount() == static_cast<uint64_t>(1));
}

TEST_CASE_METHOD(TestLedgerServer,
                 "Audit feed admits the auditor key and denies a client key",
                 "[LedgerServer][testAuditDomain]")
{
    // the server publishes its feed on a port of its own
    skipWithoutZapFrames();
    writeKeyDirectory();
    LedgerServer::LedgerServerOptions ledgerServerOptions = getServerOptions(true);
    ledgerServerOptions.auditEndpoint = TestSupport::getWildcardEndpoint();
    REQUIRE(openServer(ledgerServerOptions));
    REQUIRE_FALSE(ledgerServer->getAuditEndpoint().empty());

    // a client key is in the ledger domain only, the feed denies it
    Socket::Socket clientFollower(*clientContext, Definitions::SocketType::SUB, "client-follower");
    MockMonitorHandler clientHandler;
    Monitor::Monitor clientMonitor(*clientContext, clientHandler, "client-follower");
    connectClient(clientFollower,
                  clientMonitor,
                  getClientOptions(clientKeyName),
                  ledgerServer->getAuditEndpoint());
    REQUIRE(waitForEvent(clientMonitor, [&clientHandler]() noexcept {
        return clientHandler.getAuthenticationFailedCount() >= 1;
    }));
    REQUIRE(ledgerServer->getDeniedCount() >= static_cast<uint64_t>(1));
    REQUIRE(clientHandler.getSucceededCount() == static_cast<uint64_t>(0));

    // the auditor follows the feed and receives the head of the shard
    Socket::Socket auditFollower(*clientContext, Definitions::SocketType::SUB, "audit-follower");
    MockMonitorHandler auditHandler;
    Monitor::Monitor auditMonitor(*clientContext, auditHandler, "audit-follower");
    connectClient(auditFollower,
                  auditMonitor,
                  getClientOptions(auditorKeyName),
                  ledgerServer->getAuditEndpoint());
    REQUIRE(auditFollower.subscribe(LedgerDefinitions::AUDIT_TOPIC_PREFIX)
            == Definitions::SocketStatusType::OPENED);
    REQUIRE(waitForEvent(auditMonitor, [&auditHandler]() noexcept {
        return auditHandler.getSucceededCount() == 1;
    }));
    std::vector<zmq::message_t> frames;
    REQUIRE(TestSupport::waitFor([&auditFollower, &frames]() {
        return auditFollower.receive(frames, true) == Definitions::SocketStatusType::RECEIVED;
    }));
    REQUIRE(frames.at(0).to_string()
            == std::string(LedgerDefinitions::AUDIT_TOPIC_PREFIX) + shardName);
    REQUIRE(getStatistic("zap_allowed") == static_cast<uint64_t>(1));
}
