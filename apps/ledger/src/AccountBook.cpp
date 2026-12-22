#include "../include/AccountBook.h"

#include <algorithm>
#include <limits>
#include <set>

#include "../include/LedgerSettings.h"

namespace netcom::AccountBook {

namespace {

/*
 * Get whether a character may stand in a customer account name, a separator only after the first character.
 */
[[nodiscard]] bool getNameCharacterValid(const char character, const bool separatorAllowed)
{
    // lowercase letters and digits are always allowed
    if ((character >= 'a' && character <= 'z') || (character >= '0' && character <= '9')) {
        return true;
    }

    // underscore and hyphen are allowed after the first character
    return separatorAllowed && (character == '_' || character == '-');
}

/*
 * Get whether the text is a currency code of three upper case letters.
 */
[[nodiscard]] bool getCurrencyCodeShaped(const std::string_view currencyCode)
{
    // code must have the size of a currency code
    if (currencyCode.size() != LedgerDefinitions::CURRENCY_CODE_SIZE) {
        return false;
    }

    // every character must be an upper case letter
    return std::all_of(currencyCode.cbegin(), currencyCode.cend(), [](const char character) {
        return character >= 'A' && character <= 'Z';
    });
}

/*
 * Get the sum of two amounts, false when it leaves the 64-bit range.
 */
[[nodiscard]] bool getSum(const int64_t first, const int64_t second, int64_t &sum)
{
    // sum must stay below the largest value
    if (second > 0 && first > std::numeric_limits<int64_t>::max() - second) {
        return false;
    }

    // sum must stay above the smallest value
    if (second < 0 && first < std::numeric_limits<int64_t>::min() - second) {
        return false;
    }

    // sum calculated successfully
    sum = first + second;
    return true;
}

/*
 * Get a posting of an account and an amount.
 */
[[nodiscard]] Posting getPosting(const std::string &accountName, const int64_t amount)
{
    // fill the posting
    Posting posting;
    posting.accountName = accountName;
    posting.amount = amount;

    // expose the posting
    return posting;
}

/*
 * Get the status of an amount: its currency must be in the table and its size within the limits.
 */
[[nodiscard]] LedgerDefinitions::LedgerStatusType getAmountStatus(const Money::Money &amount,
                                                                  const bool zeroAllowed)
{
    // currency must be in the currency table
    if (!amount.getValid()) {
        return LedgerDefinitions::LedgerStatusType::UNKNOWN_CURRENCY;
    }

    // amount must not be negative and must not exceed the maximum amount
    if (amount.getAmount() < 0 || amount.getAmount() > LedgerSettings::MAXIMUM_AMOUNT) {
        return LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT;
    }

    // amount must not be zero unless a zero amount is allowed
    if (amount.getAmount() == 0 && !zeroAllowed) {
        return LedgerDefinitions::LedgerStatusType::INVALID_AMOUNT;
    }

    // amount accepted
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

/*
 * Get the status of a customer account of the book for an amount: valid name, known account, same currency.
 */
[[nodiscard]] LedgerDefinitions::LedgerStatusType getCustomerStatus(
    const std::map<std::string, AccountState> &accountStates,
    const std::string &accountName,
    const Money::Money &amount,
    AccountState &accountState)
{
    // name must follow the naming rule of customer accounts
    if (!getAccountNameValid(accountName)) {
        return LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME;
    }

    // account must exist in the book
    const std::map<std::string, AccountState>::const_iterator iterator = accountStates.find(
        accountName);
    if (iterator == accountStates.cend()) {
        return LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT;
    }

    // account must hold the currency of the amount
    if (iterator->second.currencyCode != amount.getCurrencyCode()) {
        return LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH;
    }

    // expose the state of the account
    accountState = iterator->second;
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

/*
 * Get the balance of an account of the book, zero for an account that does not exist yet.
 */
[[nodiscard]] int64_t getBalanceOrZero(const std::map<std::string, AccountState> &accountStates,
                                       const std::string &accountName)
{
    // account that is not in the book has no money
    const std::map<std::string, AccountState>::const_iterator iterator = accountStates.find(
        accountName);
    if (iterator == accountStates.cend()) {
        return 0;
    }

    // expose the balance
    return iterator->second.balance;
}

/*
 * Get the status of the postings of an entry: the balances that they produce must stay in the 64-bit range.
 */
[[nodiscard]] LedgerDefinitions::LedgerStatusType getPostingStatus(
    const std::map<std::string, AccountState> &accountStates, const BookEntry &bookEntry)
{
    // sum of the postings of the entry must be zero
    int64_t total = 0;
    const bool summed = std::all_of(bookEntry.postings.cbegin(),
                                    bookEntry.postings.cend(),
                                    [&total](const Posting &posting) {
                                        return getSum(total, posting.amount, total);
                                    });
    if (!summed) {
        return LedgerDefinitions::LedgerStatusType::AMOUNT_OVERFLOW;
    }
    if (total != 0) {
        return LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
    }

    // every balance after its postings must stay in the 64-bit range, an account may be posted twice
    std::map<std::string, int64_t> balances;
    const bool inRange
        = std::all_of(bookEntry.postings.cbegin(),
                      bookEntry.postings.cend(),
                      [&accountStates, &balances](const Posting &posting) {
                          // start from the balance of the book, then add the amount
                          int64_t &balance = balances
                                                 .try_emplace(posting.accountName,
                                                              getBalanceOrZero(accountStates,
                                                                               posting.accountName))
                                                 .first->second;
                          return getSum(balance, posting.amount, balance);
                      });
    if (!inRange) {
        return LedgerDefinitions::LedgerStatusType::AMOUNT_OVERFLOW;
    }

    // postings accepted
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

/*
 * Apply the postings of an entry to the book, system accounts come into being at zero.
 * The postings were checked before, so the balances stay in the 64-bit range.
 */
void applyPostings(std::map<std::string, AccountState> &accountStates, const BookEntry &bookEntry)
{
    // add every amount to its account
    std::for_each(bookEntry.postings.cbegin(),
                  bookEntry.postings.cend(),
                  [&accountStates, &bookEntry](const Posting &posting) {
                      // create a system account that no entry used yet
                      if (accountStates.find(posting.accountName) == accountStates.cend()) {
                          AccountState accountState;
                          accountState.accountName = posting.accountName;
                          accountState.currencyCode = bookEntry.currencyCode;
                          accountState.accountKindType = getAccountKindType(posting.accountName);
                          accountStates[posting.accountName] = accountState;
                      }

                      // move the balance
                      AccountState &accountState = accountStates[posting.accountName];
                      accountState.balance += posting.amount;
                  });
}

/*
 * Get the entry of an operation with the postings of an account and a system account.
 */
[[nodiscard]] BookEntry getEntry(const LedgerDefinitions::EntryKindType entryKindType,
                                 const std::string &accountName,
                                 const Money::Money &amount,
                                 const std::vector<uint8_t> &holdKey,
                                 const std::vector<Posting> &postings)
{
    // fill the entry
    BookEntry bookEntry;
    bookEntry.entryKindType = entryKindType;
    bookEntry.accountName = accountName;
    bookEntry.currencyCode = amount.getCurrencyCode();
    bookEntry.amount = amount.getAmount();
    bookEntry.holdKey = holdKey;
    bookEntry.postings = postings;

    // expose the entry
    return bookEntry;
}

} // namespace

bool getAccountNameValid(const std::string_view accountName)
{
    // name must have a length within the naming rule
    if (accountName.empty() || accountName.size() > LedgerSettings::MAXIMUM_ACCOUNT_NAME_LENGTH) {
        return false;
    }

    // first character must be a lowercase letter or a digit
    if (!getNameCharacterValid(accountName.front(), false)) {
        return false;
    }

    // the other characters may also be a separator
    return std::all_of(accountName.cbegin() + 1, accountName.cend(), [](const char character) {
        return getNameCharacterValid(character, true);
    });
}

std::string getExternalAccountName(const std::string_view currencyCode)
{
    // expose the external account name
    return std::string(LedgerDefinitions::EXTERNAL_ACCOUNT_PREFIX) + std::string(currencyCode);
}

std::string getClearingAccountName(const std::string_view currencyCode)
{
    // expose the clearing account name
    return std::string(LedgerDefinitions::CLEARING_ACCOUNT_PREFIX) + std::string(currencyCode);
}

LedgerDefinitions::AccountKindType getAccountKindType(const std::string_view accountName)
{
    // customer names follow the naming rule
    if (getAccountNameValid(accountName)) {
        return LedgerDefinitions::AccountKindType::CUSTOMER;
    }

    // external account names carry a currency code after the prefix
    const std::string_view externalPrefix = LedgerDefinitions::EXTERNAL_ACCOUNT_PREFIX;
    if (accountName.compare(0, externalPrefix.size(), externalPrefix) == 0
        && getCurrencyCodeShaped(accountName.substr(externalPrefix.size()))) {
        return LedgerDefinitions::AccountKindType::EXTERNAL;
    }

    // clearing account names carry a currency code after the prefix
    const std::string_view clearingPrefix = LedgerDefinitions::CLEARING_ACCOUNT_PREFIX;
    if (accountName.compare(0, clearingPrefix.size(), clearingPrefix) == 0
        && getCurrencyCodeShaped(accountName.substr(clearingPrefix.size()))) {
        return LedgerDefinitions::AccountKindType::CLEARING;
    }

    // name is neither a customer nor a system name
    return LedgerDefinitions::AccountKindType::UNKNOWN;
}

AccountBook::AccountBook()
    : accountStates()
    , holdStates()
{}

AccountBook::~AccountBook() {}

bool AccountBook::addAccount(const AccountState &accountState)
{
    // name must be a customer or a system name
    const LedgerDefinitions::AccountKindType accountKindType = getAccountKindType(
        accountState.accountName);
    if (accountKindType == LedgerDefinitions::AccountKindType::UNKNOWN) {
        return false;
    }

    // kind of the state must agree with the kind of the name
    if (accountState.accountKindType != LedgerDefinitions::AccountKindType::UNKNOWN
        && accountState.accountKindType != accountKindType) {
        return false;
    }

    // currency must be in the currency table
    size_t minorUnitCount = 0;
    if (!Money::getMinorUnitCount(accountState.currencyCode, minorUnitCount)) {
        return false;
    }

    // account must not be known
    if (this->accountStates.find(accountState.accountName) != this->accountStates.cend()) {
        return false;
    }

    // held amount is never below zero, the balance of a customer covers it
    if (accountState.heldAmount < 0
        || (accountKindType == LedgerDefinitions::AccountKindType::CUSTOMER
            && accountState.balance < accountState.heldAmount)) {
        return false;
    }

    // keep track of the account
    AccountState storedState = accountState;
    storedState.accountKindType = accountKindType;
    this->accountStates[accountState.accountName] = storedState;

    // account added successfully
    return true;
}

bool AccountBook::addHold(const HoldState &holdState)
{
    // hold must have a key and must not be known
    if (holdState.holdKey.empty()
        || this->holdStates.find(holdState.holdKey) != this->holdStates.cend()) {
        return false;
    }

    // account of the hold must be in the book and hold the currency of the hold
    const std::map<std::string, AccountState>::const_iterator iterator = this->accountStates.find(
        holdState.accountName);
    if (iterator == this->accountStates.cend()
        || iterator->second.currencyCode != holdState.currencyCode) {
        return false;
    }

    // held amount of the account must cover the hold, so a release never makes it negative
    if (holdState.amount <= 0 || holdState.amount > iterator->second.heldAmount) {
        return false;
    }

    // keep track of the hold
    this->holdStates[holdState.holdKey] = holdState;

    // hold added successfully
    return true;
}

LedgerDefinitions::LedgerStatusType AccountBook::openAccount(const std::string &accountName,
                                                             const std::string &ownerName,
                                                             const Money::Money &openingAmount,
                                                             BookEntry &bookEntry)
{
    // name must follow the naming rule
    if (!getAccountNameValid(accountName)) {
        return LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME;
    }

    // opening amount may be zero
    const LedgerDefinitions::LedgerStatusType amountStatus = getAmountStatus(openingAmount, true);
    if (amountStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return amountStatus;
    }

    // name must be free
    if (this->accountStates.find(accountName) != this->accountStates.cend()) {
        return LedgerDefinitions::LedgerStatusType::ACCOUNT_EXISTS;
    }

    // postings must keep the external account in range
    const std::string externalName = getExternalAccountName(openingAmount.getCurrencyCode());
    const BookEntry newEntry = getEntry(LedgerDefinitions::EntryKindType::OPEN,
                                        accountName,
                                        openingAmount,
                                        std::vector<uint8_t>(),
                                        std::vector<Posting>(
                                            {getPosting(externalName, -openingAmount.getAmount()),
                                             getPosting(accountName, openingAmount.getAmount())}));
    const LedgerDefinitions::LedgerStatusType postingStatus = getPostingStatus(this->accountStates,
                                                                               newEntry);
    if (postingStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return postingStatus;
    }

    // create the account at zero, the postings fill it
    AccountState accountState;
    accountState.accountName = accountName;
    accountState.currencyCode = openingAmount.getCurrencyCode();
    accountState.accountKindType = LedgerDefinitions::AccountKindType::CUSTOMER;
    accountState.ownerName = ownerName;
    this->accountStates[accountName] = accountState;
    applyPostings(this->accountStates, newEntry);

    // expose the entry
    bookEntry = newEntry;
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

LedgerDefinitions::LedgerStatusType AccountBook::deposit(const std::string &accountName,
                                                         const Money::Money &amount,
                                                         BookEntry &bookEntry)
{
    // name must follow the naming rule
    if (!getAccountNameValid(accountName)) {
        return LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME;
    }

    // amount must be above zero and within the maximum amount
    const LedgerDefinitions::LedgerStatusType amountStatus = getAmountStatus(amount, false);
    if (amountStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return amountStatus;
    }

    // account must exist and hold the currency
    AccountState accountState;
    const LedgerDefinitions::LedgerStatusType accountStatus = getCustomerStatus(this->accountStates,
                                                                                accountName,
                                                                                amount,
                                                                                accountState);
    if (accountStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return accountStatus;
    }

    // postings must keep both balances in range
    const BookEntry newEntry
        = getEntry(LedgerDefinitions::EntryKindType::DEPOSIT,
                   accountName,
                   amount,
                   std::vector<uint8_t>(),
                   std::vector<Posting>({getPosting(getExternalAccountName(amount.getCurrencyCode()),
                                                    -amount.getAmount()),
                                         getPosting(accountName, amount.getAmount())}));
    const LedgerDefinitions::LedgerStatusType postingStatus = getPostingStatus(this->accountStates,
                                                                               newEntry);
    if (postingStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return postingStatus;
    }

    // apply the postings and expose the entry
    applyPostings(this->accountStates, newEntry);
    bookEntry = newEntry;
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

LedgerDefinitions::LedgerStatusType AccountBook::withdraw(const std::string &accountName,
                                                          const Money::Money &amount,
                                                          BookEntry &bookEntry)
{
    // name must follow the naming rule
    if (!getAccountNameValid(accountName)) {
        return LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME;
    }

    // amount must be above zero and within the maximum amount
    const LedgerDefinitions::LedgerStatusType amountStatus = getAmountStatus(amount, false);
    if (amountStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return amountStatus;
    }

    // account must exist and hold the currency
    AccountState accountState;
    const LedgerDefinitions::LedgerStatusType accountStatus = getCustomerStatus(this->accountStates,
                                                                                accountName,
                                                                                amount,
                                                                                accountState);
    if (accountStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return accountStatus;
    }

    // available balance must cover the amount
    if (accountState.balance - accountState.heldAmount < amount.getAmount()) {
        return LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS;
    }

    // postings must keep the external account in range
    const BookEntry newEntry
        = getEntry(LedgerDefinitions::EntryKindType::WITHDRAWAL,
                   accountName,
                   amount,
                   std::vector<uint8_t>(),
                   std::vector<Posting>({getPosting(accountName, -amount.getAmount()),
                                         getPosting(getExternalAccountName(amount.getCurrencyCode()),
                                                    amount.getAmount())}));
    const LedgerDefinitions::LedgerStatusType postingStatus = getPostingStatus(this->accountStates,
                                                                               newEntry);
    if (postingStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return postingStatus;
    }

    // apply the postings and expose the entry
    applyPostings(this->accountStates, newEntry);
    bookEntry = newEntry;
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

LedgerDefinitions::LedgerStatusType AccountBook::transfer(const std::string &fromAccountName,
                                                          const std::string &toAccountName,
                                                          const Money::Money &amount,
                                                          BookEntry &bookEntry)
{
    // both names must follow the naming rule
    if (!getAccountNameValid(fromAccountName) || !getAccountNameValid(toAccountName)) {
        return LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME;
    }

    // accounts must differ
    if (fromAccountName == toAccountName) {
        return LedgerDefinitions::LedgerStatusType::SAME_ACCOUNT;
    }

    // amount must be above zero and within the maximum amount
    const LedgerDefinitions::LedgerStatusType amountStatus = getAmountStatus(amount, false);
    if (amountStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return amountStatus;
    }

    // both accounts must exist and hold the currency
    AccountState fromState;
    const LedgerDefinitions::LedgerStatusType fromStatus = getCustomerStatus(this->accountStates,
                                                                             fromAccountName,
                                                                             amount,
                                                                             fromState);
    if (fromStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return fromStatus;
    }
    AccountState toState;
    const LedgerDefinitions::LedgerStatusType toStatus = getCustomerStatus(this->accountStates,
                                                                           toAccountName,
                                                                           amount,
                                                                           toState);
    if (toStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return toStatus;
    }

    // available balance of the source must cover the amount
    if (fromState.balance - fromState.heldAmount < amount.getAmount()) {
        return LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS;
    }

    // postings must keep the balance of the target in range
    const BookEntry newEntry = getEntry(LedgerDefinitions::EntryKindType::TRANSFER,
                                        fromAccountName,
                                        amount,
                                        std::vector<uint8_t>(),
                                        std::vector<Posting>(
                                            {getPosting(fromAccountName, -amount.getAmount()),
                                             getPosting(toAccountName, amount.getAmount())}));
    const LedgerDefinitions::LedgerStatusType postingStatus = getPostingStatus(this->accountStates,
                                                                               newEntry);
    if (postingStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return postingStatus;
    }

    // apply the postings and expose the entry
    applyPostings(this->accountStates, newEntry);
    bookEntry = newEntry;
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

LedgerDefinitions::LedgerStatusType AccountBook::hold(const std::vector<uint8_t> &holdKey,
                                                      const std::string &accountName,
                                                      const Money::Money &amount,
                                                      BookEntry &bookEntry)
{
    // hold must have a key
    if (holdKey.empty()) {
        return LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
    }

    // name must follow the naming rule
    if (!getAccountNameValid(accountName)) {
        return LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME;
    }

    // amount must be above zero and within the maximum amount
    const LedgerDefinitions::LedgerStatusType amountStatus = getAmountStatus(amount, false);
    if (amountStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return amountStatus;
    }

    // hold key must be free
    if (this->holdStates.find(holdKey) != this->holdStates.cend()) {
        return LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST;
    }

    // account must exist and hold the currency
    AccountState accountState;
    const LedgerDefinitions::LedgerStatusType accountStatus = getCustomerStatus(this->accountStates,
                                                                                accountName,
                                                                                amount,
                                                                                accountState);
    if (accountStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return accountStatus;
    }

    // available balance must cover the amount
    if (accountState.balance - accountState.heldAmount < amount.getAmount()) {
        return LedgerDefinitions::LedgerStatusType::INSUFFICIENT_FUNDS;
    }

    // hold the money, the balance stays and the available balance drops
    this->accountStates[accountName].heldAmount += amount.getAmount();
    HoldState holdState;
    holdState.holdKey = holdKey;
    holdState.accountName = accountName;
    holdState.currencyCode = amount.getCurrencyCode();
    holdState.amount = amount.getAmount();
    this->holdStates[holdKey] = holdState;

    // expose the entry without postings
    bookEntry = getEntry(LedgerDefinitions::EntryKindType::HOLD,
                         accountName,
                         amount,
                         holdKey,
                         std::vector<Posting>());
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

LedgerDefinitions::LedgerStatusType AccountBook::credit(const std::vector<uint8_t> &holdKey,
                                                        const std::string &accountName,
                                                        const Money::Money &amount,
                                                        BookEntry &bookEntry)
{
    // credit must carry the key of its transfer
    if (holdKey.empty()) {
        return LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
    }

    // name must follow the naming rule
    if (!getAccountNameValid(accountName)) {
        return LedgerDefinitions::LedgerStatusType::INVALID_ACCOUNT_NAME;
    }

    // amount must be above zero and within the maximum amount
    const LedgerDefinitions::LedgerStatusType amountStatus = getAmountStatus(amount, false);
    if (amountStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return amountStatus;
    }

    // account must exist and hold the currency
    AccountState accountState;
    const LedgerDefinitions::LedgerStatusType accountStatus = getCustomerStatus(this->accountStates,
                                                                                accountName,
                                                                                amount,
                                                                                accountState);
    if (accountStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return accountStatus;
    }

    // postings must keep the clearing account and the target in range
    const BookEntry newEntry
        = getEntry(LedgerDefinitions::EntryKindType::CREDIT,
                   accountName,
                   amount,
                   holdKey,
                   std::vector<Posting>({getPosting(getClearingAccountName(amount.getCurrencyCode()),
                                                    -amount.getAmount()),
                                         getPosting(accountName, amount.getAmount())}));
    const LedgerDefinitions::LedgerStatusType postingStatus = getPostingStatus(this->accountStates,
                                                                               newEntry);
    if (postingStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return postingStatus;
    }

    // apply the postings and expose the entry
    applyPostings(this->accountStates, newEntry);
    bookEntry = newEntry;
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

LedgerDefinitions::LedgerStatusType AccountBook::settle(const std::vector<uint8_t> &holdKey,
                                                        BookEntry &bookEntry)
{
    // hold must be open
    const std::map<std::vector<uint8_t>, HoldState>::const_iterator iterator = this->holdStates.find(
        holdKey);
    if (iterator == this->holdStates.cend()) {
        return LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND;
    }

    // postings must keep the clearing account in range
    const HoldState holdState = iterator->second;
    const Money::Money amount(holdState.amount, holdState.currencyCode);
    const BookEntry newEntry
        = getEntry(LedgerDefinitions::EntryKindType::SETTLE,
                   holdState.accountName,
                   amount,
                   holdKey,
                   std::vector<Posting>({getPosting(holdState.accountName, -holdState.amount),
                                         getPosting(getClearingAccountName(holdState.currencyCode),
                                                    holdState.amount)}));
    const LedgerDefinitions::LedgerStatusType postingStatus = getPostingStatus(this->accountStates,
                                                                               newEntry);
    if (postingStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return postingStatus;
    }

    // move the money to the clearing account and end the hold
    applyPostings(this->accountStates, newEntry);
    this->accountStates[holdState.accountName].heldAmount -= holdState.amount;
    this->holdStates.erase(holdKey);

    // expose the entry
    bookEntry = newEntry;
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

LedgerDefinitions::LedgerStatusType AccountBook::release(const std::vector<uint8_t> &holdKey,
                                                         BookEntry &bookEntry)
{
    // hold must be open
    const std::map<std::vector<uint8_t>, HoldState>::const_iterator iterator = this->holdStates.find(
        holdKey);
    if (iterator == this->holdStates.cend()) {
        return LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND;
    }

    // make the money available again and end the hold
    const HoldState holdState = iterator->second;
    this->accountStates[holdState.accountName].heldAmount -= holdState.amount;
    this->holdStates.erase(holdKey);

    // expose the entry without postings
    bookEntry = getEntry(LedgerDefinitions::EntryKindType::RELEASE,
                         holdState.accountName,
                         Money::Money(holdState.amount, holdState.currencyCode),
                         holdKey,
                         std::vector<Posting>());
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

LedgerDefinitions::LedgerStatusType AccountBook::applyEntry(const BookEntry &bookEntry)
{
    // entry must have a kind and a currency of the table
    size_t minorUnitCount = 0;
    if (bookEntry.entryKindType == LedgerDefinitions::EntryKindType::UNKNOWN
        || !Money::getMinorUnitCount(bookEntry.currencyCode, minorUnitCount)) {
        return LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
    }

    // a hold and a release have no postings, the other kinds have
    const bool withoutPostings = bookEntry.entryKindType == LedgerDefinitions::EntryKindType::HOLD
                                 || bookEntry.entryKindType
                                        == LedgerDefinitions::EntryKindType::RELEASE;
    if (withoutPostings != bookEntry.postings.empty()) {
        return LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
    }

    // every posting must name a system account or an account of the book, an opening makes its account
    const bool opening = bookEntry.entryKindType == LedgerDefinitions::EntryKindType::OPEN;
    const bool known = std::all_of(
        bookEntry.postings.cbegin(),
        bookEntry.postings.cend(),
        [this, &bookEntry, opening](const Posting &posting) {
            const LedgerDefinitions::AccountKindType accountKindType = getAccountKindType(
                posting.accountName);
            const bool system = accountKindType == LedgerDefinitions::AccountKindType::EXTERNAL
                                || accountKindType == LedgerDefinitions::AccountKindType::CLEARING;
            const bool opened = opening && posting.accountName == bookEntry.accountName
                                && accountKindType == LedgerDefinitions::AccountKindType::CUSTOMER;
            return system || opened
                   || this->accountStates.find(posting.accountName) != this->accountStates.cend();
        });
    if (!known) {
        return LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT;
    }

    // account of a hold, a settlement and a release must be in the book
    const bool starting = bookEntry.entryKindType == LedgerDefinitions::EntryKindType::HOLD;
    const bool ending = bookEntry.entryKindType == LedgerDefinitions::EntryKindType::SETTLE
                        || bookEntry.entryKindType == LedgerDefinitions::EntryKindType::RELEASE;
    if ((starting || ending)
        && this->accountStates.find(bookEntry.accountName) == this->accountStates.cend()) {
        return LedgerDefinitions::LedgerStatusType::UNKNOWN_ACCOUNT;
    }

    // an opening names a new account
    if (opening && this->accountStates.find(bookEntry.accountName) != this->accountStates.cend()) {
        return LedgerDefinitions::LedgerStatusType::ACCOUNT_EXISTS;
    }

    // a hold has a key and an amount above zero
    if (starting && (bookEntry.holdKey.empty() || bookEntry.amount <= 0)) {
        return LedgerDefinitions::LedgerStatusType::INVALID_REQUEST;
    }

    // a hold names a new key
    if (starting && this->holdStates.find(bookEntry.holdKey) != this->holdStates.cend()) {
        return LedgerDefinitions::LedgerStatusType::DUPLICATE_REQUEST;
    }

    // a settlement and a release end the open hold of their account and amount
    const std::map<std::vector<uint8_t>, HoldState>::const_iterator holdIterator
        = this->holdStates.find(bookEntry.holdKey);
    if (ending
        && (holdIterator == this->holdStates.cend()
            || holdIterator->second.accountName != bookEntry.accountName
            || holdIterator->second.amount != bookEntry.amount)) {
        return LedgerDefinitions::LedgerStatusType::HOLD_NOT_FOUND;
    }

    // every account of the postings must hold the currency of the entry
    const bool sameCurrency
        = std::all_of(bookEntry.postings.cbegin(),
                      bookEntry.postings.cend(),
                      [this, &bookEntry](const Posting &posting) {
                          const std::map<std::string, AccountState>::const_iterator iterator
                              = this->accountStates.find(posting.accountName);
                          return iterator == this->accountStates.cend()
                                 || iterator->second.currencyCode == bookEntry.currencyCode;
                      });
    if (!sameCurrency) {
        return LedgerDefinitions::LedgerStatusType::CURRENCY_MISMATCH;
    }

    // postings must sum to zero and keep the balances in range
    const LedgerDefinitions::LedgerStatusType postingStatus = getPostingStatus(this->accountStates,
                                                                               bookEntry);
    if (postingStatus != LedgerDefinitions::LedgerStatusType::ACCEPTED) {
        return postingStatus;
    }

    // held amount must stay in range
    int64_t heldAmount = 0;
    if ((starting || ending)
        && !getSum(this->accountStates[bookEntry.accountName].heldAmount,
                   starting ? bookEntry.amount : -bookEntry.amount,
                   heldAmount)) {
        return LedgerDefinitions::LedgerStatusType::AMOUNT_OVERFLOW;
    }

    // create the account of an opening
    if (opening) {
        AccountState accountState;
        accountState.accountName = bookEntry.accountName;
        accountState.currencyCode = bookEntry.currencyCode;
        accountState.accountKindType = LedgerDefinitions::AccountKindType::CUSTOMER;
        this->accountStates[bookEntry.accountName] = accountState;
    }

    // apply the postings
    applyPostings(this->accountStates, bookEntry);

    // start or end the hold of the entry
    if (bookEntry.entryKindType == LedgerDefinitions::EntryKindType::HOLD) {
        HoldState holdState;
        holdState.holdKey = bookEntry.holdKey;
        holdState.accountName = bookEntry.accountName;
        holdState.currencyCode = bookEntry.currencyCode;
        holdState.amount = bookEntry.amount;
        this->accountStates[bookEntry.accountName].heldAmount = heldAmount;
        this->holdStates[bookEntry.holdKey] = holdState;
    } else if (ending) {
        this->accountStates[bookEntry.accountName].heldAmount = heldAmount;
        this->holdStates.erase(bookEntry.holdKey);
    }

    // entry applied successfully
    return LedgerDefinitions::LedgerStatusType::ACCEPTED;
}

bool AccountBook::getAccountState(const std::string &accountName, AccountState &accountState) const
{
    // account must be in the book
    const std::map<std::string, AccountState>::const_iterator iterator = this->accountStates.find(
        accountName);
    if (iterator == this->accountStates.cend()) {
        return false;
    }

    // expose the state of the account
    accountState = iterator->second;
    return true;
}

bool AccountBook::getHoldState(const std::vector<uint8_t> &holdKey, HoldState &holdState) const
{
    // hold must be open
    const std::map<std::vector<uint8_t>, HoldState>::const_iterator iterator = this->holdStates.find(
        holdKey);
    if (iterator == this->holdStates.cend()) {
        return false;
    }

    // expose the state of the hold
    holdState = iterator->second;
    return true;
}

std::vector<AccountState> AccountBook::getAccountStates() const
{
    // collect the states in name order
    std::vector<AccountState> states;
    states.reserve(this->accountStates.size());
    std::for_each(this->accountStates.cbegin(),
                  this->accountStates.cend(),
                  [&states](const std::pair<const std::string, AccountState> &entry) {
                      states.push_back(entry.second);
                  });

    // expose the states
    return states;
}

std::vector<HoldState> AccountBook::getHoldStates() const
{
    // collect the states in hold key order
    std::vector<HoldState> states;
    states.reserve(this->holdStates.size());
    std::for_each(this->holdStates.cbegin(),
                  this->holdStates.cend(),
                  [&states](const std::pair<const std::vector<uint8_t>, HoldState> &entry) {
                      states.push_back(entry.second);
                  });

    // expose the states
    return states;
}

std::map<std::string, int64_t> AccountBook::getCurrencyTotals() const
{
    // add every balance to the total of its currency, a total that leaves the range stays at the limit
    std::map<std::string, int64_t> currencyTotals;
    std::set<std::string> saturatedCodes;
    std::for_each(this->accountStates.cbegin(),
                  this->accountStates.cend(),
                  [&currencyTotals,
                   &saturatedCodes](const std::pair<const std::string, AccountState> &entry) {
                      // a saturated total keeps its limit, so it never looks conserved
                      const std::string &currencyCode = entry.second.currencyCode;
                      if (saturatedCodes.find(currencyCode) != saturatedCodes.cend()) {
                          return;
                      }

                      // add the balance or saturate at the limit of its sign
                      int64_t &total = currencyTotals[currencyCode];
                      if (!getSum(total, entry.second.balance, total)) {
                          saturatedCodes.insert(currencyCode);
                          total = entry.second.balance > 0 ? std::numeric_limits<int64_t>::max()
                                                           : std::numeric_limits<int64_t>::min();
                      }
                  });

    // expose the totals
    return currencyTotals;
}

bool AccountBook::getConserved() const
{
    // every currency must sum to zero
    const std::map<std::string, int64_t> currencyTotals = this->getCurrencyTotals();
    const bool summed = std::all_of(currencyTotals.cbegin(),
                                    currencyTotals.cend(),
                                    [](const std::pair<const std::string, int64_t> &total) {
                                        return total.second == 0;
                                    });
    if (!summed) {
        return false;
    }

    // no customer account may be below zero or hold more than its balance
    return std::all_of(this->accountStates.cbegin(),
                       this->accountStates.cend(),
                       [](const std::pair<const std::string, AccountState> &entry) {
                           const AccountState &accountState = entry.second;
                           return accountState.accountKindType
                                      != LedgerDefinitions::AccountKindType::CUSTOMER
                                  || (accountState.balance >= 0 && accountState.heldAmount >= 0
                                      && accountState.heldAmount <= accountState.balance);
                       });
}

} // namespace netcom::AccountBook
