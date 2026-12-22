#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

#include "../apps/ledger/include/AccountBook.h"
#include "../apps/ledger/include/LedgerDefinitions.h"
#include "../apps/ledger/include/LedgerMessages.h"
#include "../apps/ledger/include/Money.h"

/*
 * Fuzz entry point of the ledger messages, the first two bytes select the message type and the rest is the body.
 * The first type of the ledger range, 0x0100, selects the audit entry, which only travels inside an audit record.
 */
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/*
 * Check a body as the message of a ledger message type, a type without a message is ignored.
 */
void checkLedgerMessage(netcom::LedgerDefinitions::LedgerMessageType ledgerMessageType,
                        const uint8_t *data,
                        size_t size);

/*
 * Check the money extension: bytes that read as money are the bytes of the money that was read.
 * The text and the arithmetic of the money that was read are checked too.
 */
void checkMoney(const uint8_t *data, size_t size);

/*
 * Check the text of valid money: an optional minus, the digits of the magnitude with the point, a space and the code.
 */
void checkMoneyText(const netcom::Money::Money &money);

/*
 * Check the arithmetic of valid money with itself and with another currency at its amount.
 * A refused operation leaves its result alone.
 */
void checkMoneyArithmetic(const netcom::Money::Money &money);

/*
 * Check LoginRequest: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkLoginRequest(const uint8_t *data, size_t size);

/*
 * Check LoginResponse: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkLoginResponse(const uint8_t *data, size_t size);

/*
 * Check OpenAccountRequest: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkOpenAccountRequest(const uint8_t *data, size_t size);

/*
 * Check DepositRequest: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkDepositRequest(const uint8_t *data, size_t size);

/*
 * Check WithdrawRequest: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkWithdrawRequest(const uint8_t *data, size_t size);

/*
 * Check TransferRequest: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkTransferRequest(const uint8_t *data, size_t size);

/*
 * Check EntryResponse: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkEntryResponse(const uint8_t *data, size_t size);

/*
 * Check BalanceRequest: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkBalanceRequest(const uint8_t *data, size_t size);

/*
 * Check BalanceResponse: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkBalanceResponse(const uint8_t *data, size_t size);

/*
 * Check StatementRequest: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkStatementRequest(const uint8_t *data, size_t size);

/*
 * Check StatementResponse: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkStatementResponse(const uint8_t *data, size_t size);

/*
 * Check HoldRequest: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkHoldRequest(const uint8_t *data, size_t size);

/*
 * Check CreditRequest: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkCreditRequest(const uint8_t *data, size_t size);

/*
 * Check SettleRequest: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkSettleRequest(const uint8_t *data, size_t size);

/*
 * Check ReverseRequest: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkReverseRequest(const uint8_t *data, size_t size);

/*
 * Check AuditRangeRequest: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkAuditRangeRequest(const uint8_t *data, size_t size);

/*
 * Check AuditRangeResponse: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkAuditRangeResponse(const uint8_t *data, size_t size);

/*
 * Check AuditRecord: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkAuditRecord(const uint8_t *data, size_t size);

/*
 * Check AuditHead: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkAuditHead(const uint8_t *data, size_t size);

/*
 * Check AuditEntry: a message that decodes builds again from its getters and decodes to the same getters.
 */
void checkAuditEntry(const uint8_t *data, size_t size);

/*
 * Get whether two statement lines are equal.
 */
[[nodiscard]] bool getStatementLineEqual(const netcom::AccountBook::StatementLine &first,
                                         const netcom::AccountBook::StatementLine &second);

/*
 * Get whether two book entries are equal, with their postings in order.
 */
[[nodiscard]] bool getBookEntryEqual(const netcom::AccountBook::BookEntry &first,
                                     const netcom::AccountBook::BookEntry &second);

/*
 * Get whether two audit records hold the same entry bytes and the same record hash.
 */
[[nodiscard]] bool getAuditRecordEqual(const netcom::LedgerMessages::AuditRecord &first,
                                       const netcom::LedgerMessages::AuditRecord &second);

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // input must hold the message type
    if (size < 2) {
        return 0;
    }

    // take the message type from the first two bytes, big-endian, the rest is the body
    const uint16_t messageType = static_cast<uint16_t>((data[0] << 8) | data[1]);
    const uint8_t *body = data + 2;
    const size_t bodySize = size - 2;

    // check the body as money on its own, money is a part of most messages
    checkMoney(body, bodySize);

    // check the audit entry, it has no message type of its own
    if (messageType == LedgerDefinitions::FIRST_LEDGER_MESSAGE_TYPE) {
        checkAuditEntry(body, bodySize);
        return 0;
    }

    // check the body as the message of the type
    checkLedgerMessage(LedgerDefinitions::toLedgerMessageType(messageType), body, bodySize);

    // input processed successfully
    return 0;
}

void checkLedgerMessage(const netcom::LedgerDefinitions::LedgerMessageType ledgerMessageType,
                        const uint8_t *data,
                        const size_t size)
{
    using namespace netcom;

    // decode the body as the message of the type
    switch (ledgerMessageType) {
    case LedgerDefinitions::LedgerMessageType::LOGIN_REQUEST: {
        checkLoginRequest(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::LOGIN_RESPONSE: {
        checkLoginResponse(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::OPEN_ACCOUNT_REQUEST: {
        checkOpenAccountRequest(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::DEPOSIT_REQUEST: {
        checkDepositRequest(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::WITHDRAW_REQUEST: {
        checkWithdrawRequest(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::TRANSFER_REQUEST: {
        checkTransferRequest(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::ENTRY_RESPONSE: {
        checkEntryResponse(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::BALANCE_REQUEST: {
        checkBalanceRequest(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::BALANCE_RESPONSE: {
        checkBalanceResponse(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::STATEMENT_REQUEST: {
        checkStatementRequest(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::STATEMENT_RESPONSE: {
        checkStatementResponse(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::HOLD_REQUEST: {
        checkHoldRequest(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::CREDIT_REQUEST: {
        checkCreditRequest(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::SETTLE_REQUEST: {
        checkSettleRequest(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::REVERSE_REQUEST: {
        checkReverseRequest(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_REQUEST: {
        checkAuditRangeRequest(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::AUDIT_RANGE_RESPONSE: {
        checkAuditRangeResponse(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::AUDIT_RECORD: {
        checkAuditRecord(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::AUDIT_HEAD: {
        checkAuditHead(data, size);
        break;
    }

    case LedgerDefinitions::LedgerMessageType::UNKNOWN:
    default: {
        break;
    }
    }
}

void checkMoney(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that are no money are a normal refusal
    Money::Money money;
    if (Money::readMoney(data, size, money) != Money::MoneyStatusType::VALID) {
        return;
    }

    // money has its eleven bytes again
    const std::vector<uint8_t> bytes = money.getBytes();
    if (!money.getValid() || bytes.size() != size
        || !std::equal(bytes.cbegin(), bytes.cend(), data)) {
        std::abort();
    }

    // its text and its arithmetic follow the rules at every amount
    checkMoneyText(money);
    checkMoneyArithmetic(money);
}

void checkMoneyText(const netcom::Money::Money &money)
{
    using namespace netcom;

    // text must end with a space and the code
    const std::string text = money.getText();
    const std::string suffix = " " + money.getCurrencyCode();
    if (text.size() <= suffix.size()
        || text.compare(text.size() - suffix.size(), suffix.size(), suffix) != 0) {
        std::abort();
    }

    // a minus comes first exactly for a negative amount
    const std::string number = text.substr(0, text.size() - suffix.size());
    const bool negative = number.front() == '-';
    if (negative != (money.getAmount() < 0)) {
        std::abort();
    }

    // the point stands before the decimal places of the currency, the whole part has no leading zero
    size_t minorUnitCount = 0;
    if (!Money::getMinorUnitCount(money.getCurrencyCode(), minorUnitCount)) {
        std::abort();
    }
    std::string digits = number.substr(negative ? 1 : 0);
    const size_t wholeSize = minorUnitCount == 0 ? digits.size()
                                                 : digits.size() - minorUnitCount - 1;
    if (digits.size() <= minorUnitCount || wholeSize == 0 || wholeSize > digits.size()
        || (minorUnitCount > 0 && digits.at(wholeSize) != '.')
        || (wholeSize > 1 && digits.front() == '0')) {
        std::abort();
    }
    if (minorUnitCount > 0) {
        digits.erase(wholeSize, 1);
    }

    // the digits without the point are the magnitude of the amount
    uint64_t magnitude = 0;
    const bool decimal
        = std::all_of(digits.cbegin(), digits.cend(), [&magnitude](const char character) {
              // every character is a digit that keeps the magnitude in its range
              if (character < '0' || character > '9') {
                  return false;
              }
              const uint64_t digit = static_cast<uint64_t>(character - '0');
              if (magnitude > (std::numeric_limits<uint64_t>::max() - digit) / 10) {
                  return false;
              }
              magnitude = magnitude * 10 + digit;
              return true;
          });
    const uint64_t amountMagnitude = money.getAmount() < 0
                                         ? static_cast<uint64_t>(0)
                                               - static_cast<uint64_t>(money.getAmount())
                                         : static_cast<uint64_t>(money.getAmount());
    if (!decimal || magnitude != amountMagnitude) {
        std::abort();
    }
}

void checkMoneyArithmetic(const netcom::Money::Money &money)
{
    using namespace netcom;

    // the negation fails only for the smallest amount and leaves its result alone then
    const int64_t amount = money.getAmount();
    const Money::Money untouched(42, money.getCurrencyCode());
    Money::Money negated(untouched);
    const Money::MoneyStatusType negateStatusType = money.negate(negated);
    if (amount == std::numeric_limits<int64_t>::min()) {
        if (negateStatusType != Money::MoneyStatusType::OUT_OF_RANGE
            || !negated.getEqual(untouched)) {
            std::abort();
        }
    } else {
        Money::Money negatedTwice;
        if (negateStatusType != Money::MoneyStatusType::VALID || negated.getAmount() != -amount
            || negated.negate(negatedTwice) != Money::MoneyStatusType::VALID
            || !negatedTwice.getEqual(money)) {
            std::abort();
        }
    }

    // the difference of the money and itself is zero of its currency
    Money::Money difference;
    if (money.subtract(money, difference) != Money::MoneyStatusType::VALID
        || !difference.getEqual(Money::Money(0, money.getCurrencyCode()))) {
        std::abort();
    }

    // the double amount overflows exactly outside the halves of the range, a refused sum stays untouched
    const bool sumFits = amount >= std::numeric_limits<int64_t>::min() / 2
                         && amount <= std::numeric_limits<int64_t>::max() / 2;
    Money::Money sum(untouched);
    const Money::MoneyStatusType sumStatusType = money.add(money, sum);
    if (sumFits) {
        Money::Money back;
        if (sumStatusType != Money::MoneyStatusType::VALID || sum.getAmount() != amount * 2
            || sum.subtract(money, back) != Money::MoneyStatusType::VALID
            || !back.getEqual(money)) {
            std::abort();
        }
    } else if (sumStatusType != Money::MoneyStatusType::OUT_OF_RANGE || !sum.getEqual(untouched)) {
        std::abort();
    }

    // money of another currency is a mismatch for both operations and leaves the result alone
    const Money::Money other(1, money.getCurrencyCode() == "EUR" ? "USD" : "EUR");
    Money::Money mismatch(untouched);
    if (money.add(other, mismatch) != Money::MoneyStatusType::CURRENCY_MISMATCH
        || !mismatch.getEqual(untouched)
        || money.subtract(other, mismatch) != Money::MoneyStatusType::CURRENCY_MISMATCH
        || !mismatch.getEqual(untouched)) {
        std::abort();
    }
}

void checkLoginRequest(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::LoginRequest first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::LoginRequest second(first.getUserName(), first.getPassword());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::LoginRequest third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getUserName() != first.getUserName()
        || third.getPassword() != first.getPassword()) {
        std::abort();
    }
}

void checkLoginResponse(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::LoginResponse first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::LoginResponse second(first.getLedgerStatusType(),
                                               first.getToken(),
                                               first.getExpiryTime());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::LoginResponse third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getLedgerStatusType() != first.getLedgerStatusType()
        || third.getToken() != first.getToken() || third.getExpiryTime() != first.getExpiryTime()) {
        std::abort();
    }
}

void checkOpenAccountRequest(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::OpenAccountRequest first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::OpenAccountRequest second(first.getRequestKey(),
                                                    first.getAccountName(),
                                                    first.getOpeningAmount(),
                                                    first.getToken());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::OpenAccountRequest third(second.getBytes().data(),
                                                   second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getRequestKey() != first.getRequestKey()
        || third.getAccountName() != first.getAccountName() || third.getToken() != first.getToken()
        || third.getContentBytes() != first.getContentBytes()
        || !third.getOpeningAmount().getEqual(first.getOpeningAmount())) {
        std::abort();
    }
}

void checkDepositRequest(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::DepositRequest first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::DepositRequest second(first.getRequestKey(),
                                                first.getAccountName(),
                                                first.getAmount(),
                                                first.getToken());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::DepositRequest third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getRequestKey() != first.getRequestKey()
        || third.getAccountName() != first.getAccountName() || third.getToken() != first.getToken()
        || third.getContentBytes() != first.getContentBytes()
        || !third.getAmount().getEqual(first.getAmount())) {
        std::abort();
    }
}

void checkWithdrawRequest(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::WithdrawRequest first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::WithdrawRequest second(first.getRequestKey(),
                                                 first.getAccountName(),
                                                 first.getAmount(),
                                                 first.getToken());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::WithdrawRequest third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getRequestKey() != first.getRequestKey()
        || third.getAccountName() != first.getAccountName() || third.getToken() != first.getToken()
        || third.getContentBytes() != first.getContentBytes()
        || !third.getAmount().getEqual(first.getAmount())) {
        std::abort();
    }
}

void checkTransferRequest(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::TransferRequest first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::TransferRequest second(first.getRequestKey(),
                                                 first.getFromAccountName(),
                                                 first.getToAccountName(),
                                                 first.getAmount(),
                                                 first.getToken());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::TransferRequest third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getRequestKey() != first.getRequestKey()
        || third.getFromAccountName() != first.getFromAccountName()
        || third.getToAccountName() != first.getToAccountName()
        || third.getToken() != first.getToken()
        || third.getContentBytes() != first.getContentBytes()
        || !third.getAmount().getEqual(first.getAmount())) {
        std::abort();
    }
}

void checkEntryResponse(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::EntryResponse first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::EntryResponse second(first.getLedgerStatusType(),
                                               first.getEntryId(),
                                               first.getBalance());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::EntryResponse third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getLedgerStatusType() != first.getLedgerStatusType()
        || third.getEntryId() != first.getEntryId()
        || !third.getBalance().getEqual(first.getBalance())) {
        std::abort();
    }
}

void checkBalanceRequest(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::BalanceRequest first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::BalanceRequest second(first.getAccountName(), first.getToken());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::BalanceRequest third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getAccountName() != first.getAccountName()
        || third.getToken() != first.getToken()) {
        std::abort();
    }
}

void checkBalanceResponse(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::BalanceResponse first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::BalanceResponse second(first.getLedgerStatusType(),
                                                 first.getBalance(),
                                                 first.getHeldAmount());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::BalanceResponse third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getLedgerStatusType() != first.getLedgerStatusType()
        || !third.getBalance().getEqual(first.getBalance())
        || !third.getHeldAmount().getEqual(first.getHeldAmount())) {
        std::abort();
    }
}

void checkStatementRequest(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::StatementRequest first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::StatementRequest second(first.getAccountName(),
                                                  first.getAfterEntryId(),
                                                  first.getMaximumLineCount(),
                                                  first.getToken());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::StatementRequest third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getAccountName() != first.getAccountName()
        || third.getAfterEntryId() != first.getAfterEntryId()
        || third.getMaximumLineCount() != first.getMaximumLineCount()
        || third.getToken() != first.getToken()) {
        std::abort();
    }
}

void checkStatementResponse(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::StatementResponse first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::StatementResponse second(first.getLedgerStatusType(),
                                                   first.getStatementLines(),
                                                   first.getMore());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::StatementResponse third(second.getBytes().data(),
                                                  second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getLedgerStatusType() != first.getLedgerStatusType()
        || third.getMore() != first.getMore()
        || third.getStatementLines().size() != first.getStatementLines().size()
        || !std::equal(third.getStatementLines().cbegin(),
                       third.getStatementLines().cend(),
                       first.getStatementLines().cbegin(),
                       getStatementLineEqual)) {
        std::abort();
    }
}

void checkHoldRequest(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::HoldRequest first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::HoldRequest second(first.getRequestKey(),
                                             first.getHoldKey(),
                                             first.getAccountName(),
                                             first.getAmount(),
                                             first.getOwnerName());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::HoldRequest third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getRequestKey() != first.getRequestKey()
        || third.getHoldKey() != first.getHoldKey()
        || third.getAccountName() != first.getAccountName()
        || third.getOwnerName() != first.getOwnerName()
        || !third.getAmount().getEqual(first.getAmount())) {
        std::abort();
    }
}

void checkCreditRequest(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::CreditRequest first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::CreditRequest second(first.getRequestKey(),
                                               first.getHoldKey(),
                                               first.getAccountName(),
                                               first.getAmount());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::CreditRequest third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getRequestKey() != first.getRequestKey()
        || third.getHoldKey() != first.getHoldKey()
        || third.getAccountName() != first.getAccountName()
        || !third.getAmount().getEqual(first.getAmount())) {
        std::abort();
    }
}

void checkSettleRequest(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::SettleRequest first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::SettleRequest second(first.getRequestKey(), first.getHoldKey());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::SettleRequest third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getRequestKey() != first.getRequestKey()
        || third.getHoldKey() != first.getHoldKey()) {
        std::abort();
    }
}

void checkReverseRequest(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::ReverseRequest first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::ReverseRequest second(first.getRequestKey(), first.getHoldKey());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::ReverseRequest third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getRequestKey() != first.getRequestKey()
        || third.getHoldKey() != first.getHoldKey()) {
        std::abort();
    }
}

void checkAuditRangeRequest(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::AuditRangeRequest first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::AuditRangeRequest second(first.getFirstSequence(),
                                                   first.getLastSequence());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::AuditRangeRequest third(second.getBytes().data(),
                                                  second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getFirstSequence() != first.getFirstSequence()
        || third.getLastSequence() != first.getLastSequence()) {
        std::abort();
    }
}

void checkAuditRangeResponse(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::AuditRangeResponse first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::AuditRangeResponse second(first.getLedgerStatusType(),
                                                    first.getAuditRecords(),
                                                    first.getHeadSequence());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::AuditRangeResponse third(second.getBytes().data(),
                                                   second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getLedgerStatusType() != first.getLedgerStatusType()
        || third.getHeadSequence() != first.getHeadSequence()
        || third.getAuditRecords().size() != first.getAuditRecords().size()
        || !std::equal(third.getAuditRecords().cbegin(),
                       third.getAuditRecords().cend(),
                       first.getAuditRecords().cbegin(),
                       getAuditRecordEqual)) {
        std::abort();
    }
}

void checkAuditRecord(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::AuditRecord first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::AuditRecord second(first.getEntryBytes(), first.getRecordHash());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::AuditRecord third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getEntryBytes() != first.getEntryBytes()
        || third.getRecordHash() != first.getRecordHash()) {
        std::abort();
    }
}

void checkAuditHead(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::AuditHead first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::AuditHead second(first.getShardName(),
                                           first.getHeadSequence(),
                                           first.getHeadHash());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::AuditHead third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getShardName() != first.getShardName()
        || third.getHeadSequence() != first.getHeadSequence()
        || third.getHeadHash() != first.getHeadHash()) {
        std::abort();
    }
}

void checkAuditEntry(const uint8_t *data, const size_t size)
{
    using namespace netcom;

    // bytes that do not decode are a normal refusal
    const LedgerMessages::AuditEntry first(data, size);
    if (!first.getValid()) {
        return;
    }

    // the getters build a valid message
    const LedgerMessages::AuditEntry second(first.getShardName(),
                                            first.getSequence(),
                                            first.getEntryId(),
                                            first.getBookEntry(),
                                            first.getWallTime(),
                                            first.getScope(),
                                            first.getRequestKey(),
                                            first.getOwnerName());
    if (!second.getValid() || second.getBytes().empty()) {
        std::abort();
    }

    // its bytes decode to the getters of the first message
    const LedgerMessages::AuditEntry third(second.getBytes().data(), second.getBytes().size());
    if (!third.getValid() || third.getBytes() != second.getBytes()
        || third.getShardName() != first.getShardName()
        || third.getSequence() != first.getSequence() || third.getEntryId() != first.getEntryId()
        || !getBookEntryEqual(third.getBookEntry(), first.getBookEntry())
        || third.getWallTime() != first.getWallTime() || third.getScope() != first.getScope()
        || third.getRequestKey() != first.getRequestKey()
        || third.getOwnerName() != first.getOwnerName()) {
        std::abort();
    }
}

bool getStatementLineEqual(const netcom::AccountBook::StatementLine &first,
                           const netcom::AccountBook::StatementLine &second)
{
    // every field of the line
    return first.entryId == second.entryId && first.entryKindType == second.entryKindType
           && first.amount.getEqual(second.amount)
           && first.balanceAfter.getEqual(second.balanceAfter) && first.wallTime == second.wallTime;
}

bool getBookEntryEqual(const netcom::AccountBook::BookEntry &first,
                       const netcom::AccountBook::BookEntry &second)
{
    using namespace netcom;

    // fields of the entry, then the postings in order
    return first.entryKindType == second.entryKindType && first.accountName == second.accountName
           && first.currencyCode == second.currencyCode && first.amount == second.amount
           && first.holdKey == second.holdKey && first.postings.size() == second.postings.size()
           && std::equal(first.postings.cbegin(),
                         first.postings.cend(),
                         second.postings.cbegin(),
                         [](const AccountBook::Posting &firstPosting,
                            const AccountBook::Posting &secondPosting) {
                             return firstPosting.accountName == secondPosting.accountName
                                    && firstPosting.amount == secondPosting.amount;
                         });
}

bool getAuditRecordEqual(const netcom::LedgerMessages::AuditRecord &first,
                         const netcom::LedgerMessages::AuditRecord &second)
{
    // entry bytes and record hash
    return first.getEntryBytes() == second.getEntryBytes()
           && first.getRecordHash() == second.getRecordHash();
}
