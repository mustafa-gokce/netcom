#ifndef NETCOM_LEDGER_CLIENT_H
#define NETCOM_LEDGER_CLIENT_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "../../../core/include/Clock.h"
#include "../../../core/include/RetryPolicy.h"
#include "../../../core/include/RetryReport.h"
#include "../../../patterns/include/RequestClient.h"
#include "../../../patterns/include/ShardMap.h"
#include "../../../transport/include/Context.h"
#include "../include/AccountBook.h"
#include "../include/LedgerDefinitions.h"
#include "../include/Money.h"
#include "../include/ResponseCollector.h"

namespace netcom::LedgerClient {

/*
 * Get the name of a shard, such as "shard-1".
 */
[[nodiscard]] std::string getShardName(size_t shardIndex);

/*
 * Get the default endpoint lists of the shards of the port table: shard N is tcp://127.0.0.1:(5570 + N).
 */
[[nodiscard]] std::vector<std::vector<std::string>> getDefaultShardEndpoints(size_t shardCount);

/*
 * Get the default audit feeds of the shards of the port table: shard N publishes on tcp://127.0.0.1:(5572 + N).
 */
[[nodiscard]] std::vector<std::string> getDefaultAuditEndpoints(size_t shardCount);

/*
 * Parse the endpoint lists of the shards from "ENDPOINT,..." or "N=ENDPOINT,..." (added in L063 and L067).
 * An item without a shard index belongs to shard 0; several items of one shard are its failover list in order.
 * Every shard below the shard count needs at least one endpoint; the reason of a refusal names the wrong item.
 */
[[nodiscard]] bool parseShardEndpoints(std::string_view text,
                                       size_t shardCount,
                                       std::vector<std::vector<std::string>> &shardEndpoints,
                                       std::string &reason);

/*
 * Options of a ledger client.
 */
struct LedgerClientOptions
{
    std::vector<std::vector<std::string>> shardEndpoints; // failover endpoint list of every shard
    std::vector<std::string> clearingEndpoints; // endpoints of the clearing service, empty for none
    bool secured = true;                        // CURVE client with the key pair of the key name
    std::string keyDirectory;                   // directory of the key files
    std::string keyName;                        // name of the key pair of the client
    std::string serverKeyName;                  // name of the public key of the servers
    uint32_t seed = 0;                          // seed of the retry jitter
};

/*
 * Result of one call of a ledger client, the fields that the answer of the request type fills.
 */
struct LedgerResult
{
    LedgerDefinitions::LedgerStatusType ledgerStatusType
        = LedgerDefinitions::LedgerStatusType::UNKNOWN; // answer of the server or OUTCOME_UNKNOWN
    std::vector<uint8_t> requestKey; // idempotency key that the request carried, for a retry by hand
    uint64_t entryId = 0;            // id of the posted entry
    Money::Money balance;            // balance after the entry or of a balance request
    Money::Money heldAmount;         // held part of the balance of a balance request
    std::vector<AccountBook::StatementLine> statementLines; // lines of a statement page
    bool more = false;                                      // later statement lines exist
    std::vector<uint8_t> token;                             // session token of a login
    std::chrono::milliseconds expiryTime
        = std::chrono::milliseconds::zero(); // wall time at which the token of a login expires
    std::string shardName;                   // shard or service that answered
    RetryReport::RetryReport retryReport;    // attempts, waits and endpoints of the request
};

class LedgerClient final
{
public:
    /*
     * Synchronous client of the ledger service, one RequestClient per shard and one for the clearing service.
     * An account goes to the shard that the ShardMap gives for its name.
     * A transfer between two shards goes to the clearing service.
     * A request is retried with the same envelope over the failover list of its shard.
     * A mutating request carries a random request key, so a retry or a second run with the same key is applied once.
     * A request without an answer within the retry policy ends with OUTCOME_UNKNOWN and its retry report.
     * Such a request may have been applied, and only a retry with the same request key tells.
     */
    explicit LedgerClient(Context::Context &context,
                          const Clock::Clock &clock,
                          const LedgerClientOptions &ledgerClientOptions);
    ~LedgerClient();

    // delete copy constructor and copy assignment operator
    LedgerClient(const LedgerClient &) = delete;
    LedgerClient &operator=(const LedgerClient &) = delete;

    // delete move constructor and move assignment operator
    LedgerClient(LedgerClient &&) = delete;
    LedgerClient &operator=(LedgerClient &&) = delete;

public:
    /*
     * Load the keys of a secured client and open the request clients, false with a warning on failure.
     */
    [[nodiscard]] bool open();

    /*
     * Close the request clients.
     */
    void close();

    /*
     * Send a login and keep the session token for the following requests.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType sendLoginRequest(const std::string &userName,
                                                                       const std::string &password,
                                                                       LedgerResult &ledgerResult);

    /*
     * Send the opening of an account, an empty request key is replaced by a random one.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType sendOpenAccountRequest(
        const std::string &accountName,
        const Money::Money &openingAmount,
        const std::vector<uint8_t> &requestKey,
        LedgerResult &ledgerResult);

    /*
     * Send a deposit, an empty request key is replaced by a random one.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType sendDepositRequest(
        const std::string &accountName,
        const Money::Money &amount,
        const std::vector<uint8_t> &requestKey,
        LedgerResult &ledgerResult);

    /*
     * Send a withdrawal, an empty request key is replaced by a random one.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType sendWithdrawRequest(
        const std::string &accountName,
        const Money::Money &amount,
        const std::vector<uint8_t> &requestKey,
        LedgerResult &ledgerResult);

    /*
     * Send a transfer to the shard of both accounts or to the clearing service, an empty request key is replaced.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType sendTransferRequest(
        const std::string &fromAccountName,
        const std::string &toAccountName,
        const Money::Money &amount,
        const std::vector<uint8_t> &requestKey,
        LedgerResult &ledgerResult);

    /*
     * Send a balance request.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType sendBalanceRequest(
        const std::string &accountName, LedgerResult &ledgerResult);

    /*
     * Send a statement request for the lines after an entry id.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType sendStatementRequest(
        const std::string &accountName,
        uint64_t afterEntryId,
        uint32_t maximumLineCount,
        LedgerResult &ledgerResult);

    /*
     * Send a body of any message type to a shard as it is, for the hostile tests, and get the raw answer.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType sendBytes(size_t shardIndex,
                                                                uint16_t messageType,
                                                                const std::vector<uint8_t> &body,
                                                                uint16_t &answerMessageType,
                                                                std::vector<uint8_t> &answerBody,
                                                                LedgerResult &ledgerResult);

public:
    /*
     * Get the session token of the last login, empty without one.
     */
    [[nodiscard]] const std::vector<uint8_t> &getToken() const;

    /*
     * Set the session token, such as one that a session file kept.
     */
    void setToken(const std::vector<uint8_t> &token);

    /*
     * Get the index of the shard of an account.
     */
    [[nodiscard]] size_t getShardIndex(const std::string &accountName) const;

    /*
     * Get the number of shards.
     */
    [[nodiscard]] size_t getShardCount() const;

private:
    /*
     * Send a body to the request client of a shard, or to the clearing service for the shard count, and wait for the end.
     * A busy answer is sent again with the same body, up to the maximum retries of Settings with the backoff of the policy.
     * Get UNKNOWN for an answer that does not decode, OUTCOME_UNKNOWN for a request without an answer.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType sendMessage(
        size_t clientIndex,
        uint16_t messageType,
        const std::vector<uint8_t> &body,
        uint16_t expectedMessageType,
        ResponseCollector::ReceivedResponse &receivedResponse,
        LedgerResult &ledgerResult);

    /*
     * Send one request to a request client and wait until it is answered or its retry report arrives.
     * Get true with the answer, false with the retry report of a request that ended without one.
     */
    [[nodiscard]] bool exchange(RequestClient::RequestClient &requestClient,
                                ResponseCollector::ResponseCollector &responseCollector,
                                uint16_t messageType,
                                const std::vector<uint8_t> &body,
                                ResponseCollector::ReceivedResponse &receivedResponse,
                                RetryReport::RetryReport &retryReport);

    /*
     * Wait for the delay of a retry while the socket of a request client is served.
     */
    void waitFor(RequestClient::RequestClient &requestClient, std::chrono::milliseconds delay);

    /*
     * Get the request key of a mutating request, a random one for an empty key, false for a key of the wrong size.
     */
    [[nodiscard]] static bool getRequestKeyOrRandom(const std::vector<uint8_t> &requestKey,
                                                    std::vector<uint8_t> &usedRequestKey);

    /*
     * Get the request client of an index, the clearing client for the shard count and null for none.
     */
    [[nodiscard]] RequestClient::RequestClient *getRequestClient(size_t clientIndex) const;

    /*
     * Get the response collector of an index, the clearing collector for the shard count and null for none.
     */
    [[nodiscard]] ResponseCollector::ResponseCollector *getResponseCollector(
        size_t clientIndex) const;

private:
    Context::Context &context;                     // reference for context
    const Clock::Clock &clock;                     // reference for clock
    const LedgerClientOptions ledgerClientOptions; // options of the client
    ShardMap::ShardMap shardMap;                   // shard of every account name
    std::vector<std::unique_ptr<ResponseCollector::ResponseCollector>>
        shardCollectors; // handler of the request client of every shard
    std::vector<std::unique_ptr<RequestClient::RequestClient>>
        shardClients; // request client of every shard
    std::unique_ptr<ResponseCollector::ResponseCollector>
        clearingCollector; // handler of the request client of the clearing service
    std::unique_ptr<RequestClient::RequestClient>
        clearingClient;         // request client of the clearing service, null without one
    std::vector<uint8_t> token; // session token of the last login
    RetryPolicy::RetryPolicy busyRetryPolicy; // delays between the sends of a busy answer
};

} // namespace netcom::LedgerClient

#endif // NETCOM_LEDGER_CLIENT_H
