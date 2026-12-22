#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_all.hpp>

#include "../apps/ledger/include/LedgerAdmin.h"
#include "../apps/ledger/include/LedgerClient.h"
#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/LedgerMessages.h"
#include "../apps/ledger/include/LedgerServer.h"
#include "../apps/ledger/include/LedgerSettings.h"
#include "../apps/ledger/include/Money.h"
#include "../core/include/Definitions.h"
#include "../core/include/HostClock.h"
#include "../core/include/Settings.h"
#include "../message/include/ControlMessages.h"
#include "../message/include/Envelope.h"
#include "../security/include/CurveKeyPair.h"
#include "../security/include/CurveKeys.h"
#include "../security/include/KeyStore.h"
#include "../tests/TestSupport.h"
#include "../transport/include/Context.h"
#include "../transport/include/Socket.h"
#include "../transport/include/SocketOptions.h"

using namespace netcom;

class TestLedgerHostile
{
public:
    /*
     * Ledger hostile test fixture: one shard in a context of its own and a client in another one.
     * The shard runs in the lab mode or secured with CURVE, a user and a session, as the test decides.
     */
    TestLedgerHostile()
        : databasePath("netcom_test_ledger_hostile.db")
        , serverKeyName("netcom-hostile-server")
        , clientKeyName("netcom-hostile-client")
        , password("correct horse battery staple")
        , hostClock()
        , serverContext()
        , clientContext()
        , ledgerServer()
        , ledgerClient()
        , secured(false)
        , lastRequestId(0)
    {
        // start without files of an earlier run
        this->removeFiles();
    }
    ~TestLedgerHostile()
    {
        // client, server and contexts end in this order, then the files go
        this->ledgerClient.reset(nullptr);
        this->ledgerServer.reset(nullptr);
        this->clientContext.reset(nullptr);
        this->serverContext.reset(nullptr);
        this->removeFiles();
    }

    /*
     * Remove the files of the fixture, with the WAL and shared memory files of the databases and the key files.
     */
    void removeFiles() const
    {
        // a file that does not exist is not an error here
        const std::vector<std::string> paths(
            {this->databasePath,
             this->databasePath + "-wal",
             this->databasePath + "-shm",
             this->serverKeyName + ".key",
             this->serverKeyName + ".key_secret",
             this->clientKeyName + ".key",
             this->clientKeyName + ".key_secret",
             std::string(LedgerSettings::ACCESS_LIST_FILE_NAME),
             std::string(LedgerSettings::ACCESS_LIST_FILE_NAME) + ".tmp",
             std::string(LedgerSettings::SESSION_KEY_FILE_NAME)});
        std::for_each(paths.cbegin(), paths.cend(), [](const std::string &path) {
            [[maybe_unused]] const int result = std::remove(path.c_str());
        });
    }

    /*
     * Write the keys, the allow-list and the user of a secured shard into the working directory.
     */
    void prepareKeys()
    {
        // one key pair for the server and one for the client, the session key comes with the first
        LedgerAdmin::LedgerAdmin ledgerAdmin(this->hostClock);
        REQUIRE(ledgerAdmin.runKeygen(".", this->serverKeyName) == 0);
        REQUIRE(ledgerAdmin.runKeygen(".", this->clientKeyName) == 0);
        REQUIRE(ledgerAdmin.runAddClientKey(".",
                                            this->clientKeyName,
                                            this->clientKeyName + ".key",
                                            LedgerDefinitions::LedgerRoleType::CLIENT)
                == 0);
        REQUIRE(ledgerAdmin.runAddUser(this->databasePath, "alice", this->password) == 0);
    }

    /*
     * Start the shard and a client, and open the account that the attacks leave alone.
     * A secured client logs in first, and its account belongs to its user.
     */
    void start(const bool secured)
    {
        // a CURVE request has seven frames, the ZAP handler gets none of them in a build with fewer frames
        static constexpr size_t zapRequestFrameCount = 7;
        if (secured && Settings::MaximumFrameCount < zapRequestFrameCount) {
            SKIP("The maximum frame count of this build is below the frames of a ZAP request");
        }

        // the shard has its own context, CURVE and ZAP need one per server
        this->secured = secured;
        if (secured) {
            this->prepareKeys();
        }
        this->serverContext.reset(new Context::Context());
        this->clientContext.reset(new Context::Context());
        LedgerServer::LedgerServerOptions ledgerServerOptions;
        ledgerServerOptions.endpoint = TestSupport::getWildcardEndpoint();
        ledgerServerOptions.databasePath = this->databasePath;
        ledgerServerOptions.workerCount = 2;
        ledgerServerOptions.secured = secured;
        ledgerServerOptions.keyDirectory = ".";
        ledgerServerOptions.keyName = this->serverKeyName;
        this->ledgerServer.reset(new LedgerServer::LedgerServer(*this->serverContext,
                                                                this->hostClock,
                                                                ledgerServerOptions));
        REQUIRE(this->ledgerServer->open());

        // the client of the valid requests
        LedgerClient::LedgerClientOptions ledgerClientOptions;
        ledgerClientOptions.shardEndpoints.push_back({this->ledgerServer->getEndpoint()});
        ledgerClientOptions.secured = secured;
        ledgerClientOptions.keyDirectory = ".";
        ledgerClientOptions.keyName = this->clientKeyName;
        ledgerClientOptions.serverKeyName = this->serverKeyName;
        this->ledgerClient.reset(new LedgerClient::LedgerClient(*this->clientContext,
                                                                this->hostClock,
                                                                ledgerClientOptions));
        REQUIRE(this->ledgerClient->open());

        // a secured client gets the token of a login through the socket of the test
        if (secured) {
            const LedgerMessages::LoginResponse loginResponse = this->getLoginResponse();
            REQUIRE(loginResponse.getValid());
            REQUIRE(loginResponse.getLedgerStatusType()
                    == LedgerDefinitions::LedgerStatusType::ACCEPTED);
            REQUIRE_FALSE(loginResponse.getToken().empty());
            this->ledgerClient->setToken(loginResponse.getToken());
        }

        // the account that the attacks leave alone
        LedgerClient::LedgerResult ledgerResult;
        REQUIRE(this->ledgerClient->sendOpenAccountRequest(getAccountName(),
                                                           Money::Money(10000, "EUR"),
                                                           std::vector<uint8_t>(),
                                                           ledgerResult)
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
    }

    /*
     * Get the name of a second account.
     */
    [[nodiscard]] static std::string getOtherAccountName()
    {
        // a second account that the naming rule allows
        return "hostile-other";
    }

    /*
     * Get the name of the account of the fixture.
     */
    [[nodiscard]] static std::string getAccountName()
    {
        // an account that the naming rule allows
        return "hostile-main";
    }

    /*
     * Send a body of any message type as it is and keep the answer of the server.
     */
    void sendBody(const uint16_t messageType,
                  const std::vector<uint8_t> &body,
                  uint16_t &answerMessageType,
                  std::vector<uint8_t> &answerBody)
    {
        // the report of the client names the request id that the server answers with
        LedgerClient::LedgerResult ledgerResult;
        [[maybe_unused]] const LedgerDefinitions::LedgerStatusType ledgerStatusType
            = this->ledgerClient
                  ->sendBytes(0, messageType, body, answerMessageType, answerBody, ledgerResult);
        this->lastRequestId = ledgerResult.retryReport.requestId;
    }

    /*
     * Send a valid login of alice through a socket of the test and get the login response of the shard.
     * The socket sends once and waits as long as a test may wait, the password hash outlasts an attempt of the client.
     * In a sanitizer build every repeated attempt of the client would be hashed once more.
     */
    [[nodiscard]] LedgerMessages::LoginResponse getLoginResponse()
    {
        // a secured socket carries the key pair of the client and pins the key of the shard
        SocketOptions::SocketOptions socketOptions;
        socketOptions.lingerTimeout = std::chrono::milliseconds::zero();
        if (this->secured) {
            const KeyStore::KeyStore keyStore(".");
            CurveKeyPair::CurveKeyPair curveKeyPair;
            std::string serverPublicKey;
            REQUIRE(keyStore.loadKeyPair(this->clientKeyName, curveKeyPair)
                    == CurveKeys::KeyStatusType::VALID);
            REQUIRE(keyStore.loadPublicKey(this->serverKeyName, serverPublicKey)
                    == CurveKeys::KeyStatusType::VALID);
            socketOptions.mechanismType = Definitions::MechanismType::CURVE;
            socketOptions.curvePublicKey = curveKeyPair.publicKey;
            socketOptions.curveSecretKey = curveKeyPair.secretKey;
            socketOptions.curveServerKey = serverPublicKey;
        }
        Socket::Socket dealer(*this->clientContext, Definitions::SocketType::DEALER, "login");
        REQUIRE(dealer.open(socketOptions) == Definitions::SocketStatusType::OPENED);
        REQUIRE(dealer.connect(this->ledgerServer->getEndpoint())
                == Definitions::SocketStatusType::CONNECTED);

        // one login in one envelope
        static constexpr uint64_t loginRequestId = 1;
        const Envelope::Envelope request(LedgerDefinitions::fromLedgerMessageType(
                                             LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST),
                                         loginRequestId,
                                         this->hostClock.getWallTime(),
                                         LedgerMessages::LoginRequest("alice", this->password)
                                             .getBytes());
        REQUIRE(request.getValid());
        std::vector<zmq::message_t> requestFrames;
        requestFrames.emplace_back(request.getBytes().data(), request.getBytes().size());
        REQUIRE(dealer.send(requestFrames, true) == Definitions::SocketStatusType::SENT);

        // the answer is the login response of the request
        std::vector<zmq::message_t> answerFrames;
        REQUIRE(TestSupport::waitFor([&dealer, &answerFrames]() {
            return dealer.receive(answerFrames, true) == Definitions::SocketStatusType::RECEIVED;
        }));
        REQUIRE(answerFrames.size() == static_cast<size_t>(1));
        const Envelope::Envelope answer(static_cast<const uint8_t *>(answerFrames.at(0).data()),
                                        answerFrames.at(0).size());
        REQUIRE(answer.getValid());
        REQUIRE(answer.getRequestId() == loginRequestId);
        REQUIRE(answer.getMessageType()
                == LedgerDefinitions::fromLedgerMessageType(
                    LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE));
        return LedgerMessages::LoginResponse(answer.getBody().data(), answer.getBody().size());
    }

    /*
     * Send a body and require the ERROR_RESPONSE of the status for the request id of the send.
     */
    void requireErrorResponse(const uint16_t messageType,
                              const std::vector<uint8_t> &body,
                              const Definitions::MessageStatusType messageStatusType)
    {
        // the answer is an error response of the request
        uint16_t answerMessageType = 0;
        std::vector<uint8_t> answerBody;
        this->sendBody(messageType, body, answerMessageType, answerBody);
        REQUIRE(answerMessageType
                == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE));
        const ControlMessages::ErrorResponse errorResponse(answerBody.data(), answerBody.size());
        REQUIRE(errorResponse.getValid());
        REQUIRE(errorResponse.getRefusedMessageStatusType() == messageStatusType);
        REQUIRE(errorResponse.getRequestId() == this->lastRequestId);
        REQUIRE(this->lastRequestId > static_cast<uint64_t>(0));
    }

    /*
     * Send a body and get the status of the answer of the response type, UNKNOWN for another answer.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType getAnswerStatus(
        const uint16_t messageType,
        const std::vector<uint8_t> &body,
        const LedgerDefinitions::LedgerMessageType responseType)
    {
        // the answer must be of the response type
        uint16_t answerMessageType = 0;
        std::vector<uint8_t> answerBody;
        this->sendBody(messageType, body, answerMessageType, answerBody);
        if (answerMessageType != LedgerDefinitions::fromLedgerMessageType(responseType)) {
            return LedgerDefinitions::LedgerStatusType::UNKNOWN;
        }

        // every response starts with its status
        switch (responseType) {
        case LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE: {
            return LedgerMessages::LoginResponse(answerBody.data(), answerBody.size())
                .getLedgerStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE: {
            return LedgerMessages::EntryResponse(answerBody.data(), answerBody.size())
                .getLedgerStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE: {
            return LedgerMessages::BalanceResponse(answerBody.data(), answerBody.size())
                .getLedgerStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE: {
            return LedgerMessages::StatementResponse(answerBody.data(), answerBody.size())
                .getLedgerStatusType();
        }
        case LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE: {
            return LedgerMessages::AuditRangeResponse(answerBody.data(), answerBody.size())
                .getLedgerStatusType();
        }
        default: {
            return LedgerDefinitions::LedgerStatusType::UNKNOWN;
        }
        }
    }

    /*
     * Require that the next valid client is served: its balance request is answered with the balance of the account.
     */
    void requireServed()
    {
        // a client of a context of its own, so a damaged connection of the attacker does not matter
        LedgerClient::LedgerResult ledgerResult;
        REQUIRE(this->ledgerClient->sendBalanceRequest(getAccountName(), ledgerResult)
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        REQUIRE(ledgerResult.balance.getCurrencyCode() == "EUR");
        REQUIRE(ledgerResult.balance.getAmount() >= static_cast<int64_t>(10000));
    }

    /*
     * Get the counter of the server with a name, 0 for a name that the server does not report.
     */
    [[nodiscard]] uint64_t getCounter(const std::string &name) const
    {
        // look the name up in the statistics of the control endpoint
        const std::vector<ControlMessages::ControlStatistic> controlStatistics
            = this->ledgerServer->getControlStatistics();
        uint64_t value = 0;
        std::for_each(controlStatistics.cbegin(),
                      controlStatistics.cend(),
                      [&name, &value](const ControlMessages::ControlStatistic &controlStatistic) {
                          if (controlStatistic.name == name) {
                              value = controlStatistic.value;
                          }
                      });
        return value;
    }

    /*
     * Get the message type of the response of a request type, UNKNOWN for a type that is no request.
     */
    [[nodiscard]] static LedgerDefinitions::LedgerMessageType getResponseType(
        const LedgerDefinitions::LedgerMessageType requestType)
    {
        // pairs of section 10
        switch (requestType) {
        case LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST: {
            return LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE;
        }
        case LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST: {
            return LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE;
        }
        case LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST: {
            return LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE;
        }
        case LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST: {
            return LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE;
        }
        default: {
            return LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE;
        }
        }
    }

    /*
     * Get a valid body of every request type, with the token of the client.
     */
    [[nodiscard]] std::vector<uint8_t> getValidBody(
        const LedgerDefinitions::LedgerMessageType requestType) const
    {
        // keys of the examples
        const std::vector<uint8_t> requestKey(LedgerDefinitions::REQUEST_KEY_SIZE, 0x31);
        const std::vector<uint8_t> holdKey(LedgerDefinitions::HOLD_KEY_SIZE, 0x32);
        const std::vector<uint8_t> &token = this->ledgerClient->getToken();
        const Money::Money amount(100, "EUR");
        switch (requestType) {
        case LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST: {
            return LedgerMessages::LoginRequest("alice", this->password).getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST: {
            return LedgerMessages::OpenAccountRequest(requestKey,
                                                      getOtherAccountName(),
                                                      amount,
                                                      token)
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST: {
            return LedgerMessages::DepositRequest(requestKey, getAccountName(), amount, token)
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST: {
            return LedgerMessages::WithdrawRequest(requestKey, getAccountName(), amount, token)
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST: {
            return LedgerMessages::TransferRequest(requestKey,
                                                   getAccountName(),
                                                   getOtherAccountName(),
                                                   amount,
                                                   token)
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST: {
            return LedgerMessages::BalanceRequest(getAccountName(), token).getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST: {
            return LedgerMessages::StatementRequest(getAccountName(), 0, 10, token).getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::HOLD_REQUEST: {
            return LedgerMessages::HoldRequest(requestKey, holdKey, getAccountName(), amount, "alice")
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST: {
            return LedgerMessages::CreditRequest(requestKey, holdKey, getAccountName(), amount)
                .getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST: {
            return LedgerMessages::SettleRequest(requestKey, holdKey).getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST: {
            return LedgerMessages::ReverseRequest(requestKey, holdKey).getBytes();
        }
        case LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST: {
            return LedgerMessages::AuditRangeRequest(1, 10).getBytes();
        }
        default: {
            return std::vector<uint8_t>();
        }
        }
    }

    /*
     * Get the request types of the ledger in the order of the catalogue.
     */
    [[nodiscard]] static std::vector<LedgerDefinitions::LedgerMessageType> getRequestTypes()
    {
        // every type that a client may send
        return {LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST,
                LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST,
                LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST,
                LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST,
                LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST,
                LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST,
                LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST,
                LedgerDefinitions::LedgerMessageType::HOLD_REQUEST,
                LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST,
                LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST,
                LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST,
                LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST};
    }

    /*
     * Get the damaged copies of a valid body: nothing, nil, an empty array, a cut, a byte too many and bombs.
     */
    [[nodiscard]] static std::vector<std::vector<uint8_t>> getDamagedBodies(
        const std::vector<uint8_t> &validBody)
    {
        // each one breaks the message in another way
        std::vector<std::vector<uint8_t>> bodies;
        bodies.push_back(std::vector<uint8_t>());
        bodies.push_back({0xC0});
        bodies.push_back({0x90});
        bodies.push_back({0xC1});
        bodies.push_back(std::vector<uint8_t>(validBody.begin(), validBody.end() - 1));
        bodies.push_back(std::vector<uint8_t>(validBody.begin(), validBody.begin() + 1));
        std::vector<uint8_t> trailing(validBody);
        trailing.push_back(0x00);
        bodies.push_back(trailing);
        bodies.push_back({0xDD, 0xFF, 0xFF, 0xFF, 0xFF});
        bodies.push_back({0xDF, 0xFF, 0xFF, 0xFF, 0xFF});
        bodies.push_back({0x92, 0xDB, 0xFF, 0xFF, 0xFF, 0xFF, 0x61});
        bodies.push_back({0x92, 0xC6, 0x00, 0x01, 0x11, 0x70, 0x01, 0x02});
        bodies.push_back(std::vector<uint8_t>(std::min(static_cast<size_t>(1000),
                                                       Settings::MaximumMessageSize / 2),
                                              0x91));
        return bodies;
    }

    /*
     * Send every damaged copy of the body of every request type: each is answered with MALFORMED_PAYLOAD and counted.
     * The next valid client is served.
     */
    void attackMalformedBodies()
    {
        // every request type in the order of the catalogue
        const std::vector<LedgerDefinitions::LedgerMessageType> requestTypes = getRequestTypes();
        std::for_each(
            requestTypes.cbegin(),
            requestTypes.cend(),
            [this](const LedgerDefinitions::LedgerMessageType requestType) {
                // the valid body is answered with a response of its type, not with an error
                const uint16_t messageType = LedgerDefinitions::fromLedgerMessageType(requestType);
                const std::vector<uint8_t> validBody = this->getValidBody(requestType);
                INFO(LedgerDefinitions::getLedgerMessageTypeText(requestType));
                REQUIRE_FALSE(validBody.empty());
                if (requestType == LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST) {
                    REQUIRE(this->getLoginResponse().getValid());
                } else {
                    REQUIRE_FALSE(
                        this->getAnswerStatus(messageType, validBody, getResponseType(requestType))
                        == LedgerDefinitions::LedgerStatusType::UNKNOWN);
                }

                // every damaged copy is refused and counted
                const std::vector<std::vector<uint8_t>> damagedBodies = getDamagedBodies(validBody);
                std::for_each(damagedBodies.cbegin(),
                              damagedBodies.cend(),
                              [this, messageType](const std::vector<uint8_t> &damagedBody) {
                                  INFO("damaged body of " << damagedBody.size() << " bytes");
                                  const uint64_t malformedCount = this->getCounter("malformed");
                                  this->requireErrorResponse(
                                      messageType,
                                      damagedBody,
                                      Definitions::MessageStatusType::MALFORMED_PAYLOAD);
                                  REQUIRE(this->getCounter("malformed") == malformedCount + 1);
                                  this->requireServed();
                              });
            });
    }

    /*
     * Send the reserved types, the types of the responses and the types outside the ledger range as requests.
     */
    void attackReservedTypes()
    {
        // types without a request of the ledger, with a valid body of a balance request
        const std::vector<uint16_t> messageTypes = {0x0100, 0x0102, 0x0104, 0x0106, 0x0108, 0x010A,
                                                    0x010C, 0x010E, 0x0110, 0x0112, 0x0114, 0x0116,
                                                    0x0118, 0x0119, 0x011A, 0x011B, 0x01FF, 0x0200,
                                                    0x0001, 0x0003, 0xFFFF};
        const std::vector<uint8_t> body = this->getValidBody(
            LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST);

        // every type is refused before the body is read and is not counted as a malformed body
        std::for_each(
            messageTypes.cbegin(), messageTypes.cend(), [this, &body](const uint16_t messageType) {
                INFO("message type " << messageType);
                const uint64_t malformedCount = this->getCounter("malformed");
                this->requireErrorResponse(messageType,
                                           body,
                                           Definitions::MessageStatusType::UNSUPPORTED_MESSAGE_TYPE);
                REQUIRE(this->getCounter("malformed") == malformedCount);
                this->requireServed();
            });
    }

    /*
     * Send numbers at the edge of their range: the largest line count and entry id, an audit range of 2^64 records.
     */
    void attackHostileNumbers(const bool secured)
    {
        // an account with more entries than the page of a statement holds
        LedgerClient::LedgerResult ledgerResult;
        static constexpr size_t depositCount = 130;
        for (size_t depositIndex = 0; depositIndex < depositCount; ++depositIndex) {
            REQUIRE(this->ledgerClient->sendDepositRequest(getAccountName(),
                                                           Money::Money(1, "EUR"),
                                                           std::vector<uint8_t>(),
                                                           ledgerResult)
                    == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        }

        // the page is shortened to the limits of the build, the rest is announced with more
        const std::vector<uint8_t> &token = this->ledgerClient->getToken();
        uint16_t answerMessageType = 0;
        std::vector<uint8_t> answerBody;
        this->sendBody(LedgerDefinitions::fromLedgerMessageType(
                           LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST),
                       LedgerMessages::StatementRequest(getAccountName(),
                                                        0,
                                                        std::numeric_limits<uint32_t>::max(),
                                                        token)
                           .getBytes(),
                       answerMessageType,
                       answerBody);
        REQUIRE(answerMessageType
                == LedgerDefinitions::fromLedgerMessageType(
                    LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE));
        const LedgerMessages::StatementResponse page(answerBody.data(), answerBody.size());
        REQUIRE(page.getValid());
        REQUIRE(page.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        REQUIRE(page.getStatementLines().size() >= static_cast<size_t>(1));
        REQUIRE(page.getStatementLines().size() <= LedgerSettings::MAXIMUM_STATEMENT_LINE_COUNT);
        REQUIRE(page.getStatementLines().size() <= Settings::MaximumArraySize);
        REQUIRE(page.getMore());
        REQUIRE(page.getStatementLines().front().entryId == 1ULL);

        // after the last entry id nothing is left
        this->sendBody(LedgerDefinitions::fromLedgerMessageType(
                           LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST),
                       LedgerMessages::StatementRequest(getAccountName(),
                                                        static_cast<uint64_t>(
                                                            std::numeric_limits<int64_t>::max()),
                                                        5,
                                                        token)
                           .getBytes(),
                       answerMessageType,
                       answerBody);
        const LedgerMessages::StatementResponse empty(answerBody.data(), answerBody.size());
        REQUIRE(empty.getValid());
        REQUIRE(empty.getStatementLines().empty());
        REQUIRE_FALSE(empty.getMore());

        // an entry id above the range of the database answers with a valid response of the statement type
        REQUIRE_FALSE(this->getAnswerStatus(
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST),
                          LedgerMessages::StatementRequest(getAccountName(),
                                                           std::numeric_limits<uint64_t>::max(),
                                                           5,
                                                           token)
                              .getBytes(),
                          LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE)
                      == LedgerDefinitions::LedgerStatusType::UNKNOWN);

        // a page of no lines is answered with a status, never with a crash
        REQUIRE_FALSE(
            this->getAnswerStatus(LedgerDefinitions::fromLedgerMessageType(
                                      LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST),
                                  LedgerMessages::StatementRequest(getAccountName(), 0, 0, token)
                                      .getBytes(),
                                  LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN);

        // an audit range of 2^64 records is shortened to the records of one response, or refused by role
        const uint16_t auditType = LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST);
        this->sendBody(auditType,
                       LedgerMessages::AuditRangeRequest(static_cast<uint64_t>(1),
                                                         std::numeric_limits<uint64_t>::max())
                           .getBytes(),
                       answerMessageType,
                       answerBody);
        REQUIRE(answerMessageType
                == LedgerDefinitions::fromLedgerMessageType(
                    LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE));
        const LedgerMessages::AuditRangeResponse range(answerBody.data(), answerBody.size());
        REQUIRE(range.getValid());
        if (secured) {
            REQUIRE(range.getLedgerStatusType()
                    == LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED);
            REQUIRE(range.getAuditRecords().empty());
        } else {
            REQUIRE(range.getLedgerStatusType() == LedgerDefinitions::LedgerStatusType::ACCEPTED);
            REQUIRE(range.getAuditRecords().size() <= LedgerSettings::MAXIMUM_AUDIT_RANGE_COUNT);
            REQUIRE(range.getAuditRecords().size() <= Settings::MaximumArraySize);
            if (Settings::MaximumMessageSize > static_cast<size_t>(4096)) {
                REQUIRE_FALSE(range.getAuditRecords().empty());
            }
        }

        // sequence 0 does not exist, so a range from 0 is refused as invalid
        REQUIRE_FALSE(this->getAnswerStatus(
                          auditType,
                          LedgerMessages::AuditRangeRequest(static_cast<uint64_t>(0),
                                                            std::numeric_limits<uint64_t>::max())
                              .getBytes(),
                          LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE)
                      == LedgerDefinitions::LedgerStatusType::ACCEPTED);

        // a range that ends before it starts and one at the end of the sequence numbers
        REQUIRE_FALSE(
            this->getAnswerStatus(auditType,
                                  LedgerMessages::AuditRangeRequest(10, 1).getBytes(),
                                  LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE)
            == LedgerDefinitions::LedgerStatusType::UNKNOWN);
        REQUIRE_FALSE(this->getAnswerStatus(
                          auditType,
                          LedgerMessages::AuditRangeRequest(std::numeric_limits<uint64_t>::max(),
                                                            std::numeric_limits<uint64_t>::max())
                              .getBytes(),
                          LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE)
                      == LedgerDefinitions::LedgerStatusType::UNKNOWN);
        this->requireServed();
    }

    /*
     * Send tokens that are too large, garbage, or cut: the largest one is a session problem, a larger one is malformed.
     */
    void attackTokens(const bool secured)
    {
        // a token above the maximum size does not decode and is counted
        const uint16_t balanceType = LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST);
        const uint64_t malformedCount = this->getCounter("malformed");
        const std::vector<uint8_t> oversizedToken(LedgerSettings::MAXIMUM_TOKEN_SIZE + 1, 0x41);
        this->requireErrorResponse(balanceType,
                                   LedgerMessages::BalanceRequest(getAccountName(), oversizedToken)
                                       .getBytes(),
                                   Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        REQUIRE(this->getCounter("malformed") == malformedCount + 1);

        // a token of the largest size decodes, and it is no valid session under CURVE
        const std::vector<uint8_t> garbageToken(LedgerSettings::MAXIMUM_TOKEN_SIZE, 0x41);
        const LedgerDefinitions::LedgerStatusType garbageStatus = this->getAnswerStatus(
            balanceType,
            LedgerMessages::BalanceRequest(getAccountName(), garbageToken).getBytes(),
            LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE);
        REQUIRE_FALSE(garbageStatus == LedgerDefinitions::LedgerStatusType::UNKNOWN);
        if (secured) {
            REQUIRE_FALSE(garbageStatus == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        }

        // a token with one byte changed and no token at all
        std::vector<uint8_t> changedToken(this->ledgerClient->getToken());
        if (!changedToken.empty()) {
            changedToken.back() = static_cast<uint8_t>(changedToken.back() ^ 0x01);
            REQUIRE_FALSE(
                this->getAnswerStatus(balanceType,
                                      LedgerMessages::BalanceRequest(getAccountName(), changedToken)
                                          .getBytes(),
                                      LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE)
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        }
        const LedgerDefinitions::LedgerStatusType noTokenStatus = this->getAnswerStatus(
            balanceType,
            LedgerMessages::BalanceRequest(getAccountName(), std::vector<uint8_t>()).getBytes(),
            LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE);
        if (secured) {
            REQUIRE(noTokenStatus == LedgerDefinitions::LedgerStatusType::NOT_AUTHENTICATED);
        } else {
            REQUIRE(noTokenStatus == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        }
        this->requireServed();
    }

    /*
     * Send requests that decode and break a rule of the ledger: each is answered with its status.
     */
    void attackRules(const bool secured)
    {
        // amounts that are no amounts
        LedgerClient::LedgerResult ledgerResult;
        const std::vector<uint8_t> noKey;
        const LedgerDefinitions::LedgerStatusType invalidAmount
            = LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT;
        REQUIRE(this->ledgerClient->sendDepositRequest(getAccountName(),
                                                       Money::Money(0, "EUR"),
                                                       noKey,
                                                       ledgerResult)
                == invalidAmount);
        REQUIRE(this->ledgerClient->sendDepositRequest(getAccountName(),
                                                       Money::Money(-500, "EUR"),
                                                       noKey,
                                                       ledgerResult)
                == invalidAmount);
        REQUIRE(this->ledgerClient
                    ->sendWithdrawRequest(getAccountName(),
                                          Money::Money(std::numeric_limits<int64_t>::min(), "EUR"),
                                          noKey,
                                          ledgerResult)
                == invalidAmount);
        REQUIRE(
            this->ledgerClient->sendDepositRequest(getAccountName(),
                                                   Money::Money(LedgerSettings::MAXIMUM_AMOUNT + 1,
                                                                "EUR"),
                                                   noKey,
                                                   ledgerResult)
            == invalidAmount);
        REQUIRE(
            this->ledgerClient->sendDepositRequest(getAccountName(),
                                                   Money::Money(std::numeric_limits<int64_t>::max(),
                                                                "EUR"),
                                                   noKey,
                                                   ledgerResult)
            == invalidAmount);

        // accounts that do not exist, that break the naming rule, and a currency that is not the account's
        REQUIRE(this->ledgerClient->sendDepositRequest("no-such-account",
                                                       Money::Money(100, "EUR"),
                                                       noKey,
                                                       ledgerResult)
                == LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT);
        REQUIRE(this->ledgerClient->sendDepositRequest("Bad Name",
                                                       Money::Money(100, "EUR"),
                                                       noKey,
                                                       ledgerResult)
                == LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME);
        REQUIRE(this->ledgerClient->sendDepositRequest("@external:EUR",
                                                       Money::Money(100, "EUR"),
                                                       noKey,
                                                       ledgerResult)
                == (secured ? LedgerDefinitions::LedgerStatusType::NOT_AUTHORISED
                            : LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME));
        REQUIRE(this->ledgerClient->sendDepositRequest(getAccountName(),
                                                       Money::Money(100, "USD"),
                                                       noKey,
                                                       ledgerResult)
                == LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH);
        REQUIRE(this->ledgerClient->sendTransferRequest(getAccountName(),
                                                        getAccountName(),
                                                        Money::Money(100, "EUR"),
                                                        noKey,
                                                        ledgerResult)
                == LedgerDefinitions::LedgerStatusType::SAME_ACCOUNT);
        REQUIRE(this->ledgerClient->sendWithdrawRequest(getAccountName(),
                                                        Money::Money(LedgerSettings::MAXIMUM_AMOUNT,
                                                                     "EUR"),
                                                        noKey,
                                                        ledgerResult)
                == LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS);

        // the same request key with other content is a duplicate, with the same content it is the same answer
        const std::vector<uint8_t> requestKey(LedgerDefinitions::REQUEST_KEY_SIZE, 0x77);
        REQUIRE(this->ledgerClient->sendDepositRequest(getAccountName(),
                                                       Money::Money(100, "EUR"),
                                                       requestKey,
                                                       ledgerResult)
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        const uint64_t entryId = ledgerResult.entryId;
        REQUIRE(this->ledgerClient->sendDepositRequest(getAccountName(),
                                                       Money::Money(100, "EUR"),
                                                       requestKey,
                                                       ledgerResult)
                == LedgerDefinitions::LedgerStatusType::ACCEPTED);
        REQUIRE(ledgerResult.entryId == entryId);
        REQUIRE(this->ledgerClient->sendDepositRequest(getAccountName(),
                                                       Money::Money(101, "EUR"),
                                                       requestKey,
                                                       ledgerResult)
                == LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST);
        this->requireServed();
    }

    /*
     * Send a flood of damaged requests one after the other: all are refused and counted, and the shard serves on.
     */
    void attackFlood()
    {
        // the damaged bodies of a transfer one after the other, each is answered before the next goes out
        static constexpr size_t floodCount = 300;
        const uint64_t malformedCount = this->getCounter("malformed");
        const uint16_t transferType = LedgerDefinitions::fromLedgerMessageType(
            LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST);
        const std::vector<uint8_t> validBody = this->getValidBody(
            LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST);
        const std::vector<std::vector<uint8_t>> damagedBodies = getDamagedBodies(validBody);
        for (size_t floodIndex = 0; floodIndex < floodCount; ++floodIndex) {
            this->requireErrorResponse(transferType,
                                       damagedBodies.at(floodIndex % damagedBodies.size()),
                                       Definitions::MessageStatusType::MALFORMED_PAYLOAD);
        }

        // every one is counted and the next valid client is served
        REQUIRE(this->getCounter("malformed") == malformedCount + floodCount);
        this->requireServed();
    }

    /*
     * Send bytes that are no envelope through a socket of the test.
     * They are garbage, valid MessagePack that is no envelope, an empty frame or too many frames.
     */
    void attackRawFrames()
    {
        // a plain DEALER, which a CURVE shard never lets through
        Socket::Socket dealer(*this->clientContext, Definitions::SocketType::DEALER, "hostile");
        REQUIRE(dealer.open() == Definitions::SocketStatusType::OPENED);
        REQUIRE(dealer.connect(this->ledgerServer->getEndpoint())
                == Definitions::SocketStatusType::CONNECTED);
        const std::vector<std::vector<uint8_t>> frames = {std::vector<uint8_t>(),
                                                          {0x00},
                                                          {0xC1},
                                                          {0x91, 0x01},
                                                          {0x95, 0x01, 0x01, 0x01, 0x01, 0xC0},
                                                          std::vector<uint8_t>(4096, 0xFF),
                                                          {0xDD, 0xFF, 0xFF, 0xFF, 0xFF}};
        std::for_each(frames.cbegin(), frames.cend(), [&dealer](const std::vector<uint8_t> &frame) {
            std::vector<zmq::message_t> message;
            message.emplace_back(frame.data(), frame.size());
            [[maybe_unused]] const Definitions::SocketStatusType sendStatusType
                = dealer.send(message, true);
        });

        // more frames than a message may have
        std::vector<zmq::message_t> longMessage;
        for (size_t frameIndex = 0; frameIndex < Settings::MaximumFrameCount + 2; ++frameIndex) {
            longMessage.emplace_back("x", 1);
        }
        [[maybe_unused]] const Definitions::SocketStatusType longStatusType
            = dealer.send(longMessage, true);

        // an answer of the shard is read if one comes, then the next valid client is served
        std::vector<zmq::message_t> received;
        [[maybe_unused]] const bool answered = TestSupport::waitFor([&dealer, &received]() {
            return dealer.receive(received, true) == Definitions::SocketStatusType::RECEIVED;
        });
        this->requireServed();
    }

    // delete copy and move operators
    TestLedgerHostile(const TestLedgerHostile &other) = delete;
    TestLedgerHostile &operator=(const TestLedgerHostile &other) = delete;
    TestLedgerHostile(TestLedgerHostile &&other) noexcept = delete;
    TestLedgerHostile &operator=(TestLedgerHostile &&other) noexcept = delete;

protected:
    const std::string databasePath;                           // database file of the shard
    const std::string serverKeyName;                          // name of the key pair of the shard
    const std::string clientKeyName;                          // name of the key pair of the client
    const std::string password;                               // password of the user alice
    HostClock::HostClock hostClock;                           // clock of the shard and the client
    std::unique_ptr<Context::Context> serverContext;          // context of the shard
    std::unique_ptr<Context::Context> clientContext;          // context of the client
    std::unique_ptr<LedgerServer::LedgerServer> ledgerServer; // shard under attack
    std::unique_ptr<LedgerClient::LedgerClient> ledgerClient; // client of the valid requests
    bool secured;           // shard and client use CURVE, a login gives the token of the client
    uint64_t lastRequestId; // request id of the last send of sendBody
};

TEST_CASE_METHOD(TestLedgerHostile,
                 "Damaged bodies of every request type are refused in the lab mode",
                 "[LedgerHostile][testMalformedBodies]")
{
    // send damaged bodies of every request type to a shard in the lab mode
    start(false);
    attackMalformedBodies();
}

TEST_CASE_METHOD(TestLedgerHostile,
                 "Damaged bodies of every request type are refused under CURVE",
                 "[LedgerHostile][testMalformedBodiesSecured]")
{
    // send damaged bodies of every request type to a secured shard
    start(true);
    attackMalformedBodies();
}

TEST_CASE_METHOD(TestLedgerHostile,
                 "Reserved and foreign message types are unsupported in the lab mode",
                 "[LedgerHostile][testReservedTypes]")
{
    // send reserved and foreign message types to a shard in the lab mode
    start(false);
    attackReservedTypes();
}

TEST_CASE_METHOD(TestLedgerHostile,
                 "Reserved and foreign message types are unsupported under CURVE",
                 "[LedgerHostile][testReservedTypesSecured]")
{
    // send reserved and foreign message types to a secured shard
    start(true);
    attackReservedTypes();
}

TEST_CASE_METHOD(TestLedgerHostile,
                 "Numbers at the edge of their range are answered in the lab mode",
                 "[LedgerHostile][testHostileNumbers]")
{
    // send numbers at the edge of their range to a shard in the lab mode
    start(false);
    attackHostileNumbers(false);
}

TEST_CASE_METHOD(TestLedgerHostile,
                 "Numbers at the edge of their range are answered under CURVE",
                 "[LedgerHostile][testHostileNumbersSecured]")
{
    // send numbers at the edge of their range to a secured shard
    start(true);
    attackHostileNumbers(true);
}

TEST_CASE_METHOD(TestLedgerHostile,
                 "Oversized and garbage tokens are refused in the lab mode",
                 "[LedgerHostile][testTokens]")
{
    // send oversized and garbage tokens to a shard in the lab mode
    start(false);
    attackTokens(false);
}

TEST_CASE_METHOD(TestLedgerHostile,
                 "Oversized and garbage tokens are refused under CURVE",
                 "[LedgerHostile][testTokensSecured]")
{
    // send oversized and garbage tokens to a secured shard
    start(true);
    attackTokens(true);
}

TEST_CASE_METHOD(TestLedgerHostile,
                 "Requests that break a rule of the ledger get their status in the lab mode",
                 "[LedgerHostile][testRules]")
{
    // send requests that break a rule to a shard in the lab mode
    start(false);
    attackRules(false);
}

TEST_CASE_METHOD(TestLedgerHostile,
                 "Requests that break a rule of the ledger get their status under CURVE",
                 "[LedgerHostile][testRulesSecured]")
{
    // send requests that break a rule to a secured shard
    start(true);
    attackRules(true);
}

TEST_CASE_METHOD(TestLedgerHostile,
                 "A flood of damaged requests does not stop the shard in the lab mode",
                 "[LedgerHostile][testFlood]")
{
    // flood a shard in the lab mode with damaged requests
    start(false);
    attackFlood();
}

TEST_CASE_METHOD(TestLedgerHostile,
                 "A flood of damaged requests does not stop the shard under CURVE",
                 "[LedgerHostile][testFloodSecured]")
{
    // flood a secured shard with damaged requests
    start(true);
    attackFlood();
}

TEST_CASE_METHOD(TestLedgerHostile,
                 "Frames that are no envelope do not stop the shard in the lab mode",
                 "[LedgerHostile][testRawFrames]")
{
    // send frames that are no envelope to a shard in the lab mode
    start(false);
    attackRawFrames();
}

TEST_CASE_METHOD(TestLedgerHostile,
                 "A peer without CURVE is not let through and the shard serves on",
                 "[LedgerHostile][testRawFramesSecured]")
{
    // send frames of a peer without CURVE to a secured shard
    start(true);
    const uint64_t allowedCount = getCounter("zap_allowed");
    attackRawFrames();

    // check that the handshake never completed, so ZAP was not even asked
    REQUIRE(getCounter("zap_allowed") == allowedCount);
    REQUIRE(getCounter("requests") >= getCounter("posted"));
}
