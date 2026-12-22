#ifndef NETCOM_LEDGER_MESSAGES_H
#define NETCOM_LEDGER_MESSAGES_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "../../../message/include/ControlMessages.h"
#include "../include/AccountBook.h"
#include "../include/LedgerDefinitions.h"
#include "../include/Money.h"

namespace netcom::LedgerMessages {

class LoginRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request of a session token: [user name, password].
     * The password is never logged, stored or echoed; the server keeps only its libsodium hash.
     */
    explicit LoginRequest(const std::string &userName, const std::string &password);
    explicit LoginRequest(const uint8_t *data, size_t size);
    ~LoginRequest() = default;

    // default copy constructor and copy assignment operator
    LoginRequest(const LoginRequest &) = default;
    LoginRequest &operator=(const LoginRequest &) = default;

    // default move constructor and move assignment operator
    LoginRequest(LoginRequest &&) = default;
    LoginRequest &operator=(LoginRequest &&) = default;

public:
    /*
     * Get the user name.
     */
    [[nodiscard]] std::string getUserName() const;

    /*
     * Get the password, never logged.
     */
    [[nodiscard]] std::string getPassword() const;

private:
    std::string userName; // name of the user
    std::string password; // password of the user, never logged
};

class LoginResponse final : public ControlMessages::GenericMessage
{
public:
    /*
     * Answer of a login: [status, token, expiry time]; the token is empty unless the status is ACCEPTED.
     */
    explicit LoginResponse(LedgerDefinitions::LedgerStatusType ledgerStatusType,
                           const std::vector<uint8_t> &token,
                           std::chrono::milliseconds expiryTime);
    explicit LoginResponse(const uint8_t *data, size_t size);
    ~LoginResponse() = default;

    // default copy constructor and copy assignment operator
    LoginResponse(const LoginResponse &) = default;
    LoginResponse &operator=(const LoginResponse &) = default;

    // default move constructor and move assignment operator
    LoginResponse(LoginResponse &&) = default;
    LoginResponse &operator=(LoginResponse &&) = default;

public:
    /*
     * Get the ledger status of the answer.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType getLedgerStatusType() const;

    /*
     * Get the session token, empty after a refusal.
     */
    [[nodiscard]] const std::vector<uint8_t> &getToken() const;

    /*
     * Get the wall time at which the token expires.
     */
    [[nodiscard]] std::chrono::milliseconds getExpiryTime() const;

private:
    LedgerDefinitions::LedgerStatusType ledgerStatusType; // ledger status of the answer
    std::vector<uint8_t> token;                           // session token, empty after a refusal
    std::chrono::milliseconds expiryTime;                 // wall time at which the token expires
};

class OpenAccountRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request to open a customer account: [request key, account, opening amount, token].
     * The currency of the opening amount becomes the currency of the account; the amount may be zero.
     */
    explicit OpenAccountRequest(const std::vector<uint8_t> &requestKey,
                                const std::string &accountName,
                                const Money::Money &openingAmount,
                                const std::vector<uint8_t> &token);
    explicit OpenAccountRequest(const uint8_t *data, size_t size);
    ~OpenAccountRequest() = default;

    // default copy constructor and copy assignment operator
    OpenAccountRequest(const OpenAccountRequest &) = default;
    OpenAccountRequest &operator=(const OpenAccountRequest &) = default;

    // default move constructor and move assignment operator
    OpenAccountRequest(OpenAccountRequest &&) = default;
    OpenAccountRequest &operator=(OpenAccountRequest &&) = default;

public:
    /*
     * Get the idempotency key of the request.
     */
    [[nodiscard]] const std::vector<uint8_t> &getRequestKey() const;

    /*
     * Get the name of the account.
     */
    [[nodiscard]] std::string getAccountName() const;

    /*
     * Get the opening amount, which also names the currency.
     */
    [[nodiscard]] const Money::Money &getOpeningAmount() const;

    /*
     * Get the session token, empty without a login.
     */
    [[nodiscard]] const std::vector<uint8_t> &getToken() const;

    /*
     * Get the bytes of the fields without the token, the content that idempotency compares.
     */
    [[nodiscard]] std::vector<uint8_t> getContentBytes() const;

private:
    std::vector<uint8_t> requestKey; // idempotency key of the request
    std::string accountName;         // name of the account
    Money::Money openingAmount;      // opening amount and currency of the account
    std::vector<uint8_t> token;      // session token, last field, empty without a login
};

class DepositRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request to pay money into an account: [request key, account, amount, token].
     */
    explicit DepositRequest(const std::vector<uint8_t> &requestKey,
                            const std::string &accountName,
                            const Money::Money &amount,
                            const std::vector<uint8_t> &token);
    explicit DepositRequest(const uint8_t *data, size_t size);
    ~DepositRequest() = default;

    // default copy constructor and copy assignment operator
    DepositRequest(const DepositRequest &) = default;
    DepositRequest &operator=(const DepositRequest &) = default;

    // default move constructor and move assignment operator
    DepositRequest(DepositRequest &&) = default;
    DepositRequest &operator=(DepositRequest &&) = default;

public:
    /*
     * Get the idempotency key of the request.
     */
    [[nodiscard]] const std::vector<uint8_t> &getRequestKey() const;

    /*
     * Get the name of the account.
     */
    [[nodiscard]] std::string getAccountName() const;

    /*
     * Get the amount.
     */
    [[nodiscard]] const Money::Money &getAmount() const;

    /*
     * Get the session token, empty without a login.
     */
    [[nodiscard]] const std::vector<uint8_t> &getToken() const;

    /*
     * Get the bytes of the fields without the token, the content that idempotency compares.
     */
    [[nodiscard]] std::vector<uint8_t> getContentBytes() const;

private:
    std::vector<uint8_t> requestKey; // idempotency key of the request
    std::string accountName;         // name of the account
    Money::Money amount;             // amount of the deposit
    std::vector<uint8_t> token;      // session token, last field, empty without a login
};

class WithdrawRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request to pay money out of an account: [request key, account, amount, token].
     */
    explicit WithdrawRequest(const std::vector<uint8_t> &requestKey,
                             const std::string &accountName,
                             const Money::Money &amount,
                             const std::vector<uint8_t> &token);
    explicit WithdrawRequest(const uint8_t *data, size_t size);
    ~WithdrawRequest() = default;

    // default copy constructor and copy assignment operator
    WithdrawRequest(const WithdrawRequest &) = default;
    WithdrawRequest &operator=(const WithdrawRequest &) = default;

    // default move constructor and move assignment operator
    WithdrawRequest(WithdrawRequest &&) = default;
    WithdrawRequest &operator=(WithdrawRequest &&) = default;

public:
    /*
     * Get the idempotency key of the request.
     */
    [[nodiscard]] const std::vector<uint8_t> &getRequestKey() const;

    /*
     * Get the name of the account.
     */
    [[nodiscard]] std::string getAccountName() const;

    /*
     * Get the amount.
     */
    [[nodiscard]] const Money::Money &getAmount() const;

    /*
     * Get the session token, empty without a login.
     */
    [[nodiscard]] const std::vector<uint8_t> &getToken() const;

    /*
     * Get the bytes of the fields without the token, the content that idempotency compares.
     */
    [[nodiscard]] std::vector<uint8_t> getContentBytes() const;

private:
    std::vector<uint8_t> requestKey; // idempotency key of the request
    std::string accountName;         // name of the account
    Money::Money amount;             // amount of the withdrawal
    std::vector<uint8_t> token;      // session token, last field, empty without a login
};

class TransferRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request to move money between two accounts: [request key, from, to, amount, token].
     * Accounts of different shards go to the clearing service, which runs the transfer as a saga.
     */
    explicit TransferRequest(const std::vector<uint8_t> &requestKey,
                             const std::string &fromAccountName,
                             const std::string &toAccountName,
                             const Money::Money &amount,
                             const std::vector<uint8_t> &token);
    explicit TransferRequest(const uint8_t *data, size_t size);
    ~TransferRequest() = default;

    // default copy constructor and copy assignment operator
    TransferRequest(const TransferRequest &) = default;
    TransferRequest &operator=(const TransferRequest &) = default;

    // default move constructor and move assignment operator
    TransferRequest(TransferRequest &&) = default;
    TransferRequest &operator=(TransferRequest &&) = default;

public:
    /*
     * Get the idempotency key of the request.
     */
    [[nodiscard]] const std::vector<uint8_t> &getRequestKey() const;

    /*
     * Get the name of the source account.
     */
    [[nodiscard]] std::string getFromAccountName() const;

    /*
     * Get the name of the target account.
     */
    [[nodiscard]] std::string getToAccountName() const;

    /*
     * Get the amount.
     */
    [[nodiscard]] const Money::Money &getAmount() const;

    /*
     * Get the session token, empty without a login.
     */
    [[nodiscard]] const std::vector<uint8_t> &getToken() const;

    /*
     * Get the bytes of the fields without the token, the content that idempotency compares.
     */
    [[nodiscard]] std::vector<uint8_t> getContentBytes() const;

private:
    std::vector<uint8_t> requestKey; // idempotency key of the request
    std::string fromAccountName;     // name of the source account
    std::string toAccountName;       // name of the target account
    Money::Money amount;             // amount of the transfer
    std::vector<uint8_t> token;      // session token, last field, empty without a login
};

class EntryResponse final : public ControlMessages::GenericMessage
{
public:
    /*
     * Answer of every request that posts an entry: [status, entry id, balance].
     * The balance is the balance after the entry of the account of the request, the source of a transfer.
     * A refusal carries entry id 0 and zero in the currency of the request.
     */
    explicit EntryResponse(LedgerDefinitions::LedgerStatusType ledgerStatusType,
                           uint64_t entryId,
                           const Money::Money &balance);
    explicit EntryResponse(const uint8_t *data, size_t size);
    ~EntryResponse() = default;

    // default copy constructor and copy assignment operator
    EntryResponse(const EntryResponse &) = default;
    EntryResponse &operator=(const EntryResponse &) = default;

    // default move constructor and move assignment operator
    EntryResponse(EntryResponse &&) = default;
    EntryResponse &operator=(EntryResponse &&) = default;

public:
    /*
     * Get the ledger status of the answer.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType getLedgerStatusType() const;

    /*
     * Get the id of the posted entry, 0 after a refusal.
     */
    [[nodiscard]] uint64_t getEntryId() const;

    /*
     * Get the balance of the account after the entry.
     */
    [[nodiscard]] const Money::Money &getBalance() const;

private:
    LedgerDefinitions::LedgerStatusType ledgerStatusType; // ledger status of the answer
    uint64_t entryId;     // id of the posted entry, 0 after a refusal
    Money::Money balance; // balance of the account after the entry
};

class BalanceRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request of the balance of an account: [account, token].
     */
    explicit BalanceRequest(const std::string &accountName, const std::vector<uint8_t> &token);
    explicit BalanceRequest(const uint8_t *data, size_t size);
    ~BalanceRequest() = default;

    // default copy constructor and copy assignment operator
    BalanceRequest(const BalanceRequest &) = default;
    BalanceRequest &operator=(const BalanceRequest &) = default;

    // default move constructor and move assignment operator
    BalanceRequest(BalanceRequest &&) = default;
    BalanceRequest &operator=(BalanceRequest &&) = default;

public:
    /*
     * Get the name of the account.
     */
    [[nodiscard]] std::string getAccountName() const;

    /*
     * Get the session token, empty without a login.
     */
    [[nodiscard]] const std::vector<uint8_t> &getToken() const;

private:
    std::string accountName;    // name of the account
    std::vector<uint8_t> token; // session token, last field, empty without a login
};

class BalanceResponse final : public ControlMessages::GenericMessage
{
public:
    /*
     * Answer of a balance request: [status, balance, held amount].
     */
    explicit BalanceResponse(LedgerDefinitions::LedgerStatusType ledgerStatusType,
                             const Money::Money &balance,
                             const Money::Money &heldAmount);
    explicit BalanceResponse(const uint8_t *data, size_t size);
    ~BalanceResponse() = default;

    // default copy constructor and copy assignment operator
    BalanceResponse(const BalanceResponse &) = default;
    BalanceResponse &operator=(const BalanceResponse &) = default;

    // default move constructor and move assignment operator
    BalanceResponse(BalanceResponse &&) = default;
    BalanceResponse &operator=(BalanceResponse &&) = default;

public:
    /*
     * Get the ledger status of the answer.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType getLedgerStatusType() const;

    /*
     * Get the balance.
     */
    [[nodiscard]] const Money::Money &getBalance() const;

    /*
     * Get the part of the balance that open holds keep.
     */
    [[nodiscard]] const Money::Money &getHeldAmount() const;

private:
    LedgerDefinitions::LedgerStatusType ledgerStatusType; // ledger status of the answer
    Money::Money balance;                                 // balance of the account
    Money::Money heldAmount; // part of the balance that open holds keep
};

class StatementRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request of a page of the statement of an account: [account, after entry id, line count, token].
     * The page holds the entries after the given entry id in id order, at most the line count.
     */
    explicit StatementRequest(const std::string &accountName,
                              uint64_t afterEntryId,
                              uint32_t maximumLineCount,
                              const std::vector<uint8_t> &token);
    explicit StatementRequest(const uint8_t *data, size_t size);
    ~StatementRequest() = default;

    // default copy constructor and copy assignment operator
    StatementRequest(const StatementRequest &) = default;
    StatementRequest &operator=(const StatementRequest &) = default;

    // default move constructor and move assignment operator
    StatementRequest(StatementRequest &&) = default;
    StatementRequest &operator=(StatementRequest &&) = default;

public:
    /*
     * Get the name of the account.
     */
    [[nodiscard]] std::string getAccountName() const;

    /*
     * Get the entry id after which the page starts, 0 for the first page.
     */
    [[nodiscard]] uint64_t getAfterEntryId() const;

    /*
     * Get the largest number of lines of the page.
     */
    [[nodiscard]] uint32_t getMaximumLineCount() const;

    /*
     * Get the session token, empty without a login.
     */
    [[nodiscard]] const std::vector<uint8_t> &getToken() const;

private:
    std::string accountName;    // name of the account
    uint64_t afterEntryId;      // entry id after which the page starts
    uint32_t maximumLineCount;  // largest number of lines of the page
    std::vector<uint8_t> token; // session token, last field, empty without a login
};

class StatementResponse final : public ControlMessages::GenericMessage
{
public:
    /*
     * Answer of a statement request: [status, lines, more].
     * A line is [entry id, entry kind, amount, balance after, wall time]; more tells that later lines exist.
     * The server shortens a page until it fits the message size limit of the build.
     */
    explicit StatementResponse(LedgerDefinitions::LedgerStatusType ledgerStatusType,
                               const std::vector<AccountBook::StatementLine> &statementLines,
                               bool more);
    explicit StatementResponse(const uint8_t *data, size_t size);
    ~StatementResponse() = default;

    // default copy constructor and copy assignment operator
    StatementResponse(const StatementResponse &) = default;
    StatementResponse &operator=(const StatementResponse &) = default;

    // default move constructor and move assignment operator
    StatementResponse(StatementResponse &&) = default;
    StatementResponse &operator=(StatementResponse &&) = default;

public:
    /*
     * Get the ledger status of the answer.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType getLedgerStatusType() const;

    /*
     * Get the lines of the page in entry id order.
     */
    [[nodiscard]] const std::vector<AccountBook::StatementLine> &getStatementLines() const;

    /*
     * Get whether lines after this page exist.
     */
    [[nodiscard]] bool getMore() const;

private:
    LedgerDefinitions::LedgerStatusType ledgerStatusType;   // ledger status of the answer
    std::vector<AccountBook::StatementLine> statementLines; // lines of the page in entry id order
    bool more;                                              // lines after this page exist
};

class HoldRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request of the clearing service to hold money: [request key, hold key, account, amount, owner].
     * The owner is the user that the clearing service authenticated, the shard checks that it owns the account.
     */
    explicit HoldRequest(const std::vector<uint8_t> &requestKey,
                         const std::vector<uint8_t> &holdKey,
                         const std::string &accountName,
                         const Money::Money &amount,
                         const std::string &ownerName);
    explicit HoldRequest(const uint8_t *data, size_t size);
    ~HoldRequest() = default;

    // default copy constructor and copy assignment operator
    HoldRequest(const HoldRequest &) = default;
    HoldRequest &operator=(const HoldRequest &) = default;

    // default move constructor and move assignment operator
    HoldRequest(HoldRequest &&) = default;
    HoldRequest &operator=(HoldRequest &&) = default;

public:
    /*
     * Get the idempotency key of the request.
     */
    [[nodiscard]] const std::vector<uint8_t> &getRequestKey() const;

    /*
     * Get the key of the hold, random bytes that name the hold of one saga.
     */
    [[nodiscard]] const std::vector<uint8_t> &getHoldKey() const;

    /*
     * Get the name of the account.
     */
    [[nodiscard]] std::string getAccountName() const;

    /*
     * Get the amount.
     */
    [[nodiscard]] const Money::Money &getAmount() const;

    /*
     * Get the user on whose behalf the money is held.
     */
    [[nodiscard]] std::string getOwnerName() const;

private:
    std::vector<uint8_t> requestKey; // idempotency key of the request
    std::vector<uint8_t> holdKey;    // key of the hold, random bytes that name it
    std::string accountName;         // name of the account
    Money::Money amount;             // amount to hold
    std::string ownerName;           // user on whose behalf the money is held
};

class CreditRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request of the clearing service to credit a transfer: [request key, hold key, account, amount].
     */
    explicit CreditRequest(const std::vector<uint8_t> &requestKey,
                           const std::vector<uint8_t> &holdKey,
                           const std::string &accountName,
                           const Money::Money &amount);
    explicit CreditRequest(const uint8_t *data, size_t size);
    ~CreditRequest() = default;

    // default copy constructor and copy assignment operator
    CreditRequest(const CreditRequest &) = default;
    CreditRequest &operator=(const CreditRequest &) = default;

    // default move constructor and move assignment operator
    CreditRequest(CreditRequest &&) = default;
    CreditRequest &operator=(CreditRequest &&) = default;

public:
    /*
     * Get the idempotency key of the request.
     */
    [[nodiscard]] const std::vector<uint8_t> &getRequestKey() const;

    /*
     * Get the key of the hold, random bytes that name the hold of one saga.
     */
    [[nodiscard]] const std::vector<uint8_t> &getHoldKey() const;

    /*
     * Get the name of the account.
     */
    [[nodiscard]] std::string getAccountName() const;

    /*
     * Get the amount.
     */
    [[nodiscard]] const Money::Money &getAmount() const;

private:
    std::vector<uint8_t> requestKey; // idempotency key of the request
    std::vector<uint8_t> holdKey;    // key of the hold, random bytes that name it
    std::string accountName;         // name of the account
    Money::Money amount;             // amount to credit
};

class SettleRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request of the clearing service to settle a hold: [request key, hold key].
     */
    explicit SettleRequest(const std::vector<uint8_t> &requestKey,
                           const std::vector<uint8_t> &holdKey);
    explicit SettleRequest(const uint8_t *data, size_t size);
    ~SettleRequest() = default;

    // default copy constructor and copy assignment operator
    SettleRequest(const SettleRequest &) = default;
    SettleRequest &operator=(const SettleRequest &) = default;

    // default move constructor and move assignment operator
    SettleRequest(SettleRequest &&) = default;
    SettleRequest &operator=(SettleRequest &&) = default;

public:
    /*
     * Get the idempotency key of the request.
     */
    [[nodiscard]] const std::vector<uint8_t> &getRequestKey() const;

    /*
     * Get the key of the hold, random bytes that name the hold of one saga.
     */
    [[nodiscard]] const std::vector<uint8_t> &getHoldKey() const;

private:
    std::vector<uint8_t> requestKey; // idempotency key of the request
    std::vector<uint8_t> holdKey;    // key of the hold, random bytes that name it
};

class ReverseRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request of the clearing service to release a hold after a failed credit: [request key, hold key].
     */
    explicit ReverseRequest(const std::vector<uint8_t> &requestKey,
                            const std::vector<uint8_t> &holdKey);
    explicit ReverseRequest(const uint8_t *data, size_t size);
    ~ReverseRequest() = default;

    // default copy constructor and copy assignment operator
    ReverseRequest(const ReverseRequest &) = default;
    ReverseRequest &operator=(const ReverseRequest &) = default;

    // default move constructor and move assignment operator
    ReverseRequest(ReverseRequest &&) = default;
    ReverseRequest &operator=(ReverseRequest &&) = default;

public:
    /*
     * Get the idempotency key of the request.
     */
    [[nodiscard]] const std::vector<uint8_t> &getRequestKey() const;

    /*
     * Get the key of the hold, random bytes that name the hold of one saga.
     */
    [[nodiscard]] const std::vector<uint8_t> &getHoldKey() const;

private:
    std::vector<uint8_t> requestKey; // idempotency key of the request
    std::vector<uint8_t> holdKey;    // key of the hold, random bytes that name it
};

class AuditEntry final : public ControlMessages::GenericMessage
{
public:
    /*
     * Content of one audit record, one per posted entry of a shard:
     * [shard, sequence, entry id, kind, account, currency, amount, hold key, postings, time, scope, key, owner].
     * A posting is [account, amount in minor units]; the sequence counts the records of the shard from 1 without gaps.
     */
    explicit AuditEntry(const std::string &shardName,
                        uint64_t sequence,
                        uint64_t entryId,
                        const AccountBook::BookEntry &bookEntry,
                        std::chrono::milliseconds wallTime,
                        const std::string &scope,
                        const std::vector<uint8_t> &requestKey,
                        const std::string &ownerName);
    explicit AuditEntry(const uint8_t *data, size_t size);
    ~AuditEntry() = default;

    // default copy constructor and copy assignment operator
    AuditEntry(const AuditEntry &) = default;
    AuditEntry &operator=(const AuditEntry &) = default;

    // default move constructor and move assignment operator
    AuditEntry(AuditEntry &&) = default;
    AuditEntry &operator=(AuditEntry &&) = default;

public:
    /*
     * Get the name of the shard.
     */
    [[nodiscard]] std::string getShardName() const;

    /*
     * Get the sequence of the record in the chain of its shard.
     */
    [[nodiscard]] uint64_t getSequence() const;

    /*
     * Get the id of the entry on its shard.
     */
    [[nodiscard]] uint64_t getEntryId() const;

    /*
     * Get the entry with its postings.
     */
    [[nodiscard]] const AccountBook::BookEntry &getBookEntry() const;

    /*
     * Get the wall time of the entry.
     */
    [[nodiscard]] std::chrono::milliseconds getWallTime() const;

    /*
     * Get the idempotency scope of the request, the ZAP user id of the client.
     */
    [[nodiscard]] std::string getScope() const;

    /*
     * Get the idempotency key of the request.
     */
    [[nodiscard]] const std::vector<uint8_t> &getRequestKey() const;

    /*
     * Get the owner of an opened account, empty for the other entries.
     */
    [[nodiscard]] std::string getOwnerName() const;

private:
    std::string shardName;              // name of the shard
    uint64_t sequence;                  // sequence of the record in the chain of its shard
    uint64_t entryId;                   // id of the entry on its shard
    AccountBook::BookEntry bookEntry;   // entry with its postings
    std::chrono::milliseconds wallTime; // wall time of the entry
    std::string scope;                  // idempotency scope of the request
    std::vector<uint8_t> requestKey;    // idempotency key of the request
    std::string ownerName;              // owner of an opened account
};

class AuditRecord final : public ControlMessages::GenericMessage
{
public:
    /*
     * Sealed audit record, the body of an AUDIT_RECORD publication: [entry bytes, record hash].
     * The record hash is BLAKE2b-256 of the hash before and the entry bytes, 32 zero bytes before the first record.
     */
    explicit AuditRecord(const std::vector<uint8_t> &entryBytes,
                         const std::vector<uint8_t> &recordHash);
    explicit AuditRecord(const uint8_t *data, size_t size);
    ~AuditRecord() = default;

    // default copy constructor and copy assignment operator
    AuditRecord(const AuditRecord &) = default;
    AuditRecord &operator=(const AuditRecord &) = default;

    // default move constructor and move assignment operator
    AuditRecord(AuditRecord &&) = default;
    AuditRecord &operator=(AuditRecord &&) = default;

public:
    /*
     * Get the MessagePack bytes of the audit entry.
     */
    [[nodiscard]] const std::vector<uint8_t> &getEntryBytes() const;

    /*
     * Get the hash that chains the record to the one before.
     */
    [[nodiscard]] const std::vector<uint8_t> &getRecordHash() const;

private:
    std::vector<uint8_t> entryBytes; // MessagePack bytes of the audit entry
    std::vector<uint8_t> recordHash; // hash that chains the record to the one before
};

class AuditHead final : public ControlMessages::GenericMessage
{
public:
    /*
     * Head of the audit chain of a shard, published periodically so a follower sees a lost tail.
     * Its fields are [shard, sequence, hash].
     */
    explicit AuditHead(const std::string &shardName,
                       uint64_t headSequence,
                       const std::vector<uint8_t> &headHash);
    explicit AuditHead(const uint8_t *data, size_t size);
    ~AuditHead() = default;

    // default copy constructor and copy assignment operator
    AuditHead(const AuditHead &) = default;
    AuditHead &operator=(const AuditHead &) = default;

    // default move constructor and move assignment operator
    AuditHead(AuditHead &&) = default;
    AuditHead &operator=(AuditHead &&) = default;

public:
    /*
     * Get the name of the shard.
     */
    [[nodiscard]] std::string getShardName() const;

    /*
     * Get the sequence of the newest record, 0 for an empty chain.
     */
    [[nodiscard]] uint64_t getHeadSequence() const;

    /*
     * Get the hash of the newest record.
     */
    [[nodiscard]] const std::vector<uint8_t> &getHeadHash() const;

private:
    std::string shardName;         // name of the shard
    uint64_t headSequence;         // sequence of the newest record
    std::vector<uint8_t> headHash; // hash of the newest record
};

class AuditRangeRequest final : public ControlMessages::GenericMessage
{
public:
    /*
     * Request of the audit records of a sequence range of the outbox: [first sequence, last sequence].
     */
    explicit AuditRangeRequest(uint64_t firstSequence, uint64_t lastSequence);
    explicit AuditRangeRequest(const uint8_t *data, size_t size);
    ~AuditRangeRequest() = default;

    // default copy constructor and copy assignment operator
    AuditRangeRequest(const AuditRangeRequest &) = default;
    AuditRangeRequest &operator=(const AuditRangeRequest &) = default;

    // default move constructor and move assignment operator
    AuditRangeRequest(AuditRangeRequest &&) = default;
    AuditRangeRequest &operator=(AuditRangeRequest &&) = default;

public:
    /*
     * Get the first sequence of the range.
     */
    [[nodiscard]] uint64_t getFirstSequence() const;

    /*
     * Get the last sequence of the range.
     */
    [[nodiscard]] uint64_t getLastSequence() const;

private:
    uint64_t firstSequence; // first sequence of the range
    uint64_t lastSequence;  // last sequence of the range
};

class AuditRangeResponse final : public ControlMessages::GenericMessage
{
public:
    /*
     * Answer of an audit range request: [status, records, head sequence].
     * The records start at the first sequence without gaps; the server shortens the list until it fits.
     */
    explicit AuditRangeResponse(LedgerDefinitions::LedgerStatusType ledgerStatusType,
                                const std::vector<AuditRecord> &auditRecords,
                                uint64_t headSequence);
    explicit AuditRangeResponse(const uint8_t *data, size_t size);
    ~AuditRangeResponse() = default;

    // default copy constructor and copy assignment operator
    AuditRangeResponse(const AuditRangeResponse &) = default;
    AuditRangeResponse &operator=(const AuditRangeResponse &) = default;

    // default move constructor and move assignment operator
    AuditRangeResponse(AuditRangeResponse &&) = default;
    AuditRangeResponse &operator=(AuditRangeResponse &&) = default;

public:
    /*
     * Get the ledger status of the answer.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType getLedgerStatusType() const;

    /*
     * Get the sealed records in sequence order.
     */
    [[nodiscard]] const std::vector<AuditRecord> &getAuditRecords() const;

    /*
     * Get the sequence of the newest record of the shard.
     */
    [[nodiscard]] uint64_t getHeadSequence() const;

private:
    LedgerDefinitions::LedgerStatusType ledgerStatusType; // ledger status of the answer
    std::vector<AuditRecord> auditRecords;                // sealed records in sequence order
    uint64_t headSequence; // sequence of the newest record of the shard
};

} // namespace netcom::LedgerMessages

#endif // NETCOM_LEDGER_MESSAGES_H
