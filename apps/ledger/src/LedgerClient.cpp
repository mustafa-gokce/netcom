#include "../include/LedgerClient.h"

#include <algorithm>
#include <cctype>

#include <zmq.hpp>

#include "../../../core/include/Definitions.h"
#include "../../../core/include/Endpoint.h"
#include "../../../core/include/Settings.h"
#include "../../../core/include/Utils.h"
#include "../../../message/include/ControlMessages.h"
#include "../../../security/include/Crypto.h"
#include "../../../security/include/KeyStore.h"
#include "../../../transport/include/Poller.h"
#include "../../../transport/include/SocketOptions.h"
#include "../include/LedgerMessages.h"
#include "../include/LedgerSettings.h"

namespace netcom::LedgerClient {

namespace {

/*
 * Get whether a text is a number of digits only.
 */
[[nodiscard]] bool getDigitsOnly(const std::string &text)
{
    // text must not be empty and hold no other character
    return !text.empty() && std::all_of(text.cbegin(), text.cend(), [](const char character) {
        return std::isdigit(static_cast<uint8_t>(character)) != 0;
    });
}

/*
 * Get whether a text is an endpoint that a request client may connect to.
 */
[[nodiscard]] bool getEndpointValid(const std::string &endpoint)
{
    // TCP, in-process and inter-process endpoints are the transports of the ledger
    static const std::string ipcPrefix = "ipc://";
    const bool ipcEndpoint = endpoint.size() > ipcPrefix.size()
                             && endpoint.compare(0, ipcPrefix.size(), ipcPrefix) == 0;
    return Endpoint::isTcpEndpoint(endpoint) || Endpoint::isInprocEndpoint(endpoint) || ipcEndpoint;
}

/*
 * Get the ledger status of an error response, which no ledger answer carries.
 */
[[nodiscard]] LedgerDefinitions::LedgerStatusType getErrorLedgerStatusType(
    const Definitions::MessageStatusType messageStatusType)
{
    // a busy server asks for a later retry, every other refusal says that the request was no ledger message
    if (messageStatusType == Definitions::MessageStatusType::BUSY) {
        return LedgerDefinitions::LedgerStatusType::BUSY;
    }
    return LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
}

/*
 * Get the status that a typed call reports for an answer that did not decode.
 * The server answered something, so the request may have been applied.
 */
[[nodiscard]] LedgerDefinitions::LedgerStatusType getTypedStatusType(
    const LedgerDefinitions::LedgerStatusType ledgerStatusType)
{
    // an unreadable answer tells nothing about the request
    if (ledgerStatusType == LedgerDefinitions::LedgerStatusType::UNKNOWN) {
        return LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN;
    }
    return ledgerStatusType;
}

/*
 * Decode the answer of a server into the fields of a result and get its ledger status, UNKNOWN when it does not decode.
 */
[[nodiscard]] LedgerDefinitions::LedgerStatusType readAnswer(
    const ResponseCollector::ReceivedResponse &receivedResponse, LedgerResult &ledgerResult)
{
    // the message type of the answer tells how to read its body
    const uint8_t *data = receivedResponse.body.data();
    const size_t size = receivedResponse.body.size();
    switch (static_cast<LedgerDefinitions::LedgerMessageType>(receivedResponse.messageType)) {
    case LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE: {
        const LedgerMessages::LoginResponse loginResponse(data, size);
        if (!loginResponse.getValid()) {
            return LedgerDefinitions::LedgerStatusType::UNKNOWN;
        }
        ledgerResult.token = loginResponse.getToken();
        ledgerResult.expiryTime = loginResponse.getExpiryTime();
        return loginResponse.getLedgerStatusType();
    }
    case LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE: {
        const LedgerMessages::EntryResponse entryResponse(data, size);
        if (!entryResponse.getValid()) {
            return LedgerDefinitions::LedgerStatusType::UNKNOWN;
        }
        ledgerResult.entryId = entryResponse.getEntryId();
        ledgerResult.balance = entryResponse.getBalance();
        return entryResponse.getLedgerStatusType();
    }
    case LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE: {
        const LedgerMessages::BalanceResponse balanceResponse(data, size);
        if (!balanceResponse.getValid()) {
            return LedgerDefinitions::LedgerStatusType::UNKNOWN;
        }
        ledgerResult.balance = balanceResponse.getBalance();
        ledgerResult.heldAmount = balanceResponse.getHeldAmount();
        return balanceResponse.getLedgerStatusType();
    }
    case LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE: {
        const LedgerMessages::StatementResponse statementResponse(data, size);
        if (!statementResponse.getValid()) {
            return LedgerDefinitions::LedgerStatusType::UNKNOWN;
        }
        ledgerResult.statementLines = statementResponse.getStatementLines();
        ledgerResult.more = statementResponse.getMore();
        return statementResponse.getLedgerStatusType();
    }
    default: {
        break;
    }
    }

    // an error response of the transport names the refused request
    if (receivedResponse.messageType
        == Definitions::fromMessageType(Definitions::MessageType::ERROR_RESPONSE)) {
        const ControlMessages::ErrorResponse errorResponse(data, size);
        if (!errorResponse.getValid()) {
            return LedgerDefinitions::LedgerStatusType::UNKNOWN;
        }
        return getErrorLedgerStatusType(errorResponse.getRefusedMessageStatusType());
    }

    // any other message type is no answer of the ledger
    return LedgerDefinitions::LedgerStatusType::UNKNOWN;
}

} // namespace

std::string getShardName(const size_t shardIndex)
{
    // expose the name of the shard, such as shard-1
    return std::string(LedgerSettings::SHARD_NAME_PREFIX) + std::to_string(shardIndex);
}

std::vector<std::vector<std::string>> getDefaultShardEndpoints(const size_t shardCount)
{
    // shard N listens on the port 5570 plus N
    std::vector<std::vector<std::string>> shardEndpoints;
    size_t shardIndex = 0;
    while (shardIndex < shardCount) {
        const uint16_t port = static_cast<uint16_t>(LedgerSettings::SERVER_PORT + shardIndex);
        shardEndpoints.push_back(
            std::vector<std::string>(1,
                                     std::string(LedgerSettings::ENDPOINT_PREFIX)
                                         + std::to_string(port)));
        ++shardIndex;
    }

    // expose the endpoints
    return shardEndpoints;
}

std::vector<std::string> getDefaultAuditEndpoints(const size_t shardCount)
{
    // shard N publishes on the port 5572 plus N
    std::vector<std::string> auditEndpoints;
    size_t shardIndex = 0;
    while (shardIndex < shardCount) {
        const uint16_t port = static_cast<uint16_t>(LedgerSettings::AUDIT_PORT + shardIndex);
        auditEndpoints.push_back(std::string(LedgerSettings::ENDPOINT_PREFIX)
                                 + std::to_string(port));
        ++shardIndex;
    }

    // expose the endpoints
    return auditEndpoints;
}

bool parseShardEndpoints(const std::string_view text,
                         const size_t shardCount,
                         std::vector<std::vector<std::string>> &shardEndpoints,
                         std::string &reason)
{
    // text must name an endpoint
    if (text.empty()) {
        reason = "the list of shard endpoints is empty";
        return false;
    }

    // walk over the comma separated items
    std::vector<std::vector<std::string>> parsedEndpoints(shardCount);
    size_t itemStart = 0;
    while (itemStart <= text.size()) {
        // item ends at the next comma or at the end of the text
        const size_t commaPosition = text.find(',', itemStart);
        const size_t itemEnd = commaPosition == std::string_view::npos ? text.size()
                                                                       : commaPosition;
        const std::string item(text.substr(itemStart, itemEnd - itemStart));
        itemStart = itemEnd + 1;
        if (item.empty()) {
            reason = "the list of shard endpoints holds an empty item";
            return false;
        }

        // item is ENDPOINT for shard 0 or N=ENDPOINT
        size_t shardIndex = 0;
        std::string endpoint = item;
        const size_t equalPosition = item.find('=');
        if (equalPosition != std::string::npos) {
            const std::string indexText = item.substr(0, equalPosition);
            uint64_t parsedIndex = 0;
            if (!getDigitsOnly(indexText) || !Utils::parseUint64(indexText, parsedIndex)) {
                reason = "the shard index of the item " + item + " is not a number";
                return false;
            }
            if (parsedIndex >= shardCount) {
                reason = "the shard index of the item " + item + " is not below the shard count "
                         + std::to_string(shardCount);
                return false;
            }
            shardIndex = static_cast<size_t>(parsedIndex);
            endpoint = item.substr(equalPosition + 1);
        }

        // endpoint must be one that a client connects to
        if (!getEndpointValid(endpoint)) {
            reason = "the endpoint of the item " + item
                     + " is not a TCP, in-process or IPC endpoint";
            return false;
        }
        if (shardIndex >= shardCount) {
            reason = "the item " + item + " belongs to a shard that does not exist";
            return false;
        }
        parsedEndpoints.at(shardIndex).push_back(endpoint);
    }

    // every shard needs one endpoint at least
    size_t shardIndex = 0;
    while (shardIndex < shardCount) {
        if (parsedEndpoints.at(shardIndex).empty()) {
            reason = "the shard " + std::to_string(shardIndex) + " has no endpoint";
            return false;
        }
        ++shardIndex;
    }

    // endpoints parsed successfully
    shardEndpoints = parsedEndpoints;
    return true;
}

LedgerClient::LedgerClient(Context::Context &context,
                           const Clock::Clock &clock,
                           const LedgerClientOptions &ledgerClientOptions)
    : context(context)
    , clock(clock)
    , ledgerClientOptions(ledgerClientOptions)
    , shardMap(LedgerSettings::SHARD_MAP_SEED, LedgerSettings::SHARD_VIRTUAL_NODE_COUNT)
    , shardCollectors()
    , shardClients()
    , clearingCollector()
    , clearingClient()
    , token()
    , busyRetryPolicy(ledgerClientOptions.seed)
{
    // place the shards on the ring, so the routing works before the open
    size_t shardIndex = 0;
    while (shardIndex < this->ledgerClientOptions.shardEndpoints.size()) {
        [[maybe_unused]] const bool added = this->shardMap.addShard(getShardName(shardIndex));
        ++shardIndex;
    }
}

LedgerClient::~LedgerClient()
{
    // invoke clean up procedure
    this->close();
}

bool LedgerClient::open()
{
    // client must have a shard to talk to
    if (this->ledgerClientOptions.shardEndpoints.empty()) {
        // warn the user
        Utils::logWarning("Ledger client has no shard endpoint to connect to");

        // do not proceed further
        return false;
    }

    // client opens once
    if (!this->shardClients.empty()) {
        return true;
    }

    // a secured client loads its key pair and the public keys of the servers
    SocketOptions::SocketOptions shardOptions;
    SocketOptions::SocketOptions clearingOptions;
    if (this->ledgerClientOptions.secured) {
        const KeyStore::KeyStore keyStore(this->ledgerClientOptions.keyDirectory);
        CurveKeyPair::CurveKeyPair curveKeyPair;
        std::string serverPublicKey;
        std::string clearingPublicKey;
        const CurveKeys::KeyStatusType keyPairStatusType
            = keyStore.loadKeyPair(this->ledgerClientOptions.keyName, curveKeyPair);
        const CurveKeys::KeyStatusType serverKeyStatusType
            = keyStore.loadPublicKey(this->ledgerClientOptions.serverKeyName, serverPublicKey);
        const CurveKeys::KeyStatusType clearingKeyStatusType
            = this->ledgerClientOptions.clearingEndpoints.empty()
                  ? CurveKeys::KeyStatusType::VALID
                  : keyStore.loadPublicKey(std::string(LedgerSettings::CLEARING_KEY_NAME),
                                           clearingPublicKey);
        if (keyPairStatusType != CurveKeys::KeyStatusType::VALID
            || serverKeyStatusType != CurveKeys::KeyStatusType::VALID
            || clearingKeyStatusType != CurveKeys::KeyStatusType::VALID) {
            // warn the user
            const std::string warningMessage
                = "Ledger client can not load its keys from "
                  + this->ledgerClientOptions.keyDirectory + ": key pair "
                  + this->ledgerClientOptions.keyName + " "
                  + std::string(CurveKeys::fromKeyStatusType(keyPairStatusType)) + ", server key "
                  + this->ledgerClientOptions.serverKeyName + " "
                  + std::string(CurveKeys::fromKeyStatusType(serverKeyStatusType))
                  + ", clearing key "
                  + std::string(CurveKeys::fromKeyStatusType(clearingKeyStatusType));
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }

        // the servers of the shards and the clearing service have keys of their own
        shardOptions.mechanismType = Definitions::MechanismType::CURVE;
        shardOptions.curvePublicKey = curveKeyPair.publicKey;
        shardOptions.curveSecretKey = curveKeyPair.secretKey;
        shardOptions.curveServerKey = serverPublicKey;
        clearingOptions = shardOptions;
        clearingOptions.curveServerKey = clearingPublicKey;
    }

    // one request client per shard, each with a handler of its own so request ids never mix
    size_t shardIndex = 0;
    while (shardIndex < this->ledgerClientOptions.shardEndpoints.size()) {
        this->shardCollectors.push_back(std::unique_ptr<ResponseCollector::ResponseCollector>(
            new ResponseCollector::ResponseCollector()));
        this->shardClients.push_back(std::unique_ptr<RequestClient::RequestClient>(
            new RequestClient::RequestClient(this->context,
                                             this->clock,
                                             *this->shardCollectors.back(),
                                             "ledger-" + getShardName(shardIndex),
                                             this->ledgerClientOptions.shardEndpoints.at(shardIndex),
                                             this->ledgerClientOptions.seed
                                                 + static_cast<uint32_t>(shardIndex))));
        if (this->shardClients.back()->open(shardOptions)
            != Definitions::SocketStatusType::CONNECTED) {
            // warn the user
            const std::string warningMessage = "Ledger client can not open its client of "
                                               + getShardName(shardIndex);
            Utils::logWarning(warningMessage);

            // do not proceed further
            this->close();
            return false;
        }
        ++shardIndex;
    }

    // the clearing service is optional
    if (!this->ledgerClientOptions.clearingEndpoints.empty()) {
        this->clearingCollector.reset(new ResponseCollector::ResponseCollector());
        this->clearingClient.reset(
            new RequestClient::RequestClient(this->context,
                                             this->clock,
                                             *this->clearingCollector,
                                             "ledger-clearing",
                                             this->ledgerClientOptions.clearingEndpoints,
                                             this->ledgerClientOptions.seed
                                                 + static_cast<uint32_t>(shardIndex)));
        if (this->clearingClient->open(clearingOptions)
            != Definitions::SocketStatusType::CONNECTED) {
            // warn the user
            Utils::logWarning("Ledger client can not open its client of the clearing service");

            // do not proceed further
            this->close();
            return false;
        }
    }

    // client opened successfully
    return true;
}

void LedgerClient::close()
{
    // close the request clients before their handlers go
    if (this->clearingClient != nullptr) {
        this->clearingClient->close();
    }
    std::for_each(this->shardClients.begin(),
                  this->shardClients.end(),
                  [](std::unique_ptr<RequestClient::RequestClient> &shardClient) {
                      shardClient->close();
                  });
    this->clearingClient.reset(nullptr);
    this->clearingCollector.reset(nullptr);
    this->shardClients.clear();
    this->shardCollectors.clear();
}

LedgerDefinitions::LedgerStatusType LedgerClient::sendLoginRequest(const std::string &userName,
                                                                   const std::string &password,
                                                                   LedgerResult &ledgerResult)
{
    // a login goes to the first shard, every shard accepts the users of its own database
    ledgerResult = LedgerResult();
    const LedgerMessages::LoginRequest loginRequest(userName, password);
    if (!loginRequest.getValid()) {
        ledgerResult.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
        return ledgerResult.ledgerStatusType;
    }
    ResponseCollector::ReceivedResponse receivedResponse;
    ledgerResult.ledgerStatusType = getTypedStatusType(
        this->sendMessage(0,
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST),
                          loginRequest.getBytes(),
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE),
                          receivedResponse,
                          ledgerResult));

    // keep the token of an accepted login
    if (ledgerResult.ledgerStatusType == LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        this->token = ledgerResult.token;
    }

    // expose the status
    return ledgerResult.ledgerStatusType;
}

LedgerDefinitions::LedgerStatusType LedgerClient::sendOpenAccountRequest(
    const std::string &accountName,
    const Money::Money &openingAmount,
    const std::vector<uint8_t> &requestKey,
    LedgerResult &ledgerResult)
{
    // request must carry a key
    ledgerResult = LedgerResult();
    if (!getRequestKeyOrRandom(requestKey, ledgerResult.requestKey)) {
        ledgerResult.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
        return ledgerResult.ledgerStatusType;
    }

    // request must build
    const LedgerMessages::OpenAccountRequest openAccountRequest(ledgerResult.requestKey,
                                                                accountName,
                                                                openingAmount,
                                                                this->token);
    if (!openAccountRequest.getValid()) {
        ledgerResult.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
        return ledgerResult.ledgerStatusType;
    }

    // an account lives on the shard that the ring gives for its name
    ResponseCollector::ReceivedResponse receivedResponse;
    ledgerResult.ledgerStatusType = getTypedStatusType(
        this->sendMessage(this->getShardIndex(accountName),
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST),
                          openAccountRequest.getBytes(),
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE),
                          receivedResponse,
                          ledgerResult));

    // expose the status
    return ledgerResult.ledgerStatusType;
}

LedgerDefinitions::LedgerStatusType LedgerClient::sendDepositRequest(
    const std::string &accountName,
    const Money::Money &amount,
    const std::vector<uint8_t> &requestKey,
    LedgerResult &ledgerResult)
{
    // request must carry a key
    ledgerResult = LedgerResult();
    if (!getRequestKeyOrRandom(requestKey, ledgerResult.requestKey)) {
        ledgerResult.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
        return ledgerResult.ledgerStatusType;
    }

    // request must build
    const LedgerMessages::DepositRequest depositRequest(ledgerResult.requestKey,
                                                        accountName,
                                                        amount,
                                                        this->token);
    if (!depositRequest.getValid()) {
        ledgerResult.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
        return ledgerResult.ledgerStatusType;
    }

    // send the request to the shard of the account
    ResponseCollector::ReceivedResponse receivedResponse;
    ledgerResult.ledgerStatusType = getTypedStatusType(
        this->sendMessage(this->getShardIndex(accountName),
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST),
                          depositRequest.getBytes(),
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE),
                          receivedResponse,
                          ledgerResult));

    // expose the status
    return ledgerResult.ledgerStatusType;
}

LedgerDefinitions::LedgerStatusType LedgerClient::sendWithdrawRequest(
    const std::string &accountName,
    const Money::Money &amount,
    const std::vector<uint8_t> &requestKey,
    LedgerResult &ledgerResult)
{
    // request must carry a key
    ledgerResult = LedgerResult();
    if (!getRequestKeyOrRandom(requestKey, ledgerResult.requestKey)) {
        ledgerResult.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
        return ledgerResult.ledgerStatusType;
    }

    // request must build
    const LedgerMessages::WithdrawRequest withdrawRequest(ledgerResult.requestKey,
                                                          accountName,
                                                          amount,
                                                          this->token);
    if (!withdrawRequest.getValid()) {
        ledgerResult.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
        return ledgerResult.ledgerStatusType;
    }

    // send the request to the shard of the account
    ResponseCollector::ReceivedResponse receivedResponse;
    ledgerResult.ledgerStatusType = getTypedStatusType(
        this->sendMessage(this->getShardIndex(accountName),
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST),
                          withdrawRequest.getBytes(),
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE),
                          receivedResponse,
                          ledgerResult));

    // expose the status
    return ledgerResult.ledgerStatusType;
}

LedgerDefinitions::LedgerStatusType LedgerClient::sendTransferRequest(
    const std::string &fromAccountName,
    const std::string &toAccountName,
    const Money::Money &amount,
    const std::vector<uint8_t> &requestKey,
    LedgerResult &ledgerResult)
{
    // request must carry a key
    ledgerResult = LedgerResult();
    if (!getRequestKeyOrRandom(requestKey, ledgerResult.requestKey)) {
        ledgerResult.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
        return ledgerResult.ledgerStatusType;
    }

    // request must build
    const LedgerMessages::TransferRequest transferRequest(ledgerResult.requestKey,
                                                          fromAccountName,
                                                          toAccountName,
                                                          amount,
                                                          this->token);
    if (!transferRequest.getValid()) {
        ledgerResult.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
        return ledgerResult.ledgerStatusType;
    }

    // accounts of one shard are moved by that shard, accounts of two shards by the clearing service
    const size_t fromShardIndex = this->getShardIndex(fromAccountName);
    const size_t toShardIndex = this->getShardIndex(toAccountName);
    size_t clientIndex = fromShardIndex;
    if (fromShardIndex != toShardIndex) {
        clientIndex = this->shardClients.size();
        if (this->clearingClient == nullptr) {
            // warn the user
            const std::string warningMessage
                = "Ledger client has no clearing service for the transfer from "
                  + getShardName(fromShardIndex) + " to " + getShardName(toShardIndex);
            Utils::logWarning(warningMessage);

            // do not proceed further
            ledgerResult.ledgerStatusType = LedgerDefinitions::LedgerStatusType::WRONG_SHARD;
            return ledgerResult.ledgerStatusType;
        }
    }

    // send the request
    ResponseCollector::ReceivedResponse receivedResponse;
    ledgerResult.ledgerStatusType = getTypedStatusType(
        this->sendMessage(clientIndex,
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST),
                          transferRequest.getBytes(),
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE),
                          receivedResponse,
                          ledgerResult));

    // expose the status
    return ledgerResult.ledgerStatusType;
}

LedgerDefinitions::LedgerStatusType LedgerClient::sendBalanceRequest(const std::string &accountName,
                                                                     LedgerResult &ledgerResult)
{
    // request must build
    ledgerResult = LedgerResult();
    const LedgerMessages::BalanceRequest balanceRequest(accountName, this->token);
    if (!balanceRequest.getValid()) {
        ledgerResult.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
        return ledgerResult.ledgerStatusType;
    }

    // a read has no key, a retry reads again
    ResponseCollector::ReceivedResponse receivedResponse;
    ledgerResult.ledgerStatusType = getTypedStatusType(
        this->sendMessage(this->getShardIndex(accountName),
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST),
                          balanceRequest.getBytes(),
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE),
                          receivedResponse,
                          ledgerResult));

    // expose the status
    return ledgerResult.ledgerStatusType;
}

LedgerDefinitions::LedgerStatusType LedgerClient::sendStatementRequest(
    const std::string &accountName,
    const uint64_t afterEntryId,
    const uint32_t maximumLineCount,
    LedgerResult &ledgerResult)
{
    // request must build
    ledgerResult = LedgerResult();
    const LedgerMessages::StatementRequest statementRequest(accountName,
                                                            afterEntryId,
                                                            maximumLineCount,
                                                            this->token);
    if (!statementRequest.getValid()) {
        ledgerResult.ledgerStatusType = LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
        return ledgerResult.ledgerStatusType;
    }

    // a read has no key, a retry reads again
    ResponseCollector::ReceivedResponse receivedResponse;
    ledgerResult.ledgerStatusType = getTypedStatusType(
        this->sendMessage(this->getShardIndex(accountName),
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST),
                          statementRequest.getBytes(),
                          LedgerDefinitions::fromLedgerMessageType(
                              LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE),
                          receivedResponse,
                          ledgerResult));

    // expose the status
    return ledgerResult.ledgerStatusType;
}

LedgerDefinitions::LedgerStatusType LedgerClient::sendBytes(const size_t shardIndex,
                                                            const uint16_t messageType,
                                                            const std::vector<uint8_t> &body,
                                                            uint16_t &answerMessageType,
                                                            std::vector<uint8_t> &answerBody,
                                                            LedgerResult &ledgerResult)
{
    // shard must exist
    ledgerResult = LedgerResult();
    answerMessageType = 0;
    answerBody.clear();
    if (shardIndex >= this->shardClients.size()) {
        // warn the user
        const std::string warningMessage = "Ledger client has no shard "
                                           + std::to_string(shardIndex) + " to send bytes to";
        Utils::logWarning(warningMessage);

        // do not proceed further
        ledgerResult.ledgerStatusType = LedgerDefinitions::LedgerStatusType::WRONG_SHARD;
        return ledgerResult.ledgerStatusType;
    }

    // send the bytes as they are, any answer is the answer
    static constexpr uint16_t anyMessageType = 0;
    ResponseCollector::ReceivedResponse receivedResponse;
    ledgerResult.ledgerStatusType = this->sendMessage(shardIndex,
                                                      messageType,
                                                      body,
                                                      anyMessageType,
                                                      receivedResponse,
                                                      ledgerResult);

    // expose the raw answer
    if (ledgerResult.ledgerStatusType != LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN) {
        answerMessageType = receivedResponse.messageType;
        answerBody = receivedResponse.body;
    }
    return ledgerResult.ledgerStatusType;
}

const std::vector<uint8_t> &LedgerClient::getToken() const
{
    // expose the token
    return this->token;
}

void LedgerClient::setToken(const std::vector<uint8_t> &token)
{
    // keep the token for the following requests
    this->token = token;
}

size_t LedgerClient::getShardIndex(const std::string &accountName) const
{
    // the ring gives the name of the shard
    std::string shardName;
    if (!this->shardMap.getShard(accountName, shardName)) {
        return 0;
    }

    // names are the prefix and the index
    size_t shardIndex = 0;
    while (shardIndex < this->ledgerClientOptions.shardEndpoints.size()) {
        if (getShardName(shardIndex) == shardName) {
            return shardIndex;
        }
        ++shardIndex;
    }

    // a ring without a known shard sends everything to the first one
    return 0;
}

size_t LedgerClient::getShardCount() const
{
    // expose the number of shards
    return this->ledgerClientOptions.shardEndpoints.size();
}

LedgerDefinitions::LedgerStatusType LedgerClient::sendMessage(
    const size_t clientIndex,
    const uint16_t messageType,
    const std::vector<uint8_t> &body,
    const uint16_t expectedMessageType,
    ResponseCollector::ReceivedResponse &receivedResponse,
    LedgerResult &ledgerResult)
{
    // client must be open
    RequestClient::RequestClient *requestClient = this->getRequestClient(clientIndex);
    ResponseCollector::ResponseCollector *responseCollector = this->getResponseCollector(
        clientIndex);
    if (requestClient == nullptr || responseCollector == nullptr) {
        // warn the user
        Utils::logWarning("Ledger client is not open, it has no request client for the request");

        // do not proceed further
        return LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN;
    }
    ledgerResult.shardName = clientIndex < this->shardClients.size() ? getShardName(clientIndex)
                                                                     : std::string("clearing");

    // send the request, a busy answer is sent again with a delay up to the maximum retries
    uint32_t busyCount = 0;
    while (true) {
        // request must be answered or end with a retry report
        const uint64_t reopenCountBefore = requestClient->getReopenCount();
        const std::string firstEndpoint = requestClient->getEndpoint();
        RetryReport::RetryReport retryReport;
        if (!this->exchange(*requestClient,
                            *responseCollector,
                            messageType,
                            body,
                            receivedResponse,
                            retryReport)) {
            ledgerResult.retryReport = retryReport;
            return LedgerDefinitions::LedgerStatusType::OUTCOME_UNKNOWN;
        }

        // an answered request reports its attempts from the reopens, one per timeout
        ledgerResult.retryReport = retryReport;
        ledgerResult.retryReport.attemptCount = static_cast<uint32_t>(
            1 + requestClient->getReopenCount() - reopenCountBefore);
        ledgerResult.retryReport.endpoints.clear();
        ledgerResult.retryReport.endpoints.push_back(firstEndpoint);
        if (requestClient->getEndpoint() != firstEndpoint) {
            ledgerResult.retryReport.endpoints.push_back(requestClient->getEndpoint());
        }

        // answer must be one of the expected type or an error response
        const uint16_t errorMessageType = Definitions::fromMessageType(
            Definitions::MessageType::ERROR_RESPONSE);
        const bool expected = expectedMessageType == 0
                              || receivedResponse.messageType == expectedMessageType
                              || receivedResponse.messageType == errorMessageType;
        LedgerDefinitions::LedgerStatusType ledgerStatusType
            = LedgerDefinitions::LedgerStatusType::UNKNOWN;
        if (expected) {
            ledgerStatusType = readAnswer(receivedResponse, ledgerResult);
        }

        // a busy answer is sent again until the retries are used up
        if (ledgerStatusType != LedgerDefinitions::LedgerStatusType::BUSY
            || this->busyRetryPolicy.getExhausted(busyCount)) {
            return ledgerStatusType;
        }
        this->waitFor(*requestClient, this->busyRetryPolicy.getDelay(busyCount));
        ++busyCount;
    }
}

bool LedgerClient::exchange(RequestClient::RequestClient &requestClient,
                            ResponseCollector::ResponseCollector &responseCollector,
                            const uint16_t messageType,
                            const std::vector<uint8_t> &body,
                            ResponseCollector::ReceivedResponse &receivedResponse,
                            RetryReport::RetryReport &retryReport)
{
    // answers of older requests are of no use
    std::vector<ResponseCollector::ReceivedResponse> staleResponses;
    std::vector<RetryReport::RetryReport> staleReports;
    responseCollector.takeResponses(staleResponses);
    responseCollector.takeRetryReports(staleReports);

    // request must leave
    uint64_t requestId = 0;
    const std::chrono::milliseconds startTime = this->clock.getTime();
    if (requestClient.sendRequest(messageType, body, requestId)
        == Definitions::RequestStatusType::REJECTED) {
        retryReport = RetryReport::RetryReport();
        retryReport.firstAttemptTime = startTime;
        retryReport.lastAttemptTime = startTime;
        retryReport.lastRequestStatusType = Definitions::RequestStatusType::REJECTED;
        return false;
    }

    // serve the socket until the request ends, the request client bounds the time with its retry policy
    Poller::Poller poller;
    const size_t socketIndex = poller.add(requestClient.getSocket(),
                                          Poller::PollEventType::READABLE);
    while (true) {
        // wait a short time for an answer
        const Poller::PollStatusType pollStatusType = poller.poll(Settings::POLL_PERIOD_MSEC);
        if (pollStatusType == Poller::PollStatusType::TERMINATED
            || pollStatusType == Poller::PollStatusType::FAILED || !Utils::getRunning()) {
            // give the request up, the caller reports it as unanswered
            [[maybe_unused]] const bool cancelled = requestClient.cancelRequest(requestId);
            const std::chrono::milliseconds endTime = this->clock.getTime();
            retryReport = RetryReport::RetryReport();
            retryReport.requestId = requestId;
            retryReport.waitedTime = endTime - startTime;
            retryReport.firstAttemptTime = startTime;
            retryReport.lastAttemptTime = endTime;
            retryReport.lastRequestStatusType = Definitions::RequestStatusType::CANCELLED;
            return false;
        }

        // receive what arrived
        if (pollStatusType == Poller::PollStatusType::READY && poller.getReadable(socketIndex)) {
            std::vector<zmq::message_t> frames;
            while (requestClient.getSocket().receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                    = requestClient.onReceivedMessage(frames);
            }
        }

        // send again what timed out and report what is exhausted
        requestClient.maintain(this->clock.getTime());

        // the answer of the request ends the wait, answers of other requests are dropped
        std::vector<ResponseCollector::ReceivedResponse> receivedResponses;
        responseCollector.takeResponses(receivedResponses);
        const std::vector<ResponseCollector::ReceivedResponse>::const_iterator answerIterator
            = std::find_if(receivedResponses.cbegin(),
                           receivedResponses.cend(),
                           [requestId](const ResponseCollector::ReceivedResponse &candidate) {
                               return candidate.requestId == requestId;
                           });
        if (answerIterator != receivedResponses.cend()) {
            receivedResponse = *answerIterator;
            retryReport = RetryReport::RetryReport();
            retryReport.requestId = requestId;
            retryReport.waitedTime = this->clock.getTime() - startTime;
            retryReport.firstAttemptTime = startTime;
            retryReport.lastAttemptTime = this->clock.getTime();
            retryReport.lastRequestStatusType = Definitions::RequestStatusType::ANSWERED;
            return true;
        }

        // the report of the request ends the wait without an answer
        std::vector<RetryReport::RetryReport> retryReports;
        responseCollector.takeRetryReports(retryReports);
        const std::vector<RetryReport::RetryReport>::const_iterator reportIterator
            = std::find_if(retryReports.cbegin(),
                           retryReports.cend(),
                           [requestId](const RetryReport::RetryReport &candidate) {
                               return candidate.requestId == requestId;
                           });
        if (reportIterator != retryReports.cend()) {
            retryReport = *reportIterator;
            return false;
        }
    }
}

void LedgerClient::waitFor(RequestClient::RequestClient &requestClient,
                           const std::chrono::milliseconds delay)
{
    // serve the socket while the delay passes, the clock decides when it ends
    const std::chrono::milliseconds endTime = this->clock.getTime() + delay;
    Poller::Poller poller;
    const size_t socketIndex = poller.add(requestClient.getSocket(),
                                          Poller::PollEventType::READABLE);
    while (this->clock.getTime() < endTime && Utils::getRunning()) {
        const Poller::PollStatusType pollStatusType = poller.poll(Settings::POLL_PERIOD_MSEC);
        if (pollStatusType == Poller::PollStatusType::TERMINATED
            || pollStatusType == Poller::PollStatusType::FAILED) {
            return;
        }

        // late answers of earlier requests are dropped
        if (pollStatusType == Poller::PollStatusType::READY && poller.getReadable(socketIndex)) {
            std::vector<zmq::message_t> frames;
            while (requestClient.getSocket().receive(frames, true)
                   == Definitions::SocketStatusType::RECEIVED) {
                [[maybe_unused]] const Definitions::MessageStatusType messageStatusType
                    = requestClient.onReceivedMessage(frames);
            }
        }
    }
}

bool LedgerClient::getRequestKeyOrRandom(const std::vector<uint8_t> &requestKey,
                                         std::vector<uint8_t> &usedRequestKey)
{
    // a key of the caller must have the size of the protocol
    if (!requestKey.empty()) {
        if (requestKey.size() != LedgerDefinitions::REQUEST_KEY_SIZE) {
            // warn the user
            const std::string warningMessage = "Ledger client refuses a request key of "
                                               + std::to_string(requestKey.size())
                                               + " bytes, a key has "
                                               + std::to_string(LedgerDefinitions::REQUEST_KEY_SIZE);
            Utils::logWarning(warningMessage);

            // do not proceed further
            return false;
        }
        usedRequestKey = requestKey;
        return true;
    }

    // a new request gets a random key, never the request id of the envelope
    const std::vector<uint8_t> randomKey = Crypto::getRandomBytes(
        LedgerDefinitions::REQUEST_KEY_SIZE);
    if (randomKey.size() != LedgerDefinitions::REQUEST_KEY_SIZE) {
        // warn the user
        Utils::logWarning("Ledger client can not get random bytes for a request key");

        // do not proceed further
        return false;
    }

    // key created successfully
    usedRequestKey = randomKey;
    return true;
}

RequestClient::RequestClient *LedgerClient::getRequestClient(const size_t clientIndex) const
{
    // the shards come first and the clearing service follows
    if (clientIndex < this->shardClients.size()) {
        return this->shardClients.at(clientIndex).get();
    }
    if (clientIndex == this->shardClients.size()) {
        return this->clearingClient.get();
    }
    return nullptr;
}

ResponseCollector::ResponseCollector *LedgerClient::getResponseCollector(
    const size_t clientIndex) const
{
    // the shards come first and the clearing service follows
    if (clientIndex < this->shardCollectors.size()) {
        return this->shardCollectors.at(clientIndex).get();
    }
    if (clientIndex == this->shardCollectors.size()) {
        return this->clearingCollector.get();
    }
    return nullptr;
}

} // namespace netcom::LedgerClient
