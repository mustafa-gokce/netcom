#include "../include/LedgerDefinitions.h"

namespace netcom::LedgerDefinitions {

uint16_t fromLedgerMessageType(const LedgerMessageType ledgerMessageType)
{
    return static_cast<uint16_t>(ledgerMessageType);
}

LedgerMessageType toLedgerMessageType(const uint16_t ledgerMessageType)
{
    switch (static_cast<LedgerMessageType>(ledgerMessageType)) {
    case LedgerMessageType::LOGIN_REQUEST: {
        return LedgerMessageType::LOGIN_REQUEST;
    }
    case LedgerMessageType::LOGIN_RESPONSE: {
        return LedgerMessageType::LOGIN_RESPONSE;
    }
    case LedgerMessageType::OPEN_ACCOUNT_REQUEST: {
        return LedgerMessageType::OPEN_ACCOUNT_REQUEST;
    }
    case LedgerMessageType::DEPOSIT_REQUEST: {
        return LedgerMessageType::DEPOSIT_REQUEST;
    }
    case LedgerMessageType::WITHDRAW_REQUEST: {
        return LedgerMessageType::WITHDRAW_REQUEST;
    }
    case LedgerMessageType::TRANSFER_REQUEST: {
        return LedgerMessageType::TRANSFER_REQUEST;
    }
    case LedgerMessageType::ENTRY_RESPONSE: {
        return LedgerMessageType::ENTRY_RESPONSE;
    }
    case LedgerMessageType::BALANCE_REQUEST: {
        return LedgerMessageType::BALANCE_REQUEST;
    }
    case LedgerMessageType::BALANCE_RESPONSE: {
        return LedgerMessageType::BALANCE_RESPONSE;
    }
    case LedgerMessageType::STATEMENT_REQUEST: {
        return LedgerMessageType::STATEMENT_REQUEST;
    }
    case LedgerMessageType::STATEMENT_RESPONSE: {
        return LedgerMessageType::STATEMENT_RESPONSE;
    }
    case LedgerMessageType::HOLD_REQUEST: {
        return LedgerMessageType::HOLD_REQUEST;
    }
    case LedgerMessageType::CREDIT_REQUEST: {
        return LedgerMessageType::CREDIT_REQUEST;
    }
    case LedgerMessageType::SETTLE_REQUEST: {
        return LedgerMessageType::SETTLE_REQUEST;
    }
    case LedgerMessageType::REVERSE_REQUEST: {
        return LedgerMessageType::REVERSE_REQUEST;
    }
    case LedgerMessageType::AUDIT_RANGE_REQUEST: {
        return LedgerMessageType::AUDIT_RANGE_REQUEST;
    }
    case LedgerMessageType::AUDIT_RANGE_RESPONSE: {
        return LedgerMessageType::AUDIT_RANGE_RESPONSE;
    }
    case LedgerMessageType::AUDIT_RECORD: {
        return LedgerMessageType::AUDIT_RECORD;
    }
    case LedgerMessageType::AUDIT_HEAD: {
        return LedgerMessageType::AUDIT_HEAD;
    }
    case LedgerMessageType::UNKNOWN:
    default: {
        return LedgerMessageType::UNKNOWN;
    }
    }
}

std::string_view getLedgerMessageTypeText(const LedgerMessageType ledgerMessageType)
{
    switch (ledgerMessageType) {
    case LedgerMessageType::LOGIN_REQUEST: {
        return {"LOGIN_REQUEST"};
    }
    case LedgerMessageType::LOGIN_RESPONSE: {
        return {"LOGIN_RESPONSE"};
    }
    case LedgerMessageType::OPEN_ACCOUNT_REQUEST: {
        return {"OPEN_ACCOUNT_REQUEST"};
    }
    case LedgerMessageType::DEPOSIT_REQUEST: {
        return {"DEPOSIT_REQUEST"};
    }
    case LedgerMessageType::WITHDRAW_REQUEST: {
        return {"WITHDRAW_REQUEST"};
    }
    case LedgerMessageType::TRANSFER_REQUEST: {
        return {"TRANSFER_REQUEST"};
    }
    case LedgerMessageType::ENTRY_RESPONSE: {
        return {"ENTRY_RESPONSE"};
    }
    case LedgerMessageType::BALANCE_REQUEST: {
        return {"BALANCE_REQUEST"};
    }
    case LedgerMessageType::BALANCE_RESPONSE: {
        return {"BALANCE_RESPONSE"};
    }
    case LedgerMessageType::STATEMENT_REQUEST: {
        return {"STATEMENT_REQUEST"};
    }
    case LedgerMessageType::STATEMENT_RESPONSE: {
        return {"STATEMENT_RESPONSE"};
    }
    case LedgerMessageType::HOLD_REQUEST: {
        return {"HOLD_REQUEST"};
    }
    case LedgerMessageType::CREDIT_REQUEST: {
        return {"CREDIT_REQUEST"};
    }
    case LedgerMessageType::SETTLE_REQUEST: {
        return {"SETTLE_REQUEST"};
    }
    case LedgerMessageType::REVERSE_REQUEST: {
        return {"REVERSE_REQUEST"};
    }
    case LedgerMessageType::AUDIT_RANGE_REQUEST: {
        return {"AUDIT_RANGE_REQUEST"};
    }
    case LedgerMessageType::AUDIT_RANGE_RESPONSE: {
        return {"AUDIT_RANGE_RESPONSE"};
    }
    case LedgerMessageType::AUDIT_RECORD: {
        return {"AUDIT_RECORD"};
    }
    case LedgerMessageType::AUDIT_HEAD: {
        return {"AUDIT_HEAD"};
    }
    case LedgerMessageType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

uint8_t fromLedgerStatusType(const LedgerStatusType ledgerStatusType)
{
    return static_cast<uint8_t>(ledgerStatusType);
}

LedgerStatusType toLedgerStatusType(const uint8_t ledgerStatusType)
{
    switch (static_cast<LedgerStatusType>(ledgerStatusType)) {
    case LedgerStatusType::ACCEPTED: {
        return LedgerStatusType::ACCEPTED;
    }
    case LedgerStatusType::INSUFFICIENT_FUNDS: {
        return LedgerStatusType::INSUFFICIENT_FUNDS;
    }
    case LedgerStatusType::UNKNOWN_ACCOUNT: {
        return LedgerStatusType::UNKNOWN_ACCOUNT;
    }
    case LedgerStatusType::DUPLICATE_REQUEST: {
        return LedgerStatusType::DUPLICATE_REQUEST;
    }
    case LedgerStatusType::NOT_AUTHORISED: {
        return LedgerStatusType::NOT_AUTHORISED;
    }
    case LedgerStatusType::STORAGE_FULL: {
        return LedgerStatusType::STORAGE_FULL;
    }
    case LedgerStatusType::CURRENCY_MISMATCH: {
        return LedgerStatusType::CURRENCY_MISMATCH;
    }
    case LedgerStatusType::INVALID_AMOUNT: {
        return LedgerStatusType::INVALID_AMOUNT;
    }
    case LedgerStatusType::AMOUNT_OVERFLOW: {
        return LedgerStatusType::AMOUNT_OVERFLOW;
    }
    case LedgerStatusType::ACCOUNT_EXISTS: {
        return LedgerStatusType::ACCOUNT_EXISTS;
    }
    case LedgerStatusType::INVALID_ACCOUNT_NAME: {
        return LedgerStatusType::INVALID_ACCOUNT_NAME;
    }
    case LedgerStatusType::UNKNOWN_CURRENCY: {
        return LedgerStatusType::UNKNOWN_CURRENCY;
    }
    case LedgerStatusType::STALE_REQUEST: {
        return LedgerStatusType::STALE_REQUEST;
    }
    case LedgerStatusType::NOT_AUTHENTICATED: {
        return LedgerStatusType::NOT_AUTHENTICATED;
    }
    case LedgerStatusType::SESSION_EXPIRED: {
        return LedgerStatusType::SESSION_EXPIRED;
    }
    case LedgerStatusType::ACCOUNT_LOCKED: {
        return LedgerStatusType::ACCOUNT_LOCKED;
    }
    case LedgerStatusType::INVALID_CREDENTIALS: {
        return LedgerStatusType::INVALID_CREDENTIALS;
    }
    case LedgerStatusType::WRONG_SHARD: {
        return LedgerStatusType::WRONG_SHARD;
    }
    case LedgerStatusType::HOLD_NOT_FOUND: {
        return LedgerStatusType::HOLD_NOT_FOUND;
    }
    case LedgerStatusType::STORAGE_FAILED: {
        return LedgerStatusType::STORAGE_FAILED;
    }
    case LedgerStatusType::BUSY: {
        return LedgerStatusType::BUSY;
    }
    case LedgerStatusType::INVALID_REQUEST: {
        return LedgerStatusType::INVALID_REQUEST;
    }
    case LedgerStatusType::SAME_ACCOUNT: {
        return LedgerStatusType::SAME_ACCOUNT;
    }
    case LedgerStatusType::OUTCOME_UNKNOWN: {
        return LedgerStatusType::OUTCOME_UNKNOWN;
    }
    case LedgerStatusType::UNKNOWN:
    default: {
        return LedgerStatusType::UNKNOWN;
    }
    }
}

std::string_view getLedgerStatusTypeText(const LedgerStatusType ledgerStatusType)
{
    switch (ledgerStatusType) {
    case LedgerStatusType::ACCEPTED: {
        return {"ACCEPTED"};
    }
    case LedgerStatusType::INSUFFICIENT_FUNDS: {
        return {"INSUFFICIENT_FUNDS"};
    }
    case LedgerStatusType::UNKNOWN_ACCOUNT: {
        return {"UNKNOWN_ACCOUNT"};
    }
    case LedgerStatusType::DUPLICATE_REQUEST: {
        return {"DUPLICATE_REQUEST"};
    }
    case LedgerStatusType::NOT_AUTHORISED: {
        return {"NOT_AUTHORISED"};
    }
    case LedgerStatusType::STORAGE_FULL: {
        return {"STORAGE_FULL"};
    }
    case LedgerStatusType::CURRENCY_MISMATCH: {
        return {"CURRENCY_MISMATCH"};
    }
    case LedgerStatusType::INVALID_AMOUNT: {
        return {"INVALID_AMOUNT"};
    }
    case LedgerStatusType::AMOUNT_OVERFLOW: {
        return {"AMOUNT_OVERFLOW"};
    }
    case LedgerStatusType::ACCOUNT_EXISTS: {
        return {"ACCOUNT_EXISTS"};
    }
    case LedgerStatusType::INVALID_ACCOUNT_NAME: {
        return {"INVALID_ACCOUNT_NAME"};
    }
    case LedgerStatusType::UNKNOWN_CURRENCY: {
        return {"UNKNOWN_CURRENCY"};
    }
    case LedgerStatusType::STALE_REQUEST: {
        return {"STALE_REQUEST"};
    }
    case LedgerStatusType::NOT_AUTHENTICATED: {
        return {"NOT_AUTHENTICATED"};
    }
    case LedgerStatusType::SESSION_EXPIRED: {
        return {"SESSION_EXPIRED"};
    }
    case LedgerStatusType::ACCOUNT_LOCKED: {
        return {"ACCOUNT_LOCKED"};
    }
    case LedgerStatusType::INVALID_CREDENTIALS: {
        return {"INVALID_CREDENTIALS"};
    }
    case LedgerStatusType::WRONG_SHARD: {
        return {"WRONG_SHARD"};
    }
    case LedgerStatusType::HOLD_NOT_FOUND: {
        return {"HOLD_NOT_FOUND"};
    }
    case LedgerStatusType::STORAGE_FAILED: {
        return {"STORAGE_FAILED"};
    }
    case LedgerStatusType::BUSY: {
        return {"BUSY"};
    }
    case LedgerStatusType::INVALID_REQUEST: {
        return {"INVALID_REQUEST"};
    }
    case LedgerStatusType::SAME_ACCOUNT: {
        return {"SAME_ACCOUNT"};
    }
    case LedgerStatusType::OUTCOME_UNKNOWN: {
        return {"OUTCOME_UNKNOWN"};
    }
    case LedgerStatusType::UNKNOWN:
    default: {
        return {"UNKNOWN"};
    }
    }
}

bool getStatusTransient(const LedgerStatusType ledgerStatusType)
{
    switch (ledgerStatusType) {
    case LedgerStatusType::STORAGE_FULL:
    case LedgerStatusType::STORAGE_FAILED:
    case LedgerStatusType::BUSY:
    case LedgerStatusType::OUTCOME_UNKNOWN: {
        return true;
    }
    case LedgerStatusType::ACCEPTED:
    case LedgerStatusType::INSUFFICIENT_FUNDS:
    case LedgerStatusType::UNKNOWN_ACCOUNT:
    case LedgerStatusType::DUPLICATE_REQUEST:
    case LedgerStatusType::NOT_AUTHORISED:
    case LedgerStatusType::CURRENCY_MISMATCH:
    case LedgerStatusType::INVALID_AMOUNT:
    case LedgerStatusType::AMOUNT_OVERFLOW:
    case LedgerStatusType::ACCOUNT_EXISTS:
    case LedgerStatusType::INVALID_ACCOUNT_NAME:
    case LedgerStatusType::UNKNOWN_CURRENCY:
    case LedgerStatusType::STALE_REQUEST:
    case LedgerStatusType::NOT_AUTHENTICATED:
    case LedgerStatusType::SESSION_EXPIRED:
    case LedgerStatusType::ACCOUNT_LOCKED:
    case LedgerStatusType::INVALID_CREDENTIALS:
    case LedgerStatusType::WRONG_SHARD:
    case LedgerStatusType::HOLD_NOT_FOUND:
    case LedgerStatusType::INVALID_REQUEST:
    case LedgerStatusType::SAME_ACCOUNT:
    case LedgerStatusType::UNKNOWN:
    default: {
        return false;
    }
    }
}

uint8_t fromEntryKindType(const EntryKindType entryKindType)
{
    return static_cast<uint8_t>(entryKindType);
}

EntryKindType toEntryKindType(const uint8_t entryKindType)
{
    switch (static_cast<EntryKindType>(entryKindType)) {
    case EntryKindType::OPEN: {
        return EntryKindType::OPEN;
    }
    case EntryKindType::DEPOSIT: {
        return EntryKindType::DEPOSIT;
    }
    case EntryKindType::WITHDRAWAL: {
        return EntryKindType::WITHDRAWAL;
    }
    case EntryKindType::TRANSFER: {
        return EntryKindType::TRANSFER;
    }
    case EntryKindType::HOLD: {
        return EntryKindType::HOLD;
    }
    case EntryKindType::CREDIT: {
        return EntryKindType::CREDIT;
    }
    case EntryKindType::SETTLE: {
        return EntryKindType::SETTLE;
    }
    case EntryKindType::RELEASE: {
        return EntryKindType::RELEASE;
    }
    case EntryKindType::UNKNOWN:
    default: {
        return EntryKindType::UNKNOWN;
    }
    }
}

std::string_view getEntryKindTypeText(const EntryKindType entryKindType)
{
    switch (entryKindType) {
    case EntryKindType::OPEN: {
        return {"open"};
    }
    case EntryKindType::DEPOSIT: {
        return {"deposit"};
    }
    case EntryKindType::WITHDRAWAL: {
        return {"withdrawal"};
    }
    case EntryKindType::TRANSFER: {
        return {"transfer"};
    }
    case EntryKindType::HOLD: {
        return {"hold"};
    }
    case EntryKindType::CREDIT: {
        return {"credit"};
    }
    case EntryKindType::SETTLE: {
        return {"settle"};
    }
    case EntryKindType::RELEASE: {
        return {"release"};
    }
    case EntryKindType::UNKNOWN:
    default: {
        return {"unknown"};
    }
    }
}

uint8_t fromAccountKindType(const AccountKindType accountKindType)
{
    return static_cast<uint8_t>(accountKindType);
}

AccountKindType toAccountKindType(const uint8_t accountKindType)
{
    switch (static_cast<AccountKindType>(accountKindType)) {
    case AccountKindType::CUSTOMER: {
        return AccountKindType::CUSTOMER;
    }
    case AccountKindType::EXTERNAL: {
        return AccountKindType::EXTERNAL;
    }
    case AccountKindType::CLEARING: {
        return AccountKindType::CLEARING;
    }
    case AccountKindType::UNKNOWN:
    default: {
        return AccountKindType::UNKNOWN;
    }
    }
}

std::string_view fromLedgerRoleType(const LedgerRoleType ledgerRoleType)
{
    switch (ledgerRoleType) {
    case LedgerRoleType::CLIENT: {
        return {"client"};
    }
    case LedgerRoleType::AUDITOR: {
        return {"auditor"};
    }
    case LedgerRoleType::CLEARING: {
        return {"clearing"};
    }
    case LedgerRoleType::UNKNOWN:
    default: {
        return {"unknown"};
    }
    }
}

LedgerRoleType toLedgerRoleType(const std::string_view ledgerRoleType)
{
    if (ledgerRoleType == std::string_view("client")) {
        return LedgerRoleType::CLIENT;
    }
    if (ledgerRoleType == std::string_view("auditor")) {
        return LedgerRoleType::AUDITOR;
    }
    if (ledgerRoleType == std::string_view("clearing")) {
        return LedgerRoleType::CLEARING;
    }
    return LedgerRoleType::UNKNOWN;
}

std::string_view fromSynchronousType(const SynchronousType synchronousType)
{
    switch (synchronousType) {
    case SynchronousType::NORMAL: {
        return {"normal"};
    }
    case SynchronousType::FULL: {
        return {"full"};
    }
    case SynchronousType::UNKNOWN:
    default: {
        return {"unknown"};
    }
    }
}

SynchronousType toSynchronousType(const std::string_view synchronousType)
{
    if (synchronousType == std::string_view("normal")) {
        return SynchronousType::NORMAL;
    }
    if (synchronousType == std::string_view("full")) {
        return SynchronousType::FULL;
    }
    return SynchronousType::UNKNOWN;
}

uint16_t fromLedgerRecordType(const LedgerRecordType ledgerRecordType)
{
    return static_cast<uint16_t>(ledgerRecordType);
}

LedgerRecordType toLedgerRecordType(const uint16_t ledgerRecordType)
{
    switch (static_cast<LedgerRecordType>(ledgerRecordType)) {
    case LedgerRecordType::AUDIT_RECORD: {
        return LedgerRecordType::AUDIT_RECORD;
    }
    case LedgerRecordType::SAGA_STATE: {
        return LedgerRecordType::SAGA_STATE;
    }
    case LedgerRecordType::FORWARD_ACKNOWLEDGED: {
        return LedgerRecordType::FORWARD_ACKNOWLEDGED;
    }
    case LedgerRecordType::UNKNOWN:
    default: {
        return LedgerRecordType::UNKNOWN;
    }
    }
}

} // namespace netcom::LedgerDefinitions
