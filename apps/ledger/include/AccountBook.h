#ifndef NETCOM_ACCOUNT_BOOK_H
#define NETCOM_ACCOUNT_BOOK_H

#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../include/LedgerDefinitions.h"
#include "../include/Money.h"

namespace netcom::AccountBook {

/*
 * Get whether a customer account name follows the naming rule [a-z0-9][a-z0-9_-]{0,31}.
 * System account names start with @ and are never valid customer names.
 */
[[nodiscard]] bool getAccountNameValid(std::string_view accountName);

/*
 * Get the name of the external account of a currency, such as "@external:EUR".
 */
[[nodiscard]] std::string getExternalAccountName(std::string_view currencyCode);

/*
 * Get the name of the clearing account of a currency, such as "@clearing:EUR".
 */
[[nodiscard]] std::string getClearingAccountName(std::string_view currencyCode);

/*
 * Get the kind of an account from its name, UNKNOWN for a name that is neither a customer nor a system name.
 */
[[nodiscard]] LedgerDefinitions::AccountKindType getAccountKindType(std::string_view accountName);

/*
 * One posting of an entry: the change of the balance of one account.
 */
struct Posting
{
    std::string accountName; // account whose balance changes
    int64_t amount = 0;      // change of the balance in minor units, negative for a debit
};

/*
 * State of an account as the book and the database keep it.
 */
struct AccountState
{
    std::string accountName;  // name of the account
    std::string currencyCode; // currency of every amount of the account
    LedgerDefinitions::AccountKindType accountKindType
        = LedgerDefinitions::AccountKindType::UNKNOWN; // customer, external or clearing
    int64_t balance = 0;                               // balance in minor units
    int64_t heldAmount = 0; // part of the balance held for open cross-shard transfers
    std::string ownerName;  // user that opened the account, empty for system accounts
};

/*
 * State of an open hold of a cross-shard transfer.
 */
struct HoldState
{
    std::vector<uint8_t> holdKey; // key of the hold, random bytes that name it
    std::string accountName;      // account whose money is held
    std::string currencyCode;     // currency of the held amount
    int64_t amount = 0;           // held amount in minor units
};

/*
 * Entry that an operation produced: what the database stores and the audit trail records.
 */
struct BookEntry
{
    LedgerDefinitions::EntryKindType entryKindType
        = LedgerDefinitions::EntryKindType::UNKNOWN; // kind of the operation
    std::string accountName;       // account of the request, the source of a transfer
    std::string currencyCode;      // currency of the entry
    int64_t amount = 0;            // amount of the request in minor units
    std::vector<uint8_t> holdKey;  // hold of a hold, credit, settle or release, empty otherwise
    std::vector<Posting> postings; // postings that sum to zero, empty for a hold and a release
};

/*
 * One line of the statement of an account.
 */
struct StatementLine
{
    uint64_t entryId = 0; // id of the entry on its shard
    LedgerDefinitions::EntryKindType entryKindType
        = LedgerDefinitions::EntryKindType::UNKNOWN; // kind of the entry
    Money::Money amount;                             // change of the balance of the account
    Money::Money balanceAfter;                       // balance of the account after the entry
    std::chrono::milliseconds wallTime = std::chrono::milliseconds::zero(); // wall time of the entry
};

class AccountBook final
{
public:
    /*
     * Double-entry book of the accounts and holds that one operation touches, with the posting rules.
     * Every entry is a set of postings in one currency that sum to zero, so the money of a shard is conserved.
     * A customer account never goes below zero, external and clearing accounts may; held money is not available.
     * The external and clearing accounts of a currency come into being at zero the first time an entry needs them.
     * The book is pure: LedgerDatabase loads the touched accounts, runs one operation and stores what changed.
     */
    AccountBook();
    ~AccountBook();

    // delete copy constructor and copy assignment operator
    AccountBook(const AccountBook &) = delete;
    AccountBook &operator=(const AccountBook &) = delete;

    // delete move constructor and move assignment operator
    AccountBook(AccountBook &&) = delete;
    AccountBook &operator=(AccountBook &&) = delete;

public:
    /*
     * Add a stored account to the book, false for a known name, an invalid name or an unknown currency.
     * False as well for a held amount below zero, or a customer whose balance does not cover the held amount.
     */
    [[nodiscard]] bool addAccount(const AccountState &accountState);

    /*
     * Add a stored open hold to the book, false for a known hold key or an account that is not in the book.
     * False as well for an empty key, another currency, or an amount that is zero or above the held amount.
     */
    [[nodiscard]] bool addHold(const HoldState &holdState);

    /*
     * Open a customer account of the currency of the opening amount, which may be zero.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType openAccount(const std::string &accountName,
                                                                  const std::string &ownerName,
                                                                  const Money::Money &openingAmount,
                                                                  BookEntry &bookEntry);

    /*
     * Pay money into an account from the external account of its currency.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType deposit(const std::string &accountName,
                                                              const Money::Money &amount,
                                                              BookEntry &bookEntry);

    /*
     * Pay money out of an account to the external account, at most its available balance.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType withdraw(const std::string &accountName,
                                                               const Money::Money &amount,
                                                               BookEntry &bookEntry);

    /*
     * Move money between two accounts of this book, at most the available balance of the source.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType transfer(const std::string &fromAccountName,
                                                               const std::string &toAccountName,
                                                               const Money::Money &amount,
                                                               BookEntry &bookEntry);

    /*
     * Hold money of an account for a cross-shard transfer; the balance stays, the available balance drops.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType hold(const std::vector<uint8_t> &holdKey,
                                                           const std::string &accountName,
                                                           const Money::Money &amount,
                                                           BookEntry &bookEntry);

    /*
     * Credit a cross-shard transfer to an account from the clearing account of its currency.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType credit(const std::vector<uint8_t> &holdKey,
                                                             const std::string &accountName,
                                                             const Money::Money &amount,
                                                             BookEntry &bookEntry);

    /*
     * Settle a hold: the held money moves from its account to the clearing account and the hold ends.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType settle(const std::vector<uint8_t> &holdKey,
                                                             BookEntry &bookEntry);

    /*
     * Release a hold after a failed credit: the held money is available again and the hold ends.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType release(const std::vector<uint8_t> &holdKey,
                                                              BookEntry &bookEntry);

    /*
     * Apply an entry of the audit trail again, for a restore and for the checks of an auditor.
     * The postings must sum to zero and name accounts of the book or system accounts.
     * The rules on balances are not checked, the entry was checked when it was posted.
     */
    [[nodiscard]] LedgerDefinitions::LedgerStatusType applyEntry(const BookEntry &bookEntry);

public:
    /*
     * Get the state of an account of the book, false for an unknown account.
     */
    [[nodiscard]] bool getAccountState(const std::string &accountName,
                                       AccountState &accountState) const;

    /*
     * Get the state of an open hold, false for an unknown or ended hold.
     */
    [[nodiscard]] bool getHoldState(const std::vector<uint8_t> &holdKey, HoldState &holdState) const;

    /*
     * Get the states of every account of the book in name order.
     */
    [[nodiscard]] std::vector<AccountState> getAccountStates() const;

    /*
     * Get the states of every open hold in hold key order.
     */
    [[nodiscard]] std::vector<HoldState> getHoldStates() const;

    /*
     * Get the sum of the balances of every currency, zero for a conserved book.
     */
    [[nodiscard]] std::map<std::string, int64_t> getCurrencyTotals() const;

    /*
     * Get whether the balances of every currency sum to zero and no customer account is below zero.
     */
    [[nodiscard]] bool getConserved() const;

private:
    std::map<std::string, AccountState> accountStates;    // accounts by name
    std::map<std::vector<uint8_t>, HoldState> holdStates; // open holds by hold key
};

} // namespace netcom::AccountBook

#endif // NETCOM_ACCOUNT_BOOK_H
