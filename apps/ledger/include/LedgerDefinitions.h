#ifndef NETCOM_LEDGER_DEFINITIONS_H
#define NETCOM_LEDGER_DEFINITIONS_H

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace netcom::LedgerDefinitions {

constexpr uint16_t FIRST_LEDGER_MESSAGE_TYPE = 0x0100; // first message type of the ledger range
constexpr uint16_t LAST_LEDGER_MESSAGE_TYPE = 0x01FF;  // last message type of the ledger range

constexpr size_t REQUEST_KEY_SIZE = 16;  // bytes of the idempotency key of a request
constexpr size_t HOLD_KEY_SIZE = 16;     // bytes of the random key that names the hold of a saga
constexpr size_t HASH_SIZE = 32;         // bytes of a BLAKE2b-256 hash of the audit chain
constexpr size_t CURRENCY_CODE_SIZE = 3; // letters of an ISO 4217 currency code
constexpr size_t MONEY_SIZE = 11;        // bytes of a money extension, amount and currency code
constexpr size_t SESSION_KEY_SIZE = 32;  // bytes of the key that signs the session tokens

constexpr std::string_view EXTERNAL_ACCOUNT_PREFIX = "@external:"; // system account of cash in and out
constexpr std::string_view CLEARING_ACCOUNT_PREFIX
    = "@clearing:";                                     // system account of cross-shard money
constexpr std::string_view INSECURE_SCOPE = "insecure"; // idempotency scope of a server without CURVE
constexpr std::string_view AUDIT_TOPIC_PREFIX = "audit/"; // topic of the audit feed, the shard follows

constexpr size_t LOGIN_REQUEST_FIELD_COUNT = 2;        // user name, password
constexpr size_t LOGIN_RESPONSE_FIELD_COUNT = 3;       // status, token, expiry time
constexpr size_t OPEN_ACCOUNT_REQUEST_FIELD_COUNT = 4; // request key, account, opening amount, token
constexpr size_t DEPOSIT_REQUEST_FIELD_COUNT = 4;      // request key, account, amount, token
constexpr size_t WITHDRAW_REQUEST_FIELD_COUNT = 4;     // request key, account, amount, token
constexpr size_t TRANSFER_REQUEST_FIELD_COUNT = 5;     // request key, from, to, amount, token
constexpr size_t ENTRY_RESPONSE_FIELD_COUNT = 3;       // status, entry id, balance
constexpr size_t BALANCE_REQUEST_FIELD_COUNT = 2;      // account, token
constexpr size_t BALANCE_RESPONSE_FIELD_COUNT = 3;     // status, balance, held amount
constexpr size_t STATEMENT_REQUEST_FIELD_COUNT = 4;    // account, after entry id, line count, token
constexpr size_t STATEMENT_RESPONSE_FIELD_COUNT = 3;   // status, lines, more
constexpr size_t STATEMENT_LINE_FIELD_COUNT = 5;       // entry id, kind, amount, balance, wall time
constexpr size_t HOLD_REQUEST_FIELD_COUNT = 5;    // request key, hold key, account, amount, owner
constexpr size_t CREDIT_REQUEST_FIELD_COUNT = 4;  // request key, hold key, account, amount
constexpr size_t SETTLE_REQUEST_FIELD_COUNT = 2;  // request key, hold key
constexpr size_t REVERSE_REQUEST_FIELD_COUNT = 2; // request key, hold key
constexpr size_t AUDIT_RANGE_REQUEST_FIELD_COUNT = 2;  // first sequence, last sequence
constexpr size_t AUDIT_RANGE_RESPONSE_FIELD_COUNT = 3; // status, records, head sequence
constexpr size_t AUDIT_ENTRY_FIELD_COUNT = 13; // shard, sequence, entry, kind, account and more
constexpr size_t POSTING_FIELD_COUNT = 2;      // account, amount in minor units
constexpr size_t AUDIT_RECORD_FIELD_COUNT = 2; // entry bytes, record hash
constexpr size_t AUDIT_HEAD_FIELD_COUNT = 3;   // shard, head sequence, head hash

/*
 * Ledger message type.
 */
enum class LedgerMessageType : uint16_t {
    UNKNOWN = 0,                   // unknown ledger message type
    LOGIN_REQUEST = 0x0101,        // log a user in with a password
    LOGIN_RESPONSE = 0x0102,       // answer of a login with the session token
    OPEN_ACCOUNT_REQUEST = 0x0103, // open a customer account with an opening deposit
    DEPOSIT_REQUEST = 0x0105,      // pay money into an account from outside
    WITHDRAW_REQUEST = 0x0107,     // pay money out of an account
    TRANSFER_REQUEST = 0x0109,     // move money from one account to another
    ENTRY_RESPONSE = 0x010A,       // answer of every request that posts an entry
    BALANCE_REQUEST = 0x010B,      // ask for the balance of an account
    BALANCE_RESPONSE = 0x010C,     // answer with the balance and the held amount
    STATEMENT_REQUEST = 0x010D,    // ask for a page of the entries of an account
    STATEMENT_RESPONSE = 0x010E,   // answer with a page of statement lines
    HOLD_REQUEST = 0x010F,         // hold money of an account for a cross-shard transfer
    CREDIT_REQUEST = 0x0111,       // credit a cross-shard transfer from the clearing account
    SETTLE_REQUEST = 0x0113,       // move held money to the clearing account
    REVERSE_REQUEST = 0x0115,      // release held money after a failed credit
    AUDIT_RANGE_REQUEST = 0x0117,  // ask for a range of audit records
    AUDIT_RANGE_RESPONSE = 0x0118, // answer with audit records and the head sequence
    AUDIT_RECORD = 0x0119,         // publication of one sealed audit record
    AUDIT_HEAD = 0x011A,           // publication of the head of the audit chain
};

/*
 * Ledger message type to integer.
 */
uint16_t fromLedgerMessageType(LedgerMessageType ledgerMessageType);

/*
 * Integer to ledger message type, UNKNOWN for a value outside the catalogue.
 */
LedgerMessageType toLedgerMessageType(uint16_t ledgerMessageType);

/*
 * Get the name of a ledger message type for the log lines.
 */
[[nodiscard]] std::string_view getLedgerMessageTypeText(LedgerMessageType ledgerMessageType);

/*
 * Ledger status type.
 */
enum class LedgerStatusType : uint8_t {
    UNKNOWN = 0,               // unknown ledger status
    ACCEPTED = 1,              // request applied, or answered from its stored response
    INSUFFICIENT_FUNDS = 2,    // available balance is below the amount
    UNKNOWN_ACCOUNT = 3,       // account does not exist on this shard
    DUPLICATE_REQUEST = 4,     // request key was used before with other content
    NOT_AUTHORISED = 5,        // caller may not act on the account or the message
    STORAGE_FULL = 6,          // database is full, reads still work
    CURRENCY_MISMATCH = 7,     // amount and account have different currencies
    INVALID_AMOUNT = 8,        // amount is zero, negative or above the maximum amount
    AMOUNT_OVERFLOW = 9,       // balance would leave the 64-bit range
    ACCOUNT_EXISTS = 10,       // account name is taken
    INVALID_ACCOUNT_NAME = 11, // account name breaks the naming rule
    UNKNOWN_CURRENCY = 12,     // currency code is not in the currency table
    STALE_REQUEST = 13,        // sent time is outside the replay window
    NOT_AUTHENTICATED = 14,    // request needs a valid session token
    SESSION_EXPIRED = 15,      // session token expired
    ACCOUNT_LOCKED = 16,       // user is locked out after failed logins
    INVALID_CREDENTIALS = 17,  // user name or password is wrong
    WRONG_SHARD = 18,          // account belongs to another shard
    HOLD_NOT_FOUND = 19,       // hold key is unknown or the hold has ended
    STORAGE_FAILED = 20,       // database failed for another reason than a full disk
    BUSY = 21,                 // database stayed locked beyond the busy timeout
    INVALID_REQUEST = 22,      // request breaks a rule that decoding can not see
    SAME_ACCOUNT = 23,         // transfer names the same account twice
    OUTCOME_UNKNOWN = 24,      // no answer arrived, the request may have been applied
};

/*
 * Ledger status type to integer.
 */
uint8_t fromLedgerStatusType(LedgerStatusType ledgerStatusType);

/*
 * Integer to ledger status type, UNKNOWN for a value outside the list.
 */
LedgerStatusType toLedgerStatusType(uint8_t ledgerStatusType);

/*
 * Get the name of a ledger status type for the log lines and the client output.
 */
[[nodiscard]] std::string_view getLedgerStatusTypeText(LedgerStatusType ledgerStatusType);

/*
 * Get whether a status is transient, so that a retry with the same request key may succeed.
 * Transient results (BUSY, STORAGE_FULL, STORAGE_FAILED, OUTCOME_UNKNOWN) are never stored as responses.
 */
[[nodiscard]] bool getStatusTransient(LedgerStatusType ledgerStatusType);

/*
 * Entry kind type.
 */
enum class EntryKindType : uint8_t {
    UNKNOWN = 0,    // unknown entry kind
    OPEN = 1,       // account opened with its opening deposit
    DEPOSIT = 2,    // money paid in from the external account
    WITHDRAWAL = 3, // money paid out to the external account
    TRANSFER = 4,   // money moved between two accounts of one shard
    HOLD = 5,       // money of an account held for a cross-shard transfer
    CREDIT = 6,     // cross-shard money credited from the clearing account
    SETTLE = 7,     // held money moved to the clearing account
    RELEASE = 8,    // held money released after a failed credit
};

/*
 * Entry kind type to integer.
 */
uint8_t fromEntryKindType(EntryKindType entryKindType);

/*
 * Integer to entry kind type, UNKNOWN for a value outside the list.
 */
EntryKindType toEntryKindType(uint8_t entryKindType);

/*
 * Get the name of an entry kind type for statements and log lines.
 */
[[nodiscard]] std::string_view getEntryKindTypeText(EntryKindType entryKindType);

/*
 * Account kind type.
 */
enum class AccountKindType : uint8_t {
    UNKNOWN = 0,  // unknown account kind
    CUSTOMER = 1, // account of a customer, never negative
    EXTERNAL = 2, // system account of the money outside the ledger, one per currency
    CLEARING = 3, // system account of the money between shards, one per currency
};

/*
 * Account kind type to integer.
 */
uint8_t fromAccountKindType(AccountKindType accountKindType);

/*
 * Integer to account kind type, UNKNOWN for a value outside the list.
 */
AccountKindType toAccountKindType(uint8_t accountKindType);

/*
 * Ledger role type.
 */
enum class LedgerRoleType : uint8_t {
    UNKNOWN = 0,  // unknown ledger role
    CLIENT = 1,   // client that logs in and acts on its own accounts
    AUDITOR = 2,  // audit follower that reads the audit feed and audit ranges
    CLEARING = 3, // clearing service that sends holds, credits, settlements and reversals
};

/*
 * Ledger role type to string.
 */
std::string_view fromLedgerRoleType(LedgerRoleType ledgerRoleType);

/*
 * String to ledger role type.
 */
LedgerRoleType toLedgerRoleType(std::string_view ledgerRoleType);

/*
 * Synchronous type.
 */
enum class SynchronousType : uint8_t {
    UNKNOWN = 0, // unknown synchronous mode
    NORMAL = 1,  // WAL with PRAGMA synchronous=NORMAL, a power loss may lose the last commits
    FULL = 2,    // WAL with PRAGMA synchronous=FULL, every commit is on the disk
};

/*
 * Synchronous type to string.
 */
std::string_view fromSynchronousType(SynchronousType synchronousType);

/*
 * String to synchronous type.
 */
SynchronousType toSynchronousType(std::string_view synchronousType);

/*
 * Ledger record type.
 */
enum class LedgerRecordType : uint16_t {
    UNKNOWN = 0,              // unknown journal record type
    AUDIT_RECORD = 1,         // sealed audit record in the store of the audit follower
    SAGA_STATE = 2,           // state of a saga in the log of the clearing service
    FORWARD_ACKNOWLEDGED = 3, // acknowledged sequence of a shard in the checkpoint of the forwarder
};

/*
 * Ledger record type to integer.
 */
uint16_t fromLedgerRecordType(LedgerRecordType ledgerRecordType);

/*
 * Integer to ledger record type, UNKNOWN for a value outside the list.
 */
LedgerRecordType toLedgerRecordType(uint16_t ledgerRecordType);

} // namespace netcom::LedgerDefinitions

// check definitions
static_assert(netcom::LedgerDefinitions::FIRST_LEDGER_MESSAGE_TYPE > 0x00FF,
              "First ledger message type must be above the library range");
static_assert(netcom::LedgerDefinitions::MONEY_SIZE
                  == sizeof(int64_t) + netcom::LedgerDefinitions::CURRENCY_CODE_SIZE,
              "Money size must be the amount and the currency code");

#endif // NETCOM_LEDGER_DEFINITIONS_H
